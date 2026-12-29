// SPDX-License-Identifier: GPL-2.0-or-later
#include "lights.h"
#include <cfgmgr32.h>
#include <winioctl.h>
#include <hidsdi.h>
#include <sddl.h>
#include <string.h>
#include "resource.h"

// ---------------------------------------------------------------- utilities

namespace {

struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE x) : h(x == INVALID_HANDLE_VALUE ? nullptr : x) {}
    ~Handle() { if (h) CloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    explicit operator bool() const { return h != nullptr; }
};

// Cross-application lock. These names are the de-facto standard shared by
// iCUE, HWiNFO, OpenRGB, SignalRGB, AIDA64 etc., so we never interleave with them.
struct BusLock {
    HANDLE m = nullptr;
    bool held = false;
    BusLock(const wchar_t* name, DWORD timeoutMs) {
        // Everyone may wait on it, so we can't lock other tools out by creating it first.
        SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, FALSE };
        ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;0x00100001;;;WD)", SDDL_REVISION_1,
            &sa.lpSecurityDescriptor, nullptr);
        m = OpenMutexW(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name);
        if (!m) m = CreateMutexExW(sa.lpSecurityDescriptor ? &sa : nullptr, name, 0,
                                   SYNCHRONIZE | MUTEX_MODIFY_STATE);
        if (sa.lpSecurityDescriptor) LocalFree(sa.lpSecurityDescriptor);
        if (m) {
            DWORD w = WaitForSingleObject(m, timeoutMs);
            held = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED);
        }
    }
    ~BusLock() { if (held) ReleaseMutex(m); if (m) CloseHandle(m); }
};

BYTE Crc8(const BYTE* p, size_t n) {           // poly 0x07, init 0
    BYTE c = 0;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) c = (BYTE)((c & 0x80) ? (c << 1) ^ 0x07 : c << 1);
    }
    return c;
}

// ---------------------------------------------------------------- HID

const GUID kHidGuid = { 0x4D1E55B2, 0xF16F, 0x11CF, { 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } };

class Hid {
public:
    ~Hid() { if (dev_) CloseHandle(dev_); if (ev_) CloseHandle(ev_); }

    // `match` is a lower-case fragment of the device path, e.g. L"vid_1b1c&pid_0c1a".
    DWORD Open(const wchar_t* match) {
        ULONG len = 0;
        if (CM_Get_Device_Interface_List_SizeW(&len, (LPGUID)&kHidGuid, nullptr,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || len < 2)
            return ERROR_DEVICE_NOT_CONNECTED;
        wchar_t* list = (wchar_t*)LocalAlloc(LPTR, len * sizeof(wchar_t));
        if (!list) return ERROR_OUTOFMEMORY;
        DWORD err = ERROR_DEVICE_NOT_CONNECTED;
        if (CM_Get_Device_Interface_ListW((LPGUID)&kHidGuid, nullptr, list, len,
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS) {
            for (wchar_t* p = list; *p; p += wcslen(p) + 1) {
                CharLowerW(p);
                if (!wcsstr(p, match)) continue;
                HANDLE h = CreateFileW(p, GENERIC_READ | GENERIC_WRITE,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                    FILE_FLAG_OVERLAPPED, nullptr);
                if (h == INVALID_HANDLE_VALUE) { err = GetLastError(); continue; }
                PHIDP_PREPARSED_DATA pp;
                HIDP_CAPS caps = {};
                if (HidD_GetPreparsedData(h, &pp)) { HidP_GetCaps(pp, &caps); HidD_FreePreparsedData(pp); }
                outLen = caps.OutputReportByteLength;
                inLen = caps.InputReportByteLength;
                if (outLen < 65 || outLen > sizeof buf_ || inLen == 0 || inLen > sizeof buf_) {
                    CloseHandle(h); err = ERROR_BAD_DEVICE; continue;
                }
                dev_ = h;
                ev_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                err = ev_ ? ERROR_SUCCESS : GetLastError();
                break;
            }
        }
        LocalFree(list);
        return err;
    }

    bool Write(const BYTE* data, size_t n) {
        if (error) return false;
        memset(buf_, 0, sizeof buf_);
        memcpy(buf_, data, n);
        if (Io(true, outLen, 1000) == 0 && !error) error = ERROR_IO_DEVICE;
        return !error;
    }
    template <size_t N> bool Write(const BYTE (&d)[N]) { return Write(d, N); }

    // Returns bytes read; 0 on timeout (which is not treated as an error).
    DWORD Read(BYTE* out, size_t cap, DWORD timeoutMs) {
        if (error) return 0;
        memset(buf_, 0, sizeof buf_);
        DWORD n = Io(false, inLen, timeoutMs);
        memcpy(out, buf_, cap < sizeof buf_ ? cap : sizeof buf_);
        return n;
    }
    void Drain() { HidD_FlushQueue(dev_); }

    USHORT outLen = 0, inLen = 0;
    DWORD error = ERROR_SUCCESS;       // sticky: first hard failure wins

private:
    DWORD Io(bool write, DWORD len, DWORD timeoutMs) {
        OVERLAPPED ov = {};
        ov.hEvent = ev_;
        ResetEvent(ev_);
        BOOL ok = write ? WriteFile(dev_, buf_, len, nullptr, &ov)
                        : ReadFile(dev_, buf_, len, nullptr, &ov);
        DWORD n = 0;
        if (!ok && GetLastError() != ERROR_IO_PENDING) { error = GetLastError(); return 0; }
        if (WaitForSingleObject(ev_, timeoutMs) != WAIT_OBJECT_0) {
            CancelIoEx(dev_, &ov);
            GetOverlappedResult(dev_, &ov, &n, TRUE);   // buffer must be idle before reuse
            if (write && n == 0) error = ERROR_TIMEOUT;
            return n;
        }
        if (!GetOverlappedResult(dev_, &ov, &n, FALSE)) { error = GetLastError(); return 0; }
        return n;
    }
    HANDLE dev_ = nullptr, ev_ = nullptr;
    BYTE buf_[256] = {};
};

// ---------------------------------------------------------------- ASUS Aura

const wchar_t kAuraPath[] = L"vid_0b05&pid_19af&mi_02";
const int kAuraMaxChannels = 16;

struct AuraLayout {
    BYTE channel[kAuraMaxChannels];   // effect channel ids
    BYTE type[kAuraMaxChannels];      // 0x1n fixed (12V/onboard), 0x2n addressable
    int channels = 0;
    int slots = 0;                    // color slots: fixed LEDs, then one per ARGB header
    BYTE table[65] = {};
};

DWORD AuraReadLayout(Hid& d, AuraLayout& l) {
    d.Drain();
    d.Write({ 0xEC, 0xB0 });
    if (!d.Read(l.table, sizeof l.table, 500) || l.table[1] != 0x30)
        return d.error ? d.error : ERROR_BAD_DEVICE;
    l.slots = l.table[31] + l.table[6];
    if (l.slots < 1 || l.slots > 16) return ERROR_BAD_CONFIGURATION;
    for (BYTE ch = 0; ch < kAuraMaxChannels; ch++) {
        BYTE r[65];
        const BYTE select[] = { 0xEC, 0x31, ch };
        d.Drain();
        d.Write(select);
        d.Write({ 0xEC, 0xB1 });
        if (!d.Read(r, sizeof r, 500) || r[1] != 0x31 || r[2] != ch || r[3] == 0) break;
        l.channel[l.channels] = ch;
        l.type[l.channels++] = r[3];
    }
    if (l.channels == 0) {            // firmware without channel info
        l.channels = l.table[6] < kAuraMaxChannels ? l.table[6] + 1 : kAuraMaxChannels;
        for (int i = 0; i < l.channels; i++) { l.channel[i] = (BYTE)i; l.type[i] = 0; }
    }
    return d.error;
}

// ---------------------------------------------------------------- Corsair node

const wchar_t kNodePath[] = L"vid_1b1c&pid_0c1a";
const wchar_t kNodeMutex[] = L"Global\\CorsairLinkReadWriteGuardMutex";
const BYTE kNodeLeds = 204;           // channel maximum; unused positions are ignored

bool NodeCmd(Hid& d, const BYTE* p, size_t n, BYTE* reply = nullptr) {
    BYTE r[17] = {};
    if (!d.Write(p, n)) return false;
    // Every command is acknowledged: byte 1 is 0 for OK, non-zero for rejected.
    if (d.Read(r, sizeof r, 250) == 0) { if (!d.error) d.error = ERROR_TIMEOUT; return false; }
    if (r[1] != 0) { d.error = ERROR_INVALID_DATA; return false; }
    if (reply) memcpy(reply, r, sizeof r);
    return !d.error;
}
template <size_t N> bool NodeCmd(Hid& d, const BYTE (&p)[N], BYTE* reply = nullptr) { return NodeCmd(d, p, N, reply); }

// ---------------------------------------------------------------- Vengeance RAM

const BYTE kDimms[] = { 0x59, 0x5B };
const wchar_t kSmbusMutex[] = L"Global\\Access_SMBUS.HTP.Method";

const DWORD kPawnLoad    = (DWORD)CTL_CODE(41394u, 0x821, METHOD_BUFFERED, FILE_ANY_ACCESS);
const DWORD kPawnExecute = (DWORD)CTL_CODE(41394u, 0x841, METHOD_BUFFERED, FILE_ANY_ACCESS);

// Minimal PawnIO client: load the signed i801 module, issue SMBus transfers.
class Smbus {
public:
    ~Smbus() { if (dev_) CloseHandle(dev_); }
    DWORD Open() {
        HANDLE h = CreateFileW(L"\\\\?\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return GetLastError();
        dev_ = h;
        HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_SMBUS_MODULE), RT_RCDATA);
        if (!res) return GetLastError();
        DWORD got = 0;
        if (!DeviceIoControl(dev_, kPawnLoad,
                LockResource(LoadResource(nullptr, res)), SizeofResource(nullptr, res),
                nullptr, 0, &got, nullptr))
            return GetLastError();
        return ERROR_SUCCESS;
    }
    bool WriteByte(BYTE addr, BYTE reg, BYTE val) { ULONG64 o; return Xfer(addr, 0, reg, val, o); }
    int ReadByte(BYTE addr, BYTE reg) { ULONG64 o = 0; return Xfer(addr, 1, reg, 0, o) ? (int)(o & 0xFF) : -1; }
    DWORD error = ERROR_SUCCESS;

private:
    bool Xfer(BYTE addr, BYTE read, BYTE reg, BYTE val, ULONG64& out0) {
        struct { char fn[32]; ULONG64 in[9]; } req = {};
        strcpy_s(req.fn, "ioctl_smbus_xfer");
        req.in[0] = addr; req.in[1] = read; req.in[2] = reg;
        req.in[3] = 2;                       // I2C_SMBUS_BYTE_DATA
        req.in[4] = val;
        ULONG64 out[5] = {};
        DWORD got = 0;
        if (!DeviceIoControl(dev_, kPawnExecute,
                &req, sizeof req, out, sizeof out, &got, nullptr)) {
            error = GetLastError();
            return false;
        }
        out0 = out[0];
        return true;
    }
    HANDLE dev_ = nullptr;
};

// Only ever write to something that identifies itself as Corsair RGB DRAM.
bool IsVengeancePro(Smbus& bus, BYTE addr) {
    if (bus.ReadByte(addr, 0x43) != 0x1C) return false;
    int model = bus.ReadByte(addr, 0x44);
    return model == 3 || model == 4;
}

// Each module keeps two buffers: what effect to show, and a color for each LED. The static
// effect takes its colors from the second one, not from the colors in its own settings.
enum : BYTE { RAM_EFFECT = 1, RAM_COLORS = 2 };
const int kRamLeds = 10;

bool RamRead(Smbus& bus, BYTE addr, BYTE buffer, BYTE* out, int n) {
    if (!bus.WriteByte(addr, 0x63, buffer) || !bus.WriteByte(addr, 0x21, 0)) return false;
    for (int i = 0; i < n; i++) {
        int v = bus.ReadByte(addr, 0x40);
        if (v < 0) return false;
        out[i] = (BYTE)v;
    }
    return bus.ReadByte(addr, 0x42) == Crc8(out, n);
}

DWORD RamWrite(Smbus& bus, BYTE addr, BYTE buffer, const BYTE* data, int n) {
    bool ok = bus.WriteByte(addr, 0x0B, 0) && bus.WriteByte(addr, 0x21, 0);
    for (int i = 0; ok && i < n; i++) ok = bus.WriteByte(addr, 0x20, data[i]);
    if (!ok) return bus.error;
    // The DIMM echoes a CRC of what it received; commit only on an exact match.
    if (bus.ReadByte(addr, 0x42) != Crc8(data, n)) return ERROR_CRC;
    if (!bus.WriteByte(addr, 0x82, buffer)) return bus.error;
    for (int i = 0; i < 20; i++) {
        int st = bus.ReadByte(addr, 0x30);
        if (st >= 0 && !(st & 0x08)) return ERROR_SUCCESS;
        Sleep(10);
    }
    return ERROR_TIMEOUT;
}

DWORD RamSetStatic(Smbus& bus, BYTE addr, Rgb c) {
    if (!IsVengeancePro(bus, addr)) return bus.error ? bus.error : ERROR_DEVICE_NOT_CONNECTED;
    BYTE leds[kRamLeds * 4], held[sizeof leds];
    for (int i = 0; i < kRamLeds; i++) {
        BYTE* p = leds + i * 4;
        p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 0xFF;         // brightness
    }
    // These are kept without power, so don't rewrite colors that are there already.
    if (!RamRead(bus, addr, RAM_COLORS, held, sizeof held) || memcmp(held, leds, sizeof leds)) {
        bus.error = ERROR_SUCCESS;
        if (DWORD e = RamWrite(bus, addr, RAM_COLORS, leds, sizeof leds)) return e;
        if (!RamRead(bus, addr, RAM_COLORS, held, sizeof held) || memcmp(held, leds, sizeof leds))
            return bus.error ? bus.error : ERROR_CRC;
    }
    const BYTE fx[20] = {
        0x10, 0x00, 0x01, 0x00,       // static, speed, custom colors, direction
        c.r, c.g, c.b, 0xFF,          // color 1 + brightness
        c.r, c.g, c.b, 0xFF,          // color 2 + brightness
    };
    // Always sent: it also takes the module back from a program that was streaming colors to it.
    return RamWrite(bus, addr, RAM_EFFECT, fx, sizeof fx);
}

} // namespace

// ================================================================ public API

DWORD AuraApply(Rgb c, bool persist) {
    Hid d;
    if (DWORD e = d.Open(kAuraPath)) return e;
    d.Write({ 0xEC, 0x52, 0x53, 0x00, 0x01 });          // legacy (Gen1) header protocol
    Sleep(50);
    AuraLayout l;
    if (DWORD e = AuraReadLayout(d, l)) return e;
    for (int i = 0; i < l.channels; i++) {
        const BYTE mode[] = { 0xEC, 0x35, l.channel[i], 0x00, 0x00, 0x01 };   // static
        d.Write(mode);
    }
    BYTE col[65] = { 0xEC, 0x36 };
    unsigned mask = (1u << l.slots) - 1;
    col[2] = (BYTE)(mask >> 8);
    col[3] = (BYTE)mask;
    for (int i = 0; i < l.slots; i++) {
        col[5 + i * 3] = c.r; col[6 + i * 3] = c.g; col[7 + i * 3] = c.b;
    }
    d.Write(col);
    if (persist) d.Write({ 0xEC, 0x3F, 0x55 });         // save to controller flash
    return d.error;
}

DWORD NodeApply(Rgb c) {
    BusLock lock(kNodeMutex, 2000);
    if (!lock.held) return ERROR_BUSY;
    Hid d;
    if (DWORD e = d.Open(kNodePath)) return e;
    d.Drain();
    const BYTE ch = 0;
    const BYTE reset[] = { 0, 0x37, ch };
    const BYTE begin[] = { 0, 0x34, ch };
    const BYTE hwMode[] = { 0, 0x38, ch, 0x01 };
    const BYTE bright[] = { 0, 0x39, ch, 100 };
    const BYTE effect[] = { 0, 0x35, ch, 0, kNodeLeds, 0x04 /*static*/, 0x01, 0x00, 0x00, 0x00,
                            c.r, c.g, c.b, c.r, c.g, c.b, c.r, c.g, c.b };
    const BYTE commit[] = { 0, 0x33, 0xFF };
    NodeCmd(d, reset);
    NodeCmd(d, begin);
    NodeCmd(d, hwMode);
    NodeCmd(d, effect);
    NodeCmd(d, bright);
    NodeCmd(d, commit);
    return d.error;
}

DWORD RamApply(Rgb c, bool& ours) {
    ours = false;
    BusLock lock(kSmbusMutex, 3000);
    if (!lock.held) return ERROR_BUSY;
    Smbus bus;
    if (DWORD e = bus.Open()) return e;
    // Only for exactly the two modules this was written for. OpenRGB's driver takes any other set.
    for (BYTE a = 0x58; a <= 0x5F; a++) {
        const bool expect = a == kDimms[0] || a == kDimms[1];
        bool match = false;
        for (int i = 0; i < 4 && !match; i++) {                              // a busy bus can garble a reply
            if (i) Sleep(5);
            match = IsVengeancePro(bus, a) == expect;
        }
        if (!match) return ERROR_DEVICE_NOT_CONNECTED;
    }
    ours = true;
    bus.error = ERROR_SUCCESS;
    DWORD first = ERROR_SUCCESS;
    for (BYTE a : kDimms) {
        DWORD e = RamSetStatic(bus, a, c);
        if (e) { bus.error = ERROR_SUCCESS; e = RamSetStatic(bus, a, c); }   // one retry for bus noise
        if (e && !first) first = e;
    }
    return first;
}

// ---------------------------------------------------------------- diagnostics

void AuraProbe(LogFn log) {
    Hid d;
    DWORD e = d.Open(kAuraPath);
    log("Aura open: %lu (out %u, in %u)\n", e, d.outLen, d.inLen);
    if (e) return;
    BYTE r[65];
    d.Drain();
    d.Write({ 0xEC, 0x82 });
    d.Read(r, sizeof r, 500);
    r[18] = 0;
    log("  firmware: %s\n", (char*)r + 2);
    AuraLayout l;
    e = AuraReadLayout(d, l);
    log("  layout: err %lu, ARGB headers %u, fixed LEDs %u, 12V headers %u, color slots %d\n",
        e, l.table[6], l.table[31], l.table[33], l.slots);
    for (int i = 0; i < l.channels; i++)
        log("  effect channel %u: type 0x%02X\n", l.channel[i], l.type[i]);
}

void NodeProbe(LogFn log) {
    BusLock lock(kNodeMutex, 2000);
    Hid d;
    DWORD e = d.Open(kNodePath);
    log("Node open: %lu (out %u, in %u), mutex %s\n", e, d.outLen, d.inLen, lock.held ? "held" : "NOT held");
    if (e) return;
    BYTE r[17];
    d.Drain();
    NodeCmd(d, { 0, 0x02 }, r);
    log("  firmware reply: %02X %02X %02X %02X %02X (err %lu)\n", r[0], r[1], r[2], r[3], r[4], d.error);
}

void RamProbe(LogFn log) {
    BusLock lock(kSmbusMutex, 3000);
    Smbus bus;
    DWORD e = bus.Open();
    log("SMBus open: %lu, mutex %s\n", e, lock.held ? "held" : "NOT held");
    if (e || !lock.held) return;
    for (BYTE a : kDimms) {
        bus.error = 0;
        int v = bus.ReadByte(a, 0x43), m = bus.ReadByte(a, 0x44), s = bus.ReadByte(a, 0x30);
        log("  0x%02X: vendor 0x%02X model %d status 0x%02X (err %lu)\n", a, v, m, s, bus.error);
        if (v != 0x1C) continue;
        BYTE info[32], fx[20], leds[kRamLeds * 4];
        bus.WriteByte(a, 0x61, 0);
        bus.WriteByte(a, 0x21, 0);
        for (BYTE& b : info) b = (BYTE)bus.ReadByte(a, 0x40);
        log("        id %02X%02X:%02X%02X firmware %u.%u protocol %u\n", info[1], info[0], info[3], info[2], info[9], info[8], info[28]);
        bool ok = RamRead(bus, a, RAM_EFFECT, fx, sizeof fx);
        log("        effect: mode 0x%02X color1 %02X%02X%02X/%02X color2 %02X%02X%02X/%02X %s\n",
            fx[0], fx[4], fx[5], fx[6], fx[7], fx[8], fx[9], fx[10], fx[11], ok ? "ok" : "CRC MISMATCH");
        ok = RamRead(bus, a, RAM_COLORS, leds, sizeof leds);
        log("        LEDs:");
        for (int i = 0; i < kRamLeds; i++) log(" %02X%02X%02X/%02X", leds[i * 4], leds[i * 4 + 1], leds[i * 4 + 2], leds[i * 4 + 3]);
        log(" %s\n", ok ? "ok" : "CRC MISMATCH");
    }
}
