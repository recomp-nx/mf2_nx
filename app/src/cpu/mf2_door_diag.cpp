// mf2_nx (2026-12-16, mf2_diag_doors; the user: double doors' left leaves drawn open until something touches them, at
// the square of "Stary kraj" and further; right in Xenia Canary): the doors' objects, for diagnostics.
//
// C_Door (entity type 38, "C_Door"; its factory sub_8822ED68 allocates 920 bytes and constructs with sub_88229AB8, vtable
// 0x88008918; its data from sub_881D3418: AutomaticOpen +248, AutomaticClose +249, PhysicalOpen +242, PhysicalClose
// +243, ClosedMagnitude +244, Disabled +240, ClosesPortal +241, ActionRadius +256, Locked +260, ...; the save game's
// DOOR_FLAGS +248, DOOR_ANGLE +252, DOOR_HP +36). With the cvar (seconds between looks, 0 = off): every door made is
// remembered; a thread of its own then logs, every that many seconds, each door still a C_Door (its vtable), its 920
// bytes the first time and after that the 4-byte words that changed ([doors] lines: word offset, old, new).
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <fmt/format.h>

#include "renut_engine/gpu/mf2_renut_tuning.h"  // StartLongLivedThread (std::thread is not on the Switch's runtime)

REXCVAR_DEFINE_INT32(mf2_diag_doors, 0, "Game/Diagnostics",
                     "Diagnostic (2026-12-16): every this many seconds the doors' objects (C_Door) logged, their "
                     "changes after the first time ([doors]); 0 = off")
    .range(0, 600)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_88229AB8);  // C_Door's constructor

namespace {

constexpr uint32_t kDoorVtable = 0x88008918;
constexpr uint32_t kDoorBytes = 920;

std::mutex g_mutex;
std::vector<uint32_t> g_doors;
std::map<uint32_t, std::vector<uint32_t>> g_seen;  // door -> its words at the last look
uint8_t *g_base = nullptr;
int g_seconds = 0;

uint32_t Word(const uint8_t *base, uint32_t ea) {
  uint32_t v;
  std::memcpy(&v, base + ea, 4);
  return __builtin_bswap32(v);
}

void Look(int round) {
  std::vector<uint32_t> doors;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    doors = g_doors;
  }
  uint32_t alive = 0;
  for (const uint32_t door : doors) {
    if (Word(g_base, door) != kDoorVtable)
      continue;
    ++alive;
    std::vector<uint32_t> now(kDoorBytes / 4);
    for (uint32_t i = 0; i < now.size(); ++i)
      now[i] = Word(g_base, door + i * 4);
    auto &seen = g_seen[door];
    if (seen.empty()) {
      for (uint32_t row = 0; row < now.size(); row += 16) {
        std::string line;
        for (uint32_t i = row; i < std::min<uint32_t>(row + 16, uint32_t(now.size())); ++i)
          line += fmt::format(" {:08X}", now[i]);
        REXLOG_INFO("[doors] {:08X} +{:03X}:{}", door, row * 4, line);
      }
    } else {
      std::string line;
      for (uint32_t i = 0; i < now.size(); ++i)
        if (now[i] != seen[i])
          line += fmt::format(" +{:03X} {:08X}->{:08X}", i * 4, seen[i], now[i]);
      if (!line.empty())
        REXLOG_INFO("[doors] {:08X} changed:{}", door, line);
    }
    seen = std::move(now);
  }
  REXLOG_INFO("[doors] look {}: {} doors made, {} still doors", round, doors.size(), alive);
}

void Watch() {
  for (int round = 1;; ++round) {
    std::this_thread::sleep_for(std::chrono::seconds(g_seconds));
    Look(round);
  }
}

}  // namespace

extern "C" REX_FUNC(sub_88229AB8) {
  static const int seconds = REXCVAR_GET(mf2_diag_doors);
  const uint32_t door = ctx.r3.u32;
  __imp__sub_88229AB8(ctx, base);
  if (!seconds)
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_base) {
    g_base = base;
    g_seconds = seconds;
    mf2::renut_gpu::StartLongLivedThread(Watch, 64 << 10);
  }
  g_doors.push_back(door);
}
