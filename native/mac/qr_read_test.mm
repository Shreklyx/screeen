// Our QR codes (common/qr.h: the Windows app's) read back by the Mac's own reader: every version, full and with one byte less,
// and what an authenticator gets.
#import <CoreImage/CoreImage.h>
#import <Foundation/Foundation.h>

#include <cstdio>
#include <string>
#include <vector>

#include "../common/qr.h"

using namespace ss;

/** Drawn as large as a camera would see it, with the white edge; what the reader finds in it. */
static std::string readBack(const qr::Code& code) {
  const int dot = code.size > 120 ? 6 : 8, n = (code.size + 8) * dot;
  std::vector<uint8_t> grey(size_t(n) * size_t(n), 255);
  for (int y = 0; y < code.size * dot; y++)
    for (int x = 0; x < code.size * dot; x++)
      if (code.dark(x / dot, y / dot)) grey[size_t(y + 4 * dot) * size_t(n) + size_t(x + 4 * dot)] = 0;
  CGColorSpaceRef space = CGColorSpaceCreateDeviceGray();
  CGContextRef ctx = CGBitmapContextCreate(grey.data(), size_t(n), size_t(n), 8, size_t(n), space, CGBitmapInfo(kCGImageAlphaNone));
  CGImageRef image = CGBitmapContextCreateImage(ctx);
  CIDetector* reader = [CIDetector detectorOfType:CIDetectorTypeQRCode context:nil options:@{CIDetectorAccuracy : CIDetectorAccuracyHigh}];
  std::string out;
  for (CIFeature* f in [reader featuresInImage:[CIImage imageWithCGImage:image]])
    if ([f isKindOfClass:CIQRCodeFeature.class] && ((CIQRCodeFeature*)f).messageString) out = ((CIQRCodeFeature*)f).messageString.UTF8String;
  CGImageRelease(image);
  CGContextRelease(ctx);
  CGColorSpaceRelease(space);
  return out;
}

int main() {
  @autoreleasepool {
    int failures = 0, read = 0;
    std::vector<std::string> texts = {"a", "Árvíztűrő tükörfúrógép",
                                      "otpauth://totp/Zeylu:minta?secret=JBSWY3DPEHPK3PXPJBSWY3DPEHPK3PXP&issuer=Zeylu&digits=6&period=30"};
    for (int v = 1; v <= qr::kMostVersion; v++) {
      const int most = qr::detail::dataBytesOf(v) - (v < 10 ? 2 : 3);
      for (int less : {0, 1}) {
        std::string t;
        for (int i = 0; i < most - less; i++) t += char('0' + (i * 7 + i / 11 + v) % 75);
        texts.push_back(t);
      }
    }
    for (const std::string& t : texts) {
      @autoreleasepool {
        const auto code = qr::encode(t);
        if (code && readBack(*code) == t) {
          read++;
          continue;
        }
        failures++;
        std::printf("FAILED: %zu bytes (%d modules a side) not read back\n", t.size(), code ? code->size : 0);
      }
    }
    if (!failures) std::printf("qr codes: %d read back by the Mac's own reader\n", read);
    return failures ? 1 : 0;
  }
}
