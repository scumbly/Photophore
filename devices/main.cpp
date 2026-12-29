// SPDX-License-Identifier: GPL-2.0-or-later
// Photophore's device helper: finds lights with OpenRGB's drivers and sets them all
// to one color. Photophore starts it when a color needs setting. It leaves again a
// few seconds later, unless a device only stays lit while the PC keeps talking to it.
//
//   PhotophoreDevices --follow           read "RRGGBB" lines from stdin until it closes
//   PhotophoreDevices --once RRGGBB
//   PhotophoreDevices --service RRGGBB   admin-only devices, for the PhotophoreRam service
//   PhotophoreDevices --list             find devices without setting a color
//   --skip NAME                          leave out drivers whose names start with this
//
// Add --verbose for the drivers' log on stderr. Prints one "DEVICE<tab>state<tab>name"
// line per light, then "DONE" after each color, or
// "SKIP<tab>name" if a driver failed and has to be left out.
#define private public                                  // for the detector names DetectionManager keeps
#include "DetectionManager.h"
#undef private
#include "ResourceManager.h"
#include "SettingsManager.h"
#include "core.h"
#include <hidapi.h>
#include <winsock2.h>
#include <windows.h>
#include <shlobj.h>
#include <io.h>
#include <fcntl.h>

#define IDLE_SECONDS 20
#define SETTLE_MS    1500
#define STUCK_SECONDS 10
#define LISTED_SECONDS 12          // more for each light in devices.json: one that's switched off is slow to give up on

const std::vector<std::string>& PlainDetectors() { return DetectionManager::get()->device_detector_strings; }

// hid.c is compiled with its hid_enumerate renamed, so that the drivers don't see
// the two controllers that Photophore drives itself.
extern "C" hid_device_info* hidapi_enumerate(unsigned short vid, unsigned short pid);
extern "C" hid_device_info* hid_enumerate(unsigned short vid, unsigned short pid) {
    if (g_service) return nullptr;
    hid_device_info* head = hidapi_enumerate(vid, pid);
    for (hid_device_info** p = &head; *p; ) {
        hid_device_info* d = *p;
        if ((d->vendor_id == 0x0B05 && d->product_id == 0x19AF) || (d->vendor_id == 0x1B1C && d->product_id == 0x0C1A)) {
            *p = d->next;
            d->next = nullptr;
            hid_free_enumeration(d);
        } else p = &d->next;
    }
    return head;
}

// A driver that crashes, or waits forever for an answer, mustn't keep the other lights from
// being set. This names it and leaves; Photophore then starts again without it.
static std::mutex g_nameLock;
static std::string g_applying;
static std::string Culprit() {
    std::lock_guard<std::mutex> l(g_nameLock);
    return g_applying.empty() ? DetectionManager::get()->GetDetectionString() : g_applying;
}
static void Blame() {
    static std::atomic<bool> once{ false };
    if (once.exchange(true)) Sleep(INFINITE);
    printf("SKIP\t%s\n", Culprit().c_str());
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), ERROR_PROCESS_ABORTED);
}
static LONG WINAPI OnCrash(EXCEPTION_POINTERS*) { Blame(); return EXCEPTION_CONTINUE_SEARCH; }

static std::vector<RGBController*>& Detect() {
    SetUnhandledExceptionFilter(OnCrash);
    std::set_terminate(Blame);
    DetectionManager* dm = DetectionManager::get();
    dm->BeginDetection();
    std::string last;
    for (int stuck = 0; dm->detection_in_progress; Sleep(20)) {
        std::string now = Culprit();
        if (now != last) { last = now; stuck = 0; }
        else if (++stuck > (STUCK_SECONDS + g_listed * LISTED_SECONDS) * 50) Blame();
    }
    dm->WaitForDetection();
    return dm->GetRGBControllers();
}

static bool Saves(RGBController* c) {
    int m = c->GetActiveMode();
    return m >= 0 && (unsigned)m < c->GetModeCount() && (c->GetModeFlags(m) & MODE_FLAG_AUTOMATIC_SAVE);
}

static bool g_needsHost;

// While a color is still being chosen, devices already in a mode that saves every
// change to their own memory wait until it settles, to spare that memory.
static bool Apply(std::vector<RGBController*>& list, unsigned rgb, bool settled, bool onlySaving) {
    bool waiting = false;
    static std::set<RGBController*> seen;
    for (auto* c : list) {
        const bool saves = seen.count(c) && Saves(c);
        if (saves && !settled) { waiting = true; continue; }
        if (onlySaving && !saves) continue;
        { std::lock_guard<std::mutex> l(g_nameLock); g_applying = c->GetName(); }
        Steady s = SetSteady(c, (unsigned char)(rgb >> 16), (unsigned char)(rgb >> 8), (unsigned char)rgb);
        g_needsHost |= s.needsHost;
        if (seen.insert(c).second) {
            std::string n = c->GetName();
            for (char& ch : n) if ((unsigned char)ch < 32) ch = ' ';
            printf("DEVICE\t%s\t%s\n", !s.ok ? "unsupported" : s.needsHost ? "hosted" : "ok", n.c_str());
        }
    }
    { std::lock_guard<std::mutex> l(g_nameLock); g_applying = "(keeping lights on)"; }
    printf("DONE\n");
    fflush(stdout);
    return waiting;
}

static bool ParseHex(const std::string& s, unsigned& v) {
    if (s.size() != 6 || s.find_first_not_of("0123456789ABCDEFabcdef") != std::string::npos) return false;
    v = strtoul(s.c_str(), nullptr, 16);
    return true;
}

// Ends the process without running driver destructors, several of which hand the
// device back to its built-in effect.
static void Leave(int code) { fflush(stdout); TerminateProcess(GetCurrentProcess(), code); }

static int Follow() {
    std::mutex m;
    std::condition_variable cv;
    std::string next;
    bool closed = false;
    std::thread([&] {
        std::string line;
        for (int ch; (ch = getchar()) != EOF; ) {
            if (ch == '\r') continue;
            if (ch != '\n') { if (line.size() < 16) line += (char)ch; continue; }
            { std::lock_guard<std::mutex> l(m); next = line; }      // only the newest color matters
            line.clear();
            cv.notify_one();
        }
        { std::lock_guard<std::mutex> l(m); closed = true; }
        cv.notify_one();
    }).detach();

    std::vector<RGBController*>& list = Detect();
    unsigned color = 0;
    bool waiting = false, any = false;
    for (;;) {
        std::string line;
        {
            std::unique_lock<std::mutex> l(m);
            auto ready = [&] { return closed || !next.empty(); };
            if (waiting) cv.wait_for(l, std::chrono::milliseconds(SETTLE_MS), ready);
            else if (g_needsHost) cv.wait(l, ready);
            else cv.wait_for(l, std::chrono::seconds(IDLE_SECONDS), ready);
            line.swap(next);
            if (line.empty() && !waiting) break;                    // idle, or Photophore has gone
        }
        if (ParseHex(line, color)) { waiting = Apply(list, color, !any, false); any = true; if (list.empty()) break; }
        else if (waiting) { Apply(list, color, true, true); waiting = false; }
    }
    if (g_needsHost) DetectionManager::get()->Cleanup();            // these can't hold a color alone: hand them back properly
    return 0;
}

int main(int argc, char** argv) {
    bool follow = false, listOnly = false;
    std::string hex;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--verbose") g_verbose = true;
        else if (a == "--follow") follow = true;
        else if (a == "--list") listOnly = true;
        else if (a == "--once" && i + 1 < argc) hex = argv[++i];
        else if (a == "--service" && i + 1 < argc) { g_service = true; hex = argv[++i]; }
        else if (a == "--skip" && i + 1 < argc) g_disabled.push_back(argv[++i]);
        else return ERROR_INVALID_PARAMETER;
    }
    unsigned rgb = 0;
    if (!follow && !listOnly && !ParseHex(hex, rgb)) return ERROR_INVALID_PARAMETER;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    // Lights on the network can't be discovered, so they're listed in a settings file. The
    // service doesn't read it: nothing a user can write should steer an admin process.
    wchar_t dir[MAX_PATH];
    if (!g_service && SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, dir)))
        ResourceManager::get()->GetSettingsManager()->LoadSettings(filesystem::path(dir) / "Photophore" / "devices.json");
    if (follow) Leave(Follow());
    std::vector<RGBController*>& list = Detect();
    if (listOnly) {
        for (auto* c : list) printf("DEVICE\tfound\t%s\n", c->GetName().c_str());
        printf("DONE\n");
    } else {
        Apply(list, rgb, true, false);
        if (!list.empty()) Sleep(1000);                 // some drivers send from a thread of their own
    }
    Leave(0);
}
