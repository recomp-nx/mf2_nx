// mf2_nx (2026-12-29): the shortest step of game time a frame may have (mf2_frame_step.cpp).
#pragma once

#include <cmath>
#include <cstdint>

namespace mf2::frame_step {

// The refresh rate as the display names it (60, not the 59.94 or 60.03 measured), from the measured period in ns; 60 while it is not known.
inline double RefreshHz(uint64_t period_ns) {
  if (period_ns < 2'000'000ull || period_ns > 100'000'000ull)
    return 60.0;
  return std::round(1e9 / double(period_ns));
}

struct Step {
  float seconds;
  int32_t ms, real_ms;
};

// A frame shown for 'refreshes' refreshes lasts at least that long in the game: the step is never shorter. The game counts whole milliseconds: 30 fps
// is 33, 33, 34 ms to it, so one within the millisecond above the limit is the limit too (else game time would run 0.7 % fast at a steady 30).
// Longer ones are left as they are, nothing is carried over to the next.
inline Step AtLeast(Step s, uint32_t refreshes, double hz) {
  const double least = double(refreshes) / hz;
  const int32_t least_ms = int32_t(least * 1000.0);  // whole, as the game's
  if (s.ms > least_ms + 1)
    return s;
  float seconds = float(least);
  if (double(seconds) < least)
    seconds = std::nextafter(seconds, 1.0f);
  s.seconds = seconds;
  s.ms = least_ms;
  if (s.real_ms < least_ms)
    s.real_ms = least_ms;
  return s;
}

}  // namespace mf2::frame_step
