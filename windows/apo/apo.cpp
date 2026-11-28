// PluginRack APO: a system effect (MFX/EFX) that the Windows audio engine (audiodg.exe) loads for an
// output device. It runs the PluginRack VST3 chain (apo_chain.cpp) on everything that device plays.
#include "apo_defs.h"
#include "apo_chain.h"
#include <ks.h>
#include <ksmedia.h>
#include <atomic>
#include <thread>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <string>
#include <new>


static std::atomic<long> gObjects{0}, gLocks{0};

static const GUID kSubtypeFloat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

static bool isFloat32(const WAVEFORMATEX *wf) {
  if (!wf || wf->wBitsPerSample != 32) return false;
  if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
  if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= 22)
    return IsEqualGUID(((const WAVEFORMATEXTENSIBLE *)wf)->SubFormat, kSubtypeFloat);
  return false;
}

// Minimal IAudioMediaType so the APO can suggest a float format the engine should convert to.
class MediaType final : public IAudioMediaType {
  std::atomic<long> ref{1};
  WAVEFORMATEXTENSIBLE wf{};
public:
  explicit MediaType(const WAVEFORMATEX *src) {
    wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wf.Format.nChannels = src->nChannels;
    wf.Format.nSamplesPerSec = src->nSamplesPerSec;
    wf.Format.wBitsPerSample = 32;
    wf.Format.nBlockAlign = (WORD)(src->nChannels * 4);
    wf.Format.nAvgBytesPerSec = wf.Format.nBlockAlign * src->nSamplesPerSec;
    wf.Format.cbSize = 22;
    wf.Samples.wValidBitsPerSample = 32;
    wf.dwChannelMask = (src->wFormatTag == WAVE_FORMAT_EXTENSIBLE && src->cbSize >= 22)
        ? ((const WAVEFORMATEXTENSIBLE *)src)->dwChannelMask : (src->nChannels == 2 ? 3u : 0u);
    wf.SubFormat = kSubtypeFloat;
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(IAudioMediaType))) {
      *ppv = static_cast<IAudioMediaType *>(this); AddRef(); return S_OK;
    }
    *ppv = nullptr; return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++ref; }
  ULONG STDMETHODCALLTYPE Release() override { long r = --ref; if (!r) delete this; return r; }
  HRESULT STDMETHODCALLTYPE IsCompressedFormat(BOOL *p) override { if (!p) return E_POINTER; *p = FALSE; return S_OK; }
  HRESULT STDMETHODCALLTYPE IsEqual(IAudioMediaType *o, DWORD *flags) override {
    if (!o || !flags) return E_POINTER;
    const WAVEFORMATEX *b = o->GetAudioFormat();
    bool same = b && b->nChannels == wf.Format.nChannels && b->nSamplesPerSec == wf.Format.nSamplesPerSec && isFloat32(b);
    *flags = same ? (AUDIOMEDIATYPE_EQUAL_FORMAT_TYPES | AUDIOMEDIATYPE_EQUAL_FORMAT_DATA | AUDIOMEDIATYPE_EQUAL_FORMAT_USER_DATA) : 0;
    return S_OK;
  }
  const WAVEFORMATEX *STDMETHODCALLTYPE GetAudioFormat() override { return &wf.Format; }
  HRESULT STDMETHODCALLTYPE GetUncompressedAudioFormat(UNCOMPRESSEDAUDIOFORMAT *u) override {
    if (!u) return E_POINTER;
    u->guidFormatType = kSubtypeFloat;
    u->dwSamplesPerFrame = wf.Format.nChannels;
    u->dwBytesPerSampleContainer = 4;
    u->dwValidBitsPerSample = 32;
    u->fFramesPerSecond = (FLOAT)wf.Format.nSamplesPerSec;
    u->dwChannelMask = wf.dwChannelMask;
    return S_OK;
  }
};

class PluginRackAPO final : public IAudioProcessingObject, public IAudioProcessingObjectRT,
                            public IAudioProcessingObjectConfiguration, public IAudioSystemEffects2 {
  std::atomic<long> ref{1};
  bool initialized = false, locked = false;
  UINT32 channels = 2, sampleRate = 48000, maxFrames = 0;
  GUID mode{};
  ChainHost chain;

public:
  PluginRackAPO() {
    outer = &inner;
    ++gObjects;
  }
  ~PluginRackAPO() { --gObjects; }

  // The audio engine creates APOs aggregated (with an outer IUnknown), so the object has a
  // non-delegating inner IUnknown and its public IUnknown methods forward to the outer object.
  struct Inner final : IUnknown {
    PluginRackAPO *self;
    explicit Inner(PluginRackAPO *s) : self(s) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
      if (!ppv) return E_POINTER;
      if (IsEqualIID(riid, IID_IUnknown)) *ppv = static_cast<IUnknown *>(this);
      else if (IsEqualIID(riid, __uuidof(IAudioProcessingObject))) *ppv = static_cast<IAudioProcessingObject *>(self);
      else if (IsEqualIID(riid, __uuidof(IAudioProcessingObjectRT))) *ppv = static_cast<IAudioProcessingObjectRT *>(self);
      else if (IsEqualIID(riid, __uuidof(IAudioProcessingObjectConfiguration))) *ppv = static_cast<IAudioProcessingObjectConfiguration *>(self);
      else if (IsEqualIID(riid, __uuidof(IAudioSystemEffects)) || IsEqualIID(riid, __uuidof(IAudioSystemEffects2)))
        *ppv = static_cast<IAudioSystemEffects2 *>(self);
      else { *ppv = nullptr; return E_NOINTERFACE; }
      static_cast<IUnknown *>(*ppv)->AddRef();
      return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++self->ref; }
    ULONG STDMETHODCALLTYPE Release() override { long r = --self->ref; if (!r) delete self; return r; }
  };
  Inner inner{this};
  IUnknown *outer = nullptr;  // the controlling unknown: the aggregating object, or our own inner one

public:
  IUnknown *innerUnknown() { return &inner; }
  void setOuter(IUnknown *o) { outer = o ? o : &inner; }

  // IUnknown (delegating)
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override { return outer->QueryInterface(riid, ppv); }
  ULONG STDMETHODCALLTYPE AddRef() override { return outer->AddRef(); }
  ULONG STDMETHODCALLTYPE Release() override { return outer->Release(); }

  // IAudioProcessingObject
  HRESULT STDMETHODCALLTYPE Reset() override { return S_OK; }
  HRESULT STDMETHODCALLTYPE GetLatency(HNSTIME *t) override { if (!t) return E_POINTER; *t = 0; return S_OK; }
  HRESULT STDMETHODCALLTYPE GetRegistrationProperties(APO_REG_PROPERTIES **pp) override {
    if (!pp) return E_POINTER;
    auto *p = (APO_REG_PROPERTIES *)CoTaskMemAlloc(sizeof(APO_REG_PROPERTIES) + sizeof(IID));
    if (!p) return E_OUTOFMEMORY;
    ZeroMemory(p, sizeof(*p) + sizeof(IID));
    p->clsid = CLSID_PluginRackAPO;
    p->Flags = (APO_FLAG)(APO_FLAG_INPLACE | APO_FLAG_DEFAULT);
    wcscpy(p->szFriendlyName, L"dk PLUG-IN-RACK");
    wcscpy(p->szCopyrightInfo, L"Copyright (c) 2026 Producer dk");
    p->u32MajorVersion = 1;
    p->u32MinorVersion = 0;
    p->u32MinInputConnections = p->u32MaxInputConnections = 1;
    p->u32MinOutputConnections = p->u32MaxOutputConnections = 1;
    p->u32MaxInstances = 0xffffffff;
    p->u32NumAPOInterfaces = 1;
    p->iidAPOInterfaceList[0] = __uuidof(IAudioSystemEffects);
    *pp = p;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Initialize(UINT32 cb, BYTE *data) override {
    if (initialized) return APOERR_ALREADY_INITIALIZED;
    if (data && cb >= sizeof(APOInitSystemEffects2)) mode = ((APOInitSystemEffects2 *)data)->AudioProcessingMode;
    initialized = true;
    return S_OK;
  }
  HRESULT checkFormat(IAudioMediaType *opposite, IAudioMediaType *req, IAudioMediaType **out) {
    if (!req || !out) return E_POINTER;
    *out = nullptr;
    const WAVEFORMATEX *r = req->GetAudioFormat();
    if (!r) return E_INVALIDARG;
    const WAVEFORMATEX *o = opposite ? opposite->GetAudioFormat() : nullptr;
    bool matches = !o || (o->nChannels == r->nChannels && o->nSamplesPerSec == r->nSamplesPerSec);
    if (isFloat32(r) && matches) { req->AddRef(); *out = req; return S_OK; }
    *out = new MediaType(o ? o : r);  // suggest float32 with the opposite side's layout
    return S_FALSE;
  }
  HRESULT STDMETHODCALLTYPE IsInputFormatSupported(IAudioMediaType *o, IAudioMediaType *r, IAudioMediaType **s) override { return checkFormat(o, r, s); }
  HRESULT STDMETHODCALLTYPE IsOutputFormatSupported(IAudioMediaType *o, IAudioMediaType *r, IAudioMediaType **s) override { return checkFormat(o, r, s); }
  HRESULT STDMETHODCALLTYPE GetInputChannelCount(UINT32 *c) override { if (!c) return E_POINTER; *c = channels; return S_OK; }

  // IAudioProcessingObjectConfiguration
  HRESULT STDMETHODCALLTYPE LockForProcess(UINT32 nIn, APO_CONNECTION_DESCRIPTOR **in, UINT32 nOut, APO_CONNECTION_DESCRIPTOR **out) override {
    if (!initialized) return APOERR_NOT_INITIALIZED;
    if (locked) return APOERR_APO_LOCKED;
    if (nIn != 1 || nOut != 1 || !in || !out || !in[0] || !out[0]) return APOERR_NUM_CONNECTIONS_INVALID;
    const WAVEFORMATEX *fi = in[0]->pFormat ? in[0]->pFormat->GetAudioFormat() : nullptr;
    const WAVEFORMATEX *fo = out[0]->pFormat ? out[0]->pFormat->GetAudioFormat() : nullptr;
    if (!isFloat32(fi) || !isFloat32(fo) || fi->nChannels != fo->nChannels) return APOERR_INVALID_CONNECTION_FORMAT;
    channels = fi->nChannels;
    sampleRate = fi->nSamplesPerSec;
    maxFrames = in[0]->u32MaxFrameCount;
    chain.lock(sampleRate, channels, maxFrames);
    locked = true;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE UnlockForProcess() override {
    if (!locked) return APOERR_ALREADY_UNLOCKED;
    chain.unlock();
    locked = false;
    return S_OK;
  }

  // IAudioProcessingObjectRT
  void STDMETHODCALLTYPE APOProcess(UINT32 nIn, APO_CONNECTION_PROPERTY **in, UINT32 nOut, APO_CONNECTION_PROPERTY **out) override {
    if (nIn < 1 || nOut < 1) return;
    APO_CONNECTION_PROPERTY *i = in[0], *o = out[0];
    UINT32 n = i->u32ValidFrameCount;
    float *src = (float *)i->pBuffer, *dst = (float *)o->pBuffer;
    if (i->u32BufferFlags == BUFFER_SILENT) ZeroMemory(src, (size_t)n * channels * sizeof(float)); // keep plugin tails running
    chain.process(src, dst, n);
    o->u32ValidFrameCount = n;
    o->u32BufferFlags = BUFFER_VALID;
  }
  UINT32 STDMETHODCALLTYPE CalcInputFrames(UINT32 n) override { return n; }
  UINT32 STDMETHODCALLTYPE CalcOutputFrames(UINT32 n) override { return n; }

  // IAudioSystemEffects2
  HRESULT STDMETHODCALLTYPE GetEffectsList(LPGUID *ids, UINT *count, HANDLE) override {
    if (!ids || !count) return E_POINTER;
    *ids = nullptr;
    *count = 0;
    return S_OK;
  }
};

class Factory final : public IClassFactory {
public:
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **ppv) override {
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) { *ppv = this; return S_OK; }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return 2; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }
  HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID riid, void **ppv) override {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (outer && !IsEqualIID(riid, IID_IUnknown)) return CLASS_E_NOAGGREGATION;
    auto *apo = new (std::nothrow) PluginRackAPO();
    if (!apo) return E_OUTOFMEMORY;
    apo->setOuter(outer);
    IUnknown *in = apo->innerUnknown();
    HRESULT hr = in->QueryInterface(riid, ppv);
    in->Release();  // drop the creation reference
    return hr;
  }
  HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override { lock ? ++gLocks : --gLocks; return S_OK; }
};
static Factory gFactory;

extern "C" {
BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(h);
  return TRUE;
}
STDAPI DllGetClassObject(REFCLSID clsid, REFIID riid, void **ppv) {
  if (!ppv) return E_POINTER;
  *ppv = nullptr;
  if (!IsEqualCLSID(clsid, CLSID_PluginRackAPO)) return CLASS_E_CLASSNOTAVAILABLE;
  return gFactory.QueryInterface(riid, ppv);
}
STDAPI DllCanUnloadNow() { return (gObjects == 0 && gLocks == 0 && !apoHostStarted()) ? S_OK : S_FALSE; }
}
