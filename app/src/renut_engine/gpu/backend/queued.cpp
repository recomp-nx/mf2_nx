/**
 * @file    gpu/backend/queued.cpp
 */
#include "renut_engine/gpu/backend/queued.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>

#include "renut_engine/gpu/guest/callbacks.h"
#include "renut_engine/gpu/guest/command_buffers.h"
#include "renut_engine/gpu/d3d/d3d.h"
#include "renut_engine/gpu/guest/guest_memory.h"

#include "cpu/mf2_draw_cost.h"  // mf2_nx (2026-12-26)
namespace mf2::native_device {
extern uint64_t g_draw_name, g_draw_base;
void PayBound();  // cpu/mf2_native_device.cpp
}
namespace mf2::main_phases {  // cpu/mf2_main_phases.cpp (2026-12-06)
bool On();
uint64_t NowTicks();
void NoteQueue(uint64_t ticks);
// mf2 (2026-12-12, mf2_diag_job_sequence; AArch64 only): what a chain draw's delta held.
void NoteDrawDelta(const uint64_t chunks[2], uint64_t vs, uint64_t ps, bool rebase, uint64_t k0, uint64_t k1,
                   uint64_t k2);
}  // namespace mf2::main_phases
#include "renut_engine/gpu/guest/resources.h"  // mf2 (2026-12-06): CaptureGuestBoundFetches
#include "mf2_render_path.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/render/surfaces.h"  // mf2: SurfaceSnapshot
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/mf2_renut_tuning.h"
#include "renut_engine/gpu/line_compare.h"
#include "mf2_once.h"  // mf2_nx (2026-12-16)

// mf2 (2026-10-20, from sa2-nx): see SnapshotKind below.
REXCVAR_DEFINE_BOOL(mf2_renut_snapshot_deltas, true, "Game/Enhancements",
                    "Renut's renderer: a draw keeps what changed in the device since the device's previous draw (its "
                    "64-byte chunks that differ, and the float constant groups the game marked dirty) instead of a "
                    "copy of the device's first 12,712 bytes (N&B's; SA2 13,088); the render thread rebuilds the device from them. Off: "
                    "the whole copy for every draw")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_renut_snapshot_deltas_constants, true, "Game/Enhancements",
                    "Renut's renderer (mf2_renut_snapshot_deltas): the chain's draws tell the constant uploads which "
                    "float constant groups changed since the previous draw, so only those are compared with what the "
                    "GPU holds (as a recorded command buffer's replayed draws do); a frame's first draw compares them "
                    "all. Off: every draw compares every group its shaders read")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_renut_capture_batches, true, "Game/Enhancements",
                    "Renut's renderer (with mf2_renut_capture_pool): the game thread takes its draws' captures from "
                    "the pool, and the render thread gives them back, 32 at a time instead of one lock of the pool's "
                    "per draw on each thread. Off: one at a time")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_renut_snapshot_deltas_narrow, true, "Game/Enhancements",
                    "Renut's renderer (mf2_renut_snapshot_deltas): the game thread compares only the device chunks the "
                    "render thread reads (39 of 71 in N&B, 40 of 77 in SA2: not the dirty masks, ring pointers and call tables before the fetch "
                    "constants, nor the private words, 10880-11775 in N&B (SA2 11008-12223), which only the hooks use on the live "
                    "device). SA2's second console run: comparing all of them was 9 % of its game thread. Off: all")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_renut_neon_compare, true, "Game/Enhancements",
                    "Renut's renderer on the Switch: the device chunks of the delta chain and the pushed shared "
                    "constants' lines are compared 64 bytes at a time with NEON (four 128-bit loads a side) instead of "
                    "eight 64-bit words, which GCC left scalar. Off: the 64-bit words")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_renut_snapshot_deltas_verify, false, "Game/Enhancements",
                    "Tests (mf2_renut_snapshot_deltas): every draw also keeps the whole copy, and the render thread "
                    "counts the draws whose rebuilt device differs from it in any byte (the 10 s \"[renut] device "
                    "snapshots\" line)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2 (2026-10-20, from futari-nx's futari_renut_deferred_chain): see QueueDeferredDraw.
REXCVAR_DEFINE_BOOL(mf2_renut_deferred_chain, false, "Game/Enhancements",
                    "Renut's renderer (mf2_renut_snapshot_deltas): a Begin*Vertices draw joins the delta chain too "
                    "instead of a whole device copy (made under the chain's lock and queued under it by the next hook's "
                    "FlushDeferredVertices, before any other draw of the device). OFF by default since package 36q: the "
                    "chain is one for every device, and N&B draws on two (from two threads): a draw of the other device "
                    "made and queued between a Begin*Vertices delta and its queueing puts that delta on the wrong device "
                    "(emulator hangs in 4 of 8 runs with it on, 0 before). Off: a whole copy, as sa2-nx has it")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2 (2026-12-12, from the base: bangaio-nx's delta masks of 2026-10-29, ssasr-nx's sized deltas of 2026-11-26):
// see MaskedDelta.
REXCVAR_DEFINE_BOOL(mf2_renut_delta_masks, true, "Game/Enhancements",
                    "Renut's renderer (mf2_renut_snapshot_deltas): the game thread finds a draw's changed device "
                    "chunks with one NEON reduction per four chunks and no branch per chunk (the 40 compared chunks "
                    "are three runs and a short one), then copies only those, into the capture at the delta's size "
                    "instead of the capture's 13 KB storage. The loop before took a branch per group of four and per "
                    "chunk, each waiting on its loads (56 % of CaptureDelta's samples at the Ark, about 1 ms a "
                    "frame). The same chunks, the same bytes. Off: the per-chunk loop")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2 (2026-12-12): measured at the Ark as above: QueueDraw 3.43 ms a frame with it and 3.43 without, the render
// thread 18.69 / 18.75 ms (8.5 groups a delta here, in a few runs: the C library's copy is as fast). Kept on: no loss.
REXCVAR_DEFINE_BOOL(mf2_renut_delta_copies, true, "Game/Enhancements",
                    "Renut's renderer (from the base, deadpool-nx's; with mf2_renut_delta_masks on the game "
                    "thread): a delta's constant groups are copied 64 bytes at a time and its short chunk as fixed-size "
                    "copies, inline, on the game thread and the render thread, instead of a C library call of the "
                    "run's size. The same bytes")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
// mf2 (2026-12-12): measured at the Ark (640 draws a frame, 12 windows of 10 s a run, same build, toml A/B):
// QueueDraw 3.59 ms a frame with it, 3.43 without (the frame 50.34 / 49.83 ms). Off.
REXCVAR_DEFINE_BOOL(mf2_renut_delta_write_prefetch, false, "Game/Enhancements",
                    "Renut's renderer (from the base, ssasr-nx's; mf2_renut_delta_masks): the capture's storage "
                    "(read last by the render thread, on another core) is asked for writing while the chunks are "
                    "compared, up to 1 KB. A hint: the same data. Off: it cost 0.16 ms a frame here")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// mf2_nx (2026-12-15): where the chain's shadow sits. The Switch's A57 has a 32 KB 2-way L1 data cache (256 sets of
// 64 bytes: addresses 16 KB apart share a set). The delta compares each device line with the shadow's line at the same
// offset; were the two 16 KB apart (or a multiple), every pair would share a set and, with any third line of the game's
// there, evict each other. On: the shadow is placed 8 KB (half that period) from the device at each rebase (the same
// bytes, compared and copied the same way). The distance found is logged once.
REXCVAR_DEFINE_BOOL(mf2_renut_shadow_apart, false, "Game/Enhancements",
                    "Renut's renderer (mf2_renut_snapshot_deltas): the delta chain's shadow 8 KB from the device modulo "
                    "16 KB, so the compared lines never share an L1 set (the A57's L1 is 2-way). The same compare")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

// mf2_nx (2026-12-15, diagnostic): which D3D tags (m_Pending words 2-4, before the chain clears them) are pending when
// each device chunk of a delta changes, to find whether the tags tell the changed chunks (then only those need comparing).
REXCVAR_DEFINE_BOOL(mf2_diag_delta_tags, false, "Game/Diagnostics",
                    "Diagnostic: the device chunks a delta finds changed, against the D3D tags pending at the draw (the "
                    "[delta tags] lines, every 10 s with the device snapshots line)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace renut::gpu {

namespace {

// mf2_nx (2026-12-15, mf2_diag_delta_tags): per chunk, its changes, those with no tag of words 2-4 pending, and per
// tag bit how many of its changes had it pending (written under g_delta.mutex).
struct DeltaTagStats {
  uint32_t changes[128] = {};
  uint32_t untagged[128] = {};
  uint32_t with_bit[128][192] = {};
  uint64_t draws = 0;
};
DeltaTagStats *g_delta_tags = nullptr;

// mf2 (2026-10-20, from sa2-nx, mf2_renut_snapshot_deltas): how a queued draw holds its device.
//   Whole:  DrawCapture::state is the device's first kDeviceSnapshotSize bytes (every draw before; the Begin*Vertices
//           draws, which are queued later than they are captured, still).
//   Rebase: the same, and the render thread takes it as its device (the chain's first draw, and each frame's).
//   Delta:  DrawCapture::state is a DeltaHeader and the bytes it names: the render thread applies them to its device.
// mf2: N&B records most of its draws in command buffers, which keep deltas the same way (command_buffers.cpp);
// this is for its immediate draws. SA2 records no command buffers, so every draw was a whole copy: 13 KB a draw, 15-18 MB a frame of City Escape's
// 1,100-1,400 draws written on the game thread, into pooled captures last touched by the render thread on another
// core, then read back by the render thread. A draw changes a few bindings, render states and constants: the deltas are
// those. The chain's order is the queue's: deltas are made and queued under g_delta.mutex, and the render thread runs
// the queue in order.
enum class SnapshotKind : u8 { Whole, Rebase, Delta };

// What a queued draw reads besides guest memory the game keeps until a fence.
struct DrawCapture {
  std::vector<u8> state;  // the device, kDeviceSnapshotSize bytes (or a delta: SnapshotKind)
  std::vector<u8> vertices, indices;
  SnapshotKind snapshot = SnapshotKind::Whole;  // mf2 (2026-10-20, from sa2-nx)
  std::vector<u8> verify;  // mf2 (from sa2-nx): the whole device as well (mf2_renut_snapshot_deltas_verify)
  DrawCall call;
  // mf2 (2026-10-19, CPU proposal 23): a queued clear's or resolve's arguments. They come from the same pool as
  // the draws' captures: each made three heap allocations on the game thread (its arguments, a device snapshot, a
  // closure too large for std::function's own storage), freed on the render thread through the one malloc lock.
  u32 flags = 0;
  bool has_rect = false, has_color = false, has_dest_format = false;
  ClearRect rect{};
  float color[4] = {};
  float depth = 0.0f;
  u32 stencil = 0;
  u32 dest_texture_va = 0, dest_level = 0, dest_slice = 0;
  i32 dest_x = 0, dest_y = 0;
  d3d::TextureFetchConstant dest_format{};
  SurfaceSnapshot surfaces;  // mf2: the bound surfaces' headers when it was queued
};

// mf2: runs 'f' with the capture's surface headers in place of guest memory's.
struct ScopedSurfaces {
  explicit ScopedSurfaces(const SurfaceSnapshot &s) { SetSurfaceSnapshotLocked(&s); }
  ~ScopedSurfaces() { SetSurfaceSnapshotLocked(nullptr); }
};

// mf2 (mf2_renut_capture_pool): a draw's capture comes from a pool and goes back to it once the render thread
// has drawn it. Each draw made three heap allocations on the game thread (the capture, its 12.7 KB device snapshot,
// the queued closure) and freed them on the render thread: about 2,000 a frame through the Switch's one malloc lock.
// A pooled capture keeps its snapshot's storage, and the closure holds a plain pointer, which std::function stores
// without allocating. Off: every capture is deleted after use, as before (a new one per draw).
// mf2 (2026-10-20, from sa2-nx, mf2_renut_capture_batches): the pool's lock was taken twice a draw, by the game thread (Take) and
// by the render thread (Give), on two cores: its cache line went back and forth about 1,800 times a City Escape frame.
// Each thread now keeps a few captures of its own and goes to the pool kBatch at a time.
bool CaptureBatchesOn();

class CapturePool {
public:
  // mf2 (2026-10-20, from sa2-nx): 'chain_locked' when the caller holds g_delta.mutex (the chain's draws): its batch is a plain
  // list that lock guards. Thread-local lists cost a call a use here (this toolchain's TLS goes through
  // __aarch64_read_tp: 0.8 % of the render thread in the second console run).
  DrawCapture *Take(bool chain_locked = false) {
    if (CaptureBatchesOn() && chain_locked) {
      std::vector<DrawCapture *> &taken = chain_taken_;
      if (taken.empty()) {
        std::lock_guard lock(mutex_);
        const size_t n = std::min(kBatch, free_.size());
        taken.assign(free_.end() - std::ptrdiff_t(n), free_.end());
        free_.resize(free_.size() - n);
      }
      if (!taken.empty()) {
        DrawCapture *capture = taken.back();
        taken.pop_back();
        return capture;
      }
      return new DrawCapture();
    }
    {
      std::lock_guard lock(mutex_);
      if (!free_.empty()) {
        DrawCapture *capture = free_.back();
        free_.pop_back();
        return capture;
      }
    }
    return new DrawCapture();
  }
  // mf2 (2026-10-20, from sa2-nx): 'render_thread' from the render thread's items (only that thread then touches its batch; a
  // queue run inline at shutdown has the render thread gone).
  void Give(DrawCapture *capture, bool render_thread = false) {
    if (!capture)
      return;
    if (mf2::renut_gpu::CapturePoolOn()) {
      capture->vertices.clear();
      capture->indices.clear();
      if (CaptureBatchesOn() && render_thread) {
        std::vector<DrawCapture *> &given = render_given_;
        given.push_back(capture);
        if (given.size() < kBatch)
          return;
        std::lock_guard lock(mutex_);
        for (DrawCapture *c : given) {
          if (free_.size() < kMaxFree)
            free_.push_back(c);
          else
            delete c;
        }
        given.clear();
        return;
      }
      std::lock_guard lock(mutex_);
      if (free_.size() < kMaxFree) {
        free_.push_back(capture);
        return;
      }
    }
    delete capture;
  }

private:
  // mf2_nx (2026-12-17, the renut nx ultimate base's port 785, pgr3-nx's, at 4,096 instead of its 8,192: the user):
  // Mafia II draws ~2,200 times a frame at the square of "Stary kraj", past the 2,048 kept before, so the render thread
  // deleted the rest every frame and the game's Render thread made them again (new, under the malloc lock).
  static constexpr size_t kMaxFree = 4096;  // more than a frame's draws in flight (2,048 before)
  static constexpr size_t kBatch = 32;      // mf2 (from sa2-nx): captures a thread takes or gives back at once
  std::mutex mutex_;
  std::vector<DrawCapture *> free_;
  std::vector<DrawCapture *> chain_taken_;   // mf2 (from sa2-nx): under g_delta.mutex
  std::vector<DrawCapture *> render_given_;  // mf2 (from sa2-nx): the render thread's
};
CapturePool g_capture_pool;

// A Begin*Vertices draw waiting for its vertices, per device.
struct DeferredDraw {
  DrawCapture *capture = nullptr;  // owned (g_capture_pool)
  const u8 *scratch = nullptr;
  u32 bytes = 0;
};
std::mutex g_deferred_mutex;
std::unordered_map<u32, DeferredDraw> g_deferred;
// mf2 (2026-10-20, from sa2-nx, mf2_renut_callbacks_fast): g_deferred.size(), kept under g_deferred_mutex and read without it
// (FlushDeferredVertices: every hook calls it first). A Begin*Vertices draw is flushed by the next hook of its device,
// on the thread that made it, which sees the count in program order.
std::atomic<size_t> g_deferred_count{0};

// mf2 (2026-10-20, from sa2-nx, mf2_renut_snapshot_deltas): the delta chain's layout. Of the device's first kDeviceSnapshotSize
// bytes, the float constants (VertexShaderF, PixelShaderF: 8 KB, two thirds) go by the groups m_Pending marks dirty
// (one bit per four registers, bit 63 - group, as the recorded command buffers keep them: command_buffers.cpp); the
// rest goes by 64-byte chunks (30 before the constants, 44 after them, the last one 24 bytes; LR's XDK 20871: 47 and
// 32 bytes), those that differ from
// the chain's previous draw (compared on the game thread with its shadow).
constexpr u32 kDeltaVertexF = u32(offsetof(d3d::Device, m_Constants) + offsetof(d3d::Constants, VertexShaderF));
constexpr u32 kDeltaPixelF = u32(offsetof(d3d::Device, m_Constants) + offsetof(d3d::Constants, PixelShaderF));
constexpr u32 kDeltaTailBegin = kDeltaPixelF + 256 * 16;
constexpr u32 kDeltaUnitBytes = 64;  // a chunk, and a constant group
constexpr u32 kDeltaHeadChunks = kDeltaVertexF / kDeltaUnitBytes;
constexpr u32 kDeltaTailBytes = d3d::kDeviceSnapshotSize - kDeltaTailBegin;
constexpr u32 kDeltaChunks = kDeltaHeadChunks + (kDeltaTailBytes + kDeltaUnitBytes - 1) / kDeltaUnitBytes;
static_assert(kDeltaVertexF % kDeltaUnitBytes == 0 && kDeltaPixelF == kDeltaVertexF + 256 * 16);
static_assert(kDeltaTailBegin == u32(offsetof(d3d::Device, m_Constants) + offsetof(d3d::Constants, VertexShaderB)));
static_assert(kDeltaChunks <= 128);
static_assert(kDeltaHeadChunks == kChainHeadChunks && kDeltaTailBegin == kChainTailBegin);  // draw.h's ChainHint

constexpr u32 DeltaChunkOffset(u32 i) {
  return i < kDeltaHeadChunks ? i * kDeltaUnitBytes : kDeltaTailBegin + (i - kDeltaHeadChunks) * kDeltaUnitBytes;
}
constexpr u32 DeltaChunkSize(u32 i) {
  return i < kDeltaHeadChunks ? kDeltaUnitBytes
                              : std::min(kDeltaUnitBytes, kDeltaTailBytes - (i - kDeltaHeadChunks) * kDeltaUnitBytes);
}

// mf2 (2026-10-20, from sa2-nx, mf2_renut_snapshot_deltas_narrow): the device bytes the render thread never reads from a draw's
// device (DrawStateLocked and what it calls: the accessors of render/draw.cpp, textures.cpp, surfaces.cpp, the pipeline
// key): before the fetch constants (the dirty masks, ring pointers and Set/Get*State call tables, which a recorded
// command buffer's replay leaves zero too), and the private words 11008-12223 (the creation thread, the fences, the
// swap flags: the hooks read and write them on the live device). Their chunks are not compared; the render thread's
// device keeps them as the frame's whole copy had them.
constexpr u32 kDeltaUnreadEnd = kDeltaVertexF - 0x300;  // 0x480: the fetch constants' start
// mf2 (2026-10-20): N&B's private block lies 128 bytes earlier than SA2's (d3d.h: the creation thread at
// 10888, the fence tags at 10908/10928, the swap flags at 10941), and its vertex declaration at 11820 (SA2 12240).
// The render thread's last packet read is m_MiscPacket (d3d_native_state.cpp, up to 0x2A50); nothing it reads lies
// between 0x2A50 and the vertex declaration. So 10880 (0x2A80, the first chunk past m_MiscPacket) to 11776 (the
// chunk before the one holding the vertex declaration). SA2: 11008-12224.
constexpr u32 kDeltaPrivateUnreadBegin = 10880, kDeltaPrivateUnreadEnd = 11968;  // mf2_nx (2026-12-13, XDK 9328: FF XIII's values): the vertex declaration at 11992 (0x2ED8); LR (XDK 20871) 11008-12224-11968, declaration at 11992
constexpr bool DeltaChunkRead(u32 i) {
  const u32 at = DeltaChunkOffset(i);
  return !(at < kDeltaUnreadEnd || (at >= kDeltaPrivateUnreadBegin && at + 64 <= kDeltaPrivateUnreadEnd));
}
static_assert(kDeltaUnreadEnd == 0x480 && kDeltaUnreadEnd % kDeltaUnitBytes == 0);
static_assert((kDeltaPrivateUnreadBegin - kDeltaTailBegin) % kDeltaUnitBytes == 0 &&
              (kDeltaPrivateUnreadEnd - kDeltaTailBegin) % kDeltaUnitBytes == 0);
static_assert(d3d::kDeviceOffsetVertexDeclaration >= kDeltaPrivateUnreadEnd);
// The chunks compared: all, or the read ones.
struct DeltaChunkList {
  u32 count = 0;
  u8 index[128] = {};
};
constexpr DeltaChunkList MakeDeltaChunkList(bool narrow) {
  DeltaChunkList l{};
  for (u32 i = 0; i < kDeltaChunks; ++i)
    if (!narrow || DeltaChunkRead(i))
      l.index[l.count++] = u8(i);
  return l;
}
constexpr DeltaChunkList kDeltaAllChunks = MakeDeltaChunkList(false);
constexpr DeltaChunkList kDeltaReadChunks = MakeDeltaChunkList(true);
static_assert(kDeltaReadChunks.count == 39);  // mf2_nx (2026-12-13): XDK 9328, as FF XIII (LR / XDK 20871 40, N&B 39, SA2 40)
// Whether device byte 'at' is one the render thread reads (the verify mode compares those).
constexpr bool DeltaByteRead(u32 at) {
  return !(at < kDeltaUnreadEnd || (at >= kDeltaPrivateUnreadBegin && at < kDeltaPrivateUnreadEnd));
}

// mf2 (2026-12-12, from the base, bangaio-nx's of 2026-10-29; mf2_renut_delta_masks): a chunk list as runs of
// whole chunks at consecutive offsets, and each short chunk (the snapshot's last: 24 bytes here) as a run of its own.
// MaskedDelta asks Lines64DifferMask (line_compare.h) which chunks of a run differ, then visits the set bits in order:
// the chunks the per-chunk loop finds, in its order. The narrow list is three runs (12, 12 and 14 chunks) and the short
// chunk of 24 bytes (mf2_nx, XDK 9328; LR's XDK 20871: 12, 14 and 13 chunks and 32 bytes).
struct DeltaRun {
  u8 first = 0;  // chunk index
  u8 count = 0;  // chunks (at most 32: Lines64DifferMask's)
  bool short_chunk = false;
};
struct DeltaRuns {
  u32 count = 0;
  DeltaRun run[16] = {};
};
constexpr DeltaRuns MakeDeltaRuns(const DeltaChunkList &l) {
  DeltaRuns r{};
  for (u32 k = 0; k < l.count; ++k) {
    const u32 i = l.index[k];
    const bool whole = DeltaChunkSize(i) == kDeltaUnitBytes;
    if (whole && r.count) {
      DeltaRun &last = r.run[r.count - 1];
      if (!last.short_chunk && last.count < 32 && last.first + last.count == i &&
          DeltaChunkOffset(i) == DeltaChunkOffset(last.first) + last.count * kDeltaUnitBytes) {
        ++last.count;
        continue;
      }
    }
    r.run[r.count++] = DeltaRun{u8(i), u8(1), !whole};
  }
  return r;
}
constexpr DeltaRuns kDeltaAllRuns = MakeDeltaRuns(kDeltaAllChunks);
constexpr DeltaRuns kDeltaReadRuns = MakeDeltaRuns(kDeltaReadChunks);
static_assert(kDeltaAllRuns.count <= 16 && kDeltaReadRuns.count == 4 && kDeltaReadRuns.run[0].count == 12 &&
              kDeltaReadRuns.run[1].count == 12 && kDeltaReadRuns.run[2].count == 14 &&
              kDeltaReadRuns.run[3].short_chunk);  // mf2_nx: XDK 9328 (LR's XDK 20871: 12, 14, 13)
// A short chunk (fewer than 64 bytes): 8 bytes at a time, inline (memcmp with a size known only at run time is a call).
inline bool ShortChunkDiffers(const u8 *a, const u8 *b, u32 size) {
  uint64_t diff = 0;
  u32 k = 0;
  for (; k + 8 <= size; k += 8) {
    uint64_t x, y;
    std::memcpy(&x, a + k, 8);
    std::memcpy(&y, b + k, 8);
    diff |= x ^ y;
  }
  for (; k < size; ++k)
    diff |= u8(a[k] ^ b[k]);
  return diff != 0;
}
// mf2 (2026-12-12, from the base, deadpool-nx's; mf2_renut_delta_copies): a short chunk as fixed-size copies, the
// last overlapping the one before it, which the compiler keeps inline (a variable-size memcpy is a call).
inline void ShortChunkCopy(u8 *dst, const u8 *src, u32 size) {
  if (size >= 16) {
    u32 k = 0;
    for (; k + 16 <= size; k += 16)
      std::memcpy(dst + k, src + k, 16);
    if (k < size)
      std::memcpy(dst + size - 16, src + size - 16, 16);
    return;
  }
  if (size >= 8) {
    std::memcpy(dst, src, 8);
    std::memcpy(dst + size - 8, src + size - 8, 8);
    return;
  }
  if (size >= 4) {
    std::memcpy(dst, src, 4);
    std::memcpy(dst + size - 4, src + size - 4, 4);
    return;
  }
  for (u32 k = 0; k < size; ++k)
    dst[k] = src[k];
}
// mf2 (2026-12-12, from the base, ssasr-nx's): a buffer that must grow grows to its size rounded up to 'step', so a
// pooled capture that grew once seldom grows again (a vector grown by resize gets exactly the size asked for). Only
// capacity: the bytes written are the same.
[[gnu::always_inline]] inline void GrowWithRoom(std::vector<u8> &v, size_t need, size_t step) {
  if (need > v.capacity()) [[unlikely]]
    v.reserve((need + step - 1) / step * step);
}

struct DeltaHeader {
  uint64_t chunks[2];  // chunk i follows: bit i % 64 of word i / 64
  uint64_t vs, ps;     // the float constant groups that follow (bit 63 - group), the vertex shader's first
};
// The most a delta holds: every chunk and every group.
constexpr size_t kDeltaMaxBytes = sizeof(DeltaHeader) + d3d::kDeviceSnapshotSize;

// Calls f(first, count) for each run of consecutive groups in an m_Pending mask (bit 63 - group).
template <typename F>
void ForEachGroupRun(uint64_t mask, F f) {
  while (mask) {
    const u32 first = u32(std::countl_zero(mask));
    const u32 count = u32(std::countl_one(mask << first));
    f(first, count);
    mask = first + count >= 64 ? 0 : mask & (~uint64_t(0) >> (first + count));
  }
}

// Whether two whole chunks differ: fixed-size loads the compiler keeps inline and vectorises.
bool DeltaChunkDiffers(const u8 *a, const u8 *b) {
  uint64_t diff = 0;
  for (u32 k = 0; k < kDeltaUnitBytes; k += 8) {
    uint64_t x, y;
    std::memcpy(&x, a + k, 8);
    std::memcpy(&y, b + k, 8);
    diff |= x ^ y;
  }
  return diff != 0;
}

// The game threads' side of the chain.
struct DeltaChain {
  std::mutex mutex;                     // the chain's draws are made and queued in one order
  const d3d::Device *device = nullptr;  // the device it follows; none: the next draw rebases
  uint64_t vs = 0, ps = 0;              // groups whole captures consumed since its last draw: they follow
  uint64_t deltas = 0, rebases = 0, bytes = 0, chunks = 0, groups = 0;  // the 10 s report's
  uint64_t whole = 0;  // mf2 (from sa2-nx): whole captures outside the chain (Begin*Vertices draws), under the lock too
  // the device at its last draw (the chunks). mf2_nx (2026-12-15, mf2_renut_shadow_apart): in shadow_storage, at 0
  // or where it is 8 KB from the device modulo 16 KB.
  alignas(64) u8 shadow_storage[d3d::kDeviceSnapshotSize + 16384];
  u8 *shadow = shadow_storage;
};
DeltaChain g_delta;

// The render thread's side: the device the chain's draws rebuild.
alignas(64) u8 g_delta_device[d3d::kDeviceSnapshotSize];
std::atomic<uint64_t> g_delta_verified{0}, g_delta_differ{0};
// mf2_renut_snapshot_deltas_constants: the chain as a replay of the constant uploads' tracking (draw.h,
// ReplayConstants): its id (a new one at each whole copy; the top bit keeps it apart from the command buffers'
// replays, numbered from 1) and the float constant groups written since the upload last consumed them.
uint64_t g_chain_id = 0, g_chain_count = 0;
uint64_t g_chain_vs_dirty = ~uint64_t(0), g_chain_ps_dirty = ~uint64_t(0);
// mf2_renut_chain_reuse: the number of the chain's last draw (draw.h ChainHint::seq). mf2 (2026-10-20): from the
// shared NextChainSeq, since the command buffers' replays give hints too: when a draw of theirs came between two of
// the chain's (the number is not this one + 1), the chain's next draw marks every chunk changed.
uint64_t g_chain_seq = 0;

#if MF2_OLD_RENDER_PATH
bool DeltasOn() {
  static std::atomic<int8_t> on{-1};  // mf2_nx (2026-12-16): mf2_once.h
  return mf2::OnceFlag(on, [] { return REXCVAR_GET(mf2_renut_snapshot_deltas); });
}
#else
constexpr bool DeltasOn() { return true; }
#endif
#if MF2_OLD_RENDER_PATH
bool ChainConstantsOn() {
  static std::atomic<int8_t> on{-1};  // mf2_nx (2026-12-16): mf2_once.h
  return mf2::OnceFlag(on, [] { return DeltasOn() && REXCVAR_GET(mf2_renut_snapshot_deltas_constants); });
}
#else
constexpr bool ChainConstantsOn() { return true; }
#endif
bool CaptureBatchesOn() {
  static std::atomic<int8_t> on{-1};  // mf2_nx (2026-12-16): mf2_once.h
  return mf2::OnceFlag(on, [] { return REXCVAR_GET(mf2_renut_capture_batches); });
}
#if MF2_OLD_RENDER_PATH
bool NeonCompareOn() {
  static std::atomic<int8_t> on{-1};  // mf2_nx (2026-12-16): mf2_once.h
  return mf2::OnceFlag(on, [] { return REXCVAR_GET(mf2_renut_neon_compare); });
}
#endif
bool DeltasNarrowOn() {
  static std::atomic<int8_t> on{-1};  // mf2_nx (2026-12-16): mf2_once.h
  return mf2::OnceFlag(on, [] { return REXCVAR_GET(mf2_renut_snapshot_deltas_narrow); });
}
// mf2 (2026-10-20, from futari-nx): mf2_renut_deferred_chain.
bool DeferredChainOn() {
  static std::atomic<int8_t> on{-1};  // mf2_nx (2026-12-16): mf2_once.h
  return mf2::OnceFlag(on, [] { return REXCVAR_GET(mf2_renut_deferred_chain); });
}
bool DeltasVerifyOn() {
  static std::atomic<int8_t> on{-1};  // mf2_nx (2026-12-16): mf2_once.h
  return mf2::OnceFlag(on, [] { return DeltasOn() && REXCVAR_GET(mf2_renut_snapshot_deltas_verify); });
}

// mf2 (2026-12-12): mf2_renut_delta_masks, _copies and _write_prefetch, read once (one guard for the three).
struct DeltaSwitches {
  bool masks, copies, write_prefetch;
};
// mf2_nx (2026-12-16): three bits of one byte, read without a barrier (mf2_once.h; -1 until the first call).
DeltaSwitches DeltaSw() {
  static std::atomic<int8_t> bits{-1};
  int8_t b = bits.load(std::memory_order_relaxed);
  if (b < 0) [[unlikely]] {
    b = int8_t((DeltasOn() && REXCVAR_GET(mf2_renut_delta_masks) ? 1 : 0) | (REXCVAR_GET(mf2_renut_delta_copies) ? 2 : 0) |
               (REXCVAR_GET(mf2_renut_delta_write_prefetch) ? 4 : 0));
    bits.store(b, std::memory_order_relaxed);
  }
  return {(b & 1) != 0, (b & 2) != 0, (b & 4) != 0};
}

// The original draw calls consume the device's dirty masks as they write
// their packets; a snapshot taken after this has them clear, as the command
// buffer ops' do.
void ClearPending(d3d::Device *device) {
  // mf2 (from sa2-nx) (mf2_renut_snapshot_deltas): the dirty constant groups a whole capture consumes go with the chain's next
  // delta (its callers hold g_delta.mutex when the deltas are on).
  if (device == g_delta.device) {
    g_delta.vs |= uint64_t(device->m_Pending[0]);
    g_delta.ps |= uint64_t(device->m_Pending[1]);
  }
  for (auto &mask : device->m_Pending)
    mask = 0;
}

// mf2 (from sa2-nx) (mf2_renut_snapshot_deltas), on the render thread: the device a queued draw reads.
const u8 *DeviceForDraw(const DrawCapture &capture) {
  if (capture.snapshot == SnapshotKind::Whole) {
    g_chain_hint = {};  // not a chain draw (mf2_renut_chain_reuse)
    return capture.state.data();
  }
  if (capture.snapshot == SnapshotKind::Rebase) {
    std::memcpy(g_delta_device, capture.state.data(), d3d::kDeviceSnapshotSize);
    g_chain_id = (uint64_t(1) << 63) | ++g_chain_count;  // its first draw compares every group
    g_chain_vs_dirty = g_chain_ps_dirty = ~uint64_t(0);
    g_chain_hint.seq = g_chain_seq = NextChainSeq();
    g_chain_hint.changed[0] = g_chain_hint.changed[1] = ~uint64_t(0);  // a whole copy: every chunk
  } else {
    const u8 *from = capture.state.data();
    DeltaHeader h;
    std::memcpy(&h, from, sizeof(h));
    from += sizeof(h);
    const bool copies = DeltaSw().copies;  // mf2 (2026-12-12, from the base): mf2_renut_delta_copies
    const uint64_t seq = NextChainSeq();
    const bool consecutive = seq == g_chain_seq + 1;  // mf2: no replayed draw in between
    g_chain_hint.seq = g_chain_seq = seq;
    g_chain_hint.changed[0] = consecutive ? h.chunks[0] : ~uint64_t(0);
    g_chain_hint.changed[1] = consecutive ? h.chunks[1] : ~uint64_t(0);
    g_chain_vs_dirty |= h.vs;
    g_chain_ps_dirty |= h.ps;
    for (u32 word = 0; word < 2; ++word) {
      for (uint64_t bits = h.chunks[word]; bits; bits &= bits - 1) {
        const u32 i = word * 64 + u32(std::countr_zero(bits));
        const u32 size = DeltaChunkSize(i);
        // Whole chunks as a fixed-size copy, which stays inline.
        if (size == kDeltaUnitBytes)
          std::memcpy(g_delta_device + DeltaChunkOffset(i), from, kDeltaUnitBytes);
        else if (copies)  // the one short chunk is the snapshot's last: its place and size as constants
          ShortChunkCopy(g_delta_device + DeltaChunkOffset(kDeltaChunks - 1), from, DeltaChunkSize(kDeltaChunks - 1));
        else
          std::memcpy(g_delta_device + DeltaChunkOffset(i), from, size);
        from += size;
      }
    }
    for (const auto [dirty, base] : {std::pair{h.vs, kDeltaVertexF}, std::pair{h.ps, kDeltaPixelF}}) {
      ForEachGroupRun(dirty, [&](u32 first, u32 count) {
        if (copies) {  // a fixed-size copy a group, inline
          u8 *dst = g_delta_device + base + first * kDeltaUnitBytes;
          for (u32 k = 0; k < count; ++k, dst += kDeltaUnitBytes, from += kDeltaUnitBytes)
            std::memcpy(dst, from, kDeltaUnitBytes);
          return;
        }
        const u32 bytes = count * kDeltaUnitBytes;
        std::memcpy(g_delta_device + base + first * kDeltaUnitBytes, from, bytes);
        from += bytes;
      });
    }
  }
  if (!capture.verify.empty()) {
    g_delta_verified.fetch_add(1, std::memory_order_relaxed);
    // mf2 (from sa2-nx) (mf2_renut_snapshot_deltas_narrow): the bytes the render thread reads; with the narrow compare off, all.
    bool same;
    if (DeltasNarrowOn()) {
      same = std::memcmp(g_delta_device + kDeltaUnreadEnd, capture.verify.data() + kDeltaUnreadEnd,
                         kDeltaPrivateUnreadBegin - kDeltaUnreadEnd) == 0 &&
             std::memcmp(g_delta_device + kDeltaPrivateUnreadEnd, capture.verify.data() + kDeltaPrivateUnreadEnd,
                         d3d::kDeviceSnapshotSize - kDeltaPrivateUnreadEnd) == 0;
    } else {
      same = std::memcmp(g_delta_device, capture.verify.data(), d3d::kDeviceSnapshotSize) == 0;
    }
    if (!same) {
      g_delta_differ.fetch_add(1, std::memory_order_relaxed);
      static uint32_t logged = 0;
      if (logged < 8) {
        ++logged;
        u32 at = 0;
        while (at < d3d::kDeviceSnapshotSize &&
               (g_delta_device[at] == capture.verify[at] || (DeltasNarrowOn() && !DeltaByteRead(at))))
          ++at;
        RGPU_WARN("Device snapshot delta: the rebuilt device differs from the device at +{} ({} draw): {:02X}, the "
                  "device {:02X} (mf2_renut_snapshot_deltas_verify)",
                  at, capture.snapshot == SnapshotKind::Rebase ? "a whole" : "a delta", g_delta_device[at],
                  capture.verify[at]);
      }
    }
  }
  return g_delta_device;
}

// mf2_nx (2026-12-17, mf2_renut_lockfree_queue / mf2_renut_ring_draw_runs): a queued draw's work as a plain function
// (the capture its argument), so that the drawing thread's draws can go into runs; the same work as the lambda before.
void RunQueuedCapture(void *arg) {
  DrawCapture *capture = static_cast<DrawCapture *>(arg);
  {
    DrawCall call = capture->call;
    if (!capture->vertices.empty())
      call.up_vertices = capture->vertices.data();
    if (!capture->indices.empty())
      call.up_indices = capture->indices.data();
    const u8 *device = DeviceForDraw(*capture);
    const ScopedSurfaces surfaces(capture->surfaces);  // mf2
    mf2::renut_gpu::CountDrawSource(0);
    if (capture->snapshot != SnapshotKind::Whole && ChainConstantsOn()) {
      // mf2 (from sa2-nx) (mf2_renut_snapshot_deltas_constants): every constant is the rebuilt device's (no running device).
      const ReplayConstants chain{nullptr, ~uint64_t(0), ~uint64_t(0), &g_chain_vs_dirty, &g_chain_ps_dirty,
                                  g_chain_id};
      DrawStateLocked(device, call, &chain);
    } else {
      DrawStateLocked(device, call);
    }
    g_chain_hint = {};  // mf2 (from sa2-nx): only for the draw itself
    g_capture_pool.Give(capture, true);
  }
}

void QueueCapture(DrawCapture *capture) {
  // mf2 (2026-10-20, from sa2-nx, mf2_renut_prefetch_next): the capture and its device bytes, written on the game thread's core,
  // are fetched into the render thread's cache while it does the item before this one.
  render_thread::QueuePrefetchedPlain(capture, capture->state.data(), &RunQueuedCapture, capture);
}

DrawCapture *Capture(u32 device_va, const DrawCall &call) {
  auto *device = GuestPtr<d3d::Device>(device_va);
  if (!device)
    return nullptr;
  ClearPending(device);
  DrawCapture *capture = g_capture_pool.Take();
  // assign() keeps a pooled capture's storage (Snapshot() made a new vector each time).
  const auto *bytes = reinterpret_cast<const u8 *>(device);
  capture->state.assign(bytes, bytes + d3d::kDeviceSnapshotSize);
  SnapSurfaces(bytes, capture->surfaces);  // mf2
  capture->snapshot = SnapshotKind::Whole;  // mf2 (from sa2-nx)
  capture->verify.clear();
  capture->call = call;
  capture->call.up_vertices = nullptr;
  capture->call.up_indices = nullptr;
  capture->call.guest_bound = CaptureGuestBoundFetches(device_va);  // mf2 (2026-12-06)
  capture->call.declaration_capture = CaptureNativeDeclaration(device_va);
  return capture;
}

// mf2 (2026-12-12, diagnostic: mf2_diag_job_sequence): what a chain draw's delta held (the device
// chunks that differ from the draw before, the constant groups written) and its mesh, to main_phases' draw scopes.
#if MF2_OLD_RENDER_PATH
void NoteDrawDeltaDiag(const DrawCall &call, const uint64_t chunks[2], uint64_t vs, uint64_t ps, bool rebase) {
#if defined(__aarch64__)
  if (!mf2::main_phases::On())
    return;
  mf2::main_phases::NoteDrawDelta(
      chunks, vs, ps, rebase, (uint64_t(call.primitive) << 33) | (uint64_t(call.indexed) << 32) | call.count,
      (uint64_t(call.start_vertex) << 32) | call.start_index, uint64_t(uint32_t(call.base_vertex)));
#else
  (void)call, (void)chunks, (void)vs, (void)ps, (void)rebase;
#endif
}

// mf2 (2026-12-12): CaptureDelta's per-chunk loop as it was (mf2_renut_delta_masks off), the delta into the
// capture's storage at its greatest size. Returns the chunks it took.
u32 PerChunkDelta(const u8 *bytes, uint64_t vs, uint64_t ps, std::vector<u8> &out, DeltaHeader &h,
                  uint64_t &delta_bytes) {
  DeltaChain &c = g_delta;
  if (out.size() < kDeltaMaxBytes)
    out.resize(kDeltaMaxBytes);  // once per pooled capture: written below, never cleared
  u8 *const begin = out.data();
  u8 *to = begin + sizeof(DeltaHeader);
  u32 chunks = 0;
  const DeltaChunkList &list = DeltasNarrowOn() ? kDeltaReadChunks : kDeltaAllChunks;
  const bool neon = NeonCompareOn();  // mf2 (from sa2-nx) (mf2_renut_neon_compare)
  for (u32 k = 0; k < list.count; ++k) {
    // mf2 (2026-10-24): four whole chunks at a time with one reduction, skipped together when none differs
    // (about 5 of the 39 chunks a draw compares differ); a group with one that differs goes chunk by chunk below,
    // so the delta is the same, chunk for chunk.
    if (k + 4 <= list.count && DeltaChunkSize(list.index[k + 3]) == kDeltaUnitBytes) {
      const u32 o0 = DeltaChunkOffset(list.index[k]), o1 = DeltaChunkOffset(list.index[k + 1]);
      const u32 o2 = DeltaChunkOffset(list.index[k + 2]), o3 = DeltaChunkOffset(list.index[k + 3]);
      if (!mf2::renut_gpu::Lines64x4Differ(bytes + o0, c.shadow + o0, bytes + o1, c.shadow + o1, bytes + o2,
                                              c.shadow + o2, bytes + o3, c.shadow + o3, neon)) {
        k += 3;
        continue;
      }
    }
    const u32 i = list.index[k];
    const u32 at = DeltaChunkOffset(i), size = DeltaChunkSize(i);
    const bool differs = size == kDeltaUnitBytes ? mf2::renut_gpu::Line64Differs(bytes + at, c.shadow + at, neon)
                                                 : std::memcmp(bytes + at, c.shadow + at, size) != 0;
    if (!differs)
      continue;
    std::memcpy(c.shadow + at, bytes + at, size);
    std::memcpy(to, bytes + at, size);
    to += size;
    h.chunks[i / 64] |= uint64_t(1) << (i % 64);
    ++chunks;
  }
  for (const auto [dirty, base] : {std::pair{vs, kDeltaVertexF}, std::pair{ps, kDeltaPixelF}}) {
    ForEachGroupRun(dirty, [&](u32 first, u32 count) {
      const u32 group_bytes = count * kDeltaUnitBytes;
      std::memcpy(to, bytes + base + first * kDeltaUnitBytes, group_bytes);
      to += group_bytes;
    });
  }
  h.vs = vs;
  h.ps = ps;
  std::memcpy(begin, &h, sizeof(h));
  delta_bytes = uint64_t(to - begin);
  return chunks;
}

// mf2 (2026-12-12, mf2_renut_delta_masks; from the base: bangaio-nx's masks, ssasr-nx's sized deltas): the delta
// from each run's mask of differing chunks. The compare has no branch a chunk, so its loads (the device's lines and
// the shadow's, which the game's work between two draws pushes out of the L1) overlap instead of each group waiting
// for its own; the delta's size is then known before a byte is copied, and it is written into the capture at that
// size: a pooled capture keeps a delta's bytes (about 1 KB at the Ark), not the device's 13 KB. The chunks the
// per-chunk loop takes, in its order, and the same groups: the render thread reads the same delta (DeviceForDraw).
// Returns the chunks it took.
[[gnu::hot]] u32 MaskedDelta(const u8 *bytes, uint64_t vs, uint64_t ps, std::vector<u8> &out, DeltaHeader &h,
                             uint64_t &delta_bytes) {
  DeltaChain &c = g_delta;
  const DeltaSwitches &sw = DeltaSw();
  if (sw.write_prefetch) {
    // The capture's storage, read last by the render thread on its core: asked for writing while the compare runs.
    const u8 *const data = out.data();
    const size_t ahead = std::min<size_t>(out.capacity(), 1024);
    for (size_t k = 0; k < ahead; k += 64)
      __builtin_prefetch(data + k, 1);
  }
  const DeltaRuns &runs = DeltasNarrowOn() ? kDeltaReadRuns : kDeltaAllRuns;
  uint32_t masks[16];
  u32 chunks = 0, chunk_bytes = 0;
  for (u32 r = 0; r < runs.count; ++r) {
    const DeltaRun &run = runs.run[r];
    const u32 at = DeltaChunkOffset(run.first);
    if (run.short_chunk) {
      const u32 size = DeltaChunkSize(run.first);
      masks[r] = uint32_t(ShortChunkDiffers(bytes + at, c.shadow + at, size));
      chunks += masks[r];
      chunk_bytes += masks[r] * size;
    } else {
      masks[r] = mf2::renut_gpu::Lines64DifferMask(bytes + at, c.shadow + at, run.count);
      const u32 n = u32(std::popcount(masks[r]));
      chunks += n;
      chunk_bytes += n * kDeltaUnitBytes;
    }
  }
  const u32 groups = u32(std::popcount(vs) + std::popcount(ps));
  const size_t size = sizeof(DeltaHeader) + chunk_bytes + size_t(groups) * kDeltaUnitBytes;
  // Grown only, with room; nothing reads a delta capture's size (its header says what follows).
  GrowWithRoom(out, size, 2048);
  if (out.size() < size)
    out.resize(size);
  u8 *const begin = out.data();
  u8 *to = begin + sizeof(DeltaHeader);
  for (u32 r = 0; r < runs.count; ++r) {
    const DeltaRun &run = runs.run[r];
    const u32 run_at = DeltaChunkOffset(run.first);
    if (run.short_chunk) {
      if (masks[r]) {
        const u32 i = run.first, size = DeltaChunkSize(i);
        if (sw.copies) {
          ShortChunkCopy(c.shadow + run_at, bytes + run_at, size);
          ShortChunkCopy(to, bytes + run_at, size);
        } else {
          std::memcpy(c.shadow + run_at, bytes + run_at, size);
          std::memcpy(to, bytes + run_at, size);
        }
        to += size;
        h.chunks[i / 64] |= uint64_t(1) << (i % 64);
      }
      continue;
    }
    for (uint32_t m = masks[r]; m; m &= m - 1) {
      const u32 k = u32(std::countr_zero(m));
      const u32 at = run_at + k * kDeltaUnitBytes, i = run.first + k;
      // Read once (the stores may be to anything, as far as the compiler knows), written twice.
      u8 chunk[kDeltaUnitBytes];
      std::memcpy(chunk, bytes + at, kDeltaUnitBytes);
      std::memcpy(c.shadow + at, chunk, kDeltaUnitBytes);
      std::memcpy(to, chunk, kDeltaUnitBytes);
      to += kDeltaUnitBytes;
      h.chunks[i / 64] |= uint64_t(1) << (i % 64);
    }
  }
  for (const auto [dirty, base] : {std::pair{vs, kDeltaVertexF}, std::pair{ps, kDeltaPixelF}}) {
    ForEachGroupRun(dirty, [&](u32 first, u32 count) {
      const u8 *src = bytes + base + first * kDeltaUnitBytes;
      if (sw.copies) {  // a fixed-size copy a group, inline
        for (u32 k = 0; k < count; ++k, to += kDeltaUnitBytes, src += kDeltaUnitBytes)
          std::memcpy(to, src, kDeltaUnitBytes);
        return;
      }
      const u32 group_bytes = count * kDeltaUnitBytes;
      std::memcpy(to, src, group_bytes);
      to += group_bytes;
    });
  }
  h.vs = vs;
  h.ps = ps;
  std::memcpy(begin, &h, sizeof(h));
  delta_bytes = uint64_t(to - begin);
  return chunks;
}

// mf2 (2026-10-20, from sa2-nx, mf2_renut_snapshot_deltas): a draw of the chain. Requires g_delta.mutex, held until the capture
// is queued.
DrawCapture *CaptureDelta(u32 device_va, const DrawCall &call) {
  auto *device = GuestPtr<d3d::Device>(device_va);
  if (!device)
    return nullptr;
  DeltaChain &c = g_delta;
  DrawCapture *capture = g_capture_pool.Take(true);
  capture->call = call;
  capture->call.up_vertices = nullptr;
  capture->call.up_indices = nullptr;
  capture->call.guest_bound = CaptureGuestBoundFetches(device_va);  // mf2 (2026-12-06)
  capture->call.declaration_capture = CaptureNativeDeclaration(device_va);
  const auto *bytes = reinterpret_cast<const u8 *>(device);
  SnapSurfaces(bytes, capture->surfaces);  // mf2
  if (c.device != device) {
    // The chain's first draw (or a frame's): the whole device, which the render thread takes as its own.
    for (auto &mask : device->m_Pending)
      mask = 0;
    capture->state.assign(bytes, bytes + d3d::kDeviceSnapshotSize);
    {  // mf2_nx (2026-12-15, mf2_renut_shadow_apart): before the shadow is filled again
      static const bool apart = REXCVAR_GET(mf2_renut_shadow_apart);
      static const u8 *logged_for = nullptr;
      const uintptr_t d = reinterpret_cast<uintptr_t>(bytes), s0 = reinterpret_cast<uintptr_t>(c.shadow_storage);
      if (logged_for != bytes) {
        logged_for = bytes;
        RGPU_INFO("[renut] delta shadow: device - shadow = {} modulo 16384 (mf2_renut_shadow_apart {})",
                  (d - reinterpret_cast<uintptr_t>(c.shadow)) & 16383u, apart ? "on: moved to 8192" : "off");
      }
      if (apart)
        c.shadow = c.shadow_storage + ((s0 - d - 8192u) & 16383u ? (16384u - ((s0 - d - 8192u) & 16383u)) & 16383u : 0u);
    }
    std::memcpy(c.shadow, bytes, d3d::kDeviceSnapshotSize);
    c.device = device;
    c.vs = c.ps = 0;
    capture->snapshot = SnapshotKind::Rebase;
    ++c.rebases;
    c.bytes += d3d::kDeviceSnapshotSize;
    const uint64_t no_chunks[2] = {0, 0};
    NoteDrawDeltaDiag(call, no_chunks, 0, 0, true);  // mf2 (2026-12-12, diagnostic)
  } else {
    const uint64_t vs = c.vs | uint64_t(device->m_Pending[0]);
    const uint64_t ps = c.ps | uint64_t(device->m_Pending[1]);
    static std::atomic<int8_t> tags_on{-1};  // mf2_nx (2026-12-15; 2026-12-16: mf2_once.h)
    const bool tags_diag = mf2::OnceFlag(tags_on, [] { return REXCVAR_GET(mf2_diag_delta_tags); });
    const uint64_t tags[3] = {uint64_t(device->m_Pending[2]), uint64_t(device->m_Pending[3]),
                              uint64_t(device->m_Pending[4])};
    c.vs = c.ps = 0;
    for (auto &mask : device->m_Pending)
      mask = 0;
    std::vector<u8> &out = capture->state;
    DeltaHeader h{};
    uint64_t delta_bytes = 0;
    // mf2 (2026-12-12, mf2_renut_delta_masks): from the runs' masks; off, the per-chunk loop.
    const u32 chunks = DeltaSw().masks ? MaskedDelta(bytes, vs, ps, out, h, delta_bytes)
                                       : PerChunkDelta(bytes, vs, ps, out, h, delta_bytes);
    NoteDrawDeltaDiag(call, h.chunks, vs, ps, false);  // mf2 (2026-12-12, diagnostic)
    if (tags_diag) {  // mf2_nx (2026-12-15, mf2_diag_delta_tags)
      if (!g_delta_tags)
        g_delta_tags = new DeltaTagStats();
      DeltaTagStats &st = *g_delta_tags;
      ++st.draws;
      const bool none = !(tags[0] | tags[1] | tags[2]);
      for (u32 w = 0; w < 2; ++w)
        for (uint64_t m = h.chunks[w]; m; m &= m - 1) {
          const u32 i = w * 64 + u32(std::countr_zero(m));
          ++st.changes[i];
          st.untagged[i] += none;
          for (u32 t = 0; t < 3; ++t)
            for (uint64_t b = tags[t]; b; b &= b - 1)
              ++st.with_bit[i][t * 64 + u32(std::countr_zero(b))];
        }
    }
    capture->snapshot = SnapshotKind::Delta;
    ++c.deltas;
    c.bytes += delta_bytes;
    c.chunks += chunks;
    c.groups += uint64_t(std::popcount(vs) + std::popcount(ps));
  }
  if (DeltasVerifyOn())
    capture->verify.assign(bytes, bytes + d3d::kDeviceSnapshotSize);
  else
    capture->verify.clear();
  return capture;
}
#endif

} // namespace

// mf2 (2026-12-12, diagnostic: main_phases' draw scopes): where a delta chunk is in the device.
// mf2_nx (2026-12-26, mf2_renut_direct): CaptureDelta and DeviceForDraw in one, with nothing kept in between: what
// differs between the device and the draws' own one (g_delta_device, the last draw's) goes straight into it. The same
// hints and dirty groups as the two make. Requires g_delta.mutex and the renderer (DirectScope).
#if MF2_OLD_RENDER_PATH
[[gnu::hot]] static void DirectDelta(d3d::Device *device) {
  DeltaChain &c = g_delta;
  const auto *bytes = reinterpret_cast<const u8 *>(device);
  const uint64_t seq = NextChainSeq();
  if (c.device != device) {
    for (auto &mask : device->m_Pending)
      mask = 0;
    std::memcpy(g_delta_device, bytes, d3d::kDeviceSnapshotSize);
    c.device = device;
    c.vs = c.ps = 0;
    ++c.rebases;
    c.bytes += d3d::kDeviceSnapshotSize;
    g_chain_id = (uint64_t(1) << 63) | ++g_chain_count;
    g_chain_vs_dirty = g_chain_ps_dirty = ~uint64_t(0);
    g_chain_hint.seq = g_chain_seq = seq;
    g_chain_hint.changed[0] = g_chain_hint.changed[1] = ~uint64_t(0);
    return;
  }
  const uint64_t vs = c.vs | uint64_t(device->m_Pending[0]);
  const uint64_t ps = c.ps | uint64_t(device->m_Pending[1]);
  c.vs = c.ps = 0;
  for (auto &mask : device->m_Pending)
    mask = 0;
  const DeltaRuns &runs = DeltasNarrowOn() ? kDeltaReadRuns : kDeltaAllRuns;
  uint64_t changed[2] = {0, 0};
  u32 chunks = 0;
  for (u32 r = 0; r < runs.count; ++r) {
    const DeltaRun &run = runs.run[r];
    const u32 run_at = DeltaChunkOffset(run.first);
    if (run.short_chunk) {
      const u32 size = DeltaChunkSize(run.first);
      if (ShortChunkDiffers(bytes + run_at, g_delta_device + run_at, size)) {
        ShortChunkCopy(g_delta_device + run_at, bytes + run_at, size);
        changed[run.first / 64] |= uint64_t(1) << (run.first % 64);
        ++chunks;
      }
      continue;
    }
    for (uint32_t m = mf2::renut_gpu::Lines64DifferMask(bytes + run_at, g_delta_device + run_at, run.count); m; m &= m - 1) {
      const u32 k = u32(std::countr_zero(m)), i = run.first + k;
      std::memcpy(g_delta_device + run_at + k * kDeltaUnitBytes, bytes + run_at + k * kDeltaUnitBytes, kDeltaUnitBytes);
      changed[i / 64] |= uint64_t(1) << (i % 64);
      ++chunks;
    }
  }
  for (const auto [dirty, base] : {std::pair{vs, kDeltaVertexF}, std::pair{ps, kDeltaPixelF}}) {
    ForEachGroupRun(dirty, [&](u32 first, u32 count) {
      const u8 *src = bytes + base + first * kDeltaUnitBytes;
      u8 *dst = g_delta_device + base + first * kDeltaUnitBytes;
      for (u32 k = 0; k < count; ++k, dst += kDeltaUnitBytes, src += kDeltaUnitBytes)
        std::memcpy(dst, src, kDeltaUnitBytes);
    });
  }
  const bool consecutive = seq == g_chain_seq + 1;  // no replayed draw in between
  g_chain_hint.seq = g_chain_seq = seq;
  g_chain_hint.changed[0] = consecutive ? changed[0] : ~uint64_t(0);
  g_chain_hint.changed[1] = consecutive ? changed[1] : ~uint64_t(0);
  g_chain_vs_dirty |= vs;
  g_chain_ps_dirty |= ps;
  const u32 groups = u32(std::popcount(vs) + std::popcount(ps));
  ++c.deltas;
  c.chunks += chunks;
  c.groups += groups;
  c.bytes += (chunks + groups) * kDeltaUnitBytes;
}
#endif

// A draw whose state has its object: from the engine's device as it is, no copy of it and nothing compared. The constants' dirty
// groups stay noted for the copy the other draws work from (c.vs, c.ps) and for the constants on the GPU. False: it has none.
// Requires the renderer (DirectScope) and g_delta.mutex.
static bool TryNative(d3d::Device *device, DrawCall &call) {
  if (!call.native_name || g_delta.device != device || !NativeStateOn())
    return false;
  const uint64_t vs = device->m_Pending[0], ps = device->m_Pending[1];
  uint64_t set_vs = vs, set_ps = ps;  // with the ranges this draw takes: the next draw the whole way copies what changed
  NativeRangeGroups(set_vs, set_ps);
  g_chain_vs_dirty |= vs;
  g_chain_ps_dirty |= ps;
  const ReplayConstants live{nullptr, ~uint64_t(0), ~uint64_t(0), &g_chain_vs_dirty, &g_chain_ps_dirty, g_chain_id};
  const auto *bytes = reinterpret_cast<const u8 *>(device);
  if (!NativeRepeatDrawLocked(bytes, call, live)) {
    call.declaration_capture = CaptureDeclaration(
        g_native_input.declaration);
    if (!NativeDrawLocked(bytes, call, live))
      return false;
  }
  g_delta.vs |= set_vs;
  g_delta.ps |= set_ps;
  for (auto &mask : device->m_Pending)
    mask = 0;
  g_chain_seq = 0;  // the next draw of the whole way follows no draw it knows
  mf2::renut_gpu::CountDrawSource(0);
  return true;
}

// A draw made from what the engine set (NativeInput): from its object, or the full way. The float constants alone are where Direct3D keeps
// them. Requires the renderer, g_delta.mutex, an InputScope.
uint64_t g_device_draws[2] = {};
static void InputDraw(d3d::Device *device, u32 device_va, DrawCall &call, const NativeInput &in) {
  if (!call.native_name && in.name)
    in.name(call.primitive, call.native_name, call.native_base);
  // mf2_nx (2026-12-30): in the output phase the same surfaces are other images: names of their own.
  call.native_phase = NativeOutputPhase();
  if (call.native_phase) {
    constexpr uint64_t kPhase = 0x9E3779B97F4A7C15ull;
    call.native_name = call.native_name ? call.native_name ^ kPhase : 0;
    call.native_base = call.native_base ? call.native_base ^ kPhase : 0;
  }
  if (g_delta.device != device) {  // the frame's first
    g_delta.device = device;
    g_chain_id = (uint64_t(1) << 63) | ++g_chain_count;
    g_chain_vs_dirty = g_chain_ps_dirty = ~uint64_t(0);
  }
  g_delta.vs = g_delta.ps = ~uint64_t(0);  // (a draw from the D3DDevice after: all of the constants)
  if (TryNative(device, call))
    return;
  mf2::draw_cost::Span cost(mf2::draw_cost::kWhole);
  struct WholeCost {
    uint64_t start = mf2::draw_cost::g_on ? mf2::draw_cost::Now() : 0;
    WholeCost() { mf2::draw_cost::g_mark_at = start, mf2::draw_cost::g_wait = 0; }
    ~WholeCost() {
      if (start)
        mf2::draw_cost::Whole(mf2::draw_cost::g_vs, mf2::draw_cost::g_ps, mf2::draw_cost::Now() - start);
    }
  } whole_cost;
  const auto *bytes = reinterpret_cast<const u8 *>(device);
  call.native_tried = true;
  call.mesh = nullptr;  // (stream 0 as the others)
  InputPrepareLocked(bytes);
  if (in.declaration) {
    call.declaration_capture = CaptureDeclaration(in.declaration);
  } else {
    if (in.tell_device)
      in.tell_device();  // (vertices described by the shader's own fetches: read from the D3DDevice)
    call.guest_bound = CaptureGuestBoundFetches(device_va);
  }
  SurfaceSnapshot surfaces;
  SnapSurfaces(bytes, surfaces);
  const ScopedSurfaces scoped(surfaces);
  NativeOwedRanges(device_va);
  g_chain_vs_dirty |= uint64_t(device->m_Pending[0]);
  g_chain_ps_dirty |= uint64_t(device->m_Pending[1]);
  for (auto &mask : device->m_Pending)
    mask = 0;
  mf2::draw_cost::Mark(0);
  mf2::renut_gpu::CountDrawSource(0);
  const ReplayConstants live{nullptr, ~uint64_t(0), ~uint64_t(0), &g_chain_vs_dirty, &g_chain_ps_dirty, g_chain_id};
  NextChainSeq();  // (it follows no draw)
  g_chain_hint.seq = NextChainSeq();
  g_chain_hint.changed[0] = g_chain_hint.changed[1] = ~uint64_t(0);
  DrawStateLocked(bytes, call, &live);
  g_chain_hint = {};
  g_chain_seq = 0;
  InputDoneLocked();
}

#if MF2_OLD_RENDER_PATH
static bool g_pass_tried = false;  // NativePassDraw did not take the draw that DirectDraw makes now
#endif

// The draw itself, on the thread that makes it. False: inside the renderer's work already (the draw is queued).
static bool DirectDraw(u32 device_va, const DrawCall &given) {
  mf2::draw_cost::Span cost(mf2::draw_cost::kDraw);
  auto *device = GuestPtr<d3d::Device>(device_va);
  if (!device)
    return true;
  const render_thread::DirectScope renderer;
  if (!renderer.Entered())
    return false;
#if MF2_OLD_RENDER_PATH
  std::lock_guard chain(g_delta.mutex);
#endif
  DrawCall call = given;
  call.native_name = mf2::native_device::g_draw_name;
  call.native_base = mf2::native_device::g_draw_base;
  if (NativeInputReady(device_va)) {
    const InputScope input(g_native_input, device_va);
    InputDraw(device, device_va, call, g_native_input);
    return true;
  }
  ++g_device_draws[device_va != g_native_output.device];
  if (NativeStateOn()) {
    const NativeInput &in = DeviceInputLocked(reinterpret_cast<const u8 *>(device));
    const InputScope input(in, device_va);
    call.native_name = call.native_base = 0;
    InputDraw(device, device_va, call, in);
    return true;
  }
#if MF2_OLD_RENDER_PATH
  if (!g_pass_tried && TryNative(device, call))
    return true;
  g_pass_tried = false;
  call.native_tried = true;
  cost.Next(mf2::draw_cost::kWhole);
  struct WholeCost {
    uint64_t start = mf2::draw_cost::g_on ? mf2::draw_cost::Now() : 0;
    WholeCost() { mf2::draw_cost::g_mark_at = start, mf2::draw_cost::g_wait = 0; }
    ~WholeCost() {
      if (start)
        mf2::draw_cost::Whole(mf2::draw_cost::g_vs, mf2::draw_cost::g_ps, mf2::draw_cost::Now() - start);
    }
  } whole_cost;
  call.guest_bound = CaptureGuestBoundFetches(device_va);
  if (!call.declaration_capture)
    call.declaration_capture = CaptureNativeDeclaration(device_va);
  SurfaceSnapshot surfaces;
  SnapSurfaces(reinterpret_cast<const u8 *>(device), surfaces);
  DirectDelta(device);
  mf2::draw_cost::Mark(0);
  const ScopedSurfaces scoped(surfaces);
  mf2::renut_gpu::CountDrawSource(0);
  if (ChainConstantsOn()) {
    const ReplayConstants chain_constants{nullptr, ~uint64_t(0), ~uint64_t(0), &g_chain_vs_dirty, &g_chain_ps_dirty,
                                          g_chain_id};
    DrawStateLocked(g_delta_device, call, &chain_constants);
  } else {
    DrawStateLocked(g_delta_device, call);
  }
  g_chain_hint = {};
#endif
  return true;
}

uint32_t SnapshotDeltaChunkOffset(uint32_t chunk) { return DeltaChunkOffset(chunk); }

void SnapshotDeltasNewFrame() {
  if (!DeltasOn())
    return;
  std::lock_guard lock(g_delta.mutex);
  g_delta.device = nullptr;  // the frame's first draw rebases: whatever went wrong lasts a frame at most
}

void ForgetSnapshotDeltas() {
  if (!DeltasOn())
    return;
  std::lock_guard lock(g_delta.mutex);
  g_delta.device = nullptr;
}

std::string SnapshotDeltaReport() {
  if (!DeltasOn())
    return {};
  uint64_t deltas, rebases, bytes, chunks, groups, whole;
  {
    std::lock_guard lock(g_delta.mutex);
    whole = g_delta.whole;
    g_delta.whole = 0;
    deltas = g_delta.deltas;
    rebases = g_delta.rebases;
    bytes = g_delta.bytes;
    chunks = g_delta.chunks;
    groups = g_delta.groups;
    g_delta.deltas = g_delta.rebases = g_delta.bytes = g_delta.chunks = g_delta.groups = 0;
  }
  const uint64_t draws = deltas + rebases;
  if (!draws)
    return {};
  const double per_delta = double(std::max<uint64_t>(deltas, 1));
  std::string line = fmt::format(
      "device snapshots (mf2_renut_snapshot_deltas): {} draws, {:.0f} bytes kept a draw on average (the whole device "
      "is {}); {:.1f} chunks and {:.1f} constant groups a delta; {} whole copies (the frames' first draws); {} "
      "Begin*Vertices draws as whole copies",
      draws, double(bytes) / double(draws), d3d::kDeviceSnapshotSize, double(chunks) / per_delta,
      double(groups) / per_delta, rebases, whole);
  if (DeltasVerifyOn()) {
    line += fmt::format("; verify: {} draws checked, {} differ", g_delta_verified.exchange(0, std::memory_order_relaxed),
                        g_delta_differ.exchange(0, std::memory_order_relaxed));
  }
  // mf2_nx (2026-12-15, mf2_diag_delta_tags): since the start; per changed chunk (index@offset), changes/untagged and the
  // tag bits (word 2-4 as 0-191) pending at more than half of its changes, with their counts.
  std::lock_guard lock(g_delta.mutex);
  if (const DeltaTagStats *st = g_delta_tags) {
    line += fmt::format("\n[delta tags] {} draws:", st->draws);
    for (u32 i = 0; i < 128; ++i) {
      if (!st->changes[i])
        continue;
      line += fmt::format(" c{}@{:X}:{}/{}", i, DeltaChunkOffset(i), st->changes[i], st->untagged[i]);
      for (u32 b = 0; b < 192; ++b)
        if (st->with_bit[i][b] * 2 > st->changes[i])
          line += fmt::format(",b{}={}", b, st->with_bit[i][b]);
    }
  }
  return line;
}

// mf2 (2026-12-06, from FNXF XIII-2's 2026-11-18, bangaio-nx's delta prefetch): the lines CaptureDelta is about
// to compare, the device's and the shadow's, asked for at once (prfm: a hint, which cannot fault): the game's own work
// between two draws pushes them out of the L1, and the compare then waits on them a group at a time. Read without the
// chain's lock: a hint only, the same data.
// mf2 (2026-12-06): measured at Save Data 09, same build, toml A/B: QueueDraw 1.71 ms a frame without, 1.78
// with (295 draws; the lines are still in the cache here); the main thread's work 29.69 / 29.53 ms (noise). Off.
// mf2 (2026-12-12): and at the Ark (640 draws a frame, with mf2_renut_delta_masks): QueueDraw 3.73 ms a
// frame with it, 3.59 without. Off.
#if MF2_OLD_RENDER_PATH
REXCVAR_DEFINE_BOOL(mf2_renut_delta_prefetch, false, "Game/Enhancements",
                    "Renut's renderer (bangaio-nx's, via FNXF XIII-2): a queued draw first asks for the device and "
                    "shadow lines its delta compares, so their cache misses overlap. A hint: the same data")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
void PrefetchDeltaLines(u32 device_va) {
  const u8 *device = GuestPtr<const u8>(device_va);
  if (!device)
    return;
  const DeltaChunkList &list = DeltasNarrowOn() ? kDeltaReadChunks : kDeltaAllChunks;
  for (u32 k = 0; k < list.count; ++k) {
    const u32 at = DeltaChunkOffset(list.index[k]);
    __builtin_prefetch(device + at);
    __builtin_prefetch(g_delta.shadow + at);
  }
}
#endif

// mf2_nx (2026-12-19): the draws queued so far (QueueDraw and QueueDeferredDraw), for the game-side pass diagnostics
// (mf2_native_render.cpp, mf2_diag_pass_calls). A relaxed counter: the game's Render thread makes them all.
std::atomic<uint64_t> g_queued_draws{0};
uint64_t QueuedDrawCount() { return g_queued_draws.load(std::memory_order_relaxed); }

void QueueDraw(u32 device_va, const DrawCall &call, u32 up_vertex_bytes, u32 up_index_bytes) {
  // mf2_nx (2026-12-26): made from what the engine set (DirectDraw), or from the D3DDevice, which gets what it was not told.
  const bool input = render_thread::Direct() && DeltasOn() && ChainConstantsOn() && NativeInputReady(device_va);
  if (!input)
    mf2::native_device::PayBound();
  g_queued_draws.fetch_add(1, std::memory_order_relaxed);
  // mf2 (2026-12-06, mf2_diag_main_phases): the time this takes on the main thread.
  struct Timed {
    uint64_t t0 = mf2::main_phases::On() ? mf2::main_phases::NowTicks() : 0;
    ~Timed() {
      if (t0)
        mf2::main_phases::NoteQueue(mf2::main_phases::NowTicks() - t0);
    }
  } timed;
#if MF2_OLD_RENDER_PATH
  static std::atomic<int8_t> prefetch_on{-1};  // mf2 (2026-12-06; mf2_nx 2026-12-16: mf2_once.h)
  const bool prefetch_deltas = mf2::OnceFlag(prefetch_on, [] { return REXCVAR_GET(mf2_renut_delta_prefetch); });
  if (prefetch_deltas && DeltasOn())
    PrefetchDeltaLines(device_va);
#endif
  FlushDeferredVertices(device_va);
  RunReadyCallbacks();
  if (render_thread::Direct() && DeltasOn() && DirectDraw(device_va, call))  // mf2_nx (2026-12-26, mf2_renut_direct)
    return;
  if (input)
    mf2::native_device::PayBound();
  // mf2 (2026-10-20, from sa2-nx, mf2_renut_snapshot_deltas): made and queued under the chain's lock.
  std::unique_lock<std::mutex> chain;
  if (DeltasOn())
    chain = std::unique_lock<std::mutex>(g_delta.mutex);
#if MF2_OLD_RENDER_PATH
  const bool deltas = DeltasOn() && !render_thread::Direct();  // (mf2_renut_direct's chain has no shadow: a whole copy)
  DrawCapture *capture = deltas ? CaptureDelta(device_va, call) : Capture(device_va, call);
#else
  DrawCapture *capture = Capture(device_va, call);  // (from inside the renderer's own work: after it)
#endif
  if (!capture)
    return;
  capture->call.native_name = mf2::native_device::g_draw_name;  // mf2_nx (2026-12-26): the engine's own draw (0: another's)
  capture->call.native_base = mf2::native_device::g_draw_base;
  if (call.up_vertices)
    capture->vertices.assign(call.up_vertices, call.up_vertices + up_vertex_bytes);
  if (call.up_indices)
    capture->indices.assign(call.up_indices, call.up_indices + up_index_bytes);
  QueueCapture(capture);
}

// mf2_nx (2026-12-26): a draw of the engine's device object, made in the place of Direct3D's (cpu/mf2_native_device.cpp): its mesh
// comes with it. False: not made (no object for its state yet, or it needs the whole way): Direct3D's draw, with the D3DDevice
// brought up to date first.
uint32_t NativeShadersForgotten() { return g_shaders_forgotten.load(std::memory_order_relaxed); }
uint32_t NativeSampledSlots(uint32_t vs_va, uint32_t ps_va) {
  if (!render_thread::Direct() || !State().host_ready)
    return ~0u;
  // Kept by the two addresses while no shader went (a scope counts as an item between two draws, and costs one's locks).
  struct Kept {
    u32 vs, ps, forgotten, slots;
  };
  static Kept kept[512];
  Kept &k = kept[((vs_va * 0x9E3779B1u) ^ (ps_va * 0x85EBCA6Bu)) >> 23];
  const u32 forgotten = g_shaders_forgotten.load(std::memory_order_relaxed);
  if (k.vs == vs_va && k.ps == ps_va && k.forgotten == forgotten && vs_va)
    return k.slots;
  const render_thread::DirectScope renderer;
  if (!renderer.Entered())
    return ~0u;
  const ShaderRecord *vs = FindShaderLocked(vs_va, RecordKind::VertexShader);
  const ShaderRecord *ps = ps_va ? FindShaderLocked(ps_va, RecordKind::PixelShader) : nullptr;
  if (!vs || !vs->entry || (ps_va && (!ps || !ps->entry)))
    return ~0u;
  k = {vs_va, ps_va, forgotten, vs->entry->textureFetchMask | (ps ? ps->entry->textureFetchMask : 0u)};
  return k.slots;
}
bool NativePassDraw(uint32_t device_va, uint32_t primitive, int32_t base_vertex, uint32_t start_index, uint32_t count,
                    uint64_t name, uint64_t base, const DrawMesh &mesh) {
  if (!render_thread::Direct() || !DeltasOn() || !State().host_ready || IsRecordingCommandBuffer(device_va))
    return false;
  mf2::draw_cost::Span cost(mf2::draw_cost::kDraw);
  auto *device = GuestPtr<d3d::Device>(device_va);
  if (!device)
    return false;
  FlushDeferredVertices(device_va);
  RunReadyCallbacks();
  const render_thread::DirectScope renderer;
  if (!renderer.Entered())
    return false;
#if MF2_OLD_RENDER_PATH
  std::lock_guard chain(g_delta.mutex);
#endif
  DrawCall call;
  call.primitive = primitive;
  call.indexed = true;
  call.base_vertex = base_vertex;
  call.start_index = start_index;
  call.count = count;
  call.native_name = name;
  call.native_base = base;
  call.mesh = &mesh;
  if (NativeInputReady(device_va)) {
    const InputScope input(g_native_input, device_va);
    g_queued_draws.fetch_add(1, std::memory_order_relaxed);
    InputDraw(device, device_va, call, g_native_input);
    return true;
  }
#if MF2_OLD_RENDER_PATH
  g_pass_tried = true;
#endif
  return false;
}

void QueueDeferredDraw(u32 device_va, const DrawCall &call, const u8 *scratch, u32 bytes) {
  g_queued_draws.fetch_add(1, std::memory_order_relaxed);
  FlushDeferredVertices(device_va);
  RunReadyCallbacks();
#if MF2_OLD_RENDER_PATH
  // mf2 (2026-10-20, from futari-nx, mf2_renut_deferred_chain): a Begin*Vertices draw of the chain too. Made under
  // the chain's lock and queued by FlushDeferredVertices under it as well, before any other draw of the device is made
  // (every hook flushes its device's deferred draw first), so the render thread still applies the chain in order. A
  // recorded op made meanwhile (NewOp: ForgetSnapshotDeltas) only makes the next capture a whole one, queued after this
  // draw. A draw that will not be queued (no scratch) stays a whole capture outside the chain.
  if (DeltasOn() && DeferredChainOn() && scratch && !render_thread::Direct()) {
    std::unique_lock<std::mutex> chain(g_delta.mutex);
    {
      std::lock_guard lock(g_deferred_mutex);
      auto it = g_deferred.find(device_va);
      if (it != g_deferred.end()) {
        // One not flushed (FlushDeferredVertices above queued it, so none is expected): dropped as the original
        // replaced it; its delta never reaches the render thread, so the chain rebases.
        g_capture_pool.Give(it->second.capture);
        g_deferred.erase(it);
        g_deferred_count.store(g_deferred.size(), std::memory_order_release);
        g_delta.device = nullptr;
      }
    }
    DrawCapture *capture = CaptureDelta(device_va, call);
    if (!capture)
      return;
    std::lock_guard lock(g_deferred_mutex);
    g_deferred[device_va] = {capture, scratch, bytes};
    g_deferred_count.store(g_deferred.size(), std::memory_order_release);
    return;
  }
#endif
  DrawCapture *capture = nullptr;
  {
    // mf2 (from sa2-nx) (mf2_renut_snapshot_deltas): a whole capture (queued later than made: outside the chain), whose dirty
    // constant groups ClearPending hands to the chain's next delta.
    std::unique_lock<std::mutex> chain;
    if (DeltasOn())
      chain = std::unique_lock<std::mutex>(g_delta.mutex);
    capture = Capture(device_va, call);
    if (DeltasOn())
      ++g_delta.whole;
  }
  if (!capture)
    return;
  if (!scratch) {
    g_capture_pool.Give(capture);
    return;
  }
  std::lock_guard lock(g_deferred_mutex);
  DeferredDraw &slot = g_deferred[device_va];
  g_capture_pool.Give(slot.capture);  // one not flushed (the original replaced it the same way)
  slot = {capture, scratch, bytes};
  g_deferred_count.store(g_deferred.size(), std::memory_order_release);
}

void FlushDeferredVertices(u32 device_va) {
  FlushRecordedVertices(device_va);
  // mf2_nx (2026-12-16): relaxed (an acquire is an ldar, see mf2_once.h): a count other than 0 takes the lock,
  // which orders what follows; a 0 read early skips no more than an acquire read would.
  if (HookFastPathsOn() && g_deferred_count.load(std::memory_order_relaxed) == 0)
    return;  // mf2 (2026-10-20, from sa2-nx): none waiting, no lock
  // mf2 (2026-10-20, from futari-nx, mf2_renut_deferred_chain): a chain draw is queued under the chain's lock
  // (taken before the deferred map's, as QueueDeferredDraw takes them), so no draw of the chain is made or queued between.
  std::unique_lock<std::mutex> chain;
  if (DeltasOn() && DeferredChainOn())
    chain = std::unique_lock<std::mutex>(g_delta.mutex);
  DeferredDraw deferred;
  {
    std::lock_guard lock(g_deferred_mutex);
    auto it = g_deferred.find(device_va);
    if (it == g_deferred.end())
      return;
    deferred = std::move(it->second);
    g_deferred.erase(it);
    g_deferred_count.store(g_deferred.size(), std::memory_order_release);
  }
  deferred.capture->vertices.assign(deferred.scratch, deferred.scratch + deferred.bytes);
  QueueCapture(deferred.capture);
}

void QueueClear(u32 device_va, u32 flags, const ClearRect *rect, const float color[4], float depth,
                u32 stencil) {
  if (!NativeInputReady(device_va))
    mf2::native_device::PayBound();  // mf2_nx (2026-12-26)
  FlushDeferredVertices(device_va);
  RunReadyCallbacks();
  const auto *device = GuestPtr<const u8>(device_va);
  if (!device)
    return;
  if (render_thread::Direct()) {  // mf2_nx (2026-12-26): at once, no copy of the device
    if (const render_thread::DirectScope renderer; renderer.Entered()) {
      SurfaceSnapshot now;
      SnapSurfaces(device, now);
      const ScopedSurfaces surfaces(now);
      ClearStateLocked(device, flags, rect, color, depth, stencil);
      return;
    }
  }
  DrawCapture *args = g_capture_pool.Take();  // mf2 (2026-10-19): pooled, see DrawCapture
  args->state.assign(device, device + d3d::kDeviceSnapshotSize);
  SnapSurfaces(device, args->surfaces);  // mf2
  args->has_rect = rect != nullptr;
  args->rect = rect ? *rect : ClearRect{};
  std::memcpy(args->color, color, sizeof(args->color));
  args->flags = flags;
  args->depth = depth;
  args->stencil = stencil;
  render_thread::Queue([args] {
    const ScopedSurfaces surfaces(args->surfaces);  // mf2
    ClearStateLocked(args->state.data(), args->flags, args->has_rect ? &args->rect : nullptr, args->color,
                     args->depth, args->stencil);
    g_capture_pool.Give(args, true);
  });
}

void QueueResolve(u32 device_va, u32 flags, const ClearRect *source_rect, u32 dest_texture_va,
                  i32 dest_x, i32 dest_y, u32 dest_level, u32 dest_slice,
                  const float clear_color[4], float clear_depth, u32 clear_stencil) {
  if (!NativeInputReady(device_va))
    mf2::native_device::PayBound();  // mf2_nx (2026-12-26)
  FlushDeferredVertices(device_va);
  RunReadyCallbacks();
  const auto *device = GuestPtr<const u8>(device_va);
  if (!device)
    return;
  if (render_thread::Direct()) {  // mf2_nx (2026-12-26): at once, no copy of the device
    if (const render_thread::DirectScope renderer; renderer.Entered()) {
      SurfaceSnapshot now;
      SnapSurfaces(device, now);
      const ScopedSurfaces surfaces(now);
      const auto *header = GuestPtr<const d3d::BaseTexture>(dest_texture_va);
      ResolveStateLocked(device, flags, source_rect, dest_texture_va, header ? &header->Format : nullptr, dest_x, dest_y, dest_level, dest_slice,
                         clear_color, clear_depth, clear_stencil);
      return;
    }
  }
  // The destination header as it is now: the game often builds it on the
  // stack (as for recorded resolves).
  DrawCapture *args = g_capture_pool.Take();  // mf2 (2026-10-19): pooled, see DrawCapture
  args->state.assign(device, device + d3d::kDeviceSnapshotSize);
  SnapSurfaces(device, args->surfaces);  // mf2
  args->has_rect = source_rect != nullptr;
  args->rect = source_rect ? *source_rect : ClearRect{};
  args->has_color = clear_color != nullptr;
  if (clear_color)
    std::memcpy(args->color, clear_color, sizeof(args->color));
  const auto *header = GuestPtr<const d3d::BaseTexture>(dest_texture_va);
  args->has_dest_format = header != nullptr;
  if (header)
    args->dest_format = header->Format;
  args->flags = flags;
  args->dest_texture_va = dest_texture_va;
  args->dest_x = dest_x;
  args->dest_y = dest_y;
  args->dest_level = dest_level;
  args->dest_slice = dest_slice;
  args->depth = clear_depth;
  args->stencil = clear_stencil;
  render_thread::Queue([args] {
    const ScopedSurfaces surfaces(args->surfaces);  // mf2
    ResolveStateLocked(args->state.data(), args->flags, args->has_rect ? &args->rect : nullptr,
                       args->dest_texture_va, args->has_dest_format ? &args->dest_format : nullptr,
                       args->dest_x, args->dest_y, args->dest_level, args->dest_slice,
                       args->has_color ? args->color : nullptr, args->depth, args->stencil);
    g_capture_pool.Give(args, true);
  });
}

} // namespace renut::gpu
