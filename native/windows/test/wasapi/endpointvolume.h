// (stand-in: see windows.h here)
#pragma once
#include "windows.h"

struct IAudioMeterInformation : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetPeakValue(float* peak) = 0;
};
struct IAudioEndpointVolume : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetMasterVolumeLevelScalar(float* level) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetMute(BOOL* muted) = 0;
};
