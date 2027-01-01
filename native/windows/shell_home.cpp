// Home (shell.h): the gate, the three tabs and the profile beside them; and the question over any screen.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "channel.h"
#include "clock.h"
#include "power_words.h"
#include "shell.h"
#include "text.h"

namespace ss::ui {

namespace {

/** "2026. 12. 30." */
std::wstring dayText(double ms) {
  if (!(ms > 0)) return L"";
  const std::tm t = panel::localTime(int64_t(ms));
  char b[40];
  std::snprintf(b, sizeof b, "%04d. %02d. %02d.", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  return widen(b);
}

/** A row with a switch: its words beside it, as tall as they need. Returns where it ends. */
float switchRow(int id, float x, float y, float w, const std::wstring& title, const std::wstring& sub, bool on, bool enabled = true) {
  const float tw = w - 12 - 42 - 24, h = rowHeight(sub, tw, 48);
  wrappedRow({x, y, w, h}, tw, title, sub);
  toggleSwitch(id, {x, y, w, h}, on, enabled);
  return y + h;
}

/** Why a folder that was given cannot be opened now, in words. */
std::wstring closedText(const std::string& why) {
  return why == "denied" ? L"A Windows nem engedi megnyitni ezt a mappát." : why == "missing" ? L"Ez a mappa most nincs meg." : L"Ez a mappa most nem nyitható meg.";
}

}  // namespace

float Shell::heightOf(Screen s) {
  const bool was = measuring;
  measuring = true;
  const float h = s == Screen::Hosting ? drawHosting(widthOf(s)) : drawHome(widthOf(s));
  measuring = was;
  return h;
}

bool Shell::boxShown(int id) const {
  if (id >= ID_MODAL_EDIT && id <= ID_MODAL_EDIT3) return modal.open && size_t(id - ID_MODAL_EDIT) < std::min(modal.boxes.size(), kMostBoxes);
  if (transitioning || modal.open) return false;
  const bool in = account.isObject(), home = screen == Screen::Home, form = home && !in && !accResuming;
  switch (id) {
    case ID_CODE: return home && in && tab == kRoomsPane;
    case ID_ACC_USER:
    case ID_ACC_PASS: return form;
    case ID_ACC_AGAIN: return form && gateTab == 0;
    case ID_ACC_CODE: return form && gateTab == 1 && accCodeNeeded;
    case ID_GUEST_LINK: return home && !in;
    case ID_CHAT:
    case ID_NAME: return chatShown();
    default: return false;
  }
}

/* ------------------------------------------------ the question over the screen */

namespace {
constexpr float kQuestionW = 360, kQuestionSide = 168, kQuestionBox = 28; // (the box, the picture to scan in it, a text box)
}

/** How tall it is: its words, the picture to scan, its text boxes and its buttons. */
Shell::QuestionSize Shell::questionSize(float W) {
  QuestionSize s;
  s.w = std::min(kQuestionW, W - 40);
  C().measure(modal.title, 15, Semibold, s.w - 48, &s.title);
  C().measure(modal.text, 13, Regular, s.w - 48, &s.text);
  s.title = std::ceil(s.title);
  s.text = std::ceil(s.text);
  const float boxes = float(std::min(modal.boxes.size(), kMostBoxes));
  s.h = 24 + s.title + 8 + s.text + (modal.picture ? 16 + kQuestionSide : 0) + (modal.key.empty() ? 0 : 10 + 18) + (boxes > 0 ? 18 + boxes * (kQuestionBox + 8) - 8 : 0) + 22 + 30 + 22;
  return s;
}

float Shell::windowHeight() { return modal.title.empty() ? contentHeight : std::max(contentHeight, questionSize(widthOf(screen)).h + 40); }

void Shell::drawModal(float W, float H) {
  Canvas& c = C();
  const float k = A().to("modal", modal.open ? 1.0f : 0.0f, 170);
  if (k < 0.005f) {
    if (!modal.open) modal = Modal(); // (faded away: nothing of it is kept – an authenticator's key was in one)
    return;
  }
  if (modal.open) clearPlaces(); // only the question answers
  c.pushAlpha(k);
  c.fillRect({0, 0, W, H}, rgb(0x000000, 0.45f));
  const QuestionSize size = questionSize(W);
  const float w = size.w, in = w - 48, side = kQuestionSide, boxH = kQuestionBox;
  const size_t boxes = std::min(modal.boxes.size(), kMostBoxes);
  const Rect r{std::floor((W - w) / 2), std::floor((H - size.h) / 2), w, size.h};
  c.pushScale(A().spring("modalScale", modal.open ? 1.0f : 0.94f, 380, 0.7f), r.cx(), r.cy()); // (up on a spring)
  c.shadow(r, 14, 1.4f);
  c.fillRound(r, 14, rgb(0x2E2E33));
  c.strokeRound(r, 14, rgb(0xFFFFFF, 0.12f), 1);
  const float x = r.x + 24;
  float y = r.y + 24;
  c.text(modal.title, {x, y, in, size.title + 2}, 15, Semibold, cText, Left, false, true);
  y += size.title + 8;
  c.text(modal.text, {x, y, in, size.text + 2}, 13, Regular, cMuted, Left, false, true);
  y += size.text;
  if (modal.picture) {
    // dark on white with the empty edge a reader needs, each dot as many whole pixels
    y += 16;
    const Rect paper{std::floor(r.cx() - side / 2), y, side, side};
    c.fillRound(paper, 8, cWhite);
    const int n = modal.picture->size;
    const float dotSide = std::max(1.0f, std::floor(side / c.pixel() / float(n + 8))) * c.pixel();
    const auto onPixel = [&](float v) { return std::round(v / c.pixel()) * c.pixel(); };
    const float left = onPixel(paper.cx() - dotSide * float(n) / 2), top = onPixel(paper.cy() - dotSide * float(n) / 2);
    for (int row = 0; row < n; row++)
      for (int col = 0; col < n; col++) {
        if (!modal.picture->dark(col, row)) continue;
        int end = col + 1; // (a run of dots in one)
        while (end < n && modal.picture->dark(end, row)) end++;
        c.fillRect({left + dotSide * float(col), top + dotSide * float(row), dotSide * float(end - col), dotSide}, rgb(0x000000));
        col = end;
      }
    y += side;
  }
  if (!modal.key.empty()) {
    y += 10;
    c.monoText(modal.key, {x - 12, y, in + 24, 18}, 12, Semibold, cText, Center);
    y += 18;
  }
  if (boxes > 0) {
    y += 18;
    for (size_t i = 0; i < boxes; i++) {
      const int id = ID_MODAL_EDIT + int(i);
      field(id, {x, y, in, boxH});
      fieldRects[id] = Rect{x, y, in, boxH}.offset(0, scroll); // (the question does not scroll: the text boxes' placing takes the scroll off)
      y += boxH + 8;
    }
    y -= 8;
  }
  y += 22;
  if (modal.cancel.empty()) {
    button(B_MODAL_OK, {x, y, in, 30}, modal.ok, Style::Primary);
  } else {
    // side by side, as wide as each other where both have room
    const float room = in - 10, half = room / 2, yes = buttonWidth(modal.ok), no = buttonWidth(modal.cancel);
    const float okW = yes > half ? std::min(yes, room - no) : no > half ? room - no : half;
    button(B_MODAL_CANCEL, {x, y, room - okW, 30}, modal.cancel, Style::Secondary);
    button(B_MODAL_OK, {x + room - okW + 10, y, okW, 30}, modal.ok, modal.danger ? Style::Danger : Style::Primary);
  }
  c.popScale();
  c.popAlpha();
}

/* ------------------------------------------------ Gépek */

/** Engedélyezés (where this device may say yes) and Eltávolítás. */
std::vector<RowButton> Shell::deviceButtons(const home::Device& d) {
  std::vector<RowButton> out;
  if (!d.approved && home::canApprove(account)) out.push_back({rowId(RowDoes::Approve, d.id), L"Engedélyezés", Style::Primary});
  out.push_back({rowId(RowDoes::RemoveDevice, d.id), L"Eltávolítás…"});
  return out;
}

/** Above Gépek: a device waits for a yes – or this one does. What settles it is right there, where one thing does. */
float Shell::notice(float x, float y, float w) {
  const std::wstring text = widen(home::deviceNotice(account));
  if (text.empty()) return y;
  std::vector<home::Device> waiting;
  if (home::canApprove(account))
    for (const home::Device& d : home::devices(account))
      if (!d.approved) waiting.push_back(d);
  std::vector<RowButton> buttons;
  if (waiting.size() == 1) buttons = deviceButtons(waiting[0]);
  else if (!waiting.empty()) buttons = {{B_DEVICES, L"Eszközök"}};
  else if (!home::someApproved(account)) buttons = {{B_TOTP, L"Hitelesítő kód bekapcsolása…"}};
  const float tw = w - 40 - 12;
  float th = 0;
  C().measure(text, 12, Regular, tw, &th);
  th = std::ceil(th);
  const float h = 11 + th + (buttons.empty() ? 0 : 10 + 24) + 12;
  group({x, y, w, h});
  if (!measuring) {
    C().icon(waiting.empty() ? Icon::Info : Icon::Warning, x + 21, y + 11 + 8, 16, waiting.empty() ? cMuted : cWarn, 1.7f);
    C().text(text, {x + 40, y + 11, tw, th + 2}, 12, Regular, cText, Left, false, true);
  }
  float bx = x + 40;
  for (const RowButton& b : buttons) {
    const Rect at{bx, y + 11 + th + 10, buttonWidth(b.label) - 6, 24};
    button(b.id, at, b.label, b.style, false, Icon::Play, b.enabled);
    bx += at.w + 8;
  }
  return y + h + 16;
}

/** The account's computers: Nézés and Irányítás apart, what else there is behind the dots. This one: how the others reach
 *  it is set in the profile. */
float Shell::computersPane(float x, float y, float w) {
  y = notice(x, y, w);
  std::vector<ListRow> rows;
  bool others = false;
  for (const home::Computer& c : computers()) {
    ListRow row;
    row.dot = !c.online ? cFaint : !c.own && c.watch.empty() ? cMuted : cOk;
    row.name = widen(c.name);
    row.state = widen(c.state);
    row.help = widen(c.help);
    if (c.own) {
      row.buttons = {{B_OWN_SETUP, L"Beállítás…"}, {rowId(RowDoes::ComputerMenu, c.id), L"", Style::Secondary, true, L"További műveletek", true}};
    } else {
      others = true;
      row.buttons = {{rowId(RowDoes::Watch, c.id), L"Nézés", Style::Secondary, !c.watch.empty(), row.help},
                     {rowId(RowDoes::Control, c.id), L"Irányítás", c.control.empty() ? Style::Secondary : Style::Primary, !c.control.empty(), row.help},
                     {rowId(RowDoes::ComputerMenu, c.id), L"", Style::Secondary, true, L"További műveletek", true}};
    }
    rows.push_back(std::move(row));
  }
  y = list(x, y, w, rows, L"Még nincs géped a fiókban.");
  if (!others) y += 8 + note(L"Másik géped itt jelenik meg, ha azon is belépsz ugyanebbe a fiókba.", x + 12, y + 8, w - 24, 11, cMuted);
  return y;
}

/* ------------------------------------------------ Szobák */

/** One field for a code or a link (it keeps what was typed in it – after a restart too), and what the account shares. */
float Shell::roomsPane(float x, float y, float w) {
  const float bw = 96;
  group({x, y, w, 78});
  if (!measuring) C().text(L"Szobakód vagy meghívólink", {x + 12, y + 11, w - 24, 18}, 13, Semibold, cText);
  field(ID_CODE, {x + 12, y + 37, w - 24 - bw - 10, 28});
  button(B_JOIN, {x + w - 12 - bw, y + 37, bw, 28}, L"Belépés", Style::Primary);
  y = errorText(joinErr, "joinErr", x, y + 78, w) + 8;
  y += note(L"A kódot vagy a linket a megosztótól kapod. Az ideiglenes meghívó kódja (például k7x2p-q9m4t) is ide írható.", x + 12, y, w - 24, 11, cMuted) + 20;
  y = heading(L"Szobáim", x, y, w);
  std::vector<ListRow> rows;
  for (const home::OpenRoom& r : home::openRooms(account)) {
    ListRow row;
    row.dot = r.sharing ? cOk : cFaint;
    row.name = widen(r.title);
    row.state = widen(r.state);
    if (r.own) row.side = L"ez a gép";
    else row.buttons.push_back({rowId(RowDoes::Enter, r.code), L"Belépés"});
    if (r.permanent) row.buttons.push_back({rowId(RowDoes::RoomMenu, r.code), L"", Style::Secondary, true, L"További műveletek", true}); // (its code lives until it is given up)
    rows.push_back(std::move(row));
  }
  return list(x, y, w, rows, L"Most egyik géped sem oszt meg képernyőt.");
}

/* ------------------------------------------------ Megosztás */

/** First only what it is for; then how, and the start. */
float Shell::sharePane(float x, float y, float w) {
  const auto offer = [&](int id, Icon icon, const wchar_t* title, const wchar_t* who) { y = choice(id, x, y, w, icon, title, who) + 10; };
  if (share == Share::Choices) {
    offer(B_FOR_SCREEN, Icon::Monitor, L"Képernyőmegosztás", kKinds[kScreenShare].who);
    offer(B_FOR_REMOTE, Icon::Remote, L"Távoli asztal", kKinds[kRemoteDesktop].who);
    offer(B_FOR_GAMES, Icon::Pad, L"Játék", L"Válaszd ki, ki játszik.");
    return errorText(shareErr, "shareErr", x, y - 10, w);
  }
  if (share == Share::Games) {
    offer(B_FOR_REMOTE_GAME, Icon::Remote, kKinds[kRemoteGame].title, kKinds[kRemoteGame].who);
    offer(B_FOR_LOCAL_GAME, Icon::Eye, kKinds[kLocalGame].title, kKinds[kLocalGame].who);
    y -= 10;
  } else {
    y = shareSetup(x, y, w);
  }
  y += 16;
  button(B_SHARE_BACK, {std::floor(x + w / 2 - 48), y, 96, 28}, L"Vissza", Style::Ghost, true, Icon::Back);
  return y + 28;
}

float Shell::shareSetup(float x, float y, float w) {
  const Kind& what = kKinds[size_t(kind)];
  const bool control = controlSession(what.type);
  if (!measuring) C().text(what.title, {x + 12, y, w - 24, 22}, 15, Bold, cText);
  y += 22 + 1;
  y += note(what.who, x + 12, y, w - 24, 12, cMuted) + 14;
  if (gamingHost()) y = localDevices(x, y, w);
  // what, in which picture format, how, with sound
  group({x, y, w, 172}, {y + 40, y + 86, y + 126});
  rowTitle({x, y, w, 40}, L"Képernyő");
  const float mw = popupWidth(screens.size(), [this](size_t i) { return screens[i]; }, w * 0.62f);
  popup(B_MONITOR, {x + w - 12 - mw, y + 9, mw, 22}, screens.empty() ? L"Nem találok képernyőt" : screens[size_t(std::clamp(monitor, 0, int(screens.size()) - 1))], !screens.empty());
  rowTitle({x, y + 40, w, 46}, L"Veszteségmentes kép", lossless ? L"bekapcsolva: minden képpont pontos" : L"kikapcsolva: H.265 (HEVC)", w - 78);
  toggleSwitch(B_LOSSLESS, {x, y + 40, w, 46}, lossless);
  rowTitle({x, y + 86, w, 40}, L"Minőség");
  const float qw = popupWidth(std::size(kQualities) + 1, [](size_t i) { return std::wstring((i < std::size(kQualities) ? kQualities[i] : kLosslessQuality).name); }, w * 0.5f);
  popup(B_QUALITY, {x + w - 12 - qw, y + 95, qw, 22}, currentQuality().name, !lossless);
  rowTitle({x, y + 126, w, 46}, L"A gép hangja", L"5.1 / 7.1 térhang is");
  toggleSwitch(B_AUDIO, {x, y + 126, w, 46}, audio);
  y += 172 + 6;
  y += note(currentQuality().hint, x + 12, y, w - 24, 11, cMuted) + 14;
  // the room: permanent (always the same code); one that is controlled: who comes in, and how
  const std::wstring kept = L"mindig ugyanaz a kód, a szerver újraindulása után is", mine = L"amelyeket a fiókodban jóváhagytál", asks = L"kikapcsolva itt, ezen a gépen kell igent mondani";
  const float tw = w - 12 - 42 - 24, keptH = rowHeight(kept, tw, 48), mineH = rowHeight(mine, tw, 48), asksH = rowHeight(asks, tw, 48);
  const bool own = ownDevicesComeIn();
  if (control) group({x, y, w, keptH + mineH + asksH}, {y + keptH, y + keptH + mineH});
  else group({x, y, w, keptH});
  y = switchRow(B_PERMANENT, x, y, w, L"Állandó szoba", kept, permanent);
  if (control) {
    y = switchRow(B_OWN_DEVICES, x, y, w, L"Saját eszközeim párosítás nélkül", mine, own);
    y = switchRow(B_AGENT_UNATTENDED, x, y, w, L"Kérdés nélkül irányíthatják", asks, number(L"AgentUnattended", 1) != 0);
  }
  y += 6;
  y += note(!control ? L"A linkkel az nézheti, akinek van fiókja. Akinek nincs, annak megosztás közben az Ideiglenes nézés résznél készíthetsz lejáró linket."
            : own    ? L"A fiókodban jóváhagyott eszközeid egy kattintással bejönnek. Mást megosztás közben az Eszköz párosítása gombbal engedhetsz be, eszközönként egyszer."
                     : L"Új eszközt megosztás közben az Eszköz párosítása gombbal engedhetsz be. Ezt eszközönként egyszer kell megtenni.",
            x + 12, y, w - 24, 11, cMuted) + 22;
  button(B_SHARE, {std::floor(x + w / 2 - 115), y, 230, 28}, L"Indítás", Style::Primary);
  return errorText(shareErr, "shareErr", x, y + 28, w);
}

/** The mice and keyboards connected here: who plays at this computer uses them (and a short try of the mouse). */
float Shell::localDevices(float x, float y, float w) {
  const auto& devices = hid.devices;
  const size_t mice = size_t(std::count_if(devices.begin(), devices.end(), [](const LocalHidDevice& d) { return d.mouse; })); // (and touchpads)
  const size_t pads = size_t(std::count_if(devices.begin(), devices.end(), [](const LocalHidDevice& d) { return d.touchpad; }));
  const std::wstring summary = !hid.ok ? L"A lista nem érhető el" : devices.empty() ? L"Nincs észlelt eszköz" :
      std::to_wstring(mice - pads) + L" egér  ·  " + (pads ? std::to_wstring(pads) + L" érintőpad  ·  " : L"") +
      std::to_wstring(devices.size() - mice) + L" billentyűzet";
  const bool expanded = showHid && !devices.empty();
  const bool test = expanded && mice && screen == Screen::Home;
  const bool probing = mouse.mode == MouseMode::Probe;
  const float h = 50 + (expanded ? 26.0f * float(devices.size()) + 20.0f * float(mice) + 6 : 0) + (test ? 46 : 0);
  group({x, y, w, h});
  rowTitle({x, y, w, 50}, L"Helyi eszközök", summary, w - 12 - 134 - 8);
  button(B_LOCAL_HID, {x + w - 134, y + 12, 122, 26}, expanded ? L"Elrejtés" : L"Eszközlista", Style::Secondary, false, Icon::Info, !devices.empty());
  if (expanded && !measuring) {
    float line = y + 50;
    if (test) {
      C().text(probing ? L"Egérpróba  ·  30 mp" : L"Helyi egérpróba", {x + 12, line, w - 154, 22}, 12, Semibold, probing ? cOk : cText);
      const auto hint = mouseError ? std::wstring(L"Nem sikerült elindítani a próbát.") : probing ? mouse.reading() :
                        std::wstring(L"30 másodpercig, csak ebben az ablakban.");
      C().text(hint, {x + 12, line + 22, w - 24, 20}, 11, Regular, mouseError ? cWarn : cMuted);
      button(B_MOUSE_TEST, {x + w - 134, line, 122, 24}, probing ? L"Leállítás" : L"Próba indítása", Style::Secondary);
      line += 46;
    }
    unsigned idx = 0;
    for (const auto& device : devices) {
      const bool active = probing && mouse.source && mouse.source == device.handle;
      const auto label = device.touchpad ? std::wstring(L"Érintőpad") :
                         device.mouse ? L"Egér " + std::to_wstring(++idx) : std::wstring(L"Billentyűzet");
      C().text(label, {x + 12, line, 90, 26}, 12, Regular, active ? cOk : cMuted);
      C().text(device.name, {x + 104, line, w - 116, 26}, 12, Regular, active ? cOk : cText, Right);
      line += 26;
      if (device.mouse) {
        C().text(mouseDetails(device), {x + 12, line - 2, w - 24, 20}, 11, Regular, cMuted, Right);
        line += 20;
      }
    }
  }
  return y + h + 14;
}

/* ------------------------------------------------ the profile */

/** Who is signed in, and how well that is guarded; the account's devices; how the others reach this computer. */
float Shell::profilePane(float x, float y, float w) {
  const bool code = account["totp"].b(false);
  const size_t passkeys = account["passkeys"].isArray() ? account["passkeys"].size() : 0;
  ListRow who, guarded;
  who.dot = deviceNotKept ? cWarn : cOk;
  who.name = widen(account["user"].str(""));
  who.state = L"belépve";
  if (deviceNotKept)
    who.help = L"A Windows nem őrizte meg ennek a gépnek a kulcsát, ezért a fiókod most nem látja eszköznek, és innen a gépeid nem irányíthatók. Indítsd újra a Zeylut.";
  who.buttons = {{B_ACC_LOGOUT, L"Kijelentkezés"}};
  guarded.dot = code || passkeys ? cOk : cFaint;
  guarded.name = L"Biztonság";
  guarded.state = std::wstring(L"hitelesítő kód: ") + (code ? L"be" : L"ki") + L" · passkey: " + (passkeys ? std::to_wstring(passkeys) : L"nincs");
  guarded.buttons = {{B_SECURITY, L"Beállítás…"}};
  y = list(x, y, w, {who, guarded}) + 20;
  y = deviceList(x, y, w);
  y = heading(L"Ennek a gépnek az állandó elérése", x, y, w);
  y = agentRows(x, y, w);
  if (agent.on && agentFilesOn()) y = placeRows(x, y + 20, w);
  // the devices paired with this computer: each can be taken back alone
  auto paired = listed(Keep::Paired);
  if (!paired.empty()) {
    std::sort(paired.begin(), paired.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
    std::vector<ListRow> rows;
    for (const auto& [key, name] : paired) {
      ListRow row;
      row.dot = rgb(0, 0); // (whether it is here now is not known)
      row.name = widen(name);
      row.buttons = {{rowId(RowDoes::Unpair, key), L"Megszüntetés…"}};
      rows.push_back(std::move(row));
    }
    y = heading(L"Ezzel a géppel párosítva", x, y + 20, w);
    y = list(x, y, w, rows);
  }
  return errorText(accErr, "accErr", x, y, w);
}

/** The devices the account is signed in on. (A server from before them: nothing of this.) */
float Shell::deviceList(float x, float y, float w) {
  std::vector<ListRow> rows;
  for (const home::Device& d : home::devices(account)) {
    ListRow row;
    row.dot = d.approved ? cOk : cWarn;
    row.name = widen(d.name);
    row.state = widen(d.state);
    row.help = L"Belépett: " + dayText(d.added) + L" · utoljára itt: " + dayText(d.seen);
    row.buttons = deviceButtons(d);
    rows.push_back(std::move(row));
  }
  if (rows.empty()) return y;
  y = heading(L"Eszközök", x, y, w);
  y = list(x, y, w, rows) + 6;
  std::wstring text = L"A jóváhagyott eszközeid párosítás nélkül érhetik el azokat a gépeidet, amelyeken ezt bekapcsoltad. Az új eszközt a szerver mutatja be a gépednek. Ha ebben nem "
                      L"akarsz megbízni, hagyd kikapcsolva a gépen, és párosíts linkkel.";
  // (every approved device lost, only a stronger sign-in makes a new one an approved one: said while it can be set up)
  if (!account["totp"].b(false) && !(account["passkeys"].isArray() && account["passkeys"].size()))
    text += L"\n\nHa minden jóváhagyott eszközöd elveszne, passkey-jel vagy hitelesítő kóddal belépve az új eszközöd rögtön jóváhagyott lesz. Egyik sincs még beállítva: a Biztonság "
            L"alatt megteheted.";
  return y + note(text, x + 12, y, w - 24, 11, cMuted) + 20;
}

/** Állandó elérés: the service (set up once, as an administrator), on or off for this Windows user, and who comes in. */
float Shell::agentRows(float x, float y, float w) {
  if (nowMs() - agentCheckedAt > 3000) refreshAgent();
  const float bw = 120, tw = w - 12 - bw - 24, sw = w - 12 - 42 - 24;
  const std::wstring said = agentBusy ? L"A Windows most az engedélyedre vár…" : agent.said;
  const std::wstring old = agent.old.empty() ? L"" : L"most még a régi (" + agent.old + L") fut; a Windows rendszergazdai engedélyt kér hozzá";
  const std::wstring mine = L"amelyeket a fiókodban jóváhagytál", asks = L"kikapcsolva itt, ezen a gépen kell igent mondani";
  const std::wstring see = widen(places::kViewHint), drive = widen(places::kControlHint), copy = widen(places::kFilesHint);
  const std::wstring start = L"ébreszthető-e, újraindítható-e távolról, és mit közöl a BIOS-áról";
  const bool own = ownDevicesComeIn(), view = agentViewOn(), control = agentControlOn(), files = agentFilesOn(), without = control || files;
  const float oldH = old.empty() ? 0 : rowHeight(old, tw, 54), mainH = rowHeight(said, tw, 54), startH = rowHeight(start, tw, 48);
  float all = oldH + mainH + startH;
  if (agent.on) all += rowHeight(mine, sw, 48) + rowHeight(see, sw, 48) + rowHeight(drive, sw, 48) + rowHeight(copy, sw, 48) + (without ? rowHeight(asks, sw, 48) : 0);
  group({x, y, w, all});
  if (oldH > 0) {
    wrappedRow({x, y, w, oldH}, tw, L"Frissítés az új verzióra", old);
    button(B_AGENT_UPDATE, {x + w - 12 - bw, std::floor(y + oldH / 2 - 12), bw, 24}, L"Frissítés", Style::Primary, false, Icon::Play, !agentBusy);
    y += oldH;
    rowLine(x, y, w);
  }
  wrappedRow({x, y, w, mainH}, tw, L"Állandó elérés", said);
  button(B_AGENT, {x + w - 12 - bw, std::floor(y + mainH / 2 - 12), bw, 24}, agentBusy ? L"Telepítés…" : agent.on ? L"Kikapcsolás" : L"Bekapcsolás",
         agent.on ? Style::Secondary : Style::Primary, false, Icon::Play, !agentBusy);
  y += mainH;
  if (agent.on) {
    rowLine(x, y, w);
    y = switchRow(B_OWN_DEVICES, x, y, w, L"Saját eszközeim párosítás nélkül", mine, own);
    rowLine(x, y, w);
    y = switchRow(B_AGENT_VIEW, x, y, w, widen(places::kView), see, view);
    rowLine(x, y, w);
    y = switchRow(B_AGENT_CONTROL, x, y, w, widen(places::kControl), drive, control, view); // (nobody drives what they cannot see)
    rowLine(x, y, w);
    y = switchRow(B_AGENT_FILES, x, y, w, widen(places::kFiles), copy, files);
    if (without) { // (each time anew, or not)
      rowLine(x, y, w);
      y = switchRow(B_AGENT_UNATTENDED, x, y, w, L"Kérdés nélkül", asks, number(L"AgentUnattended", 1) != 0);
    }
  }
  // (on or off: this computer can be looked at here)
  rowLine(x, y, w);
  wrappedRow({x, y, w, startH}, tw, widen(powerwords::kName), start);
  button(B_OWN_START, {x + w - 12 - bw, std::floor(y + startH / 2 - 12), bw, 24}, L"Megnyitás…", Style::Secondary);
  y += startH;
  // (off: what it will be like, turned on – the first time the account's own devices come in with it: agentTurnOn)
  const bool comeIn = agent.on || !agentFirstTime() ? own : true;
  y += 6;
  return y + note(std::wstring(agent.on ? L"Ez a gép az ablak bezárása után is elérhető marad. A tálcaikonon látod, ki kapcsolódik, és ott azonnal le is állíthatod. "
                                        : L"Bekapcsolva ez a gép ablak nélkül is elérhető, amíg be vagy lépve a Windowsba. A tálcaikonon látod, ki kapcsolódik, és ott azonnal le is állíthatod. ") +
                      (comeIn ? L"A fiókodban jóváhagyott eszközeid párosítás nélkül érik el, más csak akkor, ha ezzel a géppel párosítottad. "
                              : L"Csak azok az eszközök érik el, amelyeket ezzel a géppel párosítottál. ") +
                      L"Zárolt képernyőn senki nem irányíthatja.",
                  x + 12, y, w - 24, 11, cMuted);
}

/** The folders the devices that come in may use: each with its direction, and why it cannot be opened now, if so. */
float Shell::placeRows(float x, float y, float w) {
  y = heading(widen(places::kFolders), x, y, w);
  const std::vector<places::Place> all = agentPlaces();
  const std::vector<std::string> names = places::titles(all);
  std::vector<ListRow> rows;
  for (size_t i = 0; i < all.size(); i++) {
    ListRow row;
    const auto why = placeWhy.find(all[i].path);
    row.dot = why == placeWhy.end() ? cOk : cWarn;
    row.name = widen(names[i]);
    row.state = widen(all[i].path);
    if (why != placeWhy.end()) row.help = closedText(why->second);
    row.buttons = {{rowId(RowDoes::PlaceWay, all[i].path), widen(places::kWays[places::way(all[i])])},
                   {rowId(RowDoes::PlaceOff, all[i].path), L"", Style::Secondary, true, L"Mappa elvétele: " + row.name, true, Icon::Close}};
    rows.push_back(std::move(row));
  }
  y = list(x, y, w, rows, widen(places::kNoFolders)) + 8;
  const std::wstring add = widen(places::kAdd);
  const float bw = buttonWidth(add) + 20;
  button(B_PLACE_ADD, {x + w - bw, y, bw, 26}, add, Style::Secondary, true, Icon::Plus);
  y += 26 + 8;
  return y + note(widen(places::kFoldersNote), x + 12, y, w - 24, 11, cMuted);
}

/* ------------------------------------------------ the gate */

/** Nothing without an account – a new one, or signing in – except, for a guest, a temporary invitation. */
float Shell::gatePane(float x, float y, float w) {
  const float mid = x + w / 2;
  if (accResuming) { // the sign-in kept from last time: while the server answers
    const std::wstring wait = accWait.empty() ? L"Belépés a fiókodba…" : accWait;
    if (!measuring) {
      const float tw = std::min(C().measure(wait, 13, Regular) + 4, w - 25), left = std::floor(mid - (tw + 21) / 2);
      spinner(left + 8, y + 10, 7, cMuted);
      C().text(wait, {left + 25, y, tw, 20}, 13, Regular, cText);
    }
    y += 20 + 16;
    button(B_GATE_OTHER, {std::floor(mid - 105), y, 210, 28}, L"Belépés másik fiókkal", Style::Secondary);
    y += 28;
  } else {
    const bool create = gateTab == 0, code = !create && accCodeNeeded;
    segmented({std::floor(mid - 165), y, 330, 28}, {{B_GATE_NEW, L"Fiók létrehozása"}, {B_GATE_HAVE, L"Van már fiókom"}}, gateTab, "gatepos", !accBusy);
    y += 28 + 18;
    const float rows = create || code ? 3.0f : 2.0f;
    group({x, y, w, 40 * rows});
    rowTitle({x, y, w, 40}, L"Felhasználónév");
    field(ID_ACC_USER, {x + w - 12 - 220, y + 8, 220, 24});
    rowLine(x, y + 40, w);
    rowTitle({x, y + 40, w, 40}, L"Jelszó");
    field(ID_ACC_PASS, {x + w - 12 - 220, y + 48, 220, 24});
    if (rows > 2) {
      rowLine(x, y + 80, w);
      rowTitle({x, y + 80, w, 40}, create ? L"Jelszó újra" : L"Hitelesítő kód");
      field(create ? ID_ACC_AGAIN : ID_ACC_CODE, {x + w - 12 - 220, y + 88, 220, 24});
    }
    y += 40 * rows + 6;
    y += note(create ? L"A név 3–32 jel lehet: kis angol betű, szám, pont, kötőjel, aláhúzás."
              : code ? L"Írd be a kódot a hitelesítő alkalmazásból."
                     : L"Lépj be ugyanezzel a fiókkal a másik gépeiden is: így innen irányíthatod őket.",
              x + 12, y, w - 24, 11, cMuted) + 20;
    button(B_ACC_LOGIN, {std::floor(mid - 115), y, 230, 28}, create ? (accBusy ? L"Létrehozás…" : L"Fiók létrehozása") : (accBusy ? L"Belépés…" : L"Belépés"), Style::Primary,
           false, Icon::Play, !accBusy);
    y += 28;
    y = errorText(accErr, "accErr", x, y, w);
  }
  y = heading(L"Ideiglenes nézés", x, y + 28, w);
  group({x, y, w, 44});
  field(ID_GUEST_LINK, {x + 12, y + 10, w - 24 - 110, 24});
  button(B_GUEST, {x + w - 12 - 100, y + 10, 100, 24}, L"Megnézem", Style::Secondary);
  y += 44 + 6;
  y += note(L"Fiók nélkül csak az nézhet, akinek a megosztó ideiglenes linket vagy kódot küldött. Irányítani ezzel nem lehet.", x + 12, y, w - 24, 11, cMuted);
  return errorText(guestErr, "guestErr", x, y, w);
}

/* ------------------------------------------------ home */

/** The gate until there is an account, then the three tabs with the profile beside them. */
float Shell::drawHome(float W) {
  Canvas& c = C();
  const bool in = account.isObject();
  const float w = kHomeW, x = std::floor((W - w) / 2);
  float y = kTopPad;
  // a new window (watching more at once) and the About window (the Mac has these in its menus)
  const Rect more{W - 10 - 30 - 4 - 30, 8, 30, 30}, about{W - 10 - 30, 8, 30, 30};
  if (in) {
    button(B_NEW, more, L"", Style::Ghost, true, Icon::Plus);
    tip(B_NEW, more, L"Új ablak (Ctrl+N)");
  }
  button(B_ABOUT, about, L"", Style::Ghost, true, Icon::Info);
  tip(B_ABOUT, about, L"Névjegy");
  if (!in) {
    if (!measuring) c.appIcon({std::floor(W / 2 - 42), y, 84, 84});
    y += 84 + 12;
  }
  if (!measuring) c.text(SS_PICK(L"Zeylu", L"Zeylu Teszt"), {x, y, w, 28}, 22, Bold, cWhite, Center);
  y += 28;
  if (kTestBuild) { // (where it goes is plain to see, and changed here)
    const Rect at{x + 40, y + 4, w - 80, 24};
    button(B_SERVER, at, L"Kiszolgáló: " + widen(server), Style::Ghost, true, Icon::Link);
    tip(B_SERVER, at, L"Tesztváltozat – kattints a kiszolgáló átállításához");
    y += 28;
  }
  if (in) {
    y += 16;
    const Rect profile{x + w - 30, y - 1, 30, 30};
    segmented({x, y, w - 40, 28}, {{B_TAB0, L"Gépek"}, {B_TAB1, L"Szobák"}, {B_TAB2, L"Megosztás"}}, tab == kProfilePane ? -1 : tab, "tabpos");
    button(B_PROFILE, profile, L"", tab == kProfilePane ? Style::Primary : Style::Secondary, true, Icon::User); // (lit while it is open)
    tip(B_PROFILE, profile, L"Profil és beállítások");
    y += 28 + 22;
  } else {
    y += 4;
    if (!measuring)
      c.text(accResuming ? L"Képernyőmegosztás hanggal, a lehető legkisebb késéssel." : L"Hozz létre fiókot, vagy lépj be. Utána eléred a gépeidet.",
             {x - kSide, y, w + 2 * kSide, 18}, 13, Regular, cMuted, Center);
    y += 18 + 24;
  }
  // another pane comes in from its side on a spring; a wrong password shakes it (as the Mac's login)
  if (!measuring && shakeAt > 0) {
    if (A().now() >= shakeAt) {
      A().kick("shake", 760);
      shakeAt = 0;
    } else {
      A().keepGoing();
    }
  }
  const float pane = measuring ? 1.0f : A().spring("pane", 1, 440, 0.86f);
  const float shake = measuring ? 0.0f : A().spring("shake", 0, 120, 0.2f);
  paneDx = std::round((1 - pane) * (paneBack ? -26.0f : 26.0f) + shake);
  c.pushAlpha(std::clamp(pane, 0.0f, 1.0f));
  if (!measuring) c.pushTranslate(paneDx, 0); // (measuring: no drawing, no target to move)
  y = !in                      ? gatePane(x, y, w)
      : tab == kComputersPane ? computersPane(x, y, w)
      : tab == kRoomsPane     ? roomsPane(x, y, w)
      : tab == kSharePane     ? sharePane(x, y, w)
                              : profilePane(x, y, w);
  if (!measuring) c.popTranslate();
  c.popAlpha();
  paneDx = 0;
  if (!updateVersion.empty()) {
    y += 20;
    const Rect r{std::floor(W / 2 - 110), y, 220, 26};
    if (updating && updateProgress >= 0) {
      if (!measuring) {
        const float k = A().to("updateBar", float(updateProgress) / 100.0f, 250);
        c.fillRound(r, r.h / 2, rgb(0xFFFFFF, 0.12f));
        c.fillRound({r.x, r.y, std::max(r.h, r.w * k), r.h}, r.h / 2, cAccent);
        c.text(L"Letöltés… " + std::to_wstring(updateProgress) + L"%", r, 12, Semibold, cWhite, Center);
      }
    } else {
      button(B_UPDATE, r, updating ? L"Telepítés…" : L"Frissítés: " + widen(updateVersion), Style::Secondary, true, Icon::Download, !updating);
    }
    y += 26;
  }
  return y + kBottomPad;
}

}  // namespace ss::ui
