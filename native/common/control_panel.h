// The viewer's control panel (Kezelőpult), the same on the Mac and on Windows: which computer our mouse and
// keyboard drive right now, what is on and what is off, and a log of every switch – when it happened, and why.
// The words are made here; the apps tell what they know (Input) and draw the answer (View, log).
#pragma once

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <deque>
#include <string>
#include <vector>

#include "sound_state.h"

namespace ss::panel {

/** How a line looks: grey (not in use), green (this computer, or it works), the other computer's colour, orange. */
enum class Tone { Off, On, Remote, Warn };

/** Why our mouse and keyboard came back to this computer. */
enum class Stop { None, Keys, Button, Window, Picture, Mouse, Device, Taken, Left };

/** What the app knows now. */
struct Input {
  std::string kind;            // the room's: screen, cinema, local (watching only) – remote, gaming (control); empty: not in it yet
  std::string keys;            // what gives the mouse and keyboard back ("bal Ctrl + bal Alt")
  std::string remote;          // the other computer's name, where the account's list knows it
  bool picture = false;
  std::string pictureText;     // "1920×1080 · 60 FPS · késés 21 ms" – or why there is none
  double delayMs = -1;         // from the other screen to this one (below 0: not known),
  double wayMs = 0;            // of it the network
  bool window = false;         // the picture is in a window, not over the whole screen
  sound::Told sound;           // the other computer's sound on its way to us (sound::tell)
  bool muted = false;          // our own button, or our volume at zero
  bool known = false;          // it has let this device in already: without a picture, pairing is not what is missing
  bool unpaired = false;       // the other computer lets in only paired devices, and this one is not –
  bool waiting = false;        // … but a yes in the account would do: this device still waits for it
  std::string control = "off"; // off, asked, granted, denied
  std::string note;            // why it was refused or ended, when the other computer said so
  bool capturing = false;      // our mouse and keyboard go there now
  std::string mouseText, keyboardText; // how they are read while they go there ("HID, közvetlenül")
  bool mouseMissing = false;   // the mouse chosen for it is not there
  bool pad = false;            // a game controller is connected to this computer
  int remotePads = 0;          // the virtual controllers of the other one (0: ours does not reach it)
  std::string files;           // files between the two: on, or why not (off, control, old, offline); empty: nothing of the kind
  std::string filesText;       // … what is on its way now ("2 átvitel, 34%"), or what stands against it, in words
  bool start = false;          // its own start can be looked at („Indítás és BIOS”): a Windows computer that lets this device in
  std::string clip;            // one clipboard for the two: on, or why not (clip_words.h, State::state); empty: nothing of the kind
  std::string clipText;        // … what was copied last and where, or what stands against it, in words
  std::string clipTake;        // files that were copied there and can be saved here: what the button for it says
  std::string os, remoteOs;    // this computer and the other one: "mac", "windows"; empty: not known
  bool clipUse = true, shortcuts = true; // this computer's own switches (View::options)
  std::string user;            // the account we came in with
  bool guest = false;          // … or with a temporary invitation,
  double guestUntil = 0;       // which lasts until then (ms since 1970; 0: as long as the sharing does)
};

struct Row {
  std::string id; // remote, mouse, keyboard, pad, control, files, clip, picture, sound, access
  std::string title, state, detail;
  Tone tone = Tone::Off;
};

/** A button: what it does (back, start, ask, cancel, pair, give-up, files, power, take, paste-plain) and what it says. Empty
 *  id: no button. */
struct Action {
  std::string id, label;
};

/** A switch of this computer's own (clip, shortcuts): what is pressed there is told as an action, too. */
struct Option {
  std::string id, label, detail;
  bool on = true;
  bool operator==(const Option& o) const { return id == o.id && label == o.label && detail == o.detail && on == o.on; }
};

struct View {
  Tone tone = Tone::On; // On: this computer is driven, Remote: the other one
  std::string title, sub;
  std::string last;     // the last time everything came back: when and why
  std::vector<Row> rows;
  Action main, second;
  Action files; // the window with both computers' files
  Action power; // … the one with its start and its firmware
  std::vector<Action> clip; // what can be done with what was copied
  std::vector<Option> options;
};

struct Entry {
  int64_t at = 0; // ms since 1970
  std::string text, detail;
  Tone tone = Tone::Off;
};

inline bool controlKind(const std::string& kind) { return kind == "remote" || kind == "gaming"; }

inline std::tm localTime(int64_t ms) {
  const std::time_t t = std::time_t(ms / 1000);
  std::tm out{};
#ifdef _WIN32
  localtime_s(&out, &t);
#else
  localtime_r(&t, &out);
#endif
  return out;
}

/** "10:32:07", in this computer's time. */
inline std::string clockText(int64_t ms) {
  const std::tm t = localTime(ms);
  char b[40];
  std::snprintf(b, sizeof b, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
  return b;
}

/** A temporary invitation's end: "14:35-ig", on another day with the date; 0: as long as the sharing lasts. */
inline std::string untilText(double expiresMs, int64_t now) {
  if (!(expiresMs > 0)) return "a megosztás végéig";
  const std::tm t = localTime(int64_t(expiresMs)), today = localTime(now);
  char b[80];
  if (t.tm_year == today.tm_year && t.tm_yday == today.tm_yday) std::snprintf(b, sizeof b, "%02d:%02d-ig", t.tm_hour, t.tm_min);
  else std::snprintf(b, sizeof b, "%02d. %02d. %02d:%02d-ig", t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
  return b;
}

/** How the link that pairs the two computers is found on the other one (`os`: what the account's list says it runs). */
inline std::string pairingHelp(const std::string& os) {
  return "Erre csak egyszer van szükség. " +
         std::string(os == "mac" ? "A másik Macen kattints a menüsorban a Zeylu ikonjára, és válaszd az Eszköz párosítása… pontot: ez a linket is kimásolja. "
                                 : "A másik gépen, a Zeylu megosztási ablakában nyomd meg az Eszköz párosítása, majd a Link másolása gombot. ") +
         "A linket illeszd be ide, és ott hagyd jóvá a párosítást.";
}

class Panel {
 public:
  static constexpr size_t kMaxLog = 100;

  /** Another room: the log starts again. */
  void clear() {
    const int n = revision_;
    *this = Panel();
    revision_ = n + 1;
  }

  /** Our mouse and keyboard are about to come back, and why: told with the update that follows. */
  void stopping(Stop why) { why_ = why; }
  /** We are about to give control back ourselves (the button): the other computer did not take it. */
  void givingUp() { gaveUp_ = true; }
  /** Something for the log that is not in Input: what was copied where. */
  void tell(const std::string& text, const std::string& detail, Tone tone, int64_t at) { add(at, text, detail, tone); }

  /** What the app knows now. What changed since the last time goes into the log. */
  void update(const Input& now, int64_t at) {
    if (first_) {
      first_ = false;
      const Row in = accessRow(now, at);
      add(at, "Beléptél a szobába", in.detail.empty() ? in.state : in.state + ": " + in.detail, Tone::On);
    } else {
      compare(was_, now, at);
    }
    watchDelay(now, at);
    watchSound(now, at);
    was_ = now;
    why_ = Stop::None;
    view_ = describe(now, at);
  }

  const View& view() const { return view_; }
  /** The newest first. */
  const std::deque<Entry>& log() const { return log_; }
  /** Another number whenever the log changed (it is drawn again only then). */
  int revision() const { return revision_; }
  /** What keeps the sound from being heard, in a few words, once it has lasted (empty: nothing does). */
  const std::string& soundTrouble() const { return noSound_.text; }
  /** How many times our mouse and keyboard changed computers, and the last one in words, for the note over the picture. */
  int switches() const { return switches_; }
  const std::string& switchText() const { return switchText_; }

  /** What the panel says for this, without logging it (update() keeps it as view()). */
  View describe(const Input& in, int64_t at) const {
    View v;
    const bool control = controlKind(in.kind), granted = in.control == "granted", asked = in.control == "asked";
    v.tone = in.capturing ? Tone::Remote : Tone::On;
    v.title = in.capturing ? "A távoli gépet irányítod" : "A saját gépedet irányítod";
    v.sub = in.capturing   ? "Vissza a saját gépedre: " + in.keys + "."
            : in.kind.empty() ? "Csatlakozás a szobához…"
            : !control     ? "Ebben a szobában csak nézni lehet."
            : in.unpaired  ? in.waiting ? "Ez az eszköz még jóváhagyásra vár: engedélyezd egy már jóváhagyott eszközödön. Vagy párosítsd a két gépet."
                                        : "Az első alkalommal párosítani kell a két gépet."
            : !in.picture  ? "Még nincs kép a másik gépről."
            : granted      ? "Kattints a képre, ha a távoli gépet akarod irányítani."
            : asked        ? "Irányítást kértél. A másik gépen most döntenek róla."
            : !in.note.empty() ? in.note + "."
                           : "Az egered és a billentyűzeted ezen a gépen marad.";
    if (!in.capturing) v.last = last_;

    if (!in.remote.empty()) v.rows.push_back(Row{"remote", "Távoli gép", in.remote, "", Tone::Remote});
    if (control) {
      const char* here = "Ezen a gépen";
      const char* there = "A távoli gépre megy";
      v.rows.push_back(in.mouseMissing ? Row{"mouse", "Egér", "Nem érhető el", "Válassz másikat az Egér menüben", Tone::Warn}
                       : in.capturing  ? Row{"mouse", "Egér", there, in.mouseText, Tone::Remote}
                                       : Row{"mouse", "Egér", here, "", Tone::On});
      v.rows.push_back(in.capturing ? Row{"keyboard", "Billentyűzet", there, in.keyboardText, Tone::Remote}
                                    : Row{"keyboard", "Billentyűzet", here, "", Tone::On});
      v.rows.push_back(!in.pad                          ? Row{"pad", "Kontroller", "Nincs csatlakoztatva", "", Tone::Off}
                       : granted && in.remotePads == 0  ? Row{"pad", "Kontroller", "Nem megy át", "A másik gépen nincs virtuális kontroller", Tone::Warn}
                       : in.capturing                   ? Row{"pad", "Kontroller", there, "", Tone::Remote}
                                                        : Row{"pad", "Kontroller", here, "", Tone::On});
      v.rows.push_back(granted                    ? Row{"control", "Engedély", "Megkaptad", "", Tone::On}
                       : asked                    ? Row{"control", "Engedély", "Kérve", "A másik gépen döntenek", Tone::Warn}
                       : in.control == "denied"   ? Row{"control", "Engedély", "Nem kaptad meg", in.note, Tone::Warn}
                                                  : Row{"control", "Engedély", "Nincs", "", Tone::Off});
      if (!in.files.empty()) {
        const bool on = in.files == "on";
        v.rows.push_back(on && !in.filesText.empty() ? Row{"files", "Fájlok", in.filesText, "", Tone::Remote}
                         : on                        ? Row{"files", "Fájlok", "Másolhatsz", "", Tone::On}
                                                     : Row{"files", "Fájlok", "Nem érhető el", in.filesText, Tone::Off});
        v.files = {"files", "Fájlok…"};
      }
      if (in.start) v.power = {"power", "Indítás és BIOS…"};
      if (!in.clip.empty()) {
        const bool on = in.clip == "on";
        v.rows.push_back(Row{"clip", "Vágólap", on ? "Közös" : "Külön", in.clipText, on ? Tone::On : Tone::Off});
        if (on && !in.clipTake.empty()) v.clip.push_back({"take", in.clipTake});
        if (on && in.capturing) v.clip.push_back({"paste-plain", "Beillesztés sima szövegként"}); // (it goes where the other one's cursor is)
        if (on || in.clip == "own" || in.clip == "wait") v.options.push_back({"clip", "Közös vágólap", "Amit jelszóként másolsz, csak akkor megy át, amikor beilleszted.", in.clipUse});
      }
      if (granted && in.kind == "remote" && !in.os.empty() && !in.remoteOs.empty() && in.os != in.remoteOs)
        v.options.push_back(in.os == "mac" ? Option{"shortcuts", "⌘ helyett Ctrl megy át", "⌘C, ⌘V, ⌘Z: ott Ctrl + C, V, Z. A jobb oldali ⌘ mindig a Windows billentyű.", in.shortcuts}
                                           : Option{"shortcuts", "Ctrl helyett ⌘ megy át", "Ctrl + C, V, Z: ott ⌘C, ⌘V, ⌘Z. A jobb oldali Ctrl mindig Control.", in.shortcuts});
    }
    const std::string quicker = !slow_ || !in.picture || !in.window ? "" // (while it is driven, F is the other computer's)
                                : in.capturing ? " · teljes képernyőn gyorsabb lehet" : " · teljes képernyőn (F) gyorsabb lehet";
    v.rows.push_back(Row{"picture", "Kép", in.picture ? "Látszik" : "Nincs kép", in.pictureText + quicker, in.picture ? Tone::On : Tone::Off});
    v.rows.push_back(Row{"sound", "Hang", in.sound.text, in.sound.detail,
                         in.sound.state == sound::State::Playing ? Tone::On : in.sound.wrong() ? Tone::Warn : Tone::Off});
    v.rows.push_back(accessRow(in, at));

    if (!control || (in.capturing && in.kind == "gaming")) return v; // (a game holds the pointer: the keys give it back)
    if (in.capturing) v.main = {"back", "Vissza a saját gépemre"};
    else if (in.unpaired && !in.picture) v.main = {"pair", "Párosítás a géppel"};
    else if (!in.picture) v.second = in.known ? Action{} : Action{"pair", "Párosítás a géppel"};
    else if (granted) v.main = {"start", last_.empty() ? "Távoli gép irányítása" : "Irányítás folytatása"};
    else if (asked) v.main = {"cancel", "Kérés visszavonása"};
    else v.main = {"ask", "Irányítás kérése"};
    if (granted && in.picture) v.second = {"give-up", "Irányítás leadása"};
    return v;
  }

 private:
  static std::string reason(Stop why, const Input& now) {
    switch (why) {
      case Stop::Keys: return "megnyomtad: " + now.keys;
      case Stop::Button: return "te kapcsoltad ki";
      case Stop::Window: return "másik ablakra váltottál";
      case Stop::Picture: return "megszakadt a kép";
      case Stop::Mouse: return "lekapcsolódott a kiválasztott egér";
      case Stop::Device: return "lekapcsolódott egy egér vagy billentyűzet";
      case Stop::Taken: return "a másik gép visszavette";
      case Stop::Left: return "kiléptél a szobából";
      case Stop::None: break;
    }
    return "leállt az irányítás";
  }

  void add(int64_t at, const std::string& text, const std::string& detail, Tone tone) {
    log_.push_front({at, text, detail, tone});
    if (log_.size() > kMaxLog) log_.pop_back();
    revision_++;
  }

  static Row accessRow(const Input& in, int64_t at) {
    if (in.guest) return {"access", "Belépés", "Ideiglenes nézés", untilText(in.guestUntil, at), Tone::Warn};
    if (in.user.empty()) return {"access", "Belépés", "Fiók nélkül", "", Tone::Off};
    return {"access", "Belépés", "Fiókkal", in.user, Tone::On};
  }

  /** In a window, and late here, not on the way: over the whole screen it may be quicker (a window's picture waits
   *  for the system to put the windows together). Said once it has been so for some seconds, until it is clearly better. */
  void watchDelay(const Input& now, int64_t at) {
    const double here = now.picture && now.window && now.delayMs >= 0 ? now.delayMs - now.wayMs : 0;
    if (here < (slow_ ? 25 : 35)) {
      slow_ = false;
      slowSince_ = 0;
    } else if (!slowSince_) {
      slowSince_ = at;
    } else if (at - slowSince_ >= 5000) {
      slow_ = true;
    }
  }

  /** A sound that should be there and is not: why, once it has been so for a moment, and when it is heard again. That
   *  nothing plays on the other computer is no news. */
  void watchSound(const Input& now, int64_t at) {
    if (!now.sound.wrong()) {
      noSoundSince_ = 0;
      if (!noSound_.wrong() || now.sound.state != sound::State::Playing) return;
      noSound_ = {};
      add(at, "Szól a hang", "", Tone::On);
      return;
    }
    if (!noSoundSince_) noSoundSince_ = at;
    if (at - noSoundSince_ < 1500 || now.sound == noSound_) return;
    noSound_ = now.sound;
    add(at, "Nem szól a hang", now.sound.detail, Tone::Warn);
  }

  void compare(const Input& was, const Input& now, int64_t at) {
    if (now.picture != was.picture) {
      if (now.picture) add(at, "Megjött a kép", "", Tone::On);
      else add(at, "Megszakadt a kép", "", Tone::Warn);
    }
    if (now.capturing != was.capturing) {
      switches_++;
      if (now.capturing) {
        last_.clear();
        switchText_ = "Vissza a saját gépedre: " + now.keys;
        add(at, "A távoli gépet irányítod", "Az egér és a billentyűzet oda megy.", Tone::Remote);
      } else {
        const std::string why = reason(why_, now);
        last_ = "Kikapcsolt " + clockText(at) + "-kor, mert " + why + ".";
        switchText_ = "Minden visszakapcsolt, mert " + why;
        add(at, "A saját gépedet irányítod", switchText_ + ".", Tone::On);
      }
    }
    if (now.control != was.control) {
      if (now.control == "granted") add(at, "Megkaptad az irányítást", "", Tone::On);
      else if (now.control == "asked") add(at, "Irányítást kértél", "", Tone::Off);
      else if (now.control == "denied") add(at, "Nem kaptál irányítást", now.note, Tone::Warn);
      else if (was.control == "granted" && gaveUp_) add(at, "Leadtad az irányítást", "", Tone::Off);
      else if (was.control == "granted") add(at, "Elvették az irányítást", now.note, Tone::Warn);
      else if (was.control == "asked") add(at, "Nincs már függő kérésed", gaveUp_ ? "" : now.note, Tone::Off);
      gaveUp_ = false;
    }
    // (that the connection was lost, or came back, the picture says already)
    if (now.files != was.files && now.files != "offline" && was.files != "offline" && !was.files.empty()) {
      if (now.files == "on") add(at, "Másolhatsz fájlokat a két gép között", "", Tone::On);
      else if (was.files == "on") add(at, "A fájlátvitelt kikapcsolták", now.filesText, Tone::Warn);
    }
    if (now.clip != was.clip) { // (with control it comes and goes: the end of that is told already)
      if (now.clip == "on") add(at, "Közös a két gép vágólapja", "", Tone::On);
      else if (was.clip == "on" && now.clip == "own") add(at, "Kikapcsoltad a közös vágólapot", "", Tone::Off);
      else if (was.clip == "on" && now.clip == "off") add(at, "A közös vágólapot kikapcsolták", now.clipText, Tone::Warn);
    }
    if (now.muted != was.muted) add(at, now.muted ? "Hang ki" : "Hang be", "", now.muted ? Tone::Off : Tone::On);
    if (controlKind(now.kind)) {
      if (now.pad != was.pad) add(at, now.pad ? "Kontroller csatlakoztatva" : "Kontroller lekapcsolódott", "", now.pad ? Tone::On : Tone::Off);
      if (now.mouseMissing && !was.mouseMissing) add(at, "A kiválasztott egér nem érhető el", "", Tone::Warn);
    }
  }

  Input was_;
  View view_;
  std::deque<Entry> log_;
  std::string last_, switchText_;
  int switches_ = 0, revision_ = 0;
  Stop why_ = Stop::None;
  bool gaveUp_ = false, first_ = true;
  bool slow_ = false;      // late in a window (see watchDelay),
  int64_t slowSince_ = 0;  // since then (0: it is not)
  sound::Told noSound_;      // what is wrong with the sound, as the log has it (see watchSound)
  int64_t noSoundSince_ = 0; // since then (0: nothing is)
};

}  // namespace ss::panel
