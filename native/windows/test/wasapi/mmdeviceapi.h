// (stand-in: see windows.h here)
#pragma once
#include "windows.h"

enum EDataFlow { eRender, eCapture, eAll };
enum ERole { eConsole, eMultimedia, eCommunications };
#define DEVICE_STATE_ACTIVE 1
#define STGM_READ 0

struct PROPERTYKEY {
  GUID fmtid;
  DWORD pid;
};
enum { VT_EMPTY = 0, VT_LPWSTR = 31 };
struct PROPVARIANT {
  uint16_t vt;
  LPWSTR pwszVal;
};
inline void PropVariantInit(PROPVARIANT* v) { *v = {}; }
inline HRESULT PropVariantClear(PROPVARIANT* v) {
  if (v->vt == VT_LPWSTR) CoTaskMemFree(v->pwszVal);
  *v = {};
  return S_OK;
}
struct IPropertyStore : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetValue(const PROPERTYKEY& key, PROPVARIANT* out) = 0;
};

struct IMMNotificationClient : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR id, DWORD state) = 0;
  virtual HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR id) = 0;
  virtual HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR id) = 0;
  virtual HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR id) = 0;
  virtual HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR id, const PROPERTYKEY key) = 0;
};
struct IMMDevice : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE Activate(REFIID iid, DWORD where, PROPVARIANT* params, void** out) = 0;
  virtual HRESULT STDMETHODCALLTYPE OpenPropertyStore(DWORD access, IPropertyStore** out) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetId(LPWSTR* out) = 0;
};
struct IMMDeviceCollection : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetCount(UINT* n) = 0;
  virtual HRESULT STDMETHODCALLTYPE Item(UINT i, IMMDevice** out) = 0;
};
struct IMMDeviceEnumerator : IUnknown {
  virtual HRESULT STDMETHODCALLTYPE EnumAudioEndpoints(EDataFlow flow, DWORD states, IMMDeviceCollection** out) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetDefaultAudioEndpoint(EDataFlow flow, ERole role, IMMDevice** out) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetDevice(LPCWSTR id, IMMDevice** out) = 0;
  virtual HRESULT STDMETHODCALLTYPE RegisterEndpointNotificationCallback(IMMNotificationClient* to) = 0;
  virtual HRESULT STDMETHODCALLTYPE UnregisterEndpointNotificationCallback(IMMNotificationClient* to) = 0;
};
class MMDeviceEnumerator;
