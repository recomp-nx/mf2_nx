// mf2_nx (2026-12-15): archive_repack.h.
#include "renut_engine/gpu/nx_shaders/archive_repack.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <string_view>

#include <zlib.h>
#include <zstd.h>

#include <rex/filesystem/zst_archive.h>
#include <rex/logging.h>

#include "renut_engine/gpu/nx_shaders/nx_file.h"
#include "renut_engine/gpu/nx_shaders/nx_lock.h"

#if defined(__SWITCH__)
#include <switch.h>
#else
#include <chrono>
#include <thread>
#endif

namespace renut::nxs {
namespace za = rex::filesystem::zst_archive;

namespace {

constexpr int kThreads = 3;  // cores 0-2
constexpr int kLevel = 3;    // the user: speed, not size
constexpr uint64_t kSpareBytes = 256ull << 20;

uint64_t Ticks() {
#if defined(__SWITCH__)
  return armGetSystemTick();
#else
  return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}
double TicksToSeconds(uint64_t t) {
#if defined(__SWITCH__)
  return double(t) / double(armGetSystemTickFreq());
#else
  return double(t) * 1e-9;
#endif
}

uint32_t Be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void PutBe32(std::vector<uint8_t> &v, uint32_t x) {
  v.push_back(uint8_t(x >> 24));
  v.push_back(uint8_t(x >> 16));
  v.push_back(uint8_t(x >> 8));
  v.push_back(uint8_t(x));
}
void SetBe32(uint8_t *p, uint32_t x) {
  p[0] = uint8_t(x >> 24);
  p[1] = uint8_t(x >> 16);
  p[2] = uint8_t(x >> 8);
  p[3] = uint8_t(x);
}
uint32_t Fnv1(const uint8_t *p, size_t n) {  // FNV-1 32 (multiply, then xor): the SDS headers' hashes
  uint32_t h = 0x811C9DC5u;
  for (size_t i = 0; i < n; ++i)
    h = (h * 0x01000193u) ^ p[i];
  return h;
}

// An SDS v19 (Xbox 360) archive with every block stored (MafiaToolkit's ArchiveFile / BlockReaderStream,
// 2026-12-13): "SDS\0", 19, "X360", FNV-1 of those 12 bytes; the file header (types, blocks and XML offsets, four RAM
// sizes, flags; 16 more bytes, the resource count) and its FNV-1; the resource types; the block stream (0x6C7A4555,
// the block size, 4, then (u32 size, u8 compressed) records to a size 0; a compressed block: a header whose first u32
// is its inflated size and second its length, then zlib); the XML to the end. The blocks keep their boundaries.
bool BuildStored(const std::vector<uint8_t> &d, std::vector<uint8_t> &out, std::string *why) {
  auto fail = [&](const char *reason) {
    *why = reason;
    return false;
  };
  const size_t size = d.size();
  if (size < 72 || Be32(d.data()) != 0x53445300u)
    return fail("not an SDS archive");
  if (Be32(d.data() + 4) != 19 || Be32(d.data() + 8) != 0x58333630u)
    return fail("not SDS v19 X360");
  if (Be32(d.data() + 12) != Fnv1(d.data(), 12) || Be32(d.data() + 68) != Fnv1(d.data() + 16, 52))
    return fail("header hash");
  const uint32_t btab = Be32(d.data() + 20), xml = Be32(d.data() + 24);
  if (btab < 72 || size_t(btab) + 9 > size || Be32(d.data() + btab) != 0x6C7A4555u || d[btab + 8] != 4)
    return fail("block table");
  out.clear();
  out.reserve(size * 2);
  out.insert(out.end(), d.begin(), d.begin() + btab + 9);
  size_t p = size_t(btab) + 9;
  for (;;) {
    if (p + 5 > size)
      return fail("block records run past the end");
    const uint32_t bsize = Be32(d.data() + p);
    const uint8_t compressed = d[p + 4];
    p += 5;
    if (!bsize) {
      PutBe32(out, 0);
      out.push_back(compressed);
      break;
    }
    if (p + bsize > size)
      return fail("a block runs past the end");
    if (compressed) {
      const uint32_t inflated = Be32(d.data() + p), header = Be32(d.data() + p + 4);
      if (header < 8 || header >= bsize || inflated == 0 || inflated > (16u << 20))
        return fail("compressed block header");
      PutBe32(out, inflated);
      out.push_back(0);
      const size_t at = out.size();
      out.resize(at + inflated);
      uLongf got = inflated;
      if (uncompress(out.data() + at, &got, d.data() + p + header, bsize - header) != Z_OK || got != inflated)
        return fail("a block does not inflate");
    } else {
      PutBe32(out, bsize);
      out.push_back(0);
      out.insert(out.end(), d.begin() + p, d.begin() + p + bsize);
    }
    p += bsize;
  }
  if (xml != 0 && xml != p)
    return fail("the XML is not after the blocks");
  if (xml)
    SetBe32(out.data() + 24, uint32_t(out.size()));
  out.insert(out.end(), d.begin() + p, d.end());
  SetBe32(out.data() + 68, Fnv1(out.data() + 16, 52));
  return true;
}

// The resources the port changes while the game inflates them (cpu/mf2_main_menu.cpp: the main menu without
// DOWNLOADABLE CONTENT; cpu/mf2_switch_controller.cpp: the Controls screen's Switch layout), by the names their
// markers hold. An archive holding one keeps its zlib blocks (compressed as it is): with them stored the game would
// only copy them and the change would never be made (the user saw DOWNLOADABLE CONTENT back).
constexpr std::string_view kInflatePatched[] = {"/config/gui/Screens/MainMenu/MainMenu", "ScreenLayouts/ControlsGamepad"};
constexpr size_t kInflatePatchedOverlap = 64;  // longer than any of them

bool HoldsInflatePatched(const uint8_t *data, size_t n) {
  const char *p = reinterpret_cast<const char *>(data);
  for (const std::string_view m : kInflatePatched)
    if (std::search(p, p + n, std::boyer_moore_horspool_searcher(m.begin(), m.end())) != p + n)
      return true;
  return false;
}

bool ReadAll(const std::string &path, std::vector<uint8_t> &out, size_t limit = SIZE_MAX) {
  std::lock_guard lock(CardMutex());
  NxFile f;
  if (!f.OpenRead(path))
    return false;
  const int64_t size = f.Size();
  if (size < 0)
    return false;
  out.resize(size_t(std::min<uint64_t>(uint64_t(size), limit)));
  return f.Read(0, out.data(), out.size());
}

bool WriteAll(const std::string &path, const std::vector<uint8_t> &data) {
  std::lock_guard lock(CardMutex());
  NxFile::Delete(path);
  NxFile f;
  if (!f.Open(path, int64_t(data.size())))
    return false;
  constexpr size_t kPiece = 4u << 20;
  for (size_t at = 0; at < data.size(); at += kPiece)
    if (!f.Write(int64_t(at), data.data() + at, std::min(kPiece, data.size() - at)))
      return false;
  return f.Flush();
}

struct Codec {
  ZSTD_CCtx *c = nullptr;
  ZSTD_DCtx *d = nullptr;
  std::vector<uint8_t> frame;
  Codec() {
    c = ZSTD_createCCtx();
    d = ZSTD_createDCtx();
    if (c) {
      ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, kLevel);
      ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, 1);
    }
    frame.resize(za::kFrameSize);
  }
  ~Codec() {
    ZSTD_freeCCtx(c);
    ZSTD_freeDCtx(d);
  }
};

// The .zst in memory checked: its table, every frame decompressed (zstd checks each frame's checksum), and, when
// expect is given, the output against it. table out. A rebuilt archive (served larger than its source) that holds a
// resource the port changes while inflating fails too: it has to be made again, compressed as it is.
bool CheckZst(Codec &codec, const std::vector<uint8_t> &zst, const std::vector<uint8_t> *expect, za::Table *table,
              std::string *why) {
  std::vector<uint8_t> seam;  // the end of the frame before and the start of this one: a name across the two
  auto read = [&](uint64_t at, void *dst, size_t n) {
    if (at + n > zst.size())
      return false;
    std::memcpy(dst, zst.data() + at, n);
    return true;
  };
  if (!za::ParseTable(read, zst.size(), table, why))
    return false;
  if (expect && table->size != expect->size()) {
    *why = "the wrong size";
    return false;
  }
  for (const za::Frame &f : table->frames) {
    if (f.size > codec.frame.size())
      codec.frame.resize(f.size);
    const size_t r = ZSTD_decompressDCtx(codec.d, codec.frame.data(), f.size, zst.data() + f.offset, f.compressed);
    if (ZSTD_isError(r) || r != f.size) {
      *why = ZSTD_isError(r) ? ZSTD_getErrorName(r) : "a frame of the wrong size";
      return false;
    }
    if (expect && std::memcmp(codec.frame.data(), expect->data() + f.out_offset, f.size) != 0) {
      *why = "not what was compressed";
      return false;
    }
    if (table->size != table->meta.source_size) {
      const size_t head = std::min<size_t>(kInflatePatchedOverlap, f.size);
      seam.insert(seam.end(), codec.frame.begin(), codec.frame.begin() + ptrdiff_t(head));
      if (HoldsInflatePatched(codec.frame.data(), f.size) || HoldsInflatePatched(seam.data(), seam.size())) {
        *why = "holds a resource the port changes while the game inflates it: it is made again with its zlib blocks";
        return false;
      }
      seam.assign(codec.frame.begin() + ptrdiff_t(f.size - head), codec.frame.begin() + ptrdiff_t(f.size));
    }
  }
  return true;
}

}  // namespace

struct ArchiveRepack::Threads {
#if defined(__SWITCH__)
  Thread t[kThreads];
  struct Arg {
    ArchiveRepack *self;
    int index;
  } args[kThreads];
#else
  std::thread t[kThreads];
#endif
  bool started[kThreads] = {};
  Codec *codecs[kThreads] = {};
};

ArchiveRepack::~ArchiveRepack() {
  Cancel();
  Join();
}

void ArchiveRepack::Scan(const std::vector<std::string> &roots) {
  roots_ = roots;
  std::map<std::string, Archive> found;
  for (const std::string &root : roots) {
    for (const NxDirEntry &e : NxListFiles(root, za::kServedSuffix)) {
      Archive &a = found[e.path];
      a.path = e.path;
      a.original = true;
      a.original_size = e.size;
    }
    for (const NxDirEntry &e : NxListFiles(root, std::string(za::kServedSuffix) + za::kSuffix)) {
      const std::string path = e.path.substr(0, e.path.size() - std::strlen(za::kSuffix));
      Archive &a = found[path];
      a.path = path;
      a.zst = true;
      a.zst_size = e.size;
    }
  }
  archives_.clear();
  for (auto &[path, a] : found)
    archives_.push_back(a);
}

size_t ArchiveRepack::Originals() const {
  return size_t(std::count_if(archives_.begin(), archives_.end(), [](const Archive &a) { return a.original; }));
}
size_t ArchiveRepack::Copies() const {
  return size_t(std::count_if(archives_.begin(), archives_.end(), [](const Archive &a) { return a.zst; }));
}
uint64_t ArchiveRepack::OriginalBytes() const {
  uint64_t n = 0;
  for (const Archive &a : archives_)
    n += a.original ? a.original_size : 0;
  return n;
}
size_t ArchiveRepack::Pairs() const {
  return size_t(
      std::count_if(archives_.begin(), archives_.end(), [](const Archive &a) { return a.original && a.zst; }));
}
uint64_t ArchiveRepack::PairBytes(bool copies) const {
  uint64_t n = 0;
  for (const Archive &a : archives_)
    n += a.original && a.zst ? (copies ? a.zst_size : a.original_size) : 0;
  return n;
}

double ArchiveRepack::Seconds() const {
  return started_at_ ? TicksToSeconds((ended_at_ ? ended_at_ : Ticks()) - started_at_) : 0.0;
}

std::string ArchiveRepack::Current() {
  std::lock_guard lock(current_mutex_);
  return current_;
}

bool ArchiveRepack::StartRepack() {
  // Room for the copies still to make (a copy is about the original's size; one already there counts as made, the
  // ones found damaged get the room of the copy they replace), and some to spare.
  needed_bytes_ = kSpareBytes;
  for (const Archive &a : archives_)
    if (a.original && !a.zst)
      needed_bytes_ += a.original_size;
  free_bytes_ = roots_.empty() ? 0 : NxFreeSpace(roots_.front());
  if (free_bytes_ < needed_bytes_) {
    job_ = Job::kRepack;
    state_ = State::kNoSpace;
    REXLOG_WARN("[repack] not started: {} MB free on the card, {} MB needed", free_bytes_ >> 20, needed_bytes_ >> 20);
    return false;
  }
  // What an earlier run left half done.
  for (const std::string &root : roots_)
    for (const NxDirEntry &e : NxListFiles(root, std::string(za::kSuffix) + ".tmp"))
      NxFile::Delete(e.path);
  Start(Job::kRepack);
  return true;
}

void ArchiveRepack::StartDeleteCopies() { Start(Job::kDeleteCopies); }
void ArchiveRepack::StartDeleteOriginals() { Start(Job::kDeleteOriginals); }

void ArchiveRepack::Start(Job job) {
  Join();
  job_ = job;
  state_ = State::kRunning;
  for (auto *c : {&done, &kept, &made, &made_raw, &failed, &broken, &no_original, &removed, &not_removed})
    c->store(0);
  for (auto *c : {&bytes_read, &bytes_written, &bytes_in, &bytes_out})
    c->store(0);
  total = archives_.size();
  next_ = 0;
  cancel_ = false;
  started_at_ = Ticks();
  ended_at_ = 0;
  REXLOG_INFO("[repack] {} of {} archives started on {} threads", job == Job::kRepack           ? "repack"
              : job == Job::kDeleteCopies ? "deletion of the copies"
                                          : "deletion of the originals",
              total, kThreads);
  threads_ = new Threads();
  running_ = kThreads;
  for (int i = 0; i < kThreads; ++i) {
    threads_->codecs[i] = new Codec();
#if defined(__SWITCH__)
    threads_->args[i] = {this, i};
    // Below the menu's priority (0x2C): its pages keep drawing.
    Result rc = threadCreate(
        &threads_->t[i], [](void *p) {
          auto *a = static_cast<Threads::Arg *>(p);
          a->self->Run(a->index);
        },
        &threads_->args[i], nullptr, 256 * 1024, 0x30, i);
    if (R_SUCCEEDED(rc))
      rc = threadStart(&threads_->t[i]);
    threads_->started[i] = R_SUCCEEDED(rc);
    if (R_FAILED(rc)) {
      REXLOG_ERROR("[repack] thread {} not started (0x{:X})", i, rc);
      --running_;
    }
#else
    threads_->t[i] = std::thread([this, i] { Run(i); });
    threads_->started[i] = true;
#endif
  }
}

void ArchiveRepack::Cancel() { cancel_ = true; }

void ArchiveRepack::Join() {
  if (!threads_)
    return;
  for (int i = 0; i < kThreads; ++i) {
    if (!threads_->started[i])
      continue;
#if defined(__SWITCH__)
    threadWaitForExit(&threads_->t[i]);
    threadClose(&threads_->t[i]);
#else
    threads_->t[i].join();
#endif
  }
  for (Codec *c : threads_->codecs)
    delete c;
  delete threads_;
  threads_ = nullptr;
}

void ArchiveRepack::Poll() {
  if (state_ != State::kRunning || running_.load() > 0)
    return;
  Join();
  ended_at_ = Ticks();
  state_ = State::kDone;
  if (job_ == Job::kRepack)
    REXLOG_INFO("[repack] {} of {} archives in {:.1f} s{}: {} made ({} of them compressed as they are), {} already "
                "repacked and checked, {} damaged copies made again, {} failed, {} damaged without an original; read {} "
                "MB, written {} MB; made from {} MB of originals: {} MB",
                done.load(), total, Seconds(), cancel_ ? " (stopped)" : "", made.load(), made_raw.load(), kept.load(),
                broken.load(), failed.load(), no_original.load(), bytes_read.load() >> 20, bytes_written.load() >> 20,
                bytes_in.load() >> 20, bytes_out.load() >> 20);
  else if (job_ == Job::kDeleteCopies)
    REXLOG_INFO("[repack] copies: {} deleted, {} kept (no original they were made from) of {} archives in {:.1f} s{}",
                removed.load(), not_removed.load(), total, Seconds(), cancel_ ? " (stopped)" : "");
  else
    REXLOG_INFO("[repack] originals: {} deleted, {} kept (no copy that checks out) of {} archives in {:.1f} s{}",
                removed.load(), not_removed.load(), total, Seconds(), cancel_ ? " (stopped)" : "");
}

void ArchiveRepack::Run(int thread) {
  for (;;) {
    if (cancel_)
      break;
    const size_t i = next_.fetch_add(1);
    if (i >= archives_.size())
      break;
    const Archive &a = archives_[i];
    {
      std::lock_guard lock(current_mutex_);
      current_ = a.path;
    }
    if (job_ == Job::kRepack)
      Repack(a, thread);
    else if (job_ == Job::kDeleteCopies)
      DeleteCopy(a);
    else
      DeleteOriginal(a, thread);
    ++done;
  }
  --running_;
}

void ArchiveRepack::Repack(const Archive &a, int thread) {
  Codec &codec = *threads_->codecs[thread];
  const std::string zst_path = a.path + za::kSuffix;
  std::vector<uint8_t> original;
  // A copy already there: kept when it checks out and was made from this original (its size and first 64 KB: the
  // whole original is read only to make a copy).
  if (a.zst) {
    std::vector<uint8_t> zst, head;
    za::Table table;
    std::string why = "unreadable";
    bool ok = ReadAll(zst_path, zst);
    bytes_read += zst.size();
    ok = ok && CheckZst(codec, zst, nullptr, &table, &why);
    if (ok && a.original) {
      const bool read = ReadAll(a.path, head, za::kSourceHashBytes);
      bytes_read += head.size();
      if (!read || table.meta.source_size != a.original_size ||
          table.meta.source_hash != za::SourceHash(head.data(), head.size())) {
        ok = false;
        why = "made from another file";
      }
    }
    if (ok) {
      ++kept;
      return;
    }
    REXLOG_WARN("[repack] {}: {}", zst_path, why);
    ++broken;
    if (!a.original) {
      ++no_original;
      return;
    }
  }
  if (!a.original)
    return;
  if (!ReadAll(a.path, original)) {
    REXLOG_ERROR("[repack] {}: could not be read", a.path);
    ++failed;
    return;
  }
  bytes_read += original.size();
  std::vector<uint8_t> stored;
  std::string why;
  bool raw = false;
  if (!BuildStored(original, stored, &why)) {
    REXLOG_WARN("[repack] {}: {}: compressed as it is", a.path, why);
    stored = original;
    raw = true;
  } else if (HoldsInflatePatched(stored.data(), stored.size())) {
    REXLOG_INFO("[repack] {}: holds a resource the port changes while the game inflates it: compressed as it is "
                "(its zlib blocks kept)",
                a.path);
    stored = original;
    raw = true;
  }
  // The copy: the metadata frame, the 1 MB frames, the seek table.
  std::vector<uint8_t> out = za::MetaFrame({uint64_t(original.size()), za::SourceHash(original.data(), original.size())});
  std::vector<std::pair<uint32_t, uint32_t>> entries{{uint32_t(out.size()), 0}};
  out.reserve(stored.size() + stored.size() / 16 + 4096);
  for (size_t at = 0; at < stored.size(); at += za::kFrameSize) {
    const size_t n = std::min<size_t>(za::kFrameSize, stored.size() - at);
    const size_t pos = out.size();
    out.resize(pos + ZSTD_compressBound(n));
    const size_t r = ZSTD_compress2(codec.c, out.data() + pos, out.size() - pos, stored.data() + at, n);
    if (ZSTD_isError(r)) {
      REXLOG_ERROR("[repack] {}: zstd: {}", a.path, ZSTD_getErrorName(r));
      ++failed;
      return;
    }
    out.resize(pos + r);
    entries.emplace_back(uint32_t(r), uint32_t(n));
  }
  const std::vector<uint8_t> table = za::SeekTable(entries);
  out.insert(out.end(), table.begin(), table.end());
  // Checked before it is written (what decompresses is what was meant), written, read back and compared.
  za::Table parsed;
  if (!CheckZst(codec, out, &stored, &parsed, &why)) {
    REXLOG_ERROR("[repack] {}: the copy made does not check out: {}", a.path, why);
    ++failed;
    return;
  }
  const std::string tmp = zst_path + ".tmp";
  std::vector<uint8_t> back;
  bool ok = WriteAll(tmp, out);
  bytes_written += out.size();
  ok = ok && ReadAll(tmp, back);
  bytes_read += back.size();
  if (!ok || back != out) {
    REXLOG_ERROR("[repack] {}: {}", tmp, ok ? "read back differs from what was written" : "could not be written");
    NxFile::Delete(tmp);
    ++failed;
    return;
  }
  {
    std::lock_guard lock(CardMutex());
    NxFile::Delete(zst_path);
    ok = NxFile::Rename(tmp, zst_path);
  }
  if (!ok) {
    REXLOG_ERROR("[repack] {}: could not be renamed to {}", tmp, zst_path);
    NxFile::Delete(tmp);
    ++failed;
    return;
  }
  ++made;
  if (raw)
    ++made_raw;
  bytes_in += original.size();
  bytes_out += out.size();
}

// Delete repacked archives: x.sds.zst deleted only where x.sds is there and is the archive the copy was made from
// (its size and its first 64 KB the ones the copy's table records); a copy without its original, or one whose table
// cannot be read, is kept. The table only: the frames are not decompressed (the original is there to fall back on).
void ArchiveRepack::DeleteCopy(const Archive &a) {
  if (!a.zst)
    return;
  if (!a.original) {  // counted, not logged one by one
    ++not_removed;
    return;
  }
  const std::string zst_path = a.path + za::kSuffix;
  std::string why;
  bool ok = true;
  {
    za::Table table;
    {
      std::lock_guard lock(CardMutex());
      NxFile f;
      const int64_t size = f.OpenRead(zst_path) ? f.Size() : -1;
      ok = size > 0 && za::ParseTable([&](uint64_t at, void *dst, size_t n) { return f.Read(int64_t(at), dst, n); },
                                      uint64_t(size), &table, &why);
      if (size <= 0)
        why = "could not be read";
    }
    if (ok) {
      std::vector<uint8_t> head;
      ok = ReadAll(a.path, head, za::kSourceHashBytes) && table.meta.source_size == a.original_size &&
           table.meta.source_hash == za::SourceHash(head.data(), head.size());
      bytes_read += head.size();
      if (!ok)
        why = "the original archive is not the one it was made from";
    }
  }
  if (ok) {
    std::lock_guard lock(CardMutex());
    ok = NxFile::Delete(zst_path);
    if (!ok)
      why = "could not be deleted";
  }
  if (ok) {
    ++removed;
  } else {
    REXLOG_WARN("[repack] {} kept: {}", zst_path, why);
    ++not_removed;
  }
}

void ArchiveRepack::DeleteOriginal(const Archive &a, int thread) {
  if (!a.original)
    return;
  if (!a.zst) {  // counted, not logged one by one
    ++not_removed;
    return;
  }
  Codec &codec = *threads_->codecs[thread];
  std::vector<uint8_t> zst, head;
  za::Table table;
  std::string why = "no copy";
  bool ok = a.zst && ReadAll(a.path + za::kSuffix, zst);
  bytes_read += zst.size();
  ok = ok && CheckZst(codec, zst, nullptr, &table, &why);
  if (ok) {
    ok = ReadAll(a.path, head, za::kSourceHashBytes) && table.meta.source_size == a.original_size &&
         table.meta.source_hash == za::SourceHash(head.data(), head.size());
    if (!ok)
      why = "made from another file";
  }
  if (ok) {
    std::lock_guard lock(CardMutex());
    ok = NxFile::Delete(a.path);
    if (!ok)
      why = "could not be deleted";
  }
  if (ok) {
    ++removed;
  } else {
    REXLOG_WARN("[repack] {} kept: {}", a.path, why);
    ++not_removed;
  }
}

}  // namespace renut::nxs
