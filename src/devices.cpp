// SPDX-License-Identifier: GPL-2.0-or-later
#include "devices.h"
#include <initializer_list>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

void DeviceNames::Add(const char* utf8) {
    count++;
    int room = (int)(ARRAYSIZE(list) - used - 1);
    int n = room > 1 ? MultiByteToWideChar(CP_UTF8, 0, utf8, -1, list + used, room) : 0;
    if (n > 1) used += n;                                // a name that doesn't fit is only counted
    list[used] = 0;
}

void DeviceNames::Load(const wchar_t* names, size_t chars) {
    Clear();
    if (chars > ARRAYSIZE(list) - 2) chars = ARRAYSIZE(list) - 2;
    wmemcpy(list, names, chars);
    list[chars] = list[chars + 1] = 0;                   // ends properly whatever was stored
    for (const wchar_t* p = list; *p; p += wcslen(p) + 1) { count++; used = p + wcslen(p) + 1 - list; }
}

bool DeviceNames::Has(const wchar_t* name) const {
    for (const wchar_t* p = list; *p; p += wcslen(p) + 1) if (!wcscmp(p, name)) return true;
    return false;
}

namespace {

// Appends ` --option "name"` unless it's there already or doesn't fit. Names come from the helper,
// or from a key that only administrators can write.
template <size_t N> bool AddArg(wchar_t (&args)[N], const wchar_t* option, const wchar_t* name) {
    wchar_t arg[300], clean[240];
    if (!*name || wcslen(name) >= ARRAYSIZE(clean)) return false;
    wcscpy_s(clean, name);
    for (wchar_t* p = clean; *p; p++) if (*p == L'"' || *p == L'\\' || *p < 32) *p = L' ';
    swprintf_s(arg, L" %s \"%s\"", option, clean);
    if (wcsstr(args, arg) || wcslen(args) + wcslen(arg) >= N) return false;
    wcscat_s(args, arg);
    return true;
}

struct Helper {
    HANDLE process = nullptr, in = nullptr, out = nullptr;
    char line[256];
    size_t len = 0;

    wchar_t skip[2048] = L"";            // drivers that failed on this PC, as --skip arguments
    DeviceNames hosted;                  // drivers with a light that needs the helper to stay
    wchar_t trying[240] = L"";           // the driver at work, or empty
    bool unsure = false;                 // it failed on a thread that may not be that driver's
    bool stays = false;                  // this process is keeping a light on
    int deaths = 0;                      // times it ended without a driver to blame

    Helper() { hosted.Clear(); }

    DWORD Start(const wchar_t* args) {
        static wchar_t cmd[8192];        // one caller at a time
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        *(wcsrchr(exe, L'\\') + 1) = 0;
        wcscat_s(exe, HELPER_NAME);
        if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) return GetLastError();
        swprintf_s(cmd, L"\"%s\" %s%s", exe, args, skip);
        SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
        HANDLE childIn = nullptr, childOut = nullptr;
        if (!CreatePipe(&childIn, &in, &sa, 0)) return GetLastError();
        if (!CreatePipe(&out, &childOut, &sa, 0)) { DWORD e = GetLastError(); CloseHandle(childIn); Drop(); return e; }
        SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out, HANDLE_FLAG_INHERIT, 0);
        // It inherits these two handles and no others.
        HANDLE give[] = { childIn, childOut };
        alignas(void*) BYTE attrs[128];
        SIZE_T cb = sizeof attrs;
        STARTUPINFOEXW si = {};
        si.StartupInfo.cb = sizeof si;
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = childIn;
        si.StartupInfo.hStdOutput = childOut;
        si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)attrs;
        PROCESS_INFORMATION pi = {};
        BOOL ok = InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &cb);
        DWORD e = ok ? ERROR_SUCCESS : GetLastError();
        if (ok) {
            ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, give, sizeof give, nullptr, nullptr) &&
                 CreateProcessW(exe, cmd, nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &pi);
            if (!ok) e = GetLastError();
            DeleteProcThreadAttributeList(si.lpAttributeList);
        }
        CloseHandle(childIn);
        CloseHandle(childOut);
        if (!ok) { Drop(); return e; }
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        len = 0;
        trying[0] = 0;
        unsure = stays = false;
        return ERROR_SUCCESS;
    }
    void Drop() {
        for (HANDLE* h : { &process, &in, &out }) if (*h) { CloseHandle(*h); *h = nullptr; }
        stays = false;
    }
    void Kill() {
        if (process) TerminateProcess(process, 1);
        Drop();
    }
    // Closing its input tells the helper to finish.
    void Stop() {
        if (!process) return;
        CloseHandle(in);
        in = nullptr;
        if (WaitForSingleObject(process, 4000) != WAIT_OBJECT_0) TerminateProcess(process, 1);
        Drop();
    }
    void Forget() { skip[0] = 0; deaths = 0; hosted.Clear(); }

    bool Send(Rgb c) {
        char s[8];
        sprintf_s(s, "%02X%02X%02X\n", c.r, c.g, c.b);
        DWORD n;
        return process && WriteFile(in, s, 7, &n, nullptr) && n == 7;
    }
    // It crashed or got stuck. Leaves out the driver responsible, however the process ended.
    // ERROR_RETRY means that starting again may help.
    DWORD Failed() {
        if (*trying && !unsure) return AddArg(skip, L"--skip", trying) ? ERROR_RETRY : ERROR_PROCESS_ABORTED;
        if (++deaths < 3) return ERROR_RETRY;
        // It keeps happening between colors, which only these have a thread to do.
        bool added = false;
        for (const wchar_t* p = hosted.list; *p; p += wcslen(p) + 1) added |= AddArg(skip, L"--skip", p);
        if (!added && *trying) added = AddArg(skip, L"--skip", trying);
        return added ? ERROR_RETRY : ERROR_PROCESS_ABORTED;
    }
    // The pipe closed. Leaving when idle is normal.
    DWORD Ended() {
        DWORD code = 1;
        if (WaitForSingleObject(process, 2000) == WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
        return code ? Failed() : ERROR_BROKEN_PIPE;
    }
    // Reads the device list up to "DONE". Gives up after `quietMs` without any news.
    DWORD Collect(DWORD quietMs, DeviceNames& found, DeviceNames* drivers = nullptr) {
        ULONGLONG end = GetTickCount64() + quietMs;
        for (;;) {
            DWORD ready = 0, n = 0;
            if (!PeekNamedPipe(out, nullptr, 0, nullptr, &ready, nullptr)) return Ended();
            if (!ready) {
                if (GetTickCount64() > end) { TerminateProcess(process, 1); return Failed(); }
                Sleep(15);
                continue;
            }
            char ch;
            if (!ReadFile(out, &ch, 1, &n, nullptr) || !n) return Ended();
            if (ch == '\r') continue;
            if (ch != '\n') { if (len < sizeof line - 1) line[len++] = ch; continue; }
            line[len] = 0;
            len = 0;
            end = GetTickCount64() + quietMs;
            if (!strcmp(line, "DONE")) return ERROR_SUCCESS;
            if (!strcmp(line, "UNSURE")) unsure = true;
            if (!strncmp(line, "TRY\t", 4)) {
                if (!MultiByteToWideChar(CP_UTF8, 0, line + 4, -1, trying, ARRAYSIZE(trying))) trying[0] = 0;
                continue;
            }
            if (strncmp(line, "DEVICE\t", 7)) continue;
            char* state = line + 7, *rest = nullptr;
            strtok_s(state, "\t", &rest);
            char* name = strtok_s(nullptr, "\t", &rest);
            char* driver = strtok_s(nullptr, "\t", &rest);
            if (!name || !strcmp(state, "unsupported")) continue;
            found.Add(name);
            if (!strcmp(state, "hosted")) { stays = true; AddDriver(hosted, driver); }
            if (drivers) AddDriver(*drivers, driver);
        }
    }
    static void AddDriver(DeviceNames& to, const char* name) {
        wchar_t w[256];
        if (name && MultiByteToWideChar(CP_UTF8, 0, name, -1, w, ARRAYSIZE(w)) && !to.Has(w)) to.Add(name);
    }
};

Helper g_helper;                     // stays between colors, until the helper itself goes idle
DeviceNames g_found;
bool g_known;

} // namespace

DWORD HelperApply(Rgb c, bool rescan, bool force, DeviceNames& found, HANDLE* stays) {
    if (rescan) { g_helper.Stop(); g_known = false; g_helper.Forget(); }
    DWORD err = ERROR_SUCCESS;
    if (!g_known || g_found.count) {
        DeviceNames fresh;
        fresh.Clear();
        // If it has gone, what it last said tells whether a driver was to blame.
        g_helper.Send(c);
        err = g_helper.process ? g_helper.Collect(40000, fresh) : ERROR_BROKEN_PIPE;
        if (err == ERROR_BROKEN_PIPE || err == ERROR_RETRY) {      // not running, it left just now, or a driver failed
            do {
                g_helper.Kill();
                fresh.Clear();
                err = g_helper.Start(force ? L"--follow --force" : L"--follow");
                if (!err) { g_helper.Send(c); err = g_helper.Collect(180000, fresh); }
            } while (err == ERROR_RETRY);
            if (!err) { g_found = fresh; g_known = true; }
        }
        if (err) g_helper.Kill();
    }
    if (g_known) found = g_found; else found.Clear();
    if (stays) {
        *stays = nullptr;
        if (g_helper.stays) DuplicateHandle(GetCurrentProcess(), g_helper.process, GetCurrentProcess(), stays, SYNCHRONIZE, FALSE, 0);
    }
    return err;
}

DWORD HelperServiceRun(Rgb c, bool skipCorsairRam, const DeviceNames* only, bool force, DeviceNames& found, DeviceNames& drivers) {
    static Helper h;
    static wchar_t args[5000];
    swprintf_s(args, L"--service %02X%02X%02X%s", c.r, c.g, c.b, force ? L" --force" : L"");
    if (only) for (const wchar_t* p = only->list; *p; p += wcslen(p) + 1) AddArg(args, L"--only", p);
    if (skipCorsairRam) wcscat_s(args, L" --skip Corsair*");
    h.Forget();
    ULONGLONG end = GetTickCount64() + 120000;
    DWORD err;
    do {
        h.Kill();
        found.Clear();
        drivers.Clear();
        err = h.Start(args);
        if (!err) err = h.Collect(35000, found, &drivers);
    } while (err == ERROR_RETRY && GetTickCount64() < end);
    if (err) h.Kill(); else h.Drop();                  // it leaves by itself
    return err;
}
