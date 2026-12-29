// SPDX-License-Identifier: GPL-2.0-or-later
// Photophore hardware layer: the three RGB controllers in this specific PC.
//
//   1. ASUS Aura USB controller   HID 0B05:19AF   2x ARGB + 2x 12V RGB headers
//   2. Corsair Lighting Node CORE HID 1B1C:0C1A   fan LEDs
//   3. Corsair Vengeance RGB Pro  SMBus 0x59/0x5B two DIMMs (needs admin + PawnIO)
//
// Every controller has its own "static color" firmware mode, so we write once
// and the hardware holds the color. Nothing is streamed and nothing is polled.
#pragma once
#include <windows.h>

struct Rgb { BYTE r, g, b; };

// All return a Win32 error code; ERROR_SUCCESS means the hardware accepted it.
DWORD AuraApply(Rgb c, bool persist);
DWORD NodeApply(Rgb c);
DWORD RamApply(Rgb c, bool& ours);  // must run elevated. `ours`: this PC has those two modules

// Diagnostics (printf-style sink). Query-only: never changes a light.
typedef void (*LogFn)(const char* fmt, ...);
void AuraProbe(LogFn log);
void NodeProbe(LogFn log);
void RamProbe(LogFn log);
