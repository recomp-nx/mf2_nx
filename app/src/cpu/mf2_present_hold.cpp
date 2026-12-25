// mf2_nx (2026-12-17, mf2_present_no_vblank_hold): the game's present thread without its hold to the vblank.
//
// The game's present thread runs sub_88779C40 in a loop (r3 its object, [obj + 4] the game's device wrapper `dev`).
// One pass, as the game has it:
//   - wait for the event [dev + 16880] and reset it: sub_887794A0 sets it, the callback the Render thread's frame end
//     (sub_8813F3E8) queues before its Swap (D3DDevice_InsertCallback): the GPU has reached the end of that frame;
//   - the time since the last pass ([obj + 16]) as seconds (sub_88134740, sub_882F2498), the device's sub_88D70738;
//   - with the byte [obj + 9] set: straight to the last step;
//   - with the mode word [dev + 16864] 0 (the one this game runs with): wait for the vblank event [dev + 16888]
//     (set at every refresh by sub_88779480, the game's vblank callback), and once more when this pass came less than
//     [0x88834BB0] seconds after the last (the 30 fps cadence); with the mode word not 0: no vblank wait;
//   - wait (spinning) for the fence the Render thread stored at [dev + 16872] after that frame's Swap, hand it to
//     sub_88D71870, clear it;
//   - set the event [dev + 16884]: the Render thread's next frame end waits for it before its Swap;
//   - the time into [obj + 16]; r3 = 1.
// In the menus a frame is drawn in about 1 ms right after the game's vblank, and then waited ~32 ms at
// sub_8813F3E8's wait on [dev + 16884] for the next vblank of the cadence before its Swap (wait trace mt1): input ->
// Swap 32 ms against FNXF XIII-LR's 4 ms. With mf2_present_no_vblank_hold a pass is the game's own path for a mode
// word that is not 0: the same calls in the same order, without the two vblank waits (only this thread waits on
// [dev + 16888]: the vblank callback sets it, sub_88781DE0 closes it). The Render thread's Swap then follows its frame
// as soon as the GPU has finished the one before, and Renut's Swap hook paces it after the frame went to the render
// thread (device.cpp PaceSwap: the frame interval's refreshes), as FNXF XIII-LR does: the frame is presented at once
// and the game's next frame waits instead. Without that pacing (the first build of this, run mh7on) nothing held the
// game but Renut's present queue: it filled (swap -> present 57 ms) and input -> present went from 34 to 85 ms.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <thread>

#include "mf2_once.h"

REXCVAR_DEFINE_BOOL(mf2_present_no_vblank_hold, false, "Game/Enhancements",
                    "Input latency (2026-12-17), the Swap paced as FNXF XIII-LR paces it: the game's present thread "
                    "does not hold each finished frame until the next vblank of its 30 fps cadence before the Render "
                    "thread may Swap it (the game's own path when its vsync mode word is not 0: the same calls "
                    "without the two vblank waits); the frame is presented at once and Renut's Swap hook waits for "
                    "the frame interval's refreshes after it (PaceSwap), so the game's next frame, its controller "
                    "read included, waits there instead")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_88779C40);
REX_EXTERN(sub_88192CC0);  // the game's wait: r3 the handle, r4 the timeout (-1: none)
REX_EXTERN(sub_88D8CC18);  // the event r3 reset
REX_EXTERN(sub_88D8CBD8);  // the event r3 set
REX_EXTERN(sub_88134740);  // the time since the game's start into [r3]; r3 back
REX_EXTERN(sub_882F2498);  // the time at [r3] as seconds (f1)
REX_EXTERN(sub_88D70738);  // the device r3's, its answer into [r4]
REX_EXTERN(sub_88D71870);  // the device r3's, with the Render thread's fence r4

namespace {

inline uint32_t Ld32(const uint8_t *base, uint32_t ea) {
  uint32_t v;
  std::memcpy(&v, base + ea, 4);
  return __builtin_bswap32(v);
}
inline uint64_t Ld64(const uint8_t *base, uint32_t ea) {
  uint64_t v;
  std::memcpy(&v, base + ea, 8);
  return __builtin_bswap64(v);
}
// The Render thread stores the word on its own core: read it as an atomic (the original's ld in a loop).
inline uint64_t Ld64Acquire(const uint8_t *base, uint32_t ea) {
  return __builtin_bswap64(__atomic_load_n(reinterpret_cast<const uint64_t *>(base + ea), __ATOMIC_ACQUIRE));
}
inline void St32(uint8_t *base, uint32_t ea, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + ea, &v, 4);
}
inline void St64(uint8_t *base, uint32_t ea, uint64_t v) {
  v = __builtin_bswap64(v);
  std::memcpy(base + ea, &v, 8);
}

std::atomic<int8_t> g_on_flag{-1};
bool On() { return mf2::OnceFlag(g_on_flag, [] { return REXCVAR_GET(mf2_present_no_vblank_hold); }); }

}  // namespace

extern "C" REX_FUNC(sub_88779C40) {
  if (!On()) {
    __imp__sub_88779C40(ctx, base);
    return;
  }
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true))
    REXLOG_INFO("[present] the game's present thread releases each Swap without waiting for the vblank; Renut's "
                "Swap hook paces the game after it (mf2_present_no_vblank_hold)");

  const uint32_t self = ctx.r3.u32;
  // The original's frame: __savegprlr_28 stores the LR at -8, then 176 bytes with the back chain.
  const uint32_t sp_in = ctx.r1.u32, lr_in = uint32_t(ctx.lr);
  St32(base, sp_in - 8, lr_in);
  const uint32_t sp = sp_in - 176;
  St32(base, sp, sp_in);
  ctx.r1.u32 = sp;
  const auto dev = [&] { return Ld32(base, self + 4); };

  // The GPU has reached the end of the Render thread's last frame.
  ctx.r3.u64 = Ld32(base, dev() + 16880);
  ctx.r4.s64 = -1;
  ctx.lr = 0x88779C64;
  sub_88192CC0(ctx, base);
  ctx.r3.u64 = Ld32(base, dev() + 16880);
  ctx.lr = 0x88779C70;
  sub_88D8CC18(ctx, base);
  // The time since the last pass, as the original computes it (on this path nothing reads it).
  ctx.r3.u64 = sp + 88;
  ctx.lr = 0x88779C78;
  sub_88134740(ctx, base);
  St64(base, sp + 96, Ld64(base, sp + 88) - Ld64(base, self + 16));
  ctx.r3.u64 = sp + 96;
  ctx.lr = 0x88779C90;
  sub_882F2498(ctx, base);
  ctx.r3.u64 = Ld32(base, dev() + 8344);
  ctx.r4.u64 = sp + 80;
  ctx.lr = 0x88779CD8;
  sub_88D70738(ctx, base);
  if (base[self + 9] == 0) {
    // The path of a mode word that is not 0: no vblank wait; the Render thread's fence (stored after its Swap, before
    // the GPU can reach the callback that woke this pass, so there at once).
    uint32_t spins = 0;
    while (Ld64Acquire(base, dev() + 16872) == 0) {
      if (++spins > 64)
        std::this_thread::yield();
    }
    ctx.r3.u64 = Ld32(base, dev() + 8344);
    ctx.r4.u64 = Ld64(base, dev() + 16872);
    ctx.lr = 0x88779DCC;
    sub_88D71870(ctx, base);
    St64(base, dev() + 16872, 0);
  }
  // The Render thread may Swap its next frame.
  ctx.r3.u64 = Ld32(base, dev() + 16884);
  ctx.lr = 0x88779DE0;
  sub_88D8CBD8(ctx, base);
  ctx.r3.u64 = sp + 120;
  ctx.lr = 0x88779DE8;
  sub_88134740(ctx, base);
  St64(base, self + 16, Ld64(base, ctx.r3.u32));

  ctx.r1.u32 = sp_in;
  ctx.r12.u64 = lr_in;  // __restgprlr_N leaves the saved LR in r12
  ctx.lr = lr_in;
  ctx.r3.u64 = 1;
}
