#include "server.h"
#include <algorithm>
#include <cstring>
#include <limits>
namespace sc {
void Relay::erase(uint32_t id) {
  auto it = sessions.find(id);
  if (it == sessions.end()) return;
  for (auto wire : it->second.tcp) if (wire) {
    sockets.erase(wire);
    wire->end();
  }
  sessions.erase(it);
}
Object Relay::create(const std::string& room, const std::string& viewer, int port) {
  remove(room,viewer);
  if (sessions.size() >= 500) {
    auto oldest = std::min_element(sessions.begin(),sessions.end(),[](auto& a, auto& b) {
      return a.second.created < b.second.created;
    });
    erase(oldest->first);
  }
  uint32_t id;
  do {
    auto rnd = randomBytes(4);
    id = ss::getU32(reinterpret_cast<const uint8_t*>(rnd.data()));
  } while (!id || sessions.contains(id));
  Session session{room,viewer,randomBytes(16)};
  auto secret = b64(session.secret);
  sessions.emplace(id,std::move(session));
  return {{"t","direct"},{"session",id},{"secret",secret},{"port",port}};
}
void Relay::remove(const std::string& room,const std::string& viewer) {
  for (auto it=sessions.begin(); it!=sessions.end();) {
    auto current = it++;
    if (current->second.room == room && (viewer.empty() || current->second.viewer == viewer)) erase(current->first);
  }
}
void Relay::sweep(Time now) {
  for (auto it=sessions.begin(); it!=sessions.end();) {
    auto current = it++;
    if (now-current->second.created >= 24h) erase(current->first);
  }
}
bool Relay::login(Wire& w,const Object& m) {
  auto value = field(m,"session").if_int64();
  auto role = field(m,"role").if_int64();
  if (!value || *value<=0 || *value>UINT32_MAX || !role || (*role!=1 && *role!=2)) return false;
  auto it = sessions.find(uint32_t(*value));
  if (it == sessions.end() || !field(m,"nonce").is_string()) return false;
  auto& session = it->second;
  auto signedText = "tcp:"+std::to_string(*value)+":"+std::to_string(*role)+":"+str(m,"nonce");
  if (!equal(b64(mac(session.secret,signedText).substr(0,16)), str(m,"mac"))) return false;
  size_t side = size_t(*role-1);
  if (auto old = session.tcp[side]) {
    sockets.erase(old);
    old->end();
  }
  session.tcp[side] = &w;
  sockets.emplace(&w,std::make_pair(it->first,int(side)));
  return true;
}
void Relay::detach(Wire& w) {
  auto it = sockets.find(&w);
  if (it==sockets.end()) return;
  auto [id,side] = it->second;
  sessions.at(id).tcp[side] = nullptr;
  sockets.erase(it);
}
void Relay::packet(Wire& w, Packet data) {
  auto it = sockets.find(&w);
  if (it==sockets.end()) return;
  auto [id,side] = it->second;
  auto* peer = sessions.at(id).tcp[1-side];
  size_t size = data->size();
  if (peer && peer->send(std::move(data),true)) forwarded += size;
  else ++dropped;
}
bool Relay::datagram(std::string_view& payload,Address from,Address& to,std::string& ack) {
  if (payload.size()<30) return false;
  auto p = reinterpret_cast<const uint8_t*>(payload.data());
  auto it = sessions.find(ss::getU32(p+2));
  if (it==sessions.end()) return false;
  auto& s = it->second;
  auto now = Clock::now();
  if (p[0]=='R') {
    if ((p[1]!=1 && p[1]!=2) || !equal(mac(s.secret,payload.substr(0,14)).substr(0,16),payload.substr(14,16))) return false;
    s.udp[p[1]-1] = from;
    s.seen[p[1]-1] = now;
    ack.assign(payload.substr(0,14));
    ack[0]='A';
    ack.resize(21);
    auto out = reinterpret_cast<uint8_t*>(ack.data());
    out[14]=4;
    ss::putU32(out+15,from.ip);
    ss::putU16(out+19,from.port);
    ack += mac(s.secret,ack).substr(0,16);
    payload=ack;
    to=from;
    return true;
  }
  if (p[0]!='S') return false;
  for (int i=0;i<2;++i) {
    if (s.udp[i]!=from || now-s.seen[i]>90s) continue;
    s.seen[i]=now;
    if (!s.udp[1-i].port || now-s.seen[1-i]>90s) return false;
    to=s.udp[1-i];
    return true;
  }
  return false;
}
}
