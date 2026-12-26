// mf2_nx (2026-12-14, mf2_main_menu_no_dlc): the main menu without DOWNLOADABLE CONTENT.
// mf2_nx (2026-12-16, mf2_main_menu_no_back): and without its Back (B).
//
// The main menu's buttons and their events come from /config/gui/Screens/MainMenu/MainMenu (base/sds*/gui/gui-main.sds,
// the same 5875 bytes in every language's pack, PL-CZ-RU's too): a binary XML resource, its strings first, then its
// nodes, each holding its name and its value as offsets into the strings. A button's "activate" event with the action
// menu.visibility shows or hides the button by the id in its value: btnDownloadableContent's is \u3 (shown on the 360),
// btnExit's \u100 (hidden on the 360, as are the PC's other buttons). The DLC button's value is pointed at btnExit's
// string while the SDS block holding it is decompressed (cpu/mf2_native_zlib.cpp), so the menu hides it as it hides
// Exit: the list closes up and the cursor goes from the stories to EXTRAS.
//
// mf2_nx (2026-12-16, the user: the game crashed when B was pressed in the main menu; "if default behavior of game when
// pressing B is to close game, then i don't want that option at all"): the screen's two "cancel" events (B:
// menu.TransitionToStartScreenNotify, then the Startup screen) and btnBack's "use" (the same screen, by its prompt) are
// renamed to "definition" (a string of the same resource, no event of that name exists), so B does nothing there; in
// the port that way back ended the game (its main thread returned: "Execution complete", then a crash in the runtime's
// shutdown). The B prompt (imgB and btnBack in /config/gui/ScreenLayouts/MainMenu, 37840 bytes, the same in every
// pack) is made invisible: their commondata's visible points at the "false" of their own disabled attribute.
//
// The game's pieces are taken before the next one is inflated (the controller's layout), so each
// byte is changed while it is in the newest piece; the 40 bytes before each value (as in the game's file) and the old
// value are checked first.
#include "cpu/mf2_main_menu.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/xmemory.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <vector>

REXCVAR_DEFINE_BOOL(mf2_main_menu_no_dlc, true, "Game/Enhancements",
                    "The main menu has no DOWNLOADABLE CONTENT button (hidden as the 360 hides its Exit button)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_main_menu_no_back, true, "Game/Enhancements",
                    "The main menu has no Back (B): its way back to the start screen ended the game in the port; the B "
                    "prompt is hidden")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace mf2 {
namespace {

// A resource's first bytes: its tag, its name, then "not text" and the format's version.
constexpr char kScreenMarker[] = "\x00\x00\x00\x13"
                                 "UnknownTargetSystem"
                                 "\x01\x00\x00\x00\x25"
                                 "/config/gui/Screens/MainMenu/MainMenu"
                                 "\x00\x04";
constexpr char kLayoutMarker[] = "\x00\x00\x00\x13"
                                 "UnknownTargetSystem"
                                 "\x01\x00\x00\x00\x22"
                                 "/config/gui/ScreenLayouts/MainMenu"
                                 "\x00\x04";

bool NoDlc() {
  static const bool on = REXCVAR_GET(mf2_main_menu_no_dlc);
  return on;
}
bool NoBack() {
  static const bool on = REXCVAR_GET(mf2_main_menu_no_back);
  return on;
}

// One 4-byte value (a string offset) of a resource, from its first byte.
struct Edit {
  uint32_t at;
  uint8_t old_value[4], new_value[4];
  uint8_t context[40];  // the 40 bytes before it in the game's file
  bool (*on)();
  const char *what, *done;  // for the log
};

constexpr Edit kScreenEdits[] = {
    // Node 30, btnDownloadableContent's "activate": "\u3" -> "\u100" (btnExit's). The context: node 29 (its "use")
    // and node 30's name.
    {0x1307,
     {0x00, 0x00, 0x07, 0x20},
     {0x00, 0x00, 0x0B, 0x14},
     {0x00, 0x00, 0x06, 0x79, 0x00, 0x00, 0x06, 0xCC, 0x00, 0x00, 0x00, 0x1D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02,
      0x00, 0x00, 0x06, 0x85, 0x00, 0x00, 0x06, 0x94, 0x00, 0x00, 0x06, 0xA9, 0x00, 0x00, 0x06, 0xBB, 0x00, 0x00, 0x06, 0xE8},
     NoDlc, "DOWNLOADABLE CONTENT", "hidden (its visibility id 3 -> 100, as Exit's)"},
    // Node 10, the screen's first "cancel" (menu.TransitionToStartScreenNotify): its name -> "definition".
    {0x1037,
     {0x00, 0x00, 0x00, 0xFC},
     {0x00, 0x00, 0x00, 0x29},
     {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xED, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x04,
      0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x0B, 0x00, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x0D, 0x00, 0x00, 0x00, 0x00},
     NoBack, "Back (B), its first cancel event", "no longer an event"},
    // Node 11, the second "cancel" (the Startup screen): its name -> "definition".
    {0x1053,
     {0x00, 0x00, 0x01, 0x45},
     {0x00, 0x00, 0x00, 0x29},
     {0x00, 0x00, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x0D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFC, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x0A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x01, 0x0B, 0x00, 0x00, 0x01, 0x1A},
     NoBack, "Back (B), its second cancel event", "no longer an event"},
    // Node 61, btnBack's "use" (the Startup screen): its name -> "definition".
    {0x16CF,
     {0x00, 0x00, 0x0E, 0x8B},
     {0x00, 0x00, 0x00, 0x29},
     {0x00, 0x00, 0x00, 0x3C, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x0E, 0x5F, 0x00, 0x00, 0x0E, 0x6C, 0x00, 0x00, 0x0E, 0x7C,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3C, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x3D, 0x00, 0x00, 0x00, 0x00},
     NoBack, "Back (B), the prompt's use event", "no longer an event"},
};

constexpr Edit kLayoutEdits[] = {
    // Node 192, imgB's commondata: visible "true" -> its disabled's "false".
    {0x7FCC,
     {0x00, 0x00, 0x3A, 0xAA},
     {0x00, 0x00, 0x3A, 0x8C},
     {0x00, 0x00, 0x3A, 0x4A, 0x00, 0x00, 0x3A, 0x5B, 0x00, 0x00, 0x3A, 0x68, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x3A, 0x7B, 0x00, 0x00, 0x3A, 0x8C, 0x00, 0x00, 0x3A, 0x9A},
     NoBack, "Back (B), its button picture", "hidden"},
    // Node 234, btnBack's commondata: visible "true" -> its disabled's "false".
    {0x85CC,
     {0x00, 0x00, 0x45, 0x11},
     {0x00, 0x00, 0x44, 0xF3},
     {0x00, 0x00, 0x00, 0xF5, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x44, 0xCF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xEA,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x44, 0xE2, 0x00, 0x00, 0x44, 0xF3, 0x00, 0x00, 0x45, 0x01},
     NoBack, "Back (B), its prompt's text", "hidden"},
};

struct Resource {
  const char *marker;
  size_t marker_len;
  const Edit *edits;
  size_t count;
};
constexpr Resource kResources[] = {
    {kScreenMarker, sizeof(kScreenMarker) - 1, kScreenEdits, sizeof(kScreenEdits) / sizeof(kScreenEdits[0])},
    {kLayoutMarker, sizeof(kLayoutMarker) - 1, kLayoutEdits, sizeof(kLayoutEdits) / sizeof(kLayoutEdits[0])},
};
constexpr size_t kResourceCount = sizeof(kResources) / sizeof(kResources[0]);
constexpr size_t kMaxEdits = 4;
static_assert(sizeof(kScreenEdits) / sizeof(kScreenEdits[0]) <= kMaxEdits &&
              sizeof(kLayoutEdits) / sizeof(kLayoutEdits[0]) <= kMaxEdits);

struct EditState {
  bool pending = false, context_ok = false;
  uint8_t done[4] = {};
};
// Per thread (each SDS stream is decompressed on one): the bytes so far, the last ones before the newest piece, each
// resource's start once its marker has passed, each edit's state.
struct ThreadState {
  std::vector<uint8_t> hist;
  uint64_t seen = 0;
  uint64_t start[kResourceCount] = {};
  EditState edit[kResourceCount][kMaxEdits];
};
thread_local ThreadState t_menu;

void Log(const Edit &e, const char *what) {
  static std::atomic<uint32_t> logs{0};
  if (logs.fetch_add(1) < 24)
    REXLOG_INFO("[mainmenu] {}: {}", e.what, what);
}

// One edit's bytes in the newest piece ('first': its first byte's stream position; 'win': the bytes before the changes,
// from 'win0' on).
void Apply(const Edit &e, EditState &es, uint64_t start, uint8_t *base, uint32_t ea, uint32_t len, uint64_t first,
           const std::vector<uint8_t> &win, uint64_t win0) {
  const uint64_t value = start + e.at;
  for (uint32_t k = 0; k < 4 && es.pending; ++k) {
    const uint64_t pos = value + k;
    if (es.done[k] || pos >= first + len)
      continue;
    if (pos < first) {  // not seen in its piece (the stream was not one run of pieces)
      es.pending = false;
      Log(e, "its value had gone by; left as it is");
      return;
    }
    if (!es.context_ok) {
      const uint64_t c = start + e.at - sizeof(e.context);
      bool ok = c >= win0;
      for (uint32_t i = 0; ok && i < sizeof(e.context); ++i)
        ok = win[size_t(c + i - win0)] == e.context[i];
      if (!ok) {
        es.pending = false;
        Log(e, "the bytes before its value are not the expected ones; left as it is");
        return;
      }
      es.context_ok = true;
    }
    const uint32_t w = ea + uint32_t(pos - first);
    if (base[w] != e.old_value[k]) {
      es.pending = false;
      Log(e, k < 2 ? "its value is not the expected one; left as it is"
                   : "its value's last bytes are not the expected ones (it may be broken)");
      return;
    }
    if (e.old_value[k] != e.new_value[k]) {
      base[w] = e.new_value[k];
      rex::memory::MarkStoreCardsAt(base, w, 1);
    }
    es.done[k] = 1;
  }
  if (es.pending && es.done[0] && es.done[1] && es.done[2] && es.done[3]) {
    es.pending = false;
    Log(e, e.done);
  }
}

}  // namespace

void MainMenuPatch(uint8_t *base, uint32_t ea, uint32_t len) {
  if ((!NoDlc() && !NoBack()) || !len)
    return;
  ThreadState &st = t_menu;
  const uint64_t first = st.seen;  // the stream position of the newest piece's first byte
  std::vector<uint8_t> win(st.hist);
  win.insert(win.end(), base + ea, base + ea + len);
  const uint64_t win0 = first - st.hist.size();
  for (size_t r = 0; r < kResourceCount; ++r) {
    const Resource &res = kResources[r];
    const auto m = std::search(win.begin(), win.end(), res.marker, res.marker + res.marker_len);
    if (m != win.end()) {
      st.start[r] = win0 + uint64_t(m - win.begin());
      for (size_t i = 0; i < res.count; ++i)
        st.edit[r][i] = EditState{res.edits[i].on(), false, {}};
    }
    for (size_t i = 0; i < res.count; ++i)
      if (st.edit[r][i].pending)
        Apply(res.edits[i], st.edit[r][i], st.start[r], base, ea, len, first, win, win0);
  }
  st.seen += len;
  // The last bytes for the next piece (the marker and the context, each cut by a piece's end).
  const size_t keep = std::min<size_t>(128, win.size());
  st.hist.assign(win.end() - keep, win.end());
}

}  // namespace mf2
