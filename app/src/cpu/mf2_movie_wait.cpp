// mf2_nx (2026-12-16, mf2_movie_frame_sleep; the user: in prerendered cutscenes "Core 1 is maxed out", then "fix the
// loop waiting for new frame"): the game's wait for a movie's next frame sleeps instead of spinning.
//
// sub_8905B540 (the game's movie, each frame: BinkDoFrame sub_890608B0, its planes drawn into the game's textures) ends,
// when its frames are paced (byte +264 of its object), with a spin: the game's time in microseconds (sub_882F22B8:
// QueryPerformanceCounter from a start, divided by the frequency's millionth) read again and again until 1,000,000 /
// the movie's frame rate (r30: the Bink handle's +20 / +24) has gone by since the last frame's time (+256), which then
// gets the new time. On the 360 that thread had a core of its own; here the game's "Render thread" (core 1 only) ran at
// 99.7% for a whole movie, half of it in the guest clock and its lock (rex_profile: UpdateGuestClock 2.7 million calls a
// second; seen in a profile, 2026-12-16). The call from that loop (its return address 0x8905B878) sleeps until
// the frame is due, at most 50 ms at a time, and gives the time after it: the loop ends at its first look (or looks
// again and sleeps the rest), the frame's time the same as the spin's to the sleep's accuracy.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

REXCVAR_DEFINE_BOOL(mf2_movie_frame_sleep, true, "Game/Enhancements",
                    "Movies: the game's wait for the next frame sleeps until it is due instead of reading the clock "
                    "in a loop (a whole core at 100% in prerendered cutscenes)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_882F22B8);

namespace {

constexpr uint32_t kSpinReturn = 0x8905B878;  // the spin's call, in sub_8905B540
constexpr uint32_t kLastFrameTime = 256;      // the movie object's last frame time (microseconds, 64-bit)
constexpr uint64_t kMaxSleepUs = 50'000;

uint64_t Load64(const uint8_t *base, uint32_t ea) {
  return __builtin_bswap64(*reinterpret_cast<const uint64_t *>(base + ea));
}

}  // namespace

// The game's time in microseconds.
extern "C" REX_FUNC(sub_882F22B8) {
  static const bool on = REXCVAR_GET(mf2_movie_frame_sleep);
  if (!on || ctx.lr != kSpinReturn) {
    __imp__sub_882F22B8(ctx, base);
    return;
  }
  const uint64_t last = Load64(base, ctx.r31.u32 + kLastFrameTime);
  const uint64_t interval = ctx.r30.u64;  // the movie's frame time
  __imp__sub_882F22B8(ctx, base);
  const uint64_t elapsed = ctx.r3.u64 - last;
  if (elapsed >= interval)
    return;
  const uint64_t sleep_us = std::min(interval - elapsed, kMaxSleepUs);
  std::this_thread::sleep_for(std::chrono::microseconds(sleep_us));
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true))
    REXLOG_INFO("[movie] the wait for the next frame sleeps ({} us of a {} us frame the first time; mf2_movie_frame_sleep)",
                sleep_us, interval);
  __imp__sub_882F22B8(ctx, base);
}
