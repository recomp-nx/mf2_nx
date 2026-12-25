// mf2_nx (2026-12-18, mf2_loading_text_scale; the user: the first prompt about saving "make it 1.5x bigger", "Make
// "Sprawdzanie zawartosci do pobrania..." 1.5x bigger", the texts while a chapter loads 1.5x bigger; for the DLC check
// "Only the DLC text"; the prompt's KONTYNUUJ: "I don't want kontynuuj bigger"): those texts drawn half again as large,
// in code (no change to the game's archives).
//
// What draws them: a text is drawn with the font size of its skin's states, read when it is drawn. The
// skins are parsed once, after + at the start screen: sub_88660038 walks /config/gui/Skins/Default's elements, makes
// each skin's object (496 bytes: +8 the type's name hash, +16 the skin's, FNV-1 64 bits, from the element's type and
// name) and has sub_8865FB30 parse the element (its position, size, text, margins, states, vertices and parts; not its
// name). The ten states' font sizes are at +0xA8 + 0x20 * i.
//   - statictext.LoadingText and statictext.LoadingText_sign are the skins of the first save prompt's texts
//     (ScreenLayouts/savingIdicatorIntro: strStoryText, textIco) and of a chapter's loading texts (gui.sds'
//     ScreenLayouts/Loading: strStoryText, strStoryText2), and of nothing else in the game's and the DLCs' archives:
//     their sizes scaled.
//   - statictext.ShopText (the DLC check's text, ScreenLayouts/LoadingDLC "statictext") is also the phone's, the
//     artworks' and the logo's: statictext.tableHeader, a skin no layout uses, parsed from ShopText's element instead
//     of its own (both in the same walk, ShopText first), then scaled; the DLC check's text widget gets it.
//   - The prompt's KONTYNUUJ (btnAccept, button.ShopsButon, the skin of 713 buttons) stays as it is.
// A layout's widgets are made by sub_8865A190 (r5 the parent's id, 0 for the layout's root; it returns the widget's
// id, not a pointer: run lt2). The widget of an id is found as sub_886361D0 finds it, in the GUI's map of ids (the
// widget: +24 its name's hash, +40 its skin's, which the drawing looks the skin up by); the layout is known by its
// root's name.
// mf2_diag_loading_text logs the skins made and the widgets of the three layouts ([loadingtext] lines).
//
// mf2_nx (2026-12-18, the user: the DLC check's text "is not scaled" in most runs): the DLC check's text is the only
// widget named "statictext" with the skin ShopText in the game's layouts (ShopText's others: Artworks tx_Unlock,
// MafiaLogo statictext04, the phone's ten), so it is known by those two, whatever its layout. In most runs its skin was
// left as it was: the widget of an id was read from the +4 of the map's value, which is the widget in some runs only
// (WidgetOfId: runs lt4-lt9); taken as the value - 8 now.
//
// The same hook notes the parsed objects of statictext.ControlerItem and statictext.FA_item for
// mf2_dialog_message_larger (mf2_gui_skins.h), whatever mf2_loading_text_scale is.
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>

#include "mf2_gui_skins.h"
#include "mf2_once.h"

REXCVAR_DEFINE_DOUBLE(mf2_loading_text_scale, 1.5, "Game/Enhancements",
                      "The texts of the first save prompt (not its button), of a chapter's loading and the main "
                      "menu's check for downloadable content drawn this many times as large "
                      "(1: as the game draws them; in code: the game's archives are not changed)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_loading_text, false, "Game/Diagnostics",
                    "mf2_loading_text_scale: logs the skins made and the widgets of the three layouts ([loadingtext] "
                    "lines)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_88660038);  // a skins element's walk: each skin's object made and parsed (r3 the parser)
REX_EXTERN(__imp__sub_8865FB30);  // a skin's parse: r3 the parser, r4 its element, r5 its object; r3 true if parsed
REX_EXTERN(__imp__sub_8865A190);  // a layout's widget made and its properties parsed: r5 its parent; r3 the widget

namespace {

// A name's hash as the game keeps it (FNV-1, 64 bits).
constexpr uint64_t Fnv1(const char *s) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (; *s; ++s)
    h = (h * 0x100000001B3ull) ^ uint8_t(*s);
  return h;
}
constexpr uint64_t kStaticText = Fnv1("statictext");
constexpr uint64_t kLoadingText = Fnv1("LoadingText"), kLoadingTextSign = Fnv1("LoadingText_sign"),
                   kShopText = Fnv1("ShopText"), kTableHeader = Fnv1("tableHeader"),
                   kControlerItem = Fnv1("ControlerItem"), kFaItem = Fnv1("FA_item");
constexpr uint64_t kLayoutLoadingDlc = Fnv1("layoutLoadingDLC"),
                   kLayoutSavingIntro = Fnv1("layoutsavingIdicatorIntro"), kLayoutLoading = Fnv1("layoutLoading");
static_assert(kStaticText == 0x3B5D3C74987FB69Aull);

constexpr uint32_t kSkinType = 8, kSkinName = 16, kSkinStateSize = 0xA8, kSkinStateStride = 0x20, kSkinStates = 10;
constexpr uint32_t kWidgetName = 24, kWidgetSkin = 40, kWidgetX = 76, kWidgetY = 80, kWidgetWidth = 92,
                   kWidgetHeight = 96;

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
inline void St64(uint8_t *base, uint32_t ea, uint64_t v) {
  v = __builtin_bswap64(v);
  std::memcpy(base + ea, &v, 8);
}
inline float LdF(const uint8_t *base, uint32_t ea) { return std::bit_cast<float>(Ld32(base, ea)); }
inline void StF(uint8_t *base, uint32_t ea, float v) { St32(base, ea, std::bit_cast<uint32_t>(v)); }

float Scale() {
  static const float s = [] {
    const double v = REXCVAR_GET(mf2_loading_text_scale);
    return float(v >= 0.5 && v <= 3.0 ? v : 1.0);
  }();
  return s;
}
std::atomic<int8_t> g_on_flag{-1}, g_diag_flag{-1};
bool On() { return mf2::OnceFlag(g_on_flag, [] { return Scale() != 1.0f; }); }
bool Diag() { return mf2::OnceFlag(g_diag_flag, [] { return REXCVAR_GET(mf2_diag_loading_text); }); }

// The walk's element of ShopText (the elements live as long as the walk; 0: not seen in this walk).
struct Source {
  uint32_t parser = 0, element = 0;
};
thread_local Source t_text_source;
thread_local int t_walk = 0;
std::atomic<bool> g_text_made{false};

// The skins' objects noted for mf2_gui_skins.h.
std::atomic<uint32_t> g_controler_item{0}, g_fa_item{0};

// The layout being made: its root's name hash.
thread_local uint64_t t_root = 0;

// The widget of an id (0: none), as sub_886361D0 finds it: the GUI's object at [0x890C74F8] holds at +8 a map of the
// ids (MSVC's std::map: +4 its head node; a node: +0 its left, +8 its right, +12 the id, +16 the widget's base, the
// widget + 8, +21 not 0 for the head). The widget's base holds the id at +8 (sub_88629508 reads it as a handle's
// value). mf2_nx (2026-12-18): its +4 is not the widget (it was taken for one, checked to point 8 bytes back): run lt9,
// one where the DLC check's text stayed small, found every id in the map with its +8 right but +4 another heap object
// or 890D5F00, for the DLC check's layout too; the base - 8 has the widget's name (+24) and skin (+40) in every run.
constexpr uint32_t kGuiObject = 0x890C74F8u;
inline bool Guest(uint32_t p) { return p >= 0x10000u && p < 0xF0000000u; }
uint32_t WidgetOfId(const uint8_t *base, uint32_t id) {
  const uint32_t gui = Ld32(base, kGuiObject);
  if (!id || !Guest(gui))
    return 0;
  const uint32_t head = Ld32(base, gui + 8 + 4);
  if (!Guest(head))
    return 0;
  uint32_t found = head, node = Ld32(base, head + 4);
  for (int depth = 0; depth < 64 && Guest(node) && !base[node + 21]; ++depth) {
    if (Ld32(base, node + 12) < id) {
      node = Ld32(base, node + 8);
    } else {
      found = node;
      node = Ld32(base, node + 0);
    }
  }
  if (found == head || Ld32(base, found + 12) != id)
    return 0;
  const uint32_t holder = Ld32(base, found + 16);
  return Guest(holder) && Ld32(base, holder + 8) == id ? holder - 8 : 0;
}

// The DLC check's text (the only "statictext" with ShopText): given tableHeader once it is made. True if changed.
bool RetargetDlcText(uint8_t *base, uint32_t w) {
  if (Ld64(base, w + kWidgetName) != kStaticText || Ld64(base, w + kWidgetSkin) != kShopText ||
      !g_text_made.load(std::memory_order_acquire))
    return false;
  St64(base, w + kWidgetSkin, kTableHeader);
  return true;
}

// A skin's ten states' font sizes scaled; the sizes before, for the log.
void ScaleSizes(uint8_t *base, uint32_t skin, float *before) {
  for (uint32_t i = 0; i < kSkinStates; ++i) {
    const uint32_t ea = skin + kSkinStateSize + i * kSkinStateStride;
    const float v = LdF(base, ea);
    before[i] = v;
    if (v > 0.0f && v < 0.2f)
      StF(base, ea, v * Scale());
  }
}

const char *SkinName(uint64_t h) {
  return h == kLoadingText        ? "LoadingText"
         : h == kLoadingTextSign  ? "LoadingText_sign"
         : h == kTableHeader      ? "tableHeader (from ShopText's element)"
                                  : "?";
}

}  // namespace

uint32_t mf2::gui_skins::Parsed(Skin skin) {
  return (skin == Skin::kControlerItem ? g_controler_item : g_fa_item).load(std::memory_order_acquire);
}

// The skins' walk: the elements noted in it are its own.
extern "C" REX_FUNC(sub_88660038) {
  static std::atomic<uint32_t> walks{0};
  const uint32_t walk = walks.fetch_add(1, std::memory_order_relaxed) + 1;
  if (Diag())  // mf2_nx (2026-12-18, the DLC text not scaled in most runs): each walk, when it happens
    REXLOG_INFO("[loadingtext] skins walk {} begins (parser {:08X})", walk, ctx.r3.u32);
  ++t_walk;
  t_text_source = {};
  __imp__sub_88660038(ctx, base);
  t_text_source = {};
  --t_walk;
  if (Diag())
    REXLOG_INFO("[loadingtext] skins walk {} ends; tableHeader made from ShopText: {}", walk,
                g_text_made.load(std::memory_order_acquire));
}

// A skin's parse: ShopText's element noted; tableHeader parsed from it; the loading texts' skins and tableHeader
// scaled; ControlerItem's and FA_item's objects noted.
extern "C" REX_FUNC(sub_8865FB30) {
  if (ctx.r5.u32 < 0x10000)
    return __imp__sub_8865FB30(ctx, base);
  if (!On() || t_walk <= 0) {
    const uint32_t skin = ctx.r5.u32;
    __imp__sub_8865FB30(ctx, base);
    if ((ctx.r3.u32 & 0xFF) && Ld64(base, skin + kSkinType) == kStaticText) {
      const uint64_t name = Ld64(base, skin + kSkinName);
      if (name == kControlerItem)
        g_controler_item.store(skin, std::memory_order_release);
      else if (name == kFaItem)
        g_fa_item.store(skin, std::memory_order_release);
    }
    return;
  }
  const uint32_t parser = ctx.r3.u32, element = ctx.r4.u32, skin = ctx.r5.u32;
  const uint64_t type = Ld64(base, skin + kSkinType), name = Ld64(base, skin + kSkinName);
  bool scale = false, copied = false;
  if (type == kStaticText) {
    if (name == kControlerItem || name == kFaItem) {
      __imp__sub_8865FB30(ctx, base);
      if (ctx.r3.u32 & 0xFF)
        (name == kControlerItem ? g_controler_item : g_fa_item).store(skin, std::memory_order_release);
      return;
    }
    if (name == kShopText) {
      t_text_source = {parser, element};
      if (Diag())
        REXLOG_INFO("[loadingtext] skin {:08X} ShopText: its element {:08X} noted", skin, element);
    } else if (name == kLoadingText || name == kLoadingTextSign) {
      scale = true;
    } else if (name == kTableHeader && t_text_source.element && t_text_source.parser == parser) {
      ctx.r4.u64 = t_text_source.element;
      scale = copied = true;
    } else if (name == kTableHeader && Diag()) {
      REXLOG_INFO("[loadingtext] skin {:08X} tableHeader: ShopText's element not seen first in this walk "
                  "(element {:08X}, parser {:08X} / {:08X}): parsed as its own", skin, t_text_source.element,
                  t_text_source.parser, parser);
    }
  }
  __imp__sub_8865FB30(ctx, base);
  if (!scale)
    return;
  const bool parsed = (ctx.r3.u32 & 0xFF) != 0;
  float before[kSkinStates] = {};
  if (parsed) {
    // The object keeps its own type and name (the parse does not read them; kept in case).
    St64(base, skin + kSkinType, type);
    St64(base, skin + kSkinName, name);
    ScaleSizes(base, skin, before);
    if (copied)
      g_text_made.store(true, std::memory_order_release);
  }
  if (Diag() || !parsed)
    REXLOG_INFO("[loadingtext] skin {:08X} {}: {}; sizes {:.4f} {:.4f} {:.4f} {:.4f} {:.4f} {:.4f} {:.4f} {:.4f} {:.4f} "
                "{:.4f} x {:.2f}",
                skin, SkinName(name), parsed ? "parsed" : "not parsed (left)", before[0], before[1], before[2],
                before[3], before[4], before[5], before[6], before[7], before[8], before[9], Scale());
}

// A layout's widget: the DLC check's text gets tableHeader.
extern "C" REX_FUNC(sub_8865A190) {
  if (!On())
    return __imp__sub_8865A190(ctx, base);
  const uint32_t parent = ctx.r5.u32, layout = ctx.r6.u32;
  __imp__sub_8865A190(ctx, base);
  const uint32_t id = ctx.r3.u32, w = WidgetOfId(base, id);
  if (!w) {
    static std::atomic<uint32_t> misses{0};
    if (id && Diag() && misses.fetch_add(1, std::memory_order_relaxed) < 256)
      REXLOG_INFO("[loadingtext] widget {:08X}: not found in the GUI's map", id);
    return;
  }
  const uint64_t name = Ld64(base, w + kWidgetName);
  if (!parent)
    t_root = name;
  if (Diag()) {
    // Which layouts' roots are made here, and where ShopText's widgets are.
    static std::atomic<uint32_t> roots{0}, shop{0};
    if (!parent && roots.fetch_add(1, std::memory_order_relaxed) < 1024)
      REXLOG_INFO("[loadingtext] root {:08X} {:08X} {:016X} (layout {:08X})", id, w, name, layout);
    if (Ld64(base, w + kWidgetSkin) == kShopText && shop.fetch_add(1, std::memory_order_relaxed) < 512)
      REXLOG_INFO("[loadingtext] ShopText widget {:08X} {:08X} {:016X} of {:016X} (parent {:08X}, layout {:08X})", id,
                  w, name, t_root, parent, layout);
  }
  const uint64_t skin = Ld64(base, w + kWidgetSkin);
  // The DLC check's text, whatever its layout's root was found as (its root may not have been in the map yet).
  const char *what = RetargetDlcText(base, w) ? ": skin tableHeader" : "";
  if (t_root != kLayoutLoadingDlc && t_root != kLayoutSavingIntro && t_root != kLayoutLoading && !*what)
    return;
  const float x = LdF(base, w + kWidgetX), y = LdF(base, w + kWidgetY), width = LdF(base, w + kWidgetWidth),
              height = LdF(base, w + kWidgetHeight);
  static std::atomic<uint32_t> lines{0};
  if (Diag() && lines.fetch_add(1, std::memory_order_relaxed) < 1024)
    REXLOG_INFO("[loadingtext] widget {:08X} {:08X} {:016X} of {:016X} (parent {:08X}, layout {:08X}): skin {:016X}, "
                "x {:.4f} y {:.4f} {:.4f} x {:.4f}{}",
                id, w, name, t_root, parent, layout, skin, x, y, width, height, what);
}
