// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
extern "C" HMODULE WINAPI LoadGpuLibrary(LPCSTR name);
#undef LoadLibrary
#define LoadLibrary  LoadGpuLibrary
#define LoadLibraryA LoadGpuLibrary
