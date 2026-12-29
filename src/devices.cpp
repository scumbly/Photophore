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

void DeviceNames::Add(const wchar_t* name) {
    count++;
    size_t n = wcslen(name) + 1;
    if (n > 1 && used + n < ARRAYSIZE(list)) { wmemcpy(list + used, name, n); used += n; }
    list[used] = 0;
}

namespace {

struct Helper {
    HANDLE process = nullptr, in = nullptr, out = nullptr;
    char line[256];
    size_t len = 0;

    wchar_t skip[1024] = L"";            // drivers that failed on this PC, as --skip arguments

    DWORD Start(const wchar_t* args) {
        wchar_t exe[MAX_PATH], cmd[MAX_PATH + 1200];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        wchar_t* name = wcsrchr(exe, L'\\') + 1;
        *name = 0;
        wcscat_s(exe, HELPER_NAME);
        if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) return GetLastError();
        swprintf_s(cmd, L"\"%s\" %s%s", exe, args, skip);
        SECURITY_ATTRIBUTES sa = { sizeof sa, nullptr, TRUE };
        HANDLE childIn = nullptr, childOut = nullptr;
        if (!CreatePipe(&childIn, &in, &sa, 0)) return GetLastError();
        if (!CreatePipe(&out, &childOut, &sa, 0)) { DWORD e = GetLastError(); CloseHandle(childIn); Drop(); return e; }
        SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si = { sizeof si };
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = childIn;
        si.hStdOutput = childOut;
        PROCESS_INFORMATION pi = {};
        BOOL ok = CreateProcessW(exe, cmd, nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        DWORD e = ok ? ERROR_SUCCESS : GetLastError();
        CloseHandle(childIn);
        CloseHandle(childOut);
        if (!ok) { Drop(); return e; }
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        len = 0;
        return ERROR_SUCCESS;
    }
    void Drop() {
        for (HANDLE* h : { &process, &in, &out }) if (*h) { CloseHandle(*h); *h = nullptr; }
    }
    // Closing its input tells the helper to finish.
    void Stop() {
        if (!process) return;
        CloseHandle(in);
        in = nullptr;
        if (WaitForSingleObject(process, 4000) != WAIT_OBJECT_0) TerminateProcess(process, 1);
        Drop();
    }
    bool Send(Rgb c) {
        char s[8];
        sprintf_s(s, "%02X%02X%02X\n", c.r, c.g, c.b);
        DWORD n;
        return process && WriteFile(in, s, 7, &n, nullptr) && n == 7;
    }
    // Reads the device list up to "DONE".
    DWORD Collect(DWORD timeoutMs, DeviceNames& found) {
        ULONGLONG end = GetTickCount64() + timeoutMs;
        for (;;) {
            DWORD ready = 0, n = 0;
            if (!PeekNamedPipe(out, nullptr, 0, nullptr, &ready, nullptr)) return ERROR_BROKEN_PIPE;
            if (!ready) {
                if (GetTickCount64() > end) return ERROR_TIMEOUT;
                Sleep(15);
                continue;
            }
            char ch;
            if (!ReadFile(out, &ch, 1, &n, nullptr) || !n) return ERROR_BROKEN_PIPE;
            if (ch == '\r') continue;
            if (ch != '\n') { if (len < sizeof line - 1) line[len++] = ch; continue; }
            line[len] = 0;
            len = 0;
            if (!strcmp(line, "DONE")) return ERROR_SUCCESS;
            if (!strncmp(line, "SKIP\t", 5)) {
                wchar_t name[200], arg[240];
                for (char* p = line; *p; p++) if (*p == '"' || *p == '\\') *p = ' ';
                if (!line[5] || !MultiByteToWideChar(CP_UTF8, 0, line + 5, -1, name, ARRAYSIZE(name))) return ERROR_PROCESS_ABORTED;
                swprintf_s(arg, L" --skip \"%s\"", name);
                if (wcsstr(skip, arg) || wcslen(skip) + wcslen(arg) >= ARRAYSIZE(skip)) return ERROR_PROCESS_ABORTED;
                wcscat_s(skip, arg);
                return ERROR_RETRY;
            }
            char* state = strncmp(line, "DEVICE\t", 7) ? nullptr : line + 7;
            char* name = state ? strchr(state, '\t') : nullptr;
            if (name && strncmp(state, "unsupported", 11)) found.Add(name + 1);
        }
    }
};

Helper g_helper;                     // stays between colors, until the helper itself goes idle
DeviceNames g_found;
bool g_known;

} // namespace

DWORD HelperApply(Rgb c, bool rescan, DeviceNames& found) {
    if (rescan) { g_helper.Stop(); g_known = false; g_helper.skip[0] = 0; }
    DWORD err = ERROR_SUCCESS;
    if (!g_known || g_found.count) {
        err = ERROR_BROKEN_PIPE;
        DeviceNames fresh;
        fresh.Clear();
        if (g_helper.Send(c)) err = g_helper.Collect(30000, fresh);
        if (err == ERROR_BROKEN_PIPE || err == ERROR_RETRY) {      // not running, it left just now, or a driver failed
            do {
                g_helper.Drop();
                fresh.Clear();
                err = g_helper.Start(L"--follow");
                if (!err) err = g_helper.Send(c) ? g_helper.Collect(180000, fresh) : ERROR_BROKEN_PIPE;
            } while (err == ERROR_RETRY);
            if (!err) { g_found = fresh; g_known = true; }
        }
        if (err && g_helper.process) {
            TerminateProcess(g_helper.process, 1);
            g_helper.Drop();
        }
    }
    if (g_known) found = g_found; else found.Clear();
    return err;
}

DWORD HelperServiceRun(Rgb c, bool skipCorsairRam, DeviceNames& found) {
    found.Clear();
    Helper h;
    wchar_t args[80];
    swprintf_s(args, L"--service %02X%02X%02X%s", c.r, c.g, c.b, skipCorsairRam ? L" --skip Corsair" : L"");
    DWORD err;
    do {
        h.Drop();
        found.Clear();
        err = h.Start(args);
        if (!err) err = h.Collect(60000, found);
    } while (err == ERROR_RETRY);
    if (err && h.process) TerminateProcess(h.process, 1);
    h.Drop();
    return err;
}
