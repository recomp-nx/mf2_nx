// mf2 (2026-12-05): see flat_probe.h.
#include "renut_engine/gpu/render/flat_probe.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>

#include "renut_engine/gpu/backend/backend.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/log.h"
#include <cmath>
#include "renut_engine/gpu/render/dynamic_resolution.h"  // mf2 (2026-12-10): DrsSpikeLogging

REXCVAR_DEFINE_BOOL(mf2_diag_flat_probe, false, "Game/Diagnostics",
                    "Diagnostic (2026-12-05): the middle row of each resolve destination, early upscale output and the "
                    "front buffer read back by the GPU; a frame whose front buffer row is one flat value is logged with "
                    "all its probes ([flat]). Slower (a copy and two full barriers a probe)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

extern std::atomic<uint64_t> g_mf2_draws;  // render/draw.cpp

namespace renut::gpu {
namespace {

constexpr uint32_t kMaxProbes = 64;
constexpr uint32_t kMaxRow = 1280;
constexpr uint32_t kMaxTexel = 16;
constexpr uint64_t kStride = uint64_t(kMaxRow) * kMaxTexel;

struct Probe {
  char kind = 0;
  uint32_t va = 0, width = 0, height = 0, texel = 0, count = 0;
  uint64_t draws = 0;
};
struct DrawNote {
  uint64_t draws = 0, vs = 0, ps = 0;
  uint32_t target = 0, textures[4] = {};
  float viewport[4] = {};
  int32_t scissor[4] = {};
  const void *surface = nullptr;
  uint64_t generation = 0;
  uint32_t count = 0;
  bool up = false;
  uint32_t stride = 0;
  uint8_t vertex[80] = {};
  uint8_t constants[128] = {};  // vs c0-c3, ps c0-c3, as the guest's big-endian words
  bool has_constants = false;
  std::string texture;  // the first texture's host texture, as noted
  const void *pipeline = nullptr;
  uint32_t reserved = 0;
};
struct SlotProbes {
  std::unique_ptr<plume::RenderBuffer> buffer;
  std::vector<Probe> probes;
  std::vector<DrawNote> draws;
};
std::string Hex(const uint8_t *p, size_t n) {
  std::string s;
  for (size_t i = 0; i < n; ++i)
    s += fmt::format("{:02X}{}", p[i], (i & 3) == 3 && i + 1 < n ? " " : "");
  return s;
}
// The draws between the probe before the frame's first flat one and that one (40 at most).
std::string DrawsBefore(const SlotProbes &sp, size_t flat_index) {
  const uint64_t to = sp.probes[flat_index].draws;
  size_t prev = flat_index;
  while (prev > 0 && (sp.probes[prev - 1].kind == 'B' || sp.probes[prev - 1].kind == 'A' || sp.probes[prev - 1].kind == 'W'))
    --prev;
  const uint64_t from = prev ? sp.probes[prev - 1].draws : 0;
  const uint64_t first = sp.probes.front().draws;
  std::string out;
  uint32_t n = 0;
  for (const DrawNote &d : sp.draws) {
    if (d.draws <= from || d.draws > to || n++ >= 40)
      continue;
    out += fmt::format(" [d{} vs {:016X} ps {:016X} rt {:08X} tex {:08X} {:08X} {:08X} {:08X} vp {},{} {}x{} sc {},{}-{},{} "
                       "surf {} g{} n{} {}stride {} v {}]",
                       d.draws - first, d.vs, d.ps, d.target, d.textures[0], d.textures[1], d.textures[2], d.textures[3],
                       d.viewport[0], d.viewport[1], d.viewport[2], d.viewport[3], d.scissor[0], d.scissor[1],
                       d.scissor[2], d.scissor[3], d.surface, d.generation, d.count, d.up ? "UP " : "", d.stride,
                       Hex(d.vertex, sizeof(d.vertex)));
    if (!d.texture.empty())
      out += " t0 " + d.texture;
    out += fmt::format(" pipeline {} reserved {:08X}", d.pipeline, d.reserved);
    if (d.has_constants) {
      out += " consts";
      for (int i = 0; i < 32; ++i) {
        uint32_t w = uint32_t(d.constants[i * 4]) << 24 | uint32_t(d.constants[i * 4 + 1]) << 16 |
                     uint32_t(d.constants[i * 4 + 2]) << 8 | d.constants[i * 4 + 3];
        float f;
        std::memcpy(&f, &w, 4);
        out += fmt::format("{}{:g}", i == 16 ? " | " : " ", f);
      }
    }
  }
  return out;
}
SlotProbes g_slots[kFramesInFlight];
uint64_t g_frames = 0;
uint32_t g_flat_logged = 0, g_dropped = 0;

}  // namespace

bool FlatProbeOnSlow() {
  return REXCVAR_GET(mf2_diag_flat_probe) && IsDeko3D();
}

void FlatProbeLocked(char kind, uint32_t va, plume::RenderTexture *texture, plume::RenderFormat format, uint32_t width,
                     uint32_t height) {
  if (!FlatProbeOn() || !texture || !width || !height || format == plume::RenderFormat::UNKNOWN ||
      plume::RenderFormatIsDepth(format) || plume::RenderFormatBlockWidth(format) != 1)
    return;
  const uint32_t texel = plume::RenderFormatSize(format);
  if (!texel || texel > kMaxTexel)
    return;
  VideoState &s = State();
  plume::RenderCommandList *cmd = s.command_list;
  if (!cmd)
    return;
  SlotProbes &sp = g_slots[s.frame];
  if (sp.probes.size() >= kMaxProbes) {
    ++g_dropped;
    return;
  }
  if (!sp.buffer) {
    sp.buffer = s.device->createBuffer(plume::RenderBufferDesc::ReadbackBuffer(kMaxProbes * kStride));
    if (!sp.buffer)
      return;
  }
  const uint32_t n = std::min(width, kMaxRow);
  const uint32_t x0 = (width - n) / 2, y = height / 2;
  const uint64_t offset = sp.probes.size() * kStride;
  cmd->barriers(plume::RenderBarrierStage::COPY,
                plume::RenderTextureBarrier(texture, plume::RenderTextureLayout::COPY_SOURCE));
  const plume::RenderBox box(int32_t(x0), int32_t(y), int32_t(x0 + n), int32_t(y + 1));
  cmd->copyTextureRegion(plume::RenderTextureCopyLocation::PlacedFootprint(sp.buffer.get(), format, n, 1, 1, n, offset),
                         plume::RenderTextureCopyLocation::Subresource(texture), 0, 0, 0, &box);
  Probe p;
  p.kind = kind;
  p.va = va;
  p.width = width;
  p.height = height;
  p.texel = texel;
  p.count = n;
  p.draws = g_mf2_draws.load(std::memory_order_relaxed);
  sp.probes.push_back(p);
}

void FlatProbeNoteVerticesLocked(bool up, uint32_t stride, const uint8_t *data, uint32_t bytes) {
  if (!FlatProbeOn())
    return;
  SlotProbes &sp = g_slots[State().frame];
  if (sp.draws.empty())
    return;
  DrawNote &d = sp.draws.back();
  d.up = up;
  d.stride = stride;
  if (data)
    std::memcpy(d.vertex, data, std::min<uint32_t>(bytes, sizeof(d.vertex)));
}

void FlatProbeNoteConstantsLocked(const uint8_t *vs_c0_c3, const uint8_t *ps_c0_c3) {
  if (!FlatProbeOn())
    return;
  SlotProbes &sp = g_slots[State().frame];
  if (sp.draws.empty())
    return;
  DrawNote &d = sp.draws.back();
  std::memcpy(d.constants, vs_c0_c3, 64);
  std::memcpy(d.constants + 64, ps_c0_c3, 64);
  d.has_constants = true;
}

// mf2 (2026-12-10): the draws of two frames side by side, index by index: each field that differs, for the first 25
// draws with a difference (the outlier frame of a CPU spike against the frame before).
void DiffDraws(uint64_t frame_a, const std::vector<DrawNote> &a, uint64_t first_a, uint64_t frame_b,
               const std::vector<DrawNote> &b, uint64_t first_b) {
  RGPU_WARN("[diff] frames {} and {}: {} and {} draws noted", frame_a, frame_b, a.size(), b.size());
  uint32_t shown = 0;
  for (size_t i = 0; i < std::min(a.size(), b.size()) && shown < 25; ++i) {
    const DrawNote &x = a[i], &y = b[i];
    std::string d;
    if (x.vs != y.vs) d += fmt::format(" vs {:016X}/{:016X}", x.vs, y.vs);
    if (x.ps != y.ps) d += fmt::format(" ps {:016X}/{:016X}", x.ps, y.ps);
    if (x.target != y.target) d += fmt::format(" target {:08X}/{:08X}", x.target, y.target);
    for (int t = 0; t < 4; ++t)
      if (x.textures[t] != y.textures[t]) d += fmt::format(" tex{} {:08X}/{:08X}", t, x.textures[t], y.textures[t]);
    if (std::memcmp(x.viewport, y.viewport, sizeof(x.viewport)))
      d += fmt::format(" viewport {},{},{},{}/{},{},{},{}", x.viewport[0], x.viewport[1], x.viewport[2], x.viewport[3],
                       y.viewport[0], y.viewport[1], y.viewport[2], y.viewport[3]);
    if (std::memcmp(x.scissor, y.scissor, sizeof(x.scissor)))
      d += fmt::format(" scissor {},{},{},{}/{},{},{},{}", x.scissor[0], x.scissor[1], x.scissor[2], x.scissor[3],
                       y.scissor[0], y.scissor[1], y.scissor[2], y.scissor[3]);
    if (x.pipeline != y.pipeline || x.reserved != y.reserved)
      d += fmt::format(" pipeline {}:{:X}/{}:{:X}", x.pipeline, x.reserved, y.pipeline, y.reserved);
    if (x.count != y.count || x.up != y.up || x.stride != y.stride)
      d += fmt::format(" count {}{} stride {}/{}{} {}", x.count, x.up ? " UP" : "", x.stride, y.count, y.up ? " UP" : "",
                       y.stride);
    if (x.has_constants != y.has_constants || std::memcmp(x.constants, y.constants, sizeof(x.constants)))
      d += " constants(vs c0-c3, ps c0-c3) " + Hex(x.constants, 128) + "/" + Hex(y.constants, 128);
    if (x.up && y.up && std::memcmp(x.vertex, y.vertex, sizeof(x.vertex)))
      d += " vertex " + Hex(x.vertex, 80) + "/" + Hex(y.vertex, 80);
    if (x.texture != y.texture) d += " texture '" + x.texture + "'/'" + y.texture + "'";
    if (!d.empty()) {
      ++shown;
      RGPU_WARN("[diff] draw {}/{}:{}", x.draws - first_a, y.draws - first_b, d);
    }
  }
}

// Every draw of a frame, compactly (draw, pixel shader, target, first two textures), 30 a line.
void LogDraws(const char *what, uint64_t frame, const std::vector<DrawNote> &draws, uint64_t first) {
  std::string line;
  uint32_t n = 0;
  for (const DrawNote &d : draws) {
    line += fmt::format(" [{} {:08X} {:08X} {:08X} {:08X}]", d.draws - first, uint32_t(d.ps >> 32), d.target,
                        d.textures[0], d.textures[1]);
    if (++n % 30 == 0) {
      RGPU_WARN("[flat] frame {} {} draws:{}", frame, what, line);
      line.clear();
    }
  }
  if (!line.empty())
    RGPU_WARN("[flat] frame {} {} draws:{}", frame, what, line);
}

void FlatProbeNotePipelineLocked(const void *pipeline, uint32_t reserved) {
  if (!FlatProbeOn())
    return;
  SlotProbes &sp = g_slots[State().frame];
  if (!sp.draws.empty()) {
    sp.draws.back().pipeline = pipeline;
    sp.draws.back().reserved = reserved;
  }
}

void FlatProbeNoteTextureLocked(std::string text) {
  if (!FlatProbeOn())
    return;
  SlotProbes &sp = g_slots[State().frame];
  if (!sp.draws.empty())
    sp.draws.back().texture = std::move(text);
}

void FlatProbeNoteDrawLocked(uint64_t vs_hash, uint64_t ps_hash, uint32_t target_va, const uint32_t textures[4]) {
  if (!FlatProbeOn())
    return;
  SlotProbes &sp = g_slots[State().frame];
  if (sp.draws.size() >= 2048)
    return;
  DrawNote d;
  d.draws = g_mf2_draws.load(std::memory_order_relaxed);
  d.vs = vs_hash;
  d.ps = ps_hash;
  d.target = target_va;
  for (int i = 0; i < 4; ++i)
    d.textures[i] = textures[i];
  sp.draws.push_back(d);
}

void FlatProbeNoteViewportLocked(const float viewport[4], const int32_t scissor[4], const void *surface,
                                 uint64_t generation, uint32_t count) {
  if (!FlatProbeOn())
    return;
  SlotProbes &sp = g_slots[State().frame];
  if (sp.draws.empty())
    return;
  DrawNote &d = sp.draws.back();
  for (int i = 0; i < 4; ++i) {
    d.viewport[i] = viewport[i];
    d.scissor[i] = scissor[i];
  }
  d.surface = surface;
  d.generation = generation;
  d.count = count;
}

void FlatProbeCollectLocked(uint32_t slot) {
  if (!FlatProbeOn() || slot >= kFramesInFlight)
    return;
  SlotProbes &sp = g_slots[slot];
  if (sp.probes.empty() || !sp.buffer) {
    sp.draws.clear();
    return;
  }
  const auto *data = static_cast<const uint8_t *>(sp.buffer->map());
  if (!data) {
    sp.probes.clear();
    sp.draws.clear();
    return;
  }
  ++g_frames;
  struct Result {
    bool flat = false;
    uint64_t value = 0;
  };
  std::vector<Result> results(sp.probes.size());
  bool front_flat = false, front_seen = false;
  for (size_t i = 0; i < sp.probes.size(); ++i) {
    const Probe &p = sp.probes[i];
    const uint8_t *row = data + i * kStride;
    bool flat = true;
    for (uint32_t t = 1; t < p.count && flat; ++t)
      flat = std::memcmp(row, row + size_t(t) * p.texel, p.texel) == 0;
    uint64_t value = 0;
    std::memcpy(&value, row, std::min<uint32_t>(p.texel, 8));
    results[i] = {flat, value};
    if (p.kind == 'P') {  // the swap chain's image after the scan-out: what the display shows
      front_seen = true;
      front_flat |= flat;
    }
  }
  // mf2 (2026-12-10, the glitched frame of a CPU spike): around each spike of mf2_diag_cpu_spike_ms, every
  // frame's probes with the average byte of each copied row ("[spikeprobe]"; 24 collected frames from the spike, the
  // collection running a frame or two behind), so a frame whose resolve, upscale or front buffer differs from its
  // neighbours shows.
  // mf2 (2026-12-10): every frame's probe averages kept for three frames; a frame whose average of a probe differs
  // from both neighbours' by more than 12 (they agreeing within half that) is logged with both ("[outlier]", 60 at most):
  // the glitched frame of a CPU spike, caught in normal play.
  {
    struct FrameAvg {
      uint64_t frame = 0;
      std::vector<std::pair<uint64_t, double>> probes;  // kind | va << 8, average
      std::string line;
      std::vector<DrawNote> draws;  // the frame's draw notes (2026-12-10: dumped with an outlier)
      uint64_t first = 0;
    };
    static uint32_t dumped_outliers = 0;
    static FrameAvg prev2, prev1;
    static uint32_t outliers = 0;
    FrameAvg now;
    now.frame = g_frames;
    now.draws = sp.draws;
    now.first = sp.probes.front().draws;
    for (size_t i = 0; i < sp.probes.size(); ++i) {
      const Probe &p = sp.probes[i];
      const uint8_t *row = data + i * kStride;
      const size_t bytes = size_t(p.count) * p.texel;
      uint64_t sum = 0;
      for (size_t b = 0; b < bytes; ++b)
        sum += row[b];
      const double avg = bytes ? double(sum) / double(bytes) : 0.0;
      now.probes.push_back({uint64_t(uint8_t(p.kind)) | uint64_t(p.va) << 8, avg});
      now.line += fmt::format(" {}{:08X} {}x{} d{} avg {:.1f};", p.kind, p.va, p.width, p.height,
                              p.draws - sp.probes.front().draws, avg);
    }
    // prev1 is the middle frame: compare it with prev2 and now, probe by probe in order
    if (prev2.frame + 1 == prev1.frame && prev1.frame + 1 == now.frame && outliers < 60 &&
        prev1.probes.size() == prev2.probes.size() && prev1.probes.size() == now.probes.size()) {
      for (size_t i = 0; i < prev1.probes.size(); ++i) {
        if (prev1.probes[i].first != prev2.probes[i].first || prev1.probes[i].first != now.probes[i].first)
          break;
        const double a0 = prev2.probes[i].second, a1 = prev1.probes[i].second, a2 = now.probes[i].second;
        if (std::abs(a1 - a0) > 12.0 && std::abs(a1 - a2) > 12.0 && std::abs(a0 - a2) < std::abs(a1 - a0) / 2) {
          ++outliers;
          RGPU_WARN("[outlier] frame {} probe {} ({:c}{:08X}): {:.1f} between {:.1f} and {:.1f}", prev1.frame, i,
                    char(prev1.probes[i].first & 0xFF), uint32_t(prev1.probes[i].first >> 8), a1, a0, a2);
          RGPU_WARN("[outlier] frame {} (before):{}", prev2.frame, prev2.line);
          RGPU_WARN("[outlier] frame {} (THE ONE):{}", prev1.frame, prev1.line);
          RGPU_WARN("[outlier] frame {} (after):{}", now.frame, now.line);
          // the draw lists of the frame before and of this one (3 such pairs): the first draw whose inputs differ. Only for
          // a frame whose displayed image ('P') differs from both neighbours' by more than 30 (2026-12-10: the glitch's
          // differs by about 80; ordinary changes between frames had used up the three).
          bool display_outlier = false;
          for (size_t j = 0; j < prev1.probes.size(); ++j)
            if (char(prev1.probes[j].first & 0xFF) == 'P') {
              const double p0 = prev2.probes[j].second, p1 = prev1.probes[j].second, p2 = now.probes[j].second;
              display_outlier = std::abs(p1 - p0) > 30.0 && std::abs(p1 - p2) > 30.0;
            }
          if (display_outlier && dumped_outliers++ < 3) {
            LogDraws("(outlier: before)", prev2.frame, prev2.draws, prev2.first);
            LogDraws("(outlier: THE ONE)", prev1.frame, prev1.draws, prev1.first);
            DiffDraws(prev2.frame, prev2.draws, prev2.first, prev1.frame, prev1.draws, prev1.first);
          }
          break;
        }
      }
    }
    prev2 = std::move(prev1);
    prev1 = std::move(now);
  }
  {
    static int spike_left = 0;
    if (DrsSpikeLogging() && spike_left <= 0)
      spike_left = 24;
    if (spike_left > 0) {
      --spike_left;
      std::string probes;
      for (size_t i = 0; i < sp.probes.size(); ++i) {
        const Probe &p = sp.probes[i];
        const uint8_t *row = data + i * kStride;
        const size_t bytes = size_t(p.count) * p.texel;
        uint64_t sum = 0;
        for (size_t b = 0; b < bytes; ++b)
          sum += row[b];
        probes += fmt::format(" {}{:08X} {}x{} d{} avg {:.1f};", p.kind, p.va, p.width, p.height,
                              p.draws - sp.probes.front().draws, bytes ? double(sum) / double(bytes) : 0.0);
      }
      RGPU_INFO("[spikeprobe] frame {}: {} probes:{}", g_frames, sp.probes.size(), probes);
    }
  }
  // A flat frame right after a normal one: both logged (40 pairs at most); runs of flat frames (loads, fades) are
  // counted only. A count of flat and all frames every 600 frames.
  static bool last_flat = true;
  static std::string last_line;
  static uint64_t window_frames = 0, window_flat = 0, total_flat = 0;
  if (front_seen) {
    ++window_frames;
    if (front_flat) {
      ++window_flat;
      ++total_flat;
    }
  }
  const uint64_t first = sp.probes.front().draws;
  std::string line;
  for (size_t i = 0; i < sp.probes.size(); ++i) {
    const Probe &p = sp.probes[i];
    line += fmt::format(" {}{:08X} {}x{} d{} {}", p.kind, p.va, p.width, p.height, p.draws - first,
                        results[i].flat ? fmt::format("FLAT {:X}", results[i].value) : std::string("ok"));
    line += ';';
  }
  // The frame's first flat probe, and the draws before it (here and in the frame before, at the same probe index).
  size_t first_flat = sp.probes.size();
  for (size_t i = 0; i < sp.probes.size(); ++i)
    if (results[i].flat && sp.probes[i].kind != 'B' && sp.probes[i].kind != 'A' && sp.probes[i].kind != 'W') {
      first_flat = i;
      break;
    }
  static std::string last_draws;
  static size_t last_count = 0;
  static std::vector<DrawNote> last_frame_draws;
  static uint64_t last_first = 0;
  if (front_seen && front_flat && !last_flat && g_flat_logged < 40) {
    ++g_flat_logged;
    RGPU_WARN("[flat] frame {} (normal, before):{}", g_frames - 1, last_line);
    RGPU_WARN("[flat] frame {} (FLAT front buffer): {} probes, {} dropped so far:{}", g_frames, sp.probes.size(),
              g_dropped, line);
    if (first_flat < sp.probes.size()) {
      RGPU_WARN("[flat] frame {}: draws before probe {} (the first flat):{}", g_frames, first_flat,
                DrawsBefore(sp, first_flat));
      if (last_count == sp.probes.size())
        RGPU_WARN("[flat] frame {}: the same draws in the frame before:{}", g_frames - 1, last_draws);
      static uint32_t dumped = 0;
      if (sp.probes.size() >= 20 && dumped++ < 3) {
        LogDraws("(normal, before)", g_frames - 1, last_frame_draws, last_first);
        LogDraws("(flat)", g_frames, sp.draws, sp.probes.front().draws);
      }
    }
  }
  static uint32_t samples = 0;
  if (front_seen && g_frames % 150 == 0 && samples < 60) {
    ++samples;
    RGPU_WARN("[flat] frame {} (sample, the display's image {}):{}", g_frames, front_flat ? "FLAT" : "ok", line);
  }
  if (window_frames >= 600) {
    RGPU_WARN("[flat] last {} frames: {} with a flat front buffer ({} so far)", window_frames, window_flat, total_flat);
    window_frames = window_flat = 0;
  }
  if (front_seen) {
    last_flat = front_flat;
    last_line = std::move(line);
    // For the next frame's comparison: the draws before the probe a flat one would most likely start at (the
    // R...46C of the cutscene: kept as the probe index of the frame's first 1024x576 'R' after draw 50).
    last_count = sp.probes.size();
    last_draws.clear();
    for (size_t i = 0; i < sp.probes.size() && !front_flat; ++i)
      if (sp.probes[i].draws - sp.probes.front().draws > 50 && sp.probes[i].kind == 'R') {
        last_draws = fmt::format("(probe {})", i + 1) + DrawsBefore(sp, i + 1 < sp.probes.size() ? i + 1 : i);
        break;
      }
  }
  if (front_seen) {
    last_frame_draws = sp.draws;
    last_first = sp.probes.front().draws;
  }
  sp.buffer->unmap();
  sp.probes.clear();
  sp.draws.clear();
}

}  // namespace renut::gpu
