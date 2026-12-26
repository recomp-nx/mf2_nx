// mf2_nx (2026-12-14, mf2_native_render, the report's C4): natives for the hottest functions of the game's render
// layer (Mafia2_ReleaseDLL), on the game's Render thread.
//
// Each does what the recompiled function does, in the same order: the same guest loads and stores (a store the
// generated code marks a store card for marks it here too, base[ea >> 12] = 0), the same calls with the same argument
// registers and LR, through the same function table (REX_CALL_INDIRECT_FUNC's, the module's constants below). What
// differs: the function's own registers live in C++ locals instead of the context, the register saves of its
// prologue are not made (their values are dead after the return; the LR save and the back chain are, for the guest
// stack walks of the diagnostics), and volatile registers no caller reads are not set (each caller checked: it
// loads before it reads). Before the first use the guest code at each address is compared with the instructions
// the native was written from; a mismatch, or mf2_native_render off, runs the recompiled function.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/once.h>  // mf2_nx (2026-12-20): the settings read once without a guard

#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <cstdlib>

#include <fmt/format.h>

REXCVAR_DEFINE_BOOL(mf2_native_render, true, "Game/Enhancements",
                    "Natives for the hottest functions of the game's render layer (the Render thread): the same loads, "
                    "stores and calls as the recompiled code, their registers kept in locals")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2_nx (2026-12-16): see sub_88174D98 below.
REXCVAR_DEFINE_BOOL(mf2_render_list_prefetch, true, "Game/Enhancements",
                    "With mf2_native_render: the scene's mesh submission loop (sub_88174D98) gets its objects' "
                    "lines asked for before it runs, and the pass's draw loop (sub_88164CC8) its next items', "
                    "so their cache misses overlap (hints: the same data)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2_nx (2026-12-19, the user: "continue working on game to get 30 FPS ... everything is allowed"): see sub_88174D98.
REXCVAR_DEFINE_DOUBLE(mf2_lod_distance_scale, 1.0, "Game/Enhancements",
                      "The distance at which the scene's objects change to their lower details and stop being drawn, "
                      "as a factor: 1 the game's; 1.5 at two thirds of the distance (fewer draws)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// mf2_nx (2026-12-19): see sub_88174D98.
REXCVAR_DEFINE_BOOL(mf2_diag_scene_lists, false, "Game/Diagnostics",
                    "Diagnostic: the scene submission loop's calls (sub_88174D98) of each frame in order, with their "
                    "view and their objects by kind, every 300 frames ([scene lists])")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_scene_skip_calls, 0, "Game/Enhancements",
                     "Test: calls of the scene submission loop (sub_88174D98) left out each frame, as bits (bit k: the "
                     "k-th call of a frame); 0 none")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2_nx (2026-12-20, the user: "Change it to 16"): 16 by default (32 before).
REXCVAR_DEFINE_DOUBLE(mf2_cull_small_pixels, 16.0, "Game/Enhancements",
                      "Scene objects whose bounding box would be smaller than this many pixels across on a 720-line "
                      "screen (a 64-degree vertical field of view assumed) are not drawn at all, in any pass; scaled "
                      "by the area the scene is drawn at against 1280x720 (dynamic resolution: 4 at 640x360); 0 off")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_diag_object_dump, 0, "Game/Diagnostics",
                     "Diagnostic: every this many frames (up to 6 times), 16 objects of the frame's first scene "
                     "submission call with 100 objects or more: their first 256 bytes, their LOD descriptor's and first "
                     "LOD record's words ([object dump] lines); 0 off")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_pass_calls, false, "Game/Diagnostics",
                    "Diagnostic: the pass draw loop's calls (sub_88164CC8) of a frame in order, with their pass, item "
                    "count and the frame's queued draws at their start, every 300 frames ([pass calls])")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
namespace renut::gpu {
uint32_t CommandBufferSwaps();  // guest/command_buffers.cpp
uint32_t DrsDrawnLines();       // render/dynamic_resolution.cpp
uint64_t QueuedDrawCount();     // backend/queued.cpp
}

REX_EXTERN(__imp__sub_88165928);
REX_EXTERN(__imp__sub_88169450);
REX_EXTERN(__imp__sub_88164CC8);
REX_EXTERN(__imp__sub_88163F00);
REX_EXTERN(__imp__sub_88161898);
REX_EXTERN(__imp__sub_8813BAF8);
REX_EXTERN(__imp__sub_88164620);
REX_EXTERN(__imp__sub_88164878);
REX_EXTERN(__imp__sub_88165760);
REX_EXTERN(__imp__sub_88164C30);
REX_EXTERN(__imp__sub_881649B8);
REX_EXTERN(__imp__sub_88166B18);
REX_EXTERN(__imp__sub_881679B0);
REX_EXTERN(__imp__sub_88169FE8);
REX_EXTERN(__imp__sub_88168560);
REX_EXTERN(__imp__sub_88167C60);
REX_EXTERN(__imp__sub_88167CB0);
REX_EXTERN(__imp__sub_88167F88);
REX_EXTERN(__imp__sub_88168240);
REX_EXTERN(__imp__sub_88D94C30);
// mf2_nx (2026-12-15): the five below.
REX_EXTERN(__imp__sub_88164A90);
REX_EXTERN(__imp__sub_88169230);
REX_EXTERN(__imp__sub_88164798);
REX_EXTERN(__imp__sub_88165830);
REX_EXTERN(__imp__sub_88169A00);
REX_EXTERN(__imp__sub_88175E20);
REX_EXTERN(__imp__sub_886E1DA0);
REX_EXTERN(__imp__sub_881676A0);
REX_EXTERN(__imp__sub_88167510);
// mf2_nx (2026-12-15): natives of this file called from the ones above it (their sub_ names: a native or the
// recompiled function, as the generated callers get).
REX_EXTERN(sub_88164878);
REX_EXTERN(sub_88165760);
REX_EXTERN(sub_88164798);
REX_EXTERN(sub_88165830);
REX_EXTERN(sub_88167F88);
REX_EXTERN(sub_88168240);
REX_EXTERN(sub_88169FE8);
// mf2_nx (2026-12-16)
REX_EXTERN(sub_88163F00);
REX_EXTERN(__imp__sub_881614D0);
REX_EXTERN(__imp__sub_88153048);
REX_EXTERN(__imp__sub_88140758);
REX_EXTERN(__imp__sub_88174D98);

namespace {

inline uint32_t Ld32(const uint8_t *base, uint32_t ea) {
  uint32_t v;
  std::memcpy(&v, base + ea, 4);
  return __builtin_bswap32(v);
}
inline uint32_t Ld16(const uint8_t *base, uint32_t ea) {
  uint16_t v;
  std::memcpy(&v, base + ea, 2);
  return __builtin_bswap16(v);
}
inline uint32_t Ld8(const uint8_t *base, uint32_t ea) { return base[ea]; }
inline void St32(uint8_t *base, uint32_t ea, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + ea, &v, 4);
}
inline uint64_t Ld64(const uint8_t *base, uint32_t ea) {
  uint64_t v;
  std::memcpy(&v, base + ea, 8);
  return __builtin_bswap64(v);
}
inline void St64(uint8_t *base, uint32_t ea, uint64_t v) {
  v = __builtin_bswap64(v);
  std::memcpy(base + ea, &v, 8);
}
inline float LdF32(const uint8_t *base, uint32_t ea) {
  const uint32_t u = Ld32(base, ea);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
inline uint32_t Bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
// REX_STORE_U32_CB: the store, the card of the address `back` bytes before (its group's first store).
inline void St32CB(uint8_t *base, uint32_t back, uint32_t ea, uint32_t v) {
  St32(base, ea, v);
  base[(ea - back) >> 12] = 0;
}
inline void St64C(uint8_t *base, uint32_t ea, uint64_t v) {
  St64(base, ea, v);
  base[ea >> 12] = 0;
}
inline void St64CB(uint8_t *base, uint32_t back, uint32_t ea, uint64_t v) {
  St64(base, ea, v);
  base[(ea - back) >> 12] = 0;
}
inline void St8C(uint8_t *base, uint32_t ea, uint32_t v) {
  base[ea] = uint8_t(v);
  base[ea >> 12] = 0;
}
inline void St16(uint8_t *base, uint32_t ea, uint32_t v) {  // mf2_nx (2026-12-16): REX_STORE_U16
  const uint16_t h = __builtin_bswap16(uint16_t(v));
  std::memcpy(base + ea, &h, 2);
}
// REX_STORE_U16_C.
inline void St16C(uint8_t *base, uint32_t ea, uint32_t v) {
  const uint16_t h = __builtin_bswap16(uint16_t(v));
  std::memcpy(base + ea, &h, 2);
  base[ea >> 12] = 0;
}
// REX_STORE_U32_C: the store and its page's store card.
inline void St32C(uint8_t *base, uint32_t ea, uint32_t v) {
  St32(base, ea, v);
  base[ea >> 12] = 0;
}

// REX_CALL_INDIRECT_FUNC with Mafia2_ReleaseDLL's REX_IMAGE_BASE, REX_IMAGE_SIZE, REX_CODE_BASE, REX_CODE_SIZE and
// REX_THUNK_RESERVE_SIZE (generated/release/mf2_pch.h; the function table follows the image).
inline void Call(PPCContext &__restrict ctx, uint8_t *base, uint32_t target) {
  constexpr uint32_t kCodeBase = 0x88130000u;
  constexpr uint64_t kTable = 0x88000000ull + 0x1270000ull;
  PPCFunc *f = nullptr;
  if (target - kCodeBase < 0xF3CA88u + 0x10000u)
    f = *reinterpret_cast<PPCFunc **>(base + kTable + uint64_t(target - kCodeBase) * 2);
  if (!f) [[unlikely]] {
    ctx.last_indirect_target = target;
    f = rex::runtime::ResolveIndirectFunction(target);
  }
  f(ctx, base);
}

// The guest words a native was written from (the bl of a prologue is left out: 0 = any).
bool CodeIs(const uint8_t *base, uint32_t at, const uint32_t (&words)[4], const char *name) {
  for (uint32_t i = 0; i < 4; ++i)
    if (words[i] && Ld32(base, at + 4 * i) != words[i]) {
      REXLOG_WARN("[native render] {}: the guest code is not the expected one (word {} {:08X}): not used", name, i,
                  Ld32(base, at + 4 * i));
      return false;
    }
  return true;
}

// mf2_nx (2026-12-16): a native's go-ahead (its guest words as written from, mf2_native_render on), decided at its
// first call and kept in a byte read without a barrier. Each native had two guarded statics (the check, On()): a
// load-acquire (ldar) and a branch each, at every call; run q1's samples sat on them (sub_88164A90: 121 of 243,
// sub_88169A00: 87 of 318). A race at the first calls only decides twice, the same way.
bool Use(std::atomic<uint8_t> &state, const uint8_t *base, uint32_t at, const uint32_t (&words)[4], const char *name) {
  uint8_t s = state.load(std::memory_order_relaxed);
  if (s == 0) [[unlikely]] {
    s = CodeIs(base, at, words, name) && REXCVAR_GET(mf2_native_render) ? 1 : 2;
    state.store(s, std::memory_order_relaxed);
  }
  return s == 1;
}

// The entry and exit every native here makes: the LR save at -8(r1) (__savegprlr_N's last store), the frame with
// its back chain (size 0: a function without one, its saves in the red zone), and back.
struct Frame {
  PPCContext &ctx;
  uint8_t *base;
  uint32_t sp_in, lr_in;
  Frame(PPCContext &c, uint8_t *b, uint32_t size) : ctx(c), base(b), sp_in(c.r1.u32), lr_in(uint32_t(c.lr)) {
    St32(base, sp_in - 8, lr_in);
    if (size) {
      St32(base, sp_in - size, sp_in);
      ctx.r1.u32 = sp_in - size;
    }
  }
  ~Frame() {
    ctx.r1.u32 = sp_in;
    ctx.r12.u64 = lr_in;  // __restgprlr_N leaves the saved LR in r12
    ctx.lr = lr_in;
  }
};

}  // namespace

// sub_88165928 (r3 the renderer, r4 / r5 the first and last pass, r6 the state block): the sampler states and
// textures of the passes' texture slots. Each slot (16 bytes from pass + 1224, count at pass + 1204, a pass 272
// bytes) names its sampler slot (u16 +0) and either a sampler object (+8 before: [+28], [+32], [+36], [+40] its
// four state words, [+44] its texture, flag 4 of u16 [+10]: a callback first) or a table entry (u16 +2 into the
// table at [[state + 88] + 48], 32 bytes an entry: bytes 18-23 and word 24 the states, its object's virtual +4 gives
// the texture's holder). The states go to the device's virtual +344 (r4 1, r5 the slot, r6 the state, r7 the value)
// for each word that differs from the slot's cache (state + 21968 + 20 a slot), the texture to its virtual +356 when
// it differs from state + 4 * (5476 + slot).
extern "C" REX_FUNC(sub_88165928) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0x9421FF20u, 0x81665B78u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88165928u, kWords, "sub_88165928");
  if (!ok)
    return __imp__sub_88165928(ctx, base);

  const uint32_t self = ctx.r3.u32, first = ctx.r4.u32, last = ctx.r5.u32;
  const uint64_t state64 = ctx.r6.u64;
  const uint32_t state = uint32_t(state64);
  Frame frame(ctx, base, 224);
  const uint32_t r21 = Ld32(base, Ld32(base, state + 23416) + 24);
  if (first > last)
    return;

  // The device's virtual at +off with r4 = 1, r5 = the slot, r6 (and r7 for +344; +356 takes three arguments and
  // the original leaves r7 as it was), from one of the 19 call sites (its LR).
  auto set = [&](uint32_t off, uint32_t slot, uint32_t r6, uint32_t r7, uint32_t lr) {
    const uint32_t device = Ld32(base, self + 132);
    const uint32_t fn = Ld32(base, Ld32(base, device) + off);
    ctx.r3.u64 = device;
    ctx.r4.u64 = 1;
    ctx.r5.u64 = slot;
    ctx.r6.u64 = r6;
    if (off == 344)
      ctx.r7.u64 = r7;
    ctx.ctr.u64 = fn;
    ctx.lr = lr;
    Call(ctx, base, fn);
  };

  uint32_t pass = first * 272 + state + 1224;
  for (uint32_t passes = last - first + 1; passes; --passes, pass += 272) {
    const uint32_t count = Ld32(base, pass - 20);
    if (!count)
      continue;
    uint32_t item = pass;
    for (uint32_t n = count; n; --n, item += 16) {
      const uint32_t obj = Ld32(base, item - 8);
      uint32_t slot, texture;
      if (obj) {
        slot = Ld16(base, item);
        const uint32_t flags = Ld16(base, obj + 10);
        const uint32_t cache = slot * 20 + state + 21968;
        if (flags & 4) {
          const uint32_t cb = Ld32(base, obj + 16);
          const uint32_t fn = Ld32(base, cb + 4);
          ctx.r3.u64 = Ld32(base, cb);
          ctx.r4.u64 = state64 + 22352;
          ctx.ctr.u64 = fn;
          ctx.lr = 0x881659D0;
          Call(ctx, base, fn);
        }
        uint32_t v = Ld32(base, obj + 28);
        texture = Ld32(base, obj + 44);
        if (Ld32(base, cache) != v) {
          set(344, slot, 20, v >> 16, 0x88165A08);
          set(344, slot, 16, Ld8(base, obj + 30), 0x88165A2C);
          set(344, slot, 24, v & 0xFF, 0x88165A50);
          St32C(base, cache, v);
        }
        v = Ld32(base, obj + 32);
        if (Ld32(base, cache + 4) != v) {
          set(344, slot, 0, v >> 16, 0x88165A88);
          set(344, slot, 4, Ld8(base, obj + 34), 0x88165AAC);
          set(344, slot, 8, v & 0xFF, 0x88165AD0);
          St32C(base, cache + 4, v);
        }
        v = Ld32(base, obj + 36);
        if (Ld32(base, cache + 8) != v) {
          set(344, slot, 12, 0, 0x88165B08);
          St32C(base, cache + 8, v);
        }
        v = Ld32(base, obj + 40);
        if (Ld32(base, cache + 12) != v) {
          set(344, slot, 28, v, 0x88165B40);
          St32C(base, cache + 12, v);
        }
      } else {
        const uint32_t index = Ld16(base, item + 2);
        slot = Ld16(base, item);
        const uint32_t off = index << 5;
        const uint32_t holder_arg = Ld32(base, r21 + 136);
        const uint32_t table = Ld32(base, Ld32(base, state + 88) + 48);
        uint32_t holder = 0;
        if (Ld32(base, off + table)) {
          const uint32_t object = Ld32(base, off + table);
          const uint32_t fn = Ld32(base, Ld32(base, object) + 4);
          ctx.r3.u64 = object;
          ctx.r4.u64 = holder_arg;
          ctx.ctr.u64 = fn;
          ctx.lr = 0x88165B90;
          Call(ctx, base, fn);
          holder = ctx.r3.u32;
        }
        const uint32_t entry = off + Ld32(base, Ld32(base, state + 88) + 48);
        const uint32_t cache = slot * 20 + state + 21968;
        uint32_t b0 = Ld8(base, entry + 18), b1 = Ld8(base, entry + 19), b2 = Ld8(base, entry + 20);
        uint32_t packed = (b0 << 16) | (b1 << 8) | b2;
        if (Ld32(base, cache) != packed) {
          set(344, slot, 20, b0, 0x88165C00);
          set(344, slot, 16, b1, 0x88165C24);
          set(344, slot, 24, b2, 0x88165C48);
          St32C(base, cache, packed);
        }
        b0 = Ld8(base, entry + 21), b1 = Ld8(base, entry + 22), b2 = Ld8(base, entry + 23);
        packed = (b0 << 16) | (b1 << 8) | b2;
        if (Ld32(base, cache + 4) != packed) {
          set(344, slot, 0, b0, 0x88165C94);
          set(344, slot, 4, b1, 0x88165CB8);
          set(344, slot, 8, b2, 0x88165CDC);
          St32C(base, cache + 4, packed);
        }
        const uint32_t w = Ld32(base, entry + 24);
        if (Ld32(base, cache + 8) != w) {
          set(344, slot, 12, 0, 0x88165D14);
          St32C(base, cache + 8, w);
        }
        if (Ld32(base, cache + 12)) {
          set(344, slot, 28, 0, 0x88165D48);
          St32C(base, cache + 12, 0);
        }
        texture = holder ? Ld32(base, holder + 16) : Ld32(base, self + 0x171B0u);
      }
      const uint32_t cached = ((slot + 5476) << 2) + state;
      if (texture != Ld32(base, cached)) {
        St32C(base, cached, texture);
        set(356, slot, texture, 0, 0x88165D9C);
      }
    }
  }
}

// sub_88169450 (r3 the renderer, r4 the binding block, r5 the shader's parameters, r6 the material): the texture
// parameters' bindings. A parameter (u16 indices from [[r5 + 8] + 2100] + 2 * first, [r5 + 0] to [r5 + 2] - 1, a
// record of 16 bytes at [[r5 + 8] + 1028] + 16 * index: its type byte, hash [+0], register u16 [+4] and u16 [+6]):
// first, every one that is not a sampler ('S' / 's') and is not in the list at block + 688 (count block + 676,
// 16 bytes an entry) with the same registers has its record {0, -1} at block + 19856 + 8 * register cleared; then the
// lists are emptied (block + 676 and the seven pass counts at block + 1204 + 272 * n); then each parameter is found
// by hash in the renderer's sorted table ([r3 + 23352] + 4204 .. 4208, 12 bytes an entry, lower bound) and added:
// a sampler to its pass's list (the value's [+20]), or, not found, to the list at block + 2032 when the material's
// texture list ([[r6 + 16] + 28], [+16] entries) has the hash (its index, not 255); any other to the list at
// block + 688 (the value, or 0).
extern "C" REX_FUNC(sub_88169450) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0xA3650000u, 0x3B400000u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88169450u, kWords, "sub_88169450");
  if (!ok)
    return __imp__sub_88169450(ctx, base);

  const uint32_t self = ctx.r3.u32, out = ctx.r4.u32, shader = ctx.r5.u32, material = ctx.r6.u32;
  Frame frame(ctx, base, 0);
  const uint32_t first = Ld16(base, shader);
  const uint32_t n = Ld16(base, shader + 2) - first;

  auto is_sampler = [&](uint32_t record) {
    const int8_t type = int8_t(Ld8(base, record));
    return type == 83 || type == 115;
  };
  // An entry (value, hash, two u16) appended to the list at list + 16 with its count at count_at, each field's
  // address from the count read again, as the original does.
  auto append = [&](uint32_t list, uint32_t count_at, uint32_t value, uint32_t hash, uint32_t h0, uint32_t h1) {
    St32C(base, ((Ld32(base, count_at) + 1) << 4) + list, value);
    St32C(base, (Ld32(base, count_at) << 4) + list + 20, hash);
    St16C(base, (Ld32(base, count_at) << 4) + list + 24, h0);
    St16C(base, (Ld32(base, count_at) << 4) + list + 26, h1);
    St32C(base, (Ld32(base, count_at) << 4) + list + 28, 0);
    St32C(base, count_at, Ld32(base, count_at) + 1);
  };

  if (n) {
    const uint32_t info = Ld32(base, shader + 8);
    const uint32_t records = Ld32(base, info + 1028);
    uint32_t at = Ld32(base, info + 2100) + (first << 1);
    for (uint32_t i = n; i; --i, at += 2) {
      const uint32_t record = (Ld16(base, at) << 4) + records;
      if (is_sampler(record))
        continue;
      const uint32_t count = Ld32(base, out + 676);
      bool same = false;
      if (count) {
        const uint32_t hash = Ld32(base, record);
        uint32_t k = 0;
        for (uint32_t e = out + 692;; e += 16) {
          if (Ld32(base, e) == hash)
            break;
          if (++k >= count)
            break;
        }
        if (k < count && int32_t(k) >= 0) {
          const uint32_t entry = ((k + 43) << 4) + out;
          const uint32_t h6 = Ld16(base, record + 6);
          const uint32_t h4 = uint32_t(int32_t(int16_t(Ld16(base, record + 4))));
          same = (((h6 << 2) ^ Ld16(base, entry + 10)) | (Ld16(base, entry + 8) ^ h4)) == 0;
        }
      }
      if (same)
        continue;
      const uint32_t reg = uint32_t(int32_t(int16_t(Ld16(base, record + 4))));
      St32C(base, ((reg + 1332) << 3) + out + 9200, 0);
      St32C(base, (reg << 3) + out + 9200 + 10660, 0xFFFFFFFFu);
    }
  }
  St32C(base, out + 676, 0);
  for (uint32_t j = 1; j <= 7; ++j)
    St32C(base, out + 932 + 272 * j, 0);
  if (!n)
    return;

  const uint32_t info = Ld32(base, shader + 8);
  const uint32_t table = Ld32(base, self + 23352);
  const uint32_t records = Ld32(base, info + 1028);
  uint32_t at = Ld32(base, info + 2100) + (first << 1);
  for (uint32_t i = n; i; --i, at += 2) {
    const uint32_t record = (Ld16(base, at) << 4) + records;
    const bool sampler = is_sampler(record);
    // std::lower_bound over 12-byte entries by their first word (divw, srawi / addze: signed, toward zero).
    uint32_t lo = Ld32(base, table + 4204);
    const uint32_t end = Ld32(base, table + 4208);
    const uint32_t hash = Ld32(base, record);
    for (int32_t len = int32_t(end - lo) / 12; len > 0;) {
      const int32_t half = len / 2;
      const uint32_t mid = uint32_t(half) * 12 + lo;
      if (Ld32(base, mid) >= hash) {
        len = half;
      } else {
        lo = mid + 12;
        len = len - half - 1;
      }
    }
    uint32_t found = lo;
    if (lo != end && hash < Ld32(base, lo))
      found = end;
    uint32_t value = 0;
    if (found != Ld32(base, table + 4208))
      value = Ld32(base, found + 4);
    if (!sampler) {
      const uint32_t h4 = Ld16(base, record + 4);
      const uint32_t h6 = (Ld16(base, record + 6) << 2) & 0xFFFC;
      append(out + 672, out + 676, value, hash, h4, h6);
    } else if (value) {
      const uint32_t pass = Ld32(base, value + 20) * 272 + out;
      append(pass + 1200, pass + 1204, value, hash, Ld16(base, record + 4), 0);
    } else {
      const uint32_t textures = Ld32(base, material + 16);
      if (!textures)
        continue;
      const uint32_t count = Ld32(base, textures + 16);
      if (!count)
        continue;
      const uint32_t list = Ld32(base, textures + 28);
      uint32_t k = 0;
      while (k < count && Ld32(base, list + 4 * k) != hash)
        ++k;
      if (k >= count || k == 255)
        continue;
      append(out + 2016, out + 2020, 0, hash, Ld16(base, record + 4), k);
    }
  }
}

// sub_88164CC8 (r3 the renderer, r4 the pass, r5 the item table, r6 the list, r7 the first, r8 the count): the
// pass's draws. Each item (40 bytes, from the list's index): a technique change (u16 +30 against block + 22304: its
// vertex and pixel shaders through the device's virtuals 392 and 388, its streams through 380 and 384), its material
// (+12 against block + 22312: sub_88163F00 and the material's values kept), the fog / light words at block 3984 and
// 3988 +44, then sub_88164620, sub_88164878, sub_88165760, sub_88164C30, sub_881649B8, the sampler states
// (sub_88165928) and the draw through the device's virtual 408. Its 21 calls are made with every volatile register
// the original writes before each one (a callee may take any of them), as the original computes them; r14-r31 are
// locals, f31 (the original's constant 1/255, saved and restored) is not touched.
namespace {
// mf2_nx (2026-12-19, mf2_diag_pass_calls): the pass draw loop's calls of a frame.
struct PassCall {
  uint32_t pass, items;
  uint64_t draws_at;  // the frame's queued draws when the call started
};
std::vector<PassCall> g_pass_calls, g_pass_calls_last;
uint32_t g_pass_frames = 0;
uint64_t g_pass_frame_draws0 = 0;
void PassCallNote(uint32_t pass, uint32_t items) {
  static std::atomic<int8_t> diag_once_{-1};  // mf2_nx (2026-12-20): rex/once.h, no guard
  const bool diag = rex::OnceFlag(diag_once_, [&] { return bool(REXCVAR_GET(mf2_diag_pass_calls)); });
  if (diag) {
    static uint32_t frame = ~0u;
    const uint32_t swaps = renut::gpu::CommandBufferSwaps();
    const uint64_t draws = renut::gpu::QueuedDrawCount();
    if (swaps != frame) {
      if (frame != ~0u) {
        g_pass_calls_last.swap(g_pass_calls);
        if (++g_pass_frames >= 300) {
          std::string line;
          for (const PassCall &c : g_pass_calls_last)
            line += fmt::format(" {:08X}:{}@{}", c.pass, c.items, c.draws_at);
          REXLOG_INFO("[pass calls] a frame's {} calls (pass:items@draws so far):{}", g_pass_calls_last.size(), line);
          g_pass_frames = 0;
        }
      }
      g_pass_calls.clear();
      frame = swaps;
      g_pass_frame_draws0 = draws;
    }
    g_pass_calls.push_back({pass, items, draws - g_pass_frame_draws0});
  }
}
}  // namespace

extern "C" REX_FUNC(sub_88164CC8) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0xDBE1FF60u, 0x9421FF00u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88164CC8u, kWords, "sub_88164CC8");
  if (!ok)
    return __imp__sub_88164CC8(ctx, base);
  PassCallNote(ctx.r4.u32, ctx.r8.u32);  // mf2_diag_pass_calls

  const uint64_t r27 = ctx.r3.u64, r4in = ctx.r4.u64;
  const uint32_t sp_in = ctx.r1.u32;
  ctx.r12.u64 = ctx.lr;
  St64(base, sp_in - 160, ctx.f31.u64);  // stfd f31,-160(r1)
  Frame frame(ctx, base, 256);
  const uint32_t sp = ctx.r1.u32;
  const uint64_t r31 = Ld32(base, uint32_t(r4in) + 56);
  const uint64_t r26 = Ld32(base, uint32_t(r4in) + 64);
  St32(base, sp + 292, ctx.r5.u32);
  const uint64_t r15 = r31 + 22292;
  St32(base, sp + 300, ctx.r6.u32);
  St32(base, sp + 80, uint32_t(r4in));
  if (ctx.r8.u32 == 0)
    return;
  ctx.r11.s64 = int64_t(int32_t(0x88000000u));
  ctx.r10.s64 = 65536;
  ctx.r9.s64 = 65536;
  const double f31 = double(LdF32(base, 0x88000000u + 2104));  // REX_RO_CFG_F32(0x88000838, 0x3B808081)
  const uint64_t r16 = r31 + 8, r23 = r31 + 22352, r22 = r31 + 3104, r21 = r31 + 22384, r20 = r31 + 9200;
  const uint64_t r19 = r31 + 23412, r18 = r31 + 13568;
  uint64_t r25 = (ctx.r7.u32 << 4) & 0xFFFFFFF0u;
  uint64_t r24 = ctx.r8.u64;
  const uint32_t r17 = 0x10ED0u, r14 = 0x171ACu;
  const uint32_t device_at = uint32_t(r27) + 132;
  auto device_call = [&](uint32_t off, uint32_t lr, int vt_reg, int fn_reg) {
    // r3 the device; the vtable and the function pointer in the registers the original loads them into.
    ctx.r3.u64 = Ld32(base, device_at);
    const uint64_t vt = Ld32(base, ctx.r3.u32);
    const uint64_t fn = Ld32(base, uint32_t(vt) + off);
    (vt_reg == 11 ? ctx.r11 : vt_reg == 9 ? ctx.r9 : ctx.r7).u64 = vt;
    (fn_reg == 10 ? ctx.r10 : fn_reg == 8 ? ctx.r8 : ctx.r11).u64 = fn;
    ctx.ctr.u64 = fn;
    ctx.lr = lr;
    Call(ctx, base, uint32_t(fn));
  };
  static std::atomic<int8_t> list_prefetch_once_{-1};  // mf2_nx (2026-12-20): rex/once.h, no guard
  const bool list_prefetch = rex::OnceFlag(list_prefetch_once_, [&] { return bool(REXCVAR_GET(mf2_render_list_prefetch)); });  // mf2_nx (2026-12-16)
  bool first = true;
  do {
    if (!first)
      ctx.r6.u64 = Ld32(base, sp + 300);
    first = false;
    ctx.r11.u64 = Ld32(base, ctx.r6.u32);
    ctx.r9.u64 = Ld32(base, sp + 292);
    ctx.r8.u64 = r25 + ctx.r11.u64;
    ctx.r7.u64 = Ld32(base, uint32_t(r31) + 22304);
    ctx.r11.u64 = Ld32(base, ctx.r8.u32 + 8);
    ctx.r10.u64 = (ctx.r11.u32 << 2) & 0xFFFFFFFCu;
    ctx.r6.u64 = ctx.r11.u64 + ctx.r10.u64;
    ctx.r11.u64 = (ctx.r6.u32 << 3) & 0xFFFFFFF8u;
    const uint64_t r29 = ctx.r11.u64 + ctx.r9.u64;
    if (list_prefetch) {
      // mf2_nx (2026-12-16, mf2_render_list_prefetch): the next items' memory asked for ahead (run q1's samples here
      // and in sub_88163F00 sat on their first loads of the item, its technique and material records and its node):
      // the item after the next one, and the next one's records and node (its own lines asked for one item earlier).
      // Hints (PRFM: no fault); the entries are the list's (16 bytes, the item's index at +8), items 40 bytes.
      const uint32_t entry = ctx.r8.u32, table = ctx.r9.u32;
      if (uint32_t(r24) > 2) {
        const uint8_t *after = base + (table + Ld32(base, entry + 40) * 40u);
        __builtin_prefetch(after, 0, 3);
        __builtin_prefetch(after + 39, 0, 3);
      }
      if (uint32_t(r24) > 1) {
        const uint32_t next = table + Ld32(base, entry + 24) * 40u;
        const uint8_t *tech = base + (Ld32(base, uint32_t(r26) + 0x10F10u) + Ld16(base, next + 30) * 60u);
        const uint8_t *mat = base + (Ld32(base, uint32_t(r26) + r17) + Ld16(base, next + 24) * 168u);
        const uint8_t *node = base + Ld32(base, next + 12);
        __builtin_prefetch(tech, 0, 3);
        __builtin_prefetch(tech + 59, 0, 3);
        __builtin_prefetch(mat, 0, 3);
        __builtin_prefetch(mat + 0x64, 0, 3);
        __builtin_prefetch(mat + 164, 0, 3);
        __builtin_prefetch(node, 0, 3);
        __builtin_prefetch(node + 0x30, 0, 3);
        __builtin_prefetch(node + 0x62, 0, 3);
        __builtin_prefetch(node + 0xB8, 0, 3);
        // mf2_nx (2026-12-20, CMake MF2_PREFETCH_AHEAD): the prefetch search found the same node lines missing at the
        // recompiled loop's load of the node (88164F14: lines 0 48 98 192), and +0xC0 (192) besides these.
#if defined(MF2_PREFETCH_AHEAD)
        __builtin_prefetch(node + 0xC0, 0, 3);
#endif
      }
    }
    uint64_t r28 = Ld16(base, uint32_t(r29) + 30);
    uint64_t r30 = 0;
    if (uint32_t(r28) != ctx.r7.u32) {
      ctx.r11.s64 = 65536;
      ctx.r9.u64 = Ld32(base, uint32_t(r15) + 52);
      ctx.r10.u64 = r28 * 60;
      ctx.r8.u64 = 0x10F10u;
      ctx.r11.u64 = Ld32(base, uint32_t(r26) + 0x10F10u);
      r30 = ctx.r10.u64 + ctx.r11.u64;
      ctx.r4.u64 = Ld32(base, uint32_t(r30) + 48);
      if (ctx.r9.u32 != ctx.r4.u32) {
        device_call(392, 0x88164DA8, 11, 10);
        ctx.r9.u64 = Ld32(base, uint32_t(r30) + 48);
        St32C(base, uint32_t(r15) + 52, ctx.r9.u32);
      }
      ctx.r4.u64 = Ld32(base, uint32_t(r30) + 40);
      ctx.r11.u64 = Ld32(base, uint32_t(r15) + 56);
      if (ctx.r11.u32 != ctx.r4.u32) {
        if (ctx.r4.u32 != 0)
          device_call(388, 0x88164DDC, 11, 10);
        ctx.r11.u64 = Ld32(base, uint32_t(r30) + 40);
        St32C(base, uint32_t(r15) + 56, ctx.r11.u32);
      }
      ctx.r4.u64 = 0;
      ctx.r7.u64 = Ld32(base, uint32_t(r30) + 24);
      ctx.r5.u64 = Ld32(base, uint32_t(r30) + 0);
      ctx.r6.u64 = Ld32(base, uint32_t(r30) + 8);
      device_call(380, 0x88164E08, 11, 10);
      ctx.r5.u64 = Ld32(base, uint32_t(r30) + 4);
      bool store = true;
      if (ctx.r5.u32 != 0) {
        ctx.r4.u64 = 1;
        ctx.r7.u64 = Ld32(base, uint32_t(r30) + 28);
        ctx.r6.u64 = Ld32(base, uint32_t(r30) + 12);
        device_call(380, 0x88164E34, 11, 10);
        ctx.r5.u64 = 1;
        ctx.r4.u64 = 0;
        ctx.r6.u64 = Ld32(base, uint32_t(r30) + 20);
        device_call(384, 0x88164E54, 9, 8);
        ctx.r6.u64 = 1;
        ctx.r5.u64 = 2;
        ctx.r4.u64 = 1;
        device_call(384, 0x88164E74, 7, 11);
        ctx.r10.u64 = 1;
      } else {
        ctx.r11.u64 = Ld8(base, uint32_t(r31) + 22340);
        if (ctx.r11.u32 == 0) {
          store = false;
        } else {
          ctx.r7.u64 = 0;
          ctx.r6.u64 = 0;
          ctx.r5.u64 = 0;
          ctx.r4.u64 = 1;
          device_call(380, 0x88164EAC, 11, 10);
          ctx.r6.u64 = 1;
          ctx.r5.u64 = 0;
          ctx.r4.u64 = 0;
          device_call(384, 0x88164ECC, 9, 8);
          ctx.r6.u64 = 1;
          ctx.r5.u64 = 0;
          ctx.r4.u64 = 1;
          device_call(384, 0x88164EEC, 7, 11);
          ctx.r10.u64 = 0;
        }
      }
      if (store)
        St8C(base, uint32_t(r31) + 22340, ctx.r10.u32);
      ctx.r11.u64 = Ld32(base, uint32_t(r30) + 16);
      ctx.r10.u64 = Ld32(base, uint32_t(r30) + 8);
      ctx.r9.u64 = Ld32(base, uint32_t(r30) + 44);
      St32(base, uint32_t(r31) + 22304, uint32_t(r28));
      St32(base, uint32_t(r31) + 22308, ctx.r11.u32);
      St32(base, uint32_t(r31) + 22320, ctx.r10.u32);
      St32CB(base, 12, uint32_t(r31) + 22316, ctx.r9.u32);
    }
    ctx.r11.u64 = Ld32(base, uint32_t(r31) + 22312);
    ctx.r3.u64 = Ld32(base, uint32_t(r29) + 12);
    if (ctx.r3.u32 != ctx.r11.u32) {
      ctx.r10.u64 = Ld16(base, uint32_t(r29) + 24);
      ctx.r5.s64 = int64_t(sp) + 80;
      ctx.r11.u64 = Ld32(base, uint32_t(r26) + r17);
      ctx.r4.u64 = r29;
      ctx.r10.u64 = ctx.r10.u64 * 168;
      ctx.r3.u64 = Ld32(base, uint32_t(r31));
      r30 = ctx.r10.u64 + ctx.r11.u64;
      ctx.lr = 0x88164F40;
      sub_88163F00(ctx, base);  // mf2_nx (2026-12-16): the native below
      ctx.r3.u64 = Ld32(base, uint32_t(r29) + 12);
      ctx.f0.f64 = double(LdF32(base, uint32_t(r30) + 164));
      ctx.r9.u64 = Ld8(base, uint32_t(r30));
      St32(base, uint32_t(r31) + 22372, Bits(float(ctx.f0.f64)));
      St32(base, uint32_t(r31) + 22312, ctx.r3.u32);
      St32(base, uint32_t(r31) + 22364, ctx.r3.u32);
      St32CB(base, 56, uint32_t(r31) + 22368, ctx.r9.u32);
    }
    ctx.r11.u64 = Ld32(base, uint32_t(r31) + 104);
    ctx.r10.u64 = ctx.r11.u32 & 1;
    bool called = false;
    if (ctx.r10.u32 != 0) {
      ctx.r11.u64 = Ld8(base, uint32_t(r29) + 32);
      ctx.r10.u64 = ctx.r11.u32 & 0x10;
      if (ctx.r10.u32 != 0) {
        ctx.lr = 0x88164F80;
        __imp__sub_88161898(ctx, base);
        called = true;
      }
    }
    r30 = Ld32(base, uint32_t(r31));
    ctx.r10.u64 = Ld32(base, uint32_t(r30) + 3984);
    if (called && ctx.r3.u32 != 0)
      ctx.r11.u64 = Ld32(base, ctx.r3.u32 + 16);
    else
      ctx.r11.u64 = Ld32(base, uint32_t(r27) + r14);
    St32C(base, ctx.r10.u32 + 44, ctx.r11.u32);
    ctx.r10.s64 = 1;
    ctx.r11.u64 = Ld32(base, uint32_t(r30) + 732);
    ctx.r9.u64 = Ld64(base, uint32_t(r31) + 16);
    ctx.r8.u64 = ctx.r11.u8 & 0x40 ? 0 : (ctx.r10.u64 << (ctx.r11.u8 & 0x7F));
    ctx.r7.u64 = ctx.r8.u64 & ctx.r9.u64;
    if (ctx.r7.u64 != 0) {
      ctx.r10.u64 = Ld16(base, uint32_t(r29) + 24);
      ctx.r11.u64 = Ld32(base, uint32_t(r26) + r17);
      ctx.r10.u64 = ctx.r10.u64 * 168;
      ctx.r11.u64 = ctx.r10.u64 + ctx.r11.u64;
      ctx.r9.u64 = Ld32(base, ctx.r11.u32 + 148);
      ctx.r8.u64 = ctx.r9.u32 & 0x800;
      bool have = false;  // r11 holds an object whose +16 is the value (loc_88165024)
      if (ctx.r8.u32 == 0) {
        ctx.r10.s64 = 65536;
        ctx.r9.u64 = Ld32(base, ctx.r11.u32 + 156);
        ctx.r8.u64 = 0x10F70u;
        ctx.r10.u64 = ctx.r9.u64 * 44;
        ctx.r11.u64 = Ld32(base, uint32_t(r26) + 0x10F70u);
        ctx.r11.u64 = ctx.r10.u64 + ctx.r11.u64;
        ctx.r3.u64 = Ld32(base, ctx.r11.u32 + 36);
        if (ctx.r3.u32 != 0) {
          ctx.lr = 0x8816500C;
          __imp__sub_8813BAF8(ctx, base);
          ctx.r11.u64 = ctx.r3.u64;
          have = ctx.r3.u32 != 0;
        }
      }
      if (!have) {
        ctx.r11.u64 = Ld32(base, uint32_t(r30) + 2040);
        have = ctx.r11.u32 != 0;
      }
      if (have) {
        ctx.r3.u64 = Ld32(base, ctx.r11.u32 + 16);
      } else {
        ctx.r11.s64 = 65536;
        ctx.r10.u64 = 0x171B8u;
        ctx.r3.u64 = Ld32(base, uint32_t(r27) + 0x171B8u);
      }
      ctx.r11.u64 = Ld32(base, ctx.r3.u32);
      r28 = ctx.r3.u64;
      ctx.r10.u64 = Ld32(base, ctx.r11.u32);
      ctx.ctr.u64 = ctx.r10.u64;
      ctx.lr = 0x8816504C;
      Call(ctx, base, ctx.r10.u32);
      if (ctx.r3.s32 != 3) {
        ctx.r11.s64 = 65536;
        ctx.r10.u64 = 0x171BCu;
        r28 = Ld32(base, uint32_t(r27) + 0x171BCu);
      }
      ctx.r11.u64 = Ld32(base, uint32_t(r30) + 3988);
      St32C(base, ctx.r11.u32 + 44, uint32_t(r28));
    }
    ctx.r6.u64 = r16;
    ctx.r5.u64 = r26;
    ctx.r4.u64 = r29;
    ctx.r3.u64 = r30;
    ctx.lr = 0x8816507C;
    __imp__sub_88164620(ctx, base);
    ctx.r10.u64 = Ld8(base, uint32_t(r29) + 35);
    ctx.r8.u64 = r23;
    ctx.r7.u64 = r21;
    ctx.r6.u64 = r20;
    ctx.r5.s64 = 1;
    St64(base, sp + 88, ctx.r10.u64);
    ctx.f0.u64 = Ld64(base, sp + 88);
    ctx.r4.s64 = 0;
    ctx.f13.f64 = double(ctx.f0.s64);
    ctx.f12.f64 = double(float(ctx.f13.f64));
    ctx.r3.u64 = r22;
    ctx.f11.f64 = double(float(ctx.f12.f64 * f31));
    St32C(base, uint32_t(r31) + 22376, Bits(float(ctx.f11.f64)));
    ctx.lr = 0x881650B4;
    sub_88164878(ctx, base);  // mf2_nx (2026-12-15): its native (was __imp__)
    ctx.r8.u64 = r23;
    ctx.r7.u64 = r19;
    ctx.r6.u64 = r18;
    ctx.r5.s64 = 1;
    ctx.r4.s64 = 0;
    ctx.r3.u64 = r22;
    ctx.lr = 0x881650D0;
    sub_88165760(ctx, base);  // mf2_nx (2026-12-15): its native (was __imp__)
    ctx.r4.u64 = r21;
    ctx.r3.u64 = r20;
    ctx.lr = 0x881650DC;
    __imp__sub_88164C30(ctx, base);
    ctx.r4.u64 = r19;
    ctx.r3.u64 = r18;
    ctx.lr = 0x881650E8;
    __imp__sub_881649B8(ctx, base);
    ctx.r6.u64 = r31;
    ctx.r5.s64 = 1;
    ctx.r4.s64 = 0;
    ctx.r3.u64 = r27;
    ctx.lr = 0x881650FC;
    sub_88165928(ctx, base);
    ctx.r3.u64 = Ld32(base, device_at);
    ctx.r11.u64 = Ld32(base, uint32_t(r29) + 16);
    ctx.r5.s64 = 0;
    ctx.r10.u64 = Ld32(base, uint32_t(r31) + 22316);
    ctx.r4.s64 = 4;
    ctx.r8.u64 = Ld32(base, uint32_t(r29) + 20);
    ctx.r7.u64 = ctx.r11.u64 + ctx.r10.u64;
    ctx.r6.u64 = Ld32(base, uint32_t(r31) + 22308);
    ctx.r9.u64 = Ld32(base, ctx.r3.u32);
    ctx.r11.u64 = Ld32(base, ctx.r9.u32 + 408);
    ctx.ctr.u64 = ctx.r11.u64;
    ctx.lr = 0x8816512C;
    Call(ctx, base, ctx.r11.u32);
    --r24;
    r25 += 16;
  } while (uint32_t(r24) != 0);
}

// sub_88166B18 (r3 the renderer, r4 the block, r5 the technique, r6 the pass, r7, r8 a flag; r3 back 0 / 1): a
// draw's technique set-up. A new technique (r5 against block + 22296): sub_881679B0 checks its pass (and its pass + 3
// unless r8, else the device's virtual 328 with r5 0), 0 from either: block + 23514 set, 0 back; then its vertex
// shader (block + 144, sub_88169FE8 and sub_88168560 when it differs), sub_88169450's bindings for its pixel shader
// (block + 672, sub_88168560), block + 22296 kept; and with it the masks at block + 8 cleared, sub_88167C60 for both
// shaders, the seven passes' slots' bits ORed into the masks, block + 22312 cleared. Every draw: sub_88167CB0, the
// fourteen bind words cleared around sub_88167F88 and sub_88168240, the sampler states of the six stages (sub_88165928
// 2, 6) and the optional callback (block + 96, virtual 16). The calls are made with every volatile register the
// original writes before them; r23-r31 are locals.
extern "C" REX_FUNC(sub_88166B18) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0x9421FF60u, 0x81445718u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88166B18u, kWords, "sub_88166B18");
  if (!ok)
    return __imp__sub_88166B18(ctx, base);

  ctx.r12.u64 = ctx.lr;
  Frame frame(ctx, base, 160);
  const uint64_t r30 = ctx.r3.u64, r31 = ctx.r4.u64, r28 = ctx.r5.u64, r23 = ctx.r7.u64, r26in = ctx.r8.u64;
  uint64_t r29 = ctx.r6.u64;
  const uint32_t blk = uint32_t(r31);
  ctx.r10.u64 = Ld32(base, blk + 22296);
  ctx.r11.u64 = 0;
  bool fresh = false;  // r11 at loc_88166CE8
  if (ctx.r5.u32 != ctx.r10.u32) {
    const uint32_t renderer = uint32_t(r30);
    ctx.r11.u64 = Ld32(base, renderer + 24);
    const uint64_t r27 = (ctx.r5.u32 << 4) & 0xFFFFFFF0u;
    ctx.r10.u64 = (ctx.r6.u32 << 1) & 0xFFFFFFFEu;
    ctx.r4.u64 = 0;
    ctx.r9.u64 = Ld32(base, ctx.r11.u32 + 10820);
    ctx.r3.u64 = Ld32(base, ctx.r11.u32 + 10824);
    ctx.r11.u64 = Ld32(base, ctx.r9.u32 + 8);
    ctx.r11.u64 = ctx.r11.u64 + r27;
    ctx.r5.u64 = ctx.r10.u64 + ctx.r11.u64;
    ctx.lr = 0x88166B7C;
    __imp__sub_881679B0(ctx, base);
    ctx.r8.u64 = ctx.r3.u32 & 0xFF;
    bool fail = ctx.r8.u32 == 0;
    if (!fail) {
      ctx.r4.u64 = 1;
      if (int32_t(uint32_t(r26in)) != 0) {
        ctx.r3.u64 = Ld32(base, renderer + 132);
        ctx.r5.u64 = 0;
        ctx.r11.u64 = Ld32(base, ctx.r3.u32);
        ctx.r10.u64 = Ld32(base, ctx.r11.u32 + 328);
        ctx.ctr.u64 = ctx.r10.u64;
        ctx.lr = 0x88166BF0;
        Call(ctx, base, ctx.r10.u32);
      } else {
        ctx.r11.u64 = Ld32(base, renderer + 24);
        ctx.r10.u64 = ((uint32_t(r29) + 3) << 1) & 0xFFFFFFFEu;
        ctx.r9.u64 = Ld32(base, ctx.r11.u32 + 10820);
        ctx.r3.u64 = Ld32(base, ctx.r11.u32 + 10824);
        ctx.r11.u64 = Ld32(base, ctx.r9.u32 + 8);
        ctx.r11.u64 = ctx.r11.u64 + r27;
        ctx.r5.u64 = ctx.r10.u64 + ctx.r11.u64;
        ctx.lr = 0x88166BB8;
        __imp__sub_881679B0(ctx, base);
        ctx.r8.u64 = ctx.r3.u32 & 0xFF;
        fail = ctx.r8.u32 == 0;
      }
    }
    if (fail) {
      ctx.r11.u64 = 1;
      ctx.r3.u64 = 0;
      St8C(base, blk + 23514, 1);
      return;
    }
    // The vertex shader's record (its pass's entry) and the block's at +144.
    ctx.r10.u64 = Ld32(base, renderer + 24);
    ctx.r11.u64 = (uint32_t(r28) << 3) & 0xFFFFFFF8u;
    ctx.r6.u64 = Ld32(base, blk + 144);
    const uint64_t r27b = r31 + 144;
    r29 = ctx.r11.u64 + r29;
    ctx.r5.u64 = (uint32_t(r29) << 1) & 0xFFFFFFFEu;
    ctx.r4.u64 = Ld32(base, ctx.r10.u32 + 10820);
    ctx.r3.u64 = Ld32(base, ctx.r10.u32 + 10824);
    ctx.r11.u64 = Ld32(base, ctx.r4.u32 + 8);
    ctx.r10.u64 = Ld32(base, ctx.r3.u32 + 2160);
    ctx.r9.u64 = Ld32(base, ctx.r3.u32 + 24);
    ctx.r8.u64 = (ctx.r10.u32 << 3) & 0xFFFFFFF8u;
    ctx.r7.u64 = Ld32(base, ctx.r3.u32 + 2112);
    ctx.r11.u64 = Ld16(base, ctx.r11.u32 + ctx.r5.u32);
    ctx.r10.u64 = ctx.r11.u32 << 2;
    ctx.r5.u64 = ctx.r11.u64 + ctx.r10.u64;
    ctx.r11.u64 = (ctx.r5.u32 << 2) & 0xFFFFFFFCu;
    ctx.r4.u64 = ctx.r11.u64 + ctx.r9.u64;
    ctx.r11.u64 = Ld32(base, ctx.r4.u32 + 4);
    ctx.r3.u64 = ctx.r11.u64 + ctx.r8.u64;
    ctx.r11.u64 = Ld32(base, ctx.r3.u32 + 4);
    ctx.r11.u64 = (ctx.r11.u32 << 4) & 0xFFFFFFF0u;
    ctx.r5.u64 = ctx.r11.u64 + ctx.r7.u64;
    const uint64_t r26 = Ld32(base, ctx.r5.u32 + 4);
    if (ctx.r6.u32 != uint32_t(r26)) {
      ctx.r4.u64 = r31;
      ctx.r3.u64 = r30;
      ctx.lr = 0x88166C64;
      sub_88169FE8(ctx, base);  // mf2_nx (2026-12-15): its native (was __imp__)
      St32C(base, uint32_t(r27b), uint32_t(r26));
      ctx.r3.u64 = r27b;
      ctx.lr = 0x88166C70;
      __imp__sub_88168560(ctx, base);
    }
    // The pixel shader's (its pass + 3), sub_88169450's bindings.
    ctx.r11.u64 = Ld32(base, renderer + 24);
    ctx.r10.u64 = r29 + 3;
    ctx.r4.u64 = r31;
    ctx.r6.u64 = Ld32(base, blk + 88);
    ctx.r7.u64 = (ctx.r10.u32 << 1) & 0xFFFFFFFEu;
    ctx.r3.u64 = r30;
    ctx.r5.u64 = Ld32(base, ctx.r11.u32 + 10820);
    ctx.r11.u64 = Ld32(base, ctx.r11.u32 + 10824);
    ctx.r5.u64 = Ld32(base, ctx.r5.u32 + 8);
    ctx.r8.u64 = Ld32(base, ctx.r11.u32 + 24);
    ctx.r9.u64 = Ld32(base, ctx.r11.u32 + 2160);
    ctx.r10.u64 = Ld32(base, ctx.r11.u32 + 2112);
    ctx.r9.u64 = (ctx.r9.u32 << 3) & 0xFFFFFFF8u;
    ctx.r11.u64 = Ld16(base, ctx.r7.u32 + ctx.r5.u32);
    ctx.r7.u64 = ctx.r11.u32 << 2;
    ctx.r7.u64 = ctx.r11.u64 + ctx.r7.u64;
    ctx.r11.u64 = (ctx.r7.u32 << 2) & 0xFFFFFFFCu;
    ctx.r5.u64 = ctx.r11.u64 + ctx.r8.u64;
    ctx.r11.u64 = Ld32(base, ctx.r5.u32 + 4);
    ctx.r11.u64 = ctx.r11.u64 + ctx.r9.u64;
    ctx.r9.u64 = Ld32(base, ctx.r11.u32 + 4);
    ctx.r11.u64 = (ctx.r9.u32 << 4) & 0xFFFFFFF0u;
    ctx.r5.u64 = ctx.r11.u64 + ctx.r10.u64;
    r29 = Ld32(base, ctx.r5.u32 + 4);
    ctx.lr = 0x88166CD4;
    sub_88169450(ctx, base);
    St32C(base, blk + 672, uint32_t(r29));
    ctx.r3.u64 = r31 + 672;
    ctx.lr = 0x88166CE0;
    __imp__sub_88168560(ctx, base);
    ctx.r11.u64 = 1;
    St32C(base, blk + 22296, uint32_t(r28));
    fresh = true;
  }
  if (fresh) {
    St64(base, blk + 8, 0);
    ctx.r5.u64 = r31;
    St64(base, blk + 16, 0);
    ctx.r4.u64 = r31 + 144;
    St64CB(base, 16, blk + 24, 0);
    ctx.r3.u64 = r30;
    St64(base, blk + 32, 0);
    St64(base, blk + 40, 0);
    St64(base, blk + 48, 0);
    St64CB(base, 24, blk + 56, 0);
    ctx.lr = 0x88166D24;
    __imp__sub_88167C60(ctx, base);
    ctx.r5.u64 = r31;
    ctx.r4.u64 = r31 + 672;
    ctx.r3.u64 = r30;
    ctx.lr = 0x88166D34;
    __imp__sub_88167C60(ctx, base);
    // The seven passes' slots: bit [obj + 24] of mask [obj + 20] (block + 8, 8 bytes a mask) set.
    const uint32_t masks = blk + 8;
    uint64_t r3 = ctx.r3.u64, r4 = ctx.r4.u64, r5 = ctx.r5.u64, r6 = ctx.r6.u64, r7 = ctx.r7.u64;
    uint64_t r9 = r31 + 1216, r10 = ctx.r10.u64, r11 = ctx.r11.u64, ctr = ctx.ctr.u64;
    for (uint32_t pass = 7; pass; --pass, r9 += 272) {
      r11 = Ld32(base, uint32_t(r9) - 12);
      if (uint32_t(r11) == 0)
        continue;
      r10 = r9;
      ctr = r11;
      do {
        r11 = Ld32(base, uint32_t(r10));
        if (uint32_t(r11) != 0) {
          r7 = Ld32(base, uint32_t(r11) + 20);
          r6 = Ld32(base, uint32_t(r11) + 24);
          r11 = (uint32_t(r7) << 3) & 0xFFFFFFF8u;
          r5 = uint8_t(r6) & 0x40 ? 0 : (uint64_t(1) << (uint8_t(r6) & 0x7F));
          r4 = Ld64(base, uint32_t(r11) + masks);
          r3 = r5 | r4;
          St64C(base, uint32_t(r11) + masks, r3);
        }
        r10 += 16;
      } while (uint32_t(--ctr) != 0);
    }
    ctx.r3.u64 = r3, ctx.r4.u64 = r4, ctx.r5.u64 = r5, ctx.r6.u64 = r6, ctx.r7.u64 = r7;
    ctx.r8.u64 = 0, ctx.r9.u64 = r9, ctx.r10.u64 = r10, ctx.r11.u64 = r11, ctx.ctr.u64 = ctr;
    St32C(base, blk + 22312, 0);
  }
  ctx.r5.u64 = r31 + 8;
  ctx.r4.u64 = Ld32(base, blk + 92);
  ctx.r3.u64 = Ld32(base, blk);
  ctx.lr = 0x88166DA0;
  __imp__sub_88167CB0(ctx, base);
  St32C(base, blk + 13552, 0);
  // The bind words: [[block + 9144 + 4k] + 0] + 4, then (after sub_88167F88) [[...] + 4] + 4, cleared.
  // The registers the original loads each pair into: (r11, r10), (r9, r8), (r7, r6) in turn, from r11 the first
  // time and from r9 the second.
  auto clear = [&](uint32_t field, uint32_t first) {
    PPCRegister *const pairs[3][2] = {{&ctx.r11, &ctx.r10}, {&ctx.r9, &ctx.r8}, {&ctx.r7, &ctx.r6}};
    for (uint32_t k = 0; k < 7; ++k) {
      PPCRegister *const *pair = pairs[(first + k) % 3];
      pair[0]->u64 = Ld32(base, blk + 9144 + 4 * k);
      pair[1]->u64 = Ld32(base, pair[0]->u32 + field);
      St32C(base, pair[1]->u32 + 4, 0);
    }
  };
  ctx.r5.u64 = r31;
  ctx.r4.u64 = r31 + 144;
  ctx.r3.u64 = r30;
  clear(0, 0);
  ctx.lr = 0x88166E08;
  sub_88167F88(ctx, base);  // mf2_nx (2026-12-15): its native (was __imp__)
  ctx.r5.u64 = r31;
  ctx.r4.u64 = r31 + 672;
  ctx.r3.u64 = r30;
  clear(4, 1);
  ctx.lr = 0x88166E6C;
  sub_88168240(ctx, base);  // mf2_nx (2026-12-15): its native (was __imp__)
  ctx.r6.u64 = r31;
  ctx.r5.u64 = 6;
  ctx.r4.u64 = 2;
  ctx.r3.u64 = r30;
  ctx.lr = 0x88166E80;
  sub_88165928(ctx, base);
  ctx.r7.u64 = Ld8(base, blk + 23489);
  if (ctx.r7.u32 != 0) {
    ctx.r3.u64 = Ld32(base, blk + 96);
    ctx.r11.s64 = -1995964416;
    ctx.r5.u64 = r23;
    ctx.r6.u64 = Ld32(base, blk + 88);
    ctx.r7.s64 = ctx.r11.s64 + 1900;
    ctx.r4.u64 = Ld32(base, blk + 116);
    ctx.r10.u64 = Ld32(base, ctx.r3.u32);
    ctx.r9.u64 = Ld32(base, ctx.r10.u32 + 16);
    ctx.ctr.u64 = ctx.r9.u64;
    ctx.lr = 0x88166EB4;
    Call(ctx, base, ctx.r9.u32);
  }
  ctx.r3.u64 = 1;
}

// sub_88D94C30: the game module's CRT memcpy (r3 the destination, r4 the source, r5 the count; r3 back the
// destination, which it keeps at -8(r1)). 1277 call sites; 2 % of the Render thread in r24. Ranges that do not
// overlap copy the same bytes in any order: the host's memcpy, every page written getting its store card (the
// original's stores are all card-marking ones). Overlapping ranges (its forward 8-byte copies give a defined result
// there) and counts over 64 MB run the original. No other register is changed (the original leaves r0, r4-r8, ctr
// and the condition fields changed: a subset of what a caller may expect from it).
extern "C" REX_FUNC(sub_88D94C30) {
  static constexpr uint32_t kWords[4] = {0xF861FFF8u, 0x5466077Eu, 0x7C00222Cu, 0x28060000u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88D94C30u, kWords, "sub_88D94C30");
  const uint32_t dst = ctx.r3.u32, src = ctx.r4.u32, n = ctx.r5.u32;
  if (!ok || n > (64u << 20) || (n && uint64_t(dst) < uint64_t(src) + n && uint64_t(src) < uint64_t(dst) + n))
    return __imp__sub_88D94C30(ctx, base);
  St64(base, ctx.r1.u32 - 8, ctx.r3.u64);  // std r3,-8(r1)
  if (n) {
    std::memcpy(base + dst, base + src, n);
    for (uint32_t page = dst >> 12, end = (dst + n - 1) >> 12; page <= end; ++page)
      base[page] = 0;
  }
}

// ---- mf2_nx (2026-12-15): five more, for the Render thread alone on core 1 at 98.6 % of it (run lay1). ----

namespace {

// Two guest ranges that share a byte: the originals copy them word by word in order, which defines a result there;
// those calls run the original.
inline bool Overlap(uint32_t a, uint32_t b, uint32_t n) {
  return n && uint64_t(a) < uint64_t(b) + n && uint64_t(b) < uint64_t(a) + n;
}
// The store cards of every 4 KB page of [ea, ea + n) (the originals' stores there are all card-marking ones).
inline void Cards(uint8_t *base, uint32_t ea, uint32_t n) {
  if (!n)
    return;
  for (uint32_t page = ea >> 12, end = (ea + n - 1) >> 12; page <= end; ++page)
    base[page] = 0;
}
// The constant caches' copy (sub_88164798 / sub_88165830): n bytes from src to dst, true when any differed. The
// originals load each word of both, OR the XORs and store the source's word: the same bytes, compared as bytes.
inline bool CopyChanged(uint8_t *base, uint32_t dst, uint32_t src, uint32_t n) {
  const bool changed = std::memcmp(base + dst, base + src, n) != 0;
  if (changed)
    std::memcpy(base + dst, base + src, n);
  Cards(base, dst, n);
  return changed;
}

}  // namespace

// sub_88164A90 (r3 the device, r4 the first constant register, r5 the source, r6 the count of 16-byte constants, r7
// the dirty bits): the game's shader constant upload. Copies r6 vectors from r5 (any alignment: lvlx / lvrx pairs) to
// the device's aligned constants at r3 + 16 * (r4 + 120) (stvx, each store with its card), then ORs r7 into the 64-bit
// mask at r3 (std with its card). The callers (four) set r3 and return after it: no other register is read.
extern "C" REX_FUNC(sub_88164A90) {
  static constexpr uint32_t kWords[4] = {0x39440078u, 0x7CAB2B78u, 0x554A2036u, 0x7CC93378u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88164A90u, kWords, "sub_88164A90");
  const uint32_t dst = ((uint32_t(ctx.r4.u32 + 120u) << 4) + ctx.r3.u32) & ~0xFu, src = ctx.r5.u32;
  const uint64_t bytes = uint64_t(ctx.r6.u32) * 16u;
  if (!ok || bytes > (64u << 20) || Overlap(dst, src, uint32_t(bytes)))
    return __imp__sub_88164A90(ctx, base);
  if (bytes) {
    std::memcpy(base + dst, base + src, bytes);
    Cards(base, dst, uint32_t(bytes));
  }
  St64C(base, ctx.r3.u32, Ld64(base, ctx.r3.u32) | ctx.r7.u64);
}

// sub_88169230 (r3 where the result goes, [r4, r5) a sorted table of 16-byte entries, r6 the key: a u64 and a u32 at
// +8): the lower bound (the first entry not below the key, the u64 compared first, unsigned), stored at r3 (stw with
// its card). Each step halves the count as the original (srawi / addze: n / 2 for n > 0); the u32 is read only when
// the u64s are equal, as there. The callers (four) read r3 (unchanged) and load the rest again.
extern "C" REX_FUNC(sub_88169230) {
  static constexpr uint32_t kWords[4] = {0x7D642850u, 0x7D692671u, 0x40810074u, 0xE8E60000u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88169230u, kWords, "sub_88169230");
  if (!ok)
    return __imp__sub_88169230(ctx, base);
  uint32_t first = ctx.r4.u32;
  int32_t n = int32_t(ctx.r5.u32 - first) >> 4;
  if (n > 0) {
    const uint32_t key_at = ctx.r6.u32;
    const uint64_t key = Ld64(base, key_at);
    do {
      const int32_t half = n >> 1;
      const uint32_t mid = first + (uint32_t(half) << 4);
      const uint64_t v = Ld64(base, mid);
      bool less;
      if (v < key)
        less = true;
      else if (v > key)
        less = false;
      else
        less = Ld32(base, mid + 8) < Ld32(base, key_at + 8);
      if (less) {
        first = mid + 16;
        n = n - half - 1;
      } else {
        n = half;
      }
    } while (n > 0);
  }
  St32C(base, ctx.r3.u32, first);
}

// sub_88164798 (r3 the cache, r4 the first 16-byte register, r5 the source, r6 the byte count): the constant cache's
// copy into r3 + 16 * r4 (8-byte words when r6 is a multiple of 8, else 4-byte ones; none: back at once), and when a
// byte changed and fewer than 32 ranges are noted (count at r3 + 4352), the range [r4, r4 + ceil(r6 / 16)) appended
// at r3 + 4096 + 8 * count and the count raised (each stw with its card). The callers (two, in sub_88164878) load
// again before they read.
extern "C" REX_FUNC(sub_88164798) {
  static constexpr uint32_t kWords[4] = {0x54CB077Eu, 0x2B0B0000u, 0x548B2036u, 0x7D6B1A14u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88164798u, kWords, "sub_88164798");
  const uint32_t cache = ctx.r3.u32, first = ctx.r4.u32, src = ctx.r5.u32, bytes = ctx.r6.u32;
  const uint32_t dst = (first << 4) + cache;
  const uint32_t n = (bytes & 7u) == 0 ? (bytes >> 3) * 8u : (bytes >> 2) * 4u;
  if (!ok || n > (64u << 20) || Overlap(dst, src, n))
    return __imp__sub_88164798(ctx, base);
  if (!n || !CopyChanged(base, dst, src, n))
    return;
  const uint32_t count = Ld32(base, cache + 4352);
  if (count >= 32)
    return;
  St32C(base, ((count + 512u) << 3) + cache, first);
  St32C(base, (count << 3) + cache + 4100, first + (bytes >> 4) + ((bytes & 15u) != 0));
  St32C(base, cache + 4352, Ld32(base, cache + 4352) + 1);
}

// sub_88165830 (as sub_88164798): the other constant cache. When a byte changed, the bits of the 8-register groups
// [r4 / 8, (r4 + ceil(r6 / 16) - 1) / 8] are set in the mask words at r3 + 4096 (bit 31 - g % 32 of word g / 32; each
// stwx with its card). Its caller (sub_88165760) loads again before it reads.
extern "C" REX_FUNC(sub_88165830) {
  static constexpr uint32_t kWords[4] = {0x54CB077Eu, 0x2B0B0000u, 0x548B2036u, 0x7D6B1A14u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88165830u, kWords, "sub_88165830");
  const uint32_t cache = ctx.r3.u32, first = ctx.r4.u32, src = ctx.r5.u32, bytes = ctx.r6.u32;
  const uint32_t dst = (first << 4) + cache;
  const uint32_t n = (bytes & 7u) == 0 ? (bytes >> 3) * 8u : (bytes >> 2) * 4u;
  if (!ok || n > (64u << 20) || Overlap(dst, src, n))
    return __imp__sub_88165830(ctx, base);
  if (!n || !CopyChanged(base, dst, src, n))
    return;
  const uint32_t g0 = first >> 3;
  const uint32_t g1 = (first + (bytes >> 4) + ((bytes & 15u) != 0) - 1u) >> 3;
  if (g0 > g1)
    return;
  for (uint32_t g = g0;; ++g) {
    const uint32_t at = (((g >> 5) + 1024u) << 2) + cache;
    St32C(base, at, Ld32(base, at) | (0x80000000u >> (g & 31u)));
    if (g == g1)
      break;
  }
}

// sub_88169A00 (r3 the state, r4 a state's byte offset, r5 its value; reached through a virtual table only): the
// cached setter. The cache word at r3 + 4 * (r4 + 2158) unchanged: back with r3 = r5. Else stored (stwx with its
// card) and the device's virtual at [[r3 + 8344] + r4 + 64] called with r3 = [r3 + 8344], r4 = r5 (r10 / r11 / ctr /
// r12 as the original sets them, LR 0x88169A5C), then back with r3 = the old word. Its frame (96) with the back chain
// and the LR save, as the original; r31's save is left out (kept in a local; the original restores it unchanged).
extern "C" REX_FUNC(sub_88169A00) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0x9181FFF8u, 0xFBE1FFF0u, 0x9421FFA0u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88169A00u, kWords, "sub_88169A00");
  if (!ok)
    return __imp__sub_88169A00(ctx, base);
  const uint32_t lr_in = uint32_t(ctx.lr);
  const uint32_t state = ctx.r3.u32, offset = ctx.r4.u32, value = ctx.r5.u32;
  const uint32_t at = (uint32_t(offset + 2158u) << 2) + state;
  const uint32_t old = Ld32(base, at);
  if (old == value) {
    St32(base, ctx.r1.u32 - 8, lr_in);  // stw r12,-8(r1)
    ctx.r12.u64 = lr_in;
    ctx.r3.u64 = value;
    return;
  }
  {
    Frame frame(ctx, base, 96);
    St32C(base, at, value);
    const uint32_t device = Ld32(base, state + 8344);
    const uint32_t entry = device + offset;
    const uint32_t target = Ld32(base, entry + 64);
    ctx.r3.u64 = device;
    ctx.r4.u64 = value;
    ctx.r10.u64 = target;
    ctx.r11.u64 = entry;
    ctx.r12.u64 = lr_in;
    ctx.ctr.u64 = target;
    ctx.lr = 0x88169A5Cu;
    Call(ctx, base, target);
  }
  ctx.r3.u64 = old;
}

// sub_88164878 (r3 the renderer, [r4, r5] a range of its entries at r3 + 4 * (1510 + i), r6 the vertex constant
// cache, r7 a table (its word 0 the device, word n + 1 the value bound at register n), r8 the callbacks' argument):
// for each entry, the records of the list at [[entry] + 0] (16 bytes each from [list]: +0 the first register, +4 the
// source or the object, +8 the byte count, +12 the flags; the count at list + 4, read again after each record):
//   flags & 1: the object's value [[[obj + 4]] + 0], when not 0, to the device's virtual +332 (r4 0, r5 the register,
//              r6 the value, r7 the u16 at obj + 8 / 16), then stored at r7 + 4 * (register + 1) (stwx with its card);
//   flags & 4: the object's callback ([[obj + 16] + 4], r3 [[obj + 16]], r4 r8), then the cache copy (sub_88164798)
//              from [obj + 4];
//   else:      the cache copy from the record's source.
// Before each call the registers the original sets (r3-r7 / r9-r11 / ctr / LR); its frame (176) with the back chain
// and the LR save; r22-r31 in locals (the original's saves and restores leave the caller's values).
extern "C" REX_FUNC(sub_88164878) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0x9421FF50u, 0x7CDB3378u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88164878u, kWords, "sub_88164878");
  if (!ok)
    return __imp__sub_88164878(ctx, base);
  const uint32_t renderer = ctx.r3.u32, lo = ctx.r4.u32, hi = ctx.r5.u32;
  const uint32_t cache = ctx.r6.u32, table = ctx.r7.u32, arg = ctx.r8.u32;
  Frame frame(ctx, base, 176);
  if (lo > hi)
    return;
  uint32_t entry = ((lo + 1510u) << 2) + renderer;
  uint32_t left = hi - lo + 1u;
  do {
    const uint32_t list = Ld32(base, Ld32(base, entry));
    for (uint32_t i = 0, off = 0; i < Ld32(base, list + 4); ++i, off += 16) {
      const uint32_t rec = Ld32(base, list) + off;
      const uint32_t flags = Ld32(base, rec + 12);
      if (flags & 1u) {
        const uint32_t obj = Ld32(base, rec + 4);
        const uint32_t value = Ld32(base, Ld32(base, obj + 4));
        if (!value)
          continue;
        const uint32_t device = Ld32(base, table);
        const uint32_t first = Ld32(base, rec + 0);
        const uint32_t count = Ld16(base, obj + 8);
        const uint32_t vtable = Ld32(base, device);
        const uint32_t target = Ld32(base, vtable + 332);
        ctx.r3.u64 = device;
        ctx.r4.u64 = 0;
        ctx.r5.u64 = first;
        ctx.r6.u64 = value;
        ctx.r7.u64 = count >> 4;
        ctx.r9.u64 = target;
        ctx.r10.u64 = vtable;
        ctx.r11.u64 = count;
        ctx.ctr.u64 = target;
        ctx.lr = 0x88164980u;
        Call(ctx, base, target);
        St32C(base, ((first + 1u) << 2) + table, value);
      } else if (flags & 4u) {
        const uint32_t obj = Ld32(base, rec + 4);
        const uint32_t holder = Ld32(base, obj + 16);
        const uint32_t fn = Ld32(base, holder + 4);
        ctx.r3.u64 = Ld32(base, holder);
        ctx.r4.u64 = arg;
        ctx.r9.u64 = 0;
        ctx.r10.u64 = fn;
        ctx.r11.u64 = holder;
        ctx.ctr.u64 = fn;
        ctx.lr = 0x88164908u;
        Call(ctx, base, fn);
        const uint32_t again = Ld32(base, list) + off;
        ctx.r3.u64 = cache;
        ctx.r5.u64 = Ld32(base, obj + 4);
        ctx.r11.u64 = again;
        ctx.r6.u64 = Ld32(base, again + 8);
        ctx.r4.u64 = Ld32(base, again + 0);
        ctx.lr = 0x88164924u;
        sub_88164798(ctx, base);
      } else {
        ctx.r3.u64 = cache;
        ctx.r6.u64 = Ld32(base, rec + 8);
        ctx.r5.u64 = Ld32(base, rec + 4);
        ctx.r4.u64 = Ld32(base, rec + 0);
        ctx.r9.u64 = 0;
        ctx.r10.u64 = 0;
        ctx.r11.u64 = rec;
        ctx.lr = 0x8816493Cu;
        sub_88164798(ctx, base);
      }
    }
    entry += 4;
  } while (--left != 0);
}

// sub_88165760 (as sub_88164878, for the pixel constants: r6 the cache, r8 the callbacks' argument; r7 unused): the
// records of the list at [[entry] + 4]; flags & 4: the object's callback, then the copy from [obj + 4]; else from the
// record's source; the copy is sub_88165830. Its frame (160).
extern "C" REX_FUNC(sub_88165760) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0x9421FF60u, 0x7CDD3378u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88165760u, kWords, "sub_88165760");
  if (!ok)
    return __imp__sub_88165760(ctx, base);
  const uint32_t renderer = ctx.r3.u32, lo = ctx.r4.u32, hi = ctx.r5.u32;
  const uint32_t cache = ctx.r6.u32, arg = ctx.r8.u32;
  Frame frame(ctx, base, 160);
  if (lo > hi)
    return;
  uint32_t entry = ((lo + 1510u) << 2) + renderer;
  uint32_t left = hi - lo + 1u;
  do {
    const uint32_t list = Ld32(base, Ld32(base, entry) + 4);
    for (uint32_t i = 0, off = 0; i < Ld32(base, list + 4); ++i, off += 16) {
      uint32_t rec = Ld32(base, list) + off;
      const uint32_t flags = Ld32(base, rec + 12);
      if (flags & 4u) {
        const uint32_t obj = Ld32(base, rec + 4);
        const uint32_t holder = Ld32(base, obj + 16);
        const uint32_t fn = Ld32(base, holder + 4);
        ctx.r3.u64 = Ld32(base, holder);
        ctx.r4.u64 = arg;
        ctx.r9.u64 = 4;
        ctx.r10.u64 = fn;
        ctx.r11.u64 = holder;
        ctx.ctr.u64 = fn;
        ctx.lr = 0x881657E8u;
        Call(ctx, base, fn);
        rec = Ld32(base, list) + off;
        ctx.r5.u64 = Ld32(base, obj + 4);
      } else {
        ctx.r5.u64 = Ld32(base, rec + 4);
        ctx.r9.u64 = 0;
        ctx.r10.u64 = flags;
      }
      ctx.r11.u64 = rec;
      ctx.r3.u64 = cache;
      ctx.r6.u64 = Ld32(base, rec + 8);
      ctx.r4.u64 = Ld32(base, rec + 0);
      ctx.lr = 0x88165804u;
      sub_88165830(ctx, base);
    }
    entry += 4;
  } while (--left != 0);
}

namespace {

// sub_88168240 / sub_88167F88 (r4 the pass's texture slots: count at +4, 16 bytes each from +16: +0 the object, +4
// its word, u16 +8 the slot, u16 +10 the count; r5 the state): the bindings of the pixel (cache pairs at
// r5 + 8 * (slot + 2482), lists at field +4) or vertex (2226, field +0) textures. A slot with an object whose word
// and flags ([obj + 12]) equal its cache pair and whose flags' top bit is clear is left; else a record (slot, the
// object or its holder [obj + 4] when u16 [obj + 10] & 5 is 0, min(u16 +10, u16 [obj + 8]), u16 [obj + 10]) goes to
// the list [[r5 + 4 * ([obj + 20] + 2286)] + field] when it has room, and the pair is rewritten (two stw, the card
// of the first). A slot without one: its word looked for in the table [[[r5 + 88] + 16] + 24] (8-byte entries, count
// at +12); found and usable, a record (slot, [[r5 + 88] + 44] + u16 [entry + 6], u16 +10, 0), else (slot,
// 0x890D6318, min(u16 +10, 256), 0), to the list [[r5 + 9156] + field]. Each record's address read again from the
// list before each of its words (as the original). No frame (its saves in the red zone): the LR save only; the two
// red-zone words the original writes for the min are dead after the return and left out.
void TextureBindings(PPCContext &__restrict ctx, uint8_t *base, uint32_t cache_first, uint32_t field) {
  Frame frame(ctx, base, 0);
  const uint32_t slots = ctx.r4.u32, state = ctx.r5.u32;
  const uint32_t count = Ld32(base, slots + 4);
  auto append = [&](uint32_t list, uint32_t w0, uint32_t w1, uint32_t w2, uint32_t w3) {
    if (Ld32(base, list + 4) >= Ld32(base, list + 8))
      return;
    const uint32_t words[4] = {w0, w1, w2, w3};
    for (uint32_t k = 0; k < 4; ++k)
      St32C(base, (Ld32(base, list + 4) << 4) + Ld32(base, list) + 4 * k, words[k]);
    St32C(base, list + 4, Ld32(base, list + 4) + 1);
  };
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t e = slots + 16 + 16 * i;
    const uint32_t obj = Ld32(base, e + 0), word = Ld32(base, e + 4);
    if (obj) {
      const uint32_t slot = Ld16(base, e + 8);
      const uint32_t flags = Ld32(base, obj + 12);
      const uint32_t pair = ((slot + cache_first) << 3) + state;
      if (((word ^ Ld32(base, pair)) | (flags ^ Ld32(base, pair + 4)) | (flags >> 31)) == 0)
        continue;
      const uint32_t a = Ld16(base, e + 10), b = Ld16(base, obj + 8);
      const uint32_t n = a < b ? a : b;
      const uint32_t kind = Ld16(base, obj + 10);
      const uint32_t holder = (kind & 5u) ? obj : Ld32(base, obj + 4);
      const uint32_t list = Ld32(base, Ld32(base, ((Ld32(base, obj + 20) + 2286u) << 2) + state) + field);
      append(list, slot, holder, n, kind);
      St32(base, pair, Ld32(base, e + 4));
      St32(base, pair + 4, Ld32(base, obj + 12));
      base[pair >> 12] = 0;
      continue;
    }
    const uint32_t textures = Ld32(base, state + 88);
    const uint32_t table_holder = Ld32(base, textures + 16);
    const uint32_t entries = Ld32(base, table_holder + 12);
    bool done = false;
    if (entries) {
      const uint32_t table = Ld32(base, table_holder + 24);
      for (uint32_t k = 0; k < entries; ++k) {
        if (Ld32(base, table + 8 * k) != word)
          continue;
        const uint32_t entry = (k << 3) + table;
        const uint32_t pool = Ld32(base, textures + 44);
        if (entry && pool) {
          const uint32_t value = Ld16(base, entry + 6) + pool;
          if (value) {
            const uint32_t list = Ld32(base, Ld32(base, state + 9156) + field);
            append(list, Ld16(base, e + 8), value, Ld16(base, e + 10), 0);
            done = true;
          }
        }
        break;
      }
    }
    if (!done) {
      const uint32_t a = Ld16(base, e + 10);
      const uint32_t list = Ld32(base, Ld32(base, state + 9156) + field);
      append(list, Ld16(base, e + 8), 0x890D6318u, a < 256u ? a : 256u, 0);
    }
  }
}

}  // namespace

extern "C" REX_FUNC(sub_88168240) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0x81640004u, 0x2B0B0000u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88168240u, kWords, "sub_88168240");
  if (!ok)
    return __imp__sub_88168240(ctx, base);
  TextureBindings(ctx, base, 2482u, 4u);
}

extern "C" REX_FUNC(sub_88167F88) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0x81640004u, 0x2B0B0000u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88167F88u, kWords, "sub_88167F88");
  if (!ok)
    return __imp__sub_88167F88(ctx, base);
  TextureBindings(ctx, base, 2226u, 0u);
}

// sub_88169FE8 (r3 the renderer, r4 the block, r5 the pass: u16 +0 / +2 the first and end parameter indices, +8 its
// shader: [+2100] the index list, [+1028] 16-byte parameter entries): the block's list at r4 + 144 (count at +4, 16-byte
// records from r4 + 160: +0 a value, +4 the entry's key, u16 +8 / +10, +12 0) rebuilt for the pass. First, for each
// index, its entry's key looked for in the old list (in order): not there, or its u16s differ (u16 +8 against the
// entry's u16 +4 sign-extended, u16 +10 against its u16 +6 * 4, compared as 32-bit words), the entry's slot s (its u16 +4
// sign-extended) marked: r4 + 9200 + 16 s = 0xDEADBEEF, r4 + 9200 + 8 (s + 1076) = 0, r4 + 17812 + 8 s = -1. Then the
// count 0 (always), and per index a record: the value [found + 4] of the key's lower bound in the renderer's sorted
// 12-byte table ([[r3 + 23352] + 4204], end [+4208], read again for the check) when found and not 0, else 0; the key,
// u16 +4, (u16 +6 * 4) & 0xFFFC, 0. Every store with its card; each record word's address read again from the count (as
// the original). No frame: the LR save only. Its caller (sub_88166B18) loads again before it reads.
extern "C" REX_FUNC(sub_88169FE8) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0xA3450000u, 0x3B200000u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88169FE8u, kWords, "sub_88169FE8");
  if (!ok)
    return __imp__sub_88169FE8(ctx, base);
  Frame frame(ctx, base, 0);
  const uint32_t renderer = ctx.r3.u32, block = ctx.r4.u32, pass = ctx.r5.u32;
  const uint32_t first = Ld16(base, pass + 0), last = Ld16(base, pass + 2);
  const uint32_t n = last - first;  // subf. r27: the generated loops run while ctr.u32 != 0
  const uint32_t list = block + 144;
  if (n) {
    const uint32_t shader = Ld32(base, pass + 8);
    const uint32_t entries = Ld32(base, shader + 1028);
    uint32_t index_at = Ld32(base, shader + 2100) + (first << 1);
    for (uint32_t i = 0; i < n; ++i, index_at += 2) {
      const uint32_t entry = (Ld16(base, index_at) << 4) + entries;
      const uint32_t count = Ld32(base, list + 4);
      bool same = false;
      if (count) {
        const uint32_t key = Ld32(base, entry);
        for (uint32_t k = 0; k < count; ++k) {
          if (Ld32(base, block + 164 + 16 * k) != key)
            continue;
          const uint32_t rec = ((k + 10u) << 4) + block;
          const uint32_t a = Ld16(base, rec + 10) ^ (Ld16(base, entry + 6) << 2);
          const uint32_t b = Ld16(base, rec + 8) ^ uint32_t(int32_t(int16_t(Ld16(base, entry + 4))));
          same = (a | b) == 0;
          break;
        }
      }
      if (same)
        continue;
      const uint32_t slot = uint32_t(int32_t(int16_t(Ld16(base, entry + 4))));
      const uint32_t marks = block + 9200;
      St32C(base, (slot << 4) + marks, 0xDEADBEEFu);
      St32C(base, ((slot + 1076u) << 3) + marks, 0);
      St32C(base, (slot << 3) + marks + 8612, 0xFFFFFFFFu);
    }
  }
  St32C(base, block + 148, 0);
  if (!n)
    return;
  const uint32_t shader = Ld32(base, pass + 8);
  const uint32_t entries = Ld32(base, shader + 1028);
  uint32_t index_at = Ld32(base, shader + 2100) + (first << 1);
  const uint32_t table = Ld32(base, renderer + 23352);
  const uint32_t begin = Ld32(base, table + 4204), end = Ld32(base, table + 4208);
  for (uint32_t i = 0; i < n; ++i, index_at += 2) {
    const uint32_t entry = (Ld16(base, index_at) << 4) + entries;
    const uint32_t key = Ld32(base, entry);
    uint32_t lo = begin;
    int32_t len = int32_t(end - begin) / 12;
    while (len > 0) {
      const int32_t half = len >> 1;
      const uint32_t mid = lo + uint32_t(half) * 12u;
      if (Ld32(base, mid) >= key) {
        len = half;
      } else {
        lo = mid + 12;
        len = len - half - 1;
      }
    }
    const uint32_t hit = (lo != end && !(key < Ld32(base, lo))) ? lo : end;
    uint32_t value = 0;
    if (hit != Ld32(base, table + 4208))
      value = Ld32(base, hit + 4);
    const uint32_t u4 = Ld16(base, entry + 4), u6 = (Ld16(base, entry + 6) << 2) & 0xFFFCu;
    auto rec = [&] { return (Ld32(base, list + 4) << 4) + list; };
    St32C(base, ((Ld32(base, list + 4) + 1u) << 4) + list, value);
    St32C(base, rec() + 20, key);
    St16C(base, rec() + 24, u4);
    St16C(base, rec() + 26, u6);
    St32C(base, rec() + 28, 0);
    St32C(base, list + 4, Ld32(base, list + 4) + 1);
  }
}

// sub_88175E20 (r4 the object, r5 a vector {data, count, capacity} of 16-byte records, r6 the scene, r7 / r8 the
// include / exclude flag masks, r9's low byte the kind): the object's items whose flags ([item + 8]) meet the masks
// (any include bit, when r7 is not 0, and no exclude bit), appended as {u64 key, u32 index, the next 4 bytes of the
// stack}. The kind not 0: items [[r6 + 0x10F00]] from u16 r4 + 140 to u16 + 142, the key as it is; 0: items
// [[r6 + 0x10EF0]] from u16 r4 + 136 to u16 + 138, the key XOR ([r4 + 124] & 0x3FF) << 22. 40 bytes an item. Each record
// is made at 80(r1) as the original makes it (std key, stw index: the word at 92(r1) is whatever the stack holds) and
// copied from there (two std with their cards, the count's stw with its card), the vector's words read again for each;
// a full vector goes to its push (sub_886E1DA0, r3 the vector, r4 the record, LR as the original's). Its frame (160).
extern "C" REX_FUNC(sub_88175E20) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0x9421FF60u, 0x552B063Eu};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88175E20u, kWords, "sub_88175E20");
  if (!ok)
    return __imp__sub_88175E20(ctx, base);
  const uint32_t object = ctx.r4.u32, vec = ctx.r5.u32, scene = ctx.r6.u32;
  const uint32_t include = ctx.r7.u32, exclude = ctx.r8.u32;
  const bool first_kind = (ctx.r9.u32 & 0xFFu) != 0;
  Frame frame(ctx, base, 160);
  const uint32_t sp = ctx.r1.u32;
  uint32_t i, end, items;
  uint64_t xor_key = 0;
  if (first_kind) {
    i = Ld16(base, object + 140);
    end = Ld16(base, object + 142);
    items = Ld32(base, scene + 0x10F00u);
  } else {
    i = Ld16(base, object + 136);
    end = Ld16(base, object + 138);
    xor_key = uint64_t(Ld32(base, object + 124) & 0x3FFu) << 22;
    items = Ld32(base, scene + 0x10EF0u);
  }
  const uint32_t lr = first_kind ? (include ? 0x88175EF0u : 0x88175F88u) : (include ? 0x88176064u : 0x88176100u);
  for (uint32_t item = items + i * 40u; i < end; ++i, item += 40) {
    const uint32_t flags = Ld32(base, item + 8);
    if (include && !(flags & include))
      continue;
    if (flags & exclude)
      continue;
    const uint64_t key = Ld64(base, item) ^ xor_key;
    St32(base, sp + 88, i);
    St64(base, sp + 80, key);
    const uint32_t count = Ld32(base, vec + 4);
    if (count >= Ld32(base, vec + 8)) {
      ctx.r3.u64 = vec;
      ctx.r4.u64 = sp + 80;
      ctx.lr = lr;
      __imp__sub_886E1DA0(ctx, base);
      continue;
    }
    const uint32_t data = Ld32(base, vec);
    const uint32_t at = (count << 4) + data;
    St64C(base, at, Ld64(base, sp + 80));
    St64C(base, at + 8, Ld64(base, sp + 88));
    St32C(base, vec + 4, Ld32(base, vec + 4) + 1);
  }
}

// sub_881676A0 (r3 the state, r4 the kind: 1 or 0, r5 the slot, r6 the texture; reached through a virtual table only):
// the cached texture setter. The cache word (state + 4 * (4166 + slot) for kind 1, 4162 + slot for kind 0) equal to
// the texture: back with r3 = 1. Else stored (stwx with its card); the texture's type from its virtual +0 (r3 the
// texture) when it is not null: 1 or 2 take [tex + 56], 3 [tex + 48], another nothing more; then sub_88167510 (r3
// [state + 8344], r4 the slot (kind 1) or slot + 16 (kind 0), r5 the word or 0 for no texture, r6 2^63 >> (r4 + 32)
// as srd shifts, r8-r11 as the original sets them, LR as each call site's). Back with r3 = 1; another kind: 0. Its
// frame (112) when it calls; the hit only stores the LR at -8(r1) as the prologue does.
extern "C" REX_FUNC(sub_881676A0) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0x9421FF90u, 0x7C7E1B78u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x881676A0u, kWords, "sub_881676A0");
  if (!ok)
    return __imp__sub_881676A0(ctx, base);
  const uint32_t lr_in = uint32_t(ctx.lr);
  const uint32_t state = ctx.r3.u32, kind = ctx.r4.u32, slot = ctx.r5.u32, tex = ctx.r6.u32;
  if (kind > 1) {
    St32(base, ctx.r1.u32 - 8, lr_in);
    ctx.r12.u64 = lr_in;
    ctx.r3.u64 = 0;
    return;
  }
  const bool k1 = kind == 1;
  const uint32_t at = ((slot + (k1 ? 4166u : 4162u)) << 2) + state;
  if (Ld32(base, at) == tex) {
    St32(base, ctx.r1.u32 - 8, lr_in);
    ctx.r12.u64 = lr_in;
    ctx.r3.u64 = 1;
    return;
  }
  {
    Frame frame(ctx, base, 112);
    St32C(base, at, tex);
    uint32_t word = 0;
    uint32_t lr_set = 0x88167868u;  // the shared call for no texture
    bool call = true;
    if (tex) {
      const uint32_t vtable = Ld32(base, tex);
      const uint32_t fn = Ld32(base, vtable);
      ctx.r3.u64 = tex;
      ctx.r11.u64 = vtable;
      ctx.r10.u64 = fn;
      ctx.ctr.u64 = fn;
      ctx.lr = k1 ? 0x88167704u : 0x881677CCu;
      Call(ctx, base, fn);
      const int32_t type = ctx.r3.s32;
      if (type == 1 || type == 2) {
        word = Ld32(base, tex + 56);
        lr_set = k1 ? 0x88167770u : 0x88167838u;
      } else if (type == 3) {
        word = Ld32(base, tex + 48);
        lr_set = k1 ? 0x88167740u : 0x88167808u;
      } else {
        call = false;
      }
    }
    if (call) {
      const uint32_t reg = k1 ? slot : slot + 16u;
      const uint8_t sh = uint8_t(reg + 32u);
      const uint64_t top = uint64_t(1) << 63;
      const uint64_t bits = (sh & 0x40) ? 0 : (top >> (sh & 0x7F));
      if (k1) {
        ctx.r11.u64 = uint64_t(slot) + 32;
        ctx.r10.u64 = 1;
        ctx.r9.u64 = uint32_t(slot + 32u);
        ctx.r8.u64 = top;
      } else {
        ctx.r11.u64 = 1;
        ctx.r10.u64 = uint64_t(reg) + 32;
        ctx.r9.u64 = top;
        ctx.r8.u64 = uint32_t(reg + 32u);
      }
      ctx.r3.u64 = Ld32(base, state + 8344);
      ctx.r4.u64 = reg;
      ctx.r5.u64 = word;
      ctx.r6.u64 = bits;
      ctx.lr = lr_set;
      __imp__sub_88167510(ctx, base);
    }
  }
  ctx.r3.u64 = 1;
}

// mf2_nx (2026-12-16, the user: "focus on ... two big game functions"): sub_88163F00 (r3 the renderer's constant
// block, r4 the draw item, r5 the material's holder), called by sub_88164CC8 at a material change: the object's
// constants (2.3 % of the Render thread's own samples in run ch1). Its node ([item + 12]) kind (byte +0x62) 4-7: the
// world matrix (the node's 3 x 4 floats at +0x30, or kind 7 the identity at 0x89080310) into block + 0x98 with the
// camera's offset (block + 0x1058) added to its translations (kind 7: the offset itself), the change counter
// +0x84, the matrix product sub_881614D0 (block + 0x134 = block + 0x830 x block + 0x98) when the shader's mask
// ([[holder] + 0x38] + 0x10, 64 bits) has the bit [block + 0x130], kind 6 the node's record values at +0x1E4 / +0x1D0,
// then the node's virtual +0x34 (4 floats into block + 0x204). Then, by the mask's bits: [block + 0x190]
// sub_88153048 (block + 0x198 from the matrix); [block + 0x22C] the colour (the node's packed +0xB8 as 4 floats /
// 255, its alpha faded by the camera distance over [state + 0x5BBC / 0x5BB4 / 0x5BB8] when [state + 0x5BC8], else
// sub_88140758's conversion when it changed: block + 0x230, the packed one at + 0x240); [block + 0x25C] the height
// fade at + 0x260. The same loads, stores (cards as the generated code marks them) and float operations, each
// rounded to single as fadds / fmuls / fsqrts do (this file has -ffp-contract=off: nothing is fused); the calls with
// the registers their callees read (sub_881614D0 takes r5 too, the matrix). f31 (the original's 0.0, saved and
// restored) is not touched; r25-r31 are locals.
extern "C" REX_FUNC(sub_88163F00) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0xDBE1FFB8u, 0x9421FF40u};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88163F00u, kWords, "sub_88163F00");
  if (!ok)
    return __imp__sub_88163F00(ctx, base);

  const uint32_t self = ctx.r3.u32, item = ctx.r4.u32;
  const uint32_t holder = Ld32(base, ctx.r5.u32);
  Frame frame(ctx, base, 192);
  const uint32_t sp = ctx.r1.u32;
  ctx.fpscr.disableFlushMode();
  const uint32_t state = Ld32(base, holder + 0x38);
  const uint32_t kind = Ld8(base, Ld32(base, item + 12) + 0x62);
  const uint32_t r30 = Ld32(base, holder + 0x40);
  const uint64_t mask = Ld64(base, state + 0x10);
  // sld r9, 1, [block + field]; and r9, r29: the shift's low 7 bits, 64 or more giving 0.
  auto on = [&](uint32_t field) {
    const uint32_t s = Ld32(base, self + field) & 0x7F;
    return (s & 0x40) == 0 && ((mask >> s) & 1) != 0;
  };
  auto bump = [&](uint32_t field) { return (Ld32(base, self + field) + 1) & 0x7FFFFFFFu; };

  if (kind - 4 <= 3) {
    static constexpr uint32_t kProductLr[4] = {0x88163FECu, 0x881640D0u, 0x881641C8u, 0x88164308u};
    static constexpr uint32_t kGetterLr[4] = {0x88164014u, 0x881640F8u, 0x88164238u, 0x88164330u};
    const uint32_t k = kind - 4;
    const uint32_t src = kind == 7 ? 0x89080310u : Ld32(base, item + 12) + 0x30;
    uint64_t m[6];
    for (uint32_t i = 0; i < 6; ++i)
      m[i] = Ld64(base, src + 8 * i);
    for (uint32_t i = 0; i < 6; ++i)
      St64(base, self + 0x98 + 8 * i, m[i]);
    if (kind != 4)
      base[(self + 0x98) >> 12] = 0;  // REX_STORE_U64_CB of the group's first store (kind 4 marks none here)
    if (kind == 7) {
      St32(base, self + 0xA4, Ld32(base, self + 0x1058));
      St32(base, self + 0xB4, Ld32(base, self + 0x105C));
      St32(base, self + 0xC4, Ld32(base, self + 0x1060));
    } else {
      const float ty = LdF32(base, self + 0xB4), tz = LdF32(base, self + 0xC4);
      St32(base, self + 0xA4, Bits(LdF32(base, self + 0x1058) + LdF32(base, self + 0xA4)));
      St32(base, self + 0xB4, Bits(LdF32(base, self + 0x105C) + ty));
      St32(base, self + 0xC4, Bits(LdF32(base, self + 0x1060) + tz));
    }
    St32CB(base, 0, self + 0x84, bump(0x84));
    if (on(0x130)) {
      ctx.r3.u64 = self + 0x134;
      ctx.r4.u64 = self + 0x830;
      ctx.r5.u64 = self + 0x98;
      ctx.lr = kProductLr[k];
      __imp__sub_881614D0(ctx, base);
      St32C(base, self + 0x124, bump(0x124));
    }
    if (kind == 6) {
      const uint32_t rec = Ld16(base, item + 0x18) * 0xA8u + Ld32(base, r30 + 0x10ED0);
      const uint32_t b = Ld8(base, rec + 0x64);
      St32(base, self + 0x1E4, Ld32(base, rec + 4));
      St16(base, self + 0x1D0, ((b * 3) << 4) & 0xFFF0u);
      St32CB(base, 4, self + 0x1D4, bump(0x1D4));
    }
    ctx.r3.u64 = Ld32(base, item + 12);
    ctx.lr = kGetterLr[k];
    Call(ctx, base, Ld32(base, Ld32(base, ctx.r3.u32) + 0x34));
    const uint32_t v = ctx.r3.u32;
    const uint32_t c0 = Ld32(base, v), c1 = Ld32(base, v + 4), c2 = Ld32(base, v + 8), c3 = Ld32(base, v + 12);
    St32(base, self + 0x204, c0);
    St32(base, self + 0x208, c1);
    St32(base, self + 0x20C, c2);
    St32(base, self + 0x210, c3);
    base[(self + 0x204) >> 12] = 0;
    if (kind != 6)
      base[(self + 0x20C) >> 12] = 0;
    St32C(base, self + 0x1F4, bump(0x1F4));
  }

  if (on(0x190)) {
    ctx.r3.u64 = self + 0x198;
    ctx.r4.u64 = self + 0x98;
    ctx.lr = 0x881643ACu;
    __imp__sub_88153048(ctx, base);
  }
  if (on(0x22C)) {
    ctx.fpscr.disableFlushMode();
    const uint32_t node = Ld32(base, item + 12);
    const uint32_t color = Ld32(base, node + 0xB8);
    bool counted = true;
    if (Ld8(base, state + 0x5BC8)) {
      float d;
      if (kind == 7) {
        const float x = LdF32(base, node + 0x3C) + LdF32(base, self + 0x1058);
        const float y = LdF32(base, self + 0x105C) + LdF32(base, node + 0x4C);
        const float z = LdF32(base, self + 0x1060) + LdF32(base, node + 0x5C);
        d = std::sqrt((y * y + x * x) + z * z);
      } else {
        const float y = LdF32(base, self + 0xB4), x = LdF32(base, self + 0xA4), z = LdF32(base, self + 0xC4);
        d = std::sqrt((y * y + x * x) + z * z);
      }
      const float near = d - LdF32(base, state + 0x5BBC);
      const float beyond = __builtin_isgreaterequal(near - 0.0f, 0.0f) ? near : 0.0f;  // fsel
      const float left = 1.0f - beyond * LdF32(base, state + 0x5BB4);
      const float kept = __builtin_isgreaterequal(left - 0.0f, 0.0f) ? left : 0.0f;
      const float fade = kept + LdF32(base, state + 0x5BB8);
      const float alpha = __builtin_isgreaterequal(fade - 1.0f, 0.0f) ? 1.0f : fade;
      const float k255 = std::bit_cast<float>(0x3B808081u);  // the original's 1/255 (0x88000838)
      St32(base, self + 0x240, 0xDEADF00Du);
      St32(base, self + 0x234, Bits(float((color >> 8) & 0xFF) * k255));
      St32(base, self + 0x230, Bits(float((color >> 16) & 0xFF) * k255));
      St32(base, self + 0x238, Bits(float(color & 0xFF) * k255));
      St32CB(base, 12, self + 0x23C, Bits(alpha * (float(color >> 24) * k255)));
    } else if (Ld32(base, self + 0x240) != color) {
      ctx.r3.u64 = sp + 0x60;
      ctx.r4.u64 = color;
      ctx.lr = 0x88164550u;
      __imp__sub_88140758(ctx, base);
      const uint32_t v = ctx.r3.u32;
      St32(base, self + 0x230, Ld32(base, v));
      St32(base, self + 0x234, Ld32(base, v + 4));
      St32(base, self + 0x238, Ld32(base, v + 8));
      St32(base, self + 0x23C, Ld32(base, v + 12));
      St32CB(base, 16, self + 0x240, color);
    } else {
      counted = false;
    }
    if (counted)
      St32C(base, self + 0x220, bump(0x220));
  }
  if (on(0x25C)) {
    ctx.fpscr.disableFlushMode();
    const uint32_t node = Ld32(base, item + 12);
    const float nx = -LdF32(base, self + 0xA74), ny = -LdF32(base, self + 0xA78), nz = -LdF32(base, self + 0xA7C);
    const float lo = LdF32(base, self + 0x6C0), range = LdF32(base, self + 0x6C4) - lo;
    const float h = (ny * LdF32(base, node + 0x44) + nx * LdF32(base, node + 0x34)) + nz * LdF32(base, node + 0x54);
    const float above = __builtin_isgreaterequal(h - 0.0f, 0.0f) ? h : 0.0f;
    St32(base, self + 0x260, Bits(above * range + lo));
    St32CB(base, 0, self + 0x250, bump(0x250));
  }
}

// mf2_nx (2026-12-16, the user: "focus on ... two big game functions"): sub_88174D98 (r5 the scene's object list, r6
// its count): the mesh submission loop (2.6 % of the Render thread's own samples in run ch1). Its samples, by host
// address, sit mostly on its first loads of each object: the kind byte (+0x62: 150 of its 967 samples) and +0xB8 /
// +0x24 (200), then its LOD records and sub-objects: it waits on memory, which a native of its 1,058 instructions
// would not change. Here the objects' lines it reads (+0x24 .. +0xC4) are asked for before it runs (PRFM, a hint: no
// fault, the same data), the first 16 into the L1, the rest into the L2, so their misses overlap instead of coming
// one object at a time. Then the recompiled function, unchanged. mf2_render_list_prefetch off: the function alone.
namespace {
// mf2_nx (2026-12-19, mf2_diag_scene_lists): per call ordinal of a frame, its last view, its objects and their kinds
// (the loop's switch on the byte at +98: kinds 4-8; anything else counted as 'other').
struct SceneCallStats {
  uint32_t view = 0, frames = 0;
  uint64_t objects = 0, kinds[6] = {};
};
SceneCallStats g_scene_calls[16];
uint32_t g_scene_frames = 0, g_scene_max_calls = 0;
void SceneListsNote(uint32_t k, uint32_t view, uint32_t list, uint32_t count, const uint8_t *base) {
  if (k >= 16)
    return;
  SceneCallStats &c = g_scene_calls[k];
  c.view = view;
  ++c.frames;
  c.objects += count;
  const uint32_t n = count < 8192 ? count : 8192;
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t o = Ld32(base, list + 4 * i);
    const uint32_t kind = o ? Ld8(base, o + 98) : 0;
    ++c.kinds[kind >= 4 && kind <= 8 ? kind - 4 : 5];
  }
  g_scene_max_calls = k + 1 > g_scene_max_calls ? k + 1 : g_scene_max_calls;
}
// mf2_nx (2026-12-19, mf2_diag_object_dump): the objects' fields, to find their bounds (for a cull by size on the
// screen): 16 objects of a list, each its first 256 bytes, its LOD descriptor's (+192) first 128 and its first LOD
// record's 104 (the descriptor's +100 the records' begin, +104 their end), with the camera (the view's +72..+80).
void ObjectDump(const uint8_t *base, uint32_t view, uint32_t list, uint32_t count, uint32_t frame) {
  auto words = [&](uint32_t at, uint32_t n) {
    std::string out;
    for (uint32_t i = 0; i < n; ++i)
      out += fmt::format(" {:08X}", Ld32(base, at + 4 * i));
    return out;
  };
  REXLOG_INFO("[object dump] frame {}: view {:08X}, camera {} {} {}, LOD factor {}, {} objects", frame, view,
              LdF32(base, view + 72), LdF32(base, view + 76), LdF32(base, view + 80), LdF32(base, view + 92), count);
  const uint32_t step = count / 16 ? count / 16 : 1;
  for (uint32_t i = 0, n = 0; i < count && n < 16; i += step, ++n) {
    const uint32_t o = Ld32(base, list + 4 * i);
    if (o < 0x10000u || o >= 0xF0000000u)
      continue;
    REXLOG_INFO("[object dump]  object {} {:08X} kind {}:{}", i, o, Ld8(base, o + 98), words(o, 64));
    const uint32_t d = Ld32(base, o + 192);
    if (d >= 0x10000u && d < 0xF0000000u) {
      REXLOG_INFO("[object dump]   descriptor {:08X}:{}", d, words(d, 32));
      const uint32_t r0 = Ld32(base, d + 100), r1 = Ld32(base, d + 104);
      if (r0 >= 0x10000u && r0 < 0xF0000000u && r1 > r0)
        REXLOG_INFO("[object dump]   {} records, the first {:08X}:{}", (r1 - r0) / 104, r0, words(r0, 26));
    }
  }
}

// mf2_nx (2026-12-19, mf2_cull_small_pixels): a cull by size on the screen, before the loop sees the objects. Each
// object's world bounding box is at +120 (min x y z) and +132 (max x y z) (run m1's object dumps: it holds the object's
// position, +60 / +76 / +92, in every kind); the camera at the view's +72..+80. An object whose box's half diagonal
// over its centre's distance, times 576 (360 lines over tan 32 degrees), is under half the threshold is left out of
// the list for this call: it gets no LOD, no item and no draw in any of the passes the call feeds (so the depth
// pre-pass and the material pass agree). The list is compacted in place for the call and put back after it.
struct SmallCull {
  std::vector<uint32_t> saved;
  uint64_t objects = 0, culled = 0;
  uint64_t under[6] = {};  // objects under 4, 8, 16, 32, 64 and 128 pixels (whatever the threshold)
  uint32_t frames = 0, last_frame = ~0u;
};
SmallCull g_small_cull;
uint32_t SmallCullList(uint8_t *base, uint32_t view, uint32_t list, uint32_t count, double pixels) {
  SmallCull &c = g_small_cull;
  const float cx = LdF32(base, view + 72), cy = LdF32(base, view + 76), cz = LdF32(base, view + 80);
  const float k = 576.0f * 2.0f / float(pixels);  // culled when k * r < d
  static const bool logged = [] {  // SmallCullFrame's line, all that reads the sizes
    auto *logger = ::rex::GetLoggerRaw(::rex::log::core());
    return logger && logger->should_log(spdlog::level::info);
  }();
  c.saved.resize(count);
  uint32_t kept = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t o = Ld32(base, list + 4 * i);
    c.saved[i] = o;
    bool cull = false;
    if (o >= 0x10000u && o < 0xF0000000u) {
      const float x0 = LdF32(base, o + 120), y0 = LdF32(base, o + 124), z0 = LdF32(base, o + 128);
      const float x1 = LdF32(base, o + 132), y1 = LdF32(base, o + 136), z1 = LdF32(base, o + 140);
      if (x0 <= x1 && y0 <= y1 && z0 <= z1) {
        const float hx = 0.5f * (x1 - x0), hy = 0.5f * (y1 - y0), hz = 0.5f * (z1 - z0);
        const float dx = x0 + hx - cx, dy = y0 + hy - cy, dz = z0 + hz - cz;
        const float r2 = hx * hx + hy * hy + hz * hz, d2 = dx * dx + dy * dy + dz * dz;
        cull = k * k * r2 < d2;  // finite and positive both sides: a NaN box fails the min <= max test
        // The size in pixels: 2 * 576 * r / d; under 4 * 2^b when (1152 / (4 * 2^b))^2 r2 < d2.
        for (int b = 0; logged && b < 6; ++b) {
          const float kb = 1152.0f / float(4 << b);
          if (kb * kb * r2 < d2)
            ++c.under[b];
        }
      }
    }
    if (!cull)
      St32(base, list + 4 * kept++, o);
  }
  c.objects += count;
  c.culled += count - kept;
  return kept;
}
void SmallCullRestore(uint8_t *base, uint32_t list) {
  const SmallCull &c = g_small_cull;
  for (uint32_t i = 0; i < c.saved.size(); ++i)
    St32(base, list + 4 * i, c.saved[i]);
}
void SmallCullFrame(uint32_t swaps, double pixels) {
  SmallCull &c = g_small_cull;
  if (swaps == c.last_frame)
    return;
  c.last_frame = swaps;
  if (++c.frames < 300)
    return;
  REXLOG_INFO("[small cull] {:.1f} of {:.1f} objects a frame left out (under {} pixels) in {} frames; under 4 / 8 / "
              "16 / 32 / 64 / 128 pixels: {:.1f} / {:.1f} / {:.1f} / {:.1f} / {:.1f} / {:.1f}",
              c.culled / 300.0, c.objects / 300.0, pixels, c.frames, c.under[0] / 300.0, c.under[1] / 300.0,
              c.under[2] / 300.0, c.under[3] / 300.0, c.under[4] / 300.0, c.under[5] / 300.0);
  c.frames = 0;
  c.objects = c.culled = 0;
  for (uint64_t &u : c.under)
    u = 0;
}

void SceneListsFrameEnd() {
  if (++g_scene_frames < 300)
    return;
  std::string line;
  for (uint32_t k = 0; k < g_scene_max_calls && k < 16; ++k) {
    const SceneCallStats &c = g_scene_calls[k];
    const double f = double(g_scene_frames);
    line += fmt::format(" | call {}: in {:.0f} % of frames, view {:08X}, {:.1f} objects (kinds 4-8 {:.1f}/{:.1f}/{:.1f}/"
                        "{:.1f}/{:.1f}, other {:.1f})",
                        k, 100.0 * c.frames / f, c.view, c.objects / f, c.kinds[0] / f, c.kinds[1] / f, c.kinds[2] / f,
                        c.kinds[3] / f, c.kinds[4] / f, c.kinds[5] / f);
  }
  REXLOG_INFO("[scene lists] {} frames:{}", g_scene_frames, line);
  for (auto &c : g_scene_calls)
    c = SceneCallStats{};
  g_scene_frames = 0;
  g_scene_max_calls = 0;
}
}  // namespace

extern "C" REX_FUNC(sub_88174D98) {
  static constexpr uint32_t kWords[4] = {0x7D8802A6u, 0, 0x3981FF68u, 0};
  static std::atomic<uint8_t> use{0};  // see Use()
  const bool ok = Use(use, base, 0x88174D98u, kWords, "sub_88174D98");
  // mf2_nx (2026-12-19, mf2_diag_scene_lists / mf2_scene_skip_calls): the calls of a frame counted from the Swap (the
  // game's Render thread makes them all).
  static std::atomic<int8_t> scene_diag_once_{-1};  // mf2_nx (2026-12-20): rex/once.h, no guard
  const bool scene_diag = rex::OnceFlag(scene_diag_once_, [&] { return bool(REXCVAR_GET(mf2_diag_scene_lists)); });
  static std::atomic<uint64_t> skip_calls_once_{0};  // mf2_nx (2026-12-20): rex/once.h, no guard
  const int32_t skip_calls = rex::OnceValue<int32_t>(skip_calls_once_, [&] { return REXCVAR_GET(mf2_scene_skip_calls); });
  static std::atomic<uint64_t> dump_every_once_{0};  // mf2_nx (2026-12-20): rex/once.h, no guard
  const int32_t dump_every = rex::OnceValue<int32_t>(dump_every_once_, [&] { return REXCVAR_GET(mf2_diag_object_dump); });
  if (ok && dump_every > 0 && ctx.r6.u32 >= 100) {
    static uint32_t dumps = 0, last = 0;
    const uint32_t swaps = renut::gpu::CommandBufferSwaps();
    if (dumps < 6 && swaps >= last + uint32_t(dump_every)) {
      last = swaps;
      ++dumps;
      ObjectDump(base, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, swaps);
    }
  }
  if (ok && (scene_diag || skip_calls)) {
    static uint32_t frame = ~0u, ordinal = 0;
    const uint32_t swaps = renut::gpu::CommandBufferSwaps();
    if (swaps != frame) {
      if (scene_diag && frame != ~0u)
        SceneListsFrameEnd();
      frame = swaps;
      ordinal = 0;
    }
    const uint32_t k = ordinal++;
    if (scene_diag)
      SceneListsNote(k, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, base);
    if (k < 31 && ((uint32_t(skip_calls) >> k) & 1u))
      return;  // the pass gets no objects
  }
  static std::atomic<int8_t> prefetch_once_{-1};  // mf2_nx (2026-12-20): rex/once.h, no guard
  const bool prefetch = rex::OnceFlag(prefetch_once_, [&] { return bool(REXCVAR_GET(mf2_render_list_prefetch)); });
  if (ok && prefetch) {
    const uint32_t list = ctx.r5.u32;
    const uint32_t n = ctx.r6.u32 < 1024 ? ctx.r6.u32 : 1024;
    for (uint32_t i = 0; i < n; ++i) {
      const uint8_t *o = base + Ld32(base, list + 4 * i);
      if (i < 16) {
        __builtin_prefetch(o + 0x24, 0, 3);
        __builtin_prefetch(o + 0x62, 0, 3);
        __builtin_prefetch(o + 0xB8, 0, 3);
        __builtin_prefetch(o + 0xC4, 0, 3);
      } else {
        __builtin_prefetch(o + 0x24, 0, 2);
        __builtin_prefetch(o + 0x62, 0, 2);
        __builtin_prefetch(o + 0xB8, 0, 2);
        __builtin_prefetch(o + 0xC4, 0, 2);
      }
      // mf2_nx (2026-12-20, CMake MF2_PREFETCH_AHEAD): the prefetch search's rule at the loop's load of the next object
      // (88174F08: array 8, lines 98 36 148 184) has these and +0x94 (148): its line where the object does not start
      // on a cache line.
#if defined(MF2_PREFETCH_AHEAD)
      __builtin_prefetch(o + 0x94, 0, i < 16 ? 3 : 2);
#endif
    }
  }
  // mf2_nx (2026-12-19, mf2_cull_small_pixels): small objects out of the list for the call (SmallCullList).
  static std::atomic<uint64_t> cull_base_once_{rex::kOnceUnset};  // mf2_nx (2026-12-20): rex/once.h, no guard
  const double cull_base = rex::OnceDouble(cull_base_once_, [&] { return double(REXCVAR_GET(mf2_cull_small_pixels)); });
  if (ok && cull_base > 0.0 && ctx.r6.u32 && ctx.r6.u32 < 65536) {
    // mf2_nx (2026-12-19, the user: "be sure that it scales with dynamic resolution, so at 640x360 it's 8 not 32"):
    // the threshold times the drawn area over 1280x720's (the scene drawn at 16:9: the lines' ratio squared).
    const uint32_t lines = renut::gpu::DrsDrawnLines();
    const double ratio = lines ? double(lines) / 720.0 : 1.0;
    const double cull_pixels = cull_base * ratio * ratio;
    SmallCullFrame(renut::gpu::CommandBufferSwaps(), cull_pixels);
    const uint32_t list = ctx.r5.u32, count = ctx.r6.u32;
    ctx.r6.u64 = SmallCullList(base, ctx.r4.u32, list, count, cull_pixels);
    static std::atomic<uint64_t> lod_scale_c_once_{rex::kOnceUnset};  // mf2_nx (2026-12-20): rex/once.h, no guard
    const double lod_scale_c = rex::OnceDouble(lod_scale_c_once_, [&] { return double(REXCVAR_GET(mf2_lod_distance_scale)); });
    if (lod_scale_c != 1.0) {
      const uint32_t at = ctx.r4.u32 + 92;
      const uint32_t saved = Ld32(base, at);
      St32(base, at, std::bit_cast<uint32_t>(std::bit_cast<float>(saved) * float(lod_scale_c * lod_scale_c)));
      __imp__sub_88174D98(ctx, base);
      St32(base, at, saved);
    } else {
      __imp__sub_88174D98(ctx, base);
    }
    SmallCullRestore(base, list);
    return;
  }
  // mf2_nx (2026-12-19, mf2_lod_distance_scale): the loop copies the view's words +72..+104 at its entry (the camera at
  // +72 / +76 / +80, +96 a forced LOD, +100 a flag, +104 a fade) and multiplies each object's squared distance from
  // the camera by the float at +92, then takes the first of the object's LOD records (104 bytes each, a threshold at
  // +0) above it, for every kind of object. That float times the factor's square for the call, then put back: each
  // pass's view goes through here, so every pass makes the same choice.
  static std::atomic<uint64_t> lod_scale_once_{rex::kOnceUnset};  // mf2_nx (2026-12-20): rex/once.h, no guard
  const double lod_scale = rex::OnceDouble(lod_scale_once_, [&] { return double(REXCVAR_GET(mf2_lod_distance_scale)); });
  if (ok && lod_scale != 1.0) {
    const uint32_t at = ctx.r4.u32 + 92;
    const uint32_t saved = Ld32(base, at);
    const float scaled = std::bit_cast<float>(saved) * float(lod_scale * lod_scale);
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true, std::memory_order_relaxed))
      REXLOG_INFO("[lod scale] view {:08X}: its distance factor {} times {} ({} on the distance)", ctx.r4.u32,
                  std::bit_cast<float>(saved), lod_scale * lod_scale, lod_scale);
    St32(base, at, std::bit_cast<uint32_t>(scaled));
    __imp__sub_88174D98(ctx, base);
    St32(base, at, saved);
    return;
  }
  __imp__sub_88174D98(ctx, base);
}
