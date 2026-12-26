// mf2 (2026-10-25): the language of the port's own screens (the boot menu, the shader pre-pass, the in-game
// "Compiling shaders..." notice, the achievement popup's header).
// mf2_nx (2026-12-14): ten languages, the boot menu's kLanguages order: 0 English, 1 German, 2 French, 3 Spanish,
// 4 Italian, 5 Polish, 6 Czech, 7 Russian, 8 Japanese, 9 Korean (Mafia II's releases: EN-DE-IT, FR-ES, PL-CZ-RU and
// the Asian one). The boot menu sets mf2_ui_language to the chosen language's index (Czech has no Xbox 360 language,
// so the index cannot come from user_language); with none set, from the Xbox language. Korean is drawn with the
// system's Korean font (UseSystemFallbackFonts), Japanese with the standard font.
#pragma once

#include <cstdint>
#include <cstring>

#include <switch.h>

#include <rex/cvar.h>
#include <rex/system/flags.h>  // user_language

#include "renut_engine/gpu/nx_shaders/prepass_screen.h"  // SetFallbackFonts

REXCVAR_DECLARE(int32_t, mf2_ui_language);  // nx_shaders/boot_menu_switch.cpp

namespace renut::nxs {

constexpr int kUiLanguageCount = 10;
constexpr int kUiKorean = 9;

// The Xbox 360 language's index here (XLanguage: 1 English, 2 Japanese, 3 German, 4 French, 5 Spanish, 6 Italian,
// 7 Korean, 11 Polish, 12 Russian); any other: English.
inline int UiLanguageOfXbox(uint32_t xbox) {
  switch (xbox) {
  case 2: return 8;
  case 3: return 1;
  case 4: return 2;
  case 5: return 3;
  case 6: return 4;
  case 7: return 9;
  case 11: return 5;
  case 12: return 7;
  default: return 0;
  }
}

inline int UiLanguage() {
  const int32_t chosen = REXCVAR_GET(mf2_ui_language);
  if (chosen >= 0 && chosen < kUiLanguageCount)
    return chosen;
  return UiLanguageOfXbox(REXCVAR_GET(user_language));
}

// The language code's index here ("de", "fr-CA", "es-419", "ja", "ko", "ru", and codes libnx's list does not have:
// "pl", "cs"); -1: none.
inline int UiLanguageOfCode(const char *tag) {
  static constexpr struct {
    const char *code;
    int index;
  } kByTag[] = {{"en", 0}, {"de", 1}, {"fr", 2}, {"es", 3}, {"it", 4},
                {"pl", 5}, {"cs", 6}, {"ru", 7}, {"ja", 8}, {"ko", 9}};
  for (const auto &c : kByTag)
    if (tag[0] == c.code[0] && tag[1] == c.code[1] && (tag[2] == 0 || tag[2] == '-'))
      return c.index;
  return -1;
}

// The console's system language, for a screen shown before the settings are read (the applet-mode screen, before
// main); any language the port has no text for: English.
inline int SystemUiLanguage() {
  int index = 0;
  if (R_FAILED(setInitialize()))
    return 0;
  u64 code = 0;
  if (R_SUCCEEDED(setGetSystemLanguage(&code))) {
    char tag[9] = {};
    std::memcpy(tag, &code, 8);
    index = UiLanguageOfCode(tag);
    if (index < 0)
      index = 0;
  }
  setExit();
  return index;
}

// mf2_nx (2026-12-14): the system's Korean font, then its Simplified Chinese one, as the fallbacks of the text
// functions (prepass_screen.h): the standard font every screen of the port loads is the Japanese / Western one (Latin,
// Cyrillic, kana, kanji) and has no Hangul. pl has to be initialised by the caller and stay so while the text is drawn
// (the fonts are its shared memory); each place that initialises pl calls this again.
inline void UseSystemFallbackFonts() {
  PlFontData ko{}, zh{};
  const bool a = R_SUCCEEDED(plGetSharedFontByType(&ko, PlSharedFontType_KO));
  const bool b = R_SUCCEEDED(plGetSharedFontByType(&zh, PlSharedFontType_ChineseSimplified));
  SetFallbackFonts(a ? static_cast<const uint8_t *>(ko.address) : nullptr, a ? ko.size : 0,
                   b ? static_cast<const uint8_t *>(zh.address) : nullptr, b ? zh.size : 0);
  SetCjkFromFallbacks(false);
}
// Before plExit: the fallbacks' bytes go with pl's shared memory.
inline void ClearSystemFallbackFonts() { SetFallbackFonts(nullptr, 0, nullptr, 0); }

}  // namespace renut::nxs
