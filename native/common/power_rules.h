// What a computer can do around its own start – be woken, be started, start again, start into its firmware's menu, tell of its
// firmware, be seen before its system runs, and come back by itself –, each as a row with a state of its own and the reason for
// it. Made on that computer from what was looked up there (facts, read only: windows/machine_win.cpp) and from what has really
// happened (trials, core/power.h). Nothing is concluded from a maker's name or from the processor; what only a trial can show
// stays „new” until there was one. The words are power_words.h's, on the device that asks.
//
// facts: {at, maker, model, version, family, body, boardMaker, board, boardVersion, biosMaker, biosVersion, biosDate, biosRelease,
//   boot: uefi | legacy, secure: true | false, started: ms (when this Windows started), startedBy: smbios.h,
//   power: {s3, s4, hiber, s0ix, fast}, right: true | false (its user may start it again), firmware: true | false (it tells that it
//   can start into its menu once), service: running | stopped | none (the always-available one),
//   nets: [{name, mac, kind: wire | wifi | other, up, can: true | false, armed: true | false, v4: ["192.168.1.0/24"]}],
//   console: {amt: true | false, controller: true | false}, woke: {at, by: lan | …, from: sleep | hibernate},
//   values: [[name, value, from]…]}   – what could not be looked up is not in it
// trials: {restart: {asked, back}, firmware: {asked, back}, wake: {at, from: sleep | hibernate}, poweron: {at}}
#pragma once

#include <algorithm>
#include <string>

#include "json.h"

namespace ss::power {

/** The rows, always these and in this order: [{id, state, why, at?, n?}]. state – yes: verified; set: something has to be set
 *  first; no: it cannot; new: not verified yet. */
inline Json rows(const Json& facts, const Json& trials) {
  Json out = Json::array();
  auto row = [&](const char* id, const char* state, const char* why, double at = 0) -> Json {
    Json r = Json::object().set("id", id).set("state", state).set("why", why);
    return at > 0 ? r.set("at", at) : r;
  };
  auto when = [&](const char* trial, const char* key) { return trials[trial][key].num(0); };
  const Json& power = facts["power"];
  const Json& nets = facts["nets"];

  { // alvásból, hibernálásból
    bool can = false, armed = false, told = false;
    for (const Json& n : nets.items()) {
      can = can || n["can"].b(false), armed = armed || (n["can"].b(true) && n["armed"].b(false));
      told = told || n["can"].isBool() || n["armed"].isBool();
    }
    const bool s3 = power["s3"].b(false), hiber = power["s4"].b(false) && power["hiber"].b(true), modern = power["s0ix"].b(false);
    out.push(when("wake", "at") > 0               ? row("wake", "yes", "proven", when("wake", "at"))
             : !power.isObject()                    ? row("wake", "new", "unknown")
             : !s3 && !hiber && !modern             ? row("wake", "no", "nosleep")
             : armed                                ? row("wake", "new", s3 || hiber ? "armed" : "modern")
             : can                                  ? row("wake", "set", "arm")
             : told                                 ? row("wake", "no", "card")
                                                    : row("wake", "new", "unknown"));
  }
  out.push(when("poweron", "at") > 0 ? row("poweron", "yes", "proven", when("poweron", "at")) : row("poweron", "new", nets.size() ? "off" : "unknown"));
  out.push(when("restart", "back") > 0 ? row("restart", "yes", "proven", when("restart", "back"))
           : !facts["right"].isBool()    ? row("restart", "new", "unknown")
           : facts["right"].b()          ? row("restart", "yes", "right")
                                         : row("restart", "set", "noright"));
  out.push(when("firmware", "back") > 0          ? row("firmware", "yes", "proven", when("firmware", "back"))
           : facts["boot"].str("") == "legacy"     ? row("firmware", "no", "legacy")
           : facts["firmware"].isBool()            ? facts["firmware"].b() ? row("firmware", "yes", "told") : row("firmware", "no", "untold")
           : facts["service"].str("") == "running" ? row("firmware", "new", "unknown")
                                                   : row("firmware", "set", "service"));
  {
    size_t of = 0; // (read from the maker's own interface)
    for (const Json& v : facts["values"].items())
      if (v.size() >= 3 && v.items()[2].str("") != "smbios" && v.items()[2].str("") != "windows") ++of;
    const bool some = !facts["biosVersion"].str("").empty() || !facts["maker"].str("").empty() || !facts["board"].str("").empty();
    out.push(of ? row("bios", "yes", "maker").set("n", of) : some ? row("bios", "yes", "smbios") : facts.isObject() ? row("bios", "no", "empty") : row("bios", "new", "unknown"));
  }
  const Json& console = facts["console"];
  for (const char* id : {"picture", "keys"})
    out.push(!console.isObject()              ? row(id, "new", "unknown")
             : console["amt"].b(false)        ? row(id, "new", "amt")
             : console["controller"].b(false) ? row(id, "new", "controller")
                                              : row(id, "no", "console"));
  const double back = std::max(when("restart", "back"), when("firmware", "back"));
  out.push(back > 0 ? row("back", "yes", "proven", back) : facts["service"].str("") == "running" ? row("back", "new", "signin") : row("back", "set", "service"));
  return out;
}

inline const Json& rowOf(const Json& rows, const std::string& id) {
  static const Json none;
  for (const Json& r : rows.items())
    if (r["id"].str("") == id) return r;
  return none;
}

}  // namespace ss::power
