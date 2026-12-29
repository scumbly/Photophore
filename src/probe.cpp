// SPDX-License-Identifier: GPL-2.0-or-later
// Developer console tool. "probe" is query-only; "probe set RRGGBB [aura|node|ram]" writes.
#include "lights.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
static void Log(const char* f, ...) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); }
int main(int argc, char** argv) {
    if (argc >= 3 && !strcmp(argv[1], "set")) {
        unsigned long v = strtoul(argv[2], nullptr, 16);
        Rgb c = { (BYTE)(v >> 16), (BYTE)(v >> 8), (BYTE)v };
        const char* w = argc > 3 ? argv[3] : "";
        if (!*w || !strcmp(w, "aura")) printf("aura: %lu\n", AuraApply(c, false));
        if (!*w || !strcmp(w, "node")) printf("node: %lu\n", NodeApply(c));
        if (!*w || !strcmp(w, "ram"))  { bool ours; printf("ram:  %lu\n", RamApply(c, ours)); }
        return 0;
    }
    AuraProbe(Log); NodeProbe(Log); RamProbe(Log);
}
