// The sharing window (shell.h): the room, who watches and who controls, the temporary invitations, the chat – and what the
// room's engine says meanwhile.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <map>

#include "clock.h"
#include "shell.h"
#include "text.h"

namespace ss::ui {

namespace {

// (the invitations' menu: the kinds with their lifetimes, 10 numbers each; the rest)
enum { kInvite0 = 1000, kInviteShort = 2000, kInviteOnly, kRevoke0 = 3000 };
constexpr size_t kMostInvites = 20; // (the server keeps no more for a room)

Color latencyColor(double ms) { return ms < 40 ? cOk : ms < 90 ? cWarn : cErr; }

/** "12.31. 18:05" */
std::wstring dayAndTime(double ms) {
  const std::tm t = panel::localTime(int64_t(ms));
  char b[60];
  std::snprintf(b, sizeof b, "%02d.%02d. %02d:%02d", t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
  return widen(b);
}

}  // namespace

std::wstring pathName(const std::string& path) {
  static const std::map<std::string, std::wstring> names = {
      {"lan", L"helyi hálózat"}, {"internet", L"interneten át"}, {"relay", L"a szerveren át"}, {"turn", L"TURN relén át"}, {"tcp", L"HTTPS-en át"}};
  const auto it = names.find(path);
  return it == names.end() ? widen(path) : it->second;
}

/* ------------------------------------------------ the viewers */

namespace {

/** The way it watches, and the sound it gets – said, never switched silently: Opus (lossy, low delay) or lossless FLAC. */
std::wstring viewerText(const Json& v) {
  const std::string state = v["state"].str(""), sound = v["audio"].str("");
  if (state == "unsupported") return L"nem tud nézni: " + widen(v["whyText"].str(""));
  if (state == "retrying") return L"kapcsolat újra… " + widen(v["whyText"].str(""));
  if (state != "connected") return L"kapcsolódik…";
  std::wstring text = L"közvetlen mód · " + pathName(v["path"].str(""));
  if (v["quiet"].b(false)) return text + L" · a képernyőt nem nézi"; // (it has the window about its start open)
  text += sound == "opus" ? L" · hang: Opus (veszteséges, gyors)" : sound == "flac" ? L" · hang: FLAC (veszteségmentes)" : L"";
  if (v["audioWhy"].isString()) text += L" – " + widen(v["audioWhy"].str(""));
  if (v["guest"].b(false)) text += L" · vendég (meghívóval), csak néz";
  if (v["droppedVideo"].num(0) || v["droppedAudio"].num(0))
    text += L" · kihagyva: " + std::to_wstring(uint64_t(v["droppedVideo"].num(0))) + L" kép, " + std::to_wstring(uint64_t(v["droppedAudio"].num(0))) + L" hangcsomag";
  return text;
}

/** Its row: the name and the numbers, and under them all of the words. */
float viewerHeight(const Json& v, float w) {
  float h = 0;
  C().measure(viewerText(v), 11, Regular, w - 30 - 12, &h);
  return std::max(46.0f, 7 + 18 + std::ceil(h) + 8);
}

}  // namespace

void Shell::viewerRow(const Json& v, const Rect& r) {
  if (measuring) return;
  Canvas& c = C();
  const std::string id = v["id"].str(""), state = v["state"].str(""), name = v["name"].str("");
  const float a = A().spring("v" + id, 1, 420, 0.78f); // (a new one comes in on a spring)
  const bool connected = state == "connected";
  c.pushAlpha(std::clamp(a, 0.0f, 1.0f));
  c.pushScale(0.94f + 0.06f * a, r.cx(), r.cy());
  const float top = r.y + 7;
  dot(r.x + 16, top + 9, connected ? cOk : state == "unsupported" ? cErr : state == "retrying" ? cWarn : cFaint);
  // the numbers, right to left; the latency in its colour
  std::vector<std::pair<std::wstring, Color>> parts;
  if (connected) {
    char b[48];
    if (v["fps"].isNumber()) parts.push_back({std::to_wstring(int(v["fps"].num())) + L" FPS", cMuted});
    if (v["kbps"].isNumber()) {
      std::snprintf(b, sizeof b, "%.1f Mbit/s", v["kbps"].num() / 1000);
      parts.push_back({widen(b), cMuted});
    }
    if (v["rtt"].isNumber()) parts.push_back({L"RTT " + std::to_wstring(int(std::lround(v["rtt"].num()))) + L" ms", cMuted});
    if (v["lat"].isNumber()) parts.push_back({L"~" + std::to_wstring(int(std::lround(v["lat"].num()))) + L" ms", latencyColor(v["lat"].num())});
  }
  float x = r.right() - 12;
  for (size_t i = parts.size(); i-- > 0;) {
    const bool last = i + 1 == parts.size() && v["lat"].isNumber();
    const float w = c.measure(parts[i].first, 11.5f, last ? Semibold : Regular);
    x -= w;
    c.text(parts[i].first, {x, top, w + 2, 18}, 11.5f, last ? Semibold : Regular, parts[i].second);
    if (i > 0) {
      const float dw = c.measure(L" · ", 11.5f, Regular);
      x -= dw;
      c.text(L" · ", {x, top, dw + 2, 18}, 11.5f, Regular, cFaint);
    }
  }
  c.text(name.empty() ? L"Néző #" + std::to_wstring(int(v["n"].num())) : widen(name), {r.x + 30, top, std::max(40.0f, x - 12 - (r.x + 30)), 18}, 13, Medium, cText);
  c.text(viewerText(v), {r.x + 30, top + 18, r.w - 30 - 12, r.h - 25}, 11, Regular, cMuted, Left, false, true);
  c.popScale();
  c.popAlpha();
}

/* ------------------------------------------------ the room's chat */

/** A colour of its own for each writer – the website's: hsl(hash % 360, 80%, 74%). */
Color nameColor(const std::string& from) {
  uint32_t h = 0;
  for (unsigned char ch : from) h = h * 31 + ch;
  h *= 2654435761u; // (the golden angle apart: viewers v7 and v8 far apart)
  const float hue = float(std::floor(double(h) / 4294967296.0 * 360.0)) / 60.0f, l = 0.74f, ch = (1 - std::fabs(2 * l - 1)) * 0.8f;
  const float x = ch * (1 - std::fabs(std::fmod(hue, 2.0f) - 1)), m = l - ch / 2;
  const float rgbv[6][3] = {{ch, x, 0}, {x, ch, 0}, {0, ch, x}, {0, x, ch}, {x, 0, ch}, {ch, 0, x}};
  const float* v = rgbv[std::min(5, int(hue))];
  return {v[0] + m, v[1] + m, v[2] + m, 1};
}

ChatLine chatLine(const Json& m) {
  ChatLine l;
  l.name = widen(m["name"].str());
  l.text = widen(m["text"].str());
  l.from = m["from"].str();
  l.mine = m["mine"].b(false);
  l.host = m["host"].b(false);
  if (m["at"].isNumber()) {
    const std::tm t = panel::localTime(int64_t(m["at"].num()));
    char b[24];
    std::snprintf(b, sizeof b, "%02d:%02d", t.tm_hour, t.tm_min);
    l.time = widen(b);
  }
  return l;
}

/** The messages in r, the newest at the bottom (the wheel scrolls back). */
void Shell::chatMessages(const Rect& r) {
  chatList = {r.x, r.y - (screen == Screen::Viewing ? 0 : scroll), r.w, r.h};
  if (measuring) return;
  Canvas& c = C();
  if (chat.empty()) {
    c.text(screen == Screen::Hosting ? L"Itt beszélgethetsz a nézőkkel – ők is írhatnak." : L"Még senki nem írt. Köszönj a többieknek!", r.inset(18, 0), 12.5f, Regular, cMuted, Center, true, true);
    return;
  }
  const float w = r.w - 28;
  float total = 0;
  for (ChatLine& m : chat) {
    if (m.hw != w) { // (measured once: a message's height at this width)
      float th = 0;
      c.measure(m.text.empty() ? L" " : m.text, 13, Regular, w, &th);
      m.h = 17 + th;
      m.hw = w;
    }
    total += m.h + 10;
  }
  chatBackTarget = std::clamp(chatBackTarget, 0.0f, std::max(0.0f, total + 8 - r.h));
  const float back = A().to("chatback", chatBackTarget, 120);
  c.pushClip(r);
  float y = r.bottom() - 8 + back;
  for (size_t i = chat.size(); i-- > 0 && y > r.y;) {
    const ChatLine& m = chat[i];
    y -= m.h;
    if (y < r.bottom()) {
      float x = r.x + 14;
      const float nw = c.measure(m.name, 12, Semibold);
      c.text(m.name, {x, y, nw + 2, 16}, 12, Semibold, m.host ? cAccent : nameColor(m.from));
      x += nw + 6;
      const std::wstring tag = m.host ? (m.mine ? L"megosztó (te)" : L"megosztó") : m.mine ? L"(te)" : L"";
      if (!tag.empty()) {
        const float tw = c.measure(tag, 10.5f, Regular);
        c.text(tag, {x, y, tw + 2, 16}, 10.5f, Regular, cFaint);
        x += tw + 6;
      }
      c.text(m.time, {x, y, 60, 16}, 10.5f, Regular, cFaint);
      c.text(m.text, {r.x + 14, y + 17, w + 2, m.h - 15}, 13, Regular, m.mine ? cWhite : cText, Left, false, true);
    }
    y -= 10;
  }
  c.popClip();
}

/** How tall the box to write in is, with the name and the note under it. */
float Shell::chatInputHeight(float w) {
  float h = 30 + 8 + 26;
  if (!chatNote.empty()) {
    float nh = 0;
    C().measure(chatNote, 11.5f, Regular, w - 4, &nh);
    h += 6 + nh;
  }
  return h;
}

/** The box to write in and the send button; the name under them; a note (too fast, not sent…). */
void Shell::chatInput(float x, float y, float w) {
  const Rect send{x + w - 38, y, 38, 30};
  field(ID_CHAT, {x, y, w - 38 - 8, 30});
  button(B_CHAT_SEND, send, L"", Style::Primary, true, Icon::Send);
  tip(B_CHAT_SEND, send, L"Küldés (Enter)");
  y += 30 + 8;
  if (!measuring) C().text(L"Neved", {x + 2, y, 50, 26}, 12, Regular, cMuted);
  field(ID_NAME, {x + 52, y, w - 52, 26});
  y += 26;
  if (!chatNote.empty()) note(chatNote, x + 2, y + 6, w - 4, 11.5f, cWarn);
}

/** A note under the box to write in (too fast, not sent…); `lasting`: until the next one. */
void Shell::setChatNote(const std::wstring& text, bool lasting) {
  chatNote = text;
  chatNoteAt = lasting ? 0 : nowMs();
  relayout();
}

void Shell::sendChat() {
  const std::wstring t = trimmed(boxText(ID_CHAT));
  if (t.empty()) return;
  if (!engine) return setChatNote(L"Nem vagy szobában – az üzenet nem ment el.");
  chatPending = t; // (back in the box if it could not go)
  engine->sendChat(narrow(t));
  setBox(ID_CHAT, L"");
  chatBackTarget = 0;
  animate();
}

/** A new room: its chat starts empty (what was said there comes from the server). */
void Shell::resetChat() {
  chat.clear();
  unread = 0;
  chatBackTarget = 0;
  chatPending.clear();
  chatNote.clear();
}

bool Shell::chatEvent(const Json& e) {
  const std::string type = e["type"].str();
  if (type == "chat-history") {
    chat.clear();
    for (const Json& m : e["list"].items()) chat.push_back(chatLine(m));
    chatBackTarget = 0;
    if (!e["supported"].b(true)) setChatNote(L"A szerver még nem tud chatet – frissíteni kell (sudo bash deploy/install.sh).", true);
  } else if (type == "chat") {
    const ChatLine m = chatLine(e);
    chat.push_back(m);
    if (chat.size() > 200) chat.erase(chat.begin());
    if (chatBackTarget < 40) chatBackTarget = 0; // (one reading back stays where they are)
    if (m.mine) {
      chatPending.clear();
    } else {
      chatCame(m);
      flash();
    }
  } else if (type == "chat-limit") {
    setChatNote(L"Lassabban – túl sok üzenet egyszerre. Pár másodperc múlva mehet.");
  } else if (type == "chat-offline") {
    if (!chatPending.empty() && boxText(ID_CHAT).empty()) setBox(ID_CHAT, chatPending);
    chatPending.clear();
    setChatNote(L"Nincs kapcsolat a szobával – az üzenet nem ment el.");
  } else if (type == "name") {
    cueBox(ID_NAME, widen(e["name"].str()));
  } else {
    return false;
  }
  return true;
}

/* ------------------------------------------------ the sharing window */

/** Remote desktop, a remote game: who controls this computer; pairing a new device; taking control back. */
float Shell::controlRows(float x, float y, float w) {
  if (sessionType() == SessionType::EsportGaming) {
    const bool locked = !controlId.empty();
    const std::wstring text = mouseError                       ? L"Egérhiba. Használd az Irányítás vissza gombot."
                              : mousePriority && !haveMouse() ? L"Nincs észlelt egér. Használd az Irányítás vissza gombot."
                              : locked && !mousePriority      ? L"Csak a távoli vezérlés előtt kapcsolható be."
                                                              : L"Helyi kattintással leáll a távoli vezérlés, más ablakban is.";
    const float tw = w - 12 - 58 - 24, h = rowHeight(text, tw, 50);
    group({x, y, w, h});
    wrappedRow({x, y, w, h}, tw, L"Helyi egér elsőbbsége", text);
    if (!locked) toggleSwitch(B_MOUSE_PRIORITY, {x, y, w, h}, mousePriority);
    else if (!measuring) C().text(mouse.mode == MouseMode::Reclaim ? L"Aktív" : L"Ki", {x + w - 70, y, 58, h}, 12, Semibold, mouse.mode == MouseMode::Reclaim ? cOk : cMuted, Right);
    y += h + 10;
  }
  const bool opened = pairingUntil > nowMs();
  const std::wstring sub = opened ? L"Párosítás nyitva 2 percig: másold ki a linket, és a másik gépen nyisd meg, vagy illeszd be a Párosítás a géppel gombnál"
                           : inputRefused ? L"Rendszergazdai (UAC) ablakba távolról nem lehet írni"
                           : ownDevicesComeIn() ? L"A fiókodban jóváhagyott és a párosított eszközeid csatlakozhatnak"
                                                : L"Csak a párosított eszközeid csatlakozhatnak";
  const float bw = 164, tw = w - 12 - bw - 24, h = rowHeight(sub, tw, 50);
  const Rect at{x + w - 12 - bw, std::floor(y + h / 2 - 14), bw, 28};
  group({x, y, w, h});
  wrappedRow({x, y, w, h}, tw, controlBy.empty() ? L"Senki nem irányítja" : controlBy + L" irányítja", sub);
  if (!controlBy.empty()) button(B_TAKE_CONTROL, at, L"Irányítás vissza", Style::Danger);
  else button(B_PAIR, at, opened ? L"Párosítás nyitva" : L"Eszköz párosítása", Style::Secondary, true, Icon::Plus, !opened);
  return y + h + 22;
}

/** Rooms to watch: temporary read-only invitations (a guest never controls this computer). */
float Shell::inviteRow(float x, float y, float w) {
  const size_t n = invites.isArray() ? invites.size() : 0;
  const bool fresh = A().now() - inviteCopiedAt < 2500;
  if (fresh && !measuring) A().keepGoing();
  const std::wstring sub = fresh ? L"Az új meghívó linkje a vágólapon van, küldd el. Csak most látható."
                           : n ? std::to_wstring(n) + L" érvényes meghívó" + (inviteOnly ? L" · csak meghívóval lehet belépni" : L"")
                               : inviteOnly ? L"Most csak meghívóval lehet belépni." : L"Meghívó fiók nélküli vendégnek: csak nézhet, lejár, és bármikor visszavonható.";
  const float bw = 130, tw = w - 12 - bw - 24, h = rowHeight(sub, tw, 50);
  const Rect at{x + w - 12 - bw, std::floor(y + h / 2 - 14), bw, 28};
  group({x, y, w, h});
  wrappedRow({x, y, w, h}, tw, L"Ideiglenes nézés", sub);
  controlRects[B_INVITE] = at; // (its menu opens under it)
  button(B_INVITE, at, fresh ? L"Kimásolva" : L"Meghívó…", fresh ? Style::Success : Style::Secondary, true, fresh ? Icon::Check : Icon::Plus, !roomLink.empty());
  return y + h + 22;
}

float Shell::drawHosting(float W) {
  Canvas& c = C();
  const float w = kHostW, x = std::floor((W - w) / 2);
  float y = kTopPad;
  // ÉLŐ (or SZÜNETEL), and what this is: in a little pill
  if (!measuring) {
    const std::wstring t = std::wstring(live ? L"ÉLŐ" : L"SZÜNETEL") + L" · " + kKinds[size_t(kind)].badge;
    const Color col = live ? cErr : cMuted;
    const float tw = c.measure(t, 11, Bold);
    const Rect pill{std::floor(W / 2 - (tw + 32) / 2), y, tw + 32, 20};
    c.fillRound(pill, 10, withAlpha(col, 0.15f));
    dot(pill.x + 13, pill.cy(), col, 3.5f);
    c.text(t, {pill.x + 22, pill.y, tw + 4, pill.h}, 11, Bold, col);
  }
  y += 20 + 14;
  if (!measuring) c.text(L"SZOBAKÓD", {x, y, w, 14}, 11, Semibold, cMuted, Center);
  y += 14;
  if (!measuring) c.monoText(roomCode.empty() ? L"······" : roomCode, {x, y, w, 52}, 40, Bold, cText, Center);
  y += 52 + 4;
  if (!measuring) c.text(roomLink.empty() ? L"A link a kapcsolódás után jelenik meg…" : widen(roomLink), {x, y, w, 16}, 12, Regular, cMuted, Center);
  y += 16 + 14;
  const bool copied = A().now() - copiedAt < 2000;
  if (copied && !measuring) A().keepGoing();
  button(B_COPY, {std::floor(W / 2 - 100), y, 200, 30}, copied ? L"Kimásolva" : L"Link másolása", copied ? Style::Success : Style::Secondary, true,
         copied ? Icon::Check : Icon::Copy, !roomLink.empty());
  y += 30 + 24;
  if (gamingHost()) y = localDevices(x, y, w);
  y = controlSession(sessionType()) ? controlRows(x, y, w) : inviteRow(x, y, w);
  // what is shared, and how it goes
  const std::wstring what = L"Megosztva: " + (screens.empty() ? std::wstring(L"képernyő") : screens[size_t(std::clamp(monitor, 0, int(screens.size()) - 1))]) +
                            (audio ? L", a gép hangjával" : L", hang nélkül") + (info.empty() ? L"" : L"\n" + info);
  float ih = 0, th = 0;
  c.measure(what, 11.5f, Regular, w - 24, &ih);
  ih = std::ceil(ih);
  c.measure(statusText, 13, Regular, w - 48, &th); // (the server's news may take two lines)
  th = std::max(40.0f, std::ceil(th) + 22);
  const float sh = th + ih + 18;
  group({x, y, w, sh}, {y + th});
  if (!measuring) {
    if (statusKind.empty()) spinner(x + 20, y + th / 2, 6.5f, cMuted);
    else dot(x + 20, y + th / 2, statusKind == "ok" ? cOk : statusKind == "warn" ? cWarn : statusKind == "error" ? cErr : cMuted);
    c.text(statusText, {x + 36, y, w - 48, th}, 13, Regular, statusKind == "error" ? cErr : cText, Left, true, true);
    c.text(what, {x + 12, y + th + 9, w - 24, ih + 2}, 11.5f, Regular, cMuted, Left, false, true);
  }
  y += sh + 22;
  // the viewers; all of them out at once
  const auto& list = viewers.items();
  if (!measuring) c.text(list.empty() ? L"Nézők" : L"Nézők (" + std::to_wstring(list.size()) + L")", {x + 4, y, 120, 18}, 13, Semibold, cText);
  if (!list.empty()) {
    const std::wstring label = L"Minden néző kiléptetése";
    const float bw = buttonWidth(label) - 8;
    const Rect at{x + w - bw, y - 3, bw, 24};
    button(B_DISMISS, at, label, Style::Secondary, false, Icon::Play, !dismissing);
    tip(B_DISMISS, at, L"Mindenki kilép, és magától nem tér vissza");
  }
  y += 18 + 9;
  if (list.empty()) {
    group({x, y, w, 56});
    if (!measuring) c.text(L"Még nincs néző – küldd el a linket vagy a kódot.", {x, y, w, 56}, 12.5f, Regular, cMuted, Center);
    y += 56;
  } else {
    float all = 0;
    for (const Json& v : list) all += viewerHeight(v, w);
    group({x, y, w, all});
    bool first = true;
    for (const Json& v : list) {
      const Rect r{x, y, w, viewerHeight(v, w)};
      if (!first) rowLine(x, y, w);
      first = false;
      viewerRow(v, r);
      y += r.h;
    }
  }
  y += 22;
  // the chat with them
  if (!measuring) c.text(L"Chat", {x + 4, y, 200, 18}, 13, Semibold, cText);
  y += 18 + 7;
  const float lh = 170, inputH = chatInputHeight(w - 24);
  group({x, y, w, lh + 12 + inputH + 12}, {y + lh});
  chatMessages({x, y, w, lh});
  chatInput(x + 12, y + lh + 12, w - 24);
  y += lh + 12 + inputH + 12 + 22;
  // pause, stop; a permanent room given up (stopping leaves it its code)
  const float pw = 130, sw = 170, gap = 10, bx = std::floor(W / 2 - (pw + gap + sw) / 2);
  button(B_PAUSE, {bx, y, pw, 30}, live ? L"Szünet" : L"Folytatás", Style::Secondary, true, live ? Icon::Pause : Icon::Play);
  button(B_STOP, {bx + pw + gap, y, sw, 30}, L"Megosztás vége", Style::Danger);
  y += 30;
  if (keptRoom) {
    y += 10;
    button(B_DELETE_ROOM, {std::floor(W / 2 - 100), y, 200, 26}, L"Állandó szoba törlése…", Style::Ghost);
    y += 26;
  }
  return y + kBottomPad;
}

/* ------------------------------------------------ what is asked there */

void Shell::askStop() {
  ask(L"Befejezed a megosztást?",
      keptRoom ? L"Minden néző kilép, és a következő megosztásodat csak akkor látja, ha újra belép. Az állandó szoba kódja megmarad." : L"Minden néző kilép, és a szoba bezárul.",
      L"Befejezés", L"Mégse", true, [this] {
        if (screen == Screen::Hosting) stopToHome();
      });
}

/** Everyone watching is sent out; the sharing goes on, in an empty room. (A pause leaves them in: they see it go on.) */
void Shell::askDismiss() {
  ask(L"Kilépteted az összes nézőt?",
      L"Mindenki azonnal kilép, és a megosztásod folytatását sem látja magától: ahhoz újra be kell lépnie. (Szünetnél a nézők bent maradnak.)", L"Mindenki kiléptetése", L"Mégse",
      true, [this] {
        if (!engine || screen != Screen::Hosting) return;
        dismissing = true; // (until the server answered)
        engine->dismissViewers();
      });
}

/** Ideiglenes nézés: a new invitation (its link goes to the clipboard, and is shown only now), only those may come in, or
 *  one of them taken back at once. */
std::vector<MenuItem> Shell::inviteMenu() {
  std::vector<MenuItem> out = {{0, L"Csak nézésre: a vendég nem irányíthat, és bármikor visszavonhatod", false, false}};
  for (size_t k = 0; k < std::size(kInviteKinds); k++) {
    MenuItem of{0, kInviteKinds[k].name};
    for (size_t i = 0; i < std::size(kInviteLifetimes); i++) of.sub.push_back({kInvite0 + int(k * 10 + i), kInviteLifetimes[i].name});
    out.push_back(std::move(of));
  }
  out.push_back({kInviteShort, L"Beírható kóddal is (link nélkül, például telefonon bediktálva)", number(L"InviteShort", 0) != 0});
  out.push_back({});
  out.push_back({kInviteOnly, L"Csak meghívóval lehet belépni", inviteOnly});
  const auto& list = invites.items();
  if (!list.empty()) out.push_back({});
  for (size_t i = 0; i < list.size() && i < kMostInvites; i++) {
    const Json& inv = list[i];
    out.push_back({kRevoke0 + int(i), L"Visszavonás: " + (inv["label"].str("").empty() ? L"meghívó" : widen(inv["label"].str(""))) + L" · " +
                                          (inv["session"].b(false) ? L"a megosztás végéig" : dayAndTime(inv["expires"].num(0)) + L"-ig") + L" · " +
                                          (inv["uses"].isNumber() ? L"még " + std::to_wstring(int(inv["uses"].num())) + L" belépés" : L"korlátlan") + L" · " +
                                          std::to_wstring(int(inv["watching"].num(0))) + L" néz" + (inv["short"].b(false) ? L" · beírható kóddal is" : L"") +
                                          (inv["numeric"].b(false) ? L" · számkóddal" : L"")});
  }
  return out;
}

void Shell::inviteChosen(int id) {
  if (!engine) return;
  const auto& list = invites.items();
  const size_t kindAt = size_t(id - kInvite0) / 10, lifetime = size_t(id - kInvite0) % 10;
  if (id >= kInvite0 && kindAt < std::size(kInviteKinds) && lifetime < std::size(kInviteLifetimes)) {
    const InviteKind& k = kInviteKinds[kindAt];
    const int ttl = kInviteLifetimes[lifetime].ttl;
    if (ttl < 0) askInviteMinutes(k);
    else engine->createInvite(ttl, k.uses, k.viewers, "", "", k.numeric, number(L"InviteShort", 0) != 0);
  } else if (id == kInviteShort) {
    keepNumber(L"InviteShort", number(L"InviteShort", 0) == 0);
  } else if (id == kInviteOnly) {
    engine->setInviteOnly(!inviteOnly);
  } else if (id >= kRevoke0 && size_t(id - kRevoke0) < list.size()) {
    engine->revokeInvite(list[size_t(id - kRevoke0)]["id"].str());
  }
}

/** A lifetime of its own: the sharer types it, in minutes (5 … 7 days). */
void Shell::askInviteMinutes(const InviteKind& k) {
  const std::wstring last = words(L"InviteMinutes");
  askAll(L"Egyéni érvényesség", L"Hány percig legyen érvényes a meghívó? 5 perctől 7 napig (10080 perc).", {{Typed::Number, L"perc", last.empty() ? L"120" : last}},
         L"Meghívó készítése", false, [this, k](std::vector<std::wstring> typed) {
           const long minutes = std::wcstol(typed[0].c_str(), nullptr, 10);
           if (minutes < 5 || minutes > 7 * 24 * 60) return say(L"Nem készült meghívó", L"Az érvényesség 5 perc és 7 nap (10080 perc) között lehet.");
           keepWords(L"InviteMinutes", std::to_wstring(minutes));
           if (engine) engine->createInvite(int(minutes) * 60, k.uses, k.viewers, "", "", k.numeric, number(L"InviteShort", 0) != 0);
         });
}

/* ------------------------------------------------ what the room's engine says */

/** Sharing did not start, or ended by itself: home, where it was set up, with why under it. */
void Shell::sharingEnded(const std::wstring& why) {
  if (account.isObject()) {
    openPane(kSharePane);
    openShare(kind == kRemoteDesktop ? Share::RemoteDesktop : kind == kRemoteGame ? Share::RemoteGame : kind == kLocalGame ? Share::LocalGame : Share::Screen);
  }
  setError(shareErr, why, "shareErr");
}

/** The device's name, from the event itself, or from the viewers' list. */
std::wstring Shell::deviceIn(const Json& e) const {
  for (const char* key : {"device", "name"})
    if (!e[key].str("").empty()) return widen(e[key].str());
  for (const Json& v : viewers.items())
    if (v["id"].str("") == e["id"].str("-"))
      for (const char* key : {"device", "name"})
        if (!v[key].str("").empty()) return widen(v[key].str());
  return L"Egy eszköz";
}

bool Shell::sharingEvent(const Json& e) {
  const std::string type = e["type"].str();
  if (type == "status") {
    statusText = widen(e["text"].str());
    statusKind = e["kind"].str();
  } else if (type == "hosted") {
    hostedCode = e["code"].str();
    roomCode = widen(hostedCode);
    roomLink = e["link"].str();
    keptRoom = e["permanent"].b(false);
    setTitle((gamingHost() ? std::wstring(kKinds[size_t(kind)].name) : std::wstring(L"Megosztás")) + L" · " + roomCode);
    rememberRoom(hostedCode, true, e["token"].str());
    if (keptRoom) keepWords(permanentRoomKey(), widen(hostedCode + ";" + e["token"].str()));
    restoring = false;
    relayout();
    if (e["changed"].b(false)) say(L"Új link készült", L"A korábbi szoba lejárt, ezért új kód és link készült – küldd el újra a nézőknek.");
  } else if (type == "host-error") {
    const std::string c = e["code"].str();
    const bool refused = c == "account" || c == "auth"; // (auth: a server from before open registration)
    const std::wstring text = restoring && refused ? L"A korábbi szoba közben bezárult. Indítsd újra a megosztást."
                              : refused            ? L"A szerver nem fogadta el a belépésedet. Jelentkezz ki a profilodnál, majd lépj be újra."
                              : c == "rate"        ? L"Túl sok próbálkozás, várj egy kicsit."
                              : c == "full"        ? L"A szerver megtelt, próbáld később."
                              : c == "storage"
                                  ? L"A szerver nem tudta menteni a szoba beállításait. A korábbi beállítások maradtak érvényben. Ellenőrizd a szerver adattárát."
                                  : L"Nem érem el a szervert (" + widen(c) + L").";
    if (c != "storage") forgetSaved();
    endSession();
    setTitle(L"");
    show(Screen::Home);
    sharingEnded(text);
  } else if (type == "closed") {
    const bool deleted = e["reason"].str("") == "deleted";
    if (deleted) forgetPermanentRoom(hostedCode);
    stopToHome();
    sharingEnded(deleted ? L"A szobát törölték, ezért a megosztás véget ért." : L"A szobát egy másik ablak vette át.");
  } else if (type == "invite") {
    // a new temporary invitation: its link (shown only now – the server keeps only its hash) to the clipboard; its own code
    // (typed instead of the link) and its numeric access code (typed after either): shown once, here
    copy(e["link"].str());
    inviteCopiedAt = nowMs();
    std::wstring told;
    if (e["pass"].isString())
      told += L" Ha inkább bediktálnád, a vendég ezt a kódot is beírhatja a kezdőlapon:\n\n" + widen(home::passText(e["pass"].str())) +
              L"\n\nA link biztosabb: azzal a vendég gépe azt is ellenőrzi, hogy tényleg hozzád kapcsolódik.";
    if (e["code"].isString())
      told += (told.empty() ? L" " : L"\n\n") + (L"A vendég belépőkódja:\n\n" + widen(e["code"].str())) + L"\n\nKüldd el külön a meghívótól. Öt hibás kód után a meghívó megszűnik.";
    if (!told.empty()) say(L"Kész a meghívó", L"A link a vágólapon van." + told + L"\n\nMost látod utoljára.");
  } else if (type == "invites") {
    invites = e["list"].isArray() ? e["list"] : Json::array();
    inviteOnly = e["only"].b(false);
    relayout();
  } else if (type == "invite-error") {
    const std::string c = e["code"].str();
    say(L"Nem készült meghívó", c == "invite-limit" ? L"Egy szobához legfeljebb 20 meghívó lehet. Vonj vissza egyet."
                                : c == "kind"       ? L"Távoli asztalhoz és távoli játékhoz nincs meghívó: oda csak a saját vagy párosított eszközeid léphetnek be."
                                                    : L"A meghívó beállításai érvénytelenek.");
  } else if (type == "viewers") {
    std::vector<Json> list = e["list"].items();
    std::sort(list.begin(), list.end(), [](const Json& a, const Json& b) { return a["n"].num() < b["n"].num(); });
    for (const Json& v : list) {
      const std::string id = "v" + v["id"].str("");
      if (A().get(id, -1) < 0) A().set(id, 0); // (a new viewer fades in)
    }
    const float before = heightOf(Screen::Hosting);
    viewers = Json(list);
    if (heightOf(Screen::Hosting) != before) relayout();
  } else if (type == "dismissed") {
    dismissing = false;
    if (!e["ok"].b(false))
      say(L"A nézőket nem sikerült kiléptetni", L"A szerver nem válaszolt, vagy még nem ismeri ezt a műveletet. Próbáld újra, vagy fejezd be a megosztást.");
  } else if (type == "pair-request") {
    // a device asks to be paired (it has the room's link): the owner decides, comparing the code on both
    const std::string id = e["id"].str();
    Modal m;
    m.title = L"Párosítod ezt az eszközt?";
    m.text = L"„" + widen(e["name"].str("eszköz")) + L"” szeretné távolról irányítani ezt a gépet. Csak akkor engedd, ha a te eszközöd, és ugyanezt a kódot mutatja: " +
             widen(e["code"].str()) + L". Párosítva később kód nélkül is csatlakozhat, és irányíthatja a gépet.";
    m.ok = L"Párosítás";
    m.cancel = L"Elutasítás";
    m.pairId = id;
    m.action = [this, id](std::vector<std::wstring>) {
      if (engine) engine->approvePairing(id, true);
    };
    m.otherwise = [this, id] {
      if (engine) engine->approvePairing(id, false);
    };
    open(std::move(m));
    flash();
  } else if (type == "pair-closed") {
    // that request cannot be answered any more: a note takes its question's place (also if the yes came too late)
    const bool expired = e["why"].str("") == "expired";
    if (expired) pairingUntil = 0;
    requestGone(&Modal::pairId, e["id"].str("-"));
    relayout();
    say(L"Nem jött létre a párosítás", expired ? L"Letelt a két perc. Nyisd meg újra a párosítást, és kérd újra a másik eszközön."
                                               : L"Ez a kérés már nem érvényes. Kérd újra a párosítást a másik eszközön.");
  } else if (type == "paired") {
    put(Keep::Paired, e["pub"].str(), e["name"].str("Eszköz"));
    pairingUntil = 0;
    relayout();
  } else if (type == "control-request") {
    // (asked for each time: the owner did not want them in without a yes)
    const std::string id = e["id"].str(), prompt = e["prompt"].str("");
    requestGone(&Modal::controlId, id); // (its earlier question: this one counts)
    Modal m;
    m.title = L"Irányíthatja ezt a gépet?";
    m.text = L"„" + deviceIn(e) + L"” irányítani szeretné ezt a gépet: használja majd az egeret és a billentyűzetet. Bármikor visszaveheted az Irányítás vissza gombbal.";
    m.ok = L"Engedélyezés";
    m.cancel = L"Elutasítás";
    m.controlId = id;
    m.prompt = prompt;
    m.action = [this, id, prompt](std::vector<std::wstring>) {
      if (engine) engine->allowControl(id, true, prompt);
    };
    m.otherwise = [this, id, prompt] {
      if (engine) engine->allowControl(id, false, prompt);
    };
    open(std::move(m));
    flash();
  } else if (type == "control-closed") {
    const std::string prompt = e["prompt"].str("");
    if (prompt.empty()) requestGone(&Modal::controlId, e["id"].str("-"));
    else requestGone(&Modal::prompt, prompt);
  } else if (type == "control") {
    controlId = e["on"].b(false) ? e["id"].str() : "";
    controlBy = controlId.empty() ? L"" : deviceIn(e);
    controlled();
    relayout();
  } else {
    return chatEvent(e);
  }
  return true;
}

}  // namespace ss::ui
