// mf2 (2026-12-05, diagnostic: the frames of one flat colour when the GPU is too busy): mf2_diag_flat_probe.
// The middle row of chosen textures (resolve destinations, the early upscale's outputs, the front buffer at the
// present) copied by the GPU into a readback buffer at that point of the frame; once the frame's fence is waited, a
// frame whose front buffer row is one value is logged with every probe of it ("[flat]"), so the first texture of the
// frame that was already flat shows where the picture was lost. deko3d only.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

#include <plume_render_interface.h>

#include "mf2_once.h"

namespace renut::gpu {

// mf2 (2026-12-17): inline (asked at every draw): a byte computed once (mf2_once.h) by FlatProbeOnSlow.
bool FlatProbeOnSlow();
inline std::atomic<int8_t> g_flat_probe_flag{-1};
[[gnu::always_inline]] inline bool FlatProbeOn() { return mf2::OnceFlag(g_flat_probe_flag, [] { return FlatProbeOnSlow(); }); }
// Records a probe of 'texture' (single-sampled, not depth, 'width' x 'height' texels at level 0) into the current
// slot's list. kind: 'R' a resolve destination, 'U' the early upscale's output texture, 'S' its output target, 'F' the
// front buffer at the present.
void FlatProbeLocked(char kind, uint32_t va, plume::RenderTexture *texture, plume::RenderFormat format, uint32_t width,
                     uint32_t height);
// A draw of the frame (its shaders, colour target and first four fetched textures), for the [flat] lines.
void FlatProbeNoteDrawLocked(uint64_t vs_hash, uint64_t ps_hash, uint32_t target_va, const uint32_t textures[4]);
// The last noted draw's stream 0: from the game's Draw*UP data or not, its stride and its first bytes as recorded.
void FlatProbeNoteVerticesLocked(bool up, uint32_t stride, const uint8_t *data, uint32_t bytes);
// The last noted draw's float constants c0-c3 of each stage (64 bytes each, guest words).
void FlatProbeNoteConstantsLocked(const uint8_t *vs_c0_c3, const uint8_t *ps_c0_c3);
// The last noted draw's pipeline and its key's reserved bits.
void FlatProbeNotePipelineLocked(const void *pipeline, uint32_t reserved);
// A description of the last noted draw's first texture (its host texture).
void FlatProbeNoteTextureLocked(std::string text);
// The last noted draw's viewport (x, y, w, h), scissor (l, t, r, b), colour target's host surface and its generation.
void FlatProbeNoteViewportLocked(const float viewport[4], const int32_t scissor[4], const void *surface,
                                 uint64_t generation, uint32_t count);
// After the slot's fence was waited: reads its probes and logs.
void FlatProbeCollectLocked(uint32_t slot);

}  // namespace renut::gpu
