// What only the service may do around the computer's own start (it runs as the system, the background sharer as its user): read
// whether the firmware can be asked to start into its menu, ask it to – once, and take that back –, and read the maker's own
// settings where the maker offers them to be read. Nothing else can be asked for, nothing else is written: not one setting of
// the firmware's, no boot order, no password.
//
// It is a pipe on this computer, made for one background sharer: of a name that only that one is told, open to its user only and
// not from the network, and who comes to it has to be the very process that the service started.
#pragma once

#include <windows.h>

#include <mutex>
#include <string>
#include <thread>

#include "json.h"

namespace desk {

/** The service's side, as long as that background sharer runs. */
class Desk {
 public:
  explicit Desk(HANDLE user); // (the token it is started with)
  ~Desk();
  const std::wstring& name() const { return name_; } // the argument that tells it („”: there is none, it does without)
  void open(DWORD agent);                            // the process that may come, as soon as there is one

 private:
  void serve(DWORD agent);
  void talk(OVERLAPPED& o, bool may);
  bool done(BOOL began, OVERLAPPED& o, DWORD& n);
  std::wstring name_;
  HANDLE pipe_ = INVALID_HANDLE_VALUE, quit_ = nullptr;
  std::thread thread_;
};

/** The agent's side: one question at a time, from any thread but the window's (it may take seconds). */
class Client {
 public:
  explicit Client(std::wstring name) : name_(std::move(name)) {} // (from the command line; "": there is no service behind it)
  bool there() const { return !name_.empty(); }
  /** {firmware: true | false, values: [[name, value, from]…]}; null: no answer. */
  ss::Json look();
  /** The next start goes into the firmware's menu, once. "": yes, and read back; else why not: service legacy untold failed. */
  std::string arm();
  void disarm();

 private:
  ss::Json ask(const char* what, DWORD ms);
  std::mutex mu_;
  std::wstring name_;
};

}  // namespace desk
