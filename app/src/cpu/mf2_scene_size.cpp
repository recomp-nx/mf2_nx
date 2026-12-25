// mf2_nx (2026-12-14): the game's 3D scene size: the boot menu's Resolution (mf2_render_height, 16:9: 1024x576,
// 1280x720, 1600x900, 1920x1080).
//
// Mafia II builds a list of video modes when its renderer starts (sub_88782B80): one 20-byte record (width, height,
// a refresh word, ..., the aspect as a float) pushed with its std::vector's push_back (sub_88CBFAB0; the call at
// 0x88782DDC, lr 0x88782DE0). The size is 1280x720 on a widescreen display (1152x648 where sub_88D95620 says so,
// 1088x816 on a 4:3 one); the game renders its scene at the mode it takes. The record pushed from there gets
// mf2_render_height's size in place of 1280x720; every other push_back runs as it was.
// mf2_nx (2026-12-15): the boot menu's Resolution, the way FNXF XIII-LR does it (the game draws at the size itself,
// fnxf_xiii_lr_render_resolution.cpp): no host scale. 2026-12-14 it was behind mf2_diag_scene_mode, as 1920x1080 left
// the game on its loading screen (its render thread waiting on xboxGpuFrameFinishedEvent forever).
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include <cstdint>
#include <cstring>

REXCVAR_DECLARE(int32_t, mf2_render_height);  // cpu/mf2_stubs.cpp; the boot menu sets it

REX_EXTERN(__imp__sub_88CBFAB0);

namespace {

uint32_t Ld32(const uint8_t *base, uint32_t ea) {
  uint32_t v;
  std::memcpy(&v, base + ea, 4);
  return __builtin_bswap32(v);
}
void St32(uint8_t *base, uint32_t ea, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + ea, &v, 4);
}

constexpr uint32_t kModeListReturn = 0x88782DE0;  // sub_88782B80's call of the push_back returns here

}  // namespace

extern "C" REX_FUNC(sub_88CBFAB0) {
  if (ctx.lr == kModeListReturn) {
    const uint32_t record = ctx.r4.u32;
    const uint32_t w = Ld32(base, record), h = Ld32(base, record + 4);
    const int32_t want = REXCVAR_GET(mf2_render_height);
    if (w == 1280 && h == 720 && (want == 576 || want == 900 || want == 1080)) {
      const uint32_t nw = uint32_t(want) * 16 / 9, nh = uint32_t(want);
      St32(base, record, nw);
      St32(base, record + 4, nh);
      REXLOG_INFO("[scene] the game's video mode 1280x720 -> {}x{} (mf2_render_height)", nw, nh);
    } else {
      REXLOG_INFO("[scene] the game's video mode {}x{}", w, h);
    }
  }
  __imp__sub_88CBFAB0(ctx, base);
}

// mf2_nx (2026-12-15): the renderer's write-combined pool (textures and the render targets' resolve textures). Its
// set-up sub_88782108(renderer, params) passes params +32 (0xD796000, 215 MB at every size) to the pool's maker
// sub_8877EB00 (then sub_8877E790 and the allocator's XPhysicalAlloc: the kernel's arena log, r58), +36 the second
// pool (50 MB). At 1920x1080 the main menu never came (r56: the game's render thread spinning, no frame, "Loading..."
// for ever), at 1600x900 it did (r57): as FNXF XIII-LR's 1920x1080 scene, whose targets did not fit its pool (the load
// waited for room for ever; fnxf_xiii_lr_render_resolution.cpp). Grown with a 1920x1080 scene.
REXCVAR_DEFINE_INT32(mf2_render_pool_extra_mb, 32, "Game/Enhancements",
                     "With a 1920x1080 scene (mf2_render_height): this many MB more for the game's texture and render "
                     "target pool (its renderer parameters +32, 215 MB)")
    .range(0, 64)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mf2 {
uint32_t RenderHeight();  // cpu/mf2_stubs.cpp
}

// mf2_nx (2026-12-15): the second pool (+36, 50 MB) too: r59 with the first pool at 247 MB still stopped at the main
// menu at 1920x1080.
REXCVAR_DEFINE_INT32(mf2_render_pool2_extra_mb, 32, "Game/Enhancements",
                     "With a 1920x1080 scene (mf2_render_height): this many MB more for the game's second pool (its "
                     "renderer parameters +36, 50 MB)")
    .range(0, 64)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_88782108);
extern "C" REX_FUNC(sub_88782108) {
  const uint32_t params = ctx.r4.u32;
  if (params) {
    const uint32_t pool = Ld32(base, params + 32), second = Ld32(base, params + 36);
    const uint32_t extra = uint32_t(REXCVAR_GET(mf2_render_pool_extra_mb)) << 20;
    const uint32_t extra2 = uint32_t(REXCVAR_GET(mf2_render_pool2_extra_mb)) << 20;
    if (pool && mf2::RenderHeight() > 900) {
      St32(base, params + 32, pool + extra);
      if (second)
        St32(base, params + 36, second + extra2);
      REXLOG_INFO("[scene] the render pool {} MB -> {} MB, the second pool {} MB -> {} MB (the {}-line scene)",
                  pool >> 20, (pool + extra) >> 20, second >> 20, (second + (second ? extra2 : 0)) >> 20,
                  mf2::RenderHeight());
    } else {
      REXLOG_INFO("[scene] the render pool {} MB, the second pool {} MB", pool >> 20, second >> 20);
    }
  }
  __imp__sub_88782108(ctx, base);
}
