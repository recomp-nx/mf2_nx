// mf2_nx (2026-12-15): rex/filesystem/zst_archive.h.
#include <rex/filesystem/zst_archive.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <list>
#include <mutex>
#include <system_error>
#include <unordered_map>

// The host builds of the SDK (the code generator's tools) have no zstd: there the copies are not served.
#if __has_include(<zstd.h>)
#include <zstd.h>
#define REX_ZST_ARCHIVES 1
#else
#define REX_ZST_ARCHIVES 0
#endif

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/string/utf8.h>

REXCVAR_DEFINE_BOOL(vfs_zst_archives, true, "Filesystem",
                    "Game archives (x.sds) served from their seekable zstd copies (x.sds.zst, the boot menu's "
                    "repack) where there is one; false: the .zst files are ignored")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(vfs_zst_cache_mb, 8, "Filesystem",
                     "Decompressed 1 MB frames of the .zst archives kept in RAM for reads that come back to them "
                     "(a read covering a whole frame is decompressed straight into the game's buffer)");

namespace rex::filesystem::zst_archive {
namespace {

void Put32(std::vector<uint8_t>& v, uint32_t x) {
  for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i)));
}
void Put64(std::vector<uint8_t>& v, uint64_t x) {
  Put32(v, uint32_t(x));
  Put32(v, uint32_t(x >> 32));
}
uint32_t Get32(const uint8_t* p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}
uint64_t Get64(const uint8_t* p) { return uint64_t(Get32(p)) | uint64_t(Get32(p + 4)) << 32; }

bool EndsWithNoCase(std::string_view s, std::string_view suffix) {
  if (suffix.size() > s.size()) return false;
  for (size_t i = 0; i < suffix.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(s[s.size() - suffix.size() + i])) !=
        std::tolower(static_cast<unsigned char>(suffix[i])))
      return false;
  return true;
}

// The served sizes of the .zst files seen, by path: a start's listings need them for every .zst, and reading each
// one's table again would be an open and two reads per archive (thousands) at every start.
struct SizeEntry {
  uint64_t zst_size = 0;
  uint64_t size = 0;
  bool valid = false;
};
std::mutex g_cache_mutex;
std::unordered_map<std::string, SizeEntry> g_cache;
std::filesystem::path g_cache_path;
bool g_cache_loaded = false, g_cache_dirty = false;

void LoadCacheLocked() {
  if (g_cache_loaded || g_cache_path.empty()) return;
  g_cache_loaded = true;
  FILE* f = rex::filesystem::OpenFile(g_cache_path, "rb");
  if (!f) return;
  char line[4096];
  while (std::fgets(line, sizeof(line), f)) {
    unsigned valid = 0;
    unsigned long long zst_size = 0, size = 0;
    int used = 0;
    if (std::sscanf(line, "%u %llu %llu %n", &valid, &zst_size, &size, &used) < 3 || used <= 0) continue;
    std::string path(line + used);
    while (!path.empty() && (path.back() == '\n' || path.back() == '\r')) path.pop_back();
    if (!path.empty()) g_cache[path] = {zst_size, size, valid != 0};
  }
  std::fclose(f);
}

#if REX_ZST_ARCHIVES
// Decompressed frames, by (handle, frame), least recently used first out.
using FrameData = std::shared_ptr<const std::vector<uint8_t>>;
std::mutex g_lru_mutex;
std::list<std::pair<uint64_t, FrameData>> g_lru;
std::unordered_map<uint64_t, std::list<std::pair<uint64_t, FrameData>>::iterator> g_lru_index;
size_t g_lru_bytes = 0;
std::atomic<uint64_t> g_next_handle{1};

FrameData LruGet(uint64_t key) {
  std::lock_guard lock(g_lru_mutex);
  auto it = g_lru_index.find(key);
  if (it == g_lru_index.end()) return nullptr;
  g_lru.splice(g_lru.begin(), g_lru, it->second);
  return it->second->second;
}

void LruPut(uint64_t key, FrameData data) {
  const size_t limit = size_t(std::max(1, REXCVAR_GET(vfs_zst_cache_mb))) << 20;
  std::lock_guard lock(g_lru_mutex);
  if (g_lru_index.count(key)) return;
  g_lru_bytes += data->size();
  g_lru.emplace_front(key, std::move(data));
  g_lru_index[key] = g_lru.begin();
  while (g_lru_bytes > limit && g_lru.size() > 1) {
    g_lru_bytes -= g_lru.back().second->size();
    g_lru_index.erase(g_lru.back().first);
    g_lru.pop_back();
  }
}

void LruDrop(uint64_t handle) {
  std::lock_guard lock(g_lru_mutex);
  for (auto it = g_lru.begin(); it != g_lru.end();) {
    if ((it->first >> 24) == handle) {
      g_lru_bytes -= it->second->size();
      g_lru_index.erase(it->first);
      it = g_lru.erase(it);
    } else {
      ++it;
    }
  }
}

class ZstHandle final : public FileHandle {
 public:
  ZstHandle(const std::filesystem::path& path, std::unique_ptr<FileHandle> raw, Table table)
      : FileHandle(path), raw_(std::move(raw)), table_(std::move(table)),
        id_(g_next_handle.fetch_add(1, std::memory_order_relaxed)) {}
  ~ZstHandle() override { LruDrop(id_); }

  bool Read(size_t file_offset, void* buffer, size_t buffer_length, size_t* out_bytes_read) override {
    *out_bytes_read = 0;
    if (file_offset >= table_.size || !buffer_length) return true;  // as a read at the end of a file
    const size_t length = size_t(std::min<uint64_t>(buffer_length, table_.size - file_offset));
    auto* dst = static_cast<uint8_t*>(buffer);
    auto it = std::upper_bound(table_.frames.begin(), table_.frames.end(), uint64_t(file_offset),
                               [](uint64_t at, const Frame& f) { return at < f.out_offset; });
    size_t index = size_t(it - table_.frames.begin()) - 1;
    size_t done = 0;
    while (done < length && index < table_.frames.size()) {
      const Frame& f = table_.frames[index];
      const uint64_t at = file_offset + done - f.out_offset;
      const size_t n = size_t(std::min<uint64_t>(f.size - at, length - done));
      if (at == 0 && n == f.size) {
        if (!Decompress(index, dst + done)) return false;  // a whole frame: straight into the caller's buffer
      } else {
        const uint64_t key = id_ << 24 | uint64_t(index);
        FrameData data = LruGet(key);
        if (!data) {
          auto fresh = std::make_shared<std::vector<uint8_t>>(f.size);
          if (!Decompress(index, fresh->data())) return false;
          data = fresh;
          LruPut(key, data);
        }
        std::memcpy(dst + done, data->data() + at, n);
      }
      done += n;
      ++index;
    }
    *out_bytes_read = done;
    return true;
  }
  bool Write(size_t, const void*, size_t, size_t*) override { return false; }
  bool SetLength(size_t) override { return false; }
  void Flush() override {}

 private:
  bool Decompress(size_t index, uint8_t* dst) {
    thread_local ZSTD_DCtx* dctx = nullptr;
    thread_local std::vector<uint8_t> packed;
    const Frame& f = table_.frames[index];
    if (!dctx && !(dctx = ZSTD_createDCtx())) return false;
    packed.resize(f.compressed);
    size_t got = 0;
    const char* error = nullptr;
    if (!raw_->Read(f.offset, packed.data(), f.compressed, &got) || got != f.compressed) {
      error = "read failed";
    } else {
      const size_t r = ZSTD_decompressDCtx(dctx, dst, f.size, packed.data(), f.compressed);
      if (ZSTD_isError(r))
        error = ZSTD_getErrorName(r);
      else if (r != f.size)
        error = "wrong size";
    }
    if (error && !logged_.exchange(true))
      REXFS_ERROR("[zst] {}: frame {} of {} unreadable ({}): the file is damaged; the boot menu's repack makes it "
                  "again from the original",
                  rex::path_to_utf8(path()), index, table_.frames.size(), error);
    return !error;
  }

  std::unique_ptr<FileHandle> raw_;
  Table table_;
  uint64_t id_;
  std::atomic<bool> logged_{false};
};
#endif  // REX_ZST_ARCHIVES

}  // namespace

bool Enabled() { return REX_ZST_ARCHIVES && REXCVAR_GET(vfs_zst_archives); }

std::vector<uint8_t> MetaFrame(const Meta& meta) {
  std::vector<uint8_t> v;
  v.reserve(kMetaFrameBytes);
  Put32(v, kSkippableMagic);
  Put32(v, uint32_t(kMetaFrameBytes - 8));
  Put32(v, kMetaTag);
  Put32(v, kMetaVersion);
  Put64(v, meta.source_size);
  Put64(v, meta.source_hash);
  return v;
}

std::vector<uint8_t> SeekTable(const std::vector<std::pair<uint32_t, uint32_t>>& entries) {
  std::vector<uint8_t> v;
  v.reserve(8 + entries.size() * 8 + 9);
  Put32(v, kSeekTableMagic);
  Put32(v, uint32_t(entries.size() * 8 + 9));
  for (const auto& e : entries) {
    Put32(v, e.first);
    Put32(v, e.second);
  }
  Put32(v, uint32_t(entries.size()));
  v.push_back(0);  // no checksums in the table (the frames carry zstd's own)
  Put32(v, kSeekableMagic);
  return v;
}

uint64_t SourceHash(const uint8_t* data, size_t size) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (size_t i = 0, n = std::min(size, kSourceHashBytes); i < n; ++i) {
    h ^= data[i];
    h *= 0x100000001b3ull;
  }
  return h;
}

bool ParseTable(const ReadFn& read, uint64_t file_size, Table* out, std::string* why) {
  auto fail = [&](const char* reason) {
    *why = reason;
    return false;
  };
  if (file_size < kMetaFrameBytes + 8 + 8 + 9) return fail("too short");
  uint8_t foot[9];
  if (!read(file_size - 9, foot, 9)) return fail("unreadable");
  const uint32_t count = Get32(foot);
  if (Get32(foot + 5) != kSeekableMagic) return fail("no seek table (unfinished?)");
  if (foot[4] & 0x7F) return fail("unknown seek table descriptor");
  const uint64_t entry = (foot[4] & 0x80) ? 12 : 8;
  if (count < 2 || uint64_t(count) * entry + 17 > file_size) return fail("bad frame count");
  const uint64_t table_bytes = 8 + uint64_t(count) * entry + 9;
  std::vector<uint8_t> table(size_t(table_bytes - 9));
  if (!read(file_size - table_bytes, table.data(), table.size())) return fail("unreadable");
  if (Get32(table.data()) != kSeekTableMagic || Get32(table.data() + 4) != uint32_t(count * entry + 9))
    return fail("bad seek table header");
  uint8_t meta[kMetaFrameBytes];
  if (!read(0, meta, sizeof(meta))) return fail("unreadable");
  if (Get32(meta) != kSkippableMagic || Get32(meta + 4) != kMetaFrameBytes - 8 || Get32(meta + 8) != kMetaTag ||
      Get32(meta + 12) != kMetaVersion)
    return fail("no MF2Z metadata frame");
  Table t;
  t.meta.source_size = Get64(meta + 16);
  t.meta.source_hash = Get64(meta + 24);
  t.file_size = file_size;
  const uint8_t* e = table.data() + 8;
  if (Get32(e) != kMetaFrameBytes || Get32(e + 4) != 0) return fail("the metadata frame is not the table's first");
  uint64_t offset = kMetaFrameBytes, out_offset = 0;
  t.frames.reserve(count - 1);
  for (uint32_t i = 1; i < count; ++i) {
    const uint8_t* p = e + i * entry;
    const uint32_t compressed = Get32(p), size = Get32(p + 4);
    if (!compressed || !size || size > 64u * 1024 * 1024) return fail("bad frame entry");
    t.frames.push_back({offset, compressed, out_offset, size});
    offset += compressed;
    out_offset += size;
  }
  if (offset + table_bytes != file_size) return fail("frame sizes do not add up to the file");
  t.size = out_offset;
  *out = std::move(t);
  return true;
}

std::string ServedName(std::string_view zst_name) {
  if (!EndsWithNoCase(zst_name, kSuffix)) return {};
  const std::string_view served = zst_name.substr(0, zst_name.size() - std::strlen(kSuffix));
  if (served.size() <= std::strlen(kServedSuffix) || !EndsWithNoCase(served, kServedSuffix)) return {};
  return std::string(served);
}

void SetSizeCachePath(const std::filesystem::path& path) {
  std::lock_guard lock(g_cache_mutex);
  if (g_cache_path.empty()) g_cache_path = path;
}

void SaveSizeCache() {
  std::lock_guard lock(g_cache_mutex);
  if (!g_cache_dirty || g_cache_path.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(g_cache_path.parent_path(), ec);
  auto temporary = g_cache_path;
  temporary += ".tmp";
  FILE* f = rex::filesystem::OpenFile(temporary, "wb");
  if (!f) return;
  bool ok = true;
  for (const auto& [path, e] : g_cache)
    ok = ok && std::fprintf(f, "%u %llu %llu %s\n", e.valid ? 1u : 0u, (unsigned long long)e.zst_size,
                            (unsigned long long)e.size, path.c_str()) > 0;
  ok = std::fclose(f) == 0 && ok;
  if (!ok) {
    std::filesystem::remove(temporary, ec);
    return;
  }
  std::filesystem::rename(temporary, g_cache_path, ec);
  if (ec) {  // Horizon (like Windows) does not replace a file by renaming
    std::filesystem::remove(g_cache_path, ec);
    std::filesystem::rename(temporary, g_cache_path, ec);
  }
  if (!ec) g_cache_dirty = false;
}

bool ServedSize(const std::filesystem::path& zst_path, uint64_t zst_size, uint64_t* out_size) {
  const std::string key = rex::path_to_utf8(zst_path);
  {
    std::lock_guard lock(g_cache_mutex);
    LoadCacheLocked();
    auto it = g_cache.find(key);
    if (it != g_cache.end() && it->second.zst_size == zst_size) {
      *out_size = it->second.size;
      return it->second.valid;
    }
  }
  Table t;
  std::string why = "could not open";
  bool valid = false;
  if (auto raw = FileHandle::OpenExisting(zst_path, FileAccess::kFileReadData)) {
    valid = ParseTable(
        [&](uint64_t at, void* dst, size_t n) {
          size_t got = 0;
          return raw->Read(size_t(at), dst, n, &got) && got == n;
        },
        zst_size, &t, &why);
  }
  if (!valid)
    REXFS_WARN("[zst] {} is not a usable archive copy ({}): left as it is listed", key, why);
  std::lock_guard lock(g_cache_mutex);
  g_cache[key] = {zst_size, valid ? t.size : 0, valid};
  g_cache_dirty = true;
  *out_size = valid ? t.size : 0;
  return valid;
}

void MapListing(const std::filesystem::path& dir, std::vector<FileInfo>& infos) {
  if (!Enabled()) return;
  std::vector<size_t> drop;
  for (size_t i = 0; i < infos.size(); ++i) {
    FileInfo& c = infos[i];
    if (c.type != FileInfo::Type::kFile) continue;
    const std::string served = ServedName(rex::path_to_utf8(c.name));
    if (served.empty()) continue;
    uint64_t size = 0;
    if (!ServedSize(dir / c.name, c.total_size, &size)) continue;
    FileInfo* original = nullptr;
    for (FileInfo& o : infos)
      if (&o != &c && o.type == FileInfo::Type::kFile && rex::string::utf8_equal_case(rex::path_to_utf8(o.name), served))
        original = &o;
    if (original) {
      original->total_size = size_t(size);
      original->zst_served = true;
      drop.push_back(i);
    } else {
      c.name = rex::to_path(served);
      c.total_size = size_t(size);
      c.zst_served = true;
    }
  }
  for (size_t k = drop.size(); k-- > 0;) infos.erase(infos.begin() + ptrdiff_t(drop[k]));
}

std::unique_ptr<FileHandle> Open(const std::filesystem::path& zst_path, uint64_t* out_size) {
#if !REX_ZST_ARCHIVES
  (void)zst_path;
  (void)out_size;
  return nullptr;
#else
  FileInfo info;
  if (!GetInfo(zst_path, &info) || info.type != FileInfo::Type::kFile) return nullptr;
  auto raw = FileHandle::OpenExisting(zst_path, FileAccess::kFileReadData);
  if (!raw) return nullptr;
  Table t;
  std::string why;
  if (!ParseTable(
          [&](uint64_t at, void* dst, size_t n) {
            size_t got = 0;
            return raw->Read(size_t(at), dst, n, &got) && got == n;
          },
          info.total_size, &t, &why)) {
    REXFS_ERROR("[zst] {}: not a usable archive copy ({})", rex::path_to_utf8(zst_path), why);
    return nullptr;
  }
  *out_size = t.size;
  return std::make_unique<ZstHandle>(zst_path, std::move(raw), std::move(t));
#endif
}

}  // namespace rex::filesystem::zst_archive
