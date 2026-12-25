// mf2_nx (2026-12-13): DXT5 (BC3) blocks decoded and encoded, and pictures drawn into a DXT5 texture in guest memory
// (cpu/mf2_switch_buttons.cpp: the Switch's buttons over the game's GUI atlas). Header-only, no other dependency (the
// test in tools/native_tests/dxt5_draw_test.cpp includes it as it is).
//
// A block (16 bytes, little-endian): the alpha endpoints a0 a1, 48 bits of 3-bit alpha indices, the colour endpoints
// c0 c1 (RGB565), 32 bits of 2-bit colour indices; the colour is always in its 4-colour mode (BC3). In the Xbox 360's
// memory the block's 16-bit words are big-endian, and a tiled texture's blocks are in the 360's tiled order.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>

namespace mf2::dxt5 {

// The 360's tiled order (in blocks; 'lb' = log2 of the block's bytes), as cpu/mf2_images.cpp.
inline uint32_t TiledOffset(uint32_t x, uint32_t y, uint32_t width, uint32_t lb) {
  const uint32_t aw = (width + 31) & ~31u;
  const uint32_t macro = ((x >> 5) + (y >> 5) * (aw >> 5)) << (lb + 7);
  const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << lb;
  const uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4);
  return (((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
          (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> lb;
}

inline void Rgb565(uint32_t c, int out[3]) {
  out[0] = int(((c >> 11) & 31) * 255 / 31);
  out[1] = int(((c >> 5) & 63) * 255 / 63);
  out[2] = int((c & 31) * 255 / 31);
}

inline uint32_t To565(const float c[3]) {
  auto q = [](float v, int m) { return uint32_t(std::clamp(int(std::lround(v / 255.0f * float(m))), 0, m)); };
  return q(c[0], 31) << 11 | q(c[1], 63) << 5 | q(c[2], 31);
}

// The alpha palette of a0 a1 (eight levels when a0 > a1; else six, 0 and 255).
inline void AlphaPalette(int a0, int a1, int pal[8]) {
  pal[0] = a0;
  pal[1] = a1;
  if (a0 > a1) {
    for (int k = 1; k < 7; ++k)
      pal[k + 1] = ((7 - k) * a0 + k * a1) / 7;
  } else {
    for (int k = 1; k < 5; ++k)
      pal[k + 1] = ((5 - k) * a0 + k * a1) / 5;
    pal[6] = 0;
    pal[7] = 255;
  }
}

inline void ColourPalette(uint32_t c0, uint32_t c1, int pal[4][3]) {
  Rgb565(c0, pal[0]);
  Rgb565(c1, pal[1]);
  for (int k = 0; k < 3; ++k) {
    pal[2][k] = (2 * pal[0][k] + pal[1][k]) / 3;
    pal[3][k] = (pal[0][k] + 2 * pal[1][k]) / 3;
  }
}

// 16 pixels, RGBA, row by row.
inline void DecodeBlock(const uint8_t b[16], uint8_t px[16][4]) {
  int apal[8];
  AlphaPalette(b[0], b[1], apal);
  uint64_t abits = 0;
  for (int k = 0; k < 6; ++k)
    abits |= uint64_t(b[2 + k]) << (8 * k);
  int cpal[4][3];
  ColourPalette(uint32_t(b[8] | b[9] << 8), uint32_t(b[10] | b[11] << 8), cpal);
  const uint32_t cbits = uint32_t(b[12]) | uint32_t(b[13]) << 8 | uint32_t(b[14]) << 16 | uint32_t(b[15]) << 24;
  for (int i = 0; i < 16; ++i) {
    const int *c = cpal[(cbits >> (2 * i)) & 3];
    px[i][0] = uint8_t(c[0]);
    px[i][1] = uint8_t(c[1]);
    px[i][2] = uint8_t(c[2]);
    px[i][3] = uint8_t(apal[(abits >> (3 * i)) & 7]);
  }
}

inline int EncodeAlphaWith(const uint8_t px[16][4], int a0, int a1, uint8_t out[8]) {
  int pal[8];
  AlphaPalette(a0, a1, pal);
  uint64_t bits = 0;
  int err = 0;
  for (int i = 0; i < 16; ++i) {
    int best = 0;
    for (int k = 1; k < 8; ++k)
      if (std::abs(pal[k] - px[i][3]) < std::abs(pal[best] - px[i][3]))
        best = k;
    err += (pal[best] - px[i][3]) * (pal[best] - px[i][3]);
    bits |= uint64_t(best) << (3 * i);
  }
  out[0] = uint8_t(a0);
  out[1] = uint8_t(a1);
  for (int k = 0; k < 6; ++k)
    out[2 + k] = uint8_t(bits >> (8 * k));
  return err;
}

// The alpha half: eight levels between the extremes, or six between the extremes of what is not 0 or 255 (with 0 and
// 255 exact), whichever is closer.
inline void EncodeAlpha(const uint8_t px[16][4], uint8_t out[8]) {
  int lo = 255, hi = 0, mlo = 255, mhi = 0;
  for (int i = 0; i < 16; ++i) {
    const int a = px[i][3];
    lo = std::min(lo, a);
    hi = std::max(hi, a);
    if (a != 0 && a != 255) {
      mlo = std::min(mlo, a);
      mhi = std::max(mhi, a);
    }
  }
  if (hi == lo) {
    EncodeAlphaWith(px, hi, lo, out);
    return;
  }
  uint8_t eight[8], six[8];
  const int e8 = EncodeAlphaWith(px, hi, lo, eight);
  const int e6 = mlo <= mhi ? EncodeAlphaWith(px, mlo, mhi, six) : EncodeAlphaWith(px, 0, 255, six);
  std::memcpy(out, e6 < e8 ? six : eight, 8);
}

// The colour half: the endpoints along the principal axis of the pixels' colours weighted by their alpha (the
// transparent ones do not count), refined by least squares; every pixel takes the nearest of the four colours (the
// transparent ones by their own colour, which filtering at the edges blends in).
inline void EncodeColour(const uint8_t px[16][4], uint8_t out[8]) {
  float w[16], sum = 0;
  for (int i = 0; i < 16; ++i)
    sum += (w[i] = float(px[i][3]) / 255.0f);
  if (sum < 1e-3f) {
    for (float &v : w)
      v = 1.0f;
    sum = 16.0f;
  }
  float mean[3] = {0, 0, 0};
  for (int i = 0; i < 16; ++i)
    for (int k = 0; k < 3; ++k)
      mean[k] += w[i] * float(px[i][k]);
  for (float &m : mean)
    m /= sum;
  float cov[6] = {0, 0, 0, 0, 0, 0};
  for (int i = 0; i < 16; ++i) {
    const float d[3] = {float(px[i][0]) - mean[0], float(px[i][1]) - mean[1], float(px[i][2]) - mean[2]};
    cov[0] += w[i] * d[0] * d[0];
    cov[1] += w[i] * d[0] * d[1];
    cov[2] += w[i] * d[0] * d[2];
    cov[3] += w[i] * d[1] * d[1];
    cov[4] += w[i] * d[1] * d[2];
    cov[5] += w[i] * d[2] * d[2];
  }
  float axis[3] = {0.577f, 0.577f, 0.577f};
  for (int it = 0; it < 8; ++it) {
    const float v[3] = {cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2],
                        cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2],
                        cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2]};
    const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len < 1e-6f)
      break;
    for (int k = 0; k < 3; ++k)
      axis[k] = v[k] / len;
  }
  float lo = 1e30f, hi = -1e30f;
  for (int i = 0; i < 16; ++i) {
    if (w[i] <= 0)
      continue;
    const float t = (float(px[i][0]) - mean[0]) * axis[0] + (float(px[i][1]) - mean[1]) * axis[1] +
                    (float(px[i][2]) - mean[2]) * axis[2];
    lo = std::min(lo, t);
    hi = std::max(hi, t);
  }
  float e0[3], e1[3];
  for (int k = 0; k < 3; ++k) {
    e0[k] = std::clamp(mean[k] + axis[k] * hi, 0.0f, 255.0f);
    e1[k] = std::clamp(mean[k] + axis[k] * lo, 0.0f, 255.0f);
  }
  static constexpr float kWeight0[4] = {1.0f, 0.0f, 2.0f / 3, 1.0f / 3};  // of c0 in each colour
  uint32_t c0 = 0, c1 = 0, bits = 0;
  for (int pass = 0; pass < 2; ++pass) {
    c0 = To565(e0);
    c1 = To565(e1);
    if (c0 < c1)
      std::swap(c0, c1);
    int pal[4][3];
    ColourPalette(c0, c1, pal);
    bits = 0;
    float a = 0, b = 0, c = 0, x0[3] = {0, 0, 0}, x1[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i) {
      int best = 0, bd = 1 << 30;
      for (int j = 0; j < (c0 == c1 ? 1 : 4); ++j) {
        const int d = (px[i][0] - pal[j][0]) * (px[i][0] - pal[j][0]) + (px[i][1] - pal[j][1]) * (px[i][1] - pal[j][1]) +
                      (px[i][2] - pal[j][2]) * (px[i][2] - pal[j][2]);
        if (d < bd) {
          bd = d;
          best = j;
        }
      }
      bits |= uint32_t(best) << (2 * i);
      const float f = kWeight0[best];
      a += w[i] * f * f;
      b += w[i] * f * (1 - f);
      c += w[i] * (1 - f) * (1 - f);
      for (int k = 0; k < 3; ++k) {
        x0[k] += w[i] * f * float(px[i][k]);
        x1[k] += w[i] * (1 - f) * float(px[i][k]);
      }
    }
    if (pass == 1)
      break;
    // Least squares: the endpoints that fit these indices best (by the pixels' alpha).
    const float det = a * c - b * b;
    if (std::fabs(det) < 1e-4f)
      break;
    for (int k = 0; k < 3; ++k) {
      e0[k] = std::clamp((c * x0[k] - b * x1[k]) / det, 0.0f, 255.0f);
      e1[k] = std::clamp((a * x1[k] - b * x0[k]) / det, 0.0f, 255.0f);
    }
  }
  out[0] = uint8_t(c0);
  out[1] = uint8_t(c0 >> 8);
  out[2] = uint8_t(c1);
  out[3] = uint8_t(c1 >> 8);
  for (int k = 0; k < 4; ++k)
    out[4 + k] = uint8_t(bits >> (8 * k));
}

inline void EncodeBlock(const uint8_t px[16][4], uint8_t b[16]) {
  EncodeAlpha(px, b);
  EncodeColour(px, b + 8);
}

// A DXT5 texture's level in guest memory: its size in blocks, rows of 'pitch_blocks' blocks or the 360's tiling, and
// its 16-bit words big-endian (the 360's) or little-endian.
struct GuestSurface {
  uint8_t *data;
  uint32_t blocks_wide, blocks_high, pitch_blocks;
  bool tiled;
  bool be_words = true;
  uint8_t *Block(uint32_t bx, uint32_t by) const {
    return data + size_t(tiled ? TiledOffset(bx, by, blocks_wide, 4) : by * pitch_blocks + bx) * 16;
  }
};

// A picture's rectangle (src_x, src_y, w, h in 'src', RGBA rows of 'src_stride' pixels) over the texture at x, y: its
// pixels replace the texture's, alpha included.
struct Rect {
  uint32_t x, y, w, h, src_x, src_y;
};

// Every rectangle drawn: each block they touch decoded once (its pixels outside them kept), drawn, encoded once.
// Returns the blocks written.
inline size_t DrawRects(const GuestSurface &s, const Rect *rects, size_t count, const uint8_t *src, uint32_t src_stride) {
  struct Px {
    uint8_t p[16][4];
  };
  std::map<uint32_t, Px> blocks;  // by * blocks_wide + bx
  for (size_t r = 0; r < count; ++r) {
    const Rect &q = rects[r];
    if (!q.w || !q.h || q.x + q.w > s.blocks_wide * 4 || q.y + q.h > s.blocks_high * 4)
      continue;
    for (uint32_t by = q.y / 4; by <= (q.y + q.h - 1) / 4; ++by)
      for (uint32_t bx = q.x / 4; bx <= (q.x + q.w - 1) / 4; ++bx) {
        const uint32_t key = by * s.blocks_wide + bx;
        auto it = blocks.find(key);
        if (it == blocks.end()) {
          uint8_t le[16];
          const uint8_t *g = s.Block(bx, by);
          for (int k = 0; k < 16; ++k)
            le[k] = g[s.be_words ? k ^ 1 : k];
          it = blocks.emplace(key, Px{}).first;
          DecodeBlock(le, it->second.p);
        }
        for (int i = 0; i < 16; ++i) {
          const uint32_t x = bx * 4 + uint32_t(i & 3), y = by * 4 + uint32_t(i >> 2);
          if (x < q.x || y < q.y || x >= q.x + q.w || y >= q.y + q.h)
            continue;
          std::memcpy(it->second.p[i], src + (size_t(q.src_y + (y - q.y)) * src_stride + q.src_x + (x - q.x)) * 4, 4);
        }
      }
  }
  for (const auto &[key, px] : blocks) {
    uint8_t le[16];
    EncodeBlock(px.p, le);
    uint8_t *g = s.Block(key % s.blocks_wide, key / s.blocks_wide);
    for (int k = 0; k < 16; ++k)
      g[s.be_words ? k ^ 1 : k] = le[k];
  }
  return blocks.size();
}

}  // namespace mf2::dxt5
