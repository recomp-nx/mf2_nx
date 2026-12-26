// mf2_nx (2026-12-17): three functions of FMOD's mixer thread computing in double precision (mf2_fmod_doubles).
//
// The game's audio is floats, and the recompiled code holds every FP register as a double: after each single-precision
// instruction the result goes to a float and back (double(float(EXPR)): two conversions). The copies here are the same
// recompiled functions without those round trips: a value is a double from its load to its store.
//   sub_8893E450  the "lowpass simple" unit (two one-pole low-passes in a row per channel)
//   sub_88940810  the resonant low-pass unit (two second-order stages per channel)
//   sub_88930660  a connection's mix into its target's buffer (out += in * the level matrix)
// app/generated/release/mf2_fmod_doubles_bodies.inc is made at every build by tools/fp_doubles.py (run by
// tools/post_codegen_switch.py) from the generated code as built, so none of it is in the sources; the tool refuses a
// function where more than the last bits of the stored floats could change (an FP compare of a computed value, a
// conversion to an integer, a callee reading a computed register). The sound is the same: the samples differ in the
// last bits of a float.
//
// Proven against the generated functions in tools/fp_doubles_test (AArch64 under qemu): 300,000 random calls, every
// line of the three functions run; the same general registers, calls, store cards and globals, and every stored
// float within 2.2e-5 of the block's largest differing value. Instructions per 6-channel frame there: 166 -> 118
// (lowpass simple), 658 -> 593 (lowpass), 428 -> 382 (a 6-to-6 mix).
//
// The native loops (mf2_native_fmod_mix.h, mf2_native_fmod_mix): where the mixer thread spends these functions' time
// (the connection's general 6-out 2-in mix, the "lowpass simple" on one and two channels, the resonant low-pass's
// per-channel path) the hook first offers the call to a native loop, which keeps the levels, coefficients and filter
// state in registers for the block; any other shape runs the doubles copy. Instructions a frame in the proof
// (generated / doubles copy / native loop): 157 / 151 / 29 for the 6-out 2-in mix, 41 / 33 / 17 and 65 / 49 / 16 for
// the "lowpass simple" on one and two channels, 648 / 586 / 144 for the resonant low-pass on six channels with one
// left out. The first two store the same bits as the doubles copies; the third's samples differ from them in the last
// bits of a float (its state stays in doubles through the block).
//
// mf2_fmod_doubles off: the game's functions, as before. mf2_native_fmod_mix off: the doubles copies alone. AArch64
// (the Switch) only.
#include "generated/release/mf2_pch.h"  // the generated code's own macros: the bodies are copies of it

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>
#include <cstring>

REXCVAR_DEFINE_BOOL(mf2_fmod_doubles, true, "Game/Enhancements",
                    "Three functions of the game's audio mixer thread (the two low-pass units and the connection "
                    "mix: sub_8893E450, sub_88940810, sub_88930660) compute in double precision between their loads "
                    "and stores, without a conversion to float and back after each operation (the same sound: the "
                    "samples differ in the last bits of a float)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_native_fmod_mix, true, "Game/Enhancements",
                    "With mf2_fmod_doubles: the hot loops of those three functions (the 6-out 2-in connection mix, "
                    "the simple low-pass on one and two channels, the resonant low-pass's per-channel path) as native "
                    "code that keeps levels, coefficients and filter state in registers for the block (the same "
                    "sound: the samples differ in the last bits of a float)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if defined(__aarch64__)
#include "generated/release/mf2_fmod_doubles_bodies.inc"  // made by the build (tools/post_codegen_switch.py)
#include "mf2_native_fmod_mix.h"

REX_EXTERN(__imp__sub_8893E450);
REX_EXTERN(__imp__sub_88940810);
REX_EXTERN(__imp__sub_88930660);

namespace {
// The guest words the copies were made from: mflr r12; bl __savegprlr_N (any); addi r12,r1,-X; bl __savefpr_N (any);
// stwu r1,-FRAME(r1).
bool CodeIs(const uint8_t *base, uint32_t address, uint32_t addi, uint32_t stwu) {
  const uint32_t words[5] = {0x7D8802A6u, 0, addi, 0, stwu};
  for (uint32_t k = 0; k < 5; ++k) {
    uint32_t w;
    std::memcpy(&w, base + address + 4 * k, 4);
    w = __builtin_bswap32(w);
    if (words[k] && w != words[k]) {
      REXLOG_WARN("[fmod doubles] sub_{:08X}: the guest code is not the expected one (word {} {:08X}): not used",
                  address, k, w);
      return false;
    }
  }
  return true;
}

// Decided at the first call of any of the three (the mixer thread makes them all), read without a barrier
// (mf2_once.h's way): 0 the game's functions, 1 the doubles copies, 2 the native loops first. The native loops never
// write FPCR: only where the flush mode is not switched (switch_flush_mode_fixed).
int Use(const uint8_t *base) {
  static std::atomic<int8_t> use{-1};
  int8_t u = use.load(std::memory_order_relaxed);
  if (u < 0) [[unlikely]] {
    u = !(REXCVAR_GET(mf2_fmod_doubles) && CodeIs(base, 0x8893E450u, 0x3981FFC0u, 0x9421FF00u) &&
          CodeIs(base, 0x88940810u, 0x3981FF90u, 0x9421FE60u) && CodeIs(base, 0x88930660u, 0x3981FFA8u, 0x9421FCD0u))
            ? 0
            : (REXCVAR_GET(mf2_native_fmod_mix) && rex::ppc::g_flush_mode_fixed) ? 2 : 1;
    if (use.exchange(u, std::memory_order_relaxed) < 0 && u)
      REXLOG_INFO("[fmod doubles] in use: the mixer's two low-pass units and its connection mix compute in doubles{}",
                  u == 2 ? ", their hot loops as native code" : "");
  }
  return u;
}

// Said once for each function: the first block its native loop took.
void SayNative(std::atomic<bool> &said, const char *what, uint32_t a, uint32_t b) {
  if (!said.load(std::memory_order_relaxed) && !said.exchange(true))
    REXLOG_INFO("[native fmod mix] {}: the native loop took a block ({} channels, {} frames)", what, a, b);
}
}  // namespace

extern "C" REX_FUNC(sub_8893E450) {
  const int u = Use(base);
  if (u == 2) [[likely]] {
    const uint32_t channels = ctx.r7.u32, frames = ctx.r6.u32;
    if (mf2::fmod_mix::LowpassSimple(ctx, base)) {
      static std::atomic<bool> said{false};
      return SayNative(said, "sub_8893E450 (lowpass simple)", channels, frames);
    }
  }
  if (u) [[likely]]
    return fpd_sub_8893E450(ctx, base);
  __imp__sub_8893E450(ctx, base);
}

extern "C" REX_FUNC(sub_88940810) {
  const int u = Use(base);
  if (u == 2) [[likely]] {
    const uint32_t channels = ctx.r7.u32, frames = ctx.r6.u32;
    if (mf2::fmod_mix::LowpassGeneric(ctx, base)) {
      static std::atomic<bool> said{false};
      return SayNative(said, "sub_88940810 (lowpass, a channel at a time)", channels, frames);
    }
  }
  if (u) [[likely]]
    return fpd_sub_88940810(ctx, base);
  __imp__sub_88940810(ctx, base);
}

extern "C" REX_FUNC(sub_88930660) {
  const int u = Use(base);
  if (u == 2) [[likely]] {
    const uint32_t channels = ctx.r7.u32, frames = ctx.r8.u32;
    if (mf2::fmod_mix::ConnectionMix62(ctx, base)) {
      static std::atomic<bool> said{false};
      return SayNative(said, "sub_88930660 (connection mix, 6 out)", channels, frames);
    }
  }
  if (u) [[likely]]
    return fpd_sub_88930660(ctx, base);
  __imp__sub_88930660(ctx, base);
}
#endif
