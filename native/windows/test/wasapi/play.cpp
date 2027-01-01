#include "play.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <thread>

#include "audioclient.h"
#include "endpointvolume.h"
#include "mmdeviceapi.h"

#ifdef __APPLE__
#include <sys/event.h>
#include <unistd.h>
#endif

GUID ssNextId() {
  static uint32_t n = 0;
  return GUID{++n, 0x5353, 1, {}};
}

namespace played {

namespace {
const double kNever = 1e18;
const GUID kFloatKind = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const GUID kWholeKind = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
std::vector<IMMNotificationClient*> watchers; // (under the computer's lock)

struct Client;
struct Event {
  Client* of = nullptr; // whose stream signals it
};

/** The counting and the asking every interface has. */
template <class I> struct Counted : I {
  std::atomic<ULONG> refs{1};
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG left = --refs;
    if (!left) delete this;
    return left;
  }
  virtual ~Counted() = default;
};

LPWSTR given(const std::string& s) { // (its bytes, one by one: the test looks for the same ones)
  std::wstring w;
  for (size_t i = 0; i < s.size();) { // UTF-8
    const uint8_t c = uint8_t(s[i]);
    const int more = c < 0x80 ? 0 : c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
    uint32_t v = more == 0 ? c : more == 1 ? c & 0x1f : more == 2 ? c & 0x0f : c & 7;
    for (int k = 1; k <= more && i + size_t(k) < s.size(); ++k) v = v << 6 | (uint8_t(s[i + size_t(k)]) & 0x3f);
    w.push_back(wchar_t(v));
    i += size_t(more) + 1;
  }
  auto* p = static_cast<wchar_t*>(CoTaskMemAlloc((w.size() + 1) * sizeof(wchar_t)));
  std::copy(w.begin(), w.end() + 1, p);
  return p;
}

HRESULT failing(const Output& o, const char* call) {
  if (!computer().service) return AUDCLNT_E_SERVICE_NOT_RUNNING;
  auto it = o.fails.find(call);
  return it != o.fails.end() ? it->second : o.gone ? AUDCLNT_E_DEVICE_INVALIDATED : S_OK;
}
#define TRY(call)                                   \
  if (HRESULT hr = failing(*at, call); FAILED(hr)) return hr

/** One stream of an output: what it plays (loopback), or what the app plays there. */
struct Client : Counted<IAudioClient3> {
  Place at;
  bool ready = false, loopback = false, started = false, wantsEvent = false;
  Event* event = nullptr;
  double startedAt = 0;
  int64_t taken = 0;    // frames given to the app (or: played), since the start
  int64_t signalled = 0;
  UINT32 size = 0, period = 0;
  int rate = 0, channels = 0; // the stream's own (Windows converts, where it is asked to)
  bool shortOne = false;
  std::vector<uint8_t> buffer;
  UINT32 out = 0;          // the frames of the packet the app holds
  std::vector<float> queue; // (playing) what waits there, every channel
  int64_t turns = 0;       // (playing) how often the engine has come for it

  explicit Client(Place o) : at(std::move(o)) {}
  ~Client() override {
    std::lock_guard<std::mutex> l(computer().mu);
    stop();
    if (event) event->of = nullptr;
  }
  void stop() { count(false); }
  void count(bool now) {
    if (now == started) return;
    started = now;
    (loopback ? at->listening : at->playing) += now ? 1 : -1;
    if (shortOne) at->fasts += now ? 1 : -1;
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** to) override {
    if (iid == ssIdOf<IUnknown>() || iid == ssIdOf<IAudioClient>() || (iid == ssIdOf<IAudioClient3>() && at->shorter)) {
      *to = static_cast<IAudioClient3*>(this);
      AddRef();
      return S_OK;
    }
    *to = nullptr;
    return E_NOINTERFACE;
  }

  UINT32 usual() const { return UINT32(at->rate / 100); }
  UINT32 least() const { return at->shorter ? UINT32(at->rate * 128 / 48000) : usual(); }
  /** The output's own format, or another one of floating point that Windows is asked to convert. */
  bool takes(const WAVEFORMATEX* f, DWORD flags) {
    if (!f) return false;
    rate = int(f->nSamplesPerSec);
    channels = f->nChannels;
    const bool own = rate == at->rate && channels == at->channels && f->wBitsPerSample == at->bits;
    return own || (!(flags & AUDCLNT_STREAMFLAGS_LOOPBACK) && (flags & AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM) && f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT &&
                   f->wBitsPerSample == 32 && f->nBlockAlign == channels * 4);
  }

  HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE, DWORD flags, REFERENCE_TIME time, REFERENCE_TIME, const WAVEFORMATEX* format, const GUID*) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("Initialize");
    if (ready) return AUDCLNT_E_ALREADY_INITIALIZED;
    if (!takes(format, flags)) return AUDCLNT_E_UNSUPPORTED_FORMAT;
    ready = true;
    loopback = (flags & AUDCLNT_STREAMFLAGS_LOOPBACK) != 0;
    wantsEvent = (flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) != 0;
    size = UINT32(std::max<int64_t>(time * rate / 10000000, 2 * rate / 100));
    period = UINT32(rate / 100);
    at->opened++;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetSharedModeEnginePeriod(const WAVEFORMATEX*, UINT32* a, UINT32* step, UINT32* b, UINT32* most) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("GetSharedModeEnginePeriod");
    *a = usual();
    *b = least();
    *step = 16;
    *most = usual();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE InitializeSharedAudioStream(DWORD flags, UINT32 frames, const WAVEFORMATEX* format, const GUID*) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("Initialize");
    TRY("InitializeSharedAudioStream");
    if (ready) return AUDCLNT_E_ALREADY_INITIALIZED;
    if (flags & ~DWORD(AUDCLNT_STREAMFLAGS_EVENTCALLBACK)) return E_INVALIDARG; // (it takes no other flag)
    if (!takes(format, 0)) return AUDCLNT_E_UNSUPPORTED_FORMAT;
    ready = shortOne = true;
    wantsEvent = (flags & AUDCLNT_STREAMFLAGS_EVENTCALLBACK) != 0;
    period = frames;
    size = 4 * frames;
    at->opened++;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32* n) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("GetBufferSize");
    *n = size;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32* n) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("GetCurrentPadding");
    draw();
    *n = UINT32(queue.size() / size_t(std::max(1, channels)));
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX** to) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("GetMixFormat");
    auto* f = static_cast<WAVEFORMATEXTENSIBLE*>(CoTaskMemAlloc(sizeof(WAVEFORMATEXTENSIBLE)));
    *f = {};
    f->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    f->Format.nChannels = WORD(at->channels);
    f->Format.nSamplesPerSec = DWORD(at->rate);
    f->Format.wBitsPerSample = WORD(at->bits);
    f->Format.nBlockAlign = WORD(at->channels * at->bits / 8);
    f->Format.nAvgBytesPerSec = DWORD(at->rate) * f->Format.nBlockAlign;
    f->Format.cbSize = 22;
    f->Samples.wValidBitsPerSample = WORD(at->ieee ? at->bits : std::min(24, at->bits));
    f->SubFormat = at->ieee ? kFloatKind : kWholeKind;
    *to = &f->Format;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME* a, REFERENCE_TIME* b) override {
    if (a) *a = 100000;
    if (b) *b = 30000;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Start() override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("Start");
    if (!ready) return AUDCLNT_E_NOT_INITIALIZED;
    if (wantsEvent && !event) return AUDCLNT_E_EVENTHANDLE_NOT_SET;
    if (started) return AUDCLNT_E_NOT_STOPPED;
    count(true);
    startedAt = nowMs();
    taken = signalled = turns = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Stop() override {
    std::lock_guard<std::mutex> l(computer().mu);
    stop();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE h) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("SetEventHandle");
    if (!h || !wantsEvent) return E_INVALIDARG;
    event = static_cast<Event*>(h);
    event->of = this;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetService(REFIID iid, void** to) override;

  /* ---- time goes by (under the computer's lock) */

  /** The engine's period on this output: the shortest one a running stream asked for. */
  UINT32 pace() const { return at->fasts > 0 ? least() : usual(); }
  int64_t passed() const { return int64_t((nowMs() - startedAt) * at->rate / 1000); }

  /** (loopback) Something is played there: a program's sound, or the app's own silent stream. */
  bool playing() const { return !at->stuck && (!at->tones.empty() || at->playing > 0); }

  /** (playing) What Windows' engine took since the last time. It comes once in a period, takes a whole one – silence for what
   *  is not there by then – and says so (the event): whoever plays has until its next turn to bring more, however late in
   *  between it gets to it. */
  void draw() {
    if (!started || loopback || at->stuck) return;
    const int64_t due = int64_t((nowMs() - startedAt) * rate / 1000 / period + 1e-6);
    const size_t ch = size_t(channels);
    for (; turns < due; ++turns) {
      at->heardRate = rate;
      const size_t have = std::min(size_t(period), queue.size() / ch);
      for (size_t i = 0; i < period && at->heard.size() < 2u * 1000000; ++i)
        for (size_t c = 0; c < 2; ++c) at->heard.push_back(i < have && c < ch ? queue[i * ch + c] : 0.0f);
      queue.erase(queue.begin(), queue.begin() + long(have * ch));
    }
  }

  /** When the event is signalled next (ms). */
  double nextSignal() const {
    if (!started || !event || at->stuck || at->gone || (loopback && (!at->signals || !playing()))) return kNever;
    const int64_t each = loopback ? pace() : UINT32(int64_t(period) * at->rate / rate);
    return startedAt + double(signalled / each + 1) * double(each) * 1000 / at->rate;
  }
  void signal() { signalled = passed(); }
};

struct Capture : Counted<IAudioCaptureClient> {
  Client* of;
  Place at;
  explicit Capture(Client* c) : of(c), at(c->at) { of->AddRef(); }
  ~Capture() override { of->Release(); }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }

  /** What is there to be taken now (frames): whole periods only; the oldest go when there is no more room. */
  int64_t ready(bool* lost) {
    const int64_t each = of->pace(), have = of->passed() / each * each;
    if (!of->playing()) { // nothing plays: nothing comes, and the time goes on
      of->taken = have;
      return 0;
    }
    if (have - of->taken > int64_t(of->size)) {
      of->taken = have - int64_t(of->size) / each * each;
      *lost = true;
    }
    return have - of->taken;
  }
  HRESULT STDMETHODCALLTYPE GetNextPacketSize(UINT32* n) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("GetBuffer");
    bool lost = false;
    *n = of->started && ready(&lost) >= int64_t(of->pace()) ? of->pace() : 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetBuffer(BYTE** data, UINT32* frames, DWORD* flags, UINT64* position, UINT64* qpc) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("GetBuffer");
    if (of->out) return AUDCLNT_E_OUT_OF_ORDER;
    bool lost = false;
    const int64_t have = of->started ? ready(&lost) : 0;
    *frames = 0;
    *flags = lost ? AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY : 0;
    if (have < int64_t(of->pace())) return AUDCLNT_S_BUFFER_EMPTY;
    const UINT32 n = of->pace();
    const int ch = at->channels, bytes = at->bits / 8;
    of->buffer.assign(size_t(n) * size_t(ch) * size_t(bytes), 0);
    if (at->tones.empty()) *flags |= AUDCLNT_BUFFERFLAGS_SILENT;
    else
      for (UINT32 i = 0; i < n; ++i)
        for (int c = 0; c < ch; ++c) {
          const double hz = size_t(c) < at->tones.size() ? at->tones[size_t(c)] : 0;
          const double v = hz > 0 ? 0.25 * std::sin(2 * 3.14159265358979323846 * hz * double(of->taken + i) / at->rate) : 0;
          uint8_t* to = &of->buffer[(size_t(i) * size_t(ch) + size_t(c)) * size_t(bytes)];
          if (at->ieee) {
            const float f = float(v);
            std::memcpy(to, &f, 4);
          } else {
            const int32_t whole = int32_t(v * 2147483647.0);
            std::memcpy(to, reinterpret_cast<const uint8_t*>(&whole) + 4 - bytes, size_t(bytes)); // (its upper bytes, low one first)
          }
        }
    *data = of->buffer.data();
    *frames = of->out = n;
    if (position) *position = UINT64(of->taken);
    if (qpc) *qpc = UINT64((of->startedAt + double(of->taken) * 1000 / at->rate) * 1e4);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 n) override {
    std::lock_guard<std::mutex> l(computer().mu);
    of->taken += n;
    of->out = 0;
    return S_OK;
  }
};

struct Render : Counted<IAudioRenderClient> {
  Client* of;
  Place at;
  std::vector<float> room;
  explicit Render(Client* c) : of(c), at(c->at) { of->AddRef(); }
  ~Render() override { of->Release(); }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  HRESULT STDMETHODCALLTYPE GetBuffer(UINT32 frames, BYTE** data) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("GetRenderBuffer");
    of->draw();
    if (of->queue.size() / size_t(of->channels) + frames > of->size) return AUDCLNT_E_BUFFER_TOO_LARGE;
    room.assign(size_t(frames) * size_t(of->channels), 0.0f);
    *data = reinterpret_cast<BYTE*>(room.data());
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 frames, DWORD flags) override {
    std::lock_guard<std::mutex> l(computer().mu);
    room.resize(size_t(frames) * size_t(of->channels));
    if (flags & AUDCLNT_BUFFERFLAGS_SILENT) std::fill(room.begin(), room.end(), 0.0f);
    of->queue.insert(of->queue.end(), room.begin(), room.end());
    return S_OK;
  }
};

struct OurVolume : Counted<ISimpleAudioVolume> {
  Place at;
  explicit OurVolume(Place o) : at(std::move(o)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  HRESULT STDMETHODCALLTYPE GetMasterVolume(float* level) override {
    *level = 1;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetMute(BOOL* muted) override {
    std::lock_guard<std::mutex> l(computer().mu);
    *muted = at->oursMuted;
    return S_OK;
  }
};

HRESULT STDMETHODCALLTYPE Client::GetService(REFIID iid, void** to) {
  *to = nullptr;
  {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("GetService");
    if (!ready) return AUDCLNT_E_NOT_INITIALIZED;
  }
  if (iid == ssIdOf<IAudioCaptureClient>() && loopback) *to = static_cast<IAudioCaptureClient*>(new Capture(this));
  else if (iid == ssIdOf<IAudioRenderClient>() && !loopback) *to = static_cast<IAudioRenderClient*>(new Render(this));
  else if (iid == ssIdOf<ISimpleAudioVolume>()) *to = static_cast<ISimpleAudioVolume*>(new OurVolume(at));
  else return E_NOINTERFACE;
  return S_OK;
}

struct Meter : Counted<IAudioMeterInformation> {
  Place at;
  explicit Meter(Place o) : at(std::move(o)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  HRESULT STDMETHODCALLTYPE GetPeakValue(float* peak) override {
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("GetPeakValue");
    *peak = 0;
    for (double hz : at->tones) *peak = std::max(*peak, hz > 0 ? 0.25f : 0.0f);
    return S_OK;
  }
};

struct Volume : Counted<IAudioEndpointVolume> {
  Place at;
  explicit Volume(Place o) : at(std::move(o)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  HRESULT STDMETHODCALLTYPE GetMasterVolumeLevelScalar(float* level) override {
    *level = 1;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetMute(BOOL* muted) override {
    std::lock_guard<std::mutex> l(computer().mu);
    *muted = at->muted;
    return S_OK;
  }
};

struct Store : Counted<IPropertyStore> {
  std::string name;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  HRESULT STDMETHODCALLTYPE GetValue(const PROPERTYKEY& key, PROPVARIANT* out) override {
    if (key.pid != 14) return S_OK;
    out->vt = VT_LPWSTR;
    out->pwszVal = given(name);
    return S_OK;
  }
};

struct Device : Counted<IMMDevice> {
  Place at;
  explicit Device(Place o) : at(std::move(o)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  HRESULT STDMETHODCALLTYPE Activate(REFIID iid, DWORD, PROPVARIANT*, void** out) override {
    *out = nullptr;
    std::lock_guard<std::mutex> l(computer().mu);
    TRY("Activate");
    if (iid == ssIdOf<IAudioMeterInformation>()) *out = static_cast<IAudioMeterInformation*>(new Meter(at));
    else if (iid == ssIdOf<IAudioEndpointVolume>()) *out = static_cast<IAudioEndpointVolume*>(new Volume(at));
    else if (iid == ssIdOf<IAudioClient>() || (iid == ssIdOf<IAudioClient3>() && at->shorter)) *out = static_cast<IAudioClient3*>(new Client(at));
    else return E_NOINTERFACE;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OpenPropertyStore(DWORD, IPropertyStore** out) override {
    std::lock_guard<std::mutex> l(computer().mu);
    auto* s = new Store;
    s->name = at->name;
    *out = s;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetId(LPWSTR* out) override {
    std::lock_guard<std::mutex> l(computer().mu);
    *out = given("{" + std::to_string(reinterpret_cast<uintptr_t>(at.get())) + "}");
    return S_OK;
  }
};

struct Collection : Counted<IMMDeviceCollection> {
  std::vector<Place> all;
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  HRESULT STDMETHODCALLTYPE GetCount(UINT* n) override {
    *n = UINT(all.size());
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Item(UINT i, IMMDevice** out) override {
    if (i >= all.size()) return E_INVALIDARG;
    *out = new Device(all[i]);
    return S_OK;
  }
};

struct Enumerator : Counted<IMMDeviceEnumerator> {
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
  HRESULT STDMETHODCALLTYPE EnumAudioEndpoints(EDataFlow flow, DWORD, IMMDeviceCollection** out) override {
    std::lock_guard<std::mutex> l(computer().mu);
    auto* c = new Collection;
    if (flow == eRender)
      for (const Place& p : computer().outputs)
        if (!p->gone) c->all.push_back(p);
    *out = c;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDefaultAudioEndpoint(EDataFlow flow, ERole, IMMDevice** out) override {
    std::lock_guard<std::mutex> l(computer().mu);
    *out = nullptr;
    if (!computer().standard || flow != eRender) return E_NOTFOUND;
    *out = new Device(computer().standard);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetDevice(LPCWSTR id, IMMDevice** out) override {
    std::lock_guard<std::mutex> l(computer().mu);
    *out = nullptr;
    std::string s;
    for (; id && *id; ++id) s.push_back(char(*id));
    for (const Place& p : computer().outputs)
      if (!p->gone && s == "{" + std::to_string(reinterpret_cast<uintptr_t>(p.get())) + "}") {
        *out = new Device(p);
        return S_OK;
      }
    return E_NOTFOUND;
  }
  HRESULT STDMETHODCALLTYPE RegisterEndpointNotificationCallback(IMMNotificationClient* to) override {
    std::lock_guard<std::mutex> l(computer().mu);
    watchers.push_back(to);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE UnregisterEndpointNotificationCallback(IMMNotificationClient* to) override {
    std::lock_guard<std::mutex> l(computer().mu);
    watchers.erase(std::remove(watchers.begin(), watchers.end(), to), watchers.end());
    return S_OK;
  }
};

}  // namespace

Place Computer::add(Output o) {
  std::lock_guard<std::mutex> l(mu);
  outputs.push_back(std::make_shared<Output>(std::move(o)));
  if (!standard) standard = outputs.back();
  return outputs.back();
}

void Computer::choose(Place now) {
  std::lock_guard<std::mutex> l(mu);
  standard = std::move(now);
  for (IMMNotificationClient* w : watchers)
    for (ERole role : {eConsole, eMultimedia, eCommunications}) w->OnDefaultDeviceChanged(eRender, role, L"");
}

void Computer::clear() {
  std::lock_guard<std::mutex> l(mu);
  outputs.clear();
  standard.reset();
  service = sound = true;
}

Computer& computer() {
  static Computer c;
  return c;
}

double nowMs() {
  static const auto from = std::chrono::steady_clock::now();
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count() + 1000;
}

void sleepMs(double ms) {
  if (!(ms > 0)) return;
#ifdef __APPLE__
  // (macOS lets an ordinary sleep of a program without a window take up to 100 ms longer)
  thread_local const int kq = kqueue();
  struct kevent e;
  EV_SET(&e, 1, EVFILT_TIMER, EV_ADD | EV_ONESHOT, NOTE_CRITICAL | NOTE_USECONDS, int64_t(std::max(1.0, ms * 1000)), nullptr);
  if (kq >= 0 && kevent(kq, &e, 1, &e, 1, nullptr) == 1) return;
#endif
  std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(ms));
}

}  // namespace played

using namespace played;

HRESULT CoInitializeEx(void*, DWORD) { return S_OK; }
void CoUninitialize() {}
void* CoTaskMemAlloc(size_t n) { return std::malloc(n); }
void CoTaskMemFree(void* p) { std::free(p); }
HRESULT CoCreateInstance(REFCLSID, IUnknown*, DWORD, REFIID, void** out) {
  std::lock_guard<std::mutex> l(computer().mu);
  *out = nullptr;
  if (!computer().sound) return E_FAIL;
  *out = static_cast<IMMDeviceEnumerator*>(new Enumerator);
  return S_OK;
}
HANDLE CreateEventW(void*, BOOL, BOOL, LPCWSTR) { return new Event; }
BOOL CloseHandle(HANDLE h) {
  std::lock_guard<std::mutex> l(computer().mu);
  auto* e = static_cast<Event*>(h);
  if (e && e->of) e->of->event = nullptr;
  delete e;
  return TRUE;
}
void Sleep(DWORD ms) { sleepMs(ms); }
DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
  const double until = nowMs() + ms;
  for (;;) {
    double next = kNever;
    {
      std::lock_guard<std::mutex> l(computer().mu);
      auto* e = static_cast<Event*>(h);
      if (e && e->of) next = e->of->nextSignal();
      if (next <= nowMs()) {
        e->of->signal();
        return WAIT_OBJECT_0;
      }
    }
    if (nowMs() >= until) return WAIT_TIMEOUT;
    sleepMs(std::min({next, until, nowMs() + 5}) - nowMs()); // (what plays may change meanwhile)
  }
}
BOOL QueryPerformanceCounter(LARGE_INTEGER* t) {
  t->QuadPart = int64_t(nowMs() * 1e4);
  return TRUE;
}
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f) {
  f->QuadPart = 10000000;
  return TRUE;
}
