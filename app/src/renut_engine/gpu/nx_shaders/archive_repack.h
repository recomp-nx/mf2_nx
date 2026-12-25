// mf2_nx (2026-12-15): the boot menu's "Game archives" page: the SDS archives repacked as seekable zstd copies
// (x.sds.zst beside x.sds, rex/filesystem/zst_archive.h, which the file layer then reads in place of x.sds), and
// afterwards the copies or the originals deleted if the player wants; never one without the other.
//
// Repack: every archive whose .zst is missing, damaged (any frame not decompressing to its checksum, the table not
// adding up) or made from another file (the original's size or its first 64 KB not the ones recorded) is made again;
// a .zst that checks out is left as it is. Making one: the archive read, rebuilt with every block stored (the zlib
// blocks inflated, the block boundaries and everything else kept; the header's XML offset and hash made again), cut
// into 1 MB frames compressed at zstd level 3 with checksums, written as x.sds.zst.tmp, compared with what was meant
// and checked by decompressing it, then renamed to x.sds.zst. A file that is not an SDS v19 archive is compressed as
// it is. Delete original archives: x.sds deleted where x.sds.zst checks out as made from it. Delete repacked
// archives: x.sds.zst deleted where x.sds is there and is the archive it was made from (its size and first 64 KB
// the ones the copy records); a copy without its original is kept.
// The work runs on three threads (cores 0-2); the card is read or written by one of them at a time.
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace renut::nxs {

class ArchiveRepack {
 public:
  enum class Job { kNone, kRepack, kDeleteCopies, kDeleteOriginals };
  enum class State { kIdle, kRunning, kDone, kNoSpace };

  struct Archive {
    std::string path;  // x.sds
    bool original = false, zst = false;
    uint64_t original_size = 0, zst_size = 0;
  };

  // The archives under roots (every *.sds, and every *.sds.zst without its x.sds): quick, listings only.
  void Scan(const std::vector<std::string> &roots);
  const std::vector<Archive> &archives() const { return archives_; }
  size_t Originals() const;
  size_t Copies() const;  // archives with a .zst (not checked)
  uint64_t OriginalBytes() const;
  size_t Pairs() const;  // archives with both their original and a .zst: what either deletion can delete
  uint64_t PairBytes(bool copies) const;  // their .zst copies' or their originals' size

  // false (state kNoSpace) when the card has too little room for the copies to make.
  bool StartRepack();
  void StartDeleteCopies();
  void StartDeleteOriginals();
  void Cancel();  // the files being worked on are finished, nothing new started
  // The menu's loop: joins the threads once they are done (state kDone).
  void Poll();

  Job job() const { return job_; }
  bool cancelled() const { return cancel_; }
  State state() const { return state_; }
  uint64_t free_bytes() const { return free_bytes_; }
  uint64_t needed_bytes() const { return needed_bytes_; }
  double Seconds() const;
  std::string Current();  // the file a thread started last

  // The counts of the last job.
  std::atomic<size_t> done{0}, kept{0}, made{0}, made_raw{0}, failed{0}, broken{0}, no_original{0}, removed{0},
      not_removed{0};
  std::atomic<uint64_t> bytes_read{0}, bytes_written{0}, bytes_in{0}, bytes_out{0};
  size_t total = 0;

  ~ArchiveRepack();

 private:
  void Run(int thread);
  void Repack(const Archive &a, int thread);
  void DeleteCopy(const Archive &a);
  void DeleteOriginal(const Archive &a, int thread);
  void Start(Job job);
  void Join();

  std::vector<std::string> roots_;
  std::vector<Archive> archives_;
  Job job_ = Job::kNone;
  State state_ = State::kIdle;
  uint64_t free_bytes_ = 0, needed_bytes_ = 0;
  std::atomic<size_t> next_{0};
  std::atomic<int> running_{0};
  std::atomic<bool> cancel_{false};
  uint64_t started_at_ = 0, ended_at_ = 0;
  std::mutex current_mutex_;
  std::string current_;
  struct Threads;
  Threads *threads_ = nullptr;
};

}  // namespace renut::nxs
