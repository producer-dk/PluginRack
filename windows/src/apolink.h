// The app's side of APO mode: the chain runs inside the Windows audio engine (PluginRackAPO.dll); the app keeps
// "mirror" instances of the same plugins for their editors and forwards edits / receives meters through
// %ProgramData%\PluginRack (see apo/apo_shared.h).
#pragma once
#include "../apo/apo_shared.h"
#include <string>
#include <vector>

struct Slot;

class ApoLink {
public:
    /// PluginRackAPOSetup.exe and a PluginRackAPO.dll this Windows can load ship next to PluginRack.exe.
    static bool available();
    /// Why the APO next to PluginRack.exe cannot be used on this PC (x64 build on Windows on ARM), or "".
    static std::wstring archProblem();
    /// The APO DLL installed in Program Files is built for another architecture than this Windows, so the
    /// audio engine cannot load it and the device it is applied to plays nothing.
    static bool installedDllMismatch();
    /// Endpoint id ("{0.0.0.00000000}.{guid}") of the output device the APO is attached to, or "".
    static std::wstring installedDevice();
    /// Endpoint ids of every output device the APO is attached to ("All outputs" attaches it to each one).
    static std::vector<std::wstring> installedDevices();
    /// Runs the elevated setup tool (UAC prompt). Returns its exit code, or -1 if it did not run (e.g. cancelled).
    static int runSetup(HWND owner, const std::wstring &args);

    bool open();
    bool isOpen() const { return shm_ != nullptr; }
    /// The APO reported within the last two seconds (it only runs while the device is playing).
    bool alive() const;

    void writeChain(const std::vector<Slot *> &chain);
    void pushParam(uint32_t uid, uint32_t paramID, double value);
    void setBypass(bool on);
    void setGain(float linear);

    /// Peaks since the last call (in L, in R, out L, out R).
    void takePeaks(float out[4]);
    /// Output parameter events (meters) since the last call.
    std::vector<prapo::ParamEvent> takeOutputs();
    /// Per-slot status as last reported by the APO.
    bool slotStatus(uint32_t uid, prapo::SlotStatus &out) const;
    uint32_t sampleRate() const { return shm_ ? shm_->sampleRate.load() : 0; }
    uint32_t maxFrames() const { return shm_ ? shm_->maxFrames.load() : 0; }
    bool chainApplied() const;

private:
    prapo::Shared *shm_ = nullptr;
    uint64_t outRead_ = 0;
    bool outInit_ = false;
    uint32_t lastSeq_ = 0;
};
