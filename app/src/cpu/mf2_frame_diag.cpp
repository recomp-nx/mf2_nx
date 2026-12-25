// mf2_nx (2026-12-16, gameplay CPU at the square of "Stary kraj"; the user: "profile what is causing bottleneck on
// CPU"): mf2_diag_render_frames, a measurement, no change in behaviour. The game's "Render thread" spends 81% of its
// samples under sub_88180EF8 (one call a frame: the scene's draws, from sub_88142EC8): each call timed, and the time
// between the starts of two calls, reported every 10 s ([renderframe] lines).
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <rex/system/xthread.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <system_error>

#include "renut_engine/gpu/mf2_renut_tuning.h"
#if defined(__SWITCH__)
#include "profiler/switch_cpu_profiler.h"  // mf2_nx (2026-12-17): mf2_profile_window
#endif

// mf2 (2026-12-17): the guest waits' trace (sdk/src/system/xobject.cpp, with mf2_diag_wait_sites): a file
// wait_trace_now next to the executable starts a 1 s window (looked for once a second; the file is removed); each
// Render-thread frame is a mark of kind 1 in it.
extern "C" void RexWaitTraceStart(int64_t duration_ns);
extern "C" void RexWaitTraceMark(uint32_t kind, uint32_t tid, uint32_t a, int64_t start_ns, int64_t end_ns);

REXCVAR_DEFINE_BOOL(mf2_diag_render_frames, false, "Game/Diagnostics",
                    "Diagnostic: the game's Render thread's frame (sub_88180EF8) timed: every 10 s its calls, mean and "
                    "worst time, and the mean and worst time between two starts ([renderframe] lines)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_88180EF8);

namespace {

int64_t NowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

struct Stats {
  int64_t window_start = 0, last_start = 0;
  uint64_t calls = 0, busy_ns = 0, busy_max = 0, gap_ns = 0, gap_max = 0, gaps = 0;
} g_stats;

}  // namespace

// The Render thread's frame (its only caller, sub_88142EC8, runs on that thread alone).
extern "C" REX_FUNC(sub_88180EF8) {
  static const bool on = REXCVAR_GET(mf2_diag_render_frames);
  if (!on) {
    __imp__sub_88180EF8(ctx, base);
    return;
  }
  const int64_t start = NowNs();
#if defined(__SWITCH__)
  os::switch_cpu_profiler::SetWindowGate(false);  // mf2_nx (2026-12-17, mf2_profile_window): the frame is not sampled
#endif
  __imp__sub_88180EF8(ctx, base);
#if defined(__SWITCH__)
  os::switch_cpu_profiler::SetWindowGate(true);
#endif
  const int64_t end = NowNs();
  {
    static int64_t next_look = 0;
    if (end >= next_look) {
      next_look = end + 1'000'000'000ll;
      std::error_code ec;
      const std::filesystem::path trigger = mf2::renut_gpu::NextToExecutable("wait_trace_now");
      if (std::filesystem::exists(trigger, ec)) {
        std::filesystem::remove(trigger, ec);
        RexWaitTraceStart(1'000'000'000ll);
        REXLOG_INFO("[renderframe] wait trace started (wait_trace_now)");
      }
    }
    const auto *thread = rex::system::XThread::GetCurrentThread();
    RexWaitTraceMark(1, thread ? thread->thread_id() : 0, 0x88180EF8, start, end);
  }
  Stats &s = g_stats;
  if (!s.window_start)
    s.window_start = start;
  if (s.last_start) {
    const uint64_t gap = uint64_t(start - s.last_start);
    s.gap_ns += gap;
    s.gap_max = std::max(s.gap_max, gap);
    ++s.gaps;
  }
  s.last_start = start;
  const uint64_t busy = uint64_t(end - start);
  s.busy_ns += busy;
  s.busy_max = std::max(s.busy_max, busy);
  ++s.calls;
  if (end - s.window_start >= 10'000'000'000ll) {
    REXLOG_INFO("[renderframe] 10 s: {} frames, sub_88180EF8 {:.2f} ms mean, {:.2f} worst; start to start {:.2f} ms "
                "mean, {:.2f} worst",
                s.calls, double(s.busy_ns) / 1e6 / double(std::max<uint64_t>(s.calls, 1)), double(s.busy_max) / 1e6,
                double(s.gap_ns) / 1e6 / double(std::max<uint64_t>(s.gaps, 1)), double(s.gap_max) / 1e6);
    const int64_t keep = s.last_start;
    s = Stats{};
    s.window_start = end;
    s.last_start = keep;
  }
}
