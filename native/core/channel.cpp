#include "channel.h"

#include <algorithm>

namespace ss {

std::string serverAddress(const std::string& typed) {
  const char* const blank = " \t\r\n";
  const size_t from = typed.find_first_not_of(blank);
  if (from == std::string::npos) return "";
  std::string rest = typed.substr(from, typed.find_last_not_of(blank) - from + 1), scheme = "http://";
  for (const char* known : {"http://", "https://"}) {
    const std::string s = known;
    std::string start = rest.substr(0, s.size());
    std::transform(start.begin(), start.end(), start.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
    if (start != s) continue;
    scheme = s;
    rest.erase(0, s.size());
    break;
  }
  while (!rest.empty() && rest.back() == '/') rest.pop_back();
  // the host – a name, an IPv4 address, or an IPv6 one in brackets – and perhaps a port
  const bool six = !rest.empty() && rest[0] == '[';
  const size_t end = six ? rest.find(']') : rest.find(':');
  if (six && end == std::string::npos) return "";
  const std::string host = six ? rest.substr(1, end - 1) : rest.substr(0, end);
  const std::string port = six ? rest.substr(end + 1) : end == std::string::npos ? "" : rest.substr(end);
  auto all = [](const std::string& s, const char* others) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [&](char c) {
      return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || std::string(others).find(c) != std::string::npos;
    });
  };
  if (!all(host, six ? ":.%" : ".-")) return "";
  if (!port.empty()) {
    if (port[0] != ':' || port.size() < 2 || port.size() > 6 || !std::all_of(port.begin() + 1, port.end(), [](char c) { return c >= '0' && c <= '9'; })) return "";
    const int n = std::stoi(port.substr(1));
    if (n < 1 || n > 65535) return "";
  }
  return scheme + rest;
}

}  // namespace ss
