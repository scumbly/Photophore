// SPDX-License-Identifier: GPL-2.0-or-later
// Runs each OpenRGB driver through Photophore's color code against a pretend device,
// and checks that the chosen color appears in what the driver sends. Replaces main.cpp
// and hidapi, so nothing here can reach real hardware.
//
//   PhotophoreDevicesTest count
//   PhotophoreDevicesTest run FIRST echo|silent [STRIDE | dump]
//                                one line per driver from FIRST on, or show one driver's packets
#define private public
#include "DetectionManager.h"
#undef private
#include "core.h"
#include <winsock2.h>
#include <windows.h>
#include <hidapi.h>

static const unsigned char R = 0x5B, G = 0xA7, B = 0x3D;           // unlikely to occur by chance

const std::vector<std::string>& PlainDetectors() { return DetectionManager::get()->device_detector_strings; }

struct hid_device_ { int unused; };


static std::mutex g_lock;
static std::atomic<bool> g_watch{ false };
static bool g_echo, g_dump;
static unsigned g_writes;
static bool g_seen[256];
static bool g_together;
static std::vector<unsigned char> g_last;
static int g_replies;                                   // one reply is waiting for each thing sent
static hid_device_info g_info;
static char g_path[] = "SIM";
static wchar_t g_text[] = L"Simulated";

static void Sent(const unsigned char* d, size_t n) {
    std::lock_guard<std::mutex> l(g_lock);
    g_last.assign(d, d + n);
    g_replies = 1;
    if (!g_watch) return;
    g_writes++;
    if (g_dump) { for (size_t i = 0; i < n && i < 40; i++) fprintf(stderr, "%02X ", d[i]); fprintf(stderr, "(%zu)\n", n); }
    for (size_t i = 0; i < n; i++) {
        g_seen[d[i]] = true;
        if (i + 2 < n) {
            unsigned char t[3] = { d[i], d[i + 1], d[i + 2] };
            std::sort(t, t + 3);
            g_together |= t[0] == B && t[1] == R && t[2] == G;
        }
    }
}
static int Received(unsigned char* d, size_t n, bool always = false) {
    std::unique_lock<std::mutex> l(g_lock);
    if (!g_echo || (!always && !g_replies)) { l.unlock(); Sleep(1); return 0; }
    g_replies = 0;
    memset(d, 0, n);
    memcpy(d, g_last.data(), (std::min)(n, g_last.size()));
    return (int)n;
}
static int Text(wchar_t* s, size_t n) { wcsncpy_s(s, n, g_text, _TRUNCATE); return 0; }

extern "C" {
int hid_init(void) { return 0; }
int hid_exit(void) { return 0; }
hid_device_info* hid_enumerate(unsigned short v, unsigned short p) {
    if ((v && v != g_info.vendor_id) || (p && p != g_info.product_id)) return nullptr;
    return new hid_device_info(g_info);
}
void hid_free_enumeration(hid_device_info* d) { while (d) { auto* n = d->next; delete d; d = n; } }
hid_device* hid_open(unsigned short, unsigned short, const wchar_t*) { return new hid_device_; }
hid_device* hid_open_path(const char*) { return new hid_device_; }
int hid_write(hid_device*, const unsigned char* d, size_t n) { Sent(d, n); return (int)n; }
int hid_send_feature_report(hid_device*, const unsigned char* d, size_t n) { Sent(d, n); return (int)n; }
int hid_send_output_report(hid_device*, const unsigned char* d, size_t n) { Sent(d, n); return (int)n; }
int hid_read_timeout(hid_device*, unsigned char* d, size_t n, int) { return Received(d, n); }
int hid_read(hid_device*, unsigned char* d, size_t n) { return Received(d, n); }
int hid_get_feature_report(hid_device*, unsigned char* d, size_t n) { unsigned char id = d[0]; int r = Received(d, n, true); d[0] = id; return r ? r : -1; }
int hid_get_input_report(hid_device*, unsigned char* d, size_t n) { return Received(d, n, true); }
int hid_set_nonblocking(hid_device*, int) { return 0; }
void hid_close(hid_device* d) { delete d; }
int hid_get_manufacturer_string(hid_device*, wchar_t* s, size_t n) { return Text(s, n); }
int hid_get_product_string(hid_device*, wchar_t* s, size_t n) { return Text(s, n); }
int hid_get_serial_number_string(hid_device*, wchar_t* s, size_t n) { return Text(s, n); }
int hid_get_indexed_string(hid_device*, int, wchar_t* s, size_t n) { return Text(s, n); }
hid_device_info* hid_get_device_info(hid_device*) { return &g_info; }
int hid_get_report_descriptor(hid_device*, unsigned char*, size_t) { return -1; }
const wchar_t* hid_error(hid_device*) { return g_text; }
const wchar_t* hid_read_error(hid_device*) { return g_text; }
const hid_api_version* hid_version(void) { static hid_api_version v = { 0, 15, 0 }; return &v; }
const char* hid_version_str(void) { return "0.15.0"; }
}

static const hidapi_wrapper kWrapper = { nullptr, hid_send_feature_report, hid_get_feature_report, hid_write, hid_get_input_report,
    hid_get_serial_number_string, hid_open_path, hid_enumerate, hid_free_enumeration, hid_close, hid_error };

// A pretend I2C bus: registers remember what was written.
struct FakeBus : i2c_smbus_interface {
    unsigned char reg[256][256] = {};
    s32 i2c_smbus_xfer(u8 a, char rw, u8 cmd, int size, i2c_smbus_data* d) override {
        if (rw) {
            if (!d) return g_echo ? 0 : -1;
            if (size == I2C_SMBUS_BYTE_DATA) d->byte = reg[a][cmd];
            else if (size == I2C_SMBUS_WORD_DATA) d->word = (u16)(reg[a][cmd] | reg[a][(u8)(cmd + 1)] << 8);
            else if (size == I2C_SMBUS_BYTE) d->byte = reg[a][0];
            else for (int i = 0, n = size == I2C_SMBUS_I2C_BLOCK_DATA ? d->block[0] : (d->block[0] = 32); i < n && i < 32; i++) d->block[i + 1] = reg[a][(u8)(cmd + i)];
            return g_echo ? 0 : -1;
        }
        unsigned char b[34] = { cmd };
        int n = 1;
        if (size == I2C_SMBUS_BYTE_DATA) { b[1] = d->byte; n = 2; }
        else if (size == I2C_SMBUS_WORD_DATA) { b[1] = (u8)d->word; b[2] = (u8)(d->word >> 8); n = 3; }
        else if (d && (size == I2C_SMBUS_BLOCK_DATA || size == I2C_SMBUS_I2C_BLOCK_DATA)) { n = 1 + (std::min<int>)(d->block[0], 32); memcpy(b + 1, d->block + 1, n - 1); }
        for (int i = 1; i < n; i++) reg[a][(u8)(cmd + i - 1)] = b[i];
        Sent(b, n);
        return 0;
    }
    s32 i2c_xfer(u8 a, char rw, int* size, u8* d) override {
        if (rw) { for (int i = 0; i < *size; i++) d[i] = reg[a][i]; return g_echo ? 0 : -1; }
        Sent(d, *size);
        return 0;
    }
};

static std::string g_line;                              // describes the driver being run
static std::atomic<ULONGLONG> g_deadline{ 0 };
static void Finish(const char* result) { printf("%s\t%s\n", g_line.c_str(), result); fflush(stdout); }

static LONG WINAPI OnCrash(EXCEPTION_POINTERS* e) {
    char s[64];
    sprintf_s(s, "CRASH %08lX +%llX", e->ExceptionRecord->ExceptionCode,
              (ULONGLONG)e->ExceptionRecord->ExceptionAddress - (ULONGLONG)GetModuleHandleW(nullptr));
    Finish(s);
    TerminateProcess(GetCurrentProcess(), 3);
    return 0;
}

void GiveUp() { Finish("THROWN"); TerminateProcess(GetCurrentProcess(), 3); }

static void Run(const std::string& line, const std::function<DetectedControllers()>& detect) {
    g_line = line;
    g_last.clear();
    g_deadline = GetTickCount64() + 8000;
    DetectedControllers list = detect();
    if (list.empty()) { Finish("not detected"); g_deadline = 0; return; }
    std::string out;
    for (auto* c : list) {
        {
            std::lock_guard<std::mutex> l(g_lock);
            memset(g_seen, 0, sizeof g_seen);
            g_writes = 0;
            g_together = false;
        }
        g_watch = true;
        Steady s = SetSteady(c, R, G, B);
        for (int quiet = 0, t = 0; quiet < 20 && t < 80; t++, quiet++) {        // some send from a thread of their own
            unsigned before = g_writes;
            Sleep(10);
            if (g_writes != before) quiet = 0;
        }
        g_watch = false;
        std::string mode = s.mode >= 0 ? c->GetModeName(s.mode) : "";
        const char* verdict = !s.ok ? "NO MODE" : g_together ? "ok" : g_seen[R] && g_seen[G] && g_seen[B] ? "ok-split" : g_writes ? "COLOR MISSING" : "NO WRITES";
        char t[300];
        sprintf_s(t, "%s%s [%s%s, %u LEDs, %u writes]", out.empty() ? "" : "; ", verdict, mode.c_str(), s.needsHost ? ", hosted" : "", c->GetLEDCount(), g_writes);
        out += t;
        if (!s.ok) for (unsigned m = 0; m < c->GetModeCount() && m < 12; m++) out += (m ? ", " : " modes: ") + c->GetModeName(m);
    }
    Finish(out.c_str());
    g_deadline = 0;
    // Not deleted: some drivers' destructors expect real hardware timing.
}

int main(int argc, char** argv) {
    auto* dm = DetectionManager::get();
    for (auto& f : dm->dynamic_detectors) f();
    struct Entry { const HIDDeviceDetectorBlock* hid; const HIDWrappedDeviceDetectorBlock* wrapped; const I2CPCIDeviceDetectorBlock* pci; };
    std::vector<Entry> all;
    for (auto& d : dm->hid_specific_detectors) all.push_back({ &d });
    for (auto& d : dm->hid_generic_detectors) all.push_back({ &d });
    for (auto& d : dm->hid_wrapped_specific_detectors) all.push_back({ nullptr, &d });
    for (auto& d : dm->hid_wrapped_generic_detectors) all.push_back({ nullptr, &d });
    for (auto& d : dm->i2c_pci_device_detectors) all.push_back({ nullptr, nullptr, &d });
    if (argc < 4) {
        printf("%zu\n", all.size());
        fprintf(stderr, "hid %zu+%zu, wrapped %zu+%zu, i2c gpu %zu, i2c %zu, dram %zu, serial %zu, other %zu\n",
            dm->hid_specific_detectors.size(), dm->hid_generic_detectors.size(), dm->hid_wrapped_specific_detectors.size(),
            dm->hid_wrapped_generic_detectors.size(), dm->i2c_pci_device_detectors.size(), dm->i2c_device_detectors.size(),
            dm->i2c_dram_device_detectors.size(), dm->usb_serial_detectors.size(), dm->device_detectors.size());
        return 0;
    }
    g_echo = !strcmp(argv[3], "echo");
    size_t stride = argc > 4 ? atoi(argv[4]) : 1;
    if (argc > 4 && !strcmp(argv[4], "dump")) { g_dump = true; stride = 1u << 30; }
    SetUnhandledExceptionFilter(OnCrash);
    std::set_terminate([] { Finish("CRASH exception"); TerminateProcess(GetCurrentProcess(), 3); });
    std::thread([] {
        for (;; Sleep(100)) if (g_deadline && GetTickCount64() > g_deadline) { Finish("HANG"); TerminateProcess(GetCurrentProcess(), 4); }
    }).detach();

    int left = 60;                                      // drivers leave threads running, so start afresh now and then
    for (size_t i = atoi(argv[2]); i < all.size() && left--; i += stride) {
        const Entry& e = all[i];
        char id[64];
        std::string name = e.hid ? e.hid->name : e.wrapped ? e.wrapped->name : e.pci->name;
        if (e.pci) {
            sprintf_s(id, "%zu\tgpu\t%04X:%04X\t", i, e.pci->ven_id, e.pci->dev_id);
            FakeBus* bus = new FakeBus;
            bus->info = {};
            bus->info.pci_vendor = e.pci->ven_id;
            bus->info.pci_device = e.pci->dev_id;
            bus->info.pci_subsystem_vendor = e.pci->subven_id;
            bus->info.pci_subsystem_device = e.pci->subdev_id;
            Run(id + name, [&] { return e.pci->function(bus, e.pci->i2c_addr, name); });
            continue;
        }
        auto fill = [&](const auto* d) {
            g_info = {};
            g_info.path = g_path;
            g_info.vendor_id = d->vid == HID_VID_ANY ? 0x1234 : (unsigned short)d->vid;
            g_info.product_id = d->pid == HID_PID_ANY ? 0x5678 : (unsigned short)d->pid;
            g_info.interface_number = d->interface == HID_INTERFACE_ANY ? 0 : d->interface;
            g_info.usage_page = d->usage_page == HID_USAGE_PAGE_ANY ? 1 : (unsigned short)d->usage_page;
            g_info.usage = d->usage == HID_USAGE_ANY ? 1 : (unsigned short)d->usage;
            g_info.serial_number = g_info.manufacturer_string = g_info.product_string = g_text;
            g_info.bus_type = HID_API_BUS_USB;
            sprintf_s(id, "%zu\thid\t%04X:%04X\t", i, g_info.vendor_id, g_info.product_id);
        };
        if (e.hid) { fill(e.hid); Run(id + name, [&] { return e.hid->function(&g_info, name); }); }
        else { fill(e.wrapped); Run(id + name, [&] { return e.wrapped->function(kWrapper, &g_info, name); }); }
    }
    TerminateProcess(GetCurrentProcess(), 0);
}
