// (stand-in: see windows.h here)
#pragma once
#include "windows.h"

using REFERENCE_TIME = int64_t;
#define WAVE_FORMAT_PCM 1
#define WAVE_FORMAT_IEEE_FLOAT 3
#define WAVE_FORMAT_EXTENSIBLE 0xFFFE
#pragma pack(push, 1)
struct WAVEFORMATEX {
  WORD wFormatTag, nChannels;
  DWORD nSamplesPerSec, nAvgBytesPerSec;
  WORD nBlockAlign, wBitsPerSample, cbSize;
};
struct WAVEFORMATEXTENSIBLE {
  WAVEFORMATEX Format;
  union {
    WORD wValidBitsPerSample, wSamplesPerBlock, wReserved;
  } Samples;
  DWORD dwChannelMask;
  GUID SubFormat;
};
#pragma pack(pop)

enum AUDCLNT_SHAREMODE { AUDCLNT_SHAREMODE_SHARED, AUDCLNT_SHAREMODE_EXCLUSIVE };
#define AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM 0x80000000u
#define AUDCLNT_STREAMFLAGS_LOOPBACK 0x00020000
#define AUDCLNT_STREAMFLAGS_EVENTCALLBACK 0x00040000
#define AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY 1
#define AUDCLNT_BUFFERFLAGS_SILENT 2
#define AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR 4
#define AUDCLNT_S_BUFFER_EMPTY HRESULT(0x08890001)
#define AUDCLNT_E_NOT_INITIALIZED ssFailure(0x88890001u)
#define AUDCLNT_E_ALREADY_INITIALIZED ssFailure(0x88890002u)
#define AUDCLNT_E_WRONG_ENDPOINT_TYPE ssFailure(0x88890003u)
#define AUDCLNT_E_DEVICE_INVALIDATED ssFailure(0x88890004u)
#define AUDCLNT_E_NOT_STOPPED ssFailure(0x88890005u)
#define AUDCLNT_E_BUFFER_TOO_LARGE ssFailure(0x88890006u)
#define AUDCLNT_E_OUT_OF_ORDER ssFailure(0x88890007u)
#define AUDCLNT_E_UNSUPPORTED_FORMAT ssFailure(0x88890008u)
#define AUDCLNT_E_DEVICE_IN_USE ssFailure(0x8889000Au)
#define AUDCLNT_E_BUFFER_OPERATION_PENDING ssFailure(0x8889000Bu)
#define AUDCLNT_E_ENDPOINT_CREATE_FAILED ssFailure(0x8889000Fu)
#define AUDCLNT_E_SERVICE_NOT_RUNNING ssFailure(0x88890010u)
#define AUDCLNT_E_EVENTHANDLE_NOT_SET ssFailure(0x88890014u)
#define AUDCLNT_E_RESOURCES_INVALIDATED ssFailure(0x88890026u)

struct IAudioClient : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE Initialize(AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME buffer, REFERENCE_TIME period, const WAVEFORMATEX* format, const GUID* session) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetBufferSize(UINT32* frames) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetCurrentPadding(UINT32* frames) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetMixFormat(WAVEFORMATEX** format) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetDevicePeriod(REFERENCE_TIME* usual, REFERENCE_TIME* least) = 0;
  virtual HRESULT STDMETHODCALLTYPE Start() = 0;
  virtual HRESULT STDMETHODCALLTYPE Stop() = 0;
  virtual HRESULT STDMETHODCALLTYPE SetEventHandle(HANDLE event) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetService(REFIID iid, void** out) = 0;
};
struct IAudioClient3 : IAudioClient {
  virtual HRESULT STDMETHODCALLTYPE GetSharedModeEnginePeriod(const WAVEFORMATEX* format, UINT32* usual, UINT32* step, UINT32* least, UINT32* most) = 0;
  virtual HRESULT STDMETHODCALLTYPE InitializeSharedAudioStream(DWORD flags, UINT32 period, const WAVEFORMATEX* format, const GUID* session) = 0;
};
struct IAudioCaptureClient : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetBuffer(BYTE** data, UINT32* frames, DWORD* flags, UINT64* position, UINT64* qpc) = 0;
  virtual HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 frames) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetNextPacketSize(UINT32* frames) = 0;
};
struct ISimpleAudioVolume : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetMasterVolume(float* level) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetMute(BOOL* muted) = 0;
};
struct IAudioRenderClient : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetBuffer(UINT32 frames, BYTE** data) = 0;
  virtual HRESULT STDMETHODCALLTYPE ReleaseBuffer(UINT32 frames, DWORD flags) = 0;
};
