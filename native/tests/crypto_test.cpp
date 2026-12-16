// Our own cryptography (core/crypto.cpp) against the standards' own test vectors, and long sweeps against
// values computed apart from our code (Python's hashlib / hmac and OpenSSL, through the cryptography package):
//   SHA-256, SHA-1 (FIPS 180-4) · MD5 (RFC 1321) · HMAC (RFC 4231, RFC 2202) · HKDF (RFC 5869)
//   X25519 (RFC 7748) · AES-128-GCM (the GCM specification's test cases, McGrew & Viega) · scrypt (RFC 7914)
//   ChaCha20-Poly1305 (RFC 8439) · AEGIS-128L (RFC 10032)
// Built twice: crypto_test runs on this CPU's AES and carry-less multiply instructions, crypto_portable_test
// on the portable code – the same answers from both. "--expect hardware" / "--expect portable" also checks
// which one ran (CI: the fast one must be the one in use).
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>

#include "crypto.h"
#include "crypto_core.h"

using namespace ss;
using ss::crypto::p256Valid;
using ss::crypto::p256Verify;

static int failures = 0;
#define CHECK(c, what)                                     \
  do {                                                     \
    if (c) std::printf("ok   %s\n", what);                 \
    else { std::printf("FAIL %s\n", what); failures++; }   \
  } while (0)

static Bytes hex(const char* s) {
  Bytes b;
  for (size_t i = 0; s[i] && s[i + 1]; i += 2) {
    unsigned v;
    std::sscanf(s + i, "%2x", &v);
    b.push_back(uint8_t(v));
  }
  return b;
}
static std::string hexOf(const uint8_t* p, size_t n) { return toHex(p, n); }
static std::string hexOf(const Bytes& b) { return toHex(b.data(), b.size()); }
static Bytes text(const char* s) { return Bytes(s, s + std::strlen(s)); }
/** n bytes of (i·mul + add) – the same as the Python that computed the sweeps' values. */
static Bytes pattern(size_t n, unsigned mul, unsigned add) {
  Bytes b(n);
  for (size_t i = 0; i < n; i++) b[i] = uint8_t(i * mul + add);
  return b;
}
static void append(Bytes& to, const uint8_t* p, size_t n) { to.insert(to.end(), p, p + n); }
static std::string sha256Hex(const Bytes& b) {
  uint8_t d[32];
  sha256(b.data(), b.size(), d);
  return hexOf(d, 32);
}

static void hashes() {
  const Bytes m448 = text("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"), million(1000000, 'a');
  uint8_t d[32];
  CHECK(sha256Hex(text("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 \"abc\" (FIPS 180-4)");
  CHECK(sha256Hex(Bytes()) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "SHA-256 of nothing");
  CHECK(sha256Hex(m448) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "SHA-256 448 bits");
  CHECK(sha256Hex(million) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "SHA-256 a million a's");
  sha1(reinterpret_cast<const uint8_t*>("abc"), 3, d);
  CHECK(hexOf(d, 20) == "a9993e364706816aba3e25717850c26c9cd0d89d", "SHA-1 \"abc\"");
  sha1(m448.data(), m448.size(), d);
  CHECK(hexOf(d, 20) == "84983e441c3bd26ebaae4aa1f95129e5e54670f1", "SHA-1 448 bits");
  sha1(million.data(), million.size(), d);
  CHECK(hexOf(d, 20) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f", "SHA-1 a million a's");
  const char* md5Suite[][2] = {{"", "d41d8cd98f00b204e9800998ecf8427e"},
                               {"a", "0cc175b9c0f1b6a831c399e269772661"},
                               {"abc", "900150983cd24fb0d6963f7d28e17f72"},
                               {"message digest", "f96b697d7cb7938d525a2f31aaf161d0"},
                               {"abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b"},
                               {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789", "d174ab98d277d9f5a5611c2c9f419d9f"},
                               {"12345678901234567890123456789012345678901234567890123456789012345678901234567890", "57edf4a22be3c955ac49da2e2107b67a"}};
  bool md5ok = true;
  for (auto& t : md5Suite) {
    md5(reinterpret_cast<const uint8_t*>(t[0]), std::strlen(t[0]), d);
    md5ok &= hexOf(d, 16) == t[1];
  }
  CHECK(md5ok, "MD5 (RFC 1321's test suite)");
  // every length 0 … 200 (each padding case, one block and more)
  Bytes all;
  for (size_t n = 0; n <= 200; n++) {
    Bytes m = pattern(n, 13, 1);
    sha256(m.data(), n, d);
    append(all, d, 32);
    sha1(m.data(), n, d);
    append(all, d, 20);
    md5(m.data(), n, d);
    append(all, d, 16);
  }
  CHECK(sha256Hex(all) == "4a18822535175578f7177ca80f02a7c335983edb8565dfb26a7fb7ce6f99245c", "SHA-256, SHA-1, MD5: every length 0 … 200 (as hashlib)");
  CHECK(crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u, "CRC-32");
}

static void macs() {
  uint8_t mac[32];
  Bytes k = Bytes(20, 0x0b), m = text("Hi There");
  hmacSha256(k.data(), k.size(), m.data(), m.size(), mac);
  CHECK(hexOf(mac, 32) == "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", "HMAC-SHA256 RFC 4231 case 1");
  hmacSha1(k.data(), k.size(), m.data(), m.size(), mac);
  CHECK(hexOf(mac, 20) == "b617318655057264e28bc0b6fb378c8ef146be00", "HMAC-SHA1 RFC 2202 case 1");
  k = text("Jefe");
  m = text("what do ya want for nothing?");
  hmacSha256(k.data(), k.size(), m.data(), m.size(), mac);
  CHECK(hexOf(mac, 32) == "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", "HMAC-SHA256 RFC 4231 case 2");
  hmacSha1(k.data(), k.size(), m.data(), m.size(), mac);
  CHECK(hexOf(mac, 20) == "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79", "HMAC-SHA1 RFC 2202 case 2");
  k = Bytes(20, 0xaa);
  m = Bytes(50, 0xdd);
  hmacSha256(k.data(), k.size(), m.data(), m.size(), mac);
  CHECK(hexOf(mac, 32) == "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe", "HMAC-SHA256 RFC 4231 case 3");
  k = Bytes(131, 0xaa); // (a key longer than a block: hashed first)
  m = text("Test Using Larger Than Block-Size Key - Hash Key First");
  hmacSha256(k.data(), k.size(), m.data(), m.size(), mac);
  CHECK(hexOf(mac, 32) == "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", "HMAC-SHA256 RFC 4231 case 6");
  m = text("This is a test using a larger than block-size key and a larger than block-size data. The key needs to be hashed before being used by the HMAC algorithm.");
  hmacSha256(k.data(), k.size(), m.data(), m.size(), mac);
  CHECK(hexOf(mac, 32) == "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2", "HMAC-SHA256 RFC 4231 case 7");
  k = Bytes(80, 0xaa);
  m = text("Test Using Larger Than Block-Size Key - Hash Key First");
  hmacSha1(k.data(), k.size(), m.data(), m.size(), mac);
  CHECK(hexOf(mac, 20) == "aa4ae5e15272d00e95705637ce8a3b55ed402112", "HMAC-SHA1 RFC 2202 case 6");
  Bytes all;
  for (size_t n = 0; n <= 150; n++) {
    Bytes key = pattern(n, 5, 7), msg = pattern(n * 3, 13, 1);
    hmacSha256(key.data(), n, msg.data(), msg.size(), mac);
    append(all, mac, 32);
    hmacSha1(key.data(), n, msg.data(), msg.size(), mac);
    append(all, mac, 20);
  }
  CHECK(sha256Hex(all) == "181405badb2857143465a7ed151103e100ed247a015006d1017cc4dac112bb9f", "HMAC-SHA256, HMAC-SHA1: keys of 0 … 150 bytes (as Python's hmac)");

  Bytes ikm = Bytes(22, 0x0b), salt = hex("000102030405060708090a0b0c"), info = hex("f0f1f2f3f4f5f6f7f8f9");
  CHECK(hexOf(hkdfSha256(salt.data(), salt.size(), ikm.data(), ikm.size(), info.data(), info.size(), 42)) ==
            "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865",
        "HKDF-SHA256 RFC 5869 case 1");
  ikm = pattern(80, 1, 0x00);
  salt = pattern(80, 1, 0x60);
  info = pattern(80, 1, 0xb0);
  CHECK(hexOf(hkdfSha256(salt.data(), salt.size(), ikm.data(), ikm.size(), info.data(), info.size(), 82)) ==
            "b11e398dc80327a1c8e7f78c596a49344f012eda2d4efad8a050cc4c19afa97c59045a99cac7827271cb41c65e590e09da3275600c2f09b8367793a9aca3db71cc30c58179ec3e87c14c01d5c1f3434f1d87",
        "HKDF-SHA256 RFC 5869 case 2 (long inputs)");
  ikm = Bytes(22, 0x0b);
  CHECK(hexOf(hkdfSha256(nullptr, 0, ikm.data(), ikm.size(), nullptr, 0, 42)) ==
            "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8",
        "HKDF-SHA256 RFC 5869 case 3 (no salt, no info)");
  all.clear();
  for (size_t len : {1, 31, 32, 33, 64, 100, 255}) {
    Bytes s = pattern(len % 70, 5, 7), in = pattern(len % 40, 13, 1), key = pattern(len, 13, 1);
    Bytes okm = hkdfSha256(s.data(), s.size(), key.data(), key.size(), in.data(), in.size(), len);
    all.insert(all.end(), okm.begin(), okm.end());
  }
  CHECK(sha256Hex(all) == "3db1eb430f0caf8586da4f798ca1be063de874e8932036e00ec025deb904eaf4", "HKDF-SHA256: lengths 1 … 255 (as OpenSSL)");
}

static void x25519() {
  auto scalarmult = [](const char* scalar, const Bytes& u) {
    X25519 k;
    Bytes s = hex(scalar);
    std::memcpy(k.secret.data(), s.data(), 32);
    uint8_t out[32];
    k.shared(u.data(), out);
    return hexOf(out, 32);
  };
  CHECK(scalarmult("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", hex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c")) ==
            "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552",
        "X25519 RFC 7748 5.2, first");
  CHECK(scalarmult("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d", hex("e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493")) ==
            "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957",
        "X25519 RFC 7748 5.2, second (the top bit of u set: ignored)");
  // 5.2's iterations: k = u = 9; k, u = X25519(k, u), k
  Bytes k(32, 0), u(32, 0);
  k[0] = u[0] = 9;
  std::string after1;
  for (int i = 0; i < 1000; i++) {
    X25519 x;
    std::memcpy(x.secret.data(), k.data(), 32);
    Bytes next(32);
    x.shared(u.data(), next.data());
    u = k;
    k = next;
    if (i == 0) after1 = hexOf(k);
  }
  CHECK(after1 == "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079", "X25519 RFC 7748 5.2, one iteration");
  CHECK(hexOf(k) == "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51", "X25519 RFC 7748 5.2, 1000 iterations");
  // 6.1: both sides' public keys and the shared secret
  Bytes nine(32, 0);
  nine[0] = 9;
  X25519 alice, bob;
  Bytes a = hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a"), b = hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb");
  std::memcpy(alice.secret.data(), a.data(), 32);
  std::memcpy(bob.secret.data(), b.data(), 32);
  uint8_t ap[32], bp[32], s1[32], s2[32];
  alice.shared(nine.data(), ap);
  bob.shared(nine.data(), bp);
  CHECK(hexOf(ap, 32) == "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a" && hexOf(bp, 32) == "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f",
        "X25519 RFC 7748 6.1 public keys");
  CHECK(alice.shared(bp, s1) && bob.shared(ap, s2) && hexOf(s1, 32) == "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742" && std::memcmp(s1, s2, 32) == 0,
        "X25519 RFC 7748 6.1 shared secret");
  X25519 g = X25519::generate(), h = X25519::generate();
  uint8_t gp[32];
  g.shared(nine.data(), gp);
  CHECK(std::memcmp(gp, g.pub.data(), 32) == 0 && g.shared(h.pub.data(), s1) && h.shared(g.pub.data(), s2) && std::memcmp(s1, s2, 32) == 0,
        "X25519 new keys: the public key, both sides agree");
  uint8_t zero[32] = {0}, one[32] = {1};
  CHECK(!g.shared(zero, s1) && !g.shared(one, s1), "X25519 refuses low-order points (an all-zero secret)");
  Bytes all;
  for (unsigned i = 0; i < 20; i++) {
    X25519 x;
    for (unsigned j = 0; j < 32; j++) x.secret[j] = uint8_t(j * 11 + i * 3 + 1);
    Bytes peer = pattern(32, 17, i * 29 + 5);
    uint8_t s[32], p[32];
    x.shared(peer.data(), s);
    x.shared(nine.data(), p);
    append(all, s, 32);
    append(all, p, 32);
  }
  CHECK(sha256Hex(all) == "aceb328b135f40e19ae90f82a98c25a24120b76990a3400aafeb77f17155992c", "X25519: 20 key pairs (as OpenSSL)");
}

static void gcm() {
  struct Case {
    const char *key, *iv, *pt, *aad, *ct, *tag;
  } cases[] = {
      {"00000000000000000000000000000000", "000000000000000000000000", "", "", "", "58e2fccefa7e3061367f1d57a4e7455a"},
      {"00000000000000000000000000000000", "000000000000000000000000", "00000000000000000000000000000000", "", "0388dace60b6a392f328c2b971b2fe78", "ab6e47d42cec13bdf53a67b21257bddf"},
      {"feffe9928665731c6d6a8f9467308308", "cafebabefacedbaddecaf888",
       "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b391aafd255", "",
       "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091473f5985", "4d5c2af327cd64a62cf35abd2ba6fab4"},
      {"feffe9928665731c6d6a8f9467308308", "cafebabefacedbaddecaf888",
       "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39",
       "feedfacedeadbeeffeedfacedeadbeefabaddad2",
       "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091", "5bc94fbc3221a5db94fae95ae7121a47"},
  };
  int n = 1;
  for (const Case& c : cases) {
    Bytes key = hex(c.key), iv = hex(c.iv), pt = hex(c.pt), aad = hex(c.aad), data = pt;
    AesGcm g(key.data());
    uint8_t tag[16];
    g.seal(iv.data(), aad.data(), aad.size(), data.data(), data.size(), tag);
    std::string name = "AES-128-GCM test case " + std::to_string(n++);
    CHECK(hexOf(data) == c.ct && hexOf(tag, 16) == c.tag, name.c_str());
    bool opens = g.open(iv.data(), aad.data(), aad.size(), data.data(), data.size(), tag) && data == pt;
    CHECK(opens, (name + " opens").c_str());
    g.seal(iv.data(), aad.data(), aad.size(), data.data(), data.size(), tag);
    bool refused = true;
    if (!data.empty()) {
      Bytes bad = data;
      bad[bad.size() / 2] ^= 0x10;
      refused &= !g.open(iv.data(), aad.data(), aad.size(), bad.data(), bad.size(), tag);
    }
    uint8_t badTag[16];
    std::memcpy(badTag, tag, 16);
    badTag[15] ^= 1;
    Bytes copy = data;
    refused &= !g.open(iv.data(), aad.data(), aad.size(), copy.data(), copy.size(), badTag);
    Bytes otherAad = aad;
    otherAad.push_back(0);
    copy = data;
    refused &= !g.open(iv.data(), otherAad.data(), otherAad.size(), copy.data(), copy.size(), tag);
    CHECK(refused, (name + ": a changed byte, tag or header is refused").c_str());
  }
  // every tail: data of 0 … 100003 bytes (the four-block path, single blocks, a partial last block) with
  // headers of 0 … 33 bytes – as OpenSSL encrypts them
  Bytes key(16), all;
  for (int i = 0; i < 16; i++) key[i] = uint8_t(i);
  AesGcm g(key.data());
  bool roundTrip = true;
  unsigned idx = 0;
  for (size_t len : {0, 1, 15, 16, 17, 47, 48, 63, 64, 65, 79, 80, 127, 128, 129, 1000, 1200, 4103, 100003})
    for (size_t aadLen : {0, 1, 13, 16, 17, 33}) {
      uint8_t iv[12];
      for (int i = 0; i < 11; i++) iv[i] = uint8_t(100 + i);
      iv[11] = uint8_t(idx++);
      Bytes aad = pattern(aadLen, 7, 3), pt = pattern(len, 31, 11), data = pt;
      uint8_t tag[16];
      g.seal(iv, aad.data(), aadLen, data.data(), len, tag);
      append(all, data.data(), len);
      append(all, tag, 16);
      roundTrip &= g.open(iv, aad.data(), aadLen, data.data(), len, tag) && data == pt;
    }
  CHECK(sha256Hex(all) == "2ef07c6a8c64da29e40c4f9f91c6f35ef5f44cf4276cb944c01b13b80c28f40e", "AES-128-GCM: 114 lengths of data and header (as OpenSSL)");
  CHECK(roundTrip, "AES-128-GCM: all of them open again");
}

/** ChaCha20-Poly1305 (the links with a browser): RFC 8439's vector, and every length as OpenSSL. */
static void chachaTests() {
  Bytes key = pattern(32, 1, 0x80), iv = hex("070000004041424344454647"), aad = hex("50515253c0c1c2c3c4c5c6c7");
  Bytes pt = text("Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it."), data = pt;
  ChaCha20Poly1305 c(key.data());
  uint8_t tag[16];
  c.seal(iv.data(), aad.data(), aad.size(), data.data(), data.size(), tag);
  CHECK(hexOf(data) ==
                "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116" &&
            hexOf(tag, 16) == "1ae10b594f09e26a7e902ecbd0600691",
        "ChaCha20-Poly1305 RFC 8439 2.8.2");
  Bytes copy = data;
  CHECK(c.open(iv.data(), aad.data(), aad.size(), copy.data(), copy.size(), tag) && copy == pt, "ChaCha20-Poly1305 opens");
  copy = data;
  copy[7] ^= 0x20;
  CHECK(!c.open(iv.data(), aad.data(), aad.size(), copy.data(), copy.size(), tag) && copy[7] == (data[7] ^ 0x20), "ChaCha20-Poly1305: a changed byte refused (and nothing decrypted)");
  Bytes k(32), all;
  for (int i = 0; i < 32; i++) k[i] = uint8_t(i * 3 + 1);
  ChaCha20Poly1305 s(k.data());
  bool roundTrip = true;
  unsigned idx = 0;
  for (size_t len : {0, 1, 15, 16, 17, 63, 64, 65, 255, 256, 257, 1000, 1200, 4103, 100003})
    for (size_t aadLen : {0, 1, 12, 14, 16, 17, 33}) {
      uint8_t nonce[12];
      for (int i = 0; i < 11; i++) nonce[i] = uint8_t(100 + i);
      nonce[11] = uint8_t(idx++);
      Bytes a = pattern(aadLen, 7, 3), p = pattern(len, 31, 11), d = p;
      uint8_t t[16];
      s.seal(nonce, a.data(), aadLen, d.data(), len, t);
      append(all, d.data(), len);
      append(all, t, 16);
      roundTrip &= s.open(nonce, a.data(), aadLen, d.data(), len, t) && d == p;
    }
  CHECK(sha256Hex(all) == "0c5081cf478443eb9de00352aa7578af8907ccd512308373690c7e309e6afee7", "ChaCha20-Poly1305: 105 lengths of data and header (as OpenSSL)");
  CHECK(roundTrip, "ChaCha20-Poly1305: all of them open again");
}

/** AEGIS-128L (between two apps): RFC 10032's vectors – the valid ones, and the four that must not open. */
static void aegisTests() {
  struct V {
    const char *key, *nonce, *ad, *msg, *ct, *tag;
  } v[] = {
      {"10010000000000000000000000000000", "10000200000000000000000000000000", "", "00000000000000000000000000000000", "c1c0e58bd913006feba00f4b3cc3594e", "abe0ece80c24868a226a35d16bdae37a"},
      {"10010000000000000000000000000000", "10000200000000000000000000000000", "", "", "", "c2b879a67def9d74e6c14f708bbcc9b4"},
      {"10010000000000000000000000000000", "10000200000000000000000000000000", "0001020304050607", "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
       "79d94593d8c2119d7e8fd9b8fc77845c5c077a05b2528b6ac54b563aed8efe84", "cc6f3372f6aa1bb82388d695c3962d9a"},
      {"10010000000000000000000000000000", "10000200000000000000000000000000", "0001020304050607", "000102030405060708090a0b0c0d", "79d94593d8c2119d7e8fd9b8fc77", "5c04b3dba849b2701effbe32c7f0fab7"},
      {"10010000000000000000000000000000", "10000200000000000000000000000000", "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f20212223242526272829",
       "101112131415161718191a1b1c1d1e1f202122232425262728292a2b2c2d2e2f3031323334353637", "b31052ad1cca4e291abcf2df3502e6bdb1bfd6db36798be3607b1f94d34478aa7ede7f7a990fec10",
       "7542a745733014f9474417b337399507"},
  };
  int n = 1;
  for (const V& t : v) {
    Bytes key = hex(t.key), nonce = hex(t.nonce), ad = hex(t.ad), msg = hex(t.msg), data = msg;
    uint8_t tag[16];
    crypto::aegisSeal(key.data(), nonce.data(), ad.data(), ad.size(), data.data(), data.size(), tag);
    bool sealed = hexOf(data) == t.ct && hexOf(tag, 16) == t.tag;
    bool opens = crypto::aegisOpen(key.data(), nonce.data(), ad.data(), ad.size(), data.data(), data.size(), tag) && data == msg;
    CHECK(sealed && opens, ("AEGIS-128L RFC 10032 test vector " + std::to_string(n++)).c_str());
  }
  Bytes k = hex("10010000000000000000000000000000"), nonce = hex("10000200000000000000000000000000"), ad = hex("0001020304050607"), ct = hex("79d94593d8c2119d7e8fd9b8fc77"),
        tag = hex("5c04b3dba849b2701effbe32c7f0fab7");
  auto opens = [&](const Bytes& key, const Bytes& non, const Bytes& a, Bytes c, const Bytes& t) { return crypto::aegisOpen(key.data(), non.data(), a.data(), a.size(), c.data(), c.size(), t.data()); };
  CHECK(!opens(nonce, k, ad, ct, tag) && !opens(k, nonce, ad, hex("79d94593d8c2119d7e8fd9b8fc78"), tag) && !opens(k, nonce, hex("0001020304050608"), ct, tag) &&
            !opens(k, nonce, ad, ct, hex("6c04b3dba849b2701effbe32c7f0fab8")) && opens(k, nonce, ad, ct, tag),
        "AEGIS-128L RFC 10032 test vectors 6-9: refused");
  // the class (a 12-byte iv: the nonce with four zero bytes after it): every length opens again, a change is refused
  Aegis128L a(k.data());
  bool all = true;
  for (size_t len : {0, 1, 15, 16, 17, 31, 32, 33, 63, 64, 65, 1200, 4103}) {
    uint8_t iv[12] = {1, 2, 3}, t[16];
    Bytes p = pattern(len, 31, 11), d = p, h = pattern(14, 7, 3);
    a.seal(iv, h.data(), h.size(), d.data(), len, t);
    all &= a.open(iv, h.data(), h.size(), d.data(), len, t) && d == p;
    if (len) {
      d[len / 2] ^= 1;
      all &= !a.open(iv, h.data(), h.size(), d.data(), len, t);
    }
  }
  CHECK(all, "AEGIS-128L: every length opens again, a changed byte is refused");
}

/** scrypt (the server's password hashes): RFC 7914's vectors, and more as OpenSSL makes them. */
static void scryptTests() {
  auto run = [](const char* pass, const char* salt, uint64_t N, uint32_t r, uint32_t p) {
    uint8_t out[64];
    bool ok = crypto::scrypt(reinterpret_cast<const uint8_t*>(pass), std::strlen(pass), reinterpret_cast<const uint8_t*>(salt), std::strlen(salt), N, r, p, out, 64);
    return ok ? hexOf(out, 64) : std::string("failed");
  };
  CHECK(run("", "", 16, 1, 1) == "77d6576238657b203b19ca42c18a0497f16b4844e3074ae8dfdffa3fede21442fcd0069ded0948f8326a753a0fc81f17e8d3e0fb2e0d3628cf35e20c38d18906",
        "scrypt RFC 7914, first");
  CHECK(run("password", "NaCl", 1024, 8, 16) == "fdbabe1c9d3472007856e7190d01e9fe7c6ad7cbc8237830e77376634b3731622eaf30d92e22a3886ff109279d9830dac727afb94a83ee6d8360cbdfa2cc0640",
        "scrypt RFC 7914, second");
  CHECK(run("pleaseletmein", "SodiumChloride", 16384, 8, 1) ==
            "7023bdcb3afd7348461c06cd81fd38ebfda8fbba904f8e3ea9b543f6545da1f2d5432955613f0fcf62d49705242a9af9e61e85dc0d651e40dfcf017b45575887",
        "scrypt RFC 7914, third (the server's own parameters)");
  Bytes all;
  for (unsigned i = 0; i < 12; i++) {
    Bytes pass = pattern(i * 5, 7, i), salt = pattern(16, 3, i * 11), out(32 + i);
    crypto::scrypt(pass.data(), pass.size(), salt.data(), salt.size(), uint64_t(1) << (1 + i % 7), 1 + i % 3, 1 + i % 2, out.data(), out.size());
    all.insert(all.end(), out.begin(), out.end());
  }
  CHECK(sha256Hex(all) == "13a400bbdba7eabfdbd185ad85ac21bee0815708c06aeaa36567847ac38574b5", "scrypt: 12 more (as OpenSSL)");
  uint8_t out[32];
  CHECK(!crypto::scrypt(nullptr, 0, nullptr, 0, 1000, 8, 1, out, 32), "scrypt refuses an N that is no power of two");
}

/** How fast: sealing 1200-byte packets (what direct mode sends) for a third of a second. */
// ECDSA P-256 verification (passkeys): RFC 6979 A.2.5's signatures, two from Node's OpenSSL, and each spoiled
static void p256Tests() {
  struct V { const char *x, *y, *hash, *r, *s; };
  const char* rfcX = "60fed4ba255a9d31c961eb74c6356d68c049b8923b61fa6ce669622e60f29fb6";
  const char* rfcY = "7903fe1008b8bc99a41ae9e95628bc64f2f1b20c2d7e9f5177a3c294d4462299";
  const V good[] = {
      // RFC 6979 A.2.5, SHA-256 of "sample" and of "test"
      {rfcX, rfcY, "af2bdbe1aa9b6ec1e2ade1d694f41fc71a831d0268e9891562113d8a62add1bf",
       "efd48b2aacb6a8fd1140dd9cd45e81d69d2c877b56aaf991c34d0ea84eaf3716", "f7cb1c942d657c41d436c7a1b6e29f65f3e900dbb9aff4064dc4ab2f843acda8"},
      {rfcX, rfcY, "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08",
       "f1abb023518351cd71d881567b1ea663ed3efcf6c5132b354f28d3b0b7d38367", "019f4113742a2b14bd25926b49c649155f267e60d3814b4c0cc84250e46f0083"},
      // the same signature with s replaced by n - s: ECDSA accepts both (WebAuthn does not ask for low s)
      {rfcX, rfcY, "af2bdbe1aa9b6ec1e2ade1d694f41fc71a831d0268e9891562113d8a62add1bf",
       "efd48b2aacb6a8fd1140dd9cd45e81d69d2c877b56aaf991c34d0ea84eaf3716", "0834e36ad29a83bf2bc9385e491d6099c8fdf9d1ed67aa7ea5f51f93782857a9"},
      // Node (OpenSSL), fresh keys
      {"d49270a79dea638c73d6ff32fcfe12cab2cfbc629d03ef392347b4969a8e44b2", "b63fd7d823bad61672d668cc4188e0d0534557a99a3cc972c687a2512f7621a7",
       "7a8323af545106ddc19be35b5661eeadc2d556b7ff9d62d980fad85343bccc0b",
       "bfe031707a9b858e33313f76180cf3526eecec1d6de789bf43ce950ede649303", "bd0641cd7bd3e572a361ac9d1d4106cc8cb14b8142ffcbcfeb85e160ff33d58c"},
      {"3985640d7c22fd54adc7932d966924d78942bfb6139800c475847395715ed0cc", "0de1670e992a3b6eebe5ec76a4ab190718b6636caaac5fb227104043f693ab19",
       "50d23ed007fd2b7141866b364f6c71e44730a7f53782e53e0cc1399fb1fc071d",
       "9d18369caa43bf8123000238947e7b616dd9a3a9fa270e16ab51b6328c510f95", "bb1f1b804998781df1a96010e308182c2ec8320dd8271601ac509dc119f385db"},
  };
  const char* n = "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551";
  const char* p = "ffffffff00000001000000000000000000000000ffffffffffffffffffffffff";
  int ok = 0, spoiled = 0;
  for (const V& v : good) {
    Bytes x = hex(v.x), y = hex(v.y), h = hex(v.hash), r = hex(v.r), s = hex(v.s);
    ok += p256Valid(x.data(), y.data()) && p256Verify(x.data(), y.data(), h.data(), r.data(), s.data());
    Bytes h2 = h, r2 = r, s2 = s, y2 = y;
    h2[31] ^= 1;
    r2[0] ^= 0x80;
    s2[17] ^= 4;
    y2[31] ^= 1;  // off the curve
    Bytes zero(32, 0), nb = hex(n), pb = hex(p);
    spoiled += !p256Verify(x.data(), y.data(), h2.data(), r.data(), s.data());
    spoiled += !p256Verify(x.data(), y.data(), h.data(), r2.data(), s.data());
    spoiled += !p256Verify(x.data(), y.data(), h.data(), r.data(), s2.data());
    spoiled += !p256Verify(x.data(), y.data(), h.data(), s.data(), r.data());  // r and s swapped
    spoiled += !p256Valid(x.data(), y2.data()) && !p256Verify(x.data(), y2.data(), h.data(), r.data(), s.data());
    spoiled += !p256Verify(x.data(), y.data(), h.data(), zero.data(), s.data());
    spoiled += !p256Verify(x.data(), y.data(), h.data(), r.data(), zero.data());
    spoiled += !p256Verify(x.data(), y.data(), h.data(), nb.data(), s.data());
    spoiled += !p256Verify(x.data(), y.data(), h.data(), r.data(), nb.data());
    spoiled += !p256Valid(pb.data(), y.data());  // a coordinate not below p
  }
  CHECK(ok == 5, "P-256: RFC 6979, high-s and OpenSSL signatures verify");
  CHECK(spoiled == 50, "P-256: a changed hash, r or s, swapped r/s, zero or n, or a key off the curve is refused");
  // the generator itself is on the curve, (0, 0) is not
  Bytes gx = hex("6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296"),
        gy = hex("4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5"), zero(32, 0);
  CHECK(p256Valid(gx.data(), gy.data()) && !p256Valid(zero.data(), zero.data()), "P-256: the generator is on the curve, (0, 0) is not");
}

static double speedOf(Aead& a) {
  uint8_t iv[12] = {0}, aad[14] = {0}, tag[16];
  Bytes packet(1200, 0x5a);
  size_t bytes = 0;
  auto start = std::chrono::steady_clock::now();
  double secs = 0;
  do {
    for (int i = 0; i < 64; i++) {
      iv[0]++;
      a.seal(iv, aad, sizeof aad, packet.data(), packet.size(), tag);
      bytes += packet.size();
    }
    secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  } while (secs < 0.33);
  return double(bytes) / secs / 1e6;
}
static void speed() {
  uint8_t key[32] = {7};
  AesGcm g(key);
  Aegis128L a(key);
  ChaCha20Poly1305 c(key);
  std::printf("     AES-128-GCM: %.0f MB/s on 1200-byte packets (%s)\n", speedOf(g), cryptoEngine());
  std::printf("     AEGIS-128L: %.0f MB/s on 1200-byte packets\n", speedOf(a));
  std::printf("     ChaCha20-Poly1305: %.0f MB/s on 1200-byte packets\n", speedOf(c));
}

int main(int argc, char** argv) {
  std::printf("     engine: %s\n", cryptoEngine());
  if (argc > 2 && std::strcmp(argv[1], "--expect") == 0) {
    bool hardware = std::strcmp(cryptoEngine(), "portable") != 0;
    bool want = std::strcmp(argv[2], "hardware") == 0;
    CHECK(hardware == want, want ? "the CPU's own AES instructions are in use" : "the portable code is in use");
  }
  hashes();
  macs();
  x25519();
  gcm();
  chachaTests();
  aegisTests();
  scryptTests();
  p256Tests();
  speed();
  std::printf(failures ? "%d FAILED\n" : "ALL PASS\n", failures);
  return failures ? 1 : 0;
}
