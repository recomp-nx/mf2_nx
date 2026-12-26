// mf2 (2026-10-21): the Xbox 360 shader containers in the game's files, found on the console (the C++ port of
// tools/mf2_scan_shaders.py, its contiguous containers: all 18,791 the PC scan found were). Every 0x102A110x header
// in the files' raw bytes and in every zlib stream in them whose physical part follows it as well-formed microcode.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace renut::nxs {

struct ScanStats {
  std::atomic<uint64_t> bytes{0};         // of the file scanned so far (raw bytes, not the streams' output)
  std::atomic<uint64_t> streams{0};       // zlib streams inflated
  std::atomic<uint64_t> headers{0};       // well-formed headers
  std::atomic<uint64_t> containers{0};    // headers with their physical part next to them
};

// The part of a file one job scans: the headers and zlib streams starting in [begin, end).
constexpr uint64_t kScanChunk = 32ull << 20;

// Called for each container found (big-endian, virtual part then physical part); from the scanning thread.
using ContainerSink = std::function<void(const uint8_t *container, size_t size)>;

// Scans path[begin, end). False when the file cannot be read. 'cancel' set stops it early (returns false).
bool ScanFileRange(const std::string &path, uint64_t begin, uint64_t end, const ContainerSink &sink, ScanStats &stats,
                   const std::atomic<bool> *cancel = nullptr);

// mf2 (2026-10-21): a whole file in memory (one card operation, 32 MB reads), then its 32 MB ranges scanned
// there by every thread (a stream is inflated from memory to its end: nothing is read twice). kNoMemory: no block
// that large (nothing read; scan it with ScanFileRange instead).
enum class ScanResult { kOk, kUnreadable, kNoMemory, kCancelled };
ScanResult LoadWholeFile(const std::string &path, std::shared_ptr<const uint8_t> &data, uint64_t &size,
                         const std::atomic<bool> *cancel = nullptr);
ScanResult LoadWholeFileInto(const std::string &path, uint8_t *mem, uint64_t size,
                             const std::atomic<bool> *cancel = nullptr);
// mf2 (2026-11-10): a piece of a file in memory. LoadPiece reads file[at, at + n). ScanPiece scans
// [begin, end) of the file with data = file[piece_at, piece_at + data_len) in memory: data_len should reach past the
// piece's end by a margin (a raw container's 1.1 MB at most); a stream past data_len goes on from the file.
ScanResult LoadPiece(const std::string &path, uint64_t at, uint8_t *mem, size_t n,
                     const std::atomic<bool> *cancel = nullptr);
bool ScanPiece(const std::string &path, uint64_t file_size, uint64_t piece_at, const uint8_t *data, size_t data_len,
               uint64_t begin, uint64_t end, const ContainerSink &sink, ScanStats &stats,
               const std::atomic<bool> *cancel = nullptr);
bool ScanLoaded(const uint8_t *data, uint64_t size, uint64_t begin, uint64_t end, const ContainerSink &sink,
                ScanStats &stats, const std::atomic<bool> *cancel = nullptr);

// mf2_nx (2026-12-13): Mafia II's shaders live in one file, shaders/ShaderCache.sc (the release DLL reads it:
// sub_88739BE8 the "RCSC" header, sub_88720660 its "RDSC" block, sub_88733B30 the "SBSC" block):
//   "RCSC" u32 version 1, u32 n; "RDSC" block of n bytes: plain containers (87), found by the raw scan above;
//   "SBSC" u16 version 0x3A, u16 0, u32 0x1C, u32 0xA, 8 bytes; u32 n1, n1 x 32 bytes; u32 n2, n2 x 16 bytes;
//   u32 c, c x (12 bytes with a u32 count k at +4, then k x 4 bytes); u32 size, then the pack (sub_88776F18):
//   u32 size - 4, u32 0x01000000, u32 data size, u32 model size, u32 entries, entries x u32 offsets, the entries' bits, the
//   model: u32 0x01000000, u32 hash, u32 the end symbol, u32 codes, 32 x (u32 count, u32 first code) for the code lengths
//   1-32, codes x (u32 code, u32 symbol), the symbols (u32 length, the bytes).
// Each entry is static-Huffman coded (sub_887789C8): bits from the first byte's lowest up, a code's first bit its
// lowest; each symbol's bytes appended until the end symbol. The entries come in pairs: 2k the container's physical
// part, 2k + 1 the header the game passes to XGRegister*Shader: 40 bytes before a 0x102A1100 container's virtual
// part (4,645 of them), 872 before a 0x102A1101's (2,356), the virtual part's sizes those of the two parts (the
// release's sub_8877D7A8 decodes index and index + 1 so). Checked on the EN-DE-IT release with a PC decoder: 14,002
// entries, each ends with the end symbol, 7,001 pairs, all with matching sizes.
// The pre-pass reads this file only: no other file of Mafia II has shaders.
bool IsShaderCacheFile(const std::string &path);
// The ranges a job takes of this file (the pairs whose physical part's bits start in the range), so that several
// threads translate its shaders.
constexpr uint64_t kShaderCacheRange = 256ull << 10;
// The containers of [begin, end) of the file: the RDSC block's in the range holding its start, the pairs whose
// physical part starts in it. data: the whole file (null, or data_len short of the file: read from the card here).
// False when the file is not one this reader knows.
bool ScanShaderCache(const std::string &path, uint64_t file_size, const uint8_t *data, size_t data_len,
                     uint64_t begin, uint64_t end, const ContainerSink &sink, ScanStats &stats,
                     const std::atomic<bool> *cancel = nullptr);

}  // namespace renut::nxs
