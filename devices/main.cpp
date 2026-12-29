// SPDX-License-Identifier: GPL-2.0-or-later
// Photophore's device helper: finds lights with OpenRGB's drivers and sets them all
// to one color. Photophore starts it when a color needs setting. It leaves again a
// few seconds later, unless a device only stays lit while the PC keeps talking to it.
//
//   PhotophoreDevices --follow           read "RRGGBB" lines from stdin until it closes
//   PhotophoreDevices --once RRGGBB
//   PhotophoreDevices --service RRGGBB   admin-only devices, for the PhotophoreRam service
//   PhotophoreDevices --list             find devices without setting a color
//   --skip NAME                          leave out this driver, or with a * at the end, all that start with it
//   --only NAME                          run no drivers but this one (repeat for more)
//   --force                              write to devices that save their color even if they already have it
//
// Add --verbose for the drivers' log on stderr. Prints "TRY<tab>driver" before running
// each driver and an empty one when none is running, so that Photophore knows which to
// leave out however this process ends. "UNSURE" says that it was some other driver's thread
// that failed. One "DEVICE<tab>state<tab>name<tab>driver" line per light, then "DONE" after
// each color.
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
#include <signal.h>

#define IDLE_SECONDS 20
#define SETTLE_MS    1500
#define STUCK_SECONDS 10
#define APPLY_SECONDS 30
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
// being set. This process then ends, and Photophore starts it again without that driver.
static std::mutex g_nameLock;
static std::string g_running;                                   // driver at work, or empty
static std::map<RGBController*, std::string> g_driver;          // which one found each device
static DWORD g_mainThread, g_detectThread;
static std::atomic<bool> g_detecting{ false };

static void Running(const std::string& driver) {
    { std::lock_guard<std::mutex> l(g_nameLock); g_running = driver; }
    printf("TRY\t%s\n", Plain(driver).c_str());
    fflush(stdout);
}
static std::string RunningNow() {
    std::lock_guard<std::mutex> l(g_nameLock);
    return g_running;
}
// Called by the detection thread just before each driver looks for its devices, and for each one found.
static void OnDetection(void*, unsigned reason) {
    g_detectThread = GetCurrentThreadId();
    std::string name = DetectionManager::get()->GetDetectionString();
    if (reason == DETECTIONMANAGER_UPDATE_REASON_DETECTION_PROGRESS_CHANGED && name != RunningNow()) Running(name);
    if (reason == DETECTIONMANAGER_UPDATE_REASON_RGBCONTROLLER_REGISTERED) {
        std::vector<RGBController*>& all = DetectionManager::get()->GetRGBControllers();
        std::lock_guard<std::mutex> l(g_nameLock);
        if (!all.empty()) g_driver[all.back()] = name;
    }
}
// May run on a thread that has just crashed, so it takes no locks and no memory.
void GiveUp() {
    const DWORD me = GetCurrentThreadId();
    if (g_detecting && me != g_mainThread && me != g_detectThread) {
        DWORD n;
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), "\nUNSURE\n", 8, &n, nullptr);
    }
    TerminateProcess(GetCurrentProcess(), ERROR_PROCESS_ABORTED);
}
static LONG WINAPI OnCrash(EXCEPTION_POINTERS*) { GiveUp(); return EXCEPTION_CONTINUE_SEARCH; }

// Ends the process if a driver takes too long to set a color. One-shot; nothing runs in between.
static void ApplyDeadline(bool on) {
    static PTP_TIMER t = CreateThreadpoolTimer([](PTP_CALLBACK_INSTANCE, void*, PTP_TIMER) { GiveUp(); }, nullptr, nullptr);
    LARGE_INTEGER due;
    due.QuadPart = -10000000LL * APPLY_SECONDS;
    FILETIME f = { due.LowPart, (DWORD)due.HighPart };
    if (t) SetThreadpoolTimer(t, on ? &f : nullptr, 0, 0);
}

static std::vector<RGBController*>& Detect() {
    g_mainThread = GetCurrentThreadId();
    SetUnhandledExceptionFilter(OnCrash);
    signal(SIGABRT, [](int) { GiveUp(); });                     // C++ exceptions, on any thread
    DetectionManager* dm = DetectionManager::get();
    dm->RegisterDetectionCallback(OnDetection, nullptr);
    // Reaching the memory bus isn't any one driver's work, but it can be left out too.
    for (auto& d : g_disabled) {
        if (d == "Detecting I2C interfaces") dm->i2c_bus_detectors.clear();
        if (d == "Reading DRAM SPD Information") dm->i2c_dram_device_detectors.clear();
    }
    g_detecting = true;
    dm->BeginDetection();
    std::string last;
    for (int stuck = 0; dm->detection_in_progress; Sleep(20)) {
        std::string now = RunningNow();
        if (now != last) { last = now; stuck = 0; }
        else if (++stuck > (STUCK_SECONDS + g_listed * LISTED_SECONDS) * 50) GiveUp();
    }
    dm->WaitForDetection();
    g_detecting = false;
    Running("");
    return dm->GetRGBControllers();
}

static bool g_needsHost, g_force;

// Devices that save each color to their own memory keep it without power, so there's no need to
// wear that memory by writing the same color at every sign-in. This remembers what each one has.
static HKEY SavedKey() {
    static HKEY k = [] {
        HKEY h = nullptr;
        if (g_service) RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\PhotophoreDevices\\Saved", 0, nullptr, REG_OPTION_VOLATILE, KEY_READ | KEY_WRITE, nullptr, &h, nullptr);
        else RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Photophore\\Saved", 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &h, nullptr);
        return h;
    }();
    return k;
}
static std::string SavedName(RGBController* c) { return c->GetName() + "|" + c->GetSerial() + "|" + c->GetLocation(); }
static bool AlreadySaved(RGBController* c, DWORD rgb) {
    DWORD v = 0, cb = sizeof v;
    return RegGetValueA(SavedKey(), nullptr, SavedName(c).c_str(), RRF_RT_REG_DWORD, nullptr, &v, &cb) == ERROR_SUCCESS && v == rgb;
}
static void NoteSaved(RGBController* c, DWORD rgb) {
    RegSetValueExA(SavedKey(), SavedName(c).c_str(), 0, REG_DWORD, (const BYTE*)&rgb, sizeof rgb);
}

// While a color is still being chosen, devices that save every change to their own memory
// wait until it settles. Returns true if any are waiting.
static bool Apply(std::vector<RGBController*>& list, unsigned rgb, bool settled) {
    bool waiting = false;
    static std::set<RGBController*> seen;
    static std::map<RGBController*, unsigned> has;              // what the saving ones were last given
    for (auto* c : list) {
        std::string driver;
        { std::lock_guard<std::mutex> l(g_nameLock); driver = g_driver.count(c) ? g_driver[c] : c->GetName(); }
        const Steady plan = PlanSteady(c);
        const bool saves = plan.saves, first = seen.insert(c).second;
        bool skip = false;
        if (saves) {
            skip = has.count(c) ? has[c] == rgb : !g_force && AlreadySaved(c, rgb);
            if (!skip && !settled) { waiting = true; skip = true; }
        }
        Steady s = plan;
        if (!skip) {
            Running(driver);
            ApplyDeadline(true);
            s = SetSteady(c, (unsigned char)(rgb >> 16), (unsigned char)(rgb >> 8), (unsigned char)rgb);
            ApplyDeadline(false);
            if (saves && s.ok) { NoteSaved(c, rgb); has[c] = rgb; }
        }
        g_needsHost |= s.needsHost;
        if (first) printf("DEVICE\t%s\t%s\t%s\n", !s.ok ? "unsupported" : s.needsHost ? "hosted" : "ok", Plain(c->GetName()).c_str(), Plain(driver).c_str());
    }
    Running("");
    return waiting;
}
static void Done() { printf("DONE\n"); fflush(stdout); }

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
    bool waiting = false;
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
        if (ParseHex(line, color)) { waiting = Apply(list, color, false); Done(); if (list.empty()) break; }
        else if (waiting) waiting = Apply(list, color, true);
    }
    if (g_needsHost) DetectionManager::get()->Cleanup();            // these can't hold a color alone: hand them back properly
    return 0;
}

int main(int argc, char** argv) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);     // libraries come from Windows only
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
        else if (a == "--only" && i + 1 < argc) g_only.push_back(argv[++i]);
        else if (a == "--force") g_force = true;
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
        Apply(list, rgb, true);
        Done();
        if (!list.empty()) Sleep(1000);                 // some drivers send from a thread of their own
    }
    Leave(0);
}
