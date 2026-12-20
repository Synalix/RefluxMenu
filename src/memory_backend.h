#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <vector>
#include "app_config.h"

namespace bb {

// Verified Official defaults (UE5.5 /Script/Bacchus)
namespace run_off {
    constexpr uintptr_t StoryLevel          = 0x19C; // int32 (1..5, 5 = final level) CurrentGameLevel
    constexpr uintptr_t MilestoneFlag       = 0x1A0; // uint8 bIsMultipleOfTenRound
    constexpr uintptr_t BaseMaxHandSize     = 0x234; // int32 BaseHandLimit
    constexpr uintptr_t Coins               = 0x238; // int32 CurrentCoins
    constexpr uintptr_t BaseMaxIntox        = 0x23C; // int32 CurrentAlcoholMax
    constexpr uintptr_t PermIntoxBonus      = 0x240; // int32 (signed) PersistentAlcoholMaxBonus
    constexpr uintptr_t Lives               = 0x244; // int32 CurrentLP
    constexpr uintptr_t MaxLives            = 0x248; // int32 CurrentMaxLP (session-only, not in .sav)
    constexpr uintptr_t PlayerLevel         = 0x24C; // int32 (1..20) CurrentPlayerLevel
    constexpr uintptr_t TotalXP             = 0x250; // int32 CurrentTotalXP
    constexpr uintptr_t Difficulty          = 0x254; // uint8 Difficulty
    constexpr uintptr_t TotalAlcoholDrunk   = 0x258; // int32 CurrentRunAlcoholConsumed
    constexpr uintptr_t MaxSoulSlots        = 0x264; // int32 CurrentSoulCapacity
    constexpr uintptr_t TotalRoundsPlayed   = 0x26C; // int32 CurrentRound
    constexpr uintptr_t HighestRoundCleared = 0x270; // int32 ClearedRound
    constexpr uintptr_t RoundInLevel        = 0x274; // int32 (0..2) CurrentLevelWinCount
    constexpr uintptr_t StartingHandSize    = 0x278; // int32 InitialActiveTrickCount
    constexpr uintptr_t BonusStartingHand   = 0x27C; // int32 InitialActiveTrickCountBonus
    constexpr uintptr_t MainGameRule        = 0x2D0; // rule object read by SetCoin (holds MaxCoins)
    constexpr uintptr_t SaveData            = 0x3D8; // BCS_SaveGame* SaveData
    // Native (non-UPROPERTY) bools, confirmed from the game's execIsSaving/IsLoading/IsDirty thunks.
    // Reflection can't see these, so they always use these fixed offsets.
    constexpr uintptr_t IsSaving            = 0x418; // uint8 bIsSaving
    constexpr uintptr_t IsLoading           = 0x419; // uint8 bIsLoading
    constexpr uintptr_t IsDirty             = 0x41A; // uint8 bIsDirty
}

namespace save_off {
    constexpr uintptr_t TotalRoundsCleared  = 0x2C;  // int32 ClearRoundIndex
    constexpr uintptr_t StoryLevel          = 0x30;  // int32 GameLevel
    constexpr uintptr_t RoundInLevel        = 0x34;  // int32 LevelWinCount
    constexpr uintptr_t BaseMaxIntox        = 0x1BC; // int32 AlcoholMax (= CurrentAlcoholMax + PermIntoxBonus)
    constexpr uintptr_t PermIntoxBonus      = 0x1C0; // int32 PersistentAlcoholMaxBonus
    constexpr uintptr_t Coins               = 0x1C4; // int32 Coins
    constexpr uintptr_t Lives               = 0x1C8; // int32 LP
    constexpr uintptr_t StartingHandSize    = 0x1CC; // int32 InitialActiveTrickCount (clamped 0..5)
    constexpr uintptr_t PlayerLevel         = 0x1D0; // int32 PlayerLevel
    constexpr uintptr_t TotalXP             = 0x1D4; // int32 TotalXP
    constexpr uintptr_t Difficulty          = 0x1D8; // uint8 Difficulty
    constexpr uintptr_t RunAlcoholConsumed  = 0x1DC; // int32 RunAlcoholConsumed
    // BCS_SearchSaveState SearchState (+0x280)
    constexpr uintptr_t SearchInProgress    = 0x280; // uint8 bInProgress
    constexpr uintptr_t SearchWin           = 0x281; // uint8 bWin (1=Bar, 0=Restroom/Loss)
    constexpr uintptr_t SearchPlayerAlcohol = 0x284; // int32 PlayerAlcohol
    constexpr uintptr_t SearchFamAlcohol    = 0x288; // int32 FamAlcohol
    constexpr uintptr_t SearchRemaining     = 0x28C; // int32 RemainingSearchCount
    constexpr uintptr_t SearchMax           = 0x290; // int32 MaxSearchCount
}

// World subsystems are looked up by class name in UWorld's subsystem map
// (TMap<UClass*, USubsystem*>, element stride 0x18 {UClass*, USubsystem*, hash ints}).
constexpr const char* kMainGameSubsystem  = "BCS_MainGameSubsystem";
constexpr const char* kGamePhaseSubsystem = "BCS_GamePhaseSubsystem";
constexpr const char* kDrinkerStatusComp  = "BCS_DrinkerStatusComponent";
constexpr const char* kRunStateClass      = "BCS_PlayerProgressSubsystem";
constexpr const char* kSaveGameClass      = "BCS_SaveGame";
constexpr uintptr_t kSubsystemMapStride   = 0x18;

// Coin limit. The game's SetCoin (0x4E12810 in build 27430232) clamps every change to
// [0, MainGameRule->MaxCoins], and that rule value is 999 (read live). Writing memory directly
// skips SetCoin, so the menu clamps itself: GetMaxCoins() reads the live rule value and falls
// back to this when it can't.
constexpr int32_t kMaxCoins = 999;

// Max intoxication limit, MainGameRule->MaxAlcoholMax = 99 (read live). The game clamps with it in
// build 27430232: the AlcoholMax setter (0x4E05E50) keeps RunState AlcoholMax in [0, 99], the
// total-max setter (0x4E12650) keeps AlcoholMax + PersistentAlcoholMaxBonus in [0, 99], and the
// effective-max getter (0x4E07E..) clamps the sum to [0, 99]. GetMaxAlcoholMax() reads it live.
constexpr int32_t kMaxAlcoholMax = 99;

// AlcoholMax as the save stores it (CurrentAlcoholMax + PersistentAlcoholMaxBonus), within the
// game's limit. Never below 1: a zero or negative max would make the game divide by zero / bust
// instantly on load.
inline int32_t EffectiveMaxIntox(int32_t baseAlc, int32_t permBonus, int32_t maxAlcoholMax = kMaxAlcoholMax) {
    int64_t sum = static_cast<int64_t>(baseAlc) + static_cast<int64_t>(permBonus);
    return static_cast<int32_t>(std::clamp<int64_t>(sum, 1, std::max<int32_t>(1, maxAlcoholMax)));
}

namespace match_off {
    constexpr uintptr_t IsGamePhase         = 0x58;  // uint8 bIsGamePhase (on BCS_GamePhaseSubsystem)
    constexpr uintptr_t CurrentPhase        = 0xC0;  // int32 CurrentPhase
    constexpr uintptr_t CurrentTurn         = 0x37C; // int32 CurrentTurn
}

namespace intox_off {
    constexpr uintptr_t LostFlag            = 0x120; // uint8 bBusted
    constexpr uintptr_t CurrentIntox        = 0x124; // int32 AlcoholCurrent
    constexpr uintptr_t MaxIntox            = 0x12C; // int32 AlcoholMax
    constexpr uintptr_t BarPercent          = 0x130; // float AlcoholCurrentPercent
}

// Per-field dynamic offset with individual validity flag (for graceful partial disabling)
struct FieldOff {
    uintptr_t off = 0;
    bool valid = true;
};

struct ResolvedFields {
    // RunState (BCS_PlayerProgressSubsystem)
    FieldOff runStoryLevel          { run_off::StoryLevel, true };
    FieldOff runMilestoneFlag       { run_off::MilestoneFlag, true };
    FieldOff runBaseMaxHandSize     { run_off::BaseMaxHandSize, true };
    FieldOff runCoins               { run_off::Coins, true };
    FieldOff runBaseMaxIntox        { run_off::BaseMaxIntox, true };
    FieldOff runPermIntoxBonus      { run_off::PermIntoxBonus, true };
    FieldOff runLives               { run_off::Lives, true };
    FieldOff runMaxLives            { run_off::MaxLives, true };
    FieldOff runPlayerLevel         { run_off::PlayerLevel, true };
    FieldOff runTotalXP             { run_off::TotalXP, true };
    FieldOff runDifficulty          { run_off::Difficulty, true };
    FieldOff runTotalAlcoholDrunk   { run_off::TotalAlcoholDrunk, true };
    FieldOff runMaxSoulSlots        { run_off::MaxSoulSlots, true };
    FieldOff runTotalRoundsPlayed   { run_off::TotalRoundsPlayed, true };
    FieldOff runHighestRoundCleared { run_off::HighestRoundCleared, true };
    FieldOff runRoundInLevel        { run_off::RoundInLevel, true };
    FieldOff runStartingHandSize    { run_off::StartingHandSize, true };
    FieldOff runBonusStartingHand   { run_off::BonusStartingHand, true };
    // Invalid until reflection confirms it, so the configured OffsetsConfig::saveMirrorOff is used by default.
    FieldOff runSaveDataPtr         { run_off::SaveData, false };
    FieldOff runIsSaving            { run_off::IsSaving, true };
    FieldOff runIsLoading           { run_off::IsLoading, true };
    FieldOff runIsDirty             { run_off::IsDirty, true };

    // SaveData (BCS_SaveGame)
    FieldOff saveTotalRoundsCleared { save_off::TotalRoundsCleared, true };
    FieldOff saveStoryLevel         { save_off::StoryLevel, true };
    FieldOff saveRoundInLevel       { save_off::RoundInLevel, true };
    FieldOff saveBaseMaxIntox       { save_off::BaseMaxIntox, true };
    FieldOff savePermIntoxBonus     { save_off::PermIntoxBonus, true };
    FieldOff saveCoins              { save_off::Coins, true };
    FieldOff saveLives              { save_off::Lives, true };
    FieldOff saveStartingHandSize   { save_off::StartingHandSize, true };
    FieldOff savePlayerLevel        { save_off::PlayerLevel, true };
    FieldOff saveTotalXP            { save_off::TotalXP, true };
    FieldOff saveDifficulty         { save_off::Difficulty, true };
    FieldOff saveRunAlcoholConsumed { save_off::RunAlcoholConsumed, true };
    FieldOff saveSearchInProgress   { save_off::SearchInProgress, true };
    FieldOff saveSearchWin          { save_off::SearchWin, true };
    FieldOff saveSearchPlayerAlc    { save_off::SearchPlayerAlcohol, true };
    FieldOff saveSearchFamAlc       { save_off::SearchFamAlcohol, true };
    FieldOff saveSearchRemaining    { save_off::SearchRemaining, true };
    FieldOff saveSearchMax          { save_off::SearchMax, true };

    // MatchCtrl (BCS_MainGameSubsystem); matchIsGamePhase lives on BCS_GamePhaseSubsystem
    FieldOff matchIsGamePhase       { match_off::IsGamePhase, true };
    FieldOff matchCurrentPhase      { match_off::CurrentPhase, true };
    FieldOff matchCurrentTurn       { match_off::CurrentTurn, true };

    // IntoxComp (BCS_DrinkerStatusComponent)
    FieldOff intoxLostFlag          { intox_off::LostFlag, true };
    FieldOff intoxCurrentIntox      { intox_off::CurrentIntox, true };
    FieldOff intoxMaxIntox          { intox_off::MaxIntox, true };
    FieldOff intoxBarPercent        { intox_off::BarPercent, true };

    void ResetToOfficial() { *this = ResolvedFields{}; }
};

struct ReflectionSummary {
    bool ran = false;
    bool hasFNamePool = false;
    bool hasRun = false;
    bool hasSave = false;
    bool hasMatch = false;
    bool hasIntox = false;
    int found = 0;
    int total = 0;
};

struct RunHealthReport {
    bool valid = false;
    bool livesMismatch = false;
    bool restroomLoopRisk = false;
    bool alcoholMaxDesync = false;
    bool handSizeOutOfRange = false;
    bool levelRoundInvalid = false;

    int IssueCount() const {
        return (livesMismatch ? 1 : 0) + (restroomLoopRisk ? 1 : 0) +
               (alcoholMaxDesync ? 1 : 0) + (handSizeOutOfRange ? 1 : 0) +
               (levelRoundInvalid ? 1 : 0);
    }
};

struct RunSnapshot {
    bool valid = false;
    int32_t storyLevel = 1;
    int32_t roundInLevel = 0;
    int32_t totalRoundsPlayed = 0;
    int32_t highestRoundCleared = 0;
    int32_t coins = 0;
    int32_t lives = 3;
    int32_t maxLives = 3;
    int32_t playerLevel = 1;
    int32_t totalXP = 0;
    int32_t baseMaxIntox = 15;
    int32_t permIntoxBonus = 0;
    int32_t startingHandSize = 1;
    int32_t bonusStartingHand = 0;
    int32_t baseMaxHandSize = 5;
    int32_t maxSoulSlots = 5;
    uint8_t searchInProgress = 0;
    uint8_t searchWin = 0;
    // Which objects the values belong to. Undo refuses to write them into anything else
    // (another run, a save that was loaded since).
    uintptr_t runPtr = 0;
    uintptr_t savePtr = 0;
    // Only the values the user actually changed are put back (bit i = kSnapFields[i],
    // kSnapSearchBit = the save's search state). Everything else the game advanced since
    // (rounds, XP, level) is left alone, so Undo never rolls the run back to a mixed state.
    uint32_t touched = 0;
};

constexpr uint32_t kSnapSearchBit = 1u << 31;

struct SnapField {
    FieldOff ResolvedFields::* field;
    int32_t RunSnapshot::* value;
};

inline const SnapField kSnapFields[] = {
    { &ResolvedFields::runStoryLevel,          &RunSnapshot::storyLevel },
    { &ResolvedFields::runRoundInLevel,        &RunSnapshot::roundInLevel },
    { &ResolvedFields::runTotalRoundsPlayed,   &RunSnapshot::totalRoundsPlayed },
    { &ResolvedFields::runHighestRoundCleared, &RunSnapshot::highestRoundCleared },
    { &ResolvedFields::runCoins,               &RunSnapshot::coins },
    { &ResolvedFields::runLives,               &RunSnapshot::lives },
    { &ResolvedFields::runMaxLives,            &RunSnapshot::maxLives },
    { &ResolvedFields::runPlayerLevel,         &RunSnapshot::playerLevel },
    { &ResolvedFields::runTotalXP,             &RunSnapshot::totalXP },
    { &ResolvedFields::runBaseMaxIntox,        &RunSnapshot::baseMaxIntox },
    { &ResolvedFields::runPermIntoxBonus,      &RunSnapshot::permIntoxBonus },
    { &ResolvedFields::runStartingHandSize,    &RunSnapshot::startingHandSize },
    { &ResolvedFields::runBonusStartingHand,   &RunSnapshot::bonusStartingHand },
    { &ResolvedFields::runBaseMaxHandSize,     &RunSnapshot::baseMaxHandSize },
    { &ResolvedFields::runMaxSoulSlots,        &RunSnapshot::maxSoulSlots },
};

class MemorySession {
public:
    bool inProcess = false;
    DWORD targetPid = 0;
    HANDLE hProcess = nullptr;
    uintptr_t moduleBase = 0;
    OffsetsConfig offsets;
    ResolvedFields fields;
    ReflectionSummary lastReflection;
    bool reflectionApplied = false;
    // Bumped on every new attach so callers can drop state tied to a previous game process
    // (reflection results, undo snapshots, window handles).
    uint32_t attachGeneration = 0;

    ~MemorySession() { Detach(); }

    void InitInProcess(const OffsetsConfig& off) {
        Detach();
        inProcess = true;
        targetPid = GetCurrentProcessId();
        moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        offsets = off;
        fields.ResetToOfficial();
        lastReflection = {};
        reflectionApplied = false;
        ClearCaches();
        ++attachGeneration;
    }

    bool TryAttachExternal(const OffsetsConfig& off) {
        offsets = off;
        if (IsAttached()) return true;
        Detach();
        inProcess = false;

        DWORD pid = FindGamePid();
        if (!pid) return false;

        HANDLE h = OpenProcess(PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_QUERY_INFORMATION,
                               FALSE, pid);
        if (!h) return false;

        uintptr_t base = FindMainModuleBase(pid);
        if (!base) {
            CloseHandle(h);
            return false;
        }
        targetPid = pid;
        hProcess = h;
        moduleBase = base;
        fields.ResetToOfficial();
        lastReflection = {};
        reflectionApplied = false;
        ClearCaches();
        ++attachGeneration;
        return true;
    }

    void ApplyOffsets(const OffsetsConfig& off, bool resetFieldsToOfficial = true) {
        offsets = off;
        ClearCaches();
        if (resetFieldsToOfficial) {
            fields.ResetToOfficial();
            lastReflection = {};
            reflectionApplied = false;
        }
    }

    void Detach() {
        if (!inProcess && hProcess) {
            CloseHandle(hProcess);
        }
        hProcess = nullptr;
        targetPid = 0;
        moduleBase = 0;
        inProcess = false;
        ClearCaches();
    }

    void ClearCaches() {
        fnameCache_.clear();
        mainGameCache_ = {};
        gamePhaseCache_ = {};
        runCls_ = 0;
        saveCls_ = 0;
        ruleCls_ = 0;
        ruleOffs_.clear();
        frame_ = FrameCache{};
    }

    bool IsAttached() const {
        if (inProcess) return moduleBase != 0;
        if (!hProcess || !moduleBase) return false;
        DWORD code = 0;
        if (!GetExitCodeProcess(hProcess, &code)) return false;
        return code == STILL_ACTIVE;
    }

    bool ReadRaw(uintptr_t addr, void* out, size_t sz) const {
        if (!addr || !out || !sz) return false;
        if (inProcess) return SafeInProcRead(addr, out, sz);
        if (!hProcess) return false;
        SIZE_T n = 0;
        return ReadProcessMemory(hProcess, reinterpret_cast<LPCVOID>(addr), out, sz, &n) && n == sz;
    }

    bool WriteRaw(uintptr_t addr, const void* in, size_t sz) const {
        if (!addr || !in || !sz) return false;
        if (inProcess) return SafeInProcWrite(addr, in, sz);
        if (!hProcess) return false;
        SIZE_T n = 0;
        return WriteProcessMemory(hProcess, reinterpret_cast<LPVOID>(addr), in, sz, &n) && n == sz;
    }

    template <typename T>
    bool Read(uintptr_t addr, T& out) const {
        return ReadRaw(addr, &out, sizeof(T));
    }

    template <typename T>
    bool Write(uintptr_t addr, const T& val) const {
        return WriteRaw(addr, &val, sizeof(T));
    }

    // Helper: returns (base + field.off) if both base != 0 and field.valid, else 0
    static uintptr_t FieldAddr(uintptr_t base, const FieldOff& f) {
        return (base && f.valid) ? (base + f.off) : 0;
    }

    // Render() resolves each pointer chain once per frame instead of once per row. Only Render()
    // turns this on; input handlers and every write path run outside it and resolve afresh,
    // so no pointer is ever reused across user input.
    void BeginFrameCache() const { frame_ = FrameCache{}; frame_.on = true; }
    void EndFrameCache() const { frame_ = FrameCache{}; }

    uintptr_t GetRunStatePtr() const {
        if (frame_.on && frame_.hasRun) return frame_.run;
        uintptr_t r = ResolveRunStatePtr();
        if (frame_.on) { frame_.run = r; frame_.hasRun = true; }
        return r;
    }

    uintptr_t GetSaveMirrorPtr() const {
        if (frame_.on && frame_.hasSave) return frame_.save;
        uintptr_t s = ResolveSaveMirrorPtr();
        if (frame_.on) { frame_.save = s; frame_.hasSave = true; }
        return s;
    }

    // A chain that lands on the wrong object (stale offsets after a game patch, a bad offsets
    // file) must never be written through, or the game would serialize the damage into the
    // .sav. The object's UClass is checked by name; the verified UClass* is cached so the
    // steady-state cost is one extra read.
    bool IsObjectOfClass(uintptr_t obj, const char* className, uintptr_t& verifiedCls) const {
        uintptr_t cls = 0;
        if (!obj || !Read(obj + 0x10, cls) || !cls) return false;
        if (cls == verifiedCls) return true;
        uint32_t nameIdx = 0;
        if (!Read(cls + 0x18, nameIdx) || ReadFName(nameIdx) != className) return false;
        verifiedCls = cls;
        return true;
    }

    uintptr_t ResolveRunStatePtr() const {
        if (!moduleBase) return 0;
        uintptr_t p = 0;
        if (!Read(moduleBase + offsets.rvaRunManager, p) || !p) return 0;
        if (!Read(p + offsets.runOff1, p) || !p) return 0;
        if (!Read(p + offsets.runOff2, p) || !p) return 0;
        if (!Read(p + offsets.runOff3, p) || !p) return 0;
        return IsObjectOfClass(p, kRunStateClass, runCls_) ? p : 0;
    }

    uintptr_t ResolveSaveMirrorPtr() const {
        uintptr_t run = GetRunStatePtr();
        if (!run) return 0;
        uintptr_t off = fields.runSaveDataPtr.valid ? fields.runSaveDataPtr.off : offsets.saveMirrorOff;
        uintptr_t save = 0;
        if (!Read(run + off, save) || !save) return 0;
        return IsObjectOfClass(save, kSaveGameClass, saveCls_) ? save : 0;
    }

    // Name of an object's UClass (UObject::ClassPrivate +0x10, UObject::NamePrivate +0x18).
    std::string ClassNameOf(uintptr_t obj) const {
        uintptr_t cls = 0;
        uint32_t nameIdx = 0;
        if (!obj || !Read(obj + 0x10, cls) || !cls || !Read(cls + 0x18, nameIdx)) return "";
        return ReadFName(nameIdx);
    }

    // Searches UWorld's subsystem map (world + matchOff1 = TSparseArray data, +8 = count) for
    // the subsystem whose class is `className`. The old code took whatever sat in one fixed
    // slot (matchOff2 = element #38), which at the main menu is MassSignalSubsystem.
    uintptr_t FindWorldSubsystem(uintptr_t world, const char* className) const {
        if (!world || !VerifyFNamePool()) return 0;
        uintptr_t arr = 0;
        int32_t num = 0;
        if (!Read(world + offsets.matchOff1, arr) || !arr) return 0;
        if (!Read(world + offsets.matchOff1 + 8, num) || num <= 0 || num > 1024) return 0;

        auto tryIndex = [&](int32_t i) -> uintptr_t {
            uintptr_t sub = 0;
            if (!Read(arr + static_cast<uintptr_t>(i) * kSubsystemMapStride + 8, sub) || !sub) return 0;
            if (sub < 0x10000ULL || sub > 0x7FFFFFFFFFFFULL) return 0; // free-list slot / junk
            return (ClassNameOf(sub) == className) ? sub : 0;
        };
        // The configured slot is a hint only; it is always verified by class name.
        if (offsets.matchOff2 >= 8 && (offsets.matchOff2 - 8) % kSubsystemMapStride == 0) {
            int32_t hint = static_cast<int32_t>((offsets.matchOff2 - 8) / kSubsystemMapStride);
            if (hint < num) {
                if (uintptr_t s = tryIndex(hint)) return s;
            }
        }
        for (int32_t i = 0; i < num; ++i) {
            if (uintptr_t s = tryIndex(i)) return s;
        }
        return 0;
    }

    uintptr_t GetWorldPtr() const {
        if (!moduleBase) return 0;
        uintptr_t w = 0;
        if (!Read(moduleBase + offsets.rvaMatchManager, w)) return 0;
        return w;
    }

    uintptr_t GetMatchCtrlPtr() const {
        if (frame_.on && frame_.hasMatch) return frame_.match;
        uintptr_t m = GetCachedSubsystem(mainGameCache_, kMainGameSubsystem);
        if (frame_.on) { frame_.match = m; frame_.hasMatch = true; }
        return m;
    }

    uintptr_t GetGamePhasePtr() const {
        if (frame_.on && frame_.hasPhase) return frame_.phase;
        uintptr_t p = GetCachedSubsystem(gamePhaseCache_, kGamePhaseSubsystem);
        if (frame_.on) { frame_.phase = p; frame_.hasPhase = true; }
        return p;
    }

    uintptr_t GetCombatantIntoxPtr(bool isFemme) const {
        int i = isFemme ? 1 : 0;
        if (frame_.on && frame_.hasIntox[i]) return frame_.intox[i];
        uintptr_t r = ResolveCombatantIntoxPtr(isFemme);
        if (frame_.on) { frame_.intox[i] = r; frame_.hasIntox[i] = true; }
        return r;
    }

    uintptr_t ResolveCombatantIntoxPtr(bool isFemme) const {
        uintptr_t match = GetMatchCtrlPtr();
        if (!match) return 0;
        uintptr_t fighter = 0;
        uintptr_t fOff = isFemme ? offsets.femmeFighterOff : offsets.playerFighterOff;
        if (!Read(match + fOff, fighter) || !fighter) return 0;
        uintptr_t intox = 0;
        if (!Read(fighter + offsets.intoxCompOff, intox) || !intox) return 0;
        // Never hand out a pointer that isn't really the drinker status component.
        if (ClassNameOf(intox) != kDrinkerStatusComp) return 0;
        return intox;
    }

    bool IsInActiveMatch() const {
        if (frame_.on && frame_.hasActive) return frame_.active;
        uintptr_t phase = GetGamePhasePtr();
        uint8_t gp = 0;
        bool a = phase && fields.matchIsGamePhase.valid &&
                 Read<uint8_t>(phase + fields.matchIsGamePhase.off, gp) && (gp != 0);
        if (frame_.on) { frame_.active = a; frame_.hasActive = true; }
        return a;
    }

    bool IsSaveBusy() const {
        uintptr_t run = GetRunStatePtr();
        if (!run) return false;
        uint8_t saving = 0, loading = 0;
        if (fields.runIsSaving.valid)  Read<uint8_t>(run + fields.runIsSaving.off, saving);
        if (fields.runIsLoading.valid) Read<uint8_t>(run + fields.runIsLoading.off, loading);
        return (saving != 0) || (loading != 0);
    }

    // The game copies the save into the run object at startup (seen live on the startup screen),
    // so this is normally false. It is true only while the run object still holds nothing (no
    // save yet, or a load in progress): then nothing may be synced or "fixed" (level 1 / 1 life)
    // into the save mirror.
    bool IsRunBlank(uintptr_t run) const {
        if (!run) return true;
        int32_t sl = 0, pl = 0;
        bool haveSl = fields.runStoryLevel.valid && Read(run + fields.runStoryLevel.off, sl);
        bool havePl = fields.runPlayerLevel.valid && Read(run + fields.runPlayerLevel.off, pl);
        if (!haveSl && !havePl) return false; // nothing to judge by
        return (!haveSl || sl == 0) && (!havePl || pl == 0);
    }

    // An int32 of the game's rule asset (MainGameRule), found by name through reflection on the
    // rule object's class, so a wrong pointer or a moved field yields the fallback instead of a
    // garbage value. Values outside [lo, hi] also yield the fallback.
    int32_t GetRuleInt(const char* name, int32_t fallback, int32_t lo, int32_t hi) const {
        uintptr_t run = GetRunStatePtr();
        uintptr_t rule = 0, cls = 0;
        if (!run || !Read(run + run_off::MainGameRule, rule) || rule < 0x10000ULL || rule > 0x7FFFFFFFFFFFULL ||
            !Read(rule + 0x10, cls) || !cls) {
            return fallback;
        }
        if (cls != ruleCls_) {
            ruleCls_ = cls;
            ruleOffs_.clear();
            std::unordered_map<std::string, ReflectedProp> props;
            WalkUStructProperties(cls, props);
            for (auto& p : props) ruleOffs_[p.first] = p.second.offset;
        }
        auto it = ruleOffs_.find(name);
        int32_t v = 0;
        if (it != ruleOffs_.end() && it->second && Read(rule + it->second, v) && v >= lo && v <= hi) return v;
        return fallback;
    }

    // The game's coin limit (MainGameRule.MaxCoins, 999).
    int32_t GetMaxCoins() const { return GetRuleInt("MaxCoins", kMaxCoins, 1, 100000000); }
    // The game's max intoxication limit (MainGameRule.MaxAlcoholMax, 99).
    int32_t GetMaxAlcoholMax() const { return GetRuleInt("MaxAlcoholMax", kMaxAlcoholMax, 1, 100000); }

    // The last story level: MainGameRule+0x120 (5, read live 2026-12-20). The game's GetDifficulty
    // and IsInChallengeMode compare CurrentGameLevel with it, so level 5 is a real level, and the
    // game itself saves GameLevel as-is and loads it as max(1, value). The field's reflected name
    // isn't known, so it is read at its fixed offset and only trusted in [4, 20].
    int32_t GetFinalStoryLevel() const {
        uintptr_t run = GetRunStatePtr();
        uintptr_t rule = 0;
        int32_t v = 0;
        if (run && Read(run + run_off::MainGameRule, rule) && rule >= 0x10000ULL && rule <= 0x7FFFFFFFFFFFULL &&
            Read(rule + 0x120, v) && v >= 4 && v <= 20) {
            return v;
        }
        return 5;
    }

    // True while the live run is the 99 Showdowns in Hell challenge: it runs as the final level (5)
    // and has its own save object (verified live 2026-12-20). Its round counter goes up to 98, not 2.
    bool IsChallengeRun() const {
        uintptr_t run = GetRunStatePtr();
        int32_t sl = 0;
        return run && fields.runStoryLevel.valid && Read(run + fields.runStoryLevel.off, sl) &&
               sl >= GetFinalStoryLevel();
    }

    void RecalcIntoxPercent(uintptr_t intoxPtr) const {
        if (!intoxPtr || !fields.intoxCurrentIntox.valid ||
            !fields.intoxMaxIntox.valid || !fields.intoxBarPercent.valid) return;
        int32_t cur = 0, mx = 0;
        if (Read<int32_t>(intoxPtr + fields.intoxCurrentIntox.off, cur) &&
            Read<int32_t>(intoxPtr + fields.intoxMaxIntox.off, mx)) {
            float pct = (mx > 0) ? std::clamp(static_cast<float>(cur) / static_cast<float>(mx), 0.0f, 1.0f) : 0.0f;
            Write<float>(intoxPtr + fields.intoxBarPercent.off, pct);
        }
    }

    void UpdateMilestoneFlag() const {
        uintptr_t run = GetRunStatePtr();
        if (!run || !fields.runTotalRoundsPlayed.valid || !fields.runMilestoneFlag.valid) return;
        int32_t curRound = 0;
        if (Read<int32_t>(run + fields.runTotalRoundsPlayed.off, curRound)) {
            uint8_t m10 = (curRound % 10 == 0) ? 1 : 0;
            Write<uint8_t>(run + fields.runMilestoneFlag.off, m10);
        }
    }

    bool ClearStuckSearchState() const {
        return SetStageSpawnMode(false);
    }

    // Sets SearchState so loading/continuing spawns in the Bar (bInProgress=1, bWin=1)
    // or directly into a Match (bInProgress=0).
    bool SetStageSpawnMode(bool spawnInBar) const {
        uintptr_t save = GetSaveMirrorPtr();
        if (!save || IsSaveBusy() || IsRunBlank(GetRunStatePtr())) return false;
        if (spawnInBar) {
            int32_t maxSc = 4;
            if (fields.saveSearchMax.valid) {
                Read<int32_t>(save + fields.saveSearchMax.off, maxSc);
                if (maxSc < 1 || maxSc > 10) maxSc = 4;
                Write<int32_t>(save + fields.saveSearchMax.off, maxSc);
            }
            if (fields.saveSearchInProgress.valid) Write<uint8_t>(save + fields.saveSearchInProgress.off, 1);
            if (fields.saveSearchWin.valid)        Write<uint8_t>(save + fields.saveSearchWin.off, 1);
            if (fields.saveSearchPlayerAlc.valid)  Write<int32_t>(save + fields.saveSearchPlayerAlc.off, 0);
            if (fields.saveSearchFamAlc.valid)     Write<int32_t>(save + fields.saveSearchFamAlc.off, 0);
            if (fields.saveSearchRemaining.valid)  Write<int32_t>(save + fields.saveSearchRemaining.off, maxSc);
        } else {
            if (fields.saveSearchInProgress.valid) Write<uint8_t>(save + fields.saveSearchInProgress.off, 0);
            if (fields.saveSearchWin.valid)        Write<uint8_t>(save + fields.saveSearchWin.off, 0);
            if (fields.saveSearchRemaining.valid)  Write<int32_t>(save + fields.saveSearchRemaining.off, 0);
        }
        uintptr_t run = GetRunStatePtr();
        if (run && fields.runIsDirty.valid) Write<uint8_t>(run + fields.runIsDirty.off, 1);
        return true;
    }

    // Matches BCS_PlayerProgressSubsystem::AsyncSaveData exactly
    bool SyncLiveToSaveMirror() const {
        uintptr_t run = GetRunStatePtr();
        uintptr_t save = GetSaveMirrorPtr();
        if (!run || !save || IsSaveBusy() || IsRunBlank(run)) return false;

        int32_t v = 0;
        // Same limits as the game's own load (max(1, level), max(0, wins)): level 5 is the final
        // level, so an upper clamp here would move a player on it back to level 4.
        if (fields.runStoryLevel.valid && fields.saveStoryLevel.valid && Read(run + fields.runStoryLevel.off, v))
            Write(save + fields.saveStoryLevel.off, std::max<int32_t>(1, v));
        if (fields.runRoundInLevel.valid && fields.saveRoundInLevel.valid && Read(run + fields.runRoundInLevel.off, v))
            Write(save + fields.saveRoundInLevel.off, std::max<int32_t>(0, v));
        if (fields.runHighestRoundCleared.valid && fields.saveTotalRoundsCleared.valid && Read(run + fields.runHighestRoundCleared.off, v))
            Write(save + fields.saveTotalRoundsCleared.off, std::max<int32_t>(0, v));
        if (fields.runCoins.valid && fields.saveCoins.valid && Read(run + fields.runCoins.off, v))
            Write(save + fields.saveCoins.off, std::max<int32_t>(0, v));
        if (fields.runPlayerLevel.valid && fields.savePlayerLevel.valid && Read(run + fields.runPlayerLevel.off, v))
            Write(save + fields.savePlayerLevel.off, std::clamp(v, 1, 20));
        if (fields.runTotalXP.valid && fields.saveTotalXP.valid && Read(run + fields.runTotalXP.off, v))
            Write(save + fields.saveTotalXP.off, std::max<int32_t>(0, v));
        if (fields.runTotalAlcoholDrunk.valid && fields.saveRunAlcoholConsumed.valid && Read(run + fields.runTotalAlcoholDrunk.off, v))
            Write(save + fields.saveRunAlcoholConsumed.off, std::max<int32_t>(0, v));

        int32_t baseAlc = 0, permBonus = 0;
        if (fields.runBaseMaxIntox.valid && fields.runPermIntoxBonus.valid &&
            fields.saveBaseMaxIntox.valid && fields.savePermIntoxBonus.valid &&
            Read(run + fields.runBaseMaxIntox.off, baseAlc) &&
            Read(run + fields.runPermIntoxBonus.off, permBonus)) {
            Write(save + fields.saveBaseMaxIntox.off, EffectiveMaxIntox(baseAlc, permBonus, GetMaxAlcoholMax()));
            Write(save + fields.savePermIntoxBonus.off, permBonus);
        }

        int32_t lp = 0, maxLp = 3;
        if (fields.runLives.valid && fields.saveLives.valid && Read(run + fields.runLives.off, lp)) {
            if (fields.runMaxLives.valid) Read(run + fields.runMaxLives.off, maxLp);
            if (maxLp < 1) maxLp = 3;
            Write(save + fields.saveLives.off, std::clamp(lp, 0, maxLp));
        }

        int32_t initH = 0, bonusH = 0;
        if (fields.runStartingHandSize.valid && fields.saveStartingHandSize.valid &&
            Read(run + fields.runStartingHandSize.off, initH)) {
            if (fields.runBonusStartingHand.valid) Read(run + fields.runBonusStartingHand.off, bonusH);
            Write(save + fields.saveStartingHandSize.off, std::clamp(initH + bonusH, 0, 5));
        }

        if (fields.runIsDirty.valid) Write<uint8_t>(run + fields.runIsDirty.off, 1);
        return true;
    }

    RunHealthReport InspectRunHealth() const {
        RunHealthReport r;
        uintptr_t run = GetRunStatePtr();
        if (!run) return r;
        r.valid = true;

        int32_t sl = 1, rl = 0, lp = 3, ml = 3, baseAlc = 0, permAlc = 0, initH = 1;
        if (fields.runStoryLevel.valid)     Read(run + fields.runStoryLevel.off, sl);
        if (fields.runRoundInLevel.valid)   Read(run + fields.runRoundInLevel.off, rl);
        if (fields.runLives.valid)          Read(run + fields.runLives.off, lp);
        if (fields.runMaxLives.valid)       Read(run + fields.runMaxLives.off, ml);
        if (fields.runBaseMaxIntox.valid)   Read(run + fields.runBaseMaxIntox.off, baseAlc);
        if (fields.runPermIntoxBonus.valid) Read(run + fields.runPermIntoxBonus.off, permAlc);
        if (fields.runStartingHandSize.valid) Read(run + fields.runStartingHandSize.off, initH);

        // Story levels count 0..3 wins: 3 is a real state after the third win (key / stool scenes, seen live\n        // 2026-12-20); the challenge (final level) goes up to 98 and isn't held to that.
        int32_t finalLvl = GetFinalStoryLevel();
        if (fields.runStoryLevel.valid && fields.runRoundInLevel.valid &&
            (sl < 1 || sl > finalLvl || rl < 0 || (rl > 3 && sl < finalLvl))) r.levelRoundInvalid = true;
        // 99 Showdowns in Hell has no lives and no starting hand (both read 0 there, live), so those
        // checks only apply to the story levels.
        const bool challenge = IsChallengeRun();
        if (!challenge && fields.runLives.valid && fields.runMaxLives.valid &&
            (ml < 1 || lp <= 0 || lp > ml)) r.livesMismatch = true;
        if (!challenge && fields.runStartingHandSize.valid && (initH < 1 || initH > 5)) r.handSizeOutOfRange = true;

        uintptr_t save = GetSaveMirrorPtr();
        if (save) {
            int32_t sLp = lp, sAlc = 0, sHand = 1;
            uint8_t sInProg = 0, sWin = 0;
            if (fields.saveLives.valid && fields.runLives.valid &&
                Read(save + fields.saveLives.off, sLp) && sLp != lp) r.livesMismatch = true;
            if (fields.saveBaseMaxIntox.valid && fields.runBaseMaxIntox.valid && fields.runPermIntoxBonus.valid &&
                Read(save + fields.saveBaseMaxIntox.off, sAlc)) {
                if (sAlc != EffectiveMaxIntox(baseAlc, permAlc, GetMaxAlcoholMax())) {
                    r.alcoholMaxDesync = true;
                }
            }
            if (fields.saveStartingHandSize.valid && Read(save + fields.saveStartingHandSize.off, sHand) &&
                (sHand < 0 || sHand > 5)) {
                r.handSizeOutOfRange = true;
            }
            if (fields.saveSearchInProgress.valid && fields.saveSearchWin.valid &&
                Read(save + fields.saveSearchInProgress.off, sInProg) &&
                Read(save + fields.saveSearchWin.off, sWin)) {
                // bInProgress=1 with bWin=0 is Restroom (loss) state; bWin=1 is a normal Bar spawn
                if (sInProg != 0 && sWin == 0) {
                    r.restroomLoopRisk = true;
                }
            }
        }
        return r;
    }

    bool AutoFixRunAndSave(std::wstring& outMsg, bool forceClearRestroom = true) const {
        uintptr_t run = GetRunStatePtr();
        if (!run) {
            outMsg = L"No active run to fix.";
            return false;
        }
        if (IsSaveBusy()) {
            outMsg = L"Game is saving/loading â€” try again in a moment.";
            return false;
        }
        if (IsRunBlank(run)) {
            outMsg = L"No run loaded yet: continue or start a run first.";
            return false;
        }

        int fixes = 0;
        int32_t sl = 1, rl = 0, lp = 3, ml = 3, initH = 1;
        int32_t finalLvl = GetFinalStoryLevel();
        if (fields.runStoryLevel.valid && Read(run + fields.runStoryLevel.off, sl)) {
            int32_t c = std::clamp(sl, 1, finalLvl);
            if (c != sl) { Write(run + fields.runStoryLevel.off, c); ++fixes; }
            sl = c;
        }
        if (fields.runRoundInLevel.valid && Read(run + fields.runRoundInLevel.off, rl)) {
            int32_t c = (sl < finalLvl) ? std::clamp(rl, 0, 3) : std::max<int32_t>(0, rl);
            if (c != rl) { Write(run + fields.runRoundInLevel.off, c); ++fixes; }
            rl = c;
        }
        UpdateMilestoneFlag();

        const bool challenge = IsChallengeRun();   // no lives / starting hand in 99 Showdowns in Hell
        if (!challenge && fields.runMaxLives.valid && Read(run + fields.runMaxLives.off, ml)) {
            if (ml < 1 || ml > 99) {
                ml = 3;
                Write(run + fields.runMaxLives.off, ml);
                ++fixes;
            }
        } else {
            ml = 3;
        }
        if (!challenge && fields.runLives.valid && Read(run + fields.runLives.off, lp)) {
            int32_t c = std::clamp(lp, 1, ml);
            if (c != lp) { Write(run + fields.runLives.off, c); ++fixes; }
        }
        if (!challenge && fields.runStartingHandSize.valid && Read(run + fields.runStartingHandSize.off, initH)) {
            int32_t c = std::clamp(initH, 1, 5);
            if (c != initH) { Write(run + fields.runStartingHandSize.off, c); ++fixes; }
        }

        uintptr_t save = GetSaveMirrorPtr();
        if (save && forceClearRestroom && fields.saveSearchInProgress.valid && fields.saveSearchWin.valid) {
            uint8_t sInProg = 0, sWin = 0;
            Read(save + fields.saveSearchInProgress.off, sInProg);
            Read(save + fields.saveSearchWin.off, sWin);
            if (sInProg != 0 && sWin == 0) {
                ClearStuckSearchState();
                ++fixes;
            }
        }

        SyncLiveToSaveMirror();
        outMsg = (fixes > 0)
            ? (L"Fixed " + std::to_wstring(fixes) + L" issue(s) & synced save!")
            : L"Save state clean & synced cleanly.";
        return true;
    }

    bool CaptureRunSnapshot(RunSnapshot& out) const {
        uintptr_t run = GetRunStatePtr();
        if (!run) return false;
        RunSnapshot s;
        s.valid = true;
        auto rd = [&](const FieldOff& f, int32_t& dst) {
            if (f.valid) Read(run + f.off, dst);
        };
        rd(fields.runStoryLevel, s.storyLevel);
        rd(fields.runRoundInLevel, s.roundInLevel);
        rd(fields.runTotalRoundsPlayed, s.totalRoundsPlayed);
        rd(fields.runHighestRoundCleared, s.highestRoundCleared);
        rd(fields.runCoins, s.coins);
        rd(fields.runLives, s.lives);
        rd(fields.runMaxLives, s.maxLives);
        rd(fields.runPlayerLevel, s.playerLevel);
        rd(fields.runTotalXP, s.totalXP);
        rd(fields.runBaseMaxIntox, s.baseMaxIntox);
        rd(fields.runPermIntoxBonus, s.permIntoxBonus);
        rd(fields.runStartingHandSize, s.startingHandSize);
        rd(fields.runBonusStartingHand, s.bonusStartingHand);
        rd(fields.runBaseMaxHandSize, s.baseMaxHandSize);
        rd(fields.runMaxSoulSlots, s.maxSoulSlots);
        uintptr_t save = GetSaveMirrorPtr();
        s.runPtr = run;
        s.savePtr = save;
        if (save) {
            if (fields.saveSearchInProgress.valid) Read(save + fields.saveSearchInProgress.off, s.searchInProgress);
            if (fields.saveSearchWin.valid)        Read(save + fields.saveSearchWin.off, s.searchWin);
        }
        out = s;
        return true;
    }

    // True if the undo point still belongs to the run/save that is loaded now.
    bool SnapshotMatchesLive(const RunSnapshot& s) const {
        if (!s.valid) return false;
        uintptr_t run = GetRunStatePtr();
        if (!run || run != s.runPtr || IsRunBlank(run)) return false;
        uintptr_t save = GetSaveMirrorPtr();
        if (save && s.savePtr && save != s.savePtr) return false;
        // The run object is reused for every run, so a new run is spotted by its round counter
        // going backwards (unless the user edited that counter themselves).
        uint32_t roundsBit = 1u << 2; // kSnapFields[2] = runTotalRoundsPlayed
        int32_t rounds = 0;
        if (!(s.touched & roundsBit) && fields.runTotalRoundsPlayed.valid &&
            Read(run + fields.runTotalRoundsPlayed.off, rounds) && rounds < s.totalRoundsPlayed) return false;
        return true;
    }

    // Records that the value at `addr` (inside the run object) is about to be changed by the user.
    void MarkSnapshotTouched(RunSnapshot& s, uintptr_t addr) const {
        if (!s.valid || !addr || addr < s.runPtr) return;
        uintptr_t off = addr - s.runPtr;
        for (size_t i = 0; i < _countof(kSnapFields); ++i) {
            const FieldOff& f = fields.*(kSnapFields[i].field);
            if (f.valid && f.off == off) s.touched |= (1u << i);
        }
    }

    bool RestoreRunSnapshot(const RunSnapshot& s, int* outChanged = nullptr) const {
        if (!SnapshotMatchesLive(s)) return false;
        uintptr_t run = GetRunStatePtr();
        if (!run || IsSaveBusy() || IsRunBlank(run)) return false;
        int changed = 0;
        for (size_t i = 0; i < _countof(kSnapFields); ++i) {
            if (!(s.touched & (1u << i))) continue;
            const FieldOff& f = fields.*(kSnapFields[i].field);
            if (!f.valid) continue;
            int32_t target = s.*(kSnapFields[i].value);
            uintptr_t addr = run + f.off;
            int32_t cur = 0;
            if (!Read(addr, cur) || cur != target) {
                Write(addr, target);
                ++changed;
            }
        }
        UpdateMilestoneFlag();
        uintptr_t save = GetSaveMirrorPtr();
        if (save && (s.touched & kSnapSearchBit)) {
            if (fields.saveSearchInProgress.valid) Write(save + fields.saveSearchInProgress.off, s.searchInProgress);
            if (fields.saveSearchWin.valid)        Write(save + fields.saveSearchWin.off, s.searchWin);
        }
        SyncLiveToSaveMirror();
        if (outChanged) *outChanged = changed;
        return true;
    }

    // =========================================================================
    // UE5.5 Live UClass / FProperty Reflection Engine
    // Resolves every struct field by exact UE5 property name at runtime.
    // =========================================================================
    std::string ReadFName(uint32_t idx) const {
        if (idx > 0x10000000u || !moduleBase || !offsets.rvaFNamePool) return "";
        auto it = fnameCache_.find(idx);
        if (it != fnameCache_.end()) return it->second;

        uint32_t blockIdx = (idx >> 16) & 0xFFFFu;
        uint32_t byteOff  = (idx & 0xFFFFu) * 2u;
        uintptr_t blockPtr = 0;
        if (!Read<uintptr_t>(moduleBase + offsets.rvaFNamePool + static_cast<uintptr_t>(blockIdx) * 8, blockPtr) ||
            blockPtr < 0x10000ULL || blockPtr > 0x7FFFFFFFFFFFULL) {
            return "";
        }
        uint16_t hdr = 0;
        if (!Read<uint16_t>(blockPtr + byteOff, hdr)) return "";
        bool isWide = (hdr & 1u) != 0;
        uint32_t len = (hdr >> 6) & 0x3FFu;
        if (len == 0 || len > 192) return "";

        std::string out;
        if (isWide) {
            std::wstring w(len, L'\0');
            if (!ReadRaw(blockPtr + byteOff + 2, &w[0], len * 2)) return "";
            out = WideToUtf8(w);
        } else {
            out.resize(len);
            if (!ReadRaw(blockPtr + byteOff + 2, &out[0], len)) return "";
        }
        fnameCache_[idx] = out;
        return out;
    }

    bool VerifyFNamePool() const {
        return ReadFName(0) == "None";
    }

    bool DiscoverFNamePool(OffsetsConfig& outOffsets) {
        if (VerifyFNamePool()) return true;
        if (!IsAttached() || !moduleBase) return false;

        constexpr uintptr_t HALF_WIN = 0x60000;
        uintptr_t center = offsets.rvaFNamePool ? offsets.rvaFNamePool : 0x884DB10;
        uintptr_t startRva = (center > HALF_WIN) ? (center - HALF_WIN) : 0x1000;
        constexpr size_t CHUNK = 0x10000;
        std::vector<uint8_t> buf(CHUNK);

        for (uintptr_t rva = startRva; rva < center + HALF_WIN; rva += CHUNK) {
            if (!ReadRaw(moduleBase + rva, buf.data(), CHUNK)) continue;
            for (size_t off = 0; off + 8 <= CHUNK; off += 8) {
                uintptr_t blk0 = *reinterpret_cast<const uintptr_t*>(buf.data() + off);
                if (blk0 < 0x10000000000ULL || blk0 > 0x7FFFFFFFFFFFULL) continue;
                uint8_t entry[6] = {};
                if (!ReadRaw(blk0, entry, 6)) continue;
                uint16_t hdr = static_cast<uint16_t>(entry[0] | (entry[1] << 8));
                bool isWide = (hdr & 1u) != 0;
                uint32_t len = (hdr >> 6) & 0x3FFu;
                if (!isWide && len == 4 && memcmp(entry + 2, "None", 4) == 0) {
                    offsets.rvaFNamePool = rva + off;
                    outOffsets.rvaFNamePool = rva + off;
                    ClearCaches();
                    return true;
                }
            }
        }
        return false;
    }

    struct ReflectedProp {
        uintptr_t offset = 0;
        uintptr_t structPtr = 0; // non-null for StructProperty
    };

    void WalkUStructProperties(uintptr_t ustruct, std::unordered_map<std::string, ReflectedProp>& out) const {
        uintptr_t cur = ustruct;
        for (int depth = 0; cur && depth < 8; ++depth) {
            uint32_t cnameIdx = 0;
            if (Read<uint32_t>(cur + 0x18, cnameIdx)) {
                std::string cname = ReadFName(cnameIdx);
                if (cname == "Object" || cname == "Actor" || cname == "ActorComponent" ||
                    cname == "SceneComponent" || cname == "Subsystem" ||
                    cname == "GameInstanceSubsystem" || cname == "WorldSubsystem" || cname == "SaveGame") {
                    break;
                }
            }
            uintptr_t f = 0;
            Read<uintptr_t>(cur + 0x50, f); // UStruct::ChildProperties
            std::unordered_set<uintptr_t> seen;
            while (f && f > 0x10000ULL && f < 0x7FFFFFFFFFFFULL && seen.size() < 256) {
                if (!seen.insert(f).second) break;
                uint32_t fnameIdx = 0;
                int32_t propOff = -1;
                if (Read<uint32_t>(f + 0x20, fnameIdx) && Read<int32_t>(f + 0x44, propOff) &&
                    propOff >= 0 && propOff < 0x4000) {
                    std::string pname = ReadFName(fnameIdx);
                    if (!pname.empty() && out.find(pname) == out.end()) {
                        ReflectedProp rp;
                        rp.offset = static_cast<uintptr_t>(propOff);
                        // FField::ClassPrivate (+0x08) -> FFieldClass. In this UE5.5 build FFieldClass
                        // starts with a vtable, so its Name FName is at +0x08 (verified live).
                        uintptr_t fcls = 0;
                        uint32_t ftypeIdx = 0;
                        if (Read<uintptr_t>(f + 0x08, fcls) && fcls && Read<uint32_t>(fcls + 0x08, ftypeIdx)) {
                            if (ReadFName(ftypeIdx) == "StructProperty") {
                                Read<uintptr_t>(f + 0x70, rp.structPtr);
                            }
                        }
                        out[pname] = rp;
                    }
                }
                uintptr_t nextF = 0;
                if (!Read<uintptr_t>(f + 0x18, nextF)) break;
                f = nextF;
            }
            uintptr_t superS = 0;
            if (!Read<uintptr_t>(cur + 0x40, superS) || superS == cur) break;
            cur = superS;
        }
    }

    // Runs UE5.5 live reflection on every currently-accessible subsystem object.
    // Marks each individual field valid=true/false so missing fields gracefully disable only their own UI row.
    ReflectionSummary RunUE5Reflection() {
        ReflectionSummary sum;
        sum.ran = true;
        sum.hasFNamePool = VerifyFNamePool();
        if (!sum.hasFNamePool) {
            lastReflection = sum;
            return sum;
        }

        auto bind = [&](const std::unordered_map<std::string, ReflectedProp>& map,
                        const char* propName, FieldOff& dst) {
            ++sum.total;
            auto it = map.find(propName);
            if (it != map.end()) {
                dst.off = it->second.offset;
                dst.valid = true;
                ++sum.found;
            } else {
                dst.valid = false;
            }
        };

        // 1. RunState (BCS_PlayerProgressSubsystem)
        uintptr_t run = GetRunStatePtr();
        if (run) {
            uintptr_t cls = 0;
            if (Read<uintptr_t>(run + 0x10, cls) && cls) {
                std::unordered_map<std::string, ReflectedProp> props;
                WalkUStructProperties(cls, props);
                if (!props.empty()) {
                    sum.hasRun = true;
                    bind(props, "CurrentGameLevel",             fields.runStoryLevel);
                    bind(props, "bIsMultipleOfTenRound",        fields.runMilestoneFlag);
                    bind(props, "BaseHandLimit",                fields.runBaseMaxHandSize);
                    bind(props, "CurrentCoins",                 fields.runCoins);
                    bind(props, "CurrentAlcoholMax",            fields.runBaseMaxIntox);
                    bind(props, "PersistentAlcoholMaxBonus",    fields.runPermIntoxBonus);
                    bind(props, "CurrentLP",                    fields.runLives);
                    bind(props, "CurrentMaxLP",                 fields.runMaxLives);
                    bind(props, "CurrentPlayerLevel",           fields.runPlayerLevel);
                    bind(props, "CurrentTotalXP",               fields.runTotalXP);
                    bind(props, "CurrentRunAlcoholConsumed",    fields.runTotalAlcoholDrunk);
                    bind(props, "CurrentSoulCapacity",          fields.runMaxSoulSlots);
                    bind(props, "CurrentRound",                 fields.runTotalRoundsPlayed);
                    bind(props, "ClearedRound",                 fields.runHighestRoundCleared);
                    bind(props, "CurrentLevelWinCount",         fields.runRoundInLevel);
                    bind(props, "InitialActiveTrickCount",      fields.runStartingHandSize);
                    bind(props, "InitialActiveTrickCountBonus", fields.runBonusStartingHand);
                    bind(props, "SaveData",                     fields.runSaveDataPtr);
                    // Difficulty, bIsSaving, bIsLoading and bIsDirty are native members, not
                    // UPROPERTYs, so reflection can never find them. Binding them would mark them
                    // invalid and silently disable the save-busy guard and dirty flag; they keep
                    // their verified fixed offsets instead.
                    if (fields.runSaveDataPtr.valid) {
                        offsets.saveMirrorOff = fields.runSaveDataPtr.off;
                    }
                }
            }
        }

        // 2. SaveData (BCS_SaveGame + nested SearchState)
        uintptr_t save = GetSaveMirrorPtr();
        if (save) {
            uintptr_t cls = 0;
            if (Read<uintptr_t>(save + 0x10, cls) && cls) {
                std::unordered_map<std::string, ReflectedProp> props;
                WalkUStructProperties(cls, props);
                if (!props.empty()) {
                    sum.hasSave = true;
                    bind(props, "ClearRoundIndex",           fields.saveTotalRoundsCleared);
                    bind(props, "GameLevel",                 fields.saveStoryLevel);
                    bind(props, "LevelWinCount",             fields.saveRoundInLevel);
                    bind(props, "AlcoholMax",                fields.saveBaseMaxIntox);
                    bind(props, "PersistentAlcoholMaxBonus", fields.savePermIntoxBonus);
                    bind(props, "Coins",                     fields.saveCoins);
                    bind(props, "LP",                        fields.saveLives);
                    bind(props, "InitialActiveTrickCount",   fields.saveStartingHandSize);
                    bind(props, "PlayerLevel",               fields.savePlayerLevel);
                    bind(props, "TotalXP",                   fields.saveTotalXP);
                    bind(props, "Difficulty",                fields.saveDifficulty);
                    bind(props, "RunAlcoholConsumed",        fields.saveRunAlcoholConsumed);

                    // Nested StructProperty SearchState (BCS_SearchSaveState)
                    auto sit = props.find("SearchState");
                    if (sit != props.end() && sit->second.structPtr) {
                        std::unordered_map<std::string, ReflectedProp> sProps;
                        WalkUStructProperties(sit->second.structPtr, sProps);
                        uintptr_t baseOff = sit->second.offset;
                        auto bindSub = [&](const char* name, FieldOff& dst) {
                            ++sum.total;
                            auto it = sProps.find(name);
                            if (it != sProps.end()) {
                                dst.off = baseOff + it->second.offset;
                                dst.valid = true;
                                ++sum.found;
                            } else {
                                dst.valid = false;
                            }
                        };
                        bindSub("bInProgress",          fields.saveSearchInProgress);
                        bindSub("bWin",                 fields.saveSearchWin);
                        bindSub("PlayerAlcohol",        fields.saveSearchPlayerAlc);
                        bindSub("FamAlcohol",           fields.saveSearchFamAlc);
                        bindSub("RemainingSearchCount", fields.saveSearchRemaining);
                        bindSub("MaxSearchCount",       fields.saveSearchMax);
                    } else {
                        fields.saveSearchInProgress.valid = false;
                        fields.saveSearchWin.valid = false;
                        fields.saveSearchPlayerAlc.valid = false;
                        fields.saveSearchFamAlc.valid = false;
                        fields.saveSearchRemaining.valid = false;
                        fields.saveSearchMax.valid = false;
                        sum.total += 6;
                    }
                }
            }
        }

        // 3. MatchCtrl (BCS_MainGameSubsystem) â€” only present during run/match
        uintptr_t match = GetMatchCtrlPtr();
        if (match) {
            uintptr_t cls = 0;
            if (Read<uintptr_t>(match + 0x10, cls) && cls) {
                std::unordered_map<std::string, ReflectedProp> props;
                WalkUStructProperties(cls, props);
                if (!props.empty()) {
                    sum.hasMatch = true;
                    bind(props, "CurrentPhase", fields.matchCurrentPhase);
                    bind(props, "CurrentTurn",  fields.matchCurrentTurn);
                }
            }
        }
        // bIsGamePhase lives on BCS_GamePhaseSubsystem, not on the main game subsystem.
        uintptr_t phase = GetGamePhasePtr();
        if (phase) {
            uintptr_t cls = 0;
            if (Read<uintptr_t>(phase + 0x10, cls) && cls) {
                std::unordered_map<std::string, ReflectedProp> props;
                WalkUStructProperties(cls, props);
                if (!props.empty()) {
                    bind(props, "bIsGamePhase", fields.matchIsGamePhase);
                }
            }
        }

        // 4. IntoxComp (BCS_DrinkerStatusComponent) â€” only present during active match
        uintptr_t intox = GetCombatantIntoxPtr(false);
        if (!intox) intox = GetCombatantIntoxPtr(true);
        if (intox) {
            uintptr_t cls = 0;
            if (Read<uintptr_t>(intox + 0x10, cls) && cls) {
                std::unordered_map<std::string, ReflectedProp> props;
                WalkUStructProperties(cls, props);
                if (!props.empty()) {
                    sum.hasIntox = true;
                    bind(props, "bBusted",               fields.intoxLostFlag);
                    bind(props, "AlcoholCurrent",        fields.intoxCurrentIntox);
                    bind(props, "AlcoholMax",            fields.intoxMaxIntox);
                    bind(props, "AlcoholCurrentPercent", fields.intoxBarPercent);
                }
            }
        }

        reflectionApplied = (sum.found > 0);
        lastReflection = sum;
        return sum;
    }

    // Explicit user-triggered discovery: finds shifted FNamePool / RunManager / MatchManager RVAs,
    // then immediately runs UE5.5 live reflection to verify every struct field.
    bool AutoDiscoverAndReflect(OffsetsConfig& outOffsets, ReflectionSummary& outSummary) {
        if (!IsAttached() || !moduleBase) return false;
        bool foundAny = false;

        // 1. Ensure FNamePool is valid
        if (DiscoverFNamePool(outOffsets)) {
            foundAny = true;
        }

        auto scanRange = [&](uintptr_t centerRva, bool findRun) -> uintptr_t {
            constexpr uintptr_t HALF_WIN = 0x40000;
            uintptr_t startRva = (centerRva > HALF_WIN) ? (centerRva - HALF_WIN) : 0x1000;
            constexpr size_t CHUNK = 0x10000;
            std::vector<uint8_t> buf(CHUNK);

            for (uintptr_t rva = startRva; rva < centerRva + HALF_WIN; rva += CHUNK) {
                if (!ReadRaw(moduleBase + rva, buf.data(), CHUNK)) continue;
                for (size_t off = 0; off + 8 <= CHUNK; off += 8) {
                    uintptr_t p0 = *reinterpret_cast<const uintptr_t*>(buf.data() + off);
                    if (p0 < 0x10000000000ULL || p0 > 0x7FFFFFFFFFFFULL) continue;

                    if (findRun) {
                        uintptr_t p1 = 0, p2 = 0, p3 = 0;
                        if (!Read(p0 + offsets.runOff1, p1) || p1 < 0x10000000000ULL) continue;
                        if (!Read(p1 + offsets.runOff2, p2) || p2 < 0x10000000000ULL) continue;
                        if (!Read(p2 + offsets.runOff3, p3) || p3 < 0x10000000000ULL) continue;
                        // Prefer UClass name verification if FNamePool is valid!
                        if (VerifyFNamePool()) {
                            uintptr_t cls = 0;
                            uint32_t cnameIdx = 0;
                            if (Read(p3 + 0x10, cls) && cls && Read(cls + 0x18, cnameIdx) &&
                                ReadFName(cnameIdx) == "BCS_PlayerProgressSubsystem") {
                                return rva + off;
                            }
                        }
                        int32_t sl = 0, coins = -1, ml = 0;
                        if (Read(p3 + run_off::StoryLevel, sl) &&
                            Read(p3 + run_off::Coins, coins) &&
                            Read(p3 + run_off::MaxLives, ml) &&
                            sl >= 1 && sl <= 4 && coins >= 0 && coins <= 10000000 && ml >= 1 && ml <= 99) {
                            return rva + off;
                        }
                    } else {
                        // p0 is a candidate UWorld*: accept it only if its subsystem map really
                        // contains BCS_MainGameSubsystem (no fixed slot index involved).
                        if (VerifyFNamePool()) {
                            if (ClassNameOf(p0) == "World" && FindWorldSubsystem(p0, kMainGameSubsystem)) {
                                return rva + off;
                            }
                            continue;
                        }
                        uintptr_t m1 = 0, m2 = 0;
                        if (!Read(p0 + offsets.matchOff1, m1) || m1 < 0x10000000000ULL) continue;
                        if (!Read(m1 + offsets.matchOff2, m2) || m2 < 0x10000000000ULL) continue;
                        uintptr_t pf = 0, pi = 0;
                        if (!Read(m2 + offsets.playerFighterOff, pf) || pf < 0x10000000000ULL) continue;
                        if (!Read(pf + offsets.intoxCompOff, pi) || pi < 0x10000000000ULL) continue;
                        int32_t turn = 0, pmax = 0, pcur = -1;
                        if (Read(m2 + match_off::CurrentTurn, turn) &&
                            Read(pi + intox_off::MaxIntox, pmax) &&
                            Read(pi + intox_off::CurrentIntox, pcur) &&
                            turn >= 0 && turn <= 999 && pmax >= 10 && pmax <= 2000 && pcur >= 0 && pcur <= 2000) {
                            return rva + off;
                        }
                    }
                }
            }
            return 0;
        };

        // 2. Discover RunManager if missing
        if (GetRunStatePtr() == 0) {
            uintptr_t found = scanRange(offsets.rvaRunManager, true);
            if (found) {
                offsets.rvaRunManager = found;
                outOffsets.rvaRunManager = found;
                foundAny = true;
            }
        } else {
            foundAny = true;
        }

        // 3. Discover MatchManager if missing
        if (GetMatchCtrlPtr() == 0) {
            uintptr_t foundM = scanRange(offsets.rvaMatchManager, false);
            if (foundM) {
                offsets.rvaMatchManager = foundM;
                outOffsets.rvaMatchManager = foundM;
                foundAny = true;
            }
        }

        // 4. Run UE5.5 Live Reflection to resolve all field offsets by name
        outSummary = RunUE5Reflection();
        return foundAny || (outSummary.found > 0);
    }

private:
    mutable std::unordered_map<uint32_t, std::string> fnameCache_;

    struct SubsystemCache {
        uintptr_t world = 0;
        uintptr_t sub = 0;
    };
    mutable SubsystemCache mainGameCache_;
    mutable SubsystemCache gamePhaseCache_;
    mutable uintptr_t runCls_ = 0;
    mutable uintptr_t saveCls_ = 0;
    mutable uintptr_t ruleCls_ = 0;
    mutable std::unordered_map<std::string, uintptr_t> ruleOffs_;

    struct FrameCache {
        bool on = false;
        bool hasRun = false, hasSave = false, hasMatch = false, hasPhase = false, hasActive = false;
        bool hasIntox[2] = { false, false };
        bool active = false;
        uintptr_t run = 0, save = 0, match = 0, phase = 0;
        uintptr_t intox[2] = { 0, 0 };
    };
    mutable FrameCache frame_;

    uintptr_t GetCachedSubsystem(SubsystemCache& cache, const char* className) const {
        uintptr_t world = GetWorldPtr();
        if (!world) { cache = {}; return 0; }
        // Re-verify the cached pointer's class every call: subsystems die with their world.
        if (cache.world == world && cache.sub && ClassNameOf(cache.sub) == className) return cache.sub;
        cache.world = world;
        cache.sub = FindWorldSubsystem(world, className);
        return cache.sub;
    }

    // In-process reads/writes must never touch guard pages: swallowing the guard-page exception
    // strips the guard and breaks that thread's stack growth (later crash with stack overflow).
    static bool RangeAccessible(uintptr_t addr, size_t sz, bool write) {
        uintptr_t end = addr + sz;
        if (end < addr) return false;
        uintptr_t cur = addr;
        while (cur < end) {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<LPCVOID>(cur), &mbi, sizeof(mbi))) return false;
            if (mbi.State != MEM_COMMIT) return false;
            DWORD p = mbi.Protect;
            if (p & (PAGE_GUARD | PAGE_NOACCESS)) return false;
            DWORD base = p & 0xFF;
            bool writable = base == PAGE_READWRITE || base == PAGE_WRITECOPY ||
                            base == PAGE_EXECUTE_READWRITE || base == PAGE_EXECUTE_WRITECOPY;
            bool readable = writable || base == PAGE_READONLY || base == PAGE_EXECUTE_READ;
            if (write ? !writable : !readable) return false;
            cur = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        }
        return true;
    }

    static bool SafeInProcRead(uintptr_t addr, void* buf, size_t sz) {
        if (!RangeAccessible(addr, sz, false)) return false;
        __try {
            memcpy(buf, reinterpret_cast<const void*>(addr), sz);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static bool SafeInProcWrite(uintptr_t addr, const void* buf, size_t sz) {
        if (!RangeAccessible(addr, sz, true)) return false;
        __try {
            memcpy(reinterpret_cast<void*>(addr), buf, sz);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    static DWORD FindGamePid() {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return 0;
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        DWORD found = 0;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, GAME_EXE) == 0) {
                    found = pe.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return found;
    }

    static uintptr_t FindMainModuleBase(DWORD pid) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE) return 0;
        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        uintptr_t base = 0;
        if (Module32FirstW(snap, &me)) {
            do {
                if (_wcsicmp(me.szModule, GAME_EXE) == 0) {
                    base = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                    break;
                }
            } while (Module32NextW(snap, &me));
        }
        CloseHandle(snap);
        return base;
    }
};

} // namespace bb
