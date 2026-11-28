#include "apo_chain.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

// ---------------------------------------------------------------- log
static std::mutex gLogMutex;
void apoLog(const char *fmt, ...) {
    std::lock_guard<std::mutex> g(gLogMutex);
    std::wstring path = prapo::dataDir() + L"\\apo-log.txt";
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 1024 * 1024)
        MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
    FILE *f = _wfopen(path.c_str(), L"a");
    if (!f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d.%03d [%lu] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentProcessId());
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

// ---------------------------------------------------------------- host thread
namespace {

class HostThread {
public:
    static HostThread &get() {
        static HostThread *h = new HostThread(); // never destroyed: the DLL stays loaded once this exists
        return *h;
    }
    /// Runs fn on the host thread and waits for it.
    void call(const std::function<void()> &fn) {
        if (GetCurrentThreadId() == tid_) { fn(); return; }
        HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        {
            std::lock_guard<std::mutex> g(m_);
            tasks_.push_back([&fn, done] { fn(); SetEvent(done); });
        }
        SetEvent(wake_);
        WaitForSingleObject(done, INFINITE);
        CloseHandle(done);
    }
    void add(ChainHost *c) { call([&] { clients_.push_back(c); }); }
    void remove(ChainHost *c) { call([&] { clients_.erase(std::remove(clients_.begin(), clients_.end(), c), clients_.end()); }); }

private:
    HostThread() {
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::thread([this, ready] { loop(ready); }).detach();
        WaitForSingleObject(ready, INFINITE);
        CloseHandle(ready);
    }
    void loop(HANDLE ready) {
        tid_ = GetCurrentThreadId();
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        vst3_set_main_thread();
        apoLog("host thread started");
        SetEvent(ready);
        for (;;) {
            MsgWaitForMultipleObjects(1, &wake_, FALSE, 15, QS_ALLINPUT);
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            std::deque<std::function<void()>> run;
            {
                std::lock_guard<std::mutex> g(m_);
                run.swap(tasks_);
            }
            for (auto &t : run) t();
            for (auto *c : clients_) c->poll();
        }
    }
    std::mutex m_;
    std::deque<std::function<void()>> tasks_;
    std::vector<ChainHost *> clients_;
    HANDLE wake_ = nullptr;
    DWORD tid_ = 0;
};

std::atomic<bool> gHostStarted{false};

std::vector<unsigned char> b64decode(const std::string &s) {
    static int8_t map[256];
    static bool init = [] {
        memset(map, -1, sizeof map);
        const char *a = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) map[(unsigned char)a[i]] = (int8_t)i;
        return true;
    }();
    (void)init;
    std::vector<unsigned char> out;
    int val = 0, bits = -8;
    for (unsigned char c : s) {
        if (map[c] < 0) continue;
        val = (val << 6) + map[c];
        bits += 6;
        if (bits >= 0) { out.push_back((unsigned char)((val >> bits) & 0xff)); bits -= 8; }
    }
    return out;
}

std::vector<std::string> splitTabs(const std::string &line) {
    std::vector<std::string> f;
    size_t s = 0;
    for (;;) {
        size_t t = line.find('\t', s);
        f.push_back(line.substr(s, t == std::string::npos ? std::string::npos : t - s));
        if (t == std::string::npos) break;
        s = t + 1;
    }
    return f;
}

uint64_t nowNs() {
    static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (uint64_t)((double)c.QuadPart * 1e9 / (double)f.QuadPart);
}

} // namespace

bool apoHostStarted() { return gHostStarted.load(); }

// ---------------------------------------------------------------- ChainHost
ChainHost::ChainHost() {
    id_ = ((uint64_t)GetCurrentProcessId() << 32) ^ (uint64_t)(uintptr_t)this;
}

ChainHost::~ChainHost() {
    if (!gHostStarted) return;
    auto &h = HostThread::get();
    h.remove(this);
    h.call([this] {
        Active *a = active_.exchange(nullptr);
        delete a;
        for (auto &it : insts_)
            if (it->plug) vst3_unload(it->plug);
        insts_.clear();
    });
}

void ChainHost::lock(uint32_t sampleRate, uint32_t channels, uint32_t maxFrames) {
    if (!shm_) shm_ = prapo::mapShared();
    if (!shm_) apoLog("cannot map shared state (%ls)", prapo::shmPath().c_str());
    bool first = !gHostStarted.exchange(true);
    auto &h = HostThread::get();
    if (first) apoLog("APO loaded");
    h.call([&] {
        bool formatChanged = sampleRate != sampleRate_ || maxFrames > maxFrames_;
        sampleRate_ = sampleRate;
        channels_ = channels;
        if (maxFrames > maxFrames_) {
            maxFrames_ = maxFrames;
            bufL_.assign(maxFrames, 0.f);
            bufR_.assign(maxFrames, 0.f);
        }
        if (formatChanged) needPrepare_ = true;
        lastSeq_ = 0xffffffff; // (re)load the chain on the next poll
        locked_ = true;
    });
    h.add(this);
    apoLog("locked: %u Hz, %u ch, %u frames", sampleRate, channels, maxFrames);
}

void ChainHost::unlock() {
    if (!gHostStarted) return;
    auto &h = HostThread::get();
    h.remove(this);
    locked_ = false;
}

bool ChainHost::prepare(Inst &it) {
    if (!it.plug) return false;
    char err[256] = {0};
    int r = vst3_prepare(it.plug, sampleRate_, (int)maxFrames_, err, sizeof err);
    it.prepared = r == 0;
    if (r != 0) {
        it.error = err;
        apoLog("prepare %s failed: %s", it.path.c_str(), err);
    }
    return it.prepared;
}

void ChainHost::waitForAudioThread() {
    for (int i = 0; i < 400 && rtBusy_.load(); ++i) Sleep(1);
}

void ChainHost::onOutputParam(void *ctx, uint32_t id, double v) {
    auto *it = (Inst *)ctx;
    if (it->owner->pendingOuts_.size() < (size_t)prapo::kRing) it->owner->pendingOuts_.push_back({it->uid, id, v});
}

void ChainHost::rebuild(bool reprepare) {
    struct Entry { uint32_t uid; bool bypassed; uint32_t stateRev; std::string path, cid, state; };
    std::vector<Entry> entries;
    {
        std::string text;
        if (FILE *f = _wfopen(prapo::chainPath().c_str(), L"rb")) {
            char buf[65536];
            size_t n;
            while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
            fclose(f);
        }
        size_t s = 0;
        while (s < text.size()) {
            size_t e = text.find('\n', s);
            std::string line = text.substr(s, e == std::string::npos ? std::string::npos : e - s);
            s = e == std::string::npos ? text.size() : e + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            auto f = splitTabs(line);
            if (f.size() < 6) continue;
            entries.push_back({(uint32_t)strtoul(f[0].c_str(), nullptr, 10), f[1] == "1", (uint32_t)strtoul(f[2].c_str(), nullptr, 10), f[3], f[4], f[5]});
        }
    }

    if (reprepare) { // stop processing everything, then re-prepare at the new format
        Active *old = active_.exchange(nullptr);
        waitForAudioThread();
        delete old;
        for (auto &it : insts_) prepare(*it);
    }

    auto *next = new Active();
    std::vector<Inst *> keep;
    for (auto &e : entries) {
        Inst *it = nullptr;
        for (auto &x : insts_)
            if (x->uid == e.uid && std::find(keep.begin(), keep.end(), x.get()) == keep.end()) it = x.get();
        if (it && (it->path != e.path || it->cid != e.cid)) it = nullptr; // replaced by another plugin: load fresh
        if (!it) {
            auto fresh = std::make_unique<Inst>();
            fresh->uid = e.uid;
            fresh->path = e.path;
            fresh->cid = e.cid;
            fresh->owner = this;
            fresh->stateRev = e.stateRev;
            char err[512] = {0};
            ULONGLONG t0 = GetTickCount64();
            fresh->plug = vst3_load(e.path.c_str(), e.cid.c_str(), err, sizeof err);
            if (!fresh->plug) {
                fresh->error = err;
                apoLog("load %s failed: %s", e.path.c_str(), err);
            } else {
                vst3_set_output_listener(fresh->plug, onOutputParam, fresh.get());
                if (!e.state.empty()) {
                    auto bytes = b64decode(e.state);
                    vst3_set_state(fresh->plug, bytes.data(), (int)bytes.size());
                }
                prepare(*fresh);
                apoLog("loaded %s (%llu ms)%s", e.path.c_str(), (unsigned long long)(GetTickCount64() - t0), fresh->prepared ? "" : " [not prepared]");
            }
            it = fresh.get();
            insts_.push_back(std::move(fresh));
        } else if (it->plug && e.stateRev != it->stateRev) {
            auto bytes = b64decode(e.state);
            vst3_set_state(it->plug, bytes.data(), (int)bytes.size());
            it->stateRev = e.stateRev;
        }
        it->bypassed = e.bypassed;
        keep.push_back(it);
        next->list.push_back(it);
    }

    Active *old = active_.exchange(next);
    waitForAudioThread();
    delete old;
    // unload what is no longer in the chain
    for (auto i = insts_.begin(); i != insts_.end();) {
        if (std::find(keep.begin(), keep.end(), i->get()) == keep.end()) {
            if ((*i)->plug) vst3_unload((*i)->plug);
            i = insts_.erase(i);
        } else {
            ++i;
        }
    }
}

void ChainHost::poll() {
    if (!locked_ || !shm_) return;
    uint32_t seq = shm_->chainSeq.load(std::memory_order_acquire);
    if (seq != lastSeq_ || needPrepare_) {
        bool re = needPrepare_;
        needPrepare_ = false;
        lastSeq_ = seq;
        rebuild(re);
    }
    // app -> plugins: parameter edits
    uint64_t w = shm_->paramWrite.load(std::memory_order_acquire);
    if (!paramReadInit_) { paramRead_ = w; paramReadInit_ = true; }
    if (w - paramRead_ > (uint64_t)prapo::kRing) paramRead_ = w - prapo::kRing;
    for (; paramRead_ < w; ++paramRead_) {
        prapo::ParamEvent ev = shm_->params[paramRead_ % prapo::kRing];
        for (auto &it : insts_)
            if (it->uid == ev.uid && it->plug) { vst3_param_edit(it->plug, ev.id, ev.value); break; }
    }
    // plugins -> controllers (and output parameters collected in pendingOuts_)
    for (auto &it : insts_)
        if (it->plug) vst3_idle(it->plug);

    uint64_t now = GetTickCount64();
    bool processing = now - lastProcessTick_.load() < 500;
    bool primary = shm_->writerId.load() == id_;
    if (!primary && processing && now - shm_->writerTickMs.load() > 1500) {
        shm_->writerId = id_;
        primary = true;
        apoLog("instance %llx is now primary", (unsigned long long)id_);
    }
    if (primary && processing) publish(now);
    pendingOuts_.clear();
}

void ChainHost::publish(uint64_t now) {
    auto *s = shm_;
    s->sampleRate = sampleRate_;
    s->channels = channels_;
    s->maxFrames = maxFrames_;
    s->appliedSeq = lastSeq_;
    for (int i = 0; i < 4; ++i) prapo::raisePeak(s->peakBits[i], prapo::bitsToFloat(peak_[i].exchange(0)));
    uint64_t w = s->outWrite.load(std::memory_order_relaxed);
    for (auto &ev : pendingOuts_) s->outs[w++ % prapo::kRing] = ev;
    s->outWrite.store(w, std::memory_order_release);
    Active *a = active_.load();
    uint32_t n = 0;
    if (a)
        for (Inst *it : a->list) {
            if (n >= (uint32_t)prapo::kMaxSlots) break;
            auto &st = s->slots[n++];
            st.uid = it->uid;
            st.state = !it->plug ? prapo::SlotLoadFailed : !it->prepared ? prapo::SlotPrepareFailed : prapo::SlotOk;
            st.lastStatus = it->lastStatus;
            st.renders = it->renders;
            st.errors = it->errors;
            snprintf(st.error, sizeof st.error, "%s", it->error.c_str());
        }
    s->slotCount = n;
    s->writerTickMs = now;
}

void ChainHost::process(const float *in, float *out, uint32_t frames) {
    rtBusy_.store(1, std::memory_order_seq_cst);
    Active *a = active_.load(std::memory_order_seq_cst);
    const uint32_t ch = channels_;
    bool bypass = shm_ && shm_->bypassAll.load(std::memory_order_relaxed);
    float g = shm_ ? prapo::bitsToFloat(shm_->masterGainBits.load(std::memory_order_relaxed)) : 1.f;
    if (!(g >= 0.f && g <= 16.f)) g = 1.f;
    lastProcessTick_.store(GetTickCount64(), std::memory_order_relaxed);
    uint64_t t = nowNs();
    float pi0 = 0, pi1 = 0, po0 = 0, po1 = 0;
    for (uint32_t off = 0; off < frames;) {
        uint32_t m = std::min(frames - off, maxFrames_ ? maxFrames_ : frames);
        float *L = bufL_.data(), *R = bufR_.data();
        if (!L || m > bufL_.size()) { // not locked yet: plain gain
            for (uint32_t i = 0; i < (frames - off) * ch; ++i) out[off * ch + i] = in[off * ch + i] * g;
            break;
        }
        for (uint32_t i = 0; i < m; ++i) {
            const float *f = in + (size_t)(off + i) * ch;
            L[i] = f[0];
            R[i] = ch > 1 ? f[1] : f[0];
            pi0 = std::max(pi0, std::fabs(L[i]));
            pi1 = std::max(pi1, std::fabs(R[i]));
        }
        if (!bypass && a) {
            for (Inst *it : a->list) {
                if (!it->prepared || it->bypassed.load(std::memory_order_relaxed)) continue;
                int r = vst3_process(it->plug, L, R, L, R, (int)m, t);
                if (r != 0) { it->errors.fetch_add(1, std::memory_order_relaxed); it->lastStatus.store(r, std::memory_order_relaxed); }
                else it->renders.fetch_add(1, std::memory_order_relaxed);
            }
        }
        for (uint32_t i = 0; i < m; ++i) {
            const float *f = in + (size_t)(off + i) * ch;
            float *o = out + (size_t)(off + i) * ch;
            for (uint32_t c = 2; c < ch; ++c) o[c] = f[c] * g;
            float l = L[i] * g, r = R[i] * g;
            o[0] = l;
            if (ch > 1) o[1] = r;
            po0 = std::max(po0, std::fabs(l));
            po1 = std::max(po1, std::fabs(r));
        }
        off += m;
        t += (uint64_t)m * 1000000000ull / (sampleRate_ ? sampleRate_ : 48000);
    }
    prapo::raisePeak(peak_[0], pi0);
    prapo::raisePeak(peak_[1], pi1);
    prapo::raisePeak(peak_[2], po0);
    prapo::raisePeak(peak_[3], po1);
    rtBusy_.store(0, std::memory_order_release);
}
