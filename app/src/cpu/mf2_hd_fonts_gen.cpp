// mf2_nx (2026-12-18, mf2_hd_fonts; the user: "generate atlases at boot from ttf files", "For serif font we will use EB
// Garamond Regular, for the other one we will use Oswald Regular", "I want proportions to be remained according to ttf
// files, i don't want glyphs fitted into existing positions"): the font atlas made from two TrueType fonts.
//
// Each font is drawn at the size whose capitals are as tall as the game's at that size (its 'H': the game's
// condensed 24 has 16-pixel capitals, Oswald's are 0.81 of its em, so Oswald at a 19.75-pixel em; the lines' heights
// then come out the game's too: Oswald's ascender at that em 23.6 pixels, the game's 24), each glyph with its own
// shape, width, advance and bearings from the font (stb_truetype), rasterized at up to 4 times that size. The glyphs
// are packed in rows into a 4096 x 4096 atlas (8 pixels apart, at multiples of 4: no DXT1 block holds two glyphs),
// its 2048 and 1024 levels box-filtered, each encoded to DXT1 in green alone as the game's atlas (a block's darkest
// and lightest as its ends).
#include "cpu/mf2_hd_fonts_gen.h"

#define STB_TRUETYPE_STATIC  // a private copy: renut_engine/gpu/nx_shaders has its own
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "renut_engine/gpu/nx_shaders/stb_truetype.h"
#pragma GCC diagnostic pop

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>

namespace mf2::hd_fonts::gen {
namespace {

constexpr uint32_t kSize = Atlas::kSize;
constexpr uint32_t kPad = 8;          // atlas pixels between glyphs (2 at the 1024 level)
constexpr int kMaxScale = 4;          // atlas pixels per pixel of a glyph's size (whole: the boxes' edges on atlas pixels)
constexpr float kMaxEmPixels = 192;   // no glyph rasterized at an em larger than this
constexpr float kOvershootEm = 0.05f; // below the baseline by no more than this of the em: an overshoot, not a descender
constexpr int kSolid = 64, kSolidInset = 4;  // the solid block and how far inside it its corners are taken

struct Placed {
  uint32_t index;    // into in / out
  int w, h;          // the bitmap (atlas pixels)
  int box_w, box_h;  // its box: whole pixels of the glyph's size times the scale
  int ox, oy;        // the bitmap's place in its box
  uint32_t ax = 0, ay = 0;
  std::vector<uint8_t> bitmap;
};

double Ms(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

// A coverage as a 5:6:5 colour in green alone, as the game's atlas has it (red and blue 0 throughout: the user saw the
// first, grey, atlas white where the game's is green).
uint16_t Green565(int v, int *decoded) {
  const int g = std::clamp((v * 63 + 127) / 255, 0, 63);
  *decoded = g * 255 / 63;
  return uint16_t(g << 5);
}

// A level (coverage bytes, size x size) as DXT1 blocks in rows, in green.
void EncodeDxt1(const uint8_t *grey, uint32_t size, std::vector<uint8_t> &out) {
  const uint32_t bw = size / 4;
  out.assign(size_t(bw) * bw * 8, 0);
  for (uint32_t by = 0; by < bw; ++by)
    for (uint32_t bx = 0; bx < bw; ++bx) {
      int v[16], mn = 255, mx = 0;
      for (int k = 0; k < 16; ++k) {
        v[k] = grey[size_t(by * 4 + k / 4) * size + bx * 4 + k % 4];
        mn = std::min(mn, v[k]);
        mx = std::max(mx, v[k]);
      }
      int d0, d1;
      uint16_t c0 = Green565(mx, &d0), c1 = Green565(mn, &d1);
      uint32_t idx = 0;
      if (c0 != c1) {  // c0 > c1: four levels
        const int p[4] = {d0, d1, (2 * d0 + d1) / 3, (d0 + 2 * d1) / 3};
        for (int k = 0; k < 16; ++k) {
          int best = 0, bd = 1 << 30;
          for (int i = 0; i < 4; ++i) {
            const int d = std::abs(v[k] - p[i]);
            if (d < bd) bd = d, best = i;
          }
          idx |= uint32_t(best) << (2 * k);
        }
      }
      uint8_t *b = out.data() + (size_t(by) * bw + bx) * 8;
      b[0] = uint8_t(c0), b[1] = uint8_t(c0 >> 8), b[2] = uint8_t(c1), b[3] = uint8_t(c1 >> 8);
      for (int i = 0; i < 4; ++i)
        b[4 + i] = uint8_t(idx >> (8 * i));
    }
}

}  // namespace

bool Generate(const std::vector<GlyphIn> &in, const std::vector<uint8_t> *fonts[2], std::vector<GlyphOut> &out,
              Atlas &atlas, Stats &stats, std::string *why) {
  const auto t0 = std::chrono::steady_clock::now();
  stbtt_fontinfo info[2];
  float cap_ratio[2], asc_ratio[2], desc_ratio[2];
  for (int f = 0; f < 2; ++f) {
    const std::vector<uint8_t> &d = *fonts[f];
    const int offset = d.empty() ? -1 : stbtt_GetFontOffsetForIndex(d.data(), 0);
    if (offset < 0 || !stbtt_InitFont(&info[f], d.data(), offset)) {
      *why = f == 0 ? "the condensed font is not a TrueType font" : "the serif font is not a TrueType font";
      return false;
    }
    const float upem = 1.0f / stbtt_ScaleForMappingEmToPixels(&info[f], 1.0f);
    int x0, y0, x1, y1, asc, desc, gap;
    if (!stbtt_GetCodepointBox(&info[f], 'H', &x0, &y0, &x1, &y1) || y1 <= 0) {
      *why = "a font without an 'H'";
      return false;
    }
    stbtt_GetFontVMetrics(&info[f], &asc, &desc, &gap);
    cap_ratio[f] = float(y1) / upem;
    asc_ratio[f] = float(asc) / upem;
    desc_ratio[f] = float(desc) / upem;
  }
  // The capitals' height (pixels) of each font and size in the game's table, from its 'H'.
  std::map<uint32_t, float> cap;  // font << 16 | size
  for (const GlyphIn &g : in)
    if (g.code == 'H')
      cap[uint32_t(g.font) << 16 | g.size] = g.height * 32.0f;
  // The same glyph (font, size, character) put in the table more than once (the console's font holds 4580 entries,
  // twice the Polish text_default's 2242): made once, every copy given its box.
  std::vector<uint32_t> first(in.size());
  {
    std::map<uint64_t, uint32_t> seen;
    for (uint32_t i = 0; i < in.size(); ++i)
      first[i] = seen.emplace(uint64_t(in[i].font) << 48 | uint64_t(in[i].size) << 32 | in[i].code, i).first->second;
  }
  out.assign(in.size(), GlyphOut());
  uint32_t solid_at[2] = {};
  std::vector<Placed> placed;
  placed.reserve(in.size());
  stats = Stats();
  for (int scale = kMaxScale;; --scale) {
    if (scale < 1) {
      *why = "the glyphs do not fit a 4096 x 4096 atlas";
      return false;
    }
    placed.clear();
    stats.missing = 0;
    uint64_t area = 0;
    for (uint32_t i = 0; i < in.size(); ++i) {
      const GlyphIn &g = in[i];
      GlyphOut &o = out[i];
      o = GlyphOut();
      if ((g.font != 1 && g.font != 2) || !g.size || first[i] != i)
        continue;
      const int f = g.font - 1;
      const auto c = cap.find(uint32_t(g.font) << 16 | g.size);
      // Without an 'H' in the table, the game's own ratios: capitals 0.667 (condensed) or 0.6 (serif) of its size.
      const float cap_px = c != cap.end() ? c->second : g.size * (g.font == 1 ? 0.667f : 0.6f);
      const float em = cap_px / cap_ratio[f];  // pixels at the glyph's size
      const int k = std::max(1, std::min(scale, int(kMaxEmPixels / em)));
      const float s1 = stbtt_ScaleForMappingEmToPixels(&info[f], em), sk = s1 * float(k);
      const int glyph = stbtt_FindGlyphIndex(&info[f], int(g.code));
      if (!glyph && g.code != ' ') {
        ++stats.missing;
        continue;
      }
      int advance, lsb;
      stbtt_GetGlyphHMetrics(&info[f], glyph, &advance, &lsb);
      o.ok = true;
      // Whole pixels too (the user: "KONTYNUUJ" and "ANULUJ" "less sharp than before": with fractional advances each
      // glyph after the first lands between pixels and is filtered across two).
      o.advance = std::round(advance * s1) / 32.0f;
      o.ascender = asc_ratio[f] * em / 32.0f;
      o.descender = desc_ratio[f] * em / 32.0f;
      // A round bottom's overshoot below the baseline (Oswald's o / e / a / u / b / t: 8 of 1000 units) drawn up on the
      // baseline instead, as the game's own table has it (its o, e and n all 11 pixels tall from 11 above the baseline:
      // only a descender reaches below it). The game puts a glyph's box on whole screen pixels and stretches the
      // texture over it, so a box reaching a pixel below the baseline had its baseline land elsewhere than its
      // neighbours' (the user: "Cutscene texts still seem to be not properly aligned to floor", and the skip dialog's
      // text; the album's shot of 12:44, measured: the flat letters' bottoms within 0.1 pixel of each other, the round
      // ones' half a pixel above them, b's half a pixel below). A descender keeps its box below the baseline.
      float shift_y = 0.0f;
      int gx0, gy0, gx1, gy1;
      if (stbtt_GetGlyphBox(&info[f], glyph, &gx0, &gy0, &gx1, &gy1) && gy0 < 0 &&
          float(-gy0) * s1 <= kOvershootEm * em)
        shift_y = float(gy0) * sk - 0.001f;  // the bitmap's rows down from the baseline: its lowest point to 0
      int x0, y0, x1, y1;
      stbtt_GetGlyphBitmapBoxSubpixel(&info[f], glyph, sk, sk, 0.0f, shift_y, &x0, &y0, &x1, &y1);
      // Its box in whole pixels of its size, as the game's table has them (the user: "glyphs are not aligned to the
      // floor properly": with fractional bearings each glyph lands on its own rounding), the bitmap in it where the
      // glyph's outline falls: left and top the whole pixels at or beyond its edges.
      const int left = int(std::floor(float(x0) / float(k))), right = int(std::ceil(float(x1) / float(k)));
      const int top = int(std::ceil(float(-y0) / float(k))), bottom = int(std::ceil(float(y1) / float(k)));
      Placed p{i, x1 - x0, y1 - y0, 0, 0, 0, 0};
      if (p.w > 0 && p.h > 0) {
        p.box_w = (right - left) * k;
        p.box_h = (top + bottom) * k;
        p.ox = x0 - left * k;
        p.oy = y0 + top * k;
        p.bitmap.assign(size_t(p.w) * p.h, 0);
        stbtt_MakeGlyphBitmapSubpixel(&info[f], p.bitmap.data(), p.w, p.h, p.w, sk, sk, 0.0f, shift_y, glyph);
        area += uint64_t((p.box_w + kPad + 3) & ~3u) * ((p.box_h + kPad + 3) & ~3u);
        o.width = float(right - left) / 32.0f;
        o.height = float(top + bottom) / 32.0f;
        o.bearing_x = float(left) / 32.0f;
        o.bearing_y = float(top) / 32.0f;
      }
      placed.push_back(std::move(p));
    }
    if (area > uint64_t(kSize) * kSize)
      continue;  // a smaller scale
    // Rows, the tallest glyphs first.
    std::vector<Placed *> order;
    for (Placed &p : placed)
      if (!p.bitmap.empty())
        order.push_back(&p);
    // The solid block: 64 x 64 (16 x 16 at the 1024 level, as the game's).
    Placed solid{UINT32_MAX, 0, 0, kSolid, kSolid, 0, 0};
    order.push_back(&solid);
    std::sort(order.begin(), order.end(), [](const Placed *a, const Placed *b) { return a->box_h > b->box_h; });
    uint32_t x = kPad, y = kPad, row_h = 0;
    bool fits = true;
    for (Placed *p : order) {
      const uint32_t w = (p->box_w + kPad + 3) & ~3u, h = (p->box_h + kPad + 3) & ~3u;
      if (x + w > kSize) {
        x = kPad;
        y += row_h;
        row_h = 0;
      }
      if (y + h > kSize) {
        fits = false;
        break;
      }
      p->ax = x, p->ay = y;
      x += w;
      row_h = std::max(row_h, h);
    }
    if (!fits)
      continue;
    stats.scale = float(scale);
    stats.used_rows = y + row_h;
    solid_at[0] = solid.ax, solid_at[1] = solid.ay;
    break;
  }
  stats.ms_raster = Ms(t0);
  const auto t1 = std::chrono::steady_clock::now();
  // Level 0 in greys, the glyphs' rectangles.
  std::vector<uint8_t> grey(size_t(kSize) * kSize, 0);
  for (Placed &p : placed) {
    GlyphOut &o = out[p.index];
    ++stats.glyphs;
    if (p.bitmap.empty())
      continue;
    for (int r = 0; r < p.h; ++r)
      std::memcpy(grey.data() + size_t(p.ay + p.oy + r) * kSize + p.ax + p.ox, p.bitmap.data() + size_t(r) * p.w, p.w);
    o.u0 = float(p.ax) / kSize, o.v0 = float(p.ay) / kSize;
    o.u1 = float(p.ax + p.box_w) / kSize, o.v1 = float(p.ay + p.box_h) / kSize;
    o.x = int16_t(p.ax / 4), o.y = int16_t(p.ay / 4);
    o.xy_size = uint16_t((std::max(p.box_w, p.box_h) + 3) / 4);
  }
  for (uint32_t i = 0; i < in.size(); ++i)
    if (first[i] != i)
      out[i] = out[first[i]];
  for (uint32_t r = 0; r < kSolid; ++r)
    std::memset(grey.data() + size_t(solid_at[1] + r) * kSize + solid_at[0], 255, kSolid);
  stats.solid[0] = float(solid_at[0] + kSolidInset) / kSize, stats.solid[1] = float(solid_at[1] + kSolidInset) / kSize;
  stats.solid[2] = float(solid_at[0] + kSolid - kSolidInset) / kSize;
  stats.solid[3] = float(solid_at[1] + kSolid - kSolidInset) / kSize;
  EncodeDxt1(grey.data(), kSize, atlas.level[0]);
  for (uint32_t l = 1; l < Atlas::kLevels; ++l) {
    const uint32_t size = kSize >> l;
    std::vector<uint8_t> half(size_t(size) * size);
    for (uint32_t yy = 0; yy < size; ++yy)
      for (uint32_t xx = 0; xx < size; ++xx) {
        const uint8_t *s = grey.data() + size_t(yy * 2) * (size * 2) + xx * 2;
        half[size_t(yy) * size + xx] = uint8_t((s[0] + s[1] + s[size * 2] + s[size * 2 + 1] + 2) / 4);
      }
    grey.swap(half);
    EncodeDxt1(grey.data(), size, atlas.level[l]);
  }
  stats.ms_encode = Ms(t1);
  return true;
}

}  // namespace mf2::hd_fonts::gen
