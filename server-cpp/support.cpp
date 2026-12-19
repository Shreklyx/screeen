#include "server.h"
#include "crypto.h"
#include "crypto_core.h"
#include <boost/json/src.hpp>
#include <unicode/normalizer2.h>
#include <unicode/uchar.h>
#include <unicode/unistr.h>
#include <algorithm>
#include <charconv>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <fcntl.h>
#include <unistd.h>

namespace sc {
namespace fs = std::filesystem;
static std::string env(const char* name, const char* fallback = "") {
  const char* value = getenv(name);
  return value && *value ? value : fallback;
}
static int readPort(const char* name, int fallback) {
  auto value = env(name);
  if (value.empty()) return fallback;
  int result = 0;
  auto [end, error] = std::from_chars(value.data(), value.data()+value.size(), result);
  if (error != std::errc{} || end != value.data()+value.size() || result < 0 || result > 65535)
    throw std::runtime_error(std::string("invalid port: ") + name);
  return result;
}
Config Config::load() {
  const auto on = [](const char* name) {
    auto v = lower(env(name));
    return v=="1" || v=="true" || v=="yes";
  };
  return {env("HOST","127.0.0.1"), env("HOST_PASSWORD"), env("ROOM_SECRET"),
          env("TURN_HOST", env("DOMAIN").c_str()), env("TURN_SECRET"), readPort("PORT",8080),
          readPort("DIRECT_PORT",0), readPort("TURN_PORT",3478), on("TRUST_PROXY"),
          env("DATA_DIR"), env("PUBLIC_DIR","public"), on("REQUIRE_ACCOUNT"), env("REGISTRATION")=="closed"};
}
const json::value& field(const Object& obj, std::string_view k) {
  static const json::value missing;
  auto p = obj.if_contains(k);
  return p ? *p : missing;
}
const Object& object(const Object& obj, std::string_view k) {
  static const Object empty;
  auto p = field(obj,k).if_object();
  return p ? *p : empty;
}
std::string str(const Object& obj, std::string_view k) {
  auto p = field(obj,k).if_string();
  return p ? std::string(*p) : "";
}
bool yes(const Object& obj, std::string_view k) { return field(obj,k) == true; }
std::optional<Object> parse(std::string_view data) {
  boost::system::error_code ec;
  auto parsed = json::parse(data, ec);
  if (ec || !parsed.is_object()) return {};
  return std::move(parsed.as_object());
}
bool validCode(std::string_view s) {
  return s.size() >= 4 && s.size() <= 12 && s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789") == s.npos;
}
std::string lower(std::string s) {
  for (auto& ch : s) if (ch >= 'A' && ch <= 'Z') ch += 'a'-'A';
  return s;
}
std::string clean(std::string_view s, unsigned limit) {
  UErrorCode err = U_ZERO_ERROR;
  auto nfc = icu::Normalizer2::getNFCInstance(err);
  if (U_FAILURE(err)) throw std::runtime_error("NFC unavailable");
  auto normalized = nfc->normalize(icu::UnicodeString::fromUTF8(s), err);
  if (U_FAILURE(err)) throw std::runtime_error("NFC normalization failed");
  icu::UnicodeString out;
  bool space = false;
  unsigned count = 0;
  for (int32_t i = 0; i < normalized.length() && count < limit;) {
    auto cp = normalized.char32At(i);
    i += U16_LENGTH(cp);
    if (u_charType(cp)==U_CONTROL_CHAR || u_isUWhiteSpace(cp) || cp==0xfeff ||
        cp==0x200e || cp==0x200f || (cp>=0x202a && cp<=0x202e) || (cp>=0x2066 && cp<=0x2069)) {
      space = !out.isEmpty();
      continue;
    }
    if (space) {
      if (++count == limit) break;
      out.append(' ');
      space = false;
    }
    out.append(cp);
    ++count;
  }
  std::string result;
  return out.toUTF8String(result);
}

std::string randomBytes(size_t n) {
  std::string out(n,0);
  ss::randomBytes(reinterpret_cast<uint8_t*>(out.data()),n);
  return out;
}
static const uint8_t* bytes(std::string_view s) { return reinterpret_cast<const uint8_t*>(s.data()); }
std::string mac(std::string_view key, std::string_view data, bool sha1) {
  uint8_t buf[32];
  (sha1 ? ss::hmacSha1 : ss::hmacSha256)(bytes(key),key.size(),bytes(data),data.size(),buf);
  return std::string(reinterpret_cast<char*>(buf),sha1?20:32);
}
std::string hash(std::string_view data, bool sha1) {
  uint8_t buf[32];
  (sha1 ? ss::sha1 : ss::sha256)(bytes(data),data.size(),buf);
  return std::string(reinterpret_cast<char*>(buf),sha1?20:32);
}
std::string b64(std::string_view s, bool url) {
  auto encoded = ss::base64Encode(bytes(s),s.size());
  if (url) {
    std::replace(encoded.begin(),encoded.end(),'+','-');
    std::replace(encoded.begin(),encoded.end(),'/','_');
    while (!encoded.empty() && encoded.back()=='=') encoded.pop_back();
  }
  return encoded;
}
bool equal(std::string_view a, std::string_view b) {
  if (a.size()!=b.size()) return false;
  unsigned diff = 0;
  for (size_t i=0; i<a.size(); ++i) diff |= unsigned(a[i]^b[i]);
  return diff == 0;
}
std::string readFile(const fs::path& path, size_t limit) {
  size_t size = fs::file_size(path);
  if (size > limit) throw std::runtime_error("file exceeds size limit");
  std::ifstream input(path, std::ios::binary);
  std::string data(size,0);
  if (!input.read(data.data(),size)) throw std::runtime_error("file read failed");
  return data;
}
static void writeAll(int fd, std::string_view bytes) {
  while (!bytes.empty()) {
    auto n = write(fd, bytes.data(), bytes.size());
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) throw std::runtime_error("file write failed");
    bytes.remove_prefix(n);
  }
  if (fsync(fd) != 0) throw std::runtime_error("sync failed");
}
void atomicWrite(const fs::path& file, std::string_view data) {
  std::string tmp = file.string() + ".XXXXXX";
  int fd = mkstemp(tmp.data());
  if (fd < 0) throw std::runtime_error("room store unavailable");
  try { writeAll(fd,data); } catch (...) { ::close(fd); unlink(tmp.c_str()); throw; }
  int dir = open(file.parent_path().c_str(), O_DIRECTORY|O_RDONLY);
  if (::close(fd) != 0 || dir < 0 || rename(tmp.c_str(), file.c_str()) != 0) {
    if (dir >= 0) ::close(dir);
    unlink(tmp.c_str());
    throw std::runtime_error("could not replace room store");
  }
  // Rename committed the snapshot. Rolling back memory now would disagree with the visible file.
  if (fsync(dir) != 0) std::fprintf(stderr,"room store replaced but directory sync failed\n");
  ::close(dir);
}
std::string signKey(const Config& cfg) {
  if (!cfg.dataDir.empty()) fs::create_directories(cfg.dataDir);
  if (!cfg.roomSecret.empty()) return mac(cfg.roomSecret,"screenshare rooms");
  if (!cfg.dataDir.empty()) {
    auto file = cfg.dataDir/"room-secret";
    if (!fs::exists(file)) {
      if (fs::exists(cfg.dataDir/"rooms.json"))
        throw std::runtime_error("room key missing for existing store");
      auto bytes = randomBytes(32);
      int fd = open(file.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);
      if (fd >= 0) {
        try { writeAll(fd,bytes); } catch (...) { ::close(fd); unlink(file.c_str()); throw; }
        if (::close(fd) != 0) throw std::runtime_error("room key write failed");
      } else if (errno != EEXIST) throw std::runtime_error("room key unavailable");
    }
    if (!fs::is_regular_file(fs::symlink_status(file))) throw std::runtime_error("invalid room key file");
    auto key = readFile(file,64<<10);
    if (key.size()<32) throw std::runtime_error("invalid room key");
    return key;
  }
  auto base = cfg.turnSecret.empty() ? cfg.hostPassword : cfg.turnSecret;
  return base.empty() ? randomBytes(32) : mac(base,"screenshare rooms");
}
std::string limitedPassword(std::string_view pw) {
  auto units = icu::UnicodeString::fromUTF8(pw);
  units.truncate(128);
  std::string result;
  return units.toUTF8String(result);
}
static std::string derived(const std::string& pw, const ss::Bytes& salt) {
  uint8_t out[32];
  if (!ss::crypto::scrypt(bytes(pw),pw.size(),salt.data(),salt.size(),16384,8,1,out,sizeof out))
    throw std::runtime_error("scrypt unavailable");
  return ss::base64Encode(out,sizeof out);
}
bool validAccess(const Object& a) {
  const auto canonical=[](const std::string& text,size_t size) {
    auto bytes=ss::base64Decode(text);
    return bytes.size()==size && ss::base64Encode(bytes.data(),bytes.size())==text;
  };
  return canonical(str(a,"salt"),16) && canonical(str(a,"hash"),32);
}
bool checkPassword(const Object& a, const std::string& pw) {
  return !pw.empty() && icu::UnicodeString::fromUTF8(pw).length()<=128 &&
    equal(derived(pw,ss::base64Decode(str(a,"salt"))),str(a,"hash"));
}
Object hashPassword(const std::string& pw) {
  auto salt = b64(randomBytes(16));
  return {{"salt",salt},{"hash",derived(pw,ss::base64Decode(salt))}};
}
Array iceServers(const Config& cfg) {
  if (cfg.turnSecret.empty() || cfg.turnHost.empty())
    return {Object{{"urls",Array{"stun:stun.l.google.com:19302","stun:stun.cloudflare.com:3478"}}}};
  auto rnd = randomBytes(6);
  auto username = std::to_string(std::time(nullptr)+86400) + ":" + ss::toHex(bytes(rnd),rnd.size());
  auto addr = cfg.turnHost + ":" + std::to_string(cfg.turnPort);
  return {Object{{"urls",Array{"stun:"+addr}}},Object{{"urls",Array{"turn:"+addr+"?transport=udp","turn:"+addr+"?transport=tcp"}},
    {"username",username},{"credential",b64(mac(cfg.turnSecret,username,true))}},Object{{"urls",Array{"stun:stun.l.google.com:19302"}}}};
}
}
