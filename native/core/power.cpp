#include "power.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "../common/power_rules.h"
#include "clock.h"

namespace ss::power {

using files::Notes;

namespace {
constexpr char kState[] = "start.state", kKnown[] = "start.known", kNew[] = "start.new";
constexpr size_t kMostText = 160, kMostValues = 200, kMostNets = 16, kMostHosts = 64;
constexpr size_t kMostValueBytes = 24 * 1024; // (all of it goes in one message: 64 KiB)
constexpr double kClockMs = 5000; // two clocks, or one before and after a start, may differ by so much
constexpr double kWokenMs = 5 * 60e3, kWokenSoonMs = 90e3; // a computer that was woken is there by then; … when it does not say by what

double wall() { return double(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }

/** Text of another computer's: whole characters, none that turns a line around, not endless. */
std::string tidy(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size() && out.size() < kMostText;) {
    const uint8_t c = uint8_t(s[i]);
    const size_t n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
    bool whole = n && i + n <= s.size();
    for (size_t k = 1; whole && k < n; ++k) whole = (uint8_t(s[i + k]) & 0xC0) == 0x80;
    if (!whole) {
      ++i;
      continue;
    }
    const std::string one = s.substr(i, n);
    i += n;
    if (c < 0x20 || c == 0x7F || (n == 2 && c == 0xC2 && uint8_t(one[1]) < 0xA0) || (n == 3 && one[0] == '\xE2' && ((one[1] == '\x80' && uint8_t(one[2]) >= 0x8B && (uint8_t(one[2]) < 0x90 || uint8_t(one[2]) >= 0xA8) && uint8_t(one[2]) != 0xAF) || (one[1] == '\x81' && uint8_t(one[2]) >= 0xA0)))) continue;
    out += one;
  }
  return out;
}

void take(Json& to, const Json& from, std::initializer_list<const char*> keys, Json::Type type) {
  for (const char* key : keys) {
    const Json& v = from[key];
    if (v.type() != type) continue;
    if (type == Json::Type::String) to.set(key, tidy(v.str()));
    else if (type != Json::Type::Number || std::isfinite(v.num())) to.set(key, v);
  }
}

/** What was looked up on a computer, and nothing else that may be in it: it comes from there, or from a file. */
Json tidyFacts(const Json& f) {
  if (!f.isObject()) return Json();
  Json out = Json::object();
  take(out, f, {"at", "started"}, Json::Type::Number);
  take(out, f, {"maker", "model", "version", "family", "body", "boardMaker", "board", "boardVersion", "biosMaker", "biosVersion", "biosDate", "biosRelease", "boot", "startedBy", "service"}, Json::Type::String);
  take(out, f, {"secure", "right", "firmware"}, Json::Type::Bool);
  if (f["power"].isObject()) {
    Json p = Json::object();
    take(p, f["power"], {"s3", "s4", "hiber", "s0ix", "fast"}, Json::Type::Bool);
    out.set("power", p);
  }
  if (f["console"].isObject()) {
    Json c = Json::object();
    take(c, f["console"], {"amt", "controller"}, Json::Type::Bool);
    out.set("console", c);
  }
  if (f["woke"].isObject()) {
    Json w = Json::object();
    take(w, f["woke"], {"at"}, Json::Type::Number);
    take(w, f["woke"], {"by", "from"}, Json::Type::String);
    out.set("woke", w);
  }
  if (f["nets"].isArray()) {
    Json nets = Json::array();
    for (const Json& n : f["nets"].items()) {
      if (nets.size() >= kMostNets) break;
      Json one = Json::object();
      take(one, n, {"name", "mac", "kind"}, Json::Type::String);
      take(one, n, {"up", "can", "armed"}, Json::Type::Bool);
      Json v4 = Json::array();
      for (const Json& a : n["v4"].items())
        if (v4.size() < 8 && a.isString()) v4.push(tidy(a.str()));
      nets.push(one.set("v4", v4));
    }
    out.set("nets", nets);
  }
  if (f["values"].isArray()) {
    Json values = Json::array();
    size_t bytes = 0;
    for (const Json& v : f["values"].items()) {
      if (v.size() != 3) continue;
      Json one = Json::array();
      for (const Json& s : v.items()) one.push(tidy(s.str("")));
      if ((bytes += one.dump().size()) > kMostValueBytes || values.size() >= kMostValues) break;
      values.push(one);
    }
    out.set("values", values);
  }
  return out;
}

Json tidyTrials(const Json& t) {
  Json out = Json::object();
  for (const char* which : {"restart", "firmware", "wake", "poweron"}) {
    if (!t[which].isObject()) continue;
    Json one = Json::object();
    take(one, t[which], {"asked", "back", "at"}, Json::Type::Number);
    take(one, t[which], {"from"}, Json::Type::String);
    out.set(which, one);
  }
  return out;
}

Json tidyRows(const Json& rows) {
  Json out = Json::array();
  for (const Json& r : rows.items()) {
    if (out.size() >= 16) break;
    const std::string state = r["state"].str("");
    if (state != "yes" && state != "set" && state != "no" && state != "new") continue;
    Json one = Json::object();
    take(one, r, {"id", "state", "why"}, Json::Type::String);
    take(one, r, {"at", "n"}, Json::Type::Number);
    out.push(one);
  }
  return out;
}

Json tidyReport(const Json& r) {
  const Json facts = tidyFacts(r["facts"]);
  if (!facts.isObject()) return Json();
  return Json::object().set("facts", facts).set("trials", tidyTrials(r["trials"])).set("rows", tidyRows(r["rows"]));
}

bool goodX(const std::string& x) { return x.size() == 16 && x.find_first_not_of("0123456789abcdef") == std::string::npos; }
bool goodHow(const std::string& how) { return how == "windows" || how == "firmware"; }

/** The whole file is written anew, and takes the old one's place when it is on the disk. */
void write(const std::string& folder, const char* name, const Json& what) {
  if (folder.empty()) return;
  Notes::remove(folder, kNew);
  {
    const auto n = Notes::open(folder, kNew);
    if (!n) return;
    n->add(what, true);
  }
  Notes::rename(folder, kNew, name);
}
Json stored(const std::string& folder, const char* name) {
  Json last;
  if (!folder.empty()) Notes::read(folder, name, [&](const Json& line) { last = line; });
  return last;
}
Json of(const char* what) { return Json::object().set("power", what); }
}  // namespace

Json kept(const std::string& folder) {
  const Json s = stored(folder, kState), facts = tidyFacts(s["facts"]);
  if (!facts.isObject()) return Json::object();
  const Json trials = tidyTrials(s["trials"]);
  return Json::object().set("report", Json::object().set("facts", facts).set("trials", trials).set("rows", rows(facts, trials)));
}

Power::Power(Loop& loop, files::Tell tell, Setup setup) : loop_(loop), tell_(std::move(tell)), setup_(std::move(setup)) {
  if (!setup_.send) setup_.send = [](const wake::Net& net, const uint8_t mac[6]) { return wake::send(net, mac); };
  if (!setup_.nets) setup_.nets = [] { return wake::own(); };
  if (setup_.machine.facts) {
    work_.reset(new Loop);
    work_->start(false);
    const Json s = stored(setup_.folder, kState);
    facts_ = tidyFacts(s["facts"]);
    trials_ = tidyTrials(s["trials"]);
    if (setup_.machine.started) started_ = setup_.machine.started();
    const Json& a = s["asked"];
    if (goodX(a["x"].str("")) && goodHow(a["how"].str(""))) {
      Asked& to = started_ > a["at"].num(0) ? back_ : asked_;
      to.x = a["x"].str(), to.how = a["how"].str(), to.at = a["at"].num(0), to.device = a["device"].str("");
      if (&to == &asked_) { // (this program ended, the system did not: whether it is still about to is seen in a moment)
        asked_.stage = "going", asked_.begun = nowMs();
        timer_ = loop_.setTimer(setup_.lookMs, [this] { watch(); }, true);
      }
    }
  }
  recall();
}

Power::~Power() {
  *alive_ = false;
  if (work_) work_->stop();
  if (timer_) loop_.cancel(timer_);
  for (auto& p : peers_)
    if (p.second.timer) loop_.cancel(p.second.timer);
  for (auto& h : hosts_)
    if (h.second.wake.timer) loop_.cancel(h.second.wake.timer);
}

/* ------------------------------------------------ both */

void Power::opened(files::Wire& wire, bool keeper, const std::string& peer, const std::string& name, bool allowed) {
  if (keeper) {
    callers_.insert({wire.channel, Caller{&wire, peer, name, allowed}});
    return;
  }
  const int channel = wire.channel;
  Peer& p = peers_.insert({channel, Peer{&wire, peer}}).first->second;
  Host& h = hosts_[peer];
  h.open = true, h.can = false, h.why = "", h.checking = false;
  wire.talk(of("hello"));
  p.timer = loop_.setTimer(setup_.silentMs, [this, channel] {
    const auto it = peers_.find(channel);
    if (it == peers_.end()) return;
    it->second.timer = 0;
    if (!it->second.told) noPassage(it->second.host, "old");
  });
  tell(peer);
}

void Power::noPassage(const std::string& host, const char* why) {
  for (auto& one : hosts_)
    if (one.second.wake.state == "asked" && one.first != host && one.second.wake.help > 0) --one.second.wake.help, wakeOver(one.first, one.second);
  Host& h = hosts_[host];
  if (h.can) return; // (another session with it has heard better)
  h.open = true, h.why = why;
  tell(host);
}

void Power::allowed(int channel, bool yes) {
  const auto it = callers_.find(channel);
  if (it == callers_.end() || it->second.allowed == yes) return;
  it->second.allowed = yes;
  it->second.wire->talk(there(it->second));
}

void Power::closed(int channel) {
  callers_.erase(channel);
  const auto it = peers_.find(channel);
  if (it == peers_.end()) return;
  const std::string host = it->second.host;
  if (it->second.timer) loop_.cancel(it->second.timer);
  peers_.erase(it);
  for (auto& one : hosts_)
    if (one.second.wake.waits.erase(channel)) wakeOver(one.first, one.second);
  if (peerOf(host)) return; // (another window's session with it)
  Host& h = hosts_[host];
  h.open = h.can = h.checking = h.asked = false;
  h.why = "offline";
  if (h.way.state == "sent") step(h, "unsure"); // (nobody can say whether it got there: it is not asked again)
  else if (h.way.state == "going" || h.way.state == "waits") step(h, "gone");
  else if (h.way.state == "back" || h.way.state == "desk") step(h, "gone"); // (broken off once more)
  tell(host);
}

void Power::said(int channel, const Json& m) {
  const auto p = peers_.find(channel);
  if (p != peers_.end()) return heard(p->second, hosts_[p->second.host], m);
  const auto it = callers_.find(channel);
  if (it == callers_.end()) return;
  Caller& c = it->second;
  const std::string& what = m["power"].str();
  const bool can = setup_.machine.facts && c.allowed;
  if (what == "hello") {
    c.wire->talk(there(c));
    // (what is known of it from before this start is not enough: the networks, what started it)
    if (can && !checking_ && !known_) look();
  } else if (what == "check") {
    if (!can) return c.wire->talk(there(c));
    if (!checking_) look();
  } else if (what == "restart") {
    restart(c, m);
  } else if (what == "seen") {
    if (!can || back_.x.empty() || m["x"].str("") != back_.x) return;
    trials_.set(back_.how == "firmware" ? "firmware" : "restart", Json::object().set("asked", back_.at).set("back", wall()));
    back_ = Asked();
    save();
    tellThere();
  } else if (what == "wake") { // (another computer of the same owner is to be woken, on a network of this one's)
    const std::string x = m["x"].str("");
    if (!goodX(x)) return;
    Json re = of("wake").set("x", x);
    std::string why = "control";
    std::vector<std::string> sent;
    if (c.allowed) sent = sendTo(m["nets"], why);
    if (sent.empty()) return c.wire->talk(re.set("no", why));
    Json names = Json::array();
    for (const std::string& n : sent) names.push(n);
    c.wire->talk(re.set("sent", names));
  } else if (what == "woken") {
    const double ago = m["ago"].num(-1);
    if (!can || ago < 0 || ago > 24 * 3600e3) return;
    wokenBy_ = wall() - ago;
    if (!checking_) look();
  }
}

/* ------------------------------------------------ the computer it is about */

Json Power::report() const {
  if (!facts_.isObject()) return Json();
  return Json::object().set("facts", facts_).set("trials", trials_.isObject() ? trials_ : Json::object()).set("rows", rows(facts_, trials_));
}

Json Power::there(const Caller& c) const {
  const bool can = setup_.machine.facts && c.allowed;
  Json m = of("there").set("can", can).set("os", setup_.os).set("name", setup_.name);
  if (!can) return m.set("why", setup_.machine.facts ? "control" : "system");
  m.set("started", started_).set("locked", locked_).set("checking", checking_);
  if (facts_.isObject()) m.set("report", report());
  if (!asked_.x.empty()) m.set("asked", Json::object().set("x", asked_.x).set("how", asked_.how).set("stage", asked_.stage));
  if (!back_.x.empty()) m.set("back", Json::object().set("x", back_.x).set("how", back_.how));
  return m;
}

void Power::tellThere() {
  for (auto& c : callers_) c.second.wire->talk(there(c.second));
}

void Power::locked(bool yes) {
  if (locked_ == yes) return;
  locked_ = yes;
  if (setup_.machine.facts) tellThere();
}

void Power::look() {
  checking_ = known_ = true;
  tellThere();
  work_->post([this, facts = setup_.machine.facts, alive = alive_] {
    const Json f = facts();
    if (*alive) loop_.post([this, f, alive] { if (*alive) looked(f); });
  });
}

void Power::looked(const Json& f) {
  checking_ = false;
  Json facts = tidyFacts(f);
  if (facts.isObject()) {
    facts_ = facts.set("at", wall());
    if (wokenBy_ > 0) { // somebody asked for it to be woken then: does this computer say that it was?
      const Json& woke = facts_["woke"];
      const std::string by = woke["by"].str("");
      auto soon = [&](double at, double most) { return at >= wokenBy_ - kClockMs && at <= wokenBy_ + most; };
      if (soon(woke["at"].num(0), by == "lan" ? kWokenMs : by.empty() ? kWokenSoonMs : -INFINITY))
        trials_.set("wake", Json::object().set("at", woke["at"]).set("from", woke["from"].str("")));
      else if (soon(started_, kWokenMs) && facts_["startedBy"].str("") == "lan")
        trials_.set("poweron", Json::object().set("at", started_));
    }
    save();
  }
  wokenBy_ = 0;
  tellThere();
}

void Power::restart(Caller& c, const Json& m) {
  const std::string x = m["x"].str(""), how = m["how"].str("");
  if (!goodX(x) || !goodHow(how)) return;
  const bool firmware = how == "firmware";
  auto no = [&](const std::string& why) { c.wire->talk(of("restart").set("x", x).set("stage", "no").set("why", why)); };
  if (!setup_.machine.restart || !setup_.machine.facts) return no("system");
  if (!c.allowed) return no("control");
  if (x == asked_.x || x == back_.x || std::find(used_.begin(), used_.end(), x) != used_.end()) return; // (heard already)
  used_.push_back(x);
  if (used_.size() > 64) used_.erase(used_.begin());
  if (!asked_.x.empty()) return no("busy");
  if (firmware) {
    const Json all = rows(facts_, trials_);
    if (rowOf(all, "firmware")["state"].str("") == "no") return no(rowOf(all, "firmware")["why"].str(""));
    // (once it is in its menu only somebody at the computer gets it out of there, unless it was shown that it can be seen)
    const bool seen = rowOf(all, "picture")["state"].str("") == "yes" && rowOf(all, "keys")["state"].str("") == "yes";
    if (!seen && !m["near"].b(false)) return no("near");
  }
  asked_ = Asked();
  asked_.x = x, asked_.how = how, asked_.stage = "asked", asked_.device = c.device, asked_.at = wall();
  save(); // (before anything happens: this program may be ended at any moment from now on)
  tell_(Json::object().set("type", "power").set("what", "asked").set("device", c.device).set("name", c.name).set("how", how));
  work_->post([this, firmware, x, go = setup_.machine.restart, alive = alive_] {
    const std::string why = go(firmware);
    loop_.post([this, why, x, alive] {
      if (!*alive || asked_.x != x) return;
      if (!why.empty()) return over(why.c_str());
      asked_.stage = "going", asked_.begun = nowMs();
      for (auto& one : callers_) one.second.wire->talk(of("restart").set("x", x).set("stage", "going"));
      if (!timer_) timer_ = loop_.setTimer(setup_.lookMs, [this] { watch(); }, true);
    });
  });
}

void Power::watch() {
  if (asked_.x.empty()) return;
  const bool ending = setup_.machine.ending && setup_.machine.ending();
  const double since = nowMs() - asked_.begun;
  if (ending) {
    asked_.ending = true;
    if (asked_.stage == "waits" || since < setup_.waitsMs) return;
    asked_.stage = "waits";
    for (auto& one : callers_) one.second.wire->talk(of("restart").set("x", asked_.x).set("stage", "waits"));
  } else if (asked_.ending) {
    over("stopped"); // (somebody at the computer, or a program, has stopped it)
  } else if (since > setup_.notBegunMs) {
    over("notbegun");
  }
}

void Power::over(const char* why) {
  const Asked was = asked_;
  asked_ = Asked();
  if (timer_) loop_.cancel(timer_);
  timer_ = 0;
  save();
  if (was.how == "firmware" && setup_.machine.cancel) work_->post(setup_.machine.cancel);
  for (auto& one : callers_) one.second.wire->talk(of("restart").set("x", was.x).set("stage", "no").set("why", why));
}

void Power::save() {
  Json s = Json::object().set("facts", facts_).set("trials", trials_);
  const Asked& a = asked_.x.empty() ? back_ : asked_;
  if (!a.x.empty()) s.set("asked", Json::object().set("x", a.x).set("how", a.how).set("at", a.at).set("device", a.device));
  write(setup_.folder, kState, s);
}

/* ------------------------------------------------ the device that asks */

Power::Peer* Power::peerOf(const std::string& host) {
  for (auto& p : peers_)
    if (p.second.host == host) return &p.second;
  return nullptr;
}

void Power::step(Host& h, const char* state, const char* why) {
  h.way.state = state, h.way.why = tidy(why);
  h.way.times.push_back({state, wall()});
  if (h.way.times.size() > 40) h.way.times.erase(h.way.times.begin() + 1); // (the first one stays: when it was asked for)
}

void Power::heard(Peer& p, Host& h, const Json& m) {
  const std::string& what = m["power"].str();
  if (what == "there") {
    const bool first = !p.told;
    p.told = true;
    if (p.timer) loop_.cancel(p.timer);
    p.timer = 0;
    h.can = m["can"].b(false);
    h.why = h.can ? "" : m["why"].str("") == "control" ? "control" : "system";
    h.os = tidy(m["os"].str("")), h.name = tidy(m["name"].str(""));
    h.locked = m["locked"].b(false), h.checking = m["checking"].b(false);
    if (h.checking || !h.can) h.asked = false;
    const Json report = tidyReport(m["report"]);
    if (report.isObject()) h.report = report, h.told = wall();
    const double before = h.started, now = m["started"].num(0);
    if (now > 0) h.started = now;
    const std::string& way = h.way.state;
    if (h.can && (way == "gone" || way == "unsure" || way == "sent" || way == "going" || way == "waits")) {
      if (m["back"]["x"].str("") == h.way.x || (before > 0 && now > before + 4 * kClockMs)) step(h, h.locked ? "back" : "desk"); // (it has started since)
      else if (m["asked"]["x"].str("") == h.way.x) {
        if (way == "gone" || way == "unsure") step(h, m["asked"]["stage"].str("") == "waits" ? "waits" : "going"); // (only the connection was gone)
      } else if (way == "gone" || way == "unsure") step(h, "no", "stopped");
    } else if (way == "back" && !h.locked) step(h, "desk");
    else if (way == "desk" && h.locked) step(h, "back");
    if (h.can && (h.wake.state == "sent" || h.wake.state == "asked")) { // it is here: was it that? It can say
      h.wake.state = "here";
      if (!(h.wake.here > 0)) h.wake.here = wall();
      p.wire->talk(of("woken").set("ago", std::max(0.0, wall() - h.wake.at)));
    }
    follow(p, h);
    if (report.isObject()) keep();
    if (first)
      for (auto& one : hosts_)
        if (one.second.wake.state == "asked" && one.first != p.host) {
          if (one.second.wake.help > 0) --one.second.wake.help;
          askOthers(one.first, one.second, &p);
        }
  } else if (what == "restart") {
    if (m["x"].str("") != h.way.x || h.way.x.empty()) return;
    const std::string stage = m["stage"].str(""), &way = h.way.state;
    if (way != "sent" && way != "going" && way != "waits") return;
    if (stage == "no") step(h, "no", m["why"].str("").c_str());
    else if ((stage == "going" && way == "sent") || (stage == "waits" && way != "waits")) step(h, stage.c_str());
    else return;
  } else if (what == "wake") { // (this one was asked to wake another)
    for (auto& one : hosts_) {
      Woken& w = one.second.wake;
      if (w.state != "asked" || w.x != m["x"].str("")) continue;
      if (!w.waits.erase(p.wire->channel)) return;
      for (const Json& n : m["sent"].items())
        if (w.nets.size() < kMostNets) w.nets.push_back(tidy(n.str("")));
      if (w.nets.empty()) { // (another one may be on its network)
        const std::string no = m["no"].str("");
        if (w.why != "refused" && (no == "refused" || (no == "control" && w.why != "refusedthere"))) w.why = no == "refused" ? "refusedthere" : "control";
        return wakeOver(one.first, one.second);
      }
      w.by = h.name, w.why = "", w.state = "sent";
      if (w.timer) loop_.cancel(w.timer);
      w.timer = 0;
      return tell(one.first);
    }
    return;
  } else {
    return;
  }
  tell(p.host);
}

/** The first picture of a session that began after the start: that is what was waited for. */
void Power::follow(Peer& p, Host& h) {
  if (!p.picture || !p.told || h.way.state != "desk") return;
  step(h, "seen");
  p.wire->talk(of("seen").set("x", h.way.x));
}

void Power::picture(int channel) {
  const auto it = peers_.find(channel);
  if (it == peers_.end() || it->second.picture) return;
  it->second.picture = true;
  Host& h = hosts_[it->second.host];
  const std::string before = h.way.state;
  follow(it->second, h);
  if (h.way.state != before) tell(it->second.host);
}

void Power::ask(const Json& r) {
  const std::string host = r["host"].str("");
  if (host.empty()) {
    if (r["look"].b(false)) return setup_.machine.facts && !checking_ ? look() : void();
    recall();
    for (const auto& h : hosts_) tell(h.first);
    return;
  }
  if (r["forget"].b(false)) {
    recall(); // (what the others have found out stays)
    putAway(hosts_[host]);
    hosts_.erase(host);
    store();
    return;
  }
  Host& h = hosts_[host];
  Peer* p = peerOf(host);
  if (r["check"].b(false)) {
    if (p && h.can && !h.checking) h.asked = true, p->wire->talk(of("check"));
  } else if (goodHow(r["restart"].str(""))) {
    const std::string& way = h.way.state;
    if (way == "sent" || way == "going" || way == "waits" || way == "gone") return tell(host); // (one at a time)
    h.way = Way();
    h.way.how = r["restart"].str();
    if (!p || !h.can) {
      step(h, "no", !p ? "offline" : h.why.c_str());
    } else {
      h.way.x = files::randomHex(8);
      step(h, "sent");
      Json m = of("restart").set("x", h.way.x).set("how", h.way.how);
      if (r["near"].b(false)) m.set("near", true);
      p->wire->talk(m);
    }
  } else if (r["wake"].b(false)) {
    wakeUp(host, h, int(std::clamp(r["help"].num(0), 0.0, 20.0)));
  } else if (r["online"].isBool()) {
    if (!r["online"].b()) {
      if (p || !h.open) return;
      h.open = h.can = false, h.why = "offline"; // (one with an app from before all this: nobody else tells that it has gone)
    } else {
      if (h.wake.state != "sent" || h.wake.here > 0) return;
      h.wake.here = wall(); // (the account says that it is there; what woke it, it says itself when there is a session)
    }
  } else if (r["done"].b(false)) {
    const std::string& way = h.way.state;
    if (way == "no" || way == "seen" || way == "unsure" || way == "desk" || way == "gone") h.way = Way();
    if (h.wake.state != "asked") putAway(h);
  } else {
    return;
  }
  tell(host);
}

std::vector<std::string> Power::sendTo(const Json& nets, std::string& why) const {
  std::vector<std::string> sent;
  const std::vector<wake::Net> own = setup_.nets();
  bool near = false;
  size_t n = 0;
  for (const Json& net : nets.items()) {
    uint8_t mac[6];
    if (++n > kMostNets) break;
    if (!wake::address(net["mac"].str(""), mac)) continue;
    for (const wake::Net& mine : own)
      for (const Json& theirs : net["v4"].items()) {
        const std::string name = mine.name();
        if (name.empty() || name != theirs.str("")) continue;
        near = true;
        if (setup_.send(mine, mac) && std::find(sent.begin(), sent.end(), name) == sent.end()) sent.push_back(name);
      }
  }
  why = near ? "refused" : "elsewhere";
  return sent;
}

namespace {
/** A computer's adapters: those that can wake it; when it does not say, all of them. */
Json adapters(const Json& facts) {
  Json nets = Json::array();
  for (const Json& n : facts["nets"].items())
    if (n["can"].b(true) && !n["mac"].str("").empty()) nets.push(Json::object().set("mac", n["mac"].str("")).set("v4", n["v4"].isArray() ? n["v4"] : Json::array()));
  return nets;
}
}  // namespace

void Power::putAway(Host& h) {
  if (h.wake.timer) loop_.cancel(h.wake.timer);
  h.wake = Woken();
}

void Power::wakeUp(const std::string& host, Host& h, int help) {
  if (h.wake.state == "asked") return;
  putAway(h);
  Woken& w = h.wake;
  w.at = wall();
  const Json nets = adapters(h.report["facts"]);
  if (!nets.size()) return void((w.state = "no", w.why = "unknown")); // (it was never looked at: nobody knows its adapter's address)
  w.nets = sendTo(nets, w.why);
  if (!w.nets.empty()) return void((w.state = "sent", w.why = ""));
  // other computers of the same owner, that are there: those with a session already, and those the app connects to now
  w.x = files::randomHex(8), w.state = "asked", w.help = help;
  w.timer = loop_.setTimer(setup_.helpMs, [this, host] {
    const auto it = hosts_.find(host);
    if (it == hosts_.end()) return;
    Woken& late = it->second.wake;
    late.timer = 0, late.help = 0;
    late.waits.clear();
    wakeOver(host, it->second);
  });
  askOthers(host, h, nullptr);
}

void Power::askOthers(const std::string& host, Host& h, Peer* one) {
  const Json nets = adapters(h.report["facts"]);
  for (auto& p : peers_) {
    if (p.second.host == host || !p.second.told || (one && one != &p.second)) continue;
    h.wake.waits.insert(p.first), ++h.wake.asked;
    p.second.wire->talk(of("wake").set("x", h.wake.x).set("nets", nets));
  }
  if (h.wake.waits.empty()) return wakeOver(host, h);
  tell(host);
}

void Power::wakeOver(const std::string& host, Host& h) {
  Woken& w = h.wake;
  if (w.state != "asked" || !w.waits.empty() || w.help > 0) return;
  if (w.timer) loop_.cancel(w.timer);
  w.timer = 0, w.state = "no";
  tell(host);
}

void Power::tell(const std::string& host) {
  const Host& h = hosts_[host];
  Json e = Json::object().set("type", "power").set("what", "of").set("host", host).set("open", h.open).set("can", h.can).set("why", h.open ? h.why : "offline");
  e.set("os", h.os).set("name", h.name).set("locked", h.locked).set("checking", h.checking || h.asked);
  if (h.report.isObject()) e.set("report", h.report);
  if (!h.way.state.empty()) {
    Json times = Json::array();
    for (const auto& t : h.way.times) times.push(Json::array().push(t.first).push(t.second));
    e.set("way", Json::object().set("how", h.way.how).set("state", h.way.state).set("why", h.way.why).set("times", times));
  }
  if (!h.wake.state.empty()) {
    Json nets = Json::array();
    for (const std::string& n : h.wake.nets) nets.push(n);
    e.set("wake", Json::object().set("state", h.wake.state).set("why", h.wake.why).set("by", h.wake.by).set("asked", h.wake.asked).set("at", h.wake.at).set("here", h.wake.here).set("nets", nets));
  }
  tell_(e);
}

/** What the notes have of them: another window of the app may have an exchange of its own, and have found out more since. */
void Power::recall() {
  if (!setup_.asks || setup_.folder.empty()) return;
  const Json known = stored(setup_.folder, kKnown);
  size_t n = 0;
  for (const auto& one : known["hosts"].fields()) {
    if (++n > kMostHosts || one.first.size() > 200) break;
    const Json report = tidyReport(one.second["report"]);
    const auto there = hosts_.find(one.first);
    const double told = one.second["told"].num(0);
    if (!report.isObject() || (there != hosts_.end() && there->second.report.isObject() && there->second.told >= told)) continue;
    Host& h = hosts_[one.first];
    h.report = report, h.told = told, h.os = tidy(one.second["os"].str("")), h.name = tidy(one.second["name"].str(""));
    if (h.way.state.empty()) h.started = one.second["started"].num(0); // (a restart is being followed here: by what was heard here)
  }
}

/** What was found out last about each: also there when it is offline, and after the app has started again. */
void Power::keep() {
  recall();
  store();
}

void Power::store() {
  if (!setup_.asks || setup_.folder.empty()) return;
  std::vector<std::pair<double, std::string>> order;
  for (const auto& h : hosts_)
    if (h.second.report.isObject()) order.push_back({h.second.told, h.first});
  std::sort(order.rbegin(), order.rend());
  if (order.size() > kMostHosts) order.resize(kMostHosts);
  Json all = Json::object();
  for (const auto& one : order) {
    const Host& h = hosts_[one.second];
    all.set(one.second, Json::object().set("report", h.report).set("told", h.told).set("os", h.os).set("name", h.name).set("started", h.started));
  }
  write(setup_.folder, kKnown, Json::object().set("hosts", all));
}

}  // namespace ss::power
