// mf2_nx (2026-12-18): the parsed objects of the GUI's skins that the port's code changes, as the skins' walk makes
// them (mf2_loading_text.cpp's hook of sub_8865FB30 notes them after each parse), instead of a search of the guest's
// heap (the user: "Yes", to the dialogs' message skin found that way). A skin's object: a vtable, +8 its type's name
// hash, +16 its name's (FNV-1, 64 bits).
#pragma once

#include <cstdint>

namespace mf2::gui_skins {

// The statictext skins noted.
enum class Skin { kControlerItem, kFaItem };

// The skin's parsed object (0: not parsed yet).
uint32_t Parsed(Skin skin);

}  // namespace mf2::gui_skins
