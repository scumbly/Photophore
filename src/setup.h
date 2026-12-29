// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#define APP_NAME      L"Photophore"
#define SERVICE_NAME  L"PhotophoreRam"

// On-demand RAM service: runs only for the ~0.1 s it takes to set the DIMMs.
int   RamServiceMain();                       // entry when launched by the SCM
DWORD RamViaService(COLORREF c);              // called from the unelevated tray app

int  Install();        // unelevated front half; relaunches itself elevated
int  InstallElevated();
int  Uninstall();
int  UninstallElevated();
bool AutostartEnabled();
void SetAutostart(bool on);
