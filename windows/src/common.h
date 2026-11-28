// Small Windows helpers shared by PluginRack.exe and vst3scan.exe.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

std::wstring widen(const std::string &utf8);
std::string narrow(const std::wstring &w);
/// Returns s unchanged if it is valid UTF-8, else converts it from the system code page (Windows error text).
std::string toUtf8(const std::string &s);

/// %APPDATA%\PluginRack (created on first use).
std::wstring appDataDir();
/// Folder that holds PluginRack.exe.
std::wstring exeDir();

std::string b64encode(const void *data, size_t len);
std::vector<unsigned char> b64decode(const std::string &s);

/// Appends a line to the log (exeDir\PluginRack.log when exeDir\debug.flag exists, else %APPDATA%\PluginRack\log.txt).
void logf(const char *fmt, ...);

std::vector<std::string> split(const std::string &s, char sep);
std::string oneLine(std::string s); // tabs/newlines -> spaces (for tab-separated files)

bool readFile(const std::wstring &path, std::string &out);
/// Writes via a temp file + rename so a crash never leaves a half-written file.
bool writeFileAtomic(const std::wstring &path, const std::string &data);

/// Parses `[{"k":"v",...},...]` (string values only), which is what vst3_scan_module returns.
using FlatObj = std::map<std::string, std::string>;
std::vector<FlatObj> parseFlatJsonArray(const std::string &json);

uint64_t fileWriteTime(const std::wstring &path); // 0 if missing
bool isDirectory(const std::wstring &path);
