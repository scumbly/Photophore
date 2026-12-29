// SPDX-License-Identifier: GPL-2.0-or-later
// Checks src\devices.cpp against a stand-in helper that misbehaves in every way the real one could.
// Build both roles from this file: PipeTest.exe, and with /DSTANDIN as PhotophoreDevices.exe beside it.
#include "../../src/devices.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef STANDIN
int main(int argc, char** argv) {
    char how[32] = "";
    GetEnvironmentVariableA("STANDIN", how, sizeof how);
    char all[2048] = "";
    for (int i = 1; i < argc; i++) { strcat_s(all, argv[i]); strcat_s(all, "|"); }
    bool service = strstr(all, "--service");
    char log[MAX_PATH];
    GetEnvironmentVariableA("STANDIN_LOG", log, sizeof log);
    auto note = [&](const char* s) { FILE* f; if (!fopen_s(&f, log, "a")) { fprintf(f, "%s\n", s); fclose(f); } };
    note(all);
    if (!strcmp(how, "crash") && !strstr(all, "Bad driver")) { printf("DEVICE\tok\tHalf\nSKIP\tBad driver\n"); return 1; }
    if (!strcmp(how, "always")) { printf("SKIP\tSame one\n"); return 1; }
    if (!strcmp(how, "silent")) return 5;
    if (!strcmp(how, "none")) { if (!service) { char s[64]; fgets(s, 64, stdin); } printf("DONE\n"); return 0; }
    char line[64];
    bool first = true;
    while (service ? first : fgets(line, 64, stdin) != nullptr) {
        if (!service) note(line);
        if (first) printf("DEVICE\tok\tKeyboard \xC3\xA9\nDEVICE\tunsupported\tNope\nDEVICE\thosted\tHub\n");
        first = false;
        printf("DONE\n");
        fflush(stdout);
        if (!strcmp(how, "leaves")) return 0;
    }
    note("closed");
    return 0;
}
#else
static int g_fail;
static void Check(const char* what, bool ok) { printf("%s %s\n", ok ? "PASS" : "FAIL", what); g_fail += !ok; }
static int Lines(const char* needle) {
    char log[MAX_PATH], s[2100];
    GetEnvironmentVariableA("STANDIN_LOG", log, sizeof log);
    FILE* f;
    int n = 0;
    if (fopen_s(&f, log, "r")) return 0;
    while (fgets(s, sizeof s, f)) n += strstr(s, needle) != nullptr;
    fclose(f);
    return n;
}
static void Mode(const char* m) {
    char log[MAX_PATH];
    GetEnvironmentVariableA("STANDIN_LOG", log, sizeof log);
    DeleteFileA(log);
    SetEnvironmentVariableA("STANDIN", m);
}
int main() {
    SetEnvironmentVariableA("STANDIN_LOG", "standin.log");
    DeviceNames d;
    Mode("");
    Check("normal start", HelperApply({ 1, 2, 0xAB }, true, d) == 0 && Lines("0102AB") == 1);
    Check("two lights, unsupported one left out", d.count == 2 && !wcscmp(d.list, L"Keyboard \u00E9") && !wcscmp(d.list + 11, L"Hub") && d.Listed() == 2);
    Check("second color reuses the same helper", HelperApply({ 9, 9, 9 }, false, d) == 0 && Lines("--follow") == 1 && Lines("090909") == 1 && d.count == 2);
    Mode("leaves");
    Check("rescan stops the old one", HelperApply({ 1, 1, 1 }, true, d) == 0);
    Sleep(300);
    Check("restarts after the helper went idle", HelperApply({ 2, 2, 2 }, false, d) == 0 && Lines("--follow") == 2 && d.count == 2);
    Mode("crash");
    Check("a failing driver is left out", HelperApply({ 3, 3, 3 }, true, d) == 0 && Lines("--skip|Bad driver|") == 1 && d.count == 2);
    Mode("always");
    Check("gives up if leaving it out doesn't help", HelperApply({ 3, 3, 3 }, true, d) == ERROR_PROCESS_ABORTED && Lines("--follow") == 2);
    Mode("silent");
    Check("helper that dies is an error", HelperApply({ 3, 3, 3 }, true, d) == ERROR_BROKEN_PIPE && d.count == 0);
    Mode("none");
    Check("no lights", HelperApply({ 3, 3, 3 }, true, d) == 0 && d.count == 0);
    Check("no lights: not started again", HelperApply({ 4, 4, 4 }, false, d) == 0 && Lines("--follow") == 1);
    Mode("");
    Check("service run", HelperServiceRun({ 0xFF, 0, 0x10 }, true, d) == 0 && d.count == 2 && Lines("--service|FF0010|--skip|Corsair|") == 1);
    Mode("crash");
    Check("service leaves out a failing driver", HelperServiceRun({ 1, 1, 1 }, false, d) == 0 && d.count == 2 && Lines("Bad driver") == 1);
    d.Clear();
    for (int i = 0; i < 100; i++) d.Add("A fairly long device name to fill the list");
    Check("full list still counts and stays terminated", d.count == 100 && d.Listed() < 100 && d.used < 2048 && !d.list[d.used]);
    printf("%d failed\n", g_fail);
    return g_fail;
}
#endif
