// The APO runs inside the Windows audio engine (audiodg.exe), which is always native: on Windows on ARM it is an
// ARM64 process and cannot load an x64 PluginRackAPO.dll (opening any stream on that device then fails with
// 0x800700C1). The app itself may still run emulated, so both the app and the setup tool check the DLL's machine
// type against the Windows architecture, not against their own.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <string>

namespace prapo {

constexpr USHORT kMachineX64 = 0x8664;
constexpr USHORT kMachineArm64 = 0xAA64;

/// IMAGE_FILE_MACHINE_* of Windows itself (ARM64 on Windows on ARM, even inside an emulated x64 process).
inline USHORT nativeMachine() {
    using Fn = BOOL(WINAPI *)(HANDLE, USHORT *, USHORT *);
    auto fn = (Fn)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2");
    USHORT process = 0, native = 0;
    if (fn && fn(GetCurrentProcess(), &process, &native) && native) return native;
    return kMachineX64; // IsWow64Process2 needs Windows 10 1709; older builds have no ARM64 desktop apps
}

/// Machine type in a PE file's header, or 0 if it cannot be read.
inline USHORT fileMachine(const std::wstring &path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    USHORT machine = 0;
    IMAGE_DOS_HEADER dos{};
    DWORD got = 0, sig = 0;
    if (ReadFile(h, &dos, sizeof dos, &got, nullptr) && got == sizeof dos && dos.e_magic == IMAGE_DOS_SIGNATURE &&
        SetFilePointer(h, dos.e_lfanew, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
        ReadFile(h, &sig, sizeof sig, &got, nullptr) && got == sizeof sig && sig == IMAGE_NT_SIGNATURE &&
        ReadFile(h, &machine, sizeof machine, &got, nullptr) && got == sizeof machine) {
    } else {
        machine = 0;
    }
    CloseHandle(h);
    return machine;
}

inline const wchar_t *machineName(USHORT m) {
    return m == kMachineArm64 ? L"ARM64" : m == kMachineX64 ? L"x64" : L"unknown";
}

/// False when the DLL exists but is built for another architecture than this Windows (unreadable counts as fitting).
inline bool dllFitsThisPc(const std::wstring &dll) {
    USHORT m = fileMachine(dll);
    return m == 0 || m == nativeMachine();
}

} // namespace prapo
