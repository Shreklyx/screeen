// The „Indítás és BIOS” window of the Mac app (start_window.mm): what is told of a computer is shown, what is pressed is
// looked at – and that nothing restarts a computer before the question was answered. The cases are the words' own
// (test/fixtures/power-words.json). No window is shown, nothing is restarted or woken.
// Usage: mac_start_window_test [a folder for pictures of it]
#import "start_window.h"

#include <fstream>
#include <iterator>
#include <vector>

#include "clock.h"
#include "views_mac.h"

using namespace ss;
#include "test_kit.h"
#include "window_kit.h"

int main(int argc, char** argv) {
  @autoreleasepool {
    setenv("TZ", "UTC", 1);
    tzset();
    [NSTimeZone resetSystemTimeZone];
    if (argc > 1) folder = @(argv[1]);
    NSApplication.sharedApplication.activationPolicy = NSApplicationActivationPolicyProhibited;
    NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    sheetsHere();

    std::ifstream f("test/fixtures/power-words.json", std::ios::binary);
    const Json all = Json::parse(std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()));
    auto caseOf = [&](const char* title) -> Json {
      for (const Json& c : all.items())
        if (c["title"].str("") == title) return c;
      check(false, title);
      return Json();
    };

    std::string pressed, *told = &pressed;
    int closed = 0, *went = &closed;
    SSStartWindow* win = [[SSStartWindow alloc] initWithHost:"pc"];
    win.onAction = ^(const std::string& what, bool near) { *told += (told->empty() ? "" : " ") + what + (near ? "+near" : ""); };
    win.onClosed = ^{ ++*went; };
    auto took = [&]() {
      const std::string s = pressed;
      pressed = "";
      return s;
    };
    NSView* view = win.window.contentView;
    seen = view;
    auto show = [&](const char* title) {
      const Json c = caseOf(title);
      [win show:c["of"] name:c["name"].str("") online:c["online"].b(false)];
      [view layoutSubtreeIfNeeded];
    };
    auto named = [&](NSString* title) { return ::named(view, title); };
    auto text = [&](NSString* id) { return first<NSTextField>(view, ^bool(NSTextField* l) { return [l.accessibilityIdentifier isEqualToString:id]; }).stringValue ?: @""; };
    auto shot = [&](NSString* name) {
      if (!folder) return;
      runFor(0.1);
      NSView* page = first<NSScrollView>(view, nil).documentView;
      [win.window setContentSize:NSMakeSize(NSWidth(view.bounds), NSHeight(page.frame))]; // (all of it)
      [view layoutSubtreeIfNeeded];
      draw(view, name);
    };
    /** Nothing may be cut: every label as tall and as wide as its text wants. */
    auto whole = [&]() -> std::string {
      std::string cut;
      std::function<void(NSView*)> go = [&](NSView* v) {
        if (v.hidden) return;
        if ([v isKindOfClass:NSTextField.class]) {
          NSTextField* l = (NSTextField*)v;
          const NSSize wants = [l.cell cellSizeForBounds:NSMakeRect(0, 0, NSWidth(l.bounds) + 0.5, 1e5)];
          if (l.stringValue.length && (wants.height > NSHeight(l.bounds) + 1 || (l.maximumNumberOfLines == 1 && l.attributedStringValue.size.width > NSWidth(l.bounds) + 6))) cut += U(l.stringValue) + " | ";
        } else if ([v isKindOfClass:NSButton.class]) {
          if (v.intrinsicContentSize.width > NSWidth(v.bounds) + 1) cut += U(((NSButton*)v).title) + " | ";
        }
        for (NSView* s in v.subviews) go(s);
      };
      go(view);
      return cut;
    };

    /* ---- every case the words have: all of what they say is there, none of it cut */

    for (const Json& c : all.items()) {
      const std::string title = c["title"].str("");
      if (c["of"]["local"].b(false)) continue; // (a PC's own app shows itself)
      [win show:c["of"] name:c["name"].str("") online:c["online"].b(false)];
      [view layoutSubtreeIfNeeded];
      const Json& page = c["page"];
      std::string missing;
      auto there = [&](const Json& s) { if (!s.str("").empty() && !within(view, S(s.str()))) missing += s.str() + " | "; };
      there(page["line"]), there(page["verdict"]), there(page["wayTitle"]), there(page["wayNote"]);
      for (const Json& b : page["buttons"].items()) {
        NSButton* it = first<NSButton>(view, ^bool(NSButton* x) { return [x.identifier isEqualToString:S(b.items()[0].str(""))]; });
        if (!it || ![it.title isEqualToString:S(b.items()[1].str(""))] || it.enabled != b.items()[2].b(false)) missing += b.dump() + " | ";
        if (b.items()[0].str("") != "check") there(b.items()[3]);
      }
      for (const Json& r : page["rows"].items()) there(r.items()[1]), there(r.items()[3]);
      for (const Json& s : page["way"].items()) there(s.items()[0]), there(s.items()[1]);
      for (const Json& v : page["values"].items()) there(v.items()[0]), there(v.items()[1]);
      check(missing.empty(), ("\"" + title + "\": all of it is there" + (missing.empty() ? "" : " – missing: " + missing)).c_str());
      const std::string cut = whole();
      check(cut.empty(), ("\"" + title + "\": nothing is cut" + (cut.empty() ? "" : " – cut: " + cut)).c_str());
      check(!!named(@"Rendben") == page["wayOver"].b(false) && !!named(@"Asztal megnyitása") == page["wayOpen"].b(false), ("\"" + title + "\": what can be done with the steps").c_str());
    }

    /* ---- what is pressed */

    show("egy átlagos PC, minden megvan");
    check([win.window.title isEqualToString:@"Indítás és BIOS – IRODAI-PC"] && [text(@"name") isEqualToString:@"IRODAI-PC"], "whose it is: in the window and its title");
    check([text(@"verdict") containsString:@"nem érhető el a Zeyluból"], "whether its BIOS can be seen from here is said at the top");
    shot(@"mac-indítás-01-pc");
    [named(@"Kompatibilitás ellenőrzése") performClick:nil];
    check(took() == "check" && !up, "the check: at once, nothing is asked");
    [named(@"Újraindítás és visszakapcsolódás") performClick:nil];
    check(took().empty() && up && upOn == win.window && [said() containsString:@"Újraindítod ezt a gépet: IRODAI-PC?"] && [said() containsString:@"Mentsd el"], "a restart: asked first, with the computer's name and what it ends");
    check(up.buttons.count == 2 && [up.buttons[0].title isEqualToString:@"Újraindítás"] && !up.buttons[0].keyEquivalent.length && [up.buttons[1].title isEqualToString:@"Mégse"] &&
              [up.buttons[1].keyEquivalent isEqualToString:@"\x1b"] && up.buttons[0].enabled && !up.accessoryView,
          "… Return does not answer it, Esc does: Mégse");
    press(1);
    check(took().empty() && !up, "Mégse: nothing was asked for");
    [named(@"Újraindítás és visszakapcsolódás") performClick:nil];
    press(0);
    check(took() == "restart", "… its yes: once");
    NSButton* uefi = named(@"Újraindítás az UEFI-be – helyi kezeléssel");
    [uefi performClick:nil];
    NSButton* tick = (NSButton*)up.accessoryView;
    check([said() containsString:@"A Windows leállásakor megszűnik a távoli kép. A BIOS-ból a PC-nél tudsz kilépni."] && [tick.title isEqualToString:@"Van valaki a gépnél, aki folytatni tudja"] && !up.buttons[0].enabled,
          "the UEFI menu: what it means, and no yes before somebody is said to be there");
    [tick performClick:nil];
    check(up.buttons[0].enabled, "… confirmed: it can be pressed");
    [tick performClick:nil];
    check(!up.buttons[0].enabled, "… taken back: it cannot");
    [tick performClick:nil];
    press(0);
    check(took() == "firmware+near", "… asked for, with the word that somebody is at it");
    [uefi performClick:nil];
    press(1);
    check(took().empty(), "… Mégse: nothing");
    check(!named(@"BIOS megnyitása távolról").enabled && within(view, @"Ezen a gépen a Windows indulása előtti kép és vezérlés nem érhető el a Zeyluból."), "no remote console: its button does nothing, and says why");
    [named(@"BIOS megnyitása távolról") performClick:nil];
    check(took().empty() && !up, "… also when pressed");

    // while the question is up, the connection goes: it is taken away, and nothing was answered
    [uefi performClick:nil];
    [(NSButton*)up.accessoryView performClick:nil];
    show("ugyanaz, amikor nincs ott");
    check(!up && took().empty(), "the connection is lost while it is asked: the question goes, nothing is asked for");
    check(named(@"Ébresztés").enabled && !named(@"Kompatibilitás ellenőrzése").enabled && [text(@"line") containsString:@"Most nem érhető el"] && [text(@"checked") hasPrefix:@"Utolsó ellenőrzés: "], "not there: it can be woken, and when it was looked at last is said");
    shot(@"mac-indítás-02-nincs-ott");
    [named(@"Ébresztés") performClick:nil];
    check(took() == "wake" && !up, "waking it: asked for at once");

    /* ---- how a restart goes */

    show("újraindítás: gone");
    check(!named(@"Újraindítás és visszakapcsolódás").enabled && within(view, @"Már folyamatban van") == false && within(view, @"A kapcsolat megszűnt") && named(@"Rendben"), "while it is away: how far it is, and that it can be put away");
    shot(@"mac-indítás-03-újraindul");
    show("újraindítás: desk");
    shot(@"mac-indítás-04-visszatért");
    [named(@"Asztal megnyitása") performClick:nil];
    check(took() == "open", "back: its desktop can be opened from here");
    [named(@"Rendben") performClick:nil];
    check(took() == "done", "… and the steps put away");
    show("ébresztés elküldve");
    shot(@"mac-indítás-05-ébresztés");
    show("a gyártó olvasófelületéről is jött adat");
    check(within(view, @"Secure Boot") && within(view, @"Lenovo WMI"), "the maker's own values, with where they are from");
    shot(@"mac-indítás-06-gyártó");
    show("nem jön létre a kapcsolat");
    check([text(@"line") isEqualToString:@"Ez a gép most nem fogad kapcsolatot."], "no connection: the reason, in the engine's words");

    // a part is built anew only when what it says has changed (what has the keyboard stays where it is)
    show("egy átlagos PC, minden megvan");
    NSView* row = first<NSStackView>(view, ^bool(NSStackView* v) { return [v.accessibilityIdentifier isEqualToString:@"row-wake"]; });
    show("egy átlagos PC, minden megvan");
    check(row && row == first<NSStackView>(view, ^bool(NSStackView* v) { return [v.accessibilityIdentifier isEqualToString:@"row-wake"]; }), "told the same again: the rows stay");

    [win windowDidBecomeKey:[NSNotification notificationWithName:NSWindowDidBecomeKeyNotification object:win.window]];
    check(row && row == first<NSStackView>(view, ^bool(NSStackView* v) { return [v.accessibilityIdentifier isEqualToString:@"row-wake"]; }) && text(@"name").length && took().empty(), "in front again: the same, and nothing is asked for");

    [uefi performClick:nil];
    [win close];
    check(closed == 1 && !up && took().empty(), "closed while it asks: no answer, and said once");
    [win close];
    show("egy átlagos PC, minden megvan");
    check(closed == 1, "… and it stays closed");
  }
  printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
