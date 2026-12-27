// mf2_nx (2026-12-26, the user: "remove code that needs translation"): Direct3D's setters behind the engine's device object
// (mf2_native_device.h), direct: what SetStreamSource (88163D50), SetIndices (88163C60), SetVertexDeclaration (881620D8),
// SetVertexShader (88168890), SetPixelShader (88168A60) and SetTexture (88167510) leave in the D3DDevice, without the
// recompiled PowerPC code between. The same memory in the end, byte for byte (tested against the game's own functions:
// _claude/native_device_1226/setters_test.cpp).
// Each returns false, with nothing written, in the one case it leaves to the original: the resource it replaces has to be told
// to the command ring (no fence number at + 10908 yet and the resource's mask set).
#pragma once

#include "mf2_native_device.h"

namespace mf2::native_device {

inline uint64_t Get64(const uint8_t *base, uint32_t ea) {
  uint64_t v;
  std::memcpy(&v, base + ea, 8);
  return __builtin_bswap64(v);
}
inline uint32_t Get16(const uint8_t *base, uint32_t ea) {
  uint16_t v;
  std::memcpy(&v, base + ea, 2);
  return __builtin_bswap16(v);
}
// A store marks its page's store card, as the generated code's do.
inline void Put32(uint8_t *base, uint32_t ea, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + ea, &v, 4);
  base[ea >> 12] = 0;
}
inline void Put64(uint8_t *base, uint32_t ea, uint64_t v) {
  v = __builtin_bswap64(v);
  std::memcpy(base + ea, &v, 8);
  base[ea >> 12] = 0;
}
inline void Put8(uint8_t *base, uint32_t ea, uint32_t v) {
  base[ea] = uint8_t(v);
  base[ea >> 12] = 0;
}

enum : uint32_t {
  kDevPending = 0,          // five 64-bit masks
  kDevFenceTag = 10908,     // the number of the fence to come; a resource keeps the last it was used before (+ 8)
  kDevRingMask = 10912,
  kDevSetVertexFetch = 1776, kDevSetDeclaration = 11992, kDevShaderStrides = 12008, kDevSetIndices = 12612,
  kDevSetStreams = 12636, kDevSetStrides = 12704, kDevSetTextures = 12720, kDevSetPixelShader = 12868,
  kDevSetVertexShader = 12872, kDevVsFlags = 10942, kDevConstants = 1152
};

inline bool NeedsRing(const uint8_t *base, uint32_t dev, uint32_t old) {
  return old && !Get32(base, dev + kDevFenceTag) && (Get32(base, dev + kDevRingMask) & Get32(base, old));
}
inline void TagOld(uint8_t *base, uint32_t dev, uint32_t old) {
  if (old)
    if (const uint32_t tag = Get32(base, dev + kDevFenceTag))
      Put32(base, old + 8, tag);
}

inline bool SetStreamDirect(uint8_t *base, uint32_t dev, uint32_t stream, uint32_t buffer, uint32_t offset, uint32_t stride) {
  const uint32_t at = dev + kDevSetStreams + 4 * stream, old = Get32(base, at);
  if (NeedsRing(base, dev, old)) [[unlikely]]
    return false;
  if (buffer) {
    const Stream s = StreamOf(base, buffer, offset, stride);
    const uint32_t fetch = dev + kDevSetVertexFetch + (17 - stream) * 8;
    Put32(base, fetch, s.address);
    Put32(base, fetch + 4, s.bytes);
    Put64(base, dev + kDevPending + 24, Get64(base, dev + kDevPending + 24) | uint64_t(1) << (31 - (95 - stream) / 3));
  }
  TagOld(base, dev, old);
  Put32(base, at, buffer);
  Put8(base, dev + kDevSetStrides + stream, stride >> 2);
  if ((stride >> 2) && (stride >> 2) != base[dev + kDevShaderStrides + stream])
    Put64(base, dev + kDevPending + 16, Get64(base, dev + kDevPending + 16) | 0x80000u);
  return true;
}

inline bool SetIndicesDirect(uint8_t *base, uint32_t dev, uint32_t indices) {
  const uint32_t old = Get32(base, dev + kDevSetIndices);
  if (NeedsRing(base, dev, old)) [[unlikely]]
    return false;
  TagOld(base, dev, old);
  Put32(base, dev + kDevSetIndices, indices);
  return true;
}

inline void SetDeclarationDirect(uint8_t *base, uint32_t dev, uint32_t declaration) {
  Put32(base, dev + kDevSetDeclaration, declaration);
  Put64(base, dev + kDevPending + 16, Get64(base, dev + kDevPending + 16) | 0x80000u);
}

// The constants built into a shader, over the device's (`block`: the shader's own record of them, 0 for none; `mask_at`: the
// pending mask of its float constants). First runs of words, then single words by mask and value.
inline void ShaderConstants(uint8_t *base, uint32_t dev, uint32_t block, uint32_t mask_at) {
  Put64(base, dev + mask_at, Get64(base, dev + mask_at) & ~Get64(base, block));
  if (Get64(base, block + 8))
    Put64(base, dev + kDevPending + 32, Get64(base, dev + kDevPending + 32) | uint64_t(1) << 56);
  uint32_t at = block + 20;
  const uint32_t end = at + Get32(base, block + 16), to = dev + kDevConstants;
  while (at < end) {  // (a list the original steps over)
    const uint32_t n = Get16(base, at + 2);
    at += 4;
    if (!n)
      break;
    at += 4;
  }
  while (at < end) {
    const uint32_t first = Get16(base, at), bytes = Get16(base, at + 2) * 4;
    at += 4;
    if (!bytes)
      break;
    std::memmove(base + to + first, base + at, bytes);
    base[(to + first) >> 12] = 0;
    base[(to + first + bytes - 1) >> 12] = 0;
    at += bytes;
  }
  while (at < end) {
    uint32_t n = Get16(base, at + 2), word = to + Get16(base, at);
    at += 4;
    if (!n)
      break;
    do {
      Put32(base, word, (Get32(base, word) & Get32(base, at)) | Get32(base, at + 4));
      word += 4;
      at += 8;
      n = (n - 2) & 0xFFFFu;
    } while (n);
  }
}

// The record of the constants built into a shader (`kind` 0 vertex, 1 pixel), 0 for none.
inline uint32_t ShaderBlock(const uint8_t *base, uint32_t shader, uint32_t kind) {
  const uint32_t at = shader + (kind ? 40u : 872u), block = shader ? Get32(base, at + 20) : 0;
  return block ? at + block : 0;
}
// Whether these are float constants alone (which the renderer has from the shader itself), no bools or loop counts.
inline bool OnlyFloatConstants(const uint8_t *base, uint32_t block) {
  if (!block)
    return true;
  constexpr uint32_t kFloats = 1920 - kDevConstants, kFloatsEnd = kFloats + 2 * 4096;
  uint32_t at = block + 20;
  const uint32_t end = at + Get32(base, block + 16);
  while (at < end) {
    const uint32_t n = Get16(base, at + 2);
    at += 4;
    if (!n)
      break;
    at += 4;
  }
  while (at < end) {
    const uint32_t first = Get16(base, at), bytes = Get16(base, at + 2) * 4;
    at += 4;
    if (!bytes)
      break;
    if (first < kFloats || first + bytes > kFloatsEnd)
      return false;
    at += bytes;
  }
  while (at < end) {
    const uint32_t n = Get16(base, at + 2), first = Get16(base, at);
    at += 4;
    if (!n)
      break;
    if (first < kFloats || first + n * 2 > kFloatsEnd)
      return false;
    at += n * 4;
  }
  return true;
}

inline bool SetVertexShaderDirect(uint8_t *base, uint32_t dev, uint32_t shader) {
  const uint32_t old = Get32(base, dev + kDevSetVertexShader);
  if (NeedsRing(base, dev, old)) [[unlikely]]
    return false;
  if (shader)
    Put64(base, dev + kDevPending + 16, Get64(base, dev + kDevPending + 16) | 0x80000u);
  TagOld(base, dev, old);
  {  // (the original marks no store card for this one)
    const uint32_t v = __builtin_bswap32(shader);
    std::memcpy(base + dev + kDevSetVertexShader, &v, 4);
  }
  Put8(base, dev + kDevVsFlags, base[dev + kDevVsFlags] & 0x7Fu);
  if (shader)
    if (const uint32_t block = Get32(base, shader + 872 + 20))
      ShaderConstants(base, dev, shader + 872 + block, kDevPending);
  return true;
}

inline bool SetPixelShaderDirect(uint8_t *base, uint32_t dev, uint32_t shader) {
  const uint32_t old = Get32(base, dev + kDevSetPixelShader);
  if (NeedsRing(base, dev, old)) [[unlikely]]
    return false;
  TagOld(base, dev, old);
  Put32(base, dev + kDevSetPixelShader, shader);
  Put64(base, dev + kDevPending + 16, Get64(base, dev + kDevPending + 16) | 0x120000u);
  if (shader)
    if (const uint32_t block = Get32(base, shader + 60))
      ShaderConstants(base, dev, shader + 40 + block, kDevPending + 8);
  return true;
}

// slot: 0-15 pixel, 16-19 vertex; `bit`: the slot's in the pending mask, as the caller has it.
inline bool SetTextureDirect(uint8_t *base, uint32_t dev, uint32_t slot, uint32_t texture, uint64_t bit) {
  const uint32_t at = dev + kDevSetTextures + 4 * slot, old = Get32(base, at), fetch = dev + kDevConstants + 24 * slot;
  if (NeedsRing(base, dev, old)) [[unlikely]]
    return false;
  if (texture) {
    const TextureWords t = TextureOf(base, texture);
    for (uint32_t i = 0; i < 6; ++i)
      if (i != 4)
        Put32(base, fetch + 4 * i, (t.word[i] & t.mask[i]) | (Get32(base, fetch + 4 * i) & ~t.mask[i]));
    Put32(base, fetch + 16, (Get32(base, fetch + 16) & ~0x3FCu) |
                                TextureLevels(t.word[4], base[dev + 12126 + slot], base[dev + 12152 + slot]));
    Put64(base, dev + kDevPending + 24, Get64(base, dev + kDevPending + 24) | bit);
  } else {
    Put32(base, fetch, Get32(base, fetch) & ~3u);
  }
  Put32(base, at, texture);
  TagOld(base, dev, old);
  return true;
}

}  // namespace mf2::native_device
