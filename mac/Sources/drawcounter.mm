// Debug-only: counts how often plugin editor views actually redraw, per window (PR_VST3_DEBUG).
#import <AppKit/AppKit.h>
#import <objc/runtime.h>
#include <algorithm>
#include <map>
#include <vector>
#include <mutex>
#include <set>
#include <string>
#include "vst3host.h"

static std::mutex gDrawMutex;
struct WinStats {
    uint64_t calls = 0, frames = 0;
    double lastDraw = 0, areaSum = 0, maxGapMs = 0;
    uint64_t req = 0; double lastReq = 0; uint64_t reqHist[8] = {0};
    std::map<std::string, uint64_t> regions; // "x,y wxh" -> draws
    uint64_t hist[8] = {0}; // frame intervals: <12, 12-15, 15-18, 18-22, 22-28, 28-36, 36-50, >=50 ms
    int logged = 0;
};
static std::map<long, WinStats> gDraws;     // windowNumber -> stats
static std::set<std::string> gSwizzled;

static void countDraw(NSView *v, NSRect r) {
    NSWindow *w = v.window;
    if (!w) return;
    double now = CACurrentMediaTime();
    std::lock_guard<std::mutex> g(gDrawMutex);
    auto &st = gDraws[w.windowNumber];
    st.calls++;
    // Calls closer than 4 ms belong to the same displayed frame.
    if (now - st.lastDraw > 0.004) {
        if (st.lastDraw > 0) {
            double ms = (now - st.lastDraw) * 1000;
            st.maxGapMs = std::max(st.maxGapMs, ms);
            int b = ms < 12 ? 0 : ms < 15 ? 1 : ms < 18 ? 2 : ms < 22 ? 3 : ms < 28 ? 4 : ms < 36 ? 5 : ms < 50 ? 6 : 7;
            st.hist[b]++;
        }
        st.frames++;
    }
    st.lastDraw = now;
    char key[64];
    snprintf(key, sizeof key, "%.0f,%.0f %.0fx%.0f", r.origin.x, r.origin.y, r.size.width, r.size.height);
    st.regions[key]++;
    NSRect b = v.bounds;
    if (b.size.width > 0 && b.size.height > 0) st.areaSum += (r.size.width * r.size.height) / (b.size.width * b.size.height);
    if (st.logged < 6) {
        st.logged++;
        fprintf(stderr, "[draw] win %ld %s rect %.0fx%.0f of %.0fx%.0f thread=%s layer=%s\n", (long)w.windowNumber,
                class_getName([v class]), r.size.width, r.size.height, b.size.width, b.size.height,
                [NSThread isMainThread] ? "main" : "other", v.layer ? "yes" : "no");
    }
}

static int bucket(double ms) { return ms < 12 ? 0 : ms < 15 ? 1 : ms < 18 ? 2 : ms < 22 ? 3 : ms < 28 ? 4 : ms < 36 ? 5 : ms < 50 ? 6 : 7; }

static void countRequest(NSView *v) {
    NSWindow *w = v.window;
    if (!w) return;
    double now = CACurrentMediaTime();
    std::lock_guard<std::mutex> g(gDrawMutex);
    auto &st = gDraws[w.windowNumber];
    if (now - st.lastReq > 0.004) { // group calls within one run-loop turn
        if (st.lastReq > 0) st.reqHist[bucket((now - st.lastReq) * 1000)]++;
        st.req++;
        st.lastReq = now;
    }
}

static void swizzle(Class cls, SEL sel) {
    std::string key = std::string(class_getName(cls)) + "." + sel_getName(sel);
    if (gSwizzled.count(key)) return;
    // Only hook classes that implement the method themselves.
    unsigned n = 0;
    Method *ms = class_copyMethodList(cls, &n);
    Method found = nullptr;
    for (unsigned i = 0; i < n; ++i) if (method_getName(ms[i]) == sel) found = ms[i];
    free(ms);
    if (!found) return;
    gSwizzled.insert(key);
    IMP orig = method_getImplementation(found);
    if (sel == @selector(setNeedsDisplayInRect:)) {
        method_setImplementation(found, imp_implementationWithBlock(^(NSView *self_, NSRect r) {
            countRequest(self_);
            ((void (*)(id, SEL, NSRect))orig)(self_, sel, r);
        }));
    } else if (sel == @selector(drawRect:)) {
        method_setImplementation(found, imp_implementationWithBlock(^(NSView *self_, NSRect r) {
            countDraw(self_, r);
            ((void (*)(id, SEL, NSRect))orig)(self_, sel, r);
        }));
    } else { // updateLayer / displayLayer: / viewWillDraw
        method_setImplementation(found, imp_implementationWithBlock(^(NSView *self_, id arg) {
            countDraw(self_, self_.bounds);
            ((void (*)(id, SEL, id))orig)(self_, sel, arg);
        }));
    }
}

static void walk(NSView *v, std::set<std::string> &classes) {
    for (Class c = [v class]; c && c != [NSView class]; c = class_getSuperclass(c)) {
        classes.insert(class_getName(c));
        swizzle(c, @selector(drawRect:));
        swizzle(c, @selector(updateLayer));
        swizzle(c, @selector(displayLayer:));
        swizzle(c, @selector(setNeedsDisplayInRect:));
    }
    for (NSView *s in v.subviews) walk(s, classes);
}

static void hookNSViewRequests() {
    static bool done = false;
    if (done) return;
    done = true;
    Method m = class_getInstanceMethod([NSView class], @selector(setNeedsDisplayInRect:));
    IMP orig = method_getImplementation(m);
    method_setImplementation(m, imp_implementationWithBlock(^(NSView *self_, NSRect r) {
        if (strncmp(class_getName([self_ class]), "JUCE", 4) == 0) countRequest(self_);
        ((void (*)(id, SEL, NSRect))orig)(self_, @selector(setNeedsDisplayInRect:), r);
    }));
}

extern "C" void pr_install_draw_counter(void *nsView) {
    hookNSViewRequests();
    std::set<std::string> classes;
    walk((__bridge NSView *)nsView, classes);
    std::string list;
    for (auto &c : classes) list += c + " ";
    fprintf(stderr, "[draw] hooked view classes: %s\n", list.c_str());
}

extern "C" uint64_t pr_window_draws(long windowNumber) {
    std::lock_guard<std::mutex> g(gDrawMutex);
    return gDraws[windowNumber].calls;
}

/// Returns frames since last call, plus avg dirty area per call (fraction of view) and worst gap between frames.
extern "C" uint64_t pr_window_frames(long windowNumber, double *avgArea, double *maxGapMs) {
    std::lock_guard<std::mutex> g(gDrawMutex);
    auto &st = gDraws[windowNumber];
    static std::map<long, std::pair<uint64_t, uint64_t>> last; // frames, calls
    auto &l = last[windowNumber];
    uint64_t f = st.frames - l.first, c = st.calls - l.second;
    *avgArea = c ? st.areaSum / c : 0;
    *maxGapMs = st.maxGapMs;
    fprintf(stderr, "    repaint requests %llu  intervals ms <12:%llu 12-15:%llu 15-18:%llu 18-22:%llu 22-28:%llu 28-36:%llu 36-50:%llu >=50:%llu\n",
            st.req, st.reqHist[0], st.reqHist[1], st.reqHist[2], st.reqHist[3], st.reqHist[4], st.reqHist[5], st.reqHist[6], st.reqHist[7]);
    st.req = 0; for (auto &h : st.reqHist) h = 0;
    std::vector<std::pair<uint64_t, std::string>> top;
    for (auto &kv : st.regions) top.push_back({kv.second, kv.first});
    std::sort(top.rbegin(), top.rend());
    std::string line = "    regions:";
    for (size_t i = 0; i < top.size() && i < 6; ++i) { char b[96]; snprintf(b, sizeof b, " [%s]x%llu", top[i].second.c_str(), top[i].first); line += b; }
    fprintf(stderr, "%s (%zu distinct)\n", line.c_str(), top.size());
    st.regions.clear();
    fprintf(stderr, "    frame intervals ms <12:%llu 12-15:%llu 15-18:%llu 18-22:%llu 22-28:%llu 28-36:%llu 36-50:%llu >=50:%llu\n",
            st.hist[0], st.hist[1], st.hist[2], st.hist[3], st.hist[4], st.hist[5], st.hist[6], st.hist[7]);
    for (auto &h : st.hist) h = 0;
    st.areaSum = 0; st.maxGapMs = 0;
    l = {st.frames, st.calls};
    return f;
}

/// Runs `block`, returning 1 if it raised an Objective-C exception (which Swift cannot catch), else 0.
extern "C" int pr_objc_try(void (^block)(void)) {
    @try { block(); return 0; }
    @catch (NSException *e) {
        fprintf(stderr, "[objc] caught exception: %s\n", e.reason.UTF8String ?: "?");
        return 1;
    }
}
