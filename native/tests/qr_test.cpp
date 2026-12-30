// Our QR codes (common/qr.h): the smallest version that holds the text, as the standard's table has it, and the fixed
// patterns in their places. (That a reader reads them: mac/qr_read_test.mm, with the Mac's own.)
#include <cstdio>
#include <string>

#include "qr.h"

using namespace ss;

static int failures = 0;
#define CHECK(x) ((x) ? void() : (std::printf("FAILED (line %d): %s\n", __LINE__, #x), void(failures++)))

int main() {
  // the bytes each version holds with correction M (ISO/IEC 18004, table 7)
  const int most[41] = {0,   14,  26,  42,  62,  84,  106, 122,  152,  180,  213,  251,  287,  331,  362,  412,  450,  504,  560,  624,  666,
                        711, 779, 857, 911, 997, 1059, 1125, 1190, 1264, 1370, 1452, 1538, 1628, 1722, 1809, 1911, 1989, 2099, 2213, 2331};
  for (int v = 1; v <= qr::kMostVersion; v++) {
    const auto full = qr::encode(std::string(size_t(most[v]), 'a'));
    CHECK(full && full->size == 17 + 4 * v);
    const auto next = qr::encode(std::string(size_t(most[v]) + 1, 'a'));
    CHECK(v == qr::kMostVersion ? !next : next && next->size == 17 + 4 * (v + 1));
  }
  const auto code = qr::encode("otpauth://totp/minta?secret=JBSWY3DPEHPK3PXP&issuer=Zeylu&digits=6&period=30");
  CHECK(code.has_value());
  if (!code) return 1;
  const int n = code->size;
  CHECK(code->modules.size() == size_t(n) * size_t(n));
  for (int i = 0; i < 7; i++) { // the three finders' upper edges, and the light beside them
    CHECK(code->dark(i, 0) && code->dark(n - 7 + i, 0) && code->dark(i, n - 7));
    CHECK(!code->dark(7, i) && !code->dark(n - 8, i) && !code->dark(i, 7));
  }
  for (int i = 8; i < n - 8; i++) CHECK(code->dark(i, 6) == (i % 2 == 0) && code->dark(6, i) == (i % 2 == 0));
  CHECK(code->dark(8, n - 8));
  CHECK(qr::encode("")->size == 21);
  if (!failures) std::printf("qr codes: 40 versions ok\n");
  return failures ? 1 : 0;
}
