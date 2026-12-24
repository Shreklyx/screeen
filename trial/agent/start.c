// The program launchd starts: the same bytes in every version of the app. It becomes the app's agent.
#include <libgen.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

__attribute__((used)) static const char forApp[] = FOR; // (each trial its own bytes, its builds the same ones)

int main(int argc, char** argv) {
  (void)argc;
  char own[PATH_MAX], real[PATH_MAX], app[PATH_MAX + 16];
  uint32_t n = sizeof own;
  if (_NSGetExecutablePath(own, &n) || !realpath(own, real)) return 1;
  snprintf(app, sizeof app, "%s/trial", dirname(real));
  execv(app, argv);
  return 1;
}
