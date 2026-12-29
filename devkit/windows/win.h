// The few things of Windows both of our programs need.
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>

#include <string>
#include <utility>

struct Handle {
  HANDLE h = nullptr;
  Handle() = default;
  explicit Handle(HANDLE handle) : h(handle == INVALID_HANDLE_VALUE ? nullptr : handle) {}
  Handle(Handle&& other) noexcept : h(std::exchange(other.h, nullptr)) {}
  Handle& operator=(Handle&& other) noexcept { std::swap(h, other.h); return *this; }
  ~Handle() { close(); }
  void close() { if (h) CloseHandle(std::exchange(h, nullptr)); }
  explicit operator bool() const { return h != nullptr; }
};

inline std::wstring wide(const std::string& s) {
  std::wstring w(size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0)), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
  return w;
}
inline std::string narrow(const std::wstring& w) {
  std::string s(size_t(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr)), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
  return s;
}

/** What Windows says about an error, on one line. */
inline std::wstring errorText(DWORD code) {
  wchar_t* text = nullptr;
  const DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK, nullptr, code, 0, reinterpret_cast<wchar_t*>(&text), 0, nullptr);
  std::wstring out(text ? text : L"", n);
  LocalFree(text);
  while (!out.empty() && (out.back() == L' ' || out.back() == L'.')) out.pop_back();
  return (out.empty() ? L"" : out + L" ") + L"(" + std::to_wstring(code) + L")";
}

/** Everything a program starts belongs to it, and ends with it – at the latest when this handle closes. */
inline Handle endsTogether(DWORD uiLimits = 0) {
  Handle job(CreateJobObjectW(nullptr, nullptr));
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
  if (job && !SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof limits)) job.close();
  if (job && uiLimits) {
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui{uiLimits};
    if (!SetInformationJobObject(job.h, JobObjectBasicUIRestrictions, &ui, sizeof ui)) job.close();
  }
  return job;
}

struct Child {
  Handle process, job;
  DWORD pid = 0, error = 0; // (error: why it did not start)
};

/** Starts a command line in a job of its own, with these three streams and nothing else of ours. */
inline Child startChild(std::wstring line, const wchar_t* program, const wchar_t* cwd, HANDLE in, HANDLE out, HANDLE err, DWORD flags, void* environment = nullptr, DWORD uiLimits = 0) {
  Child c;
  c.job = endsTogether(uiLimits);
  if (!c.job) { c.error = GetLastError(); return c; }
  HANDLE streams[3]; // (each once: the list takes no handle twice)
  SIZE_T count = 0;
  for (HANDLE h : {in, out, err}) {
    SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    bool known = false;
    for (SIZE_T i = 0; i < count; i++) known = known || streams[i] == h;
    if (!known) streams[count++] = h;
  }
  SIZE_T size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
  std::string room(size, '\0');
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof si;
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = in;
  si.StartupInfo.hStdOutput = out;
  si.StartupInfo.hStdError = err;
  si.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(room.data());
  PROCESS_INFORMATION pi{};
  if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size) ||
      !UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, streams, count * sizeof(HANDLE), nullptr, nullptr) ||
      !CreateProcessW(program, line.data(), nullptr, nullptr, TRUE, flags | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT | (environment ? CREATE_UNICODE_ENVIRONMENT : 0), environment, cwd, &si.StartupInfo, &pi)) {
    c.error = GetLastError();
    return c;
  }
  Handle thread(pi.hThread);
  c.process = Handle(pi.hProcess);
  c.pid = pi.dwProcessId;
  // (it runs only once it is in the job: what it starts cannot slip out)
  if (!AssignProcessToJobObject(c.job.h, pi.hProcess)) {
    c.error = GetLastError();
    TerminateProcess(pi.hProcess, 1);
    c.process.close();
    return c;
  }
  ResumeThread(pi.hThread);
  return c;
}

inline Handle nullDevice() {
  SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
  return Handle(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));
}
