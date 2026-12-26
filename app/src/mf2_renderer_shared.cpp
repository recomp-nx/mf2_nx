// mf2: settings and hooks reNut's renderer shares with mf2's PM4 renderer (app/src/me there), which this
// port does not build. Same names and defaults as mf2's definitions (me/masseffect/masseffect_native_draws.cpp).
#include <rex/cvar.h>

#include "profiler/profiler.h"

REXCVAR_DEFINE_INT32(mf2_background_compile_core, 2, "Game",
                     "Switch: the core the background pipeline/shader compile threads run on")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_gpu_blend_skip, true, "Game",
                    "GPU: transparent pixels whose blend would leave the target unchanged are discarded before the blend")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_gpu_tess_grid, true, "Game",
                    "GPU: tessellated triangle patches drawn indexed, one vertex invocation per grid point")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_gpu_robustness_off, true, "Game",
                    "GPU: pipelines created with buffer and image robustness disabled")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_gpu_bool_spec, true, "Game",
                    "GPU: pipelines specialised on the bool constants their shaders test")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// The guest-store card marks come from a post-codegen step (tools/store_cards.py), which tools/post_codegen_switch.py
// runs (mf2, 2026-10-24); the native overrides and the SDK's host writers mark theirs. Weak and false here: the
// pass defines it true in the generated mf2_init.cpp, so the renderer trusts the cards only when the code that
// marks them is what was built (generated code without the pass: this one, and the stream checks hash as before).
extern "C" __attribute__((weak)) const bool g_mf2_store_cards = false;

namespace mf2 {
// The post-codegen self-check report (mf2's cpu/mf2_codegen_checks.cpp); no such steps here.
void CodegenChecksReport(int) {}
}  // namespace mf2

// mf2 (2026-10-24): profiler/profiler.cpp is built now (SetGpuFrameMs, SetRenderThreadMs, RecordHostPresent there).

// mf2's PM4 renderer keys the shared code still declares (NVK tuning, ring/prewarm cores); defaults as there.
REXCVAR_DEFINE_BOOL(mf2_gpu_nvk_draw_contract, true, "Game", "NVK per-draw contract lookup (unused here)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(masseffect_native_nvk_cbufs, true, "MASSEFFECT", "NVK dirty cbuf slots only")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(masseffect_native_nvk_dynamic, true, "MASSEFFECT", "NVK dynamic state groups by dirt")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(masseffect_native_nvk_emission, true, "MASSEFFECT", "NVK draw command in one go")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(masseffect_native_nvk_preload, true, "MASSEFFECT", "NVK cache hints before a draw")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(masseffect_native_set4_differences, true, "MASSEFFECT", "NVK descriptor set 4 by differences")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_prewarm_threads, 1, "Game", "Threads that prewarm the pipeline list")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2_nx (2026-12-14): core 0 was tried with switch_guest_thread_named and lost (see sdk xthread.cpp); back to 1.
// mf2_nx (2026-12-15, run lay1, the user: "start from here"): core 0, beside the main thread; core 1 is the game's Render thread's
// alone (sdk xthread.cpp switch_guest_thread_named).
// mf2_nx (2026-12-18, run c2g, the user: "move Renut render thread to core 1, and whatever is now on core 1 to core 0";
// "if we could move renut render thread to core that makes given core not a bottleneck anymore, we can focus on actual
// game code to optimize then"): core 1, alone; the game's Render thread on core 0 with the main thread (sdk xthread.cpp).
REXCVAR_DEFINE_INT32(mf2_ring_core, 1, "Game", "Switch: the core the render thread is pinned to (-1 = none)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(masseffect_native_nvk_measure, 64, "MASSEFFECT", "NVK measuring by parts, 1 in N calls")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#include <rex/platform.h>
#if !REX_PLATFORM_SWITCH
// The console profiler's counters (sdk/src/ui/switch_perf.cpp on the Switch): nothing on the PC.
extern "C" void RexSwitchPerfCount(unsigned) {}
#endif
