#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace bb {

enum class RunMode {
    LauncherExternal, // BacchusBar.exe: shows Attach vs Install chooser, then runs external overlay
    InGameAutoStart   // version.dll: runs directly inside the game process
};

// Runs the UI message loop (blocking until exit).
int RunOverlayApp(HINSTANCE hInst, RunMode mode);

// Signals the UI loop to close cleanly (used by DllMain detach).
void RequestOverlayShutdown();

} // namespace bb
