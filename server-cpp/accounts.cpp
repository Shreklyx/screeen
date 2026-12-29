// Accounts, their computers ("Saját gépek"), authenticator codes and passkeys – server/server.js and
// server/webauthn.js do the same, with the same accounts.json (server/account-store.js). Only slow salted password
// hashes and the hashes of sign-in tokens are kept; an authenticator app's secret has to be kept as it is.
#include "server.h"
#include "crypto_core.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <unicode/unistr.h>

namespace sc {
namespace {
constexpr size_t kAccounts = 500, kSessions = 20, kComputers = 20, kPasskeys = 10;
constexpr int64_t kSessionMs = 30LL * 24 * 3600 * 1000, kChallengeMs = 120000;
constexpr unsigned kName = 40;

int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
void error(Client& c, std::string_view code) { c.wire.message({{"t", "error"}, {"code", code}}); }
void wrongCode(Client& c, std::string_view code) { c.wire.message({{"t", "error"}, {"code", code}, {"wrong", true}}); }
bool controlKind(const std::string& k) { return k == "remote" || k == "gaming"; }
size_t codePoints(std::string_view s) {
  size_t n = 0;
  for (unsigned char ch : s) if ((ch & 0xc0) != 0x80) n++;
  return n;
}
bool only(std::string_view s, std::string_view set) { return s.find_first_not_of(set) == s.npos; }
const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const char* kB64Url = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
// base64 that decodes to `size` bytes and is written as base64 writes it
bool canonical(const std::string& text, size_t size) {
  auto bytes = ss::base64Decode(text);
  return bytes.size() == size && ss::base64Encode(bytes.data(), bytes.size()) == text;
}
bool validUser(const std::string& u) { return u.size() >= 3 && u.size() <= 32 && only(u, "abcdefghijklmnopqrstuvwxyz0123456789._-"); }
bool validOs(const std::string& o) { return o == "windows" || o == "mac" || o == "linux" || o == "web"; }
bool validDeviceKey(const std::string& k) { return k.size() == 44 && k[43] == '=' && only(std::string_view(k).substr(0, 43), kB64); }
bool validPasskeyId(const std::string& k) { return k.size() >= 16 && k.size() <= 342 && only(k, kB64Url); }
// a JavaScript string's length (UTF-16 units: what the Node server counts)
size_t units(const std::string& s) { return size_t(icu::UnicodeString::fromUTF8(s).length()); }
bool validPassword(const json::value& v) {
  if (!v.is_string()) return false;
  auto n = units(std::string(v.as_string()));
  return n >= 10 && n <= 128;
}
std::string trimLower(std::string s) {
  auto b = s.find_first_not_of(" \t\r\n\f\v"), e = s.find_last_not_of(" \t\r\n\f\v");
  return b == s.npos ? std::string() : lower(s.substr(b, e - b + 1));
}
std::string sessionHash(const std::string& token) { return b64(hash("account|" + token)); }
bool validSessionToken(const std::string& t) { return t.size() == 43 && only(t, kB64Url); }
// base64url (no padding) → bytes; nullopt when it is not that
std::optional<std::string> unb64url(const json::value& v, size_t max = 8192) {
  if (!v.is_string()) return std::nullopt;
  std::string s(v.as_string());
  if (s.size() > max || !only(s, kB64Url) || s.size() % 4 == 1) return std::nullopt;
  for (auto& ch : s) ch = ch == '-' ? '+' : ch == '_' ? '/' : ch;
  while (s.size() % 4) s += '=';
  if (s.empty()) return std::string();
  auto bytes = ss::base64Decode(s);
  if (bytes.empty()) return std::nullopt;
  return std::string(bytes.begin(), bytes.end());
}

/* ---- authenticator codes (RFC 6238): HMAC-SHA1, 30-second steps, 6 digits */
const char* kB32 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
std::string base32(std::string_view bytes) {
  std::string out;
  unsigned value = 0;
  int bits = 0;
  for (unsigned char b : bytes) {
    value = ((value << 8) | b) & 0xffff;
    bits += 8;
    while (bits >= 5) {
      out += kB32[(value >> (bits - 5)) & 31];
      bits -= 5;
    }
  }
  if (bits > 0) out += kB32[(value << (5 - bits)) & 31];
  return out;
}
std::string unbase32(std::string_view text) {
  std::string out;
  unsigned value = 0;
  int bits = 0;
  for (char ch : text) {
    value = ((value << 5) | unsigned(std::strchr(kB32, ch) - kB32)) & 0xffff;
    bits += 5;
    if (bits >= 8) {
      out += char((value >> (bits - 8)) & 255);
      bits -= 8;
    }
  }
  return out;
}
std::string totpCode(const std::string& secret, int64_t step) {
  std::string msg(8, 0);
  for (int i = 0; i < 8; i++) msg[7 - i] = char((uint64_t(step) >> (8 * i)) & 255);
  auto h = mac(unbase32(secret), msg, true);
  int o = h[19] & 15;
  uint32_t v = (uint32_t(uint8_t(h[o])) << 24 | uint32_t(uint8_t(h[o + 1])) << 16 | uint32_t(uint8_t(h[o + 2])) << 8 | uint8_t(h[o + 3])) & 0x7fffffff;
  auto code = std::to_string(v % 1000000);
  return std::string(6 - code.size(), '0') + code;
}
// the step a code is good for (one before, now or the next), above `last` (a code works once); 0: none
int64_t totpCheck(const std::string& secret, const json::value& code, int64_t last) {
  if (!code.is_string()) return 0;
  std::string c(code.as_string());
  if (c.size() != 6 || !only(c, "0123456789")) return 0;
  int64_t now = nowMs() / 30000, good = 0;
  for (int64_t step : {now - 1, now, now + 1})
    if (step > last && equal(totpCode(secret, step), c)) good = step;
  return good;
}

/* ---- passkeys (WebAuthn, ES256): see server/webauthn.js for what is checked and why */
struct Cbor {
  enum Kind { Int, Bytes, Text, List, Dict, Simple } kind = Int;
  int64_t n = 0;
  std::string s;
  std::vector<Cbor> items;              // a list
  std::vector<std::pair<Cbor, Cbor>> map;  // a map
  const Cbor* get(int64_t key) const {
    for (auto& [k, v] : map) if (k.kind == Int && k.n == key) return &v;
    return nullptr;
  }
  const Cbor* get(std::string_view key) const {
    for (auto& [k, v] : map) if (k.kind == Text && k.s == key) return &v;
    return nullptr;
  }
  bool operator==(const Cbor& o) const { return kind == o.kind && n == o.n && s == o.s && items.empty() && o.items.empty() && map.empty() && o.map.empty(); }
};
// one definite CBOR item at `at` (throws on anything else: indefinite lengths, tags, floats, too deep)
Cbor cborItem(std::string_view b, size_t& at, int depth = 0) {
  auto fail = [] { throw std::runtime_error("cbor"); };
  if (depth > 8 || at >= b.size()) fail();
  uint8_t head = uint8_t(b[at++]);
  int major = head >> 5, info = head & 31;
  uint64_t len = 0;
  auto take = [&](int n) {
    if (b.size() - at < size_t(n)) fail();
    for (int i = 0; i < n; i++) len = (len << 8) | uint8_t(b[at++]);
  };
  if (info < 24) len = uint64_t(info);
  else if (info == 24) take(1);
  else if (info == 25) take(2);
  else if (info == 26) take(4);
  else if (info == 27) take(8);
  else fail();
  if (len > (uint64_t(1) << 53)) fail();
  Cbor out;
  switch (major) {
    case 0: out.kind = Cbor::Int; out.n = int64_t(len); break;
    case 1: out.kind = Cbor::Int; out.n = -1 - int64_t(len); break;
    case 2: case 3:
      if (b.size() - at < len) fail();
      out.kind = major == 2 ? Cbor::Bytes : Cbor::Text;
      out.s = std::string(b.substr(at, size_t(len)));
      at += size_t(len);
      break;
    case 4:
      if (len > 64) fail();
      out.kind = Cbor::List;
      for (uint64_t i = 0; i < len; i++) out.items.push_back(cborItem(b, at, depth + 1));
      break;
    case 5:
      if (len > 64) fail();
      out.kind = Cbor::Dict;
      for (uint64_t i = 0; i < len; i++) {
        auto k = cborItem(b, at, depth + 1);
        for (auto& [seen, v] : out.map) if (seen == k) fail();
        auto v = cborItem(b, at, depth + 1);
        out.map.emplace_back(std::move(k), std::move(v));
      }
      break;
    case 7:
      if (info < 20 || info > 22) fail();
      out.kind = Cbor::Simple;
      out.n = info;
      break;
    default: fail();
  }
  return out;
}
const uint8_t* u8(const std::string& s) { return reinterpret_cast<const uint8_t*>(s.data()); }
uint32_t be32(std::string_view b, size_t at) {
  return uint32_t(uint8_t(b[at])) << 24 | uint32_t(uint8_t(b[at + 1])) << 16 | uint32_t(uint8_t(b[at + 2])) << 8 | uint8_t(b[at + 3]);
}
struct AuthData { std::string rpIdHash, id, x, y; int flags = 0; uint32_t count = 0; };
std::optional<AuthData> parseAuthData(const std::string& b, bool attested) {
  if (b.size() < 37 || b.size() > 2048) return std::nullopt;
  AuthData a;
  a.rpIdHash = b.substr(0, 32);
  a.flags = uint8_t(b[32]);
  a.count = be32(b, 33);
  if (!attested) return a;
  if (!(a.flags & 0x40) || b.size() < 55) return std::nullopt;
  size_t idLen = size_t(uint8_t(b[53])) << 8 | uint8_t(b[54]);
  if (idLen < 16 || idLen > 256 || 55 + idLen > b.size()) return std::nullopt;
  a.id = b.substr(55, idLen);
  try {
    size_t at = 55 + idLen;
    auto key = cborItem(b, at);
    if (at != b.size() || key.kind != Cbor::Dict) return std::nullopt;
    auto kty = key.get(1), alg = key.get(3), crv = key.get(-1), x = key.get(-2), y = key.get(-3);
    if (!kty || kty->kind != Cbor::Int || kty->n != 2 || !alg || alg->kind != Cbor::Int || alg->n != -7 ||
        !crv || crv->kind != Cbor::Int || crv->n != 1 || !x || x->kind != Cbor::Bytes || x->s.size() != 32 ||
        !y || y->kind != Cbor::Bytes || y->s.size() != 32 || !ss::crypto::p256Valid(u8(x->s), u8(y->s)))
      return std::nullopt;
    a.x = x->s;
    a.y = y->s;
  } catch (...) {
    return std::nullopt;
  }
  return a;
}
// a DER ECDSA signature → r, s (32 bytes each)
bool derSignature(const std::string& b, std::string& r, std::string& s) {
  if (b.size() < 8 || b.size() > 72 || uint8_t(b[0]) != 0x30 || uint8_t(b[1]) != b.size() - 2) return false;
  size_t at = 2;
  auto integer = [&](std::string& out) {
    if (at + 2 > b.size() || b[at] != 0x02) return false;
    size_t len = uint8_t(b[at + 1]);
    if (len < 1 || len > 33 || at + 2 + len > b.size()) return false;
    std::string v = b.substr(at + 2, len);
    if (uint8_t(v[0]) & 0x80) return false;
    if (len > 1 && v[0] == 0 && !(uint8_t(v[1]) & 0x80)) return false;
    at += 2 + len;
    if (v.size() == 33) {
      if (v[0] != 0) return false;
      v.erase(0, 1);
    }
    out = std::string(32 - v.size(), '\0') + v;
    return true;
  };
  return integer(r) && integer(s) && at == b.size();
}
struct Expect { std::string challenge, origin, rpId; };
bool clientDataOk(const std::string& raw, std::string_view type, const Expect& e) {
  if (raw.size() > 4096) return false;
  auto c = parse(raw);
  return c && str(*c, "type") == type && field(*c, "challenge").is_string() && equal(str(*c, "challenge"), e.challenge) &&
    field(*c, "origin").is_string() && str(*c, "origin") == e.origin && field(*c, "crossOrigin") != true;
}
bool flagsOk(int flags) { return (flags & 0x01) && (flags & 0x04); }
std::optional<Passkey> verifyRegistration(const Object& m, const Expect& e) {
  auto clientData = unb64url(field(m, "clientDataJSON")), att = unb64url(field(m, "attestationObject")), id = unb64url(field(m, "id"));
  if (!clientData || !att || !id || !clientDataOk(*clientData, "webauthn.create", e)) return std::nullopt;
  Cbor obj;
  try {
    size_t at = 0;
    obj = cborItem(*att, at);
    if (at != att->size()) return std::nullopt;
  } catch (...) {
    return std::nullopt;
  }
  auto fmt = obj.get("fmt"), stmt = obj.get("attStmt"), data = obj.get("authData");
  if (obj.kind != Cbor::Dict || !fmt || fmt->kind != Cbor::Text || !stmt || stmt->kind != Cbor::Dict || !data || data->kind != Cbor::Bytes)
    return std::nullopt;
  auto auth = parseAuthData(data->s, true);
  if (!auth || !flagsOk(auth->flags) || !equal(auth->rpIdHash, hash(e.rpId)) || !equal(auth->id, *id)) return std::nullopt;
  return Passkey{b64(auth->id, true), b64(auth->x), b64(auth->y), int64_t(auth->count), {}, 0};
}
std::optional<int64_t> verifyAssertion(const Object& m, const Passkey& key, const Expect& e) {
  auto clientData = unb64url(field(m, "clientDataJSON")), data = unb64url(field(m, "authenticatorData")), sig = unb64url(field(m, "signature"));
  if (!clientData || !data || !sig || !clientDataOk(*clientData, "webauthn.get", e)) return std::nullopt;
  auto auth = parseAuthData(*data, false);
  if (!auth || !flagsOk(auth->flags) || !equal(auth->rpIdHash, hash(e.rpId))) return std::nullopt;
  std::string r, s;
  if (!derSignature(*sig, r, s)) return std::nullopt;
  auto signedHash = hash(*data + hash(*clientData));
  auto x = ss::base64Decode(key.x), y = ss::base64Decode(key.y);
  if (x.size() != 32 || y.size() != 32 || !ss::crypto::p256Verify(x.data(), y.data(), u8(signedHash), u8(r), u8(s))) return std::nullopt;
  if ((auth->count != 0 || key.count != 0) && int64_t(auth->count) <= key.count) return std::nullopt;
  return int64_t(auth->count);
}
// the page's host name (the relying party's id): "https://example.com:8443" → "example.com"
std::string hostOf(const std::string& origin) {
  auto at = origin.find("://");
  if (at == origin.npos) return {};
  auto host = origin.substr(at + 3);
  if (!host.empty() && host[0] == '[') return host.substr(0, host.find(']') + 1);
  return host.substr(0, host.find(':'));
}

/* ---- the store */
[[noreturn]] void bad() { throw std::runtime_error("invalid persisted account"); }
const Array& list(const Object& o, std::string_view key, size_t max) {
  auto p = field(o, key).if_array();
  if (!p || p->size() > max) bad();
  return *p;
}
int64_t whole(const Object& o, std::string_view key, int64_t min) {
  const auto& v = field(o, key);
  int64_t n;
  if (v.is_int64()) n = v.as_int64();
  else if (v.is_uint64() && v.as_uint64() <= uint64_t(INT64_MAX)) n = int64_t(v.as_uint64());
  else if (v.is_double() && v.as_double() == double(int64_t(v.as_double())) && std::abs(v.as_double()) <= 9007199254740991.0) n = int64_t(v.as_double());
  else bad();
  if (n < min) bad();
  return n;
}
std::string text(const Object& o, std::string_view key) {
  if (!field(o, key).is_string()) bad();
  return str(o, key);
}
Account decodeAccount(const json::value& value, const std::set<std::string>& users) {
  if (!value.is_object()) bad();
  const auto& o = value.as_object();
  Account a;
  a.user = text(o, "user");
  if (!validUser(a.user) || users.contains(a.user)) bad();
  if (!field(o, "password").is_object() || !validAccess(object(o, "password"))) bad();
  a.password = {{"salt", str(object(o, "password"), "salt")}, {"hash", str(object(o, "password"), "hash")}};
  const auto& totp = field(o, "totp");
  if (!totp.is_null()) {
    a.totp = text(o, "totp");
    if (a.totp.size() != 32 || !only(a.totp, kB32)) bad();
  } else if (!o.contains("totp")) bad();
  a.totpLast = whole(o, "totpLast", 0);
  for (const auto& v : list(o, "sessions", kSessions)) {
    if (!v.is_object()) bad();
    const auto& s = v.as_object();
    AccountSession x{text(s, "hash"), whole(s, "expires", 1), text(s, "label")};
    if (!canonical(x.hash, 32) || codePoints(x.label) > kName) bad();
    a.sessions.push_back(x);
  }
  std::set<std::string> seen;
  for (const auto& v : list(o, "computers", kComputers)) {
    if (!v.is_object()) bad();
    const auto& c = v.as_object();
    Computer x{text(c, "id"), text(c, "name"), text(c, "os"), whole(c, "added", 1)};
    if (!validDeviceKey(x.id) || seen.contains(x.id) || codePoints(x.name) > kName || !validOs(x.os)) bad();
    seen.insert(x.id);
    a.computers.push_back(x);
  }
  seen.clear();
  if (o.contains("passkeys")) for (const auto& v : list(o, "passkeys", kPasskeys)) {
    if (!v.is_object()) bad();
    const auto& k = v.as_object();
    Passkey x{text(k, "id"), text(k, "x"), text(k, "y"), whole(k, "count", 0), text(k, "name"), whole(k, "added", 1)};
    if (!validPasskeyId(x.id) || seen.contains(x.id) || !canonical(x.x, 32) || !canonical(x.y, 32) || codePoints(x.name) > kName) bad();
    seen.insert(x.id);
    a.passkeys.push_back(x);
  }
  return a;
}
Object encodeAccount(const Account& a) {
  Array sessions, computers, passkeys;
  for (const auto& s : a.sessions) sessions.emplace_back(Object{{"hash", s.hash}, {"expires", s.expires}, {"label", s.label}});
  for (const auto& c : a.computers) computers.emplace_back(Object{{"id", c.id}, {"name", c.name}, {"os", c.os}, {"added", c.added}});
  for (const auto& k : a.passkeys)
    passkeys.emplace_back(Object{{"id", k.id}, {"x", k.x}, {"y", k.y}, {"count", k.count}, {"name", k.name}, {"added", k.added}});
  return {{"user", a.user}, {"password", a.password}, {"totp", a.totp.empty() ? json::value(nullptr) : json::value(a.totp)},
    {"totpLast", a.totpLast}, {"sessions", sessions}, {"computers", computers}, {"passkeys", passkeys}};
}
}  // namespace

void Rooms::loadAccounts() {
  dummyPassword = b64(randomBytes(16));
  auto file = cfg.dataDir / "accounts.json";
  if (cfg.dataDir.empty() || !std::filesystem::exists(file)) return;
  auto db = parse(readFile(file, 16 << 20));
  if (!db || field(*db, "version") != 1 || !field(*db, "accounts").is_array() || field(*db, "accounts").as_array().size() > kAccounts)
    bad();
  std::set<std::string> users;
  for (const auto& v : field(*db, "accounts").as_array()) {
    auto a = decodeAccount(v, users);
    users.insert(a.user);
    accounts.emplace(a.user, std::move(a));
  }
}

// one account changed (or gone): the whole set is written first; memory changes only when that worked
bool Rooms::commitAccount(const std::string& user, const Account* account) {
  if (!cfg.dataDir.empty()) {
    try {
      Array all;
      for (const auto& [u, a] : accounts) {
        if (u == user) continue;
        all.emplace_back(encodeAccount(a));
      }
      if (account) all.emplace_back(encodeAccount(*account));
      atomicWrite(cfg.dataDir / "accounts.json", json::serialize(Object{{"version", 1}, {"accounts", all}}));
    } catch (const std::exception& e) {
      std::fprintf(stderr, "could not save accounts: %s\n", e.what());
      return false;
    }
  }
  if (account) accounts[user] = *account;
  else accounts.erase(user);
  return true;
}

Array Rooms::computerList(const Account& a) const {
  Array out;
  auto conns = accountConns.find(a.user);
  for (const auto& c : a.computers) {
    // (an app can be the computer on more than one connection – its sign-in and the session it shares)
    // … and share in more than one room: its always-available one (first), and what its user shares beside it
    bool online = false;
    std::vector<const Room*> shares;
    if (conns != accountConns.end())
      for (auto* x : conns->second) {
        if (x->computer != c.id) continue;
        online = true;
        if (!x->host || x->room.empty()) continue;
        auto it = rooms.find(x->room);
        if (it != rooms.end() && it->second.host == x) shares.push_back(&it->second);
      }
    std::sort(shares.begin(), shares.end(), [](const Room* x, const Room* y) {
      const bool a = controlKind(x->kind), b = controlKind(y->kind);
      return a != b ? a : x->code < y->code;
    });
    Array shared;
    for (auto* r : shares) shared.emplace_back(Object{{"code", r->code}, {"kind", r->kind}});
    const Room* first = shares.empty() ? nullptr : shares.front(); // (room, kind: what the apps before `rooms` know)
    out.emplace_back(Object{{"id", c.id}, {"name", c.name}, {"os", c.os}, {"added", c.added}, {"online", online},
      {"room", first ? json::value(first->code) : json::value(nullptr)}, {"kind", first ? json::value(first->kind) : json::value(nullptr)}, {"rooms", shared}});
  }
  return out;
}

void Rooms::sendComputers(const std::string& user) {
  auto a = accounts.find(user);
  if (user.empty() || a == accounts.end()) return;
  Object msg{{"t", "computers"}, {"list", computerList(a->second)}};
  if (auto conns = accountConns.find(user); conns != accountConns.end())
    for (auto* c : conns->second) c->wire.message(msg);
}

Object Rooms::accountInfo(const Account& a, const Client& c, const std::string& token) const {
  Array passkeys;
  for (const auto& k : a.passkeys) passkeys.emplace_back(Object{{"id", k.id}, {"name", k.name}, {"added", k.added}});
  Object o{{"t", "account"}, {"user", a.user}, {"totp", !a.totp.empty()}, {"computers", computerList(a)},
    {"computer", c.computer.empty() ? json::value(nullptr) : json::value(c.computer)}, {"passkeys", passkeys}};
  if (!token.empty()) o["token"] = token;
  return o;
}

// a new sign-in: its token (once, to this device), its hash kept; old and expired ones go
std::string Rooms::newSession(Account& a, const std::string& label, std::string& hashOut) {
  auto token = b64(randomBytes(32), true);
  auto now = nowMs();
  std::erase_if(a.sessions, [&](const AccountSession& s) { return s.expires <= now; });
  std::stable_sort(a.sessions.begin(), a.sessions.end(), [](auto& x, auto& y) { return x.expires < y.expires; });
  while (a.sessions.size() >= kSessions) a.sessions.erase(a.sessions.begin());
  hashOut = sessionHash(token);
  a.sessions.push_back({hashOut, now + kSessionMs, clean(label, kName)});
  return token;
}

void Rooms::signIn(Client& c, const std::string& user, const std::string& h) {
  if (!c.account.empty() && c.account != user) signOut(c);
  c.account = user;
  c.sessionHash = h;
  accountConns[user].insert(&c);
}

void Rooms::signOut(Client& c) {
  auto user = c.account;
  if (user.empty()) return;
  // a device in a control room of this account leaves it: it came in as the account's own – and so does one
  // that watches, where only accounts (and invited guests) may
  if (!c.host && !c.room.empty()) {
    auto it = rooms.find(c.room);
    const bool own = it != rooms.end() && controlKind(it->second.kind) && it->second.owner == user;
    if (it != rooms.end() && (own || (cfg.requireAccount && c.invite.empty()))) {
      leave(c);
      c.wire.message({{"t", "closed"}, {"reason", own ? "owner" : "account"}});
    }
  }
  if (auto it = accountConns.find(user); it != accountConns.end()) {
    it->second.erase(&c);
    if (it->second.empty()) accountConns.erase(it);
  }
  c.account.clear();
  c.sessionHash.clear();
  bool wasComputer = !c.computer.empty();
  c.computer.clear();
  c.totpPending.clear();
  c.passkey = {};
  if (wasComputer) sendComputers(user);
}

// (the account's sign-ins on other connections end when it is deleted or its password changes)
void Rooms::signOutAll(const std::string& user, Client* except) {
  auto it = accountConns.find(user);
  if (it == accountConns.end()) return;
  auto conns = it->second;
  for (auto* c : conns) {
    if (c == except) continue;
    signOut(*c);
    c->wire.message({{"t", "account"}, {"user", nullptr}, {"reason", "signed-out"}});
  }
}

bool Rooms::accountMessage(Client& c, const std::string& t, const Object& m) {
  auto& ip = c.wire.ip;
  Account* mine = nullptr;
  if (!c.account.empty()) if (auto it = accounts.find(c.account); it != accounts.end()) mine = &it->second;
  const auto authFail = [&](std::string_view code = "account-auth") {
    auth.limited(ip, true);
    error(c, code);
  };
  const auto password = [&](const Account& a) { return field(m, "password").is_string() && checkPassword(a.password, str(m, "password")); };

  if (t == "account-register") {
    // a new account: where an account opens the rooms, anyone makes one (a few an hour from one address), unless
    // the owner closed it; elsewhere it takes the server's sharing password
    if (cfg.registrationClosed) return error(c, "register-closed"), true;
    if (auth.limited(ip, false)) return error(c, "rate"), true;
    if (!cfg.requireAccount && !cfg.hostPassword.empty() && !equal(hash(str(m, "hostPassword")), hash(cfg.hostPassword))) return authFail("auth"), true;
    auto user = field(m, "user").is_string() ? trimLower(str(m, "user")) : std::string();
    if (!validUser(user) || !validPassword(field(m, "password"))) return error(c, "account-bad"), true;
    if (accounts.contains(user)) {
      if (cfg.requireAccount) auth.limited(ip, true); // (not a way to list who has an account)
      return error(c, "account-exists"), true;
    }
    if (accounts.size() >= kAccounts) return error(c, "account-full"), true;
    if (cfg.requireAccount && registrations.limited(ip, false)) return error(c, "rate"), true;
    Account a;
    a.user = user;
    a.password = hashPassword(str(m, "password"));
    std::string h;
    auto token = newSession(a, str(m, "label"), h);
    if (!commitAccount(user, &a)) return error(c, "storage"), true;
    registrations.limited(ip, true);
    signIn(c, user, h);
    c.wire.message(accountInfo(accounts.at(user), c, token));
    return true;
  }
  if (t == "account-login") {
    if (auth.limited(ip, false)) return error(c, "rate"), true;
    auto user = field(m, "user").is_string() ? trimLower(str(m, "user")) : std::string();
    auto it = validUser(user) ? accounts.find(user) : accounts.end();
    // (a wrong user name costs the same scrypt as a wrong password)
    bool ok = field(m, "password").is_string() &&
      checkPassword(it != accounts.end() ? it->second.password : Object{{"salt", dummyPassword}, {"hash", dummyPassword}}, str(m, "password"));
    if (it == accounts.end() || !ok) return authFail(), true;
    Account a = it->second;
    if (!a.totp.empty()) {
      if (!m.contains("code")) return error(c, "account-code"), true; // (the password was right: now the code)
      auto step = totpCheck(a.totp, field(m, "code"), a.totpLast);
      if (!step) {
        auth.limited(ip, true);
        return wrongCode(c, "account-code"), true;
      }
      a.totpLast = step;
    }
    std::string h;
    auto token = newSession(a, str(m, "label"), h);
    if (!commitAccount(user, &a)) return error(c, "storage"), true;
    signIn(c, user, h);
    c.wire.message(accountInfo(accounts.at(user), c, token));
    sendComputers(user);
    return true;
  }
  if (t == "account-resume") {
    if (auth.limited(ip, false)) return error(c, "rate"), true;
    auto token = str(m, "token");
    if (!validSessionToken(token)) return authFail(), true;
    auto h = sessionHash(token);
    auto now = nowMs();
    const Account* found = nullptr;
    for (const auto& [u, a] : accounts)
      for (const auto& s : a.sessions) if (s.expires > now && equal(s.hash, h)) found = &a;
    if (!found) return authFail(), true;
    signIn(c, found->user, h);
    c.wire.message(accountInfo(*found, c));
    return true;
  }
  if (t == "account-logout") {
    if (!mine) return c.wire.message({{"t", "account"}, {"user", nullptr}}), true;
    Account a = *mine;
    // Multiple connections can share a sign-in. signOut clears its hash and changes the set.
    const auto session = c.sessionHash;
    auto before = a.sessions.size();
    std::erase_if(a.sessions, [&](const AccountSession& s) { return s.hash == session; });
    if (a.sessions.size() != before && !commitAccount(a.user, &a)) return error(c, "storage"), true;
    const auto conns = accountConns.at(a.user);
    for (auto* peer : conns) {
      if (peer->sessionHash != session) continue;
      signOut(*peer);
      peer->wire.message({{"t", "account"}, {"user", nullptr}});
    }
    return true;
  }
  if (t == "account-revoke-sessions" || t == "account-delete" || t == "account-password") {
    if (!mine) return error(c, "account"), true;
    if (auth.limited(ip, false)) return error(c, "rate"), true;
    if (!password(*mine)) return authFail(), true;
    auto user = mine->user;
    if (t == "account-revoke-sessions") {
      Account a = *mine;
      a.sessions.clear();
      if (!commitAccount(user, &a)) return error(c, "storage"), true;
      signOutAll(user);
    } else if (t == "account-delete") {
      if (!commitAccount(user, nullptr)) return error(c, "storage"), true;
      signOutAll(user);
    } else {
      if (!validPassword(field(m, "newPassword"))) return error(c, "account-bad"), true;
      // every other sign-in ends; this device gets a new one
      Account a = *mine;
      a.password = hashPassword(str(m, "newPassword"));
      a.sessions.clear();
      std::string h;
      auto token = newSession(a, str(m, "label"), h);
      if (!commitAccount(user, &a)) return error(c, "storage"), true;
      signOutAll(user, &c);
      c.sessionHash = h;
      c.wire.message(accountInfo(accounts.at(user), c, token));
    }
    return true;
  }
  if (t == "account-totp") {
    if (!mine) return error(c, "account"), true;
    if (!mine->totp.empty()) return error(c, "account-bad"), true;
    c.totpPending = base32(randomBytes(20));
    std::string label = "Zeylu%3A" + mine->user; // (user names need no escaping: [a-z0-9._-])
    c.wire.message({{"t", "account-totp"}, {"secret", c.totpPending},
      {"uri", "otpauth://totp/" + label + "?secret=" + c.totpPending + "&issuer=Zeylu&digits=6&period=30"}});
    return true;
  }
  if (t == "account-totp-on") {
    if (!mine || c.totpPending.empty()) return error(c, "account"), true;
    auto step = totpCheck(c.totpPending, field(m, "code"), 0);
    if (!step) return wrongCode(c, "account-code"), true;
    Account a = *mine;
    a.totp = c.totpPending;
    a.totpLast = step;
    if (!commitAccount(a.user, &a)) return error(c, "storage"), true;
    c.totpPending.clear();
    c.wire.message(accountInfo(accounts.at(a.user), c));
    return true;
  }
  if (t == "account-totp-off") {
    if (!mine || mine->totp.empty()) return error(c, "account"), true;
    if (auth.limited(ip, false)) return error(c, "rate"), true;
    auto step = totpCheck(mine->totp, field(m, "code"), mine->totpLast);
    if (!step || !password(*mine)) {
      auth.limited(ip, true);
      return wrongCode(c, step ? "account-auth" : "account-code"), true;
    }
    Account a = *mine;
    a.totp.clear();
    a.totpLast = 0;
    if (!commitAccount(a.user, &a)) return error(c, "storage"), true;
    c.wire.message(accountInfo(accounts.at(a.user), c));
    return true;
  }
  if (t == "computer") {
    // this connection is one of the account's computers (its own key; added the first time it says so)
    if (!mine) return error(c, "account"), true;
    auto id = str(m, "id"), os = str(m, "os");
    auto name = clean(str(m, "name"), kName);
    if (name.empty()) name = "Számítógép";
    if (!field(m, "id").is_string() || !validDeviceKey(id) || !field(m, "os").is_string() || !validOs(os)) return error(c, "account-bad"), true;
    auto known = std::find_if(mine->computers.begin(), mine->computers.end(), [&](auto& x) { return x.id == id; });
    if (known == mine->computers.end() || known->name != name || known->os != os) {
      if (known == mine->computers.end() && mine->computers.size() >= kComputers) return error(c, "account-full"), true;
      Account a = *mine;
      auto k = std::find_if(a.computers.begin(), a.computers.end(), [&](auto& x) { return x.id == id; });
      if (k != a.computers.end()) { k->name = name; k->os = os; }
      else a.computers.push_back({id, name, os, nowMs()});
      if (!commitAccount(a.user, &a)) return error(c, "storage"), true;
    }
    auto user = c.account;
    c.computer = id;
    c.wire.message(accountInfo(accounts.at(user), c));
    sendComputers(user);
    return true;
  }
  if (t == "computer-remove") {
    if (!mine) return error(c, "account"), true;
    auto id = str(m, "id");
    auto user = mine->user;
    if (std::none_of(mine->computers.begin(), mine->computers.end(), [&](auto& x) { return x.id == id; })) return sendComputers(user), true;
    Account a = *mine;
    std::erase_if(a.computers, [&](auto& x) { return x.id == id; });
    if (!commitAccount(user, &a)) return error(c, "storage"), true;
    for (auto* x : accountConns[user]) if (x->computer == id) {
      x->computer.clear();
      x->wire.message(accountInfo(accounts.at(user), *x));
    }
    sendComputers(user);
    return true;
  }

  // Passkeys: only from a page this server served (its origin and host are the passkey's)
  if (t == "passkey-options") {
    if (c.wire.origin.empty()) return error(c, "passkey-origin"), true;
    if (auth.limited(ip, false)) return error(c, "rate"), true;
    auto challenge = b64(randomBytes(32), true);
    auto rpId = hostOf(c.wire.origin);
    if (str(m, "mode") == "register") {
      if (!mine) return error(c, "account"), true;
      if (!password(*mine)) return authFail(), true;
      if (mine->passkeys.size() >= kPasskeys) return error(c, "account-full"), true;
      c.passkey = {challenge, "register", mine->user, nowMs() + kChallengeMs};
      Array exclude;
      for (const auto& k : mine->passkeys) exclude.emplace_back(k.id);
      c.wire.message({{"t", "passkey-options"}, {"mode", "register"}, {"challenge", challenge}, {"rpId", rpId},
        {"user", Object{{"id", b64(hash("passkey-user|" + mine->user).substr(0, 16), true)}, {"name", mine->user}}}, {"exclude", exclude}});
      return true;
    }
    if (str(m, "mode") != "login") return error(c, "account-bad"), true;
    c.passkey = {challenge, "login", {}, nowMs() + kChallengeMs};
    c.wire.message({{"t", "passkey-options"}, {"mode", "login"}, {"challenge", challenge}, {"rpId", rpId}});
    return true;
  }
  if (t == "passkey-register") {
    auto pending = c.passkey;
    c.passkey = {}; // (once)
    if (!mine) return error(c, "account"), true;
    if (pending.mode != "register" || pending.user != mine->user || pending.expires < nowMs() || c.wire.origin.empty())
      return error(c, "passkey"), true;
    auto key = verifyRegistration(m, {pending.challenge, c.wire.origin, hostOf(c.wire.origin)});
    if (!key) return error(c, "passkey"), true;
    for (const auto& [u, a] : accounts)
      for (const auto& k : a.passkeys) if (k.id == key->id) return error(c, "passkey-exists"), true;
    if (mine->passkeys.size() >= kPasskeys) return error(c, "account-full"), true;
    key->name = clean(str(m, "name"), kName);
    if (key->name.empty()) key->name = "Passkey";
    key->added = nowMs();
    Account a = *mine;
    a.passkeys.push_back(*key);
    if (!commitAccount(a.user, &a)) return error(c, "storage"), true;
    c.wire.message(accountInfo(accounts.at(a.user), c));
    return true;
  }
  if (t == "passkey-login") {
    auto pending = c.passkey;
    c.passkey = {};
    if (auth.limited(ip, false)) return error(c, "rate"), true;
    if (pending.mode != "login" || pending.expires < nowMs() || c.wire.origin.empty() || !field(m, "id").is_string()) return authFail(), true;
    auto id = str(m, "id");
    Account* owner = nullptr;
    const Passkey* key = nullptr;
    for (auto& [u, a] : accounts)
      for (const auto& k : a.passkeys) if (k.id == id) { owner = &a; key = &k; }
    if (!owner) return authFail(), true;
    auto count = verifyAssertion(m, *key, {pending.challenge, c.wire.origin, hostOf(c.wire.origin)});
    if (!count) return authFail(), true;
    Account a = *owner;
    for (auto& k : a.passkeys) if (k.id == id) k.count = *count;
    std::string h;
    auto token = newSession(a, str(m, "label"), h);
    auto user = a.user;
    if (!commitAccount(user, &a)) return error(c, "storage"), true;
    signIn(c, user, h);
    c.wire.message(accountInfo(accounts.at(user), c, token));
    sendComputers(user);
    return true;
  }
  if (t == "passkey-remove") {
    if (!mine) return error(c, "account"), true;
    if (auth.limited(ip, false)) return error(c, "rate"), true;
    if (!password(*mine)) return authFail(), true;
    Account a = *mine;
    auto before = a.passkeys.size();
    auto id = str(m, "id");
    std::erase_if(a.passkeys, [&](auto& k) { return k.id == id; });
    if (a.passkeys.size() != before && !commitAccount(a.user, &a)) return error(c, "storage"), true;
    c.wire.message(accountInfo(accounts.at(a.user), c));
    return true;
  }
  return false;
}
}  // namespace sc
