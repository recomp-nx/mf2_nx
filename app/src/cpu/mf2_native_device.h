// mf2_nx (2026-12-26, the user: "remove code that needs translation and put deko3d instead"): the engine's Direct3D 9 like
// device object (Mafia2_ReleaseDLL, function table 88001978), read directly: the handles the engine bound, without the
// Xenos registers and fetch constants its functions make of them. NOTES.md, "a deko3d device in place of the game's".
#pragma once

#include <rex/ppc/context.h>

#include <cstdint>
#include <cstring>

namespace mf2::native_device {

inline uint32_t Get32(const uint8_t *base, uint32_t ea) {
  uint32_t v;
  std::memcpy(&v, base + ea, 4);
  return __builtin_bswap32(v);
}

// The object (r3 of every function of the table).
enum : uint32_t {
  kD3DDevice = 8344,        // the 360's D3DDevice
  kIndexBuffer = 8604,      // SetIndices
  kInstances = 8608,        // SetStreamSourceFreq: how many, and whether draws are instanced (a byte)
  kInstanced = 8612,
  kVertexTextures = 16648,  // SetTexture(0, 0-3)
  kPixelTextures = 16664,   // SetTexture(1, 0-15)
  kVertexShader = 16728,    // SetShader(0 / 1)
  kPixelShader = 16732,
  kStreams = 16736,         // SetStreamSource (stream 3 shares its word with kIndices: the engine's own overlap)
  kIndices = 16748,
};
constexpr uint32_t kMaxStreams = 16, kPixelSlots = 16, kVertexSlots = 4;

// Direct3D's own object inside an engine one, 0 for none.
inline uint32_t BufferOf(const uint8_t *base, uint32_t buffer) { return buffer ? Get32(base, buffer + 40) : 0; }
inline uint32_t IndicesOf(const uint8_t *base, uint32_t indices) { return indices ? Get32(base, indices + 48) : 0; }
inline uint32_t ShaderOf(const uint8_t *base, uint32_t shader) { return shader ? Get32(base, shader + 8) : 0; }
inline uint32_t DeclarationOf(const uint8_t *base, uint32_t d) { return d ? Get32(base, d + 8) : 0; }

// A guest address as the GPU has it (D3D's GPU_CONVERT_CPU_TO_GPU_ADDRESS: the E0000000 view lies 4 KB further on).
inline uint32_t GpuAddress(uint32_t va) { return (va & 0x1FFFFFFFu) + (((va >> 20) + 512u) & 0x1000u); }

// A vertex stream: where its vertices are, how many bytes from there, the stride.
struct Stream {
  uint32_t address = 0, bytes = 0, stride = 0;
};
inline Stream StreamOf(const uint8_t *base, uint32_t d3d_buffer, uint32_t offset, uint32_t stride) {
  return {GpuAddress(Get32(base, d3d_buffer + 24) + offset), Get32(base, d3d_buffer + 28) - offset, stride};
}

// The words of a texture's fetch constant that come from the texture alone; `mask`: which bits (the rest is the sampler's).
struct TextureWords {
  uint32_t word[6], mask[6];
};
inline TextureWords TextureOf(const uint8_t *base, uint32_t t) {
  TextureWords r;
  r.word[0] = Get32(base, t + 28), r.mask[0] = ~0x003FFC00u;
  const uint32_t a = Get32(base, t + 32);  // the low 12 bits: format and endianness, kept under the 4 KB step
  r.word[1] = (a & 0x1FFFFFFFu) + (((a >> 20) + 512u) & 0x1000u), r.mask[1] = ~0x00000800u;
  r.word[2] = Get32(base, t + 36), r.mask[2] = ~0u;
  r.word[3] = Get32(base, t + 40), r.mask[3] = ~0x7FF80000u;
  r.word[4] = Get32(base, t + 44), r.mask[4] = 0;  // the levels (0x3FC): limited by the sampler's, see TextureLevels
  const uint32_t m = Get32(base, t + 48);
  r.word[5] = (m & 0x1FFFFE00u) + (((m >> 20) + 512u) & 0x1000u), r.mask[5] = ~0x000001FFu;
  return r;
}

// The levels a texture is sampled from (word 4, bits 2-9): its own, limited by the sampler's first and last one.
inline uint32_t TextureLevels(uint32_t texture_word4, uint32_t sampler_first, uint32_t sampler_last) {
  const uint32_t first = (texture_word4 >> 2) & 15u, last = (texture_word4 >> 6) & 15u;
  return (first > sampler_first ? first : sampler_first) << 2 | (last < sampler_last ? last : sampler_last) << 6;
}

// For the name of the state (mf2_native_device.cpp): render state `state` of the object changes.
void NoteRenderState(uint32_t object, uint32_t state, uint32_t old, uint32_t value);

// The pass's draw loop (sub_88164CC8) binds an item's mesh itself, as what the draw after it takes; Direct3D is told only when it has to
// draw (PayDevice). DrawsOwn: whether that is on, and `object` the engine's device object.
bool DrawsOwn(const uint8_t *base, uint32_t object);
// SetTexture: Direct3D's texture of a slot, kept for our draws only (false: Direct3D has to be told). NoteTexture: it was told.
bool SetTexture(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t slot, uint32_t texture);
void NoteTexture(uint32_t slot, uint32_t texture);
// A render state set on the object: Direct3D is told when a register of its is read (false: now).
bool OweRenderState(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t state);
// Diagnostic (mf2_diag_item_repeat): the pass loop is at this item (40 bytes: its technique record `tech`, 60 bytes, and material record
// `material`, 168 bytes).
void ItemBegin(const uint8_t *base, uint32_t item, uint32_t tech, uint32_t material);
void BindDeclaration(const uint8_t *base, uint32_t declaration);
void BindIndices(uint8_t *base, uint32_t object, uint32_t indices);
void BindStream0(uint8_t *base, uint32_t object, uint32_t buffer, uint32_t offset, uint32_t stride);

}  // namespace mf2::native_device
