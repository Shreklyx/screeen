#include "wake.h"

#include <algorithm>
#include <cstring>

#include "net.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace ss::wake {

namespace {
uint32_t maskOf(int prefix) { return prefix <= 0 ? 0 : prefix >= 32 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> prefix); }
bool parse(const std::string& s, uint32_t& v) {
  in_addr a;
  if (inet_pton(AF_INET, s.c_str(), &a) != 1) return false;
  v = ntohl(a.s_addr);
  return true;
}
std::string text(uint32_t v) {
  in_addr a;
  a.s_addr = htonl(v);
  char ip[INET_ADDRSTRLEN] = "";
  inet_ntop(AF_INET, &a, ip, sizeof ip);
  return ip;
}
}  // namespace

std::string Net::name() const {
  uint32_t v;
  return prefix < 1 || prefix > 32 || !parse(address, v) ? "" : text(v & maskOf(prefix)) + "/" + std::to_string(prefix);
}

std::vector<Net> own() {
  std::vector<Net> out;
#ifdef _WIN32
  netInit();
  const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
  ULONG size = 16 * 1024;
  std::vector<uint8_t> buf;
  ULONG error = ERROR_BUFFER_OVERFLOW;
  for (int i = 0; i < 3 && error == ERROR_BUFFER_OVERFLOW; ++i) {
    buf.resize(size);
    error = GetAdaptersAddresses(AF_INET, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
  }
  if (error != NO_ERROR) return out;
  for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a; a = a->Next) {
    if (a->OperStatus != IfOperStatusUp || (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211)) continue;
    for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
      auto* sin = reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr);
      if (sin->sin_family == AF_INET && u->OnLinkPrefixLength < 32) out.push_back({text(ntohl(sin->sin_addr.s_addr)), int(u->OnLinkPrefixLength)});
    }
  }
#else
  ifaddrs* list = nullptr;
  if (getifaddrs(&list) != 0) return out;
  for (ifaddrs* a = list; a; a = a->ifa_next) {
    if (!a->ifa_addr || !a->ifa_netmask || a->ifa_addr->sa_family != AF_INET) continue;
    if (!(a->ifa_flags & IFF_UP) || !(a->ifa_flags & IFF_BROADCAST) || (a->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT))) continue;
    uint32_t mask = ntohl(reinterpret_cast<sockaddr_in*>(a->ifa_netmask)->sin_addr.s_addr);
    int prefix = 0;
    while (mask & 0x80000000u) mask <<= 1, ++prefix;
    if (prefix > 0 && prefix < 32) out.push_back({text(ntohl(reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr)), prefix});
  }
  freeifaddrs(list);
#endif
  return out;
}

bool address(const std::string& s, uint8_t mac[6]) {
  if (s.size() != 17) return false;
  auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
  uint8_t any = 0;
  for (size_t i = 0; i < 6; ++i) {
    const int a = digit(s[i * 3]), b = digit(s[i * 3 + 1]);
    if (a < 0 || b < 0 || (i < 5 && s[i * 3 + 2] != ':' && s[i * 3 + 2] != '-')) return false;
    any |= mac[i] = uint8_t(a << 4 | b);
  }
  return any && !(mac[0] & 1); // (nobody's; a group's)
}

std::vector<uint8_t> packet(const uint8_t mac[6]) {
  std::vector<uint8_t> p(6, 0xFF);
  for (int i = 0; i < 16; ++i) p.insert(p.end(), mac, mac + 6);
  return p;
}

bool send(const Net& net, const uint8_t mac[6], uint16_t port) {
  uint32_t from;
  if (net.prefix < 1 || net.prefix > 32 || !parse(net.address, from)) return false;
  netInit();
  const auto s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
  if (s == INVALID_SOCKET) return false;
#else
  if (s < 0) return false;
#endif
  const int yes = 1;
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&yes), sizeof yes);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(from);
  int gone = 0;
  if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) { // (out where that address is, whatever else there is)
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(from | ~maskOf(net.prefix));
    const std::vector<uint8_t> p = packet(mac);
    for (int i = 0; i < 3; ++i) gone += sendto(s, reinterpret_cast<const char*>(p.data()), int(p.size()), 0, reinterpret_cast<sockaddr*>(&a), sizeof a) == int(p.size());
  }
#ifdef _WIN32
  closesocket(s);
#else
  ::close(s);
#endif
  return gone > 0;
}

}  // namespace ss::wake
