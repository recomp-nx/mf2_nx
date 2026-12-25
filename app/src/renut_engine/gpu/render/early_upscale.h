// mf2 (2026-11-10): the scene's resolves upscaled before the post-processing without FSR 3.1 (early_upscale.cpp).
#pragma once

#include <cstdint>

namespace renut::gpu {

struct HostTexture;
struct HostSurface;

// Draws src's picture (its top-left src_w x src_h texels) into dst's top-left dst_w x dst_h with Lanczos-2, or FSR 1's
// EASU with 'easu' (the boot menu's Upscaler: FSR1; no RCAS), alpha kept,
// on the render thread's command list. True when recorded: the caller binds its targets, pipeline, layout and viewport
// again.
bool EarlyUpscaleLocked(HostTexture *src, uint32_t src_w, uint32_t src_h, HostTexture *dst, uint32_t dst_w,
                        uint32_t dst_h, bool easu);
// mf2 (2026-11-11): src's whole picture (a single-sampled colour target) into dst's whole picture, Lanczos-2.
// mf2 (2026-12-05): of a dynamic-resolution src, its drawn part (this frame's factor).
bool EarlyUpscaleSurfaceLocked(HostSurface *src, HostSurface *dst);
// mf2 (2026-12-11): the scene target src's picture (of a dynamic-resolution one its drawn part) into dst's
// top-left dst_w x dst_h, Lanczos-2 or EASU (as EarlyUpscaleLocked): the scene's resolves made again from the scene as it
// is now, as FSR 3.1's path does (EarlyUpscaleBeforePostLocked, mf2_early_upscale_from_scene).
bool EarlyUpscaleSceneLocked(HostSurface *src, HostTexture *dst, uint32_t dst_w, uint32_t dst_h, bool easu);

}  // namespace renut::gpu
