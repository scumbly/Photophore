// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include "devices.h"
#define APP_NAME      L"Photophore"
#define SERVICE_NAME  L"PhotophoreRam"

// On-demand service for lights that need admin rights: runs only while it sets them.
int   RamServiceMain();                       // entry when launched by the SCM
DWORD RamViaService(COLORREF c, bool& ownRam, DeviceNames& found);   // called from the unelevated tray app

int  Install();        // unelevated front half; relaunches itself elevated
int  InstallElevated();
int  Uninstall();
int  UninstallElevated();
bool AutostartEnabled();
void SetAutostart(bool on);
