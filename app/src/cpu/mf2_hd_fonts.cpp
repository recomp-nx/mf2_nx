// mf2_nx (2026-12-18, mf2_hd_fonts; the user: "generate atlases at boot from ttf files", "For serif font we will use EB
// Garamond Regular, for the other one we will use Oswald Regular", "I want proportions to be remained according to ttf
// files, i don't want glyphs fitted into existing positions", the fonts in /switch/mf2_nx/mods/hd_fonts "so people can
// replace it with their fonts if they want"): the game's text drawn from TrueType fonts.
//
// The game's font: text/text_default.sds (and text_credits.sds) of each language hold the atlas (fonttexture.dds, 1024
// x 1024 DXT1) and the glyphs' table (/config/gui/fonttexture): two fonts, 1 the condensed one (sizes 16, 19, 24) and
// 2 the serif one (13 sizes, 15-40), each glyph's rectangle in the atlas and its metrics (pixels / 32). The game reads
// the table into the font's object with sub_8859EC78 (r3 the font): a 64-byte glyph each (+0 the font, +1 the style,
// +2 the size, +4 the character, +8 / +10 x / y and +12 the cell in the atlas, +16..+28 the rectangle normalized
// (x / [font+584], y / [font+588], + width * 32 / those), +32 width, +36 height, +40 advance, +44 / +48 bearings, +52
// / +56 the font's ascender and descender), each put in the font's table at +56 with sub_88593BA8 (r4 the table, r5
// {the 8-byte key, the glyph}). The drawing uses the normalized rectangle and the metrics.
//
// After the original sub_8859EC78, the glyphs it put in the font's table (watched through sub_88593BA8) are made from
// the fonts (mf2_hd_fonts_gen.cpp: the condensed one from mf2_hd_font_condensed, the serif one from mf2_hd_font_serif,
// in /switch/mf2_nx/mods/hd_fonts): each its rectangle in the new atlas, its width, height, advance and bearings; the
// ascender and descender stay the game's (the lines where they were: EB Garamond's ascender is 1.16 of the game's
// capitals' height at size 40, the game's 0.875). The atlas is kept for Renut (render/textures.cpp: a host texture 4
// times the guest's, uploaded from it), which knows the game's atlas by its data: the font's object holds no pointer
// to its texture when its table has been read (run tf1: [font+224] 0; tf2: no fetch constant in its first 0x260
// bytes), so the first 1024 x 1024 DXT1 texture of one level Renut makes whose data fits the game's table is taken:
// ink (a block whose lighter end's green is above 1/8) in 98% of the table's glyph rectangles at least, and none in
// 98% of the blocks two blocks or more away from every rectangle (another language's or the credits' atlas has its
// glyphs elsewhere); then known by its XXH3. Without the fonts the game's font is left as it is.
//
// The made atlas and glyphs are kept in /switch/mf2_nx/cache/hd_fonts/<key>.bin (the user: not made again every time,
// only when a font changes): the key the XXH3 of the format's version, each font's size and checksum (the head
// table's checkSumAdjustment, the whole file's, read from its table directory: the user's choice, so that a valid
// cache needs no font read) and the game's glyphs (font, size, character, height each), so a changed font (even under
// the same name) or another table makes it again; the fonts themselves are read only to make it.
// The file: "MF2FNTC1", u32 version, u64 key, u32 glyphs, u32 raw bytes, then zstd of: the stats, each glyph's
// output, the three levels' blocks.
#include "cpu/mf2_hd_fonts.h"

#include "cpu/mf2_dxt5.h"  // TiledOffset
#include "cpu/mf2_hd_fonts_gen.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include <xxhash.h>
#include <zstd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

REXCVAR_DEFINE_BOOL(mf2_hd_fonts, true, "Game/Enhancements",
                    "The game's text drawn from the TrueType fonts in /switch/mf2_nx/mods/hd_fonts (its atlas made "
                    "from them when the game loads its font)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_STRING(mf2_hd_font_condensed, "Oswald-Regular.ttf", "Game/Enhancements",
                      "mf2_hd_fonts: the font in /switch/mf2_nx/mods/hd_fonts for the game's condensed text")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_STRING(mf2_hd_font_serif, "EBGaramond-Regular.ttf", "Game/Enhancements",
                      "mf2_hd_fonts: the font in /switch/mf2_nx/mods/hd_fonts for the game's serif text")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_8859EC78);  // the font's glyphs from its table: r3 the font
REX_EXTERN(__imp__sub_88593BA8);  // a table's insert: r4 the table, r5 {the 8-byte key, the value}

namespace mf2::hd_fonts {
namespace {

constexpr char kRoot[] = "sdmc:/switch/mf2_nx/mods/hd_fonts/";
constexpr char kCache[] = "sdmc:/switch/mf2_nx/cache/hd_fonts/";
constexpr char kCacheMagic[8] = {'M', 'F', '2', 'F', 'N', 'T', 'C', '1'};
constexpr uint32_t kCacheVersion = 6;  // the generation's or the file's form changed: made again (2: whole-pixel
                                       // boxes; 3: each distinct glyph made once; 4: the solid block; 5: whole-pixel advances;
                                       // 6: round bottoms' overshoot on the baseline)
constexpr uint32_t kGuest = 1024, kGuestBlocks = kGuest / 4;
constexpr size_t kGuestBytes = size_t(kGuestBlocks) * kGuestBlocks * 8;
constexpr uint32_t kFontTable = 56, kFontWidth = 584, kFontHeight = 588;

struct Made {
  uint64_t hash = 0;  // the game's atlas' (0: not met yet)
  uint64_t probe = 0;  // RawProbe of the guest data it was met in (0: not yet)
  bool used = false;  // Renut's first texture of it logged
  std::vector<uint16_t> rects;  // the game's table's glyphs: x0, y0, x1, y1 in blocks (exclusive ends), for the check
  gen::Atlas atlas;
  Font font;
};

std::mutex g_mutex;
std::vector<std::unique_ptr<Made>> g_made;  // kept: Renut's textures point at them
std::vector<uint8_t> g_ttf[2];
bool g_ttf_read = false, g_ttf_ok = false;

thread_local uint32_t t_font = 0;
thread_local std::vector<uint32_t> *t_glyphs = nullptr;

uint32_t Ld32(const uint8_t *base, uint32_t ea) {
  uint32_t v;
  std::memcpy(&v, base + ea, 4);
  return __builtin_bswap32(v);
}
uint16_t Ld16(const uint8_t *base, uint32_t ea) {
  uint16_t v;
  std::memcpy(&v, base + ea, 2);
  return __builtin_bswap16(v);
}
float LdF(const uint8_t *base, uint32_t ea) {
  const uint32_t v = Ld32(base, ea);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void St16(uint8_t *base, uint32_t ea, uint16_t v) {
  v = __builtin_bswap16(v);
  std::memcpy(base + ea, &v, 2);
}
void StF(uint8_t *base, uint32_t ea, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  v = __builtin_bswap32(v);
  std::memcpy(base + ea, &v, 4);
}
bool Pointer(uint32_t ea) { return ea >= 0x10000u && ea < 0xFFFF0000u; }

bool ReadFile(const std::string &path, std::vector<uint8_t> &out) {
  FILE *f = std::fopen(path.c_str(), "rb");
  if (!f)
    return false;
  std::fseek(f, 0, SEEK_END);
  const long size = std::ftell(f);
  std::fseek(f, 0, SEEK_SET);
  out.resize(size > 0 ? size_t(size) : 0);
  const bool ok = size > 0 && std::fread(out.data(), 1, out.size(), f) == out.size();
  std::fclose(f);
  return ok;
}

// The two fonts, read once.
bool FontsLocked() {
  if (g_ttf_read)
    return g_ttf_ok;
  g_ttf_read = true;
  const std::string names[2] = {REXCVAR_GET(mf2_hd_font_condensed), REXCVAR_GET(mf2_hd_font_serif)};
  g_ttf_ok = true;
  for (int f = 0; f < 2; ++f)
    if (!ReadFile(kRoot + names[f], g_ttf[f])) {
      REXLOG_WARN("[hdfonts] {}{}: not there or unreadable: the game's font is kept", kRoot, names[f]);
      g_ttf_ok = false;
    }
  return g_ttf_ok;
}

// The XXH3 of a 1024 x 1024 DXT1 level's blocks in row order (tiled ones gathered first), as Renut's Find takes it.
uint64_t AtlasHash(const uint8_t *data, bool tiled, uint32_t pitch_texels) {
  std::vector<uint8_t> rows(kGuestBytes);
  const uint32_t pitch = pitch_texels / 4;
  for (uint32_t by = 0; by < kGuestBlocks; ++by)
    for (uint32_t bx = 0; bx < kGuestBlocks; ++bx)
      std::memcpy(rows.data() + (size_t(by) * kGuestBlocks + bx) * 8,
                  data + size_t(tiled ? mf2::dxt5::TiledOffset(bx, by, pitch, 3) : by * pitch + bx) * 8, 8);
  return XXH3_64bits(rows.data(), kGuestBytes);
}

// mf2_nx (2026-12-18, the user's chapter 2 car cutscene, run c2a: Find was 2.9 % of Renut's render thread, every
// 1024 x 1024 one-level DXT1 texture the city streams in hashed whole, 512 KB): 16 slices of 64 bytes of the guest
// data as it lies (1 KB read), compared before the whole hash: a texture whose probe no made atlas has, while none is
// still to be met, is not one of ours.
uint64_t RawProbe(const uint8_t *data) {
  uint8_t slices[16 * 64];
  for (uint32_t i = 0; i < 16; ++i)
    std::memcpy(slices + i * 64, data + size_t(i) * (kGuestBytes / 16), 64);
  return XXH3_64bits(slices, sizeof(slices)) | 1;  // never 0 (0: none)
}

// A font's identity without reading it: its size and its head table's checkSumAdjustment (a collection's first font's).
bool FontId(const std::string &path, uint64_t &id) {
  FILE *f = std::fopen(path.c_str(), "rb");
  if (!f)
    return false;
  auto be32 = [](const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; };
  auto read = [&](long at, void *dst, size_t n) { return std::fseek(f, at, SEEK_SET) == 0 && std::fread(dst, 1, n, f) == n; };
  bool ok = std::fseek(f, 0, SEEK_END) == 0;
  const long size = ok ? std::ftell(f) : -1;
  uint8_t head[16];
  long directory = 0;
  ok = ok && size > 12 && read(0, head, 12);
  if (ok && std::memcmp(head, "ttcf", 4) == 0) {  // a collection: its first font
    ok = read(12, head, 4);
    directory = ok ? long(be32(head)) : 0;
    ok = ok && read(directory, head, 12);
  }
  const uint32_t tables = ok ? uint32_t(head[4]) << 8 | head[5] : 0;
  uint32_t checksum = 0;
  bool found = false;
  for (uint32_t i = 0; ok && !found && i < tables && i < 256; ++i) {
    ok = read(directory + 12 + 16 * long(i), head, 16);
    if (ok && std::memcmp(head, "head", 4) == 0) {
      uint8_t adj[4];
      ok = read(long(be32(head + 8)) + 8, adj, 4);
      checksum = be32(adj);
      found = ok;
    }
  }
  std::fclose(f);
  id = uint64_t(uint32_t(size)) << 32 | checksum;
  return found;
}

// The cache's key: the version, both fonts' identities and the glyphs asked for.
uint64_t CacheKey(const uint64_t ids[2], const std::vector<gen::GlyphIn> &in) {
  XXH3_state_t *st = XXH3_createState();
  XXH3_64bits_reset(st);
  XXH3_64bits_update(st, &kCacheVersion, sizeof(kCacheVersion));
  XXH3_64bits_update(st, ids, 2 * sizeof(uint64_t));
  for (const gen::GlyphIn &g : in) {
    const uint32_t v[4] = {g.font, g.size, g.code, 0};
    XXH3_64bits_update(st, v, sizeof(v));
    XXH3_64bits_update(st, &g.height, sizeof(g.height));
  }
  const uint64_t key = XXH3_64bits_digest(st);
  XXH3_freeState(st);
  return key;
}

std::string CachePath(uint64_t key) {
  char name[32];
  std::snprintf(name, sizeof(name), "%016llX.bin", static_cast<unsigned long long>(key));
  return std::string(kCache) + name;
}

template <typename T>
void Put(std::vector<uint8_t> &v, const T &x) {
  const auto *p = reinterpret_cast<const uint8_t *>(&x);
  v.insert(v.end(), p, p + sizeof(T));
}
template <typename T>
bool Take(const std::vector<uint8_t> &v, size_t &at, T &x) {
  if (at + sizeof(T) > v.size())
    return false;
  std::memcpy(&x, v.data() + at, sizeof(T));
  at += sizeof(T);
  return true;
}

void WriteCache(uint64_t key, size_t glyphs, const std::vector<gen::GlyphOut> &out, const gen::Atlas &atlas,
                const gen::Stats &stats) {
  std::vector<uint8_t> raw;
  Put(raw, stats.glyphs);
  Put(raw, stats.missing);
  Put(raw, stats.used_rows);
  Put(raw, stats.scale);
  Put(raw, stats.solid);
  for (const gen::GlyphOut &o : out)
    Put(raw, o);
  for (const std::vector<uint8_t> &level : atlas.level)
    raw.insert(raw.end(), level.begin(), level.end());
  std::vector<uint8_t> packed(ZSTD_compressBound(raw.size()));
  const size_t n = ZSTD_compress(packed.data(), packed.size(), raw.data(), raw.size(), 3);
  if (ZSTD_isError(n))
    return;
  std::error_code ec;
  std::filesystem::create_directories(kCache, ec);
  const std::string path = CachePath(key), tmp = path + ".tmp";
  FILE *f = std::fopen(tmp.c_str(), "wb");
  if (!f)
    return;
  const uint32_t version = kCacheVersion, count = uint32_t(glyphs), raw_bytes = uint32_t(raw.size());
  bool ok = std::fwrite(kCacheMagic, 1, 8, f) == 8 && std::fwrite(&version, 4, 1, f) == 1 &&
            std::fwrite(&key, 8, 1, f) == 1 && std::fwrite(&count, 4, 1, f) == 1 &&
            std::fwrite(&raw_bytes, 4, 1, f) == 1 && std::fwrite(packed.data(), 1, n, f) == n;
  ok = std::fclose(f) == 0 && ok;
  std::filesystem::remove(path, ec);
  if (!ok || (std::filesystem::rename(tmp, path, ec), ec)) {
    std::filesystem::remove(tmp, ec);
    REXLOG_WARN("[hdfonts] {}: not written", path);
  }
}

bool ReadCache(uint64_t key, size_t glyphs, std::vector<gen::GlyphOut> &out, gen::Atlas &atlas, gen::Stats &stats) {
  std::vector<uint8_t> file;
  if (!ReadFile(CachePath(key), file) || file.size() < 28 || std::memcmp(file.data(), kCacheMagic, 8) != 0)
    return false;
  uint32_t version, count, raw_bytes;
  uint64_t stored_key;
  std::memcpy(&version, file.data() + 8, 4);
  std::memcpy(&stored_key, file.data() + 12, 8);
  std::memcpy(&count, file.data() + 20, 4);
  std::memcpy(&raw_bytes, file.data() + 24, 4);
  size_t expect = sizeof(uint32_t) * 3 + sizeof(float) + sizeof(stats.solid) + sizeof(gen::GlyphOut) * glyphs;
  for (uint32_t l = 0; l < gen::Atlas::kLevels; ++l)
    expect += size_t(gen::Atlas::kSize >> l) * (gen::Atlas::kSize >> l) / 2;
  if (version != kCacheVersion || stored_key != key || count != glyphs || raw_bytes != expect)
    return false;
  std::vector<uint8_t> raw(raw_bytes);
  const size_t n = ZSTD_decompress(raw.data(), raw.size(), file.data() + 28, file.size() - 28);
  if (ZSTD_isError(n) || n != raw.size())
    return false;
  size_t at = 0;
  Take(raw, at, stats.glyphs);
  Take(raw, at, stats.missing);
  Take(raw, at, stats.used_rows);
  Take(raw, at, stats.scale);
  Take(raw, at, stats.solid);
  out.resize(glyphs);
  for (gen::GlyphOut &o : out)
    Take(raw, at, o);
  for (uint32_t l = 0; l < gen::Atlas::kLevels; ++l) {
    const size_t bytes = size_t(gen::Atlas::kSize >> l) * (gen::Atlas::kSize >> l) / 2;
    atlas.level[l].assign(raw.begin() + at, raw.begin() + at + bytes);
    at += bytes;
  }
  return true;
}

// A 1024 x 1024 DXT1 level (the 360's: 16-bit words big-endian) against a table's glyph rectangles: ink in 98% of
// them at least, and none in 98% of the blocks two or more blocks from every rectangle.
bool FitsTable(const uint8_t *data, bool tiled, uint32_t pitch_texels, const std::vector<uint16_t> &rects) {
  const uint32_t pitch = pitch_texels / 4;
  auto ink = [&](uint32_t bx, uint32_t by) {
    const uint8_t *b = data + size_t(tiled ? mf2::dxt5::TiledOffset(bx, by, pitch, 3) : by * pitch + bx) * 8;
    const uint32_t c0 = uint32_t(b[0]) << 8 | b[1], c1 = uint32_t(b[2]) << 8 | b[3];
    return std::max((c0 >> 5) & 63, (c1 >> 5) & 63) > 8;
  };
  std::vector<uint8_t> near(size_t(kGuestBlocks) * kGuestBlocks, 0);
  size_t rects_inked = 0, count = rects.size() / 4;
  for (size_t i = 0; i < count; ++i) {
    const uint16_t *r = &rects[i * 4];
    bool any = false;
    for (uint32_t by = r[1]; by < r[3] && !any; ++by)
      for (uint32_t bx = r[0]; bx < r[2] && !any; ++bx)
        any = ink(bx, by);
    rects_inked += any;
    for (int by = std::max(0, r[1] - 2); by < std::min(int(kGuestBlocks), r[3] + 2); ++by)
      for (int bx = std::max(0, r[0] - 2); bx < std::min(int(kGuestBlocks), r[2] + 2); ++bx)
        near[size_t(by) * kGuestBlocks + bx] = 1;
  }
  size_t far = 0, far_inked = 0;
  for (uint32_t by = 0; by < kGuestBlocks; ++by)
    for (uint32_t bx = 0; bx < kGuestBlocks; ++bx)
      if (!near[size_t(by) * kGuestBlocks + bx]) {
        ++far;
        far_inked += ink(bx, by);
      }
  return count && rects_inked * 100 >= count * 98 && far && far_inked * 100 <= far * 2;
}

void Replace(uint8_t *base, uint32_t font, const std::vector<uint32_t> &glyphs) {
  if (Ld32(base, font + kFontWidth) != kGuest || Ld32(base, font + kFontHeight) != kGuest) {
    REXLOG_WARN("[hdfonts] font {:08X}: its atlas is {} x {}, not 1024 x 1024: the game's font is kept", font,
                Ld32(base, font + kFontWidth), Ld32(base, font + kFontHeight));
    return;
  }
  std::lock_guard lock(g_mutex);
  const std::string names[2] = {REXCVAR_GET(mf2_hd_font_condensed), REXCVAR_GET(mf2_hd_font_serif)};
  uint64_t ids[2];
  for (int f = 0; f < 2; ++f)
    if (!FontId(kRoot + names[f], ids[f])) {
      static bool told = false;
      if (!told)
        REXLOG_WARN("[hdfonts] {}{}: not there or not a TrueType font: the game's font is kept", kRoot, names[f]);
      told = true;
      return;
    }
  std::vector<gen::GlyphIn> in;
  std::vector<uint32_t> kept;
  std::vector<uint16_t> rects;
  std::vector<uint32_t> solids;
  in.reserve(glyphs.size());
  for (const uint32_t g : glyphs) {
    if (!Pointer(g))
      continue;
    const uint8_t which = base[g];
    if (which == 0 && Ld32(base, g + 4) == 1)
      solids.push_back(g);  // the solid block (font 0, character 1)
    if (which != 1 && which != 2)
      continue;
    in.push_back({which, Ld16(base, g + 2), Ld32(base, g + 4), LdF(base, g + 36)});
    kept.push_back(g);
    const int x = int16_t(Ld16(base, g + 8)), y = int16_t(Ld16(base, g + 10));
    const int w = int(LdF(base, g + 32) * 32.0f + 0.5f), h = int(LdF(base, g + 36) * 32.0f + 0.5f);
    if (w >= 3 && h >= 3 && x >= 0 && y >= 0 && x + w <= int(kGuest) && y + h <= int(kGuest))
      rects.insert(rects.end(), {uint16_t(x / 4), uint16_t(y / 4), uint16_t((x + w + 3) / 4), uint16_t((y + h + 3) / 4)});
  }
  auto made = std::make_unique<Made>();
  std::vector<gen::GlyphOut> out;
  gen::Stats stats;
  std::string why;
  const auto t0 = std::chrono::steady_clock::now();
  const uint64_t key = CacheKey(ids, in);
  const bool cached = ReadCache(key, in.size(), out, made->atlas, stats);
  if (!cached) {
    if (!FontsLocked())
      return;
    const std::vector<uint8_t> *fonts[2] = {&g_ttf[0], &g_ttf[1]};
    if (!gen::Generate(in, fonts, out, made->atlas, stats, &why)) {
      REXLOG_WARN("[hdfonts] font {:08X}: {}: the game's font is kept", font, why);
      return;
    }
    WriteCache(key, in.size(), out, made->atlas, stats);
  }
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  made->rects = std::move(rects);
  made->font.levels = gen::Atlas::kLevels;
  for (uint32_t l = 0; l < gen::Atlas::kLevels; ++l)
    made->font.level[l] = {made->atlas.level[l].data(), gen::Atlas::kSize >> l, gen::Atlas::kSize >> l};
  for (const uint32_t g : solids)  // the solid block's inside in the made atlas (its metrics the game's)
    for (int c = 0; c < 4; ++c)
      StF(base, g + 16 + 4 * c, stats.solid[c]);
  // The glyphs: their rectangles and metrics (the font's ascender and descender stay the game's).
  for (size_t i = 0; i < kept.size(); ++i) {
    const uint32_t g = kept[i];
    const gen::GlyphOut &o = out[i];
    if (!o.ok) {  // not in the font: nothing drawn, the game's advance
      for (uint32_t off : {16u, 20u, 24u, 28u, 32u, 36u})
        StF(base, g + off, 0.0f);
      continue;
    }
    St16(base, g + 8, uint16_t(o.x));
    St16(base, g + 10, uint16_t(o.y));
    St16(base, g + 12, o.xy_size);
    StF(base, g + 16, o.u0);
    StF(base, g + 20, o.v0);
    StF(base, g + 24, o.u1);
    StF(base, g + 28, o.v1);
    StF(base, g + 32, o.width);
    StF(base, g + 36, o.height);
    StF(base, g + 40, o.advance);
    StF(base, g + 44, o.bearing_x);
    StF(base, g + 48, o.bearing_y);
  }
  REXLOG_INFO("[hdfonts] font {:08X}: {} glyphs ({} distinct) {} {} and {} ({} not in them; {:.1f}x, {} of 4096 rows; "
              "{:.0f} ms, "
              "{}); the game's atlas to be drawn from them when Renut meets it",
              font, in.size(), stats.glyphs, cached ? "from the cache of" : "made from", REXCVAR_GET(mf2_hd_font_condensed),
              REXCVAR_GET(mf2_hd_font_serif), stats.missing, stats.scale, stats.used_rows, ms, CachePath(key));
  g_made.push_back(std::move(made));
}

}  // namespace

bool Active() {
  static const bool on = REXCVAR_GET(mf2_hd_fonts);
  return on;
}

const Font *Find(const uint8_t *data, bool tiled, uint32_t pitch_texels) {
  if (!Active() || !data || pitch_texels < kGuest)
    return nullptr;
  const uint64_t probe = RawProbe(data);
  {
    std::lock_guard lock(g_mutex);
    bool known = false, pending = false;
    for (const auto &m : g_made) {
      known |= m->probe == probe;
      pending |= !m->hash && !m->rects.empty();
    }
    if (!known && !pending)
      return nullptr;
  }
  const uint64_t hash = AtlasHash(data, tiled, pitch_texels);
  std::lock_guard lock(g_mutex);
  for (auto it = g_made.rbegin(); it != g_made.rend(); ++it)
    if ((*it)->hash == hash) {
      (*it)->probe = probe;
      return &(*it)->font;
    }
  // Not known: the atlases still to meet, checked against their tables.
  for (auto it = g_made.rbegin(); it != g_made.rend(); ++it) {
    Made &m = **it;
    if (m.hash || m.rects.empty() || !FitsTable(data, tiled, pitch_texels, m.rects))
      continue;
    m.hash = hash;
    m.probe = probe;
    REXLOG_INFO("[hdfonts] the game's font atlas ({:016X}, {}) drawn from the one made from the fonts", hash,
                tiled ? "tiled" : "linear");
    return &m.font;
  }
  return nullptr;
}

}  // namespace mf2::hd_fonts

// A table's insert: the glyphs the font's loading puts in its table, noted.
extern "C" REX_FUNC(sub_88593BA8) {
  using namespace mf2::hd_fonts;
  if (t_glyphs && ctx.r4.u32 == t_font + kFontTable)
    t_glyphs->push_back(Ld32(base, ctx.r5.u32 + 8));
  __imp__sub_88593BA8(ctx, base);
}

// The font's glyphs from its table: after the original, made from the fonts.
extern "C" REX_FUNC(sub_8859EC78) {
  using namespace mf2::hd_fonts;
  if (!Active())
    return __imp__sub_8859EC78(ctx, base);
  const uint32_t font = ctx.r3.u32;
  std::vector<uint32_t> glyphs;
  const uint32_t outer_font = t_font;
  std::vector<uint32_t> *outer = t_glyphs;
  t_font = font;
  t_glyphs = &glyphs;
  __imp__sub_8859EC78(ctx, base);
  t_font = outer_font;
  t_glyphs = outer;
  if (!glyphs.empty() && Pointer(font)) {
    const uint64_t r3 = ctx.r3.u64;
    Replace(base, font, glyphs);
    ctx.r3.u64 = r3;
  }
}
