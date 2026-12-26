// mf2_nx (2026-12-14, mf2_switch_controller): the Controls screen's controller as a Switch Pro Controller.
//
// The screen (/config/gui/ScreenLayouts/ControlsGamepad in base/sds*/gui/gui-main.sds) draws /maps/gui/Controller.dds
// (gui.sds, 512x512 DXT5, one level: a picture of the 360's pad) and lines from its labels to the pad's buttons (dock
// panels of an L-shaped line and a spacer). The picture is the user's (a Switch Pro Controller,
// tools/switch_controller/pro_controller.png), put in at Renut's upload of Controller.dds (found by the XXH3 of its data
// in the forms it can have in guest memory: the blocks decoded, replaced and encoded again, cpu/mf2_dxt5.h). The layout's
// widgets (the picture's widget, the lines' panels, spacers and lines, the face buttons' labels) are moved as the SDS
// block holding them is decompressed (cpu/mf2_native_zlib.cpp): each value is a 6-character string ("0.3521") changed in
// place, and only where a widget's four old values (position x, y, size x, y) are all found. The new values, and the
// picture, come from tools/switch_controller.py (mf2_switch_controller.inc). The face buttons by letter (the SDK's
// default mapping): their labels change places so the lines do not cross (X on top, then A, B, Y).
#include "cpu/mf2_switch_controller.h"

#include "cpu/mf2_dxt5.h"
#include "cpu/mf2_lang_pack.h"  // DecodePng

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/xmemory.h>

#include <xxhash.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

REXCVAR_DEFINE_BOOL(mf2_switch_controller, true, "Game/Enhancements",
                    "The Controls screen shows a Switch Pro Controller (its picture and its labels' lines on its "
                    "buttons) instead of the Xbox 360's pad")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DECLARE(bool, log_diagnostics);

namespace mf2 {
namespace {

#include "cpu/mf2_switch_controller.inc"

constexpr uint32_t kFmtDxt5 = 20;  // GpuTextureFormat::FmtDXT4_5
constexpr size_t kTexBytes = size_t(kControllerTexSize / 4) * (kControllerTexSize / 4) * 16;

// Controller.dds's 256 KB in guest memory: as in the file (big-endian words) or with its words swapped, linear or in the
// 360's tiled order (XXH3 of the release's gui.sds data; tools as for the GUI atlas).
struct Form {
  uint64_t hash;
  bool tiled, be_words;
  const char *name;
};
constexpr Form kForms[] = {
    {0xCA775CFC5F4ED54Eull, false, true, "linear"},
    {0xFF9E57E46D7200CEull, true, true, "tiled"},
    {0x29DD0E36DD9E422Full, false, false, "linear, little-endian words"},
    {0x6344C13660FBD58Full, true, false, "tiled, little-endian words"},
};

std::mutex g_tex_mutex;

bool Printable(uint8_t c) { return c >= 0x20 && c < 0x7F; }

// The game's SDS loader inflates gui-main.sds's 16 KB blocks in pieces, each with a stream of its own, all on its
// thread, and takes each piece's bytes before it inflates the next (the console: a value written into the piece before
// came too late). So a value is changed while its bytes are in the newest piece; the last 2 KB before it (a copy) are
// only read, for the widget's name and the tokens before the value. A value cut by the boundary between two pieces gets
// its part in the newest piece written, which is right only where its part before is the same in the old and the new
// value (most share "0.0" or "0.3"; one that does not is logged). Per thread: the layout's pass (the pieces still to
// look in since its name, each widget's four values: 0 to do, 1 done, 2 failed).
struct ThreadState {
  std::vector<uint8_t> hist;
  std::vector<uint32_t> hist_ea;
  uint32_t pieces_left = 0;
  uint8_t field[std::size(kLayoutChanges)][4] = {};
};
thread_local ThreadState t_state;

// The widget whose name is at 'at' in 'win' (the copy, then the newest piece from 'fresh' on): each of its four values
// seen (position x, y, then size x, y, before the next widget) is changed where it can be. false: not this widget (a
// value that is neither the old nor the new one).
bool PatchWidget(std::vector<uint8_t> &win, const std::vector<uint32_t> &ea, size_t fresh, size_t at, size_t widget,
                 uint8_t *base) {
  const LayoutChange &c = kLayoutChanges[widget];
  uint8_t *state = t_state.field[widget];
  struct Token {
    size_t at, len;
    bool complete;
  };
  std::vector<Token> toks;
  size_t i = at + std::strlen(c.widget);
  const size_t limit = std::min(win.size(), at + 2048);
  while (i < limit && toks.size() < 96) {
    if (!Printable(win[i])) {
      ++i;
      continue;
    }
    const size_t s = i;
    while (i < limit && Printable(win[i]))
      ++i;
    toks.push_back({s, i - s, i < win.size()});
  }
  auto is = [&](size_t k, const char *t) {
    return k < toks.size() && toks[k].complete && toks[k].len == std::strlen(t) &&
           std::memcmp(win.data() + toks[k].at, t, toks[k].len) == 0;
  };
  int found = 0;
  for (size_t k = 0; k < toks.size() && found < 4; ++k) {
    if (is(k, "widget"))
      break;
    if (!((found == 0 && is(k, "position")) || (found == 2 && is(k, "size"))))
      continue;
    if (!is(k + 1, "x"))
      return true;  // the rest not here yet
    for (int half = 0; half < 2; ++half) {
      const size_t vk = k + 2 + size_t(half) * 2;
      if (half == 1 && !is(k + 3, "y"))
        return true;
      // A value at the end of the newest piece counts when it has its six characters (each value has six).
      if (vk >= toks.size() || toks[vk].len != 6)
        return true;
      const int f = found + half;
      const uint8_t *v = win.data() + toks[vk].at;
      if (state[f] == 0) {
        if (std::memcmp(v, c.new_values[f], 6) == 0) {
          state[f] = 1;
        } else if (std::memcmp(v, c.old_values[f], 6) == 0) {
          bool ok = true;
          for (int b = 0; b < 6; ++b)
            ok = ok && (toks[vk].at + size_t(b) >= fresh || v[b] == uint8_t(c.new_values[f][b]));
          if (ok) {
            for (int b = 0; b < 6; ++b) {
              const size_t w = toks[vk].at + size_t(b);
              if (w >= fresh) {
                win[w] = uint8_t(c.new_values[f][b]);
                base[ea[w]] = uint8_t(c.new_values[f][b]);
                rex::memory::MarkStoreCardsAt(base, ea[w], 1);
              }
            }
            state[f] = 1;
          } else {
            state[f] = 2;
          }
        } else if (found == 0 && half == 0) {
          return false;  // another widget of this name
        }
      }
    }
    found += 2;
    k += 4;
  }
  return true;
}

}  // namespace

bool SwitchControllerActive() {
  static const bool on = REXCVAR_GET(mf2_switch_controller);
  return on;
}

void SwitchControllerPatch(uint8_t *data, uint32_t format, uint32_t width, uint32_t height, bool tiled,
                           uint32_t pitch_texels) {
  if (!SwitchControllerActive() || format != kFmtDxt5 || width != kControllerTexSize ||
      height != kControllerTexSize || (!tiled && pitch_texels != kControllerTexSize))
    return;
  const uint64_t hash = XXH3_64bits(data, kTexBytes);
  const Form *form = nullptr;
  for (const Form &f : kForms)
    if (f.hash == hash && f.tiled == tiled)
      form = &f;
  if (!form)
    return;
  std::lock_guard<std::mutex> lock(g_tex_mutex);
  static std::vector<uint8_t> picture;
  static bool tried = false;
  if (!tried) {
    tried = true;
    int w = 0, h = 0;
    if (!DecodePng(std::vector<uint8_t>(kControllerPng, kControllerPng + sizeof(kControllerPng)), w, h, picture) ||
        w != int(kControllerTexSize) || h != int(kControllerTexSize)) {
      picture.clear();
      REXLOG_ERROR("[controller] the built-in controller picture could not be read");
    }
  }
  if (picture.empty())
    return;
  const mf2::dxt5::Rect rect{0, 0, kControllerTexSize, kControllerTexSize, 0, 0};
  const uint32_t blocks_wide = kControllerTexSize / 4;
  const mf2::dxt5::GuestSurface surface{data, blocks_wide, blocks_wide, blocks_wide, form->tiled, form->be_words};
  const size_t blocks = mf2::dxt5::DrawRects(surface, &rect, 1, picture.data(), kControllerTexSize);
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true))
    REXLOG_INFO("[controller] Controller.dds ({}): the Switch Pro Controller's picture ({} blocks)", form->name,
                blocks);
}

void SwitchControllerLayoutPatch(uint8_t *base, uint32_t strm, uint32_t ea, uint32_t len) {
  if (!SwitchControllerActive() || !len)
    return;
  (void)strm;
  ThreadState &st = t_state;
  const size_t fresh = st.hist.size();
  std::vector<uint8_t> win(st.hist);
  std::vector<uint32_t> win_ea(st.hist_ea);
  win.insert(win.end(), base + ea, base + ea + len);
  for (uint32_t k = 0; k < len; ++k)
    win_ea.push_back(ea + k);
  static const char kMarker[] = "ScreenLayouts/ControlsGamepad";
  if (!st.pieces_left && std::search(win.begin(), win.end(), kMarker, kMarker + sizeof(kMarker) - 1) != win.end()) {
    st.pieces_left = 256;  // the layout's widgets follow its name over ~140 KB, in pieces of 1-16 KB
    std::memset(st.field, 0, sizeof(st.field));
  }
  if (st.pieces_left) {
    --st.pieces_left;
    for (size_t c = 0; c < std::size(kLayoutChanges); ++c) {
      const uint8_t *f = st.field[c];
      if (f[0] && f[1] && f[2] && f[3])
        continue;
      const char *name = kLayoutChanges[c].widget;
      const size_t n = std::strlen(name);
      for (auto p = win.begin(); (p = std::search(p, win.end(), name, name + n)) != win.end(); p += n) {
        const size_t at = size_t(p - win.begin());
        // The whole token: not a part of a longer name ("gb_empty" in "gb_empty01").
        if ((at > 0 && Printable(win[at - 1])) || at + n >= win.size() || Printable(win[at + n]))
          continue;
        if (PatchWidget(win, win_ea, fresh, at, c, base))
          break;
      }
    }
    size_t done = 0, failed = 0;
    std::string missing;
    for (size_t c = 0; c < std::size(kLayoutChanges); ++c) {
      const uint8_t *f = st.field[c];
      const bool all = f[0] == 1 && f[1] == 1 && f[2] == 1 && f[3] == 1;
      const bool bad = f[0] == 2 || f[1] == 2 || f[2] == 2 || f[3] == 2;
      done += all;
      failed += bad;
      if (!all)
        missing += std::string(missing.empty() ? "" : ", ") + kLayoutChanges[c].widget + (bad ? " (cut)" : "");
    }
    if (done + failed == std::size(kLayoutChanges) || !st.pieces_left) {
      static std::atomic<uint32_t> logs{0};
      if (logs.fetch_add(1) < 6)
        REXLOG_INFO("[controller] the Controls screen's layout: {} of {} widgets moved for the Pro Controller{}{}",
                    done, std::size(kLayoutChanges), missing.empty() ? "" : "; not: ", missing);
      st.pieces_left = 0;
    }
  }
  // The last 2 KB for the next piece.
  const size_t keep = std::min<size_t>(2048, win.size());
  st.hist.assign(win.end() - keep, win.end());
  st.hist_ea.assign(win_ea.end() - keep, win_ea.end());
}

}  // namespace mf2
