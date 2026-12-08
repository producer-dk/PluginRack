// WASAPI engine: loopback-captures a render endpoint (the virtual cable that Windows plays into),
// runs the VST3 chain, and plays the result on the real output device.
#pragma once
#include "common.h"
#include "vst3host.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct AudioDevice {
    std::wstring id, name;
};

std::vector<AudioDevice> listRenderDevices();
std::wstring defaultRenderDeviceId();
/// Makes `id` the Windows default output (console, multimedia and communications roles).
bool setDefaultRenderDevice(const std::wstring &id);
/// The actual switch (used by the `--set-default-output <id>` child process).
bool setDefaultRenderDeviceInProcess(const std::wstring &id);
/// Name looks like a virtual cable (VB-CABLE, VoiceMeeter, "Virtual"...).
bool looksVirtual(const std::wstring &name);

/// Notifies `hwnd` with `msg` (posted) when the default output or the device list changes.
void watchDevices(HWND hwnd, UINT msg);

/// One plugin instance in the chain. The UI owns it; the audio thread reads it under Engine::chainMutex.
struct Slot {
    VST3Plugin *plug = nullptr;
    std::string path, cid, name, vendor;
    std::string savedState; // base64, kept when the plugin cannot be loaded so nothing is lost
    std::string loadError;
    bool prepared = false;
    int maxBlock = 0;
    std::atomic<bool> bypassed{false};
    std::atomic<int> lastStatus{0};
    std::atomic<uint64_t> renders{0}, errors{0};
    HWND editor = nullptr;
    // APO mode: this instance is a mirror for the editor; the APO runs the real one (matched by uid).
    uint32_t uid = 0;
    bool parked = false;            // mirror unloaded while its editor is closed (so its files aren't locked)
    std::string lastState;          // base64 state as last saved (also sent to the APO)
    bool apoKnown = false;          // the APO reported this slot
    int apoCode = 0, apoLast = 0;   // prapo::SlotState, last process status
    uint64_t apoRenders = 0, apoErrors = 0;
    std::string apoError;
};

class Engine {
public:
    ~Engine() { stop(); }

    /// Opens both devices and starts audio. Blocks until both streams are running or failed.
    bool start(const std::wstring &sourceId, const std::wstring &outputId, std::wstring &err);
    void stop();
    bool running() const { return running_.load(); }

    // Valid while running.
    double sampleRate = 48000;
    int blockSize = 480;
    double sourceRate = 48000;

    std::atomic<bool> bypassAll{false};
    std::atomic<float> masterGain{1.0f};
    /// Peaks since the UI last read them (UI exchanges with 0).
    std::atomic<float> inPeak[2]{}, outPeak[2]{};
    std::atomic<uint64_t> underruns{0}, overruns{0}, callbacks{0}, capturedFrames{0};
    /// Set by the audio threads when a device disappears / changes format; the UI restarts the engine.
    std::atomic<bool> deviceLost{false};

    /// The audio thread try-locks this per block and passes audio through when it cannot get it.
    std::mutex chainMutex;
    std::vector<Slot *> chain; // under chainMutex

private:
    void captureMain(std::wstring id);
    void renderMain(std::wstring id);

    std::atomic<bool> running_{false};
    std::atomic<bool> quit_{false};
    std::thread capture_, render_;
    HANDLE stopEvent_ = nullptr;

    // Startup handshake.
    std::mutex initM_;
    std::condition_variable initCv_;
    int initDone_ = 0; // bit 1 = capture, bit 2 = render
    bool initFailed_ = false;
    std::wstring initErr_;
    void reportInit(int bit, bool ok, const std::wstring &err);

    struct Ring;
    Ring *ring_ = nullptr;
};
