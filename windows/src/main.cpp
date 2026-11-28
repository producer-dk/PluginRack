// dk PLUG-IN-RACK for Windows: system audio -> VST3 chain -> output device. Two ways to get there:
//   APO mode    the chain runs inside the Windows audio engine as an effect of the output device (apolink.h);
//               the app holds mirror instances for the editors.
//   Cable mode  Windows plays into a virtual cable, the app captures it, processes and plays it (audio.h).
#include "apolink.h"
#include "audio.h"
#include "common.h"
#include "scanner.h"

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

// ---------------------------------------------------------------- state
HINSTANCE gInst;
HWND gMain, gBypassBtn, gStatus, gSrcLabel, gSrcCombo, gOutLabel, gOutCombo, gMeter, gGainLabel, gGain;
HWND gBanner, gList, gEmpty, gBtnAdd, gBtnEdit, gBtnToggle, gBtnUp, gBtnDown, gBtnRemove;
HWND gBrowser;
HFONT gFont, gFontBold, gFontSmall, gFontBig;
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
std::wstring gApoDevice; // endpoint the APO is attached to (cached from the registry)
bool gApoDllMismatch = false; // the installed APO DLL cannot load on this Windows (see ApoLink::installedDllMismatch)
HWND gModeLabel, gModeCombo;
ULONGLONG gLastEditMs = 0; // APO mode: last editor edit (the chain file is saved shortly after)
bool apoMode() { return gMode == Mode::Apo; }

uint32_t newUid() {
    static std::mt19937 rng{std::random_device{}() ^ (unsigned)GetTickCount64()};
    uint32_t u;
    do u = rng(); while (!u);
    return u;
}

constexpr UINT WM_DEVICES = WM_APP + 1, WM_SCAN = WM_APP + 2;
constexpr UINT_PTR TIMER_TICK = 1, TIMER_DEVICES = 2, TIMER_RESTART = 3;
enum {
    ID_BYPASS = 100, ID_SRC, ID_OUT, ID_GAIN, ID_LIST, ID_ADD, ID_EDIT, ID_TOGGLE, ID_UP, ID_DOWN, ID_REMOVE, ID_BANNER, ID_MODE,
    ID_ABOUT,
    ID_B_SEARCH = 200, ID_B_LIST, ID_B_ADD, ID_B_RESCAN, ID_B_CLOSE, ID_B_STATUS,
};

const COLORREF kOrange = RGB(255, 149, 0), kGreen = RGB(52, 168, 83), kRed = RGB(217, 48, 37), kGray = RGB(128, 128, 128);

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

void refreshList(int select = -2) {
    int sel = select == -2 ? (int)SendMessageW(gList, LB_GETCURSEL, 0, 0) : select;
    SendMessageW(gList, WM_SETREDRAW, FALSE, 0);
    SendMessageW(gList, LB_RESETCONTENT, 0, 0);
    for (size_t i = 0; i < gSlots.size(); ++i) SendMessageW(gList, LB_ADDSTRING, 0, (LPARAM)i);
    if (sel >= (int)gSlots.size()) sel = (int)gSlots.size() - 1;
    if (sel >= 0) SendMessageW(gList, LB_SETCURSEL, sel, 0);
    SendMessageW(gList, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(gList, nullptr, TRUE);
    ShowWindow(gEmpty, gSlots.empty() ? SW_SHOW : SW_HIDE);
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
        std::wstring m = L"플러그인을 불러오지 못했어요.\n\n" + widen(info.name) + L"\n" + widen(err);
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
    if (!s.plug) return;
    if (s.editor) {
        ShowWindow(s.editor, SW_RESTORE);
        SetForegroundWindow(s.editor);
        return;
    }
    double w = 0, h = 0;
    int resizable = 0;
    if (vst3_editor_create(s.plug, &w, &h, &resizable, editorResized, &s) != 0) {
        MessageBoxW(gMain, (widen(s.name) + L"에는 편집 화면이 없어요.").c_str(), productName, MB_ICONINFORMATION);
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
        MessageBoxW(gMain, (widen(s.name) + L" 편집 화면을 열 수 없어요.").c_str(), productName, MB_ICONWARNING);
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
        if (!ApoLink::available()) t = ApoLink::archProblem().empty() ? L"○ APO 구성 요소 없음" : L"○ 이 PC에 맞지 않는 버전이라 APO를 쓸 수 없어요";
        else if (gApoDevice.empty()) t = L"○ 아직 적용된 출력 장치 없음";
        else if (gApoDllMismatch) t = L"⚠ 적용된 APO가 이 PC와 맞지 않아 소리가 나지 않아요";
        else if (gApo.alive()) {
            swprintf(b, 256, L"● APO 동작 중   %.1f kHz · 블록 %u", gApo.sampleRate() / 1000.0, gApo.maxFrames());
            t = b;
        } else t = L"○ APO 대기 — 소리가 재생되면 동작해요";
    } else if (gEngine.running()) {
        wchar_t b[256];
        swprintf(b, 256, L"● 동작 중   %.1f kHz · 블록 %d", gEngine.sampleRate / 1000.0, gEngine.blockSize);
        t = b;
        if (gEngine.sourceRate != gEngine.sampleRate) {
            swprintf(b, 256, L" · 입력 %.1f kHz 변환", gEngine.sourceRate / 1000.0);
            t += b;
        }
    } else {
        t = gEngineError.empty() ? L"○ 정지" : L"○ 정지 — " + gEngineError;
    }
    wchar_t cur[512];
    GetWindowTextW(gStatus, cur, 512);
    if (t != cur) SetWindowTextW(gStatus, t.c_str());
}

void fillCombos() {
    SendMessageW(gModeCombo, CB_RESETCONTENT, 0, 0);
    SendMessageW(gModeCombo, CB_ADDSTRING, 0, (LPARAM)L"출력 장치에 바로 적용 (APO, 권장)");
    SendMessageW(gModeCombo, CB_ADDSTRING, 0, (LPARAM)L"가상 오디오 장치 경유 (VB-CABLE)");
    SendMessageW(gModeCombo, CB_SETCURSEL, apoMode() ? 0 : 1, 0);
    SendMessageW(gSrcCombo, CB_RESETCONTENT, 0, 0);
    SendMessageW(gOutCombo, CB_RESETCONTENT, 0, 0);
    int srcSel = -1, outSel = -1;
    if (apoMode()) {
        gApoDevice = ApoLink::installedDevice();
        gApoDllMismatch = !gApoDevice.empty() && ApoLink::installedDllMismatch();
        for (size_t i = 0; i < gDevices.size(); ++i) {
            auto &d = gDevices[i];
            bool on = !gApoDevice.empty() && _wcsicmp(d.id.c_str(), gApoDevice.c_str()) == 0;
            std::wstring label = d.name + (on ? L"   ✓ 적용 중" : L"") + (looksVirtual(d.name) ? L"  (가상 장치)" : L"");
            int k = (int)SendMessageW(gOutCombo, CB_ADDSTRING, 0, (LPARAM)label.c_str());
            SendMessageW(gOutCombo, CB_SETITEMDATA, k, (LPARAM)i);
            if (on) outSel = k;
        }
        SendMessageW(gOutCombo, CB_SETCURSEL, outSel, 0);
        return;
    }
    for (size_t i = 0; i < gDevices.size(); ++i) {
        auto &d = gDevices[i];
        std::wstring label = d.name + (looksVirtual(d.name) ? L"  (가상 장치)" : L"");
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
        setBanner(ApoLink::archProblem() + L" 지금은 위의 처리 방식을 \"가상 오디오 장치 경유\"로 바꿔서 쓸 수 있어요.");
    else if (!ApoLink::available())
        setBanner(L"APO 구성 요소(PluginRackAPO.dll, PluginRackAPOSetup.exe)가 PluginRack.exe 옆에 없어요. dk PLUG-IN-RACK을 다시 설치하거나 "
                  L"위의 처리 방식을 \"가상 오디오 장치 경유\"로 바꿔 주세요.");
    else if (gApoDevice.empty())
        setBanner(L"dk PLUG-IN-RACK이 아직 어떤 출력 장치에도 적용되지 않았어요. 위의 \"적용 장치\"에서 고르거나 이 배너를 누르면 "
                  L"지금 기본 출력 장치에 적용해요(관리자 권한 필요).");
    else if (gApoDllMismatch)
        setBanner(L"\"" + deviceNameFor(gApoDevice) + L"\"에 적용된 APO 파일이 이 PC의 Windows와 맞지 않아 이 장치에서 소리가 나지 않아요. "
                  L"이 배너를 누르면 이 버전으로 다시 적용해요(관리자 권한 필요).");
    else if (!gApo.isOpen())
        setBanner(L"공유 상태 폴더(C:\\ProgramData\\PluginRack)를 열 수 없어요. 적용 장치를 다시 골라 APO를 다시 설치해 주세요.");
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
    fillCombos();
    updateApoBanner();
    updateStatus();
    InvalidateRect(gList, nullptr, FALSE);
    saveSettings();
}

void installApo(const std::wstring &endpointId) {
    std::wstring name = deviceNameFor(endpointId);
    setBanner(L"\"" + name + L"\"에 적용하는 중… (Windows 소리가 잠깐 끊겨요)");
    UpdateWindow(gMain);
    int code = ApoLink::runSetup(gMain, L"--install \"" + endpointId + L"\" --quiet");
    if (code > 0)
        MessageBoxW(gMain, (L"\"" + name + L"\"에 적용하지 못했어요. 자세한 내용은 PluginRackAPOSetup.log에 있어요.").c_str(), productName, MB_ICONWARNING);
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
    for (auto &s : gSlots) s->prepared = false;
    {
        std::lock_guard<std::mutex> g(gEngine.chainMutex); // nothing is processed while devices change
        gEngine.chain.clear();
    }
    gEngine.stop();
    gEngineError.clear();
    if (gSrcId.empty()) {
        gEngineError = L"가상 오디오 장치 없음";
        setBanner(L"Windows 소리를 받을 가상 오디오 장치가 없어요. VB-CABLE(무료, vb-audio.com/Cable)을 설치한 뒤 "
                  L"dk PLUG-IN-RACK을 다시 열면 자동으로 연결돼요. 이 배너를 누르면 다운로드 페이지가 열려요.");
    } else if (gOutId.empty()) {
        gEngineError = L"출력 장치 없음";
        setBanner(L"소리를 내보낼 출력 장치(스피커, 헤드폰 등)가 없어요.");
    } else {
        bool routed = defaultRenderDeviceId() == gSrcId || setDefaultRenderDevice(gSrcId); // Windows plays into the cable
        std::wstring err;
        if (!gEngine.start(gSrcId, gOutId, err)) {
            gEngineError = err;
            logf("engine start failed: %s", narrow(err).c_str());
            setBanner(L"오디오를 시작하지 못했어요: " + err);
        } else if (!routed) {
            setBanner(L"Windows 기본 출력을 \"" + deviceNameFor(gSrcId) + L"\"(으)로 자동 전환하지 못했어요. 작업 표시줄의 소리 아이콘에서 "
                      L"직접 선택하면 Windows 소리가 dk PLUG-IN-RACK을 거쳐 나가요.");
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

LRESULT CALLBACK MeterProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg != WM_PAINT) return DefWindowProcW(hwnd, msg, wp, lp);
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mem, bmp);
    FillRect(mem, &rc, GetSysColorBrush(COLOR_WINDOW));
    SelectObject(mem, gFontSmall);
    SetBkMode(mem, TRANSPARENT);
    SetTextColor(mem, kGray);
    int labelW = S(34), gap = S(4), rowH = (rc.bottom - gap) / 2, barH = (rowH - S(2)) / 2;
    const wchar_t *labels[2] = {L"IN", L"OUT"};
    HBRUSH track = CreateSolidBrush(RGB(230, 230, 232));
    for (int row = 0; row < 2; ++row) {
        int y = row * (rowH + gap);
        RECT lr{0, y, labelW, y + rowH};
        DrawTextW(mem, labels[row], -1, &lr, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        for (int ch = 0; ch < 2; ++ch) {
            RECT bar{labelW, y + ch * (barH + S(2)), rc.right, y + ch * (barH + S(2)) + barH};
            FillRect(mem, &bar, track);
            float v = gMeterDisp[row * 2 + ch];
            float db = v > 0 ? 20 * std::log10(v) : -100;
            float frac = std::clamp((db + 60) / 60, 0.f, 1.f);
            int w = (int)((bar.right - bar.left) * frac);
            if (w > 0) {
                // green up to -12 dB, yellow to -3 dB, red above
                auto seg = [&](float fromDb, float toDb, COLORREF c) {
                    float a = std::clamp((fromDb + 60) / 60, 0.f, 1.f), b = std::clamp((toDb + 60) / 60, 0.f, 1.f);
                    int x0 = bar.left + (int)((bar.right - bar.left) * a), x1 = bar.left + (int)((bar.right - bar.left) * std::min(b, frac));
                    if (x1 <= x0) return;
                    RECT s{x0, bar.top, x1, bar.bottom};
                    HBRUSH br = CreateSolidBrush(c);
                    FillRect(mem, &s, br);
                    DeleteObject(br);
                };
                seg(-60, -12, kGreen);
                seg(-12, -3, RGB(242, 190, 0));
                seg(-3, 0, kRed);
            }
        }
    }
    DeleteObject(track);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
    return 0;
}

// ---------------------------------------------------------------- chain list (owner-drawn, drag to reorder)
int gDragFrom = -1, gInsertAt = -1;
bool gDragging = false;
POINT gDownPt;

int itemHeight() { return S(46); }
int toggleWidth() { return S(64); }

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
            if (i >= 0 && x > rc.right - toggleWidth()) {
                SendMessageW(hwnd, LB_SETCURSEL, i, 0);
                toggleSlot(i);
                SetFocus(hwnd);
                return 0;
            }
            gDragFrom = i;
            gDownPt = {x, y};
            break;
        }
        case WM_LBUTTONDBLCLK: {
            RECT rc;
            GetClientRect(hwnd, &rc);
            int i = itemAt(hwnd, GET_Y_LPARAM(lp));
            if (i >= 0 && GET_X_LPARAM(lp) > rc.right - toggleWidth()) { toggleSlot(i); return 0; }
            if (i >= 0) openEditor(*gSlots[i]);
            return 0;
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
    if (!s.plug) return {L"불러오기 실패", kRed};
    if (s.bypassed) return {L"꺼짐", kGray};
    if (apoMode()) {
        if (!gApo.alive()) return {L"대기", kGray};
        if (!s.apoKnown) return {L"준비 중", kGray};
        if (s.apoCode == prapo::SlotLoadFailed) return {L"APO 불러오기 실패", kRed};
        if (s.apoCode == prapo::SlotPrepareFailed) return {L"APO 준비 실패", kRed};
        if (s.apoErrors > 0 && s.apoLast != 0) return {L"오류 " + std::to_wstring(s.apoLast), kRed};
        return {L"정상", kGreen};
    }
    if (!s.prepared) return {gEngine.running() ? L"준비 실패" : L"대기", gEngine.running() ? kRed : kGray};
    if (s.errors > 0 && s.lastStatus != 0) return {L"오류 " + std::to_wstring(s.lastStatus.load()), kRed};
    if (s.renders == 0) return {L"대기", kGray};
    return {L"정상", kGreen};
}

void drawChainItem(const DRAWITEMSTRUCT *d) {
    if (d->itemID == (UINT)-1 || d->itemID >= gSlots.size()) return;
    Slot &s = *gSlots[d->itemID];
    HDC hdc = d->hDC;
    RECT rc = d->rcItem;
    bool sel = d->itemState & ODS_SELECTED;
    bool focus = GetFocus() == gList;
    COLORREF bg = sel ? (focus ? RGB(204, 228, 247) : RGB(229, 238, 245)) : GetSysColor(COLOR_WINDOW);
    HBRUSH b = CreateSolidBrush(bg);
    FillRect(hdc, &rc, b);
    DeleteObject(b);
    // divider
    RECT div{rc.left + S(12), rc.bottom - 1, rc.right - S(12), rc.bottom};
    HBRUSH db = CreateSolidBrush(RGB(232, 232, 235));
    FillRect(hdc, &div, db);
    DeleteObject(db);
    SetBkMode(hdc, TRANSPARENT);
    bool dim = s.bypassed || !s.plug;

    // drag handle + index
    SelectObject(hdc, gFont);
    SetTextColor(hdc, RGB(170, 170, 175));
    RECT hr{rc.left + S(10), rc.top, rc.left + S(30), rc.bottom};
    DrawTextW(hdc, L"≡", -1, &hr, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    wchar_t num[8];
    swprintf(num, 8, L"%u", d->itemID + 1);
    RECT nr{rc.left + S(30), rc.top, rc.left + S(52), rc.bottom};
    SetTextColor(hdc, kGray);
    DrawTextW(hdc, num, -1, &nr, DT_SINGLELINE | DT_VCENTER | DT_CENTER);

    // VST3 badge
    RECT badge{rc.left + S(58), rc.top + (rc.bottom - rc.top - S(18)) / 2, rc.left + S(98), 0};
    badge.bottom = badge.top + S(18);
    HBRUSH bb = CreateSolidBrush(dim ? RGB(200, 200, 204) : RGB(88, 86, 214));
    HPEN np = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
    HGDIOBJ ob = SelectObject(hdc, bb);
    RoundRect(hdc, badge.left, badge.top, badge.right, badge.bottom, S(6), S(6));
    SelectObject(hdc, ob);
    SelectObject(hdc, np);
    DeleteObject(bb);
    SelectObject(hdc, gFontSmall);
    SetTextColor(hdc, RGB(255, 255, 255));
    DrawTextW(hdc, L"VST3", -1, &badge, DT_SINGLELINE | DT_VCENTER | DT_CENTER);

    // name + vendor
    int textL = rc.left + S(108), textR = rc.right - toggleWidth() - S(96);
    RECT name{textL, rc.top + S(5), textR, rc.top + S(25)};
    SelectObject(hdc, gFontBold);
    SetTextColor(hdc, dim ? kGray : RGB(25, 25, 28));
    DrawTextW(hdc, widen(s.name).c_str(), -1, &name, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    RECT vend{textL, rc.top + S(24), textR, rc.bottom - S(4)};
    SelectObject(hdc, gFontSmall);
    SetTextColor(hdc, kGray);
    std::wstring sub = widen(s.vendor);
    if (!s.plug && !s.loadError.empty()) sub += L" · " + widen(s.loadError);
    else if (apoMode() && s.apoKnown && !s.apoError.empty()) sub += L" · " + widen(toUtf8(s.apoError));
    DrawTextW(hdc, sub.c_str(), -1, &vend, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

    // status
    SlotLook look = slotLook(s);
    RECT st{textR, rc.top, rc.right - toggleWidth() - S(8), rc.bottom};
    SelectObject(hdc, gFontSmall);
    SetTextColor(hdc, look.color);
    DrawTextW(hdc, (L"● " + look.text).c_str(), -1, &st, DT_SINGLELINE | DT_VCENTER | DT_RIGHT);

    // on/off pill
    int pw = S(44), ph = S(22);
    RECT pill{rc.right - toggleWidth() + (toggleWidth() - pw) / 2 - S(6), rc.top + (rc.bottom - rc.top - ph) / 2, 0, 0};
    pill.right = pill.left + pw;
    pill.bottom = pill.top + ph;
    bool on = !s.bypassed;
    HBRUSH pb = CreateSolidBrush(on ? kGreen : RGB(205, 205, 210));
    ob = SelectObject(hdc, pb);
    np = (HPEN)SelectObject(hdc, GetStockObject(NULL_PEN));
    RoundRect(hdc, pill.left, pill.top, pill.right, pill.bottom, ph, ph);
    HBRUSH knob = (HBRUSH)GetStockObject(WHITE_BRUSH);
    SelectObject(hdc, knob);
    int k = ph - S(4);
    int kx = on ? pill.right - S(2) - k : pill.left + S(2);
    Ellipse(hdc, kx, pill.top + S(2), kx + k, pill.top + S(2) + k);
    SelectObject(hdc, ob);
    SelectObject(hdc, np);
    DeleteObject(pb);

    // insertion marker while dragging
    if (gDragging && gInsertAt >= 0) {
        HBRUSH ib = CreateSolidBrush(kOrange);
        if ((int)d->itemID == gInsertAt) { RECT m{rc.left + S(6), rc.top, rc.right - S(6), rc.top + S(3)}; FillRect(hdc, &m, ib); }
        if ((int)d->itemID == (int)gSlots.size() - 1 && gInsertAt == (int)gSlots.size()) {
            RECT m{rc.left + S(6), rc.bottom - S(3), rc.right - S(6), rc.bottom};
            FillRect(hdc, &m, ib);
        }
        DeleteObject(ib);
    }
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
    swprintf(b, 256, L"VST3 플러그인 %zu개", gScanner.plugins.size());
    std::wstring t = b;
    if (!gScanner.failed.empty()) t += L" · 스캔 실패 " + std::to_wstring(gScanner.failed.size()) + L"개";
    if (gScanner.plugins.empty()) t = L"VST3 플러그인을 찾지 못했어요 (C:\\Program Files\\Common Files\\VST3)";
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
            SendMessageW(gBSearch, EM_SETCUEBANNER, TRUE, (LPARAM)L"검색 (이름, 제조사, 분류)");
            gSearchOrig = (WNDPROC)SetWindowLongPtrW(gBSearch, GWLP_WNDPROC, (LONG_PTR)SearchProc);
            gBList = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP,
                                     0, 0, 0, 0, hwnd, (HMENU)ID_B_LIST, gInst, nullptr);
            ListView_SetExtendedListViewStyle(gBList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            SetWindowTheme(gBList, L"Explorer", nullptr);
            const wchar_t *cols[3] = {L"이름", L"제조사", L"분류"};
            for (int i = 0; i < 3; ++i) {
                LVCOLUMNW c{};
                c.mask = LVCF_TEXT | LVCF_WIDTH;
                c.cx = S(150);
                c.pszText = (LPWSTR)cols[i];
                ListView_InsertColumn(gBList, i, &c);
            }
            gBStatus = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_ENDELLIPSIS, 0, 0, 0, 0, hwnd, (HMENU)ID_B_STATUS, gInst, nullptr);
            gBRescan = CreateWindowExW(0, L"BUTTON", L"다시 스캔", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, hwnd, (HMENU)ID_B_RESCAN, gInst, nullptr);
            gBAdd = CreateWindowExW(0, L"BUTTON", L"추가", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0, hwnd, (HMENU)ID_B_ADD, gInst, nullptr);
            gBClose = CreateWindowExW(0, L"BUTTON", L"닫기", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, hwnd, (HMENU)ID_B_CLOSE, gInst, nullptr);
            for (HWND c : {gBSearch, gBList, gBStatus, gBRescan, gBAdd, gBClose}) SendMessageW(c, WM_SETFONT, (WPARAM)gFont, TRUE);
            layoutBrowser();
            fillBrowser();
            if (gScanner.scanning()) browserStatus(L"플러그인 스캔 중…");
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
                    browserStatus(L"플러그인 스캔 중…");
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
    CreateWindowExW(0, L"PRBrowser", L"플러그인 추가", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, mr.left + S(40), mr.top + S(60),
                    S(620), S(520), gMain, nullptr, gInst, nullptr);
    ShowWindow(gBrowser, SW_SHOW);
}

// ---------------------------------------------------------------- main window
void createFonts() {
    for (HFONT f : {gFont, gFontBold, gFontSmall, gFontBig})
        if (f) DeleteObject(f);
    auto mk = [](int pt, int weight) {
        return CreateFontW(-MulDiv(pt, gDpi, 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    };
    gFont = mk(9, FW_NORMAL);
    gFontBold = mk(10, FW_SEMIBOLD);
    gFontSmall = mk(8, FW_NORMAL);
    gFontBig = mk(10, FW_BOLD);
}

void applyFonts() {
    for (HWND c : {gModeLabel, gModeCombo, gStatus, gSrcLabel, gSrcCombo, gOutLabel, gOutCombo, gGainLabel, gBanner, gEmpty, gBtnAdd, gBtnEdit, gBtnToggle, gBtnUp, gBtnDown, gBtnRemove})
        SendMessageW(c, WM_SETFONT, (WPARAM)gFont, TRUE);
    SendMessageW(gBypassBtn, WM_SETFONT, (WPARAM)gFontBig, TRUE);
    SendMessageW(gList, LB_SETITEMHEIGHT, 0, itemHeight());
}

void layoutMain(int w, int h) {
    int m = S(14);
    MoveWindow(gBypassBtn, m, m, S(120), S(36), TRUE);
    MoveWindow(gStatus, m + S(134), m, w - 2 * m - S(134), S(36), TRUE);
    int y = m + S(48), lw = S(118);
    MoveWindow(gModeLabel, m, y, lw, S(26), TRUE);
    MoveWindow(gModeCombo, m + lw, y, w - 2 * m - lw, S(300), TRUE);
    y += S(32);
    bool cable = !apoMode();
    ShowWindow(gSrcLabel, cable ? SW_SHOW : SW_HIDE);
    ShowWindow(gSrcCombo, cable ? SW_SHOW : SW_HIDE);
    if (cable) {
        MoveWindow(gSrcLabel, m, y, lw, S(26), TRUE);
        MoveWindow(gSrcCombo, m + lw, y, w - 2 * m - lw, S(300), TRUE);
        y += S(32);
    }
    SetWindowTextW(gOutLabel, cable ? L"출력 장치" : L"적용 장치");
    MoveWindow(gOutLabel, m, y, lw, S(26), TRUE);
    MoveWindow(gOutCombo, m + lw, y, w - 2 * m - lw, S(300), TRUE);
    y += S(40);
    int gw = S(210);
    MoveWindow(gMeter, m, y, w - 3 * m - gw, S(38), TRUE);
    MoveWindow(gGainLabel, w - m - gw, y - S(2), gw, S(18), TRUE);
    MoveWindow(gGain, w - m - gw, y + S(16), gw, S(26), TRUE);
    y += S(50);
    if (!gBannerText.empty()) {
        MoveWindow(gBanner, m, y, w - 2 * m, S(46), TRUE);
        y += S(54);
    }
    int bh = S(32), by = h - m - bh;
    MoveWindow(gList, m, y, w - 2 * m, by - S(10) - y, TRUE);
    MoveWindow(gEmpty, m + S(20), y + S(40), w - 2 * m - S(40), S(60), TRUE);
    int x = m;
    auto btn = [&](HWND b, int bw) { MoveWindow(b, x, by, bw, bh, TRUE); x += bw + S(6); };
    btn(gBtnAdd, S(120));
    btn(gBtnEdit, S(70));
    btn(gBtnToggle, S(84));
    x = w - m - S(70) * 2 - S(66) - S(12);
    btn(gBtnUp, S(70));
    btn(gBtnDown, S(70));
    btn(gBtnRemove, S(66));
}

void setGainLabel() {
    wchar_t b[64];
    swprintf(b, 64, L"마스터 볼륨  %+.1f dB", gGainDb);
    SetWindowTextW(gGainLabel, b);
}

void toggleBypass() {
    gEngine.bypassAll = !gEngine.bypassAll;
    if (apoMode()) gApo.setBypass(gEngine.bypassAll);
    InvalidateRect(gBypassBtn, nullptr, TRUE);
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
    dialog.pszWindowTitle = L"dk PLUG-IN-RACK 정보";
    dialog.pszMainInstruction = productName;
    dialog.pszContent = L"제작 · Producer dk\n오디오 리뷰와 음악 제작 이야기\n<a href=\"youtube\">Producer dk YouTube</a>";
    dialog.pfCallback = aboutLinkClicked;
    TaskDialogIndirect(&dialog, nullptr, nullptr, nullptr);
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            gMain = hwnd;
            HMENU menu = CreateMenu();
            HMENU help = CreatePopupMenu();
            AppendMenuW(help, MF_STRING, ID_ABOUT, L"dk PLUG-IN-RACK 정보");
            AppendMenuW(menu, MF_POPUP, (UINT_PTR)help, L"도움말");
            SetMenu(hwnd, menu);
            gDpi = GetDpiForWindow(hwnd);
            createFonts();
            auto mk = [&](const wchar_t *cls, const wchar_t *text, DWORD style, int id) {
                return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, hwnd, (HMENU)(INT_PTR)id, gInst, nullptr);
            };
            gBypassBtn = mk(L"BUTTON", L"BYPASS", BS_OWNERDRAW | WS_TABSTOP, ID_BYPASS);
            gStatus = mk(L"STATIC", L"", SS_CENTERIMAGE | SS_ENDELLIPSIS, 0);
            gModeLabel = mk(L"STATIC", L"처리 방식", SS_CENTERIMAGE, 0);
            gModeCombo = mk(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_MODE);
            gSrcLabel = mk(L"STATIC", L"시스템 소리 장치", SS_CENTERIMAGE, 0);
            gSrcCombo = mk(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_SRC);
            gOutLabel = mk(L"STATIC", L"출력 장치", SS_CENTERIMAGE, 0);
            gOutCombo = mk(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, ID_OUT);
            gMeter = mk(L"PRMeter", L"", 0, 0);
            gGainLabel = mk(L"STATIC", L"", SS_RIGHT, 0);
            gGain = mk(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, ID_GAIN);
            SendMessageW(gGain, TBM_SETRANGE, TRUE, MAKELPARAM(0, 84)); // -30..+12 dB in 0.5 dB steps
            SendMessageW(gGain, TBM_SETPOS, TRUE, (LPARAM)std::lround((gGainDb + 30) * 2));
            gBanner = mk(L"STATIC", L"", SS_NOTIFY | SS_LEFT, ID_BANNER);
            ShowWindow(gBanner, SW_HIDE);
            gList = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_BORDER | WS_TABSTOP | LBS_OWNERDRAWFIXED | LBS_NOTIFY |
                                    LBS_NOINTEGRALHEIGHT | LBS_WANTKEYBOARDINPUT, 0, 0, 0, 0, hwnd, (HMENU)ID_LIST, gInst, nullptr);
            SetWindowSubclass(gList, ListSubclass, 1, 0);
            gEmpty = mk(L"STATIC", L"아직 플러그인이 없어요. 아래 \"플러그인 추가\"를 눌러 체인을 만드세요.\n순서는 드래그해서 바꿀 수 있어요.", SS_CENTER, 0);
            gBtnAdd = mk(L"BUTTON", L"＋ 플러그인 추가", WS_TABSTOP, ID_ADD);
            gBtnEdit = mk(L"BUTTON", L"편집", WS_TABSTOP, ID_EDIT);
            gBtnToggle = mk(L"BUTTON", L"켜기/끄기", WS_TABSTOP, ID_TOGGLE);
            gBtnUp = mk(L"BUTTON", L"▲ 위로", WS_TABSTOP, ID_UP);
            gBtnDown = mk(L"BUTTON", L"▼ 아래로", WS_TABSTOP, ID_DOWN);
            gBtnRemove = mk(L"BUTTON", L"제거", WS_TABSTOP, ID_REMOVE);
            applyFonts();
            setGainLabel();
            return 0;
        }
        case WM_SIZE:
            layoutMain(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_GETMINMAXINFO:
            ((MINMAXINFO *)lp)->ptMinTrackSize = {S(600), S(480)};
            return 0;
        case WM_DPICHANGED: {
            gDpi = HIWORD(wp);
            createFonts();
            applyFonts();
            auto *r = (RECT *)lp;
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_MEASUREITEM:
            ((MEASUREITEMSTRUCT *)lp)->itemHeight = itemHeight();
            return TRUE;
        case WM_DRAWITEM: {
            auto *d = (DRAWITEMSTRUCT *)lp;
            if (d->CtlID == ID_LIST) { drawChainItem(d); return TRUE; }
            if (d->CtlID == ID_BYPASS) {
                bool on = gEngine.bypassAll;
                bool pressed = d->itemState & ODS_SELECTED;
                RECT r = d->rcItem;
                HBRUSH bg = CreateSolidBrush(on ? (pressed ? RGB(230, 130, 0) : kOrange) : (pressed ? RGB(215, 215, 220) : RGB(236, 236, 240)));
                HGDIOBJ ob = SelectObject(d->hDC, bg);
                HGDIOBJ op = SelectObject(d->hDC, GetStockObject(NULL_PEN));
                RoundRect(d->hDC, r.left, r.top, r.right + 1, r.bottom + 1, S(10), S(10));
                SelectObject(d->hDC, op);
                SelectObject(d->hDC, ob);
                DeleteObject(bg);
                SetBkMode(d->hDC, TRANSPARENT);
                SetTextColor(d->hDC, on ? RGB(255, 255, 255) : RGB(60, 60, 66));
                SelectObject(d->hDC, gFontBig);
                DrawTextW(d->hDC, on ? L"BYPASS 켜짐" : L"BYPASS", -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
                if (d->itemState & ODS_FOCUS) { InflateRect(&r, -S(3), -S(3)); DrawFocusRect(d->hDC, &r); }
                return TRUE;
            }
            break;
        }
        case WM_CTLCOLORSTATIC: {
            HDC dc = (HDC)wp;
            if ((HWND)lp == gBanner) {
                static HBRUSH warn = CreateSolidBrush(RGB(255, 243, 224));
                SetBkColor(dc, RGB(255, 243, 224));
                SetTextColor(dc, RGB(120, 60, 0));
                return (LRESULT)warn;
            }
            if ((HWND)lp == gStatus) SetTextColor(dc, statusActive() ? kGreen : kGray);
            if ((HWND)lp == gEmpty) SetTextColor(dc, kGray);
            SetBkColor(dc, GetSysColor(COLOR_WINDOW));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        case WM_HSCROLL:
            if ((HWND)lp == gGain) {
                gGainDb = (float)SendMessageW(gGain, TBM_GETPOS, 0, 0) / 2 - 30;
                gEngine.masterGain = std::pow(10.f, gGainDb / 20);
                if (apoMode()) gApo.setGain(gEngine.masterGain);
                setGainLabel();
                if (LOWORD(wp) == TB_ENDTRACK) saveSettings();
            }
            return 0;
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
                            if (deviceExists(gApoDevice)) installApo(gApoDevice);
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
                        size_t di = (size_t)SendMessageW(c, CB_GETITEMDATA, k, 0);
                        if (di >= gDevices.size()) return 0;
                        if (apoMode()) {
                            if (!ApoLink::available()) { // the banner says why (e.g. x64 build on Windows on ARM)
                                updateApoBanner();
                                fillCombos();
                                return 0;
                            }
                            std::wstring target = gDevices[di].id;
                            if (!gApoDevice.empty() && _wcsicmp(target.c_str(), gApoDevice.c_str()) == 0 && !gApoDllMismatch) return 0;
                            std::wstring q = L"\"" + gDevices[di].name + L"\"에 dk PLUG-IN-RACK을 적용할까요?\n\n이 장치의 Windows 오디오 효과 설정이 바뀌어서 "
                                             L"이 장치로 나가는 모든 소리가 플러그인 체인을 거쳐요. 앱을 제거하면 원래 설정으로 돌아가요.\n\n"
                                             L"관리자 권한 확인 창이 뜨고, 적용하는 동안 Windows 소리가 잠깐 끊겨요." +
                                             (gApoDevice.empty() ? L"" : L"\n지금 적용된 장치는 원래 설정으로 돌아가요.");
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
            else if (wp == TIMER_RESTART) { KillTimer(hwnd, TIMER_RESTART); devicesChanged(); if (!gEngine.running()) startEngine(); }
            return 0;
        case WM_DEVICES:
            SetTimer(hwnd, TIMER_DEVICES, 400, nullptr);
            return 0;
        case WM_SCAN:
            if (wp == (WPARAM)-1) {
                gScanner.takeResults();
                fillBrowser();
                browserIdleStatus();
            } else {
                browserStatus(L"플러그인 스캔 중… " + std::to_wstring(wp) + L" / " + std::to_wstring(lp));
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
    wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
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
    registerClasses();
    HWND hwnd = CreateWindowExW(0, L"PluginRackMain", productName, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT,
                                MulDiv(720, GetDpiForSystem(), 96), MulDiv(620, GetDpiForSystem(), 96), nullptr, nullptr, inst, nullptr);
    BOOL dark = FALSE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof dark);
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
