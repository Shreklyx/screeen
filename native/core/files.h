// Screen Share native core – files between two computers, over the channel of a control session (bulk.h). Two roles:
//
//   the Asker   at the computer that controls. Every choice is made there; it keeps each transfer's notes on its disk, so that
//               it goes on after a lost connection, another way, or the app's end.
//   the Keeper  at the computer that is controlled. Its owner says which folders may be reached and which way files may go;
//               that is looked at for every question, every file and every piece. It trusts nothing it is asked: a place is a
//               folder of the owner's, the way in it a row of names – never a path –, each step from the open folder before.
//
// Both live on the thread of the app's Exchange (exchange.h), one of each for all sessions. Neither knows a socket: what they
// write goes into a Wire, what comes is given to said() and came().
//
// What they say to each other (JSON, one record each, in the Talk stream; contents: file_move.h's records in Data):
//
//   {hello: 1, os, name}                          both, first; the keeper's says what is allowed, and again when that changes:
//                                                 {…, files, why, places: [{id, name, path, read, write, free, most}]}
//   {q, do: list|find, place, way, hidden, text}  → {q, rows: [[name, kind, "size", modified, hidden, way?]…]}… {q, end, path, free}
//   {q, do: folder, place, way, name}             → {q, end, name}         {q, do: stop}: no more of it
//   {q, do: forget, id}                           the transfer is given up: what is half there is removed
//                                                 (any of them: {q, no: why})
//   a transfer has a number in this connection (x) and an id of its own for good (32 hex):
//   to the keeper      {x, do: put, id, place, way}  {x, rows}…  {x, have: [[from, to]…]}…  {x, do: listed, items}
//                      → {x, same: [[i, "size", modified, why]…]}…  {x, say: looked, path, free, most, part: [i, "bytes"]}
//                      {x, one: [[i, skip|replace|both, name]…]}…  {x, do: go}  → {x, say: ready, part: [i, "bytes", sha]}
//                      the files; meanwhile → {x, safe: [i, "bytes"]}  {x, done: [i, sha, name]}  {x, bad: [i, why, again]}
//   from the keeper    {x, do: get, id, place, way}  {x, names}…  {x, do: walk}  → {x, found, bytes}…  {x, rows}…  {x, left}…
//                      {x, say: listed, items}   (going on: {x, do: get, …, again}  {x, rows}…  {x, do: listed, items})
//                      {x, want: [[from, to]…]}…  {x, do: give, part: [i, "bytes", sha]}  → the files; {x, do: again|skip, i}
//   both               {x, do: end, files, sha}  → {x, say: end, files, sha}: both ends made the summary for themselves
//                      {x, do: leave}: not now; what is there stays             {x, no: why}: the keeper has ended it
#pragma once

#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "bulk.h"
#include "disk.h"
#include "file_list.h"
#include "file_move.h"
#include "json.h"
#include "net.h"

namespace ss::files {

using Tell = std::function<void(const Json& event)>; // to the app: {type: "files", what: …} (see engine.h)
using Way = std::vector<std::string>;                // folders' names, from a place on

/* ------------------------------------------------ one end of a connection's channel */

class Wire {
 public:
  struct Out { // (to the engine, whose thread is another one)
    std::function<void(int channel, Bulk::Stream stream, Bytes record)> write;
    std::function<void(int channel, size_t below)> askRoom; // … → room(), when less than this waits to go
    std::function<void(int channel, size_t bytes)> release; // a Data record is done with
    std::function<void(int channel, uint32_t p, bool go, const std::string& why)> pasted; // (clip.h: a paste may go there now, or not)
  };
  Wire(Loop& loop, Out out, int channel) : channel(channel), loop_(loop), out_(std::move(out)) {}
  Wire(const Wire&) = delete;
  Wire& operator=(const Wire&) = delete;
  const int channel;

  void talk(const Json& message);
  /** The same message as often as it takes for all of `rows` (its member `key`). */
  void talkAll(const Json& message, const char* key, const Json& rows);

  /** Contents that came. They wait here for the disk, however slow it is; what is said meanwhile does not wait with them. */
  void came(Bytes record);
  std::function<void(const Bytes& record)> take; // … each, when it is its turn
  /** The connection is over: what came of it is still taken, as far as the disk is quick about it. */
  void takeRest();

  /** Whatever comes in many records, each when it is its turn: asked for the next one as long as there is room. */
  struct Next {
    Bulk::Stream stream = Bulk::Data;
    Bytes record;
  };
  using Source = std::function<Sending::Step(size_t piece, Next& next)>;
  void add(uint32_t x, Source source);
  void drop(uint32_t x) { sources_.erase(x); }
  bool has(uint32_t x) const { return sources_.count(x) != 0; }

  /** So many bytes of all that was written are gone (their four bytes of length and all). */
  void room(uint64_t gone);

 private:
  void write(Bulk::Stream stream, Bytes record);
  void again();
  void turn();
  void pump();
  Loop& loop_;
  Out out_;
  std::deque<Bytes> in_;
  std::map<uint32_t, std::shared_ptr<Source>> sources_;
  uint32_t last_ = 0; // (whose turn it was)
  uint64_t written_ = 0, gone_ = 0;
  double goneAt_ = 0, rate_ = 0; // bytes a ms, as they went lately
  bool asked_ = false, again_ = false, flowing_ = false; // (flowing: without a pause since goneAt_)
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

/* ------------------------------------------------ what outlives the app */

/** Notes about one transfer: lines of JSON in a file, only ever added to. Whoever has it open has the transfer: another window
 *  of the app (on Windows a program of its own), or the always-available agent, leaves it alone meanwhile. */
class Notes {
 public:
  /** Goes on with the file of this name, or begins it; nothing when it cannot be (busy: somebody has it). */
  static std::unique_ptr<Notes> open(const std::string& folder, const std::string& name, bool* busy = nullptr);
  void add(const Json& line, bool now = false); // (now: it is on the disk when this returns)
  /** The lines there are; a last one that is not whole is not given. False: there is no such file. */
  static bool read(const std::string& folder, const std::string& name, const std::function<void(const Json& line)>& each);
  /** Its last whole line (null: none). */
  static Json last(const std::string& folder, const std::string& name);
  static std::vector<disk::Entry> all(const std::string& folder, const std::string& ending);
  static void remove(const std::string& folder, const std::string& name);
  static bool rename(const std::string& folder, const std::string& from, const std::string& to);

 private:
  disk::File file_;
  uint64_t at_ = 0;
  double flushedAt_ = 0;
};

struct Setup {
  std::string notes;    // the folder for the notes (its whole path); "": nothing outlives the app
  std::string os, name; // this computer's
  bool asks = true;     // false: only its owner's other devices ask here (the always-available agent)
  double keepDays = 14; // the keeper: what is half here, and nobody came back for, is removed after so long
  double cleanAfterMs = 20000; // … first looked for so long after the start
  // tests: the disk as if it were almost full, or slow
  std::function<std::optional<uint64_t>(const disk::Dir&)> freeBytes;
  std::function<void(size_t bytes)> writing;
};

/* ------------------------------------------------ looking for a name in a folder and all below */

class Search {
 public:
  Search(disk::Dir top, const std::string& text, bool hidden);
  /** Goes on for so long; true: that was all (or as many as anybody reads). */
  bool step(double ms, const std::function<void(const Way& way, const disk::Entry& one)>& found);

 private:
  disk::Dir top_;
  std::string text_;
  bool hidden_;
  std::deque<Way> next_; // folders still to be looked into, the nearest first
  size_t found_ = 0;
};

/* ------------------------------------------------ the one whose computer it is */

struct Place {
  std::string id, name, path;
  bool read = false, write = false; // files may go from here; … may come here
};
struct Policy {
  bool files = false;
  std::vector<Place> places;
  static Policy from(const Json& j);
};

/** Where something of this computer is, as the owner's folders go (place empty: in none of them). */
struct Where {
  std::string place;
  Way way; // (its folder's)
  std::string name;
  bool folder = false;
  uint64_t size = 0;
};
/** The names from `top` on, of a path in it or below; false: it is somewhere else. Only by what they are called. */
bool below(const std::string& path, const std::string& top, Way& way);

class Keeper {
 public:
  Keeper(Loop& loop, Tell tell, Setup setup);
  ~Keeper();
  void policy(Policy p);
  /** A device's connection (one that may ask at all: its key was proven, it is nobody's guest); allowed: now. The wire is
   *  there until closed(). */
  void opened(Wire& wire, const std::string& device, const std::string& name, bool allowed);
  void allowed(int channel, bool yes);
  void closed(int channel);
  void said(int channel, const Json& m);
  void came(int channel, const Bytes& record);
  /** The owner ends this one here, now. */
  void stop(const std::string& id);
  void tellApp();
  /** A file or a folder that this device may have (somebody copied it here); … a folder that it may put files into, as the
   *  way in it: why not, else "" (off, control, outside, denied, …). Nothing outside the owner's folders is even opened. */
  Where readable(int channel, const std::string& path) const;
  const char* writable(int channel, const std::string& path, Where& at) const;

 private:
  struct Job;
  struct Caller;
  enum class Right { Any, Read, Write };
  Json hello(const Caller& c) const;
  const Place* place(const std::string& id) const;
  disk::Dir folder(const Json& place, const Json& way, Right right, const char*& no) const;
  const char* find(int channel, const std::string& path, Right right, disk::Dir& there, Where& at) const;
  void question(Caller& c, const Json& m);
  void transfer(Caller& c, const Json& m);
  void begin(Caller& c, uint32_t x, const Json& m);
  void listed(Caller& c, Job& j, const Json& m);
  void give(Caller& c, Job& j, const Json& m);
  void send(Caller& c, Job& j);
  bool step(Caller& c, Job& j);                     // true: it has more to do
  void end(Caller& c, uint32_t x, const char* why); // (nullptr: as it was asked)
  void check(Caller& c);                            // … ends what is not allowed any more
  void again();
  void turn();
  void changed();
  void clean();
  void removeHalf(const std::string& notes);
  Loop& loop_;
  Tell tell_;
  Setup setup_;
  Policy policy_;
  std::map<int, std::unique_ptr<Caller>> callers_;
  bool turning_ = false, telling_ = false;
  int cleanTimer_ = 0;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

/* ------------------------------------------------ the one who asks */

class Asker {
 public:
  Asker(Loop& loop, Tell tell, Setup setup);
  ~Asker();
  /** The channel to a computer (its device's key: a transfer goes on only with the computer it was begun with); the wire is
   *  there until closed(). */
  void opened(Wire& wire, const std::string& host);
  void closed(int channel);
  void said(int channel, const Json& m);
  void came(int channel, const Bytes& record);
  /** The app's (see exchange.h). */
  void ask(const Json& request);

 private:
  struct Transfer;
  struct Peer { // a computer there is a channel to
    Wire* wire;
    std::string host;
    Json hello; // what it said is allowed (null: nothing yet)
  };
  enum class State { Queue, Listing, Looking, Asking, Preparing, Moving, Ending, Waiting, Paused, Done, Failed, Cancelled };
  static const char* word(State s);
  static bool active(State s) { return s >= State::Listing && s <= State::Ending; }
  static bool over(State s) { return s >= State::Done; }
  Transfer* find(const std::string& id);
  Transfer* byNumber(int channel, double x);
  /** The one of this key; "": the only one there is. */
  Peer* peer(const std::string& host);
  void onTransfer(Transfer& t, const Json& m);
  void local(const Json& request);
  void make(const Json& request);
  const char* mayNot(const Transfer& t); // why it cannot go on now ("": it can)
  void schedule();
  void start(Transfer& t); // from the beginning, or from where it was
  void startPut(Transfer& t);
  void startGet(Transfer& t);
  void sendList(Transfer& t);
  void listed(Transfer& t);
  bool lookHere(Transfer& t);
  void looked(Transfer& t, std::optional<uint64_t> room);
  void asks(const Transfer& t);
  void tellThere(const Peer& p);
  void choose(Transfer& t, const Json& request);
  void go(Transfer& t);
  void move(Transfer& t, const std::optional<Part>& part);
  void send(Transfer& t);
  bool step(Transfer& t); // true: it has more to do
  void fileDone(Transfer& t, size_t i, const std::string& sha, const std::string& name);
  void fileBad(Transfer& t, size_t i, const std::string& why, bool again);
  void settle(Transfer& t); // what became of the files that came last
  void allMarked(Transfer& t);
  void suspend(Transfer& t, State s, const std::string& why);
  void finish(Transfer& t, State s, const std::string& why);
  void cancel(Transfer& t);
  void forget(const std::string& id);
  void forgetHere(Transfer& t);
  void look();
  bool loadAll(Transfer& t, const std::string& ending) const;
  void prune();
  Json describe(const Transfer& t) const;
  void changed();
  void tellApp();
  void again();
  void turn();
  Loop& loop_;
  Tell tell_;
  Setup setup_;
  std::map<int, Peer> peers_; // by the channel's number
  std::vector<std::unique_ptr<Transfer>> all_;
  std::map<int, std::unique_ptr<Search>> searches_; // (here: by the app's number)
  std::map<std::string, std::string> toForget_;     // given up while nobody was there to be told: the transfer, whose
  uint32_t nextX_ = 0;
  bool turning_ = false, telling_ = false;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
std::string randomHex(size_t bytes);

/** What a list or a search tells of one: [name, "f" | "x" | "d" | "l" (a link) | "o", "size", modified, hidden]. */
Json rowOf(const disk::Entry& e);
Json wayOf(const Way& way);
/** A folder reached step by step from an open one. */
disk::Dir step(disk::Dir from, const Way& way, disk::Error& e);
/** [[from, to]…] of the indexes that have it, in their order. */
Json ranges(size_t n, const std::function<bool(size_t)>& has);
/** False: they are not that (each index once, all of them below n). */
bool eachIn(const Json& ranges, size_t n, const std::function<void(size_t)>& each);

}  // namespace ss::files
