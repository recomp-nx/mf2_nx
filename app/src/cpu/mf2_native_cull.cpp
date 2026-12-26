// mf2_nx (2026-12-14): the game's two box-against-planes tests (VMX128 leaf functions of its render layer) as native
// code. The Carpedia profile (build 174c6d8a): sub_88149A28 2.1 % and sub_88176B80 1.4 % of the game's Render thread,
// which is the CPU side's limit. Recompiled, each call copies 30-odd guest registers in and out of the context and
// stores its running result to the guest stack at every plane.
//
// Both take a box as two vectors A and B passed by value in r3-r6 (stored by the function at r1+16 .. r1+47, the
// caller's parameter area), the planes at r7 (16 bytes each), and r8:
//   centre = ((B + A) x 0.5 & {xyz}) + {0,0,0,1}, extent = (B - centre) & {xyz} (constants at 0x89081820-0x89081860);
//   per plane P: n = dot4(centre, P), r = dot4(extent, |P|).
//   sub_88149A28 (r8 = plane count, signed): returns 1 if n + r >= 0 for every plane, else 0 (its mask's first word;
//     the mask {1,1,1,1} ANDed with each plane's compare, left at r1-16).
//   sub_88176B80 (r8: one plane per bit up to its highest set bit; r9 = an output word): returns the same test for
//     those planes (left at r1-16) and writes to *r9 the mask of planes with r - n > 0 (plane k = bit k; left at r1-32).
// The same operations as the recompiled code in the same lane order (the 4-term dot products through
// rex::ppc::vmx_dot4_ps), so the same bits; the stack words are written as the originals leave them. Only the volatile
// registers the callers never read afterwards are not reproduced. sub_88149A28 stops at the first plane that fails
// (the mask cannot come back). mf2_native_cull off: the recompiled functions.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include "mf2_once.h"  // mf2_nx (2026-12-16)
#include <rex/ppc/vmx_fp.h>

#include <cstdint>
#include <cstring>

REXCVAR_DEFINE_BOOL(mf2_native_cull, true, "Game/Enhancements",
                    "The game's box-against-planes tests (sub_88149A28, sub_88176B80) as native code (same results)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_88149A28);
REX_EXTERN(__imp__sub_88176B80);

namespace {

constexpr uint32_t kConstOnes = 0x89081820;    // {1, 1, 1, 1} (integers)
constexpr uint32_t kConstW1 = 0x89081830;      // {0, 0, 0, 1.0f}
constexpr uint32_t kConstHalf = 0x89081850;    // {0.5f x4}
constexpr uint32_t kConstMaskXyz = 0x89081860; // {~0, ~0, ~0, 0}

// A guest vector as the recompiled code holds it: lane i is the big-endian word 3 - i.
inline simde__m128i LoadVec(const uint8_t *base, uint32_t ea) {
  uint32_t w[4];
  std::memcpy(w, base + (ea & ~0xFu), 16);
  return simde_mm_set_epi32(int(__builtin_bswap32(w[0])), int(__builtin_bswap32(w[1])), int(__builtin_bswap32(w[2])),
                            int(__builtin_bswap32(w[3])));
}
inline void StoreVec(uint8_t *base, uint32_t ea, simde__m128i v) {
  alignas(16) uint32_t l[4];
  simde_mm_store_si128(reinterpret_cast<simde__m128i *>(l), v);
  const uint32_t w[4] = {__builtin_bswap32(l[3]), __builtin_bswap32(l[2]), __builtin_bswap32(l[1]),
                         __builtin_bswap32(l[0])};
  std::memcpy(base + (ea & ~0xFu), w, 16);
}
inline void StoreU64(uint8_t *base, uint32_t ea, uint64_t v) {
  v = __builtin_bswap64(v);
  std::memcpy(base + ea, &v, 8);
}
inline uint32_t Word0(simde__m128i v) {  // the big-endian word 0 (lane 3)
  return uint32_t(simde_mm_extract_epi32(v, 3));
}
inline simde__m128 F(simde__m128i v) { return simde_mm_castsi128_ps(v); }
inline simde__m128i I(simde__m128 v) { return simde_mm_castps_si128(v); }

// The constants checked once against the image (a mismatch: the recompiled functions are used).
bool ConstantsOk(const uint8_t *base) {
  static const bool ok = [base] {
    static const uint32_t expect[5][4] = {{1, 1, 1, 1},
                                          {0, 0, 0, 0x3F800000},
                                          {0x3F800000, 0x3F800000, 0x3F800000, 0},
                                          {0x3F000000, 0x3F000000, 0x3F000000, 0x3F000000},
                                          {0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0}};
    for (uint32_t k = 0; k < 5; ++k)
      for (uint32_t i = 0; i < 4; ++i) {
        uint32_t w;
        std::memcpy(&w, base + kConstOnes + 16 * k + 4 * i, 4);
        if (__builtin_bswap32(w) != expect[k][i]) {
          REXLOG_WARN("[cull] the constants at {:08X} are not the expected ones: mf2_native_cull not used",
                      kConstOnes + 16 * k + 4 * i);
          return false;
        }
      }
    return true;
  }();
  return ok;
}

// mf2_nx (2026-12-16): decided at the first call, kept in a byte read without a barrier (mf2_once.h: the two guarded
// statics were a load-acquire each at every call).
bool On(const uint8_t *base) {
  static std::atomic<int8_t> on{-1};
  return mf2::OnceFlag(on, [base] { return REXCVAR_GET(mf2_native_cull) && ConstantsOk(base); });
}

// The box's centre (w = 1) and extent (w = 0), from the parameters as the functions store and load them.
inline void Box(PPCContext &__restrict ctx, uint8_t *base, simde__m128 &centre, simde__m128 &extent) {
  const uint32_t sp = ctx.r1.u32;
  StoreU64(base, sp + 16, ctx.r3.u64);
  StoreU64(base, sp + 24, ctx.r4.u64);
  StoreU64(base, sp + 32, ctx.r5.u64);
  StoreU64(base, sp + 40, ctx.r6.u64);
  const simde__m128 a = F(LoadVec(base, sp + 16));
  const simde__m128 b = F(LoadVec(base, sp + 32));
  const simde__m128i mask = LoadVec(base, kConstMaskXyz);
  const simde__m128 half = F(LoadVec(base, kConstHalf));
  const simde__m128 w1 = F(LoadVec(base, kConstW1));
  const simde__m128 scaled = simde_mm_mul_ps(simde_mm_add_ps(b, a), half);
  centre = simde_mm_add_ps(F(simde_mm_and_si128(I(scaled), mask)), w1);
  extent = F(simde_mm_and_si128(I(simde_mm_sub_ps(b, centre)), mask));
}

}  // namespace

extern "C" REX_FUNC(sub_88149A28) {
  if (!On(base))
    return __imp__sub_88149A28(ctx, base);
  ctx.fpscr.enableFlushMode();
  simde__m128 centre, extent;
  Box(ctx, base, centre, extent);
  const uint32_t sp = ctx.r1.u32;
  simde__m128i result = LoadVec(base, kConstOnes);
  const simde__m128 zero = simde_mm_setzero_ps();
  const simde__m128i sign = simde_mm_set1_epi32(int(0x80000000u));
  if (ctx.r8.s32 > 0) {
    uint32_t planes = ctx.r7.u32;
    for (uint32_t n = ctx.r8.u32; n; --n, planes += 16) {
      const simde__m128i p = LoadVec(base, planes);
      const simde__m128 abs_p = F(simde_mm_andnot_si128(sign, p));
      const simde__m128 d = simde_mm_add_ps(rex::ppc::vmx_dot4_ps(centre, F(p)), rex::ppc::vmx_dot4_ps(extent, abs_p));
      result = simde_mm_and_si128(I(simde_mm_cmpge_ps(d, zero)), result);
      if (simde_mm_test_all_zeros(result, result))
        break;  // every lane 0: no later plane changes it
    }
  }
  StoreVec(base, sp - 16, result);
  ctx.r3.u64 = Word0(result);
}

extern "C" REX_FUNC(sub_88176B80) {
  if (!On(base))
    return __imp__sub_88176B80(ctx, base);
  ctx.fpscr.enableFlushMode();
  simde__m128 centre, extent;
  Box(ctx, base, centre, extent);
  const uint32_t sp = ctx.r1.u32;
  simde__m128i inside = simde_mm_setzero_si128();
  simde__m128i result = LoadVec(base, kConstOnes);
  simde__m128i bit = result;
  const simde__m128 zero = simde_mm_setzero_ps();
  const simde__m128i sign = simde_mm_set1_epi32(int(0x80000000u));
  uint32_t planes = ctx.r7.u32;
  for (uint32_t rest = ctx.r8.u32; rest; rest >>= 1, planes += 16) {
    const simde__m128i p = LoadVec(base, planes);
    const simde__m128 abs_p = F(simde_mm_andnot_si128(sign, p));
    const simde__m128 n = rex::ppc::vmx_dot4_ps(centre, F(p));
    const simde__m128 r = rex::ppc::vmx_dot4_ps(extent, abs_p);
    const simde__m128i in = I(simde_mm_cmpgt_ps(simde_mm_sub_ps(r, n), zero));
    const simde__m128i not_out = I(simde_mm_cmpge_ps(simde_mm_add_ps(n, r), zero));
    inside = simde_mm_or_si128(simde_mm_and_si128(in, bit), inside);
    result = simde_mm_and_si128(not_out, result);
    bit = simde_mm_add_epi32(bit, bit);
  }
  StoreVec(base, sp - 32, inside);
  StoreVec(base, sp - 16, result);
  const uint32_t out = Word0(inside);
  const uint32_t at = ctx.r9.u32;
  uint32_t be = __builtin_bswap32(out);
  std::memcpy(base + at, &be, 4);
  base[at >> 12] = 0;  // the store's card (generated code's REX_STORE_U32_C)
  ctx.r11.u64 = out;
  ctx.r3.u64 = Word0(result);
}
