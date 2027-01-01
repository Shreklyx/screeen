// Screen Share native core – waking a computer over the network: the „magic packet” (six bytes of 255, then the adapter's
// address sixteen times), to everybody on one of this computer's own IPv4 networks. Nothing answers it: that it went does not
// say that the other computer heard it, let alone that it woke.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ss::wake {

/** One of this computer's networks: its own address there, and how long the network's part of it is. */
struct Net {
  std::string address;
  int prefix = 0;
  std::string name() const; // "192.168.1.0/24" ("": it is none)
};
/** The ones where something can be said to everybody: up; not this computer itself, not a tunnel. */
std::vector<Net> own();

/** "A4:BB:6D:01:02:03" (or with -) as its six bytes; false: that is no adapter's address. */
bool address(const std::string& text, uint8_t mac[6]);
std::vector<uint8_t> packet(const uint8_t mac[6]);
/** Says it to everybody there, a few times (such a packet may get lost); false: the system did not let it go. */
bool send(const Net& net, const uint8_t mac[6], uint16_t port = 9);

}  // namespace ss::wake
