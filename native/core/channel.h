// Which Zeylu this is: the released one, or a test build (cmake -DSS_CHANNEL=teszt). To the computer a test build is
// another app – its own name, windows, settings, service and folders –, so the two can be there side by side. It does
// not look for updates: those are the released app's, and would take its place. And it never goes to the live server by
// itself: only where it was told to (SS_SERVER, or typed in), else to a server on this computer.
#pragma once

#include <string>

#ifdef SS_TEST_BUILD
#define SS_PICK(released, test) test
#else
#define SS_PICK(released, test) released
#endif

namespace ss {

constexpr bool kTestBuild = SS_PICK(false, true);

/** Where it goes when it was told nothing else. */
constexpr const char* kDefaultServer = SS_PICK("https://mozizas.hu", "http://127.0.0.1:8080");

/** Which source this program was made from, as the developer kit names it (its commit and a list of contents); "": not told. */
extern const char* const kSource;

/** A server as typed ("192.168.1.20:8080"), as an address: http:// in front when nothing is (a test server has no
 *  certificate), nothing after the port. "" when it is not one. */
std::string serverAddress(const std::string& typed);

}  // namespace ss
