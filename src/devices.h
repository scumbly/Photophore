// SPDX-License-Identifier: GPL-2.0-or-later
// Every light other than this PC's original three, through PhotophoreDevices.exe:
// OpenRGB's drivers in a separate program that runs only while a color is being set.
#pragma once
#include "lights.h"
#include <wchar.h>

#define HELPER_NAME L"PhotophoreDevices.exe"

struct DeviceNames {                 // names of the lights found, separated and ended by nulls
    wchar_t list[2048];
    int count;
    void Clear() { count = 0; used = 0; list[0] = list[1] = 0; }
    void Add(const char* utf8);
    void Add(const wchar_t* name);
    int Listed() const { int n = 0; for (const wchar_t* p = list; *p; p += wcslen(p) + 1) n++; return n; }
    size_t used;
};

// For the tray app. Finds the lights again when `rescan` is set; otherwise reuses what it
// found before, and does nothing if that was no lights at all. One caller at a time.
DWORD HelperApply(Rgb c, bool rescan, DeviceNames& found);

// For the service: one pass over the devices that need admin rights.
DWORD HelperServiceRun(Rgb c, bool skipCorsairRam, DeviceNames& found);
