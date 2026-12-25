// mf2_nx (2026-12-16, mf2_press_start_plus): "Press START to continue" with the Switch's + (mf2_press_start.cpp).
#pragma once

#include <cstdint>

namespace mf2 {

bool PressStartActive();
// A level of the texture in guest memory: its storage (its rows pitch_texels wide, tiled as the texture) and where the
// level starts in it in blocks (a level in the packed tail).
struct PressStartLevel {
  uint8_t *data = nullptr;  // none: a level not in memory, left as it is
  uint32_t pitch_texels = 0;
  uint32_t x_blocks = 0, y_blocks = 0;
};
// render/textures.cpp Upload, before a 512x64 texture's data is read, whatever its levels: the start screen's text
// pictures (EDIT/xboxboot/xui_archive.xzp, start*.dds). True when it changed them (every level given).
bool PressStartPatch(uint32_t format, uint32_t width, uint32_t height, uint32_t level_count, bool tiled,
                     const PressStartLevel *levels);

}  // namespace mf2
