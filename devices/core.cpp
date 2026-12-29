// SPDX-License-Identifier: GPL-2.0-or-later
// The parts of OpenRGB's application core that its drivers call into, reduced to
// what a program that sets one color and leaves needs: settings live in memory,
// there are no profiles, no server and no log files. Also a small PawnIO client,
// so PawnIOLib.dll isn't needed.
#include <winsock2.h>
#include <windows.h>
#include "ResourceManager.h"
#include "ProfileManager.h"
#include "SettingsManager.h"
#include "LogManager.h"
#include "core.h"
#include "PawnIOLib.h"
#include <stdarg.h>
#include <winioctl.h>

bool g_verbose = false, g_service = false;
int g_listed = 0;

// ---------------------------------------------------------------- log

LogManager::LogManager() {}
LogManager::~LogManager() {}
LogManager* LogManager::get() { static LogManager* m = new LogManager; return m; }
unsigned int LogManager::GetLogLevel() { return g_verbose ? LL_DEBUG : LL_FATAL; }
void LogManager::LogEntry(const char*, int, unsigned int level, const char* fmt, ...) {
    // DetectionManager catches what a driver throws, but then never finishes.
    if (strstr(fmt, "Unhandled exception in coroutine")) GiveUp();
    if (!g_verbose || level == LL_TRACE) return;
    va_list va;
    va_start(va, fmt);
    vfprintf(stderr, fmt, va);
    va_end(va);
    fputc('\n', stderr);
}

// ---------------------------------------------------------------- settings

static json& Store() { static json* j = new json(json::object()); return *j; }
static std::recursive_mutex& StoreLock() { static std::recursive_mutex* m = new std::recursive_mutex; return *m; }

// Detectors that need the rights of the service. Every other one runs as the user.
static bool NeedsService(const std::string& n) {
    static const char* const names[] = { "Gigabyte RGB", "MSI Function LED Super-IO", "MSI-RGB", "Valve Steam Machine",
        "Seagate Firecuda HDD", "XPG Spectrix S40G", "ASUS ROG Arion", "HP Omen 4-Zone Laptop Keyboard" };
    for (auto* s : names) if (n == s) return true;
    return false;
}

std::vector<std::string> g_disabled, g_only;

std::string Plain(std::string s) {
    for (char& ch : s) if ((unsigned char)ch < 32 || ch == '"' || ch == '\\') ch = ' ';
    return s;
}
static bool Wanted(const std::string& original) {
    const std::string name = Plain(original);
    for (auto& d : g_disabled)
        if (!d.empty() && d.back() == '*' ? name.compare(0, d.size() - 1, d, 0, d.size() - 1) == 0 : name == d) return false;
    return g_only.empty() || std::find(g_only.begin(), g_only.end(), name) != g_only.end();
}

SettingsManager::SettingsManager() : config_found(false) {}
SettingsManager::~SettingsManager() {}
json SettingsManager::GetSettings(std::string key) {
    std::lock_guard<std::recursive_mutex> l(StoreLock());
    json& s = Store();
    return s.contains(key) ? s[key] : json::object();
}
json SettingsManager::GetSettingsSchema(std::string) { return json::object(); }
void SettingsManager::RegisterSettingsSchema(std::string, std::string, json&) {}
void SettingsManager::RegisterSettingsSchemaComplete(std::string, std::string, json&, int, bool, bool) {}
void SettingsManager::RegisterSettingsSchemaIgnoreFilter(std::string, std::string, json&) {}
void SettingsManager::RegisterSettingsSchemaLocalOnly(std::string, std::string, json&) {}
void SettingsManager::RegisterSettingsSchemaOrder(std::string, std::string, json&, int) {}
void SettingsManager::ModifySettings(std::string, json, bool) {}
void SettingsManager::ModifySettingsFromJsonString(std::string, bool) {}
void SettingsManager::SetSettings(std::string key, json v, bool) {
    // DetectionManager stores the full list of detectors here just before it uses
    // it, which is the moment to choose which of them this process may run.
    if (key == "Detectors" && v.contains("detectors")) {
        const std::vector<std::string>& plain = PlainDetectors();
        for (auto& e : v["detectors"].items()) {
            bool isPlain = std::find(plain.begin(), plain.end(), e.key()) != plain.end();
            if (isPlain && NeedsService(e.key()) != g_service) e.value() = false;
            if (!Wanted(e.key())) e.value() = false;
        }
    }
    std::lock_guard<std::recursive_mutex> l(StoreLock());
    Store()[key] = v;
}
void SettingsManager::SetSettingsFromJsonString(std::string, bool) {}
void SettingsManager::SaveSettings() {}
void SettingsManager::LoadSettings(const filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return;
    json j = json::parse(in, nullptr, false, true);     // comments allowed, no exceptions
    if (!j.is_object()) { fprintf(stderr, "devices.json is not valid JSON\n"); return; }
    for (auto& group : j) {
        if (!group.is_object() || !group.contains("devices") || !group["devices"].is_array()) continue;
        for (auto& d : group["devices"]) g_listed += d.is_object();
    }
    if (j.contains("LIFXDevices") && j["LIFXDevices"].is_object() && j["LIFXDevices"]["devices"].is_array())
        for (auto& d : j["LIFXDevices"]["devices"]) {   // the driver doesn't cope with these being absent
            if (!d.is_object()) continue;
            if (!d.contains("name")) d["name"] = "LIFX";
            if (!d.contains("multizone")) d["multizone"] = false;
            if (!d.contains("extended_multizone")) d["extended_multizone"] = false;
        }
    Store() = j;
}

// ---------------------------------------------------------------- profiles (none)

ProfileManager::ProfileManager(const filesystem::path&) {}
ProfileManager::~ProfileManager() {}
void ProfileManager::ClearActiveProfile() {}
void ProfileManager::DeleteProfile(std::string) {}
std::string ProfileManager::GetActiveProfile() { return ""; }
std::vector<RGBController*> ProfileManager::GetControllerListFromProfileJson(json) { return {}; }
std::vector<RGBController*> ProfileManager::GetControllerListFromProfileName(std::string) { return {}; }
std::vector<RGBController*> ProfileManager::GetControllerListFromSavedConfiguration() { return {}; }
std::vector<std::string> ProfileManager::GetProfileList() { return {}; }
unsigned char* ProfileManager::GetProfileListDescription() { return nullptr; }
bool ProfileManager::LoadControllerFromListWithOptions(std::vector<RGBController*>&, RGBController*, bool, bool) { return false; }
bool ProfileManager::LoadControllerActiveProfile(RGBController*) { return false; }
bool ProfileManager::LoadControllerConfiguration(RGBController*) { return false; }
bool ProfileManager::LoadProfile(std::string) { return false; }
json ProfileManager::ReadProfileJSON(std::string) { return json::object(); }
bool ProfileManager::SaveProfile(std::string) { return false; }
bool ProfileManager::SaveProfileFromJSON(json) { return false; }
bool ProfileManager::SaveConfiguration() { return false; }
void ProfileManager::SetConfigurationDirectory(const filesystem::path&) {}
void ProfileManager::SetProfileListFromDescription(unsigned int, char*) {}
void ProfileManager::UpdateProfileList() {}

// ---------------------------------------------------------------- resource manager

ResourceManager::ResourceManager() : profile_manager(new ProfileManager({})), settings_manager(new SettingsManager) {}
ResourceManager::~ResourceManager() {}
ResourceManager* ResourceManager::get() { static ResourceManager* m = new ResourceManager; return m; }
SettingsManager* ResourceManager::GetSettingsManager() { return settings_manager; }
ProfileManager* ResourceManager::GetProfileManager() { return profile_manager; }
std::vector<RGBController*>& ResourceManager::GetRGBControllers() { return DetectionManager::get()->GetRGBControllers(); }
std::vector<i2c_smbus_interface*>& ResourceManager::GetI2CBuses() { return DetectionManager::get()->GetI2CBuses(); }

// ---------------------------------------------------------------- GPU libraries

// nvapi.cpp and i2c_smbus_amdadl.cpp load the graphics drivers through this. The
// service never does: graphics cards are handled in the user's own session.
extern "C" HMODULE WINAPI LoadGpuLibrary(LPCSTR name) {
    return g_service ? nullptr : LoadLibraryExA(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

// ---------------------------------------------------------------- PawnIO

static const DWORD kLoad = (DWORD)CTL_CODE(41394u, 0x821, METHOD_BUFFERED, FILE_ANY_ACCESS);
static const DWORD kExecute = (DWORD)CTL_CODE(41394u, 0x841, METHOD_BUFFERED, FILE_ANY_ACCESS);

STDAPI pawnio_version(PULONG v) { *v = 0; return g_service ? S_OK : E_ACCESSDENIED; }
STDAPI pawnio_open(PHANDLE out) {
    if (!g_service) return E_ACCESSDENIED;
    HANDLE h = CreateFileW(L"\\\\?\\GLOBALROOT\\Device\\PawnIO", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    *out = h;
    return S_OK;
}
STDAPI pawnio_load(HANDLE h, const UCHAR* blob, SIZE_T size) {
    DWORD got = 0;
    return DeviceIoControl(h, kLoad, (void*)blob, (DWORD)size, nullptr, 0, &got, nullptr) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}
STDAPI pawnio_execute(HANDLE h, PCSTR name, const ULONG64* in, SIZE_T inCount, PULONG64 out, SIZE_T outCount, PSIZE_T ret) {
    std::vector<ULONG64> req(4 + inCount);              // a 32-byte name, then the arguments
    strncpy_s((char*)req.data(), 32, name, _TRUNCATE);
    if (inCount) memcpy(req.data() + 4, in, inCount * sizeof(ULONG64));
    DWORD got = 0;
    BOOL ok = DeviceIoControl(h, kExecute, req.data(), (DWORD)(req.size() * sizeof(ULONG64)),
                              out, (DWORD)(outCount * sizeof(ULONG64)), &got, nullptr);
    if (ret) *ret = got / sizeof(ULONG64);
    return ok ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}
STDAPI pawnio_close(HANDLE h) { CloseHandle(h); return S_OK; }
