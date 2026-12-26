/**
 * @file    gpu/render/dynamic_resolution.cpp
 * @brief   mf2 (2026-11-07): dynamic resolution of the scene (dynamic_resolution.h).
 */
#include "mf2_once.h"  // mf2 (2026-12-17)
#include "renut_engine/gpu/render/dynamic_resolution.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "renut_engine/console_mode.h"  // mf2 (2026-12-02): the console's mode and its page
#include "renut_engine/display_sync.h"
#include "renut_engine/frame_interval.h"
#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/render/render_scale.h"
#include "renut_engine/gpu/render/surfaces.h"  // mf2 (2026-12-02): BumpSurfaceEpochLocked

REXCVAR_DEFINE_INT32(mf2_drs, 0, "Game/Enhancements",
                     "Dynamic resolution (2026-11-07): the scene drawn at a lower resolution while the GPU would not "
                     "make the frame interval's frame rate (with mf2_drs_margin to spare), down to "
                     "mf2_drs_min percent of the resolution chosen (its height), in steps of 18 lines; 0 off")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_drs_min, 70, "Game/Enhancements",
                     "Dynamic resolution's lowest height, in percent of the resolution chosen")
    .range(50, 100)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_drs_margin, 20, "Game/Enhancements",
                     "Dynamic resolution's margin (1-30 %, xc1fsr's dynres_margin): the GPU's frame time is kept at "
                     "least this much under the frame interval's; over it the resolution drops at once (to about the "
                     "frame time plus twice the margin), it rises when the time predicted for a higher one stays "
                     "under it")
    .range(1, 30)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_diag_drs_fixed, 0, "Game/Diagnostics",
                     "Test (2026-11-07): dynamic resolution's machinery at a fixed height, in percent of the "
                     "resolution chosen (50-100, rounded to its steps); 0 off (mf2_drs decides)")
    .range(0, 100)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_drs_sized, true, "Game/Enhancements",
                    "Dynamic resolution (2026-11-19): what is resolved from the scene goes into textures of the size "
                    "it was drawn at (one kept a level, four levels), so the shaders have no dynamic-resolution code "
                    "(the default: the shader pre-pass compiles no forms for dynamic resolution). false, a diagnostic: "
                    "full-size textures and the shaders' coordinate code (constant 914 bit 0, compiled when first drawn)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_INT32(mf2_diag_cpu_spike_ms, 0, "Game/Diagnostics",
                     "Diagnostic (2026-12-10): a CPU spike made on demand, this many ms of busy work (0: none), for the "
                     "glitched frames of a CPU spike with dynamic resolution; the frames around it logged ([spike])")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_diag_cpu_spike_every, 5, "Game/Diagnostics",
                     "Diagnostic (2026-12-10): seconds between the CPU spikes of mf2_diag_cpu_spike_ms")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_diag_cpu_spike_thread, 1, "Game/Diagnostics",
                     "Diagnostic (2026-12-10): where mf2_diag_cpu_spike_ms spikes: 0 the game's main thread (at its "
                     "frame pacer), 1 the render thread in the middle of a frame's draws (as a shader compile does)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_diag_cpu_spike_drs_step, 0, "Game/Diagnostics",
                     "Diagnostic (2026-12-10): with mf2_diag_cpu_spike_ms, each spike also moves dynamic "
                     "resolution this many levels (down at odd spikes, back up at even ones), from the next frame start: "
                     "a level change while the render thread is behind the game (0: none)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_drs_sized_targets, true, "Game/Enhancements",
                    "Dynamic resolution (2026-12-06): the scene's render targets made at the size each level draws "
                    "(not full-size targets drawn in part), so the colour hand-over works below 100 %. Not with FSR 3.1")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mf2 {
uint32_t RenderHeight();  // cpu/mf2_render_resolution.cpp
}

namespace renut::gpu {

bool Fsr3On();  // render/fsr3.cpp

float g_drs_factor = 1.0f;
// mf2_nx (2026-12-19): the frame's scene lines as drawn (9 x the level's m; 0 without dynamic resolution), for other
// threads (DrsDrawnLines: cpu/mf2_native_render.cpp's mf2_cull_small_pixels).
std::atomic<uint32_t> g_drawn_lines{0};

namespace {

// The levels: heights of 9 m lines (16 m x 9 m pixels at 16:9, whole numbers at every level), m from the scene's
// M = height / 9 (64, 80, 100, 120) down in steps of kStep (18 lines: the half-size buffers whole too).
constexpr int kStep = 2;
constexpr int kMaxLevels = 62;  // codes 1-63 (dynamic_resolution.h)
constexpr int kSettle = 4;           // samples left out after a change (the GPU time arrives a frame or two late)
constexpr int kEarlyN = 4;           // samples enough for an early drop
constexpr float kEarly = 1.15f;      // an early drop: the load this much over the limit
constexpr float kUpMargin = 4.0f;    // a rise: the predicted load this many points under the limit
constexpr float kLighter = 0.9f;     // the scene got lighter: the loads remembered are forgotten
using Clock = std::chrono::steady_clock;
// mf2 (2026-12-10, diagnostic: mf2_diag_cpu_spike_ms): the frames left to log after a spike, the next
// spike's time, the frames since the start.
std::atomic<int> g_spike_window{0};
std::atomic<int64_t> g_spike_next_ms{0};
std::atomic<uint32_t> g_spike_frame{0};
constexpr auto kHold = std::chrono::milliseconds(500);
constexpr auto kMemory = std::chrono::seconds(3);

// mf2 (2026-11-08): geometry draws only now (DrsNoteSceneDraw); 20 was for all draws into the scene's targets with
// depth. Real-time cutscenes' close-ups have 7-19 geometry draws (frames switched to full resolution and back), the
// pause screen and menus none.
constexpr uint32_t kDrsSceneDraws = 4;  // a frame of 3D gameplay draws ~50-140 geometry draws (the field, save 97)

// mf2 (2026-12-02): a console mode's part of the levels (console_mode.h: the boot menu's page of the mode). The
// scene's targets have the size of the larger of the two pages' resolutions; a page with the smaller one draws from
// level 'top' (its own resolution) down, the other from level 0. Without dynamic resolution on a page 'bottom' is
// 'top': the one level, and with both 0 nothing of this runs in that mode ('on' false), as at a start without it.
struct ModeRange {
  bool on = false;  // dynamic resolution's machinery runs in this mode
  int top = 0;      // the level of the page's resolution
  int bottom = 0;   // the lowest level the page allows
};

struct State {
  int fixed = 0;      // mf2_diag_drs_fixed
  // mf2 (2026-12-02): [0] handheld, [1] docked; the mode this frame is drawn in and DrsOn's answer for it (set
  // at the frame's start); 'mode_changes' counts the changes for OnGpuFrame, which forgets what it measured then.
  ModeRange mode[2];
  std::atomic<int> docked{0};
  std::atomic<bool> on{false};
  std::atomic<uint32_t> mode_changes{0};
  uint32_t ctl_changes = 0;  // OnGpuFrame's: the mode_changes it has seen
  // mf2 (2026-12-02): a frame that is not 3D gameplay is drawn at level 0 in every mode (the scene's own
  // resolution), not at the mode's 'top'. LR's 2D screens are drawn into targets of the scene's size (its start-up
  // parameters' output size is the scene's, cpu/mf2_render_resolution.cpp), brought to the output's by the
  // early upscale's promotion: level 0 is how those frames have always been drawn here. Except with FSR 3.1 and a
  // scene of another size than 1280x720: then at the mode's 'top', so that no frame of the mode is drawn above its
  // page's resolution and FSR 3.1 keeps running in the mode with the smaller page (DrsModeHeight, draw.cpp
  // EarlyFsrOn: FNXF XIII-2's rule for every scene but 1280x720).
  bool flat = true;
  // mf2 (2026-11-08): this frame's scene draws (DrsNoteSceneDraw), and whether the frame is 3D gameplay (the last
  // frame had enough of them): the frames the GPU times arrive for later, kept by their order.
  uint32_t scene_draws = 0;
  uint32_t other_draws = 0;  // mf2 (2026-11-08): the other draws into the scene's targets with depth (the log's)
  uint32_t last_scene = 0, last_other = 0;  // the last frame's (the 10 s report's)
  bool gameplay = false;
  std::atomic<uint32_t> gameplay_bits{0};  // the last 32 frames, bit 0 the newest
  uint32_t gameplay_frames = 0;
  int big_m = 0;      // M (0: not known yet)
  int min_m = 0;
  int levels = 0;     // the lowest level's index
  std::atomic<int> level{0};
  // OnGpuFrame's (the render thread's)
  int held = 0, n = 0;
  float sum = 0.0f;
  Clock::time_point held_since{};
  float seen[kMaxLevels + 1] = {};
  Clock::time_point seen_at[kMaxLevels + 1] = {};
  int mem_level = -1;
  float mem_load = 0.0f;
  bool mem_arm = false;
  // the log's
  int applied = -1;
  float last_avg = 0.0f;
  uint32_t changes = 0;
  Clock::time_point report_at{};
  double drawn_sum = 0.0;
  uint32_t drawn_n = 0;
};
State g;

int LevelM(int level) { return std::max(g.min_m, g.big_m - kStep * level); }

// The GPU's frame time the frame interval allows, in ms.
float BudgetMs() {
  const uint64_t period = mf2::display_sync::RefreshPeriodNs();
  const double refresh_ms = period ? double(period) / 1e6 : 1000.0 / 60.0;
  // The game's own lock (mf2_frame_interval 0) is 30 fps: 2 refreshes.
  const uint32_t vblanks = mf2::frame_interval::GameLockOff() ? mf2::frame_interval::GameVblanks() : 2u;
  return float(refresh_ms * double(std::max(vblanks, 1u)));
}

// mf2 (2026-12-02): a mode's range. 'page_h' the page's resolution (the scene's own when it is not below it
// by whole levels), 'pct' its dynamic resolution (0 off, else the lowest height in percent of the page's), 'm_out'
// the lowest height in units of 9 lines.
ModeRange RangeOf(uint32_t scene_h, uint32_t page_h, int pct, int &m_out) {
  ModeRange r;
  int m = g.big_m;
  if (page_h >= 90 && page_h < scene_h && (scene_h - page_h) % uint32_t(9 * kStep) == 0)
    m = int(page_h / 9);
  r.top = std::min((g.big_m - m) / kStep, kMaxLevels);
  int min_m = m;
  if (pct) {
    min_m = (m * std::clamp(pct, 50, 100) + 99) / 100;
    min_m += (g.big_m - min_m) % kStep;  // a level of the steps from M (the page's own is one)
    min_m = std::clamp(min_m, 1, m);
  }
  r.bottom = std::max(std::min((g.big_m - min_m + kStep - 1) / kStep, kMaxLevels), r.top);
  r.on = pct != 0 || r.top != 0;
  m_out = std::max(g.big_m - kStep * r.bottom, 1);
  return r;
}

// mf2 (2026-12-02): once, at the first question (after the boot menu's Apply, as DrsOn's own once before):
// the levels, and each mode's part of them. Was Setup at the first frame's start, from the options alone
// (mf2_drs, mf2_drs_min: still so without the boot menu's pages, the same in both modes).
void Init() {
  static const bool done = [] {
    namespace cm = mf2::console_mode;
    g.fixed = REXCVAR_GET(mf2_diag_drs_fixed);
    const bool able = IsDeko3D();
    const uint32_t h = mf2::RenderHeight();
    g.big_m = int(h / 9);
    g.flat = h == 720 || !Fsr3On();
    int low[2] = {g.big_m, g.big_m};
    for (int d = 0; d < 2; ++d) {
      if (g.fixed)  // the test: its height in both modes, whatever the pages say
        g.mode[d] = RangeOf(h, h, std::clamp(g.fixed, 50, 100), low[d]);
      else if (cm::HasPages())
        g.mode[d] = RangeOf(h, uint32_t(std::max(cm::PageOf(d != 0).height, 0)), cm::PageOf(d != 0).dynres, low[d]);
      else
        g.mode[d] = RangeOf(h, h, REXCVAR_GET(mf2_drs) != 0 ? REXCVAR_GET(mf2_drs_min) : 0, low[d]);
      g.mode[d].on = g.mode[d].on && able;
    }
    if (able && !g.fixed && !cm::HasPages())
      REXLOG_INFO("[drs] no pages of settings (console_mode.h): the options', the same in both modes");
    g.levels = std::max(g.mode[0].bottom, g.mode[1].bottom);
    g.min_m = std::min(low[0], low[1]);
    const int docked = cm::Docked() ? 1 : 0;
    g.docked.store(docked, std::memory_order_relaxed);
    g.on.store(g.mode[docked].on, std::memory_order_relaxed);
    g.level.store(g.fixed ? g.levels : g.mode[docked].top, std::memory_order_relaxed);
    if (g.mode[0].on || g.mode[1].on) {
      for (int d = 0; d < 2; ++d) {
        const ModeRange &r = g.mode[d];
        if (!r.on)
          REXLOG_INFO("[drs] {}: the scene's {} lines, no dynamic resolution", d ? "docked" : "handheld", h);
        else
          REXLOG_INFO("[drs] {}{}: {} of the scene's {} lines, down to {} (levels {} to {}, {} lines each), margin "
                      "{}%",
                      d ? "docked" : "handheld", g.fixed ? " (fixed: mf2_diag_drs_fixed)" : "",
                      9 * (g.big_m - kStep * r.top), h, 9 * std::max(g.big_m - kStep * r.bottom, g.min_m), r.top,
                      r.bottom, 9 * kStep, REXCVAR_GET(mf2_drs_margin));
      }
    }
    return true;
  }();
  (void)done;
}

}  // namespace

bool DrsOn() {
  // mf2 (2026-12-17): Init's function-local guard is a load-acquire at every call (mf2_once.h); asked at every draw.
  static std::atomic<int8_t> inited{-1};
  mf2::OnceFlag(inited, [] {
    Init();
    return true;
  });
  return g.on.load(std::memory_order_relaxed);
}

uint32_t DrsModeHeight() {
  const uint32_t h = mf2::RenderHeight();
  if (!DrsOn() || g.flat)
    return h;
  return uint32_t(9 * LevelM(g.mode[g.docked.load(std::memory_order_relaxed)].top));
}

uint32_t DrsDrawnLines() {
  const uint32_t lines = g_drawn_lines.load(std::memory_order_relaxed);
  return lines ? lines : mf2::RenderHeight();
}

uint32_t DrsCode() {
  if (!DrsOn() || !g.big_m)
    return 0;
  return 1u + uint32_t(std::clamp(g.applied, 0, g.levels));
}

// mf2 (2026-12-02): 0 as before when no mode has dynamic resolution (the levels are worked out either way now).
float DrsStep() { return g.big_m && (g.mode[0].on || g.mode[1].on) ? float(kStep) / float(g.big_m) : 0.0f; }

float DrsFillOfCode(uint32_t code) {
  if (!code || !g.big_m)
    return 1.0f;
  return float(LevelM(int(code) - 1)) / float(g.big_m);
}

bool DrsSized() {
  static const bool on = REXCVAR_GET(mf2_drs_sized);
  return on && DrsOn();
}

bool DrsShaderBit() { return DrsOn() && !DrsSized(); }

bool DrsSizedTargets() {
  static const bool on = REXCVAR_GET(mf2_drs_sized_targets) && REXCVAR_GET(mf2_drs_sized);
  return on && DrsOn() && !Fsr3On();
}

RenderScale DrsTargetScale(const RenderScale &resolution) {
  RenderScale scene = resolution;
  if (!DrsOn())
    return scene;
  if (!DrsSizedTargets()) {
    scene.drs = true;
    return scene;
  }
  scene.drs = false;
  scene.sized = uint16_t(std::clamp<long>(std::lround(double(g_drs_factor) * 4096.0), 1, 4096));
  return scene;
}

RenderScale DrsDestScale(const RenderScale &target) {
  if (!target.drs || !DrsSized())
    return target;
  RenderScale out = target;
  out.drs = false;
  const float fill = DrsFillOfCode(DrsCode());
  out.sized = fill < 1.0f ? uint16_t(std::lround(double(fill) * 4096.0)) : 0;
  return out;
}

uint32_t DrsDrawn(uint32_t host) {
  return std::max<uint32_t>(uint32_t(std::lround(double(host) * double(g_drs_factor))), 1u);
}

void DrsNoteSceneDraw(bool geometry) {
  if (geometry)
    ++g.scene_draws;
  else
    ++g.other_draws;
}

void DrsFrameStartLocked() {
  // mf2 (2026-12-02): the console's mode, read here once a frame (console_mode.h: the frame interval follows
  // there). A change: the other page's part of the levels from this frame on; where one mode runs without dynamic
  // resolution and the other with it, the scene's targets are looked up again (those of the mode: with or without
  // the dynamic flag, graphics_options.cpp SurfaceRenderScale), as when the output's size changes.
  Init();
  {
    const bool changed = mf2::console_mode::LatchFrame();
    const int docked = mf2::console_mode::Docked() ? 1 : 0;
    if (changed || docked != g.docked.load(std::memory_order_relaxed)) {
      g.docked.store(docked, std::memory_order_relaxed);
      g.mode_changes.fetch_add(1, std::memory_order_relaxed);
      const ModeRange &r = g.mode[docked];
      if (g.on.exchange(r.on, std::memory_order_relaxed) != r.on)
        BumpSurfaceEpochLocked();
      if (r.on)
        REXLOG_INFO("[drs] {}: {} to {} lines", docked ? "docked" : "handheld", 9 * LevelM(r.bottom),
                    9 * LevelM(r.top));
      else if (g.mode[0].on || g.mode[1].on)
        REXLOG_INFO("[drs] {}: no dynamic resolution", docked ? "docked" : "handheld");
    }
  }
  // mf2 (2026-11-08): only 3D gameplay is drawn lower (dynamic_resolution.h DrsNoteSceneDraw).
  const bool was = g.gameplay;
  g.gameplay = g.scene_draws >= kDrsSceneDraws;
  const uint32_t scene_draws = g.scene_draws, other_draws = g.other_draws;
  g.scene_draws = 0;
  g.other_draws = 0;
  g.last_scene = scene_draws;
  g.last_other = other_draws;
  g.gameplay_bits.store((g.gameplay_bits.load(std::memory_order_relaxed) << 1) | (g.gameplay ? 1u : 0u),
                        std::memory_order_relaxed);
  if (!DrsOn() || !g.big_m) {
    g_drs_factor = 1.0f;
    g_drawn_lines.store(0, std::memory_order_relaxed);
    return;
  }
  const ModeRange &range = g.mode[g.docked.load(std::memory_order_relaxed)];
  if (was != g.gameplay && g.changes < 400)
    REXLOG_INFO("[drs] {} ({} geometry draws, {} others)",
                g.gameplay ? "3D gameplay: dynamic resolution on" : "not 3D gameplay: full resolution", scene_draws,
                other_draws);
  // mf2 (2026-12-02): within the mode's part of the levels; a frame that is not 3D gameplay at the mode's
  // resolution, or at the scene's where the 2D screens' targets have its size (State::flat).
  const int level = g.gameplay ? std::clamp(g.level.load(std::memory_order_relaxed), range.top, range.bottom)
                               : g.flat ? 0 : range.top;
  const int m = LevelM(level);
  const float before = g_drs_factor;
  g_drs_factor = float(m) / float(g.big_m);
  g_drawn_lines.store(uint32_t(9 * m), std::memory_order_relaxed);
  // mf2 (2026-12-06, mf2_drs_sized_targets): another level, other targets: looked up again.
  if (g_drs_factor != before && DrsSizedTargets())
    BumpSurfaceEpochLocked();
  if (level != g.applied) {
    if (g.applied >= 0 && was && g.gameplay && g.changes++ < 400)  // the controller's (not gameplay's on / off)
      REXLOG_INFO("[drs] {} -> {} lines (GPU load {:.0f}% of {:.1f} ms)", 9 * LevelM(g.applied), 9 * m, g.last_avg,
                  BudgetMs());
    g.applied = level;
  }
  // mf2 (2026-12-10, diagnostic: mf2_diag_cpu_spike_ms): the frames after a spike, one line each.
  g_spike_frame.fetch_add(1, std::memory_order_relaxed);
  if (const int left = g_spike_window.load(std::memory_order_relaxed); left > 0) {
    g_spike_window.store(left - 1, std::memory_order_relaxed);
    REXLOG_INFO("[spike] frame {} starts: level {} = {} lines, factor {:.3f} (was {:.3f}){}, gameplay {}",
                g_spike_frame.load(std::memory_order_relaxed), level, 9 * m, double(g_drs_factor), double(before),
                g_drs_factor != before && DrsSizedTargets() ? ", targets looked up again" : "", g.gameplay);
  }
  g.drawn_sum += 9.0 * m;
  ++g.drawn_n;
  const auto now = Clock::now();
  if (now - g.report_at >= std::chrono::seconds(10)) {
    if (g.report_at != Clock::time_point{} && g.drawn_n)
      REXLOG_INFO("[drs] last 10 s: {:.0f} lines on average, now {} ({} changes so far; last frame {} geometry draws, {} "
                  "others)",
                  g.drawn_sum / g.drawn_n, 9 * m, g.changes, g.last_scene, g.last_other);
    g.report_at = now;
    g.drawn_sum = 0.0;
    g.drawn_n = 0;
  }
}

// xc1fsr's dynamic resolution (source/program/fsr.cpp GpuCostUpdate, the GPU load rule), on the GPU's frame time.
void DrsOnGpuFrame(double ms) {
  if (!DrsOn() || g.fixed || !g.big_m || ms <= 0.0)
    return;
  const auto now = Clock::now();
  // mf2 (2026-12-02): the mode's part of the levels. After a change of mode what was measured is the other
  // mode's (its clocks, its output): forgotten, the level brought into the new part, the hold started again.
  const ModeRange range = g.mode[g.docked.load(std::memory_order_relaxed)];
  if (const uint32_t changes = g.mode_changes.load(std::memory_order_relaxed); changes != g.ctl_changes) {
    g.ctl_changes = changes;
    g.level.store(std::clamp(g.level.load(std::memory_order_relaxed), range.top, range.bottom),
                  std::memory_order_relaxed);
    g.held = 0;
    g.n = 0;
    g.sum = 0.0f;
    g.held_since = now;
    for (auto &a : g.seen_at)
      a = Clock::time_point{};
    g.mem_level = -1;
    g.mem_arm = false;
    return;
  }
  if (range.bottom <= range.top) {  // one level: nothing to steer
    g.level.store(range.top, std::memory_order_relaxed);
    return;
  }
  // mf2 (2026-11-08): frames that are not 3D gameplay (and the two after a change of it: the time arrives a frame
  // or two late) neither count nor move the level; the hold starts again.
  if ((g.gameplay_bits.load(std::memory_order_relaxed) & 7u) != 7u) {
    g.held = 0;
    g.n = 0;
    g.sum = 0.0f;
    g.held_since = now;
    return;
  }
  const float load = float(ms) / BudgetMs() * 100.0f;
  const float margin = 1.0f + 0.01f * float(std::clamp(REXCVAR_GET(mf2_drs_margin), 1, 30));
  const float limit = 100.0f / margin;
  int level = std::clamp(g.level.load(std::memory_order_relaxed), range.top, range.bottom);
  if (g.held_since == Clock::time_point{})
    g.held_since = now;
  if (++g.held > kSettle) {
    g.sum += load;
    ++g.n;
  }
  if (!g.n)
    return;
  const float avg = g.sum / float(g.n);
  const bool early = level < range.bottom && g.n >= kEarlyN && avg > limit * kEarly;
  if (now - g.held_since < kHold && !early)
    return;
  g.last_avg = avg;
  g.seen[level] = avg;
  g.seen_at[level] = now;
  auto forget = [] {
    for (auto &a : g.seen_at)
      a = Clock::time_point{};
  };
  if (g.mem_arm) {
    g.mem_arm = false;
    g.mem_level = level;
    g.mem_load = avg;
  } else if (g.mem_level >= 0) {
    // The load at the remembered level, scaled to this one, is lighter now: the scene changed, the loads seen are old.
    const float hm = float(LevelM(g.mem_level)), ha = float(LevelM(level));
    if (avg * (hm * hm) / (ha * ha) < g.mem_load * kLighter) {
      forget();
      g.mem_level = -1;
    }
  }
  auto fresh = [&](int l) { return g.seen_at[l] != Clock::time_point{} && now - g.seen_at[l] < kMemory; };
  int next = level;
  const float hc = float(LevelM(level));
  if (avg > limit && level < range.bottom) {
    // Down at once, to where the load is predicted at about the frame time plus twice the margin.
    const float aim = 100.0f / (2.0f * margin - 1.0f);
    next = level + 1;
    while (next < range.bottom) {
      const float hn = float(LevelM(next));
      if (avg * (hn * hn) / (hc * hc) <= aim)
        break;
      ++next;
    }
  } else if (level > range.top) {
    // Up while the load predicted (or seen lately, when higher) stays a few points under the limit.
    for (int u = level - 1; u >= range.top; --u) {
      const float hu = float(LevelM(u));
      float pred = avg * (hu * hu) / (hc * hc);
      if (fresh(u) && g.seen[u] > pred)
        pred = g.seen[u];
      if (pred < limit - kUpMargin)
        next = u;
      else
        break;
    }
  }
  if (next > level)
    g.mem_arm = true;
  g.level.store(next, std::memory_order_relaxed);
  g.held = 0;
  g.n = 0;
  g.sum = 0.0f;
  g.held_since = now;
}

// mf2 (2026-12-10, diagnostic): see dynamic_resolution.h.
namespace {
int64_t SpikeNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}
}  // namespace

bool DrsCpuSpikeDue(int thread) {
  static const int ms = REXCVAR_GET(mf2_diag_cpu_spike_ms);
  static const int on_thread = REXCVAR_GET(mf2_diag_cpu_spike_thread);
  static const int64_t every = int64_t(std::max(1, int(REXCVAR_GET(mf2_diag_cpu_spike_every)))) * 1000;
  if (ms <= 0 || thread != on_thread)
    return false;
  const int64_t now = SpikeNowMs();
  int64_t next = g_spike_next_ms.load(std::memory_order_relaxed);
  if (!next) {
    g_spike_next_ms.store(now + every, std::memory_order_relaxed);
    return false;
  }
  if (now < next || !g_spike_next_ms.compare_exchange_strong(next, now + every, std::memory_order_relaxed))
    return false;
  return true;
}

void DrsCpuSpikeRun(const char *where) {
  static const int ms = REXCVAR_GET(mf2_diag_cpu_spike_ms);
  static uint32_t count = 0;
  REXLOG_INFO("[spike] {} ms of busy work on the {} (spike {}; frame {} since the start, level {} = {} lines, factor "
              "{:.3f})",
              ms, where, ++count, g_spike_frame.load(std::memory_order_relaxed), g.applied,
              g.applied >= 0 ? 9 * LevelM(g.applied) : 0, double(g_drs_factor));
  // mf2 (2026-12-10): a level change with the spike (mf2_diag_cpu_spike_drs_step).
  static const int step = REXCVAR_GET(mf2_diag_cpu_spike_drs_step);
  if (step && g.big_m) {
    const ModeRange range = g.mode[g.docked.load(std::memory_order_relaxed)];
    const int from = std::clamp(g.level.load(std::memory_order_relaxed), range.top, range.bottom);
    const int to = std::clamp(from + ((count & 1) ? step : -step), range.top, range.bottom);
    g.level.store(to, std::memory_order_relaxed);
    g.held_since = Clock::now();  // the controller holds it a while (its hold starts again)
    g.held = 0;
    g.n = 0;
    g.sum = 0.0f;
    REXLOG_INFO("[spike] level forced {} -> {} ({} -> {} lines) from the next frame start", from, to, 9 * LevelM(from),
                9 * LevelM(to));
  }
  const auto until = Clock::now() + std::chrono::milliseconds(ms);
  volatile uint64_t spin = 0;
  while (Clock::now() < until)
    spin = spin + 1;
  g_spike_window.store(12, std::memory_order_relaxed);
}

bool DrsSpikeLogging() { return g_spike_window.load(std::memory_order_relaxed) > 0; }

}  // namespace renut::gpu
