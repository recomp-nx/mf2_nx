// mf2_nx (2026-12-13, from FNXF XIII-2's d3d/hooks/query.cpp): the game's occlusion queries, counted by the host GPU.
//
// Mafia2_ReleaseDLL's D3D (XDK 2.0.9328; the loader's copy has no queries) issues a query with D3DQuery_Issue
// (sub_881627F8: r3 the query, r4 the flags, 2 begin, 1 end) and reads it with D3DQuery_GetData (sub_8818AA50: r3 the
// query, r4 the data, r5 its size, r6 the flags, 1 = D3DGETDATA_FLUSH). The query's layout is FF XIII-2's: its device
// at +0, its type at +4 (9: occlusion), its flags at +0x14 (0x40 issued), its fence at +0x18, one 64-byte result block
// per tile at [+0x1C + 4i] (physical addresses, i < [+0x94]). At its end the 360 GPU first writes 0xFFFFFEED into each
// block's +0x10 and +0x14 (MEM_WRITE packets in the ring), then the sample counts of the ZPASS_DONE events; GetData
// checks the query's fence, then that those two words changed, and sums each block's little-endian words:
// (+0x10 + +0x14) - (+0x30 + +0x34) samples.
//
// The game's one caller of GetData is its query wrapper sub_8818A928: GetData without flags; when not ready and the
// wrapper's wait byte ([r4 +12]) is set, GetData with D3DGETDATA_FLUSH up to 1,000,000 times. Renut draws with deko3d
// and executes none of the ring's packets, so the blocks were never written: a wait took about 10 s a frame (the car
// encyclopedia, the user's 2026-12-13 run).
//
// Here, at each begin and end, a deko3d samples-passed report is recorded into the render thread's stream between the
// same draws (the D3D draws reach it in order), into a query pool of the host GPU; at the end the blocks get the
// sentinel at once (as the GPU's MEM_WRITE would, before the counts), and once the GPU has written both reports (their
// timestamps are no longer 0), the samples that passed between them are written into the first block as the 360 GPU's
// sums would give them (every other word 0). GetData itself is the game's: it is only preceded by that check, so its
// fence check, its S_FALSE and its result are its own. A GetData with D3DGETDATA_FLUSH that is not answered yet (the
// game waits for it) has the render thread send what it recorded to the GPU and wait for it (as the 360's CPU waits for
// its GPU there); without the flag the result comes when the frame's work reaches the GPU anyway.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "renut_engine/gpu/backend/queued.h"
#include "renut_engine/gpu/backend/render_thread.h"
#include "renut_engine/gpu/backend/video.h"
#include "renut_engine/gpu/backend/video_internal.h"
#include "renut_engine/gpu/d3d/d3d_modules.h"
#include "renut_engine/gpu/guest/guest_memory.h"
#include "renut_engine/gpu/log.h"
#include "renut_engine/gpu/mf2_renut_select.h"
#include <rex/types.h>
#include <rex/once.h>  // mf2_nx (2026-12-20): the settings read once without a guard
#include <plume_deko3d.h>

REXCVAR_DEFINE_BOOL(mf2_occlusion_queries, true, "Game/Fixes",
                    "The game's occlusion queries counted by the host GPU (samples passed between their begin and end); "
                    "off: their results never come and a wait for one runs out (about 10 s)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_queries_all_visible, false, "Game/Diagnostics",
                    "mf2_nx diagnostic (2026-12-16, the props missing at the square of Stary kraj): every occlusion "
                    "query answered with 100000 samples passed (when its reports are written, as before)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_queries, false, "Game/Diagnostics",
                    "[queries] log lines: each finished occlusion query (its samples), each GetData the game makes "
                    "and each wait that sent the GPU its work (3000 lines at most)");

using namespace renut::gpu;

namespace {
constexpr u32 kOcclusionQuery = 9;
constexpr u32 kIssueEnd = 1, kIssueBegin = 2;
constexpr u32 kGetDataFlush = 1;
constexpr u32 kSentinel = 0xFFFFFEEDu;
constexpr uint32_t kReports = 4096;  // a ring of the pool's reports
constexpr uint32_t kDiagLines = 3000;

// mf2_nx (2026-12-16, the user: "focus on occlusion queries"): a query's begin and end on the game's Render thread
// without an allocation or a lock the render thread takes too. Before, each end made a vector of its blocks and a
// closure too big for std::function's own storage (two mallocs behind the allocator's lock, which the render
// thread's frees of them took as well), and both threads took one mutex (the pending list, the begin map): ~1.1 % of
// the Render thread in run ch1, half of it malloc, and some of its waits. Now an end's blocks go into a ring record
// its closure points to; the begin map is the render thread's own (an entry stays, -1 once taken); the render thread
// hands its recorded ends to the game threads through an inbox (one short lock); the pending list and each query's
// latest end are the game threads' (a lock the render thread never takes). The same results: an older end of a
// query still on its way is dropped (its sequence is not the query's latest; it could also still be on the render
// thread's queue, which the old removal did not see), and the blocks are written once both reports are.
constexpr uint32_t kMaxBlocks = 16;
constexpr uint32_t kEndRecords = 8192;  // ends on the render thread's queue (a frame makes hundreds)

struct EndRecord {
  u32 query = 0, seq = 0, count = 0;
  u32 blocks[kMaxBlocks] = {};  // the result blocks' virtual addresses
};

struct Pending {
  u32 query = 0, seq = 0, count = 0;
  int32_t begin = -1, end = -1;  // report indices (begin -1: none recorded)
  u32 blocks[kMaxBlocks] = {};
};

EndRecord g_ends[kEndRecords];  // written by a game thread at an end, read by its closure on the render thread
std::atomic<uint32_t> g_end_next{0};
std::mutex g_inbox_mutex;  // the render thread's recorded ends, for the game threads
std::vector<Pending> g_inbox;
std::mutex g_game_mutex;  // game threads only: the lists and the map below, the sentinels
std::vector<Pending> g_pending, g_taken;  // in the order of their end reports (the GPU writes them in that order)
size_t g_pending_head = 0;
std::unordered_map<u32, u32> g_latest;  // query -> the sequence of its latest end
uint32_t g_seq = 0;
std::unordered_map<u32, int32_t> g_begin;  // query -> its begin report; the render thread's (-1: none)
bool g_recorded = false;  // render thread: a report was recorded (g_next - 1 the last)
std::unique_ptr<plume::RenderQueryPool> g_pool;  // render thread (created there)
const volatile uint64_t *g_reports = nullptr;
uint32_t g_next = 0;
std::atomic<bool> g_flush_queued{false};  // a wait's flush is on the render thread's queue
std::mutex g_flush_mutex;                 // with g_flush_done: the waiting game thread sleeps until the flush has run
std::condition_variable g_flush_done;
std::atomic<uint32_t> g_diag_lines{0};
std::atomic<uint32_t> g_lost{0};  // latest ends dropped unwritten (a warning for the first 8)

bool On() {
  static std::atomic<int8_t> on_once_{-1};  // mf2_nx (2026-12-20): rex/once.h, no guard
  const bool on = rex::OnceFlag(on_once_, [&] { return bool(REXCVAR_GET(mf2_occlusion_queries)); });
  return on && ::mf2::renut_gpu::Active();
}

bool Diag() { return REXCVAR_GET(mf2_diag_queries) && g_diag_lines.fetch_add(1) < kDiagLines; }

u32 Be32(u32 va) {
  const auto *p = GuestPtr<const be_u32>(va);
  return p ? u32(*p) : 0;
}

// A physical address as the 360's D3D turns it into a virtual one (GetData: 0xC0000000 + the address, plus 4 KB
// from 0x1FE00000 up).
u32 BlockVa(u32 phys) { return 0xC0000000u + (phys & 0x1FFFFFFFu) + (((phys >> 20) + 0x200u) & 0x1000u); }

// Render thread, State().mutex held: a samples-passed report into the next slot of the ring.
int32_t ReportLocked() {
  plume::RenderCommandList *cmd = Video::CommandListLocked();
  if (!cmd && Video::EnsureCommandListLocked())
    cmd = Video::CommandListLocked();
  if (!cmd)
    return -1;
  if (!g_pool) {
    if (plume::RenderDevice *device = Video::Device())
      g_pool = device->createQueryPool(kReports);
    g_reports = g_pool ? plume::Deko3DQueryReports(g_pool.get()) : nullptr;
    if (!g_reports) {
      RGPU_ERROR("[queries] no query pool for the occlusion queries");
      g_pool.reset();
      return -1;
    }
  }
  const uint32_t index = g_next;
  g_next = (g_next + 1) % kReports;
  g_recorded = true;  // mf2_nx (2026-12-16)
  const_cast<volatile uint64_t *>(g_reports)[index * 2] = 0;
  const_cast<volatile uint64_t *>(g_reports)[index * 2 + 1] = 0;  // the timestamp: 0 until the GPU writes it
  cmd->writeSamplesPassed(g_pool.get(), index);
  return int32_t(index);
}

bool Written(int32_t index) { return index >= 0 && g_reports && g_reports[uint32_t(index) * 2 + 1] != 0; }

// mf2_nx (2026-12-16): the reads of the reports after it are not made before the ones ahead of it (the reports are in
// uncached memory the GPU writes; the whole system's domain, as the GPU is no CPU core).
inline void LoadBarrier() {
#if defined(__aarch64__)
  __asm__ __volatile__("dmb ld" ::: "memory");
#else
  std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}

bool Finished(const Pending &p) { return p.end >= 0 && Written(p.end) && (p.begin < 0 || Written(p.begin)); }

// The finished queries' results into their blocks (game threads). mf2_nx (2026-12-16): the render thread's recorded
// ends taken from the inbox first; the list is walked from its oldest and stops at the first one not written yet
// (the GPU writes the reports in order: none behind it is written either), unless the newest one is written (then
// that one's work never reached the GPU: dropped, as no report of it will come); an end that is not its query's
// latest, or got no report, is dropped.
void Resolve() {
  std::lock_guard game(g_game_mutex);
  {
    std::lock_guard lock(g_inbox_mutex);
    if (!g_inbox.empty())
      g_taken.swap(g_inbox);  // the inbox keeps the emptied list's storage
  }
  if (!g_taken.empty()) {
    g_pending.insert(g_pending.end(), g_taken.begin(), g_taken.end());
    g_taken.clear();
  }
  // mf2_nx (2026-12-16, runs p1, p3): whether the newest end is written is read once, before the walk, and the older
  // ones after it (a load barrier between): the GPU writes the reports in order (the pool is GPU-uncached since p3:
  // plume's Deko3DQueryPool), so with the newest written at that read every older one is too, and one still read as
  // not written then never will be. Read after each older one (as before), a report the GPU wrote between the two
  // reads could make the older query look lost: dropped, its result never came, and the game's wait for it ran its
  // 1,000,000 GetData calls (seconds without a frame).
  const bool newest_written = g_pending_head < g_pending.size() && Written(g_pending.back().end);
  LoadBarrier();
  while (g_pending_head < g_pending.size()) {
    const Pending &p = g_pending[g_pending_head];
    const auto it = g_latest.find(p.query);
    const bool latest = it != g_latest.end() && it->second == p.seq && p.end >= 0;
    const bool finished = latest && Finished(p);
    if (latest && !finished && !newest_written)
      break;
    ++g_pending_head;
    if (latest && !finished && g_lost.fetch_add(1, std::memory_order_relaxed) < 8)
      RGPU_WARN("[queries] {:08X}: its reports {} {} not written while a later one is (its work never reached the GPU): "
                "no result, a wait for it runs out",
                p.query, p.begin, p.end);
    if (!finished)
      continue;
    const uint64_t end = g_reports[uint32_t(p.end) * 2];
    const uint64_t begin = p.begin >= 0 ? g_reports[uint32_t(p.begin) * 2] : end;
    static std::atomic<int8_t> all_visible_once_{-1};  // mf2_nx (2026-12-20): rex/once.h, no guard
    const bool all_visible = rex::OnceFlag(all_visible_once_, [&] { return bool(REXCVAR_GET(mf2_diag_queries_all_visible)); });
    const uint32_t samples =
        all_visible ? 100000u : uint32_t(std::min<uint64_t>(end >= begin ? end - begin : 0, 0xFFFFFFFFu));
    for (u32 b = 0; b < p.count; b++) {
      if (u8 *block = GuestPtr<u8>(p.blocks[b])) {
        std::memset(block, 0, 0x40);
        if (b == 0)
          std::memcpy(block + 0x10, &samples, 4);  // little-endian, as GetData reads it
      }
    }
    if (Diag())
      RGPU_INFO("[queries] {:08X}: {} samples ({} blocks; reports {} {})", p.query, samples, p.count, p.begin, p.end);
  }
  if (g_pending_head == g_pending.size()) {
    g_pending.clear();
    g_pending_head = 0;
  } else if (g_pending_head >= 256 && g_pending_head * 2 >= g_pending.size()) {
    g_pending.erase(g_pending.begin(), g_pending.begin() + std::ptrdiff_t(g_pending_head));
    g_pending_head = 0;
  }
}

// Render thread, State().mutex held: a wait's flush. What is recorded so far goes to the GPU, and the render thread
// waits for it, when a query's report is among it (an earlier flush or the frame's submit may have sent it already).
void FlushForWaitLocked() {
  // mf2_nx (2026-12-16): the last report recorded not written yet (the GPU writes them in order: an earlier one not
  // written means this one is not either), instead of a walk of the pending list under the game threads' lock.
  const bool unwritten = g_recorded && !Written(int32_t((g_next + kReports - 1) % kReports));
  if (unwritten) {
    detail::SubmitAndWaitLocked(State());
    if (Diag())
      RGPU_INFO("[queries] a wait for a result: the recorded work sent to the GPU and waited for");
  }
  {
    std::lock_guard lock(g_flush_mutex);
    g_flush_queued.store(false, std::memory_order_release);
  }
  g_flush_done.notify_all();
}
}  // namespace

// D3DQuery_Issue(query, flags), the release module's copy.
MF2_RENUT_HOOK_RAW(sub_881627F8) {
  const ::mf2::renut_gpu::d3d_module::Scope module_scope(::mf2::renut_gpu::d3d_module::kRelease);
  const u32 query = ctx.r3.u32, flags = ctx.r4.u32;
  __imp__sub_881627F8(ctx, base);
  if (!On() || !query || Be32(query + 4) != kOcclusionQuery || !(flags & (kIssueBegin | kIssueEnd)))
    return;
  if (const u32 device = Be32(query))
    FlushDeferredVertices(device);  // the draws before it are queued first
  if (flags & kIssueBegin) {
    render_thread::Queue([query] {
      g_begin[query] = ReportLocked();  // the render thread's map
    });
  }
  if (flags & kIssueEnd) {
    // mf2_nx (2026-12-16): the blocks into a ring record (the closure holds its address: no allocation).
    EndRecord *r = &g_ends[g_end_next.fetch_add(1, std::memory_order_relaxed) % kEndRecords];
    r->query = query;
    r->count = 0;
    const u32 tiles = Be32(query + 0x94);
    for (u32 i = 0; i < tiles && i < kMaxBlocks; i++)
      if (const u32 phys = Be32(query + 0x1C + i * 4))
        r->blocks[r->count++] = BlockVa(phys);
    {
      // The 360 GPU's MEM_WRITE before the counts: GetData answers S_FALSE until the result is written. An older
      // end of the same query still on its way is dropped (its sequence is no longer the query's latest).
      std::lock_guard lock(g_game_mutex);
      r->seq = ++g_seq;
      g_latest[query] = r->seq;
      for (u32 i = 0; i < r->count; i++)
        if (auto *w = GuestPtr<be_u32>(r->blocks[i])) {
          w[4] = kSentinel;
          w[5] = kSentinel;
        }
    }
    render_thread::Queue([r] {
      const int32_t index = ReportLocked();
      int32_t begin = -1;
      if (auto it = g_begin.find(r->query); it != g_begin.end()) {
        begin = it->second;
        it->second = -1;
      }
      if (index < 0)  // (no report: no query pool)
        return;
      Pending p;
      p.query = r->query;
      p.seq = r->seq;
      p.count = r->count;
      p.begin = begin;
      p.end = index;
      std::memcpy(p.blocks, r->blocks, sizeof(p.blocks));
      std::lock_guard lock(g_inbox_mutex);
      g_inbox.push_back(p);
    });
  }
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true))
    RGPU_INFO("[queries] the game's first occlusion query: counted by the host GPU (samples passed)");
}

// D3DQuery_GetData(query, data, size, flags), the release module's copy.
MF2_RENUT_HOOK_RAW(sub_8818AA50) {
  const ::mf2::renut_gpu::d3d_module::Scope module_scope(::mf2::renut_gpu::d3d_module::kRelease);
  const u32 query = ctx.r3.u32, data = ctx.r4.u32, size = ctx.r5.u32, flags = ctx.r6.u32;
  const bool on = On() && query && Be32(query + 4) == kOcclusionQuery;
  if (on)
    Resolve();
  __imp__sub_8818AA50(ctx, base);
  const bool ready = ctx.r3.u32 == 0;
  // The game waits for this result: the render thread sends its recorded work to the GPU (once until that is done).
  // mf2_nx (2026-12-14): and this thread sleeps until it has (100 ms at most), then asks again. The game's wait loop
  // (sub_8818A928) called GetData without pause meanwhile: 16 % of a core of the game's render thread in the first
  // profile (sub_8818AA50 its hottest function).
  if (on && !ready && (flags & kGetDataFlush)) {
    if (!g_flush_queued.exchange(true, std::memory_order_acq_rel))
      render_thread::Queue([] { FlushForWaitLocked(); });
    {
      std::unique_lock lock(g_flush_mutex);
      g_flush_done.wait_for(lock, std::chrono::milliseconds(100),
                            [] { return !g_flush_queued.load(std::memory_order_acquire); });
    }
    Resolve();
    ctx.r3.u64 = query;
    ctx.r4.u64 = data;
    ctx.r5.u64 = size;
    ctx.r6.u64 = flags;
    __imp__sub_8818AA50(ctx, base);
  }
  const bool answered = ctx.r3.u32 == 0;
  if (on && Diag())
    RGPU_INFO("[queries] GetData {:08X}{}: {} ({:08X}), {} samples", query, (flags & kGetDataFlush) ? " (flush)" : "",
              answered ? "S_OK" : "not ready", ctx.r3.u32, answered && data && size >= 4 ? Be32(data) : 0u);
}
