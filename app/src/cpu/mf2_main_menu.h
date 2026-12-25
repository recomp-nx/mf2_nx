// mf2_nx (2026-12-14, mf2_main_menu_no_dlc): the main menu without DOWNLOADABLE CONTENT (mf2_main_menu.cpp).
#pragma once

#include <cstdint>

namespace mf2 {

// cpu/mf2_native_zlib.cpp, after each inflate: 'len' bytes of decompressed SDS data at guest address 'ea' (the main
// menu's DLC button hidden where its screen's resource passes; mf2_nx 2026-12-16: its Back (B) taken away and its prompt
// hidden).
void MainMenuPatch(uint8_t *base, uint32_t ea, uint32_t len);

}  // namespace mf2
