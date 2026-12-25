// mf2 (2026-10-25, mf2_switch_buttons): the game's button pictures as the Switch's (mf2_switch_buttons.cpp).
#pragma once

#include <cstdint>

namespace mf2 {

bool SwitchButtonsActive();
// Once the config is loaded (Mf2App::OnPreSetup), before the game's files are read. (mf2_nx, 2026-12-13: LR's
// controller picture, tex/controller.png and .ini, removed.)
void SwitchButtonsInit();
// render/textures.cpp Upload, before a one-level texture's data is read (Renut's format, GpuTextureFormat; a linear
// texture's pitch in texels). mf2_nx (2026-12-13): the GUI atlas (Default.dds).
void SwitchButtonsPatch(uint8_t *data, uint32_t format, uint32_t width, uint32_t height, bool tiled,
                        uint32_t pitch_texels);

}  // namespace mf2
