#include "server.h"
#include <algorithm>
#include <ctime>
#include <cstdio>
#include <cstring>

namespace sc {
// The media profiles (the picture's codec and the sound's format; server/server.js: the same). A viewer lists
// the ones it can play (an older one gives only one), the sharer picks one for each viewer's session.
static const std::string hevcProfile = "hevc-flac-f32-v1", slp1Profile = "slp1-flac-f32-v1";
static const std::string hevcOpusProfile = "hevc-opus-v1"; // H.265 with Opus sound (the apps' gaming sessions)
static std::string codecFor(const std::string& value) {
  constexpr std::string_view prefix="slp2-flac-f32-v1-";
  if (value==hevcProfile || value==hevcOpusProfile) return "HEVC";
  if (value==slp1Profile) return "SLP1";
  if (value.starts_with(prefix) && value.size()==prefix.size()+76 &&
      value.find_first_not_of("0123456789abcdef",prefix.size())==value.npos) return "SLP2";
  return {};
}
static bool validProfile(const std::string& value) { return !codecFor(value).empty(); }
// a room's code; the longer one of a temporary invitation (it opens the room by itself); the key a link carries after
// the code (server/server.js: the same)
static constexpr size_t kRoomCode=6, kPassCode=10, kLinkKey=26;
static const std::string codeAlphabet="abcdefghjkmnpqrstuvwxyz23456789";
static std::string randomCode(size_t n) {
  auto code=randomBytes(n);
  for (auto& ch:code) ch=codeAlphabet[static_cast<unsigned char>(ch)%codeAlphabet.size()];
  return code;
}
static void error(Client& c,std::string_view code) { c.wire.message({{"t","error"},{"code",code}}); }
bool Bucket::take(int burst,int perSecond) {
  auto now = Clock::now();
  tokens = std::min<double>(burst,tokens+std::chrono::duration<double>(now-refill).count()*perSecond);
  refill=now;
  if (tokens<1) return false;
  --tokens;
  return true;
}
bool Window::limited(const std::string& key,bool record) {
  if (!hits.contains(key) && hits.size()>=65536) return true;
  auto& list=hits[key];
  auto now=Clock::now();
  while (!list.empty() && now-list.front()>=span) list.pop_front();
  if (list.size()>=max) return true;
  if (record) list.push_back(now);
  return false;
}
void Window::sweep(Time now) {
  std::erase_if(hits,[&](auto& kv){return kv.second.empty() || now-kv.second.back()>=span;});
}
static void broadcast(Room& room,const Object& msg,bool host=true) {
  if (room.host && host) room.host->wire.message(msg);
  for (auto& [id,viewer] : room.viewers) viewer->wire.message(msg);
}
static void count(Room& room) { broadcast(room,{{"t","count"},{"n",room.viewers.size()}}); }
// What a room is for (the Node server's KINDS): in watching rooms anyone with the code or link watches and no
// remote control exists; control rooms let in only devices that say which device they are (the sharer checks
// each one's proof), and only there do the pairing messages pass.
static bool validKind(const std::string& k) { return k=="screen" || k=="cinema" || k=="remote" || k=="gaming"; }
static bool controlKind(const std::string& k) { return k=="remote" || k=="gaming"; }
// an X25519 public key, base64 (43 characters and one "=")
static bool validDeviceKey(const std::string& k) {
  if (k.size()!=44 || k[43]!='=') return false;
  for (size_t i=0;i<43;i++) {
    char ch=k[i];
    if (!((ch>='A'&&ch<='Z')||(ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')||ch=='+'||ch=='/')) return false;
  }
  return true;
}
// Temporary invitations (server/server.js: invitations): watching rooms only, the token's hash kept.
static int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
static std::string inviteHash(const std::string& token) { return b64(hash("invite|"+token)); }
static bool validToken(const std::string& t) { // 16 random bytes, base64url
  return t.size()==22 && t.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")==t.npos;
}
static bool canonical64(const json::value& v,size_t size) {
  if (!v.is_string()) return false;
  std::string text(v.as_string());
  auto bytes=ss::base64Decode(text);
  return bytes.size()==size && ss::base64Encode(bytes.data(),bytes.size())==text;
}
static size_t codePoints(std::string_view s) {
  size_t n=0;
  for (unsigned char ch:s) if ((ch&0xc0)!=0x80) n++;
  return n;
}
// A whole number in [min, max]; def when absent; nullopt when it is something else.
static std::optional<int64_t> whole(const Object& m,std::string_view key,int64_t min,int64_t max,int64_t def) {
  if (!m.contains(key)) return def;
  const auto& v=field(m,key);
  int64_t n;
  if (v.is_int64()) n=v.as_int64();
  else if (v.is_uint64() && v.as_uint64()<=uint64_t(INT64_MAX)) n=int64_t(v.as_uint64());
  else if (v.is_double() && v.as_double()==double(int64_t(v.as_double()))) n=int64_t(v.as_double());
  else return std::nullopt;
  if (n<min || n>max) return std::nullopt;
  return n;
}
static constexpr int kInvitesPerRoom=20, kInviteUses=1000, kInviteLabel=40, kViewersPerRoom=20, kInviteAttempts=5;
static constexpr size_t kRoomStoreBytes=8<<20;
static Invite loadInvite(const json::value& value) {
  if (!value.is_object()) throw std::runtime_error("invalid persisted invitation");
  const auto& o=value.as_object();
  Invite inv;
  inv.id=str(o,"id");
  const auto& uses=field(o,"uses");
  auto expires=whole(o,"expires",1,INT64_MAX,0), viewers=whole(o,"viewers",1,kViewersPerRoom,0);
  if (inv.id.size()!=16 || inv.id.find_first_not_of("0123456789abcdef")!=inv.id.npos || !canonical64(field(o,"hash"),32) ||
      !o.contains("expires") || !expires || !o.contains("viewers") || !viewers ||
      !o.contains("uses") || !(uses.is_null() || whole(o,"uses",0,kInviteUses,0)) ||
      !o.contains("access") || !(field(o,"access").is_null() || (field(o,"access").is_object() && validAccess(object(o,"access")))) ||
      !field(o,"label").is_string() || codePoints(str(o,"label"))>size_t(kInviteLabel) ||
      !field(o,"guests").is_array() ||
      (o.contains("numeric") && !(field(o,"numeric").is_bool() && field(o,"numeric").as_bool() && field(o,"access").is_object())) ||
      (o.contains("pass") && !canonical64(field(o,"pass"),32)))
    throw std::runtime_error("invalid persisted invitation");
  inv.hash=str(o,"hash");
  inv.expires=*expires;
  inv.viewers=int(*viewers);
  inv.uses=uses.is_null() ? -1 : int(*whole(o,"uses",0,kInviteUses,0));
  const auto& guests=field(o,"guests").as_array();
  if (guests.size()>size_t(kInviteUses-std::max(0,inv.uses))) throw std::runtime_error("invalid persisted invitation");
  for (const auto& g:guests) {
    if (!canonical64(g,32) || !inv.guests.insert(std::string(g.as_string())).second)
      throw std::runtime_error("invalid persisted invitation");
  }
  // Old stores kept hashes for unlimited invitations. They no longer need a history.
  if (inv.uses<0) inv.guests.clear();
  inv.access=field(o,"access");
  inv.label=str(o,"label");
  inv.numeric=o.contains("numeric");
  inv.pass=str(o,"pass");
  return inv;
}
static Object inviteRecord(const Invite& inv) {
  Array guests;
  for (const auto& g:inv.guests) guests.emplace_back(g);
  Object o{{"id",inv.id},{"hash",inv.hash},{"expires",inv.expires},{"uses",inv.uses<0 ? json::value(nullptr) : json::value(inv.uses)},
    {"viewers",inv.viewers},{"access",inv.access},{"label",inv.label},{"guests",guests}};
  if (inv.numeric) o["numeric"]=true;
  if (!inv.pass.empty()) o["pass"]=inv.pass;
  return o;
}
static Object viewerInfo(const Client& v) {
  Object o{{"id",v.id},{"name",v.name},{"caps",v.caps}};
  if (!v.invite.empty()) { o["guest"]=true; o["invite"]=v.invite; }
  return o;
}
Object Rooms::inviteInfo(const Invite& inv,const Room& room) const {
  int watching=0;
  for (const auto& [id,v]:room.viewers) if (v->invite==inv.id) watching++;
  return {{"id",inv.id},{"expires",inv.expires ? json::value(inv.expires) : json::value(nullptr)},{"session",inv.expires==0},
    {"uses",inv.uses<0 ? json::value(nullptr) : json::value(inv.uses)},{"viewers",inv.viewers},{"access",!inv.access.is_null()},
    {"numeric",inv.numeric},{"short",!inv.pass.empty()},{"label",inv.label},{"watching",watching},
    {"admitted",inv.uses<0 ? json::value(nullptr) : json::value(inv.guests.size())}};
}
void Rooms::sendInvites(Room& room) {
  if (!room.host) return;
  Array list;
  for (const auto& [id,inv]:room.invites) list.emplace_back(inviteInfo(inv,room));
  room.host->wire.message({{"t","invites"},{"list",list},{"only",room.inviteOnly}});
}
// Revocation and expiry act in memory at once, even when the file cannot be written (later sweeps retry it).
void Rooms::dropInvite(Room& room,std::string id,const char* reason) {
  room.invites.erase(id);
  if (!save()) pendingExpirySave=true;
  std::vector<Client*> out;
  for (auto& [vid,v]:room.viewers) if (v->invite==id) out.push_back(v);
  for (auto* v:out) {
    leave(*v);
    v->wire.message({{"t","closed"},{"reason",reason}});
  }
  sendInvites(room);
}
void Rooms::expireInvites() {
  auto now=nowMs();
  for (auto& [code,room]:rooms) {
    std::vector<std::string> gone;
    for (const auto& [id,inv]:room.invites) if (inv.expires && inv.expires<=now) gone.push_back(id);
    for (const auto& id:gone) dropInvite(room,id,"expired");
  }
  if (pendingExpirySave && save()) pendingExpirySave=false;
}
// An invitation's own code, as it is kept (short enough to type, so not a bare hash: that could be searched through).
std::string Rooms::passHash(const std::string& code) const { return b64(mac(signing,"invite-code|"+code)); }
// The invitation with this code of its own, and its room (none: null).
std::pair<Room*,Invite*> Rooms::invitedBy(const std::string& code) {
  auto h=passHash(code);
  std::pair<Room*,Invite*> found{};
  for (auto& [c,r]:rooms) for (auto& [id,inv]:r.invites) if (!inv.pass.empty() && equal(inv.pass,h)) found={&r,&inv};
  return found;
}
void Rooms::invite(Client& c,Room& r,const Object& m) {
  if (controlKind(r.kind)) return error(c,"kind");
  if (r.invites.size()>=size_t(kInvitesPerRoom)) return error(c,"invite-limit");
  // 5 min, 15 min, 30 min, 1 hour or 24 hours (the apps' choices), any other number of seconds from 5 minutes
  // to 7 days, or 0: until the sharer ends the session
  auto session=whole(m,"ttl",0,0,-1);
  auto ttl=session && *session==0 ? session : whole(m,"ttl",300,7*24*3600,3600);
  auto uses=whole(m,"uses",0,kInviteUses,1), viewers=whole(m,"viewers",1,kViewersPerRoom,1);
  const bool numeric=m.contains("numeric") && field(m,"numeric").is_bool() && field(m,"numeric").as_bool();
  if (!ttl || !uses || !viewers || (m.contains("access") && !field(m,"access").is_string()) ||
      (m.contains("numeric") && !field(m,"numeric").is_bool()) || (numeric && m.contains("access")) ||
      (m.contains("short") && !field(m,"short").is_bool()))
    return error(c,"invite-bad");
  // a numeric access code: the server draws it, the sharer sees it once (beside the link), and the guest types it
  std::string code;
  if (numeric) {
    uint32_t n;
    do {
      auto bytes=randomBytes(4);
      std::memcpy(&n,bytes.data(),4);
    } while (n>=4294000000u); // (a multiple of 10^6: every code as likely)
    code=std::to_string(n%1000000);
    code.insert(0,6-code.size(),'0');
  }
  auto pw=numeric ? code : limitedPassword(str(m,"access"));
  auto token=b64(randomBytes(16),true);
  Invite inv;
  do {
    auto bytes=randomBytes(8);
    inv.id=ss::toHex(reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size());
  } while (r.invites.contains(inv.id));
  inv.hash=inviteHash(token);
  inv.expires=*ttl==0 ? 0 : nowMs()+*ttl*1000;
  inv.numeric=numeric;
  inv.uses=*uses==0 ? -1 : int(*uses);
  inv.viewers=int(*viewers);
  if (!pw.empty()) inv.access=hashPassword(pw);
  inv.label=clean(str(m,"label"),kInviteLabel);
  // a code of its own: typed alone, it opens the room (without the link's key: the guest cannot check that it is the
  // sharer it reached)
  std::string pass;
  if (yes(m,"short")) {
    do pass=randomCode(kPassCode); while (rooms.contains(pass) || invitedBy(pass).second);
    inv.pass=passHash(pass);
  }
  auto id=inv.id;
  r.invites.emplace(id,std::move(inv));
  if (!save()) {
    r.invites.erase(id);
    return error(c,"storage");
  }
  // the token goes to the sharer once, here; the server cannot show it again
  auto info=inviteInfo(r.invites.at(id),r);
  info["t"]="invite";
  info["token"]=token;
  if (numeric) info["code"]=code;
  if (!pass.empty()) info["pass"]=pass;
  c.wire.message(info);
  sendInvites(r);
}
Rooms::Rooms(const Config& cfg,Relay& relay):cfg(cfg),relay(relay),signing(signKey(cfg)) {
  loadAccounts();
  auto file=cfg.dataDir/"rooms.json";
  if (cfg.dataDir.empty() || !std::filesystem::exists(file)) return;
  auto db=parse(readFile(file,kRoomStoreBytes));
  if (!db || !field(*db,"rooms").is_array()) throw std::runtime_error("invalid room store");
  const bool legacy=!db->contains("version");
  if (legacy ? db->contains("temporary") :
      (field(*db,"version")!=2 || !field(*db,"temporary").is_array()))
    throw std::runtime_error("invalid room store version or temporary rooms");
  const auto load=[&](const Array& entries,bool permanent) {
    for (const auto& entry:entries) {
      if (!entry.is_object()) throw std::runtime_error("invalid room entry");
      const auto& e=entry.as_object();
      auto code=str(e,"code");
      const auto& access=field(e,"access");
      auto nonce=str(e,"nonce");
      auto kind=e.contains("kind") ? str(e,"kind") : std::string("screen"); // (older stores: watching rooms)
      if (!validKind(kind)) throw std::runtime_error("invalid room kind");
      if (e.contains("inviteOnly") && !field(e,"inviteOnly").is_bool()) throw std::runtime_error("invalid room entry");
      auto owner=str(e,"owner");
      if (e.contains("owner") && (!field(e,"owner").is_string() || owner.size()<3 || owner.size()>32 ||
          owner.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789._-")!=owner.npos))
        throw std::runtime_error("invalid room entry");
      if (e.contains("invites") && (!field(e,"invites").is_array() || field(e,"invites").as_array().size()>size_t(kInvitesPerRoom)))
        throw std::runtime_error("invalid persisted invitation");
      auto epoch=whole(e,"epoch",0,INT64_MAX,0);
      if (!epoch) throw std::runtime_error("invalid room entry");
      if (!validCode(code) || rooms.size()>=100 || rooms.contains(code) || !e.contains("access") ||
          !(access.is_null() || (access.is_object() && validAccess(access.as_object()))))
        throw std::runtime_error("invalid persisted room or access hash");
      if (e.contains("nonce")==legacy || (!field(e,"nonce").is_null() &&
          (nonce.size()!=32 || nonce.find_first_not_of("0123456789abcdef")!=nonce.npos)))
        throw std::runtime_error("invalid room nonce");
      auto& room=rooms[code];
      room.code=code;
      room.nonce=nonce;
      room.access=access;
      room.permanent=permanent;
      room.kind=kind;
      room.inviteOnly=yes(e,"inviteOnly");
      room.owner=owner;
      room.epoch=*epoch;
      if (e.contains("invites")) {
        auto now=nowMs();
        for (const auto& v:field(e,"invites").as_array()) {
          auto inv=loadInvite(v);
          if (room.invites.contains(inv.id)) throw std::runtime_error("invalid persisted invitation");
          // an expired one (or one in a control room) is gone from the file at the next save
          if (inv.expires<=now || controlKind(kind)) { pendingExpirySave=true; continue; }
          room.invites.emplace(inv.id,std::move(inv));
        }
      }
      room.awaitingHost=!permanent;
      if (!permanent) room.expires=Clock::now()+10min;
    }
  };
  load(field(*db,"rooms").as_array(),true);
  if (!legacy) load(field(*db,"temporary").as_array(),false);
}
std::string Rooms::tokenFor(const Room& room) const {
  auto input="room|"+room.code;
  if (!room.nonce.empty()) input+="|"+room.nonce;
  return b64(mac(signing,input),true);
}
bool Rooms::save(const Room* omit) const {
  if (cfg.dataDir.empty()) return true;
  try {
    Array permanent,temporary;
    for (const auto& [code,r]:rooms) {
      if (&r==omit) continue;
      Object entry={{"code",code},{"access",r.access},{"nonce",nullptr}};
      if (!r.nonce.empty()) entry["nonce"]=r.nonce;
      if (r.kind!="screen") entry["kind"]=r.kind;
      // (one that lasts until its sharer ends the session is never written: it cannot outlive the server)
      Array list;
      for (const auto& [id,inv]:r.invites) if (inv.expires) list.emplace_back(inviteRecord(inv));
      if (!list.empty()) {
        entry["invites"]=std::move(list);
      }
      if (r.inviteOnly) entry["inviteOnly"]=true;
      if (!r.owner.empty()) entry["owner"]=r.owner; // (the account whose computer shares it)
      if (r.epoch) entry["epoch"]=r.epoch;
      (r.permanent ? permanent : temporary).emplace_back(std::move(entry));
    }
    auto data=json::serialize(Object{{"version",2},{"rooms",permanent},{"temporary",temporary}});
    if (data.size()>kRoomStoreBytes) throw std::runtime_error("room store too large");
    atomicWrite(cfg.dataDir/"rooms.json",data);
    return true;
  } catch (const std::exception& e) {
    std::fprintf(stderr,"could not save room store: %s\n",e.what());
    return false;
  }
}
void Rooms::connect(Wire& w) {
  clients.emplace(&w,Client{w,"v"+std::to_string(++seq),{},{}});
}
void Rooms::disconnect(Wire& w) {
  auto it=clients.find(&w);
  if (it==clients.end()) return;
  leave(it->second);
  signOut(it->second);
  clients.erase(it);
}
void Rooms::close(Room& r,const char* why) {
  auto code=r.code, owner=r.owner;
  relay.remove(code);
  if (r.host) { r.host->host=false; r.host->room.clear(); }
  for (auto& [id,v]:r.viewers) {
    v->room.clear();
    v->wire.message({{"t","closed"},{"reason",why}});
  }
  rooms.erase(code);
  sendComputers(owner);
}
// A room given up, whoever shares in it: they are told.
bool Rooms::deleteRoom(Room& r,bool force) {
  auto* host=r.host;
  if (!save(&r)) {
    if (!force) return false;
    pendingExpirySave=true;
  }
  close(r,"deleted");
  if (host) host->wire.message({{"t","closed"},{"reason","deleted"}});
  return true;
}
// Everyone watching is sent out, and nobody's app brings them back by itself: each was told the room's epoch when
// it came in and says it when it returns after a broken line (join) – an older one is turned away. In force at
// once, even when the file cannot be written (later sweeps retry it).
void Rooms::dismiss(Room& r,const char* why) {
  ++r.epoch;
  if (!save()) pendingExpirySave=true;
  std::vector<Client*> out;
  for (auto& [id,v]:r.viewers) out.push_back(v);
  for (auto* v:out) {
    leave(*v);
    v->wire.message({{"t","closed"},{"reason",why}});
  }
}
void Rooms::leave(Client& c) {
  if (c.room.empty()) return;
  auto& room=rooms.at(c.room);
  if (c.host) {
    room.host=nullptr;
    room.expires=room.permanent ? Time::max() : Clock::now()+10min;
    relay.remove(c.room);
    // the sharer's session is over: the invitations made to last as long as it go, and their guests with them
    std::vector<std::string> ended;
    for (const auto& [id,inv]:room.invites) if (!inv.expires) ended.push_back(id);
    for (const auto& id:ended) dropInvite(room,id,"ended");
    broadcast(room,{{"t","host-away"}});
  } else {
    room.viewers.erase(c.id);
    relay.remove(c.room,c.id);
    if (room.host) room.host->wire.message({{"t","viewer-left"},{"id",c.id}});
    count(room);
    if (!c.invite.empty()) sendInvites(room);
  }
  bool wasHost=c.host;
  c.invite.clear();
  c.room.clear();
  c.host=false;
  c.mediaId=0;
  c.offered=false;
  if (wasHost) sendComputers(c.account);
}
void Rooms::host(Client& c,const Object& m) {
  auto& resume=object(m,"resume");
  std::string code=lower(str(resume,"code"));
  auto existing=rooms.find(code);
  bool resumed=existing!=rooms.end() && Clock::now()<existing->second.expires &&
    equal(tokenFor(existing->second),str(resume,"token"));
  if (!resumed) {
    // a signed-in account opens rooms: its sign-in is the credential (without REQUIRE_ACCOUNT only its own
    // computers do so, as before). Older apps still send the sharing password, where the server has one.
    bool allowed=signedIn(c) && (cfg.requireAccount || !c.computer.empty());
    if ((cfg.requireAccount || !cfg.hostPassword.empty()) && !allowed) {
      if (cfg.requireAccount && (cfg.hostPassword.empty() || !m.contains("password"))) return error(c,"account");
      auto pw=str(m,"password");
      if (pw.empty()) return error(c,"auth");
      if (auth.limited(c.wire.ip,false)) return error(c,"rate");
      if (!equal(hash(pw),hash(cfg.hostPassword))) {
        auth.limited(c.wire.ip,true);
        return error(c,"auth");
      }
    }
    do code=randomCode(kRoomCode); while (rooms.contains(code));
  }
  bool created=!resumed;
  if (created && rooms.size()>=100) return error(c,"full");
  auto& room=rooms[code];
  room.code=code;
  auto oldPermanent=room.permanent;
  auto oldAccess=room.access;
  auto oldKind=room.kind;
  auto oldInvites=room.invites;
  auto oldInviteOnly=room.inviteOnly;
  auto oldOwner=room.owner;
  try {
    if (created) {
      auto bytes=randomBytes(16);
      room.nonce=ss::toHex(reinterpret_cast<const uint8_t*>(bytes.data()),bytes.size());
    }
    if (field(m,"permanent").is_bool()) room.permanent=yes(m,"permanent");
    if (room.permanent && cfg.dataDir.empty()) throw std::runtime_error("DATA_DIR required");
    if (field(m,"access").is_string()) {
      auto pw=limitedPassword(str(m,"access"));
      if (pw.empty()) room.access=nullptr;
      else if (room.access.is_null() || !checkPassword(room.access.as_object(),pw)) room.access=hashPassword(pw);
    }
    if (validKind(str(m,"kind"))) room.kind=str(m,"kind");
    // an account shares for itself (a room keeps the owner it has: its token was given back)
    if (room.owner.empty() && signedIn(c)) room.owner=c.account;
    // a room that becomes a control room gives up its invitations (guests only ever watch)
    if (controlKind(room.kind)) { room.invites.clear(); room.inviteOnly=false; }
    if ((created || oldPermanent!=room.permanent || oldAccess!=room.access || oldKind!=room.kind || oldOwner!=room.owner) && !save())
      throw std::runtime_error("room write failed");
  } catch (...) {
    room.permanent=oldPermanent;
    room.access=oldAccess;
    room.kind=oldKind;
    room.invites=std::move(oldInvites);
    room.inviteOnly=oldInviteOnly;
    room.owner=oldOwner;
    if (created) rooms.erase(code);
    return error(c,"storage");
  }
  // a room that became a control room: those in it without a device key go (they came in to watch)
  if (oldKind!=room.kind && controlKind(room.kind)) {
    std::vector<Client*> out;
    // (and those not of its account)
    for (auto& [id,v]:room.viewers) if (v->device.empty() || (!room.owner.empty() && v->account!=room.owner)) out.push_back(v);
    for (auto* v:out) {
      leave(*v);
      v->wire.message({{"t","closed"},{"reason","kind"}});
    }
  }
  if (c.room!=code || !c.host) leave(c);
  c.name=clean(str(m,"name"),24);
  if (c.name.empty()) c.name=room.host && !room.host->name.empty()?room.host->name:"Megosztó";
  std::string previousAccount;
  if (auto previous=room.host; previous && previous!=&c) {
    relay.remove(code);
    previous->wire.message({{"t","replaced"}});
    previous->room.clear();
    previous->host=false;
    previousAccount=previous->account;
  }
  room.host=&c;
  room.awaitingHost=false;
  room.expires=Time::max();
  c.room=code;
  c.host=true;
  Array viewers;
  for (auto& [id,v]:room.viewers) viewers.emplace_back(viewerInfo(*v));
  Array invites;
  for (const auto& [id,inv]:room.invites) invites.emplace_back(inviteInfo(inv,room));
  c.wire.message({{"t","hosted"},{"code",code},{"token",tokenFor(room)},{"closeAck",true},
    {"permanent",room.permanent},{"access",!room.access.is_null()},{"iceServers",iceServers(cfg)},
    {"live",room.live},{"viewers",viewers},{"direct",true},{"codecs",Array{"HEVC","SLP1","SLP2"}},
    {"name",c.name},{"chat",room.chat},{"kind",room.kind},{"invites",invites},{"inviteOnly",room.inviteOnly},
    {"owner",room.owner.empty() ? json::value(nullptr) : json::value(room.owner)}});
  broadcast(room,{{"t","host-back"},{"live",room.live}},false);
  count(room);
  // (the account's devices see the room its computer is in)
  if (!c.account.empty()) sendComputers(c.account);
  if (!previousAccount.empty() && previousAccount!=c.account) sendComputers(previousAccount);
}
void Rooms::join(Client& c,const Object& m) {
  if (joins.limited(c.wire.ip,true)) return error(c,"rate");
  auto code=lower(str(m,"code"));
  // (an older app sends a new link's code and key run together: the code is its first letters – the key itself is not
  // looked at, nor kept. Any other code is taken as it is: a longer one is never cut to a room's)
  if (code.size()==kRoomCode+kLinkKey) code.resize(kRoomCode);
  // a temporary invitation's own code opens the room by itself
  const bool typed=!m.contains("invite") && code.size()==kPassCode && code.find_first_not_of(codeAlphabet)==code.npos && !rooms.contains(code);
  // (said before the room is looked up: a stranger does not learn which codes exist)
  if (cfg.requireAccount && !m.contains("invite") && !typed && !signedIn(c)) return error(c,"account");
  Invite* inv=nullptr;
  if (typed) {
    if (auth.limited(c.wire.ip,false)) return error(c,"rate");
    auto found=invitedBy(code);
    if (!found.second) {
      auth.limited(c.wire.ip,true); // (not a way to find one)
      return error(c,"invite");
    }
    code=found.first->code;
    inv=found.second;
  }
  auto it=rooms.find(code);
  if (it==rooms.end() || it->second.awaitingHost || Clock::now()>=it->second.expires) return error(c,"notfound");
  auto& r=it->second;
  if (auto epoch=whole(m,"epoch",INT64_MIN,INT64_MAX,INT64_MAX); epoch && *epoch<r.epoch) return error(c,"dismissed");
  std::string guest;
  if (m.contains("invite") || typed) {
    // an invitation stands in for the room's password; it is checked first, and alone
    if (controlKind(r.kind)) return error(c,"invite");
    if (auth.limited(c.wire.ip,false)) return error(c,"rate");
    auto token=str(m,"invite");
    if (!typed && validToken(token)) {
      auto h=inviteHash(token);
      for (auto& [id,i]:r.invites) if (equal(i.hash,h)) inv=&i;
    }
    if (!inv || (inv->expires && inv->expires<=nowMs())) {
      auth.limited(c.wire.ip,true);
      return error(c,"invite");
    }
    if (!inv->access.is_null()) {
      auto pw=str(m,"inviteAccess");
      if (!checkPassword(inv->access.as_object(),pw)) {
        if (!pw.empty()) {
          auth.limited(c.wire.ip,true);
          // a few wrong codes, from anywhere, and the invitation is gone (a 6-digit code is not guessed so)
          if (++inv->fails>=kInviteAttempts) {
            dropInvite(r,inv->id,"attempts");
            return error(c,"invite");
          }
        }
        return error(c,"invite-access");
      }
    }
    // Only limited invitations need to track return tokens.
    guest=str(m,"guest");
    if (!validToken(guest) || (inv->uses>=0 && !inv->guests.contains(inviteHash(guest)))) guest.clear();
    if (guest.empty() && inv->uses==0) return error(c,"invite");
    int watching=0;
    for (auto& [id,v]:r.viewers) if (v->invite==inv->id && v!=&c) watching++;
    if (watching>=inv->viewers) return error(c,"full");
  } else if (r.inviteOnly) {
    return error(c,"invite");
  } else if (!r.access.is_null()) {
    if (auth.limited(c.wire.ip,false)) return error(c,"rate");
    auto pw=str(m,"access");
    if (!checkPassword(r.access.as_object(),pw)) {
      if (!pw.empty()) auth.limited(c.wire.ip,true);
      return error(c,"access");
    }
  }
  if (r.viewers.size()>=20 && !(c.room==code && !c.host)) return error(c,"full");
  auto device=str(m,"device");
  if (!validDeviceKey(device)) device.clear();
  // a control room: devices only (a guest's code or link opens nothing here)
  if (controlKind(r.kind) && device.empty()) return error(c,"device");
  // (a sign-in stays on the device it was made on)
  if (controlKind(r.kind) && !c.deviceId.empty() && c.deviceId!=device) return error(c,"device");
  // an account's computer: only the account's own signed-in devices control it
  if (controlKind(r.kind) && !r.owner.empty() && c.account!=r.owner) return error(c,"owner");
  // Keep the wire format for unlimited invitations, without tracking guests or rewriting the store.
  if (inv && inv->uses<0 && guest.empty()) guest=b64(randomBytes(16),true);
  if (inv && guest.empty()) {
    // a new guest: one use of the invitation, kept on disk before the guest is let in
    guest=b64(randomBytes(16),true);
    auto h=inviteHash(guest);
    inv->guests.insert(h);
    inv->uses--;
    if (!save()) {
      inv->guests.erase(h);
      inv->uses++;
      return error(c,"storage");
    }
  }
  leave(c);
  c.invite=inv ? inv->id : std::string();
  c.device=controlKind(r.kind) ? device : std::string();
  c.caps=nullptr;
  if (field(m,"caps").is_object()) {
    auto& caps=object(m,"caps");
    Object safe;
    for (auto key:{"surround","direct"}) if (yes(caps,key)) safe[key]=true;
    if (validProfile(str(caps,"profile"))) safe["profile"]=str(caps,"profile");
    if (field(caps,"profiles").is_array()) {
      boost::json::array list;
      for (auto& p:field(caps,"profiles").as_array()) {
        if (list.size()==4) break;
        if (!p.is_string() || !validProfile(std::string(p.as_string()))) continue;
        if (std::find(list.begin(),list.end(),p)==list.end()) list.push_back(p);
      }
      if (!list.empty()) safe["profiles"]=list;
    }
    c.caps=safe;
  }
  c.room=code;
  c.name=clean(str(m,"name"),24);
  if (c.name.empty()) c.name="Néző "+std::to_string(++r.viewerSeq);
  r.viewers[c.id]=&c;
  Object joined{{"t","joined"},{"id",c.id},{"code",code},{"iceServers",iceServers(cfg)},{"live",r.live},
    {"hostPresent",bool(r.host)},{"name",c.name},{"chat",r.chat},{"kind",r.kind},{"epoch",r.epoch}};
  if (inv) { joined["guest"]=guest; joined["inviteExpires"]=inv->expires ? json::value(inv->expires) : json::value(nullptr); }
  c.wire.message(joined);
  if (r.host) {
    auto seen=viewerInfo(c);
    seen["t"]="viewer";
    r.host->wire.message(seen);
  }
  count(r);
  if (inv) sendInvites(r);
}
// Whether a viewer can take a direct session in this profile: one it listed, or its only one.
static bool plays(Client& viewer,const std::string& profile) {
  if (!viewer.caps.is_object() || !yes(viewer.caps.as_object(),"direct") || !validProfile(profile)) return false;
  auto& caps=viewer.caps.as_object();
  if (str(caps,"profile")==profile) return true;
  if (!field(caps,"profiles").is_array()) return false;
  for (auto& p:field(caps,"profiles").as_array()) if (p.is_string() && p.as_string()==profile) return true;
  return false;
}
static void unsupported(Client& viewer,Client& host,const Object& m) {
  viewer.wire.message({{"t","signal"},{"from","host"},{"data",Object{{"type","unsupported"},{"why","profile"}}}});
  Object failure={{"type","direct-fail"},{"why","profile"}};
  if (m.contains("session")) failure["session"]=field(m,"session");
  host.wire.message({{"t","signal"},{"from",viewer.id},{"data",failure}});
}
void Rooms::signal(Client& c,Room& r,const Object& m) {
  auto& d=object(m,"data");
  auto type=str(d,"type"), to=str(m,"to");
  Client* target=nullptr;
  if (c.host) {
    auto it=r.viewers.find(to);
    bool pair=controlKind(r.kind) && (type=="pair-ok" || type=="pair-no");
    if (it==r.viewers.end() || (type!="stats" && type!="direct-offer" && type!="unsupported" && !pair)) return;
    target=it->second;
  } else {
    bool pair=controlKind(r.kind) && type=="pair-request";
    if (to!="host" || !r.host || (type!="recall" && type!="stats" && type!="direct-answer" && type!="direct-fail" && !pair)) return;
    target=r.host;
  }
  if (type=="direct-offer" || type=="direct-answer") {
    auto& viewer=c.host?*target:c;
    if (!c.host && (!viewer.offered || viewer.mediaTag!=str(d,"session"))) return;
    // a control room: the device that came in, with its proof (the sharer checks the proof itself)
    if (!c.host && controlKind(r.kind) && (str(d,"device")!=c.device || !field(d,"deviceProof").is_string())) return;
    // (the profile the sharer chose for this session – see "direct")
    if (!viewer.mediaId || viewer.mediaTag!=str(d,"session")) return;
    if (c.host && field(d,"udp")!=viewer.mediaId) return;
    auto advertised=str(d,"profile");
    if (advertised!=viewer.mediaProfile || !plays(viewer,advertised) || str(d,"codec")!=codecFor(advertised))
      return unsupported(viewer,*r.host,d);
    viewer.offered=c.host;
  }
  target->wire.message({{"t","signal"},{"from",c.host?"host":c.id},{"data",d}});
}
void Rooms::message(Wire& w,const Object& m,size_t bytes) {
  auto& c=clients.at(&w);
  if (!c.control.take(c.host?600:100,c.host?120:20)) return;
  auto t=str(m,"t");
  if (accountMessage(c,t,m)) return;
  if (t=="host") return host(c,m);
  if (t=="join") return join(c,m);
  if (c.room.empty()) return;
  auto& r=rooms.at(c.room);
  if (t=="signal" && bytes<=32*1024) return signal(c,r,m);
  if (t=="state" && c.host) {
    r.live=yes(m,"live");
    broadcast(r,{{"t","state"},{"live",r.live}},false);
  } else if (t=="close" && c.host) {
    if (r.permanent && !yes(m,"forget")) { dismiss(r,"closed"); leave(c); }
    else if (!save(&r)) return error(c,"storage");
    else close(r,"closed");
    if (yes(m,"ack")) w.message({{"t","close-ok"}});
  } else if (t=="dismiss" && c.host) {
    dismiss(r,"dismissed");
    if (yes(m,"ack")) w.message({{"t","dismiss-ok"}});
  } else if (t=="leave" && !c.host) leave(c);
  else if (t=="invite" && c.host) invite(c,r,m);
  else if (t=="revoke" && c.host) {
    auto id=str(m,"id");
    if (!r.invites.contains(id)) return sendInvites(r);
    dropInvite(r,id,"revoked");
  } else if (t=="invite-only" && c.host && field(m,"on").is_bool()) {
    bool on=yes(m,"on");
    if (on && controlKind(r.kind)) return error(c,"kind");
    if (on!=r.inviteOnly) {
      r.inviteOnly=on;
      if (!save()) { r.inviteOnly=!on; return error(c,"storage"); }
      if (on) {
        // those who came in without an invitation go
        std::vector<Client*> out;
        for (auto& [id,v]:r.viewers) if (v->invite.empty()) out.push_back(v);
        for (auto* v:out) {
          leave(*v);
          v->wire.message({{"t","closed"},{"reason","invite-only"}});
        }
      }
    }
    sendInvites(r);
  }
  else if (t=="chat") {
    auto text=clean(str(m,"text"),500);
    if (text.empty()) return;
    if (!c.chat.take(5,1)) return w.message({{"t","chat-limit"}});
    auto at=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    Object entry={{"id",++r.chatSeq},{"from",c.host?"host":c.id},{"name",c.name},{"text",text},{"at",at}};
    if (r.chat.size()==50) r.chat.erase(r.chat.begin());
    r.chat.emplace_back(entry);
    entry["t"]="chat";
    broadcast(r,entry);
  } else if (t=="name") {
    auto name=clean(str(m,"name"),24);
    if (name.empty()) return;
    c.name=name;
    if (!c.host && r.host) r.host->wire.message({{"t","viewer-name"},{"id",c.id},{"name",name}});
  } else if (t=="direct" && c.host) {
    auto dest=r.viewers.find(str(m,"to"));
    if (dest==r.viewers.end()) return;
    auto& v=*dest->second;
    if (!plays(v,str(m,"profile"))) return unsupported(v,c,m);
    auto tag=str(m,"session");
    if (tag.empty() || tag.size()>64) return;
    auto info=relay.create(r.code,v.id,cfg.directPort);
    v.mediaId=field(info,"session").to_number<uint32_t>();
    v.mediaTag=tag;
    v.mediaProfile=str(m,"profile");
    v.offered=false;
    v.wire.message(info);
    info["viewer"]=v.id;
    w.message(info);
  }
}
void Rooms::sweep(Time now) {
  auth.sweep(now);
  joins.sweep(now);
  registrations.sweep(now);
  for (auto it=rooms.begin(); it!=rooms.end();) {
    auto current=it++;
    if (now>=current->second.expires) {
      close(current->second,"timeout");
      pendingExpirySave=true;
    }
  }
  // Expiry cannot wait for a writable disk. Retry the current snapshot on later sweeps.
  if (pendingExpirySave && save()) pendingExpirySave=false;
}
}
