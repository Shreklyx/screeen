// The always-available host on Windows: a service (LocalSystem, started with Windows, restarted after a
// failure) that starts the app's agent (ScreenShare.exe --agent) in the signed-in user's session and keeps it
// running. The service itself captures nothing, takes no input and opens no port: the agent, running as that
// user, shares the screen in the account's room – only when the user turned "Állandó elérés" on.
//
// The service runs its own copy of the app from %ProgramFiles%\Screeen (writable only by administrators), never
// the per-user install: a LocalSystem service must not start what a user could replace.
#pragma once

#include <string>

namespace svc {

extern const wchar_t* const kName;      // the service's name ("ScreeenHost")
extern const wchar_t* const kStopEvent; // set by the service: its agents end (Global\ScreeenAgentStop)

enum class State { NotInstalled, Stopped, Starting, Running, Stopping, Unknown };

/** The service's state (any user may ask). */
State query();

/** The copy the service runs: %ProgramFiles%\Screeen\ScreeenHost.exe. */
std::wstring hostExe();

/** That copy's version, as in "2.2.143" (empty: there is none). An update of the app does not touch the copy – only
 *  an administrator may: it stays the earlier version until install() again. */
std::wstring hostVersion();
/** … and the source it was made from (a test build's version is always the same one). */
std::wstring hostSource();

/** --install-service (as an administrator): this exe copied to hostExe(), the service made (or updated) to start
 *  with Windows and to be restarted after a failure, then started. 0: done; else a Win32 error. */
int install();

/** --uninstall-service (as an administrator): stopped, removed, its copy deleted. 0: done (also: was not there). */
int uninstall();

/** The user turned it on (or signed in again): the service looks again now (any user may ask). */
bool kick();

/** --service: run by the service manager. */
int run();

/** This exe again, as an administrator (UAC asks the user), with that one argument; waits for it. Its exit code;
 *  ERROR_CANCELLED: the user said no. */
int elevated(const wchar_t* argument);

}  // namespace svc
