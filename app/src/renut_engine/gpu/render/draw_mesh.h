// mf2_nx (2026-12-26): the mesh of a draw the engine's device object makes itself (cpu/mf2_native_device.cpp): what it bound, not
// what Direct3D would have made of it in the D3DDevice (which does not have it then). No other header needed: the game's side
// includes it.
#pragma once
#include <cstdint>

namespace renut::gpu {

// Diagnostic (mf2_diag_native_cycle, off): parts of the native draw left out, another every so many frames. 1 siblings, 2 what follows a
// native draw is not looked at again, 4 targets kept bound with textures that change their layout, 8 constant ranges, 16 textures and
// samplers kept from the D3DDevice, 32 texture words taken over from another object.
extern uint32_t g_native_off;

struct DrawMesh {
  uint32_t vertex_shader = 0, pixel_shader = 0;  // Direct3D's objects
  uint32_t declaration = 0;   // likewise
  uint32_t index_buffer = 0;  // likewise
  const uint32_t *textures = nullptr;  // Direct3D's objects, by fetch constant; 0-15 the pixel shader's
  uint32_t stream0_words[2] = {}, stream0_stride = 0, stream0_buffer = 0;  // the fetch constant's words
};

// What is drawn into, where and cut to what, as the engine set it: draws, clears and resolves take it from here. `on`: kept (else it is
// the D3DDevice's, which is told only before something reads it there).
struct NativeOutput {
  bool on = false;
  uint32_t device = 0;  // whose (the loader has one of its own)
  uint32_t surface[5] = {};  // Direct3D's four colour surfaces and the depth surface
  uint32_t scissor[2] = {};  // left and top, right and bottom: x bits 0-14, y bits 16-30
  float viewport[6] = {};    // scale and offset of x, y (the scale negative), z
};
extern NativeOutput g_native_output;

// All else a draw is made of, as the engine set it (cpu/mf2_native_device.cpp keeps it): the renderer's full way takes a draw from here, not
// from the D3DDevice, which is not told. Words are the pipeline key's and the fetch constants' own, made from the engine's states by us.
struct NativeInput {
  uint32_t vertex_shader = 0, pixel_shader = 0, declaration = 0, index_buffer = 0;  // Direct3D's objects
  const uint32_t *textures = nullptr;                                               // likewise, by fetch constant
  uint32_t fetch[32][6] = {};         // make_textures
  uint32_t stream_words[16][2] = {};  // make_streams: address, bytes and endianness
  uint32_t stream_stride[16] = {}, stream_buffer[16] = {};
  // make_states (`states`: a number for each time they were made anew)
  uint32_t states = 0;
  uint32_t depth_control = 0, color_control = 0, mode_control = 0, vte_control = 0, blend_control = 0, color_mask = 0;
  uint32_t stencil_ref_mask = 0, stencil_ref_mask_bf = 0, aa_mask = 0, half_pixel = 0, point_size = 0, point_min_max = 0;
  uint32_t clip_control = 0;  // the planes on, a bit each
  float blend[4] = {}, alpha_ref = 0.0f, bias_scale = 0.0f, bias_offset = 0.0f;
  void (*make_states)() = nullptr;
  bool (*make_textures)(uint32_t slots) = nullptr;
  void (*make_streams)() = nullptr;
  void (*name)(uint32_t primitive, uint64_t &name, uint64_t &base) = nullptr;
  void (*tell_device)() = nullptr;  // brings the D3DDevice up to it (a draw that cannot be made from here, and the check)
};
extern NativeInput g_native_input;
// Whether a draw on this D3DDevice is made from the two.
bool NativeInputReady(uint32_t device_va);
// Draws made from a D3DDevice still, since the start: the game's, and others' (the loader's).
extern uint64_t g_device_draws[2];

// An indexed draw in the place of Direct3D's (backend/queued.cpp). `name`: its state's; `base`: the same without its textures. False: not made (no
// renderer yet), Direct3D's has to.
bool NativePassDraw(uint32_t device_va, uint32_t primitive, int32_t base_vertex, uint32_t start_index, uint32_t count, uint64_t name,
                    uint64_t base, const DrawMesh &mesh);
// What a coming native draw reads first, asked for ahead (hints): its mesh's entry and index buffer; its state's entry.
void NativeMeshAhead(const DrawMesh &mesh, uint32_t start_index, uint32_t count);
void NativeStateAhead(uint64_t name);
// Float constants the engine set (already in the D3DDevice): the next native draw pushes the range as it is. False: Direct3D's marks
// have to be made. OwedRanges: the ranges no draw took, marked in the D3DDevice, before a draw Direct3D's way.
bool NativeConstantRange(uint32_t device_va, bool pixel, uint32_t first, uint32_t count);
void NativeOwedRanges(uint32_t device_va);
void NativeRangeGroups(uint64_t &vs, uint64_t &ps);  // their groups of four, as Direct3D's marks
// The texture slots two shaders (Direct3D's objects) sample, a bit each. ~0: not known (yet), or no direct drawing.
uint32_t NativeSampledSlots(uint32_t vs_va, uint32_t ps_va);

}  // namespace renut::gpu
