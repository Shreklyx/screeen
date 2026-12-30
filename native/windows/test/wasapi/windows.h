// As much of Windows as audio.cpp uses, for a test on another system: what the pretended computer has and does is told in
// play.h. A local simulation – that the real Windows does the same, only a real Windows shows.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

using BYTE = uint8_t;
using WORD = uint16_t;
using DWORD = uint32_t;
using UINT = unsigned;
using UINT32 = uint32_t;
using UINT64 = uint64_t;
using ULONG = uint32_t;
using BOOL = int;
using HRESULT = int32_t;
using HANDLE = void*;
using LPWSTR = wchar_t*;
using LPCWSTR = const wchar_t*;
using LPVOID = void*;
union LARGE_INTEGER {
  int64_t QuadPart;
};

struct GUID {
  uint32_t Data1;
  uint16_t Data2, Data3;
  uint8_t Data4[8];
};
inline bool operator==(const GUID& a, const GUID& b) { return !std::memcmp(&a, &b, sizeof a); }
inline bool operator!=(const GUID& a, const GUID& b) { return !(a == b); }
using IID = GUID;
using REFIID = const GUID&;
using REFCLSID = const GUID&;

#define STDMETHODCALLTYPE
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
#define FAILED(hr) ((HRESULT)(hr) < 0)
#define FALSE 0
#define TRUE 1
constexpr HRESULT ssFailure(uint32_t code) { return HRESULT(code); }
#define S_OK HRESULT(0)
#define S_FALSE HRESULT(1)
#define E_NOTIMPL ssFailure(0x80004001u)
#define E_NOINTERFACE ssFailure(0x80004002u)
#define E_POINTER ssFailure(0x80004003u)
#define E_FAIL ssFailure(0x80004005u)
#define E_ACCESSDENIED ssFailure(0x80070005u)
#define E_OUTOFMEMORY ssFailure(0x8007000Eu)
#define E_INVALIDARG ssFailure(0x80070057u)
#define E_NOTFOUND ssFailure(0x80070490u)

#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u

struct IUnknown {
  virtual HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) = 0;
  virtual ULONG STDMETHODCALLTYPE AddRef() = 0;
  virtual ULONG STDMETHODCALLTYPE Release() = 0;
};

GUID ssNextId(); // (a number of its own for every interface)
template <class T> const GUID& ssIdOf() {
  static const GUID id = ssNextId();
  return id;
}
template <class T> const GUID& ssIdOfPointer(T**) { return ssIdOf<T>(); }
#define __uuidof(T) ssIdOf<T>()
#define IID_PPV_ARGS(p) ssIdOfPointer(decltype(ssKind(p))(nullptr)), reinterpret_cast<void**>(ssKind(p))
template <class T> T** ssKind(T** p) { return p; }

#define COINIT_MULTITHREADED 0
#define CLSCTX_ALL 23
HRESULT CoInitializeEx(void*, DWORD);
void CoUninitialize();
HRESULT CoCreateInstance(REFCLSID what, IUnknown* outer, DWORD where, REFIID iid, void** out);
void* CoTaskMemAlloc(size_t n);
void CoTaskMemFree(void* p);

HANDLE CreateEventW(void*, BOOL manual, BOOL initial, LPCWSTR);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
BOOL CloseHandle(HANDLE h);
void Sleep(DWORD ms);
BOOL QueryPerformanceCounter(LARGE_INTEGER* t);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f);
