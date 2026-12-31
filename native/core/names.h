// Screen Share native core – file names that come from another computer, or go to one: what may be a file's name there, the
// same one made to fit where it may not, and the next free one ("kép (2).jpg").
#pragma once

#include <cstdint>
#include <string>

namespace ss::names {

enum class System { Windows, Mac, Other };
constexpr System here() {
#ifdef _WIN32
  return System::Windows;
#elif defined(__APPLE__)
  return System::Mac;
#else
  return System::Other;
#endif
}
/** "windows", "mac", … as a computer says it of itself. */
System systemOf(const std::string& os);

bool utf8(const std::string& s);

/** One name, never a way to somewhere else: not empty, not "." or "..", no separator of any system's, no zero byte, valid
 *  UTF-8 and not longer than any file system takes. What comes from outside and is not this is refused as it is. */
bool single(const std::string& name);

/** Whether it can be a file's name on that system. */
bool fits(const std::string& name, System system);
/** The same name, as near as it can be there: "a:b?.txt" → "a_b_.txt", "NUL.txt" → "_NUL.txt", "x. " → "x_". */
std::string fitting(const std::string& name, System system);

/** The n-th name beside one that is taken: "kép.jpg" → "kép (2).jpg", "mentés.tar.gz" → "mentés (2).tar.gz". */
std::string another(const std::string& name, unsigned n);

/** Small letters, the accents stay ("KÉPEK" → "képek"): as Windows takes two names for the same. Latin letters; others as
 *  they are. */
std::string lowered(const std::string& s);

/** As one looks for a name: small letters, without accents ("Jelentés" → "jelentes"). Latin letters; others as they are. */
std::string folded(const std::string& s);

/** What a file is called until all of it is here and is what was sent: hidden, and known to be ours. */
std::string partial(const std::string& transfer, uint32_t index);
bool isPartial(const std::string& name);

}  // namespace ss::names
