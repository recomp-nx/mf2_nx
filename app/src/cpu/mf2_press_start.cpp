// mf2_nx (2026-12-16, mf2_press_start_plus; the user: replace in all languages "Press START to continue" so "START"
// becomes "+"): the start screen's line with the Switch's + in place of START.
//
// The line is a picture per language in EDIT/xboxboot/xui_archive.xzp (start.dds, start_german ... start_Russian:
// 512x64 DXT1, opaque, white text on black, START in Latin capitals in all eight). At Renut's upload (found by the
// XXH3 of its blocks in row order, their 16-bit words big- or little-endian; a tiled texture's blocks gathered first)
// the picture is decoded to grey levels and START taken out: the 8-connected shapes lying wholly in START's box (each
// picture's, from a match of the English word, a pixel of slack around it; a comma under the T's arm, which reaches
// below the box, stays). A + is drawn where the S began (its arms 0.68 of the capitals' height, 4 pixels thick,
// centred on the capitals, edges by exact coverage), what followed START moved to keep its gap (2 pixels at least),
// and the line centred again on its old centre. The picture is then encoded again (DXT1, four grey levels a block)
// and written back in its own form. No game data is in the port: only the pictures' hashes and START's boxes.
//
// mf2_nx (2026-12-18, mf2_press_start_text_size; the user: the title screen's "Naciśnij +, by kontynuować" bigger "in
// every language", 0.05): the line is drawn by the loader's XUI scene XUI_M2_PressStart (xui_archive.xzp; the boot's
// start screen, before the game parses any GUI skin), its image element XuiImagePressStart: 688 x 40 at (296, 600) of
// the 1280 x 720 scene, the 512 x 64 picture fitted to the 40 pixels' height (drawn at 0.625: the text, 35 texels tall
// in the Polish picture, 22 pixels on screen). The size is the text's as a fraction of the screen's height the way the
// GUI sizes its texts (the game's line is about 0.033's): the element's height times size / 0.033 about its centre
// (0.05: 60.6 pixels, the picture at 0.95, still not magnified; the width, 688, takes the fitted picture at that height,
// 485). Done after the scene's class C_M2Xui_PressStart sets the element up (sub_830978F8, its init: the element's
// handle at its +20), through XUI's own property calls in the loader, as the scene's loading sets them (written
// straight into the element's data, run ps41, they changed nothing on screen): sub_830C1DB0 XuiObjectGetPropertyId
// (the names "Height" and "Position" from the loader's own strings, at 0x8300921C and 0x8300A05C, checked first),
// sub_830C5850 XuiObjectGetProperty and sub_830C5958 XuiObjectSetProperty (a value: +0 its type, 4 a float, 7 a
// vector; +4 the value). Checked against the scene's values first (40, then 296 600 0): anything else, and nothing
// is changed.
#include "cpu/mf2_press_start.h"

#include "cpu/mf2_dxt5.h"  // TiledOffset

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/ppc.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/logging.h>

#include <xxhash.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

REXCVAR_DEFINE_BOOL(mf2_press_start_plus, true, "Game/Enhancements",
                    "The start screen's \"Press START\" line with the Switch's + in place of START (all languages)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_DOUBLE(mf2_press_start_text_size, 0.05, "Game/Enhancements",
                      "The start screen's \"press + to continue\" line as tall as a text of this size, a fraction of "
                      "the screen's height (the game's line is about 0.033's; 0: as the game draws it)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DECLARE(bool, log_diagnostics);

namespace mf2 {
namespace {

constexpr uint32_t kFmtDxt1 = 18;  // GpuTextureFormat::FmtDXT1
constexpr uint32_t kW = 512, kH = 64, kBw = kW / 4, kBh = kH / 4;
constexpr size_t kBytes = size_t(kBw) * kBh * 8;

// A picture: the XXH3 of its blocks in row order with big-endian words (the 360's) and with little-endian ones (the
// file's), its language, START's box (x0, x1, y0, y1: half-open).
struct Picture {
  uint64_t hash_be, hash_le;
  const char *language;
  uint16_t x0, x1, y0, y1;
};
constexpr Picture kPictures[] = {
    {0xF3DC021957765365ull, 0x4C2CDCB7DDEF3A5Aull, "English", 161, 222, 21, 48},
    {0x8BF4BBD00CD9DFF0ull, 0xBD774F836BF89564ull, "German", 176, 237, 21, 48},
    {0x5218A79C8662040Bull, 0x33785F4D7A0711C2ull, "French", 215, 276, 21, 48},
    {0xD7084EBF97DB8DDBull, 0x14035F485249C994ull, "Spanish", 179, 240, 20, 47},
    {0xAD0FA00FEB658408ull, 0xAA44266E712E72FBull, "Italian", 198, 259, 20, 47},
    {0x08728F6BCE785CBAull, 0x1D2B6C9D7A1E9F7Dull, "Polish", 180, 241, 20, 47},
    {0x858D3135D65B9D2Bull, 0x7BA0F567CF5F0013ull, "Czech", 352, 413, 20, 47},
    {0x5F5411D716E96130ull, 0xC69882C8469C0A06ull, "Russian", 219, 280, 20, 47},
};

constexpr float kInk = 12.0f;  // a grey level above this is ink

void Rgb565(uint32_t c, float rgb[3]) {
  rgb[0] = float(((c >> 11) & 31) * 255 / 31);
  rgb[1] = float(((c >> 5) & 63) * 255 / 63);
  rgb[2] = float((c & 31) * 255 / 31);
}
float Grey565(uint32_t c) {
  float rgb[3];
  Rgb565(c, rgb);
  return (rgb[0] + rgb[1] + rgb[2]) / 3.0f;
}

// A block (little-endian bytes) to 16 grey levels, row by row.
void DecodeGrey(const uint8_t b[8], float out[16]) {
  const uint32_t c0 = uint32_t(b[0] | b[1] << 8), c1 = uint32_t(b[2] | b[3] << 8);
  float p0[3], p1[3];
  Rgb565(c0, p0);
  Rgb565(c1, p1);
  float pal[4];
  pal[0] = (p0[0] + p0[1] + p0[2]) / 3.0f;
  pal[1] = (p1[0] + p1[1] + p1[2]) / 3.0f;
  if (c0 > c1) {
    pal[2] = (2.0f * pal[0] + pal[1]) / 3.0f;
    pal[3] = (pal[0] + 2.0f * pal[1]) / 3.0f;
  } else {
    pal[2] = (pal[0] + pal[1]) / 2.0f;
    pal[3] = 0.0f;  // transparent black (the pictures have none)
  }
  const uint32_t bits = uint32_t(b[4]) | uint32_t(b[5]) << 8 | uint32_t(b[6]) << 16 | uint32_t(b[7]) << 24;
  for (int i = 0; i < 16; ++i)
    out[i] = pal[(bits >> (2 * i)) & 3];
}

uint32_t Grey565Of(float v) {
  const int g = std::clamp(int(std::lround(v)), 0, 255);
  const uint32_t r5 = uint32_t((g * 31 + 127) / 255), g6 = uint32_t((g * 63 + 127) / 255);
  return r5 << 11 | g6 << 5 | r5;
}

// 16 grey levels to a block (little-endian bytes): the darkest and the lightest as its ends, four levels.
void EncodeGrey(const float px[16], uint8_t b[8]) {
  float lo = px[0], hi = px[0];
  for (int i = 1; i < 16; ++i) {
    lo = std::min(lo, px[i]);
    hi = std::max(hi, px[i]);
  }
  uint32_t c0 = Grey565Of(hi), c1 = Grey565Of(lo);
  uint32_t bits = 0;
  if (c0 > c1) {
    const float a = Grey565(c0), z = Grey565(c1);
    const float pal[4] = {a, z, (2.0f * a + z) / 3.0f, (a + 2.0f * z) / 3.0f};
    for (int i = 0; i < 16; ++i) {
      int best = 0;
      for (int k = 1; k < 4; ++k)
        if (std::fabs(px[i] - pal[k]) < std::fabs(px[i] - pal[best]))
          best = k;
      bits |= uint32_t(best) << (2 * i);
    }
  } else {
    c1 = c0;  // one level: every index 0 (c0's colour in either mode)
  }
  b[0] = uint8_t(c0);
  b[1] = uint8_t(c0 >> 8);
  b[2] = uint8_t(c1);
  b[3] = uint8_t(c1 >> 8);
  for (int k = 0; k < 4; ++k)
    b[4 + k] = uint8_t(bits >> (8 * k));
}

// The +, the capitals' rows [top, bottom): grey levels in columns of its own (its empty ones trimmed).
std::vector<float> PlusGlyph(int top, int bottom, int &width) {
  const float size = float(bottom - top) * 0.68f, stroke = 4.0f, cy = float(top + bottom) / 2.0f;
  const int w = int(std::ceil(size)) + 2;
  const float cx = float(w) / 2.0f;
  const auto overlap = [](float a0, float a1, float b0, float b1) { return std::max(0.0f, std::min(a1, b1) - std::max(a0, b0)); };
  std::vector<float> g(size_t(kH) * w, 0.0f);
  for (int y = 0; y < int(kH); ++y)
    for (int x = 0; x < w; ++x) {
      const float px0 = float(x), px1 = float(x + 1), py0 = float(y), py1 = float(y + 1);
      // The two arms' areas in the pixel, less their common square's.
      const float h = overlap(px0, px1, cx - size / 2, cx + size / 2) * overlap(py0, py1, cy - stroke / 2, cy + stroke / 2);
      const float v = overlap(px0, px1, cx - stroke / 2, cx + stroke / 2) * overlap(py0, py1, cy - size / 2, cy + size / 2);
      const float c = overlap(px0, px1, cx - stroke / 2, cx + stroke / 2) * overlap(py0, py1, cy - stroke / 2, cy + stroke / 2);
      g[size_t(y) * w + x] = std::clamp(h + v - c, 0.0f, 1.0f) * 255.0f;
    }
  int first = w, last = -1;
  for (int x = 0; x < w; ++x)
    for (int y = 0; y < int(kH); ++y)
      if (g[size_t(y) * w + x] > 0.0f) {
        first = std::min(first, x);
        last = std::max(last, x);
      }
  width = last - first + 1;
  std::vector<float> out(size_t(kH) * width);
  for (int y = 0; y < int(kH); ++y)
    for (int x = 0; x < width; ++x)
      out[size_t(y) * width + x] = g[size_t(y) * w + first + x];
  return out;
}

// The edit on the grey levels (kW x kH, row by row); false when START is not where it was expected.
bool Edit(std::vector<float> &img, const Picture &p) {
  const int n = int(kW * kH);
  std::vector<int> label(n, 0), queue;
  queue.reserve(n);
  std::vector<uint8_t> removed(n, 0);
  int labels = 0, sx0 = int(kW), sx1 = -1, top = int(kH), bottom = -1;
  for (int start = 0; start < n; ++start) {
    if (label[start] || img[start] <= kInk)
      continue;
    // One 8-connected shape: its pixels and whether it lies wholly in START's box.
    label[start] = ++labels;
    queue.clear();
    queue.push_back(start);
    bool inside = true;
    for (size_t q = 0; q < queue.size(); ++q) {
      const int i = queue[q], x = i % int(kW), y = i / int(kW);
      inside = inside && x >= p.x0 && x < p.x1 && y >= p.y0 && y < p.y1;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          const int xx = x + dx, yy = y + dy;
          if (xx < 0 || yy < 0 || xx >= int(kW) || yy >= int(kH))
            continue;
          const int j = yy * int(kW) + xx;
          if (!label[j] && img[j] > kInk) {
            label[j] = labels;
            queue.push_back(j);
          }
        }
    }
    if (!inside)
      continue;
    for (const int i : queue) {
      removed[i] = 1;
      const int x = i % int(kW), y = i / int(kW);
      sx0 = std::min(sx0, x);
      sx1 = std::max(sx1, x + 1);
      top = std::min(top, y);
      bottom = std::max(bottom, y + 1);
    }
  }
  if (sx1 < 0 || sx1 - sx0 < (p.x1 - p.x0) - 6 || bottom - top < 16)
    return false;  // not START's five letters
  const auto ink_extent = [](const std::vector<float> &v, int &first, int &last) {
    first = int(kW);
    last = -1;
    for (int x = 0; x < int(kW); ++x)
      for (int y = 0; y < int(kH); ++y)
        if (v[size_t(y) * kW + x] > kInk) {
          first = std::min(first, x);
          last = std::max(last, x);
          break;
        }
  };
  int old_first, old_last;
  ink_extent(img, old_first, old_last);
  for (int i = 0; i < n; ++i)
    if (removed[i])
      img[i] = 0.0f;
  // What followed START: its first ink column and gap.
  int r0 = -1;
  for (int x = sx0; x < int(kW) && r0 < 0; ++x)
    for (int y = 0; y < int(kH); ++y)
      if (img[size_t(y) * kW + x] > kInk) {
        r0 = x;
        break;
      }
  int plus_w = 0;
  const std::vector<float> plus = PlusGlyph(top, bottom, plus_w);
  std::vector<float> out(n, 0.0f);
  for (int y = 0; y < int(kH); ++y)
    for (int x = 0; x < sx0; ++x)
      out[size_t(y) * kW + x] = img[size_t(y) * kW + x];
  for (int y = 0; y < int(kH); ++y)
    for (int x = 0; x < plus_w && sx0 + x < int(kW); ++x) {
      float &d = out[size_t(y) * kW + sx0 + x];
      d = std::max(d, plus[size_t(y) * plus_w + x]);
    }
  if (r0 >= 0) {
    const int gap = std::max(r0 - sx1, 2), shift = sx0 + plus_w + gap - r0;
    for (int y = 0; y < int(kH); ++y)
      for (int x = sx0; x < int(kW); ++x) {
        const int to = x + shift;
        if (to < 0 || to >= int(kW))
          continue;
        float &d = out[size_t(y) * kW + to];
        d = std::max(d, img[size_t(y) * kW + x]);
      }
  }
  // Centred again on the old line's centre.
  int new_first, new_last;
  ink_extent(out, new_first, new_last);
  const int d = int(std::lround(double((old_first + old_last) - (new_first + new_last)) / 2.0));
  for (int y = 0; y < int(kH); ++y)
    for (int x = 0; x < int(kW); ++x) {
      const int from = x - d;
      img[size_t(y) * kW + x] = from >= 0 && from < int(kW) ? out[size_t(y) * kW + from] : 0.0f;
    }
  return true;
}

std::mutex g_mutex;

}  // namespace

bool PressStartActive() {
  static const bool on = REXCVAR_GET(mf2_press_start_plus);
  return on;
}

bool PressStartPatch(uint32_t format, uint32_t width, uint32_t height, uint32_t level_count, bool tiled,
                     const PressStartLevel *levels) {
  if (!PressStartActive() || width != kW || height != kH || !level_count)
    return false;
  const auto block_at = [&](uint32_t level, uint32_t bx, uint32_t by) {
    const PressStartLevel &l = levels[level];
    const uint32_t x = l.x_blocks + bx, y = l.y_blocks + by, pitch = l.pitch_texels / 4;
    return l.data + size_t(tiled ? mf2::dxt5::TiledOffset(x, y, pitch, 3) : y * pitch + x) * 8;
  };
  uint64_t hash = 0;
  std::vector<uint8_t> rows;
  if (format == kFmtDxt1 && levels[0].data && levels[0].pitch_texels >= kW) {
    rows.resize(kBytes);
    for (uint32_t by = 0; by < kBh; ++by)
      for (uint32_t bx = 0; bx < kBw; ++bx)
        std::memcpy(rows.data() + (size_t(by) * kBw + bx) * 8, block_at(0, bx, by), 8);
    hash = XXH3_64bits(rows.data(), kBytes);
  }
  const Picture *pic = nullptr;
  bool be = true;
  for (const Picture &p : kPictures)
    if (hash && (p.hash_be == hash || p.hash_le == hash)) {
      pic = &p;
      be = p.hash_be == hash;
    }
  if (!pic) {
    // mf2_nx (2026-12-16): every 512x64 texture, whatever its format and levels (the line never reached the
    // one-level DXT1 check this replaced on the console).
    static std::atomic<uint32_t> logged{0};
    if (REXCVAR_GET(log_diagnostics) && logged.fetch_add(1) < 16)
      REXLOG_INFO("[pressstart] a 512x64 texture (format {}, {} levels, {}, pitch {}), not a start line: hash {:016X}",
                  format, level_count, tiled ? "tiled" : "linear", levels[0].pitch_texels, hash);
    return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<float> img(size_t(kW) * kH);
  for (uint32_t by = 0; by < kBh; ++by)
    for (uint32_t bx = 0; bx < kBw; ++bx) {
      const uint8_t *g = rows.data() + (size_t(by) * kBw + bx) * 8;
      uint8_t le[8];
      for (int k = 0; k < 8; ++k)
        le[k] = g[be ? k ^ 1 : k];
      float px[16];
      DecodeGrey(le, px);
      for (int i = 0; i < 16; ++i)
        img[size_t(by * 4 + uint32_t(i >> 2)) * kW + bx * 4 + uint32_t(i & 3)] = px[i];
    }
  if (!Edit(img, *pic)) {
    REXLOG_WARN("[pressstart] {}: START not found where expected; the picture left as it is", pic->language);
    return false;
  }
  // The base level, then each smaller one (if any) from the one above it: 2x2 averages, a block's texels past a level
  // of fewer than 4 a side repeating its last column or row.
  uint32_t w = kW, h = kH, written = 0;
  for (uint32_t level = 0; level < level_count; ++level) {
    if (level) {
      const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
      std::vector<float> next(size_t(nw) * nh);
      for (uint32_t y = 0; y < nh; ++y)
        for (uint32_t x = 0; x < nw; ++x) {
          const uint32_t x0 = std::min(w - 1, x * 2), x1 = std::min(w - 1, x * 2 + 1);
          const uint32_t y0 = std::min(h - 1, y * 2), y1 = std::min(h - 1, y * 2 + 1);
          next[size_t(y) * nw + x] = (img[size_t(y0) * w + x0] + img[size_t(y0) * w + x1] +
                                      img[size_t(y1) * w + x0] + img[size_t(y1) * w + x1]) * 0.25f;
        }
      img.swap(next);
      w = nw;
      h = nh;
    }
    if (!levels[level].data)
      continue;
    for (uint32_t by = 0; by < (h + 3) / 4; ++by)
      for (uint32_t bx = 0; bx < (w + 3) / 4; ++bx) {
        float px[16];
        for (int i = 0; i < 16; ++i) {
          const uint32_t x = std::min(w - 1, bx * 4 + uint32_t(i & 3)), y = std::min(h - 1, by * 4 + uint32_t(i >> 2));
          px[i] = img[size_t(y) * w + x];
        }
        uint8_t le[8];
        EncodeGrey(px, le);
        uint8_t *g = block_at(level, bx, by);
        for (int k = 0; k < 8; ++k)
          g[be ? k ^ 1 : k] = le[k];
      }
    ++written;
  }
  REXLOG_INFO("[pressstart] {}: \"START\" -> \"+\" ({}, {} words, {} of {} levels)", pic->language,
              tiled ? "tiled" : "linear", be ? "big-endian" : "little-endian", written, level_count);
  return true;
}

}  // namespace mf2

// The start screen's line made taller (mf2_press_start_text_size): after the scene's class sets its elements up.
REX_EXTERN(__imp__sub_830978F8);  // C_M2Xui_PressStart's init: r3 the scene's object (+20 the line's handle)
REX_EXTERN(sub_830C1DB0);         // XuiObjectGetPropertyId(handle, name, &id)
REX_EXTERN(sub_830C5850);         // XuiObjectGetProperty(handle, id, index, &value)
REX_EXTERN(sub_830C5958);         // XuiObjectSetProperty(handle, id, index, &value)

namespace {

uint32_t GuestLd32(const uint8_t *base, uint32_t ea) {
  uint32_t v;
  std::memcpy(&v, base + ea, 4);
  return __builtin_bswap32(v);
}
void GuestSt32(uint8_t *base, uint32_t ea, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + ea, &v, 4);
}
float GuestLdF(const uint8_t *base, uint32_t ea) {
  const uint32_t v = GuestLd32(base, ea);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void GuestStF(uint8_t *base, uint32_t ea, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  GuestSt32(base, ea, v);
}
// A UTF-16 (big-endian) string with a terminator at ea.
bool GuestWideIs(const uint8_t *base, uint32_t ea, const char *text) {
  for (;; ++text, ea += 2) {
    const uint16_t c = uint16_t(base[ea] << 8 | base[ea + 1]);
    if (c != uint8_t(*text))
      return false;
    if (!*text)
      return true;
  }
}

constexpr uint32_t kHeightName = 0x8300921Cu, kPositionName = 0x8300A05Cu;  // L"Height", L"Position" (the loader's)
constexpr uint32_t kFloat = 4, kVector = 7;                                    // XUIOBJPROPERTY types

}  // namespace

extern "C" REX_FUNC(sub_830978F8) {
  const uint32_t scene = ctx.r3.u32;
  __imp__sub_830978F8(ctx, base);
  static const double size = REXCVAR_GET(mf2_press_start_text_size);
  if (!(size > 0.0) || scene < 0x10000)
    return;
  const uint64_t r3 = ctx.r3.u64;
  const uint32_t handle = GuestLd32(base, scene + 20);
  // A value (+0 its type, +4 the value: 16 bytes) and an id (+0x20), once.
  static const uint32_t scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(0x40);
  auto fail = [&](const char *why) {
    REXLOG_WARN("[pressstart] the start screen's line (element {:08X}) left as it is: {}", handle, why);
    ctx.r3.u64 = r3;
  };
  if (!handle || !scratch)
    return fail("no element or no memory");
  if (!GuestWideIs(base, kHeightName, "Height") || !GuestWideIs(base, kPositionName, "Position"))
    return fail("the loader's property names are not where expected");
  using rex::ppc::GuestToHostFunction;
  auto id_of = [&](uint32_t name, uint32_t &id) {
    GuestSt32(base, scratch + 0x20, 0);
    if (int32_t(GuestToHostFunction<uint32_t>(sub_830C1DB0, handle, name, scratch + 0x20)) < 0)
      return false;
    id = GuestLd32(base, scratch + 0x20);
    return true;
  };
  auto get = [&](uint32_t id) {
    std::memset(base + scratch, 0, 0x14);
    return int32_t(GuestToHostFunction<uint32_t>(sub_830C5850, handle, id, 0u, scratch)) >= 0;
  };
  uint32_t height_id = 0, position_id = 0;
  if (!id_of(kHeightName, height_id) || !id_of(kPositionName, position_id))
    return fail("no Height / Position property");
  if (!get(height_id) || GuestLd32(base, scratch) != kFloat || GuestLdF(base, scratch + 4) != 40.0f)
    return fail("its height is not the scene's 40");
  if (!get(position_id) || GuestLd32(base, scratch) != kVector || GuestLdF(base, scratch + 4) != 296.0f ||
      GuestLdF(base, scratch + 8) != 600.0f || GuestLdF(base, scratch + 12) != 0.0f)
    return fail("its position is not the scene's (296, 600, 0)");
  const float height = 40.0f * float(std::clamp(size, 0.01, 0.1) / 0.033);
  const float y = 600.0f + (40.0f - height) * 0.5f;
  std::memset(base + scratch, 0, 0x14);
  GuestSt32(base, scratch, kFloat);
  GuestStF(base, scratch + 4, height);
  const int32_t set_height = int32_t(GuestToHostFunction<uint32_t>(sub_830C5958, handle, height_id, 0u, scratch));
  std::memset(base + scratch, 0, 0x14);
  GuestSt32(base, scratch, kVector);
  GuestStF(base, scratch + 4, 296.0f);
  GuestStF(base, scratch + 8, y);
  const int32_t set_position = int32_t(GuestToHostFunction<uint32_t>(sub_830C5958, handle, position_id, 0u, scratch));
  ctx.r3.u64 = r3;
  REXLOG_INFO("[pressstart] the start screen's line at {:.3f} of the screen's height: its element 688 x {:.1f} at "
              "(296, {:.1f}) (XuiObjectSetProperty {:08X} {:08X})",
              size, height, y, uint32_t(set_height), uint32_t(set_position));
}
