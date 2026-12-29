// zeylu-job.exe -- "program" arguments…
// Runs one program for the runner (devkit/runner/process.mjs) so that nothing it started outlives it. Its output is
// ours, its exit code becomes ours. Our input closing means "please stop": first as Ctrl+Break would ask, then by force.
#include <cstdio>

#include "win.h"

static const DWORD kPatience = 2000; // from the question to the force

static DWORD WINAPI watchInput(void* stop) {
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  char buffer[256];
  DWORD n = 0;
  while (ReadFile(in, buffer, sizeof buffer, &n, nullptr) && n) {}
  SetEvent(static_cast<HANDLE>(stop));
  return 0;
}

static BOOL WINAPI ignoreBreak(DWORD event) { return event == CTRL_BREAK_EVENT || event == CTRL_C_EVENT; }

int main() {
  // (a crash of a test is an exit code, never a window that waits for somebody)
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  std::wstring line = GetCommandLineW();
  const size_t at = line.find(L" -- ");
  if (at == std::wstring::npos || at + 4 >= line.size()) {
    std::fputs("Használat: zeylu-job.exe -- \"program\" paraméterek\n", stderr);
    return 2;
  }
  line.erase(0, at + 4);
  SetConsoleCtrlHandler(ignoreBreak, TRUE); // (what we ask the program reaches us too)
  Handle stop(CreateEventW(nullptr, TRUE, FALSE, nullptr)), none = nullDevice();
  // a group of its own in our (hidden) console: that is how it can be asked to stop
  Child child = startChild(line, nullptr, nullptr, none.h, GetStdHandle(STD_OUTPUT_HANDLE), GetStdHandle(STD_ERROR_HANDLE), CREATE_NEW_PROCESS_GROUP);
  if (!child.process) {
    const std::string why = "A program nem indítható el: " + narrow(errorText(child.error)) + "\n";
    std::fwrite(why.data(), 1, why.size(), stderr);
    return 127;
  }
  if (GetFileType(GetStdHandle(STD_INPUT_HANDLE)) == FILE_TYPE_PIPE) Handle(CreateThread(nullptr, 0, watchInput, stop.h, 0, nullptr));
  const HANDLE either[] = {child.process.h, stop.h};
  if (WaitForMultipleObjects(2, either, FALSE, INFINITE) != WAIT_OBJECT_0) {
    GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, child.pid);
    WaitForSingleObject(child.process.h, kPatience);
  }
  TerminateJobObject(child.job.h, 1); // (the program itself, if it would not listen, and whatever it left behind)
  WaitForSingleObject(child.process.h, 5000);
  DWORD code = 1;
  GetExitCodeProcess(child.process.h, &code);
  ExitProcess(code);
}
