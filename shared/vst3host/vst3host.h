// Minimal C API around the Steinberg VST3 SDK hosting classes, callable from Swift.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VST3Plugin VST3Plugin;

/// Loads a .vst3 bundle and returns its audio-effect classes as JSON:
/// [{"cid":"…","name":"…","vendor":"…","subCategories":"Fx|EQ"}]. Caller frees with vst3_free_string.
char *vst3_scan_module(const char *bundlePath, char *err, int errLen);
void vst3_free_string(char *s);

/// Instantiates one class (cid as returned by scan). NULL on failure, with a message in err.
VST3Plugin *vst3_load(const char *bundlePath, const char *cid, char *err, int errLen);
void vst3_unload(VST3Plugin *p);

/// Stops processing, (re)configures for stereo float32 at sampleRate, starts processing. 0 on success.
int vst3_prepare(VST3Plugin *p, double sampleRate, int maxFrames, char *err, int errLen);

/// Realtime. Processes one stereo block. Returns 0 (kResultOk) or the plugin's tresult.
/// hostTimeNs: system time (ns) at which this block will be heard; passed to the plugin as ProcessContext::systemTime.
int vst3_process(VST3Plugin *p, const float *inL, const float *inR, float *outL, float *outR, int frames, uint64_t hostTimeNs);

/// Main thread: forwards parameter changes reported by the processor to the edit controller.
void vst3_idle(VST3Plugin *p);

/// Editor. create -> (host makes an NSView of *w x *h) -> attach. 0 on success.
typedef void (*vst3_resize_cb)(void *ctx, double w, double h);
int vst3_editor_create(VST3Plugin *p, double *w, double *h, int *resizable, vst3_resize_cb cb, void *ctx);
int vst3_editor_attach(VST3Plugin *p, void *nativeParent); // NSView* on macOS, HWND on Windows
void vst3_editor_set_size(VST3Plugin *p, double w, double h);
/// Windows: tell the editor the window DPI scale (dpi / 96) before attaching and on DPI changes.
void vst3_editor_set_scale(VST3Plugin *p, double scale);
void vst3_editor_close(VST3Plugin *p);

/// Full state (component + controller). get: caller frees *data with free(). 0 on success.
int vst3_get_state(VST3Plugin *p, void **data, int *len);
int vst3_set_state(VST3Plugin *p, const void *data, int len);

/// Diagnostics: data-exchange blocks delivered to the controller / off-main-thread messages delivered on main.
uint64_t vst3_dx_blocks_received(VST3Plugin *p);
uint64_t vst3_queued_messages_delivered(VST3Plugin *p);
/// With PR_VST3_DEBUG set: per-message-ID rates over `seconds` + queued-delivery latency; resets the counters.
int vst3_debug_stats(VST3Plugin *p, double seconds, char *buf, int len);

#if defined(__APPLE__)
/// Runs block; returns 1 if it raised an Objective-C exception.
int pr_objc_try(void (^block)(void));

/// Debug: hook a plugin editor's view tree and count its redraws per window.
void pr_install_draw_counter(void *nsView);
uint64_t pr_window_draws(long windowNumber);
uint64_t pr_window_frames(long windowNumber, double *avgArea, double *maxGapMs);
#endif

/// Parameters (for tests/diagnostics). edit = what an editor does: update controller + queue for the processor.
int vst3_param_count(VST3Plugin *p);
int vst3_param_info(VST3Plugin *p, int index, uint32_t *paramID, char *name, int nameLen);
void vst3_param_edit(VST3Plugin *p, uint32_t paramID, double normalized);

#ifdef __cplusplus
}
#endif
