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
    void Load(const wchar_t* names, size_t chars);      // from a list kept elsewhere
    bool Has(const wchar_t* name) const;
    int Listed() const { int n = 0; for (const wchar_t* p = list; *p; p += wcslen(p) + 1) n++; return n; }
    size_t used;
};

// For the tray app. Finds the lights again when `rescan` is set; otherwise reuses what it
// found before, and does nothing if that was no lights at all. `force` also writes to devices
// that have this color saved. If a light needs the helper to stay, `*stays` is a handle to it,
// to close when done: if it ends, call this again. One caller at a time.
DWORD HelperApply(Rgb c, bool rescan, bool force, DeviceNames& found, HANDLE* stays = nullptr);

// For the service: one pass over the devices that need admin rights. `only` limits it to these
// drivers; `drivers` receives the ones that found something.
DWORD HelperServiceRun(Rgb c, bool skipCorsairRam, const DeviceNames* only, bool force, DeviceNames& found, DeviceNames& drivers);
