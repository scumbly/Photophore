// SPDX-License-Identifier: GPL-2.0-or-later
#include "setup.h"
#include "lights.h"
#include <shellapi.h>
#include <shlobj.h>
#include <sddl.h>
#include <stdio.h>
#include <wchar.h>

static const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t kUninstKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Photophore";

static void InstalledPath(wchar_t (&dir)[MAX_PATH], wchar_t (&exe)[MAX_PATH]) {
    SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, 0, dir);
    wcscat_s(dir, L"\\" APP_NAME);
    swprintf_s(exe, L"%s\\" APP_NAME L".exe", dir);
}

// ---------------------------------------------------------------- RAM service

static SERVICE_STATUS_HANDLE g_ssh;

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
        err = RamApply({ (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v });
    }
    Report(SERVICE_STOPPED, err);
}

int RamServiceMain() {
    SERVICE_TABLE_ENTRYW t[] = { { (LPWSTR)SERVICE_NAME, SvcMain }, { nullptr, nullptr } };
    return StartServiceCtrlDispatcherW(t) ? 0 : (int)GetLastError();
}

DWORD RamViaService(COLORREF c) {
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
            for (int i = 0; i < 400; i++) {
                if (!QueryServiceStatus(svc, &st)) { err = GetLastError(); break; }
                if (st.dwCurrentState == SERVICE_STOPPED) { err = st.dwWin32ExitCode; break; }
                Sleep(25);
            }
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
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
    InstalledPath(dir, exe);
    ShellExecuteW(nullptr, L"open", exe, L"--first-run", dir, SW_SHOWNORMAL);
    return 0;
}

int InstallElevated() {
    wchar_t self[MAX_PATH], dir[MAX_PATH], exe[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    InstalledPath(dir, exe);
    // Program Files matters: the service runs as SYSTEM, so its binary must not
    // live anywhere an unelevated process could overwrite it.
    if (!CreateDirectoryW(dir, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return Fail(L"Couldn't create the install folder.", GetLastError());
    if (_wcsicmp(self, exe) != 0 && !CopyFileW(self, exe, FALSE))
        return Fail(L"Couldn't copy Photophore into Program Files.", GetLastError());

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) return Fail(L"Couldn't open the service manager.", GetLastError());
    wchar_t bin[MAX_PATH + 32];
    swprintf_s(bin, L"\"%s\" --ram-service", exe);
    SC_HANDLE svc = CreateServiceW(scm, SERVICE_NAME, L"Photophore RAM lighting", SERVICE_ALL_ACCESS,
        SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, bin,
        nullptr, nullptr, nullptr, nullptr, nullptr);
    if (!svc && GetLastError() == ERROR_SERVICE_EXISTS) {
        svc = OpenServiceW(scm, SERVICE_NAME, SERVICE_ALL_ACCESS);
        if (svc) ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, SERVICE_DEMAND_START, SERVICE_NO_CHANGE,
                                      bin, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    }
    if (!svc) { DWORD e = GetLastError(); CloseServiceHandle(scm); return Fail(L"Couldn't create the RAM service.", e); }

    SERVICE_DESCRIPTIONW d = { (LPWSTR)L"Sets the color of the Corsair memory modules when Photophore asks, then exits. Does not run in the background." };
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &d);
    SERVICE_REQUIRED_PRIVILEGES_INFOW priv = { (LPWSTR)L"SeChangeNotifyPrivilege\0" };
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_REQUIRED_PRIVILEGES_INFO, &priv);

    // Signed-in users may start it and read its status. Nothing else.
    PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD err = ERROR_SUCCESS;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)(A;;LCRP;;;IU)",
            SDDL_REVISION_1, &sd, nullptr) ||
        !SetServiceObjectSecurity(svc, DACL_SECURITY_INFORMATION, sd))
        err = GetLastError();
    if (sd) LocalFree(sd);
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    if (err) return Fail(L"Couldn't set the RAM service's permissions.", err);

    auto put = [](const wchar_t* name, const wchar_t* v) {
        RegSetKeyValueW(HKEY_LOCAL_MACHINE, kUninstKey, name, REG_SZ, v, (DWORD)((wcslen(v) + 1) * sizeof(wchar_t)));
    };
    wchar_t un[MAX_PATH + 32];
    swprintf_s(un, L"\"%s\" --uninstall", exe);
    put(L"DisplayName", APP_NAME);
    put(L"DisplayIcon", exe);
    put(L"DisplayVersion", L"1.0.0");
    put(L"InstallLocation", dir);
    put(L"UninstallString", un);
    DWORD one = 1;
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, kUninstKey, L"NoModify", REG_DWORD, &one, sizeof one);
    RegSetKeyValueW(HKEY_LOCAL_MACHINE, kUninstKey, L"NoRepair", REG_DWORD, &one, sizeof one);
    return 0;
}

int Uninstall() {
    if (MessageBoxW(nullptr, L"Remove Photophore from this PC?\n\nThe lights keep their current color.",
                    APP_NAME, MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;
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
    // A running exe can't delete itself; Windows removes it at the next restart.
    wchar_t dir[MAX_PATH], exe[MAX_PATH];
    InstalledPath(dir, exe);
    if (!DeleteFileW(exe)) MoveFileExW(exe, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    if (!RemoveDirectoryW(dir)) MoveFileExW(dir, nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    return 0;
}
