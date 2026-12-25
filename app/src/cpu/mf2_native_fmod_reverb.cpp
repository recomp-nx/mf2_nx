// mf2_nx (2026-12-17): FMOD Ex's SFX reverb as native code (mf2_native_fmod_reverb.h has what it computes and how it
// was proven). The hook: the native form when it takes the call, the game's own function otherwise.
//
// mf2_native_fmod_reverb off: the game's function, as before. AArch64 (the Switch) only.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>
#include <cstring>

REXCVAR_DEFINE_BOOL(mf2_native_fmod_reverb, true, "Game/Enhancements",
                    "FMOD's reverb (sub_88953DA8, the largest single function of the game's audio mixer thread) as "
                    "native code computing in double precision, instead of the recompiled one (the same sound: its "
                    "samples differ in the last bits of a float)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if defined(__aarch64__)
#include "mf2_native_fmod_reverb.h"

REX_EXTERN(__imp__sub_88953DA8);

namespace {
// The guest words the native was written from: mflr r12; bl __savegprlr_14 (any); stfd f29,-176(r1); stfd f30,-168(r1).
bool CodeIs(const uint8_t *base) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0xDBA1FF50u, 0xDBC1FF58u};
  for (uint32_t k = 0; k < 4; ++k) {
    uint32_t w;
    std::memcpy(&w, base + 0x88953DA8u + 4 * k, 4);
    w = __builtin_bswap32(w);
    if (kWords[k] && w != kWords[k]) {
      REXLOG_WARN("[native fmod reverb] sub_88953DA8: the guest code is not the expected one (word {} {:08X}): not used",
                  k, w);
      return false;
    }
  }
  return true;
}
}  // namespace

extern "C" REX_FUNC(sub_88953DA8) {
  // Decided at the first call, read without a barrier (mf2_once.h's way). The native form never writes FPCR: only
  // where the flush mode is not switched (switch_flush_mode_fixed).
  static std::atomic<int8_t> use{-1};
  int8_t u = use.load(std::memory_order_relaxed);
  if (u < 0) [[unlikely]] {
    u = (REXCVAR_GET(mf2_native_fmod_reverb) && rex::ppc::g_flush_mode_fixed && CodeIs(base)) ? 1 : 0;
    use.store(u, std::memory_order_relaxed);
  }
  if (u) {
    const int32_t channels = ctx.r6.s32;
    const uint32_t frames = ctx.r7.u32;
#if defined(MF2_PREFETCH_AHEAD)  // mf2_nx (2026-12-20): the delay lines' prefetches (mf2_native_fmod_reverb.h's Below)
    constexpr bool kPrefetch = true;
#else
    constexpr bool kPrefetch = false;
#endif
    if (mf2::fmod_reverb::Reverb<double>(ctx, base, kPrefetch)) {
      static std::atomic<bool> said{false};
      if (!said.load(std::memory_order_relaxed) && !said.exchange(true))
        REXLOG_INFO("[native fmod reverb] in use: the first block has {} channels, {} frames", channels, frames);
      return;
    }
    static std::atomic<bool> refused{false};
    if (!refused.load(std::memory_order_relaxed) && !refused.exchange(true))
      REXLOG_WARN("[native fmod reverb] a block left to the game's function ({} channels, {} frames): a shape the "
                  "native form does not take (said once)",
                  channels, frames);
  }
  __imp__sub_88953DA8(ctx, base);
}
#endif
