// mf2 (2026-10-25): boot_menu_switch.h.
//
// The menu draws on the shader pre-pass's screen (prepass_screen.h: the game's dashboard art and the system font)
// through libnx's framebuffer on the default window, which is free until the renderer makes its swapchain. One page:
//   Language       The game's languages, each in its own language. mf2_nx (2026-12-14): the list is the game's own:
//                  the sds folders in the assets with an info file (ScanGameLanguages: sds, sds_de, sds_it in the
//                  EN-DE-IT release; sds, sds_pl, sds_cz in PL-CZ-RU), of ten the port has texts for (English,
//                  Deutsch, Français, Español, Italiano, Polski, Čeština, Русский, 日本語, 한국어). The choice sets
//                  user_language (XGetLanguage, XConfig) and, for a folder chosen by its locale alone (Czech), the
//                  country, so the game's own rule picks its folder (GameValues); a first start takes the console's
//                  language where the game has it, else the plain sds folder's (the game's default).
//   Frame interval 1-4 refreshes a frame: mf2_frame_interval (frame_interval.h; the game's own 30 fps lock off,
//                  except for prerendered movies).
//   Resolution     1024x576 (the game's) or 1280x720 (mf2_render_720p, experimental). At 1280x720 nothing is
//                  upscaled: the upscaler is Off and cannot be changed.
//   Anti-aliasing  mf2_nx (2026-12-15): Off, Proprietary (the game's own edge AA, mf2_edge_aa), SMAA (mf2_smaa,
//                  render/smaa.cpp: SMAA 1x after the game's final pass, its own edge AA off; MSAA 2x was here until
//                  2026-12-15, the user: "remove msaa and implement smaa"). mf2 (2026-11-07): or FSR 3.1 (mf2_fsr3, render/fsr3.cpp: the scene's
//                  motion vectors): temporal anti-aliasing at 1280x720, and the upscale too at 1024x576, where the
//                  Upscaler row then shows FSR 3.1 and cannot be changed.
//   Upscaler       Lanczos (mf2_renut_upscale_filter 1) or FSR 1 (3) where the picture is enlarged, bilinear (4)
//                  where it is reduced or kept (2026-11-08: Bilinear is no longer a choice of its own).
//                  At 1280x720 the upscale draw is 1:1: the row shows Off (bilinear does the copy).
// mf2 (2026-11-07): the main page is Language, Handheld settings, Docked settings, Achievements, Reset, Start (since
// 2026-12-02 with Shared graphics settings after Docked settings, see below); the
// rows above (Frame interval to Upscaler) are on each mode's page, Resolution also 1600x900 and 1920x1080
// (mf2_render_height). Docked on a 1080p TV the output is 1920x1080 (render/graphics_options.cpp), except with a
// 1280x720 scene. The page of the mode the console starts
// the game in (Reverse-NX's when its overlay rules) is applied; the output follows docking live.
// mf2 (2026-12-02): Anti-aliasing and Upscaler are no longer on the two modes' pages but on a page of their own,
// "Shared graphics settings", below Docked settings: one choice for both modes (the user: the page applied is the
// start's and docking in play does not change it, so FSR 3.1 chosen for the dock alone never ran after docking; one
// anti-aliasing for both also leaves the pre-pass one set of shader forms). The modes' pages keep Frame interval,
// Resolution and Dynamic resolution.
// mf2 (2026-12-02, later): the modes' pages follow the console in play (the user: "make docked/handheld
// separate settings working when docking/undocking"). Apply hands both pages to renut_engine/console_mode.h; the
// mode is read once a frame and its page's frame interval, resolution and dynamic resolution rule from that frame
// on (render/dynamic_resolution.cpp). The game's scene has one size for the whole run: the larger of the two pages'
// resolutions (mf2_render_height); the page with the smaller one draws its part of it.
// Settings file: mf2_settings.ini next to the NRO, "key = value" lines (language, aa, upscaler, and for each
// mode handheld_ / docked_ interval, resolution, dynres). Applied at every start, over mf2.toml's values of
// the same options.
// mf2 (2026-10-28): an Achievements row opens a page of two lists, the unlocked achievements and all of them
// (the locked ones dimmed), on the background without the logo. The names come from <user data>/achievements/
// names.toml, which the game writes at each start from default.xex (backend/achievement_popup.cpp: none before the
// game has run once), a language pack's achievements.toml over them; the unlocked ones from the runtime's
// <user data>/achievements/<title id>.toml.
// mf2 (2026-12-05): a Debug settings row (after Achievements) opens a page whose row "Check game files" reads
// every file named in the assets folder's mf2_hashes.txt and compares its MD5 with the list's
// (asset_check.h): the result page counts them as Correct, Wrong and Missing, each opening the list of its files.
// Its second row, "Logging options", turns the log's flags on and off (kLogFlags: log_diagnostics, the game's own log,
// the texture and burst logs, log_verbose, log_noisy) for this run, and writes them into mf2.toml when the page
// is left (log_verbose takes effect from the next start: the log is set up before the menu).
// Its third row, "Frame dump", does the same for the frame dump (kDumpOptions: mf2_frame_dump on / off, textures
// on / off; LR has no options for the frames a dump takes or the textures' size limit).
// The menu's own text follows the Language row (kStrings: English, German, Italian).
// mf2 (2026-10-25): the Language row also lists the language packs in sdmc:/switch/mf2_nx/lang (each zip's
// language.ini name, cpu/mf2_lang_pack.h): choosing one sets mf2_lang to it and the game's language to the
// pack's base; the menu's text is then the pack's [port] menu_* strings (its base language's where one is missing).
#include "renut_engine/gpu/nx_shaders/boot_menu_switch.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

#include <switch.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/flags.h>  // user_language
#include <rex/ui/switch_saltynx.h>  // mf2 (2026-11-07): Reverse-NX's mode (BaseMode)

#include "renut_engine/console_mode.h"  // mf2 (2026-12-02): both modes' pages for the run
#include "renut_engine/gpu/mf2_renut_tuning.h"  // NextToExecutable
#include "renut_engine/gpu/nx_shaders/asset_check.h"  // mf2 (2026-12-05): Debug settings, Check game files
#include "renut_engine/gpu/nx_shaders/archive_repack.h"  // mf2_nx (2026-12-15): Game archives
#include "renut_engine/gpu/nx_shaders/early_exit.h"
#include "renut_engine/gpu/nx_shaders/prepass_screen.h"
#include "renut_engine/gpu/nx_shaders/ui_language.h"  // mf2_nx (2026-12-14): the index, the Korean font
#include "cpu/mf2_lang_pack.h"  // mf2 (2026-10-25): language packs
#include <toml++/toml.hpp>  // mf2 (2026-10-28): the achievement lists

REXCVAR_DECLARE(int32_t, mf2_frame_interval);        // renut_engine/frame_interval.cpp
REXCVAR_DECLARE(bool, mf2_render_720p);              // cpu/mf2_render_resolution.cpp
REXCVAR_DECLARE(bool, mf2_diag_msaa_off);
REXCVAR_DECLARE(int32_t, mf2_renut_upscale_filter);  // render/draw.cpp
REXCVAR_DECLARE(int32_t, mf2_fsr3);                   // render/fsr3.cpp (2026-11-07: Anti-aliasing FSR 3.1)
REXCVAR_DECLARE(bool, mf2_edge_aa);                   // render/draw.cpp (mf2_nx 2026-12-14: Anti-aliasing Proprietary)
REXCVAR_DECLARE(bool, mf2_smaa);  // render/smaa.cpp (mf2_nx 2026-12-15: Anti-aliasing SMAA)
REXCVAR_DECLARE(bool, mf2_deko3d_draw_kicks);  // mf2_renut_tuning.cpp (mf2_nx 2026-12-15: set by the options)
REXCVAR_DECLARE(std::string, mf2_lang);              // cpu/mf2_lang_pack.cpp
REXCVAR_DECLARE(int32_t, mf2_diag_output);            // render/graphics_options.cpp (2026-11-07)
REXCVAR_DECLARE(int32_t, mf2_render_height);         // cpu/mf2_render_resolution.cpp (2026-11-07)
REXCVAR_DECLARE(int32_t, mf2_drs);                    // render/dynamic_resolution.cpp (2026-11-07)
REXCVAR_DECLARE(int32_t, mf2_drs_min);                // render/dynamic_resolution.cpp (2026-11-08)
// mf2 (2026-12-05): the Logging options page's flags.
REXCVAR_DECLARE(bool, log_diagnostics);             // sdk/src/system/xobject.cpp
REXCVAR_DECLARE(bool, mf2_diag_game_log);   // cpu/mf2_game_log.cpp
REXCVAR_DECLARE(bool, mf2_diag_log);        // render/textures.cpp
REXCVAR_DECLARE(bool, mf2_diag_burst_log);  // render/draw.cpp
REXCVAR_DECLARE(bool, log_verbose);                 // sdk/src/core/logging.cpp
REXCVAR_DECLARE(bool, log_noisy);                   // sdk/src/core/logging.cpp
// mf2 (2026-12-05): the Frame dump page's.
REXCVAR_DECLARE(bool, mf2_frame_dump);                     // render/draw.cpp
REXCVAR_DECLARE(bool, mf2_frame_dump_textures);            // render/draw.cpp
// mf2 (2026-11-01): diagnostic: the game paces itself as on the console (mf2_frame_interval 0), whatever the
// menu's Frame interval says.
REXCVAR_DEFINE_BOOL(mf2_diag_game_frame_lock, false, "Game/Diagnostics",
                    "Diagnostic: the game's own 30 fps lock, as on the console (mf2_frame_interval 0), over the boot "
                    "menu's Frame interval")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_BOOL(mf2_diag_boot_menu, false, "Game/Diagnostics",
                    "Opens the boot menu at every start, as A held does (a remote controller's A is not seen there)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// mf2_nx (2026-12-14): the language of the port's own screens (ui_language.h's index), set by Apply.
REXCVAR_DEFINE_INT32(mf2_ui_language, -1, "Game",
                     "The language of the port's own screens (ui_language.h's index: the boot menu sets it; -1: from "
                     "user_language)");
REXCVAR_DEFINE_BOOL(mf2_diag_all_languages, false, "Game/Diagnostics",
                    "Diagnostic: the boot menu's Language row also offers the languages the game's files do not have "
                    "(to check the menu's texts; the game then takes its default language)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace renut::nxs {

namespace {

// mf2 (2026-11-07): the graphics settings of one console mode (the Handheld and Docked settings pages).
struct Profile {
  int interval = 2;   // 1-4
  // mf2 (2026-11-10): 1 by default: FF XIII-2's own 3D scene is 1280x720 (its start-up parameters, sub_82913BA8:
  // +24/+28 1280 x 720, where FF XIII's had 1024 x 576).
  int resolution = 1; // kResolutions: 0 = 1024x576, 1 = 1280x720, 2 = 1600x900, 3 = 1920x1080
  // mf2 (2026-11-07): dynamic resolution (mf2_drs): 0 off, else its lowest height in percent of the
  // Resolution's (mf2_drs_min; kDynresChoices). 2026-11-08: the player picks the lowest. 2026-11-09: off by
  // default (the defaults are the game's own: FF XIII-2's 1280x720 scene, MSAA 2x, Lanczos, no dynamic resolution).
  // 2026-12-06 (the user): 50 by default in both modes (1280x720 with dynamic resolution down to 50 %).
  int dynres = 50;
};
constexpr int kHandheld = 0, kDocked = 1;
constexpr const char *kModeKeys[] = {"handheld", "docked"};

struct Settings {
  int language = 0;   // index into Choices() (kLanguages, then the language packs)
  Profile mode[2];    // kHandheld, kDocked: the one of the mode the console is in rules (2026-12-02: in play too, console_mode.h)
  // mf2 (2026-12-02): the Shared graphics settings page, for both modes (each mode's own until then).
  int aa = 1;         // mf2_nx (2026-12-14): 0 off, 1 Proprietary, 2 SMAA (2026-12-15; was MSAA 2x), 3 FSR 3.1 (kAa)
  // 1 Lanczos (the default), 2 FSR 1: each where the picture is enlarged, bilinear where it is reduced or kept
  // (render/draw.cpp). 2026-11-08: no Bilinear choice any more (a file's "bilinear" reads as Lanczos).
  int upscaler = 1;
};
constexpr int kShared = 2;  // the Shared graphics settings page (after kHandheld and kDocked)


struct Language {
  const char *key;
  const char *name;     // in its own language
  uint32_t xbox;        // XLanguage (0: none, Czech)
  const char *info_id;  // the game's name for it: <props><id> of its sds folder's info file
};
// mf2_nx (2026-12-14): every language of Mafia II's releases (EN-DE-IT, FR-ES, PL-CZ-RU and the Asian one), in the
// order of the texts' tables and of ui_language.h's index. The Language row offers those the game's files have
// (ScanGameLanguages).
constexpr Language kLanguages[] = {
    {"english", "English", 1, "English"},       {"german", "Deutsch", 3, "German"},
    {"french", "Français", 4, "French"},        {"spanish", "Español", 5, "Spanish"},
    {"italian", "Italiano", 6, "Italian"},      {"polish", "Polski", 11, "Polish"},
    {"czech", "Čeština", 0, "Czech"},           {"russian", "Русский", 12, "Russian"},
    {"japanese", "日本語", 2, "Japanese"},       {"korean", "한국어", 7, "Korean"},
};
constexpr int kLanguageCount = int(sizeof(kLanguages) / sizeof(kLanguages[0]));
static_assert(kLanguageCount == kUiLanguageCount, "ui_language.h's index is kLanguages' order");
constexpr const char *kResolutions[] = {"1024x576", "1280x720", "1600x900", "1920x1080"};
constexpr int32_t kResolutionHeights[] = {576, 720, 900, 1080};  // mf2_render_height
// mf2 (2026-11-07): above 1280x720 with the game's EDRAM tiling and, at 1920x1080, its render target pool made
// larger (cpu/mf2_render_resolution.cpp).
// mf2 (2026-11-10): 1600x900 and 1920x1080 off the menu until their hooks (the EDRAM tiling, the render pool:
// cpu/mf2_render_resolution.cpp) are found in FF XIII-2; a settings file's value above them reads as 1280x720.
// mf2 (2026-11-11): on the menu again (the start-up parameters and the pool: render_resolution.cpp; the pre-made
// target lookup's fallback), as in FNXF XIII-2.
constexpr int kResolutionCount = 4, kResolutionMenuCount = 4;
// mf2_nx (2026-12-14): Mafia II's four (the user): Off, Proprietary (the game's own edge AA, the default), SMAA and
// FSR 3.1, one at a time. mf2_nx (2026-12-15): SMAA in MSAA 2x's place (the user: "remove msaa and implement smaa").
// A settings file's older keys: "msaa" (FNXF's "the game's own") reads as Proprietary, MSAA 2x's "msaa2x" (and
// FNXF's "msaa4" / "msaa8") as SMAA.
constexpr const char *kAa[] = {"Off", "Original", "SMAA", "FSR 3.1"};  // the log's (the menu's: Strings)
constexpr const char *kAaKeys[] = {"off", "proprietary", "smaa", "fsr3"};
constexpr int kAaCount = 4;
constexpr int kAaProprietary = 1, kAaSmaa = 2;
constexpr int kAaFsr3 = 3;  // mf2_nx (2026-12-15): FSR 3.1; since 2026-12-19 it upscales a lower resolution too
// mf2_nx (2026-12-15): every option Mafia II has: the game renders at the chosen resolution
// (cpu/mf2_scene_size.cpp, as LR), dynamic resolution (LR's levels), the Upscaler at the scan-out (Lanczos-2, FSR 1:
// EASU and RCAS), SMAA (render/smaa.cpp, after the final pass), FSR 3.1 (anti-aliasing at the scene's size). The
// flags stay for an option a later finding may have to dim again (its value fixed by Available()).
constexpr bool kAaAvailable[kAaCount] = {true, true, true, true};
constexpr bool kResolutionsAvailable = true, kDynresAvailable = true, kUpscalerAvailable = true;
// The settings as Mafia II can apply them.
void Available(Settings &s) {
  if (s.aa < 0 || s.aa >= kAaCount || !kAaAvailable[s.aa])
    s.aa = kAaProprietary;
  for (Profile &p : s.mode) {
    if (!kResolutionsAvailable)
      p.resolution = 1;
    if (!kDynresAvailable)
      p.dynres = 0;
  }
}
constexpr const char *kUpscalers[] = {"Bilinear", "Lanczos", "FSR 1"};  // the log's names (the menu's: Strings)
constexpr const char *kUpscalerKeys[] = {"bilinear", "lanczos", "fsr1"};
// mf2 (2026-11-08): the Dynamic resolution row's choices: its lowest height (percent), 50 the lowest; Right
// raises it, and past 90 is off (the full height always).
constexpr int kDynresChoices[] = {50, 60, 70, 80, 90, 0};
constexpr int kDynresCount = int(sizeof(kDynresChoices) / sizeof(kDynresChoices[0]));
int DynresIndex(int value) {
  for (int i = 0; i < kDynresCount; i++)
    if (kDynresChoices[i] == value)
      return i;
  return 2;  // 70
}
// A settings file's value: "off", "on" (2026-11-07's files: 70), or a percent (the nearest choice, 50 at least).
int DynresFromText(const std::string &v) {
  if (v == "off")
    return 0;
  const int pct = std::atoi(v.c_str());
  if (v == "on" || pct <= 0)
    return 70;
  int best = 50;
  for (int c : kDynresChoices)
    if (c && std::abs(c - pct) < std::abs(best - pct))
      best = c;
  return best;
}

// mf2 (2026-10-25): the menu's text in each language of kLanguages (same order), shown in the language selected
// on the Language row as it changes.
struct Strings {
  const char *title, *language, *interval, *resolution, *aa, *upscaler, *start, *off, *bilinear;
  const char *interval_value;  // printf format: the interval, then its frame rate at 60 Hz
  const char *note_language, *note_interval, *note_res_576, *note_res_720, *note_aa_off, *note_aa_msaa;
  const char *note_up_720, *note_up_bilinear, *note_up_lanczos, *note_up_fsr1, *note_start;
  const char *footer;  // two lines
  const char *reset, *note_reset;  // mf2 (2026-10-25): "Reset settings"
  const char *note_aa_fsr3, *note_up_fsr3;  // mf2 (2026-11-07): Anti-aliasing FSR 3.1, and the Upscaler row with it
  // mf2 (2026-11-07): the Handheld / Docked settings pages.
  const char *handheld, *docked, *note_handheld, *note_docked, *current;
  // mf2 (2026-11-07): Resolution 1600x900 and 1920x1080, and the Upscaler row above 1280x720.
  const char *note_res_900, *note_res_1080, *note_up_hi;
  const char *note_up_tv;  // mf2 (2026-11-07): appended on the Docked page at 1280x720 and 1600x900
  const char *note_up_down_tv;  // mf2 (2026-11-07): the Docked page at 1920x1080 (scaled down on a 720p TV)
  const char *sub_footer;
  const char *dynres, *on, *note_dynres;  // mf2 (2026-11-07): the Dynamic resolution row
  const char *shared, *note_shared;       // mf2 (2026-12-02): the Shared graphics settings row and page
  // mf2_nx (2026-12-14): the Anti-aliasing row's "Proprietary" (Mafia II's own edge AA; its note: note_aa_msaa) and
  // SMAA's note (mf2_nx 2026-12-15; MSAA 2x's until then). mf2_nx (2026-12-16, the user): shown as "Original", its
  // note "FXAA based, limited only to edges." (the field, its language-pack key and the settings key keep the old name).
  const char *aa_proprietary, *note_aa_smaa;
  // mf2_nx (2026-12-14): the note of an option Mafia II does not have yet (its row dimmed, the value fixed).
  const char *not_available;
};
constexpr Strings kStrings[] = {
    {   // English
        "Settings", "Language", "Frame interval", "Resolution", "Anti-aliasing", "Upscaler",
        "Start the game", "Off", "Bilinear", "%d  (%d fps at 60 Hz)",
        "The game's text and menus.",
        "Display refreshes a frame: 1 = every refresh. Prerendered movies always play at 30 fps.",
        "Experimental: the 3D scene at 1024x576, below the game's own: about 36% less GPU work, upscaled to the output.",
        "The game's own 3D resolution.",
        "No anti-aliasing.", "FXAA based, limited only to edges.",
        "Not used at 1280x720.", "Bilinear: the cheapest, softer than the others.",
        "Lanczos when the picture is enlarged, bilinear when it is reduced.",
        "AMD FSR 1 when the picture is enlarged, bilinear when it is reduced.",
        "Saves these settings and starts the game.",
        "Up / Down: choose · A: open · Left / Right: change · +: start the game\n"
        "Hold A while the game starts to open this menu again.",
        "Reset settings", "Puts every setting back to its default (the language stays).",
        "AMD FSR 3.1: temporal anti-aliasing; it also upscales a lower resolution to the output.",
        "Done by FSR 3.1 (Anti-aliasing).",
        "Handheld settings", "Docked settings",
        "Graphics used when the game starts in handheld mode.",
        "Graphics used when the game starts docked (on a TV).",
        " The console is in this mode now.",
        "Experimental: the 3D scene at 1600x900, about 2.4x the GPU work of 1024x576. Best on a 1080p TV.",
        "Experimental: the 3D scene at 1920x1080, about 3.5x the GPU work of 1024x576. Best on a 1080p TV.",
        "Bilinear at this resolution.",
        " Used only when the console's TV resolution is 1080p.",
        "Bilinear, used only when the console's TV resolution is 720p (the picture is scaled down).",
        "Up / Down: choose \xC2\xB7 Left / Right: change \xC2\xB7 B: back",
        "Dynamic resolution", "On",
        "Lowers the 3D resolution in gameplay (down to the % shown) to keep the frame rate. Off: never.",
        "Shared graphics settings", "Graphics used in both modes: anti-aliasing and the upscaler.",
        "Original",
        "SMAA (subpixel morphological anti-aliasing) on the 3D picture, in place of the game's own.",
        "Not available in Mafia II yet.",
    },
    {   // Deutsch
        "Einstellungen", "Sprache", "Bildintervall", "Auflösung", "Kantenglättung",
        "Hochskalierung", "Spiel starten", "Aus", "Bilinear", "%d  (%d fps bei 60 Hz)",
        "Texte und Menüs des Spiels.",
        "Bildschirmaktualisierungen pro Bild: 1 = jede Aktualisierung. Vorgerenderte Filme laufen immer mit 30 fps.",
        "Experimentell: die 3D-Szene in 1024x576, unter der des Spiels: etwa 36 % weniger GPU-Last, auf die Ausgabe hochskaliert.",
        "Die originale 3D-Auflösung des Spiels.",
        "Keine Kantenglättung.", "Auf FXAA basierend, nur auf Kanten beschränkt.",
        "Bei 1280x720 nicht verwendet.", "Bilinear: am sparsamsten, weicher als die anderen.",
        "Lanczos beim Vergrößern des Bildes, bilinear beim Verkleinern.",
        "AMD FSR 1 beim Vergrößern des Bildes, bilinear beim Verkleinern.",
        "Speichert diese Einstellungen und startet das Spiel.",
        "Oben / Unten: auswählen · A: öffnen · Links / Rechts: ändern · +: Spiel starten\n"
        "A beim Spielstart gedrückt halten, um dieses Menü erneut zu öffnen.",
        "Einstellungen zurücksetzen", "Setzt alle Einstellungen auf ihre Standardwerte zurück (die Sprache bleibt).",
        "AMD FSR 3.1: temporale Kantenglättung; skaliert eine niedrigere Auflösung auch auf die Ausgabe hoch.",
        "Übernimmt FSR 3.1 (Kantenglättung).",
        "Handheld-Einstellungen", "TV-Modus-Einstellungen",
        "Grafik, wenn das Spiel im Handheld-Modus startet.",
        "Grafik, wenn das Spiel im TV-Modus (angedockt) startet.",
        " Die Konsole ist gerade in diesem Modus.",
        "Experimentell: die 3D-Szene in 1600x900, etwa die 2,4-fache GPU-Last von 1024x576. Am besten an einem 1080p-Fernseher.",
        "Experimentell: die 3D-Szene in 1920x1080, etwa die 3,5-fache GPU-Last von 1024x576. Am besten an einem 1080p-Fernseher.",
        "Bei dieser Auflösung bilinear.",
        " Nur wenn die TV-Auflösung der Konsole 1080p ist.",
        "Bilinear, nur wenn die TV-Auflösung der Konsole 720p ist (das Bild wird verkleinert).",
        "Oben / Unten: auswählen \xC2\xB7 Links / Rechts: ändern \xC2\xB7 B: zurück",
        "Dynamische Auflösung", "An",
        "Senkt die 3D-Auflösung im Spiel (bis zum gezeigten %), um die Bildrate zu halten. Aus: nie.",
        "Gemeinsame Grafikeinstellungen", "Grafik für beide Modi: Kantenglättung und Hochskalierung.",
        "Original",
        "SMAA (subpixel-morphologische Kantenglättung) auf dem 3D-Bild statt der des Spiels.",
        "In Mafia II noch nicht verfügbar.",
    },
    {   // Français (mf2_nx, 2026-12-14)
        "Paramètres",
        "Langue",
        "Intervalle d'image",
        "Résolution",
        "Anticrénelage",
        "Mise à l'échelle",
        "Lancer le jeu",
        "Désactivé",
        "Bilinéaire",
        "%d  (%d i/s à 60 Hz)",
        "Les textes et les menus du jeu.",
        "Rafraîchissements de l'écran par image : 1 = à chaque rafraîchissement. Les vidéos "
        "précalculées sont toujours lues à 30 i/s.",
        "Expérimental : la scène 3D en 1024x576, sous celle du jeu : environ 36 % de travail GPU en "
        "moins, mise à l'échelle de la sortie.",
        "La résolution 3D d'origine du jeu.",
        "Pas d'anticrénelage.",
        "Basé sur le FXAA, limité aux seuls contours.",
        "Non utilisée en 1280x720.",
        "Bilinéaire : le moins coûteux, plus doux que les autres.",
        "Lanczos quand l'image est agrandie, bilinéaire quand elle est réduite.",
        "AMD FSR 1 quand l'image est agrandie, bilinéaire quand elle est réduite.",
        "Enregistre ces paramètres et lance le jeu.",
        "Haut / Bas : choisir · A : ouvrir · Gauche / Droite : modifier · + : lancer le jeu\n"
        "Maintenez A au lancement du jeu pour rouvrir ce menu.",
        "Réinitialiser les paramètres",
        "Remet tous les paramètres à leur valeur par défaut (la langue est conservée).",
        "AMD FSR 3.1 : anticrénelage temporel ; agrandit aussi une résolution plus basse à celle de sortie.",
        "Assurée par FSR 3.1 (Anticrénelage).",
        "Paramètres mode portable",
        "Paramètres mode TV",
        "Graphismes utilisés quand le jeu démarre en mode portable.",
        "Graphismes utilisés quand le jeu démarre en mode TV (sur la station d'accueil).",
        " La console est dans ce mode actuellement.",
        "Expérimental : la scène 3D en 1600x900, environ 2,4 fois le travail GPU du 1024x576. Idéal "
        "sur un téléviseur 1080p.",
        "Expérimental : la scène 3D en 1920x1080, environ 3,5 fois le travail GPU du 1024x576. Idéal "
        "sur un téléviseur 1080p.",
        "Bilinéaire à cette résolution.",
        " Seulement si la résolution TV de la console est 1080p.",
        "Bilinéaire, seulement si la résolution TV de la console est 720p (l'image est réduite).",
        "Haut / Bas : choisir · Gauche / Droite : modifier · B : retour",
        "Résolution dynamique",
        "Activée",
        "Baisse la résolution 3D en jeu (jusqu'au % indiqué) pour tenir la fréquence d'images. "
        "Désactivée : jamais.",
        "Paramètres graphiques communs",
        "Graphismes utilisés dans les deux modes : anticrénelage et mise à l'échelle.",
        "Original",
        "SMAA (anticrénelage morphologique sous-pixel) sur l'image 3D, à la place de celui du jeu.",
        "Pas encore disponible dans Mafia II.",
    },
    {   // Español (mf2_nx, 2026-12-14)
        "Ajustes",
        "Idioma",
        "Intervalo de fotogramas",
        "Resolución",
        "Suavizado de bordes",
        "Escalado",
        "Iniciar el juego",
        "Desactivado",
        "Bilineal",
        "%d  (%d fps a 60 Hz)",
        "Los textos y menús del juego.",
        "Refrescos de pantalla por fotograma: 1 = cada refresco. Los vídeos prerrenderizados siempre "
        "se reproducen a 30 fps.",
        "Experimental: la escena 3D a 1024x576, por debajo de la del juego: alrededor de un 36 % menos "
        "de carga de GPU, escalada a la de salida.",
        "La resolución 3D original del juego.",
        "Sin suavizado de bordes.",
        "Basado en FXAA, limitado solo a los bordes.",
        "No se usa a 1280x720.",
        "Bilineal: el más ligero, más suave que los demás.",
        "Lanczos al ampliar la imagen, bilineal al reducirla.",
        "AMD FSR 1 al ampliar la imagen, bilineal al reducirla.",
        "Guarda estos ajustes e inicia el juego.",
        "Arriba / Abajo: elegir · A: abrir · Izquierda / Derecha: cambiar · +: iniciar el juego\n"
        "Mantén pulsado A al iniciar el juego para volver a abrir este menú.",
        "Restablecer ajustes",
        "Devuelve todos los ajustes a sus valores predeterminados (el idioma se mantiene).",
        "AMD FSR 3.1: suavizado temporal; también escala una resolución menor a la de salida.",
        "Lo hace FSR 3.1 (Suavizado de bordes).",
        "Ajustes modo portátil",
        "Ajustes modo TV",
        "Gráficos usados cuando el juego se inicia en modo portátil.",
        "Gráficos usados cuando el juego se inicia en modo TV (en la base).",
        " La consola está ahora en este modo.",
        "Experimental: la escena 3D a 1600x900, unas 2,4 veces la carga de GPU de 1024x576. Mejor en "
        "un televisor 1080p.",
        "Experimental: la escena 3D a 1920x1080, unas 3,5 veces la carga de GPU de 1024x576. Mejor en "
        "un televisor 1080p.",
        "Bilineal a esta resolución.",
        " Solo si la resolución de TV de la consola es 1080p.",
        "Bilineal, solo si la resolución de TV de la consola es 720p (la imagen se reduce).",
        "Arriba / Abajo: elegir · Izquierda / Derecha: cambiar · B: volver",
        "Resolución dinámica",
        "Activada",
        "Baja la resolución 3D en el juego (hasta el % indicado) para mantener los fps. Desactivada: "
        "nunca.",
        "Ajustes gráficos comunes",
        "Gráficos usados en ambos modos: suavizado de bordes y escalado.",
        "Original",
        "SMAA (suavizado morfológico de subpíxel) en la imagen 3D, en lugar del propio del juego.",
        "Aún no disponible en Mafia II.",
    },
    {   // Italiano
        "Impostazioni", "Lingua", "Intervallo fotogrammi", "Risoluzione", "Anti-aliasing",
        "Upscaling", "Avvia il gioco", "Disattivato", "Bilineare", "%d  (%d fps a 60 Hz)",
        "I testi e i menu del gioco.",
        "Aggiornamenti dello schermo per fotogramma: 1 = ogni aggiornamento. I filmati pre-renderizzati sono "
        "sempre a 30 fps.",
        "Sperimentale: la scena 3D a 1024x576, sotto quella del gioco: circa il 36% di lavoro GPU in meno, con upscaling a quella di uscita.",
        "La risoluzione 3D originale del gioco.",
        "Nessun anti-aliasing.", "Basato su FXAA, limitato ai soli bordi.",
        "Non usato a 1280x720.", "Bilineare: il più leggero, più morbido degli altri.",
        "Lanczos quando l'immagine viene ingrandita, bilineare quando viene ridotta.",
        "AMD FSR 1 quando l'immagine viene ingrandita, bilineare quando viene ridotta.",
        "Salva queste impostazioni e avvia il gioco.",
        "Su / Giù: scegli · A: apri · Sinistra / Destra: cambia · +: avvia il gioco\n"
        "Tieni premuto A all'avvio del gioco per riaprire questo menu.",
        "Ripristina impostazioni", "Riporta tutte le impostazioni ai valori predefiniti (la lingua resta invariata).",
        "AMD FSR 3.1: anti-aliasing temporale; scala anche una risoluzione inferiore a quella di uscita.",
        "Lo esegue FSR 3.1 (Anti-aliasing).",
        "Impostazioni modalità portatile", "Impostazioni modalità TV",
        "Grafica usata quando il gioco si avvia in modalità portatile.",
        "Grafica usata quando il gioco si avvia in modalità TV (nella base).",
        " La console è ora in questa modalità.",
        "Sperimentale: la scena 3D a 1600x900, circa 2,4 volte il lavoro GPU di 1024x576. Ideale su un televisore 1080p.",
        "Sperimentale: la scena 3D a 1920x1080, circa 3,5 volte il lavoro GPU di 1024x576. Ideale su un televisore 1080p.",
        "Bilineare a questa risoluzione.",
        " Solo se la risoluzione TV della console è 1080p.",
        "Bilineare, solo se la risoluzione TV della console è 720p (l'immagine viene ridotta).",
        "Su / Giù: scegli \xC2\xB7 Sinistra / Destra: cambia \xC2\xB7 B: indietro",
        "Risoluzione dinamica", "Attivata",
        "Abbassa la risoluzione 3D in gioco (fino alla % indicata) per mantenere il frame rate. Disattivata: mai.",
        "Impostazioni grafiche comuni", "Grafica usata in entrambe le modalità: anti-aliasing e upscaling.",
        "Originale",
        "SMAA (anti-aliasing morfologico subpixel) sull'immagine 3D, al posto di quello del gioco.",
        "Non ancora disponibile in Mafia II.",
    },
    {   // Polski (mf2_nx, 2026-12-14)
        "Ustawienia",
        "Język",
        "Interwał klatek",
        "Rozdzielczość",
        "Wygładzanie krawędzi",
        "Skalowanie",
        "Uruchom grę",
        "Wyłączone",
        "Dwuliniowe",
        "%d  (%d kl./s przy 60 Hz)",
        "Teksty i menu gry.",
        "Odświeżenia ekranu na klatkę: 1 = każde odświeżenie. Filmy zawsze odtwarzane są w 30 kl./s.",
        "Eksperymentalne: scena 3D w 1024x576, poniżej rozdzielczości gry: około 36% mniej pracy GPU, "
        "skalowana do wyjściowej.",
        "Oryginalna rozdzielczość 3D gry.",
        "Bez wygładzania krawędzi.",
        "Oparte na FXAA, ograniczone tylko do krawędzi.",
        "Nieużywane w 1280x720.",
        "Dwuliniowe: najtańsze, bardziej miękkie od pozostałych.",
        "Lanczos przy powiększaniu obrazu, dwuliniowe przy zmniejszaniu.",
        "AMD FSR 1 przy powiększaniu obrazu, dwuliniowe przy zmniejszaniu.",
        "Zapisuje te ustawienia i uruchamia grę.",
        "Góra / Dół: wybór · A: otwórz · Lewo / Prawo: zmiana · +: uruchom grę\n"
        "Przytrzymaj A podczas uruchamiania gry, aby ponownie otworzyć to menu.",
        "Przywróć ustawienia domyślne",
        "Przywraca domyślne wartości wszystkich ustawień (język pozostaje).",
        "AMD FSR 3.1: wygładzanie czasowe; skaluje też niższą rozdzielczość do wyjściowej.",
        "Realizowane przez FSR 3.1 (Wygładzanie krawędzi).",
        "Ustawienia trybu przenośnego",
        "Ustawienia trybu TV",
        "Grafika używana, gdy gra startuje w trybie przenośnym.",
        "Grafika używana, gdy gra startuje w trybie TV (w stacji dokującej).",
        " Konsola jest teraz w tym trybie.",
        "Eksperymentalne: scena 3D w 1600x900, około 2,4x więcej pracy GPU niż 1024x576. Najlepiej na "
        "telewizorze 1080p.",
        "Eksperymentalne: scena 3D w 1920x1080, około 3,5x więcej pracy GPU niż 1024x576. Najlepiej na "
        "telewizorze 1080p.",
        "Przy tej rozdzielczości dwuliniowe.",
        " Tylko gdy rozdzielczość TV konsoli to 1080p.",
        "Dwuliniowe, tylko gdy rozdzielczość TV konsoli to 720p (obraz jest zmniejszany).",
        "Góra / Dół: wybór · Lewo / Prawo: zmiana · B: wstecz",
        "Dynamiczna rozdzielczość",
        "Włączone",
        "Obniża rozdzielczość 3D w grze (do pokazanego %), by utrzymać liczbę klatek. Wyłączone: nigdy.",
        "Wspólne ustawienia grafiki",
        "Grafika używana w obu trybach: wygładzanie krawędzi i skalowanie.",
        "Oryginalne",
        "SMAA (subpikselowe wygładzanie morfologiczne) obrazu 3D zamiast wygładzania gry.",
        "Jeszcze niedostępne w Mafii II.",
    },
    {   // Čeština (mf2_nx, 2026-12-14)
        "Nastavení",
        "Jazyk",
        "Interval snímků",
        "Rozlišení",
        "Vyhlazování hran",
        "Škálování",
        "Spustit hru",
        "Vypnuto",
        "Bilineární",
        "%d  (%d sn./s při 60 Hz)",
        "Texty a nabídky hry.",
        "Obnovení obrazovky na snímek: 1 = každé obnovení. Předrenderovaná videa se vždy přehrávají "
        "při 30 sn./s.",
        "Experimentální: 3D scéna v 1024x576, pod rozlišením hry: asi o 36 % méně práce GPU, škálováno "
        "na výstup.",
        "Vlastní 3D rozlišení hry.",
        "Bez vyhlazování hran.",
        "Založené na FXAA, omezené jen na hrany.",
        "Při 1280x720 se nepoužívá.",
        "Bilineární: nejlevnější, měkčí než ostatní.",
        "Lanczos při zvětšování obrazu, bilineární při zmenšování.",
        "AMD FSR 1 při zvětšování obrazu, bilineární při zmenšování.",
        "Uloží toto nastavení a spustí hru.",
        "Nahoru / Dolů: výběr · A: otevřít · Vlevo / Vpravo: změna · +: spustit hru\n"
        "Podržením A při spouštění hry tuto nabídku znovu otevřete.",
        "Obnovit nastavení",
        "Vrátí všechna nastavení na výchozí hodnoty (jazyk zůstane).",
        "AMD FSR 3.1: časové vyhlazování; zvětšuje také nižší rozlišení na výstupní.",
        "Provádí FSR 3.1 (Vyhlazování hran).",
        "Nastavení přenosného režimu",
        "Nastavení režimu TV",
        "Grafika použitá, když se hra spustí v přenosném režimu.",
        "Grafika použitá, když se hra spustí v doku (na televizi).",
        " Konzole je nyní v tomto režimu.",
        "Experimentální: 3D scéna v 1600x900, asi 2,4x více práce GPU než 1024x576. Nejlepší na "
        "televizi 1080p.",
        "Experimentální: 3D scéna v 1920x1080, asi 3,5x více práce GPU než 1024x576. Nejlepší na "
        "televizi 1080p.",
        "Při tomto rozlišení bilineární.",
        " Jen když je rozlišení TV konzole 1080p.",
        "Bilineární, jen když je rozlišení TV konzole 720p (obraz se zmenšuje).",
        "Nahoru / Dolů: výběr · Vlevo / Vpravo: změna · B: zpět",
        "Dynamické rozlišení",
        "Zapnuto",
        "Snižuje 3D rozlišení při hraní (až na zobrazená %), aby se udržela snímková frekvence. "
        "Vypnuto: nikdy.",
        "Společná nastavení grafiky",
        "Grafika použitá v obou režimech: vyhlazování hran a škálování.",
        "Původní",
        "SMAA (subpixelové morfologické vyhlazování) 3D obrazu místo vyhlazování hry.",
        "V Mafii II zatím není k dispozici.",
    },
    {   // Русский (mf2_nx, 2026-12-14)
        "Настройки",
        "Язык",
        "Интервал кадров",
        "Разрешение",
        "Сглаживание",
        "Масштабирование",
        "Запустить игру",
        "Выкл.",
        "Билинейное",
        "%d  (%d кадр/с при 60 Гц)",
        "Тексты и меню игры.",
        "Обновлений экрана на кадр: 1 = каждое обновление. Готовые видеоролики всегда идут с частотой "
        "30 кадр/с.",
        "Экспериментально: 3D-сцена в 1024x576, ниже разрешения игры: примерно на 36% меньше нагрузки "
        "на GPU, с масштабированием до выходного.",
        "Собственное 3D-разрешение игры.",
        "Без сглаживания.",
        "На основе FXAA, применяется только к краям.",
        "Не используется при 1280x720.",
        "Билинейное: самое быстрое, мягче остальных.",
        "Lanczos при увеличении изображения, билинейное при уменьшении.",
        "AMD FSR 1 при увеличении изображения, билинейное при уменьшении.",
        "Сохраняет эти настройки и запускает игру.",
        "Вверх / Вниз: выбор · A: открыть · Влево / Вправо: изменить · +: запустить игру\n"
        "Удерживайте A при запуске игры, чтобы снова открыть это меню.",
        "Сбросить настройки",
        "Возвращает все настройки к значениям по умолчанию (язык сохраняется).",
        "AMD FSR 3.1: временное сглаживание; также масштабирует более низкое разрешение до выходного.",
        "Выполняется FSR 3.1 (Сглаживание).",
        "Настройки портативного режима",
        "Настройки режима ТВ",
        "Графика при запуске игры в портативном режиме.",
        "Графика при запуске игры в док-станции (на телевизоре).",
        " Консоль сейчас в этом режиме.",
        "Экспериментально: 3D-сцена в 1600x900, примерно в 2,4 раза больше нагрузки на GPU, чем "
        "1024x576. Лучше всего на телевизоре 1080p.",
        "Экспериментально: 3D-сцена в 1920x1080, примерно в 3,5 раза больше нагрузки на GPU, чем "
        "1024x576. Лучше всего на телевизоре 1080p.",
        "При этом разрешении билинейное.",
        " Только если разрешение ТВ у консоли 1080p.",
        "Билинейное, только если разрешение ТВ у консоли 720p (изображение уменьшается).",
        "Вверх / Вниз: выбор · Влево / Вправо: изменить · B: назад",
        "Динамическое разрешение",
        "Вкл.",
        "Снижает 3D-разрешение в игре (до указанного %), чтобы удержать частоту кадров. Выкл.: никогда.",
        "Общие настройки графики",
        "Графика для обоих режимов: сглаживание и масштабирование.",
        "Оригинальное",
        "SMAA (субпиксельное морфологическое сглаживание) 3D-изображения вместо сглаживания игры.",
        "Пока недоступно в Mafia II.",
    },
    {   // 日本語 (mf2_nx, 2026-12-14)
        "設定",
        "言語",
        "フレーム間隔",
        "解像度",
        "アンチエイリアス",
        "アップスケーラー",
        "ゲームを開始",
        "オフ",
        "バイリニア",
        "%d  (60 Hzで%d fps)",
        "ゲームのテキストとメニュー。",
        "1フレームあたりの画面更新回数:1 = 毎回更新。プリレンダリングムービーは常に30 fpsで再生されます。",
        "実験的:3Dシーンを1024x576で描画(ゲーム本来より低い解像度)。GPU負荷が約36%減り、出力解像度に拡大されます。",
        "ゲーム本来の3D解像度。",
        "アンチエイリアスなし。",
        "FXAAベース、エッジ部分のみに適用。",
        "1280x720では使用されません。",
        "バイリニア:最も軽く、他よりやわらかい画質。",
        "拡大時はLanczos、縮小時はバイリニア。",
        "拡大時はAMD FSR 1、縮小時はバイリニア。",
        "この設定を保存してゲームを開始します。",
        "上 / 下:選択 · A:開く · 左 / 右:変更 · +:ゲームを開始\n"
        "ゲームの起動中にAを押し続けると、このメニューをもう一度開けます。",
        "設定をリセット",
        "すべての設定を初期値に戻します(言語はそのまま)。",
        "AMD FSR 3.1:テンポラルアンチエイリアス。低い解像度を出力解像度へアップスケールもします。",
        "FSR 3.1(アンチエイリアス)が行います。",
        "携帯モードの設定",
        "TVモードの設定",
        "携帯モードでゲームを起動したときのグラフィック。",
        "TVモード(ドック接続)でゲームを起動したときのグラフィック。",
        " 本体は現在このモードです。",
        "実験的:3Dシーンを1600x900で描画。GPU負荷は1024x576の約2.4倍。1080pのテレビに最適。",
        "実験的:3Dシーンを1920x1080で描画。GPU負荷は1024x576の約3.5倍。1080pのテレビに最適。",
        "この解像度ではバイリニア。",
        " 本体のTV出力解像度が1080pのときのみ使用。",
        "バイリニア。本体のTV出力解像度が720pのときのみ使用(映像は縮小されます)。",
        "上 / 下:選択 · 左 / 右:変更 · B:戻る",
        "動的解像度",
        "オン",
        "フレームレートを保つため、ゲームプレイ中に3D解像度を下げます(表示の%まで)。オフ:下げません。",
        "共通グラフィック設定",
        "両方のモードで使うグラフィック:アンチエイリアスとアップスケーラー。",
        "オリジナル",
        "ゲーム本来のものに代えて、3D映像にSMAA(サブピクセル形態学的アンチエイリアス)を使います。",
        "Mafia IIではまだ使用できません。",
    },
    {   // 한국어 (mf2_nx, 2026-12-14)
        "설정",
        "언어",
        "프레임 간격",
        "해상도",
        "안티앨리어싱",
        "업스케일러",
        "게임 시작",
        "끔",
        "바이리니어",
        "%d  (60 Hz에서 %d fps)",
        "게임의 텍스트와 메뉴.",
        "한 프레임당 화면 갱신 횟수: 1 = 매번 갱신. 사전 렌더링된 동영상은 항상 30 fps로 재생됩니다.",
        "실험적: 3D 장면을 게임 기본보다 낮은 1024x576으로 렌더링합니다. GPU 부하가 약 36% 줄고, 출력 해상도로 확대됩니다.",
        "게임 기본 3D 해상도.",
        "안티앨리어싱 없음.",
        "FXAA 기반, 가장자리에만 적용.",
        "1280x720에서는 사용되지 않습니다.",
        "바이리니어: 가장 가볍고, 다른 방식보다 부드러운 화질.",
        "확대할 때는 Lanczos, 축소할 때는 바이리니어.",
        "확대할 때는 AMD FSR 1, 축소할 때는 바이리니어.",
        "이 설정을 저장하고 게임을 시작합니다.",
        "위 / 아래: 선택 · A: 열기 · 왼쪽 / 오른쪽: 변경 · +: 게임 시작\n"
        "게임이 시작되는 동안 A를 누르고 있으면 이 메뉴를 다시 열 수 있습니다.",
        "설정 초기화",
        "모든 설정을 기본값으로 되돌립니다(언어는 유지).",
        "AMD FSR 3.1: 시간적 안티앨리어싱. 낮은 해상도를 출력 해상도로 업스케일하기도 합니다.",
        "FSR 3.1(안티앨리어싱)이 처리합니다.",
        "휴대 모드 설정",
        "TV 모드 설정",
        "휴대 모드에서 게임을 시작할 때 사용하는 그래픽.",
        "TV 모드(독 연결)에서 게임을 시작할 때 사용하는 그래픽.",
        " 본체는 현재 이 모드입니다.",
        "실험적: 3D 장면을 1600x900으로 렌더링합니다. GPU 부하는 1024x576의 약 2.4배. 1080p TV에 적합합니다.",
        "실험적: 3D 장면을 1920x1080으로 렌더링합니다. GPU 부하는 1024x576의 약 3.5배. 1080p TV에 적합합니다.",
        "이 해상도에서는 바이리니어.",
        " 본체의 TV 출력 해상도가 1080p일 때만 사용됩니다.",
        "바이리니어. 본체의 TV 출력 해상도가 720p일 때만 사용됩니다(화면이 축소됨).",
        "위 / 아래: 선택 · 왼쪽 / 오른쪽: 변경 · B: 뒤로",
        "동적 해상도",
        "켬",
        "프레임 레이트를 유지하기 위해 게임 플레이 중 3D 해상도를 낮춥니다(표시된 %까지). 끔: 낮추지 않음.",
        "공통 그래픽 설정",
        "두 모드에서 모두 사용하는 그래픽: 안티앨리어싱과 업스케일러.",
        "오리지널",
        "게임 기본 안티앨리어싱 대신 3D 화면에 SMAA(서브픽셀 형태학적 안티앨리어싱)를 사용합니다.",
        "Mafia II에서는 아직 사용할 수 없습니다.",
    },
};

// mf2 (2026-10-28): the achievement pages' text, in kLanguages' order; a language pack's [port] ach_* keys over
// its base language's.
struct AchStrings {
  const char *row, *note_row, *title, *unlocked, *all, *note_unlocked, *note_all, *none, *no_data, *footer_page,
      *footer_list;
  // mf2 (2026-10-28): when an unlocked one was unlocked, in the console's time zone: {D} day, {M} month,
  // {Y} year, {h} hour, {m} minute (two digits each, the year four).
  const char *date;
};
constexpr AchStrings kAchStrings[] = {
    {"Achievements", "The achievements unlocked so far, and the whole list.", "Achievements",
     "Unlocked achievements", "All achievements", "The achievements you have unlocked.",
     "Every achievement in the game (the locked ones dimmed).", "No achievements unlocked yet.",
     "Start the game once to see its achievements here.", "Up / Down: choose \xC2\xB7 A: open \xC2\xB7 B: back",
     "Up / Down: scroll \xC2\xB7 B: back", "{M}/{D}/{Y}  {h}:{m}"},
    {"Erfolge", "Die bisher freigeschalteten Erfolge und die vollst\xC3\xA4ndige Liste.", "Erfolge",
     "Freigeschaltete Erfolge", "Alle Erfolge", "Die Erfolge, die du freigeschaltet hast.",
     "Alle Erfolge des Spiels (die gesperrten abgeblendet).", "Noch keine Erfolge freigeschaltet.",
     "Starte das Spiel einmal, um seine Erfolge hier zu sehen.",
     "Oben / Unten: ausw\xC3\xA4hlen \xC2\xB7 A: \xC3\xB6" "ffnen \xC2\xB7 B: zur\xC3\xBC" "ck",
     "Oben / Unten: bl\xC3\xA4ttern \xC2\xB7 B: zur\xC3\xBC" "ck", "{D}.{M}.{Y}  {h}:{m}"},
    {   // Français (mf2_nx, 2026-12-14)
        "Succès",
        "Les succès déverrouillés jusqu'ici, et la liste complète.",
        "Succès",
        "Succès déverrouillés",
        "Tous les succès",
        "Les succès que vous avez déverrouillés.",
        "Tous les succès du jeu (ceux à déverrouiller en grisé).",
        "Aucun succès déverrouillé pour l'instant.",
        "Lancez le jeu une fois pour voir ses succès ici.",
        "Haut / Bas : choisir · A : ouvrir · B : retour",
        "Haut / Bas : défiler · B : retour",
        "{D}/{M}/{Y}  {h}:{m}",
    },
    {   // Español (mf2_nx, 2026-12-14)
        "Logros",
        "Los logros desbloqueados hasta ahora y la lista completa.",
        "Logros",
        "Logros desbloqueados",
        "Todos los logros",
        "Los logros que has desbloqueado.",
        "Todos los logros del juego (los bloqueados, atenuados).",
        "Aún no has desbloqueado ningún logro.",
        "Inicia el juego una vez para ver aquí sus logros.",
        "Arriba / Abajo: elegir · A: abrir · B: volver",
        "Arriba / Abajo: desplazar · B: volver",
        "{D}/{M}/{Y}  {h}:{m}",
    },
    {"Obiettivi", "Gli obiettivi sbloccati finora e l'elenco completo.", "Obiettivi", "Obiettivi sbloccati",
     "Tutti gli obiettivi", "Gli obiettivi che hai sbloccato.", "Tutti gli obiettivi del gioco (quelli bloccati in grigio).",
     "Nessun obiettivo ancora sbloccato.", "Avvia il gioco una volta per vedere qui i suoi obiettivi.",
     "Su / Gi\xC3\xB9: scegli \xC2\xB7 A: apri \xC2\xB7 B: indietro", "Su / Gi\xC3\xB9: scorri \xC2\xB7 B: indietro", "{D}/{M}/{Y}  {h}:{m}"},
    {   // Polski (mf2_nx, 2026-12-14)
        "Osiągnięcia",
        "Dotychczas zdobyte osiągnięcia i ich pełna lista.",
        "Osiągnięcia",
        "Zdobyte osiągnięcia",
        "Wszystkie osiągnięcia",
        "Osiągnięcia, które udało ci się zdobyć.",
        "Wszystkie osiągnięcia w grze (niezdobyte są przyciemnione).",
        "Nie zdobyto jeszcze żadnych osiągnięć.",
        "Uruchom grę raz, aby zobaczyć tu jej osiągnięcia.",
        "Góra / Dół: wybór · A: otwórz · B: wstecz",
        "Góra / Dół: przewijanie · B: wstecz",
        "{D}.{M}.{Y}  {h}:{m}",
    },
    {   // Čeština (mf2_nx, 2026-12-14)
        "Úspěchy",
        "Dosud odemčené úspěchy a jejich úplný seznam.",
        "Úspěchy",
        "Odemčené úspěchy",
        "Všechny úspěchy",
        "Úspěchy, které jste odemkli.",
        "Všechny úspěchy ve hře (zamčené jsou ztlumené).",
        "Zatím nebyly odemčeny žádné úspěchy.",
        "Spusťte hru jednou, aby se zde zobrazily její úspěchy.",
        "Nahoru / Dolů: výběr · A: otevřít · B: zpět",
        "Nahoru / Dolů: posun · B: zpět",
        "{D}.{M}.{Y}  {h}:{m}",
    },
    {   // Русский (mf2_nx, 2026-12-14)
        "Достижения",
        "Полученные достижения и их полный список.",
        "Достижения",
        "Полученные достижения",
        "Все достижения",
        "Достижения, которые вы получили.",
        "Все достижения игры (неполученные затемнены).",
        "Достижений пока нет.",
        "Запустите игру один раз, чтобы увидеть здесь её достижения.",
        "Вверх / Вниз: выбор · A: открыть · B: назад",
        "Вверх / Вниз: прокрутка · B: назад",
        "{D}.{M}.{Y}  {h}:{m}",
    },
    {   // 日本語 (mf2_nx, 2026-12-14)
        "実績",
        "これまでに解除した実績と、すべての実績の一覧。",
        "実績",
        "解除した実績",
        "すべての実績",
        "あなたが解除した実績。",
        "ゲームのすべての実績(未解除は暗く表示)。",
        "解除した実績はまだありません。",
        "ゲームを一度起動すると、ここに実績が表示されます。",
        "上 / 下:選択 · A:開く · B:戻る",
        "上 / 下:スクロール · B:戻る",
        "{Y}/{M}/{D}  {h}:{m}",
    },
    {   // 한국어 (mf2_nx, 2026-12-14)
        "도전 과제",
        "지금까지 달성한 도전 과제와 전체 목록.",
        "도전 과제",
        "달성한 도전 과제",
        "모든 도전 과제",
        "달성한 도전 과제입니다.",
        "게임의 모든 도전 과제(미달성 과제는 어둡게 표시).",
        "아직 달성한 도전 과제가 없습니다.",
        "게임을 한 번 시작하면 여기에 도전 과제가 표시됩니다.",
        "위 / 아래: 선택 · A: 열기 · B: 뒤로",
        "위 / 아래: 스크롤 · B: 뒤로",
        "{Y}.{M}.{D}  {h}:{m}",
    },
};
static_assert(sizeof(kStrings) / sizeof(kStrings[0]) == sizeof(kLanguages) / sizeof(kLanguages[0]),
              "a Strings for each language");
static_assert(sizeof(kAchStrings) / sizeof(kAchStrings[0]) == sizeof(kLanguages) / sizeof(kLanguages[0]),
              "an AchStrings for each language");  // mf2_nx (2026-12-13)

// mf2 (2026-12-05): the Debug settings pages' text, in kLanguages' order; a language pack's [port] dbg_* keys over
// its base language's. The first (and so far only) row checks the assets folder's files against
// mf2_hashes.txt (asset_check.h).
struct DbgStrings {
  const char *row, *note_row, *title, *check, *note_check, *checking, *file, *correct, *wrong, *missing,
      *note_correct, *note_wrong, *note_missing, *no_list, *none, *footer_page, *footer_checking, *footer_list;
  // mf2 (2026-12-05): the Logging options row and page: a note for each flag (kLogFlags' order).
  const char *logging, *note_logging, *footer_logging;
  const char *note_log_diagnostics, *note_game_log, *note_texture_log, *note_burst_log, *note_verbose, *note_noisy;
  // mf2 (2026-12-05): the Frame dump row and page.
  const char *frame_dump, *note_frame_dump, *note_dump, *note_dump_frames, *note_dump_textures, *note_dump_max_kb,
      *dump_all;
};
constexpr DbgStrings kDbgStrings[] = {
    {"Debug settings", "Tools for finding problems with the game's files.", "Debug settings", "Check game files",
     "Compares the files in the assets folder with mf2_hashes.txt in that folder (MD5). It can take several "
     "minutes.",
     "Checking game files", "File", "Correct", "Wrong", "Missing", "Files that match the list.",
     "Files that differ from the list: damaged, or another version of the game.",
     "Files in the list that are not in the assets folder.",
     "mf2_hashes.txt was not found in the assets folder (or has no file in it).", "No files.",
     "Up / Down: choose \xC2\xB7 A: open \xC2\xB7 B: back", "B: stop", "Up / Down: scroll \xC2\xB7 B: back",
     "Logging options",
     "What goes into the log (mf2.toml next to the NRO). Changes are saved when you leave the page.",
     "Up / Down: choose \xC2\xB7 A, Left / Right: change \xC2\xB7 B: back",
     "The port's diagnostic reports: every 10 s (renderer, audio, loading, memory) and slow loads.",
     "The game's own debug messages as [game] lines: its loader, scenes and errors.",
     "Every new texture, resolve target and memexport stream of the renderer. Many lines.",
     "The renderer's memexport bursts while an area loads ([burst], [export]).",
     "Every log level down to trace. From the next start (the log is set up before this menu).",
     "Lines written very often, left out otherwise. Needs log_verbose. Many lines.",
     "Frame dump", "ZL + ZR in the game writes frames into frame_dump next to the NRO. Saved when you leave the page.",
     "On: ZL + ZR together dumps the next frames into frame_dump/frame_N next to the NRO (every draw, its shaders and "
     "textures). The game is slow while it writes.",
     "How many frames in a row one dump takes.",
     "Off: only each frame's draws.txt and shaders (small and quick), no textures read back.",
     "Only textures up to this size are read back (level 0 at 4 bytes a texel), so long dumps stay small.",
     "All"},
    {"Debug-Einstellungen", "Werkzeuge, um Probleme mit den Spieldateien zu finden.", "Debug-Einstellungen",
     "Spieldateien pr\xC3\xBC" "fen",
     "Vergleicht die Dateien im Ordner assets mit mf2_hashes.txt in diesem Ordner (MD5). Das kann einige "
     "Minuten dauern.",
     "Spieldateien werden gepr\xC3\xBC" "ft", "Datei", "Korrekt", "Fehlerhaft", "Fehlend",
     "Dateien, die mit der Liste \xC3\xBC" "bereinstimmen.",
     "Dateien, die von der Liste abweichen: besch\xC3\xA4" "digt oder eine andere Version des Spiels.",
     "Dateien der Liste, die im Ordner assets fehlen.",
     "mf2_hashes.txt wurde im Ordner assets nicht gefunden (oder enth\xC3\xA4lt keine Datei).",
     "Keine Dateien.", "Oben / Unten: ausw\xC3\xA4hlen \xC2\xB7 A: \xC3\xB6" "ffnen \xC2\xB7 B: zur\xC3\xBC" "ck",
     "B: abbrechen", "Oben / Unten: bl\xC3\xA4ttern \xC2\xB7 B: zur\xC3\xBC" "ck",
     "Protokolloptionen",
     "Was ins Protokoll geschrieben wird (mf2.toml neben der NRO). \xC3\x84nderungen werden beim Verlassen der "
     "Seite gespeichert.",
     "Oben / Unten: ausw\xC3\xA4hlen \xC2\xB7 A, Links / Rechts: \xC3\xA4ndern \xC2\xB7 B: zur\xC3\xBC" "ck",
     "Die Diagnoseberichte des Ports: alle 10 s (Renderer, Audio, Laden, Speicher) und langsames Laden.",
     "Die eigenen Debug-Meldungen des Spiels als [game]-Zeilen: Lader, Szenen und Fehler.",
     "Jede neue Textur, jedes Resolve-Ziel und jeder Memexport-Strom des Renderers. Viele Zeilen.",
     "Die Memexport-Sch\xC3\xBC" "be des Renderers beim Laden eines Gebiets ([burst], [export]).",
     "Alle Protokollstufen bis trace. Ab dem n\xC3\xA4" "chsten Start (das Protokoll wird vor diesem Men\xC3\xBC "
     "eingerichtet).",
     "Sehr h\xC3\xA4ufige Zeilen, die sonst fehlen. Braucht log_verbose. Viele Zeilen.",
     "Frame-Dump", "ZL + ZR im Spiel schreibt Bilder in frame_dump neben der NRO. Wird beim Verlassen der Seite "
     "gespeichert.",
     "An: ZL + ZR zusammen schreibt die n\xC3\xA4" "chsten Bilder in frame_dump/frame_N neben der NRO (jeder Draw, seine "
     "Shader und Texturen). Das Spiel ist w\xC3\xA4hrenddessen langsam.",
     "Wie viele Bilder hintereinander ein Dump umfasst.",
     "Aus: nur draws.txt und die Shader jedes Bildes (klein und schnell), keine Texturen zur\xC3\xBC" "ckgelesen.",
     "Nur Texturen bis zu dieser Gr\xC3\xB6\xC3\x9F" "e werden zur\xC3\xBC" "ckgelesen (Stufe 0 mit 4 Byte pro "
     "Texel), damit lange Dumps klein bleiben.",
     "Alle"},
    {   // Français (mf2_nx, 2026-12-14)
        "Paramètres de débogage",
        "Des outils pour trouver les problèmes des fichiers du jeu.",
        "Paramètres de débogage",
        "Vérifier les fichiers du jeu",
        "Compare les fichiers du dossier assets avec mf2_hashes.txt de ce dossier (MD5). Cela peut "
        "prendre plusieurs minutes.",
        "Vérification des fichiers du jeu",
        "Fichier",
        "Corrects",
        "Incorrects",
        "Manquants",
        "Les fichiers conformes à la liste.",
        "Les fichiers différents de la liste : endommagés, ou d'une autre version du jeu.",
        "Les fichiers de la liste absents du dossier assets.",
        "mf2_hashes.txt est introuvable dans le dossier assets (ou ne contient aucun fichier).",
        "Aucun fichier.",
        "Haut / Bas : choisir · A : ouvrir · B : retour",
        "B : arrêter",
        "Haut / Bas : défiler · B : retour",
        "Options du journal",
        "Ce qui est écrit dans le journal (mf2.toml à côté du NRO). Les changements sont enregistrés "
        "en quittant la page.",
        "Haut / Bas : choisir · A, Gauche / Droite : modifier · B : retour",
        "Les rapports de diagnostic du portage : toutes les 10 s (rendu, audio, chargement, mémoire) "
        "et les chargements lents.",
        "Les messages de débogage du jeu en lignes [game] : son chargeur, ses scènes et ses erreurs.",
        "Chaque nouvelle texture, cible de resolve et flux memexport du moteur de rendu. Beaucoup de "
        "lignes.",
        "Les rafales memexport du moteur de rendu pendant le chargement d'une zone ([burst], [export]).",
        "Tous les niveaux du journal jusqu'à trace. Au prochain lancement (le journal est prêt avant "
        "ce menu).",
        "Des lignes très fréquentes, omises sinon. Nécessite log_verbose. Beaucoup de lignes.",
        "Capture d'images",
        "ZL + ZR en jeu enregistre des images dans frame_dump à côté du NRO. Enregistré en quittant la "
        "page.",
        "Activée : ZL + ZR ensemble enregistre les images suivantes dans frame_dump/frame_N à côté du "
        "NRO (chaque draw, ses shaders et textures). Le jeu ralentit pendant l'écriture.",
        "Combien d'images d'affilée prend une capture.",
        "Désactivées : seulement draws.txt et les shaders de chaque image (petit et rapide), sans "
        "relire les textures.",
        "Seules les textures jusqu'à cette taille sont relues (niveau 0 à 4 octets par texel), pour "
        "que les longues captures restent petites.",
        "Toutes",
    },
    {   // Español (mf2_nx, 2026-12-14)
        "Ajustes de depuración",
        "Herramientas para encontrar problemas con los archivos del juego.",
        "Ajustes de depuración",
        "Comprobar archivos del juego",
        "Compara los archivos de la carpeta assets con mf2_hashes.txt de esa carpeta (MD5). Puede "
        "tardar varios minutos.",
        "Comprobando archivos del juego",
        "Archivo",
        "Correctos",
        "Erróneos",
        "Ausentes",
        "Archivos que coinciden con la lista.",
        "Archivos distintos de la lista: dañados o de otra versión del juego.",
        "Archivos de la lista que no están en la carpeta assets.",
        "No se encontró mf2_hashes.txt en la carpeta assets (o no contiene ningún archivo).",
        "Ningún archivo.",
        "Arriba / Abajo: elegir · A: abrir · B: volver",
        "B: detener",
        "Arriba / Abajo: desplazar · B: volver",
        "Opciones de registro",
        "Lo que se escribe en el registro (mf2.toml junto al NRO). Los cambios se guardan al salir de "
        "la página.",
        "Arriba / Abajo: elegir · A, Izquierda / Derecha: cambiar · B: volver",
        "Los informes de diagnóstico del port: cada 10 s (renderizado, audio, carga, memoria) y las "
        "cargas lentas.",
        "Los mensajes de depuración del propio juego como líneas [game]: su cargador, escenas y "
        "errores.",
        "Cada textura nueva, destino de resolve y flujo memexport del renderizador. Muchas líneas.",
        "Las ráfagas memexport del renderizador al cargar una zona ([burst], [export]).",
        "Todos los niveles de registro hasta trace. Desde el próximo inicio (el registro se prepara "
        "antes de este menú).",
        "Líneas muy frecuentes que normalmente se omiten. Necesita log_verbose. Muchas líneas.",
        "Volcado de fotogramas",
        "ZL + ZR en el juego guarda fotogramas en frame_dump junto al NRO. Se guarda al salir de la "
        "página.",
        "Activado: ZL + ZR a la vez vuelca los siguientes fotogramas en frame_dump/frame_N junto al "
        "NRO (cada draw, sus shaders y texturas). El juego va lento mientras escribe.",
        "Cuántos fotogramas seguidos toma un volcado.",
        "Desactivado: solo draws.txt y los shaders de cada fotograma (pequeño y rápido), sin leer las "
        "texturas.",
        "Solo se leen las texturas de hasta este tamaño (nivel 0 a 4 bytes por texel), para que los "
        "volcados largos sean pequeños.",
        "Todas",
    },
    {"Impostazioni di debug", "Strumenti per trovare problemi con i file del gioco.", "Impostazioni di debug",
     "Verifica file del gioco",
     "Confronta i file della cartella assets con mf2_hashes.txt in quella cartella (MD5). Pu\xC3\xB2 "
     "richiedere diversi minuti.",
     "Verifica dei file del gioco", "File", "Corretti", "Errati", "Mancanti", "File che corrispondono all'elenco.",
     "File diversi dall'elenco: danneggiati o di un'altra versione del gioco.",
     "File dell'elenco che non sono nella cartella assets.",
     "mf2_hashes.txt non trovato nella cartella assets (o non contiene alcun file).", "Nessun file.",
     "Su / Gi\xC3\xB9: scegli \xC2\xB7 A: apri \xC2\xB7 B: indietro", "B: interrompi",
     "Su / Gi\xC3\xB9: scorri \xC2\xB7 B: indietro",
     "Opzioni di log",
     "Cosa viene scritto nel log (mf2.toml accanto al NRO). Le modifiche vengono salvate quando lasci la "
     "pagina.",
     "Su / Gi\xC3\xB9: scegli \xC2\xB7 A, Sinistra / Destra: cambia \xC2\xB7 B: indietro",
     "I rapporti diagnostici del port: ogni 10 s (renderer, audio, caricamento, memoria) e i caricamenti lenti.",
     "I messaggi di debug del gioco come righe [game]: il suo caricatore, le scene e gli errori.",
     "Ogni nuova texture, destinazione di resolve e flusso memexport del renderer. Molte righe.",
     "Le raffiche memexport del renderer durante il caricamento di una zona ([burst], [export]).",
     "Tutti i livelli di log fino a trace. Dal prossimo avvio (il log viene preparato prima di questo menu).",
     "Righe molto frequenti, altrimenti omesse. Richiede log_verbose. Molte righe.",
     "Dump dei fotogrammi", "ZL + ZR nel gioco scrive fotogrammi in frame_dump accanto al NRO. Salvato quando lasci "
     "la pagina.",
     "Attivato: ZL + ZR insieme scrive i fotogrammi successivi in frame_dump/frame_N accanto al NRO (ogni draw, i suoi "
     "shader e texture). Il gioco rallenta mentre scrive.",
     "Quanti fotogrammi di fila prende un dump.",
     "Disattivato: solo draws.txt e gli shader di ogni fotogramma (piccolo e veloce), senza rileggere le texture.",
     "Vengono rilette solo le texture fino a questa dimensione (livello 0 a 4 byte per texel), cos\xC3\xAC i dump "
     "lunghi restano piccoli.",
     "Tutte"},
    {   // Polski (mf2_nx, 2026-12-14)
        "Ustawienia debugowania",
        "Narzędzia do wykrywania problemów z plikami gry.",
        "Ustawienia debugowania",
        "Sprawdź pliki gry",
        "Porównuje pliki w folderze assets z plikiem mf2_hashes.txt w tym folderze (MD5). Może to "
        "potrwać kilka minut.",
        "Sprawdzanie plików gry",
        "Plik",
        "Poprawne",
        "Błędne",
        "Brakujące",
        "Pliki zgodne z listą.",
        "Pliki różniące się od listy: uszkodzone lub z innej wersji gry.",
        "Pliki z listy, których nie ma w folderze assets.",
        "Nie znaleziono pliku mf2_hashes.txt w folderze assets (albo nie zawiera on żadnego pliku).",
        "Brak plików.",
        "Góra / Dół: wybór · A: otwórz · B: wstecz",
        "B: zatrzymaj",
        "Góra / Dół: przewijanie · B: wstecz",
        "Opcje logowania",
        "Co trafia do logu (mf2.toml obok pliku NRO). Zmiany są zapisywane po opuszczeniu strony.",
        "Góra / Dół: wybór · A, Lewo / Prawo: zmiana · B: wstecz",
        "Raporty diagnostyczne portu: co 10 s (renderer, dźwięk, wczytywanie, pamięć) oraz wolne "
        "wczytywania.",
        "Własne komunikaty debugowania gry jako wiersze [game]: jej loader, sceny i błędy.",
        "Każda nowa tekstura, cel resolve i strumień memexport renderera. Dużo wierszy.",
        "Serie memexport renderera podczas wczytywania obszaru ([burst], [export]).",
        "Wszystkie poziomy logu aż do trace. Od następnego uruchomienia (log jest przygotowywany przed "
        "tym menu).",
        "Wiersze zapisywane bardzo często, normalnie pomijane. Wymaga log_verbose. Dużo wierszy.",
        "Zrzut klatek",
        "ZL + ZR w grze zapisuje klatki do frame_dump obok pliku NRO. Zapisywane po opuszczeniu strony.",
        "Włączone: ZL + ZR naraz zrzuca kolejne klatki do frame_dump/frame_N obok pliku NRO (każde "
        "rysowanie, jego shadery i tekstury). Podczas zapisu gra zwalnia.",
        "Ile kolejnych klatek obejmuje jeden zrzut.",
        "Wyłączone: tylko draws.txt i shadery każdej klatki (mało danych i szybko), bez odczytu "
        "tekstur.",
        "Odczytywane są tylko tekstury do tego rozmiaru (poziom 0 po 4 bajty na teksel), więc długie "
        "zrzuty pozostają małe.",
        "Wszystkie",
    },
    {   // Čeština (mf2_nx, 2026-12-14)
        "Ladicí nastavení",
        "Nástroje pro hledání problémů se soubory hry.",
        "Ladicí nastavení",
        "Zkontrolovat soubory hry",
        "Porovná soubory ve složce assets se souborem mf2_hashes.txt v této složce (MD5). Může to "
        "trvat několik minut.",
        "Kontrola souborů hry",
        "Soubor",
        "Správné",
        "Chybné",
        "Chybějící",
        "Soubory, které odpovídají seznamu.",
        "Soubory, které se od seznamu liší: poškozené, nebo z jiné verze hry.",
        "Soubory ze seznamu, které ve složce assets nejsou.",
        "Soubor mf2_hashes.txt nebyl ve složce assets nalezen (nebo v něm není žádný soubor).",
        "Žádné soubory.",
        "Nahoru / Dolů: výběr · A: otevřít · B: zpět",
        "B: zastavit",
        "Nahoru / Dolů: posun · B: zpět",
        "Možnosti protokolu",
        "Co se zapisuje do protokolu (mf2.toml vedle souboru NRO). Změny se uloží, když stránku "
        "opustíte.",
        "Nahoru / Dolů: výběr · A, Vlevo / Vpravo: změna · B: zpět",
        "Diagnostická hlášení portu: každých 10 s (renderer, zvuk, načítání, paměť) a pomalá načítání.",
        "Vlastní ladicí zprávy hry jako řádky [game]: její zavaděč, scény a chyby.",
        "Každá nová textura, cíl resolve a stream memexport rendereru. Mnoho řádků.",
        "Dávky memexport rendereru během načítání oblasti ([burst], [export]).",
        "Všechny úrovně protokolu až po trace. Od příštího spuštění (protokol se nastavuje před touto "
        "nabídkou).",
        "Řádky zapisované velmi často, jinak vynechané. Vyžaduje log_verbose. Mnoho řádků.",
        "Výpis snímků",
        "ZL + ZR ve hře zapíše snímky do frame_dump vedle souboru NRO. Uloží se, když stránku opustíte.",
        "Zapnuto: ZL + ZR současně zapíše další snímky do frame_dump/frame_N vedle souboru NRO (každé "
        "vykreslení, jeho shadery a textury). Hra je během zápisu pomalá.",
        "Kolik snímků za sebou jeden výpis zachytí.",
        "Vypnuto: jen draws.txt a shadery každého snímku (malé a rychlé), bez zpětného čtení textur.",
        "Zpětně se čtou jen textury do této velikosti (úroveň 0 při 4 bajtech na texel), takže dlouhé "
        "výpisy zůstanou malé.",
        "Vše",
    },
    {   // Русский (mf2_nx, 2026-12-14)
        "Настройки отладки",
        "Инструменты для поиска проблем с файлами игры.",
        "Настройки отладки",
        "Проверить файлы игры",
        "Сравнивает файлы в папке assets с файлом mf2_hashes.txt в этой папке (MD5). Это может занять "
        "несколько минут.",
        "Проверка файлов игры",
        "Файл",
        "Верные",
        "Неверные",
        "Отсутствуют",
        "Файлы, совпадающие со списком.",
        "Файлы, отличающиеся от списка: повреждённые или из другой версии игры.",
        "Файлы из списка, которых нет в папке assets.",
        "Файл mf2_hashes.txt не найден в папке assets (или в нём нет ни одного файла).",
        "Нет файлов.",
        "Вверх / Вниз: выбор · A: открыть · B: назад",
        "B: остановить",
        "Вверх / Вниз: прокрутка · B: назад",
        "Параметры журнала",
        "Что записывается в журнал (mf2.toml рядом с NRO). Изменения сохраняются при выходе со "
        "страницы.",
        "Вверх / Вниз: выбор · A, Влево / Вправо: изменить · B: назад",
        "Диагностические отчёты порта: каждые 10 с (рендерер, звук, загрузка, память) и медленные "
        "загрузки.",
        "Собственные отладочные сообщения игры в строках [game]: её загрузчик, сцены и ошибки.",
        "Каждая новая текстура, цель resolve и поток memexport рендерера. Много строк.",
        "Пакеты memexport рендерера во время загрузки области ([burst], [export]).",
        "Все уровни журнала вплоть до trace. Со следующего запуска (журнал настраивается до этого "
        "меню).",
        "Очень частые строки, которые иначе пропускаются. Нужен log_verbose. Много строк.",
        "Дамп кадров",
        "ZL + ZR в игре записывает кадры в frame_dump рядом с NRO. Сохраняется при выходе со страницы.",
        "Вкл.: ZL + ZR вместе записывают следующие кадры в frame_dump/frame_N рядом с NRO (каждая "
        "отрисовка, её шейдеры и текстуры). Во время записи игра замедляется.",
        "Сколько кадров подряд захватывает один дамп.",
        "Выкл.: только draws.txt и шейдеры каждого кадра (мало и быстро), без чтения текстур.",
        "Считываются только текстуры до этого размера (уровень 0 по 4 байта на тексель), поэтому "
        "длинные дампы остаются небольшими.",
        "Все",
    },
    {   // 日本語 (mf2_nx, 2026-12-14)
        "デバッグ設定",
        "ゲームファイルの問題を調べるためのツール。",
        "デバッグ設定",
        "ゲームファイルを確認",
        "assetsフォルダー内のファイルを、同じフォルダーのmf2_hashes.txtと照合します(MD5)。数分かかることがあります。",
        "ゲームファイルを確認中",
        "ファイル",
        "正常",
        "不一致",
        "不足",
        "一覧と一致するファイル。",
        "一覧と異なるファイル:破損しているか、別のバージョンのゲームのものです。",
        "一覧にあるのに、assetsフォルダーにないファイル。",
        "assetsフォルダーにmf2_hashes.txtが見つかりません(またはファイルが1つも記載されていません)。",
        "ファイルはありません。",
        "上 / 下:選択 · A:開く · B:戻る",
        "B:中止",
        "上 / 下:スクロール · B:戻る",
        "ログの設定",
        "ログに書き込む内容(NROと同じ場所のmf2.toml)。変更はこのページを離れるときに保存されます。",
        "上 / 下:選択 · A, 左 / 右:変更 · B:戻る",
        "移植版の診断レポート:10秒ごと(レンダラー、オーディオ、読み込み、メモリ)と、遅い読み込み。",
        "ゲーム自身のデバッグメッセージを[game]行として記録:ローダー、シーン、エラー。",
        "レンダラーの新しいテクスチャ、resolveターゲット、memexportストリームをすべて記録。行数が多くなります。",
        "エリアの読み込み中のレンダラーのmemexportバースト([burst]、[export])。",
        "traceまでのすべてのログレベル。次回の起動から有効(ログはこのメニューより前に設定されます)。",
        "非常に頻繁に書かれるため通常は省かれる行。log_verboseが必要です。行数が多くなります。",
        "フレームダンプ",
        "ゲーム中にZL + ZRを押すと、NROと同じ場所のframe_dumpにフレームを書き出します。このページを離れるときに保存されます。",
        "オン:ZL + "
        "ZRを同時に押すと、次のフレームをNROと同じ場所のframe_dump/frame_Nに書き出します(すべての描画、そのシェーダーとテクスチャ)。書き出し中はゲームが遅くなります。",
        "1回のダンプで連続して取得するフレーム数。",
        "オフ:各フレームのdraws.txtとシェーダーのみ(小さく高速)。テクスチャは読み戻しません。",
        "このサイズまでのテクスチャのみ読み戻します(レベル0、1テクセル4バイト換算)。長いダンプでも小さく収まります。",
        "すべて",
    },
    {   // 한국어 (mf2_nx, 2026-12-14)
        "디버그 설정",
        "게임 파일의 문제를 찾기 위한 도구.",
        "디버그 설정",
        "게임 파일 검사",
        "assets 폴더의 파일을 같은 폴더의 mf2_hashes.txt와 비교합니다(MD5). 몇 분 정도 걸릴 수 있습니다.",
        "게임 파일 검사 중",
        "파일",
        "정상",
        "불일치",
        "누락",
        "목록과 일치하는 파일.",
        "목록과 다른 파일: 손상되었거나 다른 버전의 게임 파일입니다.",
        "목록에는 있지만 assets 폴더에 없는 파일.",
        "assets 폴더에서 mf2_hashes.txt를 찾을 수 없습니다(또는 파일이 하나도 없습니다).",
        "파일이 없습니다.",
        "위 / 아래: 선택 · A: 열기 · B: 뒤로",
        "B: 중지",
        "위 / 아래: 스크롤 · B: 뒤로",
        "로그 옵션",
        "로그에 기록할 내용(NRO 옆의 mf2.toml). 변경 사항은 이 페이지를 나갈 때 저장됩니다.",
        "위 / 아래: 선택 · A, 왼쪽 / 오른쪽: 변경 · B: 뒤로",
        "포트의 진단 보고서: 10초마다(렌더러, 오디오, 로딩, 메모리) 및 느린 로딩.",
        "게임 자체의 디버그 메시지를 [game] 줄로 기록: 로더, 장면, 오류.",
        "렌더러의 새 텍스처, resolve 대상, memexport 스트림을 모두 기록. 줄이 많습니다.",
        "지역을 불러오는 동안의 렌더러 memexport 버스트([burst], [export]).",
        "trace까지 모든 로그 수준. 다음 시작부터 적용(로그는 이 메뉴보다 먼저 설정됩니다).",
        "매우 자주 기록되어 평소에는 생략되는 줄. log_verbose가 필요합니다. 줄이 많습니다.",
        "프레임 덤프",
        "게임 중 ZL + ZR을 누르면 NRO 옆의 frame_dump에 프레임을 기록합니다. 이 페이지를 나갈 때 저장됩니다.",
        "켬: ZL + ZR을 함께 누르면 다음 프레임들을 NRO 옆의 frame_dump/frame_N에 기록합니다(모든 드로우, 그 셰이더와 텍스처). 기록하는 동안 게임이 "
        "느려집니다.",
        "한 번의 덤프가 연속으로 담는 프레임 수.",
        "끔: 각 프레임의 draws.txt와 셰이더만(작고 빠름), 텍스처는 읽어 오지 않습니다.",
        "이 크기 이하의 텍스처만 읽어 옵니다(레벨 0, 텍셀당 4바이트 기준). 그래서 긴 덤프도 작게 유지됩니다.",
        "전체",
    },
};
static_assert(sizeof(kDbgStrings) / sizeof(kDbgStrings[0]) == sizeof(kLanguages) / sizeof(kLanguages[0]),
              "a DbgStrings for each language");

// mf2_nx (2026-12-15): the Game archives pages (archive_repack.h), in kLanguages' order (no language pack keys).
// {n} / {total} in repacked_count, {free} / {need} in no_space, {n} / {size} in count are filled in when drawn.
struct ArcStrings {
  const char *row, *note_row, *title, *repacked_count, *repack, *note_repack, *del_copies, *note_del_copies, *del_originals, *note_del_originals, *no_space, *repacking, *deleting_copies, *deleting_originals, *archive, *made, *kept, *remade, *failed, *written, *time, *deleted, *not_deleted, *done_repack, *done_del_copies, *done_del_originals, *note_done, *note_failed, *note_stopped, *note_deleted, *confirm_copies, *confirm_originals, *del, *cancel, *note_confirm_copies, *note_confirm_originals, *count, *back, *footer_page, *footer_running, *footer_result;
};
constexpr ArcStrings kArcStrings[] = {
    {   // English
        "Game archives",
        "Repacks the game's archives with zstd for faster loading.",
        "Game archives",
        "{n} / {total} archives repacked",
        "Repack archives",
        "Makes a zstd copy (.zst) of every archive for faster loading. Takes at least 10 minutes.",
        "Delete repacked archives",
        "Deletes the .zst copies whose original archive is still there; the game then reads the originals again.",
        "Delete original archives",
        "Deletes the original archives that have a checked .zst copy, to free space. This cannot be undone.",
        "Not enough free space on the microSD card: {free} free, {need} needed.",
        "Repacking archives",
        "Deleting repacked archives",
        "Deleting original archives",
        "Archive",
        "Repacked",
        "Already repacked",
        "Damaged, made again",
        "Failed",
        "Written",
        "Time",
        "Deleted",
        "Kept",
        "Archives repacked",
        "Repacked archives deleted",
        "Original archives deleted",
        "Every archive has a checked .zst copy; the game reads the copies.",
        "Some archives were not repacked (see the log); the game keeps reading their originals.",
        "Stopped. Start again to finish: copies already made are kept.",
        "Done. Files without their counterpart were kept.",
        "Delete the repacked archives?",
        "Delete the original archives?",
        "Delete",
        "Cancel",
        "Only copies whose original archive is still there are deleted.",
        "Each original is deleted only after its .zst copy has been checked. This cannot be undone.",
        "{n} archives, {size}",
        "Back",
        "Up / Down: choose · A: start · B: back",
        "B: stop",
        "Up / Down: choose · A: select · B: back",
    },
    {   // Deutsch
        "Spielarchive",
        "Packt die Archive des Spiels mit zstd neu, für schnelleres Laden.",
        "Spielarchive",
        "{n} / {total} Archive neu gepackt",
        "Archive neu packen",
        "Erstellt von jedem Archiv eine zstd-Kopie (.zst) für schnelleres Laden. Dauert mindestens 10 Minuten.",
        "Neu gepackte Archive löschen",
        "Löscht die .zst-Kopien, deren Original-Archiv noch vorhanden ist; das Spiel liest dann wieder die Originale.",
        "Original-Archive löschen",
        "Löscht die Original-Archive, die eine geprüfte .zst-Kopie haben, um Platz zu schaffen. Das lässt sich nicht rückgängig machen.",
        "Nicht genug freier Platz auf der microSD-Karte: {free} frei, {need} benötigt.",
        "Archive werden neu gepackt",
        "Neu gepackte Archive werden gelöscht",
        "Original-Archive werden gelöscht",
        "Archiv",
        "Neu gepackt",
        "Bereits neu gepackt",
        "Beschädigt, neu erstellt",
        "Fehlgeschlagen",
        "Geschrieben",
        "Zeit",
        "Gelöscht",
        "Behalten",
        "Archive neu gepackt",
        "Neu gepackte Archive gelöscht",
        "Original-Archive gelöscht",
        "Jedes Archiv hat eine geprüfte .zst-Kopie; das Spiel liest die Kopien.",
        "Einige Archive wurden nicht neu gepackt (siehe Protokoll); das Spiel liest weiter ihre Originale.",
        "Abgebrochen. Erneut starten, um fertig zu werden: bereits erstellte Kopien bleiben erhalten.",
        "Fertig. Dateien ohne Gegenstück wurden behalten.",
        "Neu gepackte Archive löschen?",
        "Original-Archive löschen?",
        "Löschen",
        "Abbrechen",
        "Gelöscht werden nur Kopien, deren Original-Archiv noch vorhanden ist.",
        "Jedes Original wird erst gelöscht, nachdem seine .zst-Kopie geprüft wurde. Das lässt sich nicht rückgängig machen.",
        "{n} Archive, {size}",
        "Zurück",
        "Oben / Unten: auswählen · A: starten · B: zurück",
        "B: abbrechen",
        "Oben / Unten: auswählen · A: wählen · B: zurück",
    },
    {   // Français
        "Archives du jeu",
        "Recompresse les archives du jeu avec zstd pour charger plus vite.",
        "Archives du jeu",
        "{n} / {total} archives recompressées",
        "Recompresser les archives",
        "Crée une copie zstd (.zst) de chaque archive pour des chargements plus rapides. Prend au moins 10 minutes.",
        "Supprimer les archives recompressées",
        "Supprime les copies .zst dont l'archive d'origine est toujours présente ; le jeu relit alors les originaux.",
        "Supprimer les archives d'origine",
        "Supprime les archives d'origine qui ont une copie .zst vérifiée, pour libérer de l'espace. Action irréversible.",
        "Espace libre insuffisant sur la carte microSD : {free} libres, {need} nécessaires.",
        "Recompression des archives",
        "Suppression des archives recompressées",
        "Suppression des archives d'origine",
        "Archive",
        "Recompressées",
        "Déjà recompressées",
        "Endommagées, refaites",
        "Échecs",
        "Écrit",
        "Durée",
        "Supprimées",
        "Conservées",
        "Archives recompressées",
        "Archives recompressées supprimées",
        "Archives d'origine supprimées",
        "Chaque archive a une copie .zst vérifiée ; le jeu lit les copies.",
        "Certaines archives n'ont pas été recompressées (voir le journal) ; le jeu continue de lire leurs originaux.",
        "Interrompu. Relancez pour terminer : les copies déjà créées sont conservées.",
        "Terminé. Les fichiers sans leur équivalent ont été conservés.",
        "Supprimer les archives recompressées ?",
        "Supprimer les archives d'origine ?",
        "Supprimer",
        "Annuler",
        "Seules les copies dont l'archive d'origine est toujours présente sont supprimées.",
        "Chaque original n'est supprimé qu'après vérification de sa copie .zst. Action irréversible.",
        "{n} archives, {size}",
        "Retour",
        "Haut / Bas : choisir · A : lancer · B : retour",
        "B : arrêter",
        "Haut / Bas : choisir · A : valider · B : retour",
    },
    {   // Español
        "Archivos del juego",
        "Vuelve a empaquetar los archivos del juego con zstd para cargar más rápido.",
        "Archivos del juego",
        "{n} / {total} archivos reempaquetados",
        "Reempaquetar archivos",
        "Crea una copia zstd (.zst) de cada archivo para cargar más rápido. Tarda al menos 10 minutos.",
        "Eliminar archivos reempaquetados",
        "Borra las copias .zst cuyo archivo original sigue presente; el juego vuelve a leer los originales.",
        "Eliminar archivos originales",
        "Borra los archivos originales que tienen una copia .zst comprobada, para liberar espacio. No se puede deshacer.",
        "No hay suficiente espacio libre en la tarjeta microSD: {free} libres, {need} necesarios.",
        "Reempaquetando archivos",
        "Eliminando archivos reempaquetados",
        "Eliminando archivos originales",
        "Archivo",
        "Reempaquetados",
        "Ya reempaquetados",
        "Dañados, rehechos",
        "Fallidos",
        "Escrito",
        "Tiempo",
        "Eliminados",
        "Conservados",
        "Archivos reempaquetados",
        "Archivos reempaquetados eliminados",
        "Archivos originales eliminados",
        "Cada archivo tiene una copia .zst comprobada; el juego lee las copias.",
        "Algunos archivos no se reempaquetaron (ver el registro); el juego sigue leyendo sus originales.",
        "Detenido. Vuelve a empezar para terminar: las copias ya creadas se conservan.",
        "Hecho. Se conservaron los archivos sin su correspondiente.",
        "¿Eliminar los archivos reempaquetados?",
        "¿Eliminar los archivos originales?",
        "Eliminar",
        "Cancelar",
        "Solo se borran las copias cuyo archivo original sigue presente.",
        "Cada original solo se borra después de comprobar su copia .zst. No se puede deshacer.",
        "{n} archivos, {size}",
        "Volver",
        "Arriba / Abajo: elegir · A: iniciar · B: volver",
        "B: detener",
        "Arriba / Abajo: elegir · A: aceptar · B: volver",
    },
    {   // Italiano
        "Archivi di gioco",
        "Ricomprime gli archivi del gioco con zstd per caricamenti più rapidi.",
        "Archivi di gioco",
        "{n} / {total} archivi ricompressi",
        "Ricomprimi archivi",
        "Crea una copia zstd (.zst) di ogni archivio per caricamenti più rapidi. Richiede almeno 10 minuti.",
        "Elimina archivi ricompressi",
        "Elimina le copie .zst il cui archivio originale è ancora presente; il gioco torna a leggere gli originali.",
        "Elimina archivi originali",
        "Elimina gli archivi originali che hanno una copia .zst verificata, per liberare spazio. L'operazione è irreversibile.",
        "Spazio libero insufficiente sulla scheda microSD: {free} liberi, {need} necessari.",
        "Ricompressione degli archivi",
        "Eliminazione degli archivi ricompressi",
        "Eliminazione degli archivi originali",
        "Archivio",
        "Ricompressi",
        "Già ricompressi",
        "Danneggiati, rifatti",
        "Non riusciti",
        "Scritti",
        "Tempo",
        "Eliminati",
        "Mantenuti",
        "Archivi ricompressi",
        "Archivi ricompressi eliminati",
        "Archivi originali eliminati",
        "Ogni archivio ha una copia .zst verificata; il gioco legge le copie.",
        "Alcuni archivi non sono stati ricompressi (vedi il registro); il gioco continua a leggere i loro originali.",
        "Interrotto. Avvia di nuovo per completare: le copie già create vengono mantenute.",
        "Fatto. I file senza la loro controparte sono stati mantenuti.",
        "Eliminare gli archivi ricompressi?",
        "Eliminare gli archivi originali?",
        "Elimina",
        "Annulla",
        "Vengono eliminate solo le copie il cui archivio originale è ancora presente.",
        "Ogni originale viene eliminato solo dopo la verifica della sua copia .zst. L'operazione è irreversibile.",
        "{n} archivi, {size}",
        "Indietro",
        "Su / Giù: scegli · A: avvia · B: indietro",
        "B: interrompi",
        "Su / Giù: scegli · A: conferma · B: indietro",
    },
    {   // Polski
        "Archiwa gry",
        "Pakuje archiwa gry na nowo za pomocą zstd, aby szybciej się wczytywały.",
        "Archiwa gry",
        "Przepakowane archiwa: {n} / {total}",
        "Przepakuj archiwa",
        "Tworzy kopię zstd (.zst) każdego archiwum, by gra wczytywała się szybciej. Trwa co najmniej 10 minut.",
        "Usuń przepakowane archiwa",
        "Usuwa kopie .zst, których oryginalne archiwum nadal istnieje; gra znów czyta oryginały.",
        "Usuń oryginalne archiwa",
        "Usuwa oryginalne archiwa, które mają sprawdzoną kopię .zst, aby zwolnić miejsce. Tego nie można cofnąć.",
        "Za mało wolnego miejsca na karcie microSD: wolne {free}, potrzebne {need}.",
        "Przepakowywanie archiwów",
        "Usuwanie przepakowanych archiwów",
        "Usuwanie oryginalnych archiwów",
        "Archiwum",
        "Przepakowane",
        "Już przepakowane",
        "Uszkodzone, utworzone ponownie",
        "Błędy",
        "Zapisano",
        "Czas",
        "Usunięte",
        "Zachowane",
        "Archiwa przepakowane",
        "Przepakowane archiwa usunięte",
        "Oryginalne archiwa usunięte",
        "Każde archiwum ma sprawdzoną kopię .zst; gra czyta kopie.",
        "Niektóre archiwa nie zostały przepakowane (patrz dziennik); gra nadal czyta ich oryginały.",
        "Przerwano. Uruchom ponownie, aby dokończyć: już utworzone kopie zostają.",
        "Gotowe. Pliki bez odpowiednika zostały zachowane.",
        "Usunąć przepakowane archiwa?",
        "Usunąć oryginalne archiwa?",
        "Usuń",
        "Anuluj",
        "Usuwane są tylko kopie, których oryginalne archiwum nadal istnieje.",
        "Każdy oryginał jest usuwany dopiero po sprawdzeniu jego kopii .zst. Tego nie można cofnąć.",
        "Archiwa: {n}, {size}",
        "Wstecz",
        "Góra / Dół: wybór · A: rozpocznij · B: wstecz",
        "B: zatrzymaj",
        "Góra / Dół: wybór · A: zatwierdź · B: wstecz",
    },
    {   // Čeština
        "Archivy hry",
        "Znovu zabalí archivy hry pomocí zstd pro rychlejší načítání.",
        "Archivy hry",
        "Přebalené archivy: {n} / {total}",
        "Přebalit archivy",
        "Vytvoří kopii zstd (.zst) každého archivu pro rychlejší načítání. Trvá nejméně 10 minut.",
        "Smazat přebalené archivy",
        "Smaže kopie .zst, jejichž původní archiv stále existuje; hra pak znovu čte originály.",
        "Smazat původní archivy",
        "Smaže původní archivy, které mají zkontrolovanou kopii .zst, a uvolní tak místo. Nelze vrátit zpět.",
        "Na kartě microSD není dost volného místa: volné {free}, potřeba {need}.",
        "Přebalování archivů",
        "Mazání přebalených archivů",
        "Mazání původních archivů",
        "Archiv",
        "Přebaleno",
        "Již přebaleno",
        "Poškozené, vytvořeny znovu",
        "Selhalo",
        "Zapsáno",
        "Čas",
        "Smazáno",
        "Ponecháno",
        "Archivy přebaleny",
        "Přebalené archivy smazány",
        "Původní archivy smazány",
        "Každý archiv má zkontrolovanou kopii .zst; hra čte kopie.",
        "Některé archivy nebyly přebaleny (viz protokol); hra dál čte jejich originály.",
        "Přerušeno. Spusťte znovu pro dokončení: již vytvořené kopie zůstanou.",
        "Hotovo. Soubory bez protějšku byly ponechány.",
        "Smazat přebalené archivy?",
        "Smazat původní archivy?",
        "Smazat",
        "Zrušit",
        "Smažou se jen kopie, jejichž původní archiv stále existuje.",
        "Každý originál se smaže až po kontrole jeho kopie .zst. Nelze vrátit zpět.",
        "Archivy: {n}, {size}",
        "Zpět",
        "Nahoru / Dolů: výběr · A: spustit · B: zpět",
        "B: zastavit",
        "Nahoru / Dolů: výběr · A: potvrdit · B: zpět",
    },
    {   // Русский
        "Архивы игры",
        "Перепаковывает архивы игры с помощью zstd для более быстрой загрузки.",
        "Архивы игры",
        "Перепаковано архивов: {n} / {total}",
        "Перепаковать архивы",
        "Создаёт копию zstd (.zst) каждого архива для более быстрой загрузки. Занимает не менее 10 минут.",
        "Удалить перепакованные архивы",
        "Удаляет копии .zst, у которых исходный архив ещё на месте; затем игра снова читает оригиналы.",
        "Удалить исходные архивы",
        "Удаляет исходные архивы, у которых есть проверенная копия .zst, чтобы освободить место. Это нельзя отменить.",
        "Недостаточно свободного места на карте microSD: свободно {free}, нужно {need}.",
        "Перепаковка архивов",
        "Удаление перепакованных архивов",
        "Удаление исходных архивов",
        "Архив",
        "Перепаковано",
        "Уже перепаковано",
        "Повреждённые, созданы заново",
        "Ошибки",
        "Записано",
        "Время",
        "Удалено",
        "Оставлено",
        "Архивы перепакованы",
        "Перепакованные архивы удалены",
        "Исходные архивы удалены",
        "У каждого архива есть проверенная копия .zst; игра читает копии.",
        "Некоторые архивы не были перепакованы (см. журнал); игра по-прежнему читает их оригиналы.",
        "Остановлено. Запустите снова, чтобы закончить: уже созданные копии сохраняются.",
        "Готово. Файлы без пары оставлены.",
        "Удалить перепакованные архивы?",
        "Удалить исходные архивы?",
        "Удалить",
        "Отмена",
        "Удаляются только копии, у которых исходный архив ещё на месте.",
        "Каждый оригинал удаляется только после проверки его копии .zst. Это нельзя отменить.",
        "Архивов: {n}, {size}",
        "Назад",
        "Вверх / Вниз: выбор · A: начать · B: назад",
        "B: остановить",
        "Вверх / Вниз: выбор · A: выбрать · B: назад",
    },
    {   // 日本語
        "ゲームアーカイブ",
        "ゲームのアーカイブを zstd で再圧縮して読み込みを速くします。",
        "ゲームアーカイブ",
        "再圧縮済みのアーカイブ:{n} / {total}",
        "アーカイブを再圧縮",
        "ロードを速くするため、各アーカイブの zstd コピー (.zst) を作成します。10分以上かかります。",
        "再圧縮したアーカイブを削除",
        "元のアーカイブが残っている .zst コピーを削除します。以後ゲームは元のファイルを読み込みます。",
        "元のアーカイブを削除",
        "確認済みの .zst コピーがある元のアーカイブを削除して空き容量を増やします。元に戻せません。",
        "microSD カードの空き容量が足りません:空き {free}、必要 {need}。",
        "アーカイブを再圧縮中",
        "再圧縮したアーカイブを削除中",
        "元のアーカイブを削除中",
        "アーカイブ",
        "再圧縮済み",
        "作成済み",
        "破損、再作成",
        "失敗",
        "書き込み",
        "時間",
        "削除済み",
        "残したもの",
        "アーカイブの再圧縮完了",
        "再圧縮したアーカイブを削除しました",
        "元のアーカイブを削除しました",
        "すべてのアーカイブに確認済みの .zst コピーがあり、ゲームはコピーを読み込みます。",
        "再圧縮できなかったアーカイブがあります(ログを参照)。それらは元のファイルが引き続き使われます。",
        "中止しました。もう一度開始すると続きから行います(作成済みのコピーは残ります)。",
        "完了しました。対応するファイルがないものは残しました。",
        "再圧縮したアーカイブを削除しますか?",
        "元のアーカイブを削除しますか?",
        "削除",
        "キャンセル",
        "元のアーカイブが残っているコピーだけが削除されます。",
        "元のファイルは、その .zst コピーを確認してから削除されます。元に戻せません。",
        "アーカイブ {n} 個、{size}",
        "戻る",
        "上 / 下:選択 · A:開始 · B:戻る",
        "B:中止",
        "上 / 下:選択 · A:決定 · B:戻る",
    },
    {   // 한국어
        "게임 아카이브",
        "게임 아카이브를 zstd로 다시 압축해 더 빨리 불러옵니다.",
        "게임 아카이브",
        "다시 압축한 아카이브: {n} / {total}",
        "아카이브 다시 압축",
        "로딩을 빠르게 하기 위해 각 아카이브의 zstd 사본(.zst)을 만듭니다. 10분 이상 걸립니다.",
        "다시 압축한 아카이브 삭제",
        "원본 아카이브가 남아 있는 .zst 사본을 삭제합니다. 이후 게임은 원본을 다시 읽습니다.",
        "원본 아카이브 삭제",
        "확인된 .zst 사본이 있는 원본 아카이브를 삭제해 공간을 확보합니다. 되돌릴 수 없습니다.",
        "microSD 카드의 여유 공간이 부족합니다: 여유 {free}, 필요 {need}.",
        "아카이브 다시 압축 중",
        "다시 압축한 아카이브 삭제 중",
        "원본 아카이브 삭제 중",
        "아카이브",
        "다시 압축함",
        "이미 압축됨",
        "손상, 다시 만듦",
        "실패",
        "기록함",
        "시간",
        "삭제함",
        "남김",
        "아카이브 다시 압축 완료",
        "다시 압축한 아카이브 삭제 완료",
        "원본 아카이브 삭제 완료",
        "모든 아카이브에 확인된 .zst 사본이 있으며, 게임은 사본을 읽습니다.",
        "다시 압축하지 못한 아카이브가 있습니다(로그 참조). 게임은 그 원본을 계속 읽습니다.",
        "중지했습니다. 다시 시작하면 마저 진행합니다(이미 만든 사본은 남습니다).",
        "완료했습니다. 짝이 되는 파일이 없는 것은 남겨 두었습니다.",
        "다시 압축한 아카이브를 삭제할까요?",
        "원본 아카이브를 삭제할까요?",
        "삭제",
        "취소",
        "원본 아카이브가 남아 있는 사본만 삭제됩니다.",
        "각 원본은 .zst 사본을 확인한 뒤에만 삭제됩니다. 되돌릴 수 없습니다.",
        "아카이브 {n}개, {size}",
        "뒤로",
        "위 / 아래: 선택 · A: 시작 · B: 뒤로",
        "B: 중지",
        "위 / 아래: 선택 · A: 결정 · B: 뒤로",
    },
};
static_assert(sizeof(kArcStrings) / sizeof(kArcStrings[0]) == sizeof(kLanguages) / sizeof(kLanguages[0]),
              "an ArcStrings for each language");


// mf2 (2026-10-25): the Language row's choices: the game's languages, then the language packs.
struct Choice {
  std::string key;   // the settings file's value: kLanguages' key, or the pack's name (its zip's)
  std::string name;  // in its own language
  uint32_t xbox = 1; // user_language (kLanguages' type)
  std::string pack;  // mf2_lang ("" for the game's own)
  Strings strings{};
  AchStrings ach{};  // mf2 (2026-10-28)
  DbgStrings dbg{};  // mf2 (2026-12-05)
  int base = 0;      // kLanguages' index of the game's language under it
  int game = -1;     // mf2_nx (2026-12-14): g_game_languages' index of its folder (-1: none, the game's default)
};
std::vector<mf2::LangPack> g_packs;  // the Strings' text points into these
std::vector<Choice> g_choices;
int g_default_choice = 0;  // mf2_nx (2026-12-14): the plain sds folder's language (the game's default)

// mf2_nx (2026-12-14): the game's languages, found as the game finds them. Mafia2LoaderLib lists game:\sds* and reads
// each folder's info (game:\%s\info); Mafia2_ReleaseDLL lists sds_* beside the plain sds and reads the same files.
// An info is an XML <localization>: <props> (id, displayName, default) and, for each platform, the languages and
// locales that choose the folder (<xbox360>: XLanguage and XC_LOCALE numbers). The game takes the first folder that
// lists XGetLanguage, else the first that lists XGetLocale (from XConfig's country), else the default one (the plain
// sds), else the first (LoaderLib sub_83094140; ReleaseDLL sub_88CB7E38: sub_88CB7CC8 by language, sub_88CB7B50 by
// locale).
struct GameLanguage {
  std::string folder;                        // "sds", "sds_de"
  std::string id, display;                   // <props>: <id>, <displayName>
  bool is_default = false;                   // <default>true (the plain sds)
  std::vector<uint32_t> languages, locales;  // <xbox360>
  int ui = -1;                               // kLanguages' index; -1: a language the port has no texts for
};
std::vector<GameLanguage> g_game_languages;
constexpr const char *kAssets = "sdmc:/switch/mf2_nx/assets";

std::string Lower(std::string v) {
  for (char &ch : v)
    ch = char(std::tolower(static_cast<unsigned char>(ch)));
  return v;
}

// The text between <tag> and </tag> in s[from, to), trimmed; "" when there is none.
std::string XmlText(const std::string &s, const std::string &tag, size_t from = 0, size_t to = std::string::npos) {
  const std::string open = "<" + tag + ">", close = "</" + tag + ">";
  const size_t a = s.find(open, from);
  if (a == std::string::npos || (to != std::string::npos && a >= to))
    return {};
  const size_t b = s.find(close, a + open.size());
  if (b == std::string::npos || (to != std::string::npos && b > to))
    return {};
  std::string v = s.substr(a + open.size(), b - a - open.size());
  const size_t x = v.find_first_not_of(" \t\r\n"), y = v.find_last_not_of(" \t\r\n");
  return x == std::string::npos ? std::string() : v.substr(x, y - x + 1);
}

// The numbers of the <item>s in a block.
std::vector<uint32_t> XmlItems(const std::string &block) {
  std::vector<uint32_t> out;
  for (size_t i = 0; (i = block.find("<item>", i)) != std::string::npos; i += 6)
    out.push_back(uint32_t(std::strtoul(block.c_str() + i + 6, nullptr, 10)));
  return out;
}

bool Lists(const std::vector<uint32_t> &v, uint32_t x) { return std::find(v.begin(), v.end(), x) != v.end(); }

void ScanGameLanguages() {
  g_game_languages.clear();
  std::vector<std::string> folders;
  std::error_code ec;
  for (std::filesystem::directory_iterator it(kAssets, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (Lower(name).compare(0, 3, "sds") == 0 && it->is_directory(ec))
      folders.push_back(name);
  }
  // The plain sds first, then by name (the game's lists give the same folders; only a language two folders listed
  // would depend on their order).
  std::sort(folders.begin(), folders.end(), [](const std::string &a, const std::string &b) {
    const bool pa = Lower(a) == "sds", pb = Lower(b) == "sds";
    return pa != pb ? pa : Lower(a) < Lower(b);
  });
  for (const std::string &folder : folders) {
    std::ifstream in(std::string(kAssets) + "/" + folder + "/info", std::ios::binary);
    if (!in)
      continue;
    const std::string xml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    GameLanguage g;
    g.folder = folder;
    const size_t props = xml.find("<props>"), props_end = xml.find("</props>");
    g.id = XmlText(xml, "id", props, props_end);
    g.display = XmlText(xml, "displayName", props, props_end);
    g.is_default = Lower(XmlText(xml, "default", props, props_end)) == "true";
    const std::string x360 = XmlText(xml, "xbox360");
    g.languages = XmlItems(XmlText(x360, "language"));
    g.locales = XmlItems(XmlText(x360, "locale"));
    if (g.id.empty() && g.display.empty())
      continue;
    // Its texts: by the game's name for it, else by its Xbox 360 language.
    for (int i = 0; i < kLanguageCount && g.ui < 0; i++)
      if (Lower(g.id) == Lower(kLanguages[i].info_id) || Lower(g.display) == Lower(kLanguages[i].info_id))
        g.ui = i;
    for (int i = 0; i < kLanguageCount && g.ui < 0; i++)
      if (kLanguages[i].xbox && Lists(g.languages, kLanguages[i].xbox))
        g.ui = i;
    std::string langs, locs;
    for (uint32_t v : g.languages)
      langs += (langs.empty() ? "" : ", ") + std::to_string(v);
    for (uint32_t v : g.locales)
      locs += (locs.empty() ? "" : ", ") + std::to_string(v);
    REXLOG_INFO("[menu] the game's language {}: {} (Xbox 360 language {}, locale {}){}{}", folder, g.id,
                langs.empty() ? "none" : langs, locs.empty() ? "none" : locs, g.is_default ? ", the default" : "",
                g.ui < 0 ? ", no texts of the port (English)" : "");
    g_game_languages.push_back(std::move(g));
  }
}

// XConfig's user country -> XC_LOCALE: the XDK's table (the game's own copy, ReleaseDLL sub_88D8D0C8, gives the same
// for countries 5-109, the ones it maps).
constexpr uint8_t kLocaleOfCountry[] = {
    0,  43, 0,  0, 40, 2,  1,  0,  3,  0,  0,  0,  0,  4,  0,  0,  5,  0,  33, 6,  7,  8,  0,
    9,  13, 10, 0, 0,  0,  0,  0,  31, 11, 0,  12, 35, 0,  14, 0,  15, 0,  0,  16, 0,  18, 42,
    17, 0,  0,  0, 19, 0,  0,  20, 0,  0,  21, 0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  22, 0, 0,  23, 25, 24, 0,  0,  0,  0,  0,  26, 0,  27, 0,  0,  0,  37, 41, 32, 28,
    0,  29, 0,  0, 0,  0,  0,  39, 0,  34, 0,  36, 0,  0,  0,  0,  0,  30, 0,  38,
};
uint32_t LocaleOfCountry(uint32_t country) {
  return country >= 5 && country < sizeof(kLocaleOfCountry) ? kLocaleOfCountry[country] : 0;
}

// The folder the game's rule takes for an Xbox 360 language and locale (-1: no folders).
int GameFolderFor(uint32_t language, uint32_t locale) {
  for (size_t i = 0; i < g_game_languages.size(); i++)
    if (Lists(g_game_languages[i].languages, language))
      return int(i);
  for (size_t i = 0; i < g_game_languages.size(); i++)
    if (Lists(g_game_languages[i].locales, locale))
      return int(i);
  for (size_t i = 0; i < g_game_languages.size(); i++)
    if (g_game_languages[i].is_default)
      return int(i);
  return g_game_languages.empty() ? -1 : 0;
}

// The Xbox 360 language, and for a folder only its locale chooses (Czech) the country too (-1: unchanged), that make
// the game take the choice's folder. The language: the folder's first; without one, a language no folder lists, so
// the game goes on to the locale: the first country whose locale the folder lists. Logged with the folder the game's
// rule gives for them.
void GameValues(const Choice &c, uint32_t &language, int32_t &country) {
  country = -1;
  language = c.xbox ? c.xbox : 1;
  if (c.game < 0 || c.game >= int(g_game_languages.size())) {
    REXLOG_INFO("[menu] {}: no folder of the game's for it: the game takes its default", c.key);
    return;
  }
  const GameLanguage &g = g_game_languages[c.game];
  if (!g.languages.empty()) {
    language = g.languages[0];
  } else {
    for (uint32_t l = 1; l <= 12; l++) {
      bool listed = false;
      for (const GameLanguage &o : g_game_languages)
        listed = listed || Lists(o.languages, l);
      if (!listed) {
        language = l;
        break;
      }
    }
    for (uint32_t k = 5; k < sizeof(kLocaleOfCountry); k++)
      if (kLocaleOfCountry[k] && Lists(g.locales, kLocaleOfCountry[k])) {
        country = int32_t(k);
        break;
      }
  }
  const uint32_t locale = LocaleOfCountry(country >= 0 ? uint32_t(country) : REXCVAR_GET(user_country));
  const int got = GameFolderFor(language, locale);
  if (got == c.game)
    REXLOG_INFO("[menu] the game's language: {} ({}) by Xbox 360 language {}{}", g.folder, g.id, language,
                country >= 0 ? fmt::format(" and country {} (locale {})", country, locale) : std::string());
  else
    REXLOG_WARN("[menu] the game's language: {} wanted, but its rule gives {} (Xbox 360 language {}, locale {})",
                g.folder, got >= 0 ? g_game_languages[got].folder : std::string("none"), language, locale);
}

// A pack's text for a format string: only when it has the same conversions as the base's (a wrong one would crash).
bool SameConversions(const char *a, const char *b) {
  auto count = [](const char *s) {
    int n = 0;
    for (; *s; ++s)
      if (*s == '%')
        n += s[1] == 'd' ? 1 : 100;
    return n;
  };
  return count(a) == count(b);
}

void BuildChoices() {
  g_choices.clear();
  // mf2_nx (2026-12-14): the game's languages, in its folders' order (was kLanguages, fixed).
  ScanGameLanguages();
  auto have = [](const std::string &key) {
    for (const Choice &c : g_choices)
      if (c.key == key)
        return true;
    return false;
  };
  for (int g = 0; g < int(g_game_languages.size()); g++) {
    const GameLanguage &l = g_game_languages[g];
    if (l.ui >= 0) {
      const Language &k = kLanguages[l.ui];
      if (have(k.key))
        continue;  // a second folder of the same language: the game's rule takes the first
      g_choices.push_back({k.key, k.name, k.xbox, "", kStrings[l.ui], kAchStrings[l.ui], kDbgStrings[l.ui], l.ui, g});
    } else {
      // A language the port has no texts for: its own name, the texts in English.
      const std::string key = Lower(l.id.empty() ? l.display : l.id);
      if (have(key))
        continue;
      g_choices.push_back({key, l.display.empty() ? l.id : l.display, l.languages.empty() ? 1u : l.languages[0], "",
                           kStrings[0], kAchStrings[0], kDbgStrings[0], 0, g});
    }
  }
  if (g_choices.empty()) {
    REXLOG_WARN("[menu] no sds folder with an info file in {}: English only", kAssets);
    g_choices.push_back({kLanguages[0].key, kLanguages[0].name, kLanguages[0].xbox, "", kStrings[0], kAchStrings[0],
                         kDbgStrings[0], 0, -1});
  }
  // The default: the plain sds folder's language (the game's own default), else the info's default, else the first.
  g_default_choice = -1;
  for (int pass = 0; pass < 2 && g_default_choice < 0; pass++)
    for (int i = 0; i < int(g_choices.size()) && g_default_choice < 0; i++) {
      const int g = g_choices[i].game;
      if (g >= 0 && (pass == 0 ? Lower(g_game_languages[g].folder) == "sds" : g_game_languages[g].is_default))
        g_default_choice = i;
    }
  if (g_default_choice < 0)
    g_default_choice = 0;
  if (REXCVAR_GET(mf2_diag_all_languages))
    for (int i = 0; i < kLanguageCount; i++)
      if (!have(kLanguages[i].key))
        g_choices.push_back({kLanguages[i].key, kLanguages[i].name, kLanguages[i].xbox, "", kStrings[i],
                             kAchStrings[i], kDbgStrings[i], i, -1});
  {
    std::string list;
    for (const Choice &c : g_choices)
      list += (list.empty() ? "" : ", ") + c.name +
              (c.game >= 0 ? " (" + g_game_languages[c.game].folder + ")" : std::string(" (no folder)"));
    REXLOG_INFO("[menu] languages: {}; the default {}", list, g_choices[g_default_choice].name);
  }
  g_packs = mf2::ListLangPacks();
  for (const mf2::LangPack &p : g_packs) {
    int base = 0;
    for (int i = 0; i < kLanguageCount; i++)
      if (p.base == kLanguages[i].key)
        base = i;
    // The game's language under the pack: its base's folder, else the game's default.
    int game = g_choices[g_default_choice].game;
    for (const Choice &o : g_choices)
      if (o.pack.empty() && o.key == kLanguages[base].key && o.game >= 0)
        game = o.game;
    Choice c{p.name,          p.display_name,     kLanguages[base].xbox, p.name, kStrings[base], kAchStrings[base],
             kDbgStrings[base], base, game};
    struct Field {
      const char *key;
      const char *Strings::*member;
    };
    static constexpr Field kFields[] = {
        {"menu_title", &Strings::title}, {"menu_language", &Strings::language},
        {"menu_interval", &Strings::interval}, {"menu_resolution", &Strings::resolution},
        {"menu_aa", &Strings::aa}, {"menu_upscaler", &Strings::upscaler}, {"menu_start", &Strings::start},
        {"menu_off", &Strings::off}, {"menu_bilinear", &Strings::bilinear},
        {"menu_interval_value", &Strings::interval_value}, {"menu_note_language", &Strings::note_language},
        {"menu_note_interval", &Strings::note_interval}, {"menu_note_res_576", &Strings::note_res_576},
        {"menu_note_res_720", &Strings::note_res_720}, {"menu_note_aa_off", &Strings::note_aa_off},
        {"menu_note_aa_msaa", &Strings::note_aa_msaa}, {"menu_note_up_720", &Strings::note_up_720},
        {"menu_note_up_bilinear", &Strings::note_up_bilinear}, {"menu_note_up_lanczos", &Strings::note_up_lanczos},
        {"menu_note_up_fsr1", &Strings::note_up_fsr1}, {"menu_note_start", &Strings::note_start},
        {"menu_footer", &Strings::footer}, {"menu_reset", &Strings::reset}, {"menu_note_reset", &Strings::note_reset},
        {"menu_note_aa_fsr3", &Strings::note_aa_fsr3}, {"menu_note_up_fsr3", &Strings::note_up_fsr3},
        {"menu_handheld", &Strings::handheld}, {"menu_docked", &Strings::docked},
        {"menu_note_handheld", &Strings::note_handheld}, {"menu_note_docked", &Strings::note_docked},
        {"menu_current", &Strings::current}, {"menu_note_res_900", &Strings::note_res_900},
        {"menu_note_res_1080", &Strings::note_res_1080}, {"menu_note_up_hi", &Strings::note_up_hi},
        {"menu_note_up_tv", &Strings::note_up_tv}, {"menu_note_up_down_tv", &Strings::note_up_down_tv},
        {"menu_sub_footer", &Strings::sub_footer},
        {"menu_dynres", &Strings::dynres}, {"menu_on", &Strings::on}, {"menu_note_dynres", &Strings::note_dynres},
        {"menu_shared", &Strings::shared}, {"menu_note_shared", &Strings::note_shared},  // mf2 (2026-12-02)
        {"menu_aa_proprietary", &Strings::aa_proprietary},                           // mf2_nx (2026-12-14)
        {"menu_note_aa_smaa", &Strings::note_aa_smaa}, {"menu_not_available", &Strings::not_available},
    };
    for (const Field &f : kFields) {
      auto it = p.port.find(f.key);
      if (it == p.port.end() || it->second.empty())
        continue;
      if (f.member == &Strings::interval_value && !SameConversions(it->second.c_str(), c.strings.interval_value))
        continue;
      c.strings.*f.member = it->second.c_str();
    }
    // mf2 (2026-10-28): the achievement pages' text.
    struct AchField {
      const char *key;
      const char *AchStrings::*member;
    };
    static constexpr AchField kAchFields[] = {
        {"menu_achievements", &AchStrings::row}, {"menu_note_achievements", &AchStrings::note_row},
        {"ach_title", &AchStrings::title}, {"ach_unlocked", &AchStrings::unlocked}, {"ach_all", &AchStrings::all},
        {"ach_note_unlocked", &AchStrings::note_unlocked}, {"ach_note_all", &AchStrings::note_all},
        {"ach_none", &AchStrings::none}, {"ach_no_data", &AchStrings::no_data},
        {"ach_footer", &AchStrings::footer_page}, {"ach_list_footer", &AchStrings::footer_list},
        {"ach_date", &AchStrings::date},
    };
    for (const AchField &f : kAchFields) {
      auto it = p.port.find(f.key);
      if (it != p.port.end() && !it->second.empty())
        c.ach.*f.member = it->second.c_str();
    }
    // mf2 (2026-12-05): the Debug settings pages' text.
    struct DbgField {
      const char *key;
      const char *DbgStrings::*member;
    };
    static constexpr DbgField kDbgFields[] = {
        {"menu_debug", &DbgStrings::row}, {"menu_note_debug", &DbgStrings::note_row},
        {"dbg_title", &DbgStrings::title}, {"dbg_check", &DbgStrings::check},
        {"dbg_note_check", &DbgStrings::note_check}, {"dbg_checking", &DbgStrings::checking},
        {"dbg_file", &DbgStrings::file}, {"dbg_correct", &DbgStrings::correct}, {"dbg_wrong", &DbgStrings::wrong},
        {"dbg_missing", &DbgStrings::missing}, {"dbg_note_correct", &DbgStrings::note_correct},
        {"dbg_note_wrong", &DbgStrings::note_wrong}, {"dbg_note_missing", &DbgStrings::note_missing},
        {"dbg_no_list", &DbgStrings::no_list}, {"dbg_none", &DbgStrings::none},
        {"dbg_footer", &DbgStrings::footer_page}, {"dbg_checking_footer", &DbgStrings::footer_checking},
        {"dbg_list_footer", &DbgStrings::footer_list},
        {"dbg_logging", &DbgStrings::logging}, {"dbg_note_logging", &DbgStrings::note_logging},
        {"dbg_logging_footer", &DbgStrings::footer_logging},
        {"dbg_note_log_diagnostics", &DbgStrings::note_log_diagnostics},
        {"dbg_note_game_log", &DbgStrings::note_game_log}, {"dbg_note_texture_log", &DbgStrings::note_texture_log},
        {"dbg_note_burst_log", &DbgStrings::note_burst_log}, {"dbg_note_verbose", &DbgStrings::note_verbose},
        {"dbg_note_noisy", &DbgStrings::note_noisy},
        {"dbg_frame_dump", &DbgStrings::frame_dump}, {"dbg_note_frame_dump", &DbgStrings::note_frame_dump},
        {"dbg_note_dump", &DbgStrings::note_dump}, {"dbg_note_dump_frames", &DbgStrings::note_dump_frames},
        {"dbg_note_dump_textures", &DbgStrings::note_dump_textures},
        {"dbg_note_dump_max_kb", &DbgStrings::note_dump_max_kb},
        {"dbg_dump_all", &DbgStrings::dump_all},
    };
    for (const DbgField &f : kDbgFields) {
      auto it = p.port.find(f.key);
      if (it != p.port.end() && !it->second.empty())
        c.dbg.*f.member = it->second.c_str();
    }
    g_choices.push_back(c);
  }
}

std::string SettingsPath() {
  return mf2::renut_gpu::NextToExecutable("mf2_settings.ini").string();
}

std::string Trim(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t'))
    a++;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
    b--;
  return s.substr(a, b - a);
}

int IndexOf(const char *const *keys, int count, const std::string &v, int fallback) {
  for (int i = 0; i < count; i++)
    if (v == keys[i])
      return i;
  return fallback;
}

// False when the file does not exist.
bool Load(Settings &s) {
  FILE *f = std::fopen(SettingsPath().c_str(), "r");
  if (!f)
    return false;
  // mf2 (2026-12-02): "aa" and "upscaler" are the Shared page's (no prefix). A file of before has them for each
  // mode (handheld_aa, docked_aa, ...): the Handheld page's then, the Docked page's where the file has only that one,
  // and FSR 3.1 when either page had it; a line without a prefix, when the file has one, goes before them.
  int old_aa[2] = {-1, -1}, old_upscaler[2] = {-1, -1};
  bool shared_aa = false, shared_upscaler = false;
  char line[256];
  while (std::fgets(line, sizeof(line), f)) {
    const std::string l = Trim(line);
    if (l.empty() || l[0] == '#' || l[0] == ';')
      continue;
    const size_t eq = l.find('=');
    if (eq == std::string::npos)
      continue;
    std::string key = Trim(l.substr(0, eq));
    const std::string value = Trim(l.substr(eq + 1));
    if (key == "language") {
      for (int i = 0; i < int(g_choices.size()); i++)
        if (value == g_choices[i].key)
          s.language = i;
      continue;
    }
    // mf2 (2026-11-07): "handheld_aa", "docked_aa", ...; a key without the prefix (the files before the two
    // pages) sets both modes.
    int first = kHandheld, last = kDocked;
    bool prefixed = false;
    for (int m = 0; m < 2; m++) {
      const std::string prefix = std::string(kModeKeys[m]) + "_";
      if (key.compare(0, prefix.size(), prefix) == 0) {
        key = key.substr(prefix.size());
        first = last = m;
        prefixed = true;
      }
    }
    if (key == "aa") {
      const int aa = value == "msaa" ? kAaProprietary
                     : value == "msaa2x" || value == "msaa4" || value == "msaa8" ? kAaSmaa
                                                                                  : IndexOf(kAaKeys, kAaCount, value, -1);
      if (aa < 0) {
        // unknown: the default stays
      } else if (prefixed) {
        old_aa[first] = aa;
      } else {
        s.aa = aa;
        shared_aa = true;
      }
      continue;
    }
    if (key == "upscaler") {
      const int upscaler = value == "fsr1" ? 2 : 1;  // mf2 (2026-11-08): "bilinear" and "off" (older files) are Lanczos
      if (prefixed) {
        old_upscaler[first] = upscaler;
      } else {
        s.upscaler = upscaler;
        shared_upscaler = true;
      }
      continue;
    }
    for (int m = first; m <= last; m++) {
      Profile &p = s.mode[m];
      if (key == "interval") {
        p.interval = std::clamp(std::atoi(value.c_str()), 1, 4);
      } else if (key == "resolution") {
        p.resolution = std::min(IndexOf(kResolutions, kResolutionCount, value, 1), kResolutionMenuCount - 1);
      } else if (key == "dynres") {
        p.dynres = DynresFromText(value);  // mf2 (2026-11-07; a percent since 2026-11-08)
      }
    }
  }
  std::fclose(f);
  if (!shared_aa) {
    if (old_aa[kHandheld] == kAaFsr3 || old_aa[kDocked] == kAaFsr3)
      s.aa = kAaFsr3;
    else if (old_aa[kHandheld] >= 0)
      s.aa = old_aa[kHandheld];
    else if (old_aa[kDocked] >= 0)
      s.aa = old_aa[kDocked];
  }
  if (!shared_upscaler) {
    if (old_upscaler[kHandheld] >= 0)
      s.upscaler = old_upscaler[kHandheld];
    else if (old_upscaler[kDocked] >= 0)
      s.upscaler = old_upscaler[kDocked];
  }
  return true;
}

void Save(const Settings &s) {
  const std::string path = SettingsPath();
  const std::string tmp = path + ".tmp";
  FILE *f = std::fopen(tmp.c_str(), "w");
  if (!f) {
    REXLOG_WARN("[menu] could not write {}", path);
    return;
  }
  std::fprintf(f,
               "# mf2 boot menu settings. Hold A while the game starts to open the\n"
               "# menu again; delete this file to see it at the next start.\n"
               "language = %s\n",
               g_choices[s.language].key.c_str());
  std::fprintf(f, "aa = %s\nupscaler = %s\n", kAaKeys[s.aa], kUpscalerKeys[s.upscaler]);  // mf2 (2026-12-02): shared
  for (int m = 0; m < 2; m++) {
    const Profile &p = s.mode[m];
    const char *k = kModeKeys[m];
    const std::string dynres = p.dynres ? std::to_string(p.dynres) : std::string("off");
    std::fprintf(f, "%s_interval = %d\n%s_resolution = %s\n%s_dynres = %s\n", k, p.interval, k,
                 kResolutions[p.resolution], k, dynres.c_str());
  }
  std::fclose(f);
  std::remove(path.c_str());
  if (std::rename(tmp.c_str(), path.c_str()) != 0)
    REXLOG_WARN("[menu] could not write {}", path);
}

// mf2 (2026-11-07): whether the Upscaler row means something: not with FSR 3.1 (it upscales itself); at 1024x576
// always; at 1280x720 and 1600x900 docked only, where a 1080p TV gets a 1920x1080 output the picture is upscaled to
// (1280x720: by the scan-out, backend/present.cpp; 1600x900: by the game's upscale draw); at 1920x1080 never.
// mf2 (2026-11-08): and with dynamic resolution at every resolution (the lowered picture is enlarged).
// mf2 (2026-12-02): 'aa' the Shared page's.
// mf2_nx (2026-12-19, the user: "if i select FSR 3.1 in AA, upscaling should lock itself to FSR 3.1"): not with FSR 3.1
// again (12-15 to 12-18 it stayed usable, FSR 3.1 then only anti-aliasing at the scene's size): FSR 3.1 enlarges the
// picture itself now, LR's way (render/draw.cpp EarlyFsrOn), and the row shows FSR 3.1, locked.
bool Enlarges(const Profile &p, int mode) {
  return p.resolution == 0 || p.dynres != 0 || (mode == 1 && (p.resolution == 1 || p.resolution == 2));
}
bool UpscalerUsable(int aa, const Profile &p, int mode) {
  return aa != kAaFsr3 && Enlarges(p, mode);
}

// mf2 (2026-11-07): the console's mode as the game should take it: Reverse-NX's when its overlay rules, else the
// console's.
bool DockedNow() {
  if (REXCVAR_GET(mf2_diag_output) == 2)
    return true;  // the test of a docked 1080p output in hand: the Docked page's settings too
  rex::ui::switch_saltynx::Start();  // finds Reverse-NX's block (nothing without SaltyNX; again later is harmless)
  return rex::ui::switch_saltynx::BaseMode(appletGetOperationMode() == AppletOperationMode_Console);
}

// mf2 (2026-11-21): which anti-aliasing the two modes' pages ask for: bit 0 a page with FSR 3.1, bit 1 one without
// (-1: Apply not run). The shader pre-pass compiles for both pages, not only the one this start applies.
// mf2 (2026-12-02): one anti-aliasing for both modes now (the Shared page): 1 with FSR 3.1, 2 without, never 3.
int g_fsr3_modes = -1;

void Apply(const Settings &settings) {
  g_fsr3_modes = settings.aa == kAaFsr3 ? 1 : 2;
  const int aa = settings.aa;
  const bool docked = DockedNow();
  const Profile &s = settings.mode[docked ? kDocked : kHandheld];
  const Choice &language = g_choices[settings.language];
  // mf2_nx (2026-12-14): the Xbox 360 language (and country) that make the game take the choice's folder, and the
  // port's own screens' language.
  uint32_t xbox_language = language.xbox;
  int32_t country = -1;
  GameValues(language, xbox_language, country);
  REXCVAR_SET(user_language, xbox_language);
  if (country >= 0)
    REXCVAR_SET(user_country, uint32_t(country));
  REXCVAR_SET(mf2_ui_language, int32_t(language.base));
  REXCVAR_SET(mf2_lang, language.pack);  // mf2 (2026-10-25): a language pack, or none
  const bool game_lock = REXCVAR_GET(mf2_diag_game_frame_lock);
  REXCVAR_SET(mf2_frame_interval, game_lock ? 0 : int32_t(s.interval));
  REXCVAR_SET(mf2_render_720p, false);
  // mf2 (2026-12-02): the scene at the larger of the two pages' resolutions (was the start mode's page's): the
  // game makes its scene once, and the mode with the smaller one draws its part of it (render/dynamic_resolution.cpp).
  const int scene = std::max(settings.mode[kHandheld].resolution, settings.mode[kDocked].resolution);
  REXCVAR_SET(mf2_render_height, kResolutionHeights[scene]);  // mf2 (2026-11-07): up to 1920x1080
  REXCVAR_SET(mf2_diag_msaa_off, true);  // mf2_nx (2026-12-15): Mafia II renders single-sampled (no MSAA option now)
  REXCVAR_SET(mf2_fsr3, int32_t(aa == kAaFsr3));
  REXCVAR_SET(mf2_edge_aa, aa == kAaProprietary);  // mf2_nx (2026-12-14): the game's own edge AA (render/draw.cpp)
  REXCVAR_SET(mf2_smaa, aa == kAaSmaa);  // mf2_nx (2026-12-15): SMAA after the final pass (render/smaa.cpp)
  // mf2_nx (2026-12-15): where the GPU's frame is longer than the game's CPU frame (a scene above 720 lines; MSAA 2x
  // too until it was removed), the frame goes to the GPU in pieces as it is recorded (mf2_deko3d_draw_kicks), not in
  // one piece at its end: the GPU sat idle about 15 ms a frame waiting for it (MSAA 2x, mf2_diag_vsync_timing: 14.9 fps,
  // 16.4 with the pieces).
  REXCVAR_SET(mf2_deko3d_draw_kicks, kResolutionHeights[scene] > 720);
  // The Upscaler where it means something (UpscalerUsable), else bilinear (a 1:1 or downscaling draw: render/draw.cpp
  // uses the bilinear shader for those anyway).
  // mf2 (2026-12-02): where it means something in either mode (the option is read once; in the mode where
  // nothing is enlarged the draws take the bilinear shader by their own sizes).
  const bool usable = UpscalerUsable(aa, settings.mode[kHandheld], kHandheld) ||
                      UpscalerUsable(aa, settings.mode[kDocked], kDocked);
  // mf2_nx (2026-12-19): with FSR 3.1 the frames it does not draw (menus, loading screens: no scene) are still
  // enlarged at the scan-out where a page enlarges: by Lanczos (the row is locked to FSR 3.1).
  const bool fsr3_rest = aa == kAaFsr3 && (Enlarges(settings.mode[kHandheld], kHandheld) ||
                                           Enlarges(settings.mode[kDocked], kDocked));
  const int32_t filter = fsr3_rest ? 1 : !usable ? 4 : settings.upscaler == 2 ? 3 : 1;
  REXCVAR_SET(mf2_renut_upscale_filter, filter);
  REXCVAR_SET(mf2_drs, int32_t(s.dynres != 0));  // mf2 (2026-11-07): render/dynamic_resolution.cpp
  if (s.dynres)
    REXCVAR_SET(mf2_drs_min, int32_t(s.dynres));  // mf2 (2026-11-08): the lowest height the player chose
  // mf2 (2026-12-02): both pages for the run (the two options above are the start mode's, read only without them).
  auto page = [&](const Profile &p) {
    mf2::console_mode::Page out;
    out.interval = game_lock ? 0 : p.interval;
    out.height = kResolutionHeights[p.resolution];
    out.dynres = p.dynres;
    return out;
  };
  mf2::console_mode::SetPages(page(settings.mode[kHandheld]), page(settings.mode[kDocked]), docked);
  REXLOG_INFO("[menu] settings ({} mode now): language {} (Xbox language {}), anti-aliasing {}, upscaler {} "
              "(mf2_renut_upscale_filter {}), the scene {}",
              docked ? "docked" : "handheld", language.key, xbox_language, kAa[aa],
              aa == kAaFsr3 ? "FSR 3.1" : !usable ? "bilinear" : kUpscalers[settings.upscaler], filter,
              kResolutions[scene]);
  for (int m = 0; m < 2; ++m) {
    const Profile &p = settings.mode[m];
    if (p.dynres)
      REXLOG_INFO("[menu] {} page: frame interval {}, resolution {}, dynamic resolution down to {}%", kModeKeys[m],
                  p.interval, kResolutions[p.resolution], p.dynres);
    else
      REXLOG_INFO("[menu] {} page: frame interval {}, resolution {}, dynamic resolution off", kModeKeys[m], p.interval,
                  kResolutions[p.resolution]);
  }
}

// mf2 (2026-10-28): the achievement lists' data (see the top of the file).
struct AchEntry {
  uint32_t id = 0, gamerscore = 0;
  std::map<std::string, std::string> text;  // "label_english", "description_german", "locked_french", ...
};
struct AchData {
  bool loaded = false;
  std::vector<AchEntry> list;  // by id
  std::map<uint32_t, uint64_t> unlocked;  // id -> when (a Windows FILETIME, UTC: the runtime's unlock file)
  std::map<std::string, std::map<uint32_t, std::map<std::string, std::string>>> packs;  // pack -> id -> label, ...
};
std::filesystem::path g_user_root;
AchData g_ach;

std::string ReadText(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  if (in)
    text << in.rdbuf();
  return text.str();
}

void LoadAchievements() {
  if (g_ach.loaded)
    return;
  g_ach.loaded = true;
  if (g_user_root.empty())
    return;
  const std::filesystem::path dir = g_user_root / "achievements";
  std::string title_id;
  try {
    const std::string text = ReadText(dir / "names.toml");
    if (text.empty())
      return;
    const toml::table table = toml::parse(text);
    title_id = table["title_id"].value_or<std::string>("");
    if (const toml::array *list = table["achievements"].as_array()) {
      for (const toml::node &node : *list) {
        const toml::table *t = node.as_table();
        if (!t)
          continue;
        AchEntry e;
        e.id = uint32_t((*t)["id"].value_or<int64_t>(0));
        e.gamerscore = uint32_t((*t)["gamerscore"].value_or<int64_t>(0));
        for (const auto &[key, value] : *t)
          if (const auto *str = value.as_string())
            e.text[std::string(key.str())] = str->get();
        if (e.id)
          g_ach.list.push_back(std::move(e));
      }
    }
  } catch (const toml::parse_error &e) {
    REXLOG_WARN("[menu] {}: {}", (dir / "names.toml").string(), e.what());
  }
  std::sort(g_ach.list.begin(), g_ach.list.end(), [](const AchEntry &a, const AchEntry &b) { return a.id < b.id; });
  if (title_id.empty())
    return;
  try {
    const std::string text = ReadText(dir / (title_id + ".toml"));
    if (!text.empty()) {
      const toml::table table = toml::parse(text);
      if (const toml::table *unlocked = table["unlocked"].as_table())
        for (const auto &[key, value] : *unlocked) {
          const toml::table *t = value.as_table();
          const int64_t when = t ? (*t)["filetime"].value_or<int64_t>(0) : 0;
          g_ach.unlocked[uint32_t(std::strtoul(std::string(key.str()).c_str(), nullptr, 10))] = uint64_t(when);
        }
    }
  } catch (const toml::parse_error &e) {
    REXLOG_WARN("[menu] the unlocked achievements: {}", e.what());
  }
  REXLOG_INFO("[menu] {} achievements, {} unlocked", g_ach.list.size(), g_ach.unlocked.size());
}

// A language pack's achievements.toml (label, description, unachieved_description by id), read once a pack.
const std::map<uint32_t, std::map<std::string, std::string>> &PackAchievements(const std::string &pack) {
  auto [it, added] = g_ach.packs.try_emplace(pack);
  if (!added || pack.empty())
    return it->second;
  const std::vector<uint8_t> file = mf2::ReadPackFile(pack, "achievements.toml");
  if (file.empty())
    return it->second;
  try {
    const toml::table table = toml::parse(std::string_view(reinterpret_cast<const char *>(file.data()), file.size()));
    if (const toml::array *list = table["achievements"].as_array()) {
      for (const toml::node &node : *list) {
        const toml::table *t = node.as_table();
        if (!t)
          continue;
        const uint32_t id = uint32_t((*t)["id"].value_or<int64_t>(0));
        for (const char *key : {"label", "description", "unachieved_description"}) {
          std::string v = (*t)[key].value_or<std::string>("");
          if (id && !v.empty())
            it->second[id][key] = std::move(v);
        }
      }
    }
  } catch (const toml::parse_error &e) {
    REXLOG_WARN("[menu] {}'s achievements.toml: {}", pack, e.what());
  }
  return it->second;
}

// An achievement's text in the menu's language: the pack's, else its base language's, else English.
std::string AchText(const AchEntry &e, const Choice &c, const char *field, const char *pack_field) {
  if (!c.pack.empty()) {
    const auto &pack = PackAchievements(c.pack);
    auto a = pack.find(e.id);
    if (a != pack.end()) {
      auto v = a->second.find(pack_field);
      if (v != a->second.end())
        return v->second;
    }
  }
  for (const char *lang : {kLanguages[c.base].key, "english"}) {
    auto v = e.text.find(std::string(field) + "_" + lang);
    if (v != e.text.end() && !v->second.empty())
      return v->second;
  }
  return {};
}

// mf2 (2026-10-28): a FILETIME (100 ns since 1601, UTC) as the language's date and time in the console's time
// zone (its location setting); "" for none.
std::string UnlockDate(uint64_t filetime, const char *format) {
  constexpr uint64_t kEpochDelta = 116'444'736'000'000'000ULL;  // 1601 to 1970, in 100 ns
  if (filetime <= kEpochDelta || !format)
    return {};
  const uint64_t posix = (filetime - kEpochDelta) / 10'000'000ULL;
  int Y, M, D, h, m;
  TimeCalendarTime cal{};
  TimeCalendarAdditionalInfo info{};
  if (R_SUCCEEDED(timeToCalendarTimeWithMyRule(posix, &cal, &info))) {
    Y = cal.year, M = cal.month, D = cal.day, h = cal.hour, m = cal.minute;
  } else {
    const time_t t = time_t(posix);
    struct tm tm {};
    gmtime_r(&t, &tm);
    Y = tm.tm_year + 1900, M = tm.tm_mon + 1, D = tm.tm_mday, h = tm.tm_hour, m = tm.tm_min;
  }
  char buf[8];
  std::string out;
  for (const char *p = format; *p; ++p) {
    if (p[0] == '{' && p[1] && p[2] == '}') {
      const char k = p[1];
      if (k == 'Y')
        std::snprintf(buf, sizeof(buf), "%04d", Y);
      else
        std::snprintf(buf, sizeof(buf), "%02d", k == 'M' ? M : k == 'D' ? D : k == 'h' ? h : k == 'm' ? m : 0);
      out += buf;
      p += 2;
      continue;
    }
    out += *p;
  }
  return out;
}

std::string IntervalText(const Strings &t, int n) {
  char text[96];
  std::snprintf(text, sizeof(text), t.interval_value, n, 60 / n);
  return text;
}

// mf2 (2026-12-05): the Debug settings pages of options (Logging options, Frame dump): cvars set for this run and
// written to mf2.toml next to the NRO (read at every start, before this menu) when their page is left. An
// on / off flag, or a number from a list of choices. Each one's note in DbgStrings.
struct TomlOption {
  const char *name;                // the cvar, and its toml key
  bool &(*flag)();                 // an on / off option, or
  int32_t &(*number)();            // a number from choices
  const int32_t *choices;
  int count;
  const char *DbgStrings::*note;
  const char *DbgStrings::*zero = nullptr;  // a number's 0 shown as this (nullptr: Off)
  bool kb = false;                          // a number of KB: shown as KB / MB
};
const TomlOption kLogOptions[] = {
    {"log_diagnostics", &FLAGS_log_diagnostics_storage_, nullptr, nullptr, 0, &DbgStrings::note_log_diagnostics},
    {"mf2_diag_game_log", &FLAGS_mf2_diag_game_log_storage_, nullptr, nullptr, 0,
     &DbgStrings::note_game_log},
    {"mf2_diag_log", &FLAGS_mf2_diag_log_storage_, nullptr, nullptr, 0, &DbgStrings::note_texture_log},
    {"mf2_diag_burst_log", &FLAGS_mf2_diag_burst_log_storage_, nullptr, nullptr, 0,
     &DbgStrings::note_burst_log},
    {"log_verbose", &FLAGS_log_verbose_storage_, nullptr, nullptr, 0, &DbgStrings::note_verbose},
    {"log_noisy", &FLAGS_log_noisy_storage_, nullptr, nullptr, 0, &DbgStrings::note_noisy},
};
const TomlOption kDumpOptions[] = {
    {"mf2_frame_dump", &FLAGS_mf2_frame_dump_storage_, nullptr, nullptr, 0, &DbgStrings::note_dump},
    {"mf2_frame_dump_textures", &FLAGS_mf2_frame_dump_textures_storage_, nullptr, nullptr, 0,
     &DbgStrings::note_dump_textures},
};
struct OptionPage {
  const TomlOption *options;
  int count;
  const char *DbgStrings::*title;
};
const OptionPage kOptionPages[] = {
    {kLogOptions, int(std::size(kLogOptions)), &DbgStrings::logging},
    {kDumpOptions, int(std::size(kDumpOptions)), &DbgStrings::frame_dump},
};

std::string OptionValue(const TomlOption &o, const Strings &t, const DbgStrings &d) {
  if (o.flag)
    return o.flag() ? t.on : t.off;
  const int32_t v = o.number();
  if (v == 0)
    return o.zero ? d.*o.zero : t.off;
  if (o.kb)
    return v >= 1024 && v % 1024 == 0 ? std::to_string(v / 1024) + " MB" : std::to_string(v) + " KB";
  return std::to_string(v);
}

// A flag switched; a number to the next (step 1) or previous (-1) choice, from the nearest one when the toml had
// another value.
void StepOption(const TomlOption &o, int step) {
  if (o.flag) {
    o.flag() = !o.flag();
    return;
  }
  int32_t &v = o.number();
  int i = 0;
  while (i < o.count && o.choices[i] < v)
    i++;
  // between two choices (or past the last), "at" is a place half a step before the next larger one
  const int at = i < o.count && o.choices[i] == v ? i : step > 0 ? i - 1 : i;
  v = o.choices[((at + step) % o.count + o.count) % o.count];
}

// A page's options written into mf2.toml: a top-level "name = ..." line of each replaced, or added before the
// first table (or at the end); every other line kept as it was. The file is made when there is none.
void SaveOptions(const OptionPage &page) {
  const std::filesystem::path path = mf2::renut_gpu::NextToExecutable("mf2.toml");
  std::vector<std::string> lines;
  bool crlf = false;
  {
    std::ifstream in(path, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
        crlf = true;
      }
      lines.push_back(line);
    }
  }
  for (int n = 0; n < page.count; n++) {
    const TomlOption &o = page.options[n];
    const std::string text =
        std::string(o.name) + " = " + (o.flag ? (o.flag() ? "true" : "false") : std::to_string(o.number()));
    size_t table = lines.size();
    bool done = false;
    for (size_t i = 0; i < lines.size() && !done; i++) {
      const std::string t = Trim(lines[i]);
      if (!t.empty() && t[0] == '[') {
        table = i;
        break;
      }
      const size_t eq = t.find('=');
      if (eq != std::string::npos && Trim(t.substr(0, eq)) == o.name) {
        lines[i] = text;
        done = true;
      }
    }
    if (!done)
      lines.insert(lines.begin() + ptrdiff_t(table), text);
  }
  std::string out;
  for (const std::string &l : lines)
    out += l + (crlf ? "\r\n" : "\n");
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file.write(out.data(), std::streamsize(out.size()));
  REXLOG_INFO("[menu] {} options written to {}{}", page.options[0].name, path.string(), file.good() ? "" : " (FAILED)");
}

// mf2 (2026-12-05): Debug settings after Achievements.
enum Row {
  kRowLanguage, kRowHandheld, kRowDocked, kRowShared, kRowAchievements, kRowArchives, kRowDebug, kRowReset, kRowStart,
  kRowCount
};
// mf2_nx (2026-12-15): the Game archives pages: the page (how many archives are repacked of how many there are, and
// Repack archives, Delete repacked archives, Delete original archives), the job running, its result (the counts and
// Back), and a deletion's confirmation.
enum ArcLevel { kArcPage, kArcRunning, kArcResult, kArcConfirm };
const std::vector<std::string> kArcRoots = {"sdmc:/switch/mf2_nx/assets", "sdmc:/switch/mf2_nx/dlcs"};
std::string ArcGb(uint64_t b) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.1f GB", double(b) / (1024.0 * 1024.0 * 1024.0));
  return buf;
}
// text with each {key} replaced.
std::string ArcFill(const char *text, std::initializer_list<std::pair<const char *, std::string>> values) {
  std::string t = text;
  for (const auto &[key, value] : values)
    if (const size_t at = t.find(key); at != std::string::npos)
      t.replace(at, std::strlen(key), value);
  return t;
}
std::string ArcTime(double seconds) {
  char buf[32];
  const int s = int(seconds);
  std::snprintf(buf, sizeof(buf), "%d:%02d", s / 60, s % 60);
  return buf;
}
// mf2 (2026-12-05): the Debug settings pages: the page (its rows: Check game files), the check running, its
// result (Correct, Wrong, Missing: counts), and one of those as a list of files.
// mf2 (2026-12-05): and a page of options (the page's other rows: kOptionPages).
enum DbgLevel { kDbgPage, kDbgChecking, kDbgResult, kDbgList, kDbgOptions };
constexpr int kDbgRowCount = 1 + int(std::size(kOptionPages));  // Check game files, Logging options, Frame dump
constexpr const char *kAssetsDir = "sdmc:/switch/mf2_nx/assets";
// mf2 (2026-11-07): the rows of a mode's settings page.
// mf2 (2026-12-02): a mode's page has Frame interval, Resolution and Dynamic resolution; the Shared page
// (kShared) Anti-aliasing and Upscaler.
enum SubRow { kSubInterval, kSubResolution, kSubAa, kSubUpscaler, kSubDynres };
constexpr SubRow kModeRows[] = {kSubInterval, kSubResolution, kSubDynres};
constexpr SubRow kSharedRows[] = {kSubAa, kSubUpscaler};
int SubRowCount(int sub) { return sub == kShared ? 2 : 3; }
SubRow SubRowAt(int sub, int index) { return sub == kShared ? kSharedRows[index] : kModeRows[index]; }

// Returns false when the software was closed from HOME.
bool ShowMenu(Settings &s, PadState &pad) {
  PlFontData font{};
  const bool pl = R_SUCCEEDED(plInitialize(PlServiceType_User));
  if (pl) {
    plGetSharedFontByType(&font, PlSharedFontType_Standard);
    UseSystemFallbackFonts();  // mf2_nx (2026-12-14): Korean
  }
  bool keep_going = true;
  {
    PrepassScreen screen;
    // mf2 (2026-11-07): 1920x1080 docked on a 1080p TV, switched as the console is docked or not (below).
    const char *const kArt = "sdmc:/switch/mf2_nx/assets/nxeart";
    bool hd = ScreenWants1080p();
    screen.Init(kArt, static_cast<const uint8_t *>(font.address), font.size, hd ? 1.5f : 1.0f);
    ScreenFramebuffer sfb;
    bool have_fb = sfb.Open(hd);
    Framebuffer &fb = sfb.fb;
    int selected = kRowLanguage;  // the first row (not "Start the game": A held at start opens the menu)
    // mf2 (2026-11-07): a mode's settings page open (kHandheld / kDocked), -1 none; its selected row.
    // mf2 (2026-12-02): or kShared, the Shared graphics settings page.
    int sub = -1, sub_selected = 0;
    int docked_now = DockedNow() ? kDocked : kHandheld;
    // mf2 (2026-10-28): 0 the settings, 1 the achievements page (its two lists), 2 a list (list_all: every one).
    int level = 0, page_selected = 0, list_selected = 0;
    bool list_all = false;
    // mf2 (2026-12-05): the Debug settings pages (DbgLevel, -1: none open); the result page's row (0 correct,
    // 1 wrong, 2 missing), the list's selected file; the check itself.
    int dbg = -1, dbg_selected = 0, dbg_result_selected = 0, dbg_list_selected = 0;
    AssetCheck check;
    u64 dbg_drawn_at = 0;
    // mf2_nx (2026-12-15): the Game archives pages (ArcLevel, -1: none open), the row, which deletion the
    // confirmation is for, the jobs themselves.
    int arc = -1, arc_selected = 0;
    bool arc_copies = false;
    ArchiveRepack repack;
    u64 arc_drawn_at = 0;
    int opt_page = 0, opt_selected = 0;  // kDbgOptions: kOptionPages' page, its row
    bool opt_changed = false;            // an option changed since the toml was written
    bool dirty = true;
    int drawn = 0;  // both buffers drawn after a change
    u64 held_since = 0, last_repeat = 0;
    u64 held_buttons = 0;
    const u64 freq = armGetSystemTickFreq();
    for (;;) {
      if (!appletMainLoop()) {
        keep_going = false;
        break;
      }
      // mf2 (2026-11-07): docked or not now (the pages' notes), and the screen's size with it.
      {
        const int mode_now = rex::ui::switch_saltynx::BaseMode(appletGetOperationMode() == AppletOperationMode_Console)
                                 ? kDocked
                                 : kHandheld;
        if (mode_now != docked_now) {
          docked_now = mode_now;
          dirty = true;
        }
        const bool want = ScreenWants1080p();
        if (want != hd) {
          hd = want;
          sfb.Close();
          screen.Init(kArt, static_cast<const uint8_t *>(font.address), font.size, hd ? 1.5f : 1.0f);
          have_fb = sfb.Open(hd);
          dirty = true;
        }
      }
      padUpdate(&pad);
      u64 down = padGetButtonsDown(&pad);
      const u64 buttons = padGetButtons(&pad);
      // Held direction: repeats after 0.4 s, 8 a second.
      constexpr u64 kDirs = HidNpadButton_AnyUp | HidNpadButton_AnyDown | HidNpadButton_AnyLeft | HidNpadButton_AnyRight;
      const u64 now = armGetSystemTick();
      if ((buttons & kDirs) != held_buttons) {
        held_buttons = buttons & kDirs;
        held_since = last_repeat = now;
      } else if (held_buttons && now - held_since > freq * 4 / 10 && now - last_repeat > freq / 8) {
        last_repeat = now;
        down |= held_buttons;
      }
      // mf2_nx (2026-12-15): the Game archives pages. + starts the game from them, except while a job runs.
      if (arc >= 0) {
        const int vstep = (down & HidNpadButton_AnyDown) ? 1 : (down & HidNpadButton_AnyUp) ? -1 : 0;
        if (arc == kArcRunning) {
          repack.Poll();
          if (down & HidNpadButton_B)
            repack.Cancel();
          if (repack.state() != ArchiveRepack::State::kRunning) {
            arc = kArcResult;
            arc_selected = 0;
            repack.Scan(kArcRoots);
            dirty = true;
          } else if (armGetSystemTick() - arc_drawn_at > freq / 4) {
            dirty = true;  // the progress, 4 times a second
          }
        } else {
          if (down & HidNpadButton_Plus)
            break;
          if (arc == kArcPage) {  // Repack archives, Delete repacked archives, Delete original archives
            if (vstep)
              arc_selected = (arc_selected + 3 + vstep) % 3;
            if ((down & HidNpadButton_A) && arc_selected == 0) {
              repack.Scan(kArcRoots);
              if (repack.StartRepack())
                arc = kArcRunning;
            } else if ((down & HidNpadButton_A) && repack.Pairs() > 0) {
              arc_copies = arc_selected == 1;
              arc = kArcConfirm;
              arc_selected = 1;  // Cancel first
            }
            if (down & HidNpadButton_B)
              arc = -1;
          } else if (arc == kArcResult) {
            // The counts and Back only: the deletions are the Game archives page's (the user).
            if (down & (HidNpadButton_A | HidNpadButton_B)) {
              arc = kArcPage;
              arc_selected = repack.job() == ArchiveRepack::Job::kDeleteCopies      ? 1
                             : repack.job() == ArchiveRepack::Job::kDeleteOriginals ? 2
                                                                                    : 0;
            }
          } else {  // kArcConfirm: Delete, Cancel
            if (vstep)
              arc_selected = 1 - arc_selected;
            if ((down & HidNpadButton_A) && arc_selected == 0) {
              repack.Scan(kArcRoots);
              if (arc_copies)
                repack.StartDeleteCopies();
              else
                repack.StartDeleteOriginals();
              arc = kArcRunning;
            } else if (down & (HidNpadButton_A | HidNpadButton_B)) {
              arc = kArcPage;
              arc_selected = arc_copies ? 1 : 2;
            }
          }
          if (down & (HidNpadButton_A | HidNpadButton_B) || vstep)
            dirty = true;
        }
      } else
      // mf2 (2026-12-05): the Debug settings pages. + starts the game from them, except while the check runs.
      if (dbg >= 0) {
        const int vstep = (down & HidNpadButton_AnyDown) ? 1 : (down & HidNpadButton_AnyUp) ? -1 : 0;
        if (dbg == kDbgChecking) {
          check.Step(50.0);  // the card read in steps of about 50 ms: the page drawn between them
          if (down & HidNpadButton_B) {
            check.Cancel();
            dbg = kDbgPage;
            dirty = true;
          } else if (check.state() != AssetCheck::State::kRunning) {
            dbg = check.state() == AssetCheck::State::kDone ? kDbgResult : kDbgPage;
            dbg_result_selected = 0;
            if (check.state() == AssetCheck::State::kDone) {
              REXLOG_INFO("[menu] game files checked against {}: {} correct, {} wrong, {} missing", AssetCheck::kListName,
                          check.correct.size(), check.wrong.size(), check.missing.size());
              int logged = 0;
              for (const std::string &f : check.wrong)
                if (logged++ < 50)
                  REXLOG_INFO("[menu]   wrong: {}", f);
              logged = 0;
              for (const std::string &f : check.missing)
                if (logged++ < 50)
                  REXLOG_INFO("[menu]   missing: {}", f);
            }
            dirty = true;
          } else if (armGetSystemTick() - dbg_drawn_at > freq / 4) {
            dirty = true;  // the progress, 4 times a second
          }
        } else {
          if (down & HidNpadButton_Plus)
            break;
          if (dbg == kDbgPage) {
            if (vstep)
              dbg_selected = (dbg_selected + kDbgRowCount + vstep) % kDbgRowCount;
            if ((down & HidNpadButton_A) && dbg_selected >= 1) {
              dbg = kDbgOptions;
              opt_page = dbg_selected - 1;
              opt_selected = 0;
            } else if (down & HidNpadButton_A) {
              check.Start(kAssetsDir);
              dbg = check.state() == AssetCheck::State::kRunning ? kDbgChecking : kDbgPage;
              if (check.state() == AssetCheck::State::kNoList)
                REXLOG_INFO("[menu] game file check: no {} in {}", AssetCheck::kListName, kAssetsDir);
            }
            if (down & HidNpadButton_B) {
              check.Cancel();  // the results go with the page
              dbg = -1;
            }
          } else if (dbg == kDbgOptions) {
            const OptionPage &page = kOptionPages[opt_page];
            if (vstep)
              opt_selected = (opt_selected + page.count + vstep) % page.count;
            const int step = (down & HidNpadButton_AnyLeft) ? -1 : (down & (HidNpadButton_A | HidNpadButton_AnyRight)) ? 1 : 0;
            if (step) {
              StepOption(page.options[opt_selected], step);
              opt_changed = true;
              dirty = true;
            }
            if (down & HidNpadButton_B) {
              if (opt_changed)
                SaveOptions(page);
              opt_changed = false;
              dbg = kDbgPage;
            }
          } else if (dbg == kDbgResult) {
            if (vstep)
              dbg_result_selected = (dbg_result_selected + 3 + vstep) % 3;
            if (down & HidNpadButton_A) {
              dbg = kDbgList;
              dbg_list_selected = 0;
            }
            if (down & HidNpadButton_B)
              dbg = kDbgPage;
          } else {
            const std::vector<std::string> &files =
                dbg_result_selected == 0 ? check.correct : dbg_result_selected == 1 ? check.wrong : check.missing;
            const int n = int(files.size());
            if (vstep && n)
              dbg_list_selected = (dbg_list_selected + n + vstep) % n;
            if (down & HidNpadButton_B)
              dbg = kDbgResult;
          }
          if (down & (HidNpadButton_A | HidNpadButton_B) || vstep)
            dirty = true;
        }
      } else
      // mf2 (2026-11-07): a mode's settings page: Up / Down, Left / Right, B back (+ starts the game).
      if (sub >= 0) {
        if (down & HidNpadButton_Plus)
          break;
        Profile &p = s.mode[sub == kShared ? kHandheld : sub];  // (a mode's rows only: the Shared page has none of them)
        const int n = SubRowCount(sub);
        if (down & HidNpadButton_AnyUp)
          sub_selected = (sub_selected + n - 1) % n;
        if (down & HidNpadButton_AnyDown)
          sub_selected = (sub_selected + 1) % n;
        const int step = (down & HidNpadButton_AnyRight) ? 1 : (down & HidNpadButton_AnyLeft) ? -1 : 0;
        if (step) {
          switch (SubRowAt(sub, sub_selected)) {
          case kSubInterval: p.interval = (p.interval - 1 + 4 + step) % 4 + 1; break;
          case kSubResolution:
            if (kResolutionsAvailable)
              p.resolution = (std::min(p.resolution, kResolutionMenuCount - 1) + kResolutionMenuCount + step) %
                             kResolutionMenuCount;
            break;
          case kSubAa:  // mf2_nx (2026-12-14): through the ones Mafia II has
            do
              s.aa = (s.aa + kAaCount + step) % kAaCount;
            while (!kAaAvailable[s.aa]);
            break;
          case kSubUpscaler:
            // mf2 (2026-12-02): for both modes: changed whatever one mode's resolution makes of it (it is used
            // where the picture is enlarged); not with FSR 3.1, which upscales itself.
            if (kUpscalerAvailable && s.aa != kAaFsr3)  // mf2_nx (2026-12-19): not with FSR 3.1 again
              s.upscaler = s.upscaler == 2 ? 1 : 2;  // mf2 (2026-11-08): Lanczos or FSR 1
            break;
          case kSubDynres:  // mf2 (2026-11-07; the lowest height since 2026-11-08)
            if (kDynresAvailable)
              p.dynres = kDynresChoices[(DynresIndex(p.dynres) + kDynresCount + step) % kDynresCount];
            break;
          default: break;
          }
        }
        if (down & HidNpadButton_B)
          sub = -1;
        if (down & (HidNpadButton_B | kDirs))
          dirty = true;
      } else
      // mf2 (2026-10-28): the achievement pages: B back, Up / Down through the page's rows or the list.
      if (level > 0) {
        const int vstep = (down & HidNpadButton_AnyDown) ? 1 : (down & HidNpadButton_AnyUp) ? -1 : 0;
        if (level == 1) {
          if (vstep)
            page_selected ^= 1;
          if (down & HidNpadButton_A) {
            level = 2;
            list_all = page_selected == 1;
            list_selected = 0;
          }
        } else if (vstep) {
          int n = 0;
          for (const AchEntry &e : g_ach.list)
            n += list_all || g_ach.unlocked.count(e.id) ? 1 : 0;
          if (n)
            list_selected = (list_selected + n + vstep) % n;
        }
        if (down & HidNpadButton_B)
          level--;
        if (down & (HidNpadButton_A | HidNpadButton_B) || vstep)
          dirty = true;
      } else {
      if (down & HidNpadButton_AnyUp) {
        selected = (selected + kRowCount - 1) % kRowCount;
        dirty = true;
      }
      if (down & HidNpadButton_AnyDown) {
        selected = (selected + 1) % kRowCount;
        dirty = true;
      }
      // A starts the game only on "Start the game" (on a setting it does nothing). + starts from anywhere.
      if ((down & HidNpadButton_Plus) || ((down & HidNpadButton_A) && selected == kRowStart))
        break;
      // mf2 (2026-11-07): a mode's settings page.
      // mf2 (2026-12-02): or the Shared graphics settings page.
      if ((down & HidNpadButton_A) && (selected == kRowHandheld || selected == kRowDocked || selected == kRowShared)) {
        sub = selected == kRowHandheld ? kHandheld : selected == kRowDocked ? kDocked : kShared;
        sub_selected = 0;
        dirty = true;
      }
      // mf2_nx (2026-12-15): the Game archives page.
      if ((down & HidNpadButton_A) && selected == kRowArchives) {
        repack.Scan(kArcRoots);
        arc = kArcPage;
        arc_selected = 0;
        dirty = true;
      }
      // mf2 (2026-12-05): the Debug settings page.
      if ((down & HidNpadButton_A) && selected == kRowDebug) {
        dbg = kDbgPage;
        dbg_selected = 0;
        dirty = true;
      }
      // mf2 (2026-10-28): the achievements page.
      if ((down & HidNpadButton_A) && selected == kRowAchievements) {
        LoadAchievements();
        level = 1;
        page_selected = 0;
        dirty = true;
      }
      // mf2 (2026-10-25): "Reset settings": every setting back to its default; the language stays (the menu
      // would otherwise switch to English under the player).
      if ((down & HidNpadButton_A) && selected == kRowReset) {
        const int language = s.language;
        s = Settings{};
        s.language = language;
        dirty = true;
      }
      const int step = (down & HidNpadButton_AnyRight) ? 1 : (down & HidNpadButton_AnyLeft) ? -1 : 0;
      if (step) {
        switch (selected) {
        case kRowLanguage: {
          const int n = int(g_choices.size());
          s.language = (s.language + n + step) % n;
          break;
        }
        default: break;
        }
        dirty = true;
      }
      }  // level 0
      if (dirty) {
        dirty = false;
        drawn = 0;
      }
      if (have_fb && drawn < 2 && arc >= 0) {
        // mf2_nx (2026-12-15): the Game archives pages.
        const ArcStrings &a = kArcStrings[g_choices[s.language].base];
        MenuText m;
        m.arrows = false;
        const ArchiveRepack::Job job = repack.job();
        const bool repacking = job == ArchiveRepack::Job::kRepack;
        if (arc == kArcPage) {
          m.title = a.title;
          m.subtitle = ArcFill(a.repacked_count, {{"{n}", std::to_string(repack.Copies())},
                                                  {"{total}", std::to_string(repack.archives().size())}});
          // Each deletion needs an archive with both its original and its copy: never one without the other.
          const bool pairs = repack.Pairs() > 0;
          m.rows.push_back({a.repack, "", true});
          m.rows.push_back({a.del_copies, "", pairs});
          m.rows.push_back({a.del_originals, "", pairs});
          m.selected = arc_selected;
          m.note = arc_selected == 1 ? a.note_del_copies
                   : arc_selected == 2 ? a.note_del_originals
                   : repacking && repack.state() == ArchiveRepack::State::kNoSpace
                       ? ArcFill(a.no_space, {{"{free}", ArcGb(repack.free_bytes())},
                                              {"{need}", ArcGb(repack.needed_bytes())}})
                       : a.note_repack;
          m.footer = a.footer_page;
        } else if (arc == kArcRunning) {
          m.title = repacking ? a.repacking : job == ArchiveRepack::Job::kDeleteCopies ? a.deleting_copies
                                                                                     : a.deleting_originals;
          m.rows.push_back({a.archive, std::to_string(repack.done.load()) + " / " + std::to_string(repack.total), true});
          if (repacking) {
            m.rows.push_back({a.made, std::to_string(repack.made.load()), true});
            m.rows.push_back({a.kept, std::to_string(repack.kept.load()), true});
            m.rows.push_back({a.remade, std::to_string(repack.broken.load()), true});
            m.rows.push_back({a.failed, std::to_string(repack.failed.load()), true});
            m.rows.push_back({a.written, std::to_string(repack.bytes_written.load() >> 20) + " MB", true});
          } else {
            m.rows.push_back({a.deleted, std::to_string(repack.removed.load()), true});
            m.rows.push_back({a.not_deleted, std::to_string(repack.not_removed.load()), true});
          }
          m.rows.push_back({a.time, ArcTime(repack.Seconds()), true});
          m.selected = 0;
          std::string current = repack.Current();
          if (const size_t at = current.find("/mf2_nx/"); at != std::string::npos)
            current = current.substr(at + 8);
          m.note = current;
          m.footer = a.footer_running;
          arc_drawn_at = armGetSystemTick();
        } else if (arc == kArcResult) {
          m.title = repacking ? a.done_repack : job == ArchiveRepack::Job::kDeleteCopies ? a.done_del_copies
                                                                                       : a.done_del_originals;
          if (repacking) {
            m.rows.push_back({a.made, std::to_string(repack.made.load()), true});
            m.rows.push_back({a.kept, std::to_string(repack.kept.load()), true});
            m.rows.push_back({a.remade, std::to_string(repack.broken.load()), true});
            m.rows.push_back({a.failed, std::to_string(repack.failed.load() + repack.no_original.load()), true});
          } else {
            m.rows.push_back({a.deleted, std::to_string(repack.removed.load()), true});
            m.rows.push_back({a.not_deleted, std::to_string(repack.not_removed.load()), true});
          }
          m.rows.push_back({a.time, ArcTime(repack.Seconds()), true});
          m.rows.push_back({a.back, "", true});
          m.selected = int(m.rows.size()) - 1;
          m.note = repack.cancelled() ? a.note_stopped
                   : !repacking       ? a.note_deleted
                   : repack.failed.load() + repack.no_original.load() ? a.note_failed
                                                                      : a.note_done;
          m.footer = a.footer_result;
        } else {
          m.title = arc_copies ? a.confirm_copies : a.confirm_originals;
          m.subtitle = ArcFill(a.count, {{"{n}", std::to_string(repack.Pairs())},
                                         {"{size}", ArcGb(repack.PairBytes(arc_copies))}});
          m.rows.push_back({a.del, "", true});
          m.rows.push_back({a.cancel, "", true});
          m.selected = arc_selected;
          m.note = arc_copies ? a.note_confirm_copies : a.note_confirm_originals;
          m.footer = a.footer_result;
        }
        u32 stride = 0;
        auto *pixels = static_cast<uint32_t *>(framebufferBegin(&fb, &stride));
        screen.DrawMenu(pixels, stride / 4, m);
        framebufferEnd(&fb);
        drawn++;
      } else if (have_fb && drawn < 2 && dbg >= 0) {
        // mf2 (2026-12-05): the Debug settings pages.
        const DbgStrings &d = g_choices[s.language].dbg;
        MenuText m;
        m.arrows = false;
        const std::string counts[3] = {std::to_string(check.correct.size()), std::to_string(check.wrong.size()),
                                       std::to_string(check.missing.size())};
        const char *const names[3] = {d.correct, d.wrong, d.missing};
        const char *const notes[3] = {d.note_correct, d.note_wrong, d.note_missing};
        if (dbg == kDbgPage) {
          m.title = d.title;
          m.rows.push_back({d.check, "", true});
          m.rows.push_back({d.logging, "", true});
          m.rows.push_back({d.frame_dump, "", true});
          m.selected = dbg_selected;
          m.note = dbg_selected == 1 ? d.note_logging : dbg_selected == 2 ? d.note_frame_dump
                   : check.state() == AssetCheck::State::kNoList ? d.no_list : d.note_check;
          m.footer = d.footer_page;
        } else if (dbg == kDbgOptions) {
          // the options by their toml names, with their values
          const Strings &t = g_choices[s.language].strings;
          const OptionPage &page = kOptionPages[opt_page];
          m.title = d.*page.title;
          m.arrows = true;
          for (int i = 0; i < page.count; i++)
            m.rows.push_back({page.options[i].name, OptionValue(page.options[i], t, d), true});
          m.selected = opt_selected;
          m.note = d.*page.options[opt_selected].note;
          m.footer = d.footer_logging;
        } else if (dbg == kDbgChecking) {
          m.title = d.checking;
          const size_t total = check.FileCount(), done = std::min(check.FilesDone() + 1, total);
          m.rows.push_back({d.file, std::to_string(done) + " / " + std::to_string(total), true});
          for (int i = 0; i < 3; i++)
            m.rows.push_back({names[i], counts[i], true});
          m.selected = 0;
          m.note = check.CurrentFile().empty()
                       ? std::string()
                       : check.CurrentFile() + "  (" + std::to_string(check.CurrentPercent()) + "%)";
          m.footer = d.footer_checking;
          dbg_drawn_at = armGetSystemTick();
        } else if (dbg == kDbgResult) {
          m.title = d.title;
          for (int i = 0; i < 3; i++)
            m.rows.push_back({names[i], counts[i], true});
          m.selected = dbg_result_selected;
          m.note = notes[dbg_result_selected];
          m.footer = d.footer_page;
        } else {
          // 15 files at a time, the selected one kept in view (as the achievement lists).
          m.plain = true;
          const std::vector<std::string> &files =
              dbg_result_selected == 0 ? check.correct : dbg_result_selected == 1 ? check.wrong : check.missing;
          m.title = std::string(names[dbg_result_selected]) + "  \xC2\xB7  " + counts[dbg_result_selected];
          constexpr int kVisible = 15;
          const int n = int(files.size());
          const int first = std::clamp(dbg_list_selected - kVisible / 2, 0, std::max(n - kVisible, 0));
          for (int i = first; i < std::min(n, first + kVisible); i++)
            m.rows.push_back({files[i], "", true});
          m.selected = dbg_list_selected - first;
          m.note = n ? notes[dbg_result_selected] : d.none;
          m.footer = d.footer_list;
        }
        u32 stride = 0;
        auto *pixels = static_cast<uint32_t *>(framebufferBegin(&fb, &stride));
        screen.DrawMenu(pixels, stride / 4, m);
        framebufferEnd(&fb);
        drawn++;
      } else if (have_fb && drawn < 2 && sub >= 0) {
        // mf2 (2026-11-07): a mode's settings page.
        const Strings &t = g_choices[s.language].strings;
        MenuText m;
        if (sub == kShared) {
          // mf2 (2026-12-02): the Shared graphics settings page: Anti-aliasing and Upscaler, for both modes. The
          // Upscaler row no longer follows one mode's resolution (Off / Bilinear where that mode would not enlarge the
          // picture: note_up_720, note_up_hi, note_up_tv, note_up_down_tv and bilinear are not shown any more); its
          // note says where it is used.
          m.title = t.shared;
          m.rows.push_back({t.aa, s.aa == 0 ? t.off : s.aa == kAaProprietary ? t.aa_proprietary : kAa[s.aa], true});
          // mf2_nx (2026-12-19): FSR 3.1 and locked with FSR 3.1 (it upscales itself), as in LR
          m.rows.push_back({t.upscaler, s.aa == kAaFsr3 ? kAa[kAaFsr3] : kUpscalers[s.upscaler == 2 ? 2 : 1],
                            kUpscalerAvailable && s.aa != kAaFsr3});
        } else {
          const Profile &p = s.mode[sub];
          m.title = sub == kDocked ? t.docked : t.handheld;
          m.rows.push_back({t.interval, IntervalText(t, p.interval), true});
          m.rows.push_back({t.resolution, kResolutions[p.resolution], kResolutionsAvailable});
          // mf2 (2026-11-07): off, or the range from its lowest height (2026-11-08).
          m.rows.push_back({t.dynres, p.dynres ? std::to_string(p.dynres) + "% \xE2\x80\x93 100%" : std::string(t.off),
                            kDynresAvailable});
        }
        m.selected = sub_selected;
        switch (SubRowAt(sub, sub_selected)) {
        case kSubInterval: m.note = t.note_interval; break;
        case kSubResolution: {
          const Profile &p = s.mode[sub];
          m.note = !kResolutionsAvailable ? t.not_available
                   : p.resolution == 3 ? t.note_res_1080 : p.resolution == 2 ? t.note_res_900
                   : p.resolution ? t.note_res_720 : t.note_res_576;
          break;
        }
        case kSubAa:
          m.note = s.aa == 0 ? t.note_aa_off : s.aa == kAaFsr3 ? t.note_aa_fsr3
                   : s.aa == kAaSmaa ? t.note_aa_smaa : t.note_aa_msaa;
          break;
        case kSubUpscaler:
          m.note = !kUpscalerAvailable ? t.not_available : s.aa == kAaFsr3 ? t.note_up_fsr3
                   : s.upscaler == 2 ? t.note_up_fsr1 : t.note_up_lanczos;
          break;
        case kSubDynres: m.note = kDynresAvailable ? t.note_dynres : t.not_available; break;
        default: break;
        }
        m.footer = t.sub_footer;
        u32 stride = 0;
        auto *pixels = static_cast<uint32_t *>(framebufferBegin(&fb, &stride));
        screen.DrawMenu(pixels, stride / 4, m);
        framebufferEnd(&fb);
        drawn++;
      } else if (have_fb && drawn < 2 && level > 0) {
        const Choice &c = g_choices[s.language];
        const AchStrings &a = c.ach;
        MenuText m;
        m.plain = true;
        m.arrows = false;
        uint32_t points = 0, all_points = 0;
        for (const AchEntry &e : g_ach.list) {
          all_points += e.gamerscore;
          if (g_ach.unlocked.count(e.id))
            points += e.gamerscore;
        }
        const std::string count = std::to_string(g_ach.unlocked.size()) + " / " + std::to_string(g_ach.list.size()) +
                                  "  (" + std::to_string(points) + " / " + std::to_string(all_points) + "G)";
        if (level == 1) {
          m.title = a.title;
          m.rows.push_back({a.unlocked, g_ach.list.empty() ? "" : count, true});
          m.rows.push_back({a.all, g_ach.list.empty() ? "" : std::to_string(g_ach.list.size()), true});
          m.selected = page_selected;
          m.note = g_ach.list.empty() ? a.no_data : page_selected ? a.note_all : a.note_unlocked;
          m.footer = a.footer_page;
        } else {
          m.title = std::string(list_all ? a.all : a.unlocked) + (g_ach.list.empty() ? "" : "  \xC2\xB7  " + count);
          std::vector<const AchEntry *> shown;
          for (const AchEntry &e : g_ach.list)
            if (list_all || g_ach.unlocked.count(e.id))
              shown.push_back(&e);
          // 15 rows at a time, the selected one kept in view.
          constexpr int kVisible = 15;
          const int n = int(shown.size());
          const int first = std::clamp(list_selected - kVisible / 2, 0, std::max(n - kVisible, 0));
          for (int i = first; i < std::min(n, first + kVisible); i++) {
            const AchEntry &e = *shown[i];
            auto when = g_ach.unlocked.find(e.id);
            const bool got = when != g_ach.unlocked.end();
            std::string value = std::to_string(e.gamerscore) + "G";
            const std::string date = got ? UnlockDate(when->second, a.date) : std::string();
            if (!date.empty())
              value += "     " + date;  // mf2 (2026-10-28): when it was unlocked
            m.rows.push_back({AchText(e, c, "label", "label"), value, got});
          }
          m.selected = list_selected - first;
          if (n == 0) {
            m.note = g_ach.list.empty() ? a.no_data : a.none;
          } else {
            const AchEntry &e = *shown[list_selected];
            std::string note = g_ach.unlocked.count(e.id) ? "" : AchText(e, c, "locked", "unachieved_description");
            m.note = note.empty() ? AchText(e, c, "description", "description") : note;
          }
          m.footer = a.footer_list;
        }
        u32 stride = 0;
        auto *pixels = static_cast<uint32_t *>(framebufferBegin(&fb, &stride));
        screen.DrawMenu(pixels, stride / 4, m);
        framebufferEnd(&fb);
        drawn++;
      } else if (have_fb && drawn < 2) {
        const Strings &t = g_choices[s.language].strings;
        MenuText m;
        m.title = t.title;
        m.rows.push_back({t.language, g_choices[s.language].name, true});
        m.rows.push_back({t.handheld, "", true});  // mf2 (2026-11-07)
        m.rows.push_back({t.docked, "", true});
        m.rows.push_back({t.shared, "", true});  // mf2 (2026-12-02)
        m.rows.push_back({g_choices[s.language].ach.row, "", true});  // mf2 (2026-10-28)
        m.rows.push_back({kArcStrings[g_choices[s.language].base].row, "", true});  // mf2_nx (2026-12-15)
        m.rows.push_back({g_choices[s.language].dbg.row, "", true});  // mf2 (2026-12-05)
        m.rows.push_back({t.reset, "", true});
        m.rows.push_back({t.start, "", true});
        m.selected = selected;
        switch (selected) {
        case kRowLanguage: m.note = t.note_language; break;
        case kRowHandheld:
          m.note = std::string(t.note_handheld) + (docked_now == kHandheld ? t.current : "");
          break;
        case kRowDocked:
          m.note = std::string(t.note_docked) + (docked_now == kDocked ? t.current : "");
          break;
        case kRowShared: m.note = t.note_shared; break;  // mf2 (2026-12-02)
        case kRowAchievements: m.note = g_choices[s.language].ach.note_row; break;
        case kRowArchives: m.note = kArcStrings[g_choices[s.language].base].note_row; break;  // mf2_nx (2026-12-15)
        case kRowDebug: m.note = g_choices[s.language].dbg.note_row; break;  // mf2 (2026-12-05)
        case kRowReset: m.note = t.note_reset; break;
        default: m.note = t.note_start; break;
        }
        m.footer = t.footer;
        u32 stride = 0;
        auto *pixels = static_cast<uint32_t *>(framebufferBegin(&fb, &stride));
        screen.DrawMenu(pixels, stride / 4, m);
        framebufferEnd(&fb);
        drawn++;
      } else if (dbg != kDbgChecking) {  // mf2 (2026-12-05): no sleep between the check's steps
        svcSleepThread(16'000'000);
      }
    }
    sfb.Close();
    if (keep_going && opt_changed)  // mf2 (2026-12-05): + on a page of options
      SaveOptions(kOptionPages[opt_page]);
  }
  if (pl) {
    ClearSystemFallbackFonts();
    plExit();
  }
  return keep_going;
}

}  // namespace

bool ScreenWants1080p() {
  const int32_t mode = REXCVAR_GET(mf2_diag_output);
  if (mode == 1)
    return false;
  if (mode == 2)
    return true;
  static bool asked = false, last = false;
  static u64 asked_at = 0;
  const u64 now = armGetSystemTick();
  if (asked && now - asked_at < armGetSystemTickFreq() / 2)
    return last;
  asked = true;
  asked_at = now;
  const bool real_docked = appletGetOperationMode() == AppletOperationMode_Console;
  const bool docked = rex::ui::switch_saltynx::BaseMode(real_docked);
  bool v = false;
  if (docked) {
    // As the game's output (graphics_options.cpp DisplayIs1080p): the display resolution when really docked;
    // Reverse-NX's "docked" in hand: 1920x1080.
    s32 w = 0, h = 0;
    v = !real_docked || R_FAILED(appletGetDefaultDisplayResolution(&w, &h)) || w <= 0 || w >= 1920;
  }
  if (v != last)
    REXLOG_INFO("[menu] screen {}", v ? "1920x1080" : "1280x720");
  last = v;
  return v;
}

// mf2 (2026-11-08): the size the status monitor shows (its RES row), which starts at 1280x720 until the renderer
// presents: the menu's own framebuffer while it is up.
extern "C" void RexSwitchPerfResolution(unsigned w, unsigned h);  // sdk/src/ui/switch_perf.cpp

bool ScreenFramebuffer::Open(bool want_1080p) {
  Close();
  NWindow *win = nwindowGetDefault();
  const u32 w = want_1080p ? 1920 : 1280, h = want_1080p ? 1080 : 720;
  nwindowSetDimensions(win, w, h);
  open = R_SUCCEEDED(framebufferCreate(&fb, win, w, h, PIXEL_FORMAT_RGBA_8888, 2));
  if (open && R_FAILED(framebufferMakeLinear(&fb))) {
    framebufferClose(&fb);
    open = false;
  }
  hd = open && want_1080p;
  if (open)
    RexSwitchPerfResolution(w, h);
  return open;
}

void ScreenFramebuffer::Close() {
  if (open)
    framebufferClose(&fb);
  open = false;
  fb = Framebuffer{};
  nwindowSetDimensions(nwindowGetDefault(), 1280, 720);  // as the window was made (display_sync.cpp)
}

// mf2 (2026-11-01): the Language row's choice for the console's own language, for a first start (no settings file):
// a language pack named by the language's code ("ru" for lang/ru.zip), else the game's language of that code.
// mf2_nx (2026-12-14): else the game's default (the plain sds folder's language; was English).
static int SystemLanguageChoice() {
  u64 code = 0;
  if (R_FAILED(setInitialize()))
    return g_default_choice;
  const bool ok = R_SUCCEEDED(setGetSystemLanguage(&code));
  setExit();
  if (!ok)
    return g_default_choice;
  char tag[9] = {};
  std::memcpy(tag, &code, 8);  // "en-US", "fr", "es-419", ...
  // The code as it is, not libnx's SetLanguage list: a language a later system adds ("pl") finds its pack too.
  std::string lang(tag);
  lang = Lower(lang.substr(0, lang.find('-')));
  int found = -1;
  for (int i = 0; i < int(g_choices.size()); i++)
    if (!g_choices[i].pack.empty() && Lower(g_choices[i].pack) == lang)
      found = i;
  const int ui = UiLanguageOfCode(tag);
  if (found < 0 && ui >= 0)
    for (int i = 0; i < int(g_choices.size()) && found < 0; i++)
      if (g_choices[i].pack.empty() && g_choices[i].key == kLanguages[ui].key && g_choices[i].game >= 0)
        found = i;
  if (found < 0)
    found = g_default_choice;
  REXLOG_INFO("[menu] console language {}: {}", tag, g_choices[found].key);
  return found;
}

void RunBootMenu(const std::filesystem::path &user_data_root) {
  g_user_root = user_data_root;  // mf2 (2026-10-28): the achievement lists
  BuildChoices();  // mf2 (2026-10-25): with the language packs
  Settings s;
  s.language = g_default_choice;  // mf2_nx (2026-12-14): a file's language the game does not have: the default
  const bool have_file = Load(s);
  Available(s);  // mf2_nx (2026-12-14): what Mafia II has
  if (!have_file)
    s.language = SystemLanguageChoice();  // mf2 (2026-11-01)
  // A held at start: watched for 0.5 s (single player: one controller).
  padConfigureInput(1, HidNpadStyleSet_NpadStandard);
  PadState pad;
  padInitializeDefault(&pad);
  bool held = false;
  const u64 start = armGetSystemTick(), window = armGetSystemTickFreq() / 2;
  while (!held && armGetSystemTick() - start < window) {
    padUpdate(&pad);
    held = padGetButtons(&pad) & HidNpadButton_A;
    if (!held)
      svcSleepThread(10'000'000);
  }
  REXLOG_INFO("[menu] A {} at start", held ? "held" : "not held");
  if (!have_file || held || REXCVAR_GET(mf2_diag_boot_menu)) {
    REXLOG_INFO("[menu] {}", have_file ? "opened (A held at start)" : "first start: no settings file");
    if (!ShowMenu(s, pad)) {
      REXLOG_INFO("[menu] closed from HOME");
      ExitBeforeGame();
    }
    Save(s);
  }
  Available(s);
  Apply(s);
}

// mf2 (2026-11-21): boot_menu_switch.h.
int BootMenuFsr3Modes() { return g_fsr3_modes; }

}  // namespace renut::nxs
