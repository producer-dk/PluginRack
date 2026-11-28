#include "common.h"

#include <shlobj.h>
#include <cstdarg>
#include <cstdio>
#include <mutex>

std::wstring widen(const std::string &s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(const std::wstring &w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::string toUtf8(const std::string &s) {
    if (s.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0) > 0) return s;
    int n = MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_ACP, 0, s.data(), (int)s.size(), w.data(), n);
    return narrow(w);
}

std::wstring appDataDir() {
    static std::wstring dir = [] {
        PWSTR p = nullptr;
        std::wstring d;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) d = p;
        CoTaskMemFree(p);
        d += L"\\PluginRack";
        CreateDirectoryW(d.c_str(), nullptr);
        return d;
    }();
    return dir;
}

std::wstring exeDir() {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof buf / sizeof buf[0]));
    std::wstring p(buf, n);
    auto slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : p.substr(0, slash);
}

static const char *kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string b64encode(const void *data, size_t len) {
    auto *d = (const unsigned char *)data;
    std::string o;
    o.reserve((len + 2) / 3 * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = d[i] << 16 | (i + 1 < len ? d[i + 1] << 8 : 0) | (i + 2 < len ? d[i + 2] : 0);
        o += kB64[v >> 18 & 63];
        o += kB64[v >> 12 & 63];
        o += i + 1 < len ? kB64[v >> 6 & 63] : '=';
        o += i + 2 < len ? kB64[v & 63] : '=';
    }
    return o;
}

std::vector<unsigned char> b64decode(const std::string &s) {
    int map[256];
    for (int &m : map) m = -1;
    for (int i = 0; i < 64; ++i) map[(unsigned char)kB64[i]] = i;
    std::vector<unsigned char> o;
    uint32_t acc = 0;
    int bits = 0;
    for (unsigned char c : s) {
        if (map[c] < 0) continue;
        acc = acc << 6 | map[c];
        bits += 6;
        if (bits >= 8) { bits -= 8; o.push_back((unsigned char)(acc >> bits & 0xFF)); }
    }
    return o;
}

void logf(const char *fmt, ...) {
    static std::mutex m;
    static std::wstring path = [] {
        std::wstring flag = exeDir() + L"\\debug.flag";
        if (GetFileAttributesW(flag.c_str()) != INVALID_FILE_ATTRIBUTES) return exeDir() + L"\\PluginRack.log";
        return appDataDir() + L"\\log.txt";
    }();
    char line[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    SYSTEMTIME t;
    GetLocalTime(&t);
    char stamp[64];
    snprintf(stamp, sizeof stamp, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    std::lock_guard<std::mutex> g(m);
    OutputDebugStringA(line);
    if (FILE *f = _wfopen(path.c_str(), L"ab")) {
        fputs(stamp, f);
        fputs(line, f);
        fputs("\r\n", f);
        fclose(f);
    }
}

std::vector<std::string> split(const std::string &s, char sep) {
    std::vector<std::string> out;
    size_t a = 0;
    for (;;) {
        size_t b = s.find(sep, a);
        out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return out;
}

std::string oneLine(std::string s) {
    for (char &c : s)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

bool readFile(const std::wstring &path, std::string &out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    GetFileSizeEx(h, &size);
    out.resize((size_t)size.QuadPart);
    DWORD got = 0;
    bool ok = out.empty() || ReadFile(h, out.data(), (DWORD)out.size(), &got, nullptr);
    CloseHandle(h);
    out.resize(got);
    return ok;
}

bool writeFileAtomic(const std::wstring &path, const std::string &data) {
    std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &wrote, nullptr) && wrote == data.size();
    FlushFileBuffers(h);
    CloseHandle(h);
    return ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

std::vector<FlatObj> parseFlatJsonArray(const std::string &j) {
    std::vector<FlatObj> out;
    size_t i = 0, n = j.size();
    auto skipWs = [&] { while (i < n && isspace((unsigned char)j[i])) ++i; };
    auto readStr = [&](std::string &s) -> bool {
        skipWs();
        if (i >= n || j[i] != '"') return false;
        ++i;
        while (i < n && j[i] != '"') {
            char c = j[i++];
            if (c == '\\' && i < n) {
                char e = j[i++];
                switch (e) {
                    case 'n': s += '\n'; break;
                    case 't': s += '\t'; break;
                    case 'u': {
                        if (i + 4 > n) return false;
                        unsigned v = strtoul(j.substr(i, 4).c_str(), nullptr, 16);
                        i += 4;
                        if (v < 0x80) s += (char)v;
                        else if (v < 0x800) { s += (char)(0xC0 | v >> 6); s += (char)(0x80 | (v & 63)); }
                        else { s += (char)(0xE0 | v >> 12); s += (char)(0x80 | (v >> 6 & 63)); s += (char)(0x80 | (v & 63)); }
                        break;
                    }
                    default: s += e;
                }
            } else s += c;
        }
        if (i >= n) return false;
        ++i;
        return true;
    };
    skipWs();
    if (i >= n || j[i] != '[') return out;
    ++i;
    for (;;) {
        skipWs();
        if (i >= n || j[i] == ']') break;
        if (j[i] == ',') { ++i; continue; }
        if (j[i] != '{') break;
        ++i;
        FlatObj o;
        for (;;) {
            skipWs();
            if (i < n && j[i] == '}') { ++i; break; }
            if (i < n && j[i] == ',') { ++i; continue; }
            std::string k, v;
            if (!readStr(k)) return out;
            skipWs();
            if (i >= n || j[i] != ':') return out;
            ++i;
            if (!readStr(v)) return out;
            o[k] = v;
        }
        out.push_back(std::move(o));
    }
    return out;
}

uint64_t fileWriteTime(const std::wstring &path) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return 0;
    return (uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime;
}

bool isDirectory(const std::wstring &path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
