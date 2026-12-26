// mf2_nx (2026-12-15, mf2_smaa, the user's request): SMAA 1x on Mafia II's finished 3D picture, before the HUD
// (smaa.cpp; the passes of renut_nx_ultimate_base's render/smaa.cpp).
#pragma once

namespace renut::gpu {

struct HostSurface;

// The boot menu's Anti-aliasing "SMAA" (mf2_smaa), and its shaders and pipelines made (not failed).
bool SmaaOn();

// Records SMAA on 'surface' (a single-sampled colour target: RGBA8, BGRA8, RGB10A2 or RGBA16F) on the render
// thread's command list: edges, a copy of the picture and a depth mask, blending weights, neighbourhood blending
// written back into the surface (its alpha kept). Once a frame (TextureFrameLocked). True when it recorded the passes:
// the caller binds its targets, pipeline, layout and viewport again (they are the passes' now).
bool SmaaRunLocked(HostSurface *surface);

}  // namespace renut::gpu
