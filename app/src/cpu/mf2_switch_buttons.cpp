// mf2 (2026-10-25, mf2_switch_buttons): the game's controller button pictures redrawn as the Switch's.
//
// mf2_nx (2026-12-13): Mafia II's. Every button picture the game draws is in one texture, the GUI atlas: Default.dds
// in base/sds/gui/gui.sds (1024x1024 DXT5, one level; the GUI skins' and the HUD widgets' sprites)
// (2026-12-13). Its 24 button sprites (A Y X B twice, the sticks, the D-pad, Start / Back, LB / RB and their greyed
// states, LT / RT; mf2_nx 2026-12-16: the HUD's third Back, ControlBack, the hints' "press Back") become the Switch's:
// black buttons with a white outline and white marks (A B X Y, + -, L R ZL ZR, the D-pad, the sticks; Kenney's
// "Nintendo Switch" input prompts, CC0, tools/switch_buttons.py). The letters by the SDK's mapping: by letter (the
// Switch's A is the game's A), or with input_xbox_layout by position (the game's A is the Switch's B, its Y the
// Switch's X). At Renut's upload of the atlas (found by the XXH3 of its data, in the forms it can have in guest
// memory), the blocks under the sprites are decoded, the icons drawn in (each sprite's rectangle replaced, the pixels
// of the blocks outside it kept) and the blocks encoded again (cpu/mf2_dxt5.h), in guest memory.
// (LR's 128x128 button sheet and its theme colours are gone: no such sheet in this game.)
#include "cpu/mf2_switch_buttons.h"

#include "cpu/mf2_dxt5.h"
#include "cpu/mf2_lang_pack.h"  // DecodePng

#include <rex/cvar.h>
#include <rex/logging.h>

#include <xxhash.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

#include "cpu/mf2_wpd_patch.h"

#ifdef __SWITCH__
#include <switch.h>
#endif

// mf2 (2026-12-06, renut_nx_ultimate_base ports 373 / 387): the NRO's code, read-only data, data and bss on 2 MB
// blocks (sdk/src/ui/switch_code_blocks.cpp). Read from mf2.toml there, before the cvars; defined here so the
// keys are known, and the outcome logged by SwitchButtonsInit.
REXCVAR_DEFINE_BOOL(mf2_code_blocks, true, "mf2",
                    "The NRO's code and read-only data on a copy in line with 2 MB blocks (fewer TLB misses; about 51 MB "
                    "of memory again). Read from mf2.toml at start: = false there turns it off")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_code_blocks_data, true, "mf2",
                    "With mf2_code_blocks: the NRO's data and bss on 2 MB blocks too (about 18.5 MB again). "
                    "Read from mf2.toml at start")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
#if defined(__SWITCH__)
extern "C" const char *RexCodeBlocksStatus(void);
#endif

REXCVAR_DEFINE_BOOL(mf2_switch_buttons, true, "Game/Enhancements",
                    "Button prompts show the Switch's buttons (A B X Y, L R ZL ZR, + -, the D-pad and sticks), black "
                    "with white marks")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DECLARE(bool, input_xbox_layout);  // sdk/src/input/switch/switch_input_driver.cpp
REXCVAR_DECLARE(bool, log_diagnostics);
// mf2 (2026-12-05): the battle's command panel in the Switch's places (BattlePanelLayout below).
REXCVAR_DEFINE_BOOL(mf2_switch_battle_panel, true, "Game/Enhancements",
                    "The battle's command panel in the Switch's places: X at the top, Y on the left, A on the right, B "
                    "at the bottom (each with its ability, pressed with the button of its letter); off: the 360's "
                    "places (Y top, X left, B right, A bottom). Not used with input_xbox_layout")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mf2 {
void IndirectCensusInit();  // mf2_indirect_census.cpp
}

namespace mf2 {
namespace {

#include "cpu/mf2_switch_buttons.inc"

constexpr uint32_t kFmtDxt5 = 20;  // GpuTextureFormat::FmtDXT4_5
constexpr uint32_t kAtlasSize = 1024;
constexpr size_t kAtlasBytes = size_t(kAtlasSize / 4) * (kAtlasSize / 4) * 16;

// The atlas's data as it can be in guest memory: the file's (16-bit big-endian words, rows of 256 blocks), the 360's
// tiled order, or either with its words swapped (XXH3 of Default.dds's 1 MB from the release's gui.sds).
struct AtlasForm {
  uint64_t hash;
  bool tiled, be_words;
  const char *name;
};
constexpr AtlasForm kAtlasForms[] = {
    {0x67AEDC1336582EEEull, false, true, "linear"},
    {0xBBBC850866D4329Eull, true, true, "tiled"},
    {0xA9514D908BF5AB3Cull, false, false, "linear, little-endian words"},
    {0x2885D1CED735C2BBull, true, false, "tiled, little-endian words"},
};

std::mutex g_mutex;

}  // namespace

// mf2_nx (2026-12-13): LR's controller picture (tex/controller.png and .ini over its gr_controller screen's pad) is
// gone: not something MF2 uses.

// mf2 (2026-12-05, mf2_switch_battle_panel): the battle's command panel (gr_btlpanel01 in
// gui/resident/system.x360.xgr) has a group per face button under its root (0x870), each the ability's name and the
// button's picture (a text icon), in the 360's places: Y top (0x8AB at -205, -54), X left (0x871 at -255, -18), B
// right (0x4B7 at 25, -18), A bottom (0x88E at -25, 18). The game fills a button's group with that button's ability
// and picture; its presses are the button's (the SDK maps the Switch's buttons by letter). So the groups trade places,
// X with Y and A with B, as the layout is loaded: X's group at the top, Y's on the left, A's on the right, B's at the
// bottom, the Switch's places for those letters. The two traded pairs have the same shape (the picture after the name
// on the left side, before it on the right, their press animations decide_left / decide_right moving them outward),
// so the panel looks as before. A node: type, id, parent (u32 LE), colour, then its position (x, y floats) at +0x30.
// With input_xbox_layout (by position) the 360's places are already the Switch's: off.
static void BattlePanelLayout() {
  WpdPatchRegister("gr_btlpanel01", "ykd", [](uint8_t *data, uint32_t size) {
    constexpr uint64_t kPanelHash = 0x5DC06AF123081F59ull;  // the release's gr_btlpanel01 (142,640 bytes)
    struct Group {
      uint32_t at, id;
      float x, y;
    };
    static constexpr Group kGroups[4] = {
        {0x700, 0x8AB, -205, -54},    // Y, top
        {0x8F70, 0x871, -255, -18},   // X, left
        {0x117E0, 0x4B7, 25, -18},    // B, right
        {0x19E40, 0x88E, -25, 18},    // A, bottom
    };
    if (size != 142640 || XXH3_64bits(data, size) != kPanelHash) {
      REXLOG_WARN("[buttons] gr_btlpanel01: not the release's layout: the battle panel stays in the 360's places");
      return;
    }
    float pos[4][2];
    for (int k = 0; k < 4; ++k) {
      uint32_t id;
      std::memcpy(&id, data + kGroups[k].at + 4, 4);
      std::memcpy(pos[k], data + kGroups[k].at + 0x30, 8);
      if (id != kGroups[k].id || pos[k][0] != kGroups[k].x || pos[k][1] != kGroups[k].y) {
        REXLOG_WARN("[buttons] gr_btlpanel01: group {:#x} not as expected: the battle panel stays", kGroups[k].id);
        return;
      }
    }
    // Y <-> X, B <-> A
    std::memcpy(data + kGroups[0].at + 0x30, pos[1], 8);
    std::memcpy(data + kGroups[1].at + 0x30, pos[0], 8);
    std::memcpy(data + kGroups[2].at + 0x30, pos[3], 8);
    std::memcpy(data + kGroups[3].at + 0x30, pos[2], 8);
    REXLOG_INFO("[buttons] gr_btlpanel01: the battle panel in the Switch's places (X top, Y left, A right, B bottom)");
  });
}

void SwitchButtonsInit() {
#if defined(__SWITCH__)
  REXLOG_INFO("{}", RexCodeBlocksStatus());  // mf2 (2026-12-06): sdk/src/ui/switch_code_blocks.cpp
#endif
  ::mf2::IndirectCensusInit();  // mf2 (2026-12-06, from FNXF XIII-2): mf2_diag_indirect_census
  if (!SwitchButtonsActive())
    return;
  if (REXCVAR_GET(mf2_switch_battle_panel) && !REXCVAR_GET(input_xbox_layout))
    BattlePanelLayout();
}

bool SwitchButtonsActive() {
  static const bool on = REXCVAR_GET(mf2_switch_buttons);
  return on;
}

void SwitchButtonsPatch(uint8_t *data, uint32_t format, uint32_t width, uint32_t height, bool tiled,
                        uint32_t pitch_texels) {
  if (!SwitchButtonsActive() || format != kFmtDxt5 || width != kAtlasSize || height != kAtlasSize ||
      (!tiled && pitch_texels != kAtlasSize))
    return;
  const uint64_t hash = XXH3_64bits(data, kAtlasBytes);
  const AtlasForm *form = nullptr;
  for (const AtlasForm &f : kAtlasForms)
    if (f.hash == hash && f.tiled == tiled)
      form = &f;
  if (!form) {
    static std::atomic<uint32_t> logged{0};
    if (REXCVAR_GET(log_diagnostics) && logged.fetch_add(1) < 8)
      REXLOG_INFO("[buttons] a 1024x1024 DXT5 texture ({}), not the GUI atlas: hash {:016X}", tiled ? "tiled" : "linear",
                  hash);
    return;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  static std::vector<uint8_t> cells;  // the icons, decoded once
  static bool tried = false;
  if (!tried) {
    tried = true;
    int w = 0, h = 0;
    if (!DecodePng(std::vector<uint8_t>(kCellSheetPng, kCellSheetPng + sizeof(kCellSheetPng)), w, h, cells) ||
        w != int(kCellSheetW) || h != int(kCellSheetH)) {
      cells.clear();
      REXLOG_ERROR("[buttons] the built-in button pictures could not be read");
    }
  }
  if (cells.empty())
    return;
  // By position (input_xbox_layout): the game's A is the Switch's B (the bottom button), its B the Switch's A, its X
  // the Switch's Y, its Y the Switch's X.
  static const bool position = REXCVAR_GET(input_xbox_layout);
  mf2::dxt5::Rect rects[std::size(kButtonSlots)];
  for (size_t i = 0; i < std::size(kButtonSlots); ++i) {
    const uint16_t *slot = kButtonSlots[i];
    uint16_t cell = slot[4];
    if (position)  // the Switch's B in the A slots and A in the B slots (each in its slot's box), X <-> Y
      cell = uint16_t(cell == kCellA   ? kCellBonA
                      : cell == kCellB ? kCellAonB
                      : cell == kCellX ? kCellY
                      : cell == kCellY ? kCellX
                                       : ButtonCell(cell));
    const uint16_t *place = kCellPlaces[cell];
    rects[i] = {slot[0], slot[1], slot[2], slot[3], place[0], place[1]};
  }
  const mf2::dxt5::GuestSurface surface{data, kAtlasSize / 4, kAtlasSize / 4, kAtlasSize / 4, form->tiled,
                                        form->be_words};
  const size_t blocks = mf2::dxt5::DrawRects(surface, rects, std::size(rects), cells.data(), kCellSheetW);
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true))
    REXLOG_INFO("[buttons] the GUI atlas (Default.dds, {}): {} button pictures as the Switch's ({} blocks, {})",
                form->name, std::size(kButtonSlots), blocks,
                position ? "by position (input_xbox_layout)" : "by letter");
}

}  // namespace mf2
