// mf2 (2026-12-12, mf2_diag_edge_census): a measurement, no change in behaviour. How often each direct
// call site of the game runs, apart for the main thread (core 0) and every other thread, for choosing the call chains
// to inline. tools/edge_census.py numbers the sites (app/generated/default/edge_sites.txt) and tags them only while
// app/edge_census_on.txt exists; this file counts only in such a build (REX_EDGE_CENSUS_ON), otherwise it is only the
// cvar. Written every 20 s to /switch/mf2_nx/mf2_edge_census.txt: `<site> <main> <other>` for every site
// that ran, cumulative from the start of the process. The main thread's context is the one the frame pacer hook
// (mf2_frame_pacing.cpp) runs with.
#include <rex/cvar.h>
#include <rex/logging.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>

REXCVAR_DEFINE_BOOL(mf2_diag_edge_census, false, "mf2",
                    "Diagnostic (needs a build with app/edge_census_on.txt): counts every direct call of the game per "
                    "call site, the main thread apart, written every 20 s to mf2_edge_census.txt")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if defined(REX_EDGE_CENSUS_ON)
namespace {
constexpr uint32_t kSites = 1u << 20;  // tools/edge_census.py MAX_SITES
}
extern "C" {
const void *g_rex_edge_main_ctx = nullptr;
unsigned g_rex_edge_main[kSites];
unsigned g_rex_edge_other[kSites];
}
#endif

namespace mf2 {
// On the main thread, at every frame pacer call: its context noted, the file written every 20 s.
void EdgeCensusFrame(const void *main_ctx) {
#if defined(REX_EDGE_CENSUS_ON)
  static const bool on = REXCVAR_GET(mf2_diag_edge_census);
  if (!on)
    return;
  g_rex_edge_main_ctx = main_ctx;
  using clock = std::chrono::steady_clock;
  static clock::time_point next = clock::now() + std::chrono::seconds(20);
  const clock::time_point now = clock::now();
  if (now < next)
    return;
  next = now + std::chrono::seconds(20);
  FILE *f = std::fopen("sdmc:/switch/mf2_nx/mf2_edge_census.tmp", "w");
  if (!f)
    return;
  uint64_t main_total = 0, other_total = 0;
  uint32_t ran = 0;
  for (uint32_t i = 0; i < kSites; ++i) {
    const unsigned m = g_rex_edge_main[i], o = g_rex_edge_other[i];
    if (!m && !o)
      continue;
    ++ran;
    main_total += m;
    other_total += o;
    std::fprintf(f, "%u %u %u\n", i, m, o);
  }
  std::fclose(f);
  std::remove("sdmc:/switch/mf2_nx/mf2_edge_census.txt");
  std::rename("sdmc:/switch/mf2_nx/mf2_edge_census.tmp",
              "sdmc:/switch/mf2_nx/mf2_edge_census.txt");
  REXLOG_INFO("[edge census] {} sites ran; {} calls on the main thread, {} on the others", ran, main_total,
              other_total);
#else
  (void)main_ctx;
  static const bool on = REXCVAR_GET(mf2_diag_edge_census);
  static bool warned = false;
  if (on && !warned) {
    warned = true;
    REXLOG_WARN("[edge census] mf2_diag_edge_census is set, but this build has no census (app/edge_census_on.txt)");
  }
#endif
}
}  // namespace mf2
