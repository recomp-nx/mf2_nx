/**
 * @file    gpu/render/dynamic_resolution.h
 * @brief   mf2 (2026-11-07): dynamic resolution of the scene.
 *
 * The scene's targets (graphics_options.cpp SurfaceRenderScale: RenderScale::drs) keep their host size, the one
 * mf2_render_height gives; each frame only g_drs_factor of it is drawn, from the top-left corner. The draws'
 * viewports and scissors, the clears and the resolves are scaled by it (RenderScale::Coord, DrawFactor); what is
 * resolved from such a target keeps the flag (HostTexture::scale), and the shaders that sample it scale their texture
 * coordinates by the factor and clamp them to the drawn part (shader_common_glsl.h renutDrsUv: the descriptor index's
 * kDrsTextureBit, SharedConstants::drs_fill). FSR 3.1 gets the drawn size as its render size (its textures at the
 * full one). The factor follows the GPU's frame time (as xc1fsr's dynamic resolution: its levels, margin, hold and
 * memory of the loads seen), so the frame interval's frame time is kept with a margin.
 *
 * mf2 (2026-12-02): the two console modes (console_mode.h: the boot menu's Handheld and Docked pages, the mode
 * read once a frame). The scene has the larger of the two pages' resolutions; each mode has its part of the levels:
 * from the level of its page's resolution down to the lowest its page's dynamic resolution allows (one level
 * without it). A mode whose page has the scene's own resolution and no dynamic resolution runs none of this (DrsOn
 * false while the console is in it), as a start without dynamic resolution did.
 */
#pragma once

#include <cstdint>

#include "renut_engine/gpu/render/render_scale.h"

namespace renut::gpu {

// A texture resolved from a dynamic-resolution target carries the level it was drawn at in its descriptor index, bits
// 20-25 (free: the slot is bits 0-19, the scale code 26-28, the stacked flags 29-31): 0 none, n the drawn fraction
// 1 - (n - 1) x the step (SharedConstants::drs_step; shader_common_glsl.h renutDrsUv). Per texture, so a texture
// resolved in an earlier frame at another level is read as it was drawn.
constexpr uint32_t kDrsCodeShift = 20;
constexpr uint32_t kDrsCodeMax = 63;

// Dynamic resolution is on (mf2_drs or mf2_diag_drs_fixed; deko3d).
// mf2 (2026-12-02): in the console's mode now (its page: dynamic resolution, or a resolution below the scene's);
// it changes only at a frame's start (DrsFrameStartLocked), and the scene's targets are then looked up again.
bool DrsOn();
// mf2 (2026-12-02): the tallest the scene is drawn in the console's mode now: the scene's height
// (mf2_render_height), or the mode's page's where that is lower and every frame of the mode is drawn at it at
// most (here: with FSR 3.1 and a scene of another size than 1280x720; dynamic_resolution.cpp State::flat).
uint32_t DrsModeHeight();
// The frame's factor: chosen at the frame's start (before FSR 3.1's jitter and the frame's first draw).
// mf2 (2026-12-02): and the console's mode read (console_mode.h LatchFrame).
void DrsFrameStartLocked();
// The GPU time of a finished frame (backend/video.cpp CollectGpuTime), in ms.
void DrsOnGpuFrame(double ms);
// mf2 (2026-11-08): a draw of the 3D scene (geometry with a depth target into a dynamic-resolution colour target).
// Dynamic resolution lowers the resolution only in frames that follow one with at least kDrsSceneDraws of them (3D
// gameplay and real-time scenes); menus, the title, loading screens and prerendered movies stay at full resolution, and
// their GPU time does not steer it.
// mf2 (2026-11-08): 'geometry': the transform on, depth tested and written (only those make a frame 3D gameplay;
// the others are counted for the log).
void DrsNoteSceneDraw(bool geometry);
// mf2_nx (2026-12-19): the scene's lines as drawn this frame (the level's with dynamic resolution, else the scene's
// height); any thread (a relaxed atomic, set at the frame's start).
uint32_t DrsDrawnLines();
// A host size as drawn this frame (the factor of the dynamic-resolution targets).
uint32_t DrsDrawn(uint32_t host);
// This frame's level as a texture's code (1 + the level; 0 without dynamic resolution), the step between two levels'
// fractions, and a code's fraction.
uint32_t DrsCode();
float DrsStep();
float DrsFillOfCode(uint32_t code);

// mf2 (2026-11-19, mf2_drs_sized; from the Final Fantasy XIII-2 tree): what is resolved from a
// dynamic-resolution target goes into a texture of the size it was drawn at (RenderScale::sized), so no shader scales
// coordinates: DrsShaderBit is then false (the shaders' forms without the dynamic-resolution code, render/pipeline.cpp).
// DrsDestScale: a resolve destination's scale for a target's (the target's own without it or for another target).
bool DrsSized();
bool DrsShaderBit();
RenderScale DrsDestScale(const RenderScale &target);
// mf2 (2026-12-06, mf2_drs_sized_targets): the scene's targets themselves made at the size the frame draws
// them (RenderScale::sized, 4096 at the full size: the scene's targets keep a mark of their own) instead of full-size
// ones drawn from their top-left corner (RenderScale::drs). Every resolve from them is then of the whole target, so
// the colour hand-over can leave it in the target's image. A level change looks the targets up again: another key,
// other targets (what a target held from the frames before is not carried over at that frame).
bool DrsSizedTargets();
// The scale a scene target of 'resolution' gets this frame (with the dynamic flag, or sized as above).
RenderScale DrsTargetScale(const RenderScale &resolution);

// mf2 (2026-12-10, diagnostic: a glitched frame when the CPU spikes with dynamic resolution on): a CPU spike made on
// demand (mf2_diag_cpu_spike_ms, every mf2_diag_cpu_spike_every seconds, on the thread
// mf2_diag_cpu_spike_thread names: 0 the game's main thread at its frame pacer, 1 the render thread in the
// middle of a frame's draws), and the frames around it logged ("[spike]" lines). DrsCpuSpikeDue: the spike is due on
// this thread; DrsCpuSpikeRun: busy for the time, the log window opened; DrsSpikeLogging: inside the window.
bool DrsCpuSpikeDue(int thread);
void DrsCpuSpikeRun(const char *where);
bool DrsSpikeLogging();

}  // namespace renut::gpu
