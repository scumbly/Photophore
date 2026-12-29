// SPDX-License-Identifier: GPL-2.0-or-later
// Chooses how to make a device hold one color, for any OpenRGB driver.
#include "RGBController.h"
#include "core.h"
#include <typeinfo>

// Drivers whose direct mode only lasts while the PC keeps talking to the device.
static bool DirectNeedsHost(RGBController* c) {
    static const char* const names[] = { "Arctic", "CMARGBGen2A1", "CommanderCore", "ICueLink", "LightingNode",
        "K55RGBPROXT", "CorsairV2", "DDP", "DMX", "DRGB", "E131", "EVisionV2", "FnaticStreak", "FractalDesignScape",
        "Govee", "HyperXAlloy", "HyperXEve", "HyperXOrigins", "HyperXMicrophone", "HyperXPulsefireFPSPro",
        "HyperXPulsefireHaste", "HyperXPulsefireRaid", "HyperXPulsefireSurge", "HyperXMousemat", "HYTENexus",
        "LGMonitor", "LogitechHIDPP20", "Mountain60", "NollieCDC", "PatriotViper", "Razer", "RealtekARGB", "Royuan",
        "SinowealthKeyboard10c", "Skydimo", "SRGBmodsPico", "RiingQuad", "RiingTrio", "TurtleBeachKP7", "ZalmanZSync" };
    const char* t = typeid(*c).name();
    for (auto* n : names) if (strstr(t, n)) return true;
    return false;
}

static bool IsAny(std::string n, std::initializer_list<const char*> list) {
    while (!n.empty() && n.back() == ' ') n.pop_back();
    for (auto* s : list) if (_stricmp(n.c_str(), s) == 0) return true;
    return false;
}

// How the mode takes a color we choose, or -1 if it can't.
static int ColorModeFor(RGBController* c, int m) {
    unsigned cm = c->GetModeColorMode(m), f = c->GetModeFlags(m);
    if (cm == MODE_COLORS_PER_LED || cm == MODE_COLORS_MODE_SPECIFIC) return (int)cm;
    if (f & MODE_FLAG_HAS_MODE_SPECIFIC_COLOR) return MODE_COLORS_MODE_SPECIFIC;
    if (f & MODE_FLAG_HAS_PER_LED_COLOR) return MODE_COLORS_PER_LED;
    return -1;
}

// Drivers that offer a static mode but send nothing for it.
static bool StaticIsHollow(RGBController* c) { return strstr(typeid(*c).name(), "CorsairV2HW") != nullptr; }

static int PickMode(RGBController* c, bool hostOnly) {
    int held = -1, saved = -1, direct = -1, custom = -1;
    for (unsigned m = 0; m < c->GetModeCount(); m++) {
        if (ColorModeFor(c, m) < 0) continue;
        std::string n = c->GetModeName(m);
        if (IsAny(n, { "Static", "Static Color", "Solid", "Solid Color", "Steady", "Fixed", "On", "Always On" })) {
            int& slot = (c->GetModeFlags(m) & MODE_FLAG_AUTOMATIC_SAVE) ? saved : held;
            if (slot < 0) slot = m;
        } else if (IsAny(n, { "Direct" })) {
            direct = m;
        } else if (IsAny(n, { "Custom" })) {
            custom = m;
        }
    }
    if (direct < 0 || (hostOnly && custom >= 0)) direct = custom >= 0 ? custom : direct;
    // Best is a mode the hardware holds by itself. One that writes to the device's own
    // memory on every change comes last, unless the alternative needs this PC to keep talking.
    if (held >= 0 && !(StaticIsHollow(c) && direct >= 0)) return held;
    if (hostOnly && saved >= 0) return saved;
    return direct >= 0 ? direct : saved;
}

// For a light of one fixed color, on or off is all it can do.
static int OnOffMode(RGBController* c, bool off) {
    for (unsigned i = 0; i < c->GetModeCount(); i++) {
        const std::string n = c->GetModeName(i);
        if (off ? IsAny(n, { "Off" }) : IsAny(n, { "On", "Static", "Always On" })) return i;
    }
    return -1;
}

Steady PlanSteady(RGBController* c) {
    const bool hostOnly = DirectNeedsHost(c);
    int m = PickMode(c, hostOnly);
    if (m < 0) m = OnOffMode(c, false);
    if (m < 0) return { false, false, -1, false };
    return { true, hostOnly && IsAny(c->GetModeName(m), { "Direct" }), m, (c->GetModeFlags(m) & MODE_FLAG_AUTOMATIC_SAVE) != 0 };
}

Steady SetSteady(RGBController* c, unsigned char r, unsigned char g, unsigned char b) {
    const RGBColor color = ToRGBColor(r, g, b);
    const bool hostOnly = DirectNeedsHost(c);
    const int m = PickMode(c, hostOnly);
    if (m < 0) {
        const int i = OnOffMode(c, !(r | g | b));
        if (i < 0) return { false, false, -1, false };
        if (c->GetModeFlags(i) & MODE_FLAG_HAS_BRIGHTNESS) c->SetModeBrightness(i, c->GetModeBrightnessMax(i));
        c->SetActiveMode(i);
        c->UpdateMode();
        c->WaitForDeviceUpdate();
        return { true, false, i, (c->GetModeFlags(i) & MODE_FLAG_AUTOMATIC_SAVE) != 0 };
    }

    // Headers and hubs can't tell how many LEDs are plugged in, so light as many as they allow.
    // Hubs with dozens of channels get fewer each, or their drivers run out of room.
    // And not a multiple of 256, which becomes 0 in drivers that keep the count in one byte.
    for (unsigned z = 0; z < c->GetZoneCount(); z++) {
        unsigned most = std::min(c->GetZoneLEDsMax(z), std::max(120u, 4096u / std::max(1u, (unsigned)c->GetZoneCount())));
        if (most && most % 256 == 0) most--;
        if (c->GetZoneLEDsCount(z) == 0 && most > 0 && (c->GetZoneFlags(z) & ZONE_FLAG_MANUALLY_CONFIGURABLE_SIZE))
            c->ResizeZone(z, most);
    }

    const int cm = ColorModeFor(c, m);
    c->SetModeColorMode(m, cm);
    if (c->GetModeFlags(m) & MODE_FLAG_HAS_BRIGHTNESS) c->SetModeBrightness(m, c->GetModeBrightnessMax(m));
    if (cm == MODE_COLORS_MODE_SPECIFIC) {
        if (c->GetModeColorsCount(m) == 0 && c->GetModeColorsMax(m) > 0) c->SetModeColorsCount(m, std::max(1u, c->GetModeColorsMin(m)));
        for (unsigned i = 0; i < c->GetModeColorsCount(m); i++) c->SetModeColor(m, i, color);
    }
    c->SetAllColors(color);
    c->SetActiveMode(m);
    c->UpdateMode();
    c->WaitForDeviceUpdate();
    if (cm == MODE_COLORS_PER_LED) {
        c->UpdateLEDs();
        c->WaitForDeviceUpdate();
    }
    return { true, hostOnly && IsAny(c->GetModeName(m), { "Direct" }), m, (c->GetModeFlags(m) & MODE_FLAG_AUTOMATIC_SAVE) != 0 };
}
