// mf2_nx (2026-12-18, mf2_hd_fonts): the font atlas made from TrueType fonts (mf2_hd_fonts_gen.cpp). No game or SDK
// code: the generation alone (tested on the PC with the game's glyph table).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mf2::hd_fonts::gen {

// A glyph of the game's table: its font (1 the condensed one, 2 the serif one), its size and character, and its
// height (pixels / 32; the capitals' height of its font and size is taken from 'H').
struct GlyphIn {
  uint8_t font = 0;
  uint16_t size = 0;
  uint32_t code = 0;
  float height = 0;
};
// What the game's glyph gets: its rectangle in the atlas (normalized), its metrics (pixels of its size / 32, as the
// game's table), and its rectangle in the game's 1024 x 1024 terms (x / y / the larger side, a quarter of the atlas').
struct GlyphOut {
  bool ok = false;  // false: the font has no such character (the glyph left empty)
  float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
  float width = 0, height = 0, advance = 0, bearing_x = 0, bearing_y = 0, ascender = 0, descender = 0;
  int16_t x = 0, y = 0;
  uint16_t xy_size = 0;
};
// An atlas: 4096 x 4096, then 2048 and 1024, DXT1 blocks in rows (little-endian words).
struct Atlas {
  static constexpr uint32_t kSize = 4096, kLevels = 3;
  std::vector<uint8_t> level[kLevels];
};
struct Stats {
  uint32_t glyphs = 0, missing = 0, used_rows = 0;  // glyphs: the distinct ones made
  float scale = 0;  // the atlas' pixels per pixel of a glyph's size (at most 4)
  // A solid block (the game's table's font 0, character 1: a 16 x 16 white square the game stretches into its boxes,
  // the main menu's selected line's black box among them): its inside, normalized (u0, v0, u1, v1).
  float solid[4] = {};
  double ms_raster = 0, ms_encode = 0;
};

// fonts[0]: the condensed font (font 1), fonts[1]: the serif one (font 2), each a TrueType file's bytes. False with
// why when a font cannot be read or the glyphs do not fit.
bool Generate(const std::vector<GlyphIn> &in, const std::vector<uint8_t> *fonts[2], std::vector<GlyphOut> &out,
              Atlas &atlas, Stats &stats, std::string *why);

}  // namespace mf2::hd_fonts::gen
