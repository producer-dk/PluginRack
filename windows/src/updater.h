// Update check and install for the Windows app.
//
// Check: GET the latest GitHub release (once at start and then daily) and compare its tag with this build's version.
// Install (installed copies only): download the release's setup.exe and its .sig, verify the ECDSA P-256 signature
// against the public key built into the app, then run the installer silently (/S /RELAUNCH, one UAC prompt) and
// quit; the installer closes nothing else, replaces the files and starts the app again.
// Portable (zip) copies only get a link to the release page.
//
// Test hooks: PR_UPDATE_FEED=<url of a release JSON> replaces the GitHub API URL, PR_UPDATE_CURRENT=<x.y.z>
// pretends to be another version.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>

namespace updater {

struct Release {
    std::wstring version;  // "1.1.4"
    std::wstring page;     // release page
    std::wstring setupUrl; // ...-windows-setup.exe (empty if the release has none)
    std::wstring sigUrl;   // setupUrl + ".sig" (empty if not signed)
};

/// This build's version ("1.1.3", or PR_UPDATE_CURRENT).
std::wstring currentVersion();
/// a > b for "x.y.z" strings.
bool newer(const std::wstring &a, const std::wstring &b);
/// True when this copy runs from the installed folder (so the installer can update it).
bool installedCopy();

/// Checks in the background; posts `msg` to `hwnd` with lParam = new Release* (receiver deletes) when a newer
/// release exists. Nothing is posted when there is none or the check fails.
void checkAsync(HWND hwnd, UINT msg);

/// Downloads and verifies the installer in the background. Posts `msg` with wParam = percent (0..100) while
/// downloading, then wParam = 1000 with lParam = new std::wstring* (installer path, receiver deletes) on success, or
/// wParam = 1001 with lParam = new std::wstring* (error text) on failure.
constexpr WPARAM kDownloaded = 1000, kFailed = 1001;
void downloadAsync(HWND hwnd, UINT msg, const Release &r);

/// Starts the installer elevated (/S /RELAUNCH). False if the user declined the UAC prompt or it failed.
bool runInstaller(HWND owner, const std::wstring &path, std::wstring &error);

} // namespace updater
