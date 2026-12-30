// SPDX-License-Identifier: GPL-2.0-or-later
// The Photophore anglerfish, a humpback anglerfish. One drawing shared by the tray icon and the .exe icon.
#pragma once
#include "gdip.h"

// Fills `px` pixels square at (x, y). Smaller sizes get less detail.
void DrawAngler(gp::Graphics& g, float x, float y, float px, const gp::Brush& fill);
