// mf2_nx (2026-12-14, mf2_switch_controller): the Controls screen's controller as a Switch Pro Controller
// (mf2_switch_controller.cpp).
#pragma once

#include <cstdint>

namespace mf2 {

bool SwitchControllerActive();
// render/textures.cpp Upload, before a one-level texture's data is read (as SwitchButtonsPatch): Controller.dds.
void SwitchControllerPatch(uint8_t *data, uint32_t format, uint32_t width, uint32_t height, bool tiled,
                           uint32_t pitch_texels);
// cpu/mf2_native_zlib.cpp, after each inflate: 'len' bytes of decompressed SDS data at guest address 'ea' (the
// ControlsGamepad layout's widgets moved where it passes).
void SwitchControllerLayoutPatch(uint8_t *base, uint32_t strm, uint32_t ea, uint32_t len);

}  // namespace mf2
