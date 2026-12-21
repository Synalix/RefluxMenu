#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <cstdio>
#include <cwchar>
#include "overlay_ui.h"
#include "app_config.h"

static HINSTANCE g_coreInst = nullptr;

// Version stamp read by the launcher, the stub and the updater before this file is installed.
extern "C" __declspec(dllexport) const char RefluxCoreVersionStamp[] = "RefluxCoreVersion=" REFLUX_APP_VERSION ";";

extern "C" __declspec(dllexport) int WINAPI RefluxCoreRun() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int res = bb::RunOverlayApp(g_coreInst, bb::RunMode::InGameAutoStart);
    if (SUCCEEDED(hr)) CoUninitialize();
    return res;
}

extern "C" __declspec(dllexport) void WINAPI RefluxCoreStop() {
    bb::RequestOverlayShutdown();
}

// Save-restore helper, run out-of-process via:
//   rundll32.exe "<copy of RefluxCore.dll>",RefluxRestoreHelper <gamePid> <relaunch 0|1> <backupTag>
// It outlives the game (and the in-game menu), waits for the game to exit, restores the
// chosen .sav backup, and optionally starts the game again through Steam.
extern "C" __declspec(dllexport) void CALLBACK RefluxRestoreHelperW(HWND, HINSTANCE, LPWSTR cmdLine, int) {
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\RefluxMenu_RestoreHelper");
    if (single && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(single); // another queued restore is already waiting
        return;
    }

    unsigned long pid = 0;
    int relaunch = 0;
    wchar_t tag[128] = {};
    if (!cmdLine || swscanf_s(cmdLine, L"%lu %d %127s", &pid, &relaunch, tag, static_cast<unsigned>(_countof(tag))) != 3) {
        if (single) CloseHandle(single);
        return;
    }

    // Timing log, so slow phases can be diagnosed from %APPDATA%\RefluxMenu\last_restore.txt.
    ULONGLONG t0 = GetTickCount64();
    std::string log;
    auto mark = [&](const char* what) {
        char line[160];
        std::snprintf(line, sizeof(line), "+%6llums  %s\n", GetTickCount64() - t0, what);
        log += line;
    };
    // Tag "-" means "restart only": no save is restored (used to apply a staged update).
    const bool restartOnly = (wcscmp(tag, L"-") == 0);
    mark(restartOnly ? "helper started (restart only)" : relaunch ? "helper started (restart mode)" : "helper started (queue mode)");

    // 1. Wait for the game process itself to exit (event-driven, no polling).
    //    Restart mode expects the game to close within a minute; queue mode waits until the user quits.
    DWORD waitMs = relaunch ? 60000 : INFINITE;
    bool exited = true;
    std::wstring gameExe; // full path of the running game, used for the fast relaunch
    if (HANDLE game = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH * 2] = {};
        DWORD len = static_cast<DWORD>(_countof(path));
        if (QueryFullProcessImageNameW(game, 0, path, &len)) gameExe.assign(path, len);
        exited = (WaitForSingleObject(game, waitMs) == WAIT_OBJECT_0);
        CloseHandle(game);
    }
    mark(exited ? "game process exited" : "game did not exit in time");

    // 2. No other instance of the game may be running (short poll, normally passes at once).
    for (int i = 0; exited && bb::IsGameProcessRunning() && i < 100; ++i) Sleep(100);
    exited = exited && !bb::IsGameProcessRunning();

    std::wstring msg;
    bool ok = false;
    if (!exited) {
        msg = restartOnly ? L"The game did not close, so the restart was cancelled.\n\nClose the game yourself and start it again to apply the update."
                          : L"The game did not close, so the save restore was cancelled.\n\nClose the game and use Load again.";
    } else {
        // 3. Instead of a fixed delay: wait until no process (Steam's exit-time cloud sync, an
        //    antivirus scan) still holds any .sav open. Usually immediate; capped at 10 s.
        //    Overwriting a file something still holds open is exactly how a save gets mixed or
        //    half-written, so a timeout cancels the restore instead of continuing.
        bool unlocked = restartOnly || bb::WaitForSaveFilesUnlocked(30000);
        mark(unlocked ? "save files unlocked" : "save files still locked after 30s (restore cancelled)");
        if (unlocked && restartOnly) {
            ok = true;
        } else if (unlocked) {
            ok = bb::RestoreGameSaveBackup(tag, msg);
            mark(ok ? "backup restored" : "restore failed");
        } else {
            msg = L"The save files were still in use 30 s after the game closed (Steam Cloud sync or "
                  L"antivirus?), so nothing was changed.\n\nOpen RefluxMenu.exe and use Load.";
        }
    }

    if (ok && relaunch) {
        // Start the game exe directly with Steam's app id in the environment. Steam still
        // attaches (overlay, achievements, playtime), but this skips the steam:// handoff,
        // which measured 15 s of blocking plus ~10 s of launch delay right after an exit.
        bool started = false;
        if (gameExe.empty()) {
            // The game often exits before this helper process has even started, so the path
            // could not be read from the live process: use the one the menu passed on.
            wchar_t passed[MAX_PATH * 2] = {};
            DWORD n = GetEnvironmentVariableW(L"REFLUX_GAME_EXE", passed, static_cast<DWORD>(_countof(passed)));
            if (n > 0 && n < _countof(passed) && bb::FileExistsW(passed)) gameExe = passed;
        }
        if (gameExe.empty()) {
            std::wstring guess = bb::Utf8ToWide(bb::LoadAppConfig().gameBinDir) + L"\\" + bb::GAME_EXE;
            if (GetFileAttributesW(guess.c_str()) != INVALID_FILE_ATTRIBUTES) gameExe = guess;
        }
        if (!gameExe.empty()) {
            std::wstring dir = gameExe.substr(0, gameExe.find_last_of(L"\\/"));
            // Only for Steam's own copy: any other one starts exactly as if the user opened it.
            const bool steamCopy = !bb::GetInstalledGameBuildId(bb::WideToUtf8(dir)).empty();
            SetEnvironmentVariableW(L"SteamAppId", steamCopy ? bb::STEAM_APP_ID : nullptr);
            SetEnvironmentVariableW(L"SteamGameId", steamCopy ? bb::STEAM_APP_ID : nullptr);
            std::wstring cmd = L"\"" + gameExe + L"\"";
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(gameExe.c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB,
                               nullptr, dir.c_str(), &si, &pi) ||
                CreateProcessW(gameExe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0,
                               nullptr, dir.c_str(), &si, &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                started = true;
                mark("game relaunched directly");
            }
        }
        if (!started) {
            ShellExecuteW(nullptr, L"open", bb::STEAM_LAUNCH_URL, nullptr, nullptr, SW_SHOWNORMAL);
            mark("relaunch requested from Steam");
        }
    }
    bb::WriteTextFile(bb::GetAppDataDir() + L"\\last_restore.txt",
                      bb::WideToUtf8(msg) + "\n\n" + log);

    if (!(ok && relaunch)) {
        MessageBoxW(nullptr, msg.c_str(), L"RefluxMenu - Save Restore",
                    MB_OK | MB_TOPMOST | MB_SETFOREGROUND | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
    }
    if (single) {
        ReleaseMutex(single);
        CloseHandle(single);
    }
}

BOOL WINAPI DllMain(HINSTANCE hInst, DWORD reason, LPVOID lpvReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hInst);
        g_coreInst = hInst;
    } else if (reason == DLL_PROCESS_DETACH) {
        if (lpvReserved != nullptr) return TRUE;
        bb::RequestOverlayShutdown();
    }
    return TRUE;
}
