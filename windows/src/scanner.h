// Finds VST3 bundles and lists their effect classes, scanning each bundle in vst3scan.exe (cached by file time).
#pragma once
#include "common.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct PluginInfo {
    std::string path, cid, name, vendor, sub;
};

class Scanner {
public:
    /// Loads the cache (instant). Call once at startup on the UI thread.
    void loadCache();
    /// Background scan; posts `msg` to `hwnd` with wParam = done, lParam = total while running,
    /// and wParam = (WPARAM)-1 when finished. `force` ignores the cache.
    void start(HWND hwnd, UINT msg, bool force);
    bool scanning() const { return scanning_.load(); }

    /// Current plugin list (UI thread; refreshed when a scan finishes).
    std::vector<PluginInfo> plugins;
    /// UI thread, after the finish message.
    void takeResults();
    std::vector<std::string> failed; // bundles that could not be scanned (last scan)

    ~Scanner() { if (worker_.joinable()) worker_.join(); }

private:
    struct Entry {
        std::string path;
        uint64_t mtime = 0;
        bool ok = false;
        std::vector<PluginInfo> classes;
    };
    std::vector<Entry> cache_; // UI thread
    std::mutex m_;
    std::vector<Entry> result_;
    std::atomic<bool> scanning_{false};
    std::thread worker_;
    void saveCache();
    void rebuildList();
};

std::vector<std::wstring> vst3SearchFolders();
