#include "scanner.h"

#include <shlobj.h>
#include <algorithm>
#include <map>

namespace {

std::wstring lower(std::wstring s) {
    for (auto &c : s) c = (wchar_t)towlower(c);
    return s;
}

bool endsWithVst3(const std::wstring &name) {
    auto l = lower(name);
    return l.size() > 5 && l.compare(l.size() - 5, 5, L".vst3") == 0;
}

void findBundles(const std::wstring &dir, std::vector<std::wstring> &out, int depth = 0) {
    if (depth > 6) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        std::wstring full = dir + L"\\" + n;
        if (endsWithVst3(n)) out.push_back(full); // a bundle folder or a legacy single-file module
        else if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) findBundles(full, out, depth + 1);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

/// The file whose time tells us the plugin changed: the DLL inside a bundle, or the module itself.
uint64_t bundleTime(const std::wstring &path) {
    if (isDirectory(path)) {
        auto slash = path.find_last_of(L"\\/");
        std::wstring name = path.substr(slash + 1);
        uint64_t t = fileWriteTime(path + L"\\Contents\\x86_64-win\\" + name);
        return t ? t : fileWriteTime(path);
    }
    return fileWriteTime(path);
}

/// Runs vst3scan.exe on one bundle. Reads the pipe on its own thread so a chatty plugin can't fill it and hang.
bool scanOne(const std::wstring &bundle, std::vector<PluginInfo> &out, std::string &err) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) { err = "pipe"; return false; }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exeDir() + L"\\vst3scan.exe\" \"" + bundle + L"\"";
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (!ok) { CloseHandle(rd); err = "cannot start vst3scan.exe"; return false; }
    std::string text;
    std::thread reader([&] {
        char buf[8192];
        DWORD got = 0;
        while (ReadFile(rd, buf, sizeof buf, &got, nullptr) && got > 0) text.append(buf, got);
    });
    if (WaitForSingleObject(pi.hProcess, 90000) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 3);
        err = "timeout";
    }
    WaitForSingleObject(pi.hProcess, 5000);
    reader.join();
    CloseHandle(rd);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    auto j = text.rfind("@@PRJSON@@\n");
    if (j == std::string::npos) {
        auto e = text.rfind("@@PRERR@@\n");
        if (err.empty()) err = e != std::string::npos ? oneLine(toUtf8(text.substr(e + 10))) : "scanner crashed";
        return false;
    }
    for (auto &o : parseFlatJsonArray(text.substr(j + 11)))
        out.push_back({narrow(bundle), o["cid"], o["name"], o["vendor"], o["subCategories"]});
    return true;
}

} // namespace

std::vector<std::wstring> vst3SearchFolders() {
    std::vector<std::wstring> dirs;
    for (auto id : {FOLDERID_ProgramFilesCommon, FOLDERID_UserProgramFilesCommon}) {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) dirs.push_back(std::wstring(p) + L"\\VST3");
        CoTaskMemFree(p);
    }
    std::wstring portable = exeDir() + L"\\VST3"; // plugins kept next to PluginRack.exe (portable use, tests)
    if (isDirectory(portable)) dirs.push_back(portable);
    return dirs;
}

void Scanner::loadCache() {
    std::string text;
    cache_.clear();
    if (readFile(appDataDir() + L"\\vst3cache.txt", text)) {
        for (auto &line : split(text, '\n')) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto f = split(line, '\t');
            if (f[0] == "B" && f.size() >= 4) {
                Entry e;
                e.path = f[1];
                e.mtime = strtoull(f[2].c_str(), nullptr, 10);
                e.ok = f[3] == "1";
                cache_.push_back(e);
            } else if (f[0] == "C" && f.size() >= 5 && !cache_.empty()) {
                cache_.back().classes.push_back({cache_.back().path, f[1], f[2], f[3], f[4]});
            }
        }
    }
    rebuildList();
}

void Scanner::saveCache() {
    std::string s;
    for (auto &e : cache_) {
        s += "B\t" + oneLine(e.path) + "\t" + std::to_string(e.mtime) + "\t" + (e.ok ? "1" : "0") + "\n";
        for (auto &c : e.classes) s += "C\t" + oneLine(c.cid) + "\t" + oneLine(c.name) + "\t" + oneLine(c.vendor) + "\t" + oneLine(c.sub) + "\n";
    }
    writeFileAtomic(appDataDir() + L"\\vst3cache.txt", s);
}

void Scanner::rebuildList() {
    plugins.clear();
    failed.clear();
    for (auto &e : cache_) {
        if (!e.ok) failed.push_back(e.path);
        for (auto &c : e.classes) plugins.push_back(c);
    }
    std::sort(plugins.begin(), plugins.end(), [](const PluginInfo &a, const PluginInfo &b) {
        return _stricmp(a.name.c_str(), b.name.c_str()) < 0;
    });
}

void Scanner::start(HWND hwnd, UINT msg, bool force) {
    if (scanning_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    std::map<std::string, Entry> known;
    if (!force)
        for (auto &e : cache_) known[e.path] = e;
    worker_ = std::thread([this, hwnd, msg, known] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        std::vector<std::wstring> bundles;
        for (auto &d : vst3SearchFolders()) findBundles(d, bundles);
        std::vector<Entry> entries(bundles.size());
        std::atomic<size_t> next{0}, done{0};
        auto work = [&] {
            for (size_t i; (i = next.fetch_add(1)) < bundles.size();) {
                Entry &e = entries[i];
                e.path = narrow(bundles[i]);
                e.mtime = bundleTime(bundles[i]);
                auto k = known.find(e.path);
                if (k != known.end() && k->second.mtime == e.mtime && k->second.ok) {
                    e = k->second;
                } else {
                    std::string err;
                    e.ok = scanOne(bundles[i], e.classes, err);
                    logf("scan %s: %s", e.path.c_str(), e.ok ? "ok" : err.c_str());
                }
                PostMessageW(hwnd, msg, ++done, (LPARAM)bundles.size());
            }
        };
        std::vector<std::thread> pool;
        for (int t = 0; t < 4; ++t) pool.emplace_back(work);
        for (auto &t : pool) t.join();
        {
            std::lock_guard<std::mutex> g(m_);
            result_ = std::move(entries);
        }
        scanning_ = false;
        PostMessageW(hwnd, msg, (WPARAM)-1, 0);
        CoUninitialize();
    });
}

void Scanner::takeResults() {
    {
        std::lock_guard<std::mutex> g(m_);
        if (result_.empty() && cache_.empty()) return;
        cache_ = std::move(result_);
        result_.clear();
    }
    saveCache();
    rebuildList();
}
