#include "routes.h"

#include <algorithm>
#include <cstring>

#include "crypto.h"

namespace ss {

namespace {

const double kQuick = 100, kSlow = 2000; // between two rounds: while searching, and after
const double kSeldom = 10000;            // a way that never answered, after the first minute
const double kBeat = 100, kBeatTcp = 500; // the way in use, between the rounds
const size_t kKept = 5;                  // answers a way's time is the middle one of
const double kLocalMs = 10;              // a local address slower than this at its best is a VPN's

/** What a way costs besides its time (ms): one through the server only when it saves more than this, the WebSocket only
 *  when there is nothing else (what is lost on it stops everything behind it). */
double extra(Routes::By by) {
  switch (by) {
    case Routes::By::Direct: return 0;
    case Routes::By::Relay: return 6;
    case Routes::By::Turn: return 8;
    default: return 1e6;
  }
}

double cost(const Routes::Route& r) { return r.rtt() + extra(r.by); }

/** How long an answer may take before the probe counts as unanswered. */
double patience(const Routes::Route& r) { return r.answers ? std::clamp(2 * r.rtt() + 60, 120.0, 600.0) : 600.0; }

int overdue(const Routes::Route& r, double t) {
  const double wait = patience(r);
  int n = 0;
  for (double at : r.silent) n += t - at > wait;
  return n;
}

}  // namespace

double Routes::Route::rtt() const {
  if (took.empty()) return 1e6;
  std::vector<double> v(took.begin(), took.end());
  std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
  return v[v.size() / 2];
}

const char* Routes::Route::kind() const {
  switch (by) {
    case By::Relay: return "relay";
    case By::Turn: return "turn";
    case By::Tcp: return "tcp";
    default: return local && (answers < int(kKept) || least < kLocalMs) ? "lan" : "internet";
  }
}

Routes::Entry* Routes::find(const std::string& address, uint16_t port, By by) {
  for (auto& r : routes_)
    if (r->by == by && r->port == port && r->address == address) return r.get();
  return nullptr;
}

Routes::Entry* Routes::byNumber(int number) {
  for (auto& r : routes_)
    if (r->number == number) return r.get();
  return nullptr;
}

bool Routes::add(const std::string& address, uint16_t port, By by, bool local, double t) {
  if (find(address, port, by)) return false;
  size_t told = 0;
  for (auto& r : routes_) told += !r->seen;
  if (told >= kMaxTold) return false;
  auto r = std::make_unique<Entry>();
  r->address = address;
  r->port = port;
  r->by = by;
  r->local = local;
  r->since = t;
  r->number = ++numbers_;
  routes_.push_back(std::move(r));
  return true;
}

bool Routes::came(const std::string& address, uint16_t port, By by, bool local, double t) {
  if (find(address, port, by)) return false;
  // room for it: the one seen longest ago that is not in use goes
  size_t seen = 0;
  auto oldest = routes_.end();
  for (auto it = routes_.begin(); it != routes_.end(); ++it) {
    if (!(*it)->seen) continue;
    seen++;
    if (it->get() != used_ && (oldest == routes_.end() || (*it)->since < (*oldest)->since)) oldest = it;
  }
  if (seen >= kMaxSeen) {
    if (oldest == routes_.end() || t - (*oldest)->since < 1000) return false; // (new ones all the time: not a network's doing)
    routes_.erase(oldest);
  }
  auto r = std::make_unique<Entry>();
  r->address = address;
  r->port = port;
  r->by = by;
  r->local = local;
  r->seen = true;
  r->since = t;
  r->number = ++numbers_;
  routes_.push_back(std::move(r));
  search(t, 1500);
  return true;
}

void Routes::search(double t, double ms) {
  if (startedAt_ < 0) startedAt_ = t;
  if (t >= searchUntil_) nextRound_ = std::min(nextRound_, t);
  searchUntil_ = std::max(searchUntil_, t + ms);
}

void Routes::restart(double t) {
  used_ = nullptr;
  sent_.clear();
  for (auto& r : routes_) {
    r->answers = r->ahead = 0;
    r->least = 1e9;
    r->took.clear();
    r->rounds.clear();
    r->silent.clear();
  }
  startedAt_ = t;
  nextRound_ = t;
  searchUntil_ = t + 10000;
}

void Routes::clear() {
  used_ = nullptr;
  sent_.clear();
  routes_.clear();
  searchUntil_ = alertUntil_ = -1e9;
}

void Routes::ask(Entry& r, double t, bool round, std::vector<Ask>& out) {
  Ask a;
  a.address = r.address;
  a.port = r.port;
  a.by = r.by;
  randomBytes(a.id.data(), a.id.size());
  sent_.push_back({a.id, r.number, t, round});
  while (sent_.size() > 1024 || (!sent_.empty() && t - sent_.front().at > 10000)) sent_.pop_front();
  r.asked = t;
  r.silent.push_back(t);
  if (r.silent.size() > 16) r.silent.erase(r.silent.begin() + 1); // (the first one stays: since when it is silent)
  out.push_back(std::move(a));
}

Routes::Change Routes::use(Entry* r, double t, Change why) {
  used_ = r;
  changedAt_ = t;
  for (auto& o : routes_) o->ahead = 0;
  return why;
}

/** At a round's start: is there a way that has been clearly faster than the one in use, a few rounds long? */
Routes::Change Routes::better(double t) {
  if (!used_) return Change::None;
  const double now = cost(*used_), margin = std::max(0.5, 0.15 * used_->rtt());
  Entry* best = nullptr;
  for (auto& r : routes_) {
    if (r.get() == used_) continue;
    // straight to the other end instead of through somebody: as soon as it answers for sure
    const bool straight = r->by == By::Direct && used_->by != By::Direct;
    const bool answers = int(r->took.size()) >= (straight ? 2 : 3) && !overdue(*r, t);
    r->ahead = answers && cost(*r) + margin < now ? r->ahead + 1 : 0;
    if (r->ahead >= (straight ? 1 : 3) && (!best || cost(*r) < cost(*best))) best = r.get();
  }
  // (not back and forth: ways that take turns at being the faster one are the same to us)
  if (!best || t - changedAt_ < (t - startedAt_ < 10000 ? 300 : 10000)) return Change::None;
  return use(best, t, Change::Better);
}

/** Has the way in use died? It is silent – and another one answers what was asked after that. */
Routes::Change Routes::dead(double t) {
  if (!used_) return Change::None;
  const int gone = overdue(*used_, t);
  if (!gone) return Change::None;
  if (t >= alertUntil_) nextRound_ = std::min(nextRound_, t);
  alertUntil_ = t + 1000;
  if (gone < 3) return Change::None;
  if (used_->silent.size() >= 6) search(t, 1000); // (for long: the ones that never answered too)
  const double from = used_->silent.front();
  Entry* best = nullptr;
  for (auto& r : routes_) {
    if (r.get() == used_) continue;
    const auto after = std::count_if(r->rounds.begin(), r->rounds.end(), [&](double at) { return at >= from; });
    if (after >= 2 && (!best || cost(*r) < cost(*best))) best = r.get();
  }
  return best ? use(best, t, Change::Dead) : Change::None;
}

Routes::Change Routes::tick(double t, const Usable& usable, std::vector<Ask>& out) {
  if (startedAt_ < 0) return Change::None;
  Change change = dead(t);
  if (t >= nextRound_) {
    if (change == Change::None) change = better(t);
    const bool searching = t < searchUntil_, alert = t < alertUntil_;
    // (on time even when this turn of the loop was late: the rounds do not drift apart)
    nextRound_ = t + (searching || alert ? kQuick : kSlow);
    for (auto& r : routes_) {
      if (!usable(*r)) continue;
      if (!r->answers && !searching && (alert || (t - startedAt_ > 60000 && t - r->asked < kSeldom))) continue;
      ask(*r, t, true, out);
    }
  }
  if (used_ && usable(*used_) && t - used_->asked >= (used_->by == By::Tcp ? kBeatTcp : kBeat)) ask(*used_, t, false, out);
  return change;
}

Routes::Change Routes::answered(const uint8_t* id, double t) {
  auto it = std::find_if(sent_.begin(), sent_.end(), [&](const Sent& s) { return !std::memcmp(s.id.data(), id, s.id.size()); });
  if (it == sent_.end()) return Change::None;
  const Sent s = *it;
  sent_.erase(it);
  Entry* r = byNumber(s.route);
  if (!r) return Change::None;
  const double took = std::max(0.0, t - s.at);
  const bool first = !r->answers++;
  r->least = std::min(r->least, took);
  while (!r->silent.empty() && r->silent.front() <= s.at) r->silent.pop_front();
  if (s.round) {
    r->took.push_back(took);
    r->rounds.push_back(s.at);
    if (r->took.size() > kKept) r->took.pop_front();
    if (r->rounds.size() > kKept) r->rounds.pop_front();
  }
  if (!used_) return use(r, t, Change::First);
  // a way that just opened: a few more questions tell whether it is the better one
  if (first && r != used_) search(t, 1000);
  return Change::None;
}

bool Routes::silent(double t) const { return used_ && overdue(*used_, t) > 0; }

bool Routes::udpAnswers(double t) const {
  for (auto& r : routes_)
    if (r->by != By::Tcp && r->answers && overdue(*r, t) < 3) return true;
  return false;
}

}  // namespace ss
