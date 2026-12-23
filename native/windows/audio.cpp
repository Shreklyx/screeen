#include "audio.h"

#include <windows.h>
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include "engine.h"
#include "flac_sender.h"
#include "opus_audio.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <mutex>
#include <thread>
#include <vector>

#include "audio_ring.h"
#include "clock.h"

namespace ss {

using Microsoft::WRL::ComPtr;

namespace {

// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT (not linked in every toolchain)
const GUID kFloatFormat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

const GUID kPcmFormat = {0x00000001, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
const int kFrame = 60; // 1.25 ms a packet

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

/** Windows' sound engine in its shortest period while this is open (Windows 10+, where the device has one): it then
 *  hands the loopback what it mixed about every 3 ms instead of every 10. All streams of a device follow the
 *  shortest one asked for, so a silent one does it. */
class ShortPeriod {
 public:
  ShortPeriod(IMMDevice* device, const WAVEFORMATEX* mix) {
    UINT32 usual = 0, step = 0, least = 0, most = 0;
    if (FAILED(device->Activate(__uuidof(IAudioClient3), CLSCTX_ALL, nullptr, &client_)) ||
        FAILED(client_->GetSharedModeEnginePeriod(mix, &usual, &step, &least, &most)) || !least || least >= usual ||
        FAILED(client_->InitializeSharedAudioStream(0, least, mix, nullptr)) || FAILED(client_->GetBufferSize(&size_)) ||
        FAILED(client_->GetService(IID_PPV_ARGS(&render_)))) {
      render_.Reset();
      return;
    }
    feed();
    client_->Start();
  }
  ~ShortPeriod() {
    if (render_) client_->Stop();
  }
  /** (silence again for what was played) */
  void feed() {
    UINT32 left = 0;
    BYTE* data = nullptr;
    if (render_ && SUCCEEDED(client_->GetCurrentPadding(&left)) && left < size_ && SUCCEEDED(render_->GetBuffer(size_ - left, &data)))
      render_->ReleaseBuffer(size_ - left, AUDCLNT_BUFFERFLAGS_SILENT);
  }

 private:
  ComPtr<IAudioClient3> client_;
  ComPtr<IAudioRenderClient> render_;
  UINT32 size_ = 0;
};

}  // namespace

/* ------------------------------------------------ the sharer: loopback → FLAC (lossless) */

struct AudioCapture::Impl {
  Packet packet;
  OpusPacket opus;
  std::function<int()> wanted;
  int opusKbps = 256;
  std::thread thread;
  std::atomic<bool> quit{false};
  std::mutex statusMu;
  std::string layoutName; // while there is sound
  std::string error;      // why there is none
  std::atomic<bool> tried{false};

  void say(const std::string& layout, const std::string& why) {
    std::lock_guard<std::mutex> l(statusMu);
    layoutName = layout;
    error = why;
    tried = true;
  }

  void run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IMMDeviceEnumerator> en;
    DeviceWatch watch;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) en->RegisterEndpointNotificationCallback(&watch);
    // the default output's sound, until stopped – when that device changes or goes away, or there was none yet
    // (a monitor's speakers still asleep), the new one's: the viewers would hear nothing more otherwise
    while (!quit) {
      watch.changed = false;
      const std::string why = en ? loop(en.Get(), watch) : "no-device";
      if (!why.empty()) say("", why);
      for (int i = 0; i < (why.empty() ? 3 : 50) && !quit && !(i > 2 && watch.changed); i++) Sleep(10);
    }
    if (en) en->UnregisterEndpointNotificationCallback(&watch);
    CoUninitialize();
  }

  /** One device's sound: returns when stopped, when the default device changed or this one went
   *  away ("" – open the default one again), or with what failed. */
  std::string loop(IMMDeviceEnumerator* en, DeviceWatch& watch) {
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)))
      return "no-device";
    WAVEFORMATEX* mix = nullptr;
    if (FAILED(client->GetMixFormat(&mix))) return "no-format";
    const int channels = mix->nChannels;
    const auto* ext = mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE && mix->cbSize >= 22
                          ? reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(mix) : nullptr;
    const bool ieee = mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || (ext && ext->SubFormat == kFloatFormat);
    const bool integer = mix->wFormatTag == WAVE_FORMAT_PCM || (ext && ext->SubFormat == kPcmFormat);
    const int bits = mix->wBitsPerSample;
    const int valid = ext ? ext->Samples.wValidBitsPerSample : bits;
    if (channels < 1 || channels > 8 || !supportedAudioRate(int(mix->nSamplesPerSec)) ||
        mix->nBlockAlign != channels * (bits / 8) ||
        !((ieee && bits == 32) || (integer && (bits == 16 || bits == 24 || bits == 32) && valid > 0 && valid <= 24 && valid <= bits))) {
      CoTaskMemFree(mix);
      return "nem támogatott veszteségmentes hangformátum";
    }
    int deviceRate = int(mix->nSamplesPerSec);
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    // (100 ms of room: what is there is taken at every period, so it costs no delay – and under load nothing is lost)
    HRESULT hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 1000000, 0, mix, nullptr);
    if (FAILED(hr)) {
      CoTaskMemFree(mix);
      CloseHandle(event);
      return "loopback";
    }
    client->SetEventHandle(event);
    ComPtr<IAudioCaptureClient> capture;
    client->GetService(IID_PPV_ARGS(&capture));
    // lossless: FLAC, our own encoder – a channel pair at a time, 2.5 ms frames
    FlacSender flac(channels, deviceRate);
    // gaming sessions' viewers: Opus (stereo, 2.5 ms; resampled to 48 kHz when the device is not) – made only
    // while one of them is connected, and started afresh when it was not (no stale "previous frame")
    OpusSender opusTx(channels, 120, opusKbps, deviceRate);
    bool flacOn = false, opusOn = false;
    DWORD task = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    client->Start();
    say(std::to_string(deviceRate) + " Hz, " + std::to_string(channels) + " csatorna", "");
    std::unique_ptr<ShortPeriod> often; // (only while a viewer listens: it keeps the computer awake)
    std::vector<float> pending;
    UINT64 nextPosition = 0;
    double streamUs = -1;       // timestamp of pending[0]
    bool lost = false;
    while (!quit && !watch.changed && !lost) {
      if (wanted && !wanted()) often.reset();
      else if (!often) often.reset(new ShortPeriod(device.Get(), mix));
      else often->feed();
      if (WaitForSingleObject(event, 50) != WAIT_OBJECT_0) {
        // nothing plays: Windows sends no packets – the next sound starts a fresh timeline
        continue;
      }
      for (;;) {
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD flags = 0;
        UINT64 qpcPos = 0, position = 0;
        HRESULT got = capture->GetBuffer(&data, &frames, &flags, &position, &qpcPos);
        if (got == AUDCLNT_S_BUFFER_EMPTY) break;
        if (FAILED(got)) { // the device went away (unplugged, gone to sleep): the default one again
          lost = true;
          break;
        }
        if (streamUs < 0 || position != nextPosition || (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)) {
          pending.clear();
          flac = FlacSender(channels, deviceRate);
          opusTx.reset();
          // the timestamp: when this packet was captured (QPC, 100 ns) on the engine's clock
          LARGE_INTEGER now;
          QueryPerformanceCounter(&now);
          LARGE_INTEGER f;
          QueryPerformanceFrequency(&f);
          double ageMs = (double(now.QuadPart) / f.QuadPart * 1e7 - double(qpcPos)) / 1e4;
          // (no time – the driver says so – or one it cannot have: now; a wrong one put the sound
          // seconds behind, where the viewers dropped it)
          if ((flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) || !(ageMs >= 0 && ageMs < 1000)) ageMs = 0;
          streamUs = (nowMs() - ageMs) * 1000;
        }
        bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0;
        nextPosition = position + frames;
        for (size_t i = 0; i < frames; ++i)
          for (int c = 0; c < channels; ++c) pending.push_back(silent ? 0 : sampleAt(data, mix, i, c));
        capture->ReleaseBuffer(frames);
        while (pending.size() >= size_t(kFrame * channels)) {
          const int want = wanted ? wanted() : kAudioFlac;
          if ((want & kAudioFlac) && !flacOn) flac = FlacSender(channels, deviceRate);
          if ((want & kAudioOpus) && !opusOn) opusTx.reset();
          flacOn = (want & kAudioFlac) != 0;
          opusOn = (want & kAudioOpus) != 0 && opus && opusTx.ok();
          if (flacOn) flac.send(pending.data(), kFrame, [&](int pair, const uint8_t* d, size_t n) { packet(pair, channels, d, n, streamUs); });
          if (opusOn) opusTx.send(pending.data(), kFrame, streamUs, [&](const uint8_t* d, size_t n, double ts) { opus(d, n, ts); });
          pending.erase(pending.begin(), pending.begin() + kFrame * channels);
          streamUs += kFrame * 1e6 / deviceRate;
        }
      }
    }
    often.reset();
    client->Stop();
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    CoTaskMemFree(mix);
    CloseHandle(event);
    return "";
  }
};

AudioCapture::AudioCapture(Packet packet, OpusPacket opus, std::function<int()> wanted, int opusKbps) : impl_(new Impl) {
  impl_->packet = std::move(packet);
  impl_->opus = std::move(opus);
  impl_->wanted = std::move(wanted);
  impl_->opusKbps = opusKbps;
}
AudioCapture::~AudioCapture() { stop(); }

std::string AudioCapture::start() {
  stop();
  impl_->quit = false;
  impl_->tried = false;
  impl_->thread = std::thread([this] { impl_->run(); });
  for (int i = 0; i < 300 && !impl_->tried; i++) Sleep(10);
  return error();
}

void AudioCapture::stop() {
  impl_->quit = true;
  if (impl_->thread.joinable()) impl_->thread.join();
}

std::string AudioCapture::layout() const { std::lock_guard<std::mutex> l(impl_->statusMu); return impl_->layoutName; }
std::string AudioCapture::error() const { std::lock_guard<std::mutex> l(impl_->statusMu); return impl_->error; }

/* ------------------------------------------------ the viewer: FLAC → ring (audio_ring.cpp) → speakers */

struct AudioPlayer::Impl {
  AudioRing ring;
  std::thread thread;
  std::atomic<bool> quit{false};

  void run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IMMDeviceEnumerator> en;
    DeviceWatch watch;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en)))) en->RegisterEndpointNotificationCallback(&watch);
    while (!quit && en) {
      watch.changed = false;
      // returns when the device goes away or another becomes the default: that one then
      bool played = play(en.Get(), watch);
      if (!quit) Sleep(played && watch.changed ? 30 : 500);
    }
    if (en) en->UnregisterEndpointNotificationCallback(&watch);
    CoUninitialize();
  }

  bool play(IMMDeviceEnumerator* en, DeviceWatch& watch) {
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> client;
    if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)))
      return false;
    WAVEFORMATEX* mix = nullptr;
    if (FAILED(client->GetMixFormat(&mix))) return false;
    // The engine's shortest period where the device has one (Windows 10+: often 2.7–3 ms instead of
    // 10): the sound comes ~10 ms sooner. Only in the engine's own format (no conversion in this
    // mode) – float at 48 kHz, what most devices mix in; otherwise the usual way below.
    bool lowLatency = false;
    const int rate = int(mix->nSamplesPerSec);
    UINT32 period = UINT32(rate / 100);
    const int outs = mix->nChannels;
    bool isFloat = mix->wBitsPerSample == 32 &&
                   (mix->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || (mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                    mix->cbSize >= 22 && reinterpret_cast<WAVEFORMATEXTENSIBLE*>(mix)->SubFormat == kFloatFormat));
    if (!isFloat || outs < 1 || outs > 32 || !supportedAudioRate(rate)) {
      CoTaskMemFree(mix);
      return false;
    }
    ComPtr<IAudioClient3> c3;
    if (SUCCEEDED(client.As(&c3))) {
      UINT32 def = 0, fundamental = 0, minP = 0, maxP = 0;
      if (SUCCEEDED(c3->GetSharedModeEnginePeriod(mix, &def, &fundamental, &minP, &maxP)) && minP && minP < def) {
        if (SUCCEEDED(c3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, minP, mix, nullptr))) {
          lowLatency = true;
          period = minP;
        } else if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client))) { // (a fresh one for the usual way)
          CoTaskMemFree(mix);
          return false;
        }
      }
    }
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HRESULT hr = lowLatency ? S_OK : client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
                                                        100000, 0, mix, nullptr);
    CoTaskMemFree(mix);
    if (FAILED(hr)) {
      CloseHandle(event);
      return false;
    }
    client->SetEventHandle(event);
    ComPtr<IAudioRenderClient> render;
    client->GetService(IID_PPV_ARGS(&render));
    UINT32 bufferFrames = 0;
    client->GetBufferSize(&bufferFrames);
    REFERENCE_TIME usual = 0; // (100 ns; a device's usual period is 10 ms, but it says so itself)
    if (!lowLatency && SUCCEEDED(client->GetDevicePeriod(&usual, nullptr)) && usual > 0) period = UINT32((usual * rate + 9999999) / 10000000);
    DWORD task = 0;
    HANDLE mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    client->Start();
    while (!quit && !watch.changed) {
      if (WaitForSingleObject(event, 200) != WAIT_OBJECT_0) continue;
      UINT32 padding = 0;
      if (FAILED(client->GetCurrentPadding(&padding))) break; // the device went away
      // keep the device's own buffer short: one usual period (10 ms), or two short ones in the low-latency way
      UINT32 queued = lowLatency ? std::max<UINT32>(2 * period, UINT32(rate / 250)) : period;
      UINT32 want = std::min<UINT32>(bufferFrames - padding, padding < queued ? queued - padding : 0);
      if (!want) continue;
      BYTE* data = nullptr;
      if (FAILED(render->GetBuffer(want, &data))) break;
      ring.pull(reinterpret_cast<float*>(data), outs, int(want), rate);
      render->ReleaseBuffer(want, 0);
    }
    client->Stop();
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    CloseHandle(event);
    return true;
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

void AudioPlayer::setVolume(float volume) { impl_->ring.setVolume(volume); }

void AudioPlayer::setSpatial(bool on) { impl_->ring.setSpatial(on); }

void AudioPlayer::reset() { impl_->ring.reset(); }

}  // namespace ss
