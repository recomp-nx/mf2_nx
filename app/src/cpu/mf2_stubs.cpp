// mf2_nx (2026-12-13): what the renderer, the boot menu and main.cpp still use from the FNXF XIII-LR files that hook
// FF-only code (left out of the build until something of the kind is found in Mafia II): the same names, the game's own
// behaviour. As another port did (its stubs file). The names were found with nm on LR's objects: the
// symbols the kept objects take from the objects of the files left out.
//   - render resolution: mf2_nx (2026-12-15) RenderHeight() is the boot menu's (mf2_render_height): the game draws at
//     it (cpu/mf2_scene_size.cpp, the video mode), as LR's fnxf_xiii_lr_render_resolution.cpp.
//   - the load-fade fix (an FF XIII-LR camera bug): never holds.
//   - the language pack's texts (hooked FF text lookups): nothing to install.
//   - the game's own debug log (hooked FF log functions): the cvar only.
//   - main_phases (LR's main-thread frame diagnostic, bound to LR's job manager): off.
#include <rex/cvar.h>

#include <cstdint>

REXCVAR_DEFINE_BOOL(mf2_render_720p, false, "Game/Enhancements",
                    "The game's 3D scene at 1280x720 (MF2: not applied yet, the game's own size)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_render_height, 720, "Game/Enhancements",
                     "The game's 3D scene height: 576, 720, 900 or 1080 (16:9; mf2_nx 2026-12-14: cpu/mf2_scene_size.cpp)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_game_log, false, "Game/Diagnostics",
                    "Diagnostic: the game's own debug messages (MF2: not hooked yet, no effect)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mf2 {
uint32_t RenderHeight() {
  const int32_t h = REXCVAR_GET(mf2_render_height);
  return h == 576 || h == 900 || h == 1080 ? uint32_t(h) : 720u;
}
void TextsInit() {}
}  // namespace mf2

bool Mf2LoadFadeHold() { return false; }

namespace mf2::main_phases {
bool On() { return false; }
uint64_t NowTicks() { return 0; }
void NoteQueue(uint64_t) {}
void NoteFrame() {}
void NoteDrawDelta(const uint64_t[2], uint64_t, uint64_t, bool, uint64_t, uint64_t, uint64_t) {}
}  // namespace mf2::main_phases
