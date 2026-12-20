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
    LauncherUpdating,   // launcher mode: downloading + swapping RefluxMenu.exe (it carries both DLLs)
    LauncherReady       // launcher files replaced: restart the launcher
};

struct UpdateInfo {
    UpdateStatus status = UpdateStatus::Idle;
    std::string latestVersion;
    std::string dllUrl;
    std::string dllSha256;   // expected hash, from the asset's "digest" field in the release JSON
    std::string exeUrl, exeSha256;    // RefluxMenu.exe: the one file both updaters use (DLLs inside)
    std::string stubUrl, stubSha256;  // loose version.dll, still published for 1.0.x updaters
    std::string offsetsUrl;
    std::string repo;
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
            if ((!exeUrl.empty() && !IsRepoAssetUrl(exeUrl, repo)) || (!stubUrl.empty() && !IsRepoAssetUrl(stubUrl, repo))) {
                exeUrl.clear();
                stubUrl.clear();
            }
            // GitHub computes a SHA-256 for every release asset and lists it as "digest". An asset
            // without one, or not attached to this repo's own releases, is never used.
            if (exeSha.empty() || exeUrl.empty()) { exeUrl.clear(); exeSha.clear(); }
            if (dllSha.empty() || (!dllUrl.empty() && !IsRepoAssetUrl(dllUrl, repo))) { dllUrl.clear(); dllSha.clear(); }
            if (!offUrl.empty() && !IsRepoAssetUrl(offUrl, repo)) offUrl.clear();
            // RefluxMenu.exe carries both DLLs; the loose RefluxCore.dll is only a fallback.
            if (exeUrl.empty() && dllUrl.empty()) {
                SetError(L"Release v" + Utf8ToWide(tag) + L" has no verifiable RefluxMenu.exe or RefluxCore.dll");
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

    // In-game update: takes RefluxCore.dll out of the release's RefluxMenu.exe (or, for releases
    // without one, the loose RefluxCore.dll), verifies it, and stages it for the next launch.
    void StartDownloadAsync() {
        UpdateInfo i;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (info_.status != UpdateStatus::UpdateAvailable || (info_.exeUrl.empty() && info_.dllUrl.empty())) return;
            info_.status = UpdateStatus::Downloading;
            info_.statusText = L"Downloading v" + Utf8ToWide(info_.latestVersion) + L"...";
            i = info_;
        }

        std::thread([this, i]() {
            const std::string& ver = i.latestVersion;
            std::string core;
            std::wstring why;
            if (!i.exeUrl.empty()) {
                std::string exe;
                if (!DownloadVerified(i.exeUrl, i.exeSha256, "RefluxMenu", ver, exe, why)) { SetError(L"Update: " + why); return; }
                if (!CoreFromExeBytes(exe, core)) { SetError(L"Update: RefluxMenu.exe has no usable RefluxCore.dll inside"); return; }
            } else if (!DownloadVerified(i.dllUrl, i.dllSha256, nullptr, ver, core, why)) {
                SetError(L"Update: " + why);
                return;
            }
            // The core must really be the version the release claims (never an older core).
            if (!LooksLikePe(core) || FindEmbeddedVersion(core, "RefluxCore") != ver) {
                SetError(L"Downloaded RefluxCore.dll is not v" + Utf8ToWide(ver) + L": update rejected");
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

    // True when the release offers what the launcher needs to replace itself: RefluxMenu.exe
    // with a SHA-256 (both DLLs are inside it).
    static bool HasLauncherAssets(const UpdateInfo& i) {
        return !i.exeUrl.empty() && !i.exeSha256.empty();
    }

    // Launcher self-update: downloads RefluxMenu.exe, verifies its SHA-256, its version stamp and
    // the two DLLs inside it, then swaps it in (the running exe is renamed to .old, which Windows
    // allows). Any failure keeps the current exe. Loose DLLs left next to the exe by the old zip
    // download are moved aside: the new exe doesn't use them. On success: LauncherReady.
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
            std::string bytes;
            if (!DownloadVerified(i.exeUrl, i.exeSha256, "RefluxMenu", ver, bytes, why)) {
                SetError(L"Launcher update: " + why);
                return;
            }
            std::wstring newPath = exePath + L".new";
            if (!WriteTextFile(newPath, bytes)) {
                SetError(L"Launcher update: cannot write to the launcher folder");
                return;
            }
            std::string core, stub;
            bool payloadOk = LoadRcDataFromFile(newPath, IDR_EMBEDDED_CORE, core) &&
                             LoadRcDataFromFile(newPath, IDR_EMBEDDED_STUB, stub) &&
                             LooksLikePe(core) && LooksLikePe(stub) &&
                             FindEmbeddedVersion(core, "RefluxCore") == ver;
            if (!payloadOk) {
                DeleteFileW(newPath.c_str());
                SetError(L"Launcher update: the new RefluxMenu.exe is incomplete, kept the current version");
                return;
            }
            std::wstring oldPath = exePath + L".old";
            if (!MoveFileExW(exePath.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(newPath.c_str());
                SetError(L"Launcher update: the launcher file is in use, kept the current version");
                return;
            }
            if (!MoveFileExW(newPath.c_str(), exePath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                MoveFileExW(oldPath.c_str(), exePath.c_str(), MOVEFILE_REPLACE_EXISTING);
                DeleteFileW(newPath.c_str());
                SetError(L"Launcher update: could not place the new launcher, kept the current version");
                return;
            }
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
            info_.statusText = L"Launcher updated to v" + Utf8ToWide(ver) + L": restarting...";
        }).detach();
    }

    // Removes the files a previous launcher self-update renamed aside.
    static void CleanupLauncherUpdateLeftovers(const std::wstring& exePath) {
        std::wstring dir = exePath.substr(0, exePath.find_last_of(L"\\/"));
        for (const std::wstring& n : { exePath.substr(dir.size() + 1), std::wstring(CORE_DLL_NAME), std::wstring(L"version.dll") }) {
            DeleteFileW((dir + L"\\" + n + L".old").c_str());
            DeleteFileW((dir + L"\\" + n + L".new").c_str());
        }
    }

    // RefluxCore.dll out of a downloaded RefluxMenu.exe (written to a temp file and read as data).
    static bool CoreFromExeBytes(const std::string& exe, std::string& core) {
        std::wstring tmp = GetStagingDir() + L"\\RefluxMenu.exe.download";
        bool ok = WriteTextFile(tmp, exe) && LoadRcDataFromFile(tmp, IDR_EMBEDDED_CORE, core);
        DeleteFileW(tmp.c_str());
        return ok;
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
