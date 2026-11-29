#include "updater.h"
#include "common.h"
#include "lang.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <thread>
#include <vector>

#ifndef PR_VERSION_W
#define PR_VERSION_W L"0.0.0"
#endif

namespace updater {
namespace {

constexpr wchar_t kLatestApi[] = L"https://api.github.com/repos/producer-dk/PluginRack/releases/latest";

// Public half of the update signing key (scripts/sign-update.sh): uncompressed P-256 point X || Y.
constexpr unsigned char kPublicKey[64] = {
    0xcf, 0xee, 0xb6, 0xe8, 0x23, 0x49, 0x01, 0x80, 0x9d, 0xe0, 0x83, 0x1d, 0x93, 0x56, 0x46, 0xe9,
    0x0b, 0xd1, 0x78, 0x4d, 0x4f, 0xb0, 0x5d, 0x2e, 0xb0, 0xc1, 0xed, 0xc2, 0x34, 0x96, 0x6f, 0x09,
    0xbc, 0xa8, 0x52, 0xcc, 0xbc, 0xf6, 0x89, 0x7f, 0x93, 0x6a, 0x36, 0x3f, 0xb5, 0xba, 0x5f, 0xd0,
    0x19, 0x64, 0xc2, 0x8d, 0x41, 0x2e, 0x3e, 0x84, 0xd8, 0x7f, 0x62, 0x85, 0x10, 0x4e, 0x8d, 0x41,
};

std::wstring env(const wchar_t *name) {
    wchar_t b[1024];
    DWORD n = GetEnvironmentVariableW(name, b, 1024);
    return n && n < 1024 ? std::wstring(b, n) : std::wstring();
}

/// GET `url` (http or https, redirects followed). The body goes to `sink`; `progress` gets (done, total or 0).
bool httpGet(const std::wstring &url, const std::function<bool(const char *, DWORD)> &sink,
             const std::function<void(uint64_t, uint64_t)> &progress, std::wstring &error) {
    URL_COMPONENTS u{sizeof u};
    wchar_t host[256] = {0}, path[2048] = {0};
    u.lpszHostName = host;
    u.dwHostNameLength = 256;
    u.lpszUrlPath = path;
    u.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u)) { error = tr(L"Bad address", L"주소가 잘못됐어요"); return false; }
    std::wstring agent = L"dk-PLUG-IN-RACK/" + currentVersion() + L" (Windows)";
    HINTERNET s = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { error = tr(L"No network", L"네트워크에 연결할 수 없어요"); return false; }
    WinHttpSetTimeouts(s, 10000, 10000, 15000, 30000);
    bool ok = false;
    HINTERNET c = WinHttpConnect(s, host, u.nPort, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (r) {
        const wchar_t *hdr = L"Accept: application/vnd.github+json, application/octet-stream\r\n";
        if (WinHttpSendRequest(r, hdr, (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr)) {
            DWORD status = 0, len = sizeof status;
            WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                wchar_t cl[32] = {0};
                DWORD cll = sizeof cl;
                uint64_t total = WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH, WINHTTP_HEADER_NAME_BY_INDEX, cl, &cll, WINHTTP_NO_HEADER_INDEX)
                                     ? _wcstoui64(cl, nullptr, 10) : 0;
                uint64_t done = 0;
                std::vector<char> buf(64 * 1024);
                ok = true;
                for (;;) {
                    DWORD got = 0;
                    if (!WinHttpReadData(r, buf.data(), (DWORD)buf.size(), &got)) { ok = false; error = tr(L"Download interrupted", L"받는 중에 끊겼어요"); break; }
                    if (!got) break;
                    if (!sink(buf.data(), got)) { ok = false; error = tr(L"Could not save the download", L"받은 파일을 저장하지 못했어요"); break; }
                    done += got;
                    if (progress) progress(done, total);
                }
            } else {
                error = tr(L"Server answered ", L"서버 응답 ") + std::to_wstring(status);
            }
        } else {
            error = tr(L"Could not reach the update server", L"업데이트 서버에 연결하지 못했어요");
        }
    } else {
        error = tr(L"Could not reach the update server", L"업데이트 서버에 연결하지 못했어요");
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return ok;
}

/// Every string value of `"key":"..."` in a JSON text (no unescaping beyond \/ ; GitHub's values here are plain).
std::vector<std::string> jsonStrings(const std::string &j, const std::string &key) {
    std::vector<std::string> out;
    std::string pat = "\"" + key + "\"";
    for (size_t p = j.find(pat); p != std::string::npos; p = j.find(pat, p + 1)) {
        size_t q = p + pat.size();
        while (q < j.size() && (j[q] == ' ' || j[q] == ':' || j[q] == '\n' || j[q] == '\r' || j[q] == '\t')) q++;
        if (q >= j.size() || j[q] != '"') continue;
        std::string v;
        for (q++; q < j.size() && j[q] != '"'; q++) {
            if (j[q] == '\\' && q + 1 < j.size()) q++;
            v += j[q];
        }
        out.push_back(v);
    }
    return out;
}

bool endsWith(const std::string &s, const std::string &t) { return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0; }

bool verifySignature(const std::string &data, const std::string &sig) {
    if (sig.size() != 64) return false;
    BCRYPT_ALG_HANDLE hashAlg = nullptr, ecAlg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;
    unsigned char digest[32];
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&hashAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptHash(hashAlg, nullptr, 0, (PUCHAR)data.data(), (ULONG)data.size(), digest, sizeof digest) == 0 &&
        BCryptOpenAlgorithmProvider(&ecAlg, BCRYPT_ECDSA_P256_ALGORITHM, nullptr, 0) == 0) {
        std::vector<unsigned char> blob(sizeof(BCRYPT_ECCKEY_BLOB) + 64);
        auto *h = (BCRYPT_ECCKEY_BLOB *)blob.data();
        h->dwMagic = BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
        h->cbKey = 32;
        memcpy(blob.data() + sizeof(BCRYPT_ECCKEY_BLOB), kPublicKey, 64);
        if (BCryptImportKeyPair(ecAlg, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, blob.data(), (ULONG)blob.size(), 0) == 0)
            ok = BCryptVerifySignature(key, nullptr, digest, sizeof digest, (PUCHAR)sig.data(), 64, 0) == 0;
    }
    if (key) BCryptDestroyKey(key);
    if (ecAlg) BCryptCloseAlgorithmProvider(ecAlg, 0);
    if (hashAlg) BCryptCloseAlgorithmProvider(hashAlg, 0);
    return ok;
}

bool fetchLatest(Release &out) {
    std::wstring url = env(L"PR_UPDATE_FEED");
    if (url.empty()) url = kLatestApi;
    std::string body, err8;
    std::wstring err;
    auto sink = [&](const char *d, DWORD n) { if (body.size() + n > 4 * 1024 * 1024) return false; body.append(d, n); return true; };
    if (!httpGet(url, sink, nullptr, err)) { logf("update check failed: %s", narrow(err).c_str()); return false; }
    auto tags = jsonStrings(body, "tag_name");
    if (tags.empty()) return false;
    std::string ver = tags[0];
    if (!ver.empty() && (ver[0] == 'v' || ver[0] == 'V')) ver = ver.substr(1);
    out.version = widen(ver);
    auto pages = jsonStrings(body, "html_url");
    out.page = pages.empty() ? L"https://github.com/producer-dk/PluginRack/releases/latest" : widen(pages[0]);
    std::string setup = "-" + ver + "-windows-setup.exe";
    for (auto &a : jsonStrings(body, "browser_download_url")) {
        if (endsWith(a, setup)) out.setupUrl = widen(a);
        else if (endsWith(a, setup + ".sig")) out.sigUrl = widen(a);
    }
    if (out.setupUrl.empty() || out.sigUrl.empty()) out.sigUrl.clear();
    return true;
}

} // namespace

std::wstring currentVersion() {
    std::wstring v = env(L"PR_UPDATE_CURRENT");
    return v.empty() ? PR_VERSION_W : v;
}

bool newer(const std::wstring &a, const std::wstring &b) {
    int x[3] = {0}, y[3] = {0};
    swscanf(a.c_str(), L"%d.%d.%d", &x[0], &x[1], &x[2]);
    swscanf(b.c_str(), L"%d.%d.%d", &y[0], &y[1], &y[2]);
    for (int i = 0; i < 3; i++)
        if (x[i] != y[i]) return x[i] > y[i];
    return false;
}

bool installedCopy() {
    wchar_t dir[MAX_PATH] = {0};
    DWORD size = sizeof dir;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\PluginRack", L"InstallDir", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, dir, &size) != ERROR_SUCCESS)
        return false;
    std::wstring a = dir, b = exeDir();
    while (!a.empty() && (a.back() == L'\\' || a.back() == L'/')) a.pop_back();
    while (!b.empty() && (b.back() == L'\\' || b.back() == L'/')) b.pop_back();
    wchar_t la[MAX_PATH] = {0}, lb[MAX_PATH] = {0};
    if (GetLongPathNameW(a.c_str(), la, MAX_PATH)) a = la;
    if (GetLongPathNameW(b.c_str(), lb, MAX_PATH)) b = lb;
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

void checkAsync(HWND hwnd, UINT msg) {
    std::thread([hwnd, msg] {
        Release r;
        if (!fetchLatest(r)) return;
        logf("update check: latest %s, running %s", narrow(r.version).c_str(), narrow(currentVersion()).c_str());
        if (!newer(r.version, currentVersion())) return;
        auto *p = new Release(r);
        if (!PostMessageW(hwnd, msg, 0, (LPARAM)p)) delete p;
    }).detach();
}

void downloadAsync(HWND hwnd, UINT msg, const Release &rel) {
    std::thread([hwnd, msg, rel] {
        auto fail = [&](const std::wstring &e) {
            logf("update download failed: %s", narrow(e).c_str());
            auto *s = new std::wstring(e);
            if (!PostMessageW(hwnd, msg, kFailed, (LPARAM)s)) delete s;
        };
        if (rel.setupUrl.empty() || rel.sigUrl.empty()) return fail(tr(L"This release has no signed Windows installer.", L"이 릴리스에는 서명된 Windows 설치 파일이 없어요."));
        std::string sig, data, err8;
        std::wstring err;
        if (!httpGet(rel.sigUrl, [&](const char *d, DWORD n) { sig.append(d, n); return sig.size() <= 1024; }, nullptr, err))
            return fail(tr(L"Could not download the signature: ", L"서명 파일을 받지 못했어요: ") + err);
        int last = -1;
        auto progress = [&](uint64_t done, uint64_t total) {
            int pct = total ? (int)(done * 100 / total) : 0;
            if (pct != last) { last = pct; PostMessageW(hwnd, msg, (WPARAM)std::min(pct, 100), 0); }
        };
        if (!httpGet(rel.setupUrl, [&](const char *d, DWORD n) { if (data.size() + n > 300u * 1024 * 1024) return false; data.append(d, n); return true; }, progress, err))
            return fail(tr(L"Download failed: ", L"받기에 실패했어요: ") + err);
        if (!verifySignature(data, sig)) return fail(tr(L"The downloaded installer failed the signature check, so it was not run.", L"받은 설치 파일이 서명 확인을 통과하지 못해서 실행하지 않았어요."));
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        std::wstring dir = std::wstring(tmp) + L"PluginRackUpdate";
        CreateDirectoryW(dir.c_str(), nullptr);
        std::wstring path = dir + L"\\dk-plug-in-rack-" + rel.version + L"-windows-setup.exe";
        HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DWORD wrote = 0;
        bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, data.data(), (DWORD)data.size(), &wrote, nullptr) && wrote == data.size();
        if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        if (!ok) return fail(tr(L"Could not save the installer to ", L"설치 파일을 저장하지 못했어요: ") + path);
        logf("update downloaded and verified: %s", narrow(path).c_str());
        auto *p = new std::wstring(path);
        if (!PostMessageW(hwnd, msg, kDownloaded, (LPARAM)p)) delete p;
    }).detach();
}

bool runInstaller(HWND owner, const std::wstring &path, std::wstring &error) {
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.fMask = SEE_MASK_NOASYNC;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = path.c_str();
    sei.lpParameters = L"/S /RELAUNCH";
    sei.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&sei)) return true;
    DWORD e = GetLastError();
    error = e == ERROR_CANCELLED ? L"" : tr(L"Could not start the installer (error ", L"설치 프로그램을 시작하지 못했어요 (오류 ") + std::to_wstring(e) + L").";
    return false;
}

} // namespace updater
