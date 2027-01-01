// The control panel's words and log (common/control_panel.h): which computer is driven is always said, every
// switch is logged once with its time and its reason.
#include <cstdio>
#include <cstdlib>
#include <string>

#include "control_panel.h"

using namespace ss::panel;

static int failures = 0;
static void check(bool ok, const char* what, int line) {
  if (ok) return;
  std::printf("FAILED (line %d): %s\n", line, what);
  failures++;
}
#define CHECK(x) check((x), #x, __LINE__)

static const Row& row(const View& v, const std::string& id) {
  for (const Row& r : v.rows) if (r.id == id) return r;
  static const Row none;
  return none;
}

int main() {
#ifdef _WIN32
  _putenv_s("TZ", "UTC");
  _tzset();
#else
  setenv("TZ", "UTC", 1);
  tzset();
#endif
  const int64_t day = 1765965600000; // 2025-12-17 10:00:00 UTC
  CHECK(clockText(day + 7000) == "10:00:07");
  CHECK(untilText(0, day) == "a megosztás végéig");
  CHECK(untilText(double(day + 35 * 60000), day) == "10:35-ig");
  CHECK(untilText(double(day + 24 * 3600000LL), day) == "12. 18. 10:00-ig");

  Panel p;
  Input in;
  CHECK(p.describe(in, day).sub == "Csatlakozás a szobához…" && p.describe(in, day).main.id.empty() && p.log().empty());
  in.kind = "gaming";
  in.keys = "bal Ctrl + bal Alt";
  in.user = "anna";
  in.remote = "ANNA-PC";
  p.update(in, day);
  CHECK(p.view().title == "A saját gépedet irányítod" && p.view().tone == Tone::On);
  CHECK(p.view().main.id.empty() && p.view().second.id == "pair"); // (still connecting: pairing is there if it has to be)
  in.known = true;
  CHECK(p.describe(in, day).main.id.empty() && p.describe(in, day).second.id.empty()); // (it let this one in before: its picture is only late)
  in.unpaired = true;
  CHECK(p.describe(in, day).main.id == "pair" && p.describe(in, day).sub == "Az első alkalommal párosítani kell a két gépet."); // (… and does not any more)
  in.known = false;
  CHECK(p.describe(in, day).main.id == "pair" && p.describe(in, day).sub == "Az első alkalommal párosítani kell a két gépet.");
  in.waiting = true; // (it would let us in, were this device approved)
  CHECK(p.describe(in, day).main.id == "pair" && p.describe(in, day).sub.find("még jóváhagyásra vár") != std::string::npos);
  in.unpaired = in.waiting = false;
  CHECK(p.log().size() == 1 && p.log()[0].text == "Beléptél a szobába" && p.log()[0].detail == "Fiókkal: anna");
  CHECK(row(p.view(), "access").state == "Fiókkal" && row(p.view(), "access").detail == "anna" && row(p.view(), "remote").state == "ANNA-PC");
  const int drawn = p.revision();
  p.update(in, day + 1); // nothing changed: nothing logged
  CHECK(p.log().size() == 1 && p.revision() == drawn);

  const ss::sound::Told plays{ss::sound::State::Playing, "Lejátszás aktív", ""}, muted{ss::sound::State::Muted, "Helyileg némítva", "A hang közben megérkezik."};
  in.picture = true;
  in.sound = plays;
  in.pictureText = "1920×1080 · 60 FPS";
  p.update(in, day + 1000);
  CHECK(p.view().main.id == "ask" && row(p.view(), "picture").detail == "1920×1080 · 60 FPS");
  CHECK(row(p.view(), "sound").state == "Lejátszás aktív" && row(p.view(), "sound").tone == Tone::On && row(p.view(), "control").state == "Nincs");
  in.pictureText = "1920×1080 · 59 FPS"; // (numbers move all the time: no log lines for them)
  p.update(in, day + 2000);
  CHECK(p.log().size() == 2 && p.log()[0].text == "Megjött a kép");

  in.control = "asked";
  p.update(in, day + 3000);
  CHECK(p.view().main.id == "cancel" && row(p.view(), "control").tone == Tone::Warn);
  in.control = "granted";
  in.pad = true;
  p.update(in, day + 4000);
  CHECK(p.view().main.id == "start" && p.view().second.id == "give-up");
  CHECK(row(p.view(), "mouse").state == "Ezen a gépen" && row(p.view(), "keyboard").state == "Ezen a gépen");
  CHECK(row(p.view(), "pad").state == "Nem megy át"); // (no virtual controller there: said before it is missed)
  CHECK(p.switches() == 0);

  // our mouse and keyboard go there: everything says so, and how to come back
  in.capturing = true;
  in.mouseText = "HID, közvetlenül";
  in.remotePads = 4;
  p.update(in, day + 5000);
  CHECK(p.view().title == "A távoli gépet irányítod" && p.view().tone == Tone::Remote);
  CHECK(p.view().sub == "Vissza a saját gépedre: bal Ctrl + bal Alt.");
  CHECK(p.view().main.id.empty() && p.view().second.id.empty() && p.view().last.empty()); // (the pointer is the game's: nothing to click)
  in.kind = "remote";
  CHECK(p.describe(in, day).main.id == "back" && p.describe(in, day).second.id == "give-up");
  in.kind = "gaming";
  CHECK(row(p.view(), "mouse").tone == Tone::Remote && row(p.view(), "mouse").detail == "HID, közvetlenül");
  CHECK(row(p.view(), "keyboard").state == "A távoli gépre megy" && row(p.view(), "pad").state == "A távoli gépre megy");
  CHECK(p.switches() == 1 && p.log()[0].tone == Tone::Remote && p.log()[0].at == day + 5000);

  // … and back: when and why stays there to read
  const struct { Stop why; const char* text; } reasons[] = {
    {Stop::Keys, "megnyomtad: bal Ctrl + bal Alt"}, {Stop::Button, "te kapcsoltad ki"}, {Stop::Window, "másik ablakra váltottál"},
    {Stop::Picture, "megszakadt a kép"}, {Stop::Mouse, "lekapcsolódott a kiválasztott egér"},
    {Stop::Device, "lekapcsolódott egy egér vagy billentyűzet"}, {Stop::Left, "kiléptél a szobából"}, {Stop::None, "leállt az irányítás"},
  };
  int64_t at = day + 10000;
  for (const auto& r : reasons) {
    const size_t before = p.log().size();
    in.capturing = false;
    p.stopping(r.why);
    p.update(in, at);
    CHECK(p.view().title == "A saját gépedet irányítod" && row(p.view(), "mouse").state == "Ezen a gépen");
    CHECK(p.view().last == "Kikapcsolt " + clockText(at) + "-kor, mert " + r.text + ".");
    CHECK(p.log().size() == before + 1 && p.log()[0].at == at && p.log()[0].detail == std::string("Minden visszakapcsolt, mert ") + r.text + ".");
    CHECK(p.switchText() == std::string("Minden visszakapcsolt, mert ") + r.text);
    p.update(in, at + 1); // (the reason belongs to that one switch)
    CHECK(p.log().size() == before + 1);
    in.capturing = true;
    p.update(in, at + 1000);
    CHECK(p.view().last.empty());
    at += 2000;
  }

  // the other computer takes control: both lines, with its reason
  in.capturing = false;
  in.control = "off";
  in.note = "A gép képernyője zárolva";
  p.stopping(Stop::Taken);
  p.update(in, at);
  CHECK(p.log()[0].text == "Elvették az irányítást" && p.log()[0].detail == in.note);
  CHECK(p.log()[1].detail == "Minden visszakapcsolt, mert a másik gép visszavette.");
  CHECK(p.view().sub == "A gép képernyője zárolva." && p.view().second.id.empty());

  // given back by ourselves: not "taken"
  in.note.clear();
  in.control = "granted";
  p.update(in, at + 1000);
  p.givingUp();
  in.control = "off";
  p.update(in, at + 2000);
  CHECK(p.log()[0].text == "Leadtad az irányítást" && p.log()[0].detail.empty());
  in.control = "granted";
  p.update(in, at + 3000);
  in.control = "off"; // (… and that is forgotten by the next time)
  p.update(in, at + 4000);
  CHECK(p.log()[0].text == "Elvették az irányítást");

  // the sound, the chosen mouse, the controller
  in.muted = true;
  in.sound = muted;
  p.update(in, at + 5000);
  CHECK(p.log()[0].text == "Hang ki" && row(p.view(), "sound").state == "Helyileg némítva" && row(p.view(), "sound").tone == Tone::Off);
  CHECK(row(p.view(), "sound").detail == "A hang közben megérkezik.");
  in.muted = false;
  in.sound = plays;
  in.mouseMissing = true;
  in.pad = false;
  p.update(in, at + 6000);
  CHECK(p.log()[0].text == "A kiválasztott egér nem érhető el" && p.log()[1].text == "Kontroller lekapcsolódott" && p.log()[2].text == "Hang be");
  CHECK(row(p.view(), "mouse").tone == Tone::Warn && row(p.view(), "pad").state == "Nincs csatlakoztatva");

  // no sound: why, at once in its line – in the log once it has lasted, once for each reason, and the end of it
  {
    using ss::sound::State;
    const ss::sound::Told soon{State::Missing, "Nincs bejövő hang", ss::sound::kSoon}, quiet{State::Silent, "Néma forrás", "A másik gépen most nem szól semmi."},
        broken{State::Failed, "Lejátszási hiba", "Ennek a gépnek most nincs hangkimenete. Csatlakoztass vagy válassz egyet."},
        lost{State::Missing, "Nincs bejövő hang", "A másik gép rögzíti és küldi a hangot, de ide nem ér el."};
    const int before = int(p.log().size());
    int64_t t = at + 7000;
    auto say = [&](const ss::sound::Told& now, int64_t after) {
      in.sound = now;
      p.update(in, t += after);
      return int(p.log().size()) - before;
    };
    CHECK(say(soon, 1000) == 0 && row(p.view(), "sound").tone == Tone::Off && say(soon, 9000) == 0);
    CHECK(say(quiet, 1000) == 0 && row(p.view(), "sound").tone == Tone::Off && say(quiet, 60000) == 0 && say(plays, 1000) == 0);
    CHECK(say(broken, 1000) == 0 && row(p.view(), "sound").tone == Tone::Warn && row(p.view(), "sound").detail == broken.detail);
    CHECK(say(plays, 1000) == 0); // (a moment: no line for it)
    CHECK(say(broken, 1000) == 0 && say(broken, 1000) == 0 && say(broken, 1000) == 1 && say(broken, 60000) == 1);
    CHECK(p.log()[0].text == "Nem szól a hang" && p.log()[0].detail == broken.detail && p.log()[0].tone == Tone::Warn && p.soundTrouble() == broken.text);
    CHECK(say(lost, 1000) == 2 && p.log()[0].detail == lost.detail);
    CHECK(say(muted, 1000) == 2 && say(lost, 1000) == 2 && say(lost, 5000) == 2); // (known already)
    CHECK(say(quiet, 1000) == 2 && say(plays, 1000) == 3 && p.log()[0].text == "Szól a hang" && say(plays, 1000) == 3 && p.soundTrouble().empty());
  }

  // late in a window, and not on the way: the whole screen may be quicker – said after some seconds, and until it is
  // clearly better (the numbers move all the time)
  const std::string numbers = in.pictureText, whole = " · teljes képernyőn (F) gyorsabb lehet";
  auto late = [&](double seconds, double delay, double way) {
    in.delayMs = delay;
    in.wayMs = way;
    p.update(in, at + 10000 + int64_t(seconds * 1000));
    const std::string& said = row(p.view(), "picture").detail;
    CHECK(said == numbers || said == numbers + whole);
    return said != numbers;
  };
  in.picture = in.window = true;
  CHECK(!late(0, 60, 0) && !late(3, 60, 0) && !late(4, 20, 0)); // (a hiccup)
  CHECK(!late(5, 60, 0) && !late(9, 60, 0) && late(10, 60, 0) && late(11, 30, 0) && !late(12, 20, 0) && !late(20, 34, 0));
  CHECK(!late(30, 120, 100) && !late(40, 120, 100)); // (the way takes it: the whole screen would not help)
  CHECK(!late(50, 50, 4) && late(55, 50, 4));
  in.capturing = true; // (F goes to the other computer now)
  p.update(in, at + 66000);
  CHECK(row(p.view(), "picture").detail == numbers + " · teljes képernyőn gyorsabb lehet");
  in.capturing = false;
  in.window = false;
  CHECK(!late(57, 50, 4) && !late(70, 50, 4));
  in.window = true;
  CHECK(!late(71, -1, 0) && !late(80, -1, 0)); // (not known)

  // files: nothing of the kind, not allowed, allowed, on their way – and what changes in it is logged, but not the connection's own ups and downs
  CHECK(row(p.view(), "files").id.empty() && p.view().files.id.empty());
  in.files = "off";
  in.filesText = "Ezen a gépen nincs engedélyezve a fájlátvitel.";
  p.update(in, at + 90000);
  const size_t entries = p.log().size();
  CHECK(row(p.view(), "files").state == "Nem érhető el" && row(p.view(), "files").detail == in.filesText && p.view().files.id == "files");
  in.files = "on";
  in.filesText.clear();
  p.update(in, at + 91000);
  CHECK(row(p.view(), "files").state == "Másolhatsz" && row(p.view(), "files").tone == Tone::On && p.log().size() == entries + 1 && p.log()[0].text == "Másolhatsz fájlokat a két gép között");
  in.filesText = "2 átvitel, 34%";
  p.update(in, at + 92000);
  CHECK(row(p.view(), "files").state == "2 átvitel, 34%" && row(p.view(), "files").tone == Tone::Remote && p.log().size() == entries + 1);
  in.files = "offline";
  p.update(in, at + 93000);
  in.files = "on";
  p.update(in, at + 94000);
  CHECK(p.log().size() == entries + 1);
  in.files = "off";
  in.filesText = "Ezen a gépen nincs engedélyezve a fájlátvitel.";
  p.update(in, at + 95000);
  CHECK(p.log().size() == entries + 2 && p.log()[0].text == "A fájlátvitelt kikapcsolták" && p.log()[0].detail == in.filesText);

  // its own start: a button where there is something to ask for
  CHECK(p.view().power.id.empty());
  in.start = true;
  p.update(in, at + 95500);
  CHECK(p.view().power.id == "power" && p.view().power.label == "Indítás és BIOS…" && p.log().size() == entries + 2);

  // one clipboard: only while this one drives the other, by both sides' switches; what stands against it, what can be done
  auto has = [](const View& v, const std::string& id) {
    for (const Action& a : v.clip) if (a.id == id) return true;
    return false;
  };
  auto option = [](const View& v, const std::string& id) {
    for (const Option& o : v.options) if (o.id == id) return o;
    return Option{};
  };
  CHECK(row(p.view(), "clip").id.empty() && p.view().clip.empty() && p.view().options.empty());
  in.kind = "remote";
  in.control = "off";
  in.capturing = false;
  in.clip = "control";
  in.clipText = "Közös lesz, amikor te irányítod a másik gépet";
  in.os = "mac";
  in.remoteOs = "windows";
  p.update(in, at + 96000);
  size_t lines = p.log().size();
  CHECK(row(p.view(), "clip").state == "Külön" && row(p.view(), "clip").detail == in.clipText && p.view().clip.empty() && p.view().options.empty());
  in.control = "granted";
  in.clip = "on";
  in.clipText = "Onnan ide: szöveg, 12 karakter (14:32)";
  p.update(in, at + 97000);
  CHECK(row(p.view(), "clip").state == "Közös" && row(p.view(), "clip").tone == Tone::On && row(p.view(), "clip").detail == in.clipText);
  CHECK(p.log().size() == lines + 2 && p.log()[0].text == "Közös a két gép vágólapja" && p.log()[1].text == "Megkaptad az irányítást");
  CHECK(p.view().clip.empty() && option(p.view(), "clip").on && option(p.view(), "shortcuts").label == "⌘ helyett Ctrl megy át");
  in.capturing = true;
  in.clipTake = "3 fájl mentése ide…";
  in.shortcuts = false;
  in.clipText = "Ott másoltad: 3 fájl, 2,1 MB"; // (what was copied is told apart from this)
  p.update(in, at + 98000);
  lines = p.log().size();
  CHECK(has(p.view(), "paste-plain") && has(p.view(), "take") && p.view().clip[0].label == in.clipTake && !option(p.view(), "shortcuts").on);
  p.tell("Másolva innen: ANNA-PC", "3 fájl, 2,1 MB", Tone::Remote, at + 98500);
  CHECK(p.log().size() == lines + 1 && p.log()[0].text == "Másolva innen: ANNA-PC" && p.log()[0].at == at + 98500);
  in.os = "windows";
  in.remoteOs = "mac";
  CHECK(option(p.describe(in, at), "shortcuts").label == "Ctrl helyett ⌘ megy át");
  in.remoteOs = "windows"; // (the same keys on both, or it is not known what the other one is)
  CHECK(option(p.describe(in, at), "shortcuts").id.empty());
  in.remoteOs.clear();
  CHECK(option(p.describe(in, at), "shortcuts").id.empty());
  in.clip = "own";
  in.clipUse = false;
  in.clipText = "Ezen a gépen kikapcsoltad";
  p.update(in, at + 99000);
  CHECK(p.log().size() == lines + 2 && p.log()[0].text == "Kikapcsoltad a közös vágólapot" && row(p.view(), "clip").state == "Külön" && p.view().clip.empty());
  CHECK(!option(p.view(), "clip").on && !option(p.view(), "clip").id.empty()); // (the way back on)
  { // … and on again, until the other computer has answered: the switch stays where it is
    auto wait = in;
    wait.clip = "wait", wait.clipUse = true;
    auto q = p;
    const size_t before = q.log().size();
    q.update(wait, at + 99500);
    CHECK(row(q.view(), "clip").state == "Külön" && option(q.view(), "clip").on && q.log().size() == before);
  }
  in.clip = "on";
  in.clipUse = true;
  p.update(in, at + 100000);
  in.clip = "off";
  in.clipText = "A másik gép gazdája kapcsolhatja be";
  p.update(in, at + 101000);
  CHECK(p.log().size() == lines + 4 && p.log()[0].text == "A közös vágólapot kikapcsolták" && p.log()[0].detail == in.clipText && option(p.view(), "clip").id.empty());
  in.kind = "gaming"; // (no shortcuts are translated in a game)
  in.remoteOs = "mac";
  CHECK(option(p.describe(in, at), "shortcuts").id.empty());

  // a watching room: nothing about control, no buttons for it
  const int before = p.revision();
  p.clear();
  CHECK(p.log().empty() && p.switches() == 0 && p.revision() != before);
  Input film;
  film.kind = "cinema";
  film.guest = true;
  film.pictureText = "A megosztás szünetel.";
  p.update(film, day);
  CHECK(p.view().sub == "Ebben a szobában csak nézni lehet." && p.view().main.id.empty() && p.view().second.id.empty());
  CHECK(p.view().rows.size() == 3 && row(p.view(), "mouse").id.empty());
  CHECK(row(p.view(), "access").state == "Ideiglenes nézés" && row(p.view(), "access").detail == "a megosztás végéig");
  CHECK(row(p.view(), "picture").state == "Nincs kép" && row(p.view(), "picture").detail == film.pictureText);
  CHECK(p.log()[0].detail == "Ideiglenes nézés: a megosztás végéig");

  // the log keeps the newest hundred
  for (int i = 0; i < 250; i++) {
    film.muted = !film.muted;
    p.update(film, day + i);
  }
  CHECK(p.log().size() == Panel::kMaxLog && p.log()[0].at == day + 249);

  if (failures) return 1;
  std::printf("control panel: ok\n");
  return 0;
}
