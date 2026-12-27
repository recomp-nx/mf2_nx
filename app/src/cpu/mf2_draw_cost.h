// mf2_nx (2026-12-26, diagnostic: mf2_diag_draw_cost, off): where the drawing thread's time goes, by what the code is for: the
// game's pass loop, the parts of our own draw, the other renderer work. Spans in ticks of the system counter (52 ns): sums over
// many draws are right, single ones are not. A span inside another is taken out of it (each has its own time only).
#pragma once
#include <cstdint>

namespace mf2::draw_cost {
enum Part : uint32_t {
  kPassLoop,    // sub_88164CC8 less all below
  kTechnique,   // sub_88166B18
  kNode,        // sub_88163F00, an object's constants
  kConstants,   // sub_88164878, 88165760, 88164C30, 881649B8: the parameters into the device
  kMaterial,    // sub_88165928: a material's textures and samplers into the device
  kDraw,        // the device's draw call and DirectDraw less the parts below
  kName, kLookup, kTextures, kGeometry, kFloats, kShared, kTargets, kStreams, kCall,
  kWhole,       // a draw the whole way
  kOther,       // clears, resolves, kicks, the present: queued work run on this thread
  kParts
};
extern bool g_on;
extern uint32_t g_top;  // the part running now
extern uint64_t g_at, g_ticks[kParts], g_count[kParts];
extern const void *g_thread;
inline uint64_t Now() {
  uint64_t t;
  __asm__ __volatile__("mrs %0, cntpct_el0" : "=r"(t));
  return t;
}
inline const void *Self() {
  const void *p;
  __asm__ __volatile__("mrs %0, tpidrro_el0" : "=r"(p));
  return p;
}
// A draw the whole way: why it is no native one (NativeDrawReport's numbers), its shaders, its ticks, how many of them waited
// (render_thread::WaitScope) and how many went by up to each mark of DrawStateLocked (Mark).
constexpr uint32_t kMarks = 10;
extern uint64_t g_mark_at, g_marks[kMarks], g_wait;
extern uint32_t g_reason;
void Whole(uint64_t vs, uint64_t ps, uint64_t ticks);
// A draw without an object (reason 2) that went the whole way: what kept it from leaving one (DrawStateLocked's `why` bits; 16: the
// picture's last pass). 0: it left one.
void First(uint32_t why, uint64_t vs, uint64_t ps);
extern uint64_t g_vs, g_ps;
inline void Mark(uint32_t i) {
  if (g_on && g_top == kWhole) [[unlikely]] {
    const uint64_t t = Now();
    g_marks[i] += t - g_mark_at;
    g_mark_at = t;
  }
}
void Frame();  // at the game's Swap: a [draw cost] line every 300 frames

class Span {
public:
  explicit Span(Part p) {
    if (!g_on) [[likely]]
      return;
    Enter(p);
  }
  ~Span() {
    if (on_) [[unlikely]] {
      const uint64_t t = Now();
      g_ticks[g_top] += t - g_at;
      g_at = t;
      g_top = before_;
    }
  }
  // The span goes on as another part.
  void Next(Part p) {
    if (on_) [[unlikely]] {
      const uint64_t t = Now();
      g_ticks[g_top] += t - g_at;
      g_at = t;
      g_top = p;
      ++g_count[p];
    }
  }
  Span(const Span &) = delete;
  Span &operator=(const Span &) = delete;

private:
  void Enter(Part p);
  bool on_ = false;
  uint32_t before_ = 0;
};
}  // namespace mf2::draw_cost
