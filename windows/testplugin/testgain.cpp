// "PR Test Gain": a tiny VST3 effect used to test PluginRack for Windows without third-party plugins.
// Separate processor + controller, one gain parameter, an output meter parameter (processor -> controller),
// saved state, and a resizable Win32 editor with a gain slider and a live meter.
#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "public.sdk/source/common/pluginview.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "public.sdk/source/vst/vsteditcontroller.h"

#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace Steinberg;
using namespace Steinberg::Vst;

static const FUID kProcessorUID(0x5052AA01, 0x7E57A1A1, 0x9A11C0DE, 0x00000001);
static const FUID kControllerUID(0x5052AA01, 0x7E57A1A1, 0x9A11C0DE, 0x00000002);
enum : ParamID { kGain = 0, kMeter = 1 };

static double normToDb(double n) { return -24.0 + 36.0 * n; }

// ---------------------------------------------------------------- processor
class TestProcessor : public AudioEffect {
public:
    TestProcessor() { setControllerClass(kControllerUID); }
    static FUnknown *create(void *) { return (IAudioProcessor *)new TestProcessor(); }

    tresult PLUGIN_API initialize(FUnknown *ctx) override {
        tresult r = AudioEffect::initialize(ctx);
        if (r != kResultOk) return r;
        addAudioInput(STR16("Stereo In"), SpeakerArr::kStereo);
        addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
        return kResultOk;
    }
    tresult PLUGIN_API setBusArrangements(SpeakerArrangement *in, int32 nIn, SpeakerArrangement *out, int32 nOut) override {
        if (nIn == 1 && nOut == 1 && in[0] == SpeakerArr::kStereo && out[0] == SpeakerArr::kStereo)
            return AudioEffect::setBusArrangements(in, nIn, out, nOut);
        return kResultFalse;
    }
    tresult PLUGIN_API canProcessSampleSize(int32 s) override { return s == kSample32 ? kResultTrue : kResultFalse; }

    tresult PLUGIN_API process(ProcessData &data) override {
        if (data.inputParameterChanges) {
            for (int32 i = 0; i < data.inputParameterChanges->getParameterCount(); ++i) {
                auto *q = data.inputParameterChanges->getParameterData(i);
                int32 off;
                ParamValue v;
                if (q && q->getParameterId() == kGain && q->getPoint(q->getPointCount() - 1, off, v) == kResultOk) gain_ = v;
            }
        }
        if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples <= 0) return kResultOk;
        float g = (float)std::pow(10.0, normToDb(gain_) / 20.0), peak = 0;
        auto &in = data.inputs[0], &out = data.outputs[0];
        for (int32 c = 0; c < out.numChannels; ++c) {
            float *src = in.channelBuffers32[std::min(c, in.numChannels - 1)], *dst = out.channelBuffers32[c];
            for (int32 i = 0; i < data.numSamples; ++i) {
                dst[i] = src[i] * g;
                peak = std::max(peak, std::fabs(dst[i]));
            }
        }
        if (data.outputParameterChanges) {
            double db = peak > 0 ? 20 * std::log10(peak) : -100;
            int32 idx = 0, pi = 0;
            if (auto *q = data.outputParameterChanges->addParameterData(kMeter, idx))
                q->addPoint(0, std::clamp((db + 60) / 60, 0.0, 1.0), pi);
        }
        return kResultOk;
    }

    tresult PLUGIN_API setState(IBStream *s) override {
        IBStreamer st(s, kLittleEndian);
        double v;
        if (!st.readDouble(v)) return kResultFalse;
        gain_ = v;
        return kResultOk;
    }
    tresult PLUGIN_API getState(IBStream *s) override {
        IBStreamer st(s, kLittleEndian);
        st.writeDouble(gain_);
        return kResultOk;
    }

private:
    double gain_ = 24.0 / 36.0; // 0 dB
};

// ---------------------------------------------------------------- editor
class TestController;

class TestView : public CPluginView {
public:
    explicit TestView(TestController *c) : CPluginView(nullptr), ctrl_(c) {
        ViewRect r(0, 0, 420, 220);
        setRect(r);
    }
    tresult PLUGIN_API isPlatformTypeSupported(FIDString t) override {
        return strcmp(t, kPlatformTypeHWND) == 0 ? kResultTrue : kResultFalse;
    }
    tresult PLUGIN_API attached(void *parent, FIDString type) override;
    tresult PLUGIN_API removed() override {
        if (hwnd_) { KillTimer(hwnd_, 1); DestroyWindow(hwnd_); hwnd_ = nullptr; }
        return CPluginView::removed();
    }
    tresult PLUGIN_API onSize(ViewRect *r) override {
        CPluginView::onSize(r);
        if (hwnd_) MoveWindow(hwnd_, 0, 0, r->getWidth(), r->getHeight(), TRUE);
        return kResultOk;
    }
    tresult PLUGIN_API canResize() override { return kResultTrue; }
    tresult PLUGIN_API checkSizeConstraint(ViewRect *r) override {
        if (r->getWidth() < 300) r->right = r->left + 300;
        if (r->getHeight() < 160) r->bottom = r->top + 160;
        return kResultTrue;
    }
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);

private:
    TestController *ctrl_;
    HWND hwnd_ = nullptr;
    bool dragging_ = false;
    RECT slider(const RECT &rc) const { return {20, rc.bottom / 2 - 10, rc.right - 20, rc.bottom / 2 + 10}; }
    void paint(HDC dc);
    void drag(int x);
};

class TestController : public EditController {
public:
    static FUnknown *create(void *) { return (IEditController *)new TestController(); }
    tresult PLUGIN_API initialize(FUnknown *ctx) override {
        tresult r = EditController::initialize(ctx);
        if (r != kResultOk) return r;
        parameters.addParameter(STR16("Gain"), STR16("dB"), 0, 24.0 / 36.0, ParameterInfo::kCanAutomate, kGain);
        parameters.addParameter(STR16("Meter"), nullptr, 0, 0, ParameterInfo::kIsReadOnly, kMeter);
        return kResultOk;
    }
    tresult PLUGIN_API setComponentState(IBStream *s) override {
        IBStreamer st(s, kLittleEndian);
        double v;
        if (st.readDouble(v)) setParamNormalized(kGain, v);
        return kResultOk;
    }
    IPlugView *PLUGIN_API createView(FIDString name) override {
        return strcmp(name, ViewType::kEditor) == 0 ? new TestView(this) : nullptr;
    }
    void userSetGain(double v) {
        v = std::clamp(v, 0.0, 1.0);
        setParamNormalized(kGain, v);
        beginEdit(kGain);
        performEdit(kGain, v);
        endEdit(kGain);
    }
};

static HINSTANCE moduleInstance() {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&moduleInstance, &m);
    return m;
}

tresult PLUGIN_API TestView::attached(void *parent, FIDString type) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = proc;
        wc.hInstance = moduleInstance();
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"PRTestGainView";
        RegisterClassW(&wc);
        registered = true;
    }
    hwnd_ = CreateWindowExW(0, L"PRTestGainView", L"", WS_CHILD | WS_VISIBLE, 0, 0, rect.getWidth(), rect.getHeight(),
                            (HWND)parent, nullptr, moduleInstance(), nullptr);
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, (LONG_PTR)this);
    SetTimer(hwnd_, 1, 30, nullptr);
    return CPluginView::attached(parent, type);
}

void TestView::drag(int x) {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    RECT s = slider(rc);
    ctrl_->userSetGain((double)(x - s.left) / (s.right - s.left));
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void TestView::paint(HDC hdc) {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    HDC dc = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(dc, bmp);
    HBRUSH bg = CreateSolidBrush(RGB(28, 30, 36));
    FillRect(dc, &rc, bg);
    DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);
    HFONT f = CreateFontW(-20, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ of = SelectObject(dc, f);
    SetTextColor(dc, RGB(255, 159, 10));
    RECT t{20, 14, rc.right - 20, 44};
    DrawTextW(dc, L"PR Test Gain", -1, &t, DT_SINGLELINE | DT_LEFT | DT_VCENTER);
    double g = ctrl_->getParamNormalized(kGain), m = ctrl_->getParamNormalized(kMeter);
    wchar_t buf[64];
    swprintf(buf, 64, L"%+.1f dB", normToDb(g));
    SetTextColor(dc, RGB(235, 235, 240));
    DrawTextW(dc, buf, -1, &t, DT_SINGLELINE | DT_RIGHT | DT_VCENTER);
    SelectObject(dc, of);
    DeleteObject(f);
    RECT s = slider(rc);
    HBRUSH track = CreateSolidBrush(RGB(60, 62, 70)), fill = CreateSolidBrush(RGB(255, 159, 10));
    FillRect(dc, &s, track);
    RECT sf = s;
    sf.right = s.left + (LONG)((s.right - s.left) * g);
    FillRect(dc, &sf, fill);
    RECT mt{20, rc.bottom - 40, rc.right - 20, rc.bottom - 26}, mf = mt;
    FillRect(dc, &mt, track);
    mf.right = mt.left + (LONG)((mt.right - mt.left) * m);
    HBRUSH green = CreateSolidBrush(RGB(52, 199, 89));
    FillRect(dc, &mf, green);
    DeleteObject(track);
    DeleteObject(fill);
    DeleteObject(green);
    BitBlt(hdc, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
}

LRESULT CALLBACK TestView::proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto *v = (TestView *)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            if (v) v->paint(dc);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_TIMER: InvalidateRect(h, nullptr, FALSE); return 0;
        case WM_LBUTTONDOWN: if (v) { v->dragging_ = true; SetCapture(h); v->drag((short)LOWORD(lp)); } return 0;
        case WM_MOUSEMOVE: if (v && v->dragging_) v->drag((short)LOWORD(lp)); return 0;
        case WM_LBUTTONUP: if (v) { v->dragging_ = false; ReleaseCapture(); } return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// ---------------------------------------------------------------- factory
bool InitModule() { return true; }
bool DeinitModule() { return true; }

BEGIN_FACTORY_DEF("PluginRack Test", "https://example.invalid", "")
DEF_CLASS2(INLINE_UID_FROM_FUID(kProcessorUID), PClassInfo::kManyInstances, kVstAudioEffectClass, "PR Test Gain",
           Vst::kDistributable, "Fx|Tools", "1.0.0", kVstVersionString, TestProcessor::create)
DEF_CLASS2(INLINE_UID_FROM_FUID(kControllerUID), PClassInfo::kManyInstances, kVstComponentControllerClass, "PR Test Gain Controller",
           0, "", "1.0.0", kVstVersionString, TestController::create)
END_FACTORY
