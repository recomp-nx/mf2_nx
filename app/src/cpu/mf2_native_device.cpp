// mf2_nx (2026-12-26): the native device's first step (NOTES.md, "a deko3d device in place of the game's"): at every draw
// of the engine's device object (its table's + 408, 412, 416, 420), what the engine bound, read from the object
// (mf2_native_device.h), against the Xenos state Direct3D made of it in the 360's D3DDevice. Where the two always agree,
// draws can be made from the object and the Xenos state is not needed. Nothing is changed and nothing drawn differently;
// with mf2_native_device_verify off only a few words are kept at SetStreamSource, SetVertexDeclaration and the shaders' two setters.
#include "mf2_native_device.h"
#include "mf2_native_setters.h"
#include "mf2_draw_cost.h"
#include "mf2_render_path.h"
#include "renut_engine/gpu/render/draw_mesh.h"

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/once.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <fmt/format.h>

#if MF2_OLD_RENDER_PATH
REXCVAR_DEFINE_BOOL(mf2_native_device_verify, false, "Game/Diagnostics",
                    "Diagnostic: at every draw the bindings as the engine's device object holds them against the Xenos "
                    "state made of them; the differences and what changes between draws as [native device] lines, "
                    "every 300 frames")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
#endif

REXCVAR_DEFINE_BOOL(mf2_diag_draw_cost, false, "Game/Diagnostics",
                    "Diagnostic: the time of the game's Render thread by what it is spent on (the pass loop, the parts of a draw), "
                    "a [draw cost] line every 300 frames")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
#if MF2_OLD_RENDER_PATH
REXCVAR_DEFINE_BOOL(mf2_native_state, true, "Game/Enhancements",
                    "Draws are made from deko3d state objects found by the engine's own state (render/native_state.inl), not "
                    "worked out from the Xenos state again")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
#endif
REXCVAR_DEFINE_BOOL(mf2_native_draw_check, false, "Game/Diagnostics",
                    "[Switch] Every native draw's textures and constants against the D3DDevice's, "
                    "a [native check] line every 262144 draws. Slow");
REXCVAR_DEFINE_BOOL(mf2_diag_item_repeat, false, "Game/Diagnostics",
                    "Diagnostic: the items of the game's pass loop against the same ones a frame before: how many come again, with the "
                    "same mesh, material, textures and state ([items] lines, every 300 frames)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_native_cycle, false, "Game/Diagnostics",
                    "[Switch] Every 100 frames another part of the native draws is off, to find "
                    "which one a wrong picture is of ([native cycle] lines)");
#if MF2_OLD_RENDER_PATH
REXCVAR_DEFINE_BOOL(mf2_native_state_verify, false, "Game/Diagnostics",
                    "Diagnostic: the native draws' state objects checked against what every draw makes the whole way, a "
                    "report every 2^18 draws ([native object])")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
#endif

REXCVAR_DECLARE(bool, log_diagnostics);
#if MF2_OLD_RENDER_PATH
REXCVAR_DECLARE(bool, mf2_renut_direct);  // backend/render_thread.cpp
#endif

REX_EXTERN(__imp__sub_88163E70);
REX_EXTERN(__imp__sub_88163CF0);
REX_EXTERN(__imp__sub_88167BB0);
REX_EXTERN(__imp__sub_88163D50);
REX_EXTERN(__imp__sub_881620D8);
REX_EXTERN(__imp__sub_88163C60);
REX_EXTERN(__imp__sub_88167510);
REX_EXTERN(__imp__sub_8818AE10);
REX_EXTERN(__imp__sub_88D71C68);
REX_EXTERN(__imp__sub_88D71870);
REX_EXTERN(__imp__sub_881957C8);
REX_EXTERN(__imp__sub_88143338);
REX_EXTERN(__imp__sub_88184360);
REX_EXTERN(__imp__sub_88168890);
REX_EXTERN(__imp__sub_88168A60);
REX_EXTERN(__imp__sub_88166A28);
REX_EXTERN(__imp__sub_88165148);
REX_EXTERN(__imp__sub_88164B68);
REX_EXTERN(__imp__sub_8816E2F8);
REX_EXTERN(__imp__sub_8816F4D8);
REX_EXTERN(__imp__sub_8816E6D8);
REX_EXTERN(__imp__sub_8816E9B0);
REX_EXTERN(__imp__sub_8816E758);
REX_EXTERN(__imp__sub_8818EB70);
REX_EXTERN(__imp__sub_881886E8);
REX_EXTERN(__imp__sub_88197B10);
REX_EXTERN(__imp__sub_88D71760);
REX_EXTERN(__imp__sub_88D72620);
REX_EXTERN(__imp__sub_88D72660);
REX_EXTERN(__imp__sub_88D726A0);
REX_EXTERN(__imp__sub_88D72B98);
REX_EXTERN(__imp__sub_88D72C30);
REX_EXTERN(__imp__sub_88D72CC8);
REX_EXTERN(__imp__sub_88D72D60);
REX_EXTERN(__imp__sub_88D7A080);
REX_EXTERN(__imp__sub_88182ED0);
REX_EXTERN(__imp__sub_88182F18);
REX_EXTERN(__imp__sub_8814A308);
REX_EXTERN(__imp__sub_887819A8);
REX_EXTERN(__imp__sub_881843F8);
REX_EXTERN(__imp__sub_887819F8);

namespace mf2::native_device {
extern uint64_t g_draw_name, g_draw_base;
}
void ReportTold();  // below
void ReportItems();
namespace renut::gpu {
uint32_t CommandBufferSwaps();  // guest/command_buffers.cpp
uint32_t NativeShadersForgotten();  // backend/queued.cpp
}

namespace {

using namespace mf2::native_device;

// What is bound now, Direct3D's own objects, whether set on the engine's object or on the D3DDevice itself (the copies, table + 72, + 84,
// + 108, and the instanced draw do): the streams with offset and stride, indices, declaration, shaders.
struct Kept {
  uint32_t buffer[kMaxStreams] = {}, offset[kMaxStreams] = {}, stride[kMaxStreams] = {};
  uint32_t declaration = 0, vs = 0, ps = 0, indices = 0;
};
Kept g_kept;  // the game's Render thread's
// The texture slots the shaders sample (a bit each; all: not known), and of which shaders that is (0, 0: to be asked again).
uint32_t g_sampled = ~0u, g_sampled_vs = 0, g_sampled_ps = 0;

// The D3DDevice's words (d3d.h's offsets for this XDK).
enum : uint32_t {
  kDevFetch = 1152, kDevStreamFetch = 1776, kDevDeclaration = 0x2ED8, kDevIndices = 0x3144, kDevTargets = 0x3148,
  kDevStreamSources = 0x315C, kDevStrides = 0x31A0, kDevTextures = 0x31B0, kDevPixelShader = 0x3244, kDevVertexShader = 0x3248,
  kDevFirstLevel = 12126, kDevLastLevel = 12152
};

enum Kind : uint32_t {
  kKindStream, kKindStreamWords, kKindIndices, kKindDeclaration, kKindVs, kKindPs, kKindTexture, kKindTextureWords, kKindCount
};
constexpr const char *kNames[kKindCount] = {"stream", "stream words", "indices", "declaration", "vertex shader",
                                            "pixel shader", "texture", "texture words"};

struct Counts {
  uint64_t draws = 0, instanced = 0, up = 0;
  uint64_t checked[kKindCount] = {}, differ[kKindCount] = {};
  // what differs from the draw before: streams, indices, declaration, shaders, textures, targets
  uint64_t changed[6] = {}, only_mesh = 0, nothing = 0;
  uint32_t frames = 0, last_swap = 0;
};
Counts g_counts;
uint32_t g_logged[kKindCount];

void Check(Kind kind, bool same, uint32_t index, uint32_t want, uint32_t have, uint32_t extra) {
  ++g_counts.checked[kind];
  if (same) [[likely]]
    return;
  ++g_counts.differ[kind];
  if (g_logged[kind]++ < 12)
    REXLOG_INFO("[native device] {} {}: the object says {:08X}, the D3DDevice has {:08X} ({:08X}; draw {}, frame {})",
                kNames[kind], index, want, have, extra, g_counts.draws, renut::gpu::CommandBufferSwaps());
}

// The state object a native draw would use: everything but the mesh and the constants, named by the engine's own values
// alone (its render states, the shaders, the declaration, the targets, the textures and their sampler states). Whether these
// values say all: the Xenos state Direct3D made is kept with each name, and every word that is another one later under the
// same name is counted (by its place in the D3DDevice). And how often a state would be found again.
enum : uint32_t {
  kRenderStates = 4 * 2158, kRenderStateCount = 101,  // a state every 16 bytes (SetRenderState's cache)
  kVertexSamplers = 4 * 2562, kPixelSamplers = 4 * 2882, kSamplerBytes = 320, kSamplerStateCount = 20,
  kPacketsBegin = 0x2820, kPacketsEnd = 0x2A70  // the clip planes to the point packet
};
constexpr uint32_t kFetchWords = 6 * (kPixelSlots + kVertexSlots), kPacketWords = (kPacketsEnd - kPacketsBegin) / 4;

uint64_t Mix(uint64_t h, uint64_t v) {
  h = (h ^ v) * 0x9E3779B97F4A7C15ull;
  return h ^ (h >> 29);
}

struct StateSeen {
  uint32_t words[kFetchWords + kPacketWords];
  uint32_t frame;
};
struct KeySeen {
  std::unordered_map<uint64_t, uint32_t> frame;  // name -> the frame it was last drawn in
  uint64_t last = 0, same = 0, this_frame = 0, last_frame = 0, older = 0, fresh = 0;
  void Note(uint64_t key, uint32_t now) {
    if (key == last) {
      ++same;
      frame[key] = now;
      return;
    }
    last = key;
    const auto [it, made] = frame.try_emplace(key, now);
    ++(made ? fresh : it->second == now ? this_frame : it->second + 1 == now ? last_frame : older);
    it->second = now;
  }
  std::string Text(double n) {
    std::string t = fmt::format("{} known; the draw before's {:.1f} %, this frame's {:.1f}, the last frame's {:.1f}, an older one {:.1f}, "
                                "new {:.2f}", frame.size(), 100 * same / n, 100 * this_frame / n, 100 * last_frame / n,
                                100 * older / n, 100 * fresh / n);
    same = this_frame = last_frame = older = fresh = 0;
    return t;
  }
};
std::unordered_map<uint64_t, std::unique_ptr<StateSeen>> g_states;
std::unordered_map<uint32_t, uint64_t> g_state_words;  // D3DDevice offset -> times another under the same name
KeySeen g_key_state, g_key_pipeline, g_key_textures, g_key_mesh, g_key_depth;
uint64_t g_state_draws, g_state_depth, g_state_differ;

// (The window and the viewport from the D3DDevice so far.)
struct Names {
  uint64_t pipeline, textures, state;
  uint32_t bound;  // the slots with a texture
  uint64_t base;   // the state's without its textures
};
// The render states' and each texture slot's sampler states' part of the name: a sum of one number for each state and value, so
// that a setter changes it by what it changes (SetRenderState, SetSamplerState below).
struct StateSums {
  uint32_t object = 0;  // whose
  uint64_t render = 0, sampler[kPixelSlots + kVertexSlots] = {};
};
StateSums g_sums;
// A state no one has set is DEADBEEF in the engine's object: Direct3D's default counts then (its tables: a setter and a default for each of the
// 101 render states, a getter, a setter and a default for each of the 20 sampler states).
constexpr uint32_t kUnset = 0xDEADBEEFu, kStateDefaults = 0x8909A65Cu + 4, kSamplerDefaults = 0x8909A65Cu + 12 * 101 + 8;
inline uint32_t RenderStateOf(const uint8_t *base, uint32_t object, uint32_t state) {
  const uint32_t v = Get32(base, object + kRenderStates + 16 * state);
  return v == kUnset ? Get32(base, kStateDefaults + 12 * state) : v;
}
constexpr uint32_t kClipPlaneEnable = 43;
uint32_t g_stale_fetch = ~0u;  // slots whose words in g_native_input are to be made anew
bool g_stale_states = true;    // the same for its states
inline uint64_t Part(uint32_t state, uint32_t value) {
  uint64_t h = (uint64_t(value) | uint64_t(state + 1) << 32) * 0x9E3779B97F4A7C15ull;
  h = (h ^ (h >> 32)) * 0xD6E8FEB86659FD93ull;
  return h ^ (h >> 32);
}
StateSums SumsOf(const uint8_t *base, uint32_t object) {
  StateSums r;
  r.object = object;
  for (uint32_t i = 0; i < kRenderStateCount; ++i)
    r.render += Part(i, Get32(base, object + kRenderStates + 16 * i));
  for (uint32_t s = 0; s < kPixelSlots + kVertexSlots; ++s)
    for (uint32_t i = 0; i < kSamplerStateCount; ++i)
      r.sampler[s] += Part(i, Get32(base, object + (s < kPixelSlots ? kPixelSamplers + kSamplerBytes * s
                                                                     : kVertexSamplers + kSamplerBytes * (s - kPixelSlots)) + 16 * i));
  return r;
}
// Once a frame the sums are made anew from the object: whatever else wrote it lasts a frame at most (and is told).
void CheckSums(const uint8_t *base, uint32_t object) {
  static uint32_t frame = ~0u;
  const uint32_t now = renut::gpu::CommandBufferSwaps();
  if (g_sums.object == object && now == frame) [[likely]]
    return;
  frame = now;
  ReportTold();
  ReportItems();
  const StateSums made = SumsOf(base, object);
  if (g_sums.object == object && std::memcmp(&made, &g_sums, sizeof(made)) != 0) {
    static uint32_t logged = 0;
    if (logged++ < 8)
      REXLOG_WARN("[native state] the object's states were written past its setters (render {}, frame {})",
                  made.render != g_sums.render, now);
  }
  g_sums = made;
  g_stale_states = true, g_stale_fetch = ~0u;
}

// Diagnostic (mf2_diag_draw_cost): what is new in the names of draws without an object. For each such draw: which of its parts was
// never drawn with before (its shaders and layout, its render states with them, its textures, targets, window, viewport); or all known
// but not together. And which render states differ from the last ones drawn with the same shaders.
struct NewNames {
  std::unordered_set<uint64_t> shaders, states, textures, targets, window, viewport, no_window, no_view, all;
  std::unordered_map<uint64_t, std::array<uint32_t, kRenderStateCount>> last;
  uint64_t n = 0, why[10] = {}, differ[kRenderStateCount] = {};
  uint32_t frame0 = 0;
} g_new_names;
void NoteNewName(const uint8_t *base, uint32_t object, uint32_t device, uint32_t primitive, uint64_t pipeline, uint64_t textures) {
  NewNames &w = g_new_names;
  const auto hash = [&](uint32_t from, uint32_t to) {
    uint64_t h = 1;
    for (uint32_t at = from; at < to; at += 4)
      h = Mix(h, Get32(base, device + at));
    return h;
  };
  const uint64_t shaders = Mix(uint64_t(primitive) << 32 | g_kept.vs, uint64_t(g_kept.ps) << 32 | g_kept.declaration);
  const uint64_t targets = hash(kDevTargets, kDevTargets + 20), window = hash(0x28C0, 0x28CC), viewport = hash(0x2908, 0x2920);
  const uint64_t both = Mix(Mix(pipeline, textures), targets);
  if (!w.all.insert(Mix(Mix(both, window), viewport)).second)
    return;  // drawn before: refused for another reason
  ++w.n;
  std::array<uint32_t, kRenderStateCount> now;
  for (uint32_t i = 0; i < kRenderStateCount; ++i)
    now[i] = Get32(base, object + kRenderStates + 16 * i);
  const auto [it, first] = w.last.try_emplace(shaders, now);
  const bool new_shaders = w.shaders.insert(shaders).second, new_states = w.states.insert(pipeline).second;
  const bool new_textures = w.textures.insert(textures).second, new_targets = w.targets.insert(targets).second;
  w.window.insert(window), w.viewport.insert(viewport);
  const bool without_window = !w.no_window.insert(Mix(both, viewport)).second;
  const bool without_view = !w.no_view.insert(both).second;
  w.why[0] += new_shaders, w.why[1] += new_states && !new_shaders, w.why[2] += new_textures, w.why[3] += new_targets;
  w.why[4] += without_window, w.why[5] += without_view && !without_window;
  w.why[6] += !without_view && !new_states && !new_textures && !new_targets;
  if (new_states && !first)
    for (uint32_t i = 0; i < kRenderStateCount; ++i)
      w.differ[i] += now[i] != it->second[i];
  it->second = now;
}
void ReportNewNames(uint32_t frames) {
  NewNames &w = g_new_names;
  std::string t;
  for (uint32_t i = 0; i < kRenderStateCount; ++i)
    if (w.differ[i])
      t += fmt::format(" {}:{:.1f}", i, double(w.differ[i]) / frames);
  const double f = frames;
  REXLOG_INFO("[new names] {:.1f} a frame: new shaders {:.1f}, new render states {:.1f}, new textures {:.1f}, new targets {:.1f}; all "
              "known but for the window {:.1f}, but for the viewport {:.1f}; each known, not together {:.1f}; render states that differ "
              "(index:a frame):{}", w.n / f, w.why[0] / f, w.why[1] / f, w.why[2] / f, w.why[3] / f, w.why[4] / f, w.why[5] / f, w.why[6] / f, t);
  w.n = 0;
  for (uint64_t &x : w.why)
    x = 0;
  for (uint64_t &x : w.differ)
    x = 0;
}

Names NameOf(const uint8_t *base, uint32_t object, uint32_t device, uint32_t primitive) {
  CheckSums(base, object);
  uint64_t pipeline = Mix(uint64_t(primitive) << 32 | g_kept.vs, uint64_t(g_kept.ps) << 32 | g_kept.declaration);
  pipeline = Mix(pipeline, g_sums.render);
  // Only the slots the shaders sample: the others can still have an earlier material's, and gave a state a new name with each of those
  // (80 of 95 new ones a frame, run 19).
  if (g_sampled_vs != g_kept.vs || g_sampled_ps != g_kept.ps) {
    g_sampled = renut::gpu::NativeSampledSlots(g_kept.vs, g_kept.ps);
    const bool known = g_sampled != ~0u;
    g_sampled_vs = known ? g_kept.vs : 0, g_sampled_ps = known ? g_kept.ps : 0;
  }
  uint64_t textures = 1;
  uint32_t bound = 0;
  for (uint32_t left = g_sampled & ((1u << (kPixelSlots + kVertexSlots)) - 1u); left; left &= left - 1) {
    const uint32_t s = uint32_t(std::countr_zero(left));
    const uint32_t tex = Get32(base, object + (s < kPixelSlots ? kPixelTextures + 4 * s : kVertexTextures + 4 * (s - kPixelSlots)));
    if (!tex)
      continue;
    bound |= 1u << s;
    textures = Mix(Mix(textures, uint64_t(s) << 32 | tex), g_sums.sampler[s]);
  }
  uint64_t state = pipeline;
  const auto pair = [&](uint32_t at) {
    uint64_t v;
    std::memcpy(&v, base + device + at, 8);
    state = Mix(state, v);
  };
  // The four colour targets and the depth by what they are (their surface's six words), not where: the engine makes a surface anew each time
  // it sets one, often where one of another size was.
  const renut::gpu::NativeOutput &o = renut::gpu::g_native_output;
  for (uint32_t k = 0; k < 5; ++k)
    if (const uint32_t surface = o.on ? o.surface[k] : Get32(base, device + kDevTargets + 4 * k)) {
      uint64_t words[3];
      std::memcpy(words, base + surface + 0x18, sizeof(words));
      state = Mix(Mix(Mix(state ^ (k + 1), words[0]), words[1]), words[2]);
    }
  if (o.on) {
    uint64_t words[4];
    std::memcpy(words, o.scissor, 8);
    std::memcpy(words + 1, o.viewport, 24);
    state = Mix(Mix(Mix(Mix(state, words[0]), words[1]), words[2]), words[3]);
  } else {
    pair(0x28C0), pair(0x28C4);                // the window's offset and scissor
    pair(0x2908), pair(0x2910), pair(0x2918);  // the viewport's scales and offsets
  }
  return {pipeline, textures, Mix(state, textures) | 1u, bound, state | 1u};
}

void NoteState(const uint8_t *base, uint32_t object, uint32_t device, uint32_t primitive, uint64_t mesh) {
  const auto [pipeline, textures, state, bound, without_textures] = NameOf(base, object, device, primitive);
  const uint32_t now = g_counts.last_swap;
  g_key_state.Note(state, now);
  g_key_pipeline.Note(pipeline, now);
  g_key_textures.Note(textures, now);
  g_key_mesh.Note(mesh, now);
  ++g_state_draws;
  if (!Get32(base, device + kDevTargets)) {
    ++g_state_depth;
    g_key_depth.Note(state, now);
  }
  if (g_states.size() >= 16384)
    return;
  uint32_t words[kFetchWords + kPacketWords];
  for (uint32_t i = 0; i < kFetchWords; ++i)
    words[i] = (bound >> (i / 6)) & 1u ? Get32(base, device + kDevFetch + 4 * i) : 0;
  for (uint32_t i = 0; i < kPacketWords; ++i)
    words[kFetchWords + i] = Get32(base, device + kPacketsBegin + 4 * i);
  std::unique_ptr<StateSeen> &seen = g_states[state];
  if (!seen) {
    seen = std::make_unique<StateSeen>();
  } else if (std::memcmp(seen->words, words, sizeof(words)) != 0) {
    ++g_state_differ;
    for (uint32_t i = 0; i < kFetchWords + kPacketWords; ++i)
      if (seen->words[i] != words[i])
        ++g_state_words[i < kFetchWords ? kDevFetch + 4 * (i % 6) : kPacketsBegin + 4 * (i - kFetchWords)];
  }
  std::memcpy(seen->words, words, sizeof(words));
}

void ReportStates() {
  const double n = double(std::max<uint64_t>(g_state_draws, 1)), d = double(std::max<uint64_t>(g_state_depth, 1));
  REXLOG_INFO("[native state] whole state: {}", g_key_state.Text(n));
  REXLOG_INFO("[native state] without a colour target ({:.1f} % of the draws): {}", 100 * d / n, g_key_depth.Text(d));
  REXLOG_INFO("[native state] shaders, declaration, render states: {}", g_key_pipeline.Text(n));
  REXLOG_INFO("[native state] textures and samplers: {}", g_key_textures.Text(n));
  REXLOG_INFO("[native state] mesh: {}", g_key_mesh.Text(n));
  std::vector<std::pair<uint64_t, uint32_t>> order;
  for (const auto &[at, count] : g_state_words)
    order.emplace_back(count, at);
  std::sort(order.rbegin(), order.rend());
  std::string t;
  for (size_t i = 0; i < order.size() && i < 40; ++i)
    t += fmt::format(" {:04X}:{}", order[i].second, order[i].first);
  REXLOG_INFO("[native state] {} of {} draws had another Xenos state under the same name; words (D3DDevice offset; 0480-0494 a "
              "texture's fetch constant):{}", g_state_differ, g_state_draws, t.empty() ? " none" : t);
  g_state_words.clear();
  g_state_draws = g_state_depth = g_state_differ = 0;
}

void Report() {
  Counts &c = g_counts;
  std::string s;
  for (uint32_t k = 0; k < kKindCount; ++k)
    s += fmt::format(" {} {}/{}", kNames[k], c.differ[k], c.checked[k]);
  const double n = double(c.draws ? c.draws : 1);
  REXLOG_INFO("[native device] {} draws in {} frames ({} instanced, {} from memory); differ:{}", c.draws, c.frames,
              c.instanced, c.up, s);
  REXLOG_INFO("[native device] changed since the draw before, % of the draws: streams {:.1f}, indices {:.1f}, declaration "
              "{:.1f}, shaders {:.1f}, textures {:.1f}, targets {:.1f}; only streams / indices {:.1f}, none of these {:.1f}",
              100 * c.changed[0] / n, 100 * c.changed[1] / n, 100 * c.changed[2] / n, 100 * c.changed[3] / n,
              100 * c.changed[4] / n, 100 * c.changed[5] / n, 100 * c.only_mesh / n, 100 * c.nothing / n);
  ReportStates();
  const uint32_t swap = c.last_swap;
  c = {};
  c.last_swap = swap;
}

// up: the vertices come with the call (stream 0 and, indexed, the indices are not the bound ones).
void Verify(const uint8_t *base, uint32_t object, uint32_t primitive, bool indexed, bool up) {
  Counts &c = g_counts;
  if (const uint32_t swap = renut::gpu::CommandBufferSwaps(); swap != c.last_swap) {
    c.last_swap = swap;
    if (++c.frames >= 300)
      Report();
  }
  ++c.draws;
  c.up += up;
  c.instanced += base[object + kInstanced] != 0;
  const uint32_t device = Get32(base, object + kD3DDevice);

  static uint32_t last_streams[kMaxStreams * 3], last_textures[kPixelSlots + kVertexSlots], last_targets[5];
  static uint32_t last_indices, last_declaration, last_vs, last_ps;
  uint32_t streams[kMaxStreams * 3], textures[kPixelSlots + kVertexSlots], targets[5];

  for (uint32_t s = 0; s < kMaxStreams; ++s) {
    const uint32_t d3d = g_kept.buffer[s];
    streams[s * 3] = d3d, streams[s * 3 + 1] = g_kept.offset[s], streams[s * 3 + 2] = g_kept.stride[s];
    if (up && s == 0)
      continue;
    const uint32_t have = Get32(base, device + kDevStreamSources + 4 * s);
    if (!d3d && !have)
      continue;
    Check(kKindStream, d3d == have, s, d3d, have, g_kept.buffer[s]);
    if (!d3d || d3d != have)
      continue;
    const Stream w = StreamOf(base, d3d, g_kept.offset[s], g_kept.stride[s]);
    const uint32_t at = device + kDevStreamFetch + (17 - s) * 8;
    const uint32_t a = Get32(base, at), n = Get32(base, at + 4);
    Check(kKindStreamWords, a == w.address && n == w.bytes && base[device + kDevStrides + s] * 4u == w.stride, s, w.address, a, n);
  }
  const uint32_t indices = IndicesOf(base, Get32(base, object + kIndexBuffer));
  if (indexed && !up)
    Check(kKindIndices, indices == Get32(base, device + kDevIndices), 0, indices, Get32(base, device + kDevIndices), 0);
  const uint32_t declaration = g_kept.declaration;
  Check(kKindDeclaration, declaration == Get32(base, device + kDevDeclaration), 0, declaration,
        Get32(base, device + kDevDeclaration), g_kept.declaration);
  const uint32_t vs = g_kept.vs, ps = g_kept.ps;
  Check(kKindVs, vs == Get32(base, device + kDevVertexShader), 0, vs, Get32(base, device + kDevVertexShader), 0);
  Check(kKindPs, ps == Get32(base, device + kDevPixelShader), 0, ps, Get32(base, device + kDevPixelShader), 0);

  for (uint32_t s = 0; s < kPixelSlots + kVertexSlots; ++s) {
    const uint32_t tex =
        Get32(base, object + (s < kPixelSlots ? kPixelTextures + 4 * s : kVertexTextures + 4 * (s - kPixelSlots)));
    const uint32_t have = Get32(base, device + kDevTextures + 4 * s);
    textures[s] = tex;
    if (!tex && !have)
      continue;
    // Direct3D's texture is at + 56 (2D, volume) or + 48 (cube) of the engine's, by a virtual of its own.
    const bool same = tex ? have && (Get32(base, tex + 56) == have || Get32(base, tex + 48) == have) : !have;
    Check(kKindTexture, same, s, tex, have, tex ? Get32(base, tex + 56) : 0);
    if (!same || !tex)
      continue;
    const TextureWords w = TextureOf(base, have);
    const uint32_t at = device + kDevFetch + 24 * s;
    uint32_t bad = 6;
    for (uint32_t k = 0; k < 6 && bad == 6; ++k)
      if ((Get32(base, at + 4 * k) ^ w.word[k]) & w.mask[k])
        bad = k;
    if (bad == 6 && (Get32(base, at + 16) & 0x3FCu) !=
                        TextureLevels(w.word[4], base[device + kDevFirstLevel + s], base[device + kDevLastLevel + s]))
      bad = 4;
    Check(kKindTextureWords, bad == 6, s * 10 + bad, bad < 6 ? w.word[bad] : 0, bad < 6 ? Get32(base, at + 4 * bad) : 0, have);
  }
  for (uint32_t k = 0; k < 5; ++k)
    targets[k] = Get32(base, device + kDevTargets + 4 * k);

  uint64_t mesh = Mix(Mix(indices, indexed), declaration);
  for (const uint32_t w : streams)
    mesh = Mix(mesh, w);
  NoteState(base, object, device, primitive, mesh);

  const bool d[6] = {std::memcmp(streams, last_streams, sizeof(streams)) != 0, indices != last_indices,
                     declaration != last_declaration, vs != last_vs || ps != last_ps,
                     std::memcmp(textures, last_textures, sizeof(textures)) != 0,
                     std::memcmp(targets, last_targets, sizeof(targets)) != 0};
  for (uint32_t k = 0; k < 6; ++k)
    c.changed[k] += d[k];
  const bool rest = d[2] || d[3] || d[4] || d[5];
  c.only_mesh += !rest && (d[0] || d[1]);
  c.nothing += !rest && !d[0] && !d[1];
  std::memcpy(last_streams, streams, sizeof(streams));
  std::memcpy(last_textures, textures, sizeof(textures));
  std::memcpy(last_targets, targets, sizeof(targets));
  last_indices = indices, last_declaration = declaration, last_vs = vs, last_ps = ps;
}

#if MF2_OLD_RENDER_PATH
bool VerifyOn() {
  static std::atomic<int8_t> once{-1};
  return rex::OnceFlag(once, [] { return bool(REXCVAR_GET(mf2_native_device_verify)); });
}
#else
constexpr bool VerifyOn() { return false; }
#endif

// The state's name for the renderer (native_state.inl), for the time of one draw: D3D's own draws (its copies) have none.
struct NamedDraw {
  NamedDraw(const uint8_t *base, const PPCContext &ctx) {
#if MF2_OLD_RENDER_PATH
    static std::atomic<int8_t> once{-1};
    if (rex::OnceFlag(once, [] { return bool(REXCVAR_GET(mf2_native_state) || REXCVAR_GET(mf2_native_state_verify)); }))
#endif
    {
      const mf2::draw_cost::Span cost(mf2::draw_cost::kName);
      const Names n = NameOf(base, ctx.r3.u32, Get32(base, ctx.r3.u32 + kD3DDevice), ctx.r4.u32);
      mf2::native_device::g_draw_name = n.state;
      mf2::native_device::g_draw_base = n.base;
    }
  }
  ~NamedDraw() { mf2::native_device::g_draw_name = mf2::native_device::g_draw_base = 0; }
};

}  // namespace

namespace {
void ReportNewNames(uint32_t frames);
struct FirstWhy {
  uint32_t why;
  uint64_t vs, ps, n;
};
std::vector<FirstWhy> g_first;
void ReportFirst(uint32_t frames) {
  std::sort(g_first.begin(), g_first.end(), [](const FirstWhy &a, const FirstWhy &b) { return a.n > b.n; });
  std::string t;
  for (size_t i = 0; i < g_first.size() && i < 24; ++i) {
    std::string bits;
    for (uint32_t b = 0; b < 32; ++b)
      if ((g_first[i].why >> b) & 1u)
        bits += fmt::format("{}{}", bits.empty() ? "" : "+", b);
    t += fmt::format(" [{}] {:016X}/{:016X} {:.1f};", bits.empty() ? "left one" : bits, g_first[i].vs, g_first[i].ps, double(g_first[i].n) / frames);
  }
  REXLOG_INFO("[draw cost] draws without an object, by what keeps them from leaving one [why bits] vs/ps, a frame ({} kinds):{}", g_first.size(), t);
  g_first.clear();
}
}
namespace renut::gpu {
uint32_t g_native_off = 0;
NativeOutput g_native_output;
NativeInput g_native_input;
}
void NativeCycle() {  // at the game's Swap
  static std::atomic<int8_t> once{-1};
  if (!rex::OnceFlag(once, [] { return bool(REXCVAR_GET(mf2_diag_native_cycle)); }))
    return;
  static uint32_t frames = 0;
  static constexpr uint32_t kOff[] = {0, 1, 2, 4, 8, 16, 32, 63};
  if (++frames % 100 == 0) {
    renut::gpu::g_native_off = kOff[(frames / 100) % std::size(kOff)];
    REXLOG_INFO("[native cycle] off: {}", renut::gpu::g_native_off);
  }
}
namespace mf2::draw_cost {
void First(uint32_t why, uint64_t vs, uint64_t ps) {
  for (FirstWhy &f : g_first)
    if (f.why == why && f.vs == vs && f.ps == ps) {
      ++f.n;
      return;
    }
  g_first.push_back({why, vs, ps, 1});
}
bool g_on = false;
uint32_t g_top = kParts;
uint64_t g_at = 0, g_ticks[kParts], g_count[kParts];
const void *g_thread = nullptr;
uint64_t g_mark_at = 0, g_marks[kMarks], g_wait = 0, g_vs = 0, g_ps = 0;
uint32_t g_reason = 0;
struct WholeKind {
  uint64_t n = 0, ticks = 0, most = 0, waited = 0;
  void Add(uint64_t t, uint64_t w) { ++n, ticks += t, most = std::max(most, t), waited += w; }
};
WholeKind g_reasons[20];
std::unordered_map<uint64_t, WholeKind> g_whole;
std::unordered_map<uint64_t, std::pair<uint64_t, uint64_t>> g_whole_shaders;
void Whole(uint64_t vs, uint64_t ps, uint64_t ticks) {
  g_reasons[std::min(g_reason, 19u)].Add(ticks, g_wait);
  const uint64_t key = vs * 31 + ps * 7 + g_reason;
  g_whole[key].Add(ticks, g_wait);
  g_whole_shaders[key] = {vs, ps};
}
void Span::Enter(Part p) {
  if (Self() != g_thread)
    return;
  const uint64_t t = Now();
  if (g_top < kParts)
    g_ticks[g_top] += t - g_at;
  g_at = t;
  before_ = g_top;
  g_top = p;
  ++g_count[p];
  on_ = true;
}
void Frame() {  // on the game's Render thread
  NativeCycle();
  static int state = -1;
  static uint32_t frames = 0;
  static uint64_t start = 0;
  if (state < 0)
    state = REXCVAR_GET(mf2_diag_draw_cost) ? 1 : 0;
  if (state == 0)
    return;
  g_thread = Self();
  if (g_on && ++frames < 300)
    return;
  const uint64_t now = Now();
  if (g_on) {
    static constexpr const char *kNames[kParts] = {"pass loop", "technique", "node", "constants", "material", "draw", "name", "lookup",
                                                   "textures", "geometry", "floats", "shared", "targets", "streams", "call",
                                                   "whole way", "other"};
    std::string t;
    double sum = 0;
    for (uint32_t i = 0; i < kParts; ++i) {
      const double ms = double(g_ticks[i]) / 19200.0 / frames;
      sum += ms;
      t += fmt::format(" {} {:.2f} ({:.0f})", kNames[i], ms, double(g_count[i]) / frames);
    }
    REXLOG_INFO("[draw cost] {} frames of {:.1f} ms; ms a frame (times a frame):{}; all {:.2f}", frames,
                double(now - start) / 19200.0 / frames, t, sum);
  }
  if (g_on) {
    std::string t;
    for (uint32_t i = 0; i < 20; ++i)
      if (const WholeKind &k = g_reasons[i]; k.n)
        t += fmt::format(" {}: {:.1f} x {:.0f} us (waited {:.0f}, most {:.0f});", i, double(k.n) / frames, double(k.ticks) / 19.2 / double(k.n),
                         double(k.waited) / 19.2 / double(k.n), double(k.most) / 19.2);
    ReportFirst(frames);
    REXLOG_INFO("[draw cost] the whole way, by why it is not native (a frame x each):{}", t);
    t.clear();
    for (uint32_t i = 0; i < kMarks; ++i)
      t += fmt::format(" {}:{:.2f}", i, double(g_marks[i]) / 19200.0 / frames);
    REXLOG_INFO("[draw cost] the whole way, ms a frame up to each mark (0 capture, 1 shaders and exports, 2 targets, 3 textures, 4 viewport, "
                "5 geometry, 6 constants, 7 key and pipeline, 8 bind, 9 streams to the end):{}", t);
    ReportNewNames(frames);
    std::vector<std::pair<uint64_t, uint64_t>> o;
    for (const auto &[key, k] : g_whole)
      o.emplace_back(k.ticks, key);
    std::sort(o.rbegin(), o.rend());
    for (size_t i = 0; i < o.size() && i < 8; ++i) {
      const WholeKind &k = g_whole[o[i].second];
      const auto &sh = g_whole_shaders[o[i].second];
      REXLOG_INFO("[draw cost]   vs {:016X} ps {:016X}: {:.2f} ms a frame, {:.1f} a frame x {:.0f} us (waited {:.0f}, most {:.0f})", sh.first,
                  sh.second, double(k.ticks) / 19200.0 / frames, double(k.n) / frames, double(k.ticks) / 19.2 / double(k.n),
                  double(k.waited) / 19.2 / double(k.n), double(k.most) / 19.2);
    }
  }
  for (WholeKind &k : g_reasons)
    k = {};
  g_whole.clear();
  for (uint64_t &m : g_marks)
    m = 0;
  for (uint32_t i = 0; i < kParts; ++i)
    g_ticks[i] = g_count[i] = 0;
  start = now;
  frames = 0;
  g_on = true;
}
}  // namespace mf2::draw_cost

namespace mf2::native_device {
uint64_t g_draw_name = 0, g_draw_base = 0;  // the game's Render thread's
// SetRenderState (table + 320, sub_88169A00) is in mf2_native_render.cpp: it tells what it changes.
void NoteRenderState(uint32_t object, uint32_t state, uint32_t old, uint32_t value) {
  if (object == g_sums.object)
    g_sums.render += Part(state, value) - Part(state, old);
}
}

// The mesh (stream 0, the index buffer, the declaration) is not told to Direct3D where our own draws take it from here
// (PassDraw): g_owed is what the D3DDevice does not have yet, told to it right before a draw that Direct3D's way still makes
// (PayDevice). Its other draws, the copies', bring their own.
enum : uint32_t { kOwedStream = 1, kOwedIndices = 2, kOwedDeclaration = 4, kOwedTextures = 8, kOwedConstants = 16, kOwedStates = 32, kOwedVs = 64, kOwedPs = 128, kOwedOutput = 256 };
uint32_t g_owed = 0;
uint32_t g_owed_streams = 0;  // kOwedStream: which
// How often the D3DDevice was told after all, by whom (with log_diagnostics: a [device told] line every 600 frames).
enum ToldBy : uint32_t { kToldRenderer, kToldDraw, kToldReader, kToldCount };
uint64_t g_told[kToldCount] = {};
// The textures (by the D3DDevice's slot: 0-15 the pixel shader's, 16-19 the vertex shader's) and sampler states: the engine's object has
// them, our draws take them from there; the D3DDevice is told a slot when its fetch constant is read (PayTextures).
uint32_t g_texture[32] = {};         // Direct3D's textures
uint32_t g_owed_textures = 0;        // slots whose texture it does not have
uint32_t g_owed_samplers[32] = {};   // a slot's sampler states it does not have, a bit each
uint32_t g_owed_sampler_slots = 0;
uint32_t g_set_samplers[32] = {};    // a slot's sampler states anyone ever set: the object has 0 for the others, not Direct3D's start value
// Render states the D3DDevice was not told, in the order they were first set since; the values are the object's.
uint8_t g_owed_states[kRenderStateCount];
uint32_t g_owed_state_count = 0;
uint64_t g_owed_state_bits[2] = {};
// Whose it is (the game's Render thread and the engine's object), as of the last setter.
PPCContext *g_set_ctx = nullptr;
uint8_t *g_set_base = nullptr;
uint32_t g_set_object = 0;
PPCContext *g_pay_ctx = nullptr;     // the draw's, while it is made
uint8_t *g_pay_base = nullptr;
uint32_t g_pay_object = 0;
#if MF2_OLD_RENDER_PATH
bool Lazy() {
  static std::atomic<int8_t> once{-1};
  return rex::OnceFlag(once, [] {
    return bool(REXCVAR_GET(mf2_native_state) && REXCVAR_GET(mf2_renut_direct) && !REXCVAR_GET(mf2_native_device_verify) &&
                !REXCVAR_GET(mf2_native_state_verify));
  });
}
#else
constexpr bool Lazy() { return true; }
#endif
// Guest functions of Direct3D's called from here: the caller's registers as they were after.
struct KeepRegisters {
  explicit KeepRegisters(PPCContext &c) : ctx(c), lr(c.lr) {
    PPCRegister *const regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12, &ctx.ctr};
    for (size_t i = 0; i < std::size(regs); ++i)
      kept[i] = regs[i]->u64;
  }
  ~KeepRegisters() {
    PPCRegister *const regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12, &ctx.ctr};
    for (size_t i = 0; i < std::size(regs); ++i)
      regs[i]->u64 = kept[i];
    ctx.lr = lr;
  }
  PPCContext &ctx;
  uint64_t kept[11];
  decltype(PPCContext::lr) lr;
};
bool g_paying_output = false; // Direct3D's own functions run: each calls others of the four
void PayStates() {
  if (!g_owed_state_count)
    return;
  PPCContext &ctx = *g_set_ctx;
  uint8_t *const base = g_set_base;
  const uint32_t device = Get32(base, g_set_object + kD3DDevice);
  const KeepRegisters keep(ctx);
  g_paying_output = true;  // (the scissor test's sets the scissor)
  for (uint32_t i = 0; i < g_owed_state_count; ++i) {
    const uint32_t state = g_owed_states[i], fn = Get32(base, device + 64 + 4 * state);  // Direct3D's setter of the state
    ctx.r3.u64 = device, ctx.r4.u64 = Get32(base, g_set_object + kRenderStates + 16 * state);
    ctx.ctr.u64 = fn;
    rex::runtime::ResolveIndirectFunction(fn)(ctx, base);
  }
  g_paying_output = false;
  g_owed_state_count = 0;
  g_owed_state_bits[0] = g_owed_state_bits[1] = 0;
  g_owed &= ~kOwedStates;
}
void PayShaders() {
  if (!(g_owed & (kOwedVs | kOwedPs)))
    return;
  const uint32_t owed = g_owed, device = Get32(g_set_base, g_set_object + kD3DDevice);
  g_owed &= ~(kOwedVs | kOwedPs);
  const KeepRegisters keep(*g_set_ctx);
  const auto original = [&](PPCFunc *fn, uint32_t shader) {
    g_set_ctx->r3.u64 = device, g_set_ctx->r4.u64 = shader;
    fn(*g_set_ctx, g_set_base);
  };
  if ((owed & kOwedVs) && !SetVertexShaderDirect(g_set_base, device, g_kept.vs))
    original(__imp__sub_88168890, g_kept.vs);
  if ((owed & kOwedPs) && !SetPixelShaderDirect(g_set_base, device, g_kept.ps))
    original(__imp__sub_88168A60, g_kept.ps);
}
// The targets, the viewport and the scissor (NativeOutput): what Direct3D's four setters make of them, from the values the engine gave.
struct OutputSet {
  int32_t x = 0, y = 0, width = 0, height = 0;  // SetViewport's
  float min_z = 0.0f, max_z = 1.0f;
  int32_t rect[4] = {};                         // SetScissorRect's, in force with the render state
};
OutputSet g_output;
uint32_t g_output_base_state = ~0u;             // the index of the scissor test's render state
constexpr uint32_t kDevFlags = 10940, kDevScissorTest = 12032, kDevViewport = 12824, kDevRect = 12852;
constexpr uint32_t kFullRect = 0x88000A40u, kFullViewport = 0x88000C5Cu;  // the values Direct3D sets with a new target
inline float GetFloat(const uint8_t *base, uint32_t at) { return std::bit_cast<float>(Get32(base, at)); }

bool ScissorTest(const uint8_t *base, uint32_t device) {
  if (g_output_base_state == ~0u) {
    g_output_base_state = kRenderStateCount;
    for (uint32_t i = 0; i < kRenderStateCount; ++i)
      if (Get32(base, device + 64 + 4 * i) == 0x88D73A08u)  // SetRenderState_ScissorTestEnable
        g_output_base_state = i;
  }
  if (g_output_base_state < kRenderStateCount && g_sums.object)
    return RenderStateOf(base, g_sums.object, g_output_base_state) != 0;
  return Get32(base, device + kDevScissorTest) != 0;
}
void MakeOutput(const uint8_t *base, uint32_t device) {
  renut::gpu::NativeOutput &o = renut::gpu::g_native_output;
  const OutputSet &g = g_output;
  int32_t l = g.x, t = g.y, r = g.x + g.width, b = g.y + g.height;
  if (ScissorTest(base, device))
    l = std::max(l, g.rect[0]), t = std::max(t, g.rect[1]), r = std::min(r, g.rect[2]), b = std::min(b, g.rect[3]);
  o.scissor[0] = (uint32_t(t) & 0x7FFF) << 16 | (uint32_t(l) & 0x7FFF);
  o.scissor[1] = (uint32_t(b) & 0x7FFF) << 16 | (uint32_t(r) & 0x7FFF);
  const float xs = float(g.width) * 0.5f, ys = float(g.height) * 0.5f;
  o.viewport[0] = xs, o.viewport[1] = xs + float(g.x);
  o.viewport[2] = -ys, o.viewport[3] = ys + float(g.y);
  o.viewport[4] = g.max_z - g.min_z, o.viewport[5] = g.min_z;
}
// Taken over from the D3DDevice, the first time and after its own functions ran.
void TakeOutput(const uint8_t *base, uint32_t device) {
  renut::gpu::NativeOutput &o = renut::gpu::g_native_output;
  for (uint32_t i = 0; i < 5; ++i)
    o.surface[i] = Get32(base, device + kDevTargets + 4 * i);
  g_output.x = int32_t(GetFloat(base, device + kDevViewport)), g_output.y = int32_t(GetFloat(base, device + kDevViewport + 4));
  g_output.width = int32_t(GetFloat(base, device + kDevViewport + 8)), g_output.height = int32_t(GetFloat(base, device + kDevViewport + 12));
  g_output.min_z = GetFloat(base, device + kDevViewport + 16), g_output.max_z = GetFloat(base, device + kDevViewport + 20);
  for (uint32_t i = 0; i < 4; ++i)
    g_output.rect[i] = int32_t(Get32(base, device + kDevRect + 4 * i));
  MakeOutput(base, device);
  o.device = device;
  o.on = true;
}
void SetViewportOwn(const uint8_t *base, uint32_t device, int32_t x, int32_t y, int32_t w, int32_t h, float min_z, float max_z) {
  const renut::gpu::NativeOutput &o = renut::gpu::g_native_output;
  const uint32_t surface = o.surface[0] ? o.surface[0] : o.surface[4];
  if (!surface)
    return;
  const uint32_t size = Get32(base, surface + 36);
  const int32_t right = std::min(x + w, int32_t(((size >> 18) & 0x3FFF) + 1)), bottom = std::min(y + h, int32_t(((size >> 3) & 0x7FFF) + 1));
  g_output.x = x, g_output.y = y, g_output.width = right - x, g_output.height = bottom - y;
  if (g_output.width < 0 || g_output.height < 0)
    g_output.width = g_output.height = 0;
  g_output.min_z = min_z, g_output.max_z = max_z;
  MakeOutput(base, device);
}
void ResetViewportOwn(const uint8_t *base, uint32_t device) {
  for (uint32_t i = 0; i < 4; ++i)
    g_output.rect[i] = int32_t(Get32(base, kFullRect + 4 * i));
  SetViewportOwn(base, device, int32_t(Get32(base, kFullViewport)), int32_t(Get32(base, kFullViewport + 4)), int32_t(Get32(base, kFullViewport + 8)),
                 int32_t(Get32(base, kFullViewport + 12)), GetFloat(base, kFullViewport + 16), GetFloat(base, kFullViewport + 20));
}
// Whether one of the four is ours now: with our drawing on, and not while the picture is drawn in tiles (this game never does).
bool OwnOutput(PPCContext &ctx, uint8_t *base, uint32_t device) {
  if (g_paying_output || !Lazy() || !g_sums.object || Get32(base, g_sums.object + kD3DDevice) != device || (base[device + kDevFlags] & 0x30))
    return false;
  if (!renut::gpu::g_native_output.on)
    TakeOutput(base, device);
  g_set_ctx = &ctx, g_set_base = base, g_set_object = g_sums.object;
  g_owed |= kOwedOutput;
  return true;
}
void PayOutput() {
  if (!(g_owed & kOwedOutput))
    return;
  g_owed &= ~kOwedOutput;
  PPCContext &ctx = *g_set_ctx;
  uint8_t *const base = g_set_base;
  const uint32_t device = Get32(base, g_set_object + kD3DDevice);
  const renut::gpu::NativeOutput &o = renut::gpu::g_native_output;
  const KeepRegisters keep(ctx);
  PPCRegister *const floats[] = {&ctx.f0, &ctx.f1, &ctx.f2, &ctx.f3, &ctx.f4, &ctx.f5, &ctx.f6, &ctx.f7, &ctx.f8, &ctx.f9, &ctx.f10, &ctx.f11, &ctx.f12, &ctx.f13};
  uint64_t kept[std::size(floats)];
  for (size_t i = 0; i < std::size(floats); ++i)
    kept[i] = floats[i]->u64;
  g_paying_output = true;
  for (uint32_t i = 0; i < 4; ++i)
    if (Get32(base, device + kDevTargets + 4 * i) != o.surface[i]) {
      ctx.r3.u64 = device, ctx.r4.u64 = i, ctx.r5.u64 = o.surface[i];
      __imp__sub_8816E2F8(ctx, base);
    }
  if (Get32(base, device + kDevTargets + 16) != o.surface[4]) {
    ctx.r3.u64 = device, ctx.r4.u64 = o.surface[4];
    __imp__sub_8816F4D8(ctx, base);
  }
  for (uint32_t i = 0; i < 4; ++i)
    Put32(base, device + kDevRect + 4 * i, uint32_t(g_output.rect[i]));
  ctx.r3.u64 = device;
  ctx.f1.f64 = g_output.x, ctx.f2.f64 = g_output.y, ctx.f3.f64 = g_output.width, ctx.f4.f64 = g_output.height;
  ctx.f5.f64 = g_output.min_z, ctx.f6.f64 = g_output.max_z;
  __imp__sub_8816E758(ctx, base);
  g_paying_output = false;
  for (size_t i = 0; i < std::size(floats); ++i)
    floats[i]->u64 = kept[i];
}

bool PayTextures(uint32_t slots) {
  PPCContext &ctx = *g_pay_ctx;
  uint8_t *const base = g_pay_base;
  const uint32_t device = Get32(base, g_pay_object + kD3DDevice);
  if (const uint32_t samplers = slots & g_owed_sampler_slots) {
    const KeepRegisters keep(ctx);
    for (uint32_t left = samplers; left; left &= left - 1) {
      const uint32_t s = uint32_t(std::countr_zero(left));
      const uint32_t at = g_pay_object + (s < kPixelSlots ? kPixelSamplers + kSamplerBytes * s : kVertexSamplers + kSamplerBytes * (s - kPixelSlots));
      for (uint32_t states = g_owed_samplers[s]; states; states &= states - 1) {
        const uint32_t i = uint32_t(std::countr_zero(states));
        const uint32_t fn = Get32(base, device + 468 + 4 * i);  // Direct3D's setter of the state
        ctx.r3.u64 = device, ctx.r4.u64 = s, ctx.r5.u64 = Get32(base, at + 16 * i);
        ctx.ctr.u64 = fn;
        rex::runtime::ResolveIndirectFunction(fn)(ctx, base);
      }
      g_owed_samplers[s] = 0;
    }
    g_owed_sampler_slots &= ~samplers;
  }
  for (uint32_t left = slots & g_owed_textures; left; left &= left - 1) {
    const uint32_t s = uint32_t(std::countr_zero(left));
    if (!SetTextureDirect(base, device, s, g_texture[s], (uint64_t(1) << 63) >> (s + 32)))
      return false;
    g_owed_textures &= ~(1u << s);
  }
  if (!g_owed_textures && !g_owed_sampler_slots)
    g_owed &= ~kOwedTextures;
  return true;
}
void TellDevice();
void PayDevice(PPCContext &ctx, uint8_t *base, uint32_t object);
struct PayScope {
  PayScope(PPCContext &ctx, uint8_t *base, uint32_t object) { g_pay_ctx = &ctx, g_pay_base = base, g_pay_object = object; }
  ~PayScope() { g_pay_ctx = nullptr; }
};
// Before a draw Direct3D's way that does not come through the object's four draw calls (its copies, table + 72 to + 108, bind textures on the
// object and draw from memory on the D3DDevice), where it is not made from the input.
namespace mf2::native_device {
void PayBound() { TellDevice(); }
}  // namespace mf2::native_device
void PayDevice(PPCContext &ctx, uint8_t *base, uint32_t object) {
  if (!g_owed) [[likely]]
    return;
  PayOutput();
  PayShaders();  // before the constants (it writes its own over them)
  PayStates();
  if (g_owed & kOwedTextures) {
    const PayScope scope(ctx, base, object);
    if (!PayTextures(~0u)) {
      static uint32_t logged = 0;
      if (logged++ < 8)
        REXLOG_WARN("[native device] a texture could not be told to the D3DDevice");
    }
  }
  if (g_owed & kOwedConstants)
    renut::gpu::NativeOwedRanges(Get32(base, object + kD3DDevice));
  const uint32_t owed = g_owed, device = Get32(base, object + kD3DDevice);
  g_owed = 0;
  // The original, in the one case it has to tell the command ring.
  const auto original = [&](PPCFunc *fn, uint64_t r4, uint64_t r5, uint64_t r6, uint64_t r7, uint64_t r8) {
    const KeepRegisters keep(ctx);
    ctx.r3.u64 = device, ctx.r4.u64 = r4, ctx.r5.u64 = r5, ctx.r6.u64 = r6, ctx.r7.u64 = r7, ctx.r8.u64 = r8;
    fn(ctx, base);
  };
  if (owed & kOwedDeclaration)
    SetDeclarationDirect(base, device, g_kept.declaration);
  if ((owed & kOwedIndices) && !SetIndicesDirect(base, device, g_kept.indices))
    original(__imp__sub_88163C60, g_kept.indices, 0, 0, 0, 0);
  for (uint32_t left = g_owed_streams; left; left &= left - 1) {
    const uint32_t i = uint32_t(std::countr_zero(left));
    if (!SetStreamDirect(base, device, i, g_kept.buffer[i], g_kept.offset[i], g_kept.stride[i]))
      original(__imp__sub_88163D50, i, g_kept.buffer[i], g_kept.offset[i], g_kept.stride[i], uint64_t(1) << (31 - (95 - i) / 3));
  }
  g_owed_streams = 0;
}

// A resource the draw uses gets the number of the fence to come, as Direct3D gives it to one it stops using: the game's Lock of it
// waits for that fence (its vertices may be read until the commands are sent).
inline void TagUsed(uint8_t *base, uint32_t resource, uint32_t tag) {
  if (resource && Get32(base, resource + 8) != tag)
    Put32(base, resource + 8, tag);
}

inline uint32_t FloatConst(const uint8_t *base, uint32_t at, uint32_t value) {  // Direct3D's: a float state times a constant of its, cut
  return uint32_t(int64_t(std::bit_cast<float>(value) * std::bit_cast<float>(Get32(base, at))));
}
// The render states as the pipeline and the draw take them, from the engine's own (Direct3D's setters' bits: the table 8909A83C, a setter and
// a default for each of the 101; NOTES.md). What no state sets is as Direct3D left it at its start.
void MakeStates() {
  const uint8_t *const base = g_set_base;
  const uint32_t object = g_sums.object, device = Get32(base, object + kD3DDevice);
  renut::gpu::NativeInput &in = renut::gpu::g_native_input;
  const renut::gpu::NativeOutput &out = renut::gpu::g_native_output;
  static uint32_t bound = ~0u;  // which targets there are: some states count only with theirs
  uint32_t now = 0;
  for (uint32_t i = 0; i < 5; ++i)
    now |= uint32_t(out.surface[i] != 0) << i;
  if (!g_stale_states && now == bound) [[likely]]
    return;
  g_stale_states = false;
  bound = now;
  ++in.states;
  const auto rs = [&](uint32_t state) { return RenderStateOf(base, object, state); };
  const auto bits = [&](uint32_t state, uint32_t count, uint32_t at) { return (rs(state) & ((1u << count) - 1u)) << at; };
  const bool depth = out.surface[4] != 0;
  in.depth_control = (Get32(base, device + 10548) & 8u) | (depth ? bits(10, 1, 1) | bits(27, 1, 0) : 0u) | bits(12, 1, 2) | bits(11, 3, 4) |
                     bits(28, 1, 7) | bits(32, 3, 8) | bits(29, 3, 11) | bits(31, 3, 14) | bits(30, 3, 17) | bits(39, 3, 20) |
                     bits(36, 3, 23) | bits(38, 3, 26) | bits(37, 3, 29);
  in.color_control = (Get32(base, device + 10556) & 0x00FFFFE0u) | bits(26, 3, 0) | bits(24, 1, 3) | bits(84, 1, 4) | bits(85, 8, 24);
  const float slope = std::bit_cast<float>(rs(51)) * std::bit_cast<float>(Get32(base, 0x880006F0u)), offset = std::bit_cast<float>(rs(52));
  in.bias_scale = slope, in.bias_offset = offset;
  in.mode_control = (Get32(base, device + 10568) & ~0x00209FFFu) | bits(14, 3, 0) | bits(13, 8, 3) |
                    (slope != 0.0f || offset != 0.0f ? 0x1800u : 0u) | bits(48, 1, 15) | bits(82, 1, 21);
  in.vte_control = rs(76) ? 1087u : 1024u;
  in.clip_control = rs(kClipPlaneEnable) & 63u;
  // Blending: on, the alpha's own factors or the colour's for it too.
  const uint32_t w = bits(18, 5, 0) | bits(20, 3, 5) | bits(19, 5, 8) | bits(21, 5, 16) | bits(23, 3, 21) | bits(22, 5, 24);
  if (!(rs(15) & 1))
    in.blend_control = 0x00010001u;
  else if (rs(16) & 1)
    in.blend_control = w;
  else
    in.blend_control = ((((w & 0x1010u) | ((w << 4) & 0x000FFFF0u)) << 12) & 0xEFEF0000u) | (w & 0xFFFFu);
  in.color_mask = 0;
  for (uint32_t i = 0; i < 4; ++i)
    if (out.surface[i])
      in.color_mask |= bits(53 + i, 4, 4 * i);
  in.stencil_ref_mask = bits(33, 8, 0) | bits(34, 8, 8) | bits(35, 8, 16);
  in.stencil_ref_mask_bf = bits(40, 8, 0) | bits(41, 8, 8) | bits(42, 8, 16);
  const float of255 = std::bit_cast<float>(Get32(base, 0x88000838u));
  in.alpha_ref = float(rs(25)) * of255;
  const uint32_t blend = rs(17);
  in.blend[0] = float((blend >> 16) & 255) * of255, in.blend[1] = float((blend >> 8) & 255) * of255;
  in.blend[2] = float(blend & 255) * of255, in.blend[3] = float(blend >> 24) * of255;
  in.aa_mask = rs(49) & 0xFFFFu;
  in.half_pixel = rs(81) & 1;
  const uint32_t point = FloatConst(base, 0x880C335Cu, rs(44)) & 0xFFFFu;
  in.point_size = point << 16 | point;
  in.point_min_max = FloatConst(base, 0x880006F0u, rs(47)) << 16 | (FloatConst(base, 0x880006F0u, rs(45)) & 0xFFFFu);
}
// A slot's fetch constant: the texture's words with the 20 sampler states between them (Direct3D's setters' bits: the table after the other).
bool MakeTextures(uint32_t slots) {
  const uint8_t *const base = g_set_base;
  const uint32_t object = g_sums.object;
  renut::gpu::NativeInput &in = renut::gpu::g_native_input;
  for (uint32_t left = slots & g_stale_fetch & ((1u << (kPixelSlots + kVertexSlots)) - 1u); left; left &= left - 1) {
    const uint32_t s = uint32_t(std::countr_zero(left));
    const uint32_t at = object + (s < kPixelSlots ? kPixelSamplers + kSamplerBytes * s : kVertexSamplers + kSamplerBytes * (s - kPixelSlots));
    // A state no one set is as Direct3D left it at its start: that is still in the fetch constant and in the bytes it keeps by the slot.
    const uint32_t device = Get32(base, object + kD3DDevice), start = device + kDevFetch + 24 * s, set = g_set_samplers[s];
    const uint32_t d[6] = {Get32(base, start), Get32(base, start + 4), 0, Get32(base, start + 12), Get32(base, start + 16), Get32(base, start + 20)};
    const auto ss = [&](uint32_t state, uint32_t unset) {
      if (!((set >> state) & 1))
        return unset;
      const uint32_t v = Get32(base, at + 16 * state);
      return v == kUnset ? Get32(base, kSamplerDefaults + 12 * state) : v;
    };
    uint32_t w[6];
    w[0] = (ss(0, d[0] >> 10) & 7) << 10 | (ss(1, d[0] >> 13) & 7) << 13 | (ss(2, d[0] >> 16) & 7) << 16;
    w[1] = uint32_t(ss(19, ~(d[1] >> 11) & 1) == 0) << 11;
    const uint32_t mag = ss(4, ((d[3] >> 19) & 3) | ((d[4] >> 10) & 1) << 2), min = ss(5, ((d[3] >> 21) & 3) | ((d[4] >> 11) & 1) << 2);
    const uint32_t mag_aniso = mag >> 2, min_aniso = min >> 2, slices = base[device + 12178 + s];
    const uint32_t aniso = (mag_aniso | min_aniso) ? Get32(base, 0x88001B70u + 4 * (ss(9, base[device + 12100 + s]) & 0xFFu)) & 7u : 0u;
    w[3] = ((mag_aniso | mag) & 3) << 19 | ((min_aniso | min) & 3) << 21 | (ss(6, d[3] >> 23) & 3) << 23 | aniso << 25;
    // A filter of its own between slices, or as the two others.
    const uint32_t z = (ss(10, slices) & 1) | (ss(11, slices >> 1) & 1) << 1 | (ss(12, slices >> 2) & 1) << 2;
    const uint32_t lod = (set >> 7) & 1 ? FloatConst(base, 0x8800B5F8u, ss(7, 0)) : d[4] >> 12;
    const uint32_t w5_15 = (set >> 15) & 1 ? FloatConst(base, 0x880534A4u, ss(15, 0)) : d[5] >> 5;
    w[4] = ((z & 4) ? z & 3 : ((w[3] >> 19) & 1) | ((w[3] >> 21) & 1) << 1) | (mag_aniso & 1) << 10 | (min_aniso & 1) << 11 | (lod & 0x3FFu) << 12 |
           (ss(16, d[4] >> 22) & 31) << 22 | (ss(17, d[4] >> 27) & 31) << 27;
    w[5] = uint32_t((ss(3, d[5] & 3)) != 0) | (ss(18, d[5] >> 2) & 1) << 2 | (ss(14, d[5] >> 3) & 3) << 3 | (w5_15 & 15u) << 5;
    w[2] = 0;
    if (const uint32_t texture = g_texture[s]) {
      const TextureWords t = TextureOf(base, texture);
      for (uint32_t i = 0; i < 6; ++i)
        if (i != 4)
          w[i] = (t.word[i] & t.mask[i]) | (w[i] & ~t.mask[i]);
      w[4] |= TextureLevels(t.word[4], ss(8, base[device + 12126 + s]) & 0xFFu, ss(13, base[device + 12152 + s]) & 0xFFu);
    }
    std::memcpy(in.fetch[s], w, sizeof(w));
    g_stale_fetch &= ~(1u << s);
  }
  return true;
}
inline void TagUsed(uint8_t *base, uint32_t resource, uint32_t tag);
void MakeStreams() {
  uint8_t *const base = g_set_base;
  renut::gpu::NativeInput &in = renut::gpu::g_native_input;
  const uint32_t tag = Get32(base, Get32(base, g_sums.object + kD3DDevice) + kDevFenceTag);
  in.vertex_shader = g_kept.vs, in.pixel_shader = g_kept.ps, in.declaration = g_kept.declaration, in.index_buffer = g_kept.indices;
  for (uint32_t i = 0; i < kMaxStreams; ++i) {
    in.stream_buffer[i] = g_kept.buffer[i];
    in.stream_stride[i] = g_kept.stride[i] & 0x3FCu;
    const Stream w = g_kept.buffer[i] ? StreamOf(base, g_kept.buffer[i], g_kept.offset[i], g_kept.stride[i]) : Stream{};
    in.stream_words[i][0] = w.address, in.stream_words[i][1] = w.bytes;
    TagUsed(base, g_kept.buffer[i], tag);
  }
  TagUsed(base, g_kept.indices, tag);
}
void TellDevice() {
  g_told[kToldRenderer] += g_owed != 0;
  if (g_set_ctx && g_sums.object)
    PayDevice(*g_set_ctx, g_set_base, g_sums.object);
}
void NameDraw(uint32_t primitive, uint64_t &name, uint64_t &without_textures) {
  const mf2::draw_cost::Span cost(mf2::draw_cost::kName);
  const Names n = NameOf(g_set_base, g_sums.object, Get32(g_set_base, g_sums.object + kD3DDevice), primitive);
  name = n.state, without_textures = n.base;
}
// A setter of ours ran: the game's Render thread and its context, for what is made from the engine's words later.
void ReportTold() {  // once a frame
  static uint32_t frames = 0;
  if (++frames % 600 != 0 || !REXCVAR_GET(log_diagnostics))
    return;
  static uint64_t last[kToldCount + 2] = {};
  const uint64_t now[kToldCount + 2] = {g_told[0], g_told[1], g_told[2], renut::gpu::g_device_draws[0], renut::gpu::g_device_draws[1]};
  REXLOG_INFO("[device told] in 600 frames: {} times for the renderer, {} for a draw not made from the input, {} for a reader of targets or viewport; "
              "draws made from the D3DDevice: {} the game's, {} another's (since the start {} and {})", now[0] - last[0], now[1] - last[1], now[2] - last[2],
              now[3] - last[3], now[4] - last[4], now[3], now[4]);
  std::copy(std::begin(now), std::end(now), std::begin(last));
}
inline void NoteSetter(PPCContext &ctx, uint8_t *base) { g_set_ctx = &ctx, g_set_base = base; }
// The D3DDevice's own setters are ours too: it is the engine's object's.
inline bool OwnDevice(const uint8_t *base, uint32_t device) {
  return Lazy() && g_sums.object && Get32(base, g_sums.object + kD3DDevice) == device && Get32(base, device + kDevFenceTag);
}

bool renut::gpu::NativeInputReady(uint32_t device_va) {
  if (!Lazy() || !g_native_output.on || g_native_output.device != device_va || !g_sums.object || !g_set_ctx || !device_va ||
      (g_set_base[device_va + kDevFlags] & 0x30) || !Get32(g_set_base, device_va + kDevFenceTag))
    return false;
  NativeInput &in = g_native_input;
  if (!in.make_states) {
    in.textures = g_texture;
    in.make_states = MakeStates, in.make_textures = MakeTextures, in.make_streams = MakeStreams;
    in.name = NameDraw, in.tell_device = TellDevice;
  }
  in.vertex_shader = g_kept.vs, in.pixel_shader = g_kept.ps, in.declaration = g_kept.declaration, in.index_buffer = g_kept.indices;
  return true;
}

// mf2_diag_item_repeat: would a draw prepared once for an item of the pass loop still be right a frame later?
bool ItemsOn() {
  static std::atomic<int8_t> once{-1};
  return rex::OnceFlag(once, [] { return bool(REXCVAR_GET(mf2_diag_item_repeat)); });
}
uint64_t HashOf(const uint8_t *base, uint32_t at, uint32_t bytes) {
  uint64_t h = bytes;
  for (uint32_t i = 0; i + 4 <= bytes; i += 4)
    h = Mix(h, Get32(base, at + i));
  return h;
}
struct ItemNow {
  uint32_t item = 0, tech = 0, material = 0, ranges = 0, registers = 0;
};
ItemNow g_item;
struct ItemSeen {
  uint32_t frame = 0, times = 0;  // times: in that frame
  uint64_t mesh = 0, material = 0, textures = 0, state = 0, place = 0, records = 0;
  uint32_t words[42] = {}, texture[kPixelSlots + kVertexSlots] = {};  // the material record's, the textures
};
struct ItemCounts {
  uint64_t draws = 0, outside = 0, again = 0, older = 0, fresh = 0, twice = 0, mesh = 0, material = 0, textures = 0, state = 0, place = 0, records = 0, all = 0;
  uint64_t hidden_textures = 0, hidden_state = 0, ranges = 0, registers = 0;
  uint64_t word[42] = {}, slot[kPixelSlots + kVertexSlots] = {}, sampler_only = 0;  // changed from the time before
};
ItemCounts g_items;
std::unordered_map<uint64_t, ItemSeen> g_items_seen;
void NoteItem(const uint8_t *base, uint32_t primitive, uint32_t start, uint32_t count, const Names &n, const renut::gpu::DrawMesh &mesh) {
  ItemCounts &c = g_items;
  if (!g_item.item) {
    ++c.outside;
    return;
  }
  ++c.draws;
  c.ranges += g_item.ranges, c.registers += g_item.registers;
  const uint32_t now = renut::gpu::CommandBufferSwaps(), node = Get32(base, g_item.item + 12);
  // The item, by what it is: the object, the piece of its mesh, the shaders it is drawn with (its pass).
  uint64_t key = Mix(uint64_t(node) << 32 | mesh.index_buffer, uint64_t(start) << 32 | count);
  key = Mix(Mix(key, uint64_t(mesh.stream0_buffer) << 32 | mesh.stream0_words[0]), uint64_t(mesh.vertex_shader) << 32 | mesh.pixel_shader);
  // (An object's constants: 48 bytes of its place.)
  const uint64_t mesh_hash = Mix(HashOf(base, g_item.tech, 60), primitive), material = HashOf(base, g_item.material, 168);
  const uint64_t place = node ? HashOf(base, node + 48, 48) : 0, records = uint64_t(g_item.tech) << 32 | g_item.material;
  // In several lists of the frame (a pass a shadow map ...): the second against the second.
  ItemSeen *at = &g_items_seen[key];
  if (at->frame == now) {
    ++c.twice;
    do {
      key = Mix(key, 1);
      at = &g_items_seen[key];
    } while (at->frame == now);
  }
  ItemSeen &s = *at;
  if (!s.frame) {
    ++c.fresh;
  } else {
    ++(s.frame + 1 == now ? c.again : c.older);
  }
  if (s.frame) {
    const bool m = s.mesh == mesh_hash, t = s.material == material, x = s.textures == n.textures, st = s.state == n.state;
    c.mesh += m, c.material += t, c.textures += x, c.state += st, c.place += s.place == place, c.records += s.records == records;
    c.all += x && st;
    for (uint32_t i = 0; i < 42; ++i)
      c.word[i] += s.words[i] != Get32(base, g_item.material + 4 * i);
    bool other = false;
    for (uint32_t i = 0; i < kPixelSlots + kVertexSlots; ++i)
      if (s.texture[i] != g_texture[i])
        ++c.slot[i], other = true;
    c.sampler_only += !x && !other;
    c.hidden_textures += m && t && !x;          // the records say nothing changed, but the textures did
    c.hidden_state += m && t && x && !st;       // the same for shaders, render states, targets and viewport
  }
  s = {now, s.times + 1, mesh_hash, material, n.textures, n.state, place, records};
  for (uint32_t i = 0; i < 42; ++i)
    s.words[i] = Get32(base, g_item.material + 4 * i);
  std::copy_n(g_texture, kPixelSlots + kVertexSlots, s.texture);
}
void ReportItems() {  // once a frame
  static uint32_t frames = 0;
  if (!ItemsOn() || ++frames % 300)
    return;
  const ItemCounts &c = g_items;
  const double d = double(std::max<uint64_t>(c.draws, 1)), k = double(std::max<uint64_t>(c.draws - c.fresh, 1));
  REXLOG_INFO("[items] {:.0f} draws a frame from the pass loop, {:.0f} indexed ones from elsewhere; of the loop's {:.1f} % were in the frame before, {:.1f} % twice in "
              "one, {:.1f} % in an older one, {:.1f} % new", double(c.draws) / 300, double(c.outside) / 300, 100 * c.again / d, 100 * c.twice / d,
              100 * c.older / d, 100 * c.fresh / d);
  REXLOG_INFO("[items] of those known: the same mesh record {:.2f} %, material {:.2f}, textures and samplers {:.2f}, state {:.2f}, all of it {:.2f}; the "
              "object's place {:.1f}; the records at the same address {:.1f}", 100 * c.mesh / k, 100 * c.material / k, 100 * c.textures / k, 100 * c.state / k,
              100 * c.all / k, 100 * c.place / k, 100 * c.records / k);
  REXLOG_INFO("[items] both records the same but other textures: {} ({:.3f} %), other state {} ({:.3f} %); constants an item: {:.1f} ranges, {:.1f} registers; "
              "{} items known", c.hidden_textures, 100 * c.hidden_textures / k, c.hidden_state, 100 * c.hidden_state / k, c.ranges / d, c.registers / d,
              g_items_seen.size());
  std::string words, slots;
  for (uint32_t i = 0; i < 42; ++i)
    if (c.word[i])
      words += fmt::format(" +{}:{:.1f}", 4 * i, 100 * c.word[i] / k);
  for (uint32_t i = 0; i < kPixelSlots + kVertexSlots; ++i)
    if (c.slot[i])
      slots += fmt::format(" {}:{:.2f}", i, 100 * c.slot[i] / k);
  REXLOG_INFO("[items] % changed, the material record's words:{}; textures by slot:{}; only sampler states {:.2f}", words, slots, 100 * c.sampler_only / k);
  g_items = {};
  if (g_items_seen.size() > 100000)
    g_items_seen.clear();
}

// The engine's indexed draw, ours in the place of Direct3D's (881651C0 and all behind it). False: that one has to make it.
bool PassDraw(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t primitive, uint32_t base_vertex, uint32_t start, uint32_t primitives) {
  if (!Lazy() || base[object + kInstanced] || primitive > 7)
    return false;
  const uint32_t device = Get32(base, object + kD3DDevice), tag = Get32(base, device + kDevFenceTag);
  if (!tag || !device)
    return false;
  renut::gpu::DrawMesh mesh;
  mesh.declaration = g_kept.declaration;
  mesh.index_buffer = g_kept.indices;
  mesh.stream0_buffer = g_kept.buffer[0];
  if (!mesh.declaration || !mesh.index_buffer || !mesh.stream0_buffer)
    return false;
  const Stream stream = StreamOf(base, mesh.stream0_buffer, g_kept.offset[0], g_kept.stride[0]);
  mesh.stream0_words[0] = stream.address;
  mesh.stream0_words[1] = stream.bytes;
  mesh.stream0_stride = stream.stride;
  mesh.textures = g_texture;
  mesh.vertex_shader = g_kept.vs;
  mesh.pixel_shader = g_kept.ps;
  g_set_ctx = &ctx, g_set_base = base, g_set_object = object;
  // Indices of so many primitives: the table of 88165148 (88001678: a factor and a sum for each type).
  const uint32_t count = Get32(base, 0x88001678u + 8 * primitive) * primitives + Get32(base, 0x88001678u + 8 * primitive + 4);
  renut::gpu::NativeMeshAhead(mesh, start, count);
  uint64_t name, without_textures;
  {
    const mf2::draw_cost::Span cost(mf2::draw_cost::kName);
    const Names n = NameOf(base, object, device, primitive);
    name = n.state, without_textures = n.base;
    renut::gpu::NativeStateAhead(name);
    if (ItemsOn()) [[unlikely]] {
      NoteItem(base, primitive, start, count, n, mesh);
      g_item = {};
    }
  }
  if (!renut::gpu::NativePassDraw(device, primitive, int32_t(base_vertex), start, count, name, without_textures, mesh)) {
    if (mf2::draw_cost::g_on && mf2::draw_cost::g_reason == 2) [[unlikely]] {
      const Names n = NameOf(base, object, device, primitive);
      NoteNewName(base, object, device, primitive, n.pipeline, n.textures);
    }
    return false;
  }
  TagUsed(base, mesh.stream0_buffer, tag);
  TagUsed(base, mesh.index_buffer, tag);
  return true;
}

namespace mf2::native_device {
bool SetTexture(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t slot, uint32_t texture) {
  if (!Lazy() || slot >= kPixelSlots + kVertexSlots || (renut::gpu::g_native_off & 16))
    return false;
  const uint32_t device = Get32(base, object + kD3DDevice), tag = Get32(base, device + kDevFenceTag);
  if (!tag)
    return false;  // (the command ring's case: SetTextureDirect)
  if (const uint32_t old = g_texture[slot])
    Put32(base, old + 8, tag);  // as Direct3D: the game's Lock of it waits for the draws before
  g_texture[slot] = texture;
  g_stale_fetch |= 1u << slot;
  g_owed_textures |= 1u << slot;
  g_owed |= kOwedTextures;
  g_set_ctx = &ctx, g_set_base = base, g_set_object = object;
  return true;
}
bool OweRenderState(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t state) {
  g_stale_states = true;
  if (!Lazy() || state >= kRenderStateCount || (g_owed_state_count && object != g_set_object))
    return false;
  if (!((g_owed_state_bits[state / 64] >> (state % 64)) & 1)) {
    g_owed_state_bits[state / 64] |= uint64_t(1) << (state % 64);
    g_owed_states[g_owed_state_count++] = uint8_t(state);
  }
  g_owed |= kOwedStates;
  g_set_ctx = &ctx, g_set_base = base, g_set_object = object;
  if (state == g_output_base_state && renut::gpu::g_native_output.on) {
    MakeOutput(base, Get32(base, object + kD3DDevice));
    g_owed |= kOwedOutput;
  }
  return true;
}
void NoteTexture(uint32_t slot, uint32_t texture) {
  if (slot < 32) {
    g_texture[slot] = texture;
    g_stale_fetch |= 1u << slot;
    g_owed_textures &= ~(1u << slot);
  }
}
bool DrawsOwn(const uint8_t *base, uint32_t object) { return Lazy() && Get32(base, object) == 0x88001978u; }
void ItemBegin(const uint8_t *, uint32_t item, uint32_t tech, uint32_t material) {
  if (ItemsOn()) [[unlikely]]
    g_item = {item, tech, material};
}
void BindDeclaration(const uint8_t *base, uint32_t declaration) {
  g_kept.declaration = DeclarationOf(base, declaration);
  g_owed |= kOwedDeclaration;
}
void BindIndices(uint8_t *base, uint32_t object, uint32_t indices) {
  g_owed |= kOwedIndices;
  g_kept.indices = IndicesOf(base, indices);
  Put32(base, object + kIndices, indices);
  Put32(base, object + kIndexBuffer, indices);
}
void BindStream0(uint8_t *base, uint32_t object, uint32_t buffer, uint32_t offset, uint32_t stride) {
  g_kept.buffer[0] = BufferOf(base, buffer), g_kept.offset[0] = offset, g_kept.stride[0] = stride;
  g_owed |= kOwedStream, g_owed_streams |= 1u;
  Put32(base, object + kStreams, buffer);
}
}  // namespace mf2::native_device

namespace {
void ReadTarget(PPCFunc *original, PPCContext &ctx, uint8_t *base, uint32_t which) {
  const uint32_t at = ctx.r3.u32 + kDevTargets + 4 * which, had = Get32(base, at);
  const bool ours = (g_owed & kOwedOutput) && !g_paying_output && renut::gpu::g_native_output.device == ctx.r3.u32;
  if (ours)
    Put32(base, at, renut::gpu::g_native_output.surface[which]);
  original(ctx, base);
  if (ours)
    Put32(base, at, had);
}
// Direct3D's own function, on a D3DDevice that has been told all; ours is taken from it again after.
void PassOutput(PPCFunc *original, PPCContext &ctx, uint8_t *base) {
  const uint32_t device = ctx.r3.u32;
  const bool ours = !g_paying_output && renut::gpu::g_native_output.on;
  if (ours)
    PayOutput();
  original(ctx, base);
  if (ours && g_sums.object && Get32(base, g_sums.object + kD3DDevice) == device)
    TakeOutput(base, device);
}
// Kept by its address while no shader object went (its record is read once then).
bool ShaderHasOnlyFloats(const uint8_t *base, uint32_t shader, uint32_t kind) {
  struct Seen {
    uint32_t shader, forgotten;
    bool plain;
  };
  static Seen seen[2][256];
  Seen &k = seen[kind][(shader * 0x9E3779B1u) >> 24];
  const uint32_t forgotten = renut::gpu::NativeShadersForgotten();
  if (k.shader != shader || k.forgotten != forgotten || !shader) {
    k = {shader, forgotten, OnlyFloatConstants(base, ShaderBlock(base, shader, kind))};
    static uint32_t logged = 0;
    if (!k.plain && logged++ < 16)
      REXLOG_INFO("[native device] {} shader {:08X} has bools or loop counts built in: Direct3D is told", kNames[kKindVs + kind], shader);
  }
  return k.plain;
}
}  // namespace

// The setters of the table without the recompiled code (mf2_native_setters.h): the object's own word, then Direct3D's part.
// Each answers 1, as the originals. (The values the callers' registers are left with are not theirs: nobody reads them.)

// SetStreamSource (r3 the object, r4 the stream, r5 the buffer, r6 its offset, r7 the stride): table + 380.
extern "C" REX_FUNC(sub_88163E70) {
  const uint32_t object = ctx.r3.u32, s = ctx.r4.u32, buffer = ctx.r5.u32;
  if (s < kMaxStreams) {
    const uint32_t device = Get32(base, object + kD3DDevice), d3d = BufferOf(base, buffer);
    if (const uint32_t tag = Lazy() ? Get32(base, device + kDevFenceTag) : 0) {
      if (g_kept.buffer[s] && g_kept.buffer[s] != d3d)
        Put32(base, g_kept.buffer[s] + 8, tag);  // (as Direct3D: it was used until here)
      g_kept.buffer[s] = d3d, g_kept.offset[s] = ctx.r6.u32, g_kept.stride[s] = ctx.r7.u32;
      g_owed |= kOwedStream, g_owed_streams |= 1u << s;
      Put32(base, object + kStreams + 4 * s, buffer);
      ctx.r3.u64 = 1;
      return;
    }
    g_kept.buffer[s] = d3d, g_kept.offset[s] = ctx.r6.u32, g_kept.stride[s] = ctx.r7.u32;
    g_owed_streams &= ~(1u << s);
    if (SetStreamDirect(base, device, s, d3d, ctx.r6.u32, ctx.r7.u32)) [[likely]] {
      Put32(base, object + kStreams + 4 * s, buffer);
      ctx.r3.u64 = 1;
      return;
    }
  }
  __imp__sub_88163E70(ctx, base);
}

// SetIndices (r3 the object, r4 the index buffer): table + 388.
extern "C" REX_FUNC(sub_88163CF0) {
  const uint32_t object = ctx.r3.u32, indices = ctx.r4.u32;
  const bool lazy = Lazy();
  g_kept.indices = IndicesOf(base, indices);
  if (lazy || SetIndicesDirect(base, Get32(base, object + kD3DDevice), IndicesOf(base, indices))) [[likely]] {
    if (lazy)
      g_owed |= kOwedIndices;
    Put32(base, object + kIndices, indices);
    Put32(base, object + kIndexBuffer, indices);
    ctx.r3.u64 = 1;
    return;
  }
  __imp__sub_88163CF0(ctx, base);
}

// SetVertexDeclaration (r3 the object, r4 the declaration): table + 392.
extern "C" REX_FUNC(sub_881620F0) {
  g_kept.declaration = DeclarationOf(base, ctx.r4.u32);
  if (Lazy())
    g_owed |= kOwedDeclaration;
  else
    SetDeclarationDirect(base, Get32(base, ctx.r3.u32 + kD3DDevice), g_kept.declaration);
  ctx.r3.u64 = 1;
}

// SetShader (r3 the object, r4 0 vertex / 1 pixel, r5 the shader): table + 328.
extern "C" REX_FUNC(sub_88167BB0) {
  const uint32_t object = ctx.r3.u32, kind = ctx.r4.u32, shader = ctx.r5.u32;
  if (kind <= 1) {
    const uint32_t device = Get32(base, object + kD3DDevice), d3d = ShaderOf(base, shader);
    if (const uint32_t tag = Lazy() ? Get32(base, device + kDevFenceTag) : 0; tag && ShaderHasOnlyFloats(base, d3d, kind)) {
      uint32_t &kept = kind ? g_kept.ps : g_kept.vs;
      if (kept)
        Put32(base, kept + 8, tag);  // (as Direct3D: it was used until here)
      kept = d3d;
      g_sampled_vs = g_sampled_ps = 0;
      Put32(base, object + (kind ? kPixelShader : kVertexShader), shader);
      g_owed |= kind ? kOwedPs : kOwedVs;
      g_set_ctx = &ctx, g_set_base = base, g_set_object = object;
      ctx.r3.u64 = 1;
      return;
    }
    if (kind ? SetPixelShaderDirect(base, device, d3d) : SetVertexShaderDirect(base, device, d3d)) [[likely]] {
      (kind ? g_kept.ps : g_kept.vs) = d3d;
      g_owed &= ~(kind ? kOwedPs : kOwedVs);
      g_sampled_vs = g_sampled_ps = 0;  // (another shader can be where a freed one was)
      Put32(base, object + (kind ? kPixelShader : kVertexShader), shader);
      ctx.r3.u64 = 1;
      return;
    }
  }
  __imp__sub_88167BB0(ctx, base);
}

// Direct3D's SetVertexShader and SetPixelShader (r3 the D3DDevice, r4 the shader), called by Direct3D's own copies too, past the
// object. They also write the constants built into the shader over the device's.
extern "C" REX_FUNC(sub_88168890) {
  const uint32_t device = ctx.r3.u32, shader = ctx.r4.u32;
  g_sampled_vs = g_sampled_ps = 0;
  if (OwnDevice(base, device) && ShaderHasOnlyFloats(base, shader, 0)) {
    if (g_kept.vs)
      Put32(base, g_kept.vs + 8, Get32(base, device + kDevFenceTag));
    g_kept.vs = shader;
    g_owed |= kOwedVs;
    NoteSetter(ctx, base);
    return;
  }
  PayShaders();  // (the engine's own first: it writes its constants)
  g_kept.vs = shader;
  __imp__sub_88168890(ctx, base);
}
extern "C" REX_FUNC(sub_88168A60) {
  const uint32_t device = ctx.r3.u32, shader = ctx.r4.u32;
  g_sampled_vs = g_sampled_ps = 0;
  if (OwnDevice(base, device) && ShaderHasOnlyFloats(base, shader, 1)) {
    if (g_kept.ps)
      Put32(base, g_kept.ps + 8, Get32(base, device + kDevFenceTag));
    g_kept.ps = shader;
    g_owed |= kOwedPs;
    NoteSetter(ctx, base);
    return;
  }
  PayShaders();  // (the engine's own first: it writes its constants)
  g_kept.ps = shader;
  __imp__sub_88168A60(ctx, base);
}

// Direct3D's SetVertexDeclaration (r4), SetIndices (r4), SetStreamSource (r4 the stream, r5 the buffer, r6 its offset, r7 the stride) and
// SetTexture (r4 the slot, r5 the texture) on the D3DDevice (r3): the copies' and the instanced draw's.
extern "C" REX_FUNC(sub_881620D8) {
  g_kept.declaration = ctx.r4.u32;
  if (!OwnDevice(base, ctx.r3.u32))
    return __imp__sub_881620D8(ctx, base);
  g_owed |= kOwedDeclaration;
  NoteSetter(ctx, base);
}
extern "C" REX_FUNC(sub_88163C60) {
  const uint32_t old = g_kept.indices;
  g_kept.indices = ctx.r4.u32;
  if (!OwnDevice(base, ctx.r3.u32))
    return __imp__sub_88163C60(ctx, base);
  if (old)
    Put32(base, old + 8, Get32(base, ctx.r3.u32 + kDevFenceTag));
  g_owed |= kOwedIndices;
  NoteSetter(ctx, base);
}
extern "C" REX_FUNC(sub_88163D50) {
  const uint32_t stream = ctx.r4.u32;
  if (stream >= kMaxStreams)
    return __imp__sub_88163D50(ctx, base);
  const uint32_t old = g_kept.buffer[stream];
  g_kept.buffer[stream] = ctx.r5.u32, g_kept.offset[stream] = ctx.r6.u32, g_kept.stride[stream] = ctx.r7.u32;
  if (!OwnDevice(base, ctx.r3.u32))
    return __imp__sub_88163D50(ctx, base);
  if (old)
    Put32(base, old + 8, Get32(base, ctx.r3.u32 + kDevFenceTag));
  g_owed |= kOwedStream, g_owed_streams |= 1u << stream;
  NoteSetter(ctx, base);
}
extern "C" REX_FUNC(sub_88167510) {
  const uint32_t slot = ctx.r4.u32;
  if (OwnDevice(base, ctx.r3.u32) && mf2::native_device::SetTexture(ctx, base, g_sums.object, slot, ctx.r5.u32))
    return;
  mf2::native_device::NoteTexture(slot, ctx.r5.u32);
  __imp__sub_88167510(ctx, base);
}

// Direct3D's GetVertexShader, GetPixelShader and GetVertexDeclaration (r3 the D3DDevice): the copies ask what is set, to put it back after.
// They read one word, which gets what is set; the D3DDevice is told nothing.
extern "C" REX_FUNC(sub_88182ED0) {
  if (g_owed & kOwedVs)
    Put32(base, ctx.r3.u32 + kDevSetVertexShader, g_kept.vs);
  __imp__sub_88182ED0(ctx, base);
}
extern "C" REX_FUNC(sub_88182F18) {
  if (g_owed & kOwedPs)
    Put32(base, ctx.r3.u32 + kDevSetPixelShader, g_kept.ps);
  __imp__sub_88182F18(ctx, base);
}
extern "C" REX_FUNC(sub_8814A308) {
  if (g_owed & kOwedDeclaration)
    Put32(base, ctx.r3.u32 + kDevSetDeclaration, g_kept.declaration);
  __imp__sub_8814A308(ctx, base);
}

// Direct3D's SetRenderTarget (r3 the D3DDevice, r4 which, r5 the surface), SetDepthStencilSurface (r4 the surface), SetViewport (r4: x, y, width,
// height, min z, max z) and SetScissorRect (r4: left, top, right, bottom): the engine's object calls them.
extern "C" REX_FUNC(sub_8816E2F8) {
  if (ctx.r4.u32 > 3 || !OwnOutput(ctx, base, ctx.r3.u32))
    return PassOutput(__imp__sub_8816E2F8, ctx, base);
  renut::gpu::NativeOutput &o = renut::gpu::g_native_output;
  o.surface[ctx.r4.u32] = ctx.r5.u32;
  if (ctx.r4.u32 == 0 && (ctx.r5.u32 || o.surface[4]))
    ResetViewportOwn(base, ctx.r3.u32);
}
extern "C" REX_FUNC(sub_8816F4D8) {
  if (!OwnOutput(ctx, base, ctx.r3.u32))
    return PassOutput(__imp__sub_8816F4D8, ctx, base);
  renut::gpu::NativeOutput &o = renut::gpu::g_native_output;
  o.surface[4] = ctx.r4.u32;
  if (ctx.r4.u32 && !o.surface[0])
    ResetViewportOwn(base, ctx.r3.u32);
}
extern "C" REX_FUNC(sub_8816E6D8) {
  if (!OwnOutput(ctx, base, ctx.r3.u32))
    return PassOutput(__imp__sub_8816E6D8, ctx, base);
  const uint32_t v = ctx.r4.u32;
  SetViewportOwn(base, ctx.r3.u32, int32_t(Get32(base, v)), int32_t(Get32(base, v + 4)), int32_t(Get32(base, v + 8)), int32_t(Get32(base, v + 12)),
                 GetFloat(base, v + 16), GetFloat(base, v + 20));
}
extern "C" REX_FUNC(sub_8816E9B0) {
  if (!OwnOutput(ctx, base, ctx.r3.u32))
    return PassOutput(__imp__sub_8816E9B0, ctx, base);
  for (uint32_t i = 0; i < 4; ++i)
    g_output.rect[i] = int32_t(Get32(base, ctx.r4.u32 + 4 * i));
  MakeOutput(base, ctx.r3.u32);
}
// What reads them from the D3DDevice: GetDepthStencilSurface, GetRenderTarget, GetViewport, and the functions of a library that draws with
// Direct3D itself.
#define MF2_OUTPUT_READER(name)       \
  extern "C" REX_FUNC(name) {         \
    if (g_set_ctx && !g_paying_output) \
      g_told[kToldReader] += (g_owed & kOwedOutput) != 0, PayOutput(); \
    __imp__##name(ctx, base);         \
  }
MF2_OUTPUT_READER(sub_88197B10)
MF2_OUTPUT_READER(sub_88D71760)
MF2_OUTPUT_READER(sub_88D72620)
MF2_OUTPUT_READER(sub_88D72660)
MF2_OUTPUT_READER(sub_88D726A0)
MF2_OUTPUT_READER(sub_88D72B98)
MF2_OUTPUT_READER(sub_88D72C30)
MF2_OUTPUT_READER(sub_88D72CC8)
MF2_OUTPUT_READER(sub_88D72D60)
MF2_OUTPUT_READER(sub_88D7A080)
#undef MF2_OUTPUT_READER
// GetDepthStencilSurface and GetRenderTarget (r4 which) read one word, which gets what is set (PayOutput tells by it: told in full then).
extern "C" REX_FUNC(sub_8818EB70) {
  ReadTarget(__imp__sub_8818EB70, ctx, base, 4);
}
extern "C" REX_FUNC(sub_881886E8) {
  ReadTarget(__imp__sub_881886E8, ctx, base, ctx.r4.u32 & 3);
}

// What the engine's Present still has of Direct3D's (8813F3E8), and the Hi-Z functions: r3 the D3DDevice.
// All the targets at once (r4: the depth surface, then four colour ones), past the four setters.
extern "C" REX_FUNC(sub_8818AE10) {
  const uint32_t device = ctx.r3.u32, set = ctx.r4.u32;
  if (!OwnOutput(ctx, base, device))
    return PassOutput(__imp__sub_8818AE10, ctx, base);
  renut::gpu::NativeOutput &o = renut::gpu::g_native_output;
  o.surface[4] = Get32(base, set);
  for (uint32_t i = 0; i < 4; ++i)
    o.surface[i] = Get32(base, set + 4 + 4 * i);
  if (o.surface[0] || o.surface[4])
    ResetViewportOwn(base, device);
}
// The console's GPU waits there until the CPU lets it on: no GPU runs Direct3D's commands. The engine waits for a ticket that is not 0 and gives it
// back (88779C40).
extern "C" REX_FUNC(sub_88D71C68) {
  if (!OwnDevice(base, ctx.r3.u32))
    return __imp__sub_88D71C68(ctx, base);
  ctx.r3.u64 = 1;
}
extern "C" REX_FUNC(sub_88D71870) {
  if (!OwnDevice(base, ctx.r3.u32) || ctx.r4.u64 != 1)
    __imp__sub_88D71870(ctx, base);
}
// Only commands for it: the end of the frame's (881957C8), Hi-Z and Hi-stencil put away and taken back (88143338, 88184360).
extern "C" REX_FUNC(sub_881957C8) {
  if (!OwnDevice(base, ctx.r3.u32))
    __imp__sub_881957C8(ctx, base);
}
extern "C" REX_FUNC(sub_88143338) {
  if (!OwnDevice(base, ctx.r3.u32))
    __imp__sub_88143338(ctx, base);
}
extern "C" REX_FUNC(sub_88184360) {
  if (!OwnDevice(base, ctx.r3.u32))
    __imp__sub_88184360(ctx, base);
}

// SetSamplerState (r3 the object, r4 0 vertex / 1 pixel, r5 the slot, r6 the state * 4, r7 its value): table + 344.
extern "C" REX_FUNC(sub_88166A28) {
  const uint32_t object = ctx.r3.u32, kind = ctx.r4.u32, slot = ctx.r5.u32, value = ctx.r7.u32;
  if (kind <= 1 && slot < (kind ? kPixelSlots : kVertexSlots)) {
    const uint32_t at = object + (kind ? kPixelSamplers : kVertexSamplers) + kSamplerBytes * slot + 4 * ctx.r6.u32;
    const uint32_t old = Get32(base, at);
    if (old == value) {
      ctx.r3.u64 = ctx.r7.u64;
      return;
    }
    const uint32_t reg = kind ? slot : slot + kPixelSlots, state = ctx.r6.u32 >> 2;
    g_stale_fetch |= 1u << reg;
    if (state < kSamplerStateCount)
      g_set_samplers[reg] |= 1u << state;
    if (object == g_sums.object)
      g_sums.sampler[reg] += Part(state, value) - Part(state, old);
    if (state < kSamplerStateCount && Lazy() && !(renut::gpu::g_native_off & 16)) {
      Put32(base, at, value);
      g_owed_samplers[reg] |= 1u << state;
      g_owed_sampler_slots |= 1u << reg;
      g_owed |= kOwedTextures;
      g_set_ctx = &ctx, g_set_base = base, g_set_object = object;
      ctx.r3.u64 = old;
      return;
    }
  }
  __imp__sub_88166A28(ctx, base);
}

// SetShaderConstantF (r3 the object, r4 0 vertex / 1 pixel, r5 the first register, r6 the values, r7 how many): table + 332. The values
// go where Direct3D keeps them; what it would mark for its command ring, the next draw of ours pushes as set (NativeConstantRange).
extern "C" REX_FUNC(sub_88164B68) {
  const uint32_t kind = ctx.r4.u32, first = ctx.r5.u32, data = ctx.r6.u32, count = ctx.r7.u32;
  if (kind > 1 || !count || first >= 256 || count > 256 - first || !Lazy())
    return __imp__sub_88164B68(ctx, base);
  if (g_item.item) [[unlikely]]  // (only with mf2_diag_item_repeat)
    ++g_item.ranges, g_item.registers += count;
  const uint32_t device = Get32(base, ctx.r3.u32 + kD3DDevice), to = device + (kind ? 6016u : 1920u) + 16 * first;
  std::memmove(base + to, base + data, 16 * count);
  for (uint32_t page = to >> 12; page <= (to + 16 * count - 1) >> 12; ++page)
    base[page] = 0;
  if (renut::gpu::NativeConstantRange(device, kind == 1, first, count)) {
    g_owed |= kOwedConstants;
    g_set_ctx = &ctx, g_set_base = base, g_set_object = ctx.r3.u32;
  } else {
    uint64_t bits = 0;
    for (uint32_t g = first / 4; g <= (first + count - 1) / 4; ++g)
      bits |= uint64_t(1) << (63 - g);
    Put64(base, device + 8 * kind, Get64(base, device + 8 * kind) | bits);
  }
  ctx.r3.u64 = 1;
}

namespace {
inline void TellUnlessReady(PPCContext &ctx, uint8_t *base) {
  if (Lazy())
    g_set_ctx = &ctx, g_set_base = base, g_set_object = ctx.r3.u32;
  if (!renut::gpu::NativeInputReady(Get32(base, ctx.r3.u32 + kD3DDevice))) {
    g_told[kToldDraw] += g_owed != 0;
    PayDevice(ctx, base, ctx.r3.u32);
  }
}
}  // namespace
// DrawIndexedPrimitive, DrawPrimitive, and both from memory: table + 408, 412, 416, 420.
extern "C" REX_FUNC(sub_88165148) {
  // r4 the primitive type, r5 the base vertex, r7 the first index, r8 how many primitives
  if (PassDraw(ctx, base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r7.u32, ctx.r8.u32)) [[likely]] {
    ctx.r3.u64 = 1;
    return;
  }
  TellUnlessReady(ctx, base);
  if (VerifyOn()) [[unlikely]]
    Verify(base, ctx.r3.u32, ctx.r4.u32, true, false);
  const NamedDraw named(base, ctx);
  __imp__sub_88165148(ctx, base);
}
extern "C" REX_FUNC(sub_887819A8) {
  TellUnlessReady(ctx, base);
  if (VerifyOn()) [[unlikely]]
    Verify(base, ctx.r3.u32, ctx.r4.u32, false, false);
  const NamedDraw named(base, ctx);
  __imp__sub_887819A8(ctx, base);
}
extern "C" REX_FUNC(sub_881843F8) {
  TellUnlessReady(ctx, base);
  if (VerifyOn()) [[unlikely]]
    Verify(base, ctx.r3.u32, ctx.r4.u32, true, true);
  const NamedDraw named(base, ctx);
  __imp__sub_881843F8(ctx, base);
}
extern "C" REX_FUNC(sub_887819F8) {
  TellUnlessReady(ctx, base);
  if (VerifyOn()) [[unlikely]]
    Verify(base, ctx.r3.u32, ctx.r4.u32, false, true);
  const NamedDraw named(base, ctx);
  __imp__sub_887819F8(ctx, base);
}
