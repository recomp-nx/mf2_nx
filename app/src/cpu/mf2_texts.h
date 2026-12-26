// mf2 (2026-10-25): a language pack's texts in place of the game's (mf2_texts.cpp).
#pragma once

namespace mf2 {

// Once the config is loaded (Mf2App::OnPreSetup), after GlyphsInit (the texts are written with its characters).
void TextsInit();

}  // namespace mf2
