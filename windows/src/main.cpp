// dk PLUG-IN-RACK for Windows: system audio -> VST3 chain -> output device. Two ways to get there:
//   APO mode    the chain runs inside the Windows audio engine as an effect of the output device (apolink.h);
//               the app holds mirror instances for the editors.
//   Cable mode  Windows plays into a virtual cable, the app captures it, processes and plays it (audio.h).
#include "apolink.h"
#include "audio.h"
#include "common.h"
#include "scanner.h"
#include "lang.h"
#include "theme.h"
#include "updater.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <random>

namespace {

constexpr wchar_t productName[] = L"dk PLUG-IN-RACK";
constexpr wchar_t producerYouTube[] = L"https://www.youtube.com/@Producerdk";
constexpr wchar_t producerInstagram[] = L"https://www.instagram.com/4delight/";

// ---------------------------------------------------------------- state
HINSTANCE gInst;
HWND gMain, gBypassBtn, gStatus, gSrcLabel, gSrcCombo, gOutLabel, gOutCombo, gMeter, gGainLabel, gGain;
HWND gBanner, gList, gEmpty, gBtnAdd, gBtnEdit, gBtnToggle, gBtnUp, gBtnDown, gBtnRemove;
HWND gBrowser;
HFONT gFont, gFontBold, gFontSmall, gFontBig, gFontTitle, gFontLogo, gFontCaps;
// Static face (gradient, modules, plaques, footer) rendered once per size; controls copy their background from it.
HDC gBgDC;
HBITMAP gBgBmp;
HGDIOBJ gBgOld;
theme::FaceLayout gFace;
int gDpi = 96;

Engine gEngine;
Scanner gScanner;
std::vector<std::unique_ptr<Slot>> gSlots;
std::vector<AudioDevice> gDevices;
std::wstring gSrcId, gOutId;
float gGainDb = 0;
bool gRestoring = false;
bool gStateDirty = false;
std::wstring gEngineError;
std::wstring gBannerText;

enum class Mode { Apo, Cable };
Mode gMode = Mode::Cable;
bool gModeSet = false;
ApoLink gApo;
std::wstring gApoDevice; // endpoint the APO is attached to (cached from the registry; the first one if several)
std::vector<std::wstring> gApoDevices; // every endpoint the APO is attached to ("All outputs" = each active one)
constexpr LPARAM kAllOutputsItem = -2;  // CB item data of the "All outputs" entry under APPLY TO
std::wstring gDefaultOut; // Windows' default output, refreshed when the device list or the default changes

bool apoOn(const std::wstring &id) {
    for (auto &d : gApoDevices)
        if (!_wcsicmp(d.c_str(), id.c_str())) return true;
    return false;
}
/// The APO is on every output Windows lists right now, so it follows whichever one Windows plays on.
bool apoOnAllOutputs() {
    if (gDevices.empty()) return false;
    for (auto &d : gDevices)
        if (!apoOn(d.id)) return false;
    return true;
}
bool gApoDllMismatch = false; // the installed APO DLL cannot load on this Windows (see ApoLink::installedDllMismatch)
bool gApoSetupRunning = false; // installApo is waiting for PluginRackAPOSetup.exe: no second apply may start meanwhile
HWND gModeLabel, gModeCombo;
ULONGLONG gLastEditMs = 0; // APO mode: last editor edit (the chain file is saved shortly after)
bool apoMode() { return gMode == Mode::Apo; }

uint32_t newUid() {
    static std::mt19937 rng{std::random_device{}() ^ (unsigned)GetTickCount64()};
    uint32_t u;
    do u = rng(); while (!u);
    return u;
}

constexpr UINT WM_DEVICES = WM_APP + 1, WM_SCAN = WM_APP + 2, WM_UPDATE = WM_APP + 3, WM_UPDATE_DL = WM_APP + 4;
constexpr UINT_PTR TIMER_TICK = 1, TIMER_DEVICES = 2, TIMER_RESTART = 3, TIMER_UPDATE = 4;
// Newer release found by the update check (null when none), and the label of the footer pill while it downloads.
std::unique_ptr<updater::Release> gUpdate;
std::wstring gUpdateBusy;
enum {
    ID_BYPASS = 100, ID_SRC, ID_OUT, ID_GAIN, ID_LIST, ID_ADD, ID_EDIT, ID_TOGGLE, ID_UP, ID_DOWN, ID_REMOVE, ID_BANNER, ID_MODE,
    ID_ABOUT,
    ID_B_SEARCH = 200, ID_B_LIST, ID_B_ADD, ID_B_RESCAN, ID_B_CLOSE, ID_B_STATUS,
};

const COLORREF kGreen = theme::kLedOn, kRed = theme::kLedError, kGray = theme::kLedIdle;

int S(int v) { return MulDiv(v, gDpi, 96); }

// ---------------------------------------------------------------- persistence
std::wstring settingsPath() { return appDataDir() + L"\\settings.txt"; }
std::wstring chainPath() { return appDataDir() + L"\\chain.txt"; }

void loadSettings() {
    std::string t;
    if (!readFile(settingsPath(), t)) return;
    for (auto &line : split(t, '\n')) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "source") gSrcId = widen(v);
        else if (k == "output") gOutId = widen(v);
        else if (k == "gain_db") gGainDb = (float)atof(v.c_str());
        else if (k == "bypass") gEngine.bypassAll = v == "1";
        else if (k == "mode") { gMode = v == "apo" ? Mode::Apo : Mode::Cable; gModeSet = true; }
    }
}

void saveSettings() {
    char g[32];
    snprintf(g, sizeof g, "%.1f", gGainDb);
    std::string s = "source=" + narrow(gSrcId) + "\noutput=" + narrow(gOutId) + "\ngain_db=" + g +
                    "\nbypass=" + (gEngine.bypassAll ? "1" : "0") + "\nmode=" + (apoMode() ? "apo" : "cable") + "\n";
    writeFileAtomic(settingsPath(), s);
}

std::string slotState(Slot &s) {
    if (!s.plug) return s.savedState;
    if (apoMode() && s.prepared) { // mirror: let the component take the edits it has queued before reading its state
        float z[1] = {0};
        vst3_process(s.plug, z, z, z, z, 0, 0);
    }
    void *data = nullptr;
    int len = 0;
    if (vst3_get_state(s.plug, &data, &len) != 0) return s.savedState;
    std::string b = b64encode(data, len);
    free(data);
    return b;
}

void saveChain() {
    if (gRestoring) return;
    std::string out;
    for (auto &s : gSlots) {
        s->lastState = slotState(*s);
        out += oneLine(s->path) + "\t" + oneLine(s->cid) + "\t" + oneLine(s->name) + "\t" + oneLine(s->vendor) + "\t" +
               (s->bypassed ? "1" : "0") + "\t" + s->lastState + "\t" + std::to_string(s->uid) + "\n";
    }
    writeFileAtomic(chainPath(), out);
    if (apoMode()) {
        std::vector<Slot *> v;
        for (auto &s : gSlots) v.push_back(s.get());
        gApo.writeChain(v);
    }
    gStateDirty = false;
}

// ---------------------------------------------------------------- chain
void commitChain() {
    {
        std::lock_guard<std::mutex> g(gEngine.chainMutex);
        gEngine.chain.clear();
        for (auto &s : gSlots) gEngine.chain.push_back(s.get());
    }
    saveChain();
}

bool prepareSlot(Slot &s) {
    if (s.plug) vst3_set_mirror(s.plug, apoMode());
    if (apoMode()) { // mirror instance: prepared only so editor edits reach the component (and its saved state)
        if (!s.plug) { s.prepared = false; return false; }
        char err[256] = {0};
        s.prepared = vst3_prepare(s.plug, 48000, 512, err, sizeof err) == 0;
        if (!s.prepared) logf("mirror prepare %s failed: %s", s.name.c_str(), err);
        return s.prepared;
    }
    if (!s.plug || !gEngine.running()) { s.prepared = false; return false; }
    char err[256] = {0};
    std::lock_guard<std::mutex> g(gEngine.chainMutex);
    int r = vst3_prepare(s.plug, gEngine.sampleRate, gEngine.blockSize, err, sizeof err);
    s.prepared = r == 0;
    s.maxBlock = gEngine.blockSize;
    s.renders = 0;
    s.errors = 0;
    s.lastStatus = 0;
    if (r != 0) { s.loadError = toUtf8(err); logf("prepare %s failed: %s", s.name.c_str(), err); }
    return s.prepared;
}

void prepareAll() {
    for (auto &s : gSlots) prepareSlot(*s);
}

/// Editor edits of a mirror instance go to the APO's instance of the same plugin.
void onEditorEdit(void *ctx, uint32_t id, double v) {
    auto *s = (Slot *)ctx;
    if (!apoMode()) return;
    gApo.pushParam(s->uid, id, v);
    gStateDirty = true;
    gLastEditMs = GetTickCount64();
}

std::unique_ptr<Slot> loadSlot(const std::string &path, const std::string &cid, const std::string &name,
                               const std::string &vendor, std::string &err) {
    auto s = std::make_unique<Slot>();
    s->uid = newUid();
    s->path = path;
    s->cid = cid;
    s->name = name;
    s->vendor = vendor;
    char e[512] = {0};
    s->plug = vst3_load(path.c_str(), cid.c_str(), e, sizeof e);
    if (!s->plug) { err = toUtf8(e); s->loadError = err; }
    else vst3_set_edit_listener(s->plug, onEditorEdit, s.get());
    return s;
}

/// APO mode: the mirror is only needed while its editor is open. Holding it loaded keeps the plug-in's binary
/// mapped in PluginRack.exe, so its installer can't replace it; unload it and keep its state instead.
void parkMirror(Slot &s) {
    if (!apoMode() || !s.plug || s.editor) return;
    s.lastState = slotState(s);
    s.savedState = s.lastState;
    vst3_unload(s.plug);
    s.plug = nullptr;
    s.prepared = false;
    s.parked = true;
}

void parkMirrors() {
    for (auto &s : gSlots) parkMirror(*s);
}

/// Loads a parked mirror again with its saved state. False if the plug-in no longer loads.
bool unparkMirror(Slot &s) {
    if (!s.parked) return s.plug != nullptr;
    s.parked = false;
    char e[512] = {0};
    s.plug = vst3_load(s.path.c_str(), s.cid.c_str(), e, sizeof e);
    if (!s.plug) {
        s.loadError = toUtf8(e);
        logf("reload %s failed: %s", s.name.c_str(), s.loadError.c_str());
        InvalidateRect(gList, nullptr, FALSE);
        return false;
    }
    s.loadError.clear();
    vst3_set_edit_listener(s.plug, onEditorEdit, &s);
    if (!s.savedState.empty()) {
        auto bytes = b64decode(s.savedState);
        vst3_set_state(s.plug, bytes.data(), (int)bytes.size());
    }
    prepareSlot(s);
    return true;
}

void unparkMirrors() {
    for (auto &s : gSlots) unparkMirror(*s);
}

void refreshList(int select = -2) {
    int sel = select == -2 ? (int)SendMessageW(gList, LB_GETCURSEL, 0, 0) : select;
    SendMessageW(gList, WM_SETREDRAW, FALSE, 0);
    SendMessageW(gList, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < gSlots.size(); ++i) SendMessageW(gList, LB_ADDSTRING, 0, (LPARAM)i);
    if (sel >= (int)gSlots.size()) sel = (int)gSlots.size() - 1;
    if (sel >= 0) SendMessageW(gList, LB_SETCURSEL, sel, 0);
    SendMessageW(gList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(gList, nullptr, TRUE);
    ShowWindow(gEmpty, SW_HIDE); // the empty-chain message is drawn by the list itself
}

int selectedSlot() {
    int i = (int)SendMessageW(gList, LB_GETCURSEL, 0, 0);
    return i >= 0 && i < (int)gSlots.size() ? i : -1;
}

void closeEditor(Slot &s);
void openEditor(Slot &s);

void moveSlot(int from, int to) {
    if (from < 0 || from >= (int)gSlots.size() || to < 0 || to >= (int)gSlots.size() || from == to) return;
    auto item = std::move(gSlots[from]);
    gSlots.erase(gSlots.begin() + from);
    gSlots.insert(gSlots.begin() + to, std::move(item));
    commitChain();
    refreshList(to);
}

void removeSlot(int i) {
    if (i < 0 || i >= (int)gSlots.size()) return;
    std::unique_ptr<Slot> s = std::move(gSlots[i]);
    gSlots.erase(gSlots.begin() + i);
    commitChain(); // the audio thread no longer sees it after this
    closeEditor(*s);
    if (s->plug) vst3_unload(s->plug);
    refreshList(i);
}

void toggleSlot(int i) {
    if (i < 0 || i >= (int)gSlots.size()) return;
    gSlots[i]->bypassed = !gSlots[i]->bypassed;
    saveChain();
    InvalidateRect(gList, nullptr, FALSE);
}

void addPlugin(const PluginInfo &info) {
    std::string err;
    auto s = loadSlot(info.path, info.cid, info.name, info.vendor, err);
    if (!s->plug) {
        std::wstring m = std::wstring(tr(L"Couldn't load the plug-in.\n\n", L"플러그인을 불러오지 못했어요.\n\n")) + widen(info.name) + L"\n" + widen(err);
        MessageBoxW(gBrowser ? gBrowser : gMain, m.c_str(), productName, MB_ICONWARNING);
        return;
    }
    prepareSlot(*s);
    int sel = selectedSlot();
    int at = sel >= 0 ? sel + 1 : (int)gSlots.size();
    Slot *raw = s.get();
    gSlots.insert(gSlots.begin() + at, std::move(s));
    commitChain();
    refreshList(at);
    openEditor(*raw);
    parkMirror(*raw); // only if no editor opened
}

void restoreChain() {
    std::string t;
    if (!readFile(chainPath(), t)) return;
    gRestoring = true;
    for (auto &line : split(t, '\n')) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto f = split(line, '\t');
        if (f.size() < 6) continue;
        std::string err;
        auto s = loadSlot(f[0], f[1], f[2], f[3], err);
        s->bypassed = f[4] == "1";
        s->savedState = f[5];
        s->lastState = f[5];
        if (f.size() >= 7 && strtoul(f[6].c_str(), nullptr, 10)) s->uid = (uint32_t)strtoul(f[6].c_str(), nullptr, 10);
        if (s->plug && !f[5].empty()) {
            auto bytes = b64decode(f[5]);
            vst3_set_state(s->plug, bytes.data(), (int)bytes.size());
        }
        if (!s->plug) logf("restore %s failed: %s", f[2].c_str(), err.c_str());
        gSlots.push_back(std::move(s));
    }
    gRestoring = false;
    {
        std::lock_guard<std::mutex> g(gEngine.chainMutex);
        gEngine.chain.clear();
        for (auto &s : gSlots) gEngine.chain.push_back(s.get());
    }
}

// ---------------------------------------------------------------- editors
void editorResized(void *ctx, double w, double h);

LRESULT CALLBACK EditorProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *s = (Slot *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_SIZE:
            if (s && s->plug && wp != SIZE_MINIMIZED && !GetPropW(hwnd, L"inResize"))
                vst3_editor_set_size(s->plug, LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_DPICHANGED: {
            if (s && s->plug) vst3_editor_set_scale(s->plug, HIWORD(wp) / 96.0);
            auto *r = (RECT *)lp;
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_CLOSE:
            if (s) closeEditor(*s);
            else DestroyWindow(hwnd);
            return 0;
        case WM_ERASEBKGND:
            return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void setClientSize(HWND hwnd, int w, int h) {
    RECT r{0, 0, w, h};
    DWORD style = (DWORD)GetWindowLongW(hwnd, GWL_STYLE), ex = (DWORD)GetWindowLongW(hwnd, GWL_EXSTYLE);
    AdjustWindowRectExForDpi(&r, style, FALSE, ex, GetDpiForWindow(hwnd));
    SetPropW(hwnd, L"inResize", (HANDLE)1);
    SetWindowPos(hwnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    RemovePropW(hwnd, L"inResize");
}

void editorResized(void *ctx, double w, double h) {
    auto *s = (Slot *)ctx;
    if (s->editor) setClientSize(s->editor, (int)w, (int)h);
}

void openEditor(Slot &s) {
    if (s.parked && !unparkMirror(s)) {
        MessageBoxW(gMain, (L"Couldn't load " + widen(s.name) + L".\n\n" + widen(s.loadError)).c_str(), productName, MB_ICONWARNING);
        return;
    }
    if (!s.plug) return;
    if (s.editor) {
        ShowWindow(s.editor, SW_RESTORE);
        SetForegroundWindow(s.editor);
        return;
    }
    double w = 0, h = 0;
    int resizable = 0;
    if (vst3_editor_create(s.plug, &w, &h, &resizable, editorResized, &s) != 0) {
        MessageBoxW(gMain, (widen(s.name) + tr(L" has no editor.", L"에는 편집 화면이 없어요.")).c_str(), productName, MB_ICONINFORMATION);
        return;
    }
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    if (resizable) style |= WS_THICKFRAME | WS_MAXIMIZEBOX;
    std::wstring title = widen(s.name) + L" — " + productName;
    HWND hwnd = CreateWindowExW(0, L"PREditor", title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT, 400, 300,
                                gMain, nullptr, gInst, nullptr);
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)&s);
    s.editor = hwnd;
    vst3_editor_set_scale(s.plug, GetDpiForWindow(hwnd) / 96.0);
    setClientSize(hwnd, (int)w, (int)h);
    if (vst3_editor_attach(s.plug, hwnd) != 0) {
        closeEditor(s);
        MessageBoxW(gMain, (korean() ? widen(s.name) + L" 편집 화면을 열지 못했어요." : L"Couldn't open the " + widen(s.name) + L" editor.").c_str(), productName, MB_ICONWARNING);
        return;
    }
    ShowWindow(hwnd, SW_SHOW);
    gStateDirty = true;
}

void closeEditor(Slot &s) {
    if (!s.editor) return;
    HWND h = s.editor;
    s.editor = nullptr;
    if (s.plug) vst3_editor_close(s.plug);
    SetWindowLongPtrW(h, GWLP_USERDATA, 0);
    DestroyWindow(h);
    saveChain();
    parkMirror(s);
}

// ---------------------------------------------------------------- devices & engine
std::wstring deviceNameFor(const std::wstring &id) {
    for (auto &d : gDevices)
        if (d.id == id) return d.name;
    return {};
}

bool deviceExists(const std::wstring &id) { return !id.empty() && !deviceNameFor(id).empty(); }

void setBanner(const std::wstring &text) {
    if (text == gBannerText) return;
    gBannerText = text;
    SetWindowTextW(gBanner, text.c_str());
    InvalidateRect(gBanner, nullptr, FALSE);
    ShowWindow(gBanner, text.empty() ? SW_HIDE : SW_SHOW);
    RECT r;
    GetClientRect(gMain, &r);
    SendMessageW(gMain, WM_SIZE, 0, MAKELPARAM(r.right, r.bottom));
}

bool statusActive() { return apoMode() ? gApo.alive() : gEngine.running(); }

void updateStatus() {
    std::wstring t;
    if (apoMode()) {
        wchar_t b[256];
        if (!ApoLink::available()) t = ApoLink::archProblem().empty() ? L"○ APO components missing" : L"○ Wrong build for this PC: APO unavailable";
        else if (gApoDevice.empty()) t = L"○ Not applied to an output yet";
        else if (gApoDllMismatch) t = L"⚠ The applied APO doesn't fit this PC: no sound";
        else if (gApo.alive()) {
            swprintf(b, 256, L"● APO active   %.1f kHz · block %u", gApo.sampleRate() / 1000.0, gApo.maxFrames());
            t = b;
        } else {
            // Windows may be playing on an output the APO isn't on (then nothing goes through the chain)
            const std::wstring &def = gDefaultOut;
            if (!def.empty() && deviceExists(def) && !apoOn(def))
                t = L"○ APO idle — Windows plays on \"" + deviceNameFor(def) + L"\", which isn't under APPLY TO";
            else
                t = L"○ APO idle — starts when sound plays";
        }
    } else if (gEngine.running()) {
        wchar_t b[256];
        swprintf(b, 256, L"● Active   %.1f kHz · block %d", gEngine.sampleRate / 1000.0, gEngine.blockSize);
        t = b;
        if (gEngine.sourceRate != gEngine.sampleRate) {
            swprintf(b, 256, L" · input %.1f kHz resampled", gEngine.sourceRate / 1000.0);
            t += b;
        }
    } else {
        t = gEngineError.empty() ? L"○ Stopped" : L"○ Stopped — " + gEngineError;
    }
    wchar_t cur[512];
    GetWindowTextW(gStatus, cur, 512);
    if (t != cur) { SetWindowTextW(gStatus, t.c_str()); InvalidateRect(gStatus, nullptr, FALSE); }
}

void fillCombos() {
    SendMessageW(gModeCombo, CB_RESETCONTENT, 0, 0);
    SendMessageW(gModeCombo, CB_ADDSTRING, 0, (LPARAM)L"Apply to output (APO, recommended)");
    SendMessageW(gModeCombo, CB_ADDSTRING, 0, (LPARAM)L"Via virtual cable (VB-CABLE)");
    SendMessageW(gModeCombo, CB_SETCURSEL, apoMode() ? 0 : 1, 0);
    SendMessageW(gSrcCombo, CB_RESETCONTENT, 0, 0);
    SendMessageW(gOutCombo, CB_RESETCONTENT, 0, 0);
    int srcSel = -1, outSel = -1;
    if (apoMode()) {
        gApoDevices = ApoLink::installedDevices();
        gApoDevice = gApoDevices.empty() ? std::wstring() : gApoDevices[0];
        gApoDllMismatch = !gApoDevice.empty() && ApoLink::installedDllMismatch();
        gDefaultOut = defaultRenderDeviceId();
        bool all = apoOnAllOutputs();
        // first entry: every output, so the chain follows whichever one Windows plays on (like the macOS version)
        std::wstring allLabel = std::wstring(L"All outputs (follows the Windows output)") + (all ? L"   ✓ applied" : L"");
        int k0 = (int)SendMessageW(gOutCombo, CB_ADDSTRING, 0, (LPARAM)allLabel.c_str());
        SendMessageW(gOutCombo, CB_SETITEMDATA, k0, kAllOutputsItem);
        if (all) outSel = k0;
        for (size_t i = 0; i < gDevices.size(); ++i) {
            auto &d = gDevices[i];
            bool on = apoOn(d.id);
            std::wstring label = d.name + (on ? L"   ✓ applied" : L"") + (looksVirtual(d.name) ? L"  (virtual)" : L"");
            int k = (int)SendMessageW(gOutCombo, CB_ADDSTRING, 0, (LPARAM)label.c_str());
            SendMessageW(gOutCombo, CB_SETITEMDATA, k, (LPARAM)i);
            if (on && !all && gApoDevices.size() == 1) outSel = k;
        }
        SendMessageW(gOutCombo, CB_SETCURSEL, outSel, 0);
        return;
    }
    for (size_t i = 0; i < gDevices.size(); ++i) {
        auto &d = gDevices[i];
        std::wstring label = d.name + (looksVirtual(d.name) ? L"  (virtual)" : L"");
        int k = (int)SendMessageW(gSrcCombo, CB_ADDSTRING, 0, (LPARAM)label.c_str());
        SendMessageW(gSrcCombo, CB_SETITEMDATA, k, (LPARAM)i);
        if (d.id == gSrcId) srcSel = k;
        if (d.id == gSrcId) continue;
        k = (int)SendMessageW(gOutCombo, CB_ADDSTRING, 0, (LPARAM)d.name.c_str());
        SendMessageW(gOutCombo, CB_SETITEMDATA, k, (LPARAM)i);
        if (d.id == gOutId) outSel = k;
    }
    SendMessageW(gSrcCombo, CB_SETCURSEL, srcSel, 0);
    SendMessageW(gOutCombo, CB_SETCURSEL, outSel, 0);
}

/// Picks sensible devices when the saved ones are gone: a virtual cable as the source, a real device as output.
void chooseDevices(const std::wstring &systemDefault) {
    if (!deviceExists(gSrcId)) {
        gSrcId.clear();
        for (auto &d : gDevices)
            if (looksVirtual(d.name)) { gSrcId = d.id; break; }
    }
    if (!deviceExists(gOutId) || gOutId == gSrcId) {
        gOutId.clear();
        if (systemDefault != gSrcId && deviceExists(systemDefault) && !looksVirtual(deviceNameFor(systemDefault)))
            gOutId = systemDefault;
        for (auto &d : gDevices)
            if (gOutId.empty() && d.id != gSrcId && !looksVirtual(d.name)) gOutId = d.id;
        for (auto &d : gDevices)
            if (gOutId.empty() && d.id != gSrcId) gOutId = d.id;
    }
}

void updateApoBanner() {
    if (!ApoLink::archProblem().empty())
        setBanner(ApoLink::archProblem() + tr(L" For now, switch MODE above to \"Via virtual cable\".", L" 지금은 위의 MODE를 \"Via virtual cable\"로 바꿔 주세요."));
    else if (!ApoLink::available())
        setBanner(tr(L"The APO components (PluginRackAPO.dll, PluginRackAPOSetup.exe) aren't next to PluginRack.exe. Reinstall dk PLUG-IN-RACK "
                     L"or switch MODE above to \"Via virtual cable\".",
                     L"APO 구성 요소(PluginRackAPO.dll, PluginRackAPOSetup.exe)가 PluginRack.exe 옆에 없어요. dk PLUG-IN-RACK을 다시 설치하거나 "
                     L"위의 MODE를 \"Via virtual cable\"로 바꿔 주세요."));
    else if (gApoDevice.empty())
        setBanner(tr(L"dk PLUG-IN-RACK isn't applied to an output yet. Choose one under APPLY TO above, or click this banner to apply it to "
                     L"the default output (needs admin rights).",
                     L"아직 출력 장치에 적용되지 않았어요. 위의 APPLY TO에서 장치를 고르거나, 이 안내를 누르면 기본 출력 장치에 적용해요(관리자 권한 필요)."));
    else if (gApoDllMismatch)
        setBanner(korean() ? L"\"" + deviceNameFor(gApoDevice) + L"\"에 적용된 APO가 이 PC의 Windows와 맞지 않아 이 장치에서 소리가 나지 않아요. "
                            L"이 안내를 누르면 이 버전으로 다시 적용해요(관리자 권한 필요)."
                          : L"The APO on \"" + deviceNameFor(gApoDevice) + L"\" doesn't fit this PC's Windows, so this device plays no sound. "
                            L"Click this banner to apply this build again (needs admin rights).");
    else if (!gApo.isOpen())
        setBanner(tr(L"Can't open the shared state folder (C:\\ProgramData\\PluginRack). Choose the device under APPLY TO again to reinstall the APO.",
                     L"공유 상태 폴더(C:\\ProgramData\\PluginRack)를 열 수 없어요. APPLY TO에서 장치를 다시 골라 APO를 다시 설치해 주세요."));
    else
        setBanner(L"");
}

void startApo() {
    for (auto &s : gSlots) s->prepared = false;
    {
        std::lock_guard<std::mutex> g(gEngine.chainMutex);
        gEngine.chain.clear();
    }
    gEngine.stop();
    gEngineError.clear();
    // coming from cable mode: Windows may still be playing into the cable
    if (deviceExists(gSrcId) && defaultRenderDeviceId() == gSrcId && deviceExists(gOutId)) setDefaultRenderDevice(gOutId);
    gApo.open();
    gApo.setBypass(gEngine.bypassAll);
    gApo.setGain(gEngine.masterGain);
    prepareAll();
    commitChain(); // also hands the chain to the APO
    parkMirrors();
    fillCombos();
    updateApoBanner();
    updateStatus();
    InvalidateRect(gList, nullptr, FALSE);
    saveSettings();
}

/// Runs the setup tool for one device, or (endpointId empty, all = true) for every active output.
void installApo(const std::wstring &endpointId, bool all = false) {
    // runSetup keeps dispatching messages while the (elevated) setup tool runs, which can take minutes when the
    // UAC prompt waits. Clicks queued meanwhile must not start a second install on another device.
    if (gApoSetupRunning) { logf("installApo ignored: a setup run is in progress"); return; }
    gApoSetupRunning = true;
    std::wstring name = deviceNameFor(endpointId);
    // "all outputs" / "\"Speakers\"" as it appears inside a sentence
    std::wstring what = all ? std::wstring(tr(L"all outputs", L"모든 출력")) : L"\"" + name + L"\"";
    logf("installApo -> %s", all ? "all outputs" : narrow(endpointId).c_str());
    setBanner(korean() ? what + L"에 적용하는 중… (Windows 소리가 잠깐 멈춰요)" : L"Applying to " + what + L"… (Windows sound pauses for a moment)");
    UpdateWindow(gMain);
    EnableWindow(gMain, FALSE);
    int code = ApoLink::runSetup(gMain, all ? std::wstring(L"--install-all --quiet") : L"--install \"" + endpointId + L"\" --quiet");
    EnableWindow(gMain, TRUE);
    SetForegroundWindow(gMain);
    gApoSetupRunning = false;
    gDevices = listRenderDevices(); // the audio service restarted
    gApoDevices = ApoLink::installedDevices();
    if (code > 0) {
        MessageBoxW(gMain, (korean() ? what + L"에 적용하지 못했어요. 자세한 내용은 PluginRackAPOSetup.log를 확인해 주세요."
                                     : L"Couldn't apply to " + what + L". See PluginRackAPOSetup.log for details.").c_str(), productName, MB_ICONWARNING);
    } else if (code == 0) {
        // check the result: the APO must sit exactly where it was asked for
        std::wstring problem;
        if (all) {
            for (auto &d : gDevices)
                if (!apoOn(d.id)) problem += (korean() ? L"\n• \"" + d.name + L"\"에 없음" : L"\n• not on \"" + d.name + L"\"");
        } else {
            for (auto &id : gApoDevices)
                if (_wcsicmp(id.c_str(), endpointId.c_str()))
                    problem += korean() ? L"\n• \"" + deviceNameFor(id) + L"\"에도 있음" : L"\n• also on \"" + deviceNameFor(id) + L"\"";
            if (!apoOn(endpointId)) problem += korean() ? L"\n• \"" + name + L"\"에 없음" : L"\n• not on \"" + name + L"\"";
        }
        if (!problem.empty()) {
            logf("installApo mismatch:%s", narrow(problem).c_str());
            MessageBoxW(gMain, (tr(L"dk PLUG-IN-RACK didn't end up where it was meant to go:", L"dk PLUG-IN-RACK이 고른 곳에 제대로 적용되지 않았어요:") + problem +
                                tr(L"\n\nChoose it under APPLY TO again.", L"\n\nAPPLY TO에서 다시 골라 주세요.")).c_str(), productName, MB_ICONWARNING);
        }
    }
    gApo.open();
    saveChain();
    fillCombos();
    updateApoBanner();
    updateStatus();
}

/// Cable mode must not be processed twice: leave the APO (if any) transparent.
void neutralizeApo() {
    if (!ApoLink::available() || !gApo.open()) return;
    gApo.writeChain({});
    gApo.setGain(1.f);
    gApo.setBypass(false);
}

void startEngine() {
    if (apoMode()) { startApo(); return; }
    unparkMirrors(); // cable mode runs the instances themselves
    for (auto &s : gSlots) s->prepared = false;
    {
        std::lock_guard<std::mutex> g(gEngine.chainMutex); // nothing is processed while devices change
        gEngine.chain.clear();
    }
    gEngine.stop();
    gEngineError.clear();
    if (gSrcId.empty()) {
        gEngineError = L"No virtual audio device";
        setBanner(tr(L"There's no virtual audio device to receive Windows sound. Install VB-CABLE (free, vb-audio.com/Cable) and reopen "
                     L"dk PLUG-IN-RACK; it connects automatically. Click this banner to open the download page.",
                     L"Windows 소리를 받을 가상 오디오 장치가 없어요. VB-CABLE(무료, vb-audio.com/Cable)을 설치하고 dk PLUG-IN-RACK을 다시 열면 "
                     L"자동으로 연결돼요. 이 안내를 누르면 다운로드 페이지가 열려요."));
    } else if (gOutId.empty()) {
        gEngineError = L"No output device";
        setBanner(tr(L"There's no output device (speakers, headphones…) to play to.", L"소리를 낼 출력 장치(스피커, 헤드폰 등)가 없어요."));
    } else {
        bool routed = defaultRenderDeviceId() == gSrcId || setDefaultRenderDevice(gSrcId); // Windows plays into the cable
        std::wstring err;
        if (!gEngine.start(gSrcId, gOutId, err)) {
            gEngineError = err;
            logf("engine start failed: %s", narrow(err).c_str());
            setBanner(tr(L"Couldn't start audio: ", L"오디오를 시작하지 못했어요: ") + err);
        } else if (!routed) {
            setBanner(korean() ? L"Windows 기본 출력을 \"" + deviceNameFor(gSrcId) + L"\"(으)로 바꾸지 못했어요. 작업 표시줄의 소리 아이콘에서 "
                                L"이 장치를 골라야 Windows 소리가 dk PLUG-IN-RACK을 거쳐요."
                              : L"Couldn't switch the Windows default output to \"" + deviceNameFor(gSrcId) + L"\". Pick it from the sound icon in the "
                                L"taskbar to route Windows sound through dk PLUG-IN-RACK.");
        } else {
            setBanner(L"");
        }
    }
    prepareAll();
    commitChain();
    updateStatus();
    InvalidateRect(gList, nullptr, FALSE);
    saveSettings();
}

/// Called (debounced) when Windows' default output or the device list changes.
void devicesChanged() {
    gDevices = listRenderDevices();
    if (apoMode()) { // the APO lives on its device; nothing to reroute
        fillCombos();
        updateApoBanner();
        return;
    }
    std::wstring def = defaultRenderDeviceId();
    bool restart = false;
    // Two-way sync: picking another output in Windows (taskbar, Settings) makes it PluginRack's output, and Windows
    // goes back to playing into the cable so the chain stays in the path.
    if (deviceExists(gSrcId) && !def.empty() && def != gSrcId && deviceExists(def) && !looksVirtual(deviceNameFor(def))) {
        if (def != gOutId) { gOutId = def; restart = true; }
        setDefaultRenderDevice(gSrcId);
    }
    std::wstring oldSrc = gSrcId, oldOut = gOutId;
    chooseDevices(def);
    if (gSrcId != oldSrc || gOutId != oldOut) restart = true;
    if (!gEngine.running() && !gSrcId.empty() && !gOutId.empty()) restart = true;
    fillCombos();
    if (restart) startEngine();
}

// ---------------------------------------------------------------- meter control
float gMeterDisp[4] = {0, 0, 0, 0}; // in L, in R, out L, out R (linear)

/// Copies the face under `child` into `dc` (child client coordinates `rc`).
void blitBg(HDC dc, HWND child, const RECT &rc) {
    if (!gBgDC) { FillRect(dc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH)); return; }
    POINT p{0, 0};
    MapWindowPoints(child, gMain, &p, 1);
    BitBlt(dc, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, gBgDC, p.x + rc.left, p.y + rc.top, SRCCOPY);
}

/// Paints a child through an off-screen bitmap: face first, then `draw`.
template <class F> void paintBuffered(HWND hwnd, F draw) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, std::max(1L, rc.right), std::max(1L, rc.bottom));
    HGDIOBJ old = SelectObject(mem, bmp);
    blitBg(mem, hwnd, rc);
    draw(mem, rc);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK MeterProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg != WM_PAINT) return DefWindowProcW(hwnd, msg, wp, lp);
    paintBuffered(hwnd, [](HDC dc, RECT rc) { theme::drawMeters(dc, rc, gMeterDisp, gFontSmall, gDpi); });
    return 0;
}

// ---------------------------------------------------------------- master gain knob (drag up/down, wheel, double-click = 0 dB)
constexpr float kGainLo = -30, kGainHi = 12;
void setGainLabel();
void gainChanged(bool final) {
    gGainDb = std::clamp(std::round(gGainDb * 2) / 2, kGainLo, kGainHi);
    gEngine.masterGain = std::pow(10.f, gGainDb / 20);
    if (apoMode()) gApo.setGain(gEngine.masterGain);
    setGainLabel();
    InvalidateRect(gGain, nullptr, FALSE);
    if (final) saveSettings();
}

LRESULT CALLBACK KnobProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    static int dragY = 0;
    static float dragDb = 0;
    switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT:
            paintBuffered(hwnd, [hwnd](HDC dc, RECT rc) { theme::drawKnob(dc, rc, gGainDb, kGainLo, kGainHi, GetFocus() == hwnd); });
            return 0;
        case WM_LBUTTONDOWN:
            SetFocus(hwnd);
            SetCapture(hwnd);
            dragY = GET_Y_LPARAM(lp);
            dragDb = gGainDb;
            return 0;
        case WM_MOUSEMOVE:
            if (GetCapture() == hwnd) {
                float fine = (wp & MK_SHIFT) ? 0.2f : 1.f;
                gGainDb = dragDb - (GET_Y_LPARAM(lp) - dragY) / (float)S(200) * (kGainHi - kGainLo) * fine;
                gainChanged(false);
            }
            return 0;
        case WM_LBUTTONUP:
            if (GetCapture() == hwnd) { ReleaseCapture(); gainChanged(true); }
            return 0;
        case WM_LBUTTONDBLCLK: gGainDb = 0; gainChanged(true); return 0;
        case WM_MOUSEWHEEL: gGainDb += GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.5f : -0.5f; gainChanged(true); return 0;
        case WM_KEYDOWN:
            if (wp == VK_UP || wp == VK_RIGHT) { gGainDb += 0.5f; gainChanged(true); return 0; }
            if (wp == VK_DOWN || wp == VK_LEFT) { gGainDb -= 0.5f; gainChanged(true); return 0; }
            if (wp == VK_HOME) { gGainDb = 0; gainChanged(true); return 0; }
            break;
        case WM_SETFOCUS: case WM_KILLFOCUS: InvalidateRect(hwnd, nullptr, FALSE); return 0;
        case WM_GETDLGCODE: return DLGC_WANTARROWS;
        case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, IDC_SIZENS)); return TRUE;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- chain list (owner-drawn, drag to reorder)
int gDragFrom = -1, gInsertAt = -1;
bool gDragging = false;
POINT gDownPt;

int itemHeight() { return S(64); } // 56 px card + 8 px gap

/// Where things sit in a row (list client coordinates), right to left: remove, down, up, edit, IN, status.
struct RowParts {
    RECT card, grip, badge, text, status, in, edit, up, down, close;
};
RowParts rowParts(RECT rc) {
    RowParts p{};
    p.card = RECT{rc.left + S(2), rc.top, rc.right - S(2), rc.bottom - S(8)};
    int cy = (p.card.top + p.card.bottom) / 2, bh = S(30);
    int x = p.card.right - S(10);
    auto take = [&](int w, int gapBefore) { RECT r{x - w, cy - bh / 2, x, cy + bh / 2}; x -= w + gapBefore; return r; };
    p.close = take(S(26), 0);
    p.down = take(S(26), 0);
    p.up = take(S(26), S(8));
    p.edit = take(S(56), S(8));
    p.in = take(S(50), S(12));
    p.status = take(S(84), S(8));
    p.grip = RECT{p.card.left + S(10), cy - S(8), p.card.left + S(26), cy + S(8)};
    p.badge = RECT{p.card.left + S(34), cy - S(13), p.card.left + S(60), cy + S(13)};
    p.text = RECT{p.card.left + S(72), p.card.top, x, p.card.bottom};
    return p;
}

bool inRect(const RECT &r, int x, int y) { POINT pt{x, y}; return PtInRect(&r, pt) != FALSE; }

int itemAt(HWND list, int y) {
    DWORD r = (DWORD)SendMessageW(list, LB_ITEMFROMPOINT, 0, MAKELPARAM(0, y));
    if (HIWORD(r)) return -1;
    return LOWORD(r) < gSlots.size() ? LOWORD(r) : -1;
}

int insertionAt(HWND list, int y) {
    int top = (int)SendMessageW(list, LB_GETTOPINDEX, 0, 0);
    int pos = top + (y + itemHeight() / 2) / itemHeight();
    return std::clamp(pos, 0, (int)gSlots.size());
}

LRESULT CALLBACK ListSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (msg) {
        case WM_LBUTTONDOWN: {
            int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            RECT rc;
            GetClientRect(hwnd, &rc);
            int i = itemAt(hwnd, y);
            if (i >= 0) {
                RECT ir;
                SendMessageW(hwnd, LB_GETITEMRECT, i, (LPARAM)&ir);
                RowParts rp = rowParts(ir);
                auto hit = [&](const RECT &r) { return inRect(r, x, y); };
                if (hit(rp.in) || hit(rp.edit) || hit(rp.up) || hit(rp.down) || hit(rp.close)) {
                    SendMessageW(hwnd, LB_SETCURSEL, i, 0);
                    SetFocus(hwnd);
                    if (hit(rp.in)) toggleSlot(i);
                    else if (hit(rp.edit)) openEditor(*gSlots[i]);
                    else if (hit(rp.up)) moveSlot(i, i - 1);
                    else if (hit(rp.down)) moveSlot(i, i + 1);
                    else removeSlot(i);
                    return 0;
                }
            }
            gDragFrom = i;
            gDownPt = {x, y};
            break;
        }
        case WM_LBUTTONDBLCLK: {
            int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
            int i = itemAt(hwnd, y);
            if (i < 0) return 0;
            RECT ir;
            SendMessageW(hwnd, LB_GETITEMRECT, i, (LPARAM)&ir);
            RowParts rp = rowParts(ir);
            if (inRect(rp.in, x, y) || inRect(rp.edit, x, y) || inRect(rp.up, x, y) || inRect(rp.down, x, y) || inRect(rp.close, x, y))
                return SendMessageW(hwnd, WM_LBUTTONDOWN, wp, lp); // second click on a row button acts like a click
            openEditor(*gSlots[i]);
            return 0;
        }
        case WM_ERASEBKGND: {
            HDC dc = (HDC)wp;
            RECT rc;
            GetClientRect(hwnd, &rc);
            // only the area below the last item: the items paint themselves
            int n = (int)gSlots.size(), top = (int)SendMessageW(hwnd, LB_GETTOPINDEX, 0, 0);
            RECT rest = rc;
            rest.top = std::max(0, (n - top) * itemHeight());
            if (rest.top < rest.bottom) blitBg(dc, hwnd, rest);
            if (gSlots.empty()) {
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, theme::kInkDim);
                SelectObject(dc, gFont);
                RECT t{rc.left + S(20), rc.top + S(30), rc.right - S(20), rc.top + S(90)};
                DrawTextW(dc, L"No plug-ins yet. Click \"Add Plug-in\" below to build a chain.\nDrag rows to reorder.", -1, &t,
                          DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
            }
            return 1;
        }
        case WM_MOUSEMOVE:
            if (gDragFrom >= 0 && (wp & MK_LBUTTON)) {
                int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
                if (!gDragging && (abs(x - gDownPt.x) > GetSystemMetrics(SM_CXDRAG) || abs(y - gDownPt.y) > GetSystemMetrics(SM_CYDRAG))) {
                    gDragging = true;
                    SetCapture(hwnd);
                    SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                }
                if (gDragging) {
                    RECT rc;
                    GetClientRect(hwnd, &rc);
                    if (y < 0) SendMessageW(hwnd, WM_VSCROLL, SB_LINEUP, 0);
                    if (y > rc.bottom) SendMessageW(hwnd, WM_VSCROLL, SB_LINEDOWN, 0);
                    int ins = insertionAt(hwnd, y);
                    if (ins != gInsertAt) { gInsertAt = ins; InvalidateRect(hwnd, nullptr, FALSE); }
                    return 0;
                }
            }
            break;
        case WM_LBUTTONUP:
            if (gDragging) {
                gDragging = false;
                ReleaseCapture();
                int from = gDragFrom, ins = gInsertAt;
                gDragFrom = gInsertAt = -1;
                int to = ins > from ? ins - 1 : ins;
                if (from >= 0 && ins >= 0 && to != from) moveSlot(from, to);
                else InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            gDragFrom = -1;
            break;
        case WM_CAPTURECHANGED:
            if (gDragging && (HWND)lp != hwnd) {
                gDragging = false;
                gDragFrom = gInsertAt = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            break;
        case WM_SETCURSOR:
            if (gDragging) { SetCursor(LoadCursorW(nullptr, IDC_SIZEALL)); return TRUE; }
            break;
        case WM_KEYDOWN:
            if (wp == VK_DELETE) { removeSlot(selectedSlot()); return 0; }
            if (wp == VK_RETURN) { int i = selectedSlot(); if (i >= 0) openEditor(*gSlots[i]); return 0; }
            if (GetKeyState(VK_MENU) < 0 && wp == VK_UP) { int i = selectedSlot(); moveSlot(i, i - 1); return 0; }
            if (GetKeyState(VK_MENU) < 0 && wp == VK_DOWN) { int i = selectedSlot(); moveSlot(i, i + 1); return 0; }
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

struct SlotLook {
    std::wstring text;
    COLORREF color;
};

SlotLook slotLook(Slot &s) {
    if (!s.plug && !s.parked) return {L"Load failed", kRed};
    if (s.bypassed) return {L"Off", kGray};
    if (apoMode()) {
        if (!gApo.alive()) return {L"Idle", kGray};
        if (!s.apoKnown) return {L"Preparing", kGray};
        if (s.apoCode == prapo::SlotLoadFailed) return {L"APO load failed", kRed};
        if (s.apoCode == prapo::SlotPrepareFailed) return {L"APO prepare failed", kRed};
        if (s.apoErrors > 0 && s.apoLast != 0) return {L"Error " + std::to_wstring(s.apoLast), kRed};
        return {L"Active", kGreen};
    }
    if (!s.prepared) return {gEngine.running() ? L"Prepare failed" : L"Idle", gEngine.running() ? kRed : kGray};
    if (s.errors > 0 && s.lastStatus != 0) return {L"Error " + std::to_wstring(s.lastStatus.load()), kRed};
    if (s.renders == 0) return {L"Idle", kGray};
    return {L"Active", kGreen};
}

void drawChainItem(const DRAWITEMSTRUCT *d) {
    if (d->itemID == (UINT)-1 || d->itemID >= gSlots.size()) return;
    Slot &s = *gSlots[d->itemID];
    RECT rc = d->rcItem;
    int w = rc.right - rc.left, h = rc.bottom - rc.top;
    HDC mem = CreateCompatibleDC(d->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(d->hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    SetViewportOrgEx(mem, -rc.left, -rc.top, nullptr); // draw in list coordinates
    blitBg(mem, gList, rc);
    bool sel = (d->itemState & ODS_SELECTED) && GetFocus() == gList;
    bool dim = s.bypassed || (!s.plug && !s.parked);
    RowParts p = rowParts(rc);
    bool marker = gDragging && gInsertAt == (int)d->itemID && gInsertAt != gDragFrom && gInsertAt != gDragFrom + 1;
    theme::drawRowCard(mem, p.card, sel, false, gDpi);
    if (marker) { RECT m{p.card.left + S(8), rc.top, p.card.right - S(8), rc.top + S(3)}; HBRUSH b = CreateSolidBrush(theme::kBrass); FillRect(mem, &m, b); DeleteObject(b); }
    if (gDragging && gInsertAt == (int)gSlots.size() && (int)d->itemID == (int)gSlots.size() - 1 && gDragFrom != (int)gSlots.size() - 1) {
        RECT m{p.card.left + S(8), rc.bottom - S(5), p.card.right - S(8), rc.bottom - S(2)};
        HBRUSH b = CreateSolidBrush(theme::kBrass);
        FillRect(mem, &m, b);
        DeleteObject(b);
    }
    SetBkMode(mem, TRANSPARENT);
    // grip
    HBRUSH gb = CreateSolidBrush(theme::rgb(0x8195b4));
    for (int i = 0; i < 3; ++i) {
        RECT l{p.grip.left, p.grip.top + S(3) + i * S(5), p.grip.right, p.grip.top + S(5) + i * S(5)};
        FillRect(mem, &l, gb);
    }
    DeleteObject(gb);
    wchar_t num[8];
    swprintf(num, 8, L"%u", d->itemID + 1);
    theme::drawBrassBadge(mem, p.badge, num, gFontCaps, dim);
    // name, then the VST3 tag and vendor
    RECT name{p.text.left, p.card.top + S(9), p.text.right, p.card.top + S(31)};
    SelectObject(mem, gFontBold);
    SetTextColor(mem, dim ? theme::rgb(0x7f8ea8) : theme::kInk);
    DrawTextW(mem, widen(s.name).c_str(), -1, &name, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    RECT tag{p.text.left, p.card.top + S(33), p.text.left + S(36), p.card.top + S(49)};
    theme::drawTag(mem, tag, L"VST3", gFontCaps, dim, gDpi);
    RECT vend{tag.right + S(7), tag.top - S(2), p.text.right, tag.bottom + S(2)};
    SelectObject(mem, gFontSmall);
    SetTextColor(mem, dim ? theme::rgb(0x6f7f99) : theme::kInkDim);
    std::wstring sub = widen(s.vendor);
    if (!s.plug && !s.loadError.empty()) sub += L" · " + widen(s.loadError);
    else if (apoMode() && s.apoKnown && !s.apoError.empty()) sub += L" · " + widen(toUtf8(s.apoError));
    DrawTextW(mem, sub.c_str(), -1, &vend, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    // status LED + text
    SlotLook look = slotLook(s);
    int cy = (p.status.top + p.status.bottom) / 2;
    theme::drawLed(mem, p.status.left + S(5), cy, S(8), look.color, look.color != theme::kLedIdle);
    RECT st{p.status.left + S(15), p.status.top, p.status.right, p.status.bottom};
    SelectObject(mem, gFontSmall);
    SetTextColor(mem, theme::kInkDim);
    DrawTextW(mem, look.text.c_str(), -1, &st, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    // row buttons
    theme::drawButton(mem, p.in, L"IN", gFontCaps, !s.bypassed, false, false, gDpi);
    theme::drawButton(mem, p.edit, L"EDIT", gFontCaps, false, false, false, gDpi);
    int i = (int)d->itemID, n = (int)gSlots.size();
    theme::drawGlyph(mem, p.up, theme::Glyph::Up, i == 0 ? theme::rgb(0x4d6283) : theme::kInkDim, gDpi);
    theme::drawGlyph(mem, p.down, theme::Glyph::Down, i == n - 1 ? theme::rgb(0x4d6283) : theme::kInkDim, gDpi);
    theme::drawGlyph(mem, p.close, theme::Glyph::Close, theme::kInkDim, gDpi);
    SetViewportOrgEx(mem, 0, 0, nullptr);
    BitBlt(d->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

// ---------------------------------------------------------------- plugin browser
HWND gBSearch, gBList, gBStatus, gBAdd, gBRescan, gBClose;
std::vector<int> gBRows; // row -> index into gScanner.plugins

void fillBrowser() {
    if (!gBrowser) return;
    wchar_t q[256];
    GetWindowTextW(gBSearch, q, 256);
    std::wstring query = q;
    for (auto &c : query) c = (wchar_t)towlower(c);
    ListView_DeleteAllItems(gBList);
    gBRows.clear();
    for (size_t i = 0; i < gScanner.plugins.size(); ++i) {
        auto &p = gScanner.plugins[i];
        std::wstring name = widen(p.name), vendor = widen(p.vendor), sub = widen(p.sub);
        std::wstring hay = name + L" " + vendor + L" " + sub;
        for (auto &c : hay) c = (wchar_t)towlower(c);
        if (!query.empty() && hay.find(query) == std::wstring::npos) continue;
        LVITEMW it{};
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = (int)gBRows.size();
        it.pszText = name.data();
        it.lParam = (LPARAM)i;
        int row = ListView_InsertItem(gBList, &it);
        ListView_SetItemText(gBList, row, 1, vendor.data());
        std::replace(sub.begin(), sub.end(), L'|', L' ');
        ListView_SetItemText(gBList, row, 2, sub.data());
        gBRows.push_back((int)i);
    }
    if (!gBRows.empty()) ListView_SetItemState(gBList, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
}

void browserStatus(const std::wstring &t) {
    if (gBrowser) SetWindowTextW(gBStatus, t.c_str());
}

void browserIdleStatus() {
    wchar_t b[256];
    swprintf(b, 256, L"%zu VST3 plug-ins", gScanner.plugins.size());
    std::wstring t = b;
    if (!gScanner.failed.empty()) t += L" · " + std::to_wstring(gScanner.failed.size()) + L" failed to scan";
    if (gScanner.plugins.empty()) t = tr(L"No VST3 plug-ins found (C:\\Program Files\\Common Files\\VST3)", L"VST3 플러그인을 찾지 못했어요 (C:\\Program Files\\Common Files\\VST3)");
    browserStatus(t);
}

void addFromBrowser() {
    int row = ListView_GetNextItem(gBList, -1, LVNI_SELECTED);
    if (row < 0 || row >= (int)gBRows.size()) return;
    addPlugin(gScanner.plugins[gBRows[row]]);
}

void layoutBrowser() {
    RECT r;
    GetClientRect(gBrowser, &r);
    int m = S(12), bh = S(30), w = r.right, h = r.bottom;
    MoveWindow(gBSearch, m, m, w - 2 * m, S(26), TRUE);
    MoveWindow(gBList, m, m + S(34), w - 2 * m, h - m * 2 - S(34) - bh - S(10), TRUE);
    int by = h - m - bh;
    MoveWindow(gBStatus, m, by, w - 3 * m - S(270), bh, TRUE);
    MoveWindow(gBRescan, w - m - S(270), by, S(100), bh, TRUE);
    MoveWindow(gBAdd, w - m - S(164), by, S(80), bh, TRUE);
    MoveWindow(gBClose, w - m - S(80), by, S(80), bh, TRUE);
    int cw = w - 2 * m - GetSystemMetrics(SM_CXVSCROLL) - S(4);
    ListView_SetColumnWidth(gBList, 0, cw * 45 / 100);
    ListView_SetColumnWidth(gBList, 1, cw * 25 / 100);
    ListView_SetColumnWidth(gBList, 2, cw * 30 / 100);
}

WNDPROC gSearchOrig;
LRESULT CALLBACK SearchProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_KEYDOWN && w == VK_RETURN) { addFromBrowser(); return 0; }
    if (m == WM_KEYDOWN && (w == VK_DOWN || w == VK_UP)) { SendMessageW(gBList, m, w, l); return 0; }
    if (m == WM_CHAR && (w == VK_RETURN || w == 27)) return 0;
    return CallWindowProcW(gSearchOrig, h, m, w, l);
}

LRESULT CALLBACK BrowserProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            gBrowser = hwnd;
            gBSearch = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 0, 0, hwnd, (HMENU)ID_B_SEARCH, gInst, nullptr);
            SendMessageW(gBSearch, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search (name, vendor, category)");
            gSearchOrig = (WNDPROC)SetWindowLongPtrW(gBSearch, GWLP_WNDPROC, (LONG_PTR)SearchProc);
            gBList = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP,
                                     0, 0, 0, 0, hwnd, (HMENU)ID_B_LIST, gInst, nullptr);
            ListView_SetExtendedListViewStyle(gBList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            SetWindowTheme(gBList, L"Explorer", nullptr);
            const wchar_t *cols[3] = {L"Name", L"Vendor", L"Category"};
            for (int i = 0; i < 3; ++i) {
                LVCOLUMNW c{};
                c.mask = LVCF_TEXT | LVCF_WIDTH;
                c.cx = S(150);
                c.pszText = (LPWSTR)cols[i];
                ListView_InsertColumn(gBList, i, &c);
            }
            gBStatus = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, (HMENU)ID_B_STATUS, gInst, nullptr);
            gBRescan = CreateWindowExW(0, L"BUTTON", L"Rescan", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, hwnd, (HMENU)ID_B_RESCAN, gInst, nullptr);
            gBAdd = CreateWindowExW(0, L"BUTTON", L"Add", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)ID_B_ADD, gInst, nullptr);
            gBClose = CreateWindowExW(0, L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, hwnd, (HMENU)ID_B_CLOSE, gInst, nullptr);
            for (HWND c : {gBSearch, gBList, gBStatus, gBRescan, gBAdd, gBClose}) SendMessageW(c, WM_SETFONT, (WPARAM)gFont, TRUE);
            layoutBrowser();
            fillBrowser();
            if (gScanner.scanning()) browserStatus(L"Scanning plug-ins…");
            else browserIdleStatus();
            SetFocus(gBSearch);
            return 0;
        }
        case WM_SIZE:
            layoutBrowser();
            return 0;
        case WM_GETMINMAXINFO:
            ((MINMAXINFO *)lp)->ptMinTrackSize = {S(480), S(320)};
            return 0;
        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case ID_B_SEARCH: if (HIWORD(wp) == EN_CHANGE) fillBrowser(); return 0;
                case ID_B_ADD: addFromBrowser(); return 0;
                case ID_B_RESCAN:
                    gScanner.start(gMain, WM_SCAN, true);
                    browserStatus(L"Scanning plug-ins…");
                    return 0;
                case IDOK: addFromBrowser(); return 0;
                case IDCANCEL:
                case ID_B_CLOSE: DestroyWindow(hwnd); return 0;
            }
            break;
        case WM_NOTIFY: {
            auto *nm = (NMHDR *)lp;
            if (nm->idFrom == ID_B_LIST && nm->code == NM_DBLCLK) { addFromBrowser(); return 0; }
            break;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            gBrowser = nullptr;
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void openBrowser() {
    if (gBrowser) { SetForegroundWindow(gBrowser); return; }
    RECT mr;
    GetWindowRect(gMain, &mr);
    CreateWindowExW(0, L"PRBrowser", L"Add Plug-in", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, mr.left + S(40), mr.top + S(60),
                    S(620), S(520), gMain, nullptr, gInst, nullptr);
    ShowWindow(gBrowser, SW_SHOW);
}

// ---------------------------------------------------------------- main window
void createFonts() {
    for (HFONT f : {gFont, gFontBold, gFontSmall, gFontBig, gFontTitle, gFontLogo, gFontCaps})
        if (f) DeleteObject(f);
    auto mk = [](int pt, int weight) {
        return CreateFontW(-MulDiv(pt, gDpi, 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    };
    gFont = mk(10, FW_NORMAL);
    gFontBold = mk(11, FW_SEMIBOLD);
    gFontSmall = mk(9, FW_NORMAL);
    gFontBig = mk(10, FW_BOLD);
    gFontTitle = mk(11, FW_BOLD);
    gFontLogo = mk(17, FW_HEAVY);
    gFontCaps = mk(9, FW_BOLD);
}

void applyFonts() {
    for (HWND c : {gModeCombo, gSrcCombo, gOutCombo}) {
        SendMessageW(c, WM_SETFONT, (WPARAM)gFont, TRUE);
        SendMessageW(c, CB_SETITEMHEIGHT, (WPARAM)-1, S(26));
        SendMessageW(c, CB_SETITEMHEIGHT, 0, S(26));
    }
    SendMessageW(gList, LB_SETITEMHEIGHT, 0, itemHeight());
}

/// Rebuilds the cached face for the current size and layout.
void rebuildFace(int w, int h) {
    if (w <= 0 || h <= 0) return;
    HDC screen = GetDC(gMain);
    if (!gBgDC) gBgDC = CreateCompatibleDC(screen);
    if (gBgBmp) { SelectObject(gBgDC, gBgOld); DeleteObject(gBgBmp); }
    gBgBmp = CreateCompatibleBitmap(screen, w, h);
    gBgOld = SelectObject(gBgDC, gBgBmp);
    ReleaseDC(gMain, screen);
    gFace.scale96 = gDpi;
    gFace.plaqueH = S(32);
    gFace.chainHint = L"System audio → top to bottom → Output";
    gFace.version = L"v" + updater::currentVersion();
    gFace.updateText = !gUpdateBusy.empty() ? gUpdateBusy : gUpdate ? L"Update " + gUpdate->version : L"";
    theme::paintFace(gBgDC, w, h, gFace, gFontTitle, gFontSmall, gFontLogo, gFont);
    // the "Gain" caption over the knob
    RECT g{gFace.output.left, 0, gFace.output.right, 0};
    RECT kr;
    GetWindowRect(gGain, &kr);
    MapWindowPoints(nullptr, gMain, (POINT *)&kr, 2);
    g.top = kr.top - S(22);
    g.bottom = kr.top - S(2);
    SetBkMode(gBgDC, TRANSPARENT);
    SetTextColor(gBgDC, theme::kInk);
    SelectObject(gBgDC, gFontTitle);
    DrawTextW(gBgDC, L"Gain", -1, &g, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
}

void layoutMain(int w, int h) {
    if (w <= 0 || h <= 0) return;
    int m = S(22);
    bool cable = !apoMode();
    // top band, a two-row grid (labels in one column, combos in the next, everything vertically centred):
    //   [BYPASS]  MODE      [mode combo]                         status
    //             APPLY TO  [device combo]   (cable: SOURCE [source combo])
    RECT cr;
    GetWindowRect(gModeCombo, &cr); // closed height of a drop-down list = its edit field
    int rh = std::max(S(30), (int)(cr.bottom - cr.top));
    int y1 = S(14), y2 = y1 + rh + S(8);
    MoveWindow(gBypassBtn, m, y1, S(100), rh, TRUE);
    // label column just as wide as its longest caption
    auto capW = [](const wchar_t *t) {
        HDC dc = GetDC(gMain);
        HGDIOBJ old = SelectObject(dc, gFontCaps);
        SIZE sz{};
        GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
        SelectObject(dc, old);
        ReleaseDC(gMain, dc);
        return (int)sz.cx;
    };
    int lx = m + S(100) + S(18), lw = std::max({capW(L"MODE"), capW(L"APPLY TO"), capW(L"OUTPUT")}) + S(10), cx = lx + lw;
    int cw = std::clamp(w - m - cx - S(190), S(250), S(340));
    MoveWindow(gModeLabel, lx, y1, lw, rh, TRUE);
    MoveWindow(gModeCombo, cx, y1, cw, S(300), TRUE);
    int sx = cx + cw + S(16);
    MoveWindow(gStatus, sx, y1, std::max(S(40), w - m - sx), rh, TRUE);
    MoveWindow(gOutLabel, lx, y2, lw, rh, TRUE);
    MoveWindow(gOutCombo, cx, y2, cw, S(300), TRUE);
    ShowWindow(gSrcLabel, cable ? SW_SHOW : SW_HIDE);
    ShowWindow(gSrcCombo, cable ? SW_SHOW : SW_HIDE);
    if (cable) {
        int x2 = cx + cw + S(18), sw = capW(L"SOURCE") + S(10);
        MoveWindow(gSrcLabel, x2, y2, sw, rh, TRUE);
        MoveWindow(gSrcCombo, x2 + sw, y2, std::max(S(160), w - m - x2 - sw), S(300), TRUE);
    }
    SetWindowTextW(gOutLabel, cable ? L"OUTPUT" : L"APPLY TO");
    InvalidateRect(gOutLabel, nullptr, FALSE);
    int topBottom = y2 + rh + S(12);
    gFace.top = RECT{0, 0, w, topBottom};
    int y = topBottom + S(12);
    if (!gBannerText.empty()) {
        MoveWindow(gBanner, m, y, w - 2 * m, S(52), TRUE);
        y += S(62);
    }
    int footH = S(50);
    gFace.footer = RECT{0, h - footH, w, h};
    int bodyBottom = h - footH - S(14);
    int outW = S(210);
    gFace.output = RECT{w - m - outW, y, w - m, bodyBottom};
    gFace.chain = RECT{m, y, gFace.output.left - S(14), bodyBottom};
    // chain module: plaque, list, add button
    RECT c = gFace.chain;
    int listTop = c.top + S(12) + S(32) + S(12);
    int addH = S(44);
    MoveWindow(gList, c.left + S(12), listTop, c.right - c.left - S(24), std::max(S(40), (int)c.bottom - S(12) - addH - S(8) - listTop), TRUE);
    MoveWindow(gBtnAdd, c.left + S(14), c.bottom - S(12) - addH, c.right - c.left - S(28), addH, TRUE);
    // output module: plaque, "Gain", knob, value, meters
    RECT o = gFace.output;
    int kd = S(92);
    int ky = o.top + S(12) + S(32) + S(36);
    MoveWindow(gGain, (o.left + o.right - kd) / 2, ky, kd, kd, TRUE);
    MoveWindow(gGainLabel, o.left + S(12), ky + kd + S(2), o.right - o.left - S(24), S(22), TRUE);
    int my = ky + kd + S(34);
    int mw = S(150);
    MoveWindow(gMeter, (o.left + o.right - mw) / 2, my, mw, std::max(S(80), (int)o.bottom - S(14) - my), TRUE);
    rebuildFace(w, h);
    InvalidateRect(gMain, nullptr, FALSE);
    for (HWND hc = GetWindow(gMain, GW_CHILD); hc; hc = GetWindow(hc, GW_HWNDNEXT)) InvalidateRect(hc, nullptr, TRUE);
}

void setGainLabel() {
    wchar_t b[64];
    swprintf(b, 64, L"%+.1f dB", gGainDb);
    SetWindowTextW(gGainLabel, b);
    InvalidateRect(gGainLabel, nullptr, FALSE);
}

void toggleBypass() {
    gEngine.bypassAll = !gEngine.bypassAll;
    if (apoMode()) gApo.setBypass(gEngine.bypassAll);
    InvalidateRect(gBypassBtn, nullptr, FALSE);
    updateStatus();
    saveSettings();
}

void tick() {
    static unsigned n = 0;
    ++n;
    for (auto &s : gSlots)
        if (s->plug) vst3_idle(s->plug);
    if (apoMode()) {
        // meters and other output parameters computed by the APO's instances -> the mirrors' editors
        for (auto &ev : gApo.takeOutputs())
            for (auto &s : gSlots)
                if (s->uid == ev.uid && s->plug) { vst3_set_controller_param(s->plug, ev.id, ev.value); break; }
        if (n % 15 == 0)
            for (auto &s : gSlots) {
                prapo::SlotStatus st{};
                s->apoKnown = gApo.alive() && gApo.slotStatus(s->uid, st);
                if (s->apoKnown) {
                    s->apoCode = st.state;
                    s->apoLast = st.lastStatus;
                    s->apoRenders = st.renders;
                    s->apoErrors = st.errors;
                    s->apoError.assign(st.error, strnlen(st.error, sizeof st.error));
                }
            }
    }
    if (n % 2 == 0) {
        float in[4] = {gEngine.inPeak[0].exchange(0), gEngine.inPeak[1].exchange(0), gEngine.outPeak[0].exchange(0), gEngine.outPeak[1].exchange(0)};
        if (apoMode()) gApo.takePeaks(in);
        bool changed = false;
        for (int i = 0; i < 4; ++i) {
            float v = std::max(in[i], gMeterDisp[i] * 0.86f);
            if (v < 1e-4f) v = 0;
            if (v != gMeterDisp[i]) { gMeterDisp[i] = v; changed = true; }
        }
        if (changed) InvalidateRect(gMeter, nullptr, FALSE);
    }
    if (n % 15 == 0) {
        static std::vector<std::wstring> last;
        std::vector<std::wstring> now;
        for (auto &s : gSlots) now.push_back(slotLook(*s).text);
        if (now != last) { last = now; InvalidateRect(gList, nullptr, FALSE); }
        updateStatus();
    }
    if (gEngine.deviceLost.exchange(false)) {
        logf("device lost; restarting");
        SetTimer(gMain, TIMER_RESTART, 700, nullptr);
    }
    if (n % (60 * 20) == 0 && gStateDirty) saveChain();
    // APO mode: an APO that starts later (the engine only runs it while the device plays) loads the chain file,
    // so edits must reach the file soon, not only on the 20 s autosave.
    if (apoMode() && gStateDirty && gLastEditMs && GetTickCount64() - gLastEditMs > 600) { gLastEditMs = 0; saveChain(); }
    static const bool debugStats = GetFileAttributesW((exeDir() + L"\\debug.flag").c_str()) != INVALID_FILE_ATTRIBUTES;
    if (debugStats && n % 120 == 0 && apoMode()) {
        logf("apo: alive %d rate %u block %u applied %d | in %.4f %.4f out %.4f %.4f", gApo.alive(), gApo.sampleRate(), gApo.maxFrames(),
             gApo.chainApplied(), gMeterDisp[0], gMeterDisp[1], gMeterDisp[2], gMeterDisp[3]);
    }
    if (debugStats && n % 120 == 0 && gEngine.running()) {
        logf("stats: captured %llu callbacks %llu underruns %llu overruns %llu | in %.4f %.4f out %.4f %.4f | default=%s",
             (unsigned long long)gEngine.capturedFrames.load(), (unsigned long long)gEngine.callbacks.load(), (unsigned long long)gEngine.underruns.load(),
             (unsigned long long)gEngine.overruns.load(), gMeterDisp[0], gMeterDisp[1], gMeterDisp[2], gMeterDisp[3],
             defaultRenderDeviceId() == gSrcId ? "cable" : "other");
    }
}

void shutdown() {
    for (auto &s : gSlots) closeEditor(*s);
    saveChain();
    saveSettings();
    gEngine.stop();
    // Hand Windows back to the real device so sound keeps working while PluginRack is closed.
    if (!apoMode() && deviceExists(gOutId) && defaultRenderDeviceId() == gSrcId) setDefaultRenderDevice(gOutId);
    for (auto &s : gSlots)
        if (s->plug) { vst3_unload(s->plug); s->plug = nullptr; }
    // Skip global destructors: some plugins crash in their own teardown threads.
    TerminateProcess(GetCurrentProcess(), 0);
}

/// Repaints the footer after the update state changed.
void refreshFooter() {
    RECT rc;
    GetClientRect(gMain, &rc);
    rebuildFace(rc.right, rc.bottom);
    InvalidateRect(gMain, &gFace.footer, FALSE);
}

void openReleasePage() {
    ShellExecuteW(gMain, L"open", gUpdate && !gUpdate->page.empty() ? gUpdate->page.c_str() : L"https://github.com/producer-dk/PluginRack/releases/latest",
                  nullptr, nullptr, SW_SHOWNORMAL);
}

/// The footer's update pill: installed copies download, verify and run the installer; portable copies open the page.
void onUpdateClicked() {
    if (!gUpdate || !gUpdateBusy.empty()) return;
    bool canInstall = updater::installedCopy() && !gUpdate->sigUrl.empty();
    std::wstring title = korean() ? L"dk PLUG-IN-RACK " + gUpdate->version + L" 버전이 나왔어요" : L"dk PLUG-IN-RACK " + gUpdate->version + L" is available";
    std::wstring body = korean() ? L"지금 버전은 " + updater::currentVersion() + L"이에요. " : L"You have " + updater::currentVersion() + L". ";
    body += canInstall ? tr(L"The update is downloaded and its signature checked, then dk PLUG-IN-RACK closes, installs it and opens again. "
                            L"Windows asks for permission once, and sound pauses for a few seconds. Your chain and settings are kept.",
                            L"업데이트를 받아 서명을 확인한 뒤, dk PLUG-IN-RACK이 닫히고 설치한 다음 다시 열려요. "
                            L"Windows가 한 번 권한을 묻고, 소리가 몇 초 멈춰요. 체인과 설정은 그대로 유지돼요.")
                       : updater::installedCopy() ? tr(L"This release has to be installed from its download page.", L"이 버전은 다운로드 페이지에서 받아 설치해 주세요.")
                                                  : tr(L"This copy runs from a folder (zip), so download the new version from the release page.",
                                                       L"지금 폴더(zip)에서 실행 중이라, 릴리스 페이지에서 새 버전을 받아 주세요.");
    TASKDIALOG_BUTTON buttons[] = {{1001, tr(L"Install now", L"지금 설치")}, {1002, tr(L"Release page", L"릴리스 페이지")}};
    TASKDIALOGCONFIG d{};
    d.cbSize = sizeof d;
    d.hwndParent = gMain;
    d.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_USE_COMMAND_LINKS;
    d.pszWindowTitle = tr(L"Update", L"업데이트");
    d.pszMainInstruction = title.c_str();
    d.pszContent = body.c_str();
    d.pButtons = canInstall ? buttons : buttons + 1;
    d.cButtons = canInstall ? 2 : 1;
    d.nDefaultButton = canInstall ? 1001 : 1002;
    d.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    int pressed = 0;
    if (FAILED(TaskDialogIndirect(&d, &pressed, nullptr, nullptr))) return;
    if (pressed == 1002) openReleasePage();
    if (pressed != 1001) return;
    gUpdateBusy = tr(L"Downloading…", L"받는 중…");
    refreshFooter();
    updater::downloadAsync(gMain, WM_UPDATE_DL, *gUpdate);
}

void onUpdateProgress(WPARAM wp, LPARAM lp) {
    if (wp <= 100) {
        gUpdateBusy = tr(L"Downloading ", L"받는 중 ") + std::to_wstring(wp) + L"%";
        refreshFooter();
        return;
    }
    std::unique_ptr<std::wstring> text((std::wstring *)lp);
    if (wp == updater::kDownloaded) {
        gUpdateBusy = tr(L"Installing…", L"설치 중…");
        refreshFooter();
        std::wstring error;
        if (updater::runInstaller(gMain, *text, error)) {
            logf("update installer started, quitting");
            shutdown(); // the installer replaces the files and starts the app again
            return;
        }
        gUpdateBusy.clear();
        refreshFooter();
        if (!error.empty()) MessageBoxW(gMain, error.c_str(), tr(L"Update", L"업데이트"), MB_ICONWARNING);
        else { // the UAC prompt was declined (or Windows cancelled it): say so instead of silently going back
            logf("update installer: UAC declined");
            MessageBoxW(gMain,
                        tr(L"The update wasn't installed because Windows' permission prompt was declined.\n\n"
                           L"Click the Update button at the bottom to try again.",
                           L"Windows 권한 요청이 취소돼서 업데이트를 설치하지 않았어요.\n\n"
                           L"다시 하려면 화면 아래 Update 버튼을 눌러 주세요."),
                        tr(L"Update", L"업데이트"), MB_ICONINFORMATION);
        }
        return;
    }
    gUpdateBusy.clear();
    refreshFooter();
    std::wstring msg = *text + tr(L"\n\nOpen the release page to download it yourself?", L"\n\n릴리스 페이지를 열어 직접 받을까요?");
    if (MessageBoxW(gMain, msg.c_str(), tr(L"Update", L"업데이트"), MB_ICONWARNING | MB_YESNO) == IDYES) openReleasePage();
}

HRESULT CALLBACK aboutLinkClicked(HWND dialog, UINT notification, WPARAM, LPARAM, LONG_PTR) {
    if (notification == TDN_HYPERLINK_CLICKED)
        ShellExecuteW(dialog, L"open", producerYouTube, nullptr, nullptr, SW_SHOWNORMAL);
    return S_OK;
}

void showAbout(HWND owner) {
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof(dialog);
    dialog.hwndParent = owner;
    dialog.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION;
    dialog.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    dialog.pszWindowTitle = tr(L"About dk PLUG-IN-RACK", L"dk PLUG-IN-RACK 정보");
    dialog.pszMainInstruction = productName;
    dialog.pszContent = tr(L"Made by Producer dk\nAudio reviews and music production\n<a href=\"youtube\">Producer dk YouTube</a>",
                           L"만든 사람: Producer dk\n오디오 리뷰와 음악 제작\n<a href=\"youtube\">Producer dk YouTube</a>");
    dialog.pfCallback = aboutLinkClicked;
    TaskDialogIndirect(&dialog, nullptr, nullptr, nullptr);
}

/// Combo boxes: the closed field is a dark well, the drop-down rows dark with a brass selection.
void drawComboItem(const DRAWITEMSTRUCT *d) {
    RECT r = d->rcItem;
    bool field = d->itemState & ODS_COMBOBOXEDIT;
    bool sel = (d->itemState & ODS_SELECTED) && !field;
    HBRUSH bg = CreateSolidBrush(field ? theme::kWell : (sel ? theme::rgb(0x23477d) : theme::kListBg));
    FillRect(d->hDC, &r, bg);
    DeleteObject(bg);
    if (d->itemID == (UINT)-1) return;
    wchar_t t[512] = {0};
    if (SendMessageW(d->hwndItem, CB_GETLBTEXTLEN, d->itemID, 0) < 511) SendMessageW(d->hwndItem, CB_GETLBTEXT, d->itemID, (LPARAM)t);
    SetBkMode(d->hDC, TRANSPARENT);
    SetTextColor(d->hDC, sel ? theme::kBrassHi : theme::kInk);
    SelectObject(d->hDC, gFont);
    RECT tr{r.left + S(8), r.top, r.right - S(4), r.bottom};
    DrawTextW(d->hDC, t, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
}

/// Owner-drawn statics: labels (brass), status (LED + text), gain value, warning banner.
void drawStatic(const DRAWITEMSTRUCT *d) {
    RECT r = d->rcItem;
    HDC mem = CreateCompatibleDC(d->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(d->hDC, std::max(1, (int)r.right), std::max(1, (int)r.bottom));
    HGDIOBJ old = SelectObject(mem, bmp);
    blitBg(mem, d->hwndItem, r);
    wchar_t t[1024] = {0};
    GetWindowTextW(d->hwndItem, t, 1024);
    SetBkMode(mem, TRANSPARENT);
    HWND h = d->hwndItem;
    if (h == gStatus) {
        std::wstring s = t;
        bool active = statusActive();
        COLORREF led = s.rfind(L"⚠", 0) == 0 ? theme::kLedError
                     : !active                ? theme::kLedIdle
                     : gEngine.bypassAll      ? theme::kLedWarn
                                              : theme::kLedOn;
        if (!s.empty() && (s[0] == L'●' || s[0] == L'○' || s[0] == L'⚠')) s = s.substr(1);
        while (!s.empty() && s[0] == L' ') s = s.substr(1);
        if (gEngine.bypassAll && active) s = L"Bypassed · " + s;
        SelectObject(mem, gFontSmall);
        SIZE sz{};
        GetTextExtentPoint32W(mem, s.c_str(), (int)s.size(), &sz);
        int tw = std::min<int>(sz.cx, r.right - S(20));
        RECT tr{r.right - tw, r.top, r.right, r.bottom};
        SetTextColor(mem, theme::kInkDim);
        DrawTextW(mem, s.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS | DT_NOPREFIX);
        theme::drawLed(mem, tr.left - S(10), (r.top + r.bottom) / 2, S(9), led, led != theme::kLedIdle);
    } else if (h == gGainLabel) {
        SelectObject(mem, gFont);
        SetTextColor(mem, theme::kInk);
        DrawTextW(mem, t, -1, &r, DT_SINGLELINE | DT_CENTER | DT_VCENTER);
    } else if (h == gBanner) {
        HBRUSH b = CreateSolidBrush(theme::rgb(0x3a2a10));
        HPEN pen = CreatePen(PS_SOLID, 1, theme::kBrass);
        HGDIOBJ ob = SelectObject(mem, b), op = SelectObject(mem, pen);
        RoundRect(mem, r.left, r.top, r.right, r.bottom, S(12), S(12));
        SelectObject(mem, ob);
        SelectObject(mem, op);
        DeleteObject(b);
        DeleteObject(pen);
        RECT tr{r.left + S(14), r.top + S(6), r.right - S(14), r.bottom - S(6)};
        SelectObject(mem, gFontSmall);
        SetTextColor(mem, theme::kBrassHi);
        RECT calc = tr;
        DrawTextW(mem, t, -1, &calc, DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
        int off = std::max(0, (int)((tr.bottom - tr.top) - (calc.bottom - calc.top)) / 2);
        tr.top += off;
        DrawTextW(mem, t, -1, &tr, DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
    } else { // brass caption labels, right-aligned against their field
        SelectObject(mem, gFontCaps);
        SetTextColor(mem, theme::kBrass);
        RECT tr{r.left, r.top, r.right - S(8), r.bottom};
        DrawTextW(mem, t, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
    }
    BitBlt(d->hDC, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            gMain = hwnd;
            gDpi = GetDpiForWindow(hwnd);
            createFonts();
            auto mk = [&](const wchar_t *cls, const wchar_t *text, DWORD style, int id) {
                return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)id, gInst, nullptr);
            };
            gBypassBtn = mk(L"BUTTON", L"BYPASS", BS_OWNERDRAW | WS_TABSTOP, ID_BYPASS);
            gStatus = mk(L"STATIC", L"", SS_OWNERDRAW, 0);
            gModeLabel = mk(L"STATIC", L"MODE", SS_OWNERDRAW, 0);
            const DWORD comboStyle = CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP;
            gModeCombo = mk(WC_COMBOBOXW, L"", comboStyle, ID_MODE);
            gSrcLabel = mk(L"STATIC", L"SOURCE", SS_OWNERDRAW, 0);
            gSrcCombo = mk(WC_COMBOBOXW, L"", comboStyle, ID_SRC);
            gOutLabel = mk(L"STATIC", L"OUTPUT", SS_OWNERDRAW, 0);
            gOutCombo = mk(WC_COMBOBOXW, L"", comboStyle, ID_OUT);
            for (HWND c : {gModeCombo, gSrcCombo, gOutCombo}) SetWindowTheme(c, L"DarkMode_CFD", nullptr);
            gMeter = mk(L"PRMeter", L"", 0, 0);
            gGainLabel = mk(L"STATIC", L"", SS_OWNERDRAW, 0);
            gGain = mk(L"PRKnob", L"", WS_TABSTOP, ID_GAIN);
            gBanner = mk(L"STATIC", L"", SS_NOTIFY | SS_OWNERDRAW, ID_BANNER);
            ShowWindow(gBanner, SW_HIDE);
            gList = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | LBS_OWNERDRAWFIXED | LBS_NOTIFY |
                                    LBS_NOINTEGRALHEIGHT | LBS_WANTKEYBOARDINPUT, 0, 0, 0, 0, hwnd, (HMENU)ID_LIST, gInst, nullptr);
            SetWindowTheme(gList, L"DarkMode_Explorer", nullptr); // dark scroll bar
            SetWindowSubclass(gList, ListSubclass, 1, 0);
            gEmpty = mk(L"STATIC", L"", 0, 0);
            ShowWindow(gEmpty, SW_HIDE);
            gBtnAdd = mk(L"BUTTON", L"Add Plug-in", BS_OWNERDRAW | WS_TABSTOP, ID_ADD);
            // row actions live in each row now; these stay as (hidden) command targets
            gBtnEdit = mk(L"BUTTON", L"Edit", 0, ID_EDIT);
            gBtnToggle = mk(L"BUTTON", L"On/Off", 0, ID_TOGGLE);
            gBtnUp = mk(L"BUTTON", L"Move up", 0, ID_UP);
            gBtnDown = mk(L"BUTTON", L"Move down", 0, ID_DOWN);
            gBtnRemove = mk(L"BUTTON", L"Remove", 0, ID_REMOVE);
            for (HWND b : {gBtnEdit, gBtnToggle, gBtnUp, gBtnDown, gBtnRemove}) ShowWindow(b, SW_HIDE);
            applyFonts();
            setGainLabel();
            return 0;
        }
        case WM_SIZE:
            layoutMain(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_GETMINMAXINFO:
            ((MINMAXINFO *)lp)->ptMinTrackSize = {S(820), S(600)};
            return 0;
        case WM_DPICHANGED: {
            gDpi = HIWORD(wp);
            createFonts();
            applyFonts();
            auto *r = (RECT *)lp;
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_MEASUREITEM: {
            auto *mi = (MEASUREITEMSTRUCT *)lp;
            mi->itemHeight = mi->CtlType == ODT_COMBOBOX ? S(26) : itemHeight();
            return TRUE;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            if (gBgDC) BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left, ps.rcPaint.bottom - ps.rcPaint.top, gBgDC,
                              ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SETCURSOR:
            if ((HWND)wp == hwnd && LOWORD(lp) == HTCLIENT) {
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(hwnd, &pt);
                if (PtInRect(&gFace.youtube, pt) || PtInRect(&gFace.instagram, pt) || PtInRect(&gFace.brand, pt) || PtInRect(&gFace.update, pt)) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
            }
            break;
        case WM_LBUTTONUP: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (PtInRect(&gFace.youtube, pt)) ShellExecuteW(hwnd, L"open", producerYouTube, nullptr, nullptr, SW_SHOWNORMAL);
            else if (PtInRect(&gFace.instagram, pt)) ShellExecuteW(hwnd, L"open", producerInstagram, nullptr, nullptr, SW_SHOWNORMAL);
            else if (PtInRect(&gFace.brand, pt)) showAbout(hwnd);
            else if (PtInRect(&gFace.update, pt)) onUpdateClicked();
            return 0;
        }
        case WM_DRAWITEM: {
            auto *d = (DRAWITEMSTRUCT *)lp;
            if (d->CtlID == ID_LIST) { drawChainItem(d); return TRUE; }
            if (d->CtlType == ODT_COMBOBOX) { drawComboItem(d); return TRUE; }
            if (d->CtlType == ODT_STATIC) { drawStatic(d); return TRUE; }
            if (d->CtlID == ID_BYPASS || d->CtlID == ID_ADD) {
                RECT r = d->rcItem;
                HDC mem = CreateCompatibleDC(d->hDC);
                HBITMAP bmp = CreateCompatibleBitmap(d->hDC, r.right, r.bottom);
                HGDIOBJ old = SelectObject(mem, bmp);
                blitBg(mem, d->hwndItem, r);
                bool pressed = d->itemState & ODS_SELECTED;
                if (d->CtlID == ID_BYPASS)
                    theme::drawButton(mem, r, L"BYPASS", gFontBig, true, gEngine.bypassAll, pressed, gDpi);
                else
                    theme::drawAddButton(mem, r, L"Add Plug-in", gFontBold, pressed, gDpi);
                if ((d->itemState & ODS_FOCUS) && !(d->itemState & ODS_NOFOCUSRECT)) {
                    RECT f = r;
                    InflateRect(&f, -S(4), -S(4));
                    DrawFocusRect(mem, &f);
                }
                BitBlt(d->hDC, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old);
                DeleteObject(bmp);
                DeleteDC(mem);
                return TRUE;
            }
            break;
        }
        case WM_CTLCOLORLISTBOX: { // combo drop-down lists
            static HBRUSH dark = CreateSolidBrush(theme::kListBg);
            return (LRESULT)dark;
        }
        case WM_COMMAND: {
            int id = LOWORD(wp), code = HIWORD(wp);
            switch (id) {
                case ID_ABOUT: showAbout(hwnd); return 0;
                case ID_BYPASS: toggleBypass(); return 0;
                case ID_ADD: openBrowser(); return 0;
                case ID_EDIT: { int i = selectedSlot(); if (i >= 0) openEditor(*gSlots[i]); return 0; }
                case ID_TOGGLE: toggleSlot(selectedSlot()); return 0;
                case ID_UP: { int i = selectedSlot(); moveSlot(i, i - 1); return 0; }
                case ID_DOWN: { int i = selectedSlot(); moveSlot(i, i + 1); return 0; }
                case ID_REMOVE: removeSlot(selectedSlot()); return 0;
                case ID_BANNER:
                    if (code != STN_CLICKED) return 0;
                    if (apoMode()) {
                        if (ApoLink::available() && !gApoDevice.empty() && gApoDllMismatch) {
                            if (gApoDevices.size() > 1) installApo(L"", true); // "All outputs": put this build on all of them again
                            else if (deviceExists(gApoDevice)) installApo(gApoDevice);
                        } else if (ApoLink::available() && gApoDevice.empty()) {
                            std::wstring target = defaultRenderDeviceId();
                            if (!deviceExists(target) || looksVirtual(deviceNameFor(target)))
                                for (auto &d : gDevices)
                                    if (!looksVirtual(d.name)) { target = d.id; break; }
                            if (deviceExists(target)) installApo(target);
                        }
                    } else if (gSrcId.empty()) {
                        ShellExecuteW(hwnd, L"open", L"https://vb-audio.com/Cable/", nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    return 0;
                case ID_MODE:
                    if (code == CBN_SELCHANGE) {
                        Mode m = SendMessageW(gModeCombo, CB_GETCURSEL, 0, 0) == 0 ? Mode::Apo : Mode::Cable;
                        if (m == gMode) return 0;
                        if (m == Mode::Cable) neutralizeApo();
                        gMode = m;
                        if (m == Mode::Cable) chooseDevices(defaultRenderDeviceId());
                        setBanner(L"");
                        fillCombos();
                        RECT rc;
                        GetClientRect(hwnd, &rc);
                        layoutMain(rc.right, rc.bottom);
                        startEngine();
                    }
                    return 0;
                case ID_SRC:
                case ID_OUT:
                    if (code == CBN_SELCHANGE) {
                        HWND c = (HWND)lp;
                        int k = (int)SendMessageW(c, CB_GETCURSEL, 0, 0);
                        if (k < 0) return 0;
                        LPARAM data = SendMessageW(c, CB_GETITEMDATA, k, 0);
                        bool allItem = id == ID_OUT && data == kAllOutputsItem;
                        size_t di = (size_t)data;
                        logf("combo %d selchange: item %d -> %s", id, k,
                             allItem ? "all outputs" : di < gDevices.size() ? narrow(gDevices[di].name).c_str() : "?");
                        if (!allItem && di >= gDevices.size()) return 0;
                        if (apoMode() && gApoSetupRunning) { fillCombos(); return 0; } // a selection made while applying
                        if (apoMode()) {
                            if (!ApoLink::available()) { // the banner says why (e.g. x64 build on Windows on ARM)
                                updateApoBanner();
                                fillCombos();
                                return 0;
                            }
                            if (allItem) {
                                if (apoOnAllOutputs() && !gApoDllMismatch) return 0;
                                std::wstring q = tr(
                                    L"Apply dk PLUG-IN-RACK to all outputs?\n\nEvery output device Windows lists now gets the plug-in "
                                    L"chain in its Windows audio effects settings, so the chain follows whichever output Windows plays "
                                    L"on (sound icon, Settings, or a device you switch to). Uninstalling the app restores the original "
                                    L"settings.\n\nWindows asks for admin rights once, and sound pauses for a moment while it's applied. "
                                    L"A device you plug in later needs this once more.",
                                    L"모든 출력에 dk PLUG-IN-RACK을 적용할까요?\n\n지금 Windows에 보이는 모든 출력 장치의 오디오 효과 설정에 "
                                    L"플러그인 체인을 넣어서, Windows가 어느 출력으로 재생하든(소리 아이콘, 설정, 장치 전환) 체인을 거치게 돼요. "
                                    L"앱을 제거하면 원래 설정으로 돌아가요.\n\nWindows가 관리자 권한을 한 번 묻고, 적용하는 동안 소리가 잠깐 멈춰요. "
                                    L"나중에 새로 연결한 장치에는 한 번 더 적용해야 해요.");
                                if (MessageBoxW(hwnd, q.c_str(), productName, MB_OKCANCEL | MB_ICONQUESTION) == IDOK) installApo(L"", true);
                                else fillCombos();
                                return 0;
                            }
                            std::wstring target = gDevices[di].id;
                            // already there, and only there
                            if (gApoDevices.size() == 1 && apoOn(target) && !gApoDllMismatch) return 0;
                            const wchar_t *others = gApoDevices.empty()       ? L""
                                                    : gApoDevices.size() > 1 ? tr(L"\nThe other outputs go back to their original settings.",
                                                                                  L"\n다른 출력들은 원래 설정으로 돌아가요.")
                                                                             : tr(L"\nThe device it's on now goes back to its original settings.",
                                                                                  L"\n지금 적용된 장치는 원래 설정으로 돌아가요.");
                            std::wstring q = korean()
                                ? L"\"" + gDevices[di].name + L"\"에 dk PLUG-IN-RACK을 적용할까요?\n\n이 장치의 Windows 오디오 효과 설정을 바꿔서, "
                                  L"이 장치로 재생되는 모든 소리가 플러그인 체인을 거치게 돼요. 앱을 제거하면 원래 설정으로 돌아가요.\n\n"
                                  L"Windows가 관리자 권한을 묻고, 적용하는 동안 소리가 잠깐 멈춰요." + std::wstring(others)
                                : L"Apply dk PLUG-IN-RACK to \"" + gDevices[di].name + L"\"?\n\nThis changes the device's Windows audio effects "
                                  L"settings, so everything played on it goes through the plug-in chain. Uninstalling the app restores the "
                                  L"original settings.\n\nWindows asks for admin rights, and sound pauses for a moment while it's applied." +
                                  std::wstring(others);
                            if (MessageBoxW(hwnd, q.c_str(), productName, MB_OKCANCEL | MB_ICONQUESTION) == IDOK) installApo(target);
                            else fillCombos();
                            return 0;
                        }
                        if (id == ID_SRC) {
                            std::wstring prevSrc = gSrcId;
                            gSrcId = gDevices[di].id;
                            if (gOutId == gSrcId) gOutId = prevSrc;
                        } else {
                            gOutId = gDevices[di].id;
                        }
                        chooseDevices(defaultRenderDeviceId());
                        fillCombos();
                        startEngine();
                    }
                    return 0;
            }
            break;
        }
        case WM_TIMER:
            if (wp == TIMER_TICK) tick();
            else if (wp == TIMER_DEVICES) { KillTimer(hwnd, TIMER_DEVICES); devicesChanged(); }
            else if (wp == TIMER_UPDATE) updater::checkAsync(hwnd, WM_UPDATE);
            else if (wp == TIMER_RESTART) { KillTimer(hwnd, TIMER_RESTART); devicesChanged(); if (!gEngine.running()) startEngine(); }
            return 0;
        case WM_DEVICES:
            SetTimer(hwnd, TIMER_DEVICES, 400, nullptr);
            return 0;
        case WM_UPDATE: {
            std::unique_ptr<updater::Release> r((updater::Release *)lp);
            if (gUpdateBusy.empty() && (!gUpdate || updater::newer(r->version, gUpdate->version) || r->sigUrl != gUpdate->sigUrl)) {
                gUpdate = std::move(r);
                refreshFooter();
            }
            return 0;
        }
        case WM_UPDATE_DL:
            onUpdateProgress(wp, lp);
            return 0;
        case WM_SCAN:
            if (wp == (WPARAM)-1) {
                gScanner.takeResults();
                fillBrowser();
                browserIdleStatus();
            } else {
                browserStatus(L"Scanning plug-ins… " + std::to_wstring(wp) + L" / " + std::to_wstring(lp));
            }
            return 0;
        case WM_CLOSE:
            shutdown();
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void registerClasses() {
    WNDCLASSEXW wc{sizeof wc};
    wc.hInstance = gInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(gInst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(gInst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);

    wc.lpfnWndProc = MainProc;
    wc.hbrBackground = nullptr; // painted from the cached face
    wc.lpszClassName = L"PluginRackMain";
    RegisterClassExW(&wc);

    wc.lpfnWndProc = BrowserProc;
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = L"PRBrowser";
    RegisterClassExW(&wc);

    wc.lpfnWndProc = EditorProc;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"PREditor";
    RegisterClassExW(&wc);

    WNDCLASSEXW mc{sizeof mc};
    mc.hInstance = gInst;
    mc.lpfnWndProc = MeterProc;
    mc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    mc.lpszClassName = L"PRMeter";
    RegisterClassExW(&mc);
    mc.lpfnWndProc = KnobProc;
    mc.style = CS_DBLCLKS;
    mc.lpszClassName = L"PRKnob";
    RegisterClassExW(&mc);
}

} // namespace

LONG WINAPI crashFilter(EXCEPTION_POINTERS *e) {
    void *addr = e->ExceptionRecord->ExceptionAddress;
    HMODULE mod = nullptr;
    wchar_t name[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)addr, &mod))
        GetModuleFileNameW(mod, name, MAX_PATH);
    logf("CRASH code 0x%08lX at %p (%s+0x%llx) thread %lu", e->ExceptionRecord->ExceptionCode, addr, narrow(name).c_str(),
         (unsigned long long)((char *)addr - (char *)mod), GetCurrentThreadId());
    return EXCEPTION_CONTINUE_SEARCH;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    gInst = inst;
    SetUnhandledExceptionFilter(crashFilter);
    {
        int argc = 0;
        LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argc >= 3 && wcscmp(argv[1], L"--set-default-output") == 0) {
            SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            bool ok = setDefaultRenderDeviceInProcess(argv[2]);
            TerminateProcess(GetCurrentProcess(), ok ? 0 : 1);
        }
        LocalFree(argv);
    }
    HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\PluginRack.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Two instances would capture each other's output; bring the running one forward instead.
        if (HWND w = FindWindowW(L"PluginRackMain", nullptr)) {
            ShowWindow(w, SW_RESTORE);
            SetForegroundWindow(w);
        }
        return 0;
    }
    (void)single;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(nullptr);
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_STANDARD_CLASSES | ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES | ICC_WIN95_CLASSES};
    InitCommonControlsEx(&icc);
    logf("PluginRack starting");

    loadSettings();
    if (!gModeSet) gMode = ApoLink::available() ? Mode::Apo : Mode::Cable;
    gEngine.masterGain = std::pow(10.f, gGainDb / 20);
    theme::startup();
    registerClasses();
    HWND hwnd = CreateWindowExW(0, L"PluginRackMain", productName, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                                MulDiv(980, GetDpiForSystem(), 96), MulDiv(680, GetDpiForSystem(), 96), nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
    COLORREF caption = theme::rgb(0x0e2c5c); // Windows 11: title bar in the face colour
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof caption);
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    logf("ui up"); gScanner.loadCache();
    gScanner.start(hwnd, WM_SCAN, false);
    logf("scan started"); gDevices = listRenderDevices();
    chooseDevices(defaultRenderDeviceId());
    fillCombos();
    logf("devices: %zu", gDevices.size()); restoreChain();
    refreshList(gSlots.empty() ? -1 : 0);
    logf("chain restored: %zu", gSlots.size()); startEngine();
    logf("startEngine returned"); watchDevices(hwnd, WM_DEVICES);
    SetTimer(hwnd, TIMER_TICK, 16, nullptr);
    updater::checkAsync(hwnd, WM_UPDATE);
    SetTimer(hwnd, TIMER_UPDATE, 24 * 60 * 60 * 1000, nullptr); // and once a day while it stays open

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        // Space toggles BYPASS while the main window is in front (not while typing or inside a plugin editor).
        if (m.message == WM_KEYDOWN && m.wParam == VK_SPACE && GetForegroundWindow() == gMain) {
            wchar_t cls[32] = {0};
            GetClassNameW(GetFocus(), cls, 32);
            if (_wcsicmp(cls, L"Edit") != 0 && _wcsicmp(cls, WC_COMBOBOXW) != 0) {
                toggleBypass();
                continue;
            }
        }
        if (m.message == WM_KEYUP && m.wParam == VK_SPACE && GetForegroundWindow() == gMain) continue;
        if (gBrowser && IsDialogMessageW(gBrowser, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
