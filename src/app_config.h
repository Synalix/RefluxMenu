#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <objbase.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")

namespace bb {

// Release version. Also embedded in RefluxMenu.exe / RefluxCore.dll as "<Name>Version=X.Y.Z;"
// so the launcher can read the real version of a file before installing it.
#define REFLUX_APP_VERSION "1.1.4"
constexpr const wchar_t* APP_NAME    = L"RefluxMenu";
constexpr const wchar_t* APP_VERSION = L"" REFLUX_APP_VERSION;
constexpr const char*    APP_VERSION_A = REFLUX_APP_VERSION;

// build.bat dev defines REFLUX_DEV_BUILD: shows a DEV badge and never updates itself from GitHub.
#ifdef REFLUX_DEV_BUILD
constexpr bool IS_DEV_BUILD = true;
#else
constexpr bool IS_DEV_BUILD = false;
#endif
constexpr const char*    DEFAULT_GITHUB_REPO = "Synalix/RefluxMenu";
constexpr const wchar_t* GAME_EXE    = L"PUKEY_GODDESS_SHOT_TRICK-Win64-Shipping.exe";
constexpr const wchar_t* STEAM_APP_ID = L"4150720";
constexpr const wchar_t* STEAM_LAUNCH_URL = L"steam://rungameid/4150720";
constexpr const wchar_t* CORE_DLL_NAME = L"RefluxCore.dll";
constexpr const wchar_t* DEFAULT_GAME_BIN =
    L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\PUKEY_GODDESS_SHOT_TRICK\\PUKEY_GODDESS_SHOT_TRICK\\Binaries\\Win64";

struct OffsetsConfig {
    std::string schemaVersion = "1.0.2";
    // Which Steam build of the game these offsets were made for, and a counter that goes up
    // each time offsets for that same build are corrected (see offsets/<build>.json in the repo).
    std::string gameBuild = "27430232";
    int offsetsVersion = 1;
    // "<PE TimeDateStamp>-<SizeOfImage>" of that build's exe. Recognizes the build of a copy
    // that has no Steam manifest ("" = unknown).
    std::string exeId = "8ED99CFF-93DE000";
    uintptr_t rvaRunManager   = 0x89A1348;
    uintptr_t rvaMatchManager = 0x899E630;
    uintptr_t rvaFNamePool    = 0x884DB10;

    // RunState chain: base -> +13D8 -> +108 -> +B0
    uintptr_t runOff1 = 0x13D8;
    uintptr_t runOff2 = 0x108;
    uintptr_t runOff3 = 0xB0;
    uintptr_t saveMirrorOff = 0x3D8;

    // MatchCtrl chain: base -> +9F0 -> +398
    uintptr_t matchOff1 = 0x9F0;
    uintptr_t matchOff2 = 0x398;
    uintptr_t playerFighterOff = 0xB0;
    uintptr_t femmeFighterOff  = 0xB8;
    uintptr_t intoxCompOff     = 0x340;
};

struct AppConfig {
    int panelX = 24;
    int panelY = 48;
    int opacityPercent = 92; // 55..100 (exact percent, zero rounding drift)
    bool autoSyncSave = true;
    bool keepOldVersions = true;
    bool autoCloseWithGame = true;
    bool spawnInBarOnStageEdit = true; // true = Bar (default), false = Match
    bool autoUpdate = false;           // false = Manual (an Update button appears), true = Auto (installs without asking)
    int toggleKey = VK_INSERT;
    int godModeKey = VK_F2;

    std::string offsetSource    = "official"; // "official" | "discovered"
    std::string githubRepo      = DEFAULT_GITHUB_REPO;

    std::string activeVersion   = "";
    std::string previousVersion = "";
    std::string pendingVersion  = "";
    bool pendingAttempted       = false;
    std::string gameBinDir      = "";
    std::string gameBuildOverride = ""; // "" = auto-detect the installed game build

    BYTE OpacityByte() const {
        int p = std::clamp(opacityPercent, 55, 100);
        return static_cast<BYTE>(std::clamp((p * 255 + 50) / 100, 140, 255));
    }

    bool UseDiscoveredOffsets() const {
        return offsetSource == "discovered";
    }
};

struct HealthRecord {
    std::string version;     // APP_VERSION compiled into the core that wrote this record
    std::string pendingTag;  // config.pendingVersion the core saw when it wrote this record
    bool loaded = false;
    bool pointersOk = false;
    uint64_t timestamp = 0;  // wall clock, FILETIME 100ns units
};

inline uint64_t WallClockNow() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

// --- Path utilities ---
inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], n);
    return out;
}

inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &out[0], n, nullptr, nullptr);
    return out;
}

inline bool FileExistsW(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

inline bool DirExistsW(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

inline void EnsureDirW(const std::wstring& path) {
    if (path.empty() || DirExistsW(path)) return;
    SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
}

inline std::wstring GetAppDataDir() {
    wchar_t buf[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, buf))) {
        std::wstring dir = std::wstring(buf) + L"\\" + APP_NAME;
        EnsureDirW(dir);
        return dir;
    }
    return L".";
}

inline std::wstring GetVersionsDir() {
    std::wstring dir = GetAppDataDir() + L"\\versions";
    EnsureDirW(dir);
    return dir;
}

inline std::wstring GetActiveDir() {
    std::wstring dir = GetAppDataDir() + L"\\active";
    EnsureDirW(dir);
    return dir;
}

inline std::wstring GetStagingDir() {
    std::wstring dir = GetAppDataDir() + L"\\staging";
    EnsureDirW(dir);
    return dir;
}

inline std::wstring GetSaveBackupsDir() {
    std::wstring dir = GetAppDataDir() + L"\\save_backups";
    EnsureDirW(dir);
    return dir;
}

// The launcher a self-update replaced, kept as a fallback (one version).
inline std::wstring GetLauncherBackupDir() {
    std::wstring dir = GetAppDataDir() + L"\\launcher_backup";
    EnsureDirW(dir);
    return dir;
}

inline std::wstring GetGameSaveDir() {
    PWSTR localLow = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppDataLow, 0, nullptr, &localLow)) && localLow) {
        out = std::wstring(localLow) + L"\\AllianceArts\\PUKEY_GODDESS_SHOT_TRICK";
        CoTaskMemFree(localLow);
    }
    return out;
}

inline std::wstring GetConfigPath()            { return GetAppDataDir() + L"\\config.json"; }
inline std::wstring GetOfficialOffsetsPath()   { return GetAppDataDir() + L"\\offsets_official.json"; }
inline std::wstring GetDiscoveredOffsetsPath() { return GetAppDataDir() + L"\\offsets_discovered.json"; }
inline std::wstring GetOffsetsPath()           { return GetOfficialOffsetsPath(); }
inline std::wstring GetHealthPath()            { return GetAppDataDir() + L"\\health.json"; }
inline std::wstring GetActiveCoreDllPath()     { return GetActiveDir() + L"\\" + CORE_DLL_NAME; }
inline std::wstring GetStagedCoreDllPath()     { return GetStagingDir() + L"\\" + CORE_DLL_NAME; }
inline std::wstring GetStagedOffsetsPath()     { return GetStagingDir() + L"\\offsets_official.json"; }

inline std::wstring GetModuleDir(HMODULE mod = nullptr) {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(mod, buf, MAX_PATH);
    std::wstring s(buf);
    size_t pos = s.find_last_of(L"\\/");
    return (pos != std::wstring::npos) ? s.substr(0, pos) : L".";
}

// --- Minimal JSON helpers (flat key-value objects, zero external deps) ---
inline std::string EscapeJson(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (uc < 0x20) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04X", uc);
            out += buf;
        } else out += c;
    }
    return out;
}

inline std::string ReadTextFile(const std::wstring& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return "";
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Writes to a temp file and swaps it in, so a reader in another process never sees a
// truncated/empty file (which LoadAppConfig would treat as "defaults" and save back).
inline bool WriteTextFile(const std::wstring& path, const std::string& content) {
    std::wstring tmp = path + L".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        f.flush();
        if (!f.good()) {
            f.close();
            DeleteFileW(tmp.c_str());
            return false;
        }
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

inline bool ExtractJsonString(const std::string& json, const std::string& key, std::string& out) {
    std::string needle = "\"" + key + "\"";
    size_t k = json.find(needle);
    if (k == std::string::npos) return false;
    size_t colon = json.find(':', k + needle.size());
    if (colon == std::string::npos) return false;
    size_t q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return false;
    std::string val;
    for (size_t i = q1 + 1; i < json.size(); ++i) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            char e = json[++i];
            switch (e) {
                case 'n': val += '\n'; break;
                case 'r': val += '\r'; break;
                case 't': val += '\t'; break;
                case 'b': val += '\b'; break;
                case 'f': val += '\f'; break;
                case 'u':
                    if (i + 4 < json.size()) {
                        unsigned long cp = std::strtoul(json.substr(i + 1, 4).c_str(), nullptr, 16);
                        val += (cp < 0x80) ? static_cast<char>(cp) : '?';
                        i += 4;
                    }
                    break;
                default: val += e; break; // \" \\ \/
            }
        } else if (json[i] == '"') {
            out = val;
            return true;
        } else {
            val += json[i];
        }
    }
    return false;
}

inline bool ExtractJsonInt(const std::string& json, const std::string& key, int64_t& out) {
    std::string needle = "\"" + key + "\"";
    size_t k = json.find(needle);
    if (k == std::string::npos) return false;
    size_t colon = json.find(':', k + needle.size());
    if (colon == std::string::npos) return false;
    const char* p = json.c_str() + colon + 1;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    char* end = nullptr;
    int64_t v = _strtoi64(p, &end, 0);
    if (end == p) return false;
    out = v;
    return true;
}

inline bool ExtractJsonBool(const std::string& json, const std::string& key, bool& out) {
    std::string needle = "\"" + key + "\"";
    size_t k = json.find(needle);
    if (k == std::string::npos) return false;
    size_t colon = json.find(':', k + needle.size());
    if (colon == std::string::npos) return false;
    size_t t = json.find_first_not_of(" \t\r\n", colon + 1);
    if (t == std::string::npos) return false;
    if (json.compare(t, 4, "true") == 0)  { out = true;  return true; }
    if (json.compare(t, 5, "false") == 0) { out = false; return true; }
    return false;
}

// --- Load / Save Config ---
inline AppConfig LoadAppConfig() {
    AppConfig cfg;
    cfg.gameBinDir = WideToUtf8(DEFAULT_GAME_BIN);
    std::string txt = ReadTextFile(GetConfigPath());
    if (txt.empty()) return cfg;

    int64_t iv = 0;
    if (ExtractJsonInt(txt, "panelX", iv)) cfg.panelX = static_cast<int>(iv);
    if (ExtractJsonInt(txt, "panelY", iv)) cfg.panelY = static_cast<int>(iv);
    if (ExtractJsonInt(txt, "opacityPercent", iv)) {
        cfg.opacityPercent = std::clamp(static_cast<int>(iv), 55, 100);
    } else if (ExtractJsonInt(txt, "opacity", iv)) {
        cfg.opacityPercent = std::clamp((static_cast<int>(iv) * 100 + 127) / 255, 55, 100);
    }
    if (ExtractJsonInt(txt, "toggleKey", iv) && iv > 0 && iv < 255) cfg.toggleKey = static_cast<int>(iv);
    if (ExtractJsonInt(txt, "godModeKey", iv) && iv > 0 && iv < 255) cfg.godModeKey = static_cast<int>(iv);
    ExtractJsonBool(txt, "autoSyncSave", cfg.autoSyncSave);
    ExtractJsonBool(txt, "keepOldVersions", cfg.keepOldVersions);
    ExtractJsonBool(txt, "autoCloseWithGame", cfg.autoCloseWithGame);
    ExtractJsonBool(txt, "spawnInBarOnStageEdit", cfg.spawnInBarOnStageEdit);
    ExtractJsonBool(txt, "autoUpdate", cfg.autoUpdate);

    std::string src;
    if (ExtractJsonString(txt, "offsetSource", src) && (src == "official" || src == "discovered")) {
        cfg.offsetSource = src;
    }
    std::string repo;
    if (ExtractJsonString(txt, "githubRepo", repo) && !repo.empty()) {
        cfg.githubRepo = repo;
    }

    ExtractJsonString(txt, "activeVersion", cfg.activeVersion);
    ExtractJsonString(txt, "previousVersion", cfg.previousVersion);
    ExtractJsonString(txt, "pendingVersion", cfg.pendingVersion);
    ExtractJsonBool(txt, "pendingAttempted", cfg.pendingAttempted);
    std::string gd;
    if (ExtractJsonString(txt, "gameBinDir", gd) && !gd.empty()) cfg.gameBinDir = gd;
    std::string gbo;
    if (ExtractJsonString(txt, "gameBuildOverride", gbo) &&
        gbo.find_first_not_of("0123456789") == std::string::npos) {
        cfg.gameBuildOverride = gbo;
    }
    return cfg;
}

inline bool SaveAppConfig(const AppConfig& cfg) {
    std::ostringstream ss;
    ss << "{\n"
       << "  \"panelX\": " << cfg.panelX << ",\n"
       << "  \"panelY\": " << cfg.panelY << ",\n"
       << "  \"opacityPercent\": " << cfg.opacityPercent << ",\n"
       << "  \"autoSyncSave\": " << (cfg.autoSyncSave ? "true" : "false") << ",\n"
       << "  \"keepOldVersions\": " << (cfg.keepOldVersions ? "true" : "false") << ",\n"
       << "  \"autoCloseWithGame\": " << (cfg.autoCloseWithGame ? "true" : "false") << ",\n"
       << "  \"spawnInBarOnStageEdit\": " << (cfg.spawnInBarOnStageEdit ? "true" : "false") << ",\n"
       << "  \"autoUpdate\": " << (cfg.autoUpdate ? "true" : "false") << ",\n"
       << "  \"toggleKey\": " << cfg.toggleKey << ",\n"
       << "  \"godModeKey\": " << cfg.godModeKey << ",\n"
       << "  \"offsetSource\": \"" << EscapeJson(cfg.offsetSource) << "\",\n"
       << "  \"githubRepo\": \"" << EscapeJson(cfg.githubRepo) << "\",\n"
       << "  \"activeVersion\": \"" << EscapeJson(cfg.activeVersion) << "\",\n"
       << "  \"previousVersion\": \"" << EscapeJson(cfg.previousVersion) << "\",\n"
       << "  \"pendingVersion\": \"" << EscapeJson(cfg.pendingVersion) << "\",\n"
       << "  \"pendingAttempted\": " << (cfg.pendingAttempted ? "true" : "false") << ",\n"
       << "  \"gameBinDir\": \"" << EscapeJson(cfg.gameBinDir) << "\",\n"
       << "  \"gameBuildOverride\": \"" << EscapeJson(cfg.gameBuildOverride) << "\"\n"
       << "}\n";
    return WriteTextFile(GetConfigPath(), ss.str());
}

// --- Cross-process config locking ---
// config.json is shared by RefluxMenu.exe, the in-game core, the version.dll stub and the
// updater thread. Each keeps its own in-memory copy, so whole-file saves from a stale copy
// used to undo the others' changes. All writers now take this lock, re-read the file and
// change only the fields they own.
class ConfigLock {
public:
    ConfigLock() {
        h_ = CreateMutexW(nullptr, FALSE, L"Local\\RefluxMenu_ConfigLock");
        if (h_) {
            DWORD r = WaitForSingleObject(h_, 5000);
            owned_ = (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED);
        }
    }
    ~ConfigLock() {
        if (h_) {
            if (owned_) ReleaseMutex(h_);
            CloseHandle(h_);
        }
    }
    ConfigLock(const ConfigLock&) = delete;
    ConfigLock& operator=(const ConfigLock&) = delete;

private:
    HANDLE h_ = nullptr;
    bool owned_ = false;
};

// Re-reads config.json under the lock, applies fn, writes it back.
inline bool MutateConfig(const std::function<void(AppConfig&)>& fn) {
    ConfigLock lk;
    AppConfig disk = LoadAppConfig();
    fn(disk);
    return SaveAppConfig(disk);
}

// UI preferences: owned by whichever overlay (launcher or in-game) the user is driving.
inline void CopyUiPrefs(const AppConfig& from, AppConfig& to) {
    to.panelX = from.panelX;
    to.panelY = from.panelY;
    to.opacityPercent = from.opacityPercent;
    to.autoSyncSave = from.autoSyncSave;
    to.keepOldVersions = from.keepOldVersions;
    to.autoCloseWithGame = from.autoCloseWithGame;
    to.spawnInBarOnStageEdit = from.spawnInBarOnStageEdit;
    to.autoUpdate = from.autoUpdate;
    to.toggleKey = from.toggleKey;
    to.godModeKey = from.godModeKey;
}

// Version / install state: owned by install, rollback, promotion, the stub and the updater.
inline void CopyVersionState(const AppConfig& from, AppConfig& to) {
    to.activeVersion = from.activeVersion;
    to.previousVersion = from.previousVersion;
    to.pendingVersion = from.pendingVersion;
    to.pendingAttempted = from.pendingAttempted;
    to.offsetSource = from.offsetSource;
    to.gameBinDir = from.gameBinDir;
    to.gameBuildOverride = from.gameBuildOverride;
}

inline bool SaveUiPrefs(const AppConfig& cfg) {
    return MutateConfig([&](AppConfig& disk) { CopyUiPrefs(cfg, disk); });
}

inline bool SaveVersionState(const AppConfig& cfg) {
    return MutateConfig([&](AppConfig& disk) { CopyVersionState(cfg, disk); });
}

// Pulls the latest version/install state from disk into an in-memory copy.
inline void RefreshVersionState(AppConfig& cfg) {
    ConfigLock lk;
    AppConfig disk = LoadAppConfig();
    CopyVersionState(disk, cfg);
}

// --- Load / Save Offsets (Separate Official & Auto-Discovered files) ---
inline bool SaveOffsetsConfig(const OffsetsConfig& o, const std::wstring& path) {
    char buf[1280];
    std::snprintf(
        buf, sizeof(buf),
        "{\n"
        "  \"schemaVersion\": \"%s\",\n"
        "  \"gameBuild\": \"%s\",\n"
        "  \"offsetsVersion\": %d,\n"
        "  \"exeId\": \"%s\",\n"
        "  \"rvaRunManager\": \"0x%llX\",\n"
        "  \"rvaMatchManager\": \"0x%llX\",\n"
        "  \"rvaFNamePool\": \"0x%llX\",\n"
        "  \"runOff1\": \"0x%llX\",\n"
        "  \"runOff2\": \"0x%llX\",\n"
        "  \"runOff3\": \"0x%llX\",\n"
        "  \"saveMirrorOff\": \"0x%llX\",\n"
        "  \"matchOff1\": \"0x%llX\",\n"
        "  \"matchOff2\": \"0x%llX\",\n"
        "  \"playerFighterOff\": \"0x%llX\",\n"
        "  \"femmeFighterOff\": \"0x%llX\",\n"
        "  \"intoxCompOff\": \"0x%llX\"\n"
        "}\n",
        o.schemaVersion.c_str(),
        o.gameBuild.c_str(),
        o.offsetsVersion,
        o.exeId.c_str(),
        static_cast<unsigned long long>(o.rvaRunManager),
        static_cast<unsigned long long>(o.rvaMatchManager),
        static_cast<unsigned long long>(o.rvaFNamePool),
        static_cast<unsigned long long>(o.runOff1),
        static_cast<unsigned long long>(o.runOff2),
        static_cast<unsigned long long>(o.runOff3),
        static_cast<unsigned long long>(o.saveMirrorOff),
        static_cast<unsigned long long>(o.matchOff1),
        static_cast<unsigned long long>(o.matchOff2),
        static_cast<unsigned long long>(o.playerFighterOff),
        static_cast<unsigned long long>(o.femmeFighterOff),
        static_cast<unsigned long long>(o.intoxCompOff)
    );
    return WriteTextFile(path, buf);
}

// Parses an offsets JSON document. Returns false if it is not one (no rvaRunManager).
inline bool ParseOffsetsJson(const std::string& txt, OffsetsConfig& o) {
    if (txt.find("\"rvaRunManager\"") == std::string::npos) return false;
    auto readHex = [&](const char* key, uintptr_t& dst) {
        std::string s;
        if (ExtractJsonString(txt, key, s) && !s.empty()) {
            dst = static_cast<uintptr_t>(_strtoui64(s.c_str(), nullptr, 0));
        }
    };
    ExtractJsonString(txt, "schemaVersion", o.schemaVersion);
    ExtractJsonString(txt, "gameBuild", o.gameBuild);
    // Files written before exeId existed: known for the built-in build, unknown for any other.
    if (!ExtractJsonString(txt, "exeId", o.exeId)) {
        const OffsetsConfig builtIn;
        o.exeId = (o.gameBuild == builtIn.gameBuild) ? builtIn.exeId : std::string();
    }
    // offsetsVersion is a bare JSON number.
    size_t k = txt.find("\"offsetsVersion\"");
    if (k != std::string::npos) {
        size_t c = txt.find(':', k);
        if (c != std::string::npos) o.offsetsVersion = std::atoi(txt.c_str() + c + 1);
    }
    readHex("rvaRunManager", o.rvaRunManager);
    readHex("rvaMatchManager", o.rvaMatchManager);
    readHex("rvaFNamePool", o.rvaFNamePool);
    readHex("runOff1", o.runOff1);
    readHex("runOff2", o.runOff2);
    readHex("runOff3", o.runOff3);
    readHex("saveMirrorOff", o.saveMirrorOff);
    readHex("matchOff1", o.matchOff1);
    readHex("matchOff2", o.matchOff2);
    readHex("playerFighterOff", o.playerFighterOff);
    readHex("femmeFighterOff", o.femmeFighterOff);
    readHex("intoxCompOff", o.intoxCompOff);
    return o.rvaRunManager != 0;
}

inline OffsetsConfig LoadOffsetsFromFile(const std::wstring& path, bool createDefaultIfMissing) {
    OffsetsConfig o;
    std::string txt = ReadTextFile(path);
    std::string schema;
    ExtractJsonString(txt, "schemaVersion", schema);
    if (txt.empty() || schema == "1.0.0" || schema == "1.0.1") {
        // Missing file, or legacy pre-FNamePool schema: use (and write) the built-in defaults.
        if (createDefaultIfMissing) SaveOffsetsConfig(o, path);
        return o;
    }
    OffsetsConfig parsed;
    if (ParseOffsetsJson(txt, parsed)) o = parsed;
    return o;
}

// The Steam manifest a Binaries\Win64 folder belongs to (its library's appmanifest_<appid>.acf),
// or "" when the folder is not inside a Steam library.
inline std::wstring SteamManifestFor(const std::wstring& bin) {
    std::wstring lower = bin;
    for (auto& ch : lower) ch = static_cast<wchar_t>(towlower(ch));
    size_t pos = lower.find(L"\\steamapps\\common\\");
    if (pos == std::wstring::npos) return L"";
    return bin.substr(0, pos) + L"\\steamapps\\appmanifest_" + STEAM_APP_ID + L".acf";
}

// Steam build id of the installed game, or "" if this folder is not the copy Steam manages
// (a second folder next to it has the same manifest path but another "installdir").
inline std::string GetInstalledGameBuildId(const std::string& gameBinDirUtf8) {
    std::wstring bin = Utf8ToWide(gameBinDirUtf8);
    std::wstring manifest = SteamManifestFor(bin);
    if (manifest.empty()) return "";
    std::string acf = ReadTextFile(manifest);
    std::string id, dir;
    if (acf.empty()) return "";
    auto value = [&](const char* key) {
        size_t k = acf.find(key);
        if (k == std::string::npos) return std::string();
        size_t q1 = acf.find('"', k + strlen(key));
        size_t q2 = (q1 == std::string::npos) ? q1 : acf.find('"', q1 + 1);
        return (q2 == std::string::npos) ? std::string() : acf.substr(q1 + 1, q2 - q1 - 1);
    };
    id = value("\"buildid\"");
    dir = value("\"installdir\"");
    if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos) return "";
    std::wstring root = manifest.substr(0, manifest.find_last_of(L'\\')) + L"\\common\\" + Utf8ToWide(dir) + L"\\";
    if (bin.size() < root.size() || _wcsnicmp(bin.c_str(), root.c_str(), root.size()) != 0) return "";
    return id;
}

inline OffsetsConfig LoadOffsetsConfig(const std::string& source = "official") {
    if (source == "discovered" && FileExistsW(GetDiscoveredOffsetsPath())) {
        return LoadOffsetsFromFile(GetDiscoveredOffsetsPath(), false);
    }
    return LoadOffsetsFromFile(GetOfficialOffsetsPath(), true);
}

// --- Health Verification Record ---
inline bool WriteHealthRecord(const HealthRecord& h) {
    std::ostringstream ss;
    ss << "{\n"
       << "  \"version\": \"" << EscapeJson(h.version) << "\",\n"
       << "  \"pendingTag\": \"" << EscapeJson(h.pendingTag) << "\",\n"
       << "  \"loaded\": " << (h.loaded ? "true" : "false") << ",\n"
       << "  \"pointersOk\": " << (h.pointersOk ? "true" : "false") << ",\n"
       << "  \"timestamp\": " << h.timestamp << "\n"
       << "}\n";
    return WriteTextFile(GetHealthPath(), ss.str());
}

inline HealthRecord ReadHealthRecord() {
    HealthRecord h;
    std::string txt = ReadTextFile(GetHealthPath());
    if (txt.empty()) return h;
    ExtractJsonString(txt, "version", h.version);
    ExtractJsonString(txt, "pendingTag", h.pendingTag);
    ExtractJsonBool(txt, "loaded", h.loaded);
    ExtractJsonBool(txt, "pointersOk", h.pointersOk);
    int64_t ts = 0;
    if (ExtractJsonInt(txt, "timestamp", ts)) h.timestamp = static_cast<uint64_t>(ts);
    return h;
}

// True if version string a ("X.Y.Z", optional leading v) is newer than b.
inline bool VersionIsNewer(const std::string& a, const std::string& b) {
    auto parse = [](std::string s) {
        if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
        int v[3] = { 0, 0, 0 };
        sscanf_s(s.c_str(), "%d.%d.%d", &v[0], &v[1], &v[2]);
        return std::vector<int>{ v[0], v[1], v[2] };
    };
    auto x = parse(a), y = parse(b);
    for (int i = 0; i < 3; ++i) {
        if (x[i] != y[i]) return x[i] > y[i];
    }
    return false;
}

// Returns the newer of two version strings ("" counts as oldest).
inline std::string NewerVersion(const std::string& a, const std::string& b) {
    return VersionIsNewer(b, a) ? b : a;
}

// Reads the "<name>Version=X.Y.Z;" stamp compiled into RefluxMenu.exe / RefluxCore.dll.
// The key is built at run time so the reader's own code never contains a match.
inline std::string FindEmbeddedVersion(const std::string& data, const char* name) {
    std::string key = std::string(name) + "Version=";
    for (size_t pos = data.find(key); pos != std::string::npos; pos = data.find(key, pos + 1)) {
        size_t s = pos + key.size();
        size_t e = data.find(';', s);
        if (e == std::string::npos || e == s || e - s > 16) continue;
        std::string v = data.substr(s, e - s);
        if (v.find_first_not_of("0123456789.") == std::string::npos) return v;
    }
    return "";
}

inline std::string ReadEmbeddedVersion(const std::wstring& path, const char* name) {
    return FileExistsW(path) ? FindEmbeddedVersion(ReadTextFile(path), name) : std::string();
}

// --- Single-file launcher: the two DLLs travel inside RefluxMenu.exe as RCDATA resources ---
// (src/app.rc), used only for the first install. Updates always download the DLLs from the
// release (github_updater.h) and install them straight away; nothing downloaded is kept.
constexpr int IDR_EMBEDDED_CORE = 101; // RefluxCore.dll
constexpr int IDR_EMBEDDED_STUB = 102; // version.dll

inline bool LoadRcData(HMODULE mod, int id, std::string& out) {
    out.clear();
    if (!mod) return false;
    HRSRC r = FindResourceW(mod, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    if (!r) return false;
    DWORD size = SizeofResource(mod, r);
    HGLOBAL h = LoadResource(mod, r);
    const void* p = h ? LockResource(h) : nullptr;
    if (!p || size < 2) return false;
    out.assign(static_cast<const char*>(p), size);
    return true;
}

inline bool LooksLikePe(const std::string& b) {
    return b.size() >= 4096 && b[0] == 'M' && b[1] == 'Z';
}

inline std::wstring GetPayloadDir() {
    std::wstring dir = GetAppDataDir() + L"\\payload";
    EnsureDirW(dir);
    return dir;
}

// Deletes payload folders of other versions (in-use files simply fail to delete).
inline void PrunePayloads(const std::string& keepVersion) {
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((GetPayloadDir() + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || n == L"." || n == L".." || n == Utf8ToWide(keepVersion)) continue;
        std::wstring old = GetPayloadDir() + L"\\" + n;
        DeleteFileW((old + L"\\" + CORE_DLL_NAME).c_str());
        DeleteFileW((old + L"\\version.dll").c_str());
        RemoveDirectoryW(old.c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Writes the RefluxCore.dll and version.dll built into this exe to payload\<version>\ for the
// first install (files next to the exe are only used by builds without them). The core must
// carry this launcher's version stamp, so Install can never pick up a mismatched core.
inline bool PrepareLauncherPayload(HMODULE exe, const std::string& version, std::wstring& coreOut,
                                   std::wstring& stubOut, std::wstring& err) {
    std::wstring dir = GetPayloadDir() + L"\\" + Utf8ToWide(version);
    struct Item { int id; const wchar_t* name; const char* stamp; std::wstring* out; };
    Item items[] = { { IDR_EMBEDDED_CORE, CORE_DLL_NAME, "RefluxCore", &coreOut },
                     { IDR_EMBEDDED_STUB, L"version.dll", nullptr, &stubOut } };
    std::wstring side = GetModuleDir(exe);
    for (Item& it : items) {
        std::string bytes;
        bool embedded = LoadRcData(exe, it.id, bytes);
        if (!embedded) {
            std::wstring loose = side + L"\\" + it.name;
            if (!FileExistsW(loose)) {
                err = std::wstring(it.name) + L" is missing from this RefluxMenu.exe: download it again.";
                return false;
            }
            bytes = ReadTextFile(loose);
        }
        if (!LooksLikePe(bytes)) {
            err = std::wstring(it.name) + L" inside RefluxMenu.exe is damaged: download it again.";
            return false;
        }
        if (it.stamp && FindEmbeddedVersion(bytes, it.stamp) != version) {
            err = std::wstring(it.name) + L" doesn't match this RefluxMenu.exe (v" + Utf8ToWide(version) +
                  L"): download it again.";
            return false;
        }
        EnsureDirW(dir);
        std::wstring dst = dir + L"\\" + it.name;
        if (!(FileExistsW(dst) && ReadTextFile(dst) == bytes) && !WriteTextFile(dst, bytes)) {
            err = L"Could not unpack " + std::wstring(it.name) + L" to " + dir;
            return false;
        }
        *it.out = dst;
    }
    PrunePayloads(version);
    return true;
}

// --- Game detection (install folder + Steam build) ---
struct GameDetection {
    std::string binDir;      // ...\Binaries\Win64, "" if not found
    std::string build;       // game build id, "" if unknown
    bool steam = false;      // the copy Steam manages
    uint64_t stamp = 0;      // exe + manifest write times: unchanged = nothing to re-read
};

inline std::wstring ReadSteamPath() {
    wchar_t buf[MAX_PATH] = {};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ,
                     nullptr, buf, &sz) != ERROR_SUCCESS) {
        sz = sizeof(buf);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath",
                         RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) {
            return L"";
        }
    }
    std::wstring p(buf);
    for (auto& ch : p) if (ch == L'/') ch = L'\\';
    return p;
}

// Every `"<key>"  "<value>"` pair in a Valve KeyValues (.vdf / .acf) file.
inline std::vector<std::string> VdfValues(const std::string& txt, const std::string& key) {
    std::vector<std::string> out;
    std::string needle = "\"" + key + "\"";
    for (size_t k = txt.find(needle); k != std::string::npos; k = txt.find(needle, k + 1)) {
        size_t q1 = txt.find('"', k + needle.size());
        if (q1 == std::string::npos) break;
        size_t nl = txt.find('\n', k);
        if (nl != std::string::npos && q1 > nl) continue; // key without a value on the same line
        std::string v;
        size_t i = q1 + 1;
        for (; i < txt.size() && txt[i] != '"'; ++i) {
            if (txt[i] == '\\' && i + 1 < txt.size()) ++i;
            v += txt[i];
        }
        out.push_back(v);
    }
    return out;
}

inline bool GameExeIn(const std::wstring& binDir) {
    return !binDir.empty() && FileExistsW(binDir + L"\\" + GAME_EXE);
}

// Searches every Steam library for the game's Binaries\Win64 folder ("" if not installed).
inline std::string FindGameInSteamLibraries() {
    std::wstring steam = ReadSteamPath();
    if (steam.empty()) return "";
    std::vector<std::string> libs = VdfValues(ReadTextFile(steam + L"\\steamapps\\libraryfolders.vdf"), "path");
    libs.insert(libs.begin(), WideToUtf8(steam));
    for (const auto& lib : libs) {
        std::wstring sa = Utf8ToWide(lib) + L"\\steamapps";
        std::vector<std::string> dirs = VdfValues(ReadTextFile(sa + L"\\appmanifest_" + STEAM_APP_ID + L".acf"), "installdir");
        if (dirs.empty()) continue;
        std::wstring bin = sa + L"\\common\\" + Utf8ToWide(dirs[0]) + L"\\PUKEY_GODDESS_SHOT_TRICK\\Binaries\\Win64";
        if (GameExeIn(bin)) return WideToUtf8(bin);
    }
    return "";
}

// --- Offsets per game build: %APPDATA%\RefluxMenu\offsets\<build>.json ---
inline std::wstring GetOffsetsCacheDir() {
    std::wstring dir = GetAppDataDir() + L"\\offsets";
    EnsureDirW(dir);
    return dir;
}

inline bool IsBuildId(const std::string& s) {
    return !s.empty() && s.size() <= 16 && s.find_first_not_of("0123456789") == std::string::npos;
}

inline void CacheOffsetsForBuild(const OffsetsConfig& o) {
    if (IsBuildId(o.gameBuild)) SaveOffsetsConfig(o, GetOffsetsCacheDir() + L"\\" + Utf8ToWide(o.gameBuild) + L".json");
}

// Offsets known locally for a build: the cached file, else the built-in defaults if they are for it.
inline bool LoadOffsetsForBuild(const std::string& build, OffsetsConfig& out) {
    OffsetsConfig o;
    o.gameBuild.clear();
    if (IsBuildId(build) &&
        ParseOffsetsJson(ReadTextFile(GetOffsetsCacheDir() + L"\\" + Utf8ToWide(build) + L".json"), o) &&
        o.gameBuild == build) {
        out = o;
        return true;
    }
    OffsetsConfig builtIn;
    if (builtIn.gameBuild == build) {
        out = builtIn;
        return true;
    }
    return false;
}

// Builds that have offsets on this PC, newest build id first.
inline std::vector<std::string> ListLocalOffsetBuilds() {
    std::vector<std::string> out = { OffsetsConfig{}.gameBuild };
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((GetOffsetsCacheDir() + L"\\*.json").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring n = fd.cFileName;
            std::string b = WideToUtf8(n.substr(0, n.size() - 5));
            if (IsBuildId(b) && std::find(out.begin(), out.end(), b) == out.end()) out.push_back(b);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return a.size() != b.size() ? a.size() > b.size() : a > b;
    });
    return out;
}

// "<PE TimeDateStamp>-<SizeOfImage>" from the exe header, "" if it can't be read.
inline std::string ReadExeId(const std::wstring& exe) {
    std::ifstream f(exe, std::ios::binary);
    char b[4096] = {};
    f.read(b, sizeof(b));
    if (f.gcount() != sizeof(b)) return "";
    auto u32 = [&](size_t o) { uint32_t v = 0; memcpy(&v, b + o, 4); return v; };
    uint32_t pe = u32(0x3C);
    if (b[0] != 'M' || b[1] != 'Z' || pe > sizeof(b) - 0x60 || u32(pe) != 0x00004550) return "";
    char out[32];
    std::snprintf(out, sizeof(out), "%X-%X", u32(pe + 8), u32(pe + 0x50));
    return out;
}

// Build of any copy of the game: Steam's manifest, else the exe compared with known builds.
// A Steam copy never gets to the exe check.
inline std::string DetectInstallBuild(const std::string& binDir) {
    std::string build = GetInstalledGameBuildId(binDir);
    if (!build.empty()) return build;
    std::string id = ReadExeId(Utf8ToWide(binDir) + L"\\" + GAME_EXE);
    if (id.empty()) return "";
    for (const auto& b : ListLocalOffsetBuilds()) {
        OffsetsConfig o;
        if (LoadOffsetsForBuild(b, o) && o.exeId == id) return b;
    }
    return "";
}

inline uint64_t FileWriteTime(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return 0;
    return (static_cast<uint64_t>(d.ftLastWriteTime.dwHighDateTime) << 32) | d.ftLastWriteTime.dwLowDateTime;
}

// Two file attribute lookups. 0 = the game is not in this folder (any more).
inline uint64_t InstallStamp(const std::string& binDir) {
    std::wstring bin = Utf8ToWide(binDir);
    uint64_t exe = bin.empty() ? 0 : FileWriteTime(bin + L"\\" + GAME_EXE);
    if (!exe) return 0;
    std::wstring manifest = SteamManifestFor(bin);
    return manifest.empty() ? exe : exe * 31 + FileWriteTime(manifest);
}

// The remembered folder is used as it is while the game is still there; Steam's libraries are
// only searched when it is not (first run with a custom library, or the game was moved).
inline GameDetection DetectGame(const std::string& configuredBinDir) {
    GameDetection d;
    d.binDir = GameExeIn(Utf8ToWide(configuredBinDir)) ? configuredBinDir : FindGameInSteamLibraries();
    if (d.binDir.empty()) return d;
    d.stamp = InstallStamp(d.binDir);
    d.steam = !GetInstalledGameBuildId(d.binDir).empty();
    d.build = DetectInstallBuild(d.binDir);
    return d;
}

// The Binaries\Win64 folder for a folder the user picked (game root, or anything down to Win64).
inline std::string ResolvePickedFolder(std::wstring dir) {
    while (!dir.empty() && dir.back() == L'\\') dir.pop_back();
    const std::wstring name = L"\\PUKEY_GODDESS_SHOT_TRICK", bin = L"\\Binaries\\Win64";
    for (const std::wstring& sub : { std::wstring(), std::wstring(L"\\Win64"), bin, name + bin, name + name + bin }) {
        if (GameExeIn(dir + sub)) return WideToUtf8(dir + sub);
    }
    return "";
}

// --- Known installs: %APPDATA%\RefluxMenu\installs.txt, one "<auto-start 0|1>|<folder>" per line ---
// Kept out of config.json because older cores rewrite that file and would drop fields they don't
// know. The selected install is config.json's gameBinDir. Written by the launcher only.
struct GameInstall {
    std::string binDir;
    bool autoStart = false; // Auto-Start was installed here and not uninstalled
};

inline bool SameDir(const std::string& a, const std::string& b) {
    return _wcsicmp(Utf8ToWide(a).c_str(), Utf8ToWide(b).c_str()) == 0;
}

inline std::vector<GameInstall> LoadInstalls() {
    std::vector<GameInstall> out;
    std::istringstream in(ReadTextFile(GetAppDataDir() + L"\\installs.txt"));
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() > 2 && line[1] == '|') out.push_back({ line.substr(2), line[0] == '1' });
    }
    return out;
}

// Adds the install if it is new; autoStart: 1 / 0 sets the mark, -1 leaves it.
inline void RememberInstall(const std::string& binDir, int autoStart = -1) {
    if (binDir.empty()) return;
    ConfigLock lk;
    std::vector<GameInstall> all = LoadInstalls();
    auto it = std::find_if(all.begin(), all.end(), [&](const GameInstall& i) { return SameDir(i.binDir, binDir); });
    bool changed = (it == all.end());
    if (changed) it = all.insert(all.end(), { binDir, false });
    if (autoStart >= 0 && it->autoStart != (autoStart == 1)) {
        it->autoStart = (autoStart == 1);
        changed = true;
    }
    if (!changed) return;
    std::string txt;
    for (const auto& i : all) txt += std::string(i.autoStart ? "1|" : "0|") + i.binDir + "\n";
    WriteTextFile(GetAppDataDir() + L"\\installs.txt", txt);
}

// Makes the offsets for `build` the active official offsets. False if none are known locally.
inline bool ApplyOffsetsForBuild(const std::string& build) {
    OffsetsConfig o;
    if (!LoadOffsetsForBuild(build, o)) return false;
    return SaveOffsetsConfig(o, GetOfficialOffsetsPath());
}

// The build the offsets should match: the user's pick, else the detected one.
inline std::string EffectiveGameBuild(const AppConfig& cfg) {
    return !cfg.gameBuildOverride.empty() ? cfg.gameBuildOverride : DetectInstallBuild(cfg.gameBinDir);
}

// --- Process Helper ---
inline bool IsGameProcessRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, GAME_EXE) == 0) {
                found = true;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

// --- Safe Versioned Install / Verify / Rollback / Uninstall (Two-Stage: Stub + Core) ---
inline std::wstring GetGameDllPath(const AppConfig& cfg) {
    return Utf8ToWide(cfg.gameBinDir) + L"\\version.dll";
}

// True for our own version.dll (it names the core's entry point). Other mods use the same file
// name, and theirs must never be overwritten or deleted. Reads the file only when it changed.
inline bool IsRefluxStub(const std::wstring& path) {
    thread_local std::wstring lastPath;
    thread_local uint64_t lastTime = 0;
    thread_local bool lastOurs = false;
    uint64_t t = FileWriteTime(path);
    if (!t) return false;
    if (t != lastTime || path != lastPath) {
        lastOurs = ReadTextFile(path).find("RefluxCoreRun") != std::string::npos;
        lastPath = path;
        lastTime = t;
    }
    return lastOurs;
}

inline bool IsInstalledInDir(const std::string& binDir) {
    return IsRefluxStub(Utf8ToWide(binDir) + L"\\version.dll") && FileExistsW(GetActiveCoreDllPath());
}
inline bool IsInstalledInGame(const AppConfig& cfg) { return IsInstalledInDir(cfg.gameBinDir); }

// Up to v1.1.3 one marker file stood for the only install there was: hand it to that install.
inline void MigrateInstallMarker(const std::string& binDir) {
    std::wstring marker = GetAppDataDir() + L"\\installed.marker";
    if (!FileExistsW(marker)) return;
    RememberInstall(binDir, 1);
    DeleteFileW(marker.c_str());
}

// Auto-Start was installed here but its files are gone: something else (almost always
// antivirus) deleted them.
inline bool InstallFilesWereRemoved(const std::string& binDir) {
    if (IsInstalledInDir(binDir)) return false;
    for (const auto& i : LoadInstalls()) if (i.autoStart && SameDir(i.binDir, binDir)) return true;
    return false;
}

// Another copy of the game that has Auto-Start ("" if none). All copies share one core.
inline std::string OtherAutoStartDir(const std::string& binDir) {
    for (const auto& i : LoadInstalls()) {
        if (i.autoStart && !SameDir(i.binDir, binDir) && IsInstalledInDir(i.binDir)) return i.binDir;
    }
    return "";
}

// A health record vouches for the pending version if the core that wrote it either carries
// that version number or was loaded while that version was pending (the stub deletes
// health.json before loading a newly applied core, so any record present came from it).
inline bool HealthVouchesFor(const HealthRecord& h, const std::string& pending) {
    if (pending.empty() || !h.loaded || !h.pointersOk) return false;
    return h.version == pending || h.pendingTag == pending;
}

// Promotes a pending update to default ONLY once health.json confirms BOTH loaded AND pointersOk.
inline bool CheckAndPromotePendingUpdate(AppConfig& cfg) {
    ConfigLock lk;
    RefreshVersionState(cfg);
    if (cfg.pendingVersion.empty()) return false;
    HealthRecord h = ReadHealthRecord();
    if (!HealthVouchesFor(h, cfg.pendingVersion)) return false;

    if (!cfg.activeVersion.empty() && cfg.activeVersion != cfg.pendingVersion) {
        cfg.previousVersion = cfg.activeVersion;
    }
    cfg.activeVersion = cfg.pendingVersion;
    cfg.pendingVersion.clear();
    cfg.pendingAttempted = false;
    cfg.offsetSource = "official";
    SaveVersionState(cfg);
    return true;
}

// Archives the currently active core under versions\v<activeVersion>.
inline std::string ArchiveActiveCore(const AppConfig& cfg) {
    std::wstring activeCore = GetActiveCoreDllPath();
    if (!FileExistsW(activeCore)) return "";
    std::string backupTag = cfg.activeVersion.empty() ? "prev" : cfg.activeVersion;
    std::wstring backupDir = GetVersionsDir() + L"\\v" + Utf8ToWide(backupTag);
    EnsureDirW(backupDir);
    CopyFileW(activeCore.c_str(), (backupDir + L"\\" + CORE_DLL_NAME).c_str(), FALSE);
    if (FileExistsW(GetOfficialOffsetsPath())) {
        CopyFileW(GetOfficialOffsetsPath().c_str(), (backupDir + L"\\offsets_official.json").c_str(), FALSE);
    }
    return backupTag;
}

inline bool SafeInstallOrUpdate(AppConfig& cfg, const std::wstring& sourceStubDllPath,
                                const std::wstring& sourceCoreDllPath,
                                const std::string& newVersion, std::wstring& outMsg,
                                const std::string& targetDir = "") { // "" = the selected install
    ConfigLock lk;
    RefreshVersionState(cfg);

    if (!FileExistsW(sourceStubDllPath)) {
        outMsg = L"version.dll could not be prepared: download RefluxMenu.exe again.";
        return false;
    }
    if (!FileExistsW(sourceCoreDllPath)) {
        outMsg = L"RefluxCore.dll could not be prepared: download RefluxMenu.exe again.";
        return false;
    }
    std::wstring gameBin = Utf8ToWide(targetDir.empty() ? cfg.gameBinDir : targetDir);
    if (!DirExistsW(gameBin)) {
        outMsg = L"Game Binaries\\Win64 folder not found.";
        return false;
    }

    // Never install something older than what is already installed or staged, and only a core
    // whose embedded version is really the one being installed.
    std::string fileVer = ReadEmbeddedVersion(sourceCoreDllPath, "RefluxCore");
    if (fileVer.empty()) {
        outMsg = L"RefluxCore.dll has no version stamp: download RefluxMenu.exe again.";
        return false;
    }
    if (fileVer != newVersion) {
        outMsg = L"RefluxCore.dll is v" + Utf8ToWide(fileVer) + L", not v" +
                 Utf8ToWide(newVersion) + L": download RefluxMenu.exe again.";
        return false;
    }
    std::string installedVer = NewerVersion(cfg.activeVersion, cfg.pendingVersion);
    std::string stagedVer = ReadEmbeddedVersion(GetStagedCoreDllPath(), "RefluxCore");
    if (VersionIsNewer(stagedVer, installedVer)) installedVer = stagedVer;
    if (VersionIsNewer(installedVer, newVersion)) {
        outMsg = L"Installed v" + Utf8ToWide(installedVer) + L" is newer than v" + Utf8ToWide(newVersion) +
                 L": nothing changed.";
        return false;
    }

    std::wstring dstStub = gameBin + L"\\version.dll";
    const bool hadStub = FileExistsW(dstStub);
    if (hadStub && !IsRefluxStub(dstStub)) {
        outMsg = L"Another mod already uses version.dll here";
        return false;
    }
    std::wstring activeCore = GetActiveCoreDllPath();
    bool gameRunning = IsGameProcessRunning();

    // Re-installing the version that is already active and verified is a plain file refresh:
    // it must not re-open a pending check (which could roll back a known-good build).
    bool sameVersion = !cfg.activeVersion.empty() && cfg.activeVersion == newVersion;
    bool firstInstall = cfg.activeVersion.empty();

    // 1. Install/update permanent tiny version.dll stub into game folder (only needs game closed if replacing)
    if (!FileExistsW(dstStub)) {
        std::wstring tmpStub = dstStub + L".tmp";
        if (!CopyFileW(sourceStubDllPath.c_str(), tmpStub.c_str(), FALSE) ||
            !MoveFileExW(tmpStub.c_str(), dstStub.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(tmpStub.c_str());
            outMsg = L"Failed to install version.dll stub (close game or check permissions).";
            return false;
        }
    } else if (!gameRunning) {
        // Refresh stub cleanly while game is closed
        std::wstring tmpStub = dstStub + L".tmp";
        if (CopyFileW(sourceStubDllPath.c_str(), tmpStub.c_str(), FALSE)) {
            if (!MoveFileExW(tmpStub.c_str(), dstStub.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(tmpStub.c_str());
            }
        }
    }

    // 2. Archive existing active RefluxCore.dll before overwriting (only when it is a different version)
    if (cfg.keepOldVersions && !sameVersion) {
        std::string tag = ArchiveActiveCore(cfg);
        if (!tag.empty()) cfg.previousVersion = tag;
    }

    // 3. Archive new version into AppData\RefluxMenu\versions\v<newVersion>
    std::wstring newArchiveDir = GetVersionsDir() + L"\\v" + Utf8ToWide(newVersion);
    EnsureDirW(newArchiveDir);
    CopyFileW(sourceCoreDllPath.c_str(), (newArchiveDir + L"\\" + CORE_DLL_NAME).c_str(), FALSE);
    OffsetsConfig freshOffsets{};
    // Keep offsets the updater downloaded for the installed game build when they are at least as
    // new as the built-in ones (installing used to reset them to the built-in defaults).
    {
        std::string build = EffectiveGameBuild(cfg);
        OffsetsConfig cur;
        cur.gameBuild.clear();
        if (!build.empty() && ParseOffsetsJson(ReadTextFile(GetOfficialOffsetsPath()), cur) &&
            cur.gameBuild == build &&
            (freshOffsets.gameBuild != build || cur.offsetsVersion >= freshOffsets.offsetsVersion)) {
            freshOffsets = cur;
        } else if (!build.empty() && freshOffsets.gameBuild != build) {
            LoadOffsetsForBuild(build, freshOffsets); // cached offsets for the selected build, if any
        }
    }
    SaveOffsetsConfig(freshOffsets, newArchiveDir + L"\\offsets_official.json");

    // 4. Deploy RefluxCore.dll: direct swap if game closed, or stage for next launch if game is running!
    if (gameRunning) {
        if (!CopyFileW(sourceCoreDllPath.c_str(), GetStagedCoreDllPath().c_str(), FALSE)) {
            outMsg = L"Failed to stage RefluxCore.dll update.";
            return false;
        }
        SaveOffsetsConfig(freshOffsets, GetStagedOffsetsPath());
        if (sameVersion || firstInstall) {
            cfg.activeVersion = newVersion;
            cfg.pendingVersion.clear();
        } else {
            cfg.pendingVersion = newVersion;
        }
        cfg.pendingAttempted = false;
        SaveVersionState(cfg);
        outMsg = L"Staged v" + Utf8ToWide(newVersion) + L" (applies automatically on next game launch).";
        return true;
    }

    std::wstring tmpCore = activeCore + L".tmp";
    if (!CopyFileW(sourceCoreDllPath.c_str(), tmpCore.c_str(), FALSE) ||
        !MoveFileExW(tmpCore.c_str(), activeCore.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tmpCore.c_str());
        outMsg = L"Failed to update RefluxCore.dll (close the game first).";
        return false;
    }

    // Reset official offsets + clear stale health so new version self-verifies loaded + pointersOk
    SaveOffsetsConfig(freshOffsets, GetOfficialOffsetsPath());
    DeleteFileW(GetStagedCoreDllPath().c_str());
    DeleteFileW(GetStagedOffsetsPath().c_str());
    DeleteFileW(GetHealthPath().c_str());

    cfg.offsetSource = "official";
    cfg.pendingAttempted = false;
    if (sameVersion || firstInstall) {
        // Nothing to verify against / roll back to: becomes active immediately.
        cfg.activeVersion = newVersion;
        cfg.pendingVersion.clear();
        SaveVersionState(cfg);
        outMsg = (sameVersion && hadStub) ? (L"Refreshed v" + Utf8ToWide(newVersion) + L" files.")
                                            : (L"Installed v" + Utf8ToWide(newVersion) + L".");
        return true;
    }

    cfg.pendingVersion = newVersion;
    SaveVersionState(cfg);
    outMsg = L"Installed v" + Utf8ToWide(newVersion) + L" (pending launch + offset check).";
    return true;
}

inline bool RollbackToPrevious(AppConfig& cfg, std::wstring& outMsg) {
    ConfigLock lk;
    RefreshVersionState(cfg);

    if (cfg.previousVersion.empty()) {
        outMsg = L"No archived previous version to roll back to.";
        return false;
    }
    std::wstring prevDir = GetVersionsDir() + L"\\v" + Utf8ToWide(cfg.previousVersion);
    std::wstring prevCore = prevDir + L"\\" + CORE_DLL_NAME;
    // Legacy fallback if an older archive stored version.dll
    bool legacyDll = false;
    if (!FileExistsW(prevCore)) {
        prevCore = prevDir + L"\\version.dll";
        legacyDll = true;
    }
    if (!FileExistsW(prevCore)) {
        outMsg = L"Archived DLL for v" + Utf8ToWide(cfg.previousVersion) + L" is missing.";
        return false;
    }

    // What we are rolling back FROM: a failed pending update must not be offered again,
    // but a manual rollback of a verified version can be undone.
    bool fromFailedPending = !cfg.pendingVersion.empty();
    std::string fromVersion = fromFailedPending ? cfg.pendingVersion : cfg.activeVersion;
    if (!fromFailedPending && cfg.keepOldVersions) {
        ArchiveActiveCore(cfg);
    }

    std::wstring dst = legacyDll ? GetGameDllPath(cfg) : GetActiveCoreDllPath();
    if (!CopyFileW(prevCore.c_str(), dst.c_str(), FALSE)) {
        outMsg = L"Rollback failed (close the game first).";
        return false;
    }
    std::wstring prevOffsets = prevDir + L"\\offsets_official.json";
    if (!FileExistsW(prevOffsets)) prevOffsets = prevDir + L"\\offsets.json";
    if (FileExistsW(prevOffsets)) {
        CopyFileW(prevOffsets.c_str(), GetOfficialOffsetsPath().c_str(), FALSE);
    }

    DeleteFileW(GetStagedCoreDllPath().c_str());
    DeleteFileW(GetStagedOffsetsPath().c_str());

    std::string restored = cfg.previousVersion;
    cfg.activeVersion = restored;
    cfg.previousVersion = (fromFailedPending || fromVersion == restored) ? std::string() : fromVersion;
    cfg.pendingVersion.clear();
    cfg.pendingAttempted = false;
    cfg.offsetSource = "official";
    SaveVersionState(cfg);

    outMsg = L"Rolled back cleanly to v" + Utf8ToWide(restored) + L".";
    return true;
}

inline bool UninstallFromGame(AppConfig& cfg, std::wstring& outMsg) {
    ConfigLock lk;
    RefreshVersionState(cfg);

    std::wstring dstDll = GetGameDllPath(cfg);
    if (FileExistsW(dstDll) && !IsRefluxStub(dstDll)) {
        outMsg = L"version.dll here is another mod's: kept";
        return false;
    }
    if (FileExistsW(dstDll) && !DeleteFileW(dstDll.c_str())) {
        outMsg = L"Could not remove version.dll (close the game first).";
        return false;
    }
    outMsg = L"Uninstalled cleanly. Game files untouched.";
    if (!OtherAutoStartDir(cfg.gameBinDir).empty()) return true; // the core and its updates are still in use
    // A staged update would otherwise be applied if the stub is ever reinstalled.
    DeleteFileW(GetStagedCoreDllPath().c_str());
    DeleteFileW(GetStagedOffsetsPath().c_str());
    cfg.pendingVersion.clear();
    cfg.pendingAttempted = false;
    SaveVersionState(cfg);
    return true;
}

// --- Game Save (.sav only) Backup & Restore ---
inline std::vector<std::wstring> ListSaveBackups() {
    std::vector<std::wstring> list;
    std::wstring pattern = GetSaveBackupsDir() + L"\\*";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return list;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
            wcscmp(fd.cFileName, L".") != 0 && wcscmp(fd.cFileName, L"..") != 0) {
            list.emplace_back(fd.cFileName);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(list.begin(), list.end(), std::greater<std::wstring>());
    return list;
}

inline std::vector<std::wstring> ListSavFiles(const std::wstring& dir) {
    std::vector<std::wstring> out;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*.sav").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) out.emplace_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

// Every save this game writes is an Unreal SaveGame file, which starts with "GVAS". A file that
// doesn't (empty, cut short while the game was writing it) must never become a backup or be
// restored over a working save.
inline bool IsValidSavFile(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    char magic[4] = {};
    DWORD n = 0;
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart > 16 &&
              ReadFile(h, magic, 4, &n, nullptr) && n == 4 && memcmp(magic, "GVAS", 4) == 0;
    CloseHandle(h);
    return ok;
}

inline bool FilesIdentical(const std::wstring& a, const std::wstring& b);

// Deletes a backup folder this code created (its .sav files and the folder itself).
inline void RemoveBackupDir(const std::wstring& dir) {
    for (const auto& name : ListSavFiles(dir)) DeleteFileW((dir + L"\\" + name).c_str());
    RemoveDirectoryW(dir.c_str());
}

// suffix is appended to the timestamp tag (e.g. L"_auto"); a unique folder is always created,
// so two backups in the same second no longer merge into one folder.
// requireValid=false is only for the safety copy taken right before a restore: if the current
// saves are already damaged, they are still kept as they are instead of blocking the restore.
inline bool CreateGameSaveBackup(std::wstring& outMsg, const std::wstring& suffix = L"",
                                 std::wstring* outTag = nullptr, bool requireValid = true) {
    std::wstring srcDir = GetGameSaveDir();
    if (!DirExistsW(srcDir)) {
        outMsg = L"Game save folder not found.";
        return false;
    }
    std::vector<std::wstring> files = ListSavFiles(srcDir);
    if (files.empty()) {
        outMsg = L"No .sav files found to back up.";
        return false;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t stamp[32];
    swprintf_s(stamp, L"%04d%02d%02d_%02d%02d%02d",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring tag = std::wstring(stamp) + suffix;
    std::wstring dstDir = GetSaveBackupsDir() + L"\\" + tag;
    for (int n = 2; DirExistsW(dstDir) && n < 100; ++n) {
        tag = std::wstring(stamp) + L"_" + std::to_wstring(n) + suffix;
        dstDir = GetSaveBackupsDir() + L"\\" + tag;
    }
    if (DirExistsW(dstDir)) { // never write into (or clean up) an existing backup
        outMsg = L"Backup failed: too many backups in the same second, try again.";
        return false;
    }
    EnsureDirW(dstDir);

    // The game may be writing a save right now (it autosaves on entering a run or match). A copy
    // only counts if it is a complete SaveGame file and matches the source byte for byte;
    // otherwise it is retried a few times. A backup that isn't complete is deleted whole: a
    // partial backup, restored later, would mix files from two points in time.
    int copied = 0;
    for (const auto& name : files) {
        std::wstring src = srcDir + L"\\" + name, dst = dstDir + L"\\" + name;
        bool good = false;
        for (int attempt = 0; attempt < 5 && !good; ++attempt) {
            if (attempt > 0) Sleep(200);
            good = CopyFileW(src.c_str(), dst.c_str(), FALSE) && (!requireValid || IsValidSavFile(dst)) &&
                   (FilesIdentical(src, dst) || (!requireValid && ReadTextFile(src).empty() && ReadTextFile(dst).empty()));
        }
        if (!good) break;
        ++copied;
    }
    if (copied != static_cast<int>(files.size())) {
        RemoveBackupDir(dstDir);
        outMsg = L"Backup failed: a save file was busy or incomplete (the game may be saving). Nothing was kept, try again.";
        return false;
    }
    if (outTag) *outTag = tag;
    outMsg = L"Backed up " + std::to_wstring(copied) + L" .sav files (" + tag + L")";
    return true;
}

// True once every .sav in the game save folder can be opened exclusively (nobody else has it
// open). Polls every 50 ms up to timeoutMs; returns false on timeout.
inline bool WaitForSaveFilesUnlocked(DWORD timeoutMs) {
    std::wstring dir = GetGameSaveDir();
    if (!DirExistsW(dir)) return true;
    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        bool allFree = true;
        for (const auto& name : ListSavFiles(dir)) {
            HANDLE h = CreateFileW((dir + L"\\" + name).c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                if (GetLastError() == ERROR_SHARING_VIOLATION || GetLastError() == ERROR_LOCK_VIOLATION) {
                    allFree = false;
                    break;
                }
                continue; // vanished / access denied: nothing to wait for
            }
            CloseHandle(h);
        }
        if (allFree) return true;
        if (GetTickCount64() >= deadline) return false;
        Sleep(50);
    }
}

inline bool FilesIdentical(const std::wstring& a, const std::wstring& b) {
    // Small binary files (a few KB); ReadTextFile reads them in binary mode.
    std::string da = ReadTextFile(a), db = ReadTextFile(b);
    return !da.empty() && da == db;
}

// True if both folders hold the same set of .sav files with identical contents.
inline bool SaveSetsIdentical(const std::wstring& dirA, const std::wstring& dirB) {
    std::vector<std::wstring> a = ListSavFiles(dirA), b = ListSavFiles(dirB);
    if (a.empty() || a.size() != b.size()) return false;
    for (const auto& name : a) {
        if (std::find(b.begin(), b.end(), name) == b.end()) return false;
        if (!FilesIdentical(dirA + L"\\" + name, dirB + L"\\" + name)) return false;
    }
    return true;
}

// Replaces the game's .sav files with the ones in srcDir as close to all-or-nothing as the file
// system allows: every file is first copied next to its target (.reflux_tmp), and only once all
// copies succeeded are they renamed over the originals (an atomic rename per file, never a
// half-written .sav). Returns how many files were swapped in; swappedNames gets their names.
inline size_t StageAndSwapSaveFiles(const std::wstring& srcDir, const std::vector<std::wstring>& names,
                                    const std::wstring& dstDir, std::vector<std::wstring>* swappedNames = nullptr) {
    std::vector<std::wstring> staged;
    for (const auto& name : names) {
        std::wstring tmp = dstDir + L"\\" + name + L".reflux_tmp";
        if (!CopyFileW((srcDir + L"\\" + name).c_str(), tmp.c_str(), FALSE)) {
            for (const auto& t : staged) DeleteFileW(t.c_str());
            DeleteFileW(tmp.c_str());
            return 0;
        }
        staged.push_back(tmp);
    }
    size_t swapped = 0;
    for (size_t i = 0; i < names.size(); ++i) {
        if (MoveFileExW(staged[i].c_str(), (dstDir + L"\\" + names[i]).c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            ++swapped;
            if (swappedNames) swappedNames->push_back(names[i]);
        } else {
            DeleteFileW(staged[i].c_str());
        }
    }
    return swapped;
}

inline bool RestoreGameSaveBackup(const std::wstring& tag, std::wstring& outMsg) {
    if (IsGameProcessRunning()) {
        outMsg = L"Close the game first! (Game caches save in RAM)";
        return false;
    }
    std::wstring srcDir = GetSaveBackupsDir() + L"\\" + tag;
    std::wstring dstDir = GetGameSaveDir();
    if (!DirExistsW(srcDir) || !DirExistsW(dstDir)) {
        outMsg = L"Backup or game save folder missing.";
        return false;
    }
    std::vector<std::wstring> backupFiles = ListSavFiles(srcDir);
    if (backupFiles.empty()) {
        outMsg = L"No .sav files in selected backup.";
        return false;
    }
    for (const auto& name : backupFiles) {
        if (!IsValidSavFile(srcDir + L"\\" + name)) {
            outMsg = L"Backup " + tag + L" looks damaged (" + name + L" is not a complete save file). Nothing was changed.";
            return false;
        }
    }

    // Leftovers of an interrupted restore.
    {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((dstDir + L"\\*.reflux_tmp").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do { DeleteFileW((dstDir + L"\\" + fd.cFileName).c_str()); } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }

    // Loading the same backup again: the saves already are that backup, nothing to do (and no
    // duplicate safety snapshot).
    if (SaveSetsIdentical(srcDir, dstDir)) {
        outMsg = L"Saves already match " + tag + L": nothing to restore.";
        return true;
    }

    // Safety net: back up the current saves first so a restore can always be undone. If the
    // current saves are identical to the newest backup, that backup already is the safety net.
    std::vector<std::wstring> currentFiles = ListSavFiles(dstDir);
    std::wstring safetyTag;
    if (!currentFiles.empty()) {
        std::vector<std::wstring> existing = ListSaveBackups();
        if (!existing.empty() && SaveSetsIdentical(GetSaveBackupsDir() + L"\\" + existing.front(), dstDir)) {
            safetyTag = existing.front();
        } else {
            std::wstring bkMsg;
            if (!CreateGameSaveBackup(bkMsg, L"_before_restore", &safetyTag, false)) {
                outMsg = L"Restore aborted: could not back up current saves first (" + bkMsg + L")";
                return false;
            }
        }
    }

    std::vector<std::wstring> swappedNames;
    size_t swapped = StageAndSwapSaveFiles(srcDir, backupFiles, dstDir, &swappedNames);
    if (swapped != backupFiles.size()) {
        // Never leave a mix of old and restored files. Only the files that were actually replaced
        // are undone: those that existed before come back from the safety backup, those that
        // didn't are removed again (they are copies; the backup still has them).
        bool rolledBack = true;
        if (swapped > 0) {
            std::wstring safetyDir = safetyTag.empty() ? L"" : GetSaveBackupsDir() + L"\\" + safetyTag;
            std::vector<std::wstring> putBack;
            for (const auto& name : swappedNames) {
                bool existedBefore = std::find(currentFiles.begin(), currentFiles.end(), name) != currentFiles.end();
                if (!existedBefore) {
                    if (!DeleteFileW((dstDir + L"\\" + name).c_str())) rolledBack = false;
                } else if (!safetyDir.empty() && FileExistsW(safetyDir + L"\\" + name)) {
                    putBack.push_back(name);
                } else {
                    rolledBack = false;
                }
            }
            if (!putBack.empty() && StageAndSwapSaveFiles(safetyDir, putBack, dstDir) != putBack.size()) {
                rolledBack = false;
            }
        }
        outMsg = L"Restore failed (a save file is locked or read-only). " +
                 std::wstring(rolledBack ? L"Your saves were left unchanged." : L"Could not undo: previous saves are in ") +
                 (rolledBack ? L"" : safetyTag);
        return false;
    }

    // CopyFileW keeps the backup's old modified time. Stamp the restored files with the time of
    // the restore, so Steam Cloud sees them as the newest local change and not as files older
    // than the copies it already holds. Failing here changes nothing about the restore itself.
    {
        FILETIME now{};
        GetSystemTimeAsFileTime(&now);
        for (const auto& name : swappedNames) {
            HANDLE h = CreateFileW((dstDir + L"\\" + name).c_str(), FILE_WRITE_ATTRIBUTES,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                SetFileTime(h, nullptr, nullptr, &now);
                CloseHandle(h);
            }
        }
    }

    // .sav files that did not exist when the backup was taken would leave a mixed state.
    // They are already in the safety backup; move them aside instead of deleting them.
    for (const auto& name : currentFiles) {
        if (std::find(backupFiles.begin(), backupFiles.end(), name) == backupFiles.end()) {
            std::wstring from = dstDir + L"\\" + name;
            MoveFileExW(from.c_str(), (from + L".pre_restore").c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }

    outMsg = L"Restored " + tag + L". If Steam reports a Cloud conflict, keep the LOCAL files.";
    return true;
}

} // namespace bb
