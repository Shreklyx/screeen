#pragma once
#include <boost/json.hpp>
#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>
#include "bytes.h"

namespace sc {
namespace json = boost::json;
using Object = json::object;
using Array = json::array;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
using Packet = std::shared_ptr<std::string>;

struct Config {
  std::string host, hostPassword, roomSecret, turnHost, turnSecret;
  int port, directPort, turnPort;
  bool trustProxy;
  std::filesystem::path dataDir, publicDir;
  bool requireAccount = false, registrationClosed = false; // (as in server/server.js: loadConfig)
  static Config load();
};
const json::value& field(const Object& obj, std::string_view key);
const Object& object(const Object& obj, std::string_view key);
std::string str(const Object& obj, std::string_view key);
bool yes(const Object& obj, std::string_view key);
std::optional<Object> parse(std::string_view data);
std::string clean(std::string_view text, unsigned limit);
bool validCode(std::string_view code);
std::string lower(std::string text);
std::string randomBytes(size_t len);
std::string mac(std::string_view key, std::string_view data, bool sha1 = false);
std::string b64(std::string_view s, bool url = false);
std::string hash(std::string_view data, bool sha1 = false);
bool equal(std::string_view a, std::string_view b);
std::string signKey(const Config&);
bool validAccess(const Object&);
bool checkPassword(const Object&, const std::string&);
std::string limitedPassword(std::string_view password);
Object hashPassword(const std::string&);
Array iceServers(const Config&);
void atomicWrite(const std::filesystem::path&, std::string_view bytes);
std::string readFile(const std::filesystem::path&, size_t limit);

struct Budget {
  size_t used = 0;
  static constexpr size_t limit = 256 << 20;
  Packet make();
  bool append(Packet&, const char*, size_t);
};

struct Wire {
  std::string ip;
  std::string origin; // a page's (checked against the host); the apps send none
  virtual bool send(Packet, bool binary) = 0;
  virtual void end() = 0;
  // what waits to be written (bytes), and how long the oldest of it has waited
  virtual size_t buffered() const { return 0; }
  virtual Clock::duration waited() const { return {}; }
  virtual ~Wire() = default;
  void message(const Object& obj) {
    send(std::make_shared<std::string>(json::serialize(obj)), false);
  }
};

struct Address {
  uint32_t ip = 0;
  uint16_t port = 0;
  bool operator==(const Address&) const = default;
};
struct Session {
  std::string room, viewer, secret;
  Time created = Clock::now();
  Wire* tcp[2]{};
  std::set<std::string> tcpNonces[2];
  bool framePassing[2]{}; // (the WebSocket path: whether the frame coming from that side is passed on)
  Address udp[2]{};
  Time seen[2]{};
};
struct Relay {
  std::map<uint32_t, Session> sessions;
  uint64_t forwarded = 0, dropped = 0;
  Object create(const std::string& room, const std::string& viewer, int port);
  void remove(const std::string& room, const std::string& viewer = {});
  void sweep(Time now);
  // The connection's role once it proved its session (1 sharer, 2 viewer), 0 when it did not.
  int login(Wire&, const Object&);
  void packet(Wire&, Packet);
  void detach(Wire&);
  // Returns an ack or the original ciphertext together with the verified destination.
  bool datagram(std::string_view& payload, Address from, Address& to, std::string& ack);
private:
  std::map<Wire*, std::pair<uint32_t, int>> sockets;
  void erase(uint32_t);
};

struct Bucket {
  double tokens;
  Time refill = Clock::now();
  bool take(int burst, int perSecond);
};
// What a computer of an account says of itself (server/server.js: computer-state)
struct ComputerState {
  bool always = false, own = false, locked = false;
  std::string busy, needs;
  bool operator==(const ComputerState&) const = default;
};
struct Client {
  Wire& wire;
  std::string id, room, name;
  bool host = false;
  json::value caps = nullptr;
  Bucket control{100}, chat{5};
  uint32_t mediaId = 0;
  std::string mediaTag{}, mediaProfile{};
  bool offered=false;
  std::string device{}; // a control room: the device key it came in with (see Rooms::join)
  std::string invite{}; // a guest: the invitation it came in with (see Rooms::join)
  // accounts (accounts.cpp): the account signed in here, its sign-in's hash, the computer this connection is
  std::string account{}, sessionHash{}, computer{}, totpPending{};
  std::string helloScalar{}, helloPub{}; // this connection's fresh key pair, for a device's proof (device-hello)
  std::string deviceId{}; // the device signed in here (its key: proven on this connection)
  bool strong = false; // signed in with more than a password: that device will be an approved one (account-device)
  std::optional<ComputerState> computerState{};
  struct { std::string challenge, mode, user; int64_t expires = 0; } passkey{}; // a passkey ceremony under way
};
// A temporary invitation to watch (server/server.js: invitations). Only the token's hash is kept.
struct Invite {
  std::string id, hash, label;
  int64_t expires = 0; // milliseconds since 1970 (what the Node server keeps too); 0: until the sharer ends the session
  int uses = -1; // left; -1: no limit
  int viewers = 1; // at a time
  json::value access = nullptr;
  bool numeric = false; // its access code is the server's 6 digits
  int fails = 0; // wrong access codes (in memory): a few, and it is gone
  std::string pass; // its own code, as it is kept (Rooms::passHash); empty: none
  std::set<std::string> guests; // hashes of the guests' own tokens (they come back without using it up)
};
struct Room {
  std::string code;
  std::string nonce; // Empty only for migrated rooms that still use their original token.
  bool awaitingHost = false;
  Client* host = nullptr;
  bool live = false, permanent = false;
  json::value access = nullptr;
  std::string kind = "screen"; // screen, cinema (watching) / remote, gaming (control: paired devices only)
  std::map<std::string, Client*> viewers;
  Array chat;
  uint64_t chatSeq = 0, viewerSeq = 0;
  Time expires = Time::max();
  std::map<std::string, Invite> invites;
  bool inviteOnly = false;
  std::string owner; // the account that opened it (it is in its list): in a control room only its signed-in devices come in
  int64_t epoch = 0; // how many times everyone was sent out (see Rooms::dismiss)
};
// Accounts and their computers (server/account-store.js: the same accounts.json)
struct AccountSession { std::string hash; int64_t expires; std::string label, device; }; // (device: its key; empty: an older app)
struct Device { std::string id, name, os; int64_t added = 0, seen = 0; bool approved = false; };
struct Computer { std::string id, name, os; int64_t added; };
struct Passkey { std::string id, x, y; int64_t count; std::string name; int64_t added; };
struct Account {
  std::string user;
  Object password;
  std::string totp; // the authenticator app's secret (base32); empty: none
  int64_t totpLast = 0;
  std::vector<AccountSession> sessions;
  std::vector<Computer> computers;
  std::vector<Passkey> passkeys;
  std::vector<Device> devices; // the devices it is signed in on (which are approved: server/server.js)
};
struct Window {
  unsigned max;
  Clock::duration span;
  std::map<std::string, std::deque<Time>> hits;
  bool limited(const std::string& key, bool record);
  void sweep(Time now);
};
class Rooms {
  const Config& cfg;
  Relay& relay;
  std::string signing;
  std::map<std::string, Room> rooms;
  std::map<Wire*, Client> clients;
  Window auth{10, 15min, {}}, joins{30, 1min, {}}, registrations{5, 1h, {}};
  uint64_t seq = 0;
  bool pendingExpirySave = false;
  void host(Client&, const Object&);
  void join(Client&, const Object&);
  void signal(Client&, Room&, const Object&);
  void leave(Client&);
  std::string tokenFor(const Room&) const;
  void close(Room&, const char* reason);
  bool deleteRoom(Room&, bool force = false);
  void dismiss(Room&, const char* reason);
  bool save(const Room* omit = nullptr) const;
  void invite(Client&, Room&, const Object&);
  void dropInvite(Room&, std::string id, const char* reason); // (a copy: the invitation it names is erased)
  void sendInvites(Room&);
  Object inviteInfo(const Invite&, const Room&) const;
  std::string passHash(const std::string& code) const;
  std::pair<Room*, Invite*> invitedBy(const std::string& code);
  // accounts.cpp
  std::map<std::string, Account> accounts;
  std::map<std::string, std::set<Client*>> accountConns;
  std::string dummyPassword;
  void loadAccounts();
  bool commitAccount(const std::string& user, const Account* account);
  Array computerList(const Account&) const;
  Array roomList(const std::string& user) const;
  void sendComputers(const std::string& user);
  void sendDevices(const std::string& user);
  Object accountInfo(const Account&, const Client&, const std::string& token = {}) const;
  std::string newSession(Account&, const std::string& label, std::string& hash, const std::string& device = {});
  void signIn(Client&, const std::string& user, const std::string& hash, bool strong = false, const std::string& device = {});
  void signOut(Client&);
  bool signedIn(const Client& c) const { return !c.account.empty() && accounts.contains(c.account); }
  void signOutAll(const std::string& user, Client* except = nullptr, const std::function<bool(const Client&)>& which = {}, const char* reason = "signed-out");
  bool accountMessage(Client&, const std::string& t, const Object& m);
public:
  Rooms(const Config&, Relay&);
  void connect(Wire&);
  void disconnect(Wire&);
  void message(Wire&, const Object&, size_t bytes);
  void sweep(Time);
  void expireInvites(); // (every second)
};
}
