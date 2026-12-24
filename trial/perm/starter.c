// What launchd starts for "Állandó elérés" (Contents/Resources/Zeylu in the app): it becomes the app's own program, with
// the arguments of the login item (--agent).
//
// Why not the app itself: with no Apple team in its signature macOS ties a login item to the code hash of the program
// it starts, and keeps the first one it ever saw under the item's name. Another one is killed as it starts ("Launch
// Constraint Violation") – so every update of the app stopped its agent. This program is the same in every version,
// and the rule holds for what launchd starts, not for what that goes on to.
//
// So it is NOT compiled with the app: the built and signed file "Zeylu" beside this one goes into every version as it is.
// Another compiler makes other bytes, and other bytes are another hash. Signing it anew does so too (what codesign
// writes into its header differs from one macOS to the next): that is why it is among the resources, where signing the
// app only seals it. If it ever has to change, the login item needs another name too (kAgentPlist in main_mac.mm).
// Made with (Apple clang 21, macOS 27 SDK):
//   clang -Os -Wall -arch arm64 -mmacosx-version-min=13.0 starter.c -o Zeylu && strip Zeylu &&
//   codesign --force --sign - --identifier hu.mozizas.screenshare.always Zeylu
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

__attribute__((used)) static const char forApp[] = FOR; // (each trial its own bytes)

int main(int argc, char** argv) {
  (void)argc;
  char own[PATH_MAX], real[PATH_MAX], app[PATH_MAX + 32];
  uint32_t size = sizeof own;
  if (_NSGetExecutablePath(own, &size) || !realpath(own, real)) return 1;
  for (int up = 0; up < 2; up++) { // …/Contents/Resources/Zeylu -> …/Contents
    char* slash = strrchr(real, '/');
    if (!slash) return 1;
    *slash = 0;
  }
  snprintf(app, sizeof app, "%s/MacOS/Screen Share", real);
  execv(app, argv);
  perror(app); // (the app is being replaced just now: launchd tries again)
  return 1;
}
