// SPDX-License-Identifier: GPL-2.0-or-later
#include "calls.h"
#include <wchar.h>

#ifdef PHOTOPHORE_TEST          // "build.cmd test": simulated calls, without touching Windows' records
static const wchar_t kMic[] = L"Software\\PhotophoreTest\\microphone";
#else
static const wchar_t kMic[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager"
                              L"\\ConsentStore\\microphone\\NonPackaged";
#endif
static HKEY g_key;
static HANDLE g_event;

bool RearmCallWatch() {
    if (g_key && !RegNotifyChangeKeyValue(g_key, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, g_event, TRUE)) return true;
    WatchCalls(false);
    return false;
}

void WatchCalls(bool on) {
    if (on == (g_key != nullptr)) return;
    if (on) {
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kMic, 0, KEY_NOTIFY | KEY_READ, &g_key)) { g_key = nullptr; return; }
        g_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        RearmCallWatch();
    } else {
        RegCloseKey(g_key);
        CloseHandle(g_event);
        g_key = nullptr;
        g_event = nullptr;
    }
}

HANDLE CallEvent() { return g_event; }

// Each app has a subkey named after its path with # for \, one per Discord version.
// While the microphone is in use, LastUsedTimeStop is 0.
bool DiscordInCall() {
    if (!g_key) return false;
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    // An entry left open by a power cut is older than this boot.
    ULONGLONG boot = ((ULONGLONG)f.dwHighDateTime << 32 | f.dwLowDateTime) - GetTickCount64() * 10000;
    wchar_t name[512];
    for (DWORD i = 0, n = ARRAYSIZE(name); ; i++, n = ARRAYSIZE(name)) {
        LSTATUS e = RegEnumKeyExW(g_key, i, name, &n, nullptr, nullptr, nullptr, nullptr);
        if (e == ERROR_MORE_DATA) continue;
        if (e) return false;
        const wchar_t* exe = wcsrchr(name, L'#');
        if (!exe || _wcsnicmp(exe + 1, L"Discord", 7)) continue;
        auto time = [&](const wchar_t* v, ULONGLONG& t) {
            DWORD cb = sizeof t;
            return !RegGetValueW(g_key, name, v, RRF_RT_REG_QWORD, nullptr, &t, &cb);
        };
        ULONGLONG start, stop;
        if (time(L"LastUsedTimeStart", start) && time(L"LastUsedTimeStop", stop) && !stop && start > boot) return true;
    }
}
