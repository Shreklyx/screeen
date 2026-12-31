#include "bulk.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

namespace ss {

namespace {

constexpr size_t kSmall = 1100;            // a piece that goes into any packet
constexpr size_t kOver = Bulk::kHead + 58; // what a packet costs beside its piece: our header, the seal, UDP and IP
constexpr double kFirst = 32 * 1024, kLeastCwnd = 4 * double(kSmall + kOver), kMostCwnd = 64 << 20;
constexpr double kFirstLoopMs = 50;   // until the first answer
constexpr double kSpanMs = 10000;     // the least time on the way: of the last one or two of these
constexpr double kAckMs = 5;          // an answer waits this long for a second packet
constexpr double kMostTimeoutMs = 2000;
constexpr double kMany = 0.02;        // so great a part lost: the line is full (Wi-Fi loses less than that by itself)
constexpr uint64_t kMostGap = 1u << 30; // (packets missing in a row: nobody who keeps to the rules sends that many)
constexpr uint8_t kQuestion = 0x80;

uint32_t micros(double ms) { return uint32_t(uint64_t(ms * 1000)); }
size_t cost(size_t len) { return len ? len + kOver : 0; } // (a question does not count)

}  // namespace

Bulk::Bulk(Events ev, Limits limits) : ev_(std::move(ev)), cwnd_(kFirst) {
  for (int s = 0; s < kStreams; s++) {
    Out& o = out_[s];
    In& in = in_[s];
    o.base = o.next = o.end = in.next = in.released = limits.startAt;
    o.limit = in.told = limits.startAt + kFirstWindow;
    in.longest = s == Talk ? kTalkMax : kDataMax;
    in.window = std::max(s == Talk ? limits.talkWindow : limits.dataWindow, 2 * (in.longest + 4));
  }
}

void Bulk::fail() {
  if (broken_) return;
  broken_ = true;
  for (int s = 0; s < kStreams; s++) {
    out_[s].chunks.clear();
    in_[s].early.clear();
    Bytes().swap(in_[s].record);
  }
  if (ev_.broken) ev_.broken();
}

/* ---- ranges */

void Bulk::add(Ranges& r, uint64_t from, uint64_t to) {
  if (from >= to) return;
  auto it = r.upper_bound(from);
  if (it != r.begin() && std::prev(it)->second >= from) {
    --it;
    from = it->first;
    to = std::max(to, it->second);
    it = r.erase(it);
  }
  while (it != r.end() && it->first <= to) {
    to = std::max(to, it->second);
    it = r.erase(it);
  }
  r.emplace_hint(it, from, to);
}

void Bulk::cut(Ranges& r, uint64_t from, uint64_t to) {
  if (from >= to) return;
  auto it = r.upper_bound(from);
  if (it != r.begin() && std::prev(it)->second > from) --it;
  while (it != r.end() && it->first < to) {
    const uint64_t first = it->first, end = it->second;
    if (first < from) {
      it->second = from;
      ++it;
    } else {
      it = r.erase(it);
    }
    if (end > to) {
      r.emplace_hint(it, to, end);
      return;
    }
  }
}

/* ---- sending */

bool Bulk::write(Stream s, Bytes record) {
  if (broken_ || record.empty() || record.size() > in_[s].longest) return false;
  uint8_t length[4];
  putU32(length, uint32_t(record.size()));
  record.insert(record.begin(), length, length + 4);
  Out& o = out_[s];
  const uint64_t at = o.end;
  o.end += record.size();
  o.chunks.push_back({at, std::move(record)});
  return true;
}

void Bulk::setPiece(size_t bytes) { mostPiece_ = std::max(kSmall, std::min<size_t>(bytes, 60 * 1024)); }

double Bulk::loop() const { return srtt_ > 0 ? std::max(srtt_, 0.5) : kFirstLoopMs; }

double Bulk::way() const { return std::max(0.5, loop() - queue_); }

/** On a short way a short queue does as well: it only has to last until the next answer. Where the queue ran over, it is
 *  kept under that. */
double Bulk::target() const {
  const double most = busy_ ? std::clamp(way() / 4, kLeastMs, kBusyMs) : std::clamp(way() / 2, 2 * kLeastMs, kQuietMs);
  return std::max(kLeastMs, std::min(most, depth_ * 0.6));
}

double Bulk::rate() const { return cwnd_ / loop() * (slow_ ? (busy_ ? 1.5 : 2) : 1.25); }

double Bulk::carried(double now) const {
  const double span = now - roundAt_, here = span > way() / 2 ? roundBytes_ / span : 0;
  return std::max(here, std::max(brought_[0], brought_[1]));
}

/** Big pieces are cheap, but each one is in the way of the picture and the mouse for as long as it takes: 2 ms at most. */
size_t Bulk::piece() const { return std::clamp(size_t(rate() * 2), kSmall, mostPiece_); }

void Bulk::setCwnd(double bytes) { cwnd_ = std::clamp(bytes, kLeastCwnd, kMostCwnd); }

/** The next piece: Talk before Data, what was lost before what is new. */
bool Bulk::pick(uint8_t& stream, uint64_t& at, size_t& len, bool& again) const {
  const size_t most = piece();
  for (int s = 0; s < kStreams; s++) {
    const Out& o = out_[s];
    const uint64_t end = std::min(o.end, o.limit);
    if (!o.lost.empty()) {
      at = o.lost.begin()->first;
      len = size_t(std::min<uint64_t>(most, o.lost.begin()->second - at));
      again = true;
    } else if (o.next < end) {
      at = o.next;
      len = size_t(std::min<uint64_t>(most, end - at));
      again = false;
    } else {
      continue;
    }
    stream = uint8_t(s);
    return true;
  }
  return false;
}

/** The other end has no room (or its word that it has some again was lost). */
bool Bulk::blocked() const {
  for (const Out& o : out_)
    if (o.next < o.end && o.next >= o.limit) return true;
  return false;
}

void Bulk::copyOut(const Out& o, uint64_t at, uint8_t* to, size_t len) const {
  auto it = std::upper_bound(o.chunks.begin(), o.chunks.end(), at, [](uint64_t v, const Chunk& c) { return v < c.at; });
  for (--it; len; ++it) {
    const size_t from = size_t(at - it->at), n = std::min(len, it->data.size() - from);
    std::memcpy(to, it->data.data() + from, n);
    to += n;
    at += n;
    len -= n;
  }
}

void Bulk::transmit(uint8_t what, uint64_t at, size_t len, double now) {
  packet_.resize(kHead + len);
  uint8_t* b = packet_.data();
  putU32(b, uint32_t(what) << 24);
  putU32(b + 4, micros(now));
  putU64(b + 8, nextPn_);
  putU64(b + 16, at);
  if (len) copyOut(out_[what], at, b + kHead, len);
  sent_.push_back({at, uint32_t(len), uint8_t(what & ~kQuestion), 0, now});
  nextPn_++;
  inFlight_ += cost(len);
  tokens_ -= double(cost(len));
  sentAt_ = now;
  st_.sent++;
  ev_.send(b, packet_.size());
}

double Bulk::timeout() const { return std::min(kMostTimeoutMs, std::max(loop() + 4 * rttVar_, 20.0) + kAckMs) * double(1 << std::min(backoff_, 6)); }

double Bulk::pump(double now, int budget) {
  if (broken_) return -1;
  if (ackNow_ || ackCount_ >= 2 || (ackCount_ && now - ackSince_ >= kAckMs)) sendAck(now);
  if (lossAt_ > 0 && now >= lossAt_) findLost(now);

  // nothing is answered, or the other end has had no room for a while (its disk is slow, or its word that it has some was
  // lost): a question, which it answers at once – each one later than the one before, while nothing changes
  auto due = [&](double since) { return since + std::min(timeout() * double(1 << std::min(asked_, 6)), kMostTimeoutMs); };
  double dueAt = due(std::max(sentAt_, heardAt_));
  if ((inFlight_ || blocked()) && now >= dueAt) {
    if (!inFlight_) asked_++;
    transmit(uint8_t(Data | kQuestion), 0, 0, now);
    if (++backoff_ == 3) { // (a line that was cut: it begins again from the start)
      setCwnd(kFirst);
      slow_ = true;
    }
    dueAt = due(now);
  }

  if (!inFlight_ && now - sentAt_ > 1000) { // (after a pause: the line may be another one by now)
    setCwnd(std::min(cwnd_, 4 * kFirst));
    slow_ = true;
  }
  const double r = rate();
  tokens_ = std::min(tokens_ + std::max(0.0, now - tokensAt_) * r, std::max(8 * double(kSmall + kOver), r * 4));
  tokensAt_ = now;
  const bool draining = now < drainUntil_;
  const double allowed = draining ? kLeastCwnd : cwnd_;
  uint8_t stream = 0;
  uint64_t at = 0;
  size_t len = 0;
  bool again = false, more;
  double nextAt = -1;
  while ((more = pick(stream, at, len, again))) {
    if (inFlight_ && double(inFlight_ + cost(len)) > allowed) { // (on when something is confirmed)
      if (draining) nextAt = drainUntil_;
      else limited_ = true;
      break;
    }
    if (tokens_ <= 0) {
      nextAt = now + std::max(0.5, -tokens_ / r);
      break;
    }
    if (budget-- <= 0) {
      nextAt = now;
      break;
    }
    if (again) {
      cut(out_[stream].lost, at, at + len);
      st_.again++;
    } else {
      out_[stream].next += len;
    }
    transmit(stream, at, len, now);
    dueAt = due(now);
  }

  double wait = -1;
  auto by = [&](double when) { wait = wait < 0 ? std::max(0.0, when - now) : std::min(wait, std::max(0.0, when - now)); };
  if (nextAt >= 0) by(nextAt);
  if (ackCount_) by(ackSince_ + kAckMs);
  if (lossAt_ > 0) by(lossAt_);
  if (inFlight_ || blocked()) by(dueAt);
  return wait;
}

/* ---- what the other end says of it */

void Bulk::confirm(uint8_t stream, uint64_t from, uint64_t to) {
  Out& o = out_[stream];
  from = std::max(from, o.base);
  if (from >= to) return;
  cut(o.lost, from, to);
  const uint64_t was = o.base;
  if (from == o.base) o.base = to;
  else add(o.confirmed, from, to);
  while (!o.confirmed.empty() && o.confirmed.begin()->first <= o.base) {
    o.base = std::max(o.base, o.confirmed.begin()->second);
    o.confirmed.erase(o.confirmed.begin());
  }
  while (!o.chunks.empty() && o.chunks.front().at + o.chunks.front().data.size() <= o.base) o.chunks.pop_front();
  if (stream == Data) st_.bytesConfirmed += o.base - was;
}

/** It is sent again – except what came there in another packet. */
void Bulk::lose(Sent& s) {
  s.state = 2;
  inFlight_ -= cost(s.len);
  if (!s.len) return;
  roundLost_++;
  Out& o = out_[s.stream];
  uint64_t from = std::max(s.at, o.base);
  const uint64_t to = s.at + s.len;
  while (from < to) {
    auto it = o.confirmed.upper_bound(from);
    if (it != o.confirmed.begin() && std::prev(it)->second > from) {
      from = std::prev(it)->second;
      continue;
    }
    const uint64_t end = it == o.confirmed.end() ? to : std::min(to, it->first);
    add(o.lost, from, end);
    from = end;
  }
}

/** One is taken for lost when enough newer ones are there, or one newer and it had time enough. */
void Bulk::findLost(double now) {
  lossAt_ = 0;
  const double late = loop() * 1.25 + 1;
  for (size_t i = 0; i < sent_.size() && firstPn_ + i < newest_; i++) {
    Sent& s = sent_[i];
    if (s.state) continue;
    if (newest_ - (firstPn_ + i) >= reorder_ || now - s.time >= late) lose(s);
    else if (lossAt_ <= 0) lossAt_ = s.time + late;
  }
}

void Bulk::forgetSent(double now) {
  const double old = 3 * loop();
  while (!sent_.empty() && sent_.front().state && (sent_.front().state == 1 || now - sent_.front().time > old || sent_.size() > 200000)) {
    sent_.pop_front();
    firstPn_++;
  }
}

/** How long the newest packet took, against the least one took lately: the queue on the way. */
void Bulk::onDelay(uint32_t delay, double now) {
  if (now - touchedAt_ > 2 * kSpanMs) haveDelay_ = false; // (after a long pause the two clocks have gone apart)
  touchedAt_ = now;
  if (!haveDelay_) {
    haveDelay_ = true;
    delayRef_ = delay;
    delayCount_ = 0;
    least_[0] = least_[1] = 0;
    leastAt_ = now;
  }
  const double d = double(int32_t(delay - delayRef_)) / 1000;
  delays_[delayCount_++ % 4] = d;
  if (now - leastAt_ >= kSpanMs) {
    least_[1] = least_[0];
    least_[0] = d;
    leastAt_ = now;
    // a queue that is always there would soon be taken for the way itself: it runs empty once
    if (!slow_) drainUntil_ = now + queue_ + 1.5 * loop();
  }
  least_[0] = std::min(least_[0], d);
  double lately = d; // (one late by chance says nothing)
  for (uint32_t i = 0; i < std::min<uint32_t>(delayCount_, 4); i++) lately = std::min(lately, delays_[i]);
  queue_ = std::max(0.0, lately - std::min(least_[0], least_[1]));
  roundQueue_ = std::max(roundQueue_, queue_);
  if (slow_ && queue_ > target() / 2) { // the line is full: from now on carefully
    lessAtOnce();
    nextRound(now);
  }
}

/** The end of the fast growth: back to what the line really brought (what was allowed has grown on meanwhile). */
void Bulk::lessAtOnce() {
  slow_ = false;
  const double fits = carried(touchedAt_) * (way() + target() / 2);
  setCwnd(std::min(cwnd_ * (way() + target() / 2) / (way() + queue_), fits > 0 ? fits : cwnd_));
}

/** Once in the time a packet and its answer take: more, less or as much. */
void Bulk::roundEnd(double now) {
  const size_t all = roundConfirmed_ + roundLost_;
  const bool many = roundLost_ >= 3 && double(roundLost_) > double(all) * kMany;
  if (now - depthAt_ > kSpanMs && depth_ < 1e6) { // (the line may be another one by now: a little more, now and then)
    depth_ = depth_ < kQuietMs ? depth_ * 1.25 : 1e9;
    depthAt_ = now;
  }
  if (many) {
    depth_ = std::min(depth_, roundQueue_);
    depthAt_ = now;
  }
  const double fits = (way() + target()) / (way() + queue_); // so many times as much: then the queue is what it may be
  if (many && slow_) {
    lessAtOnce();
  } else if (many) {
    setCwnd(cwnd_ * std::min(fits, busy_ ? 0.85 : 0.7));
  } else if (queue_ > target()) {
    setCwnd(cwnd_ * std::max(0.5, fits));
  } else if (limited_) {
    setCwnd(slow_ ? cwnd_ * (busy_ ? 1.5 : 2) : cwnd_ * std::min(1.25, 1 + (fits - 1) / 2) + double(kSmall));
  }
  nextRound(now);
}

void Bulk::nextRound(double now) {
  brought_[1] = brought_[0];
  brought_[0] = now > roundAt_ ? roundBytes_ / std::max(now - roundAt_, way() / 2) : 0;
  roundAt_ = now;
  roundBytes_ = roundQueue_ = 0;
  roundPn_ = nextPn_;
  roundConfirmed_ = roundLost_ = 0;
  limited_ = false;
}

void Bulk::onAck(const uint8_t* b, size_t n, double now) {
  if (broken_) return;
  const size_t runs = n ? b[0] : 0;
  if (!runs || runs > kRuns || n != kAckHead + runs * 8 || (getU32(b) & 0xFFFFFF)) return fail();
  const uint64_t newest = getU64(b + 12);
  if (!newest || newest >= nextPn_) return fail(); // (one that was never sent)
  for (int s = 0; s < kStreams; s++) {
    const uint64_t here = getU64(b + 20 + s * 16), may = getU64(b + 28 + s * 16);
    if (here > out_[s].next || may < here) return fail();
    confirm(uint8_t(s), out_[s].base, here);
    if (may > out_[s].limit) { // (one answer can overtake another)
      out_[s].limit = may;
      asked_ = 0;
    }
  }
  heardAt_ = now;
  backoff_ = 0;
  uint64_t end = newest + 1;
  for (size_t i = 0; i < runs; i++) {
    const uint64_t missing = getU32(b + kAckHead + i * 8), count = getU32(b + kAckHead + i * 8 + 4);
    if (!count || (i ? !missing : missing) || missing + count >= end) return fail();
    end -= missing;
    const uint64_t from = end - count;
    for (uint64_t pn = std::max(from, firstPn_); pn < end; pn++) {
      Sent& s = sent_[size_t(pn - firstPn_)];
      if (s.state == 1) continue;
      if (s.state == 2) reorder_ = std::min(reorder_ * 2, 256u); // (it was only late: more patience)
      else inFlight_ -= cost(s.len);
      s.state = 1;
      if (!s.len) continue;
      confirm(s.stream, s.at, s.at + s.len);
      roundConfirmed_++;
      roundBytes_ += double(cost(s.len));
    }
    end = from;
  }
  if (newest > newest_) {
    newest_ = newest;
    if (newest >= firstPn_) {
      const double took = std::max(0.0, now - sent_[size_t(newest - firstPn_)].time);
      const double there = std::min(took, getU32(b + 8) / 1000.0);
      rtt_ = rtt_ > 0 ? rtt_ + (took - there - rtt_) / 8 : took - there;
      if (srtt_ > 0) {
        rttVar_ += (std::abs(took - srtt_) - rttVar_) / 4;
        srtt_ += (took - srtt_) / 8;
      } else {
        srtt_ = std::max(took, 0.01);
        rttVar_ = took / 2;
      }
      onDelay(getU32(b + 4), now);
    }
  }
  findLost(now);
  if (newest_ >= roundPn_) roundEnd(now);
  forgetSent(now);
}

void Bulk::moved() {
  haveDelay_ = false;
  queue_ = drainUntil_ = srtt_ = rttVar_ = rtt_ = tokens_ = 0;
  brought_[0] = brought_[1] = roundBytes_ = roundQueue_ = 0;
  depth_ = 1e9;
  backoff_ = asked_ = 0;
  slow_ = true;
  setCwnd(std::min(cwnd_, 2 * kFirst));
}

/* ---- receiving */

/** One more packet is here; false: it was already. */
bool Bulk::note(uint64_t pn) {
  if (!runs_.empty() && pn == runs_[0].to + 1) { // (nearly always)
    runs_[0].to = pn;
    return true;
  }
  size_t i = 0;
  while (i < runs_.size() && runs_[i].from > pn) i++;
  if (i < runs_.size() && pn <= runs_[i].to) return false;
  const bool older = i < runs_.size() && runs_[i].to + 1 == pn, newer = i > 0 && runs_[i - 1].from == pn + 1;
  if (older && newer) {
    runs_[i - 1].from = runs_[i].from;
    runs_.erase(runs_.begin() + long(i));
  } else if (older) {
    runs_[i].to = pn;
  } else if (newer) {
    runs_[i - 1].from = pn;
  } else if (i < kRuns) {
    runs_.insert(runs_.begin() + long(i), Run{pn, pn});
    if (runs_.size() > kRuns) runs_.pop_back(); // (what is that old is told by the streams' own places)
    ackNow_ = ackNow_ || i == 0; // something is missing before it: told at once
  }
  return true;
}

void Bulk::onPacket(const uint8_t* b, size_t n, double now) {
  if (broken_) return;
  if (n < kHead || (getU32(b) & 0xFFFFFF)) return fail();
  const bool question = b[0] & kQuestion;
  const uint8_t s = uint8_t(b[0] & ~kQuestion);
  const uint64_t pn = getU64(b + 8), at = getU64(b + 16);
  const size_t len = n - kHead;
  const uint64_t newest = runs_.empty() ? 0 : runs_[0].to;
  if (s >= kStreams || question != !len || !pn || (pn > newest && pn - newest > kMostGap)) return fail();
  In& in = in_[s];
  if (len) {
    if (at > UINT64_MAX - len || at + len > windowEnd(in)) return fail(); // (it was not told that it may go that far)
    // crumbs that wait would take more room than what is in them: as if it had been lost
    if (at > in.next && in.early.size() >= in.window / 512 + 64) return;
  }
  st_.received++;
  if (!ackCount_++) ackSince_ = now;
  if (!note(pn)) {
    st_.twice++;
    return;
  }
  if (pn > newest) {
    newestAt_ = now;
    delay_ = micros(now) - getU32(b + 4);
  }
  if (question) ackNow_ = true;
  else keep(Stream(s), at, b + kHead, len);
}

/** A piece of a stream: handed on when it is the next one, else kept until it is. */
void Bulk::keep(Stream s, uint64_t at, const uint8_t* d, size_t n) {
  In& in = in_[s];
  auto skip = [&](uint64_t to) { // what is before `to` is here already
    const size_t k = size_t(std::min<uint64_t>(n, to - at));
    d += k;
    at += k;
    n -= k;
  };
  if (at < in.next) skip(in.next);
  if (!n) {
    st_.twice++;
    return;
  }
  if (at > in.next) {
    auto it = in.early.upper_bound(at);
    if (it != in.early.begin()) {
      auto before = std::prev(it);
      const uint64_t end = before->first + before->second.size();
      if (end > at) skip(end);
    }
    for (; n && it != in.early.end() && it->first < at + n; ++it) {
      if (it->first > at) in.early.emplace_hint(it, at, Bytes(d, d + (it->first - at)));
      skip(it->first + it->second.size());
    }
    if (n) in.early.emplace_hint(it, at, Bytes(d, d + n));
    return;
  }
  take(s, d, n);
  while (!broken_ && !in.early.empty() && in.early.begin()->first <= in.next) {
    auto piece = in.early.extract(in.early.begin());
    const uint64_t end = piece.key() + piece.mapped().size();
    if (end > in.next) take(s, piece.mapped().data() + (in.next - piece.key()), size_t(end - in.next));
  }
}

/** The next n bytes of a stream: its records are cut out of it. */
void Bulk::take(Stream s, const uint8_t* d, size_t n) {
  In& in = in_[s];
  in.next += n;
  while (n && !broken_) {
    if (in.headGot < 4) {
      in.head[in.headGot++] = *d++;
      n--;
      if (in.headGot < 4) continue;
      in.want = getU32(in.head);
      if (!in.want || in.want > in.longest) return fail();
      in.record.reserve(in.want);
      continue;
    }
    const size_t k = std::min(n, in.want - in.record.size());
    in.record.insert(in.record.end(), d, d + k);
    d += k;
    n -= k;
    if (in.record.size() < in.want) return;
    in.headGot = 0;
    Bytes whole;
    whole.swap(in.record);
    if (s == Talk) freed(in, whole.size());
    ev_.record(s, std::move(whole));
  }
}

void Bulk::freed(In& in, size_t n) {
  in.released = std::min(in.next, in.released + n + 4); // (with its length)
  if (windowEnd(in) - in.told >= in.window / 4) ackNow_ = true;
}

void Bulk::release(size_t n) {
  if (!broken_) freed(in_[Data], n);
}

void Bulk::sendAck(double now) {
  ackCount_ = 0;
  ackNow_ = false;
  if (runs_.empty()) return;
  uint8_t b[kAckMax];
  putU32(b + 4, delay_);
  putU32(b + 8, uint32_t(std::clamp((now - newestAt_) * 1000, 0.0, 4e9)));
  putU64(b + 12, runs_[0].to);
  for (int s = 0; s < kStreams; s++) {
    In& in = in_[s];
    in.told = std::max(in.told, windowEnd(in));
    putU64(b + 20 + s * 16, in.next);
    putU64(b + 28 + s * 16, in.told);
  }
  size_t runs = 0;
  for (; runs < runs_.size(); runs++) {
    const uint64_t missing = runs ? runs_[runs - 1].from - runs_[runs].to - 1 : 0, count = runs_[runs].to - runs_[runs].from + 1;
    putU32(b + kAckHead + runs * 8, uint32_t(missing));
    putU32(b + kAckHead + runs * 8 + 4, uint32_t(std::min<uint64_t>(count, UINT32_MAX)));
    if (count > UINT32_MAX) { // (what is before that was told long ago)
      runs++;
      break;
    }
  }
  putU32(b, uint32_t(runs) << 24);
  ev_.ack(b, kAckHead + runs * 8);
}

Bulk::Stats Bulk::stats() const {
  Stats s = st_;
  s.rtt = rtt_;
  s.queue = queue_;
  s.cwnd = size_t(cwnd_);
  s.inFlight = inFlight_;
  s.early = in_[Talk].early.size() + in_[Data].early.size();
  return s;
}

}  // namespace ss
