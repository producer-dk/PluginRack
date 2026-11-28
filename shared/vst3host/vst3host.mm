// VST3 host bridge: Steinberg VST3 SDK hosting classes behind a small C API (see vst3host.h).
#include "vst3host.h"

#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/hostdataexchangehandler.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/utility/uid.h"
#include "pluginterfaces/base/funknownimpl.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstdataexchange.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <array>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>
#include <cstdarg>
#include <map>
#include <mutex>
#include <thread>
#include <chrono>
#include <cmath>
#include <functional>

// ---- Platform layer (macOS: libdispatch; Windows: a message-only window on the UI thread) ----
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace {
DWORD gMainTid = GetCurrentThreadId(); // static initializers run on the UI thread (vst3_set_main_thread overrides)
HWND gMainPostWnd = nullptr;
constexpr UINT kRunFn = WM_APP + 0x3A1;
LRESULT CALLBACK postWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == kRunFn) {
        auto *fn = reinterpret_cast<std::function<void()> *>(l);
        (*fn)();
        delete fn;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
void platformInitMainThread() {
    if (gMainPostWnd) return;
    WNDCLASSW wc{};
    wc.lpfnWndProc = postWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"PluginRackVST3Post";
    RegisterClassW(&wc);
    gMainPostWnd = CreateWindowW(wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
}
bool onMainThread() { return GetCurrentThreadId() == gMainTid; }
void postToMain(std::function<void()> fn) {
    auto *heap = new std::function<void()>(std::move(fn));
    if (!gMainPostWnd || !PostMessageW(gMainPostWnd, kRunFn, 0, (LPARAM)heap)) delete heap;
}
uint64_t nowNs() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
}
const char *const kPlatformView = "HWND";
} // namespace
#else
#include <pthread.h>
#include <dispatch/dispatch.h>
#include <time.h>
namespace {
void platformInitMainThread() {}
bool onMainThread() { return pthread_main_np() != 0; }
void postToMain(std::function<void()> fn) {
    dispatch_async(dispatch_get_main_queue(), ^{ fn(); });
}
uint64_t nowNs() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
const char *const kPlatformView = "NSView";
} // namespace
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

void setErr(char *err, int len, const std::string &msg) {
    if (err && len > 0) { strncpy(err, msg.c_str(), len - 1); err[len - 1] = 0; }
}

bool gDebug = getenv("PR_VST3_DEBUG") != nullptr;
void dlog(const char *fmt, ...) {
    if (!gDebug) return;
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[vst3] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
    va_end(ap);
}
std::string iidHex(const char *iid) {
    char b[33];
    for (int i = 0; i < 16; ++i) snprintf(b + 2 * i, 3, "%02X", (unsigned char)iid[i]);
    return b;
}

} // namespace
struct VST3Plugin;
namespace {

/// Held by vst3_prepare/unload (main thread) while plugins may reshape data-exchange queues;
/// the audio thread only try-locks it and passes audio through if it can't get it.
std::mutex gDXMutex;
std::map<IAudioProcessor *, VST3Plugin *> gProcessors; // main thread only

struct DXHost : IDataExchangeHandlerHost {
    bool isProcessorInactive(IAudioProcessor *proc) override;
    IPtr<IDataExchangeReceiver> findDataExchangeReceiver(IAudioProcessor *proc) override;
    bool allowAllocateSize(uint32 bs, uint32 nb, uint32) override { return (uint64)bs * nb <= 64u * 1024 * 1024; }
    bool isMainThread() override { return onMainThread(); }
    bool allowQueueListResize(uint32) override { return true; } // caller holds gDXMutex (see vst3_prepare)
    void numberOfQueuesChanged(uint32 m, uint32 b) override { dlog("data exchange: %u main / %u background queues", m, b); }
    void onQueueOpened(IAudioProcessor *, DataExchangeQueueID q, bool main) override { dlog("data exchange: queue %u opened (%s)", q, main ? "main" : "background"); }
    void onQueueClosed(IAudioProcessor *, DataExchangeQueueID q, bool) override { dlog("data exchange: queue %u closed", q); }
    void newBlockReadyToBeSend(DataExchangeQueueID) override {}
};

class RackHost : public HostApplication {
public:
    DXHost dxHost;
    std::unique_ptr<HostDataExchangeHandler> dx;
    RackHost() {
        dx = std::make_unique<HostDataExchangeHandler>(dxHost, 256);
        // Background-dispatch queues are drained here; main-thread queues in vst3_idle.
        std::thread([this] { for (;;) { dx->sendBackgroundBlocks(); std::this_thread::sleep_for(std::chrono::milliseconds(5)); } }).detach();
    }
    tresult PLUGIN_API queryInterface(const char *iid, void **obj) override {
        if (FUnknownPrivate::iidEqual(iid, IDataExchangeHandler::iid)) {
            dlog("host: plugin asked for IDataExchangeHandler");
            auto *h = dx->getInterface();
            h->addRef();
            *obj = h;
            return kResultOk;
        }
        tresult r = HostApplication::queryInterface(iid, obj);
        dlog("host: queryInterface %s -> %s", iidHex(iid).c_str(), r == kResultOk ? "yes" : "no");
        return r;
    }
};

RackHost *gHost = nullptr;

void ensureHostContext() {
    static RackHost *host = [] {
        platformInitMainThread();
        auto *h = new RackHost();
        PluginContextFactory::instance().setPluginContext(h);
        return h;
    }();
    gHost = host;
}

/// Component <-> controller connection. Unlike the SDK's ConnectionProxy (which silently drops messages sent
/// off the main thread), messages from other threads (e.g. analyzer data from the audio thread) are queued and
/// delivered on the main thread in vst3_idle.
struct QueuedMsg {
    IConnectionPoint *dst;
    IMessage *msg;
    uint64_t enqueuedNs;
};

/// "timer" = deliver only from vst3_idle (host UI timer); default "immediate" = hop to the main queue right away.
bool gImmediateDelivery = [] {
    const char *m = getenv("PR_VST3_DELIVERY");
    return !(m && strcmp(m, "timer") == 0);
}();

struct MsgQueue {
    std::mutex m;
    std::vector<QueuedMsg> items;
    std::atomic<bool> scheduled{false};
    // Stats (under m)
    std::map<std::string, uint64_t> counts;
    uint64_t latCount = 0, latSumNs = 0, latMaxNs = 0;
    uint64_t delivered = 0;

    void count(const char *id) {
        std::lock_guard<std::mutex> g(m);
        counts[id ? id : "?"]++;
    }
    /// Main thread.
    void drain() {
        std::vector<QueuedMsg> batch;
        {
            std::lock_guard<std::mutex> g(m);
            batch.swap(items);
        }
        uint64_t t = nowNs();
        for (auto &q : batch) {
            q.dst->notify(q.msg);
            q.msg->release();
        }
        std::lock_guard<std::mutex> g(m);
        for (auto &q : batch) {
            uint64_t l = t - q.enqueuedNs;
            latCount++; latSumNs += l; latMaxNs = std::max(latMaxNs, l);
        }
        delivered += batch.size();
    }
};

struct MsgProxy : U::Implements<U::Directly<IConnectionPoint>> {
    IPtr<IConnectionPoint> src, dst;
    MsgQueue *queue = nullptr;
    const char *dir = "";
    tresult PLUGIN_API connect(IConnectionPoint *) override { return kResultTrue; }
    tresult PLUGIN_API disconnect(IConnectionPoint *) override { return kResultTrue; }
    std::shared_ptr<MsgQueue> queueRef;
    tresult PLUGIN_API notify(IMessage *msg) override {
        if (!msg || !dst) return kInvalidArgument;
        if (gDebug) {
            std::string tag = std::string(dir) + " " + (msg->getMessageID() ? msg->getMessageID() : "?") +
                              (onMainThread() ? " [main]" : " [other thread]");
            queue->count(tag.c_str());
        }
        if (onMainThread()) return dst->notify(msg);
        msg->addRef();
        {
            std::lock_guard<std::mutex> g(queue->m);
            if (queue->items.size() > 4096) { msg->release(); return kResultFalse; }
            queue->items.push_back({dst.get(), msg, nowNs()});
        }
        if (gImmediateDelivery && !queue->scheduled.exchange(true)) {
            std::shared_ptr<MsgQueue> q = queueRef; // keeps the queue alive even if the plugin is unloaded first
            postToMain([q] {
                q->scheduled.store(false);
                q->drain();
            });
        }
        return kResultOk;
    }
};

std::string jsonEscape(const std::string &s) {
    std::string o;
    for (char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            default:
                if ((unsigned char)c < 0x20) { char b[8]; snprintf(b, 8, "\\u%04x", c); o += b; }
                else o += c;
        }
    }
    return o;
}

/// Single-producer single-consumer queue of parameter changes.
struct ParamQueue {
    static constexpr int N = 2048;
    std::array<std::pair<ParamID, ParamValue>, N> buf;
    std::atomic<int> head{0}, tail{0};
    bool push(ParamID id, ParamValue v) {
        int h = head.load(std::memory_order_relaxed), n = (h + 1) % N;
        if (n == tail.load(std::memory_order_acquire)) return false;
        buf[h] = {id, v};
        head.store(n, std::memory_order_release);
        return true;
    }
    bool pop(ParamID &id, ParamValue &v) {
        int t = tail.load(std::memory_order_relaxed);
        if (t == head.load(std::memory_order_acquire)) return false;
        id = buf[t].first; v = buf[t].second;
        tail.store((t + 1) % N, std::memory_order_release);
        return true;
    }
};

struct ComponentHandler : U::Implements<U::Directly<IComponentHandler>> {
    ParamQueue *toProcessor = nullptr;
    vst3_param_cb editListener = nullptr;
    void *editCtx = nullptr;
    tresult PLUGIN_API beginEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override {
        if (toProcessor) toProcessor->push(id, v);
        if (editListener) editListener(editCtx, id, v);
        return kResultOk;
    }
    tresult PLUGIN_API endEdit(ParamID) override { return kResultOk; }
    tresult PLUGIN_API restartComponent(int32) override { return kResultOk; }
};

struct PlugFrame : U::Implements<U::Directly<IPlugFrame>> {
    vst3_resize_cb cb = nullptr;
    void *ctx = nullptr;
    tresult PLUGIN_API resizeView(IPlugView *view, ViewRect *r) override {
        if (!view || !r) return kInvalidArgument;
        if (cb) cb(ctx, r->getWidth(), r->getHeight());
        view->onSize(r);
        return kResultOk;
    }
};

struct BusBuffers {
    std::vector<std::vector<float>> storage;
    std::vector<float *> ptrs;
    void setup(int channels, int maxFrames) {
        storage.assign(channels, std::vector<float>(maxFrames, 0.f));
        ptrs.resize(channels);
        for (int c = 0; c < channels; ++c) ptrs[c] = storage[c].data();
    }
};

} // namespace

struct VST3Plugin {
    VST3::Hosting::Module::Ptr module;
    IPtr<IComponent> component;
    bool singleComponent = false;
    IPtr<MsgProxy> toCtrlProxy, toCompProxy;
    std::shared_ptr<MsgQueue> messagesRef = std::make_shared<MsgQueue>();
    MsgQueue &messages = *messagesRef;
    std::atomic<uint64_t> dxBlocks{0};
    IPtr<IAudioProcessor> processor;
    IPtr<IEditController> controller;
    IPtr<ComponentHandler> handler;
    IPtr<IPlugView> view;
    IPtr<PlugFrame> frame;

    ParamQueue toProcessor, toController;
    ParameterChanges inChanges, outChanges;

    std::vector<BusBuffers> inBufs, outBufs;
    std::vector<AudioBusBuffers> inBus, outBus;
    ProcessData data{};
    ProcessContext context{};
    int maxFrames = 0;
    bool processing = false;
    bool active = false;
    bool mirror = false;              // processed elsewhere: ignore this instance's own output parameters
    vst3_param_cb outputListener = nullptr;
    void *outputCtx = nullptr;

    void stop() {
        std::lock_guard<std::mutex> g(gDXMutex);
        if (processing) { processor->setProcessing(false); processing = false; }
        if (active) { component->setActive(false); active = false; }
    }
};

namespace {
bool DXHost::isProcessorInactive(IAudioProcessor *proc) {
    auto it = gProcessors.find(proc);
    return it == gProcessors.end() || !it->second->active;
}
/// Forwards to the controller's receiver, counting delivered blocks (exposed via vst3_dx_blocks_received).
struct CountingReceiver : U::Implements<U::Directly<IDataExchangeReceiver>> {
    IPtr<IDataExchangeReceiver> target;
    std::atomic<uint64_t> *counter = nullptr;
    void PLUGIN_API queueOpened(DataExchangeUserContextID ctx, uint32 bs, TBool &bg) override {
        target->queueOpened(ctx, bs, bg);
        dlog("data exchange: controller accepted queue (ctx %llu, %u bytes, %s dispatch)", (unsigned long long)ctx, bs, bg ? "background" : "main");
    }
    void PLUGIN_API queueClosed(DataExchangeUserContextID ctx) override { target->queueClosed(ctx); }
    void PLUGIN_API onDataExchangeBlocksReceived(DataExchangeUserContextID ctx, uint32 n, DataExchangeBlock *blocks, TBool bg) override {
        counter->fetch_add(n);
        target->onDataExchangeBlocksReceived(ctx, n, blocks, bg);
    }
};

IPtr<IDataExchangeReceiver> DXHost::findDataExchangeReceiver(IAudioProcessor *proc) {
    auto it = gProcessors.find(proc);
    if (it == gProcessors.end() || !it->second->controller) return nullptr;
    auto r = U::cast<IDataExchangeReceiver>(it->second->controller);
    dlog("data exchange: receiver for processor %s", r ? "found" : "NOT found");
    if (!r) return nullptr;
    auto c = owned(new CountingReceiver());
    c->target = r;
    c->counter = &it->second->dxBlocks;
    return c;
}
} // namespace

extern "C" {

char *vst3_scan_module(const char *bundlePath, char *err, int errLen) {
    ensureHostContext();
    std::string e;
    auto module = VST3::Hosting::Module::create(bundlePath, e);
    if (!module) { setErr(err, errLen, e.empty() ? "cannot load module" : e); return nullptr; }
    std::string json = "[";
    bool first = true;
    for (auto &ci : module->getFactory().classInfos()) {
        if (ci.category() != kVstAudioEffectClass) continue;
        std::string sub = ci.subCategoriesString();
        if (sub.find("Instrument") != std::string::npos && sub.find("Fx") == std::string::npos) continue;
        if (!first) json += ",";
        first = false;
        json += "{\"cid\":\"" + ci.ID().toString() + "\",\"name\":\"" + jsonEscape(ci.name()) +
                "\",\"vendor\":\"" + jsonEscape(ci.vendor()) + "\",\"subCategories\":\"" + jsonEscape(sub) + "\"}";
    }
    json += "]";
    return strdup(json.c_str());
}

void vst3_free_string(char *s) { free(s); }

VST3Plugin *vst3_load(const char *bundlePath, const char *cid, char *err, int errLen) {
    ensureHostContext();
    std::string e;
    auto module = VST3::Hosting::Module::create(bundlePath, e);
    if (!module) { setErr(err, errLen, e.empty() ? "cannot load module" : e); return nullptr; }
    auto uid = VST3::UID::fromString(std::string(cid));
    if (!uid) { setErr(err, errLen, "bad class id"); return nullptr; }

    auto &factory = module->getFactory();
    for (auto &ci : factory.classInfos()) {
        if (ci.ID() != *uid) continue;
        auto p = new VST3Plugin();
        p->module = module;
        p->component = factory.createInstance<IComponent>(ci.ID());
        if (!p->component || p->component->initialize(gHost) != kResultOk) {
            p->component = nullptr; delete p; setErr(err, errLen, "component failed to initialize"); return nullptr;
        }
        p->processor = U::cast<IAudioProcessor>(p->component);
        if (!p->processor) { vst3_unload(p); setErr(err, errLen, "no audio processor"); return nullptr; }

        TUID ctrlCID;
        if (p->component->getControllerClassId(ctrlCID) == kResultTrue) {
            p->controller = factory.createInstance<IEditController>(VST3::UID::fromTUID(ctrlCID));
            if (p->controller && p->controller->initialize(gHost) != kResultOk) p->controller = nullptr;
        }
        if (!p->controller) {
            p->controller = U::cast<IEditController>(p->component); // single-component plugin
            p->singleComponent = p->controller != nullptr;
        }
        dlog("loaded %s: %s controller", ci.name().c_str(),
             p->singleComponent ? "single-component" : (p->controller ? "separate" : "no"));

        if (p->controller && !p->singleComponent) {
            auto compCP = U::cast<IConnectionPoint>(p->component);
            auto ctrlCP = U::cast<IConnectionPoint>(p->controller);
            if (compCP && ctrlCP) {
                p->toCtrlProxy = owned(new MsgProxy());
                p->toCtrlProxy->src = compCP; p->toCtrlProxy->dst = ctrlCP;
                p->toCtrlProxy->queue = &p->messages; p->toCtrlProxy->queueRef = p->messagesRef; p->toCtrlProxy->dir = "processor->controller";
                p->toCompProxy = owned(new MsgProxy());
                p->toCompProxy->src = ctrlCP; p->toCompProxy->dst = compCP;
                p->toCompProxy->queue = &p->messages; p->toCompProxy->queueRef = p->messagesRef; p->toCompProxy->dir = "controller->processor";
                compCP->connect(p->toCtrlProxy);
                ctrlCP->connect(p->toCompProxy);
            }
        }
        if (p->controller) {
            p->handler = owned(new ComponentHandler());
            p->handler->toProcessor = &p->toProcessor;
            p->controller->setComponentHandler(p->handler);
            // Sync controller with the processor's initial state.
            auto ms = owned(new MemoryStream());
            if (p->component->getState(ms) == kResultOk) {
                ms->seek(0, IBStream::kIBSeekSet, nullptr);
                p->controller->setComponentState(ms);
            }
        }
        gProcessors[p->processor.get()] = p;
        return p;
    }
    setErr(err, errLen, "class not found in module");
    return nullptr;
}

void vst3_unload(VST3Plugin *p) {
    if (!p) return;
    vst3_editor_close(p);
    p->stop();
    if (p->processor) gProcessors.erase(p->processor.get());
    {
        std::lock_guard<std::mutex> g(p->messages.m);
        for (auto &it : p->messages.items) it.msg->release();
        p->messages.items.clear();
    }
    if (p->toCtrlProxy) {
        p->toCtrlProxy->src->disconnect(p->toCtrlProxy);
        p->toCompProxy->src->disconnect(p->toCompProxy);
    }
    if (p->controller) p->controller->setComponentHandler(nullptr);
    if (p->controller && !p->singleComponent) p->controller->terminate();
    if (p->component) p->component->terminate();
    p->toCtrlProxy = nullptr;
    p->toCompProxy = nullptr;
    p->processor = nullptr;
    p->controller = nullptr;
    p->component = nullptr;
    delete p;
}

int vst3_prepare(VST3Plugin *p, double sampleRate, int maxFrames, char *err, int errLen) {
    p->stop();
    p->maxFrames = maxFrames;

    int32 nIn = p->component->getBusCount(kAudio, kInput);
    int32 nOut = p->component->getBusCount(kAudio, kOutput);
    if (nOut < 1) { setErr(err, errLen, "no audio output bus"); return -1; }

    std::vector<SpeakerArrangement> ins(nIn, SpeakerArr::kStereo), outs(nOut, SpeakerArr::kStereo);
    for (int32 i = 1; i < nIn; ++i) p->processor->getBusArrangement(kInput, i, ins[i]);
    for (int32 i = 1; i < nOut; ++i) p->processor->getBusArrangement(kOutput, i, outs[i]);
    if (p->processor->setBusArrangements(ins.data(), nIn, outs.data(), nOut) != kResultTrue) {
        // Plugin refused stereo; keep whatever it currently has (mono is handled below).
    }
    for (int32 i = 0; i < nIn; ++i) {
        p->processor->getBusArrangement(kInput, i, ins[i]);
        p->component->activateBus(kAudio, kInput, i, i == 0);
    }
    for (int32 i = 0; i < nOut; ++i) {
        p->processor->getBusArrangement(kOutput, i, outs[i]);
        p->component->activateBus(kAudio, kOutput, i, i == 0);
    }

    ProcessSetup setup{kRealtime, kSample32, maxFrames, sampleRate};
    if (p->processor->canProcessSampleSize(kSample32) != kResultTrue) { setErr(err, errLen, "no 32-bit float support"); return -2; }
    if (p->processor->setupProcessing(setup) != kResultOk) { setErr(err, errLen, "setupProcessing failed"); return -3; }

    p->inBufs.assign(nIn, {});
    p->outBufs.assign(nOut, {});
    p->inBus.assign(nIn, {});
    p->outBus.assign(nOut, {});
    for (int32 i = 0; i < nIn; ++i) {
        int ch = SpeakerArr::getChannelCount(ins[i]);
        p->inBufs[i].setup(ch, maxFrames);
        p->inBus[i].numChannels = ch;
        p->inBus[i].channelBuffers32 = p->inBufs[i].ptrs.data();
        p->inBus[i].silenceFlags = i == 0 ? 0 : ~0ULL;
    }
    for (int32 i = 0; i < nOut; ++i) {
        int ch = SpeakerArr::getChannelCount(outs[i]);
        p->outBufs[i].setup(ch, maxFrames);
        p->outBus[i].numChannels = ch;
        p->outBus[i].channelBuffers32 = p->outBufs[i].ptrs.data();
    }
    if (p->outBus[0].numChannels < 1) { setErr(err, errLen, "main output has no channels"); return -4; }

    int32 nParams = p->controller ? p->controller->getParameterCount() : 0;
    p->inChanges.setMaxParameters(std::max(nParams, 64));
    p->outChanges.setMaxParameters(std::max(nParams, 64));

    p->context = {};
    p->context.sampleRate = sampleRate;
    p->context.tempo = 120;
    p->context.timeSigNumerator = 4;
    p->context.timeSigDenominator = 4;
    p->context.state = ProcessContext::kPlaying | ProcessContext::kTempoValid | ProcessContext::kTimeSigValid;

    auto &d = p->data;
    d = ProcessData{};
    d.processMode = kRealtime;
    d.symbolicSampleSize = kSample32;
    d.numInputs = nIn;
    d.numOutputs = nOut;
    d.inputs = nIn ? p->inBus.data() : nullptr;
    d.outputs = p->outBus.data();
    d.inputParameterChanges = &p->inChanges;
    d.outputParameterChanges = &p->outChanges;
    d.processContext = &p->context;

    std::lock_guard<std::mutex> g(gDXMutex);
    if (p->component->setActive(true) != kResultOk) { setErr(err, errLen, "setActive failed"); return -5; }
    p->active = true;
    p->processor->setProcessing(true); // many plugins return kNotImplemented; that's fine
    p->processing = true;
    return 0;
}

int vst3_process(VST3Plugin *p, const float *inL, const float *inR, float *outL, float *outR, int frames, uint64_t hostTimeNs) {
    if (!p->processing || frames > p->maxFrames) return -1;
    std::unique_lock<std::mutex> dxLock(gDXMutex, std::try_to_lock);
    if (!dxLock.owns_lock()) { // a plugin is being (re)activated right now: pass through for this block
        memcpy(outL, inL, frames * sizeof(float));
        memcpy(outR, inR, frames * sizeof(float));
        return 0;
    }

    // Feed main input (stereo, or mono sum).
    if (!p->inBus.empty()) {
        auto &b = p->inBufs[0];
        int ch = (int)b.ptrs.size();
        if (ch == 1) {
            for (int i = 0; i < frames; ++i) b.ptrs[0][i] = 0.5f * (inL[i] + inR[i]);
        } else {
            for (int c = 0; c < ch; ++c) memcpy(b.ptrs[c], c == 0 ? inL : (c == 1 ? inR : inL), frames * sizeof(float));
        }
        for (size_t i = 1; i < p->inBufs.size(); ++i)
            for (auto *ptr : p->inBufs[i].ptrs) memset(ptr, 0, frames * sizeof(float));
    }

    // Editor -> processor parameter changes.
    p->inChanges.clearQueue();
    ParamID id; ParamValue v;
    while (p->toProcessor.pop(id, v)) {
        int32 qi = 0, pi = 0;
        if (auto *q = p->inChanges.addParameterData(id, qi)) q->addPoint(0, v, pi);
    }
    p->outChanges.clearQueue();

    p->data.numSamples = frames;
    {
        auto &c = p->context;
        double beats = c.projectTimeSamples / c.sampleRate * c.tempo / 60.0;
        c.projectTimeMusic = beats;
        c.barPositionMusic = floor(beats / 4) * 4;
        c.state |= ProcessContext::kProjectTimeMusicValid | ProcessContext::kBarPositionValid;
        c.systemTime = (int64)hostTimeNs;
        c.continousTimeSamples = c.projectTimeSamples;
        c.state |= ProcessContext::kSystemTimeValid | ProcessContext::kContTimeValid;
    }
    tresult r = p->processor->process(p->data);
    p->context.projectTimeSamples += frames;
    if (r != kResultOk) return (int)r;

    auto &o = p->outBufs[0];
    memcpy(outL, o.ptrs[0], frames * sizeof(float));
    memcpy(outR, o.ptrs.size() > 1 ? o.ptrs[1] : o.ptrs[0], frames * sizeof(float));

    // Processor -> controller (meters, gain reduction, …), applied on the main thread in vst3_idle.
    if (p->mirror) return 0;
    int32 n = p->outChanges.getParameterCount();
    for (int32 i = 0; i < n; ++i) {
        auto *q = p->outChanges.getParameterData(i);
        if (!q || q->getPointCount() == 0) continue;
        int32 off; ParamValue val;
        if (q->getPoint(q->getPointCount() - 1, off, val) == kResultOk) p->toController.push(q->getParameterId(), val);
    }
    return 0;
}

void vst3_idle(VST3Plugin *p) {
    p->messages.drain(); // catches anything the immediate path hasn't delivered yet (and is the only path in timer mode)
    if (gHost) gHost->dx->sendMainThreadBlocks();
    ParamID id; ParamValue v;
    while (p->toController.pop(id, v)) {
        if (p->controller) p->controller->setParamNormalized(id, v);
        if (p->outputListener) p->outputListener(p->outputCtx, id, v);
    }
}

void vst3_set_edit_listener(VST3Plugin *p, vst3_param_cb cb, void *ctx) {
    if (!p->handler) return;
    p->handler->editListener = cb;
    p->handler->editCtx = ctx;
}
void vst3_set_output_listener(VST3Plugin *p, vst3_param_cb cb, void *ctx) { p->outputListener = cb; p->outputCtx = ctx; }
void vst3_set_mirror(VST3Plugin *p, int mirror) { p->mirror = mirror != 0; }
void vst3_set_controller_param(VST3Plugin *p, uint32_t paramID, double normalized) {
    if (p->controller) p->controller->setParamNormalized(paramID, normalized);
}

void vst3_set_main_thread(void) {
#if defined(_WIN32)
    gMainTid = GetCurrentThreadId();
    if (gMainPostWnd) { DestroyWindow(gMainPostWnd); gMainPostWnd = nullptr; }
    platformInitMainThread();
#endif
}

int vst3_editor_create(VST3Plugin *p, double *w, double *h, int *resizable, vst3_resize_cb cb, void *ctx) {
    if (!p->controller) return -1;
    vst3_editor_close(p);
    IPtr<IPlugView> view = owned(p->controller->createView(ViewType::kEditor));
    if (!view) return -2;
    if (view->isPlatformTypeSupported(kPlatformView) != kResultTrue) return -3;
    p->frame = owned(new PlugFrame());
    p->frame->cb = cb;
    p->frame->ctx = ctx;
    view->setFrame(p->frame);
    ViewRect r;
    if (view->getSize(&r) == kResultOk && r.getWidth() > 0 && r.getHeight() > 0) {
        *w = r.getWidth(); *h = r.getHeight();
    } else {
        *w = 600; *h = 400;
    }
    *resizable = view->canResize() == kResultTrue ? 1 : 0;
    p->view = view;
    return 0;
}

int vst3_editor_attach(VST3Plugin *p, void *nativeParent) {
    if (!p->view) return -1;
    return p->view->attached(nativeParent, kPlatformView) == kResultOk ? 0 : -2;
}

void vst3_editor_set_size(VST3Plugin *p, double w, double h) {
    if (!p->view) return;
    ViewRect r(0, 0, (int32)w, (int32)h);
    if (p->view->checkSizeConstraint(&r) == kResultTrue) p->view->onSize(&r);
}

void vst3_editor_set_scale(VST3Plugin *p, double scale) {
    if (!p->view) return;
    if (auto ss = U::cast<IPlugViewContentScaleSupport>(p->view)) ss->setContentScaleFactor((IPlugViewContentScaleSupport::ScaleFactor)scale);
}

void vst3_editor_close(VST3Plugin *p) {
    if (!p->view) return;
    p->view->removed();
    p->view->setFrame(nullptr);
    p->view = nullptr;
    p->frame = nullptr;
}

int vst3_get_state(VST3Plugin *p, void **data, int *len) {
    auto cs = owned(new MemoryStream());
    auto es = owned(new MemoryStream());
    if (p->component->getState(cs) != kResultOk) return -1;
    if (p->controller) p->controller->getState(es);
    uint32_t a = (uint32_t)cs->getSize(), b = (uint32_t)es->getSize();
    *len = (int)(8 + a + b);
    auto *out = (char *)malloc(*len);
    memcpy(out, &a, 4);
    memcpy(out + 4, cs->getData(), a);
    memcpy(out + 4 + a, &b, 4);
    memcpy(out + 8 + a, es->getData(), b);
    *data = out;
    return 0;
}

int vst3_set_state(VST3Plugin *p, const void *data, int len) {
    auto *d = (const char *)data;
    if (len < 8) return -1;
    uint32_t a, b;
    memcpy(&a, d, 4);
    if (8 + (int64_t)a > len) return -1;
    memcpy(&b, d + 4 + a, 4);
    if (8 + (int64_t)a + b > len) return -1;
    auto cs = owned(new MemoryStream((void *)(d + 4), a));
    auto cs2 = owned(new MemoryStream((void *)(d + 4), a));
    if (p->component->setState(cs) != kResultOk) return -2;
    if (p->controller) {
        p->controller->setComponentState(cs2);
        if (b > 0) {
            auto es = owned(new MemoryStream((void *)(d + 8 + a), b));
            p->controller->setState(es);
        }
    }
    return 0;
}

int vst3_param_count(VST3Plugin *p) { return p->controller ? p->controller->getParameterCount() : 0; }

int vst3_param_info(VST3Plugin *p, int index, uint32_t *paramID, char *name, int nameLen) {
    if (!p->controller) return -1;
    ParameterInfo info{};
    if (p->controller->getParameterInfo(index, info) != kResultOk) return -1;
    *paramID = info.id;
    std::string n;
    for (int i = 0; i < 128 && info.title[i]; ++i) n += (char)(info.title[i] < 128 ? info.title[i] : '?');
    setErr(name, nameLen, n);
    return 0;
}

void vst3_param_edit(VST3Plugin *p, uint32_t paramID, double normalized) {
    if (!p->controller || !p->handler) return;
    p->controller->setParamNormalized(paramID, normalized);
    p->handler->beginEdit(paramID);
    p->handler->performEdit(paramID, normalized);
    p->handler->endEdit(paramID);
}

uint64_t vst3_dx_blocks_received(VST3Plugin *p) { return p->dxBlocks.load(); }
uint64_t vst3_queued_messages_delivered(VST3Plugin *p) {
    std::lock_guard<std::mutex> g(p->messages.m);
    return p->messages.delivered;
}

int vst3_debug_stats(VST3Plugin *p, double seconds, char *buf, int len) {
    auto &q = p->messages;
    std::string out;
    std::lock_guard<std::mutex> g(q.m);
    char line[256];
    for (auto &kv : q.counts) {
        snprintf(line, sizeof line, "    %-62s %7.1f /s\n", kv.first.c_str(), kv.second / seconds);
        out += line;
    }
    if (q.latCount) {
        snprintf(line, sizeof line, "    queued delivery latency: avg %.2f ms, max %.2f ms (%llu msgs, %s)\n",
                 q.latSumNs / 1e6 / q.latCount, q.latMaxNs / 1e6, (unsigned long long)q.latCount,
                 gImmediateDelivery ? "immediate" : "timer");
        out += line;
    }
    q.counts.clear();
    q.latCount = q.latSumNs = q.latMaxNs = 0;
    setErr(buf, len, out);
    return 0;
}

} // extern "C"
