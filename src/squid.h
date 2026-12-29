// SPDX-License-Identifier: GPL-2.0-or-later
// The Photophore squid. One drawing shared by the tray icon and the .exe icon.
#pragma once
#include "gdip.h"

// Fills `px` pixels square at (x, y). Below 24 px a simplified, pixel-aligned version is used.
void DrawSquid(gp::Graphics& g, float x, float y, float px, const gp::Brush& fill);
