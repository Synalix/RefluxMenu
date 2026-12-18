#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include "overlay_ui.h"
#include "app_config.h"

// Version stamp checked by the launcher self-updater before a downloaded exe is swapped in.
extern "C" __declspec(dllexport) const char RefluxMenuVersionStamp[] = "RefluxMenuVersion=" REFLUX_APP_VERSION ";";

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int res = bb::RunOverlayApp(hInstance, bb::RunMode::LauncherExternal);
    if (SUCCEEDED(hr)) CoUninitialize();
    return res;
}
