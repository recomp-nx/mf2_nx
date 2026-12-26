// mf2_nx (2026-12-15, mf2_smaa, the user's request: "remove msaa and implement smaa" from renut_nx_ultimate_base): SMAA
// 1x on Mafia II's finished 3D picture.
//
// Mafia II draws its scene, the bloom, then its final pass (render/draw.cpp kEdgeAaPs, F9D459B5: the colour grade and
// the game's own edge AA, which is off with SMAA: mf2_edge_aa) into the scene's colour target, then the HUD into that
// same target, then resolves it to the front buffer. SMAA runs right after the final pass: the whole 3D picture is there,
// tone-mapped and graded (gamma space: what SMAA's luma edge detection is made for), and nothing of the HUD yet, so the
// HUD and its text stay as they are. The passes are renut_nx_ultimate_base's (its render/smaa.cpp and
// shaders/host/smaa_*.hlsl; here shaders/deko3d/smaa_*_ps.glsl, made by tools/smaa_glsl.py from SMAA.hlsl's GLSL
// path; Jimenez, Echevarria, Masia, Navarro, Gutierrez, MIT: app/thirdparty/smaa):
//   1. edges: the target read once a pixel (five texels; four with mf2_smaa_quad_edges, off: the horizontal neighbour
//      in the pixel's 2x2 quad from the fine derivative); out come the luma edges (R8G8), a copy of the pixel ('src',
//      which the blend pass reads while it writes the target) and a depth mask (D16): 1 on edge pixels, 0.5 on pixels
//      the blend pass can change without an edge of their own, 0 elsewhere (and outside the part dynamic resolution
//      drew this frame, whose edge the right and bottom neighbours are clamped to);
//   2. blending weights into 'weights' (RGBA8, cleared to 0): depth test LESS at 0.75, so only the edge pixels run the
//      shader (its result is 0 everywhere else, which the clear gives); SMAA's medium or high preset (mf2_smaa_quality);
//   3. neighbourhood blending of src with the weights into the target, depth test LESS at 0.25: only the pixels it can
//      change; the others keep what the final pass wrote, which is what the blend would write there. Red, green and
//      blue (the target keeps its alpha).
// One barrier call before each pass. The textures are made at the target's host size on first use (and again when it
// changes); the area and search textures are uploaded once. Recorded with the utility layout, its bindless tables and
// push block (as render/fsr1.cpp); the caller binds the game's targets and state again. Switch only (GLSL host shaders).
#include "renut_engine/gpu/render/smaa.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <unordered_map>

#include <plume_render_interface.h>
#include <rex/cvar.h>

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/gpu_profile.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/surfaces.h"
#include "renut_engine/gpu/render/textures.h"

REXCVAR_DEFINE_BOOL(mf2_smaa, false, "Game/Enhancements",
                    "SMAA 1x (the boot menu's Anti-aliasing \"SMAA\"; Jimenez et al.'s SMAA, MIT: app/thirdparty/smaa) on "
                    "the game's 3D picture right after its final pass (the colour grade, its own edge AA off), before the "
                    "HUD is drawn over it: luma edges, blending weights, neighbourhood blending at the scene's size "
                    "(render/smaa.cpp)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(mf2_smaa_quality, 1, "Game/Enhancements",
                     "mf2_smaa's preset: 1 = SMAA's medium (8 search steps, no diagonal or corner detection), 2 = high "
                     "(16 search steps, diagonal search of 8, corner rounding 25: smoother diagonals, more GPU time)")
    .range(1, 2)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// renut_nx_ultimate_base's sasrt_gpu_smaa_quad_edges (on there: 16 comparisons on its console, 0 pixels different from
// SMAA itself; its edge pass 0.93-0.99 -> 0.78-0.87 ms a frame, its passes reading bound textures). Off here: exact on
// this console too (mf2_diag_smaa_quad_verify, 11 frames of three cars: no pixel marked), but slower with the bindless
// textures our passes read: the edge pass 1.64 ms a frame against 1.56 (the Carcyclopedia, runs smaa1 and smaa3q).
REXCVAR_DEFINE_BOOL(mf2_smaa_quad_edges, false, "Game/Enhancements",
                    "SMAA's edge pass reads four texels a pixel instead of five: the step to the horizontal neighbour in "
                    "the pixel's own 2x2 quad comes from the fine derivative of the luma (the same subtraction, bit for "
                    "bit on the console's GPU). The same edges, copy and mask; mf2_diag_smaa_quad_verify checks it")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_smaa_quad_verify, false, "Game/Diagnostics",
                    "Diagnostic: SMAA's edges with five texels, and a pixel whose in-quad horizontal step from the fine "
                    "derivative differs from the fetched one drawn magenta (none: mf2_smaa_quad_edges is exact)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_DOUBLE(mf2_smaa_threshold, 0.1, "Game/Enhancements",
                      "mf2_smaa's luma edge threshold (SMAA's presets: 0.15 low, 0.1 medium and high, 0.05 ultra): lower "
                      "finds more edges (and softens more texture detail)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

#if defined(PLUME_DEKO3D)

#include "../../../../thirdparty/smaa/AreaTex.h"
#include "../../../../thirdparty/smaa/SearchTex.h"

#include "host_shaders/fullscreen_vs.deko3d.h"
#include "host_shaders/smaa_blend_ps.deko3d.h"
#include "host_shaders/smaa_edge_ps.deko3d.h"
#include "host_shaders/smaa_edge_quad_ps.deko3d.h"
#include "host_shaders/smaa_edge_quad_verify_ps.deko3d.h"
#include "host_shaders/smaa_weights_high_ps.deko3d.h"
#include "host_shaders/smaa_weights_ps.deko3d.h"

namespace renut::gpu {
namespace {

constexpr plume::RenderFormat kEdgesFormat = plume::RenderFormat::R8G8_UNORM;
constexpr plume::RenderFormat kWeightsFormat = plume::RenderFormat::R8G8B8A8_UNORM;
constexpr plume::RenderFormat kMaskFormat = plume::RenderFormat::D16_UNORM;
// The mask: 1 on edge pixels, 0.5 on pixels only the blend can change, 0 elsewhere (the edge pass writes every pixel).
// The masked passes draw at one depth (the viewport's depth range) with the test LESS.
constexpr float kWeightsDepth = 0.75f;  // passes 1: the edge pixels
constexpr float kBlendDepth = 0.25f;    // passes 1 and 0.5: every pixel the blend can change

enum class DepthUse { WriteAlways, TestLess };

// A texture of the passes: the image, its sampled view and bindless slot (colour), its layout.
struct PassTexture {
  std::unique_ptr<plume::RenderTexture> texture;
  std::unique_ptr<plume::RenderTextureView> view;
  uint32_t slot = kInvalidDescriptor;
  plume::RenderTextureLayout layout = plume::RenderTextureLayout::UNKNOWN;

  void Release() {
    if (slot != kInvalidDescriptor)
      Video::FreeTextureSlotLocked(slot);
    slot = kInvalidDescriptor;
    if (view)
      Video::RetireLocked(std::move(view));
    if (texture)
      Video::RetireLocked(std::move(texture));
    layout = plume::RenderTextureLayout::UNKNOWN;
  }
};

using PipelineMap = std::unordered_map<uint32_t, std::unique_ptr<plume::RenderPipeline>>;  // by the target's format

struct Smaa {
  bool failed = false;  // a shader, pipeline or lookup texture could not be made: SMAA stays off
  uint64_t retry_frame = 0;  // its textures could not be made: tried again then
  std::unique_ptr<plume::RenderShader> vs, edge_ps, weights_ps, blend_ps;
  std::unique_ptr<plume::RenderPipeline> weights_pipeline;
  PipelineMap edge_pipelines, blend_pipelines;
  PassTexture area, search;
  bool lookup_uploaded = false;
  // At the target's host size and format.
  uint32_t width = 0, height = 0;
  plume::RenderFormat format = plume::RenderFormat::UNKNOWN;
  PassTexture src, edges, weights, mask;
  std::unique_ptr<plume::RenderFramebuffer> edge_framebuffer, weights_framebuffer;
  // The blend pass's framebuffer: the target with the mask, for the surface and generation it was made for.
  std::unique_ptr<plume::RenderFramebuffer> target_framebuffer;
  const HostSurface *target_surface = nullptr;
  uint64_t target_generation = 0;
  const plume::RenderTexture *target_texture = nullptr;
  uint64_t last_frame = UINT64_MAX;
  uint64_t runs = 0;
};
Smaa g_smaa;

// The transitions of one point of the passes, recorded as one barriers() call.
struct Barriers {
  plume::RenderTextureBarrier list[6];
  uint32_t count = 0;
  void Add(PassTexture &t, plume::RenderTextureLayout layout) {
    if (t.layout != layout) {
      list[count++] = plume::RenderTextureBarrier(t.texture.get(), layout);
      t.layout = layout;
    }
  }
  void Add(HostSurface *surface, plume::RenderTextureLayout layout) {
    if (surface->layout != layout) {
      list[count++] = plume::RenderTextureBarrier(surface->texture.get(), layout);
      surface->layout = layout;
    }
  }
  void Record(plume::RenderCommandList *cmd, plume::RenderBarrierStages stage = plume::RenderBarrierStage::GRAPHICS) {
    if (count)
      cmd->barriers(stage, nullptr, 0, list, count);
    count = 0;
  }
};

std::unique_ptr<plume::RenderPipeline> MakePipeline(VideoState &s, plume::RenderShader *ps,
                                                    const plume::RenderFormat *formats, uint32_t count, bool rgb_only,
                                                    DepthUse depth, const char *name) {
  plume::RenderGraphicsPipelineDesc desc;
  desc.pipelineLayout = s.utility_layout.get();
  desc.vertexShader = g_smaa.vs.get();
  desc.pixelShader = ps;
  desc.primitiveTopology = plume::RenderPrimitiveTopology::TRIANGLE_LIST;
  desc.cullMode = plume::RenderCullMode::NONE;
  desc.renderTargetCount = count;
  for (uint32_t i = 0; i < count; ++i) {
    desc.renderTargetFormat[i] = formats[i];
    desc.renderTargetBlend[i] = plume::RenderBlendDesc::Copy();
  }
  if (rgb_only)
    desc.renderTargetBlend[0].renderTargetWriteMask =
        uint8_t(plume::RenderColorWriteEnable::RED) | uint8_t(plume::RenderColorWriteEnable::GREEN) |
        uint8_t(plume::RenderColorWriteEnable::BLUE);
  desc.depthTargetFormat = kMaskFormat;
  desc.depthEnabled = true;
  desc.depthWriteEnabled = depth == DepthUse::WriteAlways;
  desc.depthFunction = depth == DepthUse::WriteAlways ? plume::RenderComparisonFunction::ALWAYS
                                                      : plume::RenderComparisonFunction::LESS;
  std::unique_ptr<plume::RenderPipeline> pipeline = s.device->createGraphicsPipeline(desc);
  if (pipeline)
    pipeline->setName(name);
  return pipeline;
}

bool Fail(const char *what) {
  g_smaa.failed = true;
  RGPU_WARN("[smaa] {} could not be made: SMAA stays off", what);
  return false;
}

bool MakeShaders(VideoState &s) {
  Smaa &m = g_smaa;
  m.vs = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(fullscreen_vs), "fullscreen_vs");
  // The four-texel edge pass (mf2_smaa_quad_edges), its diagnostic (mf2_diag_smaa_quad_verify), or the five-texel one.
  if (REXCVAR_GET(mf2_diag_smaa_quad_verify))
    m.edge_ps =
        CreateHostShader(s.device.get(), RENUT_HOST_SHADER(smaa_edge_quad_verify_ps), "smaa_edge_quad_verify_ps");
  else if (REXCVAR_GET(mf2_smaa_quad_edges))
    m.edge_ps = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(smaa_edge_quad_ps), "smaa_edge_quad_ps");
  if (!m.edge_ps)
    m.edge_ps = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(smaa_edge_ps), "smaa_edge_ps");
  m.weights_ps = REXCVAR_GET(mf2_smaa_quality) >= 2
                     ? CreateHostShader(s.device.get(), RENUT_HOST_SHADER(smaa_weights_high_ps), "smaa_weights_high_ps")
                     : CreateHostShader(s.device.get(), RENUT_HOST_SHADER(smaa_weights_ps), "smaa_weights_ps");
  m.blend_ps = CreateHostShader(s.device.get(), RENUT_HOST_SHADER(smaa_blend_ps), "smaa_blend_ps");
  if (!m.vs || !m.edge_ps || !m.weights_ps || !m.blend_ps)
    return Fail("its shaders");
  m.weights_pipeline =
      MakePipeline(s, m.weights_ps.get(), &kWeightsFormat, 1, false, DepthUse::TestLess, "renut SMAA weights");
  if (!m.weights_pipeline)
    return Fail("its weights pipeline");
  return true;
}

// A colour texture drawn into and sampled ('slot'), or the depth mask (no slot).
bool MakeTexture(VideoState &s, PassTexture &t, uint32_t width, uint32_t height, plume::RenderFormat format,
                 const char *name) {
  t.Release();
  const bool depth = format == kMaskFormat;
  t.texture = s.device->createTexture(depth ? plume::RenderTextureDesc::DepthTarget(width, height, format)
                                            : plume::RenderTextureDesc::ColorTarget(width, height, format));
  if (!t.texture)
    return false;
  t.texture->setName(name);
  if (depth)
    return true;
  t.view = t.texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(format));
  if (!t.view)
    return false;
  t.slot = Video::AllocateTextureSlotLocked();
  if (t.slot == kInvalidDescriptor)
    return false;
  Video::SetTextureSlotLocked(t.slot, t.texture.get(), t.view.get());
  return true;
}

// A sampled texture filled by a copy (the lookup textures): no framebuffer.
bool MakeLookup(VideoState &s, PassTexture &t, uint32_t width, uint32_t height, plume::RenderFormat format,
                const char *name) {
  t.Release();
  t.texture = s.device->createTexture(plume::RenderTextureDesc::Texture2D(width, height, 1, format));
  if (!t.texture)
    return false;
  t.texture->setName(name);
  t.view = t.texture->createTextureView(plume::RenderTextureViewDesc::Texture2D(format));
  if (!t.view)
    return false;
  t.slot = Video::AllocateTextureSlotLocked();
  if (t.slot == kInvalidDescriptor)
    return false;
  Video::SetTextureSlotLocked(t.slot, t.texture.get(), t.view.get());
  return true;
}

std::unique_ptr<plume::RenderFramebuffer> MakeFramebuffer(VideoState &s, std::initializer_list<plume::RenderTexture *> colors,
                                                          plume::RenderTexture *depth) {
  const plume::RenderTexture *targets[4] = {};
  uint32_t count = 0;
  for (plume::RenderTexture *c : colors)
    targets[count++] = c;
  return s.device->createFramebuffer(plume::RenderFramebufferDesc(targets, count, depth));
}

// SMAA's area (160 x 560, R8G8) and search (64 x 16, R8) textures, once. Rows padded to 256 bytes.
bool UploadLookups(VideoState &s) {
  plume::RenderCommandList *cmd = s.command_list;
  struct Lookup {
    PassTexture &t;
    const unsigned char *bytes;
    uint32_t width, height, texel_bytes;
    plume::RenderFormat format;
  };
  const Lookup lookups[] = {
      {g_smaa.area, areaTexBytes, AREATEX_WIDTH, AREATEX_HEIGHT, 2, plume::RenderFormat::R8G8_UNORM},
      {g_smaa.search, searchTexBytes, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1, plume::RenderFormat::R8_UNORM},
  };
  cmd->setFramebuffer(nullptr);
  for (const Lookup &l : lookups) {
    const uint32_t row = l.width * l.texel_bytes;
    const uint32_t pitch = (row + 255u) & ~255u;
    UploadAllocation staging = s.uploads[s.frame].Allocate(uint64_t(pitch) * l.height, 512);
    if (!staging)
      return false;
    auto *dst = static_cast<uint8_t *>(staging.cpu);
    for (uint32_t y = 0; y < l.height; ++y)
      std::memcpy(dst + size_t(y) * pitch, l.bytes + size_t(y) * row, row);
    Barriers b;
    b.Add(l.t, plume::RenderTextureLayout::COPY_DEST);
    b.Record(cmd, plume::RenderBarrierStage::COPY);
    cmd->copyTextureRegion(plume::RenderTextureCopyLocation::Subresource(l.t.texture.get(), 0, 0),
                           plume::RenderTextureCopyLocation::PlacedFootprint(staging.ref.ref, l.format, l.width,
                                                                             l.height, 1, pitch / l.texel_bytes,
                                                                             staging.ref.offset),
                           0, 0, 0, nullptr);
    b.Add(l.t, plume::RenderTextureLayout::SHADER_READ);
    b.Record(cmd);
  }
  return true;
}

bool Prepare(VideoState &s, HostSurface *surface, uint32_t width, uint32_t height) {
  Smaa &m = g_smaa;
  if (TextureFrameLocked() < m.retry_frame)
    return false;
  if (!m.vs && !MakeShaders(s))
    return false;
  if (!m.area.texture &&
      (!MakeLookup(s, m.area, AREATEX_WIDTH, AREATEX_HEIGHT, plume::RenderFormat::R8G8_UNORM, "renut SMAA area") ||
       !MakeLookup(s, m.search, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, plume::RenderFormat::R8_UNORM, "renut SMAA search")))
    return Fail("the lookup textures");
  if (!m.lookup_uploaded) {
    if (!UploadLookups(s))
      return false;  // the upload ring is full this frame: the next one
    m.lookup_uploaded = true;
  }
  if (m.width != width || m.height != height || m.format != surface->format || !m.src.texture) {
    m.width = width;
    m.height = height;
    m.format = surface->format;
    if (m.edge_framebuffer)
      Video::RetireLocked(std::move(m.edge_framebuffer));
    if (m.weights_framebuffer)
      Video::RetireLocked(std::move(m.weights_framebuffer));
    if (m.target_framebuffer)
      Video::RetireLocked(std::move(m.target_framebuffer));  // it names the old mask
    m.target_surface = nullptr;
    m.target_texture = nullptr;
    if (!MakeTexture(s, m.src, width, height, surface->format, "renut SMAA source") ||
        !MakeTexture(s, m.edges, width, height, kEdgesFormat, "renut SMAA edges") ||
        !MakeTexture(s, m.weights, width, height, kWeightsFormat, "renut SMAA weights") ||
        !MakeTexture(s, m.mask, width, height, kMaskFormat, "renut SMAA mask")) {
      // Out of memory for a moment, most likely: frames without SMAA for 60 frames, then tried again.
      m.src.Release();
      m.edges.Release();
      m.weights.Release();
      m.mask.Release();
      m.width = m.height = 0;
      m.retry_frame = TextureFrameLocked() + 60;
      static uint32_t retry_logged = 0;
      if (retry_logged++ < 16)
        RGPU_WARN("[smaa] its textures could not be made ({}x{}): SMAA left out for 60 frames, then tried again",
                  width, height);
      return false;
    }
    m.edge_framebuffer = MakeFramebuffer(s, {m.edges.texture.get(), m.src.texture.get()}, m.mask.texture.get());
    m.weights_framebuffer = MakeFramebuffer(s, {m.weights.texture.get()}, m.mask.texture.get());
    if (!m.edge_framebuffer || !m.weights_framebuffer)
      return Fail("its framebuffers");
    RGPU_INFO("[smaa] textures made for {}x{} (format {}), {} preset, threshold {:.3f}, edges {}", width, height,
              uint32_t(surface->format), REXCVAR_GET(mf2_smaa_quality) >= 2 ? "high" : "medium",
              REXCVAR_GET(mf2_smaa_threshold),
              REXCVAR_GET(mf2_diag_smaa_quad_verify) ? "five texels, the quad steps checked (magenta: different)"
              : REXCVAR_GET(mf2_smaa_quad_edges)     ? "four texels (the quad step)"
                                                     : "five texels");
  }
  const uint32_t key = uint32_t(surface->format);
  if (!m.blend_pipelines[key]) {
    const plume::RenderFormat edge_formats[] = {kEdgesFormat, surface->format};
    m.edge_pipelines[key] =
        MakePipeline(s, m.edge_ps.get(), edge_formats, 2, false, DepthUse::WriteAlways, "renut SMAA edges");
    m.blend_pipelines[key] =
        MakePipeline(s, m.blend_ps.get(), &surface->format, 1, true, DepthUse::TestLess, "renut SMAA blend");
    if (!m.edge_pipelines[key] || !m.blend_pipelines[key])
      return Fail("its pipelines for the target's format");
  }
  // The target with the mask: kept while the surface, its generation and its image stay the same.
  if (!m.target_framebuffer || m.target_surface != surface || m.target_generation != surface->generation ||
      m.target_texture != surface->texture.get()) {
    if (m.target_framebuffer)
      Video::RetireLocked(std::move(m.target_framebuffer));
    m.target_framebuffer = MakeFramebuffer(s, {surface->texture.get()}, m.mask.texture.get());
    m.target_surface = m.target_framebuffer ? surface : nullptr;
    m.target_generation = surface->generation;
    m.target_texture = surface->texture.get();
    if (!m.target_framebuffer)
      return false;
  }
  return true;
}

void Draw(plume::RenderCommandList *cmd, plume::RenderFramebuffer *framebuffer, plume::RenderPipeline *pipeline,
          const UtilityPush &push, uint32_t width, uint32_t height, float depth = -1.0f) {
  cmd->setFramebuffer(framebuffer);
  cmd->setViewports(depth < 0.0f ? plume::RenderViewport(0.0f, 0.0f, float(width), float(height))
                                 : plume::RenderViewport(0.0f, 0.0f, float(width), float(height), depth, depth));
  cmd->setScissors(plume::RenderRect(0, 0, int32_t(width), int32_t(height)));
  cmd->setPipeline(pipeline);
  cmd->setGraphicsPushConstants(0, &push, 0, sizeof(push));
  cmd->drawInstanced(3, 1, 0, 0);
}

}  // namespace

bool SmaaOn() {
  static const bool on = REXCVAR_GET(mf2_smaa);
  return on && !g_smaa.failed;
}

bool SmaaRunLocked(HostSurface *surface) {
  VideoState &s = State();
  Smaa &m = g_smaa;
  if (!SmaaOn() || !surface || surface->depth || !surface->texture ||
      surface->samples != plume::RenderSampleCount::COUNT_1 ||
      (surface->format != plume::RenderFormat::R8G8B8A8_UNORM &&
       surface->format != plume::RenderFormat::B8G8R8A8_UNORM &&
       surface->format != plume::RenderFormat::R10G10B10A2_UNORM &&
       surface->format != plume::RenderFormat::R16G16B16A16_FLOAT))
    return false;
  // Once a frame: a second final pass in the same frame would soften the picture twice.
  const uint64_t frame = TextureFrameLocked();
  if (m.last_frame == frame)
    return false;
  // The passes over the target's whole host texture; with dynamic resolution only its top-left part is drawn this
  // frame, which the edge pass alone works on (the rest gets no edges, so the next passes leave it).
  const uint32_t width = surface->scale.Size(surface->width);
  const uint32_t height = surface->scale.Size(surface->height);
  const uint32_t drawn_width = std::min(width, surface->scale.DrawnSize(surface->width));
  const uint32_t drawn_height = std::min(height, surface->scale.DrawnSize(surface->height));
  if (!width || !height || width > 0xFFFF || height > 0xFFFF || !s.command_list ||
      !Prepare(s, surface, width, height))
    return false;
  const uint32_t surface_slot = SurfaceSampleSlotLocked(surface);
  if (surface_slot == kInvalidDescriptor)
    return false;
  m.last_frame = frame;
  static const uint32_t kEdgesLabel = gpu_profile::Label("SMAA edges");
  static const uint32_t kWeightsLabel = gpu_profile::Label("SMAA weights");
  static const uint32_t kBlendLabel = gpu_profile::Label("SMAA blend");
  plume::RenderCommandList *cmd = s.command_list;
  const uint32_t key = uint32_t(surface->format);

  cmd->setGraphicsPipelineLayout(s.utility_layout.get());
  cmd->setGraphicsDescriptorSet(s.texture_set.get(), 0);
  cmd->setGraphicsDescriptorSet(s.sampler_set.get(), 1);

  // SMAA_RT_METRICS from scale and translate (the GLSL's).
  UtilityPush base{};
  base.scale[0] = 1.0f / float(width);
  base.scale[1] = 1.0f / float(height);
  base.translate[0] = float(width);
  base.translate[1] = float(height);
  base.sampler_index = kLinearClampSamplerSlot;

  // 1. Edges, the copy and the mask, from the target the final pass just wrote (every pixel: no clears).
  gpu_profile::Mark(s, kEdgesLabel);
  Barriers b;
  b.Add(surface, plume::RenderTextureLayout::SHADER_READ);
  b.Add(m.edges, plume::RenderTextureLayout::COLOR_WRITE);
  b.Add(m.src, plume::RenderTextureLayout::COLOR_WRITE);
  b.Add(m.mask, plume::RenderTextureLayout::DEPTH_WRITE);
  b.Record(cmd);
  UtilityPush edge = base;
  edge.texture_index = surface_slot;
  edge.sampler_index = kPointClampSamplerSlot;  // the edge pass's point samples
  static const float threshold = float(REXCVAR_GET(mf2_smaa_threshold));
  edge.param0 = threshold;
  edge.param1 = std::bit_cast<float>(drawn_width | (drawn_height << 16));
  Draw(cmd, m.edge_framebuffer.get(), m.edge_pipelines[key].get(), edge, width, height);

  // 2. Blending weights on the edge pixels (the rest stay as cleared: 0).
  gpu_profile::Mark(s, kWeightsLabel);
  b.Add(m.edges, plume::RenderTextureLayout::SHADER_READ);
  b.Add(m.weights, plume::RenderTextureLayout::COLOR_WRITE);
  b.Record(cmd);
  cmd->setFramebuffer(m.weights_framebuffer.get());
  cmd->clearColor(0, plume::RenderColor(0.0f, 0.0f, 0.0f, 0.0f));
  UtilityPush weights = base;
  weights.texture_index = m.edges.slot;
  weights.param0 = std::bit_cast<float>(m.area.slot);
  weights.param1 = std::bit_cast<float>(m.search.slot);
  Draw(cmd, m.weights_framebuffer.get(), m.weights_pipeline.get(), weights, width, height, kWeightsDepth);

  // 3. Neighbourhood blending of src into the game's target, on the pixels it can change.
  gpu_profile::Mark(s, kBlendLabel);
  b.Add(m.weights, plume::RenderTextureLayout::SHADER_READ);
  b.Add(m.src, plume::RenderTextureLayout::SHADER_READ);
  b.Add(surface, plume::RenderTextureLayout::COLOR_WRITE);
  b.Record(cmd);
  UtilityPush blend = base;
  blend.texture_index = m.src.slot;
  blend.param0 = std::bit_cast<float>(m.weights.slot);
  Draw(cmd, m.target_framebuffer.get(), m.blend_pipelines[key].get(), blend, width, height, kBlendDepth);

  ++surface->writes;  // mf2_renut_resolve_skip: the target changed
  if (m.runs++ == 0)
    RGPU_INFO("[smaa] first frame: on the final pass's {}x{} target ({}x{} drawn)", width, height, drawn_width,
              drawn_height);
  return true;
}

}  // namespace renut::gpu

#else  // !PLUME_DEKO3D

namespace renut::gpu {
bool SmaaOn() {
  return false;
}
bool SmaaRunLocked(HostSurface *) {
  return false;
}
}  // namespace renut::gpu

#endif
