// mf2_nx (2026-12-17, mf2_dialog_message_larger; the user: the long text of the chapter's warning bigger, "We will try
// with 0.04", "this should be purely code", no change to the game's archives): the message of the game's simple
// dialogs (a title, a message and the A / B choices) at 0.04 of the screen's height instead of 0.033, in code.
//
// What draws it (runs dlg10-dlg28): the message widget stMessage of /config/gui/ScreenLayouts/SimpleDialog
// has the skin statictext.ControlerItem, and its text is drawn with the font size of the skin's states as the game
// parsed /config/gui/Skins/Default (Futura 0.033), read when it is drawn: the layout's own textformat size (the
// widget's text object +276, set through sub_88631C10) is not what is drawn. ControlerItem is also the skin of the
// Controls screen's labels and the tutorial dialog's message, so that skin stays as it is and the message gets a skin
// of its own:
//   - FA_item, a statictext skin of the same shape that no layout uses (the game's and the DLCs' 146 archives with XML
//     resources), is made ControlerItem's copy at 0.04 in its parsed object, once: margins (+0x40..+0x4C), the three
//     states' colors (+0xB0 / +0xD0 / +0x130) and their parts (+0x1E0) as ControlerItem's, the three states' font size
//     (+0xA8 / +0xC8 / +0x128) 0.04. A parsed skin object: a vtable, +8 the type's name hash ("statictext"), +16 the
//     skin's name hash (FNV-1, 64 bits). Both objects as the skins' walk parsed them (mf2_gui_skins.h: noted by
//     mf2_loading_text.cpp's hook of sub_8865FB30; 2026-12-18, before it a search of the guest's heap, which once in
//     four runs left the message at 0.033). Both are checked against the values of the game's Skins/Default (both
//     language packs) first: anything else, and nothing is changed.
//   - sub_88AA5258 sets up a dialog screen (Simple and Tutorial dialogs alike): it finds its widgets by name into
//     handles of its object (+264 stMessage, +288 countdown, +312 image). A handle's +12 is its widget's base, 8
//     bytes into the widget ([+8] its id: sub_88629508 reads the id as the handle's value; 2026-12-18: its +4 is not
//     the widget in every run, see below). The
//     widget keeps its name's hash at +24 and its skin's at +40, which the drawing looks the skin up by. A simple
//     dialog has a countdown and no image (the tutorial dialog has an image and no countdown): after the original, a
//     simple dialog's stMessage with ControlerItem gets FA_item.
// mf2_diag_dialog_text logs each dialog set up and the skin made ([dialogtext] lines).
//
// mf2_nx (2026-12-18, the user: "Yes", to the fix found for the DLC check's text): the widget was read from the base's
// +4 and taken only when it pointed 8 bytes back, which it does in some runs only (mf2_loading_text.cpp's runs lt4-lt9:
// another heap object or 890D5F00 there); the chapter warning's message was left at 0.033 in 2 runs of 9 (tip3, hl2).
// The widget is the base - 8 (its name and skin at +24 / +40 in every run), as the handle's +8 says it is set.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>

#include "mf2_gui_skins.h"
#include "mf2_once.h"

REXCVAR_DEFINE_BOOL(mf2_dialog_message_larger, true, "Game/Enhancements",
                    "The message of the game's simple dialogs (a warning or a question with A / B) at 0.04 of the "
                    "screen's height, the size of their titles, instead of 0.033 (in code: the game's archives are "
                    "not changed)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_dialog_text, false, "Game/Diagnostics",
                    "mf2_dialog_message_larger: logs each dialog set up and the message's skin made ([dialogtext] "
                    "lines)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_88AA5258);  // a dialog screen's set-up: r3 its object

namespace {

constexpr uint32_t kMessageHandle = 264, kCountdownHandle = 288, kImageHandle = 312;
constexpr uint32_t kWidgetName = 24, kWidgetSkin = 40;  // a widget's name's and skin's hashes

// A name's hash as the game keeps it (FNV-1, 64 bits).
constexpr uint64_t Fnv1(const char *s) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (; *s; ++s)
    h = (h * 0x100000001B3ull) ^ uint8_t(*s);
  return h;
}
constexpr uint64_t kStMessage = Fnv1("stMessage"), kControlerItem = Fnv1("ControlerItem"),
                   kFaItem = Fnv1("FA_item");
static_assert(kStMessage == 0xE2DDCDA7B24E16BDull && kControlerItem == 0x8A27503619ECABE0ull);

inline uint32_t Ld32(const uint8_t *base, uint32_t ea) {
  uint32_t v;
  std::memcpy(&v, base + ea, 4);
  return __builtin_bswap32(v);
}
inline uint64_t Ld64(const uint8_t *base, uint32_t ea) {
  uint64_t v;
  std::memcpy(&v, base + ea, 8);
  return __builtin_bswap64(v);
}
inline void St32(uint8_t *base, uint32_t ea, uint32_t v) {
  v = __builtin_bswap32(v);
  std::memcpy(base + ea, &v, 4);
}

// A handle's value, as sub_88629508 reads it (0: none): the widget's id.
uint32_t HandleValue(const uint8_t *base, uint32_t handle) {
  const uint32_t holder = Ld32(base, handle + 12);
  if (!holder || !Ld32(base, handle + 8))
    return 0;
  return Ld32(base, holder + 8);
}

// The widget a handle refers to (0: none): its +12 is the widget's base, the widget + 8 (the base's +8 the id).
uint32_t HandleWidget(const uint8_t *base, uint32_t handle) {
  const uint32_t holder = Ld32(base, handle + 12);
  if (holder < 0x10000 || holder >= 0xF0000000u || !Ld32(base, handle + 8) || !Ld32(base, holder + 8))
    return 0;
  return holder - 8;
}

std::atomic<int8_t> g_on_flag{-1}, g_diag_flag{-1};
bool On() { return mf2::OnceFlag(g_on_flag, [] { return REXCVAR_GET(mf2_dialog_message_larger); }); }
bool Diag() { return mf2::OnceFlag(g_diag_flag, [] { return REXCVAR_GET(mf2_diag_dialog_text); }); }

// FA_item made ControlerItem's copy at 0.04, once (0: not made).
std::atomic<uint32_t> g_message_skin{0};
std::atomic<bool> g_message_skin_tried{false};
constexpr uint32_t k0033 = 0x3D072B02u, k0032 = 0x3D03126Fu, k004 = 0x3D23D70Au, k013 = 0x3E051EB8u;
void MakeMessageSkin(uint8_t *base) {
  if (g_message_skin_tried.load(std::memory_order_acquire))
    return;
  const auto t0 = std::chrono::steady_clock::now();
  const uint32_t ci = mf2::gui_skins::Parsed(mf2::gui_skins::Skin::kControlerItem),
                 fa = mf2::gui_skins::Parsed(mf2::gui_skins::Skin::kFaItem);
  // Not parsed yet (a dialog before the skins' walk): tried again at the next dialog.
  if (!ci || !fa) {
    static std::atomic<uint32_t> waits{0};
    if (waits.fetch_add(1, std::memory_order_relaxed) < 4)
      REXLOG_INFO("[dialogtext] the simple dialogs' message skin: the skins not parsed yet (ControlerItem's object "
                  "{:08X}, FA_item's {:08X})", ci, fa);
    return;
  }
  if (g_message_skin_tried.exchange(true))
    return;
  // The values of the game's Skins/Default (both packs): ControlerItem Futura 0.033, FA_item 0.032 with margins 0.13.
  const bool ok = ci && fa && Ld32(base, ci) == Ld32(base, fa) && Ld32(base, ci + 0xA8) == k0033 &&
                  Ld32(base, ci + 0xC8) == k0033 && Ld32(base, ci + 0x128) == k0033 && Ld32(base, fa + 0xA8) == k0032 &&
                  Ld32(base, fa + 0xC8) == k0032 && Ld32(base, fa + 0x128) == k0032 && Ld32(base, fa + 0x44) == k013 &&
                  Ld32(base, fa + 0x4C) == k013 && Ld32(base, ci + 0xD0) == Ld32(base, fa + 0xD0);
  if (ok) {
    for (uint32_t o : {0x40u, 0x44u, 0x48u, 0x4Cu, 0xB0u, 0xD0u, 0x130u, 0x1E0u})
      St32(base, fa + o, Ld32(base, ci + o));
    for (uint32_t o : {0xA8u, 0xC8u, 0x128u})
      St32(base, fa + o, k004);
    g_message_skin.store(fa, std::memory_order_release);
  }
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (!ok || Diag())
    REXLOG_INFO("[dialogtext] the simple dialogs' message skin: FA_item {} (ControlerItem's object {:08X}, FA_item's "
                "{:08X}; {:.1f} ms)",
                ok ? "made ControlerItem's copy at 0.04" : "not made: the skins are not the expected ones", ci, fa, ms);
}

}  // namespace

extern "C" REX_FUNC(sub_88AA5258) {
  const uint32_t dialog = ctx.r3.u32;
  __imp__sub_88AA5258(ctx, base);
  if (!On())
    return;
  const uint32_t widget = HandleWidget(base, dialog + kMessageHandle);
  const bool simple = widget && HandleValue(base, dialog + kCountdownHandle) != 0 &&
                      HandleValue(base, dialog + kImageHandle) == 0;
  bool done = false;
  if (simple && Ld64(base, widget + kWidgetName) == kStMessage && Ld64(base, widget + kWidgetSkin) == kControlerItem) {
    MakeMessageSkin(base);
    if (g_message_skin.load(std::memory_order_acquire)) {
      St32(base, widget + kWidgetSkin, uint32_t(kFaItem >> 32));
      St32(base, widget + kWidgetSkin + 4, uint32_t(kFaItem));
      done = true;
    }
  }
  // Logged with the diagnostics, and without them whenever a dialog's stMessage is left as it is (the chapter
  // warning's message seen at 0.033 in 2 runs of 9, runs tip3 and hl2, without the diagnostics on: to know why).
  static std::atomic<uint32_t> lines{0};
  const bool message = widget && Ld64(base, widget + kWidgetName) == kStMessage;
  if ((Diag() || (message && !done)) && lines.fetch_add(1, std::memory_order_relaxed) < 64)
    REXLOG_INFO("[dialogtext] dialog {:08X} set up: message widget {:08X} (name {:016X}, skin {:016X}), countdown "
                "{:08X}, image {:08X}, made {:08X}: {}",
                dialog, widget, widget ? Ld64(base, widget + kWidgetName) : 0,
                widget ? Ld64(base, widget + kWidgetSkin) : 0, HandleValue(base, dialog + kCountdownHandle),
                HandleValue(base, dialog + kImageHandle), g_message_skin.load(std::memory_order_acquire),
                done ? "a simple dialog, its message's skin FA_item (0.04)" : "left as it is");
}
