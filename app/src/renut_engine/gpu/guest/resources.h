/**
 * @file    gpu/guest/resources.h
 * @brief   Host records behind the guest D3D objects the renderer creates.
 *          Each starts with the X360 struct the game reads (see d3d.h).
 */
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

#include <plume_render_interface.h>

#include "renut_engine/gpu/d3d/d3d.h"
#include "renut_engine/gpu/guest/guest_records.h"
#include "renut_engine/gpu/render/fetch_filters.h"
#include "renut_engine/gpu/render/vertex_format.h"
#include "shader_cache.h"

namespace renut::gpu {

struct GuestBoundFetches;    // d3d/hooks/shader.cpp
struct CapturedDeclaration;  // d3d/hooks/shader.cpp

// Common bit the XDK sets on every resource it creates itself.
constexpr u32 kCommonD3DCreated = 0x100000;

struct VertexDeclarationRecord {
  d3d::Shader x360;  // D3DVertexDeclaration header

  RecordKind kind = RecordKind::VertexDeclaration;
  u32 self_va = 0;

  std::vector<GuestVertexElement> elements;  // without D3DDECL_END
  HostVertexLayout layout;
  uint64_t layout_hash = 0;  // identifies the host input layout for pipeline keys
};

struct ShaderRecord {
  d3d::Shader x360;  // D3DVertexShader / D3DPixelShader header

  RecordKind kind = RecordKind::VertexShader;
  u32 self_va = 0;

  uint64_t hash = 0;
  const ShaderCacheEntry *entry = nullptr;  // nullptr: not in the cache (captured)
  // mf2 (2026-10-31): its texture fetches' own filters (fetch_filters.h), read from the microcode when made.
  FetchFilterOverrides fetch_filters;

  // Vertex shaders: what D3DVertexShader_Bind bound the shader to. The bind
  // bakes the declaration into the microcode, so a draw with no declaration
  // set uses it; a copy, as N&B releases the declaration right after binding.
  // And the per-stream strides in bytes, used where SetStreamSource was given
  // a zero stride (keep the bound one).
  std::unique_ptr<VertexDeclarationRecord> bound_declaration;
  u32 bound_strides[d3d::kMaxStreams] = {};
  // Vertex shaders: the declaration the shader's own vfetches describe, for
  // draws with neither a declaration set nor a bind (bundle meshes). Built on
  // first use; nullptr when the shader fetches no vertex elements.
  std::unique_ptr<VertexDeclarationRecord> fetch_declaration;
  u32 fetch_strides[d3d::kMaxStreams] = {};
  bool fetch_declaration_built = false;
  // mf2 (2026-11-08, real-time shadows): the declaration the game's own D3DVertexShader_Bind patched into the
  // object's bind slot 0 (GuestBoundDeclarationLocked), with its strides, and the slot content it was read from.
  std::unique_ptr<VertexDeclarationRecord> guest_bound_declaration;
  u32 guest_bound_strides[d3d::kMaxStreams] = {};
  uint64_t guest_bound_key = 0;

  // Built on first use by a pipeline. mf2 (2026-11-05, seen18): or before, by the host shader prefetch thread
  // (d3d/hooks/shader.cpp) when the shader is created; 'host_ready' is 'host' once built (read without the mutex).
  std::mutex host_mutex;
  std::unique_ptr<plume::RenderShader> host;
  std::atomic<plume::RenderShader *> host_ready{nullptr};

  // mf2 (mf2_gpu_bool_spec): the bools the shader's SPIR-V specialises (ShaderBoolSpecMask), read on the
  // render thread at the first draw.
  mutable u32 bool_spec_mask[8] = {};
  mutable bool bool_spec_read = false;

  bool pixel() const { return kind == RecordKind::PixelShader; }
};

// The shader bound as 'shader_va': a record the renderer created, or the host
// side of a guest object set up in place (XGRegisterVertexShader/PixelShader).
// nullptr if it is neither. Requires State().mutex.
ShaderRecord *FindShaderLocked(u32 shader_va, RecordKind kind);
extern std::atomic<u32> g_shaders_forgotten;  // d3d/hooks/shader.cpp

// Drops the host side of an in-place guest shader object, if it has one.
// Requires State().mutex.
void ReleaseGuestShaderLocked(u32 shader_va);

// Fills a declaration's host input layout and layout hash from its elements.
void BuildDeclarationLayout(VertexDeclarationRecord &declaration);

// The vertex shader's fetch declaration (see ShaderRecord::fetch_declaration).
// Requires State().mutex.
const VertexDeclarationRecord *ShaderFetchDeclarationLocked(ShaderRecord &vs);
// mf2 (2026-11-08, real-time shadows): the declaration in the guest object's bind slot 0 as the game's
// D3DVertexShader_Bind patched it (not hooked: the native D3D runs), for draws with no declaration set; nullptr
// when the slot was never bound. Requires State().mutex.
// mf2 (2026-12-06): 'captured' (the bind as it was when the draw was made, CaptureGuestBoundFetches) when given,
// else the guest object as it is now; '*strides' gets the declaration's stream strides.
const VertexDeclarationRecord *GuestBoundDeclarationLocked(ShaderRecord &vs, const GuestBoundFetches *captured,
                                                           const u32 **strides);
// mf2 (2026-12-06, the frames of one flat colour): the game thread's copy, when a draw is made (queued or
// recorded), of what GuestBoundDeclarationLocked reads, for a draw with no declaration set whose vertex shader the game
// bound itself: the same shader object is bound again with other declarations (LR's full-screen passes share vertex
// shader 656B0CB67A87F8D8), each D3DVertexShader_Bind rewriting its fetches in place, and the render thread, behind the
// game whenever the GPU is busy, read the bind of a later draw (the per-tile colour restore read its texture coordinate
// from another layout: one texel everywhere, a frame of one colour). Interned by content (any thread); nullptr when
// not such a draw.
const GuestBoundFetches *CaptureGuestBoundFetches(u32 device_va);
// mf2 (2026-12-06): the same for the declaration set on the device when it is the game's own object (not
// hooked: render/draw.cpp NativeDeclarationLocked reads those): its elements when the draw was made. LR reuses one
// declaration's memory for others (a full-screen pass's position-only layout in place of the per-tile colour restore's
// position and texture coordinate), and the render thread read the later one. nullptr: none set, or not such an object.
const CapturedDeclaration *CaptureNativeDeclaration(u32 device_va);
const CapturedDeclaration *CaptureDeclaration(u32 va);
// The captured declaration's record (built once, render thread). Requires State().mutex.
const VertexDeclarationRecord *CapturedDeclarationLocked(const CapturedDeclaration *captured, u32 va);

// The shader's host object, building it on first call. nullptr if the shader
// is missing from the cache or creation failed. Requires State().mutex.
plume::RenderShader *GetHostShader(ShaderRecord *shader);

// Free a record's GPU objects (deferred past in-flight frames) and the record.
void DestroyShaderRecord(ShaderRecord *shader);
void DestroyVertexDeclarationRecord(VertexDeclarationRecord *declaration);

} // namespace renut::gpu
