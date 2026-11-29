#include "audio.h"
#include "lang.h"

#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <propsys.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

const GUID kCLSID_MMDeviceEnumerator = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}};
const GUID kIID_IMMDeviceEnumerator = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
const GUID kIID_IAudioClient = {0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}};
const GUID kIID_IAudioRenderClient = {0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}};
const GUID kIID_IAudioCaptureClient = {0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}};
const GUID kIID_IMMNotificationClient = {0x7991EEC9, 0x7E89, 0x4D85, {0x83, 0x90, 0x6C, 0x70, 0x3C, 0xEC, 0x60, 0xC0}};
const GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}};
const PROPERTYKEY kPKEY_FriendlyName = {{0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}}, 14};

// Undocumented but stable since Windows 7 (used by the Sound control panel, EarTrumpet, SoundSwitch…).
const GUID kCLSID_PolicyConfig = {0x870AF99C, 0x171D, 0x4F9E, {0xAF, 0x0D, 0xE6, 0x3D, 0xF4, 0x0C, 0x2B, 0xC9}};
const GUID kIID_IPolicyConfig = {0xF8679F50, 0x850A, 0x41CF, {0x9C, 0x72, 0x43, 0x0F, 0x29, 0x02, 0x90, 0xC8}};
struct IPolicyConfig : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX **) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX *, WAVEFORMATEX *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};

template <class T> struct Com {
    T *p = nullptr;
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    ~Com() { if (p) p->Release(); }
    T **put() { if (p) { p->Release(); p = nullptr; } return &p; }
    T *operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

bool enumerator(Com<IMMDeviceEnumerator> &e) {
    return SUCCEEDED(CoCreateInstance(kCLSID_MMDeviceEnumerator, nullptr, CLSCTX_ALL, kIID_IMMDeviceEnumerator, (void **)e.put()));
}

std::wstring hrText(const wchar_t *what, HRESULT hr) {
    wchar_t b[160];
    swprintf(b, 160, L"%ls failed (0x%08lX)", what, (unsigned long)hr);
    return b;
}

std::wstring deviceName(IMMDevice *d) {
    Com<IPropertyStore> props;
    std::wstring name;
    if (SUCCEEDED(d->OpenPropertyStore(STGM_READ, props.put()))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(props->GetValue(kPKEY_FriendlyName, &v)) && v.vt == VT_LPWSTR) name = v.pwszVal;
        PropVariantClear(&v);
    }
    return name;
}

// ---- Sample formats ----
enum class Kind { F32, I16, I24, I32 };
struct Fmt {
    int channels = 2;
    Kind kind = Kind::F32;
    int bytesPerSample = 4;
    int frameBytes = 8;
    double rate = 48000;
};

Fmt describe(const WAVEFORMATEX *w) {
    Fmt f;
    f.channels = w->nChannels;
    f.rate = w->nSamplesPerSec;
    f.bytesPerSample = w->wBitsPerSample / 8;
    f.frameBytes = w->nBlockAlign;
    bool isFloat = w->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
    if (w->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
        auto *x = (const WAVEFORMATEXTENSIBLE *)w;
        isFloat = memcmp(&x->SubFormat, &kSubtypeFloat, sizeof(GUID)) == 0;
    }
    if (isFloat) f.kind = Kind::F32;
    else if (w->wBitsPerSample == 16) f.kind = Kind::I16;
    else if (w->wBitsPerSample == 24) f.kind = Kind::I24;
    else f.kind = Kind::I32;
    return f;
}

inline float readSample(const BYTE *p, Kind k) {
    switch (k) {
        case Kind::F32: { float v; memcpy(&v, p, 4); return v; }
        case Kind::I16: { int16_t v; memcpy(&v, p, 2); return v / 32768.f; }
        case Kind::I24: { int32_t v = (int32_t)(p[0] << 8 | p[1] << 16 | p[2] << 24); return v / 2147483648.f; }
        case Kind::I32: { int32_t v; memcpy(&v, p, 4); return v / 2147483648.f; }
    }
    return 0;
}

inline void writeSample(BYTE *p, Kind k, float v) {
    switch (k) {
        case Kind::F32: memcpy(p, &v, 4); return;
        case Kind::I16: { int16_t s = (int16_t)std::lrint(std::clamp(v, -1.f, 1.f) * 32767.f); memcpy(p, &s, 2); return; }
        case Kind::I24: {
            int32_t s = (int32_t)std::lrint(std::clamp(v, -1.f, 1.f) * 8388607.f);
            p[0] = (BYTE)s; p[1] = (BYTE)(s >> 8); p[2] = (BYTE)(s >> 16);
            return;
        }
        case Kind::I32: { int32_t s = (int32_t)std::llrint(std::clamp((double)v, -1.0, 1.0) * 2147483647.0); memcpy(p, &s, 4); return; }
    }
}

void enableProAudio() {
    DWORD task = 0;
    AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
}

uint64_t qpcNs() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
}

inline void peak(std::atomic<float> &a, float v) {
    float cur = a.load(std::memory_order_relaxed);
    while (v > cur && !a.compare_exchange_weak(cur, v, std::memory_order_relaxed)) {}
}

// ---- Device change notifications ----
struct DeviceWatcher : IMMNotificationClient {
    HWND hwnd;
    UINT msg;
    LONG refs = 1;
    DeviceWatcher(HWND h, UINT m) : hwnd(h), msg(m) {}
    void post() { PostMessageW(hwnd, msg, 0, 0); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **o) override {
        if (IsEqualIID(iid, IID_IUnknown) || IsEqualIID(iid, kIID_IMMNotificationClient)) { *o = this; AddRef(); return S_OK; }
        *o = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { return InterlockedDecrement(&refs); } // lives for the whole process
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { post(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { post(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { post(); return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole) post();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

// ---- Windowed-sinc resampler with drift control ----
/// Pulls source-rate frames from the ring and produces output-rate frames. The step is nudged so the ring stays
/// near `target` frames, which absorbs the clock drift between the virtual cable and the real output device.
class Resampler {
public:
    static constexpr int W = 24;   // taps per side
    static constexpr int P = 256;  // phases

    void setup(double ratio) {
        ratio_ = ratio;
        double c = std::min(1.0, 1.0 / ratio) * (std::fabs(ratio - 1) < 0.01 ? 0.985 : 0.95);
        const double beta = 9.0;
        auto i0 = [](double x) {
            double s = 1, t = 1;
            for (int k = 1; k < 40; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; }
            return s;
        };
        double i0b = i0(beta);
        table_.assign((P + 1) * 2 * W, 0.f);
        for (int p = 0; p <= P; ++p) {
            double t = (double)p / P, sum = 0;
            float *h = &table_[p * 2 * W];
            for (int k = 0; k < 2 * W; ++k) {
                double x = (k - (W - 1)) - t;
                double sinc = x == 0 ? 1.0 : std::sin(3.14159265358979323846 * c * x) / (3.14159265358979323846 * c * x);
                double r = x / W;
                double win = std::fabs(r) >= 1 ? 0 : i0(beta * std::sqrt(1 - r * r)) / i0b;
                h[k] = (float)(c * sinc * win);
                sum += h[k];
            }
            for (int k = 0; k < 2 * W; ++k) h[k] = (float)(h[k] / sum);
        }
        primed_ = false;
    }

    template <class RingT>
    void produce(RingT &ring, float *L, float *R, int n, double target, double sourceRate, std::atomic<uint64_t> &underruns) {
        size_t avail = ring.available();
        if (!primed_) {
            if (avail < target) { silence(L, R, n); return; }
            hist_.assign((W - 1) * 2, 0.f);
            pos_ = W - 1;
            fill_ = avail;
            primed_ = true;
        }
        if (avail > target + sourceRate * 0.15) { // big backlog (e.g. after a stall): jump back to the target
            ring.skip(avail - (size_t)target);
            avail = (size_t)target;
            fill_ = target;
        }
        fill_ += 0.005 * ((double)avail - fill_);
        double errSec = (fill_ - target) / sourceRate;
        double step = ratio_ * (1 + std::clamp(errSec * 0.1, -0.002, 0.002));

        size_t have = hist_.size() / 2;
        size_t need = (size_t)std::floor(pos_ + (n - 1) * step) + W + 1;
        if (need > have) {
            size_t pull = need - have;
            if (avail < pull) { // ran dry: go silent and wait until the ring refills
                primed_ = false;
                underruns.fetch_add(1, std::memory_order_relaxed);
                silence(L, R, n);
                return;
            }
            hist_.resize(need * 2);
            ring.read(&hist_[have * 2], pull);
        }
        for (int i = 0; i < n; ++i) {
            double ip = std::floor(pos_);
            double t = (pos_ - ip) * P;
            int ph = (int)t;
            float f = (float)(t - ph);
            const float *h0 = &table_[ph * 2 * W], *h1 = h0 + 2 * W;
            const float *x = &hist_[((size_t)ip - (W - 1)) * 2];
            float l = 0, r = 0;
            for (int k = 0; k < 2 * W; ++k) {
                float c = h0[k] + f * (h1[k] - h0[k]);
                l += c * x[2 * k];
                r += c * x[2 * k + 1];
            }
            L[i] = l;
            R[i] = r;
            pos_ += step;
        }
        size_t drop = (size_t)std::floor(pos_) - (W - 1);
        if (drop > 0) {
            hist_.erase(hist_.begin(), hist_.begin() + drop * 2);
            pos_ -= (double)drop;
        }
    }

private:
    static void silence(float *L, float *R, int n) {
        memset(L, 0, n * sizeof(float));
        memset(R, 0, n * sizeof(float));
    }
    double ratio_ = 1, pos_ = 0, fill_ = 0;
    bool primed_ = false;
    std::vector<float> table_, hist_;
};

} // namespace

// ---- Ring buffer (single producer: capture thread, single consumer: render thread) ----
struct Engine::Ring {
    std::vector<float> buf;
    size_t cap;
    std::atomic<size_t> w{0}, r{0};
    explicit Ring(size_t frames) : buf(frames * 2), cap(frames) {}
    size_t available() const { return w.load(std::memory_order_acquire) - r.load(std::memory_order_acquire); }
    bool write(const float *lr, size_t n) {
        size_t wi = w.load(std::memory_order_relaxed), ri = r.load(std::memory_order_acquire);
        if (cap - (wi - ri) < n) return false;
        for (size_t i = 0; i < n; ++i) {
            size_t k = (wi + i) % cap;
            buf[2 * k] = lr[2 * i];
            buf[2 * k + 1] = lr[2 * i + 1];
        }
        w.store(wi + n, std::memory_order_release);
        return true;
    }
    void read(float *lr, size_t n) {
        size_t ri = r.load(std::memory_order_relaxed);
        for (size_t i = 0; i < n; ++i) {
            size_t k = (ri + i) % cap;
            lr[2 * i] = buf[2 * k];
            lr[2 * i + 1] = buf[2 * k + 1];
        }
        r.store(ri + n, std::memory_order_release);
    }
    void skip(size_t n) { r.store(r.load(std::memory_order_relaxed) + n, std::memory_order_release); }
};

// ---- Devices ----
std::vector<AudioDevice> listRenderDevices() {
    std::vector<AudioDevice> out;
    Com<IMMDeviceEnumerator> e;
    if (!enumerator(e)) return out;
    Com<IMMDeviceCollection> coll;
    if (FAILED(e->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, coll.put()))) return out;
    UINT n = 0;
    coll->GetCount(&n);
    for (UINT i = 0; i < n; ++i) {
        Com<IMMDevice> d;
        if (FAILED(coll->Item(i, d.put()))) continue;
        LPWSTR id = nullptr;
        if (FAILED(d->GetId(&id))) continue;
        out.push_back({id, deviceName(d.p)});
        CoTaskMemFree(id);
    }
    return out;
}

std::wstring defaultRenderDeviceId() {
    Com<IMMDeviceEnumerator> e;
    if (!enumerator(e)) return {};
    Com<IMMDevice> d;
    if (FAILED(e->GetDefaultAudioEndpoint(eRender, eConsole, d.put()))) return {};
    LPWSTR id = nullptr;
    std::wstring s;
    if (SUCCEEDED(d->GetId(&id))) s = id;
    CoTaskMemFree(id);
    return s;
}

bool setDefaultRenderDeviceInProcess(const std::wstring &id) {
    Com<IPolicyConfig> pc;
    HRESULT hr = CoCreateInstance(kCLSID_PolicyConfig, nullptr, CLSCTX_ALL, kIID_IPolicyConfig, (void **)pc.put());
    logf("policy config create: 0x%08lX %p", (unsigned long)hr, (void *)pc.p);
    if (FAILED(hr)) return false;
    bool ok = true;
    for (ERole r : {eConsole, eMultimedia, eCommunications}) {
        hr = pc->SetDefaultEndpoint(id.c_str(), r);
        logf("SetDefaultEndpoint role %d: 0x%08lX", (int)r, (unsigned long)hr);
        ok &= SUCCEEDED(hr);
    }
    return ok;
}

bool looksVirtual(const std::wstring &name) {
    std::wstring n = name;
    for (auto &c : n) c = (wchar_t)towlower(c);
    for (const wchar_t *k : {L"cable", L"virtual", L"voicemeeter", L"vb-audio", L"blackhole"})
        if (n.find(k) != std::wstring::npos) return true;
    return false;
}

void watchDevices(HWND hwnd, UINT msg) {
    static Com<IMMDeviceEnumerator> e;
    if (!enumerator(e)) return;
    e->RegisterEndpointNotificationCallback(new DeviceWatcher(hwnd, msg));
}

// ---- Engine ----
void Engine::reportInit(int bit, bool ok, const std::wstring &err) {
    std::lock_guard<std::mutex> g(initM_);
    if (ok) initDone_ |= bit;
    else if (!initFailed_) { initFailed_ = true; initErr_ = err; }
    initCv_.notify_all();
}

bool Engine::start(const std::wstring &sourceId, const std::wstring &outputId, std::wstring &err) {
    stop();
    if (sourceId.empty() || outputId.empty()) { err = tr(L"No device selected", L"장치가 선택되지 않았어요"); return false; }
    if (sourceId == outputId) { err = tr(L"Source and output are the same device", L"SOURCE와 OUTPUT이 같은 장치예요"); return false; }
    quit_ = false;
    deviceLost = false;
    initDone_ = 0;
    initFailed_ = false;
    initErr_.clear();
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ring_ = new Ring(1 << 17);
    capture_ = std::thread(&Engine::captureMain, this, sourceId);
    render_ = std::thread(&Engine::renderMain, this, outputId);
    std::unique_lock<std::mutex> lk(initM_);
    bool done = initCv_.wait_for(lk, std::chrono::seconds(6), [&] { return initFailed_ || initDone_ == 3; });
    bool ok = done && !initFailed_;
    if (!ok) {
        err = initFailed_ ? initErr_ : tr(L"The audio device isn't responding", L"오디오 장치가 응답하지 않아요");
        lk.unlock();
        stop();
        return false;
    }
    running_ = true;
    logf("engine started: source %.0f Hz -> output %.0f Hz, block %d", sourceRate, sampleRate, blockSize);
    return true;
}

void Engine::stop() {
    if (!capture_.joinable() && !render_.joinable()) return;
    quit_ = true;
    if (stopEvent_) SetEvent(stopEvent_);
    {
        std::lock_guard<std::mutex> g(initM_);
        initFailed_ = true; // releases a render thread still waiting for the capture side
        initCv_.notify_all();
    }
    if (capture_.joinable()) capture_.join();
    if (render_.joinable()) render_.join();
    if (stopEvent_) { CloseHandle(stopEvent_); stopEvent_ = nullptr; }
    delete ring_;
    ring_ = nullptr;
    running_ = false;
}

void Engine::captureMain(std::wstring id) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        Com<IMMDeviceEnumerator> e;
        Com<IMMDevice> dev;
        Com<IAudioClient> client;
        Com<IAudioCaptureClient> cap;
        WAVEFORMATEX *wfx = nullptr;
        HRESULT hr;
        if (!enumerator(e)) { reportInit(1, false, tr(L"Can't open the audio system", L"오디오 시스템을 열 수 없어요")); goto done; }
        if (FAILED(hr = e->GetDevice(id.c_str(), dev.put()))) { reportInit(1, false, hrText(L"Opening the source device", hr)); goto done; }
        if (FAILED(hr = dev->Activate(kIID_IAudioClient, CLSCTX_ALL, nullptr, (void **)client.put()))) { reportInit(1, false, hrText(L"Activating the source device", hr)); goto done; }
        if (FAILED(hr = client->GetMixFormat(&wfx))) { reportInit(1, false, hrText(L"Reading the source format", hr)); goto done; }
        {
            Fmt f = describe(wfx);
            hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 2000000, 0, wfx, nullptr);
            CoTaskMemFree(wfx);
            if (FAILED(hr)) { reportInit(1, false, hrText(L"Preparing capture", hr)); goto done; }
            if (FAILED(hr = client->GetService(kIID_IAudioCaptureClient, (void **)cap.put()))) { reportInit(1, false, hrText(L"Capture service", hr)); goto done; }
            sourceRate = f.rate;
            if (FAILED(hr = client->Start())) { reportInit(1, false, hrText(L"Starting capture", hr)); goto done; }
            reportInit(1, true, {});
            enableProAudio();
            std::vector<float> tmp;
            while (WaitForSingleObject(stopEvent_, 2) == WAIT_TIMEOUT) {
                UINT32 packet = 0;
                if (FAILED(hr = cap->GetNextPacketSize(&packet))) { deviceLost = true; logf("capture lost: 0x%08lX", (unsigned long)hr); break; }
                while (packet > 0) {
                    BYTE *data = nullptr;
                    UINT32 frames = 0;
                    DWORD flags = 0;
                    if (FAILED(hr = cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) { deviceLost = true; break; }
                    tmp.resize(frames * 2);
                    if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
                        std::fill(tmp.begin(), tmp.end(), 0.f);
                    } else {
                        for (UINT32 i = 0; i < frames; ++i) {
                            const BYTE *fr = data + (size_t)i * f.frameBytes;
                            float l = readSample(fr, f.kind);
                            float r = f.channels > 1 ? readSample(fr + f.bytesPerSample, f.kind) : l;
                            tmp[2 * i] = l;
                            tmp[2 * i + 1] = r;
                        }
                    }
                    cap->ReleaseBuffer(frames);
                    capturedFrames.fetch_add(frames, std::memory_order_relaxed);
                    if (!ring_->write(tmp.data(), frames)) overruns.fetch_add(1, std::memory_order_relaxed);
                    if (FAILED(cap->GetNextPacketSize(&packet))) break;
                }
                if (deviceLost) break;
            }
            client->Stop();
        }
    done:;
    }
    CoUninitialize();
}

void Engine::renderMain(std::wstring id) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    {
        Com<IMMDeviceEnumerator> e;
        Com<IMMDevice> dev;
        Com<IAudioClient> client;
        Com<IAudioRenderClient> rc;
        WAVEFORMATEX *wfx = nullptr;
        HRESULT hr;
        UINT32 bufFrames = 0;
        REFERENCE_TIME defPeriod = 0, minPeriod = 0;
        Fmt f;
        if (!enumerator(e)) { reportInit(2, false, tr(L"Can't open the audio system", L"오디오 시스템을 열 수 없어요")); goto done; }
        if (FAILED(hr = e->GetDevice(id.c_str(), dev.put()))) { reportInit(2, false, hrText(L"Opening the output device", hr)); goto done; }
        if (FAILED(hr = dev->Activate(kIID_IAudioClient, CLSCTX_ALL, nullptr, (void **)client.put()))) { reportInit(2, false, hrText(L"Activating the output device", hr)); goto done; }
        if (FAILED(hr = client->GetMixFormat(&wfx))) { reportInit(2, false, hrText(L"Reading the output format", hr)); goto done; }
        f = describe(wfx);
        client->GetDevicePeriod(&defPeriod, &minPeriod);
        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 200000, 0, wfx, nullptr);
        CoTaskMemFree(wfx);
        if (FAILED(hr)) { reportInit(2, false, hrText(L"Preparing output", hr)); goto done; }
        client->SetEventHandle(ev);
        client->GetBufferSize(&bufFrames);
        if (FAILED(hr = client->GetService(kIID_IAudioRenderClient, (void **)rc.put()))) { reportInit(2, false, hrText(L"Output service", hr)); goto done; }
        sampleRate = f.rate;
        blockSize = std::clamp((int)std::lround(f.rate * defPeriod / 1e7), 32, (int)bufFrames);
        {
            BYTE *d = nullptr;
            if (SUCCEEDED(rc->GetBuffer(bufFrames, &d))) rc->ReleaseBuffer(bufFrames, AUDCLNT_BUFFERFLAGS_SILENT);
        }
        if (FAILED(hr = client->Start())) { reportInit(2, false, hrText(L"Starting output", hr)); goto done; }
        reportInit(2, true, {});
        {
            std::unique_lock<std::mutex> lk(initM_);
            initCv_.wait(lk, [&] { return initFailed_ || initDone_ == 3; });
            if (initFailed_) { client->Stop(); goto done; }
        }
        enableProAudio();
        {
            Resampler rs;
            rs.setup(sourceRate / sampleRate);
            double target = sourceRate * 0.030 + blockSize * (sourceRate / sampleRate);
            std::vector<float> A(blockSize), B(blockSize), C(blockSize), D(blockSize);
            HANDLE waits[2] = {stopEvent_, ev};
            while (!quit_) {
                DWORD w = WaitForMultipleObjects(2, waits, FALSE, 2000);
                if (w == WAIT_OBJECT_0) break;
                if (w != WAIT_OBJECT_0 + 1) continue;
                UINT32 pad = 0;
                if (FAILED(hr = client->GetCurrentPadding(&pad))) { deviceLost = true; logf("render lost: 0x%08lX", (unsigned long)hr); break; }
                UINT32 avail = bufFrames - pad;
                if (avail == 0) continue;
                BYTE *data = nullptr;
                if (FAILED(hr = rc->GetBuffer(avail, &data))) { deviceLost = true; break; }
                callbacks.fetch_add(1, std::memory_order_relaxed);
                for (UINT32 done = 0; done < avail;) {
                    int n = (int)std::min<UINT32>(avail - done, (UINT32)blockSize);
                    float *L = A.data(), *R = B.data(), *L2 = C.data(), *R2 = D.data();
                    rs.produce(*ring_, L, R, n, target, sourceRate, underruns);
                    float pi0 = 0, pi1 = 0;
                    for (int i = 0; i < n; ++i) { pi0 = std::max(pi0, std::fabs(L[i])); pi1 = std::max(pi1, std::fabs(R[i])); }
                    peak(inPeak[0], pi0);
                    peak(inPeak[1], pi1);
                    if (!bypassAll.load(std::memory_order_relaxed)) {
                        std::unique_lock<std::mutex> lk(chainMutex, std::try_to_lock);
                        if (lk.owns_lock()) {
                            uint64_t t = qpcNs();
                            for (Slot *s : chain) {
                                if (!s->plug || !s->prepared || s->bypassed.load(std::memory_order_relaxed) || n > s->maxBlock) continue;
                                int r = vst3_process(s->plug, L, R, L2, R2, n, t);
                                s->renders.fetch_add(1, std::memory_order_relaxed);
                                s->lastStatus.store(r, std::memory_order_relaxed);
                                if (r == 0) { std::swap(L, L2); std::swap(R, R2); }
                                else s->errors.fetch_add(1, std::memory_order_relaxed);
                            }
                        }
                    }
                    float g = masterGain.load(std::memory_order_relaxed), po0 = 0, po1 = 0;
                    BYTE *out = data + (size_t)done * f.frameBytes;
                    for (int i = 0; i < n; ++i) {
                        float l = L[i] * g, r = R[i] * g;
                        if (!std::isfinite(l)) l = 0;
                        if (!std::isfinite(r)) r = 0;
                        po0 = std::max(po0, std::fabs(l));
                        po1 = std::max(po1, std::fabs(r));
                        BYTE *fr = out + (size_t)i * f.frameBytes;
                        for (int c = 0; c < f.channels; ++c)
                            writeSample(fr + c * f.bytesPerSample, f.kind, c == 0 ? l : (c == 1 ? r : 0.f));
                    }
                    if (f.channels == 1) for (int i = 0; i < n; ++i) writeSample(out + (size_t)i * f.frameBytes, f.kind, 0.5f * (L[i] + R[i]) * g);
                    peak(outPeak[0], po0);
                    peak(outPeak[1], po1);
                    done += n;
                }
                rc->ReleaseBuffer(avail, 0);
            }
        }
        client->Stop();
    done:;
    }
    CloseHandle(ev);
    CoUninitialize();
}

bool setDefaultRenderDevice(const std::wstring &id) {
    // Runs in a child process: the undocumented policy interface can crash on some systems (e.g. x64 emulation on ARM).
    wchar_t exe[MAX_PATH * 4];
    GetModuleFileNameW(nullptr, exe, (DWORD)(sizeof exe / sizeof exe[0]));
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --set-default-output \"" + id + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    DWORD code = 1;
    if (WaitForSingleObject(pi.hProcess, 4000) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 2);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    logf("set default output: exit %lu", code);
    return code == 0;
}
