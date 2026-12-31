// Screen Share native core – what goes between two computers in a control session besides its picture, its sound and the
// input: files (files.h). One of it for the whole app: it outlives the sessions, a transfer goes on in the next one.
//
// It has a thread of its own: the disk may take its time, the picture and the mouse do not wait for it. The app asks and is
// told from any thread's point of view the same way: requests are handed over, events come from that thread. A session's
// engine opens a channel here when both ends have said that they can (engine.cpp), and hands on what comes and goes.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "bulk.h"
#include "files.h"
#include "json.h"
#include "net.h"

namespace ss {

class Exchange {
 public:
  /** tell: {type: "files", what: …} – on this one's own thread:
   *    there      {host, files, why, os, name, places: [{id, name, path, read, write, free, most, no}]}  what the computer
   *                 at the other end of a session lets this one do. files false – why: off (its owner has not switched it
   *                 on), control (its owner is asked first: ask for control), offline, old (its app does not know this yet)
   *    answer     {ask, rows, end, path, free, name, no, more}  to list / find / folder; more than one until `end` or `no`.
   *                 A row: [name, "f" file | "x" program | "d" folder | "l" link | "o" other, "size", modified, hidden, way?]
   *                 (this computer's drives: [name, "v", "free", 0, false, path])
   *    made       {ask, id}   refused {ask, no}             put, get: it is a transfer now – or not, and why
   *    transfers  {list: [{id, put, name, more, host, hostName, placeName, there, here, way, state, why, files, done, bad,
   *                 skipped, left, "bytes", "safe", at, ended, now, rate, leftMs}]}  all of them, whenever something changed
   *                 state: queue listing looking asking preparing moving ending waiting paused done failed cancelled
   *    ask        {…as above, list: [[i, path, "size", modified, "size there", modified there, same|kind|big]], count,
   *                 "need", "free", short}  names that are taken there, or too little room: `choose`, before anything is written
   *    details    {id, bad: [[path, why]…], left: [[path, why]…], leftMore}      sums {id, to, files, no}
   *    host       {list: [{id, device, put, name, path, files, done, "bytes", "safe", at}]}  what others do here now */
  Exchange(files::Setup setup, files::Tell tell);
  ~Exchange();
  Exchange(const Exchange&) = delete;
  Exchange& operator=(const Exchange&) = delete;

  /* the app's */
  /** {do: list | find, ask, host, place, way, hidden, text} – or of this computer: {…, here: path}; {do: folder, …, name};
   *  (here: "" – its drives); {do: stop, ask}; {do: put, ask, host, from: [paths], place, way};
   *  {do: get, ask, host, names, place, way, to: path};
   *  {do: choose, id, one: [[i, skip | replace | both, name?]…], rest: skip | replace | both};
   *  {do: pause | go | cancel | retry | forget | details, id}; {do: sums, id, to: path};
   *  {do: state}: there, transfers, ask and host once more, as they are now */
  void ask(const Json& request);
  /** What this computer's owner lets the devices that come in do: {files, places: [{id, name, path, read, write}]}. */
  void policy(const Json& p);
  /** This computer's owner ends this transfer here. */
  void stop(const std::string& id);

  /* a session engine's */
  /** The channel is open at both ends; its number here. keeper: this is the computer that is controlled – peer: the key of
   *  the device that controls it (proven), its name, and whether it may do anything now. Else peer is the computer's key. */
  int open(files::Wire::Out port, bool keeper, const std::string& peer, const std::string& name = "", bool allowed = true);
  void allowed(int channel, bool yes);
  void record(int channel, Bulk::Stream stream, Bytes record);
  void room(int channel, uint64_t gone);
  /** … and is no more: when this returns nothing of the port is called again. */
  void close(int channel);
  /** The other end's app does not have this (yet). */
  void tooOld(const std::string& host);

  Loop& loop() { return loop_; } // (tests)

 private:
  struct Channel {
    std::unique_ptr<files::Wire> wire;
    bool keeper;
  };
  Loop loop_;
  files::Setup setup_;
  files::Tell tell_;
  std::unique_ptr<files::Keeper> keeper_;
  std::unique_ptr<files::Asker> asker_;
  std::map<int, Channel> channels_;
  std::mutex mu_; // (ports_, last_: any thread's)
  std::map<int, files::Wire::Out> ports_;
  int last_ = 0;
};

}  // namespace ss
