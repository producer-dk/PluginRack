// PluginRack APO setup tool (runs elevated).
//   PluginRackAPOSetup.exe            dialog: install / uninstall / check
//   PluginRackAPOSetup.exe --install | --uninstall | --check   (silent-ish, result via exit code + message)
// Install: copies PluginRackAPO.dll to Program Files, registers the COM class and the APO, attaches it as
// the mode effect (MFX) of the default output device (backing up what was there), restarts Audiosrv.
#include "../src/lang.h"
#include "apo_defs.h"
#include "apo_shared.h"
#include "apo_arch.h"
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <string>
#include <vector>
#include <cmath>
#include <cstdio>
#include <cstdarg>

static const wchar_t *kFx = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d}";
static const wchar_t *kModes = L"{d3993a3f-99c2-4402-b5ec-a92a0367664b}";
static const wchar_t *kDisableSysFx = L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5";
static const wchar_t *kModeDefault = L"{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}";
static const wchar_t *kRenderRoot = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Render\\";
static const wchar_t *kBackupRoot = L"SOFTWARE\\PluginRack\\APOBackup\\";

static std::wstring gLog;
static void logf(const wchar_t *fmt, ...) {
  wchar_t buf[1024];
  va_list ap;
  va_start(ap, fmt);
  _vsnwprintf(buf, 1023, fmt, ap);
  buf[1023] = 0;
  va_end(ap);
  gLog += buf;
  gLog += L"\n";
}

static std::wstring exeDir() {
  wchar_t p[MAX_PATH];
  GetModuleFileNameW(nullptr, p, MAX_PATH);
  std::wstring s = p;
  return s.substr(0, s.find_last_of(L'\\'));
}
static std::wstring envOr(const wchar_t *name, const wchar_t *def) {
  wchar_t b[MAX_PATH];
  DWORD n = GetEnvironmentVariableW(name, b, MAX_PATH);
  return (n && n < MAX_PATH) ? b : def;
}
static std::wstring installDir() { return envOr(L"ProgramW6432", L"C:\\Program Files") + L"\\PluginRack"; }
static std::wstring dataDir() { return envOr(L"ProgramData", L"C:\\ProgramData") + L"\\PluginRack"; }
static std::wstring dllPath() { return installDir() + L"\\PluginRackAPO.dll"; }

// ---- privileges / registry ownership ---------------------------------------------------------
static bool enablePrivilege(const wchar_t *name) {
  HANDLE tok;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) return false;
  TOKEN_PRIVILEGES tp{};
  tp.PrivilegeCount = 1;
  tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  bool ok = LookupPrivilegeValueW(nullptr, name, &tp.Privileges[0].Luid) &&
            AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
  CloseHandle(tok);
  return ok;
}

// Takes ownership of HKLM\<path> for Administrators and grants them full control.
static bool makeWritable(const std::wstring &path) {
  std::wstring obj = L"MACHINE\\" + path;
  PSID admins = nullptr;
  SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
  if (!AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &admins)) return false;
  DWORD r = SetNamedSecurityInfoW(&obj[0], SE_REGISTRY_KEY, OWNER_SECURITY_INFORMATION, admins, nullptr, nullptr, nullptr);
  if (r != ERROR_SUCCESS) logf(L"  owner change failed (%lu): %ls", r, path.c_str());
  PACL oldDacl = nullptr, newDacl = nullptr;
  PSECURITY_DESCRIPTOR sd = nullptr;
  r = GetNamedSecurityInfoW(obj.c_str(), SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, nullptr, nullptr, &oldDacl, nullptr, &sd);
  if (r == ERROR_SUCCESS) {
    EXPLICIT_ACCESSW ea{};
    ea.grfAccessPermissions = KEY_ALL_ACCESS;
    ea.grfAccessMode = GRANT_ACCESS;
    ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_GROUP;
    ea.Trustee.ptstrName = (LPWSTR)admins;
    r = SetEntriesInAclW(1, &ea, oldDacl, &newDacl);
    if (r == ERROR_SUCCESS)
      r = SetNamedSecurityInfoW(&obj[0], SE_REGISTRY_KEY, DACL_SECURITY_INFORMATION, nullptr, nullptr, newDacl, nullptr);
    if (r != ERROR_SUCCESS) logf(L"  DACL change failed (%lu): %ls", r, path.c_str());
  }
  if (newDacl) LocalFree(newDacl);
  if (sd) LocalFree(sd);
  FreeSid(admins);
  return r == ERROR_SUCCESS;
}

// Opens (creating if needed) HKLM\<path> for read/write, taking ownership when access is denied.
static HKEY openWritable(const std::wstring &path, const std::wstring &parent) {
  HKEY k = nullptr;
  LONG r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &k, nullptr);
  if (r == ERROR_ACCESS_DENIED) {
    if (!parent.empty()) makeWritable(parent);
    HKEY probe;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_READ, &probe) == ERROR_SUCCESS) { RegCloseKey(probe); makeWritable(path); }
    r = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &k, nullptr);
  }
  if (r != ERROR_SUCCESS) { logf(L"  cannot open %ls for writing (%ld)", path.c_str(), r); return nullptr; }
  return k;
}

struct RegValue { bool present = false; DWORD type = 0; std::vector<BYTE> data; };
static RegValue readValue(HKEY k, const std::wstring &name) {
  RegValue v;
  DWORD type = 0, size = 0;
  if (RegQueryValueExW(k, name.c_str(), nullptr, &type, nullptr, &size) != ERROR_SUCCESS) return v;
  v.data.resize(size);
  if (RegQueryValueExW(k, name.c_str(), nullptr, &type, v.data.data(), &size) != ERROR_SUCCESS) return v;
  v.data.resize(size);
  v.present = true;
  v.type = type;
  return v;
}
static std::wstring valueString(const RegValue &v) {
  if (!v.present || v.data.size() < 2) return L"";
  return std::wstring((const wchar_t *)v.data.data(), v.data.size() / 2).c_str();
}
static LONG setString(HKEY k, const std::wstring &name, const std::wstring &s, DWORD type = REG_SZ) {
  return RegSetValueExW(k, name.c_str(), 0, type, (const BYTE *)s.c_str(), (DWORD)((s.size() + 1) * 2));
}
static LONG setMulti(HKEY k, const std::wstring &name, const std::vector<std::wstring> &items) {
  std::wstring buf;
  for (auto &s : items) { buf += s; buf.push_back(0); }
  buf.push_back(0);
  return RegSetValueExW(k, name.c_str(), 0, REG_MULTI_SZ, (const BYTE *)buf.data(), (DWORD)(buf.size() * 2));
}
static std::vector<std::wstring> multiItems(const RegValue &v) {
  std::vector<std::wstring> out;
  if (!v.present || v.type != REG_MULTI_SZ) return out;
  const wchar_t *p = (const wchar_t *)v.data.data();
  size_t n = v.data.size() / 2;
  for (size_t i = 0; i < n && p[i];) { std::wstring s = p + i; i += s.size() + 1; out.push_back(s); }
  return out;
}
static LONG setDword(HKEY k, const std::wstring &name, DWORD d) { return RegSetValueExW(k, name.c_str(), 0, REG_DWORD, (const BYTE *)&d, 4); }

// ---- devices / service ---------------------------------------------------------------------
struct Endpoint { std::wstring id, guid, name; };
// id empty: the default output device.
static bool findEndpoint(const std::wstring &wanted, Endpoint &ep) {
  IMMDeviceEnumerator *en = nullptr;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return false;
  IMMDevice *dev = nullptr;
  bool ok = false;
  HRESULT hr = wanted.empty() ? en->GetDefaultAudioEndpoint(eRender, eConsole, &dev) : en->GetDevice(wanted.c_str(), &dev);
  if (SUCCEEDED(hr)) {
    LPWSTR id = nullptr;
    if (SUCCEEDED(dev->GetId(&id))) {
      ep.id = id;
      size_t p = ep.id.rfind(L"}.{");
      ep.guid = p == std::wstring::npos ? L"" : ep.id.substr(p + 2);
      CoTaskMemFree(id);
      ok = !ep.guid.empty();
    }
    IPropertyStore *ps = nullptr;
    if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &ps))) {
      PROPVARIANT v;
      PropVariantInit(&v);
      if (SUCCEEDED(ps->GetValue(PKEY_Device_FriendlyName, &v)) && v.vt == VT_LPWSTR) ep.name = v.pwszVal;
      PropVariantClear(&v);
      ps->Release();
    }
    dev->Release();
  }
  en->Release();
  return ok;
}

static bool waitService(SC_HANDLE s, DWORD state, int ms) {
  SERVICE_STATUS st{};
  for (int t = 0; t < ms; t += 100) {
    if (QueryServiceStatus(s, &st) && st.dwCurrentState == state) return true;
    Sleep(100);
  }
  return false;
}
static bool controlAudiosrv(bool start) {
  SC_HANDLE m = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!m) return false;
  SC_HANDLE s = OpenServiceW(m, L"Audiosrv", SERVICE_START | SERVICE_STOP | SERVICE_QUERY_STATUS);
  bool ok = false;
  if (s) {
    SERVICE_STATUS st{};
    if (start) ok = (StartServiceW(s, 0, nullptr) || GetLastError() == ERROR_SERVICE_ALREADY_RUNNING) && waitService(s, SERVICE_RUNNING, 15000);
    else ok = (ControlService(s, SERVICE_CONTROL_STOP, &st) || GetLastError() == ERROR_SERVICE_NOT_ACTIVE) && waitService(s, SERVICE_STOPPED, 15000);
    CloseServiceHandle(s);
  }
  CloseServiceHandle(m);
  logf(L"  Audiosrv %ls: %ls", start ? L"start" : L"stop", ok ? L"OK" : L"FAILED");
  return ok;
}

static void runHidden(std::wstring cmd) {
  STARTUPINFOW si{sizeof(si)};
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    WaitForSingleObject(pi.hProcess, 15000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
  }
}

static const std::vector<std::wstring> &backedUpNames() {
  static std::vector<std::wstring> names = [] {
    std::vector<std::wstring> v;
    for (int i : {1, 2, 3, 5, 6, 7, 13, 14, 15}) v.push_back(std::wstring(kFx) + L"," + std::to_wstring(i));
    for (int i : {5, 6, 7}) v.push_back(std::wstring(kModes) + L"," + std::to_wstring(i));
    return v;
  }();
  return names;
}

// ---- install / uninstall -------------------------------------------------------------------
static bool registerCom() {
  std::wstring clsidKey = std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + PR_APO_CLSID_STR;
  HKEY k;
  if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, (clsidKey + L"\\InprocServer32").c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr)) return false;
  setString(k, L"", dllPath());
  setString(k, L"ThreadingModel", L"Both");
  RegCloseKey(k);
  if (!RegCreateKeyExW(HKEY_LOCAL_MACHINE, clsidKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr)) { setString(k, L"", L"dk PLUG-IN-RACK APO"); RegCloseKey(k); }
  std::wstring apoKey = std::wstring(L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\") + PR_APO_CLSID_STR;
  if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, apoKey.c_str(), 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr)) return false;
  setString(k, L"FriendlyName", L"dk PLUG-IN-RACK");
  setString(k, L"Copyright", L"Copyright (c) 2026 Producer dk");
  setDword(k, L"MajorVersion", 1);
  setDword(k, L"MinorVersion", 0);
  setDword(k, L"Flags", APO_FLAG_INPLACE | APO_FLAG_DEFAULT);
  setDword(k, L"MinInputConnections", 1);
  setDword(k, L"MaxInputConnections", 1);
  setDword(k, L"MinOutputConnections", 1);
  setDword(k, L"MaxOutputConnections", 1);
  setDword(k, L"MaxInstances", 0xffffffff);
  setDword(k, L"NumAPOInterfaces", 1);
  setString(k, L"APOInterface0", L"{5FA00F27-ADD6-499A-8A9D-6B98521FA75B}");
  RegCloseKey(k);
  return true;
}
static void unregisterCom() {
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(L"SOFTWARE\\Classes\\CLSID\\") + PR_APO_CLSID_STR).c_str());
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, (std::wstring(L"SOFTWARE\\Classes\\AudioEngine\\AudioProcessingObjects\\") + PR_APO_CLSID_STR).c_str());
}

static bool copyFileRetry(const std::wstring &src, const std::wstring &dst) {
  for (int i = 0; i < 50; i++) {
    if (CopyFileW(src.c_str(), dst.c_str(), FALSE)) return true;
    Sleep(200);
  }
  logf(L"  copy failed (%lu): %ls", GetLastError(), dst.c_str());
  return false;
}

static bool attach(const Endpoint &ep) {
  std::wstring base = kRenderRoot + ep.guid;
  std::wstring fxPath = base + L"\\FxProperties", propPath = base + L"\\Properties";
  HKEY fx = openWritable(fxPath, base);
  if (!fx) return false;
  // back up the original values once (a reinstall keeps the first backup)
  std::wstring bpath = kBackupRoot + ep.guid;
  HKEY bk;
  DWORD disp = 0;
  if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, bpath.c_str(), 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &bk, &disp) == ERROR_SUCCESS) {
    if (disp == REG_CREATED_NEW_KEY) {
      for (auto &n : backedUpNames()) {
        RegValue v = readValue(fx, n);
        if (v.present) RegSetValueExW(bk, n.c_str(), 0, v.type, v.data.data(), (DWORD)v.data.size());
        else RegSetValueExW(bk, n.c_str(), 0, REG_NONE, nullptr, 0);  // marks "was absent"
      }
      HKEY pk;
      if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, propPath.c_str(), 0, KEY_READ, &pk) == ERROR_SUCCESS) {
        RegValue v = readValue(pk, kDisableSysFx);
        std::wstring n = std::wstring(L"Properties:") + kDisableSysFx;
        if (v.present) RegSetValueExW(bk, n.c_str(), 0, v.type, v.data.data(), (DWORD)v.data.size());
        else RegSetValueExW(bk, n.c_str(), 0, REG_NONE, nullptr, 0);
        RegCloseKey(pk);
      }
      setString(bk, L"DeviceName", ep.name);
    }
    RegCloseKey(bk);
  }
  for (auto &n : backedUpNames()) {
    RegValue v = readValue(fx, n);
    if (v.present) logf(L"  before %ls = %ls", n.c_str(), v.type == REG_SZ ? valueString(v).c_str() : L"(multi)");
  }
  std::wstring mfx = std::wstring(kFx) + L",6", mfxComposite = std::wstring(kFx) + L",14";
  LONG r = setString(fx, mfx, PR_APO_CLSID_STR);
  if (readValue(fx, mfxComposite).present) r |= setMulti(fx, mfxComposite, {PR_APO_CLSID_STR});
  // the MFX must declare which processing modes it handles; make sure "default" is one of them
  std::wstring modeName = std::wstring(kModes) + L",6";
  auto modes = multiItems(readValue(fx, modeName));
  bool hasDefault = false;
  for (auto &m : modes) if (!_wcsicmp(m.c_str(), kModeDefault)) hasDefault = true;
  if (!hasDefault) modes.push_back(kModeDefault);
  r |= setMulti(fx, modeName, modes);
  RegCloseKey(fx);
  // make sure "audio enhancements" are not disabled for the device
  if (HKEY pk = openWritable(propPath, base)) { setDword(pk, kDisableSysFx, 0); RegCloseKey(pk); }
  logf(L"  MFX set on \"%ls\": %ls", ep.name.c_str(), r == ERROR_SUCCESS ? L"OK" : L"FAILED");
  return r == ERROR_SUCCESS;
}

static void restoreAll() {
  HKEY root;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kBackupRoot, 0, KEY_READ, &root) != ERROR_SUCCESS) return;
  std::vector<std::wstring> guids;
  wchar_t name[256];
  for (DWORD i = 0;; i++) {
    DWORD n = 256;
    if (RegEnumKeyExW(root, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
    guids.push_back(name);
  }
  RegCloseKey(root);
  for (auto &g : guids) {
    HKEY bk;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, (kBackupRoot + g).c_str(), 0, KEY_READ, &bk) != ERROR_SUCCESS) continue;
    std::wstring base = kRenderRoot + g;
    HKEY fx = openWritable(base + L"\\FxProperties", base);
    HKEY pk = openWritable(base + L"\\Properties", base);
    for (DWORD i = 0;; i++) {
      wchar_t vn[512];
      DWORD vnLen = 512, type = 0, size = 0;
      if (RegEnumValueW(bk, i, vn, &vnLen, nullptr, &type, nullptr, &size) != ERROR_SUCCESS) break;
      std::vector<BYTE> data(size ? size : 1);
      vnLen = 512;
      RegEnumValueW(bk, i, vn, &vnLen, nullptr, &type, data.data(), &size);
      std::wstring n = vn;
      if (n == L"DeviceName") continue;
      HKEY target = fx;
      if (n.rfind(L"Properties:", 0) == 0) { target = pk; n = n.substr(11); }
      if (!target) continue;
      // a backup must never put our APO back (it would land on a device nobody chose)
      if (type == REG_SZ || type == REG_MULTI_SZ) {
        RegValue bv{true, type, std::vector<BYTE>(data.begin(), data.begin() + size)};
        bool ours = false;
        if (type == REG_SZ) ours = !_wcsicmp(valueString(bv).c_str(), PR_APO_CLSID_STR);
        else for (auto &it : multiItems(bv)) if (!_wcsicmp(it.c_str(), PR_APO_CLSID_STR)) ours = true;
        if (ours) { logf(L"  backup of %ls held our APO in %ls: removed instead", g.c_str(), vn); RegDeleteValueW(target, n.c_str()); continue; }
      }
      if (type == REG_NONE) RegDeleteValueW(target, n.c_str());
      else RegSetValueExW(target, n.c_str(), 0, type, data.data(), size);
    }
    if (fx) RegCloseKey(fx);
    if (pk) RegCloseKey(pk);
    RegCloseKey(bk);
    RegDeleteTreeW(HKEY_LOCAL_MACHINE, (kBackupRoot + g).c_str());
    logf(L"  restored device %ls", g.c_str());
  }
}

// PluginRack runs on one device at a time. After restoreAll, any device other than `keepGuid` that still
// lists our APO (a leftover without a backup) gets it taken out, so only the chosen device carries it.
static void removeFromOtherDevices(const std::wstring &keepGuid) {
  HKEY root;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, std::wstring(kRenderRoot).substr(0, wcslen(kRenderRoot) - 1).c_str(), 0, KEY_READ, &root) != ERROR_SUCCESS) return;
  std::vector<std::wstring> guids;
  wchar_t name[256];
  for (DWORD i = 0;; i++) {
    DWORD n = 256;
    if (RegEnumKeyExW(root, i, name, &n, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
    guids.push_back(name);
  }
  RegCloseKey(root);
  for (auto &g : guids) {
    if (!_wcsicmp(g.c_str(), keepGuid.c_str())) continue;
    std::wstring base = kRenderRoot + g, fxPath = base + L"\\FxProperties";
    HKEY ro;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, fxPath.c_str(), 0, KEY_READ, &ro) != ERROR_SUCCESS) continue;
    std::vector<std::wstring> hits;
    for (auto &n : backedUpNames()) {
      RegValue v = readValue(ro, n);
      if (!v.present) continue;
      if (v.type == REG_SZ && !_wcsicmp(valueString(v).c_str(), PR_APO_CLSID_STR)) hits.push_back(n);
      if (v.type == REG_MULTI_SZ)
        for (auto &it : multiItems(v)) if (!_wcsicmp(it.c_str(), PR_APO_CLSID_STR)) { hits.push_back(n); break; }
    }
    RegCloseKey(ro);
    if (hits.empty()) continue;
    HKEY fx = openWritable(fxPath, base);
    if (!fx) continue;
    for (auto &n : hits) {
      RegValue v = readValue(fx, n);
      if (v.type == REG_MULTI_SZ) {
        std::vector<std::wstring> keep;
        for (auto &it : multiItems(v)) if (_wcsicmp(it.c_str(), PR_APO_CLSID_STR)) keep.push_back(it);
        if (keep.empty()) RegDeleteValueW(fx, n.c_str()); else setMulti(fx, n, keep);
      } else {
        RegDeleteValueW(fx, n.c_str());
      }
    }
    RegCloseKey(fx);
    logf(L"  removed a leftover APO from device %ls", g.c_str());
  }
}

// Development aid: VST3 bundles in a "TestVST3" folder next to this tool are copied to the system VST3
// folder (the APO runs as LOCAL SERVICE and can only load plugins from places every account can read).
static void copyTree(const std::wstring &src, const std::wstring &dst) {
  CreateDirectoryW(dst.c_str(), nullptr);
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((src + L"\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    std::wstring n = fd.cFileName;
    if (n == L"." || n == L"..") continue;
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) copyTree(src + L"\\" + n, dst + L"\\" + n);
    else CopyFileW((src + L"\\" + n).c_str(), (dst + L"\\" + n).c_str(), FALSE);
  } while (FindNextFileW(h, &fd));
  FindClose(h);
}
static void installTestPlugins() {
  std::wstring src = exeDir() + L"\\TestVST3";
  if (GetFileAttributesW(src.c_str()) == INVALID_FILE_ATTRIBUTES) return;
  std::wstring dst = envOr(L"CommonProgramW6432", L"C:\\Program Files\\Common Files") + L"\\VST3";
  copyTree(src, dst);
  logf(L"  Copied test plug-in: %ls", dst.c_str());
}

// Every output device Windows shows as active right now.
static std::vector<Endpoint> activeEndpoints() {
  std::vector<Endpoint> out;
  IMMDeviceEnumerator *en = nullptr;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) return out;
  IMMDeviceCollection *coll = nullptr;
  if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll))) {
    UINT n = 0;
    coll->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
      IMMDevice *dev = nullptr;
      if (FAILED(coll->Item(i, &dev))) continue;
      LPWSTR id = nullptr;
      if (SUCCEEDED(dev->GetId(&id))) {
        Endpoint ep;
        if (findEndpoint(id, ep)) out.push_back(ep);
        CoTaskMemFree(id);
      }
      dev->Release();
    }
    coll->Release();
  }
  en->Release();
  return out;
}

// endpointId empty: the default output. all: every active output (the chain then follows whatever Windows plays on).
static bool install(const std::wstring &endpointId, bool all) {
  enablePrivilege(SE_TAKE_OWNERSHIP_NAME);
  enablePrivilege(SE_RESTORE_NAME);
  enablePrivilege(SE_BACKUP_NAME);
  std::vector<Endpoint> eps;
  if (all) {
    eps = activeEndpoints();
    if (eps.empty()) { logf(L"No active output device."); return false; }
  } else {
    Endpoint ep;
    if (!findEndpoint(endpointId, ep)) { logf(L"Output device not found."); return false; }
    eps.push_back(ep);
  }
  for (auto &ep : eps) logf(L"Device: %ls (%ls)", ep.name.c_str(), ep.id.c_str());
  std::wstring src = exeDir() + L"\\PluginRackAPO.dll";
  if (!prapo::dllFitsThisPc(src)) {
    logf(L"This PC runs %ls Windows, but this dk PLUG-IN-RACK is the %ls build, so the Windows audio engine can't load its APO.",
         prapo::machineName(prapo::nativeMachine()), prapo::machineName(prapo::fileMachine(src)));
    logf(L"Get the %ls build of dk PLUG-IN-RACK. The device settings were not changed.", prapo::machineName(prapo::nativeMachine()));
    return false;
  }
  CreateDirectoryW(installDir().c_str(), nullptr);
  CreateDirectoryW(dataDir().c_str(), nullptr);
  runHidden(L"icacls \"" + dataDir() + L"\" /grant *S-1-1-0:(OI)(CI)M /T /Q");
  installTestPlugins();
  controlAudiosrv(false);
  restoreAll(); // start from the original effects everywhere; only the chosen devices get the APO again
  bool ok = true;
  if (_wcsicmp(src.c_str(), dllPath().c_str()) != 0) ok = copyFileRetry(src, dllPath());
  ok = ok && registerCom();
  for (auto &ep : eps) ok = ok && attach(ep);
  if (ok && !all) removeFromOtherDevices(eps[0].guid);
  controlAudiosrv(true);
  return ok;
}

static bool uninstall() {
  enablePrivilege(SE_TAKE_OWNERSHIP_NAME);
  enablePrivilege(SE_RESTORE_NAME);
  controlAudiosrv(false);
  restoreAll();
  removeFromOtherDevices(L""); // also leftovers that have no backup
  unregisterCom();
  controlAudiosrv(true);
  if (!DeleteFileW(dllPath().c_str())) MoveFileExW(dllPath().c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
  return true;
}

// ---- check: play a tone, measure it on the loopback, read the APO status ---------------------
static bool isFloatFmt(const WAVEFORMATEX *wf) {
  if (wf->wBitsPerSample != 32) return false;
  if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
  return wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && ((const WAVEFORMATEXTENSIBLE *)wf)->SubFormat.Data1 == 3;
}

static void check() {
  IMMDeviceEnumerator *en = nullptr;
  IMMDevice *dev = nullptr;
  if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) ||
      FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) { logf(L"Couldn't open the device"); return; }
  IAudioClient *rc = nullptr, *lc = nullptr;
  dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&rc);
  dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void **)&lc);
  WAVEFORMATEX *wf = nullptr;
  if (!rc || !lc || FAILED(rc->GetMixFormat(&wf)) || !isFloatFmt(wf)) { logf(L"The mix format isn't float32."); return; }
  HRESULT h1 = rc->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 2000000, 0, wf, nullptr);
  HRESULT h2 = lc->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 2000000, 0, wf, nullptr);
  if (FAILED(h1) || FAILED(h2)) { logf(L"WASAPI init failed 0x%08lx 0x%08lx", h1, h2); return; }
  IAudioRenderClient *rend = nullptr;
  IAudioCaptureClient *cap = nullptr;
  rc->GetService(IID_PPV_ARGS(&rend));
  lc->GetService(IID_PPV_ARGS(&cap));
  UINT32 bufFrames = 0;
  rc->GetBufferSize(&bufFrames);
  const int ch = wf->nChannels;
  const double sr = wf->nSamplesPerSec, amp = 0.5;
  long long phase = 0;
  float capPeak = 0;
  unsigned long long capFrames = 0;
  lc->Start();
  rc->Start();
  ULONGLONG t0 = GetTickCount64();
  while (GetTickCount64() - t0 < 3000) {
    UINT32 pad = 0;
    rc->GetCurrentPadding(&pad);
    UINT32 n = bufFrames - pad;
    BYTE *p = nullptr;
    if (n && SUCCEEDED(rend->GetBuffer(n, &p))) {
      float *f = (float *)p;
      for (UINT32 i = 0; i < n; i++, phase++) {
        float s = (float)(amp * sin(2 * 3.14159265358979 * 1000.0 * phase / sr));
        for (int c = 0; c < ch; c++) f[i * ch + c] = s;
      }
      rend->ReleaseBuffer(n, 0);
    }
    UINT32 pkt = 0;
    while (SUCCEEDED(cap->GetNextPacketSize(&pkt)) && pkt) {
      BYTE *d;
      UINT32 frames;
      DWORD flags;
      if (FAILED(cap->GetBuffer(&d, &frames, &flags, nullptr, nullptr))) break;
      // skip the first 500 ms (ramp-up)
      if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && GetTickCount64() - t0 > 500) {
        const float *f = (const float *)d;
        for (UINT32 i = 0; i < frames * ch; i++) capPeak = fmaxf(capPeak, fabsf(f[i]));
      }
      capFrames += frames;
      cap->ReleaseBuffer(frames);
    }
    Sleep(5);
  }
  rc->Stop();
  lc->Stop();
  logf(L"Test tone peak %.3f → loopback peak %.4f (%.1f dB), %llu frames captured", amp, capPeak,
       capPeak > 0 ? 20 * log10(capPeak / amp) : -999.0, capFrames);
  rend->Release(); cap->Release(); rc->Release(); lc->Release();
  CoTaskMemFree(wf);
  dev->Release();
  en->Release();

  // what the APO reports through the shared state
  prapo::Shared *sh = prapo::mapShared();
  if (!sh) { logf(L"Can't open the shared state file."); return; }
  ULONGLONG age = GetTickCount64() - sh->writerTickMs.load();
  if (!sh->writerTickMs.load() || age > 3000) { logf(L"No reply from the APO: it didn't run."); return; }
  logf(L"APO active (reported %llu ms ago): %u Hz, %u ch, max %u frames, %u in chain", (unsigned long long)age,
       sh->sampleRate.load(), sh->channels.load(), sh->maxFrames.load(), sh->slotCount.load());
  for (uint32_t i = 0; i < sh->slotCount.load() && i < (uint32_t)prapo::kMaxSlots; ++i) {
    auto &st = sh->slots[i];
    logf(L"  #%u uid %u state %d renders %llu errors %llu %hs", i + 1, st.uid, st.state, (unsigned long long)st.renders,
         (unsigned long long)st.errors, st.error);
  }
}

static void writeLogFile(const wchar_t *what) {
  CreateDirectoryW(dataDir().c_str(), nullptr);
  std::wstring path = exeDir() + L"\\PluginRackAPOSetup.log";
  if (FILE *f = _wfopen(path.c_str(), L"a, ccs=UTF-8")) {
    fwprintf(f, L"==== %ls ====\n%ls\n", what, gLog.c_str());
    fclose(f);
  }
}

// PluginRackAPOSetup.exe [--install [<endpoint id>] | --install-all] [--uninstall] [--check] [--quiet]
int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  int argc = 0;
  LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  std::wstring endpointId;
  bool quiet = false, all = false;
  int choice = 0;
  for (int i = 1; i < argc; ++i) {
    std::wstring a = argv[i];
    if (a == L"--install") { choice = IDYES; if (i + 1 < argc && argv[i + 1][0] != L'-') endpointId = argv[++i]; }
    else if (a == L"--install-all") { choice = IDYES; all = true; }
    else if (a == L"--uninstall") choice = IDNO;
    else if (a == L"--check") choice = IDCANCEL;
    else if (a == L"--quiet") quiet = true;
  }
  LocalFree(argv);
  if (!choice) choice = MessageBoxW(nullptr,
      tr(L"dk PLUG-IN-RACK APO\n\n"
         L"[Yes] Install on the default output\n[No] Uninstall (restore the original settings)\n[Cancel] Check only",
         L"dk PLUG-IN-RACK APO\n\n"
         L"[예] 기본 출력 장치에 설치\n[아니요] 제거 (원래 설정으로 되돌림)\n[취소] 확인만"),
      L"dk PLUG-IN-RACK APO", MB_YESNOCANCEL | MB_ICONQUESTION);
  const wchar_t *what = L"Check";
  bool ok = true;
  if (choice == IDYES) { what = L"Install"; ok = install(endpointId, all); if (ok && !quiet) { Sleep(1500); check(); } }
  else if (choice == IDNO) { what = L"Uninstall"; ok = uninstall(); }
  else check();
  writeLogFile(what);
  std::wstring msg = korean() ? std::wstring(choice == IDYES ? L"설치" : choice == IDNO ? L"제거" : L"확인") + (ok ? L" 완료\n\n" : L" 실패\n\n") + gLog
                              : std::wstring(what) + (ok ? L" done\n\n" : L" failed\n\n") + gLog;
  if (!quiet || !ok) MessageBoxW(nullptr, msg.c_str(), L"dk PLUG-IN-RACK APO", MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONERROR));
  CoUninitialize();
  return ok ? 0 : 1;
}
