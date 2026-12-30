// SPDX-License-Identifier: GPL-2.0-or-later
#include "setup.h"
#include "lights.h"
#include <shellapi.h>
#include <shlobj.h>
#include <sddl.h>
#include <stdio.h>
#include <wchar.h>
#include <bcrypt.h>
#include <initializer_list>

static const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t kUninstKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Photophore";

// Installed next to the app: the device helper and the signed PawnIO modules it uses. The build
// records the SHA-256 of each, so only the files made along with this program are installed.
struct Companion { const wchar_t* name; BYTE sha256[32]; };
static const Companion kCompanions[] = {
#ifndef PHOTOPHORE_TEST
#include "../build/companions.h"
#else
    { HELPER_NAME, {} }
#endif
};

static bool InstalledPath(wchar_t (&dir)[MAX_PATH], wchar_t (&exe)[MAX_PATH]) {
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, 0, dir))) return false;
    wcscat_s(dir, L"\\" APP_NAME);
    swprintf_s(exe, L"%s\\" APP_NAME L".exe", dir);
    return true;
}

// The Start menu entry, for everyone who uses this PC. With no arguments, Photophore opens its popup.
static bool ShortcutPath(wchar_t (&lnk)[MAX_PATH]) {
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, 0, lnk))) return false;
    return wcscat_s(lnk, L"\\" APP_NAME L".lnk") == 0;
}

static void AddShortcut(const wchar_t* exe, const wchar_t* dir) {
    wchar_t lnk[MAX_PATH];
    if (!ShortcutPath(lnk) || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return;
    IShellLinkW* link = nullptr;
    IPersistFile* file = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(ShellLink), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
        link->SetPath(exe);
        link->SetWorkingDirectory(dir);
        link->SetDescription(L"One steady color for every light on this PC");
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) { file->Save(lnk, TRUE); file->Release(); }
        link->Release();
    }
    CoUninitialize();
}

// ---------------------------------------------------------------- RAM service

static SERVICE_STATUS_HANDLE g_ssh;

// What the service found, for the tray app to show. Volatile: gone when Windows restarts, which
// is also the only time that memory and boards change.
static const wchar_t kFoundKey[] = L"SOFTWARE\\PhotophoreDevices";

static DWORD ApplyAdminDevices(Rgb c) {
    HKEY k;
    if (DWORD e = RegCreateKeyExW(HKEY_LOCAL_MACHINE, kFoundKey, 0, nullptr, REG_OPTION_VOLATILE, KEY_READ | KEY_WRITE, nullptr, &k, nullptr)) return e;
    auto get = [&](const wchar_t* n, ULONGLONG def) { ULONGLONG v = 0; DWORD cb = sizeof v; return RegQueryValueExW(k, n, nullptr, nullptr, (BYTE*)&v, &cb) ? def : v; };
    auto put = [&](const wchar_t* n, DWORD v) { RegSetValueExW(k, n, 0, REG_DWORD, (BYTE*)&v, sizeof v); };
    auto putNames = [&](const wchar_t* n, const DeviceNames& d) { RegSetValueExW(k, n, 0, REG_BINARY, (const BYTE*)d.list, (DWORD)((d.used + 1) * sizeof(wchar_t))); };

    bool ours;
    DWORD err = RamApply(c, ours);
    if (err == ERROR_BUSY) { RegCloseKey(k); return err; }         // another program has the memory bus; nothing learned
    const bool ownRam = ours || get(L"OwnRam", 0);                 // if it was there before, not answering is a failure
    if (!ownRam && err != ERROR_FILE_NOT_FOUND) err = 0;           // other memory, or a different chipset
    if (ownRam) put(L"OwnRam", 1);

    // Looking for devices means asking around on the memory bus, so do that once and afterwards run
    // only the drivers that found something. Being asked for the same color again means that lights
    // are being set anew: after sleep, or because someone chose "Find lights and reapply".
    const DWORD color = c.r << 16 | c.g << 8 | c.b;
    const ULONGLONG now = GetTickCount64(), at = get(L"LookedAt", 0), count = get(L"Count", ~0ULL);
    const bool again = get(L"Color", ~0ULL) == color && (now < at || now - at > 10000);
    const bool look = count == ~0ULL || again;
    if (look || count) {
        static DeviceNames found, drivers, only;                   // too big for the stack together
        only.Clear();
        wchar_t names[2048];
        DWORD cb = sizeof names;
        if (!look && !RegQueryValueExW(k, L"Drivers", nullptr, nullptr, (BYTE*)names, &cb)) only.Load(names, cb / sizeof(wchar_t));
        DWORD e = HelperServiceRun(c, ownRam, only.count ? &only : nullptr, again, found, drivers);
        if (!e && look) {
            putNames(L"Names", found);
            putNames(L"Drivers", drivers);
            put(L"Count", found.count);
            RegSetValueExW(k, L"LookedAt", 0, REG_QWORD, (const BYTE*)&now, sizeof now);
        }
        if (e && e != ERROR_FILE_NOT_FOUND && (!err || err == ERROR_FILE_NOT_FOUND)) err = e;
    }
    put(L"Color", color);
    RegCloseKey(k);
    return err;
}

static void Report(DWORD state, DWORD err) {
    SERVICE_STATUS s = { SERVICE_WIN32_OWN_PROCESS, state, 0, err, 0, 0,
                         state == SERVICE_START_PENDING ? 5000u : 0u };
    SetServiceStatus(g_ssh, &s);
}

static DWORD WINAPI SvcControl(DWORD code, DWORD, void*, void*) {
    return code == SERVICE_CONTROL_INTERROGATE ? NO_ERROR : ERROR_CALL_NOT_IMPLEMENTED;
}

static void WINAPI SvcMain(DWORD argc, wchar_t** argv) {
    g_ssh = RegisterServiceCtrlHandlerExW(SERVICE_NAME, SvcControl, nullptr);
    if (!g_ssh) return;
    Report(SERVICE_RUNNING, 0);
    DWORD err = ERROR_INVALID_PARAMETER;
    // The only thing a caller can influence is this one 24-bit number.
    if (argc == 2 && wcslen(argv[1]) == 6 && wcsspn(argv[1], L"0123456789ABCDEF") == 6) {
        unsigned long v = wcstoul(argv[1], nullptr, 16);
        err = ApplyAdminDevices({ (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v });
    }
    Report(SERVICE_STOPPED, err);
}

int RamServiceMain() {
    SERVICE_TABLE_ENTRYW t[] = { { (LPWSTR)SERVICE_NAME, SvcMain }, { nullptr, nullptr } };
    return StartServiceCtrlDispatcherW(t) ? 0 : (int)GetLastError();
}

DWORD RamViaService(COLORREF c, bool& ownRam, DeviceNames& found) {
    ownRam = false;
    found.Clear();
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return GetLastError();
    DWORD err = ERROR_SUCCESS;
    SC_HANDLE svc = OpenServiceW(scm, SERVICE_NAME, SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) {
        err = GetLastError();
    } else {
        wchar_t hex[8];
        swprintf_s(hex, L"%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
        const wchar_t* args[] = { hex };
        BOOL ok = FALSE;
        for (int i = 0; i < 40 && !ok; i++) {              // previous run may still be finishing
            ok = StartServiceW(svc, 1, args);
            if (ok) break;
            err = GetLastError();
            if (err != ERROR_SERVICE_ALREADY_RUNNING) break;
            Sleep(50);
        }
        if (ok) {
            SERVICE_STATUS st = {};
            err = ERROR_TIMEOUT;
            for (int i = 0; i < 6400; i++) {               // the first run after a restart looks for devices
                if (!QueryServiceStatus(svc, &st)) { err = GetLastError(); break; }
                if (st.dwCurrentState == SERVICE_STOPPED) { err = st.dwWin32ExitCode; break; }
                Sleep(25);
            }
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    DWORD own = 0, count = 0, cb = sizeof own;
    RegGetValueW(HKEY_LOCAL_MACHINE, kFoundKey, L"OwnRam", RRF_RT_REG_DWORD, nullptr, &own, &cb);
    ownRam = own != 0;
    cb = sizeof count;
    RegGetValueW(HKEY_LOCAL_MACHINE, kFoundKey, L"Count", RRF_RT_REG_DWORD, nullptr, &count, &cb);
    wchar_t names[2048];
    cb = sizeof names;
    if (count && !RegGetValueW(HKEY_LOCAL_MACHINE, kFoundKey, L"Names", RRF_RT_REG_BINARY, nullptr, names, &cb))
        found.Load(names, cb / sizeof(wchar_t));
    found.count = (int)count;
    return err;
}

// ---------------------------------------------------------------- autostart (per user)

bool AutostartEnabled() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, APP_NAME, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void SetAutostart(bool on) {
    if (!on) { RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, APP_NAME); return; }
    wchar_t exe[MAX_PATH], cmd[MAX_PATH + 16];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    swprintf_s(cmd, L"\"%s\" --tray", exe);
    RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, APP_NAME, REG_SZ, cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t)));
}

// ---------------------------------------------------------------- install / uninstall

static int Fail(const wchar_t* what, DWORD err) {
    wchar_t sys[256] = L"", msg[400];
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0, sys, 256, nullptr);
    swprintf_s(msg, L"%s\n\n%s(error %lu)", what, sys, err);
    MessageBoxW(nullptr, msg, APP_NAME, MB_ICONERROR);
    return (int)(err ? err : 1);
}

static void CloseRunningTray() {
    for (int i = 0; i < 50; i++) {
        HWND w = FindWindowW(APP_NAME, nullptr);
        if (!w) return;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
        PostMessageW(w, WM_CLOSE, 1, 0);
        if (p) { WaitForSingleObject(p, 3000); CloseHandle(p); }
        else Sleep(100);
    }
}

// Runs this exe elevated with `arg` and returns its exit code.
static DWORD RunElevated(const wchar_t* arg) {
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    SHELLEXECUTEINFOW x = { sizeof x };
    x.fMask = SEE_MASK_NOCLOSEPROCESS;
    x.lpVerb = L"runas";
    x.lpFile = self;
    x.lpParameters = arg;
    if (!ShellExecuteExW(&x)) return GetLastError();
    if (!x.hProcess) return ERROR_INVALID_HANDLE;
    WaitForSingleObject(x.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(x.hProcess, &code);
    CloseHandle(x.hProcess);
    return code;
}

int Install() {
    CloseRunningTray();
    if (DWORD e = RunElevated(L"--install-elevated")) return (int)e;
    // Back in the user's own unelevated context: start the installed copy, which
    // registers its own autostart entry.
    wchar_t dir[MAX_PATH], exe[MAX_PATH];
    if (!InstalledPath(dir, exe)) return ERROR_PATH_NOT_FOUND;
    ShellExecuteW(nullptr, L"open", exe, L"--first-run", dir, SW_SHOWNORMAL);
    return 0;
}

// Copies `from` to `to` if its contents have this SHA-256, or only checks them if `to` is null. Checks and writes the same bytes, so the
// file can't be swapped in between.
static DWORD CopyVerified(const wchar_t* from, const wchar_t* to, const BYTE (&sha256)[32]) {
    HANDLE f = CreateFileW(from, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError();
    LARGE_INTEGER size = {};
    BYTE* data = nullptr;
    DWORD err = ERROR_SUCCESS, n = 0;
    if (!GetFileSizeEx(f, &size)) err = GetLastError();
    else if (size.QuadPart < 1 || size.QuadPart > 64 << 20) err = ERROR_INVALID_DATA;
    const DWORD cb = (DWORD)size.QuadPart;
    if (!err && !(data = (BYTE*)VirtualAlloc(nullptr, cb, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE))) err = GetLastError();
    if (!err && (!ReadFile(f, data, cb, &n, nullptr) || n != cb)) err = ERROR_READ_FAULT;
    CloseHandle(f);
    BYTE is[32];
    if (!err && (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, data, cb, is, sizeof is) || memcmp(is, sha256, sizeof is))) err = ERROR_INVALID_DATA;
    for (int i = 0; !err && to; i++) {                            // a helper that's still running leaves within seconds
        HANDLE t = CreateFileW(to, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (t == INVALID_HANDLE_VALUE) {
            err = GetLastError();
            if ((err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED && err != ERROR_USER_MAPPED_FILE) || i == 60) break;
            err = ERROR_SUCCESS;
            Sleep(100);
            continue;
        }
        if (!WriteFile(t, data, cb, &n, nullptr) || n != cb) err = ERROR_WRITE_FAULT;
        CloseHandle(t);
        break;
    }
    if (data) VirtualFree(data, 0, MEM_RELEASE);
    return err;
}

int InstallElevated() {
    wchar_t self[MAX_PATH], dir[MAX_PATH], exe[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (!InstalledPath(dir, exe)) return Fail(L"Couldn't find Program Files.", ERROR_PATH_NOT_FOUND);
    if (_wcsicmp(self, exe) != 0) {
        // Nothing is changed unless every file is right.
        for (bool copy : { false, true }) {
            if (copy) {
                // Program Files matters: the service runs as SYSTEM, so its binary must not
                // live anywhere an unelevated process could overwrite it.
                if (GetFileAttributesW(dir) == INVALID_FILE_ATTRIBUTES && !CreateDirectoryW(dir, nullptr))
                    return Fail(L"Couldn't create the install folder.", GetLastError());
                // The program goes first: if it can't be replaced, neither are the others.
                CloseRunningTray();
                BOOL ok = FALSE;
                for (int i = 0; i < 60 && !ok; i++) {               // the service may be finishing
                    ok = CopyFileW(self, exe, FALSE);
                    if (!ok && GetLastError() != ERROR_SHARING_VIOLATION) break;
                    if (!ok) Sleep(100);
                }
                if (!ok) return Fail(L"Couldn't copy Photophore into Program Files.", GetLastError());
            }
            for (auto& c : kCompanions) {
                wchar_t from[MAX_PATH], to[MAX_PATH];
                wcscpy_s(from, self);
                *(wcsrchr(from, L'\\') + 1) = 0;
                if (wcslen(from) + wcslen(c.name) >= MAX_PATH) return Fail(L"This folder's path is too long. Move Photophore to a shorter one.", ERROR_BAD_PATHNAME);
                wcscat_s(from, c.name);
                swprintf_s(to, L"%s\\%s", dir, c.name);
                if (DWORD e = CopyVerified(from, copy ? to : nullptr, c.sha256)) {
                    wchar_t msg[300];
                    swprintf_s(msg, e == ERROR_INVALID_DATA ? L"%s isn't the file that came with this copy of Photophore, so it wasn't installed. Build or download it again."
                                                            : L"Couldn't copy %s into Program Files.", c.name);
                    return Fail(msg, e);
                }
            }
        }
    }
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kFoundKey);         // look for lights afresh

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) return Fail(L"Couldn't open the service manager.", GetLastError());
    wchar_t bin[MAX_PATH + 32];
    swprintf_s(bin, L"\"%s\" --ram-service", exe);
    SC_HANDLE svc = CreateServiceW(scm, SERVICE_NAME, L"Photophore RAM lighting", SERVICE_ALL_ACCESS,
        SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, bin,
        nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!svc && GetLastError() == ERROR_SERVICE_EXISTS) {
        svc = OpenServiceW(scm, SERVICE_NAME, SERVICE_ALL_ACCESS);
        if (svc && !ChangeServiceConfigW(svc, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_NO_CHANGE,
                                         bin, nullptr, nullptr, nullptr, L"LocalSystem", nullptr, nullptr)) {
            DWORD e = GetLastError();
            CloseServiceHandle(svc);
            svc = nullptr;
            SetLastError(e);
        }
    }
    if (!svc) { DWORD e = GetLastError(); CloseServiceHandle(scm); return Fail(L"Couldn't create the RAM service.", e); }

    SERVICE_DESCRIPTIONW d = { (LPWSTR)L"Sets the color of memory and motherboard lights that need administrator rights when Photophore asks, then exits. Does not run in the background." };
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &d);
    SERVICE_REQUIRED_PRIVILEGES_INFOW priv = { (LPWSTR)L"SeChangeNotifyPrivilege\0" };
    PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD err = ERROR_SUCCESS;
    if (!ChangeServiceConfig2W(svc, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, &priv)) err = GetLastError();
    // Signed-in users may start it and read its status. Nothing else.
    else if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;LCRP;;;IU)",
            SDDL_REVISION_1, &sd, nullptr) ||
        !SetServiceObjectSecurity(svc, DACL_SECURITY_INFORMATION, sd))
        err = GetLastError();
    if (sd) LocalFree(sd);
    if (err) DeleteService(svc);                            // rather none than one with more rights than intended
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (err) return Fail(L"Couldn't limit the RAM service's rights, so it was removed.", err);

    auto put = [](const wchar_t* name, const wchar_t* v) {
        RegSetKeyValueW(HKEY_LOCAL_MACHINE, kUninstKey, name, REG_SZ, v, (DWORD)((wcslen(v) + 1) * sizeof(wchar_t)));
    };
    wchar_t un[MAX_PATH + 32];
    swprintf_s(un, L"\"%s\" --uninstall", exe);
    put(L"DisplayName", APP_NAME);
    put(L"DisplayIcon", exe);
    put(L"DisplayVersion", L"1.2.8");
    put(L"InstallLocation", dir);
    put(L"UninstallString", un);
    DWORD one = 1;
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, kUninstKey, L"NoModify", REG_DWORD, &one, sizeof one);
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, kUninstKey, L"NoRepair", REG_DWORD, &one, sizeof one);
    AddShortcut(exe, dir);
    return 0;
}

int Uninstall() {
    if (MessageBoxW(nullptr, L"Remove Photophore from this PC?\n\nThe lights keep their current color.",
                    APP_NAME, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return 0;
    CloseRunningTray();
    if (DWORD e = RunElevated(L"--uninstall-elevated")) return (int)e;
    SetAutostart(false);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Photophore");
    return 0;
}

int UninstallElevated() {
    if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
        if (SC_HANDLE svc = OpenServiceW(scm, SERVICE_NAME, DELETE)) {
            DeleteService(svc);
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstKey);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, kFoundKey);
    wchar_t dir[MAX_PATH], exe[MAX_PATH], lnk[MAX_PATH];
    if (ShortcutPath(lnk)) DeleteFileW(lnk);
    // A running exe can't delete itself; Windows removes it at the next restart.
    if (!InstalledPath(dir, exe)) return ERROR_PATH_NOT_FOUND;
    for (auto& c : kCompanions) {
        wchar_t f[MAX_PATH];
        swprintf_s(f, L"%s\\%s", dir, c.name);
        if (!DeleteFileW(f)) MoveFileExW(f, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    if (!DeleteFileW(exe)) MoveFileExW(exe, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    if (!RemoveDirectoryW(dir)) MoveFileExW(dir, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    return 0;
}
