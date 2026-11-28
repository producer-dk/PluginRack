// Shared state between PluginRack.exe (the UI, running as the user) and the PluginRack APO (running inside
// audiodg.exe as LOCAL SERVICE). Both map the same file in %ProgramData%\PluginRack, a folder the installer
// makes writable for everyone, so no named kernel objects (which need extra privileges across sessions) are used.
//
//   apo-shm.bin    this struct (memory-mapped)
//   apo-chain.txt  the chain, one plugin per line:  uid \t bypassed \t stateRev \t path \t cid \t base64 state
//                  rewritten by the app, followed by an increment of chainSeq.
//
// Parameter edits made in the app's plugin editors travel through `params` (app -> every APO instance), and
// output parameters (meters) through `outs` (the "primary" APO instance -> app).
#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>

namespace prapo {

constexpr uint32_t kMagic = 0x50524150; // "PRAP"
constexpr uint32_t kVersion = 1;
constexpr int kRing = 4096;
constexpr int kMaxSlots = 64;

struct ParamEvent {
    uint32_t uid, id;
    double value;
};

enum SlotState : int32_t { SlotNone = 0, SlotOk = 1, SlotLoadFailed = 2, SlotPrepareFailed = 3, SlotLoading = 4 };

struct SlotStatus {
    uint32_t uid;
    int32_t state;
    int32_t lastStatus;
    uint32_t reserved;
    uint64_t renders, errors;
    char error[160];
};

struct Shared {
    uint32_t magic, version;
    // ---- written by the app
    std::atomic<uint32_t> chainSeq;
    std::atomic<uint32_t> bypassAll;
    std::atomic<uint32_t> masterGainBits; // float
    std::atomic<uint64_t> paramWrite;     // events written so far; slot = n % kRing
    ParamEvent params[kRing];
    // ---- written by the primary APO instance
    std::atomic<uint64_t> writerId;
    std::atomic<uint64_t> writerTickMs; // GetTickCount64() of the primary's last report (heartbeat)
    std::atomic<uint32_t> appliedSeq;   // chainSeq the primary has loaded
    std::atomic<uint32_t> sampleRate, channels, maxFrames;
    std::atomic<uint32_t> peakBits[4];  // in L, in R, out L, out R (float); max-hold, the app exchanges with 0
    std::atomic<uint64_t> outWrite;
    ParamEvent outs[kRing];
    std::atomic<uint32_t> slotCount;
    SlotStatus slots[kMaxSlots];
};

inline float bitsToFloat(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }
inline uint32_t floatToBits(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }
inline void raisePeak(std::atomic<uint32_t> &a, float v) {
    uint32_t cur = a.load(std::memory_order_relaxed);
    while (bitsToFloat(cur) < v && !a.compare_exchange_weak(cur, floatToBits(v), std::memory_order_relaxed)) {}
}

inline std::wstring dataDir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"ProgramData", buf, MAX_PATH);
    std::wstring d = (n && n < MAX_PATH) ? buf : L"C:\\ProgramData";
    return d + L"\\PluginRack";
}
inline std::wstring shmPath() { return dataDir() + L"\\apo-shm.bin"; }
inline std::wstring chainPath() { return dataDir() + L"\\apo-chain.txt"; }

/// Maps apo-shm.bin (creating/initializing it when needed). nullptr if the folder is missing or not writable.
inline Shared *mapShared() {
    HANDLE f = CreateFileW(shmPath().c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return nullptr;
    LARGE_INTEGER size{};
    GetFileSizeEx(f, &size);
    if (size.QuadPart < (LONGLONG)sizeof(Shared)) {
        LARGE_INTEGER want;
        want.QuadPart = sizeof(Shared);
        SetFilePointerEx(f, want, nullptr, FILE_BEGIN);
        SetEndOfFile(f);
    }
    HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READWRITE, 0, (DWORD)sizeof(Shared), nullptr);
    CloseHandle(f);
    if (!m) return nullptr;
    auto *s = (Shared *)MapViewOfFile(m, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared));
    CloseHandle(m);
    if (!s) return nullptr;
    if (s->magic != kMagic || s->version != kVersion) {
        memset((void *)s, 0, sizeof(Shared));
        s->masterGainBits = floatToBits(1.0f);
        s->version = kVersion;
        s->magic = kMagic;
    }
    return s;
}

} // namespace prapo
