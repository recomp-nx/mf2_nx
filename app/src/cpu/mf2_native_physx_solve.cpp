// mf2_nx (2026-12-17): two of the PhysX solver's row loops as native code (mf2_native_physx_solve.h has what they
// compute and how they were proven). The hooks: the native loop, or the game's own function with the flag off, with
// other guest code at the address, or (sub_88F8AD18) for rows that are not on 16 bytes.
//
// mf2_native_physx_solve off: the game's functions, as before. AArch64 (the Switch) only.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>
#include <cstring>

REXCVAR_DEFINE_BOOL(mf2_native_physx_solve, true, "Game/Enhancements",
                    "Two row loops of the PhysX solver (sub_88F89FA8, sub_88F8AD18) as native single-precision vector "
                    "code, as PhysX has them (the same results)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if defined(__aarch64__)
#include "mf2_native_physx_solve.h"

REX_EXTERN(__imp__sub_88F89FA8);
REX_EXTERN(__imp__sub_88F8AD18);

namespace {
bool CodeIs(const uint8_t *base, uint32_t address, const uint32_t (&words)[5]) {
  for (uint32_t k = 0; k < 5; ++k) {
    uint32_t w;
    std::memcpy(&w, base + address + 4 * k, 4);
    w = __builtin_bswap32(w);
    if (words[k] && w != words[k]) {
      REXLOG_WARN("[native physx solve] sub_{:08X}: the guest code is not the expected one (word {} {:08X}): not used",
                  address, k, w);
      return false;
    }
  }
  return true;
}

// Decided at the first call of either, read without a barrier (mf2_once.h's way). The native loops never write
// FPCR: only where the flush mode is not switched (switch_flush_mode_fixed).
bool Use(const uint8_t *base) {
  static std::atomic<int8_t> use{-1};
  int8_t u = use.load(std::memory_order_relaxed);
  if (u < 0) [[unlikely]] {
    // mflr r12; bl __savegprlr_29 (any); lwz r7,8(r3); li r10,44; lwz r9,4(r3)
    static constexpr uint32_t kSolve1D[5] = {0x7D8802A6u, 0, 0x80E30008u, 0x3940002Cu, 0x81230004u};
    // std r30,-16(r1); std r31,-8(r1); lwz r10,4(r3); addi r4,r3,4; dcbt r0,r10
    static constexpr uint32_t kAngular[5] = {0xFBC1FFF0u, 0xFBE1FFF8u, 0x81430004u, 0x38830004u, 0x7C00522Cu};
    u = (REXCVAR_GET(mf2_native_physx_solve) && rex::ppc::g_flush_mode_fixed && CodeIs(base, 0x88F89FA8u, kSolve1D) &&
         CodeIs(base, 0x88F8AD18u, kAngular))
            ? 1
            : 0;
    if (use.exchange(u, std::memory_order_relaxed) < 0 && u)
      REXLOG_INFO("[native physx solve] in use: the solver's two row loops (sub_88F89FA8, sub_88F8AD18) as native code");
  }
  return u != 0;
}
}  // namespace

extern "C" REX_FUNC(sub_88F89FA8) {
  if (Use(base)) [[likely]]
    return mf2::physx_solve::Solve1D(ctx, base);
  __imp__sub_88F89FA8(ctx, base);
}

extern "C" REX_FUNC(sub_88F8AD18) {
  if (Use(base) && mf2::physx_solve::Solve1DAngular(ctx, base)) [[likely]]
    return;
  __imp__sub_88F8AD18(ctx, base);
}
#endif
