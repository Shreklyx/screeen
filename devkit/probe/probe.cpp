// zeylu_probe: --json      who compiled it, for what, from which source; what it runs on
//              --selftest  a sum that has to be right
//              --text      Hungarian letters on the output, as UTF-8
#include <cstdio>
#include <cstring>
#include "probe_id.h"
#include "probe_sum.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/utsname.h>
#endif

#define TEXT_OF(x) #x
#define TEXT(x) TEXT_OF(x)

static const char* architecture() {
#if defined(_M_X64) || defined(__x86_64__)
  return "x64";
#elif defined(_M_ARM64) || defined(__aarch64__)
  return "arm64";
#elif defined(_M_IX86) || defined(__i386__)
  return "x86";
#else
  return "?";
#endif
}

static const char* compiler() {
#if defined(_MSC_VER)
  return "MSVC " TEXT(_MSC_FULL_VER);
#elif defined(__clang__)
  return "clang " __clang_version__;
#elif defined(__GNUC__)
  return "gcc " __VERSION__;
#else
  return "?";
#endif
}

static void system(char* out, size_t size) {
#ifdef _WIN32
  // (the version Windows really is: GetVersionEx answers what the manifest asks for)
  typedef LONG(WINAPI * Get)(OSVERSIONINFOW*);
  OSVERSIONINFOW v = {sizeof v};
  HMODULE nt = GetModuleHandleW(L"ntdll.dll");
  Get get = nt ? reinterpret_cast<Get>(reinterpret_cast<void*>(GetProcAddress(nt, "RtlGetVersion"))) : nullptr;
  if (get) get(&v);
  snprintf(out, size, "Windows %lu.%lu.%lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
#else
  utsname u;
  uname(&u);
  snprintf(out, size, "%s %s", u.sysname, u.release);
#endif
}

int main(int argc, char** argv) {
  const char* mode = argc > 1 ? argv[1] : "--json";
  if (!strcmp(mode, "--selftest")) {
    static const int known[][3] = {{2, 2, 4}, {20, 22, 42}, {-5, 5, 0}};
    for (const auto& k : known) {
      const int sum = probeSum(k[0], k[1]);
      if (sum == k[2]) continue;
      fprintf(stderr, "HIBA: probeSum(%d, %d) = %d, helyesen %d (probe_sum.h)\n", k[0], k[1], sum, k[2]);
      return 1;
    }
    puts("rendben: probeSum(2, 2) = 4");
    return 0;
  }
  if (!strcmp(mode, "--text")) {
    fputs("\xc3\xa1rv\xc3\xadzt\xc5\xb1r\xc5\x91 t\xc3\xbck\xc3\xb6rf\xc3\xbar\xc3\xb3g\xc3\xa9p\n", stdout);
    return 0;
  }
  char os[128];
  system(os, sizeof os);
  printf("{\"id\":\"%s\",\"source\":\"%s\",\"architecture\":\"%s\",\"compiler\":\"%s\",\"system\":\"%s\",\"bits\":%d}\n", ZEYLU_PROBE_ID, ZEYLU_SOURCE_ID, architecture(), compiler(), os, int(sizeof(void*) * 8));
  return 0;
}
