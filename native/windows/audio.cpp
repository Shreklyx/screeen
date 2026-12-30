#include "audio.h"

#include <windows.h>
#include <objbase.h>
#include <propidl.h>
#include <audioclient.h>
#include <avrt.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <wrl/client.h>

#include "engine.h"
#include "flac_sender.h"
#include "opus_audio.h"
#include "text.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

#include "audio_ring.h"

#if defined(__MINGW32__) && !defined(__IAudioMeterInformation_INTERFACE_DEFINED__) // (MinGW's header only names it)
#define __IAudioMeterInformation_INTERFACE_DEFINED__
struct IAudioMeterInformation : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetPeakValue(float* peak) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetMeteringChannelCount(UINT* count) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetChannelsPeakValues(UINT32 count, float* peaks) = 0;
  virtual HRESULT STDMETHODCALLTYPE QueryHardwareSupport(DWORD* mask) = 0;
};
__CRT_UUID_DECL(IAudioMeterInformation, 0xc02216f6, 0x8c67, 0x4b5b, 0x9d, 0x00, 0xd0, 0x08, 0xe7, 0x3e, 0x00, 0x64)
#endif

namespace ss {

using Microsoft::WRL::ComPtr;
using sound::Failure;
using sound::Source;

namespace {

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT (not linked in every toolchain)
const GUID kFloatFormat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

const GUID kPcmFormat = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
// PKEY_Device_FriendlyName ("Hangszóró (Realtek(R) Audio)")
const PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
const int kFrame = 60;         // 1.25 ms a packet
const double kStuckMs = 2000;  // a loopback that gives nothing for so long, though something plays, is opened again
const double kLookMs = 1000;   // so often another output is looked for, while this one is silent

/** What a call of Windows' answered: the step that did not work, or – where the number says so – the reason. */
Failure failure(const char* step, HRESULT hr) {
  const uint32_t code = uint32_t(hr);
  const char* why = step;
  if (code == 0x88890010u) why = "service";                           // AUDCLNT_E_SERVICE_NOT_RUNNING
  else if (code == 0x8889000Au) why = "busy";                         // AUDCLNT_E_DEVICE_IN_USE
  else if (code == 0x88890008u) why = "format";                       // AUDCLNT_E_UNSUPPORTED_FORMAT
  else if (code == 0x88890004u || code == 0x88890026u) why = "gone";  // AUDCLNT_E_DEVICE_INVALIDATED, …_RESOURCES_INVALIDATED
  else if (code == 0x80070005u) why = "permission";                   // E_ACCESSDENIED
  else if (code == 0x80070490u) why = "output";                       // no such device (E_NOTFOUND)
  return {why, sound::hexCode(code)};
}
/** It may work in another way (the reason is not one that stays whatever the way). */
bool another(const Failure& f) { return f.step == "open" || f.step == "event" || f.step == "reader" || f.step == "start"; }

/** The names of outputs: this computer's own, never sent. */
std::string nameOf(IMMDevice* device) {
  ComPtr<IPropertyStore> store;
  PROPVARIANT v;
  PropVariantInit(&v);
  std::string name;
  if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && SUCCEEDED(store->GetValue(kFriendlyName, &v)) && v.vt == VT_LPWSTR && v.pwszVal)
    name = narrow(v.pwszVal);
  PropVariantClear(&v);
  return name;
}
std::wstring idOf(IMMDevice* device) {
  LPWSTR id = nullptr;
  if (FAILED(device->GetId(&id)) || !id) return L"";
  const std::wstring s = id;
  CoTaskMemFree(id);
  return s;
}

/** Another output that plays something right now ("": none): a program may use its own, and what it plays there is not in
 *  the default one's sound. */
std::string playingElsewhere(IMMDeviceEnumerator* en, const std::wstring& own) {
  ComPtr<IMMDeviceCollection> all;
  UINT n = 0;
  if (FAILED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &all)) || FAILED(all->GetCount(&n))) return "";
  for (UINT i = 0; i < n; ++i) {
    ComPtr<IMMDevice> device;
    ComPtr<IAudioMeterInformation> meter;
    float peak = 0;
    if (FAILED(all->Item(i, &device)) || idOf(device.Get()) == own ||
        FAILED(device->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, &meter)) || FAILED(meter->GetPeakValue(&peak)) || peak < sound::kAudible) continue;
    const std::string name = nameOf(device.Get());
    return name.empty() ? "másik kimenet" : name;
  }
  return "";
}

/** Samples of the device's mix format as float (most devices already are). */
float sampleAt(const BYTE* p, const WAVEFORMATEX* f, size_t frame, int channel) {
  bool isFloat = f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                 (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE && reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f)->SubFormat == kFloatFormat);
  size_t i = frame * f->nChannels + size_t(channel);
  if (isFloat && f->wBitsPerSample == 32) return reinterpret_cast<const float*>(p)[i];
  if (f->wBitsPerSample == 16) return reinterpret_cast<const int16_t*>(p)[i] / 32768.0f;
  if (f->wBitsPerSample == 32) return float(reinterpret_cast<const int32_t*>(p)[i] / 2147483648.0);
  if (f->wBitsPerSample == 24) {
    const BYTE* s = p + i * 3;
    int32_t v = int32_t(uint32_t(s[0]) << 8 | uint32_t(s[1]) << 16 | uint32_t(s[2]) << 24);
    return float(v / 2147483648.0);
  }
  return 0;
}

/** Says when Windows' default output changes (headphones plugged in, another device chosen, a
 *  monitor's speakers gone to sleep): the capture and the playback then open the new one. */
class DeviceWatch : public IMMNotificationClient {
 public:
  std::atomic<bool> changed{false};
  // (lives as long as its owner, which unregisters it first: no counting)
  ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
  ULONG STDMETHODCALLTYPE Release() override { return 1; }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IMMNotificationClient)) {
      *out = static_cast<IMMNotificationClient*>(this);
      return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
  }
  HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
    if (flow == eRender && role == eConsole) changed = true;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

/** A silent stream of our own on the output that is listened to, only while somebody listens there. With something "playing"
 *  Windows gives the loopback packets all the time (else none while no program plays), so silence can be told from a
 *  loopback that does not work. And in the device's shortest period, where it has one (Windows 10+): all streams of a
 *  device follow the shortest one asked for, and the loopback gets what was mixed about every 3 ms instead of every 10. */
class Awake {
 public:
  Awake(IMMDevice* device, const WAVEFORMATEX* mix) {
    if (!shortest(device, mix) && !usual(device, mix)) return;
    if (FAILED(client_->GetBufferSize(&size_)) || FAILED(client_->GetService(IID_PPV_ARGS(&render_)))) {
      render_.Reset();
      return;
    }
    feed();
    if (FAILED(client_->Start())) render_.Reset();
  }
  ~Awake() {
    if (render_) client_->Stop();
  }
  bool running() const { return bool(render_); }
  /** (silence again for what was played) */
  void feed() {
    UINT32 left = 0;
    BYTE* data = nullptr;
    if (render_ && SUCCEEDED(client_->GetCurrentPadding(&left)) && left < size_ && SUCCEEDED(render_->GetBuffer(size_ - left, &data)))
      render_->ReleaseBuffer(size_ - left, AUDCLNT_BUFFERFLAGS_SILENT);
  }

 private:
  bool shortest(IMMDevice* device, const WAVEFORMATEX* mix) {
    ComPtr<IAudioClient3> c;
    UINT32 usual = 0, step = 0, least = 0, most = 0;
    return SUCCEEDED(device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, &c)) &&
           SUCCEEDED(c->GetSharedModeEnginePeriod(mix, &usual, &step, &least, &most)) && least && least < usual &&
           SUCCEEDED(c->InitializeSharedAudioStream(0, least, mix, nullptr)) && SUCCEEDED(c.As(&client_));
  }
  bool usual(IMMDevice* device, const WAVEFORMATEX* mix) {
    return SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client_)) &&
           SUCCEEDED(client_->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, mix, nullptr));
  }
  ComPtr<IAudioClient> client_;
  ComPtr<IAudioRenderClient> render_;
  UINT32 size_ = 0;
};

/** One output's loopback: what it plays, open and running. */
struct Loopback {
  ComPtr<IAudioClient> client;
  ComPtr<IAudioCaptureClient> reader;
  HANDLE event = nullptr; // none: Windows does not say when there is something

  Loopback() = default;
  Loopback(const Loopback&) = delete;
  Loopback& operator=(const Loopback&) = delete;
  ~Loopback() { close(); }
  void close() {
    if (client) client->Stop();
    reader.Reset();
    client.Reset();
    if (event) CloseHandle(event);
    event = nullptr;
  }

  Failure open(IMMDevice* device, const WAVEFORMATEX* mix, bool signalled) {
    close();
    HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
    if (FAILED(hr)) return failure("open", hr);
    // (100 ms of room: what is there is taken at every period, so it costs no delay – and under load nothing is lost)
    hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | (signalled ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0), 1000000, 0, mix, nullptr);
    if (FAILED(hr)) return failure("open", hr);
    if (signalled) {
      event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      hr = event ? client->SetEventHandle(event) : E_OUTOFMEMORY;
      if (FAILED(hr)) return failure("event", hr);
    }
    hr = client->GetService(IID_PPV_ARGS(&reader));
    if (FAILED(hr) || !reader) return failure("reader", FAILED(hr) ? hr : E_POINTER);
    hr = client->Start();
    return FAILED(hr) ? failure("start", hr) : Failure{};
  }
};

/** Uses the default output until told to quit – and when that one changes or goes away, or there was none yet (a monitor's
 *  speakers still asleep), the next one: there would be no more sound otherwise. `use` returns when another output became
 *  the default one (no failure), or with the step that did not work, and tells whether any sound went through before that;
 *  `say` is told of the failure, and whether it is tried again at once (an output that worked until a moment ago: there may
 *  be a next one, so nobody is told of a fault yet). */
template <class Use, class Say> void followDefault(std::atomic<bool>& quit, Use use, Say say) {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  ComPtr<IMMDeviceEnumerator> en;
  DeviceWatch watch;
  bool lost = false;
  while (!quit) {
    bool worked = false;
    watch.changed = false;
    Failure f;
    if (!en) {
      const HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en));
      if (FAILED(hr)) f = failure("service", hr);
      else en->RegisterEndpointNotificationCallback(&watch);
    }
    if (en) f = use(en.Get(), watch, worked);
    if (quit) break;
    const bool away = f.step == "gone" || f.step == "stalled", again = away && (worked || !lost);
    lost = away;
    if (f) say(f, again);
    for (int i = 0; i < (f && !again ? 50 : 3) && !quit && !(i > 2 && watch.changed); i++) Sleep(10);
  }
  if (en) en->UnregisterEndpointNotificationCallback(&watch);
  en.Reset();
  CoUninitialize();
}

}  // namespace

/* ------------------------------------------------ the sharer: loopback → FLAC (lossless) */

struct AudioCapture::Impl {
  Packet packet;
  OpusPacket opus;
  std::function<int()> wanted;
  Told told;
  int opusKbps = 256;
  std::thread thread;
  std::atomic<bool> quit{false};
  mutable std::mutex mu;
  Info info; // (under mu)
  sound::Peak peak;

  template <class Fn> void note(Fn fn) {
    std::lock_guard<std::mutex> l(mu);
    fn(info);
  }
  void say(const Source& now) {
    {
      std::lock_guard<std::mutex> l(mu);
      if (info.source == now) return;
      info.source = now;
      if (now.state != Source::State::On && now.state != Source::State::Silent) info.layout.clear();
    }
    if (told) told(now);
  }

  void run() {
    followDefault(quit, [this](IMMDeviceEnumerator* en, DeviceWatch& watch, bool& worked) { return listen(en, watch, worked); },
                  [this](const Failure& f, bool again) { say(again ? Source::of(Source::State::Starting) : Source::failed(f)); });
  }

  /** The default output's sound: returns when stopped or another output is the default one now (no failure), or with the
   *  step that did not work. */
  Failure listen(IMMDeviceEnumerator* en, DeviceWatch& watch, bool& worked) {
    ComPtr<IMMDevice> device;
    HRESULT hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (FAILED(hr)) return failure("output", hr);
    WAVEFORMATEX* mix = nullptr;
    {
      ComPtr<IAudioClient> client;
      hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
      if (SUCCEEDED(hr)) hr = client->GetMixFormat(&mix);
      if (FAILED(hr) || !mix) return failure("open", FAILED(hr) ? hr : E_POINTER);
    }
    const Failure f = take(en, watch, device.Get(), mix, worked);
    CoTaskMemFree(mix);
    return f;
  }

  Failure take(IMMDeviceEnumerator* en, DeviceWatch& watch, IMMDevice* device, const WAVEFORMATEX* mix, bool& worked) {
    const int channels = mix->nChannels, deviceRate = int(mix->nSamplesPerSec), bits = mix->wBitsPerSample;
    const auto* ext = mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix->cbSize >= 22
                          ? reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mix) : nullptr;
    const bool ieee = mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || (ext && ext->SubFormat == kFloatFormat);
    const bool integer = mix->wFormatTag == WAVE_FORMAT_PCM || (ext && ext->SubFormat == kPcmFormat);
    const int valid = ext ? ext->Samples.wValidBitsPerSample : bits;
    if (channels < 1 || channels > 8 || !supportedAudioRate(deviceRate) || mix->nBlockAlign != channels * (bits / 8) ||
        !((ieee && bits == 32) || (integer && (bits == 16 || bits == 24 || bits == 32) && valid > 0 && valid <= 24 && valid <= bits)))
      return {"format", std::to_string(deviceRate) + " Hz, " + std::to_string(channels) + " csatorna, " + std::to_string(bits) + " bit"};

    // with Windows' signal for every packet; where that way does not work (Windows 10 before 1703 gives a loopback no
    // signal at all), looked at every few ms
    Loopback stream;
    bool signals = true;
    Failure f = stream.open(device, mix, true);
    if (f && another(f)) {
      signals = false;
      f = stream.open(device, mix, false);
    }
    if (f) return f;

    // lossless: FLAC, our own encoder – a channel pair at a time, 1.25 ms frames
    FlacSender flac(channels, deviceRate);
    // gaming sessions' viewers: Opus (stereo, 2.5 ms; resampled to 48 kHz when the device is not) – made only
    // while one of them is connected, and started afresh when it was not (no stale "previous frame")
    OpusSender opusTx(channels, 120, opusKbps, deviceRate);
    bool flacOn = false, opusOn = false;
    DWORD task = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    const std::wstring own = idOf(device);
    note([&](Info& i) {
      i.layout = std::to_string(deviceRate) + " Hz, " + std::to_string(channels) + " csatorna";
      i.output = nameOf(device);
      i.other.clear();
      i.polled = !signals;
      i.opened++;
    });
    std::unique_ptr<Awake> awake; // (only while a viewer listens: it keeps the computer awake)
    std::vector<float> pending;
    UINT64 nextPosition = 0;
    // The time of pending[0], on Windows' own clock (µs since the computer was started – as a Mac's sharer tells it):
    // counted on from the packet the stream began with, not added up packet by packet, which would round it away. (Up to
    // 2.2.155 it was the time since 1970, and the viewers of those versions threw all of it away: see AudioRing.)
    double startUs = -1;
    uint64_t counted = 0; // frames since then
    // (what was said stays – starting, or stuck a moment ago – until something comes, or nothing has to)
    const bool stuck = info.source.why.step == "stalled";
    double lastAt = sound::nowMs(), audibleAt = 0, quietFrom = lastAt, lookedAt = 0;
    int unsaid = 0; // packets that were there without a signal, one after the other
    while (!quit && !watch.changed && !f) {
      if (wanted && !wanted()) awake.reset();
      else if (awake) awake->feed();
      else awake.reset(new Awake(device, mix)), lastAt = sound::nowMs();
      bool said = false, any = false;
      if (signals) said = WaitForSingleObject(stream.event, 50) == WAIT_OBJECT_0;
      else Sleep(3);
      while (!quit) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        UINT64 qpcPos = 0, position = 0;
        const HRESULT got = stream.reader->GetBuffer(&data, &frames, &flags, &position, &qpcPos);
        if (got == AUDCLNT_S_BUFFER_EMPTY) break; // (nothing plays: the next sound starts a fresh timeline)
        if (FAILED(got)) { // the device went away (unplugged, gone to sleep): the default one again
          f = failure("reader", got);
          break;
        }
        any = worked = true;
        if (startUs < 0 || position != nextPosition || (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)) {
          pending.clear();
          flac = FlacSender(channels, deviceRate);
          opusTx.reset();
          LARGE_INTEGER now, second;
          QueryPerformanceCounter(&now);
          QueryPerformanceFrequency(&second);
          const double nowUs = double(now.QuadPart) / double(second.QuadPart) * 1e6, taken = double(qpcPos) / 10;
          // (no time – the driver says so – or one it cannot have: now; a wrong one put the sound
          // seconds behind, where the viewers dropped it)
          startUs = !(flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) && taken <= nowUs && nowUs - taken < 1e6 ? taken : nowUs;
          counted = 0;
        }
        const bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
        nextPosition = position + frames;
        float top = 0;
        for (size_t i = 0; i < frames; ++i)
          for (int c = 0; c < channels; ++c) {
            const float x = silent ? 0 : sampleAt(data, mix, i, c);
            top = std::max(top, std::abs(x));
            pending.push_back(x);
          }
        stream.reader->ReleaseBuffer(frames);
        const double now = sound::nowMs();
        if (top >= sound::kAudible) audibleAt = now;
        uint64_t made = 0;
        size_t at = 0;
        for (; pending.size() - at >= size_t(kFrame * channels); at += size_t(kFrame * channels), counted += kFrame) {
          const double ts = startUs + double(counted) * 1e6 / deviceRate;
          const int want = wanted ? wanted() : kAudioFlac;
          if ((want & kAudioFlac) && !flacOn) flac = FlacSender(channels, deviceRate);
          if ((want & kAudioOpus) && !opusOn) opusTx.reset();
          flacOn = (want & kAudioFlac) != 0;
          opusOn = (want & kAudioOpus) != 0 && opus && opusTx.ok();
          if (flacOn) flac.send(&pending[at], kFrame, [&](int pair, const uint8_t* d, size_t n) { packet(pair, channels, d, n, ts), ++made; });
          if (opusOn) opusTx.send(&pending[at], kFrame, ts, [&](const uint8_t* d, size_t n, double t) { opus(d, n, t), ++made; });
        }
        pending.erase(pending.begin(), pending.begin() + long(at));
        note([&](Info& i) {
          peak.add(top, now);
          i.blocks++;
          i.silent += top < sound::kAudible;
          i.takenAt = now;
          i.packets += made;
          if (made) i.madeAt = now;
        });
      }
      if (f) break;
      const double now = sound::nowMs();
      if (any) {
        lastAt = now;
        unsaid = said ? 0 : unsaid + 1;
        if (signals && unsaid >= 2) {
          signals = false; // (there is something, and Windows does not say so)
          note([](Info& i) { i.polled = true; });
        }
      } else if (awake && awake->running() && now - lastAt > kStuckMs) {
        f = {"stalled", ""};
        break;
      }
      // what is said of it: heard – or silent, and then whether a program plays somewhere else
      if (audibleAt > 0 && now - audibleAt <= sound::kQuietMs) {
        if (info.source.state != Source::State::On) note([](Info& i) { i.other.clear(); });
        say(Source::of(Source::State::On));
        quietFrom = now;
      } else if (now - quietFrom >= kLookMs / 2 && now - lookedAt >= kLookMs && (worked || (!awake && !stuck))) {
        lookedAt = now;
        const std::string other = playingElsewhere(en, own);
        note([&](Info& i) { i.other = other; });
        Source s = Source::of(Source::State::Silent);
        s.elsewhere = !other.empty();
        say(s);
      }
    }
    awake.reset();
    stream.close();
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    return f;
  }
};

AudioCapture::AudioCapture(Packet packet, OpusPacket opus, std::function<int()> wanted, int opusKbps, Told told) : impl_(new Impl) {
  impl_->packet = std::move(packet);
  impl_->opus = std::move(opus);
  impl_->wanted = std::move(wanted);
  impl_->opusKbps = opusKbps;
  impl_->told = std::move(told);
}
AudioCapture::~AudioCapture() { stop(); }

void AudioCapture::start() {
  stop();
  impl_->quit = false;
  impl_->say(Source::of(Source::State::Starting));
  impl_->thread = std::thread([this] { impl_->run(); });
}

void AudioCapture::stop() {
  impl_->quit = true;
  if (impl_->thread.joinable()) impl_->thread.join();
}

AudioCapture::Info AudioCapture::info() const {
  std::lock_guard<std::mutex> l(impl_->mu);
  Info i = impl_->info;
  i.level = impl_->peak.value(sound::nowMs());
  return i;
}

/* ------------------------------------------------ the viewer: FLAC → ring (audio_ring.cpp) → speakers */

namespace {

/** One output, open for what the viewer hears. */
struct Speaker {
  ComPtr<IAudioClient> client;
  ComPtr<IAudioRenderClient> writer;
  HANDLE event = nullptr; // none: Windows does not say when there is room
  int rate = 0, channels = 0;
  UINT32 size = 0, queued = 0; // the stream's room, and how much of it is kept filled

  Speaker() = default;
  Speaker(const Speaker&) = delete;
  Speaker& operator=(const Speaker&) = delete;
  ~Speaker() { close(); }
  void close() {
    if (client) client->Stop();
    writer.Reset();
    client.Reset();
    if (event) CloseHandle(event);
    event = nullptr;
  }

  Failure open(IMMDevice* device, const WAVEFORMATEX* mix, bool signalled) {
    close();
    // in the format Windows mixes in: float, at any rate and on any number of speakers. One we have no sound for (faster
    // than 192 kHz, a driver's own): stereo at 48 kHz, which Windows converts
    WAVEFORMATEX plain = {};
    const bool own = isFloat(mix) && mix->nChannels >= 1 && mix->nChannels <= 32 && supportedAudioRate(int(mix->nSamplesPerSec));
    if (!own) {
      plain.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
      plain.nChannels = 2;
      plain.nSamplesPerSec = 48000;
      plain.wBitsPerSample = 32;
      plain.nBlockAlign = 8;
      plain.nAvgBytesPerSec = 48000 * 8;
      mix = &plain;
    }
    rate = int(mix->nSamplesPerSec);
    channels = mix->nChannels;
    const DWORD flags = (signalled ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0) | (own ? 0 : kConvert);
    // The engine's shortest period where the device has one (Windows 10+: often 2.7–3 ms instead of 10): the sound comes
    // ~10 ms sooner. Only in the engine's own format; otherwise the usual way.
    ComPtr<IAudioClient3> fast;
    UINT32 usual = 0, step = 0, least = 0, most = 0, period = UINT32(rate / 100);
    if (own && signalled && SUCCEEDED(device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, &fast)) &&
        SUCCEEDED(fast->GetSharedModeEnginePeriod(mix, &usual, &step, &least, &most)) && least && least < usual &&
        SUCCEEDED(fast->InitializeSharedAudioStream(flags, least, mix, nullptr)) && SUCCEEDED(fast.As(&client))) {
      queued = std::max<UINT32>(2 * least, UINT32(rate / 250)); // (two short periods, one usual one below)
    } else {
      HRESULT hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
      if (FAILED(hr)) return failure("open", hr);
      hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, signalled ? 100000 : 300000, 0, mix, nullptr);
      if (FAILED(hr)) return failure("open", hr);
      REFERENCE_TIME each = 0; // (100 ns; a device's usual period is 10 ms, but it says so itself)
      if (SUCCEEDED(client->GetDevicePeriod(&each, nullptr)) && each > 0) period = UINT32((each * rate + 9999999) / 10000000);
      queued = signalled ? period : 2 * period;
    }
    HRESULT hr = S_OK;
    if (signalled) {
      event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      hr = event ? client->SetEventHandle(event) : E_OUTOFMEMORY;
      if (FAILED(hr)) return failure("event", hr);
    }
    hr = client->GetService(IID_PPV_ARGS(&writer));
    if (FAILED(hr) || !writer) return failure("writer", FAILED(hr) ? hr : E_POINTER);
    hr = client->GetBufferSize(&size);
    if (FAILED(hr) || !size) return failure("writer", FAILED(hr) ? hr : E_FAIL);
    hr = client->Start();
    return FAILED(hr) ? failure("start", hr) : Failure{};
  }

 private:
  static constexpr DWORD kConvert = 0x80000000u | 0x08000000u; // AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM, …_SRC_DEFAULT_QUALITY
  static bool isFloat(const WAVEFORMATEX* f) {
    return f->wBitsPerSample == 32 && (f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
           (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= 22 && reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f)->SubFormat == kFloatFormat));
  }
};

/** The computer's own volume, for everything on this output and for this program (Windows' mixer): only looked at. */
class OwnVolume {
 public:
  OwnVolume(IMMDevice* device, IAudioClient* client) {
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, &all_))) all_.Reset();
    if (FAILED(client->GetService(IID_PPV_ARGS(&ours_)))) ours_.Reset();
  }
  bool silent() const {
    BOOL off = FALSE;
    float level = 1;
    if (all_ && ((SUCCEEDED(all_->GetMute(&off)) && off) || (SUCCEEDED(all_->GetMasterVolumeLevelScalar(&level)) && level <= 0))) return true;
    return ours_ && ((SUCCEEDED(ours_->GetMute(&off)) && off) || (SUCCEEDED(ours_->GetMasterVolume(&level)) && level <= 0));
  }

 private:
  ComPtr<IAudioEndpointVolume> all_;
  ComPtr<ISimpleAudioVolume> ours_;
};

}  // namespace

struct AudioPlayer::Impl {
  AudioRing ring;
  std::thread thread;
  std::atomic<bool> quit{false};
  mutable std::mutex mu;
  sound::Output out; // (under mu)

  void run() {
    followDefault(quit, [this](IMMDeviceEnumerator* en, DeviceWatch& watch, bool& worked) { return play(en, watch, worked); },
                  [this](const Failure& f, bool again) {
                    std::lock_guard<std::mutex> l(mu);
                    out.open = false;
                    out.why = again ? Failure{} : f;
                  });
  }

  /** Plays on the default output: returns when stopped or another one is the default now (no failure), or with the step
   *  that did not work. */
  Failure play(IMMDeviceEnumerator* en, DeviceWatch& watch, bool& worked) {
    ComPtr<IMMDevice> device;
    HRESULT hr = en->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (FAILED(hr)) return failure("output", hr);
    WAVEFORMATEX* mix = nullptr;
    {
      ComPtr<IAudioClient> client;
      hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client);
      if (SUCCEEDED(hr)) hr = client->GetMixFormat(&mix);
      if (FAILED(hr) || !mix) return failure("open", FAILED(hr) ? hr : E_POINTER);
    }
    Speaker speaker;
    Failure f = speaker.open(device.Get(), mix, true);
    if (f && another(f)) f = speaker.open(device.Get(), mix, false);
    CoTaskMemFree(mix);
    if (f) return f;

    DWORD task = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    const OwnVolume own(device.Get(), speaker.client.Get());
    {
      std::lock_guard<std::mutex> l(mu);
      out.open = true;
      out.why = {};
      out.rate = speaker.rate;
      out.channels = speaker.channels;
      out.opened++;
      out.muted = own.silent();
    }
    bool signals = speaker.event != nullptr;
    double wroteAt = sound::nowMs(), lookedAt = wroteAt;
    bool filled = false;
    int unsaid = 0; // there was room without a signal, one time after the other
    while (!quit && !watch.changed) {
      bool said = false;
      if (signals) said = WaitForSingleObject(speaker.event, 50) == WAIT_OBJECT_0;
      else Sleep(3);
      UINT32 left = 0;
      if (FAILED(hr = speaker.client->GetCurrentPadding(&left))) { // the device went away
        f = failure("writer", hr);
        break;
      }
      // the device's own buffer is kept short (what waits there is late)
      const UINT32 want = left < speaker.queued && left < speaker.size ? std::min(speaker.size, speaker.queued) - left : 0;
      const double now = sound::nowMs();
      if (want) {
        BYTE* data = nullptr;
        if (FAILED(hr = speaker.writer->GetBuffer(want, &data))) {
          f = failure("writer", hr);
          break;
        }
        ring.pull(reinterpret_cast<float*>(data), speaker.channels, int(want), speaker.rate);
        speaker.writer->ReleaseBuffer(want, 0);
        worked = filled; // (there is room again: it took what it got)
        filled = true;
        wroteAt = now;
        unsaid = said ? 0 : unsaid + 1;
        if (signals && unsaid >= 2) {
          signals = false;
          speaker.queued = std::max(speaker.queued, UINT32(speaker.rate / 50));
        }
      } else if (now - wroteAt > kStuckMs) { // (it plays nothing of what it has)
        f = {"stalled", ""};
        break;
      }
      if (now - lookedAt >= kLookMs) {
        lookedAt = now;
        const bool silent = own.silent();
        std::lock_guard<std::mutex> l(mu);
        out.muted = silent;
      }
    }
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    return f;
  }
};

AudioPlayer::AudioPlayer() : impl_(new Impl) {
  impl_->thread = std::thread([this] { impl_->run(); });
}

AudioPlayer::~AudioPlayer() {
  impl_->quit = true;
  if (impl_->thread.joinable()) impl_->thread.join();
}

void AudioPlayer::push(int sub, const uint8_t* data, size_t n, double tsUs) { impl_->ring.push(sub, data, n, tsUs); }

std::string AudioPlayer::status() const { return impl_->ring.status(); }

sound::Flow AudioPlayer::flow() const { return impl_->ring.flow(); }

sound::Output AudioPlayer::output() const {
  std::lock_guard<std::mutex> l(impl_->mu);
  return impl_->out;
}

void AudioPlayer::setVolume(float volume) { impl_->ring.setVolume(volume); }

void AudioPlayer::setSpatial(bool on) { impl_->ring.setSpatial(on); }

void AudioPlayer::reset() { impl_->ring.reset(); }

}  // namespace ss
