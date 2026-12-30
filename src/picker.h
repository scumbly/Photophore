// SPDX-License-Identifier: GPL-2.0-or-later
// Honeycomb color picker control: the 127-color hexagon plus greys, white and black.
// Mouse: click to pick. Keyboard: arrows move, Space or Enter picks.
#pragma once
#include <windows.h>
#define PICKER_CLASS L"PhotophorePicker"
enum { PICKER_W = 268, PICKER_H = 288 };         // at 96 dpi
enum { PN_PICKED = 1, PN_HOVER = 2 };            // HIWORD(wParam) of WM_COMMAND to the parent

void RegisterPicker(HINSTANCE inst, COLORREF background);
void PickerSelect(HWND h, COLORREF c);           // mark the swatch matching c, if any
COLORREF PickerValue();                          // last picked color
COLORREF PickerShown(COLORREF c);                // how c looks on screen: the outer ring is drawn brighter than it is
bool PickerHover(COLORREF& c);                   // color under the mouse, if any
