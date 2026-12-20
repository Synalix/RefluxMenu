#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#include <atomic>
#include <cctype>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "app_config.h"

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "bcrypt.lib")

namespace bb {

enum class UpdateStatus {
    Idle = 0,
    Checking,
    UpToDate,
    UpdateAvailable,
    Downloading,
    StagedReady,
    Error,
    LauncherUpdating,   // launcher mode: downloading RefluxMenu.exe + both DLLs, swapping the exe
    LauncherReady       // launcher files replaced: restart the launcher
};

struct UpdateInfo {
    UpdateStatus status = UpdateStatus::Idle;
    std::string latestVersion;
    std::string dllUrl;
    std::string dllSha256;   // expected hash, from the asset's "digest" field in the release JSON
    std::string exeUrl, exeSha256;    // RefluxMenu.exe: first install, and the launcher replacing itself
    std::string stubUrl, stubSha256;  // version.dll
    std::string offsetsUrl;
    std::string repo;
    std::wstring launcherCore, launcherStub; // LauncherReady: the DLLs just downloaded, to install now
    std::wstring statusText;
    bool dismissed = false;
};

class OffsetsUpdater;

class GitHubUpdater {
    friend class OffsetsUpdater;
public:
    UpdateInfo GetSnapshot() const {
        std::lock_guard<std::mutex> lk(mu_);
        return info_;
    }

    void Dismiss() {
        std::lock_guard<std::mutex> lk(mu_);
        info_.dismissed = true;
    }

    void StartCheckAsync(const std::string& repo, const std::string& currentVersion) {
        if (repo.empty() || repo.find('/') == std::string::npos) return;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (info_.status == UpdateStatus::Checking || info_.status == UpdateStatus::Downloading) return;
            info_.status = UpdateStatus::Checking;
            info_.dismissed = false;
            info_.statusText = L"Checking GitHub releases...";
        }

        std::thread([this, repo, currentVersion]() {
            std::wstring url = L"https://api.github.com/repos/" + Utf8ToWide(repo) + L"/releases/latest";
            std::string body;
            DWORD httpStatus = 0;
            if (!HttpGetToString(url, body, &httpStatus) || body.empty()) {
                // GitHub answers 404 both for "no release yet" and for a private repository.
                SetError(httpStatus == 404 ? L"No public GitHub release yet: updates start once one is published"
                                           : L"GitHub check failed (offline?)");
                return;
            }

            std::string tag;
            if (!ExtractJsonString(body, "tag_name", tag) || tag.empty()) {
                SetError(L"No GitHub release found");
                return;
            }
            if (!tag.empty() && (tag[0] == 'v' || tag[0] == 'V')) tag.erase(0, 1);

            if (!IsVersionNewer(tag, currentVersion)) {
                std::lock_guard<std::mutex> lk(mu_);
                info_.status = UpdateStatus::UpToDate;
                info_.latestVersion = tag;
                info_.statusText = L"Up to date (v" + Utf8ToWide(currentVersion) + L")";
                return;
            }

            std::string dllSha, exeSha, stubSha;
            std::string dllUrl = FindAssetUrl(body, "/RefluxCore.dll", &dllSha);
            std::string exeUrl = FindAssetUrl(body, "/RefluxMenu.exe", &exeSha);
            std::string stubUrl = FindAssetUrl(body, "/version.dll", &stubSha);
            std::string offUrl = FindAssetUrl(body, "/offsets_official.json");
            // GitHub computes a SHA-256 for every release asset and lists it as "digest". An asset
            // without one, or not attached to this repo's own releases, is never used.
            auto keep = [&](std::string& u, std::string& h) {
                if (u.empty() || h.empty() || !IsRepoAssetUrl(u, repo)) { u.clear(); h.clear(); }
            };
            keep(dllUrl, dllSha);
            keep(exeUrl, exeSha);
            keep(stubUrl, stubSha);
            if (!offUrl.empty() && !IsRepoAssetUrl(offUrl, repo)) offUrl.clear();
            // Updates are the loose DLLs; RefluxMenu.exe is only needed by the launcher itself.
            if (dllUrl.empty()) {
                SetError(L"Release v" + Utf8ToWide(tag) + L" has no verifiable RefluxCore.dll");
                return;
            }

            std::lock_guard<std::mutex> lk(mu_);
            info_.status = UpdateStatus::UpdateAvailable;
            info_.latestVersion = tag;
            info_.dllUrl = dllUrl;
            info_.dllSha256 = dllSha;
            info_.exeUrl = exeUrl;
            info_.exeSha256 = exeSha;
            info_.stubUrl = stubUrl;
            info_.stubSha256 = stubSha;
            info_.offsetsUrl = offUrl;
            info_.repo = repo;
            info_.statusText = L"Update v" + Utf8ToWide(tag) + L" available on GitHub";
        }).detach();
    }

    // In-game update: downloads the release's RefluxCore.dll, verifies it (SHA-256 + version
    // stamp) and stages it for the next launch.
    void StartDownloadAsync() {
        UpdateInfo i;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (info_.status != UpdateStatus::UpdateAvailable || info_.dllUrl.empty()) return;
            info_.status = UpdateStatus::Downloading;
            info_.statusText = L"Downloading v" + Utf8ToWide(info_.latestVersion) + L"...";
            i = info_;
        }

        std::thread([this, i]() {
            const std::string& ver = i.latestVersion;
            std::string core;
            std::wstring why;
            // The core must really be the version the release claims (never an older core).
            if (!DownloadVerified(i.dllUrl, i.dllSha256, "RefluxCore", ver, core, why)) {
                SetError(L"Update: " + why);
                return;
            }
            std::wstring partPath = GetStagedCoreDllPath() + L".part";
            if (!WriteTextFile(partPath, core) ||
                !MoveFileExW(partPath.c_str(), GetStagedCoreDllPath().c_str(), MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(partPath.c_str());
                SetError(L"Could not write staged update");
                return;
            }

            if (!i.offsetsUrl.empty()) {
                std::string offJson;
                if (HttpGetToString(Utf8ToWide(i.offsetsUrl), offJson) && offJson.find("rvaRunManager") != std::string::npos) {
                    WriteTextFile(GetStagedOffsetsPath(), offJson);
                }
            }

            // Record pendingVersion so tiny version.dll stub swaps it on next launch.
            // Locked read-modify-write: only the version fields change.
            MutateConfig([&](AppConfig& cfg) {
                cfg.pendingVersion = ver;
                cfg.pendingAttempted = false;
            });

            std::lock_guard<std::mutex> lk(mu_);
            info_.status = UpdateStatus::StagedReady;
            info_.statusText = L"v" + Utf8ToWide(ver) + L" staged — applies on next game launch";
        }).detach();
    }

    // True when the release offers what the launcher update needs: RefluxMenu.exe, RefluxCore.dll
    // and version.dll, each with a SHA-256.
    static bool HasLauncherAssets(const UpdateInfo& i) {
        return !i.exeUrl.empty() && !i.exeSha256.empty() && !i.dllUrl.empty() && !i.dllSha256.empty() &&
               !i.stubUrl.empty() && !i.stubSha256.empty();
    }

    // Launcher update: downloads RefluxMenu.exe, RefluxCore.dll and version.dll from the release
    // and verifies each (SHA-256, version stamps). The exe replaces the running one, which is
    // moved (Windows allows renaming a running exe) to launcher_backup\ as the fallback. The DLLs are written to staging\launcher-update\ and handed to
    // the UI (launcherCore/launcherStub), which installs them into the game before restarting and
    // then deletes them (InstallDownloadedDlls). Any failure keeps the current version. Loose DLLs
    // left next to the exe by the old zip download are moved aside. On success: LauncherReady.
    void StartLauncherUpdateAsync(const std::wstring& exePath) {
        UpdateInfo i;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (info_.status != UpdateStatus::UpdateAvailable || !HasLauncherAssets(info_)) return;
            info_.status = UpdateStatus::LauncherUpdating;
            info_.statusText = L"Updating launcher to v" + Utf8ToWide(info_.latestVersion) + L"...";
            i = info_;
        }
        std::thread([this, i, exePath]() {
            const std::string& ver = i.latestVersion;
            std::wstring why;
            std::string exe, core, stub;
            if (!DownloadVerified(i.exeUrl, i.exeSha256, "RefluxMenu", ver, exe, why) ||
                !DownloadVerified(i.dllUrl, i.dllSha256, "RefluxCore", ver, core, why) ||
                !DownloadVerified(i.stubUrl, i.stubSha256, nullptr, ver, stub, why)) {
                SetError(L"Launcher update: " + why);
                return;
            }
            std::wstring dlDir = GetStagingDir() + L"\\launcher-update";
            EnsureDirW(dlDir);
            std::wstring dlCore = dlDir + L"\\" + CORE_DLL_NAME, dlStub = dlDir + L"\\version.dll";
            if (!WriteTextFile(dlCore, core) || !WriteTextFile(dlStub, stub)) {
                DeleteDownloadedDlls(dlCore, dlStub);
                SetError(L"Launcher update: cannot write to " + dlDir);
                return;
            }
            std::wstring newPath = exePath + L".new";
            if (!WriteTextFile(newPath, exe)) {
                DeleteDownloadedDlls(dlCore, dlStub);
                SetError(L"Launcher update: cannot write to the launcher folder");
                return;
            }
            // The running exe can be renamed but not deleted. Move it straight into the backup
            // folder (works on the same drive); otherwise park it as .old next to the exe and the
            // next start moves it there.
            std::wstring oldPath = LauncherBackupPath(std::string(APP_VERSION_A));
            if (!MoveFileExW(exePath.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                oldPath = exePath + L".old";
                if (!MoveFileExW(exePath.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING)) oldPath.clear();
            }
            if (oldPath.empty()) {
                DeleteFileW(newPath.c_str());
                DeleteDownloadedDlls(dlCore, dlStub);
                SetError(L"Launcher update: the launcher file is in use, kept the current version");
                return;
            }
            if (!MoveFileExW(newPath.c_str(), exePath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                MoveFileExW(oldPath.c_str(), exePath.c_str(), MOVEFILE_REPLACE_EXISTING);
                DeleteFileW(newPath.c_str());
                DeleteDownloadedDlls(dlCore, dlStub);
                SetError(L"Launcher update: could not place the new launcher, kept the current version");
                return;
            }
            if (oldPath != exePath + L".old") PruneLauncherBackups(oldPath);
            // Old zip layout: RefluxCore.dll + version.dll next to the exe. Only ours (a stamped
            // core older than this version) are moved aside; cleanup deletes them next start.
            std::wstring dir = exePath.substr(0, exePath.find_last_of(L"\\/"));
            std::wstring looseCore = dir + L"\\" + CORE_DLL_NAME;
            std::string looseVer = ReadEmbeddedVersion(looseCore, "RefluxCore");
            if (!looseVer.empty() && VersionIsNewer(ver, looseVer)) {
                MoveFileExW(looseCore.c_str(), (looseCore + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
                std::wstring looseStub = dir + L"\\version.dll";
                if (FileExistsW(looseStub)) MoveFileExW(looseStub.c_str(), (looseStub + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
            }
            std::lock_guard<std::mutex> lk(mu_);
            info_.status = UpdateStatus::LauncherReady;
            info_.launcherCore = dlCore;
            info_.launcherStub = dlStub;
            info_.statusText = L"Launcher updated to v" + Utf8ToWide(ver) + L": restarting...";
        }).detach();
    }

    static void DeleteDownloadedDlls(const std::wstring& core, const std::wstring& stub) {
        DeleteFileW(core.c_str());
        DeleteFileW(stub.c_str());
        RemoveDirectoryW((GetStagingDir() + L"\\launcher-update").c_str());
    }

    // %APPDATA%\RefluxMenu\launcher_backup\RefluxMenu-v<ver>.exe
    static std::wstring LauncherBackupPath(const std::string& ver) {
        return GetLauncherBackupDir() + L"\\RefluxMenu-v" + Utf8ToWide(ver.empty() ? "previous" : ver) + L".exe";
    }

    // Keeps only `keep` in the backup folder.
    static void PruneLauncherBackups(const std::wstring& keep) {
        std::wstring dir = GetLauncherBackupDir();
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((dir + L"\\RefluxMenu-v*.exe").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do {
            std::wstring p = dir + L"\\" + fd.cFileName;
            if (_wcsicmp(p.c_str(), keep.c_str()) != 0) DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    // Tidies up after a launcher self-update, in the background: the previous launcher left as .old
    // next to the exe goes to the backup folder, older backups and other leftovers are deleted. The
    // previous launcher may still be closing (its file stays locked until then), so this retries
    // for up to 20 s.
    static void CleanupLauncherUpdateLeftovers(const std::wstring& exePath) {
        std::wstring dl = GetStagingDir() + L"\\launcher-update";
        DeleteDownloadedDlls(dl + L"\\" + CORE_DLL_NAME, dl + L"\\version.dll");
        std::thread([exePath]() {
            std::wstring dir = exePath.substr(0, exePath.find_last_of(L"\\/"));
            std::wstring oldExe = exePath + L".old";
            std::wstring self = LauncherBackupPath(std::string(APP_VERSION_A));
            for (int tries = 0; tries < 40; ++tries) {
                bool pending = false;
                if (FileExistsW(oldExe)) {
                    std::wstring dest = LauncherBackupPath(ReadEmbeddedVersion(oldExe, "RefluxMenu"));
                    if (MoveFileExW(oldExe.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
                        PruneLauncherBackups(dest);
                    } else {
                        pending = true;
                    }
                }
                for (const std::wstring& n : { exePath.substr(dir.size() + 1), std::wstring(CORE_DLL_NAME), std::wstring(L"version.dll") }) {
                    for (const wchar_t* ext : { L".new", L".old" }) {
                        std::wstring p = dir + L"\\" + n + ext;
                        if (p == oldExe) continue;
                        if (FileExistsW(p) && !DeleteFileW(p.c_str())) pending = true;
                    }
                }
                if (!pending) break;
                Sleep(500);
            }
            // A backup of this very version is no fallback (left by a reinstall of the same version).
            if (FileExistsW(self)) DeleteFileW(self.c_str());
        }).detach();
    }

private:
    mutable std::mutex mu_;
    UpdateInfo info_;

    void SetError(const std::wstring& msg) {
        std::lock_guard<std::mutex> lk(mu_);
        info_.status = UpdateStatus::Error;
        info_.statusText = msg;
    }

    // Downloads a release asset and checks it is a PE file, matches GitHub's SHA-256 and (when
    // stampName is given) carries the expected version stamp.
    static bool DownloadVerified(const std::string& url, const std::string& sha, const char* stampName,
                                 const std::string& ver, std::string& out, std::wstring& why) {
        std::wstring name = Utf8ToWide(url.substr(url.find_last_of('/') + 1));
        if (!HttpGetToString(Utf8ToWide(url), out) || !LooksLikePe(out)) { why = L"download of " + name + L" failed"; return false; }
        if (sha.empty() || Sha256Hex(out) != sha) { why = L"checksum mismatch for " + name; return false; }
        if (stampName && FindEmbeddedVersion(out, stampName) != ver) { why = name + L" is not v" + Utf8ToWide(ver); return false; }
        return true;
    }

    static bool IsVersionNewer(const std::string& candidate, const std::string& current) {
        return VersionIsNewer(candidate, current);
    }

    static bool IsRepoAssetUrl(const std::string& url, const std::string& repo) {
        std::string prefix = "https://github.com/" + repo + "/releases/download/";
        return url.size() > prefix.size() && _strnicmp(url.c_str(), prefix.c_str(), prefix.size()) == 0;
    }

    // Accepts "<hex>" or "<hex>  RefluxCore.dll" (sha256sum format).
    static std::string ParseSha256(const std::string& text) {
        std::string hex;
        for (char c : text) {
            if (isxdigit(static_cast<unsigned char>(c))) {
                hex += static_cast<char>(tolower(static_cast<unsigned char>(c)));
                if (hex.size() == 64) break;
            } else if (!hex.empty()) {
                break;
            }
        }
        return hex.size() == 64 ? hex : "";
    }

    static std::string Sha256Hex(const std::string& data) {
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        unsigned char digest[32] = {};
        std::string out;
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return out;
        if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0 &&
            BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                           static_cast<ULONG>(data.size()), 0) == 0 &&
            BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
            static const char* hx = "0123456789abcdef";
            for (unsigned char b : digest) { out += hx[b >> 4]; out += hx[b & 15]; }
        }
        if (hash) BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(alg, 0);
        return out;
    }

    // Returns the asset's download URL. With shaOut, also returns its SHA-256 from the
    // "digest": "sha256:<hex>" field, which GitHub puts in the same asset object, before the URL.
    static std::string FindAssetUrl(const std::string& json, const std::string& assetName,
                                    std::string* shaOut = nullptr) {
        size_t pos = 0;
        const std::string key = "\"browser_download_url\"";
        while ((pos = json.find(key, pos)) != std::string::npos) {
            size_t keyPos = pos;
            size_t colon = json.find(':', pos + key.size());
            if (colon == std::string::npos) break;
            size_t q1 = json.find('"', colon + 1);
            if (q1 == std::string::npos) break;
            size_t q2 = json.find('"', q1 + 1);
            if (q2 == std::string::npos) break;
            std::string url = json.substr(q1 + 1, q2 - q1 - 1);
            if (url.size() >= assetName.size() &&
                url.compare(url.size() - assetName.size(), assetName.size(), assetName) == 0) {
                if (shaOut) {
                    shaOut->clear();
                    // Search back only as far as the previous asset's URL, so another asset's digest is never used.
                    size_t prevAsset = keyPos > 0 ? json.rfind(key, keyPos - 1) : std::string::npos;
                    size_t lo = prevAsset == std::string::npos ? 0 : prevAsset + key.size();
                    size_t d = keyPos > 0 ? json.rfind("\"digest\"", keyPos - 1) : std::string::npos;
                    if (d != std::string::npos && d >= lo) {
                        size_t s = json.find("sha256:", d);
                        if (s != std::string::npos && s < keyPos) *shaOut = ParseSha256(json.substr(s + 7, 64));
                    }
                }
                return url;
            }
            pos = q2 + 1;
        }
        return "";
    }

    static bool HttpGetToString(const std::wstring& url, std::string& out, DWORD* statusOut = nullptr) {
        URL_COMPONENTSW uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t host[256] = {};
        wchar_t path[1024] = {};
        uc.lpszHostName = host;
        uc.dwHostNameLength = 256;
        uc.lpszUrlPath = path;
        uc.dwUrlPathLength = 1024;
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;

        HINTERNET hSession = WinHttpOpen(L"RefluxMenu-Updater/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) return false;
        WinHttpSetTimeouts(hSession, 5000, 5000, 10000, 15000);

        HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
        if (!hConnect) { WinHttpCloseHandle(hSession); return false; }

        DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", path, nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!hReq) {
            WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
            return false;
        }

        const wchar_t* hdrs = L"Accept: application/vnd.github+json\r\n";
        bool ok = false;
        if (WinHttpSendRequest(hReq, hdrs, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(hReq, nullptr)) {
            DWORD statusCode = 0, sz = sizeof(statusCode);
            WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &sz, WINHTTP_NO_HEADER_INDEX);
            if (statusOut) *statusOut = statusCode;
            if (statusCode == 200) {
                out.clear();
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                    size_t oldSz = out.size();
                    out.resize(oldSz + avail);
                    DWORD read = 0;
                    if (!WinHttpReadData(hReq, &out[oldSz], avail, &read)) {
                        out.clear();
                        break;
                    }
                    out.resize(oldSz + read);
                    if (out.size() > 16 * 1024 * 1024) { out.clear(); break; } // 16 MB safety cap
                }
                ok = !out.empty();
            }
        }

        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return ok;
    }
};

// Offsets are updated separately from the app: a game patch moves memory offsets, which only
// needs a new offsets file, not a new release. The repo holds one file per Steam game build:
//     offsets/<steam buildid>.json   (OffsetsConfig JSON + "gameBuild" + "offsetsVersion")
// On startup the menu fetches the file for the installed build from the main branch. A newer
// offsetsVersion (or a file for a build the local offsets were not made for) replaces
// offsets_official.json. Offline or not published yet: the cached file keeps being used.
class OffsetsUpdater {
public:
    enum class Result { None = 0, Checking, Updated, Current, NotPublished, Offline, NoGameBuild, Invalid };

    // `build` is the game build the offsets must match (detected or picked by the user).
    void StartCheckAsync(const std::string& repo, const std::string& build) {
        if (repo.empty() || repo.find('/') == std::string::npos) return;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (result_ == Result::Checking) return;
            result_ = Result::Checking;
            text_ = L"Checking for offsets updates...";
        }
        std::thread([this, repo, build]() {
            FetchPublishedBuilds(repo);
            if (build.empty()) {
                Set(Result::NoGameBuild, L"Game build unknown (Steam manifest not found): offsets not checked");
                return;
            }
            std::wstring url = L"https://raw.githubusercontent.com/" + Utf8ToWide(repo) +
                               L"/main/offsets/" + Utf8ToWide(build) + L".json";
            std::string body;
            DWORD status = 0;
            if (!GitHubUpdater::HttpGetToString(url, body, &status)) {
                if (status == 404) {
                    Set(Result::NotPublished, L"No offsets published yet for game build " + Utf8ToWide(build));
                } else {
                    Set(Result::Offline, L"Offsets check failed (offline?): using saved offsets");
                }
                return;
            }
            OffsetsConfig remote;
            remote.gameBuild.clear();
            if (!ParseOffsetsJson(body, remote) || remote.gameBuild != build) {
                Set(Result::Invalid, L"Published offsets file for build " + Utf8ToWide(build) + L" is invalid");
                return;
            }
            OffsetsConfig cached;
            if (!LoadOffsetsForBuild(build, cached) || cached.offsetsVersion < remote.offsetsVersion) {
                CacheOffsetsForBuild(remote);
            }
            OffsetsConfig local = LoadOffsetsFromFile(GetOfficialOffsetsPath(), true);
            if (local.gameBuild == build && local.offsetsVersion >= remote.offsetsVersion) {
                Set(Result::Current, L"Offsets v" + std::to_wstring(local.offsetsVersion) +
                                     L" for game build " + Utf8ToWide(build) + L" (latest)");
                return;
            }
            std::wstring part = GetOfficialOffsetsPath() + L".part";
            if (!SaveOffsetsConfig(remote, part) ||
                !MoveFileExW(part.c_str(), GetOfficialOffsetsPath().c_str(), MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(part.c_str());
                Set(Result::Invalid, L"Could not save downloaded offsets");
                return;
            }
            Set(Result::Updated, L"Offsets updated to v" + std::to_wstring(remote.offsetsVersion) +
                                 L" for game build " + Utf8ToWide(build));
        }).detach();
    }

    std::wstring StatusText() const {
        std::lock_guard<std::mutex> lk(mu_);
        return text_;
    }

    // True once after new offsets were written (the UI reloads them and shows a toast).
    bool TakeFreshUpdate() {
        std::lock_guard<std::mutex> lk(mu_);
        bool fresh = fresh_;
        fresh_ = false;
        return fresh;
    }

    Result GetResult() const {
        std::lock_guard<std::mutex> lk(mu_);
        return result_;
    }

    // Game builds that have an offsets file in the repo (empty until fetched / when offline).
    std::vector<std::string> PublishedBuilds() const {
        std::lock_guard<std::mutex> lk(mu_);
        return published_;
    }

private:
    mutable std::mutex mu_;
    Result result_ = Result::None;
    std::wstring text_;
    bool fresh_ = false;
    std::vector<std::string> published_;

    // Lists offsets/<build>.json in the repo (GitHub contents API).
    void FetchPublishedBuilds(const std::string& repo) {
        std::string body;
        if (!GitHubUpdater::HttpGetToString(L"https://api.github.com/repos/" + Utf8ToWide(repo) +
                                            L"/contents/offsets", body)) return;
        std::vector<std::string> builds;
        for (const auto& name : VdfValues(body, "name")) {
            if (name.size() > 5 && name.compare(name.size() - 5, 5, ".json") == 0) {
                std::string b = name.substr(0, name.size() - 5);
                if (IsBuildId(b)) builds.push_back(b);
            }
        }
        std::lock_guard<std::mutex> lk(mu_);
        published_ = builds;
    }

    void Set(Result r, const std::wstring& t) {
        std::lock_guard<std::mutex> lk(mu_);
        result_ = r;
        text_ = t;
        if (r == Result::Updated) fresh_ = true;
    }
};

} // namespace bb
