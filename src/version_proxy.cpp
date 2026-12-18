#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <wchar.h>
#include "app_config.h"

extern "C" {
    FARPROC g_orig_GetFileVersionInfoA = nullptr;
    FARPROC g_orig_GetFileVersionInfoByHandle = nullptr;
    FARPROC g_orig_GetFileVersionInfoExA = nullptr;
    FARPROC g_orig_GetFileVersionInfoExW = nullptr;
    FARPROC g_orig_GetFileVersionInfoSizeA = nullptr;
    FARPROC g_orig_GetFileVersionInfoSizeExA = nullptr;
    FARPROC g_orig_GetFileVersionInfoSizeExW = nullptr;
    FARPROC g_orig_GetFileVersionInfoSizeW = nullptr;
    FARPROC g_orig_GetFileVersionInfoW = nullptr;
    FARPROC g_orig_VerFindFileA = nullptr;
    FARPROC g_orig_VerFindFileW = nullptr;
    FARPROC g_orig_VerInstallFileA = nullptr;
    FARPROC g_orig_VerInstallFileW = nullptr;
    FARPROC g_orig_VerLanguageNameA = nullptr;
    FARPROC g_orig_VerLanguageNameW = nullptr;
    FARPROC g_orig_VerQueryValueA = nullptr;
    FARPROC g_orig_VerQueryValueW = nullptr;
}

static HMODULE g_realVersion = nullptr;
static HMODULE g_coreDll = nullptr;
static HANDLE g_loaderThread = nullptr;

using CoreRunFn  = int (WINAPI*)();
using CoreStopFn = void (WINAPI*)();
static CoreStopFn volatile g_coreStop = nullptr;

// Every version.dll export returns BOOL/DWORD/UINT in RAX, so on x64 a single stub can stand in
// for any export the system DLL does not provide, instead of the trampoline jumping to null.
static DWORD WINAPI MissingExportStub() {
    SetLastError(ERROR_PROC_NOT_FOUND);
    return 0;
}

static bool LoadRealVersionDll() {
    wchar_t sysDir[MAX_PATH] = {};
    UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH - 16) return false;
    wcscat_s(sysDir, L"\\version.dll");
    g_realVersion = LoadLibraryW(sysDir);
    if (!g_realVersion) return false;

#define RESOLVE_FN(name) \
    g_orig_##name = GetProcAddress(g_realVersion, #name); \
    if (!g_orig_##name) g_orig_##name = reinterpret_cast<FARPROC>(&MissingExportStub)
    RESOLVE_FN(GetFileVersionInfoA);
    RESOLVE_FN(GetFileVersionInfoByHandle);
    RESOLVE_FN(GetFileVersionInfoExA);
    RESOLVE_FN(GetFileVersionInfoExW);
    RESOLVE_FN(GetFileVersionInfoSizeA);
    RESOLVE_FN(GetFileVersionInfoSizeExA);
    RESOLVE_FN(GetFileVersionInfoSizeExW);
    RESOLVE_FN(GetFileVersionInfoSizeW);
    RESOLVE_FN(GetFileVersionInfoW);
    RESOLVE_FN(VerFindFileA);
    RESOLVE_FN(VerFindFileW);
    RESOLVE_FN(VerInstallFileA);
    RESOLVE_FN(VerInstallFileW);
    RESOLVE_FN(VerLanguageNameA);
    RESOLVE_FN(VerLanguageNameW);
    RESOLVE_FN(VerQueryValueA);
    RESOLVE_FN(VerQueryValueW);
#undef RESOLVE_FN
    return true;
}

static bool IsTargetGame() {
    wchar_t path[MAX_PATH] = {};
    if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) return false;
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? (name + 1) : path;
    return _wcsicmp(name, bb::GAME_EXE) == 0;
}

// Applies staged updates / promotion / rollback. Runs entirely under the config lock and
// only writes the version fields, so UI preferences saved by other processes survive.
static void PrepareCoreForLaunch() {
    bb::ConfigLock lk;
    bb::AppConfig cfg = bb::LoadAppConfig();
    std::wstring stagedCore = bb::GetStagedCoreDllPath();
    std::wstring activeCore = bb::GetActiveCoreDllPath();

    // 1. A pending update already had one launch: promote it if it proved healthy, else roll back.
    if (!cfg.pendingVersion.empty() && !bb::FileExistsW(stagedCore) && cfg.pendingAttempted) {
        bb::HealthRecord h = bb::ReadHealthRecord();
        if (bb::HealthVouchesFor(h, cfg.pendingVersion)) {
            bb::CheckAndPromotePendingUpdate(cfg);
        } else if (!cfg.previousVersion.empty()) {
            std::wstring rbMsg;
            bb::RollbackToPrevious(cfg, rbMsg);
        } else {
            cfg.pendingVersion.clear();
            cfg.pendingAttempted = false;
            bb::SaveVersionState(cfg);
        }
        cfg = bb::LoadAppConfig();
    }

    // 2. Apply staged update cleanly before loading RefluxCore.dll. A staged core older than the
    //    active version is never applied (cores without a stamp predate the stamp: allowed).
    if (bb::FileExistsW(stagedCore)) {
        std::string stagedVer = bb::ReadEmbeddedVersion(stagedCore, "RefluxCore");
        if (!stagedVer.empty() && bb::FileExistsW(activeCore) &&
            bb::VersionIsNewer(cfg.activeVersion, stagedVer)) {
            DeleteFileW(stagedCore.c_str());
            DeleteFileW(bb::GetStagedOffsetsPath().c_str());
            if (cfg.pendingVersion == stagedVer) {
                cfg.pendingVersion.clear();
                cfg.pendingAttempted = false;
                bb::SaveVersionState(cfg);
            }
        }
    }
    if (bb::FileExistsW(stagedCore)) {
        if (cfg.keepOldVersions && !cfg.pendingVersion.empty() && cfg.activeVersion != cfg.pendingVersion) {
            std::string tag = bb::ArchiveActiveCore(cfg);
            if (!tag.empty()) cfg.previousVersion = tag;
        }
        if (MoveFileExW(stagedCore.c_str(), activeCore.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            if (bb::FileExistsW(bb::GetStagedOffsetsPath())) {
                MoveFileExW(bb::GetStagedOffsetsPath().c_str(), bb::GetOfficialOffsetsPath().c_str(), MOVEFILE_REPLACE_EXISTING);
            }
            DeleteFileW(bb::GetHealthPath().c_str());
            cfg.offsetSource = "official";
            cfg.pendingAttempted = !cfg.pendingVersion.empty();
            bb::SaveVersionState(cfg);
        }
    } else if (!cfg.pendingVersion.empty() && !cfg.pendingAttempted) {
        // First launch of a freshly installed pending version: clear any stale health record
        // (so only this launch can vouch for it) and mark attempted before loading.
        DeleteFileW(bb::GetHealthPath().c_str());
        cfg.pendingAttempted = true;
        bb::SaveVersionState(cfg);
    }
}

static DWORD WINAPI LoaderThread(LPVOID param) {
    HINSTANCE stubInst = static_cast<HINSTANCE>(param);
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    PrepareCoreForLaunch();

    // 3. Load swappable RefluxCore.dll (prefer AppData\active, fallback next to version.dll)
    std::wstring corePath = bb::GetActiveCoreDllPath();
    if (!bb::FileExistsW(corePath)) {
        corePath = bb::GetModuleDir(stubInst) + L"\\" + bb::CORE_DLL_NAME;
    }

    DWORD exitCode = 0;
    if (bb::FileExistsW(corePath)) {
        g_coreDll = LoadLibraryW(corePath.c_str());
        if (g_coreDll) {
            auto runFn = reinterpret_cast<CoreRunFn>(GetProcAddress(g_coreDll, "RefluxCoreRun"));
            g_coreStop = reinterpret_cast<CoreStopFn>(GetProcAddress(g_coreDll, "RefluxCoreStop"));
            if (runFn) {
                exitCode = static_cast<DWORD>(runFn());
            }
        }
    }

    if (SUCCEEDED(hr)) CoUninitialize();
    return exitCode;
}

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID lpvReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hInst);
        if (!LoadRealVersionDll()) return FALSE;
        if (IsTargetGame()) {
            g_loaderThread = CreateThread(nullptr, 0, LoaderThread, hInst, 0, nullptr);
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        if (lpvReserved != nullptr) return TRUE; // process exit: the OS tears everything down
        // Dynamic unload. We hold the loader lock here, so the loader thread can never finish
        // exiting while we wait; waiting and then freeing the core would unmap code it is still
        // running. Ask it to stop, and only free the core if the thread has already exited.
        // Otherwise leave the core (and the real version.dll it may call) loaded.
        CoreStopFn stop = g_coreStop;
        if (stop) stop();
        bool threadDone = !g_loaderThread || WaitForSingleObject(g_loaderThread, 0) == WAIT_OBJECT_0;
        if (g_loaderThread) {
            CloseHandle(g_loaderThread);
            g_loaderThread = nullptr;
        }
        if (threadDone) {
            if (g_coreDll) {
                FreeLibrary(g_coreDll);
                g_coreDll = nullptr;
            }
            if (g_realVersion) {
                FreeLibrary(g_realVersion);
                g_realVersion = nullptr;
            }
        }
    }
    return TRUE;
}
