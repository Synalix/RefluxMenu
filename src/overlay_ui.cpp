#include "overlay_ui.h"
#include "app_config.h"
#include "memory_backend.h"
#include "github_updater.h"

#include <d2d1.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")

namespace bb {
namespace {

constexpr int LAUNCHER_W  = 380;
constexpr int LAUNCHER_H  = 374;
constexpr int PILL_W      = 124;
constexpr int PILL_H      = 28;
constexpr int PANEL_W     = 396;
constexpr int PANEL_H     = 456;
constexpr UINT_PTR TIMER_ID = 2001;
constexpr UINT WM_BROWSE_GAME = WM_APP + 41;
constexpr ULONGLONG TOOLTIP_DELAY_MS = 750;

enum class ViewState {
    Launcher,
    Pill,
    Panel
};

enum class Tab {
    Battle = 0,
    Stats,
    Run,
    Config
};

enum class RebindTarget {
    None = 0,
    ToggleKey,
    GodModeKey
};

struct HitBtn {
    D2D1_RECT_F rect;
    std::function<void()> onClick;
};

struct DblClickHit {
    D2D1_RECT_F rect;
    std::function<void()> onDblClick;
};

struct HoverTip {
    D2D1_RECT_F rect;
    std::wstring text;
};

struct InlineEdit {
    bool active = false;
    std::wstring id;
    std::wstring buf;
    bool replaceOnType = false;
    int32_t originalVal = 0;
    int32_t minV = 0;
    int32_t maxV = 999999;
    std::function<void(int32_t)> onCommit;
};

struct State {
    std::atomic<bool> running{ true };
    RunMode mode = RunMode::LauncherExternal;
    ViewState view = ViewState::Launcher;
    Tab tab = Tab::Battle;

    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    HWND gameHwnd = nullptr;

    AppConfig cfg;
    OffsetsConfig offsets;
    MemorySession mem;
    GitHubUpdater updater;
    OffsetsUpdater offsetsUpdater;

    bool healthPointerWritten = false;
    bool wasAttachedToGame = false;
    bool cachedInstalled = false;
    bool cachedRemoved = false;      // Auto-Start was installed in the selected copy, files are gone
    GameDetection game;              // the selected copy of the game (in-game: our own)
    std::vector<GameInstall> installs; // launcher: known copies that exist right now
    DWORD seenGamePid = 0;           // launcher: last running game that was looked at
    bool overrideApplies = true;     // in-game: the picked game version is meant for this copy
    ULONGLONG lastDetectMs = 0;
    bool launcherUpdateStarted = false;
    bool installAfterLauncherUpdate = false; // Install was clicked while a newer release was out
    bool autoUpdateStarted = false;
    bool launcherRestartPending = false;
    ULONGLONG restartArmedUntil = 0; // second click window for "Restart" (apply a staged update)
    bool discoverPromptDismissed = false;
    bool reflectedRun = false;
    bool reflectedMatch = false;
    uint32_t seenAttachGeneration = 0;
    ULONGLONG lastInstallCheckMs = 0;
    ULONGLONG lastPendingCheckMs = 0;
    ULONGLONG lastTimerPaintMs = 0;
    bool lastPillState = false;
    float exitSlide = 0.0f; // 0.0 = hidden behind '-', 1.0 = slid out to the left
    ULONGLONG exitHoverSinceMs = 0;
    ULONGLONG lastAutoScanMs = 0;

    // Save backups cache
    std::vector<std::wstring> saveBackups;
    int selectedBackupIdx = 0;

    // Out-of-process save restore helper (waits for the game to exit)
    HANDLE restoreHelper = nullptr;
    std::wstring restoreQueuedTag;
    bool restoreRelaunch = false;

    // Inline numeric editor & hotkey rebind
    InlineEdit edit;
    RebindTarget rebind = RebindTarget::None;

    // Drag
    bool dragging = false;
    bool movedDuringDrag = false;
    POINT dragStartScreen{};
    POINT dragStartWin{};

    float mouseX = -1.0f;
    float mouseY = -1.0f;

    // Delayed floating tooltip state
    std::wstring hoverKey;
    D2D1_RECT_F hoverRect{};
    ULONGLONG hoverSinceMs = 0;
    float hoverAnchorX = -1.0f;
    float hoverAnchorY = -1.0f;

    // Hotkey edge detect
    bool prevToggle = false;
    bool prevGod = false;

    // Freeze flags & temp-edit snapshot
    bool freezeGodMode = false;
    bool freezeLives = false;
    RunSnapshot runSnapshot;

    // Toast
    std::wstring toast;
    ULONGLONG toastUntil = 0;

    std::vector<HitBtn> buttons;
    std::vector<DblClickHit> dblHits;
    std::vector<HoverTip> tips;

    // D2D
    ID2D1Factory* d2d = nullptr;
    ID2D1HwndRenderTarget* rt = nullptr;
    IDWriteFactory* dw = nullptr;
    IDWriteTextFormat* fTitle = nullptr;
    IDWriteTextFormat* fBody = nullptr;
    IDWriteTextFormat* fSmall = nullptr;
    IDWriteTextFormat* fTip = nullptr;
    IDWriteTextFormat* fMono = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
};

State g;

void Toast(const std::wstring& msg) {
    g.toast = msg;
    g.toastUntil = GetTickCount64() + 2600;
}

bool InRect(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

D2D1_COLOR_F Hex(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        ((rgb >> 16) & 0xFF) / 255.0f,
        ((rgb >> 8) & 0xFF) / 255.0f,
        (rgb & 0xFF) / 255.0f,
        a
    );
}

std::wstring VkToShortName(int vk) {
    switch (vk) {
        case VK_INSERT:   return L"INS";
        case VK_DELETE:   return L"DEL";
        case VK_HOME:     return L"HOME";
        case VK_END:      return L"END";
        case VK_PRIOR:    return L"PGUP";
        case VK_NEXT:     return L"PGDN";
        case VK_OEM_3:    return L"~";
        case VK_TAB:      return L"TAB";
        case VK_PAUSE:    return L"PAUSE";
        case VK_MULTIPLY: return L"NUM*";
        case VK_ADD:      return L"NUM+";
        case VK_SUBTRACT: return L"NUM-";
        default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F12) {
        return L"F" + std::to_wstring(vk - VK_F1 + 1);
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return L"NUM" + std::to_wstring(vk - VK_NUMPAD0);
    }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    UINT sc = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
    wchar_t name[32] = {};
    if (GetKeyNameTextW(static_cast<LONG>(sc << 16), name, 32) > 0) {
        std::wstring s(name);
        if (s.size() > 6) s = s.substr(0, 6);
        return s;
    }
    return L"KEY";
}

void RefreshBackupList() {
    g.saveBackups = ListSaveBackups();
    if (g.selectedBackupIdx >= static_cast<int>(g.saveBackups.size())) {
        g.selectedBackupIdx = 0;
    }
}

void SetInputCaptureMode(bool captureKeyboard) {
    if (!g.hwnd) return;
    LONG_PTR ex = GetWindowLongPtrW(g.hwnd, GWL_EXSTYLE);
    if (captureKeyboard || g.view == ViewState::Launcher) {
        ex &= ~WS_EX_NOACTIVATE;
    } else {
        ex |= WS_EX_NOACTIVATE;
    }
    SetWindowLongPtrW(g.hwnd, GWL_EXSTYLE, ex);
    if (captureKeyboard) {
        SetForegroundWindow(g.hwnd);
        SetFocus(g.hwnd);
    }
}

void BeginInlineEdit(const std::wstring& id, int32_t currentVal, int32_t minV, int32_t maxV,
                     std::function<void(int32_t)> onCommit) {
    g.rebind = RebindTarget::None;
    g.edit.active = true;
    g.edit.id = id;
    g.edit.buf = std::to_wstring(currentVal);
    g.edit.replaceOnType = true;
    g.edit.originalVal = currentVal;
    g.edit.minV = minV;
    g.edit.maxV = maxV;
    g.edit.onCommit = std::move(onCommit);
    g.hoverKey.clear();
    SetInputCaptureMode(true);
    Toast(L"Type number + Enter (Esc or click away cancels)");
}

void EndInlineEdit(bool commit) {
    if (!g.edit.active) return;
    if (commit && !g.edit.buf.empty() && g.edit.buf != L"-") {
        try {
            long long v = std::stoll(g.edit.buf);
            int32_t clamped = static_cast<int32_t>(std::clamp<long long>(v, g.edit.minV, g.edit.maxV));
            if (clamped != g.edit.originalVal && g.edit.onCommit) {
                g.edit.onCommit(clamped);
            }
        } catch (...) {}
    }
    g.edit.active = false;
    g.edit.replaceOnType = false;
    g.edit.onCommit = nullptr;
    g.edit.id.clear();
    g.edit.buf.clear();
    SetInputCaptureMode(false);
}

void BeginRebind(RebindTarget target) {
    EndInlineEdit(false);
    g.rebind = target;
    SetInputCaptureMode(true);
    Toast(L"Press any key to bind (Esc cancels)");
}

void EndRebind() {
    g.rebind = RebindTarget::None;
    SetInputCaptureMode(false);
}

void ReleaseRT() {
    if (g.brush) { g.brush->Release(); g.brush = nullptr; }
    if (g.rt)    { g.rt->Release();    g.rt = nullptr; }
}

bool EnsureRT() {
    if (g.rt) return true;
    if (!g.d2d || !g.hwnd) return false;
    RECT rc{};
    GetClientRect(g.hwnd, &rc);
    D2D1_SIZE_U sz = D2D1::SizeU(
        static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
        static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top))
    );
    HRESULT hr = g.d2d->CreateHwndRenderTarget(
        D2D1::RenderTargetProperties(),
        D2D1::HwndRenderTargetProperties(g.hwnd, sz, D2D1_PRESENT_OPTIONS_IMMEDIATELY),
        &g.rt
    );
    if (FAILED(hr) || !g.rt) return false;
    if (FAILED(g.rt->CreateSolidColorBrush(Hex(0xFFFFFF), &g.brush))) {
        ReleaseRT();
        return false;
    }
    return true;
}

bool InitD2D() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g.d2d))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&g.dw)))) return false;
    auto mk = [](const wchar_t* fam, float sz, DWRITE_FONT_WEIGHT w, IDWriteTextFormat** out) {
        g.dw->CreateTextFormat(fam, nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                               DWRITE_FONT_STRETCH_NORMAL, sz, L"en-us", out);
        if (*out) {
            (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    };
    mk(L"Segoe UI", 13.0f, DWRITE_FONT_WEIGHT_BOLD, &g.fTitle);
    mk(L"Segoe UI", 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &g.fBody);
    mk(L"Segoe UI", 10.5f, DWRITE_FONT_WEIGHT_NORMAL, &g.fSmall);
    mk(L"Consolas", 12.0f, DWRITE_FONT_WEIGHT_BOLD, &g.fMono);

    g.dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                           DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"en-us", &g.fTip);
    if (g.fTip) {
        g.fTip->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        g.fTip->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        g.fTip->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    }
    return g.fTitle && g.fBody && g.fSmall && g.fMono && g.fTip;
}

void CleanupD2D() {
    ReleaseRT();
    if (g.fTitle) { g.fTitle->Release(); g.fTitle = nullptr; }
    if (g.fBody)  { g.fBody->Release();  g.fBody = nullptr; }
    if (g.fSmall) { g.fSmall->Release(); g.fSmall = nullptr; }
    if (g.fTip)   { g.fTip->Release();   g.fTip = nullptr; }
    if (g.fMono)  { g.fMono->Release();  g.fMono = nullptr; }
    if (g.dw)     { g.dw->Release();     g.dw = nullptr; }
    if (g.d2d)    { g.d2d->Release();    g.d2d = nullptr; }
}

BOOL CALLBACK EnumGameWinProc(HWND hwnd, LPARAM lParam) {
    if (hwnd == g.hwnd) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (g.mem.targetPid == 0 || pid != g.mem.targetPid) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;
    RECT rc{};
    GetWindowRect(hwnd, &rc);
    if ((rc.right - rc.left) < 300 || (rc.bottom - rc.top) < 200) return TRUE;
    *reinterpret_cast<HWND*>(lParam) = hwnd;
    return FALSE;
}

HWND FindGameWindow() {
    if (g.gameHwnd && IsWindow(g.gameHwnd)) return g.gameHwnd;
    if (g.mem.targetPid == 0) return nullptr;
    HWND found = nullptr;
    EnumWindows(EnumGameWinProc, reinterpret_cast<LPARAM>(&found));
    g.gameHwnd = found;
    return found;
}

RECT GetCurrentMonitorWorkArea() {
    RECT work = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (g.hwnd) {
        HMONITOR mon = MonitorFromWindow(g.hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            work = mi.rcWork;
        }
    }
    return work;
}

void ApplyWindowGeometry(bool centerLauncher = false) {
    if (!g.hwnd) return;
    int w = PANEL_W, h = PANEL_H;
    if (g.view == ViewState::Launcher) { w = LAUNCHER_W; h = LAUNCHER_H; }
    else if (g.view == ViewState::Pill) { w = PILL_W; h = PILL_H; }

    int x = g.cfg.panelX;
    int y = g.cfg.panelY;
    if (centerLauncher) {
        x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
        y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    }

    SetInputCaptureMode(g.edit.active || g.rebind != RebindTarget::None);
    SetLayeredWindowAttributes(g.hwnd, 0, g.cfg.OpacityByte(), LWA_ALPHA);
    SetWindowPos(g.hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);

    HRGN rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, 13, 13);
    SetWindowRgn(g.hwnd, rgn, TRUE);

    if (g.rt) {
        g.rt->Resize(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)));
    }
}

// Smart edge-aware fold: folds toward whichever half of the monitor the UI sits on.
void ToggleOverlayView() {
    if (g.view == ViewState::Launcher) return;
    EndInlineEdit(false);
    EndRebind();

    RECT work = GetCurrentMonitorWorkArea();
    int monMidX = (work.left + work.right) / 2;

    if (g.view == ViewState::Panel) {
        int panelCenterX = g.cfg.panelX + PANEL_W / 2;
        if (panelCenterX >= monMidX) {
            // Right half -> anchor right edge so pill folds cleanly to the right
            g.cfg.panelX = g.cfg.panelX + (PANEL_W - PILL_W);
        }
        g.cfg.panelX = std::clamp(g.cfg.panelX, static_cast<int>(work.left), static_cast<int>(work.right) - PILL_W);
        g.cfg.panelY = std::clamp(g.cfg.panelY, static_cast<int>(work.top), static_cast<int>(work.bottom) - PILL_H);
        g.view = ViewState::Pill;
    } else {
        int pillCenterX = g.cfg.panelX + PILL_W / 2;
        if (pillCenterX >= monMidX) {
            // Right half -> unfold leftward from right edge
            g.cfg.panelX = g.cfg.panelX - (PANEL_W - PILL_W);
        }
        g.cfg.panelX = std::clamp(g.cfg.panelX, static_cast<int>(work.left), static_cast<int>(work.right) - PANEL_W);
        g.cfg.panelY = std::clamp(g.cfg.panelY, static_cast<int>(work.top), static_cast<int>(work.bottom) - PANEL_H);
        g.view = ViewState::Panel;
    }

    SaveUiPrefs(g.cfg);
    ApplyWindowGeometry(false);
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void ApplyFreezes() {
    if (!g.mem.IsAttached()) return;
    if (g.freezeGodMode && g.mem.IsInActiveMatch()) {
        uintptr_t pIntox = g.mem.GetCombatantIntoxPtr(false);
        if (pIntox) {
            if (g.mem.fields.intoxCurrentIntox.valid) g.mem.Write<int32_t>(pIntox + g.mem.fields.intoxCurrentIntox.off, 0);
            if (g.mem.fields.intoxBarPercent.valid)   g.mem.Write<float>(pIntox + g.mem.fields.intoxBarPercent.off, 0.0f);
            if (g.mem.fields.intoxLostFlag.valid)     g.mem.Write<uint8_t>(pIntox + g.mem.fields.intoxLostFlag.off, 0);
        }
    }
    if (g.freezeLives && g.mem.fields.runLives.valid) {
        uintptr_t run = g.mem.GetRunStatePtr();
        if (run && !g.mem.IsRunBlank(run)) {
            int32_t ml = 3, cur = 0;
            if (g.mem.fields.runMaxLives.valid) g.mem.Read<int32_t>(run + g.mem.fields.runMaxLives.off, ml);
            if (ml < 1) ml = 3;
            if (!g.mem.Read<int32_t>(run + g.mem.fields.runLives.off, cur) || cur != ml) {
                g.mem.Write<int32_t>(run + g.mem.fields.runLives.off, ml);
                if (g.cfg.autoSyncSave && !g.mem.IsSaveBusy() && g.mem.fields.saveLives.valid) {
                    uintptr_t save = g.mem.GetSaveMirrorPtr();
                    if (save) g.mem.Write<int32_t>(save + g.mem.fields.saveLives.off, ml);
                }
            }
        }
    }
}

void RunUserAutoDiscover() {
    if (!g.mem.IsAttached()) {
        Toast(L"Attach to game first");
        return;
    }
    ReflectionSummary sum;
    bool ok = g.mem.AutoDiscoverAndReflect(g.offsets, sum);
    if (ok && (g.mem.GetRunStatePtr() != 0 || sum.found > 0)) {
        g.cfg.offsetSource = "discovered";
        SaveOffsetsConfig(g.offsets, GetDiscoveredOffsetsPath());
        { std::string src = g.cfg.offsetSource; MutateConfig([&](AppConfig& c) { c.offsetSource = src; }); }
        g.discoverPromptDismissed = false;
        g.reflectedRun = sum.hasRun;
        g.reflectedMatch = sum.hasMatch && sum.hasIntox;
        Toast(L"Auto-Discover: reflected " + std::to_wstring(sum.found) + L"/" + std::to_wstring(sum.total) + L" fields");
    } else {
        Toast(L"Auto-Discover could not find RunState (load a save/run first)");
    }
}

void SwitchOffsetSource(const std::string& src) {
    g.cfg.offsetSource = (src == "discovered") ? "discovered" : "official";
    { std::string src = g.cfg.offsetSource; MutateConfig([&](AppConfig& c) { c.offsetSource = src; }); }
    g.offsets = LoadOffsetsConfig(g.cfg.offsetSource);
    g.mem.ApplyOffsets(g.offsets, true);
    g.discoverPromptDismissed = false;
    g.reflectedRun = false;
    g.reflectedMatch = false;
    if (g.cfg.UseDiscoveredOffsets() && g.mem.IsAttached() && g.mem.GetRunStatePtr() != 0) {
        ReflectionSummary sum = g.mem.RunUE5Reflection();
        g.reflectedRun = sum.hasRun;
        g.reflectedMatch = sum.hasMatch && sum.hasIntox;
        Toast(L"Using Auto-Discovered (" + std::to_wstring(sum.found) + L"/" + std::to_wstring(sum.total) + L" reflected)");
    } else {
        Toast(g.cfg.UseDiscoveredOffsets() ? L"Switched to Auto-Discovered offsets" : L"Switched to Official (Repo) offsets");
    }
}

std::wstring LauncherExePath() {
    wchar_t buf[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(_countof(buf)));
    return buf;
}

void UpdateInstalledState() {
    g.cachedInstalled = IsInstalledInGame(g.cfg);
    g.cachedRemoved = !g.cachedInstalled && InstallFilesWereRemoved(g.cfg.gameBinDir);
}

void RefreshInstallList() {
    g.installs = LoadInstalls();
    g.installs.erase(std::remove_if(g.installs.begin(), g.installs.end(), [](const GameInstall& i) {
        return !GameExeIn(Utf8ToWide(i.binDir));
    }), g.installs.end());
}

// Makes sure g.game describes the selected copy. When nothing changed on disk (the normal case)
// this is two file attribute lookups. Steam's libraries are only searched if the game is gone.
void RefreshGameDetection() {
    g.lastDetectMs = GetTickCount64();
    if (!g.game.binDir.empty() && SameDir(g.game.binDir, g.cfg.gameBinDir) &&
        g.game.stamp == InstallStamp(g.game.binDir)) return;
    g.game = DetectGame(g.cfg.gameBinDir);
    if (g.game.binDir.empty()) return;
    if (!SameDir(g.game.binDir, g.cfg.gameBinDir)) {
        g.cfg.gameBinDir = g.game.binDir;
        std::string dir = g.game.binDir;
        MutateConfig([&](AppConfig& c) { c.gameBinDir = dir; });
    }
    RememberInstall(g.game.binDir);
    RefreshInstallList();
    UpdateInstalledState();
}

// The build the offsets are for: the user's pick, else the detected build.
std::string CurrentGameBuild() {
    return (g.overrideApplies && !g.cfg.gameBuildOverride.empty()) ? g.cfg.gameBuildOverride : g.game.build;
}

// Builds offered in the game version picker (after "Auto"), newest first.
std::vector<std::string> GameBuildChoices() {
    std::vector<std::string> out = ListLocalOffsetBuilds();
    for (const auto& b : g.offsetsUpdater.PublishedBuilds()) out.push_back(b);
    if (IsBuildId(g.game.build)) out.push_back(g.game.build);
    if (IsBuildId(g.cfg.gameBuildOverride)) out.push_back(g.cfg.gameBuildOverride);
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        return a.size() != b.size() ? a.size() > b.size() : a > b;
    });
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// "" = auto-detect. Switches the active offsets to that build (cached ones right away, then
// the published file is fetched).
void SelectGameBuild(const std::string& build) {
    g.cfg.gameBuildOverride = build;
    MutateConfig([&](AppConfig& c) { c.gameBuildOverride = build; });
    std::string eff = CurrentGameBuild();
    bool local = !eff.empty() && ApplyOffsetsForBuild(eff);
    if (local && !g.cfg.UseDiscoveredOffsets()) {
        g.offsets = LoadOffsetsConfig(g.cfg.offsetSource);
        g.mem.ApplyOffsets(g.offsets, true);
    }
    if (!g.cfg.githubRepo.empty() && !eff.empty()) g.offsetsUpdater.StartCheckAsync(g.cfg.githubRepo, eff);
    std::wstring which = build.empty() ? L"Auto-detect" : (L"Build " + Utf8ToWide(build));
    Toast(which + (eff.empty() ? L": game not found"
                  : local ? L": offsets loaded"
                          : L": downloading offsets..."));
}

// "Steam (C:)" for Steam's copy, the (shortened) folder for any other.
std::wstring InstallLabel(const GameDetection& d) {
    std::wstring dir = Utf8ToWide(d.binDir);
    if (!dir.empty()) dir[0] = static_cast<wchar_t>(towupper(dir[0]));
    if (d.steam) return L"Steam (" + dir.substr(0, 2) + L")";
    const std::wstring tail = L"\\PUKEY_GODDESS_SHOT_TRICK\\Binaries\\Win64";
    if (dir.size() > tail.size() &&
        _wcsicmp(dir.c_str() + dir.size() - tail.size(), tail.c_str()) == 0) dir.resize(dir.size() - tail.size());
    return dir.size() <= 32 ? dir : dir.substr(0, 3) + L"..." + dir.substr(dir.size() - 26);
}

// Switches the launcher (Auto-Start, game version, offsets) to another copy of the game.
// By value: callers pass an entry of g.installs, which is rebuilt in here.
void SelectInstall(std::string binDir) {
    if (!SameDir(binDir, g.cfg.gameBinDir) || g.game.binDir.empty()) {
        g.cfg.gameBinDir = binDir;
        MutateConfig([&](AppConfig& c) { c.gameBinDir = binDir; });
        g.game = GameDetection{};
        RefreshGameDetection();
        SelectGameBuild(""); // a version picked by hand was for the other copy
    }
    RememberInstall(binDir);
    RefreshInstallList();
    UpdateInstalledState();
    Toast(L"Selected " + InstallLabel(g.game));
}

void CycleInstall(int dir) {
    RefreshInstallList();
    int n = static_cast<int>(g.installs.size());
    if (n == 0) return;
    int idx = -1;
    for (int i = 0; i < n; ++i) if (SameDir(g.installs[i].binDir, g.cfg.gameBinDir)) idx = i;
    if (n == 1 && idx == 0) {
        Toast(L"Only one install found: use Browse, or start the other one");
        return;
    }
    SelectInstall(g.installs[idx < 0 ? 0 : (idx + dir + n) % n].binDir);
}

// A game that was just started is the copy the user means: select it, and remember it if it is
// new. Looks only at Unreal game windows (no process list), and at each process once.
void FollowRunningGame() {
    DWORD pid = 0;
    std::wstring exe;
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"UnrealWindow", nullptr)) != nullptr;) {
        DWORD p = 0;
        GetWindowThreadProcessId(w, &p);
        if (!p) continue;
        if (p == g.seenGamePid) return;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p);
        if (!h) continue;
        wchar_t path[MAX_PATH * 2] = {};
        DWORD len = static_cast<DWORD>(_countof(path));
        if (QueryFullProcessImageNameW(h, 0, path, &len)) exe.assign(path, len);
        CloseHandle(h);
        size_t cut = exe.find_last_of(L'\\');
        if (cut != std::wstring::npos && _wcsicmp(exe.c_str() + cut + 1, GAME_EXE) == 0) {
            pid = p;
            exe.resize(cut);
            break;
        }
    }
    if (!pid) return;
    g.seenGamePid = pid;
    std::string dir = WideToUtf8(exe);
    if (!SameDir(dir, g.cfg.gameBinDir) || g.game.binDir.empty()) SelectInstall(dir);
}

void BrowseForGame() {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        Toast(L"Could not open the folder picker");
        return;
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    dlg->SetTitle(L"Pick the game's folder");
    std::wstring picked;
    if (SUCCEEDED(dlg->Show(g.hwnd))) {
        IShellItem* item = nullptr;
        PWSTR path = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item))) {
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) picked = path;
            CoTaskMemFree(path);
            item->Release();
        }
    }
    dlg->Release();
    if (picked.empty()) return;
    std::string bin = ResolvePickedFolder(picked);
    if (bin.empty()) Toast(L"The game isn't in that folder");
    else SelectInstall(bin);
}

void StartLauncherSelfUpdate() {
    g.launcherUpdateStarted = true;
    g.updater.StartLauncherUpdateAsync(LauncherExePath());
}

// After a launcher update: installs the RefluxCore.dll and version.dll that update just downloaded
// from the release into the game (when Auto-Start is installed, or Install was what started the
// update), then deletes them. Never uses the DLLs built into this exe: those are older.
// Returns false (and toasts) only when an install was due and failed.
bool InstallDownloadedDlls(const UpdateInfo& up) {
    // The core is shared by every copy of the game, so an update is also due when only a copy
    // that isn't selected has Auto-Start (its folder is then the target, not the selected one).
    std::string target = (g.installAfterLauncherUpdate || IsInstalledInGame(g.cfg))
                       ? std::string() : OtherAutoStartDir(g.cfg.gameBinDir);
    bool due = g.installAfterLauncherUpdate || IsInstalledInGame(g.cfg) || !target.empty();
    g.installAfterLauncherUpdate = false;
    bool ok = true;
    if (due) {
        RefreshGameDetection();
        std::wstring msg;
        if (target.empty() && g.game.binDir.empty()) {
            msg = L"Game not found: the new launcher will offer Install once it is";
            ok = false;
        } else {
            ok = SafeInstallOrUpdate(g.cfg, up.launcherStub, up.launcherCore, up.latestVersion, msg, target);
            if (IsInstalledInGame(g.cfg)) RememberInstall(g.cfg.gameBinDir, 1);
            UpdateInstalledState();
        }
        if (!ok) Toast(msg);
    }
    GitHubUpdater::DeleteDownloadedDlls(up.launcherCore, up.launcherStub);
    return ok;
}

void RestartLauncher() {
    std::wstring exe = LauncherExePath();
    std::wstring cmd = L"\"" + exe + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        PostMessageW(g.hwnd, WM_CLOSE, 0, 0);
    } else {
        Toast(L"Launcher updated: start RefluxMenu again to use it");
    }
}

void FillRR(const D2D1_RECT_F& r, float rad, uint32_t col, float a = 1.0f) {
    g.brush->SetColor(Hex(col, a));
    g.rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g.brush);
}

void StrokeRR(const D2D1_RECT_F& r, float rad, uint32_t col, float w = 1.0f) {
    g.brush->SetColor(Hex(col));
    g.rt->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g.brush, w);
}

void Text(const std::wstring& s, const D2D1_RECT_F& r, IDWriteTextFormat* fmt,
          uint32_t col, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    fmt->SetTextAlignment(align);
    g.brush->SetColor(Hex(col));
    g.rt->DrawTextW(s.c_str(), static_cast<UINT32>(s.size()), fmt, r, g.brush);
}

float MeasureTextWidth(const std::wstring& s, IDWriteTextFormat* fmt, float maxW) {
    if (!g.dw || !fmt || s.empty()) return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(g.dw->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), fmt, maxW, 32.0f, &layout)) || !layout) {
        return maxW;
    }
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    layout->Release();
    return std::min(maxW, std::ceil(m.width));
}

void AddTip(const D2D1_RECT_F& r, const std::wstring& tip) {
    if (!tip.empty()) g.tips.push_back({ r, tip });
}

void Button(const D2D1_RECT_F& r, const std::wstring& label, uint32_t bg, uint32_t hoverBg,
            uint32_t fg, std::function<void()> cb, IDWriteTextFormat* fmt = nullptr,
            bool enabled = true, const std::wstring& tip = L"") {
    bool hov = enabled && InRect(r, g.mouseX, g.mouseY);
    FillRR(r, 6.0f, enabled ? (hov ? hoverBg : bg) : 0x1A1C26);
    StrokeRR(r, 6.0f, enabled ? (hov ? 0xF472B6 : 0x33384A) : 0x252836, 1.0f);
    Text(label, r, fmt ? fmt : g.fSmall, enabled ? fg : 0x52586B, DWRITE_TEXT_ALIGNMENT_CENTER);
    AddTip(r, tip);
    if (enabled && cb) {
        g.buttons.push_back({ r, std::move(cb) });
    }
}

// Inline number box. While replaceOnType is set the current value is shown "selected":
// the first digit typed replaces it instead of being appended to it.
void DrawEditBox(const D2D1_RECT_F& r) {
    FillRR(r, 4.0f, 0x0F172A);
    StrokeRR(r, 4.0f, 0x38BDF8, 1.3f);
    if (g.edit.replaceOnType) {
        float tw = MeasureTextWidth(g.edit.buf, g.fMono, r.right - r.left - 6.0f);
        float cx = (r.left + r.right) * 0.5f;
        g.brush->SetColor(Hex(0x1D4ED8));
        g.rt->FillRectangle(D2D1::RectF(cx - tw * 0.5f - 2.0f, r.top + 3.0f, cx + tw * 0.5f + 2.0f, r.bottom - 3.0f), g.brush);
        Text(g.edit.buf, r, g.fMono, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        bool blink = ((GetTickCount64() / 450) % 2) == 0;
        Text(g.edit.buf + (blink ? L"_" : L""), r, g.fMono, 0x38BDF8, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

// Address resolvers: evaluated when a value is drawn AND again at the moment it is written,
// so an edit committed after a match/level change never writes through a stale pointer.
using AddrFn = std::function<uintptr_t()>;

// While the run object holds nothing (no save yet, or mid-load) rows show "--" and take no edits,
// so nothing blank can be synced over the real save.
uintptr_t LiveRunPtr() {
    uintptr_t run = g.mem.GetRunStatePtr();
    return (run && !g.mem.IsRunBlank(run)) ? run : 0;
}

AddrFn RunFieldAddr(const FieldOff& f) {
    return [&f]() { return MemorySession::FieldAddr(LiveRunPtr(), f); };
}

// Call right before changing a run value: takes the undo point if there is none, or if the old
// one belongs to another run / an older load, and records which value changes. Undo only puts
// back what was recorded here.
void PrepareUndo(uintptr_t addr) {
    if (!g.mem.SnapshotMatchesLive(g.runSnapshot)) {
        g.runSnapshot = RunSnapshot{};
        g.mem.CaptureRunSnapshot(g.runSnapshot);
    }
    g.mem.MarkSnapshotTouched(g.runSnapshot, addr);
}

void PrepareUndoSearchState() {
    if (g.runSnapshot.valid) g.runSnapshot.touched |= kSnapSearchBit;
}

uintptr_t ActiveIntoxPtr(bool femme) {
    return g.mem.IsInActiveMatch() ? g.mem.GetCombatantIntoxPtr(femme) : 0;
}

AddrFn IntoxFieldAddr(bool femme, const FieldOff& f) {
    return [femme, &f]() { return MemorySession::FieldAddr(ActiveIntoxPtr(femme), f); };
}

void IntRow(float y, const std::wstring& label, AddrFn resolve, int32_t stepSm, int32_t stepBg,
            int32_t minV = -999999, int32_t maxV = 999999, const std::wstring& tip = L"",
            bool syncSave = true, std::function<void(int32_t)> onAfterWrite = nullptr, bool fieldValid = true) {
    uintptr_t addr = resolve ? resolve() : 0;
    D2D1_RECT_F rowRect = D2D1::RectF(12.0f, y, PANEL_W - 12.0f, y + 29.0f);
    FillRR(rowRect, 6.0f, fieldValid ? 0x181B25 : 0x14161F);

    D2D1_RECT_F labelRect = D2D1::RectF(20.0f, y, 196.0f, y + 29.0f);
    Text(label, labelRect, g.fSmall, fieldValid ? 0xD8DCE8 : 0x52586A);
    float tw = MeasureTextWidth(label, g.fSmall, 176.0f);
    std::wstring effectiveTip = !fieldValid
        ? L"Offset unavailable for this game version"
        : (tip.empty() ? L"Double-click value to edit" : tip);
    AddTip(D2D1::RectF(20.0f, y + 4.0f, 20.0f + tw + 4.0f, y + 25.0f), effectiveTip);

    int32_t val = 0;
    bool ok = fieldValid && (addr != 0) && g.mem.Read<int32_t>(addr, val);
    D2D1_RECT_F valRect = D2D1::RectF(200.0f, y + 3.0f, 260.0f, y + 26.0f);

    bool isEditing = g.edit.active && g.edit.id == label;
    if (isEditing) {
        DrawEditBox(valRect);
    } else {
        bool valHov = ok && InRect(valRect, g.mouseX, g.mouseY);
        if (valHov) {
            FillRR(valRect, 4.0f, 0x222636);
            StrokeRR(valRect, 4.0f, 0x38BDF8, 0.8f);
        }
        Text(ok ? std::to_wstring(val) : L"--", D2D1::RectF(200.0f, y, 256.0f, y + 29.0f),
             g.fMono, ok ? 0xF8FAFC : 0x64748B, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }

    if (ok) {
        g.dblHits.push_back({ valRect, [label, val, addr, resolve, minV, maxV, syncSave, onAfterWrite]() {
            uint32_t gen = g.mem.attachGeneration;
            BeginInlineEdit(label, val, minV, maxV, [addr, resolve, gen, syncSave, onAfterWrite](int32_t nv) {
                // Re-resolve now: the object may have been freed/replaced while the user typed.
                uintptr_t now = resolve ? resolve() : 0;
                if (!now || now != addr || gen != g.mem.attachGeneration) {
                    Toast(L"Value moved (match/level changed) - edit discarded");
                    return;
                }
                if (syncSave) PrepareUndo(now);
                g.mem.Write<int32_t>(now, nv);
                if (onAfterWrite) onAfterWrite(nv);
                if (syncSave && g.cfg.autoSyncSave) g.mem.SyncLiveToSaveMirror();
                Toast(L"Set to " + std::to_wstring(nv));
            });
        } });
    }

    auto mod = [resolve, minV, maxV, syncSave, onAfterWrite](int32_t d) {
        uintptr_t addr = resolve ? resolve() : 0;
        if (!addr) return;
        int32_t c = 0;
        if (g.mem.Read<int32_t>(addr, c)) {
            if (maxV < minV) return;
            // Steps never push past the row's limits, and a value already outside them (set by
            // the game itself) only moves by the step: it is never snapped to the limit.
            int64_t n = static_cast<int64_t>(c) + d;
            if (d > 0) n = std::min<int64_t>(n, std::max<int64_t>(maxV, c));
            else       n = std::max<int64_t>(n, std::min<int64_t>(minV, c));
            int32_t nv = static_cast<int32_t>(n);
            if (nv == c) return;
            if (syncSave) PrepareUndo(addr);
            g.mem.Write<int32_t>(addr, nv);
            if (onAfterWrite) onAfterWrite(nv);
            if (syncSave && g.cfg.autoSyncSave) g.mem.SyncLiveToSaveMirror();
        }
    };

    float bx = 266.0f;
    if (stepBg > 0) {
        Button(D2D1::RectF(bx, y + 3.0f, bx + 28.0f, y + 26.0f), L"-" + std::to_wstring(stepBg),
               0x252938, 0x3A3F54, 0xE2E8F0, [mod, stepBg]() { mod(-stepBg); }, nullptr, ok);
    }
    bx += 31.0f;
    Button(D2D1::RectF(bx, y + 3.0f, bx + 22.0f, y + 26.0f), L"-",
           0x252938, 0x3A3F54, 0xE2E8F0, [mod, stepSm]() { mod(-stepSm); }, nullptr, ok);
    bx += 25.0f;
    Button(D2D1::RectF(bx, y + 3.0f, bx + 22.0f, y + 26.0f), L"+",
           0x252938, 0x3A3F54, 0xE2E8F0, [mod, stepSm]() { mod(stepSm); }, nullptr, ok);
    bx += 25.0f;
    if (stepBg > 0) {
        Button(D2D1::RectF(bx, y + 3.0f, bx + 31.0f, y + 26.0f), L"+" + std::to_wstring(stepBg),
               0x252938, 0x3A3F54, 0xF472B6, [mod, stepBg]() { mod(stepBg); }, nullptr, ok);
    }
}

void ToggleRow(float y, const std::wstring& label, bool& val, std::function<void()> onChange = nullptr,
               const std::wstring& tip = L"", RebindTarget rebindKey = RebindTarget::None) {
    float rowW = (g.view == ViewState::Launcher) ? static_cast<float>(LAUNCHER_W) : static_cast<float>(PANEL_W);
    D2D1_RECT_F rowRect = D2D1::RectF(12.0f, y, rowW - 12.0f, y + 30.0f);
    FillRR(rowRect, 6.0f, 0x181B25);

    D2D1_RECT_F labelRect = D2D1::RectF(20.0f, y, rowW - 138.0f, y + 30.0f);
    Text(label, labelRect, g.fBody, 0xE2E8F0);
    float tw = MeasureTextWidth(label, g.fBody, rowW - 158.0f);
    AddTip(D2D1::RectF(20.0f, y + 4.0f, 20.0f + tw + 4.0f, y + 26.0f), tip);

    if (rebindKey != RebindTarget::None) {
        D2D1_RECT_F keyRect = D2D1::RectF(rowW - 134.0f, y + 4.0f, rowW - 80.0f, y + 26.0f);
        bool reb = (g.rebind == rebindKey);
        bool khov = InRect(keyRect, g.mouseX, g.mouseY);
        FillRR(keyRect, 5.0f, reb ? 0x3D2E10 : (khov ? 0x262A3B : 0x1E2130));
        StrokeRR(keyRect, 5.0f, reb ? 0xFBBF24 : (khov ? 0x38BDF8 : 0x2F3346), 0.9f);
        int vk = (rebindKey == RebindTarget::GodModeKey) ? g.cfg.godModeKey : g.cfg.toggleKey;
        std::wstring ktxt = reb ? L"[KEY?]" : (L"[" + VkToShortName(vk) + L"]");
        Text(ktxt, keyRect, g.fSmall, reb ? 0xFBBF24 : 0x94A3B8, DWRITE_TEXT_ALIGNMENT_CENTER);
        AddTip(keyRect, L"Double-click to rebind hotkey");
        g.dblHits.push_back({ keyRect, [rebindKey]() { BeginRebind(rebindKey); } });
    }

    Button(D2D1::RectF(rowW - 74.0f, y + 4.0f, rowW - 18.0f, y + 26.0f),
           val ? L"ON" : L"OFF",
           val ? 0x9D174D : 0x252938, val ? 0xBE185D : 0x3A3F54,
           val ? 0xFFFFFF : 0x94A3B8,
           [&val, onChange]() {
               val = !val;
               if (onChange) onChange();
           });
}

void Bar(float x, float y, float w, float h, float pct, uint32_t col) {
    pct = std::clamp(pct, 0.0f, 1.0f);
    FillRR(D2D1::RectF(x, y, x + w, y + h), h * 0.5f, 0x252938);
    if (pct > 0.01f) FillRR(D2D1::RectF(x, y, x + w * pct, y + h), h * 0.5f, col);
}

void DrawDelayedTooltip(float winW, float winH) {
    if (g.dragging || g.edit.active || g.rebind != RebindTarget::None) {
        g.hoverKey.clear();
        return;
    }

    std::wstring curText;
    D2D1_RECT_F curRect{};
    for (auto it = g.tips.rbegin(); it != g.tips.rend(); ++it) {
        if (InRect(it->rect, g.mouseX, g.mouseY)) {
            curText = it->text;
            curRect = it->rect;
            break;
        }
    }

    if (curText.empty()) {
        g.hoverKey.clear();
        return;
    }

    ULONGLONG now = GetTickCount64();
    if (curText != g.hoverKey) {
        g.hoverKey = curText;
        g.hoverRect = curRect;
        g.hoverSinceMs = now;
        g.hoverAnchorX = g.mouseX;
        g.hoverAnchorY = g.mouseY;
        return;
    }

    if (now - g.hoverSinceMs < TOOLTIP_DELAY_MS) {
        return;
    }

    // Measure wrapped text from top-left (m.top == 0 with NEAR alignment)
    float maxBoxW = std::min(winW - 20.0f, 240.0f);
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(g.dw->CreateTextLayout(curText.c_str(), static_cast<UINT32>(curText.size()),
                                      g.fTip, maxBoxW - 14.0f, 48.0f, &layout)) || !layout) {
        return;
    }
    DWRITE_TEXT_METRICS m{};
    layout->GetMetrics(&m);
    float boxW = std::clamp(std::ceil(m.width) + 14.0f, 48.0f, maxBoxW);
    float boxH = std::max(20.0f, std::ceil(m.height) + 8.0f);

    float bx = std::clamp(curRect.left, 8.0f, winW - boxW - 8.0f);
    float by = curRect.bottom + 4.0f;
    if (by + boxH > winH - 8.0f) {
        by = curRect.top - boxH - 4.0f;
    }
    by = std::clamp(by, 6.0f, winH - boxH - 6.0f);

    D2D1_RECT_F box = D2D1::RectF(bx, by, bx + boxW, by + boxH);
    FillRR(D2D1::RectF(bx + 1.5f, by + 1.5f, bx + boxW + 1.5f, by + boxH + 1.5f), 5.0f, 0x000000, 0.55f);
    FillRR(box, 5.0f, 0x0B0E17, 1.0f);
    StrokeRR(box, 5.0f, 0x475569, 1.0f);

    g.brush->SetColor(Hex(0xE2E8F0));
    g.rt->DrawTextLayout(D2D1::Point2F(bx + 7.0f, by + 4.0f), layout, g.brush);
    layout->Release();
}

// --- Update prompt helpers ---
// One switch: Manual (an Update button shows when a new version is out) or Auto (installs without asking).
void UpdateModeToggle(float right, float top, float bottom) {
    bool autoOn = g.cfg.autoUpdate;
    Button(D2D1::RectF(right - 98.0f, top, right, bottom),
           autoOn ? L"Updates: Auto" : L"Updates: Manual",
           autoOn ? 0x10331F : 0x252938, autoOn ? 0x15803D : 0x3A3F54, autoOn ? 0x86EFAC : 0xCBD5E1,
           []() {
               g.cfg.autoUpdate = !g.cfg.autoUpdate;
               SaveUiPrefs(g.cfg);
               Toast(g.cfg.autoUpdate ? L"Auto updates: new versions install by themselves"
                                      : L"Manual updates: you click Update when one is out");
           }, g.fSmall, true,
           autoOn ? L"New versions install without asking. Click to switch to Manual"
                  : L"You click Update when a new version is out. Click to switch to Auto");
}

// --- Views ---
void RenderLauncher() {
    FillRR(D2D1::RectF(0, 0, LAUNCHER_W, LAUNCHER_H), 12.0f, 0x11131C);
    StrokeRR(D2D1::RectF(1, 1, LAUNCHER_W - 1, LAUNCHER_H - 1), 11.0f, 0x35394A, 1.2f);

    FillRR(D2D1::RectF(1, 1, LAUNCHER_W - 1, 38.0f), 11.0f, 0x181B28);
    Text(std::wstring(L"REFLUXMENU  v") + APP_VERSION + (IS_DEV_BUILD ? L"  DEV" : L""),
         D2D1::RectF(14, 4, 240, 36), g.fTitle, 0xF472B6);
    Button(D2D1::RectF(LAUNCHER_W - 34, 8, LAUNCHER_W - 10, 30), L"X", 0x262938, 0xBE185D, 0xFFFFFF,
           []() { PostMessageW(g.hwnd, WM_CLOSE, 0, 0); });

    bool installed = g.cachedInstalled;
    bool removed = g.cachedRemoved;
    bool hasPending = !g.cfg.pendingVersion.empty();
    bool hasPrev = !g.cfg.previousVersion.empty();

    FillRR(D2D1::RectF(14, 48, LAUNCHER_W - 14, 96), 8.0f, 0x181B25);
    StrokeRR(D2D1::RectF(14, 48, LAUNCHER_W - 14, 96), 8.0f, 0x2B2F40);

    std::wstring stLine = removed ? L"Auto-Start: files removed (antivirus?)"
                        : !installed ? L"Auto-Start: Not Installed"
                        : hasPending ? (L"Auto-Start: v" + Utf8ToWide(g.cfg.pendingVersion) + L" (Pending Check)")
                                     : (L"Auto-Start: v" + (g.cfg.activeVersion.empty() ? std::wstring(APP_VERSION) : Utf8ToWide(g.cfg.activeVersion)) + L" (Verified)");
    Text(stLine, D2D1::RectF(24, 52, LAUNCHER_W - 24, 72), g.fBody,
         removed ? 0xF59E0B : !installed ? 0x94A3B8 : (hasPending ? 0xFBBF24 : 0x34D399));

    std::wstring prevLine = hasPrev
        ? (L"Rollback Backup: v" + Utf8ToWide(g.cfg.previousVersion) + L" ready")
        : L"AppData: %APPDATA%\\RefluxMenu";
    Text(prevLine, D2D1::RectF(24, 72, LAUNCHER_W - 24, 92), g.fSmall, 0x64748B);

    Button(D2D1::RectF(14, 108, LAUNCHER_W - 14, 146),
           L"Attach Now  (No Install, Zero Game Edits)",
           0x1E3A5F, 0x2563EB, 0xFFFFFF,
           []() {
               g.view = ViewState::Panel;
               RefreshBackupList();
               g.mem.TryAttachExternal(g.offsets);
               ApplyWindowGeometry(false);
               FollowRunningGame();
               Toast(g.mem.IsAttached() ? L"Attached to game" : L"Waiting for game launch...");
           }, g.fBody, true, L"Attaches externally; zero game file edits");

    // Install / Update never goes backwards: a newer release on GitHub updates the launcher
    // first, and SafeInstallOrUpdate refuses any core older than the installed or staged one.
    UpdateInfo up = g.updater.GetSnapshot();
    bool ghNewer = VersionIsNewer(up.latestVersion, APP_VERSION_A) &&
                   (up.status == UpdateStatus::UpdateAvailable || up.status == UpdateStatus::LauncherUpdating ||
                    up.status == UpdateStatus::LauncherReady);
    std::string installedVer = NewerVersion(g.cfg.activeVersion, g.cfg.pendingVersion);
    bool launcherOutdated = VersionIsNewer(installedVer, APP_VERSION_A);
    bool canInstall = ghNewer ? (up.status == UpdateStatus::UpdateAvailable && GitHubUpdater::HasLauncherAssets(up))
                              : !launcherOutdated;
    std::wstring installLabel =
          ghNewer ? (L"Install v" + Utf8ToWide(up.latestVersion) + L" From GitHub")
        : launcherOutdated ? (L"Installed v" + Utf8ToWide(installedVer) + L" is newer than this launcher")
        : (installed && installedVer == APP_VERSION_A) ? L"Refresh Auto-Start Files  (v" + std::wstring(APP_VERSION) + L")"
        : installed ? (L"Update Auto-Start to v" + std::wstring(APP_VERSION) + L"  (Backup + Verify)")
        : removed ? L"Repair Auto-Start  (Files Were Removed)"
                  : L"Install Auto-Start  (Loads With Game)";
    Button(D2D1::RectF(14, 154, LAUNCHER_W - 14, 190), installLabel,
           0x701A3E, 0xBE185D, 0xFFFFFF,
           []() {
               // Everything is checked again at click time, never from what was on screen.
               UpdateInfo u = g.updater.GetSnapshot();
               if (u.status == UpdateStatus::Checking) {
                   Toast(L"Checking GitHub for a newer version first, try again in a moment");
                   return;
               }
               if (VersionIsNewer(u.latestVersion, APP_VERSION_A)) {
                   if (u.status == UpdateStatus::UpdateAvailable && GitHubUpdater::HasLauncherAssets(u)) {
                       // The user asked to install while a newer release is out: that release's
                       // DLLs are downloaded and installed, never the older ones in this exe.
                       g.installAfterLauncherUpdate = true;
                       StartLauncherSelfUpdate();
                       Toast(L"v" + Utf8ToWide(u.latestVersion) + L" is on GitHub: updating the launcher first");
                       return;
                   }
                   if (u.status == UpdateStatus::LauncherUpdating || u.status == UpdateStatus::LauncherReady) {
                       Toast(u.statusText);
                       return;
                   }
               }
               RefreshGameDetection();
               if (g.game.binDir.empty()) {
                   Toast(L"Game not found: start the game, or click Browse");
                   return;
               }
               // No newer release is out: the DLLs built into this exe are this launcher's version
               // (checked against it). A newer release goes through the GitHub download above.
               std::wstring stubSrc, coreSrc, msg;
               if (!PrepareLauncherPayload(g.hInst, APP_VERSION_A, coreSrc, stubSrc, msg)) {
                   Toast(msg);
                   return;
               }
               SafeInstallOrUpdate(g.cfg, stubSrc, coreSrc, APP_VERSION_A, msg);
               if (IsInstalledInGame(g.cfg)) RememberInstall(g.cfg.gameBinDir, 1);
               UpdateInstalledState();
               Toast(msg);
           }, g.fBody, canInstall,
           ghNewer ? L"A newer RefluxMenu is on GitHub: downloads it, installs it into the game and updates the launcher"
           : launcherOutdated ? L"The game already has a newer version than this launcher; nothing to install"
                              : L"Checks versions, then installs RefluxCore.dll and version.dll into the game");

    float half = (LAUNCHER_W - 36.0f) * 0.5f;
    Button(D2D1::RectF(14, 198, 14 + half, 228),
           L"Rollback Previous", 0x262938, 0xB45309, 0xFDE68A,
           []() {
               std::wstring msg;
               RollbackToPrevious(g.cfg, msg);
               g.cachedInstalled = IsInstalledInGame(g.cfg);
               Toast(msg);
           }, g.fSmall, hasPrev, L"Restores previous archived version");

    Button(D2D1::RectF(22 + half, 198, LAUNCHER_W - 14, 228),
           L"Uninstall", 0x262938, 0x991B1B, 0xFCA5A5,
           []() {
               std::wstring msg;
               if (UninstallFromGame(g.cfg, msg)) RememberInstall(g.cfg.gameBinDir, 0);
               UpdateInstalledState();
               Toast(msg);
           }, g.fSmall, installed, L"Removes version.dll from the selected game folder");

    // Which copy of the game: Steam's by default, plus any that was started or picked with Browse.
    bool found = !g.game.binDir.empty();
    bool several = g.installs.size() > 1;
    FillRR(D2D1::RectF(14, 236, LAUNCHER_W - 14, 264), 8.0f, 0x181B25);
    StrokeRR(D2D1::RectF(14, 236, LAUNCHER_W - 14, 264), 8.0f, 0x2B2F40);
    Text(found ? L"Game: " + InstallLabel(g.game) : std::wstring(L"Start the game or click Browse"),
         D2D1::RectF(24, 236, LAUNCHER_W - 146, 264), g.fSmall, found ? 0x34D399 : 0xF59E0B);
    AddTip(D2D1::RectF(24, 236, LAUNCHER_W - 146, 264),
           found ? Utf8ToWide(g.game.binDir) : std::wstring(L"Keep this window open and start the game: it is found by itself"));
    Button(D2D1::RectF(LAUNCHER_W - 142, 239, LAUNCHER_W - 116, 261), L"<", 0x252938, 0x3A3F54, 0xE2E8F0,
           []() { CycleInstall(-1); }, nullptr, several, L"Previous install");
    Button(D2D1::RectF(LAUNCHER_W - 112, 239, LAUNCHER_W - 86, 261), L">", 0x252938, 0x3A3F54, 0xE2E8F0,
           []() { CycleInstall(1); }, nullptr, several, L"Next install");
    Button(D2D1::RectF(LAUNCHER_W - 82, 239, LAUNCHER_W - 18, 261), L"Browse", 0x252938, 0x3A3F54, 0xE2E8F0,
           []() { PostMessageW(g.hwnd, WM_BROWSE_GAME, 0, 0); }, g.fSmall, true,
           L"Pick the game's folder. Starting the game while this window is open adds it too");

    // Game version: auto-detected (shown as such) or picked by hand from the builds offsets exist for.
    FillRR(D2D1::RectF(14, 268, LAUNCHER_W - 14, 296), 8.0f, 0x181B25);
    StrokeRR(D2D1::RectF(14, 268, LAUNCHER_W - 14, 296), 8.0f, 0x2B2F40);
    bool autoMode = g.cfg.gameBuildOverride.empty();
    std::string eff = CurrentGameBuild();
    std::wstring line2 = autoMode
        ? (g.game.build.empty() ? L"Auto: version not recognized" : (L"Auto: build " + Utf8ToWide(g.game.build)))
        : (L"Build " + Utf8ToWide(g.cfg.gameBuildOverride) + L" (manual)");
    bool mismatch = !autoMode && !g.game.build.empty() && g.game.build != g.cfg.gameBuildOverride;
    Text(line2, D2D1::RectF(24, 268, LAUNCHER_W - 92, 296), g.fBody, (mismatch || eff.empty()) ? 0xFBBF24 : 0xE2E8F0);
    OffsetsConfig effOffsets;
    bool offsetsKnown = !eff.empty() && LoadOffsetsForBuild(eff, effOffsets);
    AddTip(D2D1::RectF(24, 268, LAUNCHER_W - 92, 296),
           (mismatch ? (L"The installed game is build " + Utf8ToWide(g.game.build) + L". ") : std::wstring()) +
           (eff.empty() ? L"Unknown game version: values may be wrong. Pick a build with < >, or use Scan UE5 in the Config tab"
            : offsetsKnown ? (L"Offsets v" + std::to_wstring(effOffsets.offsetsVersion) + L" ready for build " + Utf8ToWide(eff))
                           : (L"No offsets saved for build " + Utf8ToWide(eff) + L" yet (downloaded when published)")));
    auto cycle = [](int dir) {
        std::vector<std::string> opts = GameBuildChoices();
        opts.insert(opts.begin(), std::string()); // "" = Auto
        int idx = 0;
        for (int i = 0; i < static_cast<int>(opts.size()); ++i) {
            if (opts[i] == g.cfg.gameBuildOverride) idx = i;
        }
        idx = (idx + dir + static_cast<int>(opts.size())) % static_cast<int>(opts.size());
        SelectGameBuild(opts[idx]);
    };
    Button(D2D1::RectF(LAUNCHER_W - 78, 271, LAUNCHER_W - 50, 293), L"<", 0x252938, 0x3A3F54, 0xE2E8F0,
           [cycle]() { cycle(-1); }, nullptr, true, L"Previous game version (Auto = detect)");
    Button(D2D1::RectF(LAUNCHER_W - 46, 271, LAUNCHER_W - 18, 293), L">", 0x252938, 0x3A3F54, 0xE2E8F0,
           [cycle]() { cycle(1); }, nullptr, true, L"Next game version (Auto = detect)");

    bool promptUpdate = !g.cfg.autoUpdate && up.status == UpdateStatus::UpdateAvailable &&
                        VersionIsNewer(up.latestVersion, APP_VERSION_A) && GitHubUpdater::HasLauncherAssets(up);
    if (promptUpdate) {
        FillRR(D2D1::RectF(12, 304, LAUNCHER_W - 12, 334), 6.0f, 0x1E293B);
        StrokeRR(D2D1::RectF(12, 304, LAUNCHER_W - 12, 334), 6.0f, 0x38BDF8, 1.0f);
        Text(L"v" + Utf8ToWide(up.latestVersion) + L" is available", D2D1::RectF(20, 304, LAUNCHER_W - 110, 334), g.fSmall, 0xE0F2FE);
        Button(D2D1::RectF(LAUNCHER_W - 100, 308, LAUNCHER_W - 18, 330), L"Update", 0x0369A1, 0x0284C7, 0xFFFFFF,
               []() {
                   StartLauncherSelfUpdate();
                   Toast(L"Updating the launcher...");
               }, g.fSmall, true, L"Downloads the new version, checks it, and restarts the launcher");
    } else {
        ToggleRow(304, L"Keep Old Versions for Rollback", g.cfg.keepOldVersions,
                  []() { SaveUiPrefs(g.cfg); }, L"Archives old DLL before updating");
    }

    FillRR(D2D1::RectF(14, LAUNCHER_H - 30, LAUNCHER_W - 14, LAUNCHER_H - 10), 6.0f, 0x171924);
    ULONGLONG now = GetTickCount64();
    if (!g.toast.empty() && now < g.toastUntil) {
        Text(g.toast, D2D1::RectF(22, LAUNCHER_H - 30, LAUNCHER_W - 118, LAUNCHER_H - 10), g.fSmall, 0x34D399);
    } else {
        Text(IS_DEV_BUILD ? L"Dev build: app updates are off"
             : up.statusText.empty() ? L"Checking for updates..." : up.statusText,
             D2D1::RectF(22, LAUNCHER_H - 30, LAUNCHER_W - 118, LAUNCHER_H - 10), g.fSmall,
             up.status == UpdateStatus::Error ? 0xF59E0B : 0x64748B);
    }
    UpdateModeToggle(LAUNCHER_W - 14.0f, LAUNCHER_H - 30.0f, LAUNCHER_H - 10.0f);
    DrawDelayedTooltip(static_cast<float>(LAUNCHER_W), static_cast<float>(LAUNCHER_H));
}

void RenderPill() {
    D2D1_RECT_F full = D2D1::RectF(0, 0, PILL_W, PILL_H);
    bool hov = InRect(full, g.mouseX, g.mouseY);
    FillRR(full, 12.0f, hov ? 0x1E2130 : 0x13151F);
    StrokeRR(D2D1::RectF(1, 1, PILL_W - 1, PILL_H - 1), 11.0f, hov ? 0xF472B6 : 0x3B3F54, 1.2f);

    bool active = g.freezeGodMode || g.freezeLives;
    g.brush->SetColor(Hex(active ? 0x34D399 : 0xF472B6));
    g.rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(13.0f, PILL_H * 0.5f), 4.0f, 4.0f), g.brush);
    Text(L"RefluxMenu", D2D1::RectF(22, 0, PILL_W - 6, PILL_H), g.fTitle, 0xF8FAFC, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void RenderBattle(float y) {
    uintptr_t match = g.mem.GetMatchCtrlPtr();
    bool inActiveMatch = g.mem.IsInActiveMatch();
    uintptr_t pInt = inActiveMatch ? g.mem.GetCombatantIntoxPtr(false) : 0;
    uintptr_t fInt = inActiveMatch ? g.mem.GetCombatantIntoxPtr(true) : 0;

    int32_t turn = 0;
    bool hasTurn = inActiveMatch && match && g.mem.fields.matchCurrentTurn.valid &&
                   g.mem.Read<int32_t>(match + g.mem.fields.matchCurrentTurn.off, turn);

    FillRR(D2D1::RectF(12, y, PANEL_W - 12, y + 92), 8.0f, 0x181B25);
    StrokeRR(D2D1::RectF(12, y, PANEL_W - 12, y + 92), 8.0f, 0x2B2F40);

    // CurrentTurn counts from 0; the game's own HUD shows it as TURN 1.
    std::wstring hdr = hasTurn ? (L"MATCH  |  TURN " + std::to_wstring(turn + 1))
                     : (match  ? L"BAR / SEARCH  (NOT IN MATCH)" : L"NO ACTIVE MATCH");
    Text(hdr, D2D1::RectF(20, y + 4, PANEL_W - 20, y + 20), g.fSmall,
         hasTurn ? 0xF472B6 : (match ? 0xFBBF24 : 0x64748B));

    int32_t pc = 0, pm = 100, fc = 0, fm = 100;
    float pp = 0.0f, fp = 0.0f;
    bool intoxValid = g.mem.fields.intoxCurrentIntox.valid && g.mem.fields.intoxMaxIntox.valid;
    if (pInt && intoxValid) {
        g.mem.Read(pInt + g.mem.fields.intoxCurrentIntox.off, pc);
        g.mem.Read(pInt + g.mem.fields.intoxMaxIntox.off, pm);
        if (g.mem.fields.intoxBarPercent.valid) g.mem.Read(pInt + g.mem.fields.intoxBarPercent.off, pp);
    }
    if (fInt && intoxValid) {
        g.mem.Read(fInt + g.mem.fields.intoxCurrentIntox.off, fc);
        g.mem.Read(fInt + g.mem.fields.intoxMaxIntox.off, fm);
        if (g.mem.fields.intoxBarPercent.valid) g.mem.Read(fInt + g.mem.fields.intoxBarPercent.off, fp);
    }

    Text((pInt && intoxValid) ? (L"You   " + std::to_wstring(pc) + L"/" + std::to_wstring(pm)) : L"You   --/--",
         D2D1::RectF(20, y + 22, 180, y + 38), g.fMono, 0x38BDF8);
    Bar(20, y + 40, PANEL_W - 40, 8, (pInt && intoxValid) ? pp : 0.0f, 0x38BDF8);

    Text((fInt && intoxValid) ? (L"Femme " + std::to_wstring(fc) + L"/" + std::to_wstring(fm)) : L"Femme --/--",
         D2D1::RectF(20, y + 54, 180, y + 70), g.fMono, 0xFB7185);
    Bar(20, y + 72, PANEL_W - 40, 8, (fInt && intoxValid) ? fp : 0.0f, 0xFB7185);

    y += 100.0f;

    float half = (PANEL_W - 30.0f) * 0.5f;
    Button(D2D1::RectF(12, y, 12 + half, y + 30), L"Sober Up (0)", 0x1E3A5F, 0x2563EB, 0xFFFFFF,
           []() {
               uintptr_t pInt = ActiveIntoxPtr(false);
               if (!pInt) { Toast(L"Not in an active match"); return; }
               if (g.mem.fields.intoxCurrentIntox.valid) g.mem.Write<int32_t>(pInt + g.mem.fields.intoxCurrentIntox.off, 0);
               if (g.mem.fields.intoxBarPercent.valid)   g.mem.Write<float>(pInt + g.mem.fields.intoxBarPercent.off, 0.0f);
               if (g.mem.fields.intoxLostFlag.valid)     g.mem.Write<uint8_t>(pInt + g.mem.fields.intoxLostFlag.off, 0);
               Toast(L"Your intoxication reset to 0");
           }, g.fBody, inActiveMatch && pInt != 0 && g.mem.fields.intoxCurrentIntox.valid,
           g.mem.fields.intoxCurrentIntox.valid ? L"Resets your intox to 0 (active match only)" : L"Offset unavailable for this game version");

    Button(D2D1::RectF(18 + half, y, PANEL_W - 12, y + 30), L"Instant Win", 0x701A3E, 0xBE185D, 0xFFFFFF,
           []() {
               uintptr_t fInt = ActiveIntoxPtr(true);
               if (!fInt) { Toast(L"Not in an active match"); return; }
               int32_t m = 36;
               if (g.mem.fields.intoxMaxIntox.valid) g.mem.Read(fInt + g.mem.fields.intoxMaxIntox.off, m);
               if (m < 1) m = 36;
               if (g.mem.fields.intoxCurrentIntox.valid) g.mem.Write<int32_t>(fInt + g.mem.fields.intoxCurrentIntox.off, m);
               if (g.mem.fields.intoxBarPercent.valid)   g.mem.Write<float>(fInt + g.mem.fields.intoxBarPercent.off, 1.0f);
               Toast(L"Femme set to max (" + std::to_wstring(m) + L"/" + std::to_wstring(m) + L")");
           }, g.fBody, inActiveMatch && fInt != 0 && intoxValid,
           intoxValid ? L"Sets Femme to max (wins next drink)" : L"Offset unavailable for this game version");

    y += 36.0f;
    ToggleRow(y, L"God Mode (Freeze 0)", g.freezeGodMode, nullptr,
              L"Locks your intox at 0 during active matches", RebindTarget::GodModeKey);
    y += 36.0f;
    auto recalcP = [](int32_t) { g.mem.RecalcIntoxPercent(ActiveIntoxPtr(false)); };
    auto recalcF = [](int32_t) { g.mem.RecalcIntoxPercent(ActiveIntoxPtr(true)); };
    IntRow(y, L"Your Intoxication", IntoxFieldAddr(false, g.mem.fields.intoxCurrentIntox), 1, 10, 0, 9999,
           L"Match-only (auto-recalculates bar %)", false, recalcP, g.mem.fields.intoxCurrentIntox.valid);
    y += 33.0f;
    IntRow(y, L"Your Max Intoxication", IntoxFieldAddr(false, g.mem.fields.intoxMaxIntox), 5, 25, 1, 9999,
           L"Match-only (auto-recalculates bar %)", false, recalcP, g.mem.fields.intoxMaxIntox.valid);
    y += 33.0f;
    IntRow(y, L"Femme Intoxication", IntoxFieldAddr(true, g.mem.fields.intoxCurrentIntox), 1, 10, 0, 9999,
           L"Match-only (auto-recalculates bar %)", false, recalcF, g.mem.fields.intoxCurrentIntox.valid);
    y += 33.0f;
    IntRow(y, L"Femme Max Intoxication", IntoxFieldAddr(true, g.mem.fields.intoxMaxIntox), 5, 25, 1, 9999,
           L"Match-only (auto-recalculates bar %)", false, recalcF, g.mem.fields.intoxMaxIntox.valid);
}

void RenderStats(float y) {
    uintptr_t run = g.mem.GetRunStatePtr();
    int32_t curMaxLives = 3;
    if (run && g.mem.fields.runMaxLives.valid) {
        g.mem.Read(run + g.mem.fields.runMaxLives.off, curMaxLives);
        if (curMaxLives < 1) curMaxLives = 3;
    }
    float w3 = (PANEL_W - 36.0f) / 3.0f;

    Button(D2D1::RectF(12, y, 12 + w3, y + 28), L"Max Coins", 0x3D2E10, 0xB45309, 0xFDE68A,
           []() {
               uintptr_t run = LiveRunPtr();
               if (!run || !g.mem.fields.runCoins.valid) { Toast(L"No active run"); return; }
               uintptr_t addr = run + g.mem.fields.runCoins.off;
               int32_t c = 0;
               if (g.mem.Read(addr, c)) {
                   int32_t maxC = g.mem.GetMaxCoins();
                   if (c >= maxC) { Toast(L"Coins already at the maximum"); return; }
                   PrepareUndo(addr);
                   g.mem.Write<int32_t>(addr, maxC);
                   if (g.cfg.autoSyncSave) g.mem.SyncLiveToSaveMirror();
                   Toast(L"Coins set to " + std::to_wstring(maxC) + L" (game maximum)");
               }
           }, nullptr, run != 0 && g.mem.fields.runCoins.valid,
           g.mem.fields.runCoins.valid ? L"Sets coins to the game's maximum (999)" : L"Offset unavailable for this game version");

    Button(D2D1::RectF(18 + w3, y, 18 + 2 * w3, y + 28), L"Full Lives", 0x164E3B, 0x059669, 0xD1FAE5,
           []() {
               uintptr_t run = LiveRunPtr();
               if (!run || !g.mem.fields.runLives.valid) { Toast(L"No active run"); return; }
               int32_t m = 3;
               if (g.mem.fields.runMaxLives.valid) g.mem.Read(run + g.mem.fields.runMaxLives.off, m);
               PrepareUndo(run + g.mem.fields.runLives.off);
               g.mem.Write<int32_t>(run + g.mem.fields.runLives.off, std::max<int32_t>(1, m));
               if (g.cfg.autoSyncSave) g.mem.SyncLiveToSaveMirror();
               Toast(L"Lives refilled");
           }, nullptr, run != 0 && g.mem.fields.runLives.valid,
           g.mem.fields.runLives.valid ? L"Refills Lives / Candles back to Max Lives" : L"Offset unavailable for this game version");

    Button(D2D1::RectF(24 + 2 * w3, y, PANEL_W - 12, y + 28),
           g.cfg.autoSyncSave ? L"Auto-Sync ON" : L"Sync Save",
           0x3B1D5E, 0x7C3AED, 0xEDE9FE,
           []() {
               Toast(g.mem.SyncLiveToSaveMirror() ? L"Synced -> Save Mirror" : L"Save Mirror unavailable");
           }, nullptr, !g.cfg.autoSyncSave,
           g.cfg.autoSyncSave
               ? L"Auto-Sync is active in Config"
               : L"Copies edits to RAM Save Mirror");

    y += 34.0f;
    ToggleRow(y, L"Freeze Lives", g.freezeLives, nullptr, L"Keeps Lives locked at Max Lives");
    y += 36.0f;
    int32_t maxCoins = g.mem.GetMaxCoins();
    IntRow(y, L"Coins", RunFieldAddr(g.mem.fields.runCoins), 10, 100, 0, maxCoins,
           L"0 to " + std::to_wstring(maxCoins) + L" (the game's limit)", true, nullptr, g.mem.fields.runCoins.valid);
    y += 33.0f;
    IntRow(y, L"Lives (1..Max)", RunFieldAddr(g.mem.fields.runLives), 1, 5, 1, curMaxLives,
           L"Clamped to 1..MaxLives to prevent save/candle mismatch", true, nullptr, g.mem.fields.runLives.valid);
    y += 33.0f;
    IntRow(y, L"Max Lives (Session)", RunFieldAddr(g.mem.fields.runMaxLives), 1, 5, 1, 99,
           L"Session-only (not stored in .sav); clamps Lives if lowered", true,
           [](int32_t newMax) {
               uintptr_t run = LiveRunPtr();
               if (!run || !g.mem.fields.runLives.valid) return;
               int32_t lp = 1;
               if (g.mem.Read(run + g.mem.fields.runLives.off, lp) && lp > newMax) {
                   g.mem.MarkSnapshotTouched(g.runSnapshot, run + g.mem.fields.runLives.off);
                   g.mem.Write<int32_t>(run + g.mem.fields.runLives.off, std::max<int32_t>(1, newMax));
               }
           }, g.mem.fields.runMaxLives.valid);
    y += 33.0f;
    // Verified in Ghidra and live: the game's load takes PlayerLevel straight from the save
    // (clamped 1..MaxLevel), it is not recomputed from Total XP, so the level is saved.
    IntRow(y, L"Player Level", RunFieldAddr(g.mem.fields.runPlayerLevel), 1, 5, 1, 20,
           L"Saved. Max intox, hand size and lives come from your level, so they update when the game loads",
           true, nullptr, g.mem.fields.runPlayerLevel.valid);
    y += 33.0f;
    IntRow(y, L"Total XP", RunFieldAddr(g.mem.fields.runTotalXP), 50, 500, 0, 999999,
           L"Saved. Editing it doesn't change your Player Level", true, nullptr,
           g.mem.fields.runTotalXP.valid);
    y += 33.0f;
    IntRow(y, L"Starting Hand (1-5)", RunFieldAddr(g.mem.fields.runStartingHandSize), 1, 0, 1, 5,
           L"Game hard-caps InitialActiveTrickCount to 5 in .sav", true, nullptr, g.mem.fields.runStartingHandSize.valid);
    y += 33.0f;
    IntRow(y, L"Max Soul Slots (Session)", RunFieldAddr(g.mem.fields.runMaxSoulSlots), 1, 5, 1, 30,
           L"The game resets this to your level's value whenever it loads the save", true, nullptr, g.mem.fields.runMaxSoulSlots.valid);
}

void RenderRun(float y) {
    uintptr_t run = g.mem.GetRunStatePtr();
    RunHealthReport health = g.mem.InspectRunHealth();
    int issues = health.valid ? health.IssueCount() : 0;

    std::wstring healthTip = L"Checks & fixes mismatched Lives, Intox, Hand Size, or stuck stage";
    if (issues > 0) {
        healthTip = L"Issues found: ";
        if (health.livesMismatch) healthTip += L"[Lives mismatch] ";
        if (health.alcoholMaxDesync) healthTip += L"[Intox save mismatch] ";
        if (health.handSizeOutOfRange) healthTip += L"[Hand size > 5] ";
        if (health.levelRoundInvalid) healthTip += L"[Invalid level/round] ";
    }

    float half = (PANEL_W - 30.0f) * 0.5f;
    Button(D2D1::RectF(12, y, 12 + half, y + 28),
           issues > 0 ? (L"Fix Save (" + std::to_wstring(issues) + L" Issue" + (issues > 1 ? L"s)" : L")"))
                      : L"Save Check: OK",
           issues > 0 ? 0x991B1B : 0x164E3B,
           issues > 0 ? 0xDC2626 : 0x059669,
           0xFFFFFF,
           []() {
               std::wstring msg;
               g.mem.AutoFixRunAndSave(msg);
               Toast(msg);
           }, g.fSmall, run != 0, healthTip);

    float qW = (half - 6.0f) * 0.5f;
    Button(D2D1::RectF(18 + half, y, 18 + half + qW, y + 28),
           g.runSnapshot.valid ? L"Clear Undo" : L"Set Undo",
           g.runSnapshot.valid ? 0x252938 : 0x1E3A5F,
           g.runSnapshot.valid ? 0x475569 : 0x2563EB,
           0xFFFFFF,
           []() {
               if (g.runSnapshot.valid) {
                   g.runSnapshot.valid = false;
                   Toast(L"Undo point cleared");
               } else if (LiveRunPtr() && g.mem.CaptureRunSnapshot(g.runSnapshot)) {
                   Toast(L"Undo point saved (click Undo Edits to restore)");
               } else {
                   Toast(L"No active run");
               }
           }, g.fSmall, run != 0,
           g.runSnapshot.valid
               ? L"Clears the saved Undo point (auto-saved before your first edit)"
               : L"Saves current Run & Stats so you can Undo temp edits later");

    Button(D2D1::RectF(24 + half + qW, y, PANEL_W - 12, y + 28),
           L"Undo Edits",
           0x3D2E10, 0xB45309, 0xFDE68A,
           []() {
               int changed = 0;
               if (g.mem.RestoreRunSnapshot(g.runSnapshot, &changed)) {
                   g.runSnapshot.valid = false;
                   Toast(changed > 0
                       ? (L"Undid edits (" + std::to_wstring(changed) + L" value" + (changed > 1 ? L"s" : L"") + L" restored)")
                       : L"Already at saved values (undo cleared)");
               } else {
                   if (!g.mem.SnapshotMatchesLive(g.runSnapshot)) {
                       g.runSnapshot = RunSnapshot{};
                       Toast(L"Undo point was from another run or load: cleared, nothing changed");
                   } else {
                       Toast(L"Game busy saving: try Undo again in a moment");
                   }
               }
           }, g.fSmall, run != 0 && g.runSnapshot.valid,
           L"Reverts Run & Stats edits back to the saved Undo point");

    y += 34.0f;
    // Stage Edit Spawn Destination row (Bar by default, or direct Match)
    D2D1_RECT_F spRow = D2D1::RectF(12.0f, y, PANEL_W - 12.0f, y + 29.0f);
    FillRR(spRow, 6.0f, 0x181B25);
    Text(L"Stage Edit Spawns In", D2D1::RectF(20.0f, y, 220.0f, y + 29.0f), g.fSmall, 0xD8DCE8);
    float spTw = MeasureTextWidth(L"Stage Edit Spawns In", g.fSmall, 196.0f);
    AddTip(D2D1::RectF(20.0f, y + 4.0f, 20.0f + spTw + 4.0f, y + 25.0f),
           L"Choose whether editing Level/Round spawns you in the Bar (default) or straight into a Match");
    bool barMode = g.cfg.spawnInBarOnStageEdit;
    Button(D2D1::RectF(PANEL_W - 142.0f, y + 3.0f, PANEL_W - 80.0f, y + 26.0f), L"Bar",
           barMode ? 0x164E3B : 0x252938, barMode ? 0x059669 : 0x3A3F54,
           barMode ? 0xD1FAE5 : 0x94A3B8,
           []() {
               // Preference only: the save is changed when you actually edit Level/Round.
               g.cfg.spawnInBarOnStageEdit = true;
               SaveUiPrefs(g.cfg);
               Toast(L"Next Level/Round edit will spawn in Bar");
           }, g.fSmall, true, L"Spawn in Bar (Search phase) when changing Level/Round");
    Button(D2D1::RectF(PANEL_W - 76.0f, y + 3.0f, PANEL_W - 16.0f, y + 26.0f), L"Match",
           !barMode ? 0x9D174D : 0x252938, !barMode ? 0xBE185D : 0x3A3F54,
           !barMode ? 0xFFFFFF : 0x94A3B8,
           []() {
               // Preference only: the save is changed when you actually edit Level/Round.
               g.cfg.spawnInBarOnStageEdit = false;
               SaveUiPrefs(g.cfg);
               Toast(L"Next Level/Round edit will spawn directly in Match");
           }, g.fSmall, true, L"Boot straight into a Match when changing Level/Round");

    y += 33.0f;
    // 99 Showdowns in Hell runs as level 5 with its own save: switching it to a story level would
    // turn the challenge save into a story save, so the row is locked there.
    const bool challengeRun = g.mem.IsChallengeRun();
    if (challengeRun) {
        FillRR(D2D1::RectF(12.0f, y, PANEL_W - 12.0f, y + 29.0f), 6.0f, 0x14161F);
        Text(L"Story Level", D2D1::RectF(20.0f, y, 196.0f, y + 29.0f), g.fSmall, 0x52586A);
        AddTip(D2D1::RectF(20.0f, y + 4.0f, 120.0f, y + 25.0f),
               L"99 Showdowns in Hell is running (level 5). Its level can't be changed from here");
        Text(L"99 Showdowns", D2D1::RectF(150.0f, y, 256.0f, y + 29.0f), g.fSmall, 0x94A3B8,
             DWRITE_TEXT_ALIGNMENT_TRAILING);
    } else
    IntRow(y, L"Story Level (1-4)", RunFieldAddr(g.mem.fields.runStoryLevel), 1, 0, 1, 4,
           L"Resets Round to 0 & applies selected Bar/Match spawn mode", true,
           [](int32_t) {
               uintptr_t run = LiveRunPtr();
               if (!run) return;
               if (g.mem.fields.runRoundInLevel.valid) {
                   g.mem.MarkSnapshotTouched(g.runSnapshot, run + g.mem.fields.runRoundInLevel.off);
                   g.mem.Write<int32_t>(run + g.mem.fields.runRoundInLevel.off, 0);
               }
               g.mem.UpdateMilestoneFlag();
               PrepareUndoSearchState();
               g.mem.SetStageSpawnMode(g.cfg.spawnInBarOnStageEdit);
           }, g.mem.fields.runStoryLevel.valid);
    y += 33.0f;
    IntRow(y, challengeRun ? L"Round (0-98)" : L"Round (0-99)", RunFieldAddr(g.mem.fields.runRoundInLevel), 1,
           10, 0, challengeRun ? 98 : 99,
           challengeRun ? L"0 = Round 1 ... 98 = Round 99 of 99 Showdowns in Hell"
                        : L"Wins on this level: 0 = Round 1, 2 = Round 3, 3 = key scene; the game keeps counting after 3", true,
           [](int32_t) {
               if (!LiveRunPtr()) return;
               g.mem.UpdateMilestoneFlag();
               PrepareUndoSearchState();
               g.mem.SetStageSpawnMode(g.cfg.spawnInBarOnStageEdit);
           }, g.mem.fields.runRoundInLevel.valid);
    y += 33.0f;
    IntRow(y, L"Rounds Played (Session)", RunFieldAddr(g.mem.fields.runTotalRoundsPlayed), 1, 5, 0, 9999,
           L"Rounds played this session: the game does not store this in the save", true, [](int32_t) { g.mem.UpdateMilestoneFlag(); }, g.mem.fields.runTotalRoundsPlayed.valid);
    y += 33.0f;
    IntRow(y, L"Highest Round Cleared", RunFieldAddr(g.mem.fields.runHighestRoundCleared), 1, 5, 0, 9999,
           L"", true, nullptr, g.mem.fields.runHighestRoundCleared.valid);
    y += 33.0f;
    // Base + Perm Bonus is the max the save stores. The game keeps Base in [0, MaxAlcoholMax] and
    // Base + Perm Bonus in [0, MaxAlcoholMax] (99); the menu also keeps the sum >= 1.
    int32_t baseAlc = 15, permAlc = 0;
    if (uintptr_t lr = LiveRunPtr()) {
        if (g.mem.fields.runBaseMaxIntox.valid)   g.mem.Read(lr + g.mem.fields.runBaseMaxIntox.off, baseAlc);
        if (g.mem.fields.runPermIntoxBonus.valid) g.mem.Read(lr + g.mem.fields.runPermIntoxBonus.off, permAlc);
    }
    int32_t maxAlc = g.mem.GetMaxAlcoholMax();
    int32_t baseMin = std::clamp<int32_t>(1 - permAlc, 1, maxAlc);
    int32_t baseMax = std::clamp<int32_t>(maxAlc - permAlc, 1, maxAlc);
    int32_t permMin = std::clamp<int32_t>(1 - baseAlc, -maxAlc, maxAlc);
    int32_t permMax = std::clamp<int32_t>(maxAlc - baseAlc, -maxAlc, maxAlc);
    IntRow(y, L"Base Max Intox (Session)", RunFieldAddr(g.mem.fields.runBaseMaxIntox), 5, 25, baseMin, baseMax,
           L"Resets to your level's value when the game loads: use Permanent Intox Bonus for a lasting change. "
           L"The game caps Base + Perm Bonus at " + std::to_wstring(maxAlc),
           true, nullptr, g.mem.fields.runBaseMaxIntox.valid);
    y += 33.0f;
    IntRow(y, L"Permanent Intox Bonus", RunFieldAddr(g.mem.fields.runPermIntoxBonus), 5, 25, permMin, permMax,
           L"Saved: signed +/- modifier added to Base Max Intox", true, nullptr, g.mem.fields.runPermIntoxBonus.valid);
    y += 33.0f;
    IntRow(y, L"Base Max Hand (Session)", RunFieldAddr(g.mem.fields.runBaseMaxHandSize), 1, 5, 1, 30,
           L"The game resets this to your level's value whenever it loads the save", true, nullptr, g.mem.fields.runBaseMaxHandSize.valid);
}

// --- Queued / restart save restore ---
bool RestoreHelperRunning() {
    if (!g.restoreHelper) return false;
    if (WaitForSingleObject(g.restoreHelper, 0) == WAIT_TIMEOUT) return true;
    CloseHandle(g.restoreHelper);
    g.restoreHelper = nullptr;
    g.restoreQueuedTag.clear();
    return false;
}

void CancelRestoreHelper() {
    if (RestoreHelperRunning()) {
        TerminateProcess(g.restoreHelper, 1);
        WaitForSingleObject(g.restoreHelper, 2000);
    }
    if (g.restoreHelper) CloseHandle(g.restoreHelper);
    g.restoreHelper = nullptr;
    g.restoreQueuedTag.clear();
}

std::wstring ModulePath(HMODULE mod) {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(mod, buf, MAX_PATH);
    return buf;
}

// Starts `rundll32 <copy of RefluxCore.dll>,RefluxRestoreHelper <pid> <relaunch> <tag>`.
// A private copy is used so the helper never locks the active core (which a staged update
// may need to replace on the next launch).
bool StartRestoreHelper(const std::wstring& tag, bool relaunch, std::wstring& outMsg) {
    CancelRestoreHelper();

    // Only one helper may wait at a time (it exits at once if another holds this mutex). A helper
    // started by the other window (launcher vs in-game menu) is invisible to this one, and
    // starting a second one would say "Queued" while the other window's backup gets restored.
    if (HANDLE other = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\RefluxMenu_RestoreHelper")) {
        CloseHandle(other);
        outMsg = L"A restore or restart is already waiting (started from the other RefluxMenu window). "
                 L"Close the game to let it finish, or cancel it there first.";
        return false;
    }

    DWORD pid = (g.mode == RunMode::InGameAutoStart) ? GetCurrentProcessId() : g.mem.targetPid;
    if (!pid) {
        outMsg = L"Game process not found";
        return false;
    }

    std::wstring src;
    if (g.mode == RunMode::InGameAutoStart) {
        src = ModulePath(g.hInst);
    } else if (FileExistsW(GetActiveCoreDllPath())) {
        src = GetActiveCoreDllPath();
    } else {
        std::wstring stub, err;
        if (!PrepareLauncherPayload(g.hInst, APP_VERSION_A, src, stub, err)) {
            outMsg = err;
            return false;
        }
    }
    if (!FileExistsW(src)) {
        outMsg = L"RefluxCore.dll not found for restore helper";
        return false;
    }

    // Remove leftovers from earlier helpers (in-use ones simply fail to delete).
    std::wstring appData = GetAppDataDir();
    WIN32_FIND_DATAW fd{};
    HANDLE fh = FindFirstFileW((appData + L"\\restore_helper_*.dll").c_str(), &fd);
    if (fh != INVALID_HANDLE_VALUE) {
        do { DeleteFileW((appData + L"\\" + fd.cFileName).c_str()); } while (FindNextFileW(fh, &fd));
        FindClose(fh);
    }
    std::wstring helperDll = appData + L"\\restore_helper_" + std::to_wstring(GetTickCount64()) + L".dll";
    if (!CopyFileW(src.c_str(), helperDll.c_str(), FALSE)) {
        outMsg = L"Could not prepare restore helper";
        return false;
    }

    wchar_t sysDir[MAX_PATH] = {};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sysDir) + L"\\rundll32.exe\" \"" + helperDll +
                       L"\",RefluxRestoreHelper " + std::to_wstring(pid) + L" " +
                       (relaunch ? L"1 " : L"0 ") + tag;

    // The game can exit before the helper gets to look at it, so tell it which copy to start again.
    std::wstring gameExe;
    if (g.mode == RunMode::InGameAutoStart) {
        gameExe = LauncherExePath();
    } else if (HANDLE game = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH * 2] = {};
        DWORD len = static_cast<DWORD>(_countof(path));
        if (QueryFullProcessImageNameW(game, 0, path, &len)) gameExe.assign(path, len);
        CloseHandle(game);
    }
    SetEnvironmentVariableW(L"REFLUX_GAME_EXE", gameExe.empty() ? nullptr : gameExe.c_str());

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    // Break away from any job the game runs in, so the helper isn't killed with the game
    // and isn't counted as "game still running".
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE,
                             CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi);
    if (!ok) {
        ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    }
    if (!ok) {
        DeleteFileW(helperDll.c_str());
        outMsg = L"Could not start restore helper";
        return false;
    }
    CloseHandle(pi.hThread);
    g.restoreHelper = pi.hProcess;
    g.restoreQueuedTag = tag;
    g.restoreRelaunch = relaunch;
    outMsg = relaunch ? L"Restore armed: restarting game..."
                      : (L"Queued " + tag + L": restores when the game closes");
    return true;
}

// Applies a staged update: the helper waits for the game to exit, then starts it again, and the
// version.dll stub installs the staged core on that launch. Needs a second click within 4 s.
void RestartGameToApplyUpdate() {
    ULONGLONG now = GetTickCount64();
    if (now > g.restartArmedUntil) {
        g.restartArmedUntil = now + 4000;
        Toast(L"Click Restart again to apply the update");
        return;
    }
    g.restartArmedUntil = 0;
    std::wstring msg;
    if (!StartRestoreHelper(L"-", true, msg)) {
        Toast(msg);
        return;
    }
    HWND gw = FindGameWindow();
    if (gw) {
        PostMessageW(gw, WM_CLOSE, 0, 0);
        Toast(L"Restarting the game to apply update...");
    } else {
        Toast(L"Close the game: it restarts by itself");
    }
}

void RenderConfig(float y) {
    ToggleRow(y, L"Auto-Sync Save on Edit", g.cfg.autoSyncSave, []() { SaveUiPrefs(g.cfg); },
              L"Mirrors edits to RAM save immediately (use Set Undo / Undo Edits in Run for temp edits)");
    y += 34.0f;
    ToggleRow(y, L"Keep Old Versions", g.cfg.keepOldVersions, []() { SaveUiPrefs(g.cfg); },
              L"Archives old DLL for rollback");
    y += 34.0f;
    if (g.mode == RunMode::InGameAutoStart) {
        D2D1_RECT_F acRow = D2D1::RectF(12.0f, y, PANEL_W - 12.0f, y + 30.0f);
        FillRR(acRow, 6.0f, 0x14161F);
        Text(L"Auto-Close With Game", D2D1::RectF(20.0f, y, PANEL_W - 110.0f, y + 30.0f), g.fBody, 0x64748B);
        float acTw = MeasureTextWidth(L"Auto-Close With Game", g.fBody, PANEL_W - 130.0f);
        AddTip(D2D1::RectF(20.0f, y + 4.0f, 20.0f + acTw + 4.0f, y + 26.0f),
               L"In-game DLL runs inside the game process so it always exits with the game (External .exe only)");
        Button(D2D1::RectF(PANEL_W - 96.0f, y + 4.0f, PANEL_W - 18.0f, y + 26.0f),
               L"DLL Mode", 0x1E2130, 0x1E2130, 0x64748B, nullptr, g.fSmall, false);
    } else {
        ToggleRow(y, L"Auto-Close With Game", g.cfg.autoCloseWithGame, []() { SaveUiPrefs(g.cfg); },
                  L"Closes RefluxMenu.exe automatically when the game exits");
    }
    y += 34.0f;

    // Opacity stepper (exact percent storage — zero rounding drift)
    D2D1_RECT_F opRow = D2D1::RectF(12, y, PANEL_W - 12, y + 30);
    FillRR(opRow, 6.0f, 0x181B25);
    int pct = std::clamp(g.cfg.opacityPercent, 55, 100);
    D2D1_RECT_F opLabelRect = D2D1::RectF(20, y, 200, y + 30);
    Text(L"Overlay Opacity", opLabelRect, g.fBody, 0xE2E8F0);
    float opTw = MeasureTextWidth(L"Overlay Opacity", g.fBody, 180.0f);
    AddTip(D2D1::RectF(20.0f, y + 4.0f, 20.0f + opTw + 4.0f, y + 26.0f), L"Double-click % to type (55-100)");

    D2D1_RECT_F pctRect = D2D1::RectF(220, y + 3, PANEL_W - 102, y + 27);
    bool editingOp = g.edit.active && g.edit.id == L"Opacity";
    if (editingOp) {
        DrawEditBox(pctRect);
    } else {
        if (InRect(pctRect, g.mouseX, g.mouseY)) {
            FillRR(pctRect, 4.0f, 0x222636);
            StrokeRR(pctRect, 4.0f, 0x38BDF8, 0.8f);
        }
        Text(std::to_wstring(pct) + L"%", pctRect, g.fMono, 0xF8FAFC, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    g.dblHits.push_back({ pctRect, [pct]() {
        BeginInlineEdit(L"Opacity", pct, 55, 100, [](int32_t np) {
            g.cfg.opacityPercent = std::clamp(static_cast<int>(np), 55, 100);
            SetLayeredWindowAttributes(g.hwnd, 0, g.cfg.OpacityByte(), LWA_ALPHA);
            SaveUiPrefs(g.cfg);
            Toast(L"Opacity set to " + std::to_wstring(g.cfg.opacityPercent) + L"%");
        });
    } });

    Button(D2D1::RectF(PANEL_W - 94, y + 4, PANEL_W - 58, y + 26), L"-", 0x252938, 0x3A3F54, 0xFFFFFF, []() {
        g.cfg.opacityPercent = std::max(55, g.cfg.opacityPercent - 5);
        SetLayeredWindowAttributes(g.hwnd, 0, g.cfg.OpacityByte(), LWA_ALPHA);
        SaveUiPrefs(g.cfg);
    });
    Button(D2D1::RectF(PANEL_W - 52, y + 4, PANEL_W - 18, y + 26), L"+", 0x252938, 0x3A3F54, 0xFFFFFF, []() {
        g.cfg.opacityPercent = std::min(100, g.cfg.opacityPercent + 5);
        SetLayeredWindowAttributes(g.hwnd, 0, g.cfg.OpacityByte(), LWA_ALPHA);
        SaveUiPrefs(g.cfg);
    });

    y += 35.0f;

    // Compact Save File Backup & Load (.sav only, ~12 KB)
    float half = (PANEL_W - 30.0f) * 0.5f;
    Button(D2D1::RectF(12, y, 12 + half, y + 28), L"Backup Game Save (.sav)", 0x164E3B, 0x059669, 0xD1FAE5,
           []() {
               std::wstring msg;
               if (CreateGameSaveBackup(msg)) RefreshBackupList();
               Toast(msg);
           }, nullptr, true, L"Backs up .sav files (~12 KB)");
    Button(D2D1::RectF(18 + half, y, PANEL_W - 12, y + 28), L"Open Save Backups", 0x252938, 0x3A3F54, 0xE2E8F0,
           []() {
               ShellExecuteW(nullptr, L"open", GetSaveBackupsDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
           }, nullptr, true, L"Opens save_backups folder");

    y += 31.0f;
    bool hasBackups = !g.saveBackups.empty();
    D2D1_RECT_F bkRow = D2D1::RectF(12, y, PANEL_W - 12, y + 28);
    FillRR(bkRow, 6.0f, 0x181B25);

    Button(D2D1::RectF(16, y + 3, 40, y + 25), L"<", 0x252938, 0x3A3F54, 0xE2E8F0,
           []() {
               if (!g.saveBackups.empty()) {
                   g.selectedBackupIdx = (g.selectedBackupIdx + static_cast<int>(g.saveBackups.size()) - 1)
                                       % static_cast<int>(g.saveBackups.size());
               }
           }, nullptr, hasBackups);

    std::wstring bkLabel = hasBackups
        ? (g.saveBackups[g.selectedBackupIdx] + L" (" + std::to_wstring(g.selectedBackupIdx + 1)
           + L"/" + std::to_wstring(g.saveBackups.size()) + L")")
        : L"No save backups yet";
    bool queued = RestoreHelperRunning();
    if (queued) {
        bkLabel = L"Queued: " + g.restoreQueuedTag + (g.restoreRelaunch ? L" (restarting)" : L" (on exit)");
    }
    D2D1_RECT_F bkLabelRect = D2D1::RectF(44, y, PANEL_W - 176, y + 28);
    Text(bkLabel, bkLabelRect, g.fSmall, queued ? 0xFBBF24 : (hasBackups ? 0xE2E8F0 : 0x64748B),
         DWRITE_TEXT_ALIGNMENT_CENTER);
    AddTip(bkLabelRect, queued ? L"This backup is restored as soon as the game closes"
                               : L"Cycle backups, then Load / Queue / Restart");

    Button(D2D1::RectF(PANEL_W - 172, y + 3, PANEL_W - 148, y + 25), L">", 0x252938, 0x3A3F54, 0xE2E8F0,
           []() {
               if (!g.saveBackups.empty()) {
                   g.selectedBackupIdx = (g.selectedBackupIdx + 1) % static_cast<int>(g.saveBackups.size());
               }
           }, nullptr, hasBackups);

    bool gameUp = (g.mode == RunMode::InGameAutoStart) || g.mem.IsAttached();
    if (!gameUp) {
        Button(D2D1::RectF(PANEL_W - 144, y + 3, PANEL_W - 16, y + 25), L"Load", 0x3D2E10, 0xB45309, 0xFDE68A,
               []() {
                   if (g.saveBackups.empty()) return;
                   std::wstring msg;
                   std::wstring tag = g.saveBackups[g.selectedBackupIdx];
                   RestoreGameSaveBackup(tag, msg);
                   // Show the new safety backup, and keep the restored backup selected.
                   RefreshBackupList();
                   auto it = std::find(g.saveBackups.begin(), g.saveBackups.end(), tag);
                   if (it != g.saveBackups.end()) g.selectedBackupIdx = static_cast<int>(it - g.saveBackups.begin());
                   Toast(msg);
               }, nullptr, hasBackups, L"Restores the selected .sav backup now (game is closed)");
    } else {
        // Game is running: the game keeps the save in RAM and the menu dies with it, so a helper
        // process waits for the game to exit and restores the backup then.
        Button(D2D1::RectF(PANEL_W - 144, y + 3, PANEL_W - 82, y + 25), queued ? L"Cancel" : L"Queue",
               0x3D2E10, 0xB45309, 0xFDE68A,
               [queued]() {
                   if (queued) {
                       CancelRestoreHelper();
                       Toast(L"Queued restore cancelled");
                       return;
                   }
                   if (g.saveBackups.empty()) return;
                   std::wstring msg;
                   StartRestoreHelper(g.saveBackups[g.selectedBackupIdx], false, msg);
                   Toast(msg);
               }, nullptr, hasBackups || queued,
               queued ? L"Cancels the queued restore"
                      : L"Restores this backup automatically the next time the game closes");
        Button(D2D1::RectF(PANEL_W - 78, y + 3, PANEL_W - 16, y + 25), L"Restart", 0x701A3E, 0xBE185D, 0xFFFFFF,
               []() {
                   if (g.saveBackups.empty()) return;
                   std::wstring msg;
                   if (!StartRestoreHelper(g.saveBackups[g.selectedBackupIdx], true, msg)) {
                       Toast(msg);
                       return;
                   }
                   HWND gw = FindGameWindow();
                   if (gw) {
                       PostMessageW(gw, WM_CLOSE, 0, 0);
                       Toast(L"Closing game, restoring, then relaunching via Steam...");
                   } else {
                       Toast(L"Close the game to restore; it will relaunch automatically");
                   }
               }, nullptr, hasBackups,
               L"Closes the game, restores this backup, and starts the game again through Steam");
    }

    y += 32.0f;
    // Offset Source selector: Official (Repo) vs Auto-Discovered (UE5.5 Reflection)
    bool useDisc = g.cfg.UseDiscoveredOffsets();
    Button(D2D1::RectF(12, y, 12 + half + 18.0f, y + 28),
           useDisc ? L"Offsets: Auto-Discovered" : L"Offsets: Official (Repo)",
           useDisc ? 0x1E3A5F : 0x252938, useDisc ? 0x2563EB : 0x3A3F54, 0xE2E8F0,
           [useDisc]() {
               SwitchOffsetSource(useDisc ? "official" : "discovered");
           }, g.fSmall, true,
           L"Click to switch between Official (Repo) & Auto-Discovered UE5 offsets" +
               (g.offsetsUpdater.StatusText().empty() ? std::wstring()
                                                       : L"\n" + g.offsetsUpdater.StatusText()));

    Button(D2D1::RectF(34 + half, y, PANEL_W - 80, y + 28), L"Scan UE5",
           0x3B1D5E, 0x7C3AED, 0xEDE9FE,
           []() { RunUserAutoDiscover(); }, g.fSmall, g.mem.IsAttached(),
           L"Runs RVA scan + UE5.5 live UClass/FProperty reflection");

    Button(D2D1::RectF(PANEL_W - 74, y, PANEL_W - 12, y + 28), L"AppData", 0x252938, 0x3A3F54, 0xE2E8F0,
           []() {
               ShellExecuteW(nullptr, L"open", GetAppDataDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
           }, g.fSmall, true, L"Opens %APPDATA%\\RefluxMenu\\");

    y += 32.0f;
    if (g.mode == RunMode::LauncherExternal) {
        Button(D2D1::RectF(12, y, PANEL_W - 12, y + 28), L"Back to Launcher (Install / Rollback)",
               0x3B1D5E, 0x7C3AED, 0xFFFFFF,
               []() {
                   EndInlineEdit(false);
                   EndRebind();
                   g.view = ViewState::Launcher;
                   ApplyWindowGeometry(true);
               }, g.fBody, true, L"Returns to install / update / rollback manager");
        y += 32.0f;
    }

    FillRR(D2D1::RectF(12, y, PANEL_W - 12, y + 40), 8.0f, 0x181B25);
    Text(std::wstring(L"RefluxMenu v") + APP_VERSION + L"  |  " + std::wstring(g.mode == RunMode::InGameAutoStart ? L"Auto-Start DLL" : L"Attached External"),
         D2D1::RectF(20, y + 2, PANEL_W - 20, y + 20), g.fSmall, 0xF472B6);
    Text(L"Double-click any value or [key] badge to edit  |  Data: %APPDATA%\\RefluxMenu",
         D2D1::RectF(20, y + 20, PANEL_W - 20, y + 38), g.fSmall, 0x64748B);
}

void RenderPanel() {
    FillRR(D2D1::RectF(0, 0, PANEL_W, PANEL_H), 12.0f, 0x11131C);
    StrokeRR(D2D1::RectF(1, 1, PANEL_W - 1, PANEL_H - 1), 11.0f, 0x35394A, 1.2f);

    // Header
    FillRR(D2D1::RectF(1, 1, PANEL_W - 1, 34.0f), 11.0f, 0x181B28);
    Text(L"REFLUXMENU", D2D1::RectF(14, 2, 180, 32), g.fTitle, 0xF472B6);

    // Smooth slide-out Exit button ('X') to the left of '-' when hovering '-'
    float slidePx = g.exitSlide * 30.0f; // 26px button + 4px gap

    // Double-clickable Toggle Keybind Badge (shifts left smoothly as 'X' slides out)
    D2D1_RECT_F tkRect = D2D1::RectF(PANEL_W - 102.0f - slidePx, 6, PANEL_W - 42.0f - slidePx, 28);
    bool rebT = (g.rebind == RebindTarget::ToggleKey);
    bool tkHov = InRect(tkRect, g.mouseX, g.mouseY);
    FillRR(tkRect, 5.0f, rebT ? 0x3D2E10 : (tkHov ? 0x262A3B : 0x1E2130));
    StrokeRR(tkRect, 5.0f, rebT ? 0xFBBF24 : (tkHov ? 0x38BDF8 : 0x2F3346), 0.9f);
    std::wstring tkTxt = rebT ? L"[KEY?]" : (L"[" + VkToShortName(g.cfg.toggleKey) + L"]");
    Text(tkTxt, tkRect, g.fSmall, rebT ? 0xFBBF24 : 0x94A3B8, DWRITE_TEXT_ALIGNMENT_CENTER);
    AddTip(tkRect, L"Double-click to rebind show/hide hotkey");
    g.dblHits.push_back({ tkRect, []() { BeginRebind(RebindTarget::ToggleKey); } });

    // Slide-out Exit ('X') button clipped to the left of '-'
    if (g.exitSlide > 0.04f) {
        float exRight = (PANEL_W - 10.0f) - slidePx;
        float exLeft = exRight - 26.0f;
        D2D1_RECT_F exRect = D2D1::RectF(exLeft, 6.0f, exRight, 28.0f);
        g.rt->PushAxisAlignedClip(D2D1::RectF(PANEL_W - 72.0f, 4.0f, PANEL_W - 36.0f, 30.0f), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        bool exHov = (g.exitSlide > 0.5f) && InRect(exRect, g.mouseX, g.mouseY);
        FillRR(exRect, 6.0f, exHov ? 0xDC2626 : 0x7F1D1D, g.exitSlide);
        StrokeRR(exRect, 6.0f, exHov ? 0xFCA5A5 : 0xB91C1C, 1.0f);
        Text(L"X", exRect, g.fSmall, 0xFFFFFF, DWRITE_TEXT_ALIGNMENT_CENTER);
        g.rt->PopAxisAlignedClip();
        if (g.exitSlide > 0.5f) {
            AddTip(exRect, L"Exit RefluxMenu");
            g.buttons.push_back({ exRect, []() { PostMessageW(g.hwnd, WM_CLOSE, 0, 0); } });
        }
    }

    Button(D2D1::RectF(PANEL_W - 36, 6, PANEL_W - 10, 28), L"-", 0x262938, 0xBE185D, 0xFFFFFF,
           []() { ToggleOverlayView(); }, nullptr, true, L"Minimize to pill (slide left for Exit)");

    // Tabs
    const wchar_t* names[4] = { L"Match", L"Stats", L"Run", L"Config" };
    float tw = (PANEL_W - 30.0f) / 4.0f;
    for (int i = 0; i < 4; ++i) {
        Tab t = static_cast<Tab>(i);
        bool on = (g.tab == t);
        float tx = 12.0f + i * (tw + 2.0f);
        Button(D2D1::RectF(tx, 40, tx + tw, 66), names[i],
               on ? 0x9D174D : 0x1A1D2B, on ? 0xBE185D : 0x2A2E42,
               on ? 0xFFFFFF : 0x94A3B8, [t]() {
                   EndInlineEdit(false);
                   g.tab = t;
                   if (t == Tab::Config) RefreshBackupList();
               }, g.fBody);
    }

    float bodyY = 74.0f;

    // Optional Alert Banner: GitHub Update Available OR Official Offsets Mismatch (prompt before scanning)
    UpdateInfo ui = g.updater.GetSnapshot();
    bool launcherMode = (g.mode == RunMode::LauncherExternal);
    bool showUpdateBanner = !ui.dismissed &&
        ((ui.status == UpdateStatus::UpdateAvailable && !g.cfg.autoUpdate) ||
         ui.status == UpdateStatus::Downloading ||
         ui.status == UpdateStatus::StagedReady || ui.status == UpdateStatus::LauncherUpdating ||
         ui.status == UpdateStatus::LauncherReady);
    bool showDiscoverBanner = !showUpdateBanner && !g.discoverPromptDismissed &&
        g.mem.IsAttached() && g.mem.GetRunStatePtr() == 0;

    if (showUpdateBanner) {
        FillRR(D2D1::RectF(12, bodyY, PANEL_W - 12, bodyY + 26), 6.0f, 0x1E293B);
        StrokeRR(D2D1::RectF(12, bodyY, PANEL_W - 12, bodyY + 26), 6.0f, 0x38BDF8, 1.0f);
        const float R = PANEL_W - 16.0f;
        bool offer = (ui.status == UpdateStatus::UpdateAvailable);
        bool staged = (ui.status == UpdateStatus::StagedReady);
        // Offered: one [Download|Update] button. Other states: a short status + one action + Hide.
        std::wstring bannerText = offer  ? (L"Update v" + Utf8ToWide(ui.latestVersion) + L" available")
                                : staged ? (L"v" + Utf8ToWide(ui.latestVersion) + L" ready: restart to apply")
                                         : ui.statusText;
        Text(bannerText, D2D1::RectF(20, bodyY, offer ? R - 90.0f : PANEL_W - 134.0f, bodyY + 26), g.fSmall, 0xE0F2FE);
        float actR = offer ? R : R - 48.0f;
        D2D1_RECT_F actRect = D2D1::RectF(actR - (offer ? 80.0f : 62.0f), bodyY + 3, actR, bodyY + 23);
        if (offer && !launcherMode) {
            Button(actRect, L"Download", 0x0369A1, 0x0284C7, 0xFFFFFF, []() { g.updater.StartDownloadAsync(); }, g.fSmall);
        } else if (offer && GitHubUpdater::HasLauncherAssets(ui)) {
            // The launcher downloads the new exe and both DLLs; the game copy is then installed from those DLLs.
            Button(actRect, L"Update", 0x0369A1, 0x0284C7, 0xFFFFFF, []() { StartLauncherSelfUpdate(); }, g.fSmall);
        } else if (staged) {
            bool armed = GetTickCount64() < g.restartArmedUntil;
            Button(actRect, armed ? L"Sure?" : L"Restart", armed ? 0xB45309 : 0x0369A1, armed ? 0xD97706 : 0x0284C7,
                   0xFFFFFF, []() { RestartGameToApplyUpdate(); }, g.fSmall, true,
                   L"Closes the game and starts it again so the update is applied");
        } else if (ui.status == UpdateStatus::LauncherReady) {
            Button(actRect, L"Restart", 0x0369A1, 0x0284C7, 0xFFFFFF, []() { RestartLauncher(); }, g.fSmall);
        }
        if (!offer) {
            Button(D2D1::RectF(R - 44.0f, bodyY + 3, R, bodyY + 23), L"Hide",
                   0x252938, 0x475569, 0xCBD5E1, []() { g.updater.Dismiss(); }, g.fSmall);
        }
        bodyY += 30.0f;
    } else if (showDiscoverBanner) {
        FillRR(D2D1::RectF(12, bodyY, PANEL_W - 12, bodyY + 26), 6.0f, 0x3B1D2A);
        StrokeRR(D2D1::RectF(12, bodyY, PANEL_W - 12, bodyY + 26), 6.0f, 0xF59E0B, 1.0f);
        Text(L"Offsets mismatch — run Auto-Discover?", D2D1::RectF(20, bodyY, PANEL_W - 134, bodyY + 26), g.fSmall, 0xFDE68A);
        Button(D2D1::RectF(PANEL_W - 130, bodyY + 3, PANEL_W - 60, bodyY + 23), L"Discover",
               0xB45309, 0xD97706, 0xFFFFFF, []() { RunUserAutoDiscover(); }, g.fSmall);
        Button(D2D1::RectF(PANEL_W - 56, bodyY + 3, PANEL_W - 16, bodyY + 23), L"No",
               0x252938, 0x475569, 0xCBD5E1, []() { g.discoverPromptDismissed = true; }, g.fSmall);
        bodyY += 30.0f;
    }

    switch (g.tab) {
        case Tab::Battle: RenderBattle(bodyY); break;
        case Tab::Stats:  RenderStats(bodyY);  break;
        case Tab::Run:    RenderRun(bodyY);    break;
        case Tab::Config: RenderConfig(bodyY); break;
    }

    // Footer: Toast or steady Connection Status (no hover flicker)
    FillRR(D2D1::RectF(12, PANEL_H - 28, PANEL_W - 12, PANEL_H - 8), 6.0f, 0x171924);
    ULONGLONG now = GetTickCount64();
    if (!g.toast.empty() && now < g.toastUntil) {
        Text(g.toast, D2D1::RectF(20, PANEL_H - 28, PANEL_W - 116, PANEL_H - 8), g.fSmall, 0x34D399);
    } else {
        bool att = g.mem.IsAttached();
        bool hasRun = att && (g.mem.GetRunStatePtr() != 0);
        bool hasMatch = att && g.mem.IsInActiveMatch();
        std::wstring st = !att      ? L"Waiting for game..."
                        : hasMatch  ? L"Connected  |  In Match"
                        : hasRun    ? L"Connected  |  Run Active"
                                    : L"Connected  |  Main Menu";
        Text(st, D2D1::RectF(20, PANEL_H - 28, PANEL_W - 116, PANEL_H - 8), g.fSmall,
             hasRun ? 0x38BDF8 : (att ? 0xFBBF24 : 0x64748B));
    }
    UpdateModeToggle(PANEL_W - 12.0f, PANEL_H - 28.0f, PANEL_H - 8.0f);
    DrawDelayedTooltip(static_cast<float>(PANEL_W), static_cast<float>(PANEL_H));
}

void Render() {
    if (!EnsureRT()) return;
    g.buttons.clear();
    g.dblHits.clear();
    g.tips.clear();

    g.rt->BeginDraw();
    g.rt->Clear(Hex(0x11131C));

    g.mem.BeginFrameCache();
    if (g.view == ViewState::Launcher) RenderLauncher();
    else if (g.view == ViewState::Pill) RenderPill();
    else RenderPanel();
    g.mem.EndFrameCache();

    if (g.rt->EndDraw() == D2DERR_RECREATE_TARGET) ReleaseRT();
}

bool HotkeysHaveFocus() {
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    if (fg == g.hwnd) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return g.mem.targetPid != 0 && pid == g.mem.targetPid;
}

// Health record written by the in-game core. pendingTag records which pending version was
// being tested, so promotion no longer depends on APP_VERSION matching the release tag.
void WriteCoreHealth(bool pointersOk) {
    AppConfig disk = LoadAppConfig();
    HealthRecord hr;
    hr.version = WideToUtf8(APP_VERSION);
    hr.pendingTag = disk.pendingVersion;
    hr.loaded = true;
    hr.pointersOk = pointersOk;
    hr.timestamp = WallClockNow();
    WriteHealthRecord(hr);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_KILLFOCUS:
            // Losing focus (alt-tab, clicking the game) cancels: a half-typed value is never written.
            if (g.edit.active) EndInlineEdit(false);
            if (g.rebind != RebindTarget::None) EndRebind();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_MOUSEACTIVATE:
            if (g.view == ViewState::Launcher || g.edit.active || g.rebind != RebindTarget::None) {
                return MA_ACTIVATE;
            }
            return MA_NOACTIVATE;

        case WM_SYSKEYDOWN:
            // F10 and Alt+key arrive as WM_SYSKEYDOWN; accept them while rebinding.
            if (g.rebind == RebindTarget::None) break;
            [[fallthrough]];
        case WM_KEYDOWN: {
            int vk = static_cast<int>(wParam);
            if (g.rebind != RebindTarget::None) {
                if (vk == VK_ESCAPE) {
                    EndRebind();
                    Toast(L"Rebind cancelled");
                } else if (vk != VK_LBUTTON && vk != VK_RBUTTON && vk != VK_SHIFT &&
                           vk != VK_CONTROL && vk != VK_MENU && vk != VK_LWIN && vk != VK_RWIN) {
                    int other = (g.rebind == RebindTarget::ToggleKey) ? g.cfg.godModeKey : g.cfg.toggleKey;
                    if (vk == other) {
                        Toast(L"[" + VkToShortName(vk) + L"] is already used by the other hotkey");
                    } else {
                        if (g.rebind == RebindTarget::ToggleKey) g.cfg.toggleKey = vk;
                        else if (g.rebind == RebindTarget::GodModeKey) g.cfg.godModeKey = vk;
                        SaveUiPrefs(g.cfg);
                        EndRebind();
                        Toast(L"Bound to [" + VkToShortName(vk) + L"]");
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (g.edit.active) {
                if (vk == VK_RETURN) {
                    EndInlineEdit(true);
                } else if (vk == VK_ESCAPE) {
                    EndInlineEdit(false);
                    Toast(L"Edit cancelled");
                } else if (vk == VK_BACK) {
                    if (g.edit.replaceOnType) {
                        g.edit.buf.clear();
                        g.edit.replaceOnType = false;
                    } else if (!g.edit.buf.empty()) {
                        g.edit.buf.pop_back();
                    }
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            return 0;
        }

        case WM_CHAR: {
            if (g.edit.active) {
                wchar_t ch = static_cast<wchar_t>(wParam);
                bool isDigit = (ch >= L'0' && ch <= L'9');
                bool isMinus = (ch == L'-' && g.edit.minV < 0);
                if ((isDigit || isMinus) && g.edit.replaceOnType) {
                    g.edit.buf.clear(); // first keystroke replaces the shown value
                    g.edit.replaceOnType = false;
                }
                if (isDigit) {
                    size_t digits = g.edit.buf.size() - ((!g.edit.buf.empty() && g.edit.buf[0] == L'-') ? 1 : 0);
                    if (digits < 9) g.edit.buf.push_back(ch);
                } else if (isMinus && g.edit.buf.empty()) {
                    g.edit.buf.push_back(ch);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            g.mouseX = -1.0f;
            g.mouseY = -1.0f;
            g.hoverKey.clear();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);

            float nxMouse = static_cast<float>(GET_X_LPARAM(lParam));
            float nyMouse = static_cast<float>(GET_Y_LPARAM(lParam));
            if (std::abs(nxMouse - g.hoverAnchorX) > 4.0f || std::abs(nyMouse - g.hoverAnchorY) > 4.0f) {
                g.hoverSinceMs = GetTickCount64();
                g.hoverAnchorX = nxMouse;
                g.hoverAnchorY = nyMouse;
            }
            g.mouseX = nxMouse;
            g.mouseY = nyMouse;
            if (g.dragging) {
                POINT cur{};
                GetCursorPos(&cur);
                int dx = cur.x - g.dragStartScreen.x;
                int dy = cur.y - g.dragStartScreen.y;
                if (std::abs(dx) > 4 || std::abs(dy) > 4) g.movedDuringDrag = true;
                int nx = g.dragStartWin.x + dx;
                int ny = g.dragStartWin.y + dy;
                if (g.view != ViewState::Launcher) {
                    g.cfg.panelX = nx;
                    g.cfg.panelY = ny;
                }
                SetWindowPos(hwnd, HWND_TOPMOST, nx, ny, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            float x = static_cast<float>(GET_X_LPARAM(lParam));
            float y = static_cast<float>(GET_Y_LPARAM(lParam));
            g.mouseX = x; g.mouseY = y;
            for (const auto& d : g.dblHits) {
                if (InRect(d.rect, x, y)) {
                    if (d.onDblClick) d.onDblClick();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            float x = static_cast<float>(GET_X_LPARAM(lParam));
            float y = static_cast<float>(GET_Y_LPARAM(lParam));
            g.mouseX = x; g.mouseY = y;

            // Clicking anywhere cancels an unconfirmed edit; only Enter commits.
            if (g.edit.active) {
                EndInlineEdit(false);
                Toast(L"Edit cancelled");
            }
            if (g.rebind != RebindTarget::None) EndRebind();

            if (g.view == ViewState::Pill) {
                g.dragging = true;
                g.movedDuringDrag = false;
                GetCursorPos(&g.dragStartScreen);
                RECT wr{}; GetWindowRect(hwnd, &wr);
                g.dragStartWin = { wr.left, wr.top };
                SetCapture(hwnd);
                return 0;
            }

            for (const auto& b : g.buttons) {
                if (InRect(b.rect, x, y)) {
                    if (b.onClick) b.onClick();
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }

            if (y <= 38.0f) {
                g.dragging = true;
                g.movedDuringDrag = false;
                GetCursorPos(&g.dragStartScreen);
                RECT wr{}; GetWindowRect(hwnd, &wr);
                g.dragStartWin = { wr.left, wr.top };
                SetCapture(hwnd);
            }
            return 0;
        }

        case WM_BROWSE_GAME:
            BrowseForGame();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_LBUTTONUP: {
            if (g.dragging) {
                ReleaseCapture();
                g.dragging = false;
                if (g.view == ViewState::Pill && !g.movedDuringDrag) {
                    ToggleOverlayView();
                } else if (g.view != ViewState::Launcher && g.movedDuringDrag) {
                    SaveUiPrefs(g.cfg);
                }
            }
            return 0;
        }

        case WM_TIMER: {
            if (wParam == TIMER_ID) {
                if (g.offsetsUpdater.TakeFreshUpdate()) {
                    // New official offsets were downloaded for this game build: use them now.
                    if (!g.cfg.UseDiscoveredOffsets()) SwitchOffsetSource("official");
                    Toast(g.offsetsUpdater.StatusText());
                }
                // Auto mode: the first time a newer release shows up, install it without asking.
                if (g.cfg.autoUpdate && !IS_DEV_BUILD && !g.autoUpdateStarted) {
                    UpdateInfo au = g.updater.GetSnapshot();
                    if (au.status == UpdateStatus::UpdateAvailable) {
                        if (g.mode == RunMode::LauncherExternal) {
                            if (GitHubUpdater::HasLauncherAssets(au)) {
                                g.autoUpdateStarted = true;
                                StartLauncherSelfUpdate();
                                Toast(L"Auto update: installing v" + Utf8ToWide(au.latestVersion));
                            }
                        } else {
                            g.autoUpdateStarted = true;
                            g.updater.StartDownloadAsync();
                        }
                    }
                }
                if (g.mode == RunMode::LauncherExternal) {
                    ULONGLONG nowTick = GetTickCount64();
                    if (nowTick - g.lastPendingCheckMs >= 1000) {
                        g.lastPendingCheckMs = nowTick;
                        // Pick up version changes made by the game / stub / updater.
                        RefreshVersionState(g.cfg);
                        if (!g.cfg.pendingVersion.empty() && CheckAndPromotePendingUpdate(g.cfg)) {
                            g.cachedInstalled = IsInstalledInGame(g.cfg);
                            Toast(L"Update verified & set as default!");
                        }
                    }
                    if (g.view == ViewState::Launcher && (nowTick - g.lastInstallCheckMs >= 1000)) {
                        g.lastInstallCheckMs = nowTick;
                        bool now = IsInstalledInGame(g.cfg);
                        if (now != g.cachedInstalled) UpdateInstalledState();
                    }
                    if (g.view == ViewState::Launcher && nowTick - g.lastDetectMs >= 5000) {
                        std::string oldBuild = g.game.build;
                        FollowRunningGame();
                        RefreshGameDetection();
                        // The game was patched (or found for the first time): follow it in Auto mode.
                        if (g.cfg.gameBuildOverride.empty() && g.game.build != oldBuild && !g.game.build.empty()) {
                            SelectGameBuild("");
                        }
                    }

                    // The launcher updates itself when the user clicks Update (or in Auto mode),
                    // installs the DLLs it downloaded into the game, then restarts into the new
                    // launcher. If that install failed, it stays here so the message is seen.
                    UpdateInfo up = g.updater.GetSnapshot();
                    if (up.status == UpdateStatus::LauncherReady && !g.launcherRestartPending) {
                        g.launcherRestartPending = true;
                        bool installed = InstallDownloadedDlls(up);
                        if (installed && g.view == ViewState::Launcher) {
                            RestartLauncher();
                            return 0;
                        }
                        Toast(L"Launcher updated to v" + Utf8ToWide(up.latestVersion) + L": restart it to use the new version");
                    }
                    if (g.view != ViewState::Launcher) {
                        if (g.mem.IsAttached()) {
                            g.wasAttachedToGame = true;
                        } else if (g.cfg.autoCloseWithGame && g.wasAttachedToGame) {
                            PostMessageW(hwnd, WM_CLOSE, 0, 0);
                            return 0;
                        } else {
                            g.mem.TryAttachExternal(g.offsets);
                            if (g.mem.IsAttached()) g.wasAttachedToGame = true;
                        }
                    }
                }

                // New game process: drop everything tied to the old one. Reflection must run again
                // (attach reset the fields to defaults), and an undo snapshot from another process
                // must never be written into this one.
                if (g.mem.attachGeneration != g.seenAttachGeneration) {
                    g.seenAttachGeneration = g.mem.attachGeneration;
                    g.reflectedRun = false;
                    g.reflectedMatch = false;
                    g.runSnapshot = RunSnapshot{};
                    g.gameHwnd = nullptr;
                    g.discoverPromptDismissed = false;
                    if (g.edit.active) EndInlineEdit(false);
                    // Attached to another copy than the selected one: use that copy's offsets.
                    if (g.mode == RunMode::LauncherExternal) FollowRunningGame();
                }
                // A run ended or another save was loaded: the undo point no longer fits it.
                if (g.runSnapshot.valid && !g.mem.SnapshotMatchesLive(g.runSnapshot)) {
                    g.runSnapshot = RunSnapshot{};
                }

                // Animate slide-out Exit button ('X') after TOOLTIP_DELAY_MS hover on '-'
                if (g.view == ViewState::Panel && !g.dragging) {
                    ULONGLONG now = GetTickCount64();
                    D2D1_RECT_F minZone = D2D1::RectF(PANEL_W - 36.0f, 4.0f, PANEL_W - 8.0f, 30.0f);
                    D2D1_RECT_F openZone = D2D1::RectF(PANEL_W - 70.0f, 2.0f, PANEL_W - 8.0f, 32.0f);
                    bool wantOpen = false;
                    if (g.exitSlide < 0.05f) {
                        if (InRect(minZone, g.mouseX, g.mouseY)) {
                            if (g.exitHoverSinceMs == 0) g.exitHoverSinceMs = now;
                            wantOpen = (now - g.exitHoverSinceMs >= TOOLTIP_DELAY_MS);
                        } else {
                            g.exitHoverSinceMs = 0;
                        }
                    } else {
                        wantOpen = InRect(openZone, g.mouseX, g.mouseY);
                        if (!wantOpen) g.exitHoverSinceMs = 0;
                    }
                    float target = wantOpen ? 1.0f : 0.0f;
                    g.exitSlide += (target - g.exitSlide) * 0.35f;
                    if (std::abs(target - g.exitSlide) < 0.01f) g.exitSlide = target;
                } else {
                    g.exitSlide = 0.0f;
                    g.exitHoverSinceMs = 0;
                }

                // Lazy UE5.5 Live Reflection when using Auto-Discovered offsets (runs once per subsystem appearance; never silently scans RVAs)
                if (g.view != ViewState::Launcher && g.mem.IsAttached() && g.cfg.UseDiscoveredOffsets()) {
                    bool needRunRef = !g.reflectedRun && (g.mem.GetRunStatePtr() != 0);
                    bool needMatchRef = !g.reflectedMatch && (g.mem.GetMatchCtrlPtr() != 0) &&
                                        (g.mem.GetCombatantIntoxPtr(false) != 0);
                    if (needRunRef || needMatchRef) {
                        ReflectionSummary sum = g.mem.RunUE5Reflection();
                        if (sum.hasRun) g.reflectedRun = true;
                        if (sum.hasMatch && sum.hasIntox) g.reflectedMatch = true;
                    }
                }

                if (g.mode == RunMode::InGameAutoStart && !g.healthPointerWritten && g.mem.GetRunStatePtr() != 0) {
                    WriteCoreHealth(true);
                    CheckAndPromotePendingUpdate(g.cfg);
                    g.healthPointerWritten = true;
                }

                // Hotkeys (paused while typing or rebinding). Only while the game or this overlay
                // is the foreground window, so keys typed into other apps don't toggle anything.
                if (g.view != ViewState::Launcher && !g.edit.active && g.rebind == RebindTarget::None) {
                    bool focusOk = HotkeysHaveFocus();
                    bool tog = focusOk && (GetAsyncKeyState(g.cfg.toggleKey) & 0x8000) != 0;
                    bool god = focusOk && (GetAsyncKeyState(g.cfg.godModeKey) & 0x8000) != 0;
                    if (tog && !g.prevToggle) ToggleOverlayView();
                    if (god && !g.prevGod) {
                        g.freezeGodMode = !g.freezeGodMode;
                        Toast(g.freezeGodMode ? L"God Mode ON" : L"God Mode OFF");
                    }
                    g.prevToggle = tog; g.prevGod = god;

                    HWND gw = FindGameWindow();
                    if (gw) {
                        // Owned by the game window, so Windows (and tools using a process's
                        // "main window") treat the game, not this overlay, as the main window.
                        if (GetWindow(hwnd, GW_OWNER) != gw) {
                            SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(gw));
                        }
                        bool min = IsIconic(gw) != 0;
                        bool vis = IsWindowVisible(hwnd) != 0;
                        if (min && vis) ShowWindow(hwnd, SW_HIDE);
                        else if (!min && !vis) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
                    }
                    ApplyFreezes();
                }

                // The collapsed pill shows no live values: repaint it only when its state dot
                // changes (or a few times a second), instead of 25 full redraws per second.
                // Mouse and keyboard input still repaint immediately.
                bool pillState = g.freezeGodMode || g.freezeLives;
                ULONGLONG paintTick = GetTickCount64();
                if (g.view != ViewState::Pill || pillState != g.lastPillState ||
                    paintTick - g.lastTimerPaintMs >= 250) {
                    g.lastPillState = pillState;
                    g.lastTimerPaintMs = paintTick;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            Render();
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_DESTROY:
            KillTimer(hwnd, TIMER_ID);
            SaveUiPrefs(g.cfg);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int RunOverlayApp(HINSTANCE hInst, RunMode mode) {
    g.hInst = hInst;
    g.mode = mode;
    g.running.store(true);
    g.cfg = LoadAppConfig();

    // Where the game is and which Steam build it is.
    if (mode == RunMode::LauncherExternal) {
        GitHubUpdater::CleanupLauncherUpdateLeftovers(LauncherExePath());
        MigrateInstallMarker(g.cfg.gameBinDir);
        RefreshGameDetection();
        RefreshInstallList();
        if (!g.game.binDir.empty() && !g.game.steam) {
            // Another copy is selected: keep Steam's in the list, so < > can always go back to it.
            RememberInstall(FindGameInSteamLibraries());
            RefreshInstallList();
        }
    } else {
        // Inside the game the folder is simply our own process's folder.
        std::wstring exe = LauncherExePath();
        g.game.binDir = WideToUtf8(exe.substr(0, exe.find_last_of(L'\\')));
        g.game.build = DetectInstallBuild(g.game.binDir);
        // The launcher owns the selected folder: starting another copy doesn't change it.
        g.overrideApplies = SameDir(g.game.binDir, g.cfg.gameBinDir);
    }
    // Keep a per-build copy of the current offsets, and switch to the saved offsets of the
    // selected/detected build when the active file is for another build (game patched while offline).
    {
        OffsetsConfig cur;
        cur.gameBuild.clear();
        if (ParseOffsetsJson(ReadTextFile(GetOfficialOffsetsPath()), cur)) {
            OffsetsConfig cached;
            if (!LoadOffsetsForBuild(cur.gameBuild, cached) || cached.offsetsVersion < cur.offsetsVersion) {
                CacheOffsetsForBuild(cur);
            }
        }
        std::string eff = CurrentGameBuild();
        if (!eff.empty() && cur.gameBuild != eff) ApplyOffsetsForBuild(eff);
    }
    g.offsets = LoadOffsetsConfig(g.cfg.offsetSource);

    if (mode == RunMode::InGameAutoStart) {
        RefreshBackupList();
    } else {
        if (IsInstalledInGame(g.cfg)) RememberInstall(g.cfg.gameBinDir, 1); // installs made before this was tracked
        UpdateInstalledState();
        if (g.cachedRemoved) Toast(L"Auto-Start files were removed (antivirus?): click Repair");
        g.lastInstallCheckMs = GetTickCount64();
    }
    CheckAndPromotePendingUpdate(g.cfg);
    if (!g.cfg.githubRepo.empty()) {
        // The launcher compares GitHub with its own version (it updates itself). The in-game core
        // also counts a core already staged for the next launch, so it is not downloaded twice.
        std::string cur = (mode == RunMode::LauncherExternal)
                        ? std::string(APP_VERSION_A)
                        : NewerVersion(APP_VERSION_A, g.cfg.pendingVersion);
        if (!IS_DEV_BUILD) g.updater.StartCheckAsync(g.cfg.githubRepo, cur);
        g.offsetsUpdater.StartCheckAsync(g.cfg.githubRepo, CurrentGameBuild());
    }

    if (mode == RunMode::InGameAutoStart) {
        g.view = ViewState::Pill;
        g.mem.InitInProcess(g.offsets);

        for (int i = 0; i < 60 && g.running.load(); ++i) {
            if (FindGameWindow()) break;
            Sleep(250);
        }
        if (!g.running.load()) return 0;

        bool ptrOk = (g.mem.GetRunStatePtr() != 0);
        WriteCoreHealth(ptrOk);
        if (ptrOk) {
            CheckAndPromotePendingUpdate(g.cfg);
            g.healthPointerWritten = true;
        }
    } else {
        g.view = ViewState::Launcher;
    }

    if (!InitD2D()) return 1;

    const wchar_t* cls = (mode == RunMode::InGameAutoStart)
        ? L"RefluxMenu_InGame_Wnd"
        : L"RefluxMenu_Launcher_Wnd";

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (mode == RunMode::LauncherExternal) {  // icon 1 is embedded in RefluxMenu.exe only
        wc.hIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
        wc.hIconSm = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, 0);
    }
    wc.lpszClassName = cls;
    RegisterClassExW(&wc);

    DWORD ex = WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW;
    if (mode == RunMode::InGameAutoStart) ex |= WS_EX_NOACTIVATE;

    g.hwnd = CreateWindowExW(ex, cls, APP_NAME, WS_POPUP, 40, 40, LAUNCHER_W, LAUNCHER_H,
                             nullptr, nullptr, hInst, nullptr);
    if (!g.hwnd) {
        CleanupD2D();
        return 1;
    }

    ApplyWindowGeometry(mode == RunMode::LauncherExternal);
    UpdateWindow(g.hwnd);
    SetTimer(g.hwnd, TIMER_ID, 40, nullptr);

    MSG msg{};
    while (g.running.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g.mem.Detach();
    CleanupD2D();
    UnregisterClassW(cls, hInst);
    g.hwnd = nullptr;
    return 0;
}

void RequestOverlayShutdown() {
    g.running.store(false);
    if (g.hwnd) {
        PostMessageW(g.hwnd, WM_CLOSE, 0, 0);
    }
}

} // namespace bb
