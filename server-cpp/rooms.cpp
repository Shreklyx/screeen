#include "server.h"
#include <algorithm>
#include <ctime>

namespace sc {
static const std::string profile = "slp1-flac-f32-v1";
static bool validProfile(const std::string& value) {
  constexpr std::string_view prefix="slp2-flac-f32-v1-";
  return value==profile || (value.starts_with(prefix) && value.size()==prefix.size()+76 &&
    value.find_first_not_of("0123456789abcdef",prefix.size())==value.npos);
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
Rooms::Rooms(const Config& cfg,Relay& relay):cfg(cfg),relay(relay),signing(signKey(cfg)) {
  auto file=cfg.dataDir/"rooms.json";
  if (cfg.dataDir.empty() || !std::filesystem::exists(file)) return;
  auto db=parse(readFile(file,1<<20));
  if (!db || !field(*db,"rooms").is_array()) throw std::runtime_error("invalid room store");
  for (auto& entry : field(*db,"rooms").as_array()) {
    if (!entry.is_object()) throw std::runtime_error("invalid room entry");
    auto& e=entry.as_object();
    auto code=str(e,"code");
    auto& access=field(e,"access");
    if (!validCode(code) || rooms.size()>=100 || rooms.contains(code) ||
        !(access.is_null() || (access.is_object() && validAccess(access.as_object()))))
      throw std::runtime_error("invalid persisted room or access hash");
    auto& room=rooms[code];
    room.code=code;
    room.access=access;
    room.permanent=true;
  }
}
void Rooms::save() {
  if (cfg.dataDir.empty()) return;
  Array entries;
  for (auto& [code,r]:rooms) if (r.permanent) entries.emplace_back(Object{{"code",code},{"access",r.access}});
  atomicWrite(cfg.dataDir/"rooms.json",json::serialize(Object{{"rooms",entries}}));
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
  if (r.permanent) {
    r.permanent=false;
    try { save(); } catch (...) { r.permanent=true; throw; }
  }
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
  bool resumed=validCode(code) && equal(b64(mac(signing,"room|"+code),true),str(resume,"token"));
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
  bool created=!rooms.contains(code);
  if (created && rooms.size()>=100) return error(c,"full");
  auto& room=rooms[code];
  room.code=code;
  auto oldPermanent=room.permanent;
  auto oldAccess=room.access;
  try {
    if (field(m,"permanent").is_bool()) room.permanent=yes(m,"permanent");
    if (field(m,"access").is_string()) {
      auto pw=limitedPassword(str(m,"access"));
      if (pw.empty()) room.access=nullptr;
      else if (room.access.is_null() || !checkPassword(room.access.as_object(),pw)) room.access=hashPassword(pw);
    }
    if (oldPermanent!=room.permanent || oldAccess!=room.access) save();
  } catch (...) {
    room.permanent=oldPermanent;
    room.access=oldAccess;
    if (created) rooms.erase(code);
    throw;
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
  room.expires=Time::max();
  c.room=code;
  c.host=true;
  Array viewers;
  for (auto& [id,v]:room.viewers) viewers.emplace_back(Object{{"id",id},{"name",v->name},{"caps",v->caps}});
  c.wire.message({{"t","hosted"},{"code",code},{"token",b64(mac(signing,"room|"+code),true)},
    {"permanent",room.permanent},{"access",!room.access.is_null()},{"iceServers",iceServers(cfg)},
    {"live",room.live},{"viewers",viewers},{"direct",true},{"name",c.name},{"chat",room.chat}});
  broadcast(room,{{"t","host-back"},{"live",room.live}},false);
  count(room);
}
void Rooms::join(Client& c,const Object& m) {
  if (joins.limited(c.wire.ip,true)) return error(c,"rate");
  auto code=lower(str(m,"code")).substr(0,6);
  auto it=rooms.find(code);
  if (it==rooms.end()) return error(c,"notfound");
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
  leave(c);
  c.caps=nullptr;
  if (field(m,"caps").is_object()) {
    auto& caps=object(m,"caps");
    Object safe;
    for (auto key:{"surround","direct"}) if (yes(caps,key)) safe[key]=true;
    if (validProfile(str(caps,"profile"))) safe["profile"]=str(caps,"profile");
    c.caps=safe;
  }
  c.room=code;
  c.name=clean(str(m,"name"),24);
  if (c.name.empty()) c.name="Néző "+std::to_string(++r.viewerSeq);
  r.viewers[c.id]=&c;
  c.wire.message({{"t","joined"},{"id",c.id},{"code",code},{"iceServers",iceServers(cfg)},{"live",r.live},
    {"hostPresent",bool(r.host)},{"name",c.name},{"chat",r.chat}});
  if (r.host) r.host->wire.message({{"t","viewer"},{"id",c.id},{"caps",c.caps},{"name",c.name}});
  count(r);
}
static bool capable(Client& viewer) {
  return viewer.caps.is_object() && yes(viewer.caps.as_object(),"direct") && validProfile(str(viewer.caps.as_object(),"profile"));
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
    if (it==r.viewers.end() || (type!="stats" && type!="direct-offer" && type!="unsupported")) return;
    target=it->second;
  } else {
    if (to!="host" || !r.host || (type!="recall" && type!="stats" && type!="direct-answer" && type!="direct-fail")) return;
    target=r.host;
  }
  if (type=="direct-offer" || type=="direct-answer") {
    auto& viewer=c.host?*target:c;
    if (!c.host && (!viewer.offered || viewer.mediaTag!=str(d,"session"))) return;
    auto advertised=str(d,"profile");
    auto codec=advertised==profile?"SLP1":"SLP2";
    if (!capable(viewer) || advertised!=str(viewer.caps.as_object(),"profile") || str(d,"codec")!=codec)
      return unsupported(viewer,*r.host,d);
    if (!viewer.mediaId || viewer.mediaTag!=str(d,"session") || advertised!=viewer.mediaProfile) return;
    if (c.host && field(d,"udp")!=viewer.mediaId) return;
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
    else close(r,"closed");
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
    if (!capable(v) || str(m,"profile")!=str(v.caps.as_object(),"profile")) return unsupported(v,c,m);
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
    if (now>=current->second.expires) close(current->second,"timeout");
  }
}
}
