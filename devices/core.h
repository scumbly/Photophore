// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
#include <vector>
class RGBController;

extern bool g_verbose;                                  // log to stderr
extern bool g_service;                                  // running for the service: SMBus and other admin-only devices only
extern int g_listed;                                    // lights the user listed in devices.json
extern std::vector<std::string> g_disabled;             // skip detectors whose names start with one of these

const std::vector<std::string>& PlainDetectors();       // names of detectors that aren't tied to a USB or SMBus ID

struct Steady { bool ok; bool needsHost; int mode; };
// Puts a whole device on one color. needsHost: it only holds the color while this process runs.
Steady SetSteady(RGBController* c, unsigned char r, unsigned char g, unsigned char b);
