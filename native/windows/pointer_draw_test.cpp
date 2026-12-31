// The shared computer's pointer as the GPU puts it into the picture (gpu.h), against the plain calculation of
// common/pointer.h: on black, white, a dark page and a colour, for each kind of shape Windows gives. On Windows' own
// software renderer (WARP), so that it needs no graphics card; nothing is captured and no window is opened.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "gpu.h"
#include "pointer.h"

using namespace ss;

static int checks = 0, failures = 0;
static void check(bool ok, const char* what) {
  ++checks;
  if (ok) return;
  ++failures;
  std::printf("FAIL  %s\n", what);
}

struct Gpu {
  ComPtr<ID3D11Device> dev;
  ComPtr<ID3D11DeviceContext> ctx;
  QuadPainter painter;

  bool open() {
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)) && painter.init(dev.Get());
  }

  ComPtr<ID3D11ShaderResourceView> layer(const std::vector<uint32_t>& px, int w, int h) {
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11Texture2D> tex = makeTexture(dev.Get(), UINT(w), UINT(h), DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_SHADER_RESOURCE);
    if (!tex) return srv;
    ctx->UpdateSubresource(tex.Get(), 0, nullptr, px.data(), UINT(w) * 4, 0);
    dev->CreateShaderResourceView(tex.Get(), nullptr, &srv);
    return srv;
  }

  /** The pointer at (x, y) on a screen of one colour: what the picture is then (B, G, R, A in memory). Empty: it failed. */
  std::vector<uint32_t> screen(const pointer::Shape& s, int x, int y, int w, int h, uint32_t colour) {
    ComPtr<ID3D11Texture2D> target = makeTexture(dev.Get(), UINT(w), UINT(h), DXGI_FORMAT_B8G8R8A8_UNORM, D3D11_BIND_RENDER_TARGET);
    ComPtr<ID3D11RenderTargetView> rtv;
    if (!target || FAILED(dev->CreateRenderTargetView(target.Get(), nullptr, &rtv))) return {};
    const std::vector<uint32_t> ground(size_t(w) * size_t(h), colour);
    ctx->UpdateSubresource(target.Get(), 0, nullptr, ground.data(), UINT(w) * 4, 0);
    ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
    const D3D11_VIEWPORT view = {0, 0, float(w), float(h), 0, 1};
    ctx->RSSetViewports(1, &view);
    const float at[4] = {float(x) / w, float(y) / h, float(x + s.width) / w, float(y + s.height) / h};
    if (!s.over.empty()) painter.draw(ctx.Get(), layer(s.over, s.width, s.height).Get(), at, QuadPainter::How::Over);
    if (!s.turned.empty()) painter.draw(ctx.Get(), layer(s.turned, s.width, s.height).Get(), at, QuadPainter::How::Turn);
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
    D3D11_TEXTURE2D_DESC td;
    target->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> copy;
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(dev->CreateTexture2D(&td, nullptr, &copy))) return {};
    ctx->CopyResource(copy.Get(), target.Get());
    if (FAILED(ctx->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &m))) return {};
    std::vector<uint32_t> out(size_t(w) * size_t(h));
    for (int row = 0; row < h; row++) std::memcpy(&out[size_t(row) * size_t(w)], static_cast<const uint8_t*>(m.pData) + size_t(row) * m.RowPitch, size_t(w) * 4);
    ctx->Unmap(copy.Get(), 0);
    return out;
  }
};

int main() {
  Gpu gpu;
  if (!gpu.open()) {
    std::printf("the software renderer could not be opened\n");
    return 1;
  }
  // a text cursor (it only turns the screen round), an arrow of one bit, a coloured one with a soft edge, a masked one
  const uint8_t beam[] = {0x1F, 0xFF, 0xBF, 0xFF, 0x1F, 0xFF, /* xor */ 0xE0, 0, 0x40, 0, 0xE0, 0};
  const uint8_t arrow[] = {0x7F, 0xFF, 0x3F, 0xFF, 0x1F, 0xFF, /* xor */ 0, 0, 0, 0, 0x40, 0x01};
  const uint32_t soft[] = {0xFF000000, 0xFFFFFFFF, 0x80102030, 0x00000000, 0x40FFFFFF, 0xC0FF8000};
  const uint32_t masked[] = {0x00FF0000, 0xFFFFFFFF, 0xFF000000, 0x00000000, 0xFF00FF00, 0x00FFFFFF};
  struct { const char* name; pointer::Kind kind; uint32_t w, h, pitch; const void* data; size_t size; } shapes[] = {
      {"a text cursor", pointer::Kind::Mono, 16, 6, 2, beam, sizeof beam},
      {"an arrow of one bit", pointer::Kind::Mono, 16, 6, 2, arrow, sizeof arrow},
      {"a coloured arrow", pointer::Kind::Color, 3, 2, 12, soft, sizeof soft},
      {"a masked one", pointer::Kind::Masked, 3, 2, 12, masked, sizeof masked},
  };
  constexpr int kW = 40, kH = 20, kX = 5, kY = 7;
  for (const auto& one : shapes) {
    pointer::Shape s;
    if (!pointer::shapeFrom(one.kind, one.w, one.h, one.pitch, static_cast<const uint8_t*>(one.data), one.size, s)) {
      check(false, one.name);
      continue;
    }
    for (uint32_t ground : {0xFF000000u, 0xFFFFFFFFu, 0xFF1E1E1Eu, 0xFF0078D7u}) {
      const std::vector<uint32_t> got = gpu.screen(s, kX, kY, kW, kH, ground);
      int off = got.empty() ? 1 : 0;
      for (int y = 0; y < kH && !got.empty(); y++) {
        for (int x = 0; x < kW; x++) {
          const bool in = x >= kX && x < kX + s.width && y >= kY && y < kY + s.height;
          const size_t at = in ? size_t(y - kY) * size_t(s.width) + size_t(x - kX) : 0;
          for (int c = 0; c < 4; c++) {
            const double there = ((ground >> (8 * c)) & 0xFF) / 255.0;
            double want = there;
            if (in && c < 3) { // (the picture's own alpha stays)
              if (!s.over.empty()) want = pointer::laid(want, ((s.over[at] >> (8 * c)) & 0xFF) / 255.0, (s.over[at] >> 24) / 255.0);
              if (!s.turned.empty()) want = pointer::turnedRound(want, ((s.turned[at] >> (8 * c)) & 0xFF) / 255.0);
            }
            if (std::abs(double((got[size_t(y) * kW + size_t(x)] >> (8 * c)) & 0xFF) - want * 255) > 2) ++off; // (a renderer may round twice)
          }
        }
      }
      char what[96];
      std::snprintf(what, sizeof what, "%s on #%06x: %d values off", one.name, unsigned(ground & 0xFFFFFF), off);
      check(!off, what);
    }
  }
  std::printf("the pointer in the picture: %d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
