#include "server.h"
#include <algorithm>
#include <ctime>
#include <cstdio>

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
Rooms::Rooms(const Config& cfg,Relay& relay):cfg(cfg),relay(relay),signing(signKey(cfg)) {
  auto file=cfg.dataDir/"rooms.json";
  if (cfg.dataDir.empty() || !std::filesystem::exists(file)) return;
  auto db=parse(readFile(file,1<<20));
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
      (r.permanent ? permanent : temporary).emplace_back(std::move(entry));
    }
    atomicWrite(cfg.dataDir/"rooms.json",json::serialize(Object{
      {"version",2},{"rooms",permanent},{"temporary",temporary}}));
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
  clients.erase(it);
}
void Rooms::close(Room& r,const char* why) {
  auto code=r.code;
  relay.remove(code);
  if (r.host) { r.host->host=false; r.host->room.clear(); }
  for (auto& [id,v]:r.viewers) {
    v->room.clear();
    v->wire.message({{"t","closed"},{"reason",why}});
  }
  rooms.erase(code);
}
void Rooms::leave(Client& c) {
  if (c.room.empty()) return;
  auto& room=rooms.at(c.room);
  if (c.host) {
    room.host=nullptr;
    room.expires=room.permanent ? Time::max() : Clock::now()+10min;
    relay.remove(c.room);
    broadcast(room,{{"t","host-away"}});
  } else {
    room.viewers.erase(c.id);
    relay.remove(c.room,c.id);
    if (room.host) room.host->wire.message({{"t","viewer-left"},{"id",c.id}});
    count(room);
  }
  c.room.clear();
  c.host=false;
  c.mediaId=0;
  c.offered=false;
}
void Rooms::host(Client& c,const Object& m) {
  auto& resume=object(m,"resume");
  std::string code=lower(str(resume,"code"));
  auto existing=rooms.find(code);
  bool resumed=existing!=rooms.end() && Clock::now()<existing->second.expires &&
    equal(tokenFor(existing->second),str(resume,"token"));
  if (!resumed) {
    if (!cfg.hostPassword.empty()) {
      auto pw=str(m,"password");
      if (pw.empty()) return error(c,"auth");
      if (auth.limited(c.wire.ip,false)) return error(c,"rate");
      if (!equal(hash(pw),hash(cfg.hostPassword))) {
        auth.limited(c.wire.ip,true);
        return error(c,"auth");
      }
    }
    const std::string alphabet="abcdefghjkmnpqrstuvwxyz23456789";
    do {
      code=randomBytes(6);
      for (auto& ch:code) ch=alphabet[static_cast<unsigned char>(ch)%alphabet.size()];
    } while (rooms.contains(code));
  }
  bool created=!resumed;
  if (created && rooms.size()>=100) return error(c,"full");
  auto& room=rooms[code];
  room.code=code;
  auto oldPermanent=room.permanent;
  auto oldAccess=room.access;
  auto oldKind=room.kind;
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
    if ((created || oldPermanent!=room.permanent || oldAccess!=room.access || oldKind!=room.kind) && !save())
      throw std::runtime_error("room write failed");
  } catch (...) {
    room.permanent=oldPermanent;
    room.access=oldAccess;
    room.kind=oldKind;
    if (created) rooms.erase(code);
    return error(c,"storage");
  }
  // a room that became a control room: those in it without a device key go (they came in to watch)
  if (oldKind!=room.kind && controlKind(room.kind)) {
    std::vector<Client*> out;
    for (auto& [id,v]:room.viewers) if (v->device.empty()) out.push_back(v);
    for (auto* v:out) {
      leave(*v);
      v->wire.message({{"t","closed"},{"reason","kind"}});
    }
  }
  if (c.room!=code || !c.host) leave(c);
  c.name=clean(str(m,"name"),24);
  if (c.name.empty()) c.name=room.host && !room.host->name.empty()?room.host->name:"Megosztó";
  if (auto previous=room.host; previous && previous!=&c) {
    relay.remove(code);
    previous->wire.message({{"t","replaced"}});
    previous->room.clear();
    previous->host=false;
  }
  room.host=&c;
  room.awaitingHost=false;
  room.expires=Time::max();
  c.room=code;
  c.host=true;
  Array viewers;
  for (auto& [id,v]:room.viewers) viewers.emplace_back(Object{{"id",id},{"name",v->name},{"caps",v->caps}});
  c.wire.message({{"t","hosted"},{"code",code},{"token",tokenFor(room)},{"closeAck",true},
    {"permanent",room.permanent},{"access",!room.access.is_null()},{"iceServers",iceServers(cfg)},
    {"live",room.live},{"viewers",viewers},{"direct",true},{"codecs",Array{"HEVC","SLP1","SLP2"}},
    {"name",c.name},{"chat",room.chat},{"kind",room.kind}});
  broadcast(room,{{"t","host-back"},{"live",room.live}},false);
  count(room);
}
void Rooms::join(Client& c,const Object& m) {
  if (joins.limited(c.wire.ip,true)) return error(c,"rate");
  auto code=lower(str(m,"code")).substr(0,6);
  auto it=rooms.find(code);
  if (it==rooms.end() || it->second.awaitingHost || Clock::now()>=it->second.expires) return error(c,"notfound");
  auto& r=it->second;
  if (!r.access.is_null()) {
    if (auth.limited(c.wire.ip,false)) return error(c,"rate");
    auto pw=str(m,"access");
    if (!checkPassword(r.access.as_object(),pw)) {
      if (!pw.empty()) auth.limited(c.wire.ip,true);
      return error(c,"access");
    }
  }
  if (r.viewers.size()>=20) return error(c,"full");
  auto device=str(m,"device");
  if (!validDeviceKey(device)) device.clear();
  // a control room: devices only (a guest's code or link opens nothing here)
  if (controlKind(r.kind) && device.empty()) return error(c,"device");
  leave(c);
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
  c.wire.message({{"t","joined"},{"id",c.id},{"code",code},{"iceServers",iceServers(cfg)},{"live",r.live},
    {"hostPresent",bool(r.host)},{"name",c.name},{"chat",r.chat},{"kind",r.kind}});
  if (r.host) r.host->wire.message({{"t","viewer"},{"id",c.id},{"caps",c.caps},{"name",c.name}});
  count(r);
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
  if (t=="host") return host(c,m);
  if (t=="join") return join(c,m);
  if (c.room.empty()) return;
  auto& r=rooms.at(c.room);
  if (t=="signal" && bytes<=32*1024) return signal(c,r,m);
  if (t=="state" && c.host) {
    r.live=yes(m,"live");
    broadcast(r,{{"t","state"},{"live",r.live}},false);
  } else if (t=="close" && c.host) {
    if (r.permanent && !yes(m,"forget")) leave(c);
    else if (!save(&r)) return error(c,"storage");
    else close(r,"closed");
    if (yes(m,"ack")) w.message({{"t","close-ok"}});
  } else if (t=="leave" && !c.host) leave(c);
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
