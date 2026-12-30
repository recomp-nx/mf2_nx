// mf2_nx (2026-12-29): with the frame rate locked, the game's step of time is never shorter than the frame is shown: the interval / the display's
// refresh rate (1/30 s at interval 2 and 60 Hz).
//
// The game's main loop (sub_88A101F0) takes the time since its last frame from its timer (sub_8855F738: whole milliseconds, held between 5 and 49) and
// makes of it, on its stack, what every part of the frame gets: +112 the step in seconds (ms * 0.001), +116 the step in ms, +120 the milliseconds that
// really went by. The call right after (sub_88558548, the time since the start) is where they are changed; a slow motion's factor comes after it.
#include <rex/hook.h>
#include <rex/logging.h>

#include <cstdint>
#include <cstring>

#include "cpu/mf2_frame_step.h"
#include "renut_engine/display_sync.h"
#include "renut_engine/frame_interval.h"

REX_EXTERN(__imp__sub_88558548);

namespace {

constexpr uint32_t kMainLoopReturn = 0x88A103D8;  // the call's return address in the main loop

uint32_t Load(const uint8_t *base, uint32_t va) {
  uint32_t v;
  std::memcpy(&v, base + va, 4);
  return __builtin_bswap32(v);
}
void Store(uint8_t *base, uint32_t va, uint32_t v) {  // (the stack: no store card)
  v = __builtin_bswap32(v);
  std::memcpy(base + va, &v, 4);
}

}  // namespace

extern "C" REX_FUNC(sub_88558548) {
  if (ctx.lr == kMainLoopReturn) {
    const uint32_t frame = ctx.r1.u32;
    mf2::frame_step::Step step;
    const uint32_t seconds = Load(base, frame + 112);
    std::memcpy(&step.seconds, &seconds, 4);
    step.ms = int32_t(Load(base, frame + 116));
    step.real_ms = int32_t(Load(base, frame + 120));
    const uint32_t refreshes = mf2::frame_interval::RefreshesAFrame();
    const double hz = mf2::frame_step::RefreshHz(mf2::display_sync::RefreshPeriodNs());
    step = mf2::frame_step::AtLeast(step, refreshes, hz);
    static uint32_t told_refreshes = 0;
    static double told_hz = 0;
    if (refreshes != told_refreshes || hz != told_hz) {  // (another interval, a movie, another refresh rate)
      told_refreshes = refreshes, told_hz = hz;
      REXLOG_INFO("[interval] a frame's step is at least {}/{:.0f} s", refreshes, hz);
    }
    uint32_t word;
    std::memcpy(&word, &step.seconds, 4);
    Store(base, frame + 112, word);
    Store(base, frame + 116, uint32_t(step.ms));
    Store(base, frame + 120, uint32_t(step.real_ms));
  }
  __imp__sub_88558548(ctx, base);
}
