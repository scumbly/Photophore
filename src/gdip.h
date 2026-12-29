// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <objidl.h>
#include <algorithm>
using std::min; using std::max;
#include <gdiplus.h>
namespace gp = Gdiplus;

struct GdiPlus {                       // loaded only while something is being drawn
    ULONG_PTR tok = 0;
    GdiPlus() { gp::GdiplusStartupInput in; gp::GdiplusStartup(&tok, &in, nullptr); }
    ~GdiPlus() { gp::GdiplusShutdown(tok); }
};
