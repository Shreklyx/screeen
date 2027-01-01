// Screen Share native core – what goes between two computers in a control session besides its picture, its sound and the
// input: files (files.h), the clipboard (clip.h) and the computer's own start (power.h). One of it for the whole app: it
// outlives the sessions, a transfer goes on in the next one, and a computer that starts again is followed until it is back.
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
#include "clip.h"
#include "files.h"
#include "json.h"
#include "net.h"
#include "power.h"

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
   *    host       {list: [{id, device, put, name, path, files, done, "bytes", "safe", at}]}  what others do here now
   *  {type: "clip", what: …}, with the clipboard (clip::Setup) – of the computer at the other end of a session (host: its key):
   *    there      {host, on, why}             its clipboard and this one's are one now, or why not: off control none
   *    here       {host, kind: files, count}  files were copied here: a paste there copies them
   *    went       {host, kind, …, no}         what was copied here is on its clipboard; no: newer closed board rules
   *    came       {host, kind, …, kept}       what was copied there is on this one's (kept), when that has nothing newer. kind:
   *                 text {signs, lines, rich} · image {width, height, bytes} · files {files: [[place, way, [name…]]…], count,
   *                 folders, "bytes", outside} · other {why: "" closed big many} · broken (it was cut off on its way)
   *    into       {host, count, name, no}     files were pasted there: into this folder (a transfer: made / refused with
   *                 ask "clip"), or why not: front outside denied off control
   *    fetched    {host, kind: files, count, no}  files that were copied there can be pasted here now, by any app (small ones:
   *                 they came by themselves, as a transfer asked for with "paste"); no: newer big failed board
   *    with       {device, name, on}          the controlled computer: this device's clipboard is this one's now
   *  {type: "power", what: …}, of the computers' own start:
   *    of         {host, open, can, why, os, name, locked, checking, report: {facts, rows, trials}, way: {how, state, why, times:
   *                 [[state, ms]…]}, wake: {state, why, by, at, here, nets}}   all there is to know of that computer, each time
   *                 something of it changes. report: what it can (common/power_rules.h), as it was looked up last – also when
   *                 it is not there now; can false – why: offline control system (its app has nothing to look up) old (its app is from before this). way: a
   *                 restart that was asked for from here – sent going waits gone back (locked, or nobody signed in) desk seen ·
   *                 no unsure; wake: sent asked (another computer does it) here · no
   *    asked      {device, name, how}         the controlled computer: this device has it start again now */
  Exchange(files::Setup setup, files::Tell tell, clip::Setup clip = {}, power::Setup power = {});
  ~Exchange();
  Exchange(const Exchange&) = delete;
  Exchange& operator=(const Exchange&) = delete;

  /* the app's */
  /** {do: list | find, ask, host, place, way, hidden, text} – or of this computer: {…, here: path}; {do: folder, …, name};
   *  (here: "" – its drives); {do: stop, ask}; {do: put, ask, host, from: [paths], place, way};
   *  {do: get, ask, host, names, place, way, to: path};
   *  {do: choose, id, one: [[i, skip | replace | both, name?]…], rest: skip | replace | both};
   *  {do: pause | go | cancel | retry | forget | details, id}; {do: sums, id, to: path};
   *  {do: state}: there, transfers, ask and host once more, as they are now;
   *  {do: clip, use: true | false}: this device's own switch; {do: clip, get: true, host}: what is on that one's clipboard;
   *  {do: power, host, check | restart | wake | online | done | forget}: Power::ask */
  void ask(const Json& request);
  /** What this computer's owner lets the devices that come in do: {files, places: [{id, name, path, read, write}], clipboard}. */
  void policy(const Json& p);
  /** This computer's owner ends this transfer here. */
  void stop(const std::string& id);

  /* a session engine's */
  /** The channel is open at both ends; its number here. keeper: this is the computer that is controlled – peer: the key of
   *  the device that came in (proven), its name, whether it may do anything now, and whether it may control this computer: who
   *  only watches neither looks into its start nor has it start again. Else peer is the computer's key. */
  int open(files::Wire::Out port, bool keeper, const std::string& peer, const std::string& name = "", bool allowed = true, bool control = true);
  void allowed(int channel, bool yes, bool control);
  void allowed(int channel, bool yes) { allowed(channel, yes, yes); }
  void record(int channel, Bulk::Stream stream, Bytes record);
  void room(int channel, uint64_t gone);
  /** … and is no more: when this returns nothing of the port is called again. */
  void close(int channel);
  /** There is no channel with it: its app does not have this yet (old) – or it is only shared by hand now, and what is beside
   *  the picture belongs to an always-available computer. */
  void noPassage(const std::string& host, bool old);
  /** The controlled computer: this device controls it now (its keyboard and mouse), or no longer. */
  void controls(int channel, bool yes);
  /** The one that controls: what is pressed goes there now (the window has the keyboard and the mouse), or no longer; a paste
   *  was pressed (Out::pasted tells what becomes of it), and that nobody waits for it any more. */
  void driving(int channel, bool yes);
  void paste(int channel, uint32_t p, bool plain);
  void pasteOver(int channel, uint32_t p);
  /** … this session's first picture has come. */
  void picture(int channel);
  /** The controlled computer: its desktop cannot be shown now (locked, nobody signed in), or it can again. */
  void locked(bool yes);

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
  std::unique_ptr<clip::Clip> clip_;
  std::unique_ptr<power::Power> power_;
  std::map<int, Channel> channels_;
  std::mutex mu_; // (ports_, last_: any thread's)
  std::map<int, files::Wire::Out> ports_;
  int last_ = 0;
};

}  // namespace ss
