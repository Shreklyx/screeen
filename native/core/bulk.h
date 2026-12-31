// Screen Share native core – what must arrive whole (files, the clipboard), over packets that may be lost. The picture, the
// sound and the mouse go on as they are: a late one of those is worth nothing. A file's every byte counts, but none is in a
// hurry – so it goes behind all of them, and takes only what the line has left.
//
// Each side has two streams to the other: Talk (what is asked and answered, small: first) and Data (contents). A stream is
// a row of records; each arrives once, whole and in order. The packets (types BULK and BULK_ACK of direct.cpp, sealed as
// all the others) carry pieces of a stream, by their place in it – 64 bits, so nothing here ends at 4 GiB, or at a TiB.
//
//   BULK      what (1: the stream; bit 7: only a question, no piece), 3 zeros, the sender's clock (4, µs), the packet's own
//             number (8, from 1), the piece's place in the stream (8), the piece
//   BULK_ACK  how many runs (1), 3 zeros, how much later than its clock said the newest packet arrived, by the receiver's
//             (4, µs – of use only against its own least), how long ago (4, µs), the newest packet's number (8), then for
//             both streams: up to where all of it is here (8), up to where the sender may go (8); then the runs of packets
//             that arrived, the newest first: how many are missing between it and the newer run (4), how many it has (4)
//
// Every packet has a number of its own, also when it carries a piece again: what an answer is about is never in doubt.
//
// How fast: by the time packets take on their way, compared with the least they took lately. A queue on the way of more than
// a few ms (at most kBusyMs while there is a picture, kQuietMs without one; less on a short way – see target()) slows it
// down, long before the line would lose packets: so the picture and the mouse do not wait behind a file. A few lost packets
// (Wi-Fi) do not, many do – and from then on the queue is kept shorter than the one that ran over.
//
// Memory: what waits to be sent is the app's to keep small (waiting(), kept()); what arrived and is not taken yet is bounded
// by the window it told – neither grows with the file. The other end is not trusted: whatever it sends, no more is kept.
//
// No socket, no clock, no thread in here: the time is given, the packets are handed over (direct.cpp; the tests: a network
// that is only counted). The browser's: public/bulk.js, the same on the wire.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <vector>

#include "bytes.h"

namespace ss {

class Bulk {
 public:
  enum Stream : uint8_t { Talk = 0, Data = 1 };
  static constexpr int kStreams = 2;
  static constexpr size_t kHead = 24, kAckHead = 52, kRuns = 64;
  static constexpr size_t kAckMax = kAckHead + kRuns * 8;
  // the biggest record: an answer, a piece of a file (with its own few bytes in front)
  static constexpr size_t kTalkMax = 64 * 1024, kDataMax = 256 * 1024 + 64;
  static constexpr size_t kFirstWindow = 64 * 1024; // how far one may go before the other end has said anything
  static constexpr double kBusyMs = 8, kQuietMs = 30, kLeastMs = 1.5; // (the queue on the way: at most, and what is always allowed)

  struct Limits {
    size_t talkWindow = 1 << 20, dataWindow = 16 << 20; // what is kept of what the other end sends (room for two records at least)
    uint64_t startAt = 0;                               // tests: the streams begin this far in (both ends the same)
  };
  struct Events { // (none of them may end this object: the owner does that later)
    std::function<void(const uint8_t* body, size_t n)> send; // a BULK packet
    std::function<void(const uint8_t* body, size_t n)> ack;  // a BULK_ACK one
    /** One record, whole and in order. A Data one counts against the window until release(). */
    std::function<void(Stream s, Bytes record)> record;
    /** The other end does not keep to the rules above: nothing more is taken from it, or sent to it. */
    std::function<void()> broken;
  };

  explicit Bulk(Events ev) : Bulk(std::move(ev), Limits()) {}
  Bulk(Events ev, Limits limits);
  Bulk(const Bulk&) = delete;
  Bulk& operator=(const Bulk&) = delete;

  /* ---- sending (after each of these: pump) */
  /** One record, 1 … kTalkMax / kDataMax bytes; false: another size, or the channel is broken. */
  bool write(Stream s, Bytes record);
  /** What was written and is not on its way yet (bytes): the app writes the next piece of a file when this is small. */
  size_t waiting(Stream s) const { return size_t(out_[s].end - out_[s].next); }
  size_t waiting() const { return waiting(Talk) + waiting(Data); }
  /** … and all that is kept: also what is on its way, until it is confirmed. */
  size_t kept(Stream s) const { return size_t(out_[s].end - out_[s].base); }

  /* ---- receiving */
  void onPacket(const uint8_t* body, size_t n, double now);
  void onAck(const uint8_t* body, size_t n, double now);
  /** A Data record of n bytes is done with (on the disk): there is room for as much more. */
  void release(size_t n);

  /** Sends what is due, at most `budget` packets; how many ms until there is more to do (0: at once; -1: nothing is). */
  double pump(double now, int budget = 48);

  /** The most of a stream that one packet takes on the way in use: over UDP what fits, in the WebSocket more. */
  void setPiece(size_t bytes);
  /** The picture, the sound or the mouse uses the line now (or not). */
  void setBusy(bool busy) { busy_ = busy; }
  /** Another way is in use: how long packets take there, and how many fit, is not known yet. */
  void moved();

  struct Stats {
    uint64_t sent = 0, again = 0, received = 0, twice = 0; // packets: sent, of them pieces sent again; got, of them for nothing
    uint64_t bytesConfirmed = 0;                           // of Data, records' lengths and all
    double rtt = 0, queue = 0;                             // ms
    size_t cwnd = 0, inFlight = 0;                         // bytes
    size_t early = 0;                                      // pieces that wait for one before them
  };
  Stats stats() const;
  bool broken() const { return broken_; }

 private:
  using Ranges = std::map<uint64_t, uint64_t>; // from → to, apart from each other
  struct Chunk {
    uint64_t at;
    Bytes data;
  };
  struct Out {
    uint64_t base = 0, next = 0, end = 0; // confirmed up to; sent for the first time up to; written up to
    uint64_t limit = 0;                   // how far the other end lets us go
    std::deque<Chunk> chunks;
    Ranges confirmed; // … beyond base
    Ranges lost;      // to be sent again
  };
  struct In {
    uint64_t next = 0, released = 0, told = 0; // handed on up to; done with up to; the window's end as last told
    size_t window = 0, longest = 0;            // (longest: a record's most)
    std::map<uint64_t, Bytes> early;           // what waits for something missing before it
    uint8_t head[4] = {};
    size_t headGot = 0, want = 0; // the record coming in: its length's bytes so far, then its own
    Bytes record;
  };
  struct Sent {
    uint64_t at;
    uint32_t len; // (0: a question)
    uint8_t stream, state; // state: 0 on its way, 1 confirmed, 2 taken for lost
    double time;
  };
  struct Run {
    uint64_t from, to; // (both are in it)
  };

  static void add(Ranges& r, uint64_t from, uint64_t to);
  static void cut(Ranges& r, uint64_t from, uint64_t to);
  double target() const; // the queue that may be on the way, ms
  double loop() const;   // from a packet to its answer, ms
  double way() const;    // … without the queue
  double rate() const; // bytes a ms
  size_t piece() const;
  bool pick(uint8_t& stream, uint64_t& at, size_t& len, bool& again) const;
  bool blocked() const;
  void transmit(uint8_t what, uint64_t at, size_t len, double now);
  void copyOut(const Out& o, uint64_t at, uint8_t* to, size_t len) const;
  void confirm(uint8_t stream, uint64_t from, uint64_t to);
  void lose(Sent& s);
  void findLost(double now);
  void forgetSent(double now);
  void roundEnd(double now);
  void nextRound(double now);
  void lessAtOnce();
  double carried(double now) const; // what the line brought lately, bytes a ms
  void onDelay(uint32_t delay, double now);
  void setCwnd(double bytes);
  double timeout() const;
  bool note(uint64_t number);
  void sendAck(double now);
  void keep(Stream s, uint64_t at, const uint8_t* d, size_t n);
  void take(Stream s, const uint8_t* d, size_t n);
  void freed(In& in, size_t n);
  void fail();
  uint64_t windowEnd(const In& in) const { return in.released + in.window; }

  Events ev_;
  Out out_[kStreams];
  In in_[kStreams];
  bool broken_ = false, busy_ = false;
  size_t mostPiece_ = 1100;
  Bytes packet_; // the one being sent

  // sending
  uint64_t firstPn_ = 1, nextPn_ = 1, newest_ = 0; // sent_'s first one; the next one's number; the newest confirmed
  std::deque<Sent> sent_;
  size_t inFlight_ = 0;
  double srtt_ = 0, rttVar_ = 0, rtt_ = 0; // with the time an answer waits at the other end; rtt_: without
  uint32_t reorder_ = 3;                   // so many newer ones confirmed before one is taken for lost
  double lossAt_ = 0;                      // when the next one is, by its age (0: none)
  int backoff_ = 0, asked_ = 0; // questions without an answer; … without the room that was asked for
  double heardAt_ = 0, sentAt_ = 0;
  // how much may be on its way
  double cwnd_;
  bool slow_ = true, limited_ = false; // the first, fast growth; all that was allowed was on its way in this round
  uint64_t roundPn_ = 1;               // a round ends when this one is confirmed
  size_t roundConfirmed_ = 0, roundLost_ = 0;
  double roundAt_ = 0, roundBytes_ = 0, roundQueue_ = 0; // since when, how much was confirmed, the longest queue in it
  double brought_[2] = {};                               // the last two rounds' speed, bytes a ms
  double depth_ = 1e9, depthAt_ = 0;                     // the queue that ran over (ms), and when
  // the time on the way: relative (the two clocks are not the same), against the least of the last two spans
  bool haveDelay_ = false;
  uint32_t delayRef_ = 0;
  double delays_[4] = {}, least_[2] = {}, leastAt_ = 0, queue_ = 0, touchedAt_ = 0, drainUntil_ = 0;
  uint32_t delayCount_ = 0;
  // no bursts: as many bytes at once as the rate gives in a moment
  double tokens_ = 0, tokensAt_ = 0;

  // receiving
  std::vector<Run> runs_; // the packets that are here, by number; the newest first
  uint32_t delay_ = 0;
  double newestAt_ = 0, ackSince_ = 0;
  int ackCount_ = 0; // packets not answered yet
  bool ackNow_ = false;
  Stats st_;
};

}  // namespace ss
