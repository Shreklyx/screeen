// Screen Share native core – one clipboard for the two computers of a control session, beside the files (exchange.h).
//
//   the computer that controls       looks at its own clipboard when it begins to drive the other one, and when a paste is
//                                    pressed there. Never in between, and never for a room that is not the one being driven.
//   the computer that is controlled  tells what is copied on it while a device drives it, when its owner allows that.
//
// What was copied last counts, on both; an older one never takes its place, however late it comes. A paste is let go to the
// other computer when what it pastes is there – or it does not take place at all. What a computer was sent is not sent back.
//
// Files are never in it. Copied here and pasted there, they go as a transfer (files.h) into the folder that is open there;
// copied there, they are told by the owner's folders and by name, and come as a transfer when somebody takes them. A few small
// ones come by themselves when its user turns to this computer – into a folder of ours, and only then they are on this
// clipboard, as files from there: so that they can be pasted in this computer's own file manager like any others.
//
// What they say (JSON in Talk; contents that are bigger than an answer: records in Data):
//
//   the controlled  {clip: there, on, why, n}       why: off (its owner's switch), control (this device does not drive it now)
//                                                   none (its app cannot), yours (use, below); n: how much was copied there by
//                                                   its own apps so far
//   both            {clip: set, n, base, text, html, rtf, hidden, …}     n: the sender's own count
//                       to the controlled: base – the last of its own that the sender's clipboard had seen (there is a newer
//                       one: no)
//                       from it: files: [[place, way, [name…]]…], count, folders, "bytes", outside – copied files; other:
//                       something that cannot go; p – it was asked for
//                   … bigger ones: {clip: coming, n, base}, and in Data: 5, 3 zeros, n (4), 0 (4), from where (4), how many
//                       in all (4), the bytes of: the length of the message above (4), itself with parts: [[name, bytes]…]
//                       in place of its contents, the contents one after the other
//   the controlled  {clip: have, n}  it is on the clipboard   {clip: no, n, why}  not: newer, closed, board, rules
//   the other one   {clip: use, on}                 its own switch: while that is off, nothing is looked at there, either
//                                                   (→ there, once more. Until that comes, each has its own)
//                   {clip: get, p}                  what is there now, whoever copied it
//                   {clip: paste, p, n, plain}      → {clip: ready, p}, or with no: closed, notext
//                   {clip: into, p, count}          → {clip: into, p, place, way, name}, or with no: front (no folder is open in
//                                                   front), outside (not one its owner allows; name), denied, off
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "bytes.h"
#include "files.h"
#include "json.h"
#include "net.h"

namespace ss::clip {

constexpr size_t kMost = 64u << 20; // of one content, in all (in memory at both ends: a bigger one goes as a file)
constexpr uint64_t kFetchMost = 64u << 20; // files that were copied there come by themselves up to so much, in all

struct Content {
  std::string text, html, rtf;    // UTF-8; the text's lines end with \n
  Bytes picture;                  // PNG
  std::vector<std::string> files; // whole paths on this computer: they are never told
  bool hidden = false;            // its app asked that nobody keeps it: a password
  bool other = false;             // there is something, but nothing that could go
  bool closed = false;            // … or the system does not let this app read it
  bool sign = false;              // (to be written) the other computer's files: nothing that another app could paste
  Bytes raw;                      // (the system's own form of the picture, between Board::read and fit, or unfit and write)
  int rawKind = 0;
  size_t size() const { return text.size() + html.size() + rtf.size() + picture.size(); }
  bool empty() const { return !size() && raw.empty() && files.empty(); }
};

/** The system's clipboard. On one thread of the app's choice (Setup::onBoard), but for fit and unfit. */
class Board {
 public:
  virtual ~Board() = default;
  /** Another one whenever something else is on it. */
  virtual uint64_t number() = 0;
  /** Whether it can be read without the system asking its user first (a Mac does, when no paste was pressed: `pressed`). */
  virtual bool mayRead(bool pressed) { return (void)pressed, true; }
  /** False: not now (another app has it open). Quick: a picture may stay as it is (raw). */
  virtual bool read(Content& c) = 0;
  /** … in place of what is there; an empty one only takes that away. */
  virtual bool write(const Content& c) = 0;
  /** The folder that is open in the file manager's window, when that is in front ("": it is not). */
  virtual std::string front() { return ""; }
  virtual void fit(Content&) {}   // read: the picture as PNG
  virtual void unfit(Content&) {} // to be written: the picture as this system's clipboard wants it
};

struct Setup {
  std::shared_ptr<Board> board;
  /** Does this on the board's thread, soon, in the order it was given. */
  std::function<void(std::function<void()>)> onBoard;
  double tickMs = 120;        // the controlled computer looks so often whether something was copied (while it is driven)
  double hiddenMs = 90 * 1e3; // a password that came from the other computer is taken away again after so long
  std::string folder;         // where files that were copied there come to, to be pasted here ("": they do not)
};

class Clip {
 public:
  struct Rest { // what the exchange does for it
    // the controlled: a file that was copied; the folder in front (why not; "": it may)
    std::function<files::Where(int channel, const std::string& path)> readable;
    std::function<const char*(int channel, const std::string& path, files::Where& at)> writable;
    // the one that controls: its files go there; what becomes of a paste (from any thread)
    std::function<void(const std::string& host, const std::vector<std::string>& from, const files::Where& to)> put;
    // … or come from there into this folder of ours (it is told as asked for with "paste"); this one is not needed any more
    std::function<void(const std::string& host, const Json& names, const std::string& place, const Json& way, const std::string& to)> get;
    std::function<void(const std::string& id)> drop;
    std::function<void(int channel, uint32_t p, bool go, const std::string& why)> pasted;
  };
  Clip(Loop& loop, files::Tell tell, Setup setup, Rest rest);
  ~Clip();
  Clip(const Clip&) = delete;
  Clip& operator=(const Clip&) = delete;

  void opened(files::Wire& wire, bool keeper, const std::string& peer, const std::string& name);
  void closed(int channel);
  void said(int channel, const Json& m);
  void came(int channel, const Bytes& record);
  static bool mine(const Bytes& record) { return !record.empty() && record[0] == 5; }

  /* the controlled computer's */
  void share(bool on);                  // its owner's switch (the other one has its own: Link::apart)
  void controls(int channel, bool yes); // this device has the keyboard and the mouse now

  /* the other one's */
  void driving(int channel, bool yes); // the keyboard and the mouse go there now
  /** A paste was pressed: `pasted` tells when it may go there, or that it may not. From any thread: when there is nothing
   *  new to paste it does not wait for the exchange's own (which may be writing a file to a slow disk). */
  void paste(int channel, uint32_t p, bool plain);
  void pasteOver(int channel, uint32_t p); // … nobody waits for it any more
  /** The app's: {use: true | false} – this device's own switch; {get: true, host} – what is on that one's clipboard, for
   *  this one's; {} – how it is, once more. */
  void ask(const Json& request);
  /** What is told of files: some of them may be ours. */
  void told(const Json& e);

 private:
  struct Link;
  struct Desk;
  struct Back;
  struct Quick;
  struct Fetch;
  /** What is on this computer's clipboard, for the other one: what that one has (or something older), what is on its way
   *  there, something new – which goes now –, or not: nothing at all, a password while no paste was pressed, files, what
   *  only this computer's apps understand … */
  enum class Look { Same, Going, New, Nothing, Hidden, Files, Other, Big, Closed };
  using Then = std::function<void()>;
  using Seen = std::function<void(Link&, Look)>;
  Link* link(int channel);
  /** On the board's thread; what it returns is done here afterwards. */
  void atBoard(std::function<Then(Desk&)> work);
  bool usable(const Link& l) const; // (this one controls)  there is one clipboard for the two
  bool shared(const Link& l) const; // (this one is controlled)  … for this device, now
  void tellThere(int channel);
  void tick();
  void copied(int channel, uint32_t n, std::shared_ptr<Content> c, uint32_t p);
  void look(Link& l, bool pressed, Seen then);
  Then seen(int channel, Seen then, Look what);
  void taken(Link& l, uint64_t number, uint32_t base, std::shared_ptr<Content> c, bool pressed, const Seen& then);
  void send(Link& l, Json head, std::shared_ptr<Content> c);
  void arrived(Link& l, const Json& head, std::shared_ptr<Content> c);
  void coming(Link& l, uint32_t n, uint32_t base);
  void settled(Link& l, uint32_t n, const std::string& no);
  void answer(Link& l);
  void pasteSlowly(int channel, uint32_t p, bool plain);
  void over(Link& l, bool go, const std::string& why = "");
  void note(const Link& l);
  void use(bool on);
  void fetch(Link& l);
  void fetched(const std::string& no);
  void tidy(int64_t olderThan);
  void forgetLater(uint64_t number);
  Json of(const Link& l, const char* what) const;
  Loop& loop_;
  files::Tell tell_;
  Setup setup_;
  Rest rest_;
  std::shared_ptr<Desk> desk_;
  std::shared_ptr<Back> back_;
  std::shared_ptr<Quick> quick_;
  std::unique_ptr<Fetch> fetch_;
  std::map<int, std::unique_ptr<Link>> links_;
  bool share_ = false, use_ = true;
  int driver_ = -1, timer_ = 0, forget_ = 0;
  uint32_t n_ = 0;
  bool ticking_ = false;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

/** "text", "image", "files", "other": what a content mostly is; with how much of it there is. */
Json about(const Content& c);

}  // namespace ss::clip
