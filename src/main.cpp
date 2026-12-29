// SPDX-License-Identifier: GPL-2.0-or-later
// Photophore: one color for every light in this PC. Black is off.
//
// The process is a single thread asleep in GetMessage. It wakes for clicks, for
// the PC resuming from sleep, for a lighting controller being re-plugged, at the
// start and end of the "off between" schedule, when microphone use changes and when a helper
// that was keeping lights on ends. There are no repeating timers and no polling.
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <dbt.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <wctype.h>
#include <math.h>
#include "gdip.h"
#include "squid.h"
#include "picker.h"
#include "lights.h"
#include "devices.h"
#include "setup.h"
#include "schedule.h"
#include "calls.h"
#include "resource.h"

enum { WM_TRAY = WM_APP + 1, WM_APPLIED, WM_SHOWPOPUP };
enum { ID_HEX = 101, ID_PICKER = 103, ID_REAPPLY, ID_OPEN, ID_AUTOSTART, ID_EXIT, ID_SCHED, ID_FROM, ID_TO, ID_CALL, ID_CALLHEX };
#ifdef PHOTOPHORE_TEST
static const UINT SAVE_MS = 600;
#else
static const UINT SAVE_MS = 2000;
#endif
enum { TIMER_REAPPLY = 1, TIMER_SCHED, TIMER_CALL, TIMER_SAVE };   // always one-shot

static const COLORREF BG = RGB(13, 20, 30), FIELD = RGB(24, 34, 48), EDGE = RGB(52, 68, 88),
                      TEXT_HI = RGB(232, 240, 247), TEXT_LO = RGB(144, 162, 180),
                      WARN = RGB(255, 209, 102);

static HINSTANCE g_inst;
static HWND g_wnd, g_hex, g_picker, g_schedBtn, g_fromEdit, g_toEdit, g_callBtn, g_callEdit;
static WNDPROC g_editProc;
static UINT g_taskbarCreated;
static HFONT g_font, g_fontBig, g_fontMono;
static HBRUSH g_fieldBrush;
static HICON g_trayIcon;
static int g_dpi = 96;
static ULONGLONG g_hiddenAt;

static COLORREF g_color;              // the user's color; black is off. The schedule and calls never change it
static bool g_sched;                  // schedule enabled
static int g_from, g_to;              // minutes after midnight
static bool g_inWindow;               // inside the off window
static bool g_picked;                 // a color was picked during this window, so show it now
static ULONGLONG g_windowEnd;         // UTC, 100 ns units
static bool g_callOn, g_inCall;       // Discord call color enabled; call in progress (only while enabled)
static COLORREF g_callColor;
static bool g_pickCall;               // the honeycomb is choosing the call color
static int g_badHex;                  // ID of the color field with unreadable text, or 0
static int g_badTime;                 // ID of the time field with unreadable text, or 0
// Two workers, so that looking for OpenRGB's devices never delays the lights in lane 0.
enum { LANE_BUILTIN, LANE_HELPER, LANES };
// What a job sets: lights on USB and the network, those that need the service, or only the
// motherboard's own memory, once a color has settled.
enum { PART_USB = 1, PART_ADMIN = 2, PART_SAVE = 4 };
static int g_busy[LANES], g_again[LANES];    // parts at work and to do next: one job at a time in each, latest color wins
static int g_reapply;                        // parts to set when TIMER_REAPPLY is due
static HANDLE g_stays;                       // the helper, while a light needs it to stay
static DWORD g_err[4];                // Aura, node, RAM and other admin-only lights, everything else
static DeviceNames g_found[LANES];    // lights found through OpenRGB's drivers: by the service, by the helper
static bool g_builtIn[3];             // which of Aura, node and Corsair RAM this PC has
static bool g_rescan = true;          // look for devices again next time
static bool g_force;                  // and write even to devices that have the color saved
static ULONGLONG g_appliedAt;
static bool g_haveResult, g_signalRgb;

// The schedule comes first, then a Discord call, then the user's color.
static COLORREF Main() { return g_inWindow && !g_picked ? 0 : g_color; }
static bool ShowingCall() { return g_inCall && (!g_inWindow || Main()); }
static COLORREF Now() { return ShowingCall() ? g_callColor : Main(); }
static int S(int v) { return MulDiv(v, g_dpi, 96); }

// ---------------------------------------------------------------- settings

static const wchar_t kKey[] = L"Software\\Photophore";
static DWORD GetSetting(const wchar_t* n, DWORD def) {
    DWORD v, cb = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, kKey, n, RRF_RT_REG_DWORD, nullptr, &v, &cb) ? def : v;
}
static void PutSetting(const wchar_t* n, DWORD v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kKey, n, REG_DWORD, &v, sizeof v);
}
static DWORD ToHex(COLORREF c) { return GetRValue(c) << 16 | GetGValue(c) << 8 | GetBValue(c); }
static COLORREF FromHex(DWORD v) { return RGB(v >> 16 & 0xFF, v >> 8 & 0xFF, v & 0xFF); }

// Accepts RRGGBB, #RRGGBB, RGB or #RGB.
static bool ParseHex(const wchar_t* s, COLORREF& out) {
    while (*s == L' ' || *s == L'#') s++;
    size_t n = wcsspn(s, L"0123456789abcdefABCDEF");
    if (s[n + wcsspn(s + n, L" ")] != 0 || (n != 6 && n != 3)) return false;
    DWORD v = wcstoul(s, nullptr, 16);
    if (n == 3) v = (v >> 8 & 0xF) * 0x110000 | (v >> 4 & 0xF) * 0x1100 | (v & 0xF) * 0x11;
    out = FromHex(v);
    return true;
}

// ---------------------------------------------------------------- applying

static bool ProcessRunning(const wchar_t* exe) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe = { sizeof pe };
    bool hit = false;
    for (BOOL ok = Process32FirstW(s, &pe); ok && !hit; ok = Process32NextW(s, &pe))
        hit = _wcsicmp(pe.szExeFile, exe) == 0;
    CloseHandle(s);
    return hit;
}

struct ApplyResult { int lane, parts; DWORD err[4]; bool builtIn[3]; bool signalRgb; HANDLE stays; DeviceNames found; };
struct ApplyJob { int lane, parts; COLORREF c; bool rescan, force; };

// Has the motherboard's own memory something else than the lights are showing?
// Each color is tried once, so nothing can make this write over and over.
static COLORREF g_lastSave = CLR_INVALID;
static bool Unsaved(COLORREF c) { return c != g_lastSave && GetSetting(L"SavedToBoard", 0xFFFFFFFF) != ToHex(c); }

#ifdef PHOTOPHORE_TEST          // "build.cmd test": no real lights, only the time they take
#define HelperApply(c, rescan, force, found, stays) (Sleep(100), (DWORD)ERROR_SUCCESS)
#define AuraApply(c, save) (Sleep(50), (DWORD)ERROR_SUCCESS)
#define NodeApply(c) (Sleep(50), (DWORD)ERROR_SUCCESS)
#define RamViaService(c, own, found) (own = true, Sleep(750), (DWORD)ERROR_SUCCESS)
#endif

static DWORD WINAPI ApplyThread(void* p) {
    ApplyJob job = *(ApplyJob*)p;
    delete (ApplyJob*)p;
    COLORREF c = job.c;
    Rgb rgb = { GetRValue(c), GetGValue(c), GetBValue(c) };
    ApplyResult* r = new ApplyResult{};
    r->lane = job.lane;
    r->parts = job.parts;
    if (job.lane == LANE_HELPER) {
        r->err[3] = HelperApply(rgb, job.rescan, job.force, r->found, &r->stays);
        if (r->err[3] == ERROR_FILE_NOT_FOUND) r->err[3] = 0;     // built without the helper
        if (!PostMessageW(g_wnd, WM_APPLIED, 0, (LPARAM)r)) delete r;
        return 0;
    }
    if (job.parts & PART_SAVE) {
        r->err[0] = AuraApply(rgb, true);
        if (!r->err[0]) PutSetting(L"SavedToBoard", ToHex(c));
#ifdef PHOTOPHORE_TEST
        PutSetting(L"TestSaves", GetSetting(L"TestSaves", 0) + 1);
#endif
    }
    if (job.parts & PART_USB) {
        r->err[0] = AuraApply(rgb, false);
        r->err[1] = NodeApply(rgb);
    }
    for (int i = 0; i < 2; i++) {
        r->builtIn[i] = r->err[i] != ERROR_DEVICE_NOT_CONNECTED;
        if (!r->builtIn[i]) r->err[i] = 0;                        // another PC, or unplugged
    }
    if (job.parts & PART_ADMIN) r->err[2] = RamViaService(c, r->builtIn[2], r->found);
#ifdef PHOTOPHORE_TEST
    if (job.parts & PART_USB) PutSetting(L"TestApplied", ToHex(c));
#endif
    r->signalRgb = ProcessRunning(L"SignalRgb.exe");
    if (!PostMessageW(g_wnd, WM_APPLIED, 0, (LPARAM)r)) delete r;
    return 0;
}

static void StartLane(int lane, int parts) {
    if (g_busy[lane]) { g_again[lane] |= parts; return; }
    if (parts & PART_USB || ShowingCall()) parts &= ~PART_SAVE;   // let a new color settle first; never save a call's
    if (!parts) return;
    if (parts & PART_SAVE) g_lastSave = Now();
    const bool helper = lane == LANE_HELPER;
    ApplyJob* job = new ApplyJob{ lane, parts, Now(), helper && g_rescan, helper && g_force };
    HANDLE t = CreateThread(nullptr, 0, ApplyThread, job, 0, nullptr);
    if (!t) { delete job; return; }
    CloseHandle(t);
    g_busy[lane] = parts;
    if (helper) g_rescan = g_force = false;
}
static void Apply(int parts = PART_USB | PART_ADMIN) {
    KillTimer(g_wnd, TIMER_SAVE);
    StartLane(LANE_BUILTIN, parts);
    StartLane(LANE_HELPER, PART_USB);
}

// ---------------------------------------------------------------- drawing

static gp::Color Gp(COLORREF c, BYTE a = 255) { return gp::Color(a, GetRValue(c), GetGValue(c), GetBValue(c)); }
static COLORREF Mix(COLORREF a, COLORREF b, int pct) {
    auto m = [&](int x, int y) { return (BYTE)((x * (100 - pct) + y * pct) / 100); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

// WCAG relative luminance and contrast ratio (1 to 21).
static double Luminance(COLORREF c) {
    auto lin = [](BYTE v) { double x = v / 255.0; return x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4); };
    return 0.2126 * lin(GetRValue(c)) + 0.7152 * lin(GetGValue(c)) + 0.0722 * lin(GetBValue(c));
}
static double Contrast(COLORREF a, COLORREF b) {
    double x = Luminance(a) + 0.05, y = Luminance(b) + 0.05;
    return x > y ? x / y : y / x;
}
// Black or white, whichever reads better. One of them always reaches at least 4.5:1.
static COLORREF InkOn(COLORREF fill) {
    return Contrast(fill, RGB(0, 0, 0)) >= Contrast(fill, RGB(255, 255, 255)) ? RGB(0, 0, 0) : RGB(255, 255, 255);
}
// The color itself, lightened only as far as needed to stand out (3:1) from the popup.
static COLORREF VisibleOnPopup(COLORREF c) {
    COLORREF v = c;
    for (int pct = 5; Contrast(v, FIELD) < 3 && pct <= 100; pct += 5) v = Mix(c, RGB(255, 255, 255), pct);
    return v;
}

static void RoundRect(gp::Graphics& g, gp::RectF r, float rad, COLORREF fill, COLORREF edge, float w) {
    gp::GraphicsPath p;
    float d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
    gp::SolidBrush b(Gp(fill));
    g.FillPath(&b, &p);
    if (w > 0) { gp::Pen pen(Gp(edge), w); g.DrawPath(&pen, &p); }
}

// The popup's indicator light: a glossy lamp in the color the lights are showing, dark when off.
static void DrawLamp(gp::Graphics& g, float cx, float cy, float r) {
    COLORREF c = Now();
    auto disc = [&](float radius) { return gp::RectF(cx - radius, cy - radius, radius * 2, radius * 2); };
    auto radial = [&](float radius, gp::Color center, gp::Color rim, float solid) {
        gp::GraphicsPath path;
        path.AddEllipse(disc(radius));
        gp::PathGradientBrush b(&path);
        int one = 1;
        b.SetCenterColor(center);
        b.SetSurroundColors(&rim, &one);
        b.SetFocusScales(solid, solid);
        g.FillPath(&b, &path);
    };
    if (c) radial(r * 1.75f, Gp(c, 150), Gp(c, 0), 0.4f);                   // glow
    gp::SolidBrush fill(Gp(c));
    g.FillEllipse(&fill, disc(r));
    radial(r, gp::Color(0, 0, 0, 0), gp::Color(70, 0, 0, 0), 0.55f);        // rounded edge
    gp::RectF shine(cx - r * 0.68f, cy - r * 0.88f, r * 1.36f, r * 0.95f);
    gp::LinearGradientBrush gloss(gp::RectF(shine.X, shine.Y - 1, shine.Width, shine.Height + 2),
                                  gp::Color(85, 255, 255, 255), gp::Color(0, 255, 255, 255), gp::LinearGradientModeVertical);
    g.FillEllipse(&gloss, shine);
    gp::Pen outline(gp::Color(255, 255, 255, 255), r / 9);
    g.DrawEllipse(&outline, disc(r));
}

static HICON MakeTrayIcon(int px, bool black) {
    GdiPlus gpInit;
    gp::Bitmap bmp(px, px, PixelFormat32bppARGB);
    gp::Graphics g(&bmp);
    DrawSquid(g, 0, 0, (float)px, gp::SolidBrush(black ? gp::Color(255, 0, 0, 0) : gp::Color(255, 255, 255, 255)));
    HICON h = nullptr;
    bmp.GetHICON(&h);
    return h;
}

// Is the taskbar light enough to need a black icon?
static bool TaskbarIsLight() {
    const wchar_t* kTheme = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
    auto flag = [&](const wchar_t* n) {
        DWORD v = 0, cb = sizeof v;
        return !RegGetValueW(HKEY_CURRENT_USER, kTheme, n, RRF_RT_REG_DWORD, nullptr, &v, &cb) && v;
    };
    if (flag(L"SystemUsesLightTheme")) return true;
    if (!flag(L"ColorPrevalence")) return false;
    // Dark mode with "accent color on taskbar": judge the actual accent shade.
    BYTE pal[32];
    DWORD cb = sizeof pal;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                     L"AccentPalette", RRF_RT_REG_BINARY, nullptr, pal, &cb) || cb < 24) return false;
    return pal[20] * 299 + pal[21] * 587 + pal[22] * 114 > 150 * 1000;
}

// Reaching memory and some boards takes the PawnIO driver. Without it the other lights still work.
static bool NeedsPawnIO() { return g_err[2] == ERROR_FILE_NOT_FOUND; }
static int Found() { return g_found[0].count + g_found[1].count + g_builtIn[0] + g_builtIn[1] + g_builtIn[2]; }
static bool AnyError() { return g_haveResult && (g_err[0] || g_err[1] || (g_err[2] && !NeedsPawnIO()) || g_err[3]); }

// "Off", or "Off until 11:00 AM" when the schedule will turn the lights back on.
static void OffText(wchar_t (&s)[32]) {
    wchar_t t[16];
    FormatTime(t, g_to);
    if (g_inWindow && g_color) swprintf_s(s, L"Off until %s", t); else wcscpy_s(s, L"Off");
}

static void UpdateTray(DWORD msg) {
    NOTIFYICONDATAW n = { sizeof n };
    n.hWnd = g_wnd;
    n.uID = 1;
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    n.uCallbackMessage = WM_TRAY;
    // The taskbar's own DPI, so the icon stays crisp when switching between RDP and the desk.
    HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr);
    int px = GetSystemMetricsForDpi(SM_CXSMICON, bar ? GetDpiForWindow(bar) : GetDpiForSystem());
    bool black = TaskbarIsLight();
    static int drawnPx;
    static bool drawnBlack;
    HICON old = nullptr;
    if (!g_trayIcon || px != drawnPx || black != drawnBlack) {
        old = g_trayIcon;
        g_trayIcon = MakeTrayIcon(px, black);
        drawnPx = px;
        drawnBlack = black;
    }
    n.hIcon = g_trayIcon;
    wchar_t off[32];
    OffText(off);
    if (Now()) swprintf_s(n.szTip, L"Photophore: #%06lX%s", ToHex(Now()), ShowingCall() ? L" (Discord call)" : L"");
    else swprintf_s(n.szTip, L"Photophore: %s", off);
    if (AnyError()) wcscat_s(n.szTip, L"\nSome lights didn't respond");
    Shell_NotifyIconW(msg, &n);
    if (msg == NIM_ADD) { n.uVersion = NOTIFYICON_VERSION_4; Shell_NotifyIconW(NIM_SETVERSION, &n); }
    if (old) DestroyIcon(old);
}

static bool StatusText(wchar_t (&s)[160]) {           // returns true if it's a problem
    COLORREF hover;
    if (PickerHover(hover)) { swprintf_s(s, L"#%06lX", ToHex(hover)); return false; }
    if (g_badHex) { wcscpy_s(s, L"Enter a hex color like FF8800"); return true; }
    if (g_pickCall) { wcscpy_s(s, L"Click a color to use in Discord calls"); return false; }
    if (g_badTime) { wcscpy_s(s, L"Enter a time like 8:00 PM"); return true; }
    if (g_busy[LANE_BUILTIN] & ~PART_SAVE) { wcscpy_s(s, L"Updating lights…"); return false; }
    if (g_haveResult) {
        const wchar_t* names[] = { L"motherboard", L"fans", L"RAM", L"some lights" };
        wchar_t bad[64] = L"";
        DWORD code = 0;
        for (int i = 0; i < 4; i++) if (g_err[i] && !(i == 2 && NeedsPawnIO())) {
            if (*bad) wcscat_s(bad, L", ");
            wcscat_s(bad, names[i]);
            if (!code) code = g_err[i];
        }
        if (code == ERROR_SERVICE_DOES_NOT_EXIST) { wcscpy_s(s, L"RAM lights need Photophore installed"); return true; }
        if (*bad) { swprintf_s(s, L"No response from %s (%lu)", bad, code); return true; }
        if (g_signalRgb) { wcscpy_s(s, L"SignalRGB is running and will override this"); return true; }
        if (Now() && ShowingCall()) { wcscpy_s(s, L"Showing your Discord call color"); return false; }
        if (!Now() && !g_inWindow && g_callOn && g_callColor && !g_inCall) { wcscpy_s(s, L"Off, but will light up for Discord calls"); return false; }
        if (!Found() && g_busy[LANE_HELPER]) { wcscpy_s(s, L"Looking for lights…"); return false; }
        if (!Found()) { wcscpy_s(s, NeedsPawnIO() ? L"No lights found. RAM needs PawnIO" : L"No supported lights found"); return true; }
        if (NeedsPawnIO() && g_builtIn[2]) { wcscpy_s(s, L"RAM lights need the PawnIO driver"); return true; }
        if (!Now()) wcscpy_s(s, L"All lights are off");
        else if (g_builtIn[0] && g_builtIn[1] && g_builtIn[2] && Found() == 3) wcscpy_s(s, L"Motherboard, fans and RAM are lit");
        else swprintf_s(s, Found() == 1 ? L"%d device is lit" : L"%d devices are lit", Found());
        return false;
    }
    s[0] = 0;
    return false;
}

static int g_beak = -1;                  // x of the pointer below the popup, in pixels; -1 for none
static const int BEAK = 10;              // its height; the sides slope at 45 degrees
static const int W = 296, H = 492;       // popup size at 96 dpi

static void Paint(HDC dst) {
    RECT rc;
    GetClientRect(g_wnd, &rc);
    HDC dc = CreateCompatibleDC(dst);
    HBITMAP bm = CreateCompatibleBitmap(dst, rc.right, rc.bottom);
    HGDIOBJ oldBm = SelectObject(dc, bm);
    HBRUSH bg = CreateSolidBrush(BG);
    FillRect(dc, &rc, bg);
    {
        GdiPlus gpInit;
        gp::Graphics g(dc);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        DrawLamp(g, (float)S(42), (float)S(44), (float)S(16));
        auto frame = [&](HWND edit, bool bad, int x, int y, int w, int h) {    // the edits are borderless
            gp::RectF r((float)S(x), (float)S(y), (float)S(w), (float)S(h));
            COLORREF c = bad ? WARN : GetFocus() == edit || (g_pickCall && edit == g_callEdit) ? VisibleOnPopup(g_color) : EDGE;
            RoundRect(g, r, (float)S(6), FIELD, c, (float)S(1));
        };
        frame(g_hex, g_badHex == ID_HEX, 186, 28, 94, 32);
        frame(g_fromEdit, g_badTime == ID_FROM, 112, 380, 74, 28);
        frame(g_toEdit, g_badTime == ID_TO, 206, 380, 74, 28);
        frame(g_callEdit, g_badHex == ID_CALLHEX, 186, 414, 94, 28);
        gp::RectF swatch((float)S(195), (float)S(421), (float)S(14), (float)S(14));
        RoundRect(g, swatch, (float)S(4), g_callColor, VisibleOnPopup(g_callColor), (float)S(1));
        gp::RectF status((float)S(16), (float)S(450), (float)S(W - 32), (float)S(26));
        RoundRect(g, status, (float)S(6), BG, EDGE, 1);          // a hairline at any scale
    }
    // Border, following the pointer if there is one.
    int r = rc.right - 1, b = S(H) - 1, x = g_beak, t = S(BEAK);
    POINT line[] = { { x + t, b }, { r, b }, { r, 0 }, { 0, 0 }, { 0, b }, { x - t, b }, { x, b + t }, { x + t, b } };
    if (x < 0) line[0] = line[5] = line[6] = line[7] = { r, b };
    HPEN edge = CreatePen(PS_SOLID, 1, EDGE);
    HGDIOBJ oldPen = SelectObject(dc, edge);
    Polyline(dc, line, ARRAYSIZE(line));
    SelectObject(dc, oldPen);
    DeleteObject(edge);
    SetBkMode(dc, TRANSPARENT);
    auto text = [&](HFONT f, COLORREF c, int x, int y, int w, int h, const wchar_t* t, UINT fmt) {
        SelectObject(dc, f);
        SetTextColor(dc, c);
        RECT r = { S(x), S(y), S(x + w), S(y + h) };
        DrawTextW(dc, t, -1, &r, fmt | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    };
    wchar_t sub[32];
    if (Now()) swprintf_s(sub, ShowingCall() ? L"In a call, #%06lX" : L"#%06lX", ToHex(Now())); else OffText(sub);
    text(g_fontBig, TEXT_HI, 78, 24, 104, 22, L"Photophore", DT_LEFT);
    text(g_font, TEXT_LO, 78, 45, 106, 18, sub, DT_LEFT);
    text(g_fontMono, TEXT_LO, 195, 28, 14, 32, L"#", DT_LEFT);
    text(g_font, g_sched ? TEXT_HI : TEXT_LO, 186, 380, 20, 28, L"&", DT_CENTER);
    wchar_t st[160];
    bool bad = StatusText(st);
    text(g_font, bad ? WARN : TEXT_LO, 24, 450, W - 48, 26, st, DT_CENTER);
    BitBlt(dst, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, GetStockObject(SYSTEM_FONT));
    SelectObject(dc, oldBm);
    DeleteObject(bm); DeleteObject(bg);
    DeleteDC(dc);
}

static void DrawCheckbox(const DRAWITEMSTRUCT* di) {
    RECT rc = di->rcItem;
    HBRUSH bg = CreateSolidBrush(BG);
    FillRect(di->hDC, &rc, bg);
    DeleteObject(bg);
    bool down = di->itemState & ODS_SELECTED, focus = (di->itemState & ODS_FOCUS) && !(di->itemState & ODS_NOFOCUSRECT);
    bool call = di->CtlID == ID_CALL, on = call ? g_callOn : g_sched;
    COLORREF tint = call ? g_callColor : g_color, fill = on ? tint : FIELD;
    {
        GdiPlus gpInit;
        gp::Graphics g(di->hDC);
        g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
        float w = (float)rc.right, h = (float)rc.bottom, in = (float)S(2), b = (float)S(16);
        if (focus) RoundRect(g, { in, in, w - 2 * in - 1, h - 2 * in - 1 }, (float)S(6), BG, TEXT_HI, S(3) / 2.0f);
        gp::RectF box((float)S(4), (h - b) / 2, b, b);
        RoundRect(g, box, (float)S(4), fill, on ? VisibleOnPopup(tint) : down ? TEXT_LO : EDGE, (float)S(1));
        if (on) {
            gp::Pen tick(Gp(InkOn(fill)), b / 8);
            gp::PointF p[] = { { box.X + b * 0.25f, box.Y + b * 0.52f }, { box.X + b * 0.43f, box.Y + b * 0.70f }, { box.X + b * 0.76f, box.Y + b * 0.32f } };
            g.DrawLines(&tick, p, 3);
        }
    }
    SetBkMode(di->hDC, TRANSPARENT);
    SetTextColor(di->hDC, on ? TEXT_HI : TEXT_LO);
    HGDIOBJ of = SelectObject(di->hDC, g_font);
    rc.left = S(26);
    DrawTextW(di->hDC, call ? L"In Discord calls" : L"Off between", -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(di->hDC, of);
}

// ---------------------------------------------------------------- popup

static void MakeFonts() {
    if (g_font) { DeleteObject(g_font); DeleteObject(g_fontBig); DeleteObject(g_fontMono); }
    auto f = [](int px, int weight, const wchar_t* face) {
        return CreateFontW(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
    };
    g_font = f(12, FW_NORMAL, L"Segoe UI");
    g_fontBig = f(14, FW_SEMIBOLD, L"Segoe UI");
    g_fontMono = f(16, FW_NORMAL, L"Consolas");
}

static void Layout(int dpi) {
    g_dpi = dpi;
    MakeFonts();
    SendMessageW(g_hex, WM_SETFONT, (WPARAM)g_fontMono, FALSE);
    MoveWindow(g_hex, S(208), S(34), S(66), S(20), FALSE);
    MoveWindow(g_picker, S((W - PICKER_W) / 2), S(82), S(PICKER_W), S(PICKER_H), FALSE);
    SendMessageW(g_fromEdit, WM_SETFONT, (WPARAM)g_font, FALSE);
    SendMessageW(g_toEdit, WM_SETFONT, (WPARAM)g_font, FALSE);
    MoveWindow(g_schedBtn, S(12), S(379), S(98), S(30), FALSE);
    MoveWindow(g_fromEdit, S(116), S(386), S(66), S(17), FALSE);
    MoveWindow(g_toEdit, S(210), S(386), S(66), S(17), FALSE);
    SendMessageW(g_callEdit, WM_SETFONT, (WPARAM)g_font, FALSE);
    MoveWindow(g_callBtn, S(12), S(413), S(124), S(30), FALSE);
    MoveWindow(g_callEdit, S(216), S(420), S(58), S(17), FALSE);
}

static void Refresh() {                  // redraw without touching anything being typed
    SetWindowTextW(g_schedBtn, g_sched ? L"Off between, schedule is on" : L"Off between, schedule is off");
    SetWindowTextW(g_callBtn, g_callOn ? L"Discord call color is on" : L"Discord call color is off");
    RedrawWindow(g_wnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

static void SyncTimes() {
    wchar_t t[16];
    FormatTime(t, g_from);
    SetWindowTextW(g_fromEdit, t);
    FormatTime(t, g_to);
    SetWindowTextW(g_toEdit, t);
    g_badTime = 0;
}

static void ShowHex(HWND edit, COLORREF c) {
    wchar_t now[16], t[8];
    swprintf_s(t, L"%06lX", ToHex(c));
    GetWindowTextW(edit, now, 16);
    if (wcscmp(now, t)) SetWindowTextW(edit, t);     // leaves the caret alone while typing
}

// The controls show the user's color even while the schedule has the lights off.
static void SyncControls() {
    ShowHex(g_hex, g_color);
    ShowHex(g_callEdit, g_callColor);
    g_badHex = 0;
    PickerSelect(g_picker, g_pickCall ? g_callColor : g_color);
    Refresh();
}

// The honeycomb sets the call color after its field is clicked, and the main color otherwise.
static void PickFor(bool call) {
    if (call == g_pickCall) return;
    g_pickCall = call;
    PickerSelect(g_picker, call ? g_callColor : g_color);
    InvalidateRect(g_wnd, nullptr, FALSE);
}

// The popup's outline: a rectangle, plus the pointer one pixel row at a time so its edges are exact.
static void ShapeWindow(int w, int h) {
    HRGN shape = CreateRectRgn(0, 0, w, h);
    for (int i = 0, t = S(BEAK); g_beak >= 0 && i <= t; i++) {
        HRGN row = CreateRectRgn(g_beak - (t - i), h - 1 + i, g_beak + (t - i) + 1, h + i);
        CombineRgn(shape, shape, row, RGN_OR);
        DeleteObject(row);
    }
    SetWindowRgn(g_wnd, shape, FALSE);       // the system owns it now
}

static void ShowPopup() {
    NOTIFYICONIDENTIFIER id = { sizeof id };
    id.hWnd = g_wnd;
    id.uID = 1;
    RECT ic, bar = {}, both;
    bool found = SUCCEEDED(Shell_NotifyIconGetRect(&id, &ic));
    if (!found) {
        POINT p; GetCursorPos(&p);
        ic = { p.x, p.y, p.x, p.y };
    }
    HMONITOR mon = MonitorFromRect(&ic, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoW(mon, &mi);
    SetWindowPos(g_wnd, nullptr, mi.rcWork.left, mi.rcWork.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    Layout(GetDpiForWindow(g_wnd));
    int w = S(W), h = S(H), pad = S(10), beak = S(BEAK), mid = (ic.left + ic.right) / 2;
    int x = min(max(mid - w / 2, mi.rcWork.left + pad), mi.rcWork.right - w - pad);
    int y = min(max(ic.top - h - pad, mi.rcWork.top + pad), mi.rcWork.bottom - h - pad);
    // With the taskbar along the bottom, join the popup to the icon.
    g_beak = -1;
    GetWindowRect(FindWindowW(L"Shell_TrayWnd", nullptr), &bar);
    if (found && bar.right - bar.left > bar.bottom - bar.top && bar.top > (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2) {
        // The tip stops just above the squid. An icon in the overflow box disappears when that
        // closes, so there the tip rests on the taskbar instead.
        int tip = IntersectRect(&both, &ic, &bar)
            ? (ic.top + ic.bottom - GetSystemMetricsForDpi(SM_CYSMICON, g_dpi)) / 2 - S(1) : bar.top;
        y = max(tip - beak - h + 1, mi.rcWork.top);
        g_beak = min(max(mid - x, beak + S(8)), w - beak - S(8));
    }
    SyncTimes();
    g_pickCall = false;
    SyncControls();
    ShapeWindow(w, h);
    h += g_beak < 0 ? 0 : beak;
#ifdef PHOTOPHORE_TEST                       // don't take the keyboard from whoever is typing
    SetWindowPos(g_wnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW | SWP_NOACTIVATE);
#else
    SetWindowPos(g_wnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(g_wnd);
    SetFocus(g_hex);
    SendMessageW(g_hex, EM_SETSEL, 0, -1);
#endif
}

static void HidePopup() {
    if (!IsWindowVisible(g_wnd)) return;
    ShowWindow(g_wnd, SW_HIDE);
    g_hiddenAt = GetTickCount64();
}

static void SetColor(COLORREF c) {
    // Picked during the off window, it shows right away and is also the color used once that ends.
    g_picked = g_inWindow;
    g_color = c;
    PutSetting(L"Color", ToHex(c));
    Apply();
    UpdateTray(NIM_MODIFY);
    SyncControls();
}

// Works out whether the off window is in force and sets one timer for its next edge.
// Returns true if that changed the lights.
static bool UpdateSchedule() {
    COLORREF was = Now();
    SYSTEMTIME local;
    FILETIME f;
    GetLocalTime(&local);
    GetSystemTimeAsFileTime(&f);
    ULONGLONG now = (ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime;
    bool in = g_sched && InWindow(local.wHour * 60 + local.wMinute, g_from, g_to);
    // The next window turns the lights off again, even if the PC slept in between.
    if (!in || !g_inWindow || now >= g_windowEnd) g_picked = false;
    g_inWindow = in;
    KillTimer(g_wnd, TIMER_SCHED);
    if (g_sched && g_from != g_to) {
        ULONGLONG next = NextAt(local, in ? g_to : g_from, now);
        if (in) g_windowEnd = next;
        SetTimer(g_wnd, TIMER_SCHED, (UINT)((next - now) / 10000) + 1000, nullptr);     // a touch late, never early
    }
    bool changed = was != Now();
    if (changed) Apply();
    UpdateTray(NIM_MODIFY);
    Refresh();
    return changed;
}

static void ToggleSchedule() {
    g_sched = !g_sched;
    PutSetting(L"Schedule", g_sched);
    UpdateSchedule();
}

// Enter reports unreadable text; leaving the field just puts the old time back.
static void CommitTime(int id, bool enter) {
    HWND h = id == ID_FROM ? g_fromEdit : g_toEdit;
    int& saved = id == ID_FROM ? g_from : g_to;
    int m = saved;
    wchar_t t[16];
    GetWindowTextW(h, t, 16);
    if (!ParseTime(t, m) && enter) {
        g_badTime = id;
        InvalidateRect(g_wnd, nullptr, FALSE);
        return;
    }
    bool changed = m != saved;
    saved = m;
    SyncTimes();
    if (enter) SendMessageW(h, EM_SETSEL, 0, -1);
    if (changed) {
        PutSetting(id == ID_FROM ? L"OffFrom" : L"OffTo", m);
        UpdateSchedule();
    }
}

static void UpdateCall() {
    bool in = g_callOn && DiscordInCall();
    if (in == g_inCall) return;
    COLORREF was = Now();
    g_inCall = in;
    if (Now() != was) Apply();
    UpdateTray(NIM_MODIFY);
    Refresh();
}

static void ToggleCall() {
    g_callOn = !g_callOn;
    PutSetting(L"CallOn", g_callOn);
    WatchCalls(g_callOn);
    UpdateCall();
    Refresh();
}

static void SetCallColor(COLORREF c) {
    bool changed = c != g_callColor;
    g_callColor = c;
    PutSetting(L"CallColor", ToHex(c));
    if (changed && ShowingCall()) { Apply(); UpdateTray(NIM_MODIFY); }
    SyncControls();
}

enum Commit { TYPING, LEAVING, ENTER };

// Colors apply as soon as six digits are in. The three-digit form waits for Enter or for
// leaving the field, since it could be the start of a longer one.
static void CommitColor(int id, Commit when) {
    bool call = id == ID_CALLHEX;
    HWND edit = call ? g_callEdit : g_hex;
    COLORREF was = call ? g_callColor : g_color, c = was;
    wchar_t t[16];
    int len = GetWindowTextW(edit, t, 16);
    bool ok = ParseHex(t, c);
    if (when == TYPING) {
        if (ok && len > 6) { ShowHex(edit, c); return; }     // pasted with a #; comes back here as six digits
        if (len != 6) return;
    }
    if (!ok && when == ENTER) {
        g_badHex = id;
        InvalidateRect(g_wnd, nullptr, FALSE);
        return;
    }
    if (ok && (c != was || when == ENTER)) { if (call) SetCallColor(c); else SetColor(c); }
    else if (when == LEAVING) ShowHex(edit, was);
    if (when == ENTER) SendMessageW(edit, EM_SETSEL, 0, -1);
}

static void Menu(int x, int y) {
    HMENU m = CreatePopupMenu(), d = CreatePopupMenu();
    const wchar_t* own[] = { L"ASUS Aura motherboard", L"Corsair Lighting Node CORE", L"Corsair Vengeance RGB Pro memory" };
    for (int i = 0; i < 3; i++) if (g_builtIn[i]) AppendMenuW(d, MF_STRING | MF_GRAYED, 0, own[i]);
    for (auto& f : g_found) for (const wchar_t* n = f.list; *n; n += wcslen(n) + 1) AppendMenuW(d, MF_STRING | MF_GRAYED, 0, n);
    if (!GetMenuItemCount(d)) AppendMenuW(d, MF_STRING | MF_GRAYED, 0, g_busy[LANE_HELPER] ? L"Looking…" : g_haveResult ? L"None" : L"Not checked yet");
    if (NeedsPawnIO()) AppendMenuW(d, MF_STRING | MF_GRAYED, 0, L"Memory and some motherboards need the PawnIO driver");
    AppendMenuW(m, MF_STRING, ID_OPEN, L"Set color…");
    AppendMenuW(m, MF_STRING, ID_REAPPLY, L"Find lights and reapply");
    AppendMenuW(m, MF_POPUP, (UINT_PTR)d, L"Lights found");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), ID_AUTOSTART, L"Start with Windows");
    AppendMenuW(m, MF_STRING, ID_EXIT, L"Exit");
    SetMenuDefaultItem(m, ID_OPEN, FALSE);
    SetForegroundWindow(g_wnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, x, y, 0, g_wnd, nullptr);
    PostMessageW(g_wnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

static LRESULT CALLBACK EditProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_SETFOCUS || m == WM_KILLFOCUS) InvalidateRect(g_wnd, nullptr, FALSE);
    if (h == g_hex || h == g_callEdit) {
        if (m == WM_CHAR && w >= L' ' && !iswxdigit((wint_t)w)) return 0;
        if (m == WM_PASTE) {                 // leave room for a pasted "#"
            SendMessageW(h, EM_SETLIMITTEXT, 9, 0);
            CallWindowProcW(g_editProc, h, m, w, l);
            SendMessageW(h, EM_SETLIMITTEXT, 6, 0);
            return 0;
        }
    }
    return CallWindowProcW(g_editProc, h, m, w, l);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == g_taskbarCreated && m) { UpdateTray(NIM_ADD); return 0; }       // Explorer restarted
    switch (m) {
    case WM_TRAY:
        switch (LOWORD(l)) {
        case NIN_SELECT: case NIN_KEYSELECT:
            // Clicking the icon while open first deactivates (hides) us; don't bounce back.
            if (GetTickCount64() - g_hiddenAt > 250) ShowPopup();
            return 0;
        case WM_CONTEXTMENU: Menu(GET_X_LPARAM(w), GET_Y_LPARAM(w)); return 0;
        }
        return 0;
    case WM_SHOWPOPUP: ShowPopup(); return 0;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDCANCEL: SyncTimes(); SyncControls(); HidePopup(); return 0;
        case ID_OPEN: ShowPopup(); return 0;
        case ID_REAPPLY: g_rescan = g_force = true; Apply(); return 0;
        case ID_AUTOSTART: SetAutostart(!AutostartEnabled()); return 0;
        case ID_EXIT: DestroyWindow(h); return 0;
        case ID_PICKER:
            if (HIWORD(w) == PN_PICKED) { if (g_pickCall) SetCallColor(PickerValue()); else SetColor(PickerValue()); }
            else InvalidateRect(h, nullptr, FALSE);       // hover changed: refresh the status line
            return 0;
        case ID_SCHED: ToggleSchedule(); return 0;
        case ID_FROM: case ID_TO:
            if (HIWORD(w) == EN_SETFOCUS) { PickFor(false); PostMessageW((HWND)l, EM_SETSEL, 0, -1); }
            if (HIWORD(w) == EN_KILLFOCUS) CommitTime(LOWORD(w), false);
            if (HIWORD(w) == EN_CHANGE && g_badTime) { g_badTime = 0; InvalidateRect(h, nullptr, FALSE); }
            return 0;
        case ID_CALL: ToggleCall(); return 0;
        case ID_HEX: case ID_CALLHEX: {
            int id = LOWORD(w);
            if (HIWORD(w) == EN_SETFOCUS) { PickFor(id == ID_CALLHEX); PostMessageW((HWND)l, EM_SETSEL, 0, -1); }
            if (HIWORD(w) == EN_KILLFOCUS) CommitColor(id, LEAVING);
            if (HIWORD(w) == EN_CHANGE) {
                if (g_badHex) { g_badHex = 0; InvalidateRect(h, nullptr, FALSE); }
                CommitColor(id, TYPING);
            }
            return 0;
        }
        }
        return 0;
    case WM_APPLIED: {
        ApplyResult* r = (ApplyResult*)l;
        int lane = r->lane;
        const int parts = r->parts;
        if (lane == LANE_HELPER) {
            g_err[3] = r->err[3];
            g_appliedAt = GetTickCount64();
            if (g_stays) CloseHandle(g_stays);
            g_stays = r->stays;
        } else {
            if (parts & (PART_USB | PART_SAVE)) { g_err[0] = r->err[0]; g_builtIn[0] = r->builtIn[0]; }
            if (parts & PART_USB) { g_err[1] = r->err[1]; g_builtIn[1] = r->builtIn[1]; }
            if (parts & PART_ADMIN) { g_err[2] = r->err[2]; g_builtIn[2] = r->builtIn[2]; }
            g_signalRgb = r->signalRgb;
            g_haveResult = true;
        }
        if (lane == LANE_HELPER || (parts & PART_ADMIN)) g_found[lane] = r->found;
        delete r;
        g_busy[lane] = 0;
        if (g_again[lane]) { int next = g_again[lane]; g_again[lane] = 0; StartLane(lane, next); }
        else UpdateTray(NIM_MODIFY);
        // The motherboard keeps its color without power, in memory that wears. Save there only once
        // a color has settled, and never one for a call.
        if (lane == LANE_BUILTIN && !g_busy[lane] && g_builtIn[0] && !g_err[0] && !ShowingCall() && Unsaved(Now()))
            SetTimer(h, TIMER_SAVE, SAVE_MS, nullptr);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE) HidePopup();
        return 0;
    case WM_POWERBROADCAST:
        // Controllers lose power in sleep, so set them again once USB has settled.
        if (w == PBT_APMRESUMEAUTOMATIC) { g_reapply = PART_USB | PART_ADMIN; SetTimer(h, TIMER_REAPPLY, 4000, nullptr); }
        return TRUE;
    case WM_DEVICECHANGE:
        if (w == DBT_DEVICEARRIVAL && l && ((DEV_BROADCAST_HDR*)l)->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE) {
            const wchar_t* n = ((DEV_BROADCAST_DEVICEINTERFACE_W*)l)->dbcc_name;
            bool own = StrStrIW(n, L"VID_0B05&PID_19AF") || StrStrIW(n, L"VID_1B1C&PID_0C1A");
            // Setting a color makes some devices reconnect, which mustn't set it again.
            if (own || (!g_busy[LANE_HELPER] && GetTickCount64() - g_appliedAt > 5000)) {
                g_reapply |= PART_USB;
                SetTimer(h, TIMER_REAPPLY, 1500, nullptr);
            }
        }
        return TRUE;
    case WM_SETTINGCHANGE:
        if (l && !wcscmp((const wchar_t*)l, L"ImmersiveColorSet")) UpdateTray(NIM_MODIFY);
        return 0;
    case WM_DISPLAYCHANGE: UpdateTray(NIM_MODIFY); return 0;
    case WM_TIMER:
        KillTimer(h, w);
        if (w == TIMER_CALL) { UpdateCall(); return 0; }
        if (w == TIMER_SAVE) { if (Unsaved(Now())) StartLane(LANE_BUILTIN, PART_SAVE); return 0; }
        if (w == TIMER_REAPPLY) g_rescan = true;
        if (!UpdateSchedule() && w == TIMER_REAPPLY) Apply(g_reapply);
        if (w == TIMER_REAPPLY) g_reapply = 0;
        return 0;
    case WM_TIMECHANGE: UpdateSchedule(); return 0;          // clock or time zone changed
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)w, ((HWND)l == g_callEdit ? !g_callOn : (HWND)l != g_hex && !g_sched) ? TEXT_LO : TEXT_HI);
        SetBkColor((HDC)w, FIELD);
        return (LRESULT)g_fieldBrush;
    case WM_DRAWITEM: DrawCheckbox((DRAWITEMSTRUCT*)l); return TRUE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        Paint(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE:
        if (w == 1) DestroyWindow(h); else HidePopup();     // 1 = sent by the installer
        return 0;
    case WM_DESTROY: {
        NOTIFYICONDATAW n = { sizeof n };
        n.hWnd = h;
        n.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &n);
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

// Enter acts on whichever control has the focus.
static bool HandleKey(const MSG& msg) {
    if (msg.message != WM_KEYDOWN || msg.wParam != VK_RETURN) return false;
    switch (GetDlgCtrlID(msg.hwnd)) {
    case ID_HEX: case ID_CALLHEX: CommitColor(GetDlgCtrlID(msg.hwnd), ENTER); return true;
    case ID_SCHED: ToggleSchedule(); return true;
    case ID_FROM: CommitTime(ID_FROM, true); return true;
    case ID_TO: CommitTime(ID_TO, true); return true;
    case ID_CALL: ToggleCall(); return true;
    }
    return false;
}

static int RunTray(bool firstRun, bool quiet) {
    HANDLE once = CreateMutexW(nullptr, FALSE, L"Local\\Photophore.Tray");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND w = FindWindowW(APP_NAME, nullptr);
        if (w && !quiet) {
            DWORD pid;
            GetWindowThreadProcessId(w, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(w, WM_SHOWPOPUP, 0, 0);
        }
        CloseHandle(once);
        return 0;
    }
    if (firstRun) SetAutostart(true);
    bool configured = GetSetting(L"Color", 0xFFFFFFFF) != 0xFFFFFFFF;
    g_color = FromHex(GetSetting(L"Color", 0));
    if (configured && !GetSetting(L"On", 1)) {           // older versions kept on/off separately
        g_color = RGB(0, 0, 0);
        PutSetting(L"Color", 0);
    }
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kKey, L"On");
    g_sched = GetSetting(L"Schedule", 0) != 0;
    g_from = GetSetting(L"OffFrom", 20 * 60) % 1440;
    g_to = GetSetting(L"OffTo", 11 * 60) % 1440;
    g_callOn = GetSetting(L"CallOn", 0) != 0;
    g_callColor = FromHex(GetSetting(L"CallColor", 0x5865F2));       // Discord's own blue
    WatchCalls(g_callOn);
    g_inCall = g_callOn && DiscordInCall();
    g_fieldBrush = CreateSolidBrush(FIELD);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_inst;
    wc.hIcon = LoadIconW(g_inst, MAKEINTRESOURCEW(IDI_APP));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = APP_NAME;
    RegisterClassW(&wc);
    g_wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, APP_NAME, APP_NAME, WS_POPUP | WS_CLIPCHILDREN,
                            0, 0, W, H, nullptr, nullptr, g_inst, nullptr);
    if (!g_wnd) return (int)GetLastError();
    auto child = [](const wchar_t* cls, DWORD style, int id) {
        return CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 0, 0,
                               g_wnd, (HMENU)(INT_PTR)id, g_inst, nullptr);
    };
    g_hex = child(L"EDIT", ES_AUTOHSCROLL | ES_UPPERCASE, ID_HEX);
    SendMessageW(g_hex, EM_SETLIMITTEXT, 6, 0);
    g_editProc = (WNDPROC)SetWindowLongPtrW(g_hex, GWLP_WNDPROC, (LONG_PTR)EditProc);
    RegisterPicker(g_inst, BG);
    g_picker = child(PICKER_CLASS, 0, ID_PICKER);
    SetWindowTextW(g_picker, L"Color picker");
    g_schedBtn = child(L"BUTTON", BS_OWNERDRAW, ID_SCHED);
    for (int id : { ID_FROM, ID_TO }) {
        HWND e = child(L"EDIT", ES_AUTOHSCROLL | ES_UPPERCASE | ES_CENTER, id);
        SendMessageW(e, EM_SETLIMITTEXT, 10, 0);
        SetWindowLongPtrW(e, GWLP_WNDPROC, (LONG_PTR)EditProc);
        (id == ID_FROM ? g_fromEdit : g_toEdit) = e;
    }
    g_callBtn = child(L"BUTTON", BS_OWNERDRAW, ID_CALL);
    g_callEdit = child(L"EDIT", ES_AUTOHSCROLL | ES_UPPERCASE, ID_CALLHEX);
    SendMessageW(g_callEdit, EM_SETLIMITTEXT, 6, 0);
    SetWindowLongPtrW(g_callEdit, GWLP_WNDPROC, (LONG_PTR)EditProc);
    SyncTimes();
    SyncControls();

    Layout(GetDpiForWindow(g_wnd));

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    DEV_BROADCAST_DEVICEINTERFACE_W f = { sizeof f, DBT_DEVTYP_DEVICEINTERFACE };
    f.dbcc_classguid = { 0x4D1E55B2, 0xF16F, 0x11CF, { 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };
    RegisterDeviceNotificationW(g_wnd, &f, DEVICE_NOTIFY_WINDOW_HANDLE);

    UpdateTray(NIM_ADD);
    if (!UpdateSchedule() && configured) Apply();                 // never touch lights before the user has chosen
    if (!quiet) ShowPopup();

    for (;;) {
        // Asleep here until there is a message, Windows reports a change in microphone use, or
        // a helper that was keeping lights on is gone.
        HANDLE mic = CallEvent(), wait[2];
        DWORD n = 0;
        if (mic) wait[n++] = mic;
        if (g_stays) wait[n++] = g_stays;
        DWORD woke = MsgWaitForMultipleObjectsEx(n, wait, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (g_stays && woke == WAIT_OBJECT_0 + n - 1) {
            CloseHandle(g_stays);
            g_stays = nullptr;
            if (!g_busy[LANE_HELPER]) StartLane(LANE_HELPER, PART_USB);     // otherwise that job is replacing it
            continue;
        }
        // Wait a moment, so changing channels or a brief microphone check doesn't flash the lights.
        if (mic && woke == WAIT_OBJECT_0) { RearmCallWatch(); SetTimer(g_wnd, TIMER_CALL, 1500, nullptr); }
        for (MSG msg; PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ) {
            if (msg.message == WM_QUIT) return 0;
            if (!HandleKey(msg) && !IsDialogMessageW(g_wnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
    }
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, wchar_t*, int) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);      // libraries come from Windows only
    g_inst = inst;
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);
    auto is = [](const wchar_t* a) { return __argc > 1 && _wcsicmp(__wargv[1], a) == 0; };
    if (is(L"--ram-service"))        return RamServiceMain();
    if (is(L"--install"))            return Install();
    if (is(L"--install-elevated"))   return InstallElevated();
    if (is(L"--uninstall"))          return Uninstall();
    if (is(L"--uninstall-elevated")) return UninstallElevated();
    if (__argc > 1 && !is(L"--first-run") && !is(L"--tray")) return ERROR_INVALID_PARAMETER;
    return RunTray(is(L"--first-run"), is(L"--tray"));
}
