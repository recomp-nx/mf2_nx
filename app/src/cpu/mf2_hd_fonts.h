// mf2_nx (2026-12-18, mf2_hd_fonts): the game's font atlases drawn from the PC release's (mf2_hd_fonts.cpp).
#pragma once

#include <cstdint>

namespace mf2::hd_fonts {

// A level of the generated atlas: DXT1 blocks in rows of width / 4, little-endian words (the host's order).
struct Level {
  const uint8_t *data = nullptr;
  uint32_t width = 0, height = 0;
};
// The atlas made from the TrueType fonts: 4096 x 4096, then 2048 and 1024 (the game's atlas' size).
struct Font {
  uint32_t levels = 0;
  Level level[3];
};

bool Active();
// render/textures.cpp Create: a 1024 x 1024 DXT1 texture of one level (its base level in guest memory: tiled, or rows
// of pitch_texels): the atlas made for it (the game's font atlas whose glyphs were made from the fonts), or null.
const Font *Find(const uint8_t *data, bool tiled, uint32_t pitch_texels);

}  // namespace mf2::hd_fonts
