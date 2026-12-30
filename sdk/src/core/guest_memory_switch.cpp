/* See guest_memory_switch.h for the design and the reason behind each decision. */

#if defined(__SWITCH__)

#include "guest_memory_switch.h"

#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <switch.h>

#include <algorithm>
#include <iterator>
#include <memory>  // mf2 (2026-12-12): the TLB test's heap line
#include <map>
#include <set>
#include <atomic>
#include <mutex>
#include <vector>

namespace {

constexpr size_t kPageSize  = 0x1000;
/*
 * Large chunks are requested 2 MB aligned, so the kernel can use block descriptors instead of a
 * page table.
 */
constexpr size_t kBlockSize = 0x200000;

/*
 * mf2 (2026-12-12, from renut_nx_ultimate_base: kameo-nx 2026-11-05, found by the Torchlight port):
 * mf2_window_blocks, see RexGmInit.
 */
bool g_window_blocks = true;

constexpr size_t AlignDown(size_t v, size_t a) { return v & ~(a - 1); }
constexpr size_t AlignUp(size_t v, size_t a) { return (v + a - 1) & ~(a - 1); }

/* A committed chunk: heap backing, its code alias (the shadow), and the span of the mapping it covers. */
struct Chunk {
    size_t offset;      /* offset in the mapping */
    size_t length;
    void*  backing;     /* from the heap. Inaccessible after mapping it as code */
    void*  shadow;      /* the codeAlias: always RW, a back door */
};

/* A view: a span of the window that mirrors the mapping from `offset`. */
struct View {
    uint8_t* base;
    size_t   offset;
    size_t   length;
};

/* A span already mapped in this operation, so it can be undone if another fails. */
struct Span {
    size_t   win_off;
    uint8_t* src;
    size_t   len;
};

/*
 * The window size, without the lock
 *
 * InGuestWindow() is called on every fault (tens of thousands per second in a race) and only needs
 * to know whether the address falls inside the window. Reading it from State meant taking the global
 * lock, the same one the mappings use, and in the profile the thread that faulted most spent 22.8%
 * of its time in svcArbitrateLock because of this.
 *
 * base and size are set once in RexGmInit and only change again in RexGmShutdown, so an atomic copy
 * is enough and cannot get out of sync.
 */
std::atomic<size_t> g_size_fast{0};

/*
 * The base goes in its own atomic and is published after the size. That way, if a thread sees the
 * base, the size is already set: the other way round (as it used to be) the window could be seen
 * half-initialized, with a valid base and size 0, and then InGuestWindow said no and a legitimate
 * guest fault ended in a fatal stop.
 */
std::atomic<uint8_t*> g_base_fast{nullptr};

struct State {
    /*
     * Exclusive lock, and it cannot be replaced by a reader/writer one.
     *
     * shared_mutex was tried and it hung the game. The idea was sound on paper: the three calls of
     * the fault path only read, so they could run concurrently. But the performance profiler suspends
     * threads to sample them (svcSetThreadActivity in switch_perf.cpp) and then takes this same lock
     * to read the memory counters.
     *
     * With shared_mutex that is fatal: libstdc++ gives writers preference, so if a thread holding the
     * shared lock is suspended, the first writer to arrive queues up, and all following readers queue
     * behind it. The whole process stops. It hung exactly like that in a test: all 17 threads idle and
     * the profiler unable to write a single report.
     *
     * What did pay off from that attempt is in exception_handler_switch.cpp: asking once per fault
     * instead of five times. That reduces lock traffic without changing how it blocks.
     */
    std::mutex mutex;
    uint8_t* base = nullptr;
    size_t   size = 0;
    VirtmemReservation* reservation = nullptr;

    std::vector<View> views;
    /* chunks sorted by offset: allows finding the one that covers an offset */
    std::map<size_t, Chunk> chunks;
    /*
     * Logical permissions per page of the window, keyed by offset from base.
     * Only pages that are not REX_GM_WRITE are stored; REX_GM_WRITE is the common
     * case, so the table stays small. A page with an entry here is unmapped from
     * the window, whether it is committed or not.
     */
    std::map<size_t, RexGmAccess> protection;
    /*
     * Which (view index, chunk offset) pairs are mapped. A chunk is not mapped into
     * all five views when it is committed: it enters each view the first time it is
     * accessed there. The real ceiling on Horizon is the process limit on mappable
     * memory, and mapping too much exhausts it.
     */
    std::set<std::pair<size_t, size_t>> view_mapped;

    size_t   committed = 0;
    size_t   mapped = 0;
    uint32_t last_result = 0;

    /*
     * mf2 (2026-10-30): the shadows' reservation (guest_memory_switch.h, RexGmContiguousShadow): a chunk at
     * mapping offset O has its shadow at shadow_base + O. NULL when the reservation could not be made (the shadows
     * then go where virtmemFindCodeMemory finds room, as before).
     */
    uint8_t* shadow_base = nullptr;
    VirtmemReservation* shadow_reservation = nullptr;
    /* mf2 (2026-10-30): the pinned spans of the mapping (RexGmPin): offset -> length. Few, so a map. */
    std::map<size_t, size_t> pinned;
    /*
     * mf2 (2026-10-30): window offsets of pages whose protection changed while pinned, as the kernel refuses the
     * mapping and unmapping then: pin_protected, pages recorded as protected but still mapped; pin_unmapped, pages
     * given full access (their record erased) but still unmapped, whose accesses the exception handler emulates
     * meanwhile (RexGmIsPinned). RexGmPin applies both when the span is unpinned.
     */
    std::set<size_t> pin_protected, pin_unmapped;
    /*
     * mf2_nx (2026-12-18): (view index, chunk offset) pairs whose mapping the kernel refused (the premap of
     * guest_gpu_memory, or RexGmFaultIn). Their accesses are emulated through the shadow (the exception handler's
     * (2c)) and the mapping is not asked for again. Before, a refused view was asked for at every access, the handler
     * retried the access, and it faulted forever (run c2e: Renut's render thread 100 % of core 0 on one texture read).
     */
    std::set<std::pair<size_t, size_t>> view_refused;
    /* mf2_nx (2026-12-18): the last svcMapProcessMemory the kernel refused (MapWindowRange): to, from, bytes. */
    uint64_t refused_dst = 0, refused_src = 0, refused_len = 0;
};

State& S() {
    static State s;
    return s;
}

// mf2 (2026-10-17): hbloader passes the process handle; an emulator (Ryujinx) runs NROs without a loader, so
// there is none, and the current-process pseudo-handle stands in for it.
Handle Proc() {
  const Handle h = envGetOwnProcessHandle();
  return h != INVALID_HANDLE ? h : CUR_PROCESS_HANDLE;
}

/*
 * mf2 (2026-10-17): without a loader (the same test) the views are mapped when a chunk is committed, not on the
 * first access: an emulator (Ryujinx) does not deliver data aborts to the homebrew's exception handler, so the fault
 * that RexGmFaultIn answers on a console ends the process there. A console always has the loader's handle and keeps
 * the lazy views (the process limit on mappable memory, see RexGmCommit).
 */
bool EagerViews() {
  static const bool eager = envGetOwnProcessHandle() == INVALID_HANDLE;
  return eager;
}

bool Intersect(size_t a, size_t al, size_t b, size_t bl, size_t* lo, size_t* hi) {
    const size_t l = a > b ? a : b;
    const size_t ea = a + al, eb = b + bl;
    const size_t h = ea < eb ? ea : eb;
    if (l >= h) return false;
    *lo = l;
    *hi = h;
    return true;
}

/* Finds the chunk that contains an offset of the mapping. */
Chunk* ChunkAt(State& s, size_t offset) {
    auto it = s.chunks.upper_bound(offset);
    if (it == s.chunks.begin()) return nullptr;
    --it;
    Chunk& c = it->second;
    return (offset >= c.offset && offset < c.offset + c.length) ? &c : nullptr;
}

/* The view that contains a window address. */
const View* ViewFor(State& s, uint64_t addr) {
    for (const View& v : s.views) {
        const uint64_t lo = reinterpret_cast<uint64_t>(v.base);
        if (addr >= lo && addr < lo + v.length) return &v;
    }
    return nullptr;
}

RexGmAccess AccessOf(State& s, size_t page_off) {
    auto it = s.protection.find(page_off);
    return it == s.protection.end() ? REX_GM_WRITE : it->second;
}

/* mf2 (2026-10-30): whether mapping offset `off` lies in a pinned span (RexGmPin). */
bool PinnedOffset(State& s, size_t off) {
    if (s.pinned.empty()) return false;
    auto it = s.pinned.upper_bound(off);
    if (it == s.pinned.begin()) return false;
    --it;
    return off >= it->first && off < it->first + it->second;
}

/* mf2 (2026-10-30): whether any byte of a chunk is pinned (a pinned span covers whole chunks in practice). */
bool PinnedChunk(State& s, const Chunk& c) {
    if (s.pinned.empty()) return false;
    for (const auto& [off, len] : s.pinned) {
        size_t lo, hi;
        if (Intersect(c.offset, c.length, off, len, &lo, &hi)) return true;
    }
    return false;
}

/* Is there committed backing behind this window address? */
bool IsCommittedWindowAddress(State& s, uint64_t addr) {
    const View* v = ViewFor(s, addr);
    if (!v) return false;
    const size_t off = v->offset + static_cast<size_t>(addr - reinterpret_cast<uint64_t>(v->base));
    return ChunkAt(s, off) != nullptr;
}

/*
 * Unmaps [win_off, win_off+len) from the window, skipping pages with logical
 * protection, which are already unmapped. `src` is the shadow address that
 * corresponds to win_off.
 *
 * Walk: `it` always points to the first protected page >= cur. Keys are
 * page-aligned and increasing, so skipping a protected page and advancing the
 * iterator keeps that invariant, and the loop always makes progress.
 */
/*
 * Read-only page: try it, and if it is refused, go back to unmapping
 *
 * Why. Watching writes by unmapping the page has an expensive side effect: the
 * guest cannot read from it either, and every read is an exception. Measured in
 * a race: 108,000 emulated reads per second at about 9 us each, which is
 * practically the whole core of the main thread.
 *
 * With the page read-only, watching works the same (the write faults and the
 * handler services it) but reads are free.
 *
 * Why it is not a given. svcSetProcessMemoryPermission only accepts memory whose
 * state allows permission changes. The shadow is mapped with
 * svcMapProcessCodeMemory, which does allow it (it is already used there, with
 * Perm_Rw). The views are mapped with svcMapProcessMemory, and whether Horizon
 * allows it there too is not documented anywhere.
 *
 * So it is tried once. The first page that needs watching is tried with
 * permissions; if the kernel refuses, that is recorded and from then on pages
 * are unmapped as before. Nothing is left half done: if the call fails, it has
 * not changed anything.
 */
enum class ReadOnly { kNoTry, kSi, kNo };
ReadOnly g_read_only = ReadOnly::kNoTry;

/* Returns true if the page was protected through permissions. */
bool ProtectWithPermissions(uint8_t* page, bool read_only) {
    if (g_read_only == ReadOnly::kNo) return false;

    const Result rc = svcSetProcessMemoryPermission(
        Proc(), reinterpret_cast<u64>(page), kPageSize, read_only ? Perm_R : Perm_Rw);
    if (R_FAILED(rc)) {
        if (g_read_only == ReadOnly::kNoTry) {
            g_read_only = ReadOnly::kNo;  // do not try again
        }
        return false;
    }
    g_read_only = ReadOnly::kSi;
    return true;
}
void UnmapWindowRange(State& s, size_t win_off, uint8_t* src, size_t len) {
    if (g_read_only == ReadOnly::kSi) {
        /* No holes here: everything was mapped, watched or not. */
        if (R_SUCCEEDED(svcUnmapProcessMemory(s.base + win_off, Proc(),
                                              reinterpret_cast<u64>(src), len))) {
            s.mapped -= len;
        }
        return;
    }
    const size_t end = win_off + len;
    size_t cur = win_off;
    auto it = s.protection.lower_bound(cur);
    while (cur < end) {
        if (it != s.protection.end() && it->first == cur) {
            cur += kPageSize;
            ++it;
            continue;
        }
        const size_t stop = (it != s.protection.end() && it->first < end) ? it->first : end;
        if (R_SUCCEEDED(svcUnmapProcessMemory(s.base + cur, Proc(),
                                              reinterpret_cast<u64>(src + (cur - win_off)),
                                              stop - cur))) {
            s.mapped -= stop - cur;
        }
        cur = stop;
    }
}

/*
 * When watched pages are read-only instead of unmapped, the whole range is mapped
 * at once and the watched pages then get their permission lowered. Simpler and
 * faster than skipping them.
 */
bool MapWindowRangeReadOnly(State& s, size_t win_off, uint8_t* src, size_t len) {
    const Result rc =
        svcMapProcessMemory(s.base + win_off, Proc(), reinterpret_cast<u64>(src), len);
    if (R_FAILED(rc)) {
        s.last_result = rc;
        s.refused_dst = reinterpret_cast<u64>(s.base + win_off);  /* mf2_nx (2026-12-18) */
        s.refused_src = reinterpret_cast<u64>(src);
        s.refused_len = len;
        return false;
    }
    s.mapped += len;
    for (auto it = s.protection.lower_bound(win_off);
         it != s.protection.end() && it->first < win_off + len; ++it) {
        ProtectWithPermissions(s.base + it->first, true);
    }
    return true;
}

/*
 * Maps [win_off, win_off+len) honoring the logical protection. If a call fails,
 * it undoes what this call had mapped and returns false: it never leaves a range
 * half mapped.
 */
bool MapWindowRange(State& s, size_t win_off, uint8_t* src, size_t len) {
    if (g_read_only == ReadOnly::kSi) {
        return MapWindowRangeReadOnly(s, win_off, src, len);
    }
    const size_t end = win_off + len;
    size_t cur = win_off;
    auto it = s.protection.lower_bound(cur);
    while (cur < end) {
        if (it != s.protection.end() && it->first == cur) {
            cur += kPageSize;
            ++it;
            continue;
        }
        const size_t stop = (it != s.protection.end() && it->first < end) ? it->first : end;
        const Result rc = svcMapProcessMemory(s.base + cur, Proc(),
                                              reinterpret_cast<u64>(src + (cur - win_off)),
                                              stop - cur);
        if (R_FAILED(rc)) {
            s.last_result = rc;
            s.refused_dst = reinterpret_cast<u64>(s.base + cur);  /* mf2_nx (2026-12-18) */
            s.refused_src = reinterpret_cast<u64>(src + (cur - win_off));
            s.refused_len = stop - cur;
            /*
             * The unmap walks the same way as this loop, so it removes exactly what was
             * mapped, no more and no less.
             */
            UnmapWindowRange(s, win_off, src, cur - win_off);
            return false;
        }
        s.mapped += stop - cur;
        cur = stop;
    }
    return true;
}

/*
 * Maps the range [offset, offset+length) of a chunk into every view that covers
 * it. This is where the 360 mirrors come from.
 *
 * All or nothing: if it fails in one view, it undoes the previous ones. The
 * alternative (leaving a view unmapped and carrying on) would make every access
 * to it be emulated one by one by the exception handler: it would work, but at a
 * fraction of the speed and without any warning. That is exactly the bug the
 * first version had.
 */
bool ViewIndexFor(State& s, uint64_t addr, size_t* out) {
    for (size_t i = 0; i < s.views.size(); i++) {
        const uint64_t lo = reinterpret_cast<uint64_t>(s.views[i].base);
        if (addr >= lo && addr < lo + s.views[i].length) { *out = i; return true; }
    }
    return false;
}

/* Maps a chunk into one view: the view of the faulting access. */
bool MapChunkIntoView(State& s, size_t view_index, const Chunk& c) {
    const View& v = s.views[view_index];
    size_t lo, hi;
    if (!Intersect(c.offset, c.length, v.offset, v.length, &lo, &hi)) return false;
    const size_t win_off = static_cast<size_t>(v.base - s.base) + (lo - v.offset);
    uint8_t* src = static_cast<uint8_t*>(c.shadow) + (lo - c.offset);
    if (!MapWindowRange(s, win_off, src, hi - lo)) return false;
    s.view_mapped.insert({view_index, c.offset});
    return true;
}

void UnmapChunkFromViews(State& s, const Chunk& c) {
    for (size_t i = 0; i < s.views.size(); i++) {
        auto it = s.view_mapped.find({i, c.offset});
        if (it == s.view_mapped.end()) continue;  /* never entered this view */
        const View& v = s.views[i];
        size_t lo, hi;
        if (!Intersect(c.offset, c.length, v.offset, v.length, &lo, &hi)) continue;
        const size_t win_off = static_cast<size_t>(v.base - s.base) + (lo - v.offset);
        uint8_t* src = static_cast<uint8_t*>(c.shadow) + (lo - c.offset);
        UnmapWindowRange(s, win_off, src, hi - lo);
        s.view_mapped.erase(it);
    }
}

/*
 * mf2_nx (2026-12-13): RexGmSetBackingPool. Mafia II's start-up asked for a 125 MB block when newlib's heap had 266 MB
 * free in pieces and the app's common pool (thread_alloc.h) 27 of its 30 pieces of 64 MB idle; with the pool only as
 * newlib's stand-in the game went on, then could not make a thread (no 2 MB block left in newlib: 251 MB free in 870
 * pieces, 18 of the pool's pieces idle) and its loading never ended. The game's memory is now backed by the pool first.
 */
std::atomic<void* (*)(size_t)> g_pool_alloc{nullptr};
std::atomic<bool (*)(void*)> g_pool_release{nullptr};
std::atomic<size_t> g_pool_max{0};
std::atomic<size_t> g_pool_bytes{0};

void FreeBacking(void* p) {
    bool (*release)(void*) = g_pool_release.load(std::memory_order_acquire);
    if (!release || !release(p)) free(p);
}

/* mf2_nx (2026-12-14): RexGmSetNoteSink, where RexGmCommit's notes go (memory_switch.cpp: the log). */
std::atomic<void (*)(const char*)> g_note_sink{nullptr};
void Note(const char* line) {
    if (void (*sink)(const char*) = g_note_sink.load(std::memory_order_acquire)) sink(line);
}

/* mf2_nx (2026-12-14): whether [addr, addr + size) is all unmapped; if not, the first block that is not in *busy. */
bool RangeFree(u64 addr, u64 size, MemoryInfo* busy) {
    u64 at = addr;
    while (at < addr + size) {
        MemoryInfo info = {};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, at)) || info.type != MemType_Unmapped || info.size == 0) {
            *busy = info;
            return false;
        }
        at = info.addr + info.size;
    }
    return true;
}

/*
 * mf2_nx (2026-12-18): the kernel's blocks over [addr, addr + size), at most four: "0xADDR+0xSIZE type T attribute A
 * permission P", for a refused mapping's note.
 */
void DescribeBlocks(u64 addr, u64 size, char* out, size_t n) {
    size_t used = 0;
    out[0] = 0;
    u64 at = addr;
    for (int i = 0; i < 4 && at < addr + size && used < n; i++) {
        MemoryInfo info = {};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&info, &page, at)) || info.size == 0) {
            snprintf(out + used, n - used, "%s(query failed at 0x%llX)", i ? ", " : "", (unsigned long long)at);
            return;
        }
        const int w = snprintf(out + used, n - used, "%s0x%llX+0x%llX type 0x%X attribute 0x%X permission 0x%X",
                               i ? ", " : "", (unsigned long long)info.addr, (unsigned long long)info.size,
                               unsigned(info.type), unsigned(info.attr), unsigned(info.perm));
        if (w < 0) return;
        used += size_t(w);
        at = info.addr + info.size;
    }
    if (at < addr + size && used < n) snprintf(out + used, n - used, ", ...");
}

/*
 * mf2_nx (2026-12-18): a note of the kernel's refusal to map a chunk into a view (the last one MapWindowRange met):
 * the chunk, the view, the call, and the kernel's blocks at both ends of it (the source is the chunk's shadow, the
 * destination the window).
 */
void NoteRefused(State& s, const char* what, size_t view_index, const Chunk& c) {
    char src[400], dst[400], line[1100];
    DescribeBlocks(s.refused_src, s.refused_len, src, sizeof(src));
    DescribeBlocks(s.refused_dst, s.refused_len, dst, sizeof(dst));
    snprintf(line, sizeof(line),
             "[gm] %s: the chunk at offset 0x%zX (0x%zX bytes) into view %zu (offset 0x%zX): svcMapProcessMemory(0x%llX, "
             "0x%llX, 0x%llX) refused (0x%X); %zu MB mapped, %zu MB committed. The source (the chunk's shadow): %s. The "
             "destination (the window): %s",
             what, c.offset, c.length, view_index, s.views[view_index].offset, (unsigned long long)s.refused_dst,
             (unsigned long long)s.refused_src, (unsigned long long)s.refused_len, unsigned(s.last_result),
             s.mapped >> 20, s.committed >> 20, src, dst);
    Note(line);
}

void ReleaseChunk(const Chunk& c) {
    svcUnmapProcessCodeMemory(Proc(), reinterpret_cast<u64>(c.shadow),
                              reinterpret_cast<u64>(c.backing), c.length);
    FreeBacking(c.backing);
}

/*
 * mf2_nx (2026-12-28, from fnxf_xiii_lr): the kernel places the pages with the threads' local regions (eight threads a page) itself, at
 * random in a region of 64 GB that nothing tells the address of. It knows no reservation: with the window in that region, a thread made
 * later could get its page in the middle of the window, for good. What was to be mapped there was refused then (0xD401). This thread's own
 * page is in that region too, so a place 64 GB away from it is out of it.
 */
bool AwayFromThreadPages(uint64_t at, uint64_t size) {
    constexpr uint64_t kRegion = 0x1000000000ull;
    const uint64_t own = reinterpret_cast<uint64_t>(armGetTls());
    return at >= own + kRegion || at + size + kRegion <= own;
}

}  // namespace

extern "C" {

uint8_t* RexGmInit(size_t size) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.base) return s.base;

    /*
     * mf2 (2026-12-12, from renut_nx_ultimate_base: kameo-nx 2026-11-05, found by the Torchlight port): the
     * second argument of virtmemFindAslr is a guard, not an alignment. So the window was never on a 2 MB boundary, its
     * 2 MB chunks never lined up with their physical addresses, and the kernel used 4 KB pages for all of the game's
     * memory (LR: 646 MB in 31 chunks; the window at 0x1B385AC000 in the log of 2026-12-12). 2 MB more is asked for and
     * the base rounded up. The view at 0xE0000000 maps 0x1000 further on (xmemory.cpp), so it can never line up and
     * stays on 4 KB pages. mf2_window_blocks = false: the window where it is found, as before.
     */
    virtmemLock();
    {
        const size_t extra = g_window_blocks ? kBlockSize : 0;
        uintptr_t found = 0;
        for (int i = 0; i < 400 && !(found && AwayFromThreadPages(found, size + extra)); i++)
            found = reinterpret_cast<uintptr_t>(virtmemFindAslr(size + extra, kBlockSize));
        if (found) s.base = reinterpret_cast<uint8_t*>(g_window_blocks ? AlignUp(found, kBlockSize) : found);
    }
    if (s.base) s.reservation = virtmemAddReservation(s.base, size);
    virtmemUnlock();

    if (!s.base || !s.reservation) {
        s.base = nullptr;
        return nullptr;
    }
    s.size = size;
    /*
     * mf2 (2026-10-30): room for every chunk's shadow at a fixed place (guest_memory_switch.h,
     * RexGmContiguousShadow): as much code-region space as the window itself, reserved only (nothing mapped until a
     * chunk is committed). The 39-bit address space has it; without it the shadows are placed as before.
     */
    virtmemLock();
    for (int i = 0; i < 400 && !(s.shadow_base && AwayFromThreadPages(reinterpret_cast<uint64_t>(s.shadow_base), size)); i++)
        s.shadow_base = static_cast<uint8_t*>(virtmemFindCodeMemory(size, kBlockSize));
    if (s.shadow_base) s.shadow_reservation = virtmemAddReservation(s.shadow_base, size);
    virtmemUnlock();
    if (!s.shadow_reservation) s.shadow_base = nullptr;
    g_size_fast.store(size, std::memory_order_release);
    g_base_fast.store(s.base, std::memory_order_release);
    return s.base;
}

void RexGmShutdown(void) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);

    for (auto& kv : s.chunks) {
        UnmapChunkFromViews(s, kv.second);
        ReleaseChunk(kv.second);
    }
    s.chunks.clear();
    s.views.clear();
    s.protection.clear();
    s.committed = 0;
    s.mapped = 0;

    if (s.reservation) {
        virtmemLock();
        virtmemRemoveReservation(s.reservation);
        virtmemUnlock();
        s.reservation = nullptr;
    }
    if (s.shadow_reservation) {  /* mf2 (2026-10-30) */
        virtmemLock();
        virtmemRemoveReservation(s.shadow_reservation);
        virtmemUnlock();
        s.shadow_reservation = nullptr;
    }
    s.shadow_base = nullptr;
    s.pinned.clear();
    s.pin_protected.clear();
    s.pin_unmapped.clear();
    s.base = nullptr;
    s.size = 0;
    /*
     * Reverse order from startup: the base is cleared first, so nobody gets in with
     * a size that is no longer valid.
     */
    g_base_fast.store(nullptr, std::memory_order_release);
    g_size_fast.store(0, std::memory_order_release);
}

uint8_t* RexGmBase(void) { return g_base_fast.load(std::memory_order_acquire); }

size_t RexGmSize(void) { return g_size_fast.load(std::memory_order_acquire); }

bool RexGmWindowToOffset(uint64_t window_address, size_t* offset_out) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return false;
    const View* v = ViewFor(s, window_address);
    if (!v) return false;
    if (offset_out) {
        *offset_out =
            v->offset + static_cast<size_t>(window_address - reinterpret_cast<uint64_t>(v->base));
    }
    return true;
}

size_t RexGmCommittedBytes(void) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.committed;
}

void RexGmSetBackingPool(void* (*alloc)(size_t size), bool (*release)(void* p), size_t max_size) {
    size_t max = kBlockSize;  /* a power of two, 2 MB at least */
    while (max * 2 <= max_size) max *= 2;
    g_pool_max.store(max_size >= kBlockSize ? max : 0, std::memory_order_relaxed);
    g_pool_release.store(release, std::memory_order_release);
    g_pool_alloc.store(alloc, std::memory_order_release);
}

void RexGmSetNoteSink(void (*sink)(const char* line)) {  /* mf2_nx (2026-12-14) */
    g_note_sink.store(sink, std::memory_order_release);
}

size_t RexGmPoolBytes(void) {
    return g_pool_bytes.load(std::memory_order_relaxed);
}

size_t RexGmChunkCount(void) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.chunks.size();
}

size_t RexGmMappedBytes(void) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.mapped;
}

int RexGmProtectionMode(void) {
    switch (g_read_only) {
        case ReadOnly::kSi: return 1;
        case ReadOnly::kNo: return 2;
        default: return 0;
    }
}

uint32_t RexGmLastResult(void) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    return s.last_result;
}

bool RexGmAddView(uint8_t* base, size_t offset, size_t length) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return false;
    if (base < s.base || static_cast<size_t>(base - s.base) + length > s.size)
        return false;  /* outside the reserved window */

    const View v{base, offset, length};

    /*
     * Nothing is mapped here: what is already committed enters this view the first
     * time it is touched.
     */
    s.views.push_back(v);
    if (EagerViews()) {
        /* mf2: no faults to map it later (EagerViews): every committed chunk this view covers, now. */
        const size_t vi = s.views.size() - 1;
        for (const auto& [off, c] : s.chunks) {
            size_t lo, hi;
            if (Intersect(c.offset, c.length, v.offset, v.length, &lo, &hi))
                MapChunkIntoView(s, vi, c);
        }
    }
    return true;
}

bool RexGmCommit(size_t offset, size_t length, RexGmAccess access) {
    /*
     * Memory is always committed accessible. Restricting permissions is the job of
     * RexGmProtect, which works on window addresses and not on mapping offsets (and
     * it has to, because the same offset can be mirrored in several windows with
     * different permissions: the 360 does exactly that).
     *
     * `access` stays in the signature because the natural caller is
     * AllocFixed(kCommit, access), and removing it would invite forgetting to apply
     * it. Pages that already had logical protection keep it.
     */
    (void)access;
    if (length == 0) return true;

    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return false;

    /*
     * Committed in whole kBlockSize granules, not just the requested pages. Guest
     * heaps with 64 KB pages grow one page at a time, and a chunk per request (each
     * a code alias plus one mapping per view that touches it) exhausts the kernel's
     * memory blocks long before the mapping limit: measured, 0xCE01 (2001-0103) on a
     * 64 KB commit with only 329 MB of backing. The extra pages are backing only;
     * guest-level commit state is still kept by the heaps in xmemory.cpp.
     */
    const size_t begin = AlignDown(offset, kBlockSize);
    const size_t end   = std::min(AlignUp(offset + length, kBlockSize), s.size);

    size_t cur = begin;
    while (cur < end) {
        if (Chunk* existing = ChunkAt(s, cur)) {
            cur = existing->offset + existing->length;
            continue;
        }

        /* Where the gap ends: the next chunk, or the end. */
        size_t gap_end = end;
        auto sig = s.chunks.upper_bound(cur);
        if (sig != s.chunks.end() && sig->second.offset < gap_end)
            gap_end = sig->second.offset;

        size_t sz = gap_end - cur;
        size_t align = (sz >= kBlockSize && (cur & (kBlockSize - 1)) == 0)
                           ? kBlockSize : kPageSize;

        /*
         * mf2_nx (2026-12-13): RexGmSetBackingPool. The pool first: the gap's largest power of two (2 MB at
         * least, a pool block's size at most, so no block is part empty), the rest of the gap on the next turns.
         * Then newlib: the whole gap, or else a piece of it of the pool's block size at most.
         */
        void* backing = nullptr;
        bool from_pool = false;  /* mf2_nx (2026-12-14) */
        void* (*pool_alloc)(size_t) = g_pool_alloc.load(std::memory_order_acquire);
        const size_t pool_max = g_pool_max.load(std::memory_order_relaxed);
        if (pool_alloc && pool_max) {
            size_t piece = pool_max;
            while (piece > sz) piece >>= 1;
            if (piece >= kBlockSize) {
                backing = pool_alloc(piece);
                if (backing && (reinterpret_cast<uintptr_t>(backing) & (kPageSize - 1))) {
                    FreeBacking(backing);
                    backing = nullptr;
                }
                if (backing) {
                    sz = piece;
                    align = (cur & (kBlockSize - 1)) == 0 ? kBlockSize : kPageSize;
                    g_pool_bytes.fetch_add(sz, std::memory_order_relaxed);
                    from_pool = true;
                }
            }
        }
        if (!backing) backing = memalign(align, sz);
        if (!backing && pool_max && sz > pool_max) {
            sz = pool_max;
            align = (cur & (kBlockSize - 1)) == 0 ? kBlockSize : kPageSize;
            backing = memalign(align, sz);
        }
        if (!backing) {
            s.last_result = REX_GM_ERR_NOMEM;
            return false;
        }
        memset(backing, 0, sz);

        /*
         * mf2 (2026-10-30): the shadow at its fixed place in the shadows' reservation when there is one
         * (RexGmContiguousShadow); the chunk's offset decides it, so the lock is not needed for the choice.
         */
        void* shadow = nullptr;
        Result rc = 0;
        if (s.shadow_base) {
            shadow = s.shadow_base + cur;
            rc = svcMapProcessCodeMemory(Proc(), reinterpret_cast<u64>(shadow), reinterpret_cast<u64>(backing), sz);
            /*
             * mf2_nx (2026-12-14): the kernel refused it (Mafia II's run of 2026-12-13: 0xD401, InvalidCurrentMemory,
             * at physical 0x13800000 every time in that run: Renut's commit of physical memory at the start, then the
             * game's 215 MB physical arena, which went unbacked and was written at its offset: the crash). That result
             * is the kernel's for a destination that is not free or a source that is not plain heap memory. The
             * shadows' reservation is libnx's bookkeeping only: the kernel places pages of its own where it finds free
             * space (a thread's TLS page is one), reservation or not. So the place is looked at: not free, the shadow
             * goes where virtmem finds room (that chunk then outside the one range: RexGmContiguousShadow refuses a
             * range with it); free, the backing is the one refused: a pool block is given back and newlib's taken. A
             * note in the log either way (what is there, or the backing's state).
             */
            if (R_FAILED(rc)) {
                MemoryInfo busy = {}, src = {};
                u32 page = 0;
                const bool place_free = RangeFree(reinterpret_cast<u64>(shadow), sz, &busy);
                svcQueryMemory(&src, &page, reinterpret_cast<u64>(backing));
                char line[480];
                if (!place_free) {
                    virtmemLock();
                    void* other = virtmemFindCodeMemory(sz, align);
                    const Result rc2 = other ? svcMapProcessCodeMemory(Proc(), reinterpret_cast<u64>(other),
                                                                       reinterpret_cast<u64>(backing), sz)
                                             : Result(REX_GM_ERR_NOCODEVA);
                    virtmemUnlock();
                    snprintf(line, sizeof(line),
                             "[gm] the shadow's place of offset 0x%zX (0x%zX bytes) at 0x%llX is not free (0x%X): a "
                             "block of type 0x%X, attribute 0x%X, permission 0x%X at 0x%llX (0x%llX bytes) is there; "
                             "%s 0x%llX (0x%X)",
                             cur, sz, (unsigned long long)reinterpret_cast<u64>(shadow), unsigned(rc),
                             unsigned(busy.type), unsigned(busy.attr), unsigned(busy.perm),
                             (unsigned long long)busy.addr, (unsigned long long)busy.size,
                             R_SUCCEEDED(rc2) ? "the shadow placed at" : "no other place either: tried",
                             (unsigned long long)reinterpret_cast<u64>(other), unsigned(rc2));
                    if (R_SUCCEEDED(rc2)) {
                        shadow = other;
                        rc = 0;
                    }
                } else {
                    snprintf(line, sizeof(line),
                             "[gm] the backing of offset 0x%zX (0x%zX bytes, %s, at 0x%llX: type 0x%X, attribute 0x%X, "
                             "permission 0x%X) refused for its shadow (0x%X)%s",
                             cur, sz, from_pool ? "a pool block" : "newlib's",
                             (unsigned long long)reinterpret_cast<u64>(backing), unsigned(src.type),
                             unsigned(src.attr), unsigned(src.perm), unsigned(rc),
                             from_pool ? ": newlib's instead" : "");
                    if (from_pool) {
                        FreeBacking(backing);
                        g_pool_bytes.fetch_sub(sz, std::memory_order_relaxed);
                        from_pool = false;
                        backing = memalign(align, sz);
                        if (!backing) {
                            Note(line);
                            s.last_result = REX_GM_ERR_NOMEM;
                            return false;
                        }
                        memset(backing, 0, sz);
                        rc = svcMapProcessCodeMemory(Proc(), reinterpret_cast<u64>(shadow),
                                                     reinterpret_cast<u64>(backing), sz);
                    }
                }
                Note(line);
            }
        } else {
            virtmemLock();
            shadow = virtmemFindCodeMemory(sz, align);
            rc = shadow ? svcMapProcessCodeMemory(Proc(), reinterpret_cast<u64>(shadow),
                                                  reinterpret_cast<u64>(backing), sz)
                        : 0;
            virtmemUnlock();
        }

        if (!shadow) {
            FreeBacking(backing);
            if (from_pool) g_pool_bytes.fetch_sub(sz, std::memory_order_relaxed);  /* mf2_nx (2026-12-14) */
            s.last_result = REX_GM_ERR_NOCODEVA;
            return false;
        }
        if (R_FAILED(rc)) {
            FreeBacking(backing);
            if (from_pool) g_pool_bytes.fetch_sub(sz, std::memory_order_relaxed);  /* mf2_nx (2026-12-14) */
            s.last_result = rc;
            return false;
        }

        /* The code alias starts without write access; it has to be opened. */
        rc = svcSetProcessMemoryPermission(Proc(), reinterpret_cast<u64>(shadow), sz, Perm_Rw);
        if (R_FAILED(rc)) {
            svcUnmapProcessCodeMemory(Proc(), reinterpret_cast<u64>(shadow),
                                      reinterpret_cast<u64>(backing), sz);
            FreeBacking(backing);
            if (from_pool) g_pool_bytes.fetch_sub(sz, std::memory_order_relaxed);  /* mf2_nx (2026-12-14) */
            s.last_result = rc;
            return false;
        }

        /*
         * Not mapped into the views: each view gets it on first access
         * (RexGmFaultIn). Mapping it into all five 360 views multiplies by five the
         * use of the process limit on mappable memory.
         */
        const Chunk c{cur, sz, backing, shadow};
        s.chunks[cur] = c;
        s.committed += sz;
        if (EagerViews()) {
            /* mf2: no faults to map it later (EagerViews): into every view that covers it, now. */
            for (size_t vi = 0; vi < s.views.size(); vi++) {
                size_t lo, hi;
                if (Intersect(c.offset, c.length, s.views[vi].offset, s.views[vi].length, &lo, &hi))
                    MapChunkIntoView(s, vi, c);
            }
        }

        cur += sz;  /* mf2_nx (2026-12-13): the gap, or the fallback's piece of it */
    }
    return true;
}

int RexGmFaultInEx(uint64_t window_address) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return 0;

    size_t vi = 0;
    if (!ViewIndexFor(s, window_address, &vi)) return 0;

    /*
     * Page with logical protection: it is unmapped on purpose (write watching, MMIO,
     * read-only). Mapping the chunk would not bring it in (protected pages are
     * skipped), so answering yes would leave the fault repeating forever. The next
     * steps of the handler deal with it.
     */
    const size_t win_off =
        static_cast<size_t>(window_address - reinterpret_cast<uint64_t>(s.base));
    if (s.protection.find(AlignDown(win_off, kPageSize)) != s.protection.end()) return 0;

    const size_t off = s.views[vi].offset +
                       static_cast<size_t>(window_address -
                                           reinterpret_cast<uint64_t>(s.views[vi].base));
    Chunk* c = ChunkAt(s, off);
    if (!c) return 0;                                       /* not committed */
    if (s.view_mapped.count({vi, c->offset}) != 0) return 0; /* already there */
    if (s.view_refused.count({vi, c->offset}) != 0) return -1; /* mf2_nx (2026-12-18): refused before */
    if (MapChunkIntoView(s, vi, *c)) return 1;
    /* mf2_nx (2026-12-18): refused by the kernel: noted once, not asked for again. */
    s.view_refused.insert({vi, c->offset});
    NoteRefused(s, "a view's mapping refused at its first access (its accesses emulated through the shadow from "
                   "here on)", vi, *c);
    return -1;
}

bool RexGmFaultIn(uint64_t window_address) { return RexGmFaultInEx(window_address) > 0; }

bool RexGmDecommit(size_t offset, size_t length) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return false;

    const size_t begin = AlignDown(offset, kPageSize);
    const size_t end   = AlignUp(offset + length, kPageSize);

    for (auto it = s.chunks.begin(); it != s.chunks.end();) {
        const Chunk c = it->second;
        /*
         * Only chunks entirely contained in the range are freed: splitting a chunk
         * would also mean splitting its backing, and the backing is a single heap
         * allocation. Partial chunks stay committed, which is conservative but correct.
         */
        if (c.offset >= begin && c.offset + c.length <= end) {
            if (PinnedChunk(s, c)) {  /* mf2 (2026-10-30): the GPU has it (RexGmPin): kept */
                ++it;
                continue;
            }
            UnmapChunkFromViews(s, c);
            ReleaseChunk(c);
            s.committed -= c.length;
            it = s.chunks.erase(it);
        } else {
            ++it;
        }
    }
    return true;
}

bool RexGmProtect(uint8_t* address, size_t length, RexGmAccess access, RexGmAccess* out_old) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return false;

    const uint64_t addr  = reinterpret_cast<uint64_t>(address);
    const uint64_t wbase = reinterpret_cast<uint64_t>(s.base);
    if (addr < wbase || addr + length > wbase + s.size) return false;

    const size_t begin = AlignDown(static_cast<size_t>(addr - wbase), kPageSize);
    const size_t end   = AlignUp(static_cast<size_t>(addr - wbase) + length, kPageSize);

    if (out_old) *out_old = AccessOf(s, begin);

    /*
     * mf2 (2026-10-17): without a loader (EagerViews: an emulator) the pages keep full access. Ryujinx delivers no
     * data abort, so a protected page ends the process at its next access instead of being watched; and its
     * svcSetProcessMemoryPermission throws on the views rather than refusing (the deko3d renderer's first emulator
     * runs). A console takes the path below.
     */
    if (EagerViews()) return true;

    const bool must_be = (access == REX_GM_WRITE);

    /*
     * Fast path, and the common one: asking for full access on a range that has no
     * protected page. AllocFixed(kCommit) does it for every allocation of the game
     * heap, and without this it would walk the range page by page (131,072
     * iterations for the 512 MB of physical memory) to do nothing.
     */
    if (must_be) {
        auto it = s.protection.lower_bound(begin);
        if (it == s.protection.end() || it->first >= end) return true;
    }

    for (size_t p = begin; p < end; p += kPageSize) {
        const bool was = (AccessOf(s, p) == REX_GM_WRITE);

        if (was != must_be) {
            /*
             * The view is looked up per page: a range can cross the boundary
             * between two views with different offsets.
             */
            if (const View* v = ViewFor(s, wbase + p)) {
                const size_t off_mapping =
                    v->offset + (p - static_cast<size_t>(v->base - s.base));
                size_t vi = 0;
                Chunk* c = ChunkAt(s, off_mapping);
                /*
                 * If the chunk has not entered this view yet, there is nothing to map
                 * or unmap: the permission is recorded and the first access will bring
                 * the chunk in with the right permission already.
                 */
                const bool in_view = c != nullptr && ViewIndexFor(s, wbase + p, &vi) &&
                                      s.view_mapped.count({vi, c->offset}) != 0;
                /*
                 * mf2 (2026-10-30): a pinned chunk (RexGmPin: the GPU has its shadow) cannot be mapped or unmapped
                 * (0xD401): the permission is recorded only, the page keeps the access it has, and RexGmPin applies the
                 * record when the span is unpinned.
                 */
                if (in_view && PinnedOffset(s, off_mapping)) {
                    if (!must_be) {
                        if (s.pin_unmapped.erase(p) == 0)
                            s.pin_protected.insert(p);  /* recorded as protected, left mapped */
                    } else if (s.pin_protected.erase(p) == 0) {
                        s.pin_unmapped.insert(p);  /* given access, left unmapped (it was unmapped before the pin) */
                    }
                } else if (in_view) {
                    const u64 src = reinterpret_cast<u64>(
                        static_cast<uint8_t*>(c->shadow) + (off_mapping - c->offset));
                    /*
                     * Permissions are tried first, which keeps the page readable. If the
                     * kernel refuses, it falls back to the usual unmap. ProtectWithPermissions
                     * remembers whether it works.
                     */
                    if (!ProtectWithPermissions(s.base + p, was)) {
                        const Result rc =
                            was ? svcUnmapProcessMemory(s.base + p, Proc(), src, kPageSize)
                                   : svcMapProcessMemory(s.base + p, Proc(), src, kPageSize);
                        if (R_FAILED(rc)) {
                            s.last_result = rc;
                            return false;
                        }
                        if (was) s.mapped -= kPageSize;
                        else s.mapped += kPageSize;
                    }
                }
                /*
                 * Not committed: nothing to map, but the permission is still recorded
                 * and RexGmCommit will honor it on commit.
                 */
            }
        }

        if (must_be) s.protection.erase(p);
        else s.protection[p] = access;
    }
    return true;
}

bool RexGmQueryProtect(uint8_t* address, size_t* length, RexGmAccess* out_access) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return false;

    const uint64_t addr  = reinterpret_cast<uint64_t>(address);
    const uint64_t wbase = reinterpret_cast<uint64_t>(s.base);
    if (addr < wbase || addr >= wbase + s.size) return false;

    const size_t begin = AlignDown(static_cast<size_t>(addr - wbase), kPageSize);

    /*
     * An uncommitted page is reported as having no access, even if its logical
     * permission is the default one.
     *
     * This matters a lot: after a fault, the SDK's MMIO handler queries this, and if
     * it sees the page as accessible it concludes that another thread already
     * unprotected it and retries the instruction. If the page does not really exist,
     * the retry faults again... forever. A silent hang.
     */
    if (!IsCommittedWindowAddress(s, wbase + begin)) {
        if (out_access) *out_access = REX_GM_NONE;
        if (length) *length = kPageSize;
        return true;
    }

    const RexGmAccess a = AccessOf(s, begin);
    if (out_access) *out_access = a;

    /*
     * On input *length is the maximum to walk (0 = one page); on output, the size of
     * the committed range with the same permission.
     */
    size_t max = (length && *length) ? *length : kPageSize;
    if (begin + max > s.size) max = s.size - begin;

    size_t p = begin;
    const size_t cap = begin + max;
    while (p < cap && AccessOf(s, p) == a && IsCommittedWindowAddress(s, wbase + p))
        p += kPageSize;
    if (length) *length = p - begin;
    return true;
}

void* RexGmShadowFor(uint64_t window_address) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return nullptr;

    const View* v = ViewFor(s, window_address);
    if (!v) return nullptr;

    const size_t off_mapping =
        v->offset + static_cast<size_t>(window_address - reinterpret_cast<uint64_t>(v->base));
    Chunk* c = ChunkAt(s, off_mapping);
    if (!c) return nullptr;

    return static_cast<uint8_t*>(c->shadow) + (off_mapping - c->offset);
}

/* mf2 (2026-10-30): guest_memory_switch.h. */
bool RexGmShadowFrom(size_t from, size_t* offset_out, uint8_t** shadow_out, size_t* length_out) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return false;
    auto it = s.chunks.lower_bound(from);
    if (it == s.chunks.end()) {
        /* `from` may fall inside the chunk before. */
        Chunk* c = ChunkAt(s, from);
        if (!c) return false;
        if (offset_out) *offset_out = c->offset;
        if (shadow_out) *shadow_out = static_cast<uint8_t*>(c->shadow);
        if (length_out) *length_out = c->length;
        return true;
    }
    if (it != s.chunks.begin()) {
        auto before = std::prev(it);
        const Chunk& b = before->second;
        if (from >= b.offset && from < b.offset + b.length) it = before;
    }
    const Chunk& c = it->second;
    if (offset_out) *offset_out = c.offset;
    if (shadow_out) *shadow_out = static_cast<uint8_t*>(c.shadow);
    if (length_out) *length_out = c.length;
    return true;
}

bool RexGmMapAllViews(size_t offset) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base) return false;
    Chunk* c = ChunkAt(s, offset);
    if (!c) return false;
    bool all = true;
    for (size_t vi = 0; vi < s.views.size(); vi++) {
        size_t lo, hi;
        if (!Intersect(c->offset, c->length, s.views[vi].offset, s.views[vi].length, &lo, &hi)) continue;
        if (s.view_mapped.count({vi, c->offset}) != 0) continue;
        if (!MapChunkIntoView(s, vi, *c)) all = false;
    }
    return all;
}

/* mf2 (2026-10-30): guest_memory_switch.h. */
uint8_t* RexGmContiguousShadow(size_t offset, size_t length) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base || !s.shadow_base || length == 0 || offset + length > s.size) return nullptr;
    /* Every byte committed: the chunks from the one holding `offset` on, with no gap, up to the end. */
    size_t cur = offset;
    const size_t end = offset + length;
    while (cur < end) {
        Chunk* c = ChunkAt(s, cur);
        if (!c) return nullptr;
        /* mf2_nx (2026-12-14): a shadow placed elsewhere (its place was not free, RexGmCommit) breaks the range */
        if (c->shadow != s.shadow_base + c->offset) return nullptr;
        cur = c->offset + c->length;
    }
    return s.shadow_base + offset;
}

bool RexGmPremapViews(size_t offset, size_t length, size_t* mapped_out) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (mapped_out) *mapped_out = 0;
    if (!s.base || length == 0) return false;
    const size_t before = s.mapped;
    bool all = true;
    for (auto it = s.chunks.lower_bound(offset); all && it != s.chunks.end() && it->second.offset < offset + length;
         ++it) {
        const Chunk& c = it->second;
        for (size_t vi = 0; vi < s.views.size(); vi++) {
            size_t lo, hi;
            if (!Intersect(c.offset, c.length, s.views[vi].offset, s.views[vi].length, &lo, &hi)) continue;
            if (s.view_mapped.count({vi, c.offset}) != 0) continue;
            if (!MapChunkIntoView(s, vi, c)) {
                all = false;
                s.view_refused.insert({vi, c.offset});  /* mf2_nx (2026-12-18) */
                NoteRefused(s, "premapping every view refused", vi, c);
                break;
            }
        }
    }
    /* The chunk before `offset` may hold its first bytes. */
    if (all) {
        if (Chunk* c = ChunkAt(s, offset)) {
            if (c->offset < offset) {
                for (size_t vi = 0; vi < s.views.size(); vi++) {
                    size_t lo, hi;
                    if (!Intersect(c->offset, c->length, s.views[vi].offset, s.views[vi].length, &lo, &hi)) continue;
                    if (s.view_mapped.count({vi, c->offset}) != 0) continue;
                    if (!MapChunkIntoView(s, vi, *c)) {
                        all = false;
                        s.view_refused.insert({vi, c->offset});  /* mf2_nx (2026-12-18) */
                        NoteRefused(s, "premapping every view refused", vi, *c);
                        break;
                    }
                }
            }
        }
    }
    if (mapped_out) *mapped_out = s.mapped - before;
    return all;
}

bool RexGmPin(size_t offset, size_t length, bool pin) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base || length == 0) return false;
    if (pin) {
        s.pinned[offset] = length;
        return true;
    }
    auto it = s.pinned.find(offset);
    if (it == s.pinned.end() || it->second != length) return false;
    s.pinned.erase(it);
    /*
     * The protection changes made while pinned, applied now (the caller has removed the device mapping): the pages
     * recorded as protected are unmapped, the pages given access are mapped (RexGmProtect would have done each then).
     * Only the pages of this span; another span's stay for its own unpin.
     */
    auto apply = [&](std::set<size_t>& pages, bool map) {
        for (auto pit = pages.begin(); pit != pages.end();) {
            const size_t p = *pit;
            const View* v = ViewFor(s, reinterpret_cast<uint64_t>(s.base) + p);
            const size_t off_mapping = v ? v->offset + (p - static_cast<size_t>(v->base - s.base)) : 0;
            if (!v || off_mapping < offset || off_mapping >= offset + length) {
                ++pit;
                continue;
            }
            if (Chunk* c = ChunkAt(s, off_mapping)) {
                const u64 src = reinterpret_cast<u64>(static_cast<uint8_t*>(c->shadow) + (off_mapping - c->offset));
                const Result rc = map ? svcMapProcessMemory(s.base + p, Proc(), src, kPageSize)
                                      : svcUnmapProcessMemory(s.base + p, Proc(), src, kPageSize);
                if (R_SUCCEEDED(rc)) {
                    if (map) s.mapped += kPageSize;
                    else s.mapped -= kPageSize;
                } else {
                    s.last_result = rc;
                }
            }
            pit = pages.erase(pit);
        }
    };
    apply(s.pin_protected, false);
    apply(s.pin_unmapped, true);
    return true;
}

bool RexGmIsPinned(uint64_t window_address) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.base || s.pinned.empty()) return false;
    const View* v = ViewFor(s, window_address);
    if (!v) return false;
    const size_t off = v->offset + static_cast<size_t>(window_address - reinterpret_cast<uint64_t>(v->base));
    return ChunkAt(s, off) != nullptr && PinnedOffset(s, off);
}

}  // extern "C"

/*
 * mf2 (2026-12-12, from renut_nx_ultimate_base: kameo-nx 2026-11-05, ssasr-nx 2026-11-27): how much the TLB costs, on the console (mf2_tlb_test_s). From the Torchlight port's method: the
 * same number of cache lines in random order, first one to a page over thousands of pages, then packed into a few pages.
 * Both come mostly from the L2 cache, so the difference is the cost of finding the page. A regular order would measure
 * the prefetcher and the L2 instead. svcQueryPhysicalAddress refuses these mappings, so this is the evidence there is. An
 * emulator's numbers mean nothing here: it only shows that the test runs.
 */
/* the executable's first instruction; __start__ is never relocated. mf2 (2026-12-19): declared as the function it is,
 * as exception_handler_switch.cpp does: with LTO the two declarations meet, and a char one stops the link. */
extern "C" void _start(void);

namespace {

constexpr size_t kChaseLines = 2048;

/*
 * Which line of a page the i-th page uses. It has to look random: physically contiguous memory (which blocks need) indexes
 * the 2 MB, 16-way L2 by address bits 6 to 16, and the first version's (i % 64) made bits 12 to 16 follow from bits 6 to 11.
 * That put 2048 lines in 64 sets, 32 to a set: every load missed the L2, and the test measured RAM instead of the TLB
 * (+112 to +153 ns on the console, in all but the ret test and a view of 1024 lines).
 */
size_t LineOfPage(size_t i) { return static_cast<size_t>((u64(i + 1) * 0x9E3779B97F4A7C15ull) >> 58); }

/* ns per load, the best of 8 passes after a warm-up. Each load's address depends on the last load, so they can't overlap. */
double ChaseNs(const uintptr_t* addrs, size_t n) {
    u64 best = ~u64(0);
    u64 dep = 0;
    for (int pass = 0; pass < 9; pass++) {
        const u64 start = armGetSystemTick();
        for (size_t i = 0; i < n; i++) {
            u64 value;
            __asm__ volatile(
                "ldr %[v], [%[a], %[d]]\n"
                "and %[d], %[v], xzr\n"
                : [v] "=&r"(value), [d] "+r"(dep)
                : [a] "r"(addrs[i])
                : "memory");
        }
        const u64 ticks = armGetSystemTick() - start;
        if (pass > 0 && ticks < best) best = ticks;
    }
    return double(armTicksToNs(best)) / double(n);
}

/* The same for instruction fetches: every address holds a ret, so a call does nothing but fetch it. */
double FetchNs(const uintptr_t* addrs, size_t n) {
    u64 best = ~u64(0);
    for (int pass = 0; pass < 9; pass++) {
        const u64 start = armGetSystemTick();
        for (size_t i = 0; i < n; i++) reinterpret_cast<void (*)()>(addrs[i])();
        const u64 ticks = armGetSystemTick() - start;
        if (pass > 0 && ticks < best) best = ticks;
    }
    return double(armTicksToNs(best)) / double(n);
}

void Shuffle(std::vector<uintptr_t>& a) {
    u64 x = 0x9E3779B97F4A7C15ull;
    for (size_t i = a.size(); i > 1; i--) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        std::swap(a[i - 1], a[x % i]);
    }
}

void EmitPair(void (*emit)(const char*), const char* what, double scattered, double grouped, size_t ns, size_t ng) {
    char line[256];  /* mf2_nx (2026-12-13): 160 warned (-Wformat-truncation) once this file was compiled again */
    snprintf(line, sizeof(line), "[tlb] %s: scattered %.1f ns, grouped %.1f ns, +%.1f ns (%zu and %zu lines)", what, scattered,
             grouped, scattered - grouped, ns, ng);
    emit(line);
}

void CodeAddresses(u64 va, u64 size, bool rets, std::vector<uintptr_t>& scattered, std::vector<uintptr_t>& grouped) {
    const size_t pages = size / kPageSize;
    const size_t stride = std::max<size_t>(1, pages / kChaseLines);
    constexpr u32 kRet = 0xD65F03C0;
    for (size_t i = 0; i < kChaseLines && i * stride < pages; i++) {
        const u64 page = va + i * stride * kPageSize;
        const u64 line = page + LineOfPage(i) * 64;
        if (!rets) {
            scattered.push_back(line);
            continue;
        }
        for (u64 at = line; at < page + kPageSize; at += 4) {
            if (*reinterpret_cast<const u32*>(at) == kRet) {
                scattered.push_back(at);
                break;
            }
        }
    }
    const u64 middle = va + (pages / 2) * kPageSize;
    const u64 end = va + size;
    if (!rets) {
        for (u64 at = middle; at + 64 <= end && grouped.size() < kChaseLines; at += 64) grouped.push_back(at);
        return;
    }
    /* At most one to a line, so that they don't share a fetch. */
    for (u64 line = middle; line + 64 <= end && line < middle + 512 * kPageSize && grouped.size() < kChaseLines; line += 64) {
        for (u64 at = line; at < line + 64; at += 4) {
            if (*reinterpret_cast<const u32*>(at) == kRet) {
                grouped.push_back(at);
                break;
            }
        }
    }
}

}  // namespace

extern "C" void RexGmSetWindowBlocks(bool on) { g_window_blocks = on; }

extern "C" void RexGmLatencyTest(void (*emit)(const char*)) {
    State& s = S();
    std::vector<uintptr_t> scattered, grouped;
    scattered.reserve(kChaseLines);
    grouped.reserve(kChaseLines);
    char line[160];
    snprintf(line, sizeof(line), "[tlb] window at 0x%llX: %s a 2 MB boundary", (unsigned long long)RexGmBase(),
             (reinterpret_cast<uintptr_t>(RexGmBase()) & (kBlockSize - 1)) ? "NOT on" : "on");
    emit(line);

    const size_t view_count = [&] {
        std::lock_guard<std::mutex> lock(s.mutex);
        return s.views.size();
    }();
    for (size_t vi = 0; vi < view_count; vi++) {
        scattered.clear();
        grouped.clear();
        double far = 0, near = 0;
        size_t view_start = 0;
        {
            /* The lock keeps every page of the lists mapped while they are read, so none of this can fault. */
            std::lock_guard<std::mutex> lock(s.mutex);
            if (vi >= s.views.size()) break;
            const View& v = s.views[vi];
            view_start = static_cast<size_t>(v.base - s.base);
            for (const auto& kv : s.chunks) {
                const Chunk& c = kv.second;
                if (scattered.size() >= kChaseLines) break;
                if (!s.view_mapped.count({vi, c.offset})) continue;
                size_t lo, hi;
                if (!Intersect(c.offset, c.length, v.offset, v.length, &lo, &hi)) continue;
                const size_t win = view_start + (lo - v.offset);
                for (size_t off = 0; off + kPageSize <= hi - lo && scattered.size() < kChaseLines; off += kPageSize) {
                    if (s.protection.count(win + off)) continue;
                    const uintptr_t page = reinterpret_cast<uintptr_t>(s.base) + win + off;
                    scattered.push_back(page + LineOfPage(scattered.size()) * 64);
                    for (size_t l = 0; l < 64 && grouped.size() < kChaseLines; l++) grouped.push_back(page + l * 64);
                }
            }
            if (scattered.size() < kChaseLines / 2) continue;  /* too little of this view is in use */
            Shuffle(scattered);
            Shuffle(grouped);
            far = ChaseNs(scattered.data(), scattered.size());
            near = ChaseNs(grouped.data(), grouped.size());
        }
        char what[48];
        snprintf(what, sizeof(what), "game memory, view at +0x%zX", view_start);
        EmitPair(emit, what, far, near, scattered.size(), grouped.size());
    }

    MemoryInfo text = {}, ro = {};
    u32 page_info = 0;
    if (R_FAILED(svcQueryMemory(&text, &page_info, reinterpret_cast<u64>(&_start)))) return;
    scattered.clear();
    grouped.clear();
    CodeAddresses(text.addr, text.size, false, scattered, grouped);
    Shuffle(scattered);
    Shuffle(grouped);
    { const double f = ChaseNs(scattered.data(), scattered.size()), n = ChaseNs(grouped.data(), grouped.size());
      EmitPair(emit, "text, read", f, n, scattered.size(), grouped.size()); }
    scattered.clear();
    grouped.clear();
    CodeAddresses(text.addr, text.size, true, scattered, grouped);
    Shuffle(scattered);
    Shuffle(grouped);
    { const double f = FetchNs(scattered.data(), scattered.size()), n = FetchNs(grouped.data(), grouped.size());
      EmitPair(emit, "text, run", f, n, scattered.size(), grouped.size()); }
    if (R_SUCCEEDED(svcQueryMemory(&ro, &page_info, text.addr + text.size)) && ro.size >= 64 * kPageSize) {
        scattered.clear();
        grouped.clear();
        CodeAddresses(ro.addr, ro.size, false, scattered, grouped);
        Shuffle(scattered);
        Shuffle(grouped);
        const double f = ChaseNs(scattered.data(), scattered.size()), n = ChaseNs(grouped.data(), grouped.size());
        EmitPair(emit, "read-only data", f, n, scattered.size(), grouped.size());
        // ssasr-nx (2026-11-27, loads batch L24): the data and bss after it (on blocks with mf2_code_blocks_data).
        // The first writable region after the read-only data: the relocation part (.init_array, .data.rel.ro, .got,
        // read-only after start) can lie between them (loadsE's census race printed no line: it took that part).
        MemoryInfo rw = {};
        u64 at = ro.addr + ro.size;
        for (int k = 0; k < 3 && R_SUCCEEDED(svcQueryMemory(&rw, &page_info, at)) && rw.size &&
                        (rw.perm & Perm_Rw) != Perm_Rw;
             ++k)
            at = rw.addr + rw.size;
        if ((rw.perm & Perm_Rw) == Perm_Rw && rw.size >= 64 * kPageSize) {
            scattered.clear();
            grouped.clear();
            CodeAddresses(rw.addr, rw.size, false, scattered, grouped);
            Shuffle(scattered);
            Shuffle(grouped);
            const double f2 = ChaseNs(scattered.data(), scattered.size()), n2 = ChaseNs(grouped.data(), grouped.size());
            EmitPair(emit, "data and bss", f2, n2, scattered.size(), grouped.size());
        }
    }
    // ssasr-nx (2026-11-27, the 2 MB follow-up; loads batch L80: 72 % of the game thread's heap samples in one 2.2 MB
    // region, the guest register context and the hot host structures): the host heap's own mapping, from the region
    // a fresh allocation lands in. 2048 pages over a 64 MB window around it: on 4 KB pages that is a TLB miss a
    // load, on 2 MB blocks 32 blocks (no miss). Only loads; the heap is committed whole (svcSetHeapSize).
    {
        const std::unique_ptr<u8[]> probe(new u8[64]);
        MemoryInfo heap = {};
        if (R_SUCCEEDED(svcQueryMemory(&heap, &page_info, reinterpret_cast<u64>(probe.get()))) &&
            (heap.perm & Perm_Rw) == Perm_Rw && heap.size >= 64 * kPageSize) {
            constexpr u64 kWindow = 64ull << 20;
            const u64 at = reinterpret_cast<u64>(probe.get());
            u64 lo = heap.addr, size = heap.size;
            if (size > kWindow) {
                lo = std::max<u64>(heap.addr, (at - std::min<u64>(at - heap.addr, kWindow / 2)) & ~u64(kPageSize - 1));
                size = std::min<u64>(kWindow, heap.addr + heap.size - lo);
            }
            scattered.clear();
            grouped.clear();
            CodeAddresses(lo, size, false, scattered, grouped);
            Shuffle(scattered);
            Shuffle(grouped);
            const double f3 = ChaseNs(scattered.data(), scattered.size()), n3 = ChaseNs(grouped.data(), grouped.size());
            char what[96];
            snprintf(what, sizeof(what), "host heap (type %u, %llu MB region, %llu MB of it)", unsigned(heap.type),
                     static_cast<unsigned long long>(heap.size >> 20), static_cast<unsigned long long>(size >> 20));
            EmitPair(emit, what, f3, n3, scattered.size(), grouped.size());
        }
    }
}

#endif /* __SWITCH__ */
