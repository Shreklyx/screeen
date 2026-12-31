// Where the other computer's sound is on its way to somebody's ears, step by step: what the sharer says of its own side
// (Source: it goes to the viewers), what this computer counts of its own (Flow, Output), and what they mean in words.
//
// That a sound packet came, and the name of its format, prove nothing: "Lejátszás aktív" is said only when something
// audible was handed to an output that runs and asks for more. Otherwise the words say which step stopped, what helps –
// and when nobody can know the reason, the last step that surely worked.
//
// The page says the same sentences (public/sound-state.js; test/fixtures/sound-words.json holds both to them).
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>

namespace ss::sound {

constexpr float kAudible = 1.0f / 32768; // −90 dB, the smallest step of a CD's sound: nobody hears anything below it
constexpr double kLateMs = 2000;         // nothing came for so long: nothing comes
constexpr double kQuietMs = 3000;        // nothing audible for so long: silent (music has its rests)
constexpr double kAskedMs = 1000;        // an output that runs asks for more far sooner than this
constexpr double kSettleMs = 2500;       // so much time to begin with, before anything is called missing

/** The clock of everything here: this computer's own, in ms (never 0: that is "never"). */
inline double nowMs() {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count() + 1;
}

/** The step that did not work, and the system's own number for why ("0x8889000A", "-10875"). No step: all right. */
struct Failure {
  std::string step, code;
  explicit operator bool() const { return !step.empty(); }
  bool operator==(const Failure& o) const { return step == o.step && code == o.code; }
  bool operator!=(const Failure& o) const { return !(*this == o); }
};
// The steps:  output      there is none on that computer
//             service     the system's sound service does not run
//             busy        another program has the output for itself
//             format      sound in a form we cannot take or give
//             permission  the system does not let us
//             open, event, reader, writer, start   opening it, its signal, getting at its samples, starting it
//             gone        it went away while in use
//             stalled     it runs, and gives (or takes) nothing
//             decode      what comes cannot be made into sound
//             version     that system is too old to hand its sound over
//             picture     the sound comes with the picture, and that did not start
//             unshared    (a browser that shares) what was chosen there came without sound
//             browser     (… ) it cannot send any, or cannot play any
//             click       (a browser that watches) it starts no sound before a click on the page

/** Windows' own number, as its documentation writes it. */
inline std::string hexCode(uint32_t code) {
  char b[16];
  std::snprintf(b, sizeof b, "0x%08X", unsigned(code));
  return b;
}

/** The sharer's side. */
struct Source {
  // (Listening: it is taken, and the system hands nothing over – whether it does so only while something plays, not every
  // system says. It is no fault that could be named, and no silence that was heard.)
  enum class State { Unknown, Off, Starting, Failed, Listening, Silent, On };
  State state = State::Unknown; // (Unknown: an older Zeylu, which does not say)
  Failure why;                  // (Failed)
  bool elsewhere = false;       // (Silent) another output of that computer plays something: this one is not heard by us
  bool operator==(const Source& o) const { return state == o.state && why == o.why && elsewhere == o.elsewhere; }
  bool operator!=(const Source& o) const { return !(*this == o); }
  static Source of(State s) {
    Source r;
    r.state = s;
    return r;
  }
  static Source failed(Failure f) {
    Source r;
    r.state = State::Failed;
    r.why = std::move(f);
    return r;
  }
};

inline const char* nameOf(Source::State s) {
  switch (s) {
    case Source::State::Off: return "off";
    case Source::State::Starting: return "starting";
    case Source::State::Failed: return "failed";
    case Source::State::Listening: return "listening";
    case Source::State::Silent: return "silent";
    case Source::State::On: return "on";
    case Source::State::Unknown: break;
  }
  return "";
}
inline Source::State stateOf(const std::string& name) {
  for (Source::State s : {Source::State::Off, Source::State::Starting, Source::State::Failed, Source::State::Listening, Source::State::Silent, Source::State::On})
    if (name == nameOf(s)) return s;
  return Source::State::Unknown;
}

/** The loudest sample of the last moments (a quarter to half a second): a level to look at, no sound is kept. */
class Peak {
 public:
  void add(float v, double now) {
    turn(now);
    if (v > now_) now_ = v;
  }
  float value(double now) const { return now - since_ > 2 * kPart ? 0 : now - since_ > kPart ? now_ : std::max(now_, before_); }

 private:
  static constexpr double kPart = 250;
  void turn(double now) {
    if (now - since_ <= kPart) return;
    before_ = now - since_ > 2 * kPart ? 0 : now_;
    now_ = 0;
    since_ = now;
  }
  float now_ = 0, before_ = 0;
  double since_ = 0;
};

/** A sharer whose system hands its sound over in blocks (a Mac): what can be said of it from those blocks alone. */
class Blocks {
 public:
  /** It is being opened (again): nothing of what was counts any more. */
  void open(double now) {
    *this = Blocks();
    openedAt_ = now;
  }
  /** A block came: its loudest sample. */
  void took(float peak, double now) {
    blockAt_ = now;
    why_ = {};
    if (peak >= kAudible) audibleAt_ = now;
  }
  /** One came that cannot be sent on. */
  void refused(Failure why, double now) {
    blockAt_ = now;
    why_ = std::move(why);
  }
  Source at(double now) const {
    if (blockAt_ <= 0 || now - blockAt_ > kLateMs) return Source::of(blockAt_ <= 0 && now - openedAt_ <= kSettleMs ? Source::State::Starting : Source::State::Listening);
    if (why_) return Source::failed(why_);
    return Source::of(audibleAt_ > 0 && now - audibleAt_ <= kQuietMs ? Source::State::On : Source::State::Silent);
  }

 private:
  double openedAt_ = 0, blockAt_ = 0, audibleAt_ = 0;
  Failure why_;
};

/** What this computer counted of the sound on its own side (AudioRing::flow). */
struct Flow {
  uint64_t received = 0, refused = 0; // the packets that came, and those of them that gave no sound
  uint64_t decoded = 0;               // the sound in them (samples of one channel),
  uint64_t played = 0;                // … and how much of it was handed to the output
  uint64_t dry = 0;                   // how many times the output wanted more than there was
  double receivedAt = 0, decodedAt = 0, playedAt = 0; // when that was last
  double askedAt = 0;                 // the output asked for sound last,
  double audibleAt = 0, heardAt = 0;  // something audible was decoded last, and handed to the output (with our volume on it)
  float level = 0, out = 0;           // the loudest of the last moments: as it came, and as the output got it
};

/** The output here. */
struct Output {
  bool open = false;        // it runs
  Failure why;              // … or what does not work
  int rate = 0, channels = 0;
  int opened = 0;           // how many times it was opened (another output chosen, one that got stuck)
  bool muted = false;       // the computer's own sound is off, or its volume is at zero (only looked at, never changed)
};

/** Everything a viewer knows. */
struct Here {
  double since = 0;     // the connection is there since then (0: not yet)
  bool muted = false;   // our own button, or our volume at zero
  Source source;
  Flow flow;
  Output output;
};

enum class State { Waiting, Muted, Failed, Off, Missing, Silent, Playing };

constexpr const char* kSoon = "Most indul."; // (nothing is wrong yet)

/** What is said: the state in two or three words, and a sentence about it (may be empty). */
struct Told {
  State state = State::Waiting;
  std::string text, detail;
  bool operator==(const Told& o) const { return state == o.state && text == o.text && detail == o.detail; }
  bool operator!=(const Told& o) const { return !(*this == o); }
  /** Something does not work: nobody hears a sound that should be there. */
  bool wrong() const { return state == State::Failed || (state == State::Missing && detail != kSoon); }
};

/** The state's own name (for logs and results). */
inline const char* nameOf(State s) {
  switch (s) {
    case State::Muted: return "muted";
    case State::Failed: return "failed";
    case State::Off: return "off";
    case State::Missing: return "missing";
    case State::Silent: return "silent";
    case State::Playing: return "playing";
    case State::Waiting: break;
  }
  return "waiting";
}

inline std::string withCode(std::string text, const Failure& f) {
  if (f.code.empty()) return text;
  const bool dot = !text.empty() && text.back() == '.';
  if (dot) text.pop_back();
  return text + " (" + f.code + ")" + (dot ? "." : "");
}

/** Why the sharing computer's sound cannot be taken: on its own screen (`here`), or on a viewer's. */
inline std::string sourceText(const Failure& f, bool here) {
  const std::string who = here ? "Ennek a gépnek" : "A másik gépnek", at = here ? "Ezen a gépen" : "A másik gépen";
  const std::string& s = f.step;
  if (s == "output") return who + " most nincs hangkimenete. Csatlakoztass hozzá hangszórót vagy fejhallgatót.";
  if (s == "service") return withCode(at + " nem fut a Windows hangszolgáltatása.", f);
  if (s == "busy") return withCode(at + " egy másik program csak magának foglalta le a hangkimenetet. Zárd be azt a programot.", f);
  if (s == "format") return withCode(at + " a hangkimenet formátuma nem rögzíthető. Válassz ott másik formátumot vagy kimenetet.", f);
  if (s == "permission") return withCode(at + " a rendszer nem engedi a hang rögzítését.", f);
  if (s == "gone") return withCode(at + " eltűnt a hangkimenet. Az app újra keresi.", f);
  if (s == "stalled") return withCode(at + " elakadt a hang rögzítése. Az app újraindítja.", f);
  if (s == "version") return at + " a rendszer még nem tudja átadni a hangját. Ehhez macOS 13 vagy újabb kell.";
  if (s == "picture") return at + " a képernyő megosztása sem indult el, ezért hang sincs.";
  if (s == "unshared") return at + " hang nélkül indult a megosztás. A „Forrás váltása” gombbal adható hozzá.";
  if (s == "browser") return at + " a böngésző nem tud hangot küldeni. Friss Chrome-ból vagy az asztali alkalmazásból lesz hang.";
  return withCode(at + " nem indult el a hang rögzítése. Az app újra próbálja.", f);
}

/** Why nothing is played on this computer. */
inline std::string outputText(const Failure& f) {
  const std::string& s = f.step;
  if (s == "output") return "Ennek a gépnek most nincs hangkimenete. Csatlakoztass vagy válassz egyet.";
  if (s == "service") return withCode("Ezen a gépen nem fut a Windows hangszolgáltatása.", f);
  if (s == "busy") return withCode("Egy másik program csak magának foglalta le a hangkimenetet. Zárd be, vagy válassz másik kimenetet.", f);
  if (s == "format") return withCode("A hangkimenet formátuma nem használható. Válassz másik kimenetet.", f);
  if (s == "stalled") return withCode("A hangkimenet elindult, de nem kér hangot. Az app újraindítja.", f);
  if (s == "gone") return withCode("Eltűnt a hangkimenet. Az app a következőt keresi.", f);
  if (s == "decode") return "Megérkezik a hang, de nem bontható ki. Frissítsd mindkét gépen a Zeylut.";
  if (s == "click") return "A böngésző kattintásra vár, mielőtt hangot adna. Válaszd a „Hang bekapcsolása” gombot.";
  if (s == "browser") return "Ez a böngésző nem tudja lejátszani a hangot. Nyisd meg friss Chrome-ban, Edge-ben vagy az asztali alkalmazásban.";
  return withCode("Nem indult el a hangkimenet. Az app újra próbálja.", f);
}

/** What the viewer is told, at this moment. */
inline Told tell(const Here& h, double now) {
  const Flow& f = h.flow;
  const auto within = [now](double at, double ms) { return at > 0 && now - at <= ms; };
  const bool comes = within(f.receivedAt, kLateMs), decoded = within(f.decodedAt, kLateMs), audible = within(f.audibleAt, kQuietMs);
  const Source::State source = h.source.state;
  const bool off = source == Source::State::Off;
  if (h.since <= 0) return {State::Waiting, "Kapcsolódás", ""};
  if (h.muted) return {State::Muted, "Helyileg némítva", off ? "A másik gépen is ki van kapcsolva a hang." : comes ? "A hang közben megérkezik." : ""};
  // (what is wrong here is wrong whatever comes – but a sound that is switched off at its source needs no output)
  const char* offText = "A másik gépen kapcsolható vissza, a megosztás beállításainál.";
  if (off && !comes) return {State::Off, "Megosztó kikapcsolta", offText};
  if (h.output.why) return {State::Failed, "Lejátszási hiba", outputText(h.output.why)};
  if (decoded) {
    if (now - h.since > kSettleMs && !within(f.askedAt, kAskedMs)) return {State::Failed, "Lejátszási hiba", outputText({"stalled", ""})};
    if (!audible)
      return {State::Silent, "Néma forrás", h.source.elsewhere ? "A másik gépen egy másik kimeneten szól a hang, nem az alapértelmezetten." : "A másik gépen most nem szól semmi."};
    if (within(f.heardAt, kQuietMs))
      return {State::Playing, "Lejátszás aktív", h.output.muted ? "Ennek a gépnek a saját hangereje viszont le van némítva." : ""};
    if (now - h.since <= kSettleMs) return {State::Missing, "Nincs bejövő hang", kSoon};
    return {State::Failed, "Lejátszási hiba", "Megérkezik a hang, de túl késve ahhoz, hogy szóljon."};
  }
  if (comes) return {State::Failed, "Lejátszási hiba", outputText({"decode", ""})};
  // nothing comes
  const char* missing = "Nincs bejövő hang";
  if (source == Source::State::Failed) return {State::Missing, missing, sourceText(h.source.why, false)};
  if (source == Source::State::Silent)
    return {State::Silent, "Néma forrás", h.source.elsewhere ? "A másik gépen egy másik kimeneten szól a hang, nem az alapértelmezetten." : "A másik gépen most nem szól semmi."};
  if (source == Source::State::Starting || now - h.since <= kSettleMs) return {State::Missing, missing, kSoon};
  if (source == Source::State::On) return {State::Missing, missing, "A másik gép rögzíti és küldi a hangot, de ide nem ér el."};
  if (source == Source::State::Listening) return {State::Missing, missing, "A másik gépen fut a hang rögzítése, de a rendszer most nem ad át hangot. Lehet, hogy ott nem szól semmi."};
  if (f.received) return {State::Missing, missing, "Eddig megérkezett, most nem küld semmit a másik gép."};
  return {State::Missing, missing, "A kapcsolat él, de a másik gép nem küld hangot. Az okát a rajta lévő Zeylu nem mondja meg."};
}

/** What the sharer is told of its own sound. `output`, `other`: the output that is heard, and another one that plays
 *  something while this one is silent – names, for this computer's own screen only. */
inline std::string ownText(const Source& s, const std::string& layout, const std::string& output, const std::string& other) {
  switch (s.state) {
    case Source::State::Off: return "hang nélkül";
    case Source::State::Failed: return "nincs hang: " + sourceText(s.why, true);
    case Source::State::Silent:
      if (!other.empty())
        return "a hang most itt szól: „" + other + "”, a megosztás viszont ezt hallja: „" + output + "”. Állítsd a kettőt ugyanarra.";
      return "hang: most nem szól semmi" + (output.empty() ? "" : " („" + output + "”)");
    case Source::State::On: return "hang: " + layout;
    case Source::State::Listening: return "a hang rögzítése fut, de a rendszer most nem ad át hangot (lehet, hogy nem szól semmi)";
    case Source::State::Starting:
    case Source::State::Unknown: break;
  }
  return "a hang indul…";
}

}  // namespace ss::sound
