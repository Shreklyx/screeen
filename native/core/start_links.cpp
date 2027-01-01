#include "start_links.h"

#include "../common/computers.h"

namespace ss::power {

std::shared_ptr<void> quietly(EngineConfig config, const std::string& room, std::function<void(const std::string& why)> says) {
  config.quiet = true;
  config.followRoomKind = true; // (a control room makes it a control session: this device's key goes with it)
  EngineCallbacks cb;
  cb.event = [says = std::move(says)](const Json& e) {
    if (e["type"].str("") == "view-state") says(e["picture"].b(false) ? "" : e["text"].str(""));
  };
  auto engine = std::make_shared<Engine>(std::move(config), std::move(cb));
  engine->join(room);
  return engine;
}

void Links::account(const Json& account, std::set<std::string> taken) {
  std::map<std::string, Computer> now;
  const std::string own = account["computer"].str("");
  if (account["computers"].isArray())
    for (const Json& c : account["computers"].items()) {
      const std::string id = c["id"].str("");
      if (id.empty() || now.size() >= home::kMaxComputers) continue;
      Computer& to = now[id];
      to.online = c["online"].b(false), to.own = id == own;
      for (const home::Room& r : home::roomsOf(c)) // (the always-available one is the first)
        if (to.room.empty() && panel::controlKind(r.kind)) to.room = r.code;
    }
  for (const auto& was : computers_)
    if (!now.count(was.first)) setup_.ask(Json::object().set("do", "power").set("host", was.first).set("forget", true));
  for (const auto& c : now) {
    const auto was = computers_.find(c.first);
    if (was == computers_.end() || was->second.online != c.second.online) setup_.ask(Json::object().set("do", "power").set("host", c.first).set("online", c.second.online));
  }
  computers_ = std::move(now);
  std::set<std::string> approved;
  if (account["devices"].isArray())
    for (const Json& d : account["devices"].items())
      if (d["approved"].b(false)) approved.insert(d["id"].str(""));
  if (approved != approved_)
    for (auto& l : links_)
      if (!l.second.says.empty()) l.second.room.clear(); // (who was not let in may be now: anew)
  approved_ = std::move(approved);
  this->taken(std::move(taken));
}

void Links::taken(std::set<std::string> taken) {
  taken_ = std::move(taken);
  settle();
}

void Links::look(const std::string& host, bool yes) {
  if (yes) looked_.insert(host);
  else looked_.erase(host);
  settle();
}

void Links::wake(const std::string& host) {
  mayHelp_.clear();
  for (const auto& c : computers_)
    if (c.first != host && c.second.online && !c.second.own && !c.second.room.empty() && !links_.count(c.first) && !taken_.count(c.first) && mayHelp_.size() < setup_.helpers) mayHelp_.insert(c.first);
  help_.clear();
  waking_ = host;
  settle();
  setup_.ask(Json::object().set("do", "power").set("host", host).set("wake", true).set("help", double(mayHelp_.size())));
}

void Links::told(const Json& of) {
  if (waking_.empty() || of["host"].str("") != waking_ || !of["wake"].isObject()) return;
  if (of["wake"]["state"].str("") == "asked") { // (this device is not on its network, or its system sends nothing)
    if (!help_.empty() || mayHelp_.empty()) return;
    help_.swap(mayHelp_);
  } else {
    waking_.clear(), help_.clear(), mayHelp_.clear();
  }
  settle();
}

bool Links::online(const std::string& host) const {
  const auto c = computers_.find(host);
  return c != computers_.end() && c->second.online;
}

std::string Links::says(const std::string& host) const {
  const auto l = links_.find(host);
  return l == links_.end() ? "" : l->second.says;
}

void Links::settle() {
  auto room = [&](const std::string& host) -> std::string {
    const auto c = computers_.find(host);
    if (c == computers_.end() || c->second.own || taken_.count(host) || (!looked_.count(host) && !help_.count(host))) return "";
    return c->second.room;
  };
  std::set<std::string> over;
  for (auto l = links_.begin(); l != links_.end();) {
    if (l->second.room == room(l->first)) {
      ++l;
      continue;
    }
    if (!l->second.says.empty()) over.insert(l->first);
    l = links_.erase(l);
  }
  std::set<std::string> wanted = looked_;
  wanted.insert(help_.begin(), help_.end());
  for (const std::string& host : wanted) {
    const std::string to = room(host);
    if (to.empty() || links_.count(host)) continue;
    Link& l = links_[host];
    l.room = to, l.number = ++number_;
    l.connection = setup_.open(to, [this, host, number = l.number, alive = alive_](const std::string& why) {
      if (!*alive) return;
      const auto it = links_.find(host);
      if (it == links_.end() || it->second.number != number || it->second.says == why) return;
      it->second.says = why;
      if (setup_.changed) setup_.changed(host);
    });
  }
  for (const std::string& host : over)
    if (setup_.changed) setup_.changed(host);
}

}  // namespace ss::power
