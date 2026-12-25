/**
 * mf2_nx (2026-12-15): game archives served from seekable zstd copies.
 *
 * The boot menu's repack (app nx_shaders/archive_repack.h) writes x.sds.zst beside every x.sds: the archive rebuilt
 * with its blocks stored (the game's reader copies instead of inflating), cut into independent zstd frames of
 * kFrameSize bytes of output (level 3, each with zstd's content checksum). The file layer then serves x.sds from
 * x.sds.zst: a directory listing that has x.sds.zst shows x.sds at the rebuilt archive's size (whether the original is
 * there or not, MapListing), and opening it reads the frames a read needs (Open). The original stays untouched; the
 * menu offers to delete the originals once they are all repacked.
 *
 * The .zst file, all integers little-endian:
 *   a skippable frame (magic kSkippableMagic, size 24): kMetaTag, kMetaVersion, the source's size (u64) and SourceHash
 *     of the source (u64): what the copy was made from;
 *   the data frames (ordinary zstd frames, independent, kFrameSize of output each, the last one shorter);
 *   the seek table in zstd's seekable format: a skippable frame (magic kSeekTableMagic) with one (compressed size u32,
 *     decompressed size u32) per frame (the metadata frame first, decompressed size 0), then the frame count (u32),
 *     the descriptor (u8, 0: no checksums in the table) and kSeekableMagic.
 * So `zstd -d x.sds.zst` (skippable frames are skipped) and the seekable format's own reader both take it as it is.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rex::filesystem {

class FileHandle;
struct FileInfo;

namespace zst_archive {

constexpr uint32_t kSkippableMagic = 0x184D2A50u;  // the first of zstd's 16 skippable frame magics
constexpr uint32_t kSeekTableMagic = 0x184D2A5Eu;  // the seekable format's seek table frame
constexpr uint32_t kSeekableMagic = 0x8F92EAB1u;   // the seek table's last four bytes
constexpr uint32_t kMetaTag = 0x5A32464Du;         // "MF2Z"
constexpr uint32_t kMetaVersion = 1;
constexpr size_t kMetaFrameBytes = 8 + 24;
constexpr uint32_t kFrameSize = 1u << 20;
constexpr size_t kSourceHashBytes = 64 * 1024;
constexpr const char* kSuffix = ".zst";
constexpr const char* kServedSuffix = ".sds";  // the only files repacked: Mafia II's SDS archives

struct Meta {
  uint64_t source_size = 0;
  uint64_t source_hash = 0;
};

struct Frame {
  uint64_t offset = 0;      // in the .zst
  uint32_t compressed = 0;  // its bytes there
  uint64_t out_offset = 0;  // in the served file
  uint32_t size = 0;        // its output
};

struct Table {
  Meta meta;
  std::vector<Frame> frames;  // the data frames
  uint64_t size = 0;          // the served file's size
  uint64_t file_size = 0;     // the .zst's
};

// read(offset, dst, size): all of it or false.
using ReadFn = std::function<bool(uint64_t, void*, size_t)>;

// The metadata and the seek table of a .zst of file_size bytes, checked: the magics, the metadata frame first,
// the frames' sizes adding up to the file. Not the frames' contents (each frame's checksum is checked as it is
// decompressed). False with why set otherwise.
bool ParseTable(const ReadFn& read, uint64_t file_size, Table* out, std::string* why);

// For the writer (the repack).
std::vector<uint8_t> MetaFrame(const Meta& meta);
// entries: (compressed, decompressed) of every frame in the file, the metadata frame's first.
std::vector<uint8_t> SeekTable(const std::vector<std::pair<uint32_t, uint32_t>>& entries);
// FNV-1a 64 of the first kSourceHashBytes of a source (all of a shorter one).
uint64_t SourceHash(const uint8_t* data, size_t size);

// "x.sds.zst" -> "x.sds" (case kept); "" for any other name.
std::string ServedName(std::string_view zst_name);

// The cvar vfs_zst_archives.
bool Enabled();

// The file layer (host_path_*.cpp).
// A handle serving the file x.sds.zst holds; out_size its size. nullptr when the file is missing or not a valid .zst.
std::unique_ptr<FileHandle> Open(const std::filesystem::path& zst_path, uint64_t* out_size);
// A directory's listing as the game is to see it: x.sds.zst becomes x.sds at the served size (zst_served set), and an
// x.sds beside it takes that size and drops the .zst. A .zst that is not valid stays as listed.
void MapListing(const std::filesystem::path& dir, std::vector<FileInfo>& infos);
// The served size of a .zst of zst_size bytes, from the size cache or its table; false when it is not a valid one.
bool ServedSize(const std::filesystem::path& zst_path, uint64_t zst_size, uint64_t* out_size);
// The size cache's file (the first caller's wins) and its writing (when something was added).
void SetSizeCachePath(const std::filesystem::path& path);
void SaveSizeCache();

}  // namespace zst_archive
}  // namespace rex::filesystem
