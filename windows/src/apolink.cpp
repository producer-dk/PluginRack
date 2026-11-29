#include "apolink.h"
#include "lang.h"
#include "../apo/apo_arch.h"
#include "audio.h"
#include "common.h"

#include <shellapi.h>

namespace {
const wchar_t *kClsid = L"{1BFF2F68-072E-4B47-A694-5311787423A8}";
const wchar_t *kRender = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render";

bool valueHasClsid(HKEY k, const wchar_t *name) {
    wchar_t buf[2048];
    DWORD type = 0, size = sizeof(buf) - 4;
    if (RegQueryValueExW(k, name, nullptr, &type, (BYTE *)buf, &size) != ERROR_SUCCESS) return false;
    buf[size / 2] = 0;
    buf[size / 2 + 1] = 0;
    if (type == REG_SZ) return _wcsicmp(buf, kClsid) == 0;
    if (type == REG_MULTI_SZ)
        for (const wchar_t *p = buf; *p; p += wcslen(p) + 1)
            if (_wcsicmp(p, kClsid) == 0) return true;
    return false;
}
} // namespace

bool ApoLink::available() {
    std::wstring dll = exeDir() + L"\\PluginRackAPO.dll";
    return GetFileAttributesW((exeDir() + L"\\PluginRackAPOSetup.exe").c_str()) != INVALID_FILE_ATTRIBUTES &&
           GetFileAttributesW(dll.c_str()) != INVALID_FILE_ATTRIBUTES && prapo::dllFitsThisPc(dll);
}

std::wstring ApoLink::archProblem() {
    std::wstring dll = exeDir() + L"\\PluginRackAPO.dll";
    if (prapo::dllFitsThisPc(dll)) return {};
    std::wstring pc = prapo::machineName(prapo::nativeMachine()), app = prapo::machineName(prapo::fileMachine(dll));
    if (korean())
        return L"이 PC는 " + pc + L" Windows인데 이 dk PLUG-IN-RACK은 " + app + L"용이라 출력 장치에 적용(APO)할 수 없어요. "
               L"" + pc + L"용을 받아 주세요(설치 프로그램 1.1.1 이후는 알맞은 것을 골라 설치해요).";
    return L"This PC runs " + pc + L" Windows, but this dk PLUG-IN-RACK is the " + app + L" build, so it can't apply to an output (APO). "
           L"Get the " + pc + L" build (installer 1.1.1 or later picks the right one).";
}

bool ApoLink::installedDllMismatch() {
    wchar_t pf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"ProgramW6432", pf, MAX_PATH);
    std::wstring dll = (n && n < MAX_PATH ? std::wstring(pf) : std::wstring(L"C:\\Program Files")) + L"\\PluginRack\\PluginRackAPO.dll";
    return !prapo::dllFitsThisPc(dll);
}

std::vector<std::wstring> ApoLink::installedDevices() {
    std::vector<std::wstring> found;
    HKEY root;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kRender, 0, KEY_READ | KEY_WOW64_64KEY, &root) != ERROR_SUCCESS) return found;
    wchar_t name[128];
    for (DWORD i = 0;; ++i) {
        DWORD n = 128;
        if (RegEnumKeyExW(root, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY fx;
        if (RegOpenKeyExW(root, (std::wstring(name) + L"\\FxProperties").c_str(), 0, KEY_READ | KEY_WOW64_64KEY, &fx) != ERROR_SUCCESS) continue;
        if (valueHasClsid(fx, L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},6") || valueHasClsid(fx, L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},14"))
            found.push_back(std::wstring(L"{0.0.0.00000000}.") + name);
        RegCloseKey(fx);
    }
    RegCloseKey(root);
    return found;
}

std::wstring ApoLink::installedDevice() {
    auto all = installedDevices();
    return all.empty() ? std::wstring() : all[0];
}

int ApoLink::runSetup(HWND owner, const std::wstring &args) {
    std::wstring exe = exeDir() + L"\\PluginRackAPOSetup.exe";
    SHELLEXECUTEINFOW sei{sizeof sei};
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = args.c_str();
    sei.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        logf("APO setup did not run (%lu)", GetLastError());
        return -1;
    }
    // keep the UI painting while the setup tool works (it restarts the Windows audio service)
    for (;;) {
        DWORD r = MsgWaitForMultipleObjects(1, &sei.hProcess, FALSE, INFINITE, QS_ALLINPUT);
        if (r == WAIT_OBJECT_0) break;
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    logf("APO setup %s -> %lu", narrow(args).c_str(), code);
    return (int)code;
}

bool ApoLink::open() {
    if (shm_) return true;
    shm_ = prapo::mapShared();
    if (!shm_) logf("APO shared state unavailable (%s)", narrow(prapo::shmPath()).c_str());
    else lastSeq_ = shm_->chainSeq.load();
    return shm_ != nullptr;
}

bool ApoLink::alive() const {
    if (!shm_) return false;
    uint64_t t = shm_->writerTickMs.load();
    return t && GetTickCount64() - t < 2000;
}

bool ApoLink::chainApplied() const { return shm_ && shm_->appliedSeq.load() == shm_->chainSeq.load(); }

void ApoLink::writeChain(const std::vector<Slot *> &chain) {
    if (!shm_) return;
    std::string out;
    for (Slot *s : chain) {
        out += std::to_string(s->uid) + "\t" + (s->bypassed ? "1" : "0") + "\t0\t" + oneLine(s->path) + "\t" + oneLine(s->cid) + "\t" +
               s->lastState + "\n";
    }
    std::wstring path = prapo::chainPath(), tmp = path + L".tmp";
    bool ok = false;
    for (int attempt = 0; attempt < 20 && !ok; ++attempt) {
        if (attempt) Sleep(10);
        HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        DWORD wrote = 0;
        WriteFile(h, out.data(), (DWORD)out.size(), &wrote, nullptr);
        CloseHandle(h);
        ok = wrote == out.size() && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    if (!ok) { logf("APO chain write failed (%lu)", GetLastError()); return; }
    lastSeq_ = shm_->chainSeq.fetch_add(1) + 1;
}

void ApoLink::pushParam(uint32_t uid, uint32_t paramID, double value) {
    if (!shm_) return;
    uint64_t w = shm_->paramWrite.load(std::memory_order_relaxed);
    shm_->params[w % prapo::kRing] = {uid, paramID, value};
    shm_->paramWrite.store(w + 1, std::memory_order_release);
}

void ApoLink::setBypass(bool on) {
    if (shm_) shm_->bypassAll = on ? 1 : 0;
}

void ApoLink::setGain(float linear) {
    if (shm_) shm_->masterGainBits = prapo::floatToBits(linear);
}

void ApoLink::takePeaks(float out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = shm_ ? prapo::bitsToFloat(shm_->peakBits[i].exchange(0)) : 0.f;
}

std::vector<prapo::ParamEvent> ApoLink::takeOutputs() {
    std::vector<prapo::ParamEvent> v;
    if (!shm_) return v;
    uint64_t w = shm_->outWrite.load(std::memory_order_acquire);
    if (!outInit_) { outRead_ = w; outInit_ = true; }
    if (w - outRead_ > (uint64_t)prapo::kRing) outRead_ = w - prapo::kRing;
    for (; outRead_ < w; ++outRead_) v.push_back(shm_->outs[outRead_ % prapo::kRing]);
    return v;
}

bool ApoLink::slotStatus(uint32_t uid, prapo::SlotStatus &out) const {
    if (!shm_) return false;
    uint32_t n = std::min<uint32_t>(shm_->slotCount.load(), prapo::kMaxSlots);
    for (uint32_t i = 0; i < n; ++i)
        if (shm_->slots[i].uid == uid) { out = shm_->slots[i]; return true; }
    return false;
}
