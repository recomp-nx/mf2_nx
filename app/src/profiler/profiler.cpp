// mf2 profiler core. See profiler.h.

#include "profiler/profiler.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/platform.h>

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>

#if REX_PLATFORM_SWITCH
#include <switch.h>

#include "profiler/switch_cpu_profiler.h"
#include "profiler/switch_stall_watch.h"
#endif

REXCVAR_DEFINE_BOOL(mf2_show_profiler, false, "Nuts&Bolts/Profiler",
    "Show the CPU/GPU profiler window (Unleashed's F1 profiler; F5 toggles it on PC).");
REXCVAR_DEFINE_BOOL(mf2_cpu_profiler, false, "Nuts&Bolts/Profiler",
    "[Switch] Sampling CPU profiler: pauses each thread every 2 ms to read where it is; every 30 s writes the "
    "hottest code of each thread to log/mf2_profiler.log (name it with tools/switch-cpu-profile.py).")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_slow_frame_profile_ms, 0, "Nuts&Bolts/Profiler",
    "[Switch] With mf2_cpu_profiler: frames whose game-thread work took at least this many ms get a report of "
    "their own (0 = off).")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_profile_inclusive, false, "Nuts&Bolts/Profiler",
    "[Switch] With mf2_cpu_profiler: the main thread's call chains while it runs game code, so each report also "
    "says under which callers its time goes (tools/switch-cpu-profile.py --inclusive). Each of its samples reads up to "
    "24 KB of its stack while it is paused.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2_nx (2026-12-14): Mafia II's heavy thread is not the swapping main thread but its "Render thread".
REXCVAR_DEFINE_STRING(mf2_profile_inclusive_thread, "", "Nuts&Bolts/Profiler",
    "[Switch] With mf2_profile_inclusive: the thread whose call chains are collected, by the start of its name "
    "(e.g. \"Render thread\"); empty: the main thread.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_profile_chains, false, "Nuts&Bolts/Profiler",
    "[Switch] With mf2_profile_inclusive: every sample's whole call chain of the main thread to "
    "log/mf2_chains.bin (tools/switch-cpu-chains.py builds the call tree from it).")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2_nx (2026-12-17, gameplay CPU at the square of "Stary kraj"): what the threads do between two frames of the game's
// Render thread (the serialized part of a frame: Renut's backlog, the main thread's and PhysX's work before the next).
REXCVAR_DEFINE_BOOL(mf2_profile_window, false, "Nuts&Bolts/Profiler",
    "[Switch] With mf2_cpu_profiler and mf2_diag_render_frames: samples only between two frames of the game's Render "
    "thread (sub_88180EF8 closes the window while it runs). Diagnostic.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_stall_watch_seconds, 1, "Nuts&Bolts/Profiler",
    "[Switch] Stall watchdog: after this many seconds without a game frame, write what every thread is doing to "
    "log/mf2_profiler.log, and count frames over 100 ms (0 = off).")
    .range(0, 60)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// mf2 (2026-12-05, the main menu's CPU load): each thread's CPU time without the sampler (whose 2 ms pauses
// change how the threads run: the menu's load was low with it, about 85 % of three cores without it).
REXCVAR_DEFINE_INT32(mf2_thread_usage_seconds, 0, "Nuts&Bolts/Profiler",
    "[Switch] Without mf2_cpu_profiler: every this many seconds a \"[threads] cpu time\" line in the log, each "
    "thread's CPU time over them (the kernel's tick counts; nothing is paused or sampled). 0 = off.")
    .range(0, 600)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mf2::profiler {
namespace {

constexpr size_t kSeries = static_cast<size_t>(Series::kCount);

struct Value {
  std::atomic<double> ms{0.0};
  std::atomic<bool> set{false};
};
std::array<Value, kSeries> g_values;

void Store(Series s, double ms) {
  auto& v = g_values[static_cast<size_t>(s)];
  v.ms.store(ms, std::memory_order_relaxed);
  v.set.store(true, std::memory_order_relaxed);
}

using Clock = std::chrono::steady_clock;
Clock::time_point g_lastFrame{};
Clock::time_point g_lastPresent{};
std::atomic<bool> g_mainRegistered{false};
// mf2 (2026-10-24): Start() ran with mf2_cpu_profiler on: the frame markers feed the sampler from then on.
std::atomic<bool> g_started{false};

std::mutex g_infoMutex;
std::string g_api = "ReXGlue Xenos emulation";
std::string g_device;

}  // namespace

const char* SeriesName(Series s) {
  switch (s) {
    case Series::kApplication: return "Application";
    case Series::kTick: return "Update (appMainTickPreDraw)";
    case Series::kDraw: return "Draw (appMainDraw)";
    case Series::kLimiterWait: return "Frame Limiter Wait";
    case Series::kGpuFrame: return "GPU Frame";
    case Series::kPresent: return "Present";
    case Series::kRenderThread: return "Render thread (Renut)";
    default: return "?";
  }
}

double Current(Series s) { return g_values[static_cast<size_t>(s)].ms.load(std::memory_order_relaxed); }
bool HasValue(Series s) { return g_values[static_cast<size_t>(s)].set.load(std::memory_order_relaxed); }

void RecordTick(double ms) { Store(Series::kTick, ms); }
void RecordDraw(double ms) { Store(Series::kDraw, ms); }
void RecordLimiterWait(double ms) { Store(Series::kLimiterWait, ms); }
void SetGpuFrameMs(double ms) { Store(Series::kGpuFrame, ms); }
void SetRenderThreadMs(double ms) { Store(Series::kRenderThread, ms); }

void RecordHostPresent() {
  // Called on one thread (the presenter's); no lock needed for the timestamp.
  const auto now = Clock::now();
  if (g_lastPresent != Clock::time_point{}) {
    Store(Series::kPresent, std::chrono::duration<double, std::milli>(now - g_lastPresent).count());
  }
  g_lastPresent = now;
}

void FrameBoundary() {
  const auto now = Clock::now();
  if (g_lastFrame != Clock::time_point{}) {
    Store(Series::kApplication, std::chrono::duration<double, std::milli>(now - g_lastFrame).count());
  }
  g_lastFrame = now;

#if REX_PLATFORM_SWITCH
  if (!g_started.load(std::memory_order_relaxed))
    return;  // mf2 (2026-10-24): the profiler is off (mf2_cpu_profiler)
  if (!g_mainRegistered.exchange(true, std::memory_order_relaxed)) {
    // The thread that runs the game loop; the slow-frame report only times its frames.
    os::switch_cpu_profiler::RegisterCurrentThread("main");
  }
  // Unleashed marks the end of a frame's work at the start of Present and the next frame's start at its
  // end; here both happen where the game hands its frame over.
  os::switch_cpu_profiler::FrameWorkEnd();
  os::switch_stall_watch::OnFrame();
  os::switch_cpu_profiler::FrameWorkStart();
#endif
}

void SetRendererInfo(const char* api, const char* device) {
  std::lock_guard<std::mutex> lock(g_infoMutex);
  g_api = api ? api : "";
  g_device = device ? device : "";
}

std::string RendererApi() {
  std::lock_guard<std::mutex> lock(g_infoMutex);
  return g_api;
}

std::string RendererDevice() {
  std::lock_guard<std::mutex> lock(g_infoMutex);
  return g_device;
}

std::string ThreadCpuUsage() {
  std::string out;
#if REX_PLATFORM_SWITCH
  os::switch_cpu_profiler::AppendThreadCpuUsage(out);
#endif
  return out;
}

void Start() {
#if REX_PLATFORM_SWITCH
  // mf2 (2026-10-24): only with mf2_cpu_profiler (the sampler, its slow-frame reports and the stall watchdog,
  // all in log/mf2_profiler.log); off, nothing of it runs, as before this was wired in.
  if (!REXCVAR_GET(mf2_cpu_profiler)) {
    // mf2 (2026-12-05): mf2_thread_usage_seconds: the CPU time lines alone, from a thread that sleeps.
    const int seconds = REXCVAR_GET(mf2_thread_usage_seconds);
    if (seconds > 0) {
      os::switch_cpu_profiler::Start(false);  // the usage window's start; no sampler
      // a libnx thread (std::thread is not implemented here: std::system_error at its creation)
      static Thread reporter;
      static int interval = 0;
      interval = seconds;
      auto body = [](void *) {
        for (;;) {
          svcSleepThread(int64_t(interval) * 1'000'000'000ll);
          const std::string usage = ThreadCpuUsage();
          REXLOG_INFO("[threads] cpu time over {} s (% of one core, by core): {}", interval, usage);
        }
      };
      if (R_SUCCEEDED(threadCreate(&reporter, body, nullptr, nullptr, 0x10000, 0x3B, -2)))
        threadStart(&reporter);
    }
    return;
  }
  os::switch_cpu_profiler::SetSlowFrameThreshold(
      static_cast<uint32_t>(REXCVAR_GET(mf2_slow_frame_profile_ms)));
  os::switch_cpu_profiler::SetInclusiveThread(REXCVAR_GET(mf2_profile_inclusive_thread).c_str());  // mf2_nx
  os::switch_cpu_profiler::SetInclusive(REXCVAR_GET(mf2_profile_inclusive));
  os::switch_cpu_profiler::SetChains(REXCVAR_GET(mf2_profile_chains));  // mf2 (2026-12-06)
  os::switch_cpu_profiler::SetWindowMode(REXCVAR_GET(mf2_profile_window));  // mf2_nx (2026-12-17)
  os::switch_cpu_profiler::Start(REXCVAR_GET(mf2_cpu_profiler));
  os::switch_stall_watch::Start(static_cast<double>(REXCVAR_GET(mf2_stall_watch_seconds)));
  g_started.store(true, std::memory_order_relaxed);
#endif
}

}  // namespace mf2::profiler

#if REX_PLATFORM_SWITCH
// Thread hooks called by the SDK's libnx wrappers (sdk/src/ui/switch_perf.cpp). Every thread is known
// from its creation (as "thread") and renamed when it names itself through pthread_setname_np.
extern "C" {
void RexSwitchAppThreadCreated(u32 handle) {
  os::switch_cpu_profiler::RegisterThread(handle, "thread");
}
void RexSwitchAppThreadNamed(u32 handle, const char* name) {
  os::switch_cpu_profiler::RegisterThread(handle, name);
}
void RexSwitchAppThreadClosed(u32 handle) {
  os::switch_cpu_profiler::UnregisterThread(handle);
}
}
#endif
