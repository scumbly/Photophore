// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
#include <vector>
class RGBController;

extern bool g_verbose;                                  // log to stderr
extern bool g_service;                                  // running for the service: SMBus and other admin-only devices only
extern int g_listed;                                    // lights the user listed in devices.json
extern std::vector<std::string> g_disabled;             // detectors to skip; a * at the end matches any ending
std::string Plain(std::string s);                      // a name as it's written to and read from Photophore
extern std::vector<std::string> g_only;                 // if not empty, the only ones to run

const std::vector<std::string>& PlainDetectors();       // names of detectors that aren't tied to a USB or SMBus ID

struct Steady { bool ok; bool needsHost; int mode; bool saves; };
// Puts a whole device on one color. needsHost: it only holds the color while this process runs.
// saves: it writes every color to its own memory.
Steady SetSteady(RGBController* c, unsigned char r, unsigned char g, unsigned char b);
// What SetSteady would do, without doing it.
Steady PlanSteady(RGBController* c);
// Ends the process because the driver at work can't go on.
void GiveUp();
