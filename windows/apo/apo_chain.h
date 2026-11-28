// The VST3 chain inside the APO. One ChainHost per APO instance; all plugin work except processing runs on a
// single process-wide "host thread" (the plugins' main thread), processing runs on the audio engine's thread.
#pragma once
#include "apo_shared.h"
#include "vst3host.h"
#include <atomic>
#include <memory>
#include <string>
#include <vector>

void apoLog(const char *fmt, ...);
/// True once the host thread exists; the DLL must then stay loaded until the process exits.
bool apoHostStarted();

class ChainHost {
public:
    ChainHost();
    ~ChainHost();

    /// Not realtime. Called from LockForProcess / UnlockForProcess.
    void lock(uint32_t sampleRate, uint32_t channels, uint32_t maxFrames);
    void unlock();

    /// Realtime. Interleaved float32, `channels` as locked. in may equal out.
    void process(const float *in, float *out, uint32_t frames);

    /// Host thread only.
    void poll();

private:
    struct Inst {
        uint32_t uid = 0;
        VST3Plugin *plug = nullptr;
        std::string path, cid, error;
        uint32_t stateRev = 0;
        bool prepared = false;
        std::atomic<bool> bypassed{false};
        std::atomic<int> lastStatus{0};
        std::atomic<uint64_t> renders{0}, errors{0};
        ChainHost *owner = nullptr;
    };
    struct Active {
        std::vector<Inst *> list;
    };

    void rebuild(bool reprepare);
    bool prepare(Inst &it);
    void waitForAudioThread();
    void publish(uint64_t now);
    static void onOutputParam(void *ctx, uint32_t id, double v);

    prapo::Shared *shm_ = nullptr;
    uint64_t id_ = 0;
    // format (written while unlocked / by lock())
    std::atomic<bool> locked_{false};
    uint32_t sampleRate_ = 48000, channels_ = 2, maxFrames_ = 0;
    std::vector<float> bufL_, bufR_;
    bool needPrepare_ = false;
    uint32_t lastSeq_ = 0xffffffff;
    uint64_t paramRead_ = 0;
    bool paramReadInit_ = false;

    std::vector<std::unique_ptr<Inst>> insts_; // host thread
    std::atomic<Active *> active_{nullptr};
    std::atomic<int> rtBusy_{0};
    std::atomic<uint64_t> lastProcessTick_{0};
    std::atomic<uint32_t> peak_[4]{};
    std::vector<prapo::ParamEvent> pendingOuts_; // host thread
};
