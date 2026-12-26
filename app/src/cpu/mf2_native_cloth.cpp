// mf2_nx (2026-12-18): the cloth solver's constraint pass as native code (mf2_native_cloth.h has what it computes and
// how it was proven). The hook: the native pass, or the game's own function with the flag off, with other guest code
// at its address or at its arccosine's (which the native pass has inlined), or with another fixed particles' inverse
// mass than 0.
//
// mf2_native_cloth off: the game's function, as before. AArch64 (the Switch) only.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>
#include <cstring>

REXCVAR_DEFINE_BOOL(mf2_native_cloth, true, "Game/Enhancements",
                    "The cloth solver's constraint pass (sub_88F5A3F8, with its arccosine sub_88F5A238) as native "
                    "single-precision vector code, as PhysX has it (the same results)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if defined(__aarch64__)
#include "mf2_native_cloth.h"

REX_EXTERN(__imp__sub_88F5A3F8);

namespace {
template <size_t N>
bool CodeIs(const uint8_t *base, uint32_t address, const uint32_t (&words)[N]) {
  for (uint32_t k = 0; k < N; ++k) {
    const uint32_t w = mf2::cloth::LU(base, address + 4 * k);
    if (words[k] && w != words[k]) {
      REXLOG_WARN("[native cloth] sub_{:08X}: the guest code is not the expected one (word {} {:08X}): not used",
                  address, k, w);
      return false;
    }
  }
  return true;
}

// Decided at the first call, read without a barrier (mf2_once.h's way). The native pass never writes FPCR: only where
// the flush mode is not switched (switch_flush_mode_fixed).
bool Use(const uint8_t *base) {
  static std::atomic<int8_t> use{-1};
  int8_t u = use.load(std::memory_order_relaxed);
  if (u < 0) [[unlikely]] {
    // mflr r12; bl __savegprlr_14 (any); stfd f31,-160(r1); addi r12,r1,-160; bl __savevmx_101 (any);
    // stwu r1,-688(r1); vspltisw128 v127,0; li r10,124; lwz r9,128(r3); mr r14,r3; addi r11,r3,128
    static constexpr uint32_t kPass[11] = {0x7D8802A6u, 0, 0xDBE1FF60u, 0x3981FF60u, 0, 0x9421FD50u,
                                           0x1BE0077Cu, 0x3940007Cu, 0x81230080u, 0x7C6E1B78u, 0x39630080u};
    // vspltisw128 v63,-1; lis r11,-30708; lis r10,-30720; vspltisw128 v62,1; lis r9,-30720
    static constexpr uint32_t kAcos[5] = {0x1BFF0774u, 0x3D60880Cu, 0x3D408800u, 0x1BC10774u, 0x3D208800u};
    const uint32_t fixed_inv_mass = mf2::cloth::LU(base, 0x88000844u);  // lfs f31 (the recompiled code's constant 0)
    if (fixed_inv_mass != 0)
      REXLOG_WARN("[native cloth] the fixed particles' inverse mass at 0x88000844 is {:08X}, not 0: not used",
                  fixed_inv_mass);
    u = (REXCVAR_GET(mf2_native_cloth) && rex::ppc::g_flush_mode_fixed && fixed_inv_mass == 0 &&
         CodeIs(base, 0x88F5A3F8u, kPass) && CodeIs(base, 0x88F5A238u, kAcos))
            ? 1
            : 0;
    if (use.exchange(u, std::memory_order_relaxed) < 0 && u)
      REXLOG_INFO("[native cloth] in use: the cloth solver's constraint pass (sub_88F5A3F8) as native code");
  }
  return u != 0;
}
}  // namespace

extern "C" REX_FUNC(sub_88F5A3F8) {
  if (Use(base)) [[likely]]
    return mf2::cloth::SolveConstraints(ctx, base);
  __imp__sub_88F5A3F8(ctx, base);
}
#endif
