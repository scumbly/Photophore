// SPDX-License-Identifier: GPL-2.0-or-later
// Tells when Discord is in a voice call, from the microphone-use record Windows keeps for
// Settings > Privacy > Microphone. Read only; Windows signals the event when the record changes.
#pragma once
#include <windows.h>

void WatchCalls(bool on);
bool RearmCallWatch();       // call after the event fires; false if watching stopped
HANDLE CallEvent();          // null while not watching
bool DiscordInCall();
