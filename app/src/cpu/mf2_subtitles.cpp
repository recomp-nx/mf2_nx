// mf2_nx (2026-12-16, mf2_subtitle_scale; the user: "cutscene texts are ridiculously small"; "Can't you find what code
// reads it and replace it there?"): the subtitles' text height times mf2_subtitle_scale.
//
// sub_88B220F0 reads the HUD's settings from /config/gui/Config (gui/ingame_gui*.sds) into its settings object; the
// subtitles' block lands at +4852: pos (-0.615 -0.156), size (1.23 0.12), font-height (+4868, 0.03), font-height-normal
// (+4872), font-height-sd (+4876). font-height is not the subtitles' alone: more HUD texts take their height from it
// (some times 1.5, some times 0.667, e.g. sub_88AF7E18, sub_88AD5D60), so multiplying it in the settings (the first
// try) made the hint in the middle of the screen larger too (the user's shot: "Przytrzymaj [ZL], by celować.").
// It is multiplied only while the subtitles' own code runs, then put back:
//   sub_88AE6D78 (their setup, through their vtable at 0x8806D488: their label's height, +416 of it),
//   sub_88A9E370 (their text box at the bottom centre: pos, size, the height by sub_88594EC0; also from sub_8839D838),
//   sub_88A9E4E0 (their line's place, from the height),
// each reaching the settings as this->4->20. Only the outermost of them changes it.
//
// mf2_nx (2026-12-16, mf2_ammo_text_scale; the user: "Is it possible for you to find also size of ammo text?"): the
// settings' hand-item-ammo-font-height (+3724, 0.025) is read by nothing but sub_88B220F0. A first candidate (two
// fixed-height texts of another HUD element) grew on the console but the ammo did not ("Ammo font stayed the
// same"). Now: of the writes of a label's height (+416 of the labels sub_88AE18D0 makes, applied through
// sub_88594EC0 once +341 marks it changed) two are a fixed 0.025 (the float at 0x880077E8, folded into the code):
// sub_88B2FBB0 (the HUD element of vtable 0x8806CEE8, called through it only) gives it to its label at +80 (on a
// widget named "Empty", +76) and, by sub_88AE74C0, to the label at +180 of each of its four parts (+48, +52, +56, +60;
// their places by the HudWidgets anchors Text / TopText / RightText / BottomText / LeftText). After sub_88B2FBB0 the
// five labels get 0.025 times mf2_ammo_text_scale, the way the game sets them (+416, then +341 = 1). The user, with
// it on the console: "ammo size has changed".
//
// mf2_nx (2026-12-18, mf2_hint_text_scale; the user: the blue text with the (i) at the top left when the square of
// "Stary kraj" starts, "It's used by tips. I want it 1.5x too", "text only"): the HUD's messages are added by
// sub_88B05950 (r3 the messages' object, r4 the message's kind; the info messages with the IconInfoMark icon and the
// blue 0xFF88CCFF are kind 0, added by sub_88B2B7E8 and its siblings, sub_88B05C70 giving the icon). Their text is a
// HUD label whose height is the subtitles' font-height in the settings (this->4->20, +4868): a long text (over 30
// characters) gets a new label (sub_88AE18D0 -> sub_88AD5B88: +416 = font-height), a short one sub_88AF6A80 (+416 =
// font-height times 1, its line's offsets from font-height too). While sub_88B05950 adds a message of kind 0, the
// settings' font-height is multiplied by mf2_hint_text_scale, then put back (as the subtitles' own code does).
//
// (2026-12-18, the user's shots of two longer info messages at the game's size: "Not every tip gets scaled".) A
// message of more than 30 characters is only queued there: its label made then (scaled) is gone later (run hl1: its
// height read 0 by the next message) and the text shown is made later by sub_88AF6A80 from the messages' update
// (sub_88B0CE40), outside sub_88B05950. sub_88AF6A80 (r3 the messages' object, r4 the message's entry, +24 its kind)
// hooked the same way: an info message's text larger wherever it is made (only the outermost of the two scales).
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>

// mf2_nx (2026-12-18, the user: "change cutscenes text size default to 1.6 instead of 1.8").
REXCVAR_DEFINE_DOUBLE(mf2_subtitle_scale, 1.6, "Game/Enhancements",
                      "The subtitles' text height, times the game's (0.5 to 3; 1: the game's)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_DOUBLE(mf2_ammo_text_scale, 1.5, "Game/Enhancements",
                      "The ammo text's height (bottom left, and the weapon selector's labels), times the game's "
                      "(0.5 to 3; 1: the game's)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_DOUBLE(mf2_hint_text_scale, 1.5, "Game/Enhancements",
                      "The text of the HUD's info messages and tips (top left, by the (i)), times the game's (0.5 to "
                      "3; 1: the game's)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_hint_text, false, "Game/Diagnostics",
                    "mf2_hint_text_scale: logs the HUD's messages as they are added ([hints] lines)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_hint_text_all_kinds, false, "Game/Diagnostics",
                    "mf2_hint_text_scale: every kind of HUD message scaled, not only the info messages (a test: the "
                    "middle of the screen's control hints are long messages too)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_88AE6D78);
REX_EXTERN(__imp__sub_88B05950);  // a HUD message added: r3 the messages' object, r4 its kind, r5 its text
REX_EXTERN(__imp__sub_88AF6A80);  // a HUD message's text made: r3 the messages' object, r4 its entry (+24 its kind)
REX_EXTERN(__imp__sub_88A9E370);
REX_EXTERN(__imp__sub_88A9E4E0);
REX_EXTERN(__imp__sub_88B2FBB0);

namespace {

constexpr uint32_t kFontHeight = 4868;  // the subtitles' font-height in the HUD's settings
constexpr float kAmmoHeight = 0.025f;           // the height sub_88B2FBB0 and sub_88AE74C0 give their labels
constexpr uint32_t kOwnLabel = 80;               // sub_88B2FBB0's label
constexpr uint32_t kParts[] = {48, 52, 56, 60};  // its four parts (sub_88AE74C0's objects)
constexpr uint32_t kPartLabel = 180;             // a part's label
constexpr uint32_t kLabelHeight = 416, kLabelChanged = 341;

uint32_t Load32(const uint8_t *base, uint32_t ea) {
  return __builtin_bswap32(*reinterpret_cast<const uint32_t *>(base + ea));
}
float LoadFloat(const uint8_t *base, uint32_t ea) {
  const uint32_t bits = Load32(base, ea);
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}
void StoreFloat(uint8_t *base, uint32_t ea, float f) {
  uint32_t bits;
  std::memcpy(&bits, &f, 4);
  *reinterpret_cast<uint32_t *>(base + ea) = __builtin_bswap32(bits);
}

float Scale() {
  static const float scale = float(std::clamp(REXCVAR_GET(mf2_subtitle_scale), 0.5, 3.0));
  return scale;
}
float HintScale() {
  static const float scale = float(std::clamp(REXCVAR_GET(mf2_hint_text_scale), 0.5, 3.0));
  return scale;
}
bool AllKinds() {
  static const bool all = REXCVAR_GET(mf2_diag_hint_text_all_kinds);
  return all;
}

thread_local int t_depth = 0;

// One of the subtitles' functions ('self' its object), with their height multiplied in the settings while it runs
// (the HUD's messages' with their own scale).
template <typename Fn>
void Scaled(PPCContext &ctx, uint8_t *base, Fn original, float scale = Scale(), const char *what = "their text") {
  const uint32_t self = ctx.r3.u32;
  const uint32_t owner = self ? Load32(base, self + 4) : 0;
  const uint32_t settings = owner ? Load32(base, owner + 20) : 0;
  if (scale == 1.0f || t_depth || !settings) {
    ++t_depth;
    original(ctx, base);
    --t_depth;
    return;
  }
  const uint32_t ea = settings + kFontHeight;
  const float was = LoadFloat(base, ea);
  StoreFloat(base, ea, was * scale);
  ++t_depth;
  original(ctx, base);
  --t_depth;
  StoreFloat(base, ea, was);
  static std::atomic<uint32_t> logs{0};
  if (logs.fetch_add(1) < 6)
    REXLOG_INFO("[subtitles] {} height {:.4f} -> {:.4f} (x{:.2f}) in their own code", what, was, was * scale, scale);
}

}  // namespace

void SetLabelHeight(uint8_t *base, uint32_t label, float height) {
  if (LoadFloat(base, label + kLabelHeight) != height) {
    StoreFloat(base, label + kLabelHeight, height);
    base[label + kLabelChanged] = 1;
  }
}

extern "C" REX_FUNC(sub_88B2FBB0) {
  const uint32_t self = ctx.r3.u32;
  __imp__sub_88B2FBB0(ctx, base);
  static const float scale = float(std::clamp(REXCVAR_GET(mf2_ammo_text_scale), 0.5, 3.0));
  if (scale == 1.0f || !self)
    return;
  const float height = kAmmoHeight * scale;
  uint32_t done = 0;
  if (const uint32_t label = Load32(base, self + kOwnLabel)) {
    SetLabelHeight(base, label, height);
    ++done;
  }
  for (const uint32_t field : kParts) {
    const uint32_t part = Load32(base, self + field);
    const uint32_t label = part ? Load32(base, part + kPartLabel) : 0;
    if (label) {
      SetLabelHeight(base, label, height);
      ++done;
    }
  }
  static std::atomic<uint32_t> logs{0};
  if (logs.fetch_add(1) < 3)
    REXLOG_INFO("[subtitles] HUD element {:08X}: {} of its 5 labels' height {:.4f} -> {:.4f} (mf2_ammo_text_scale)", self,
                done, kAmmoHeight, height);
}
extern "C" REX_FUNC(sub_88AE6D78) { Scaled(ctx, base, __imp__sub_88AE6D78); }
// A HUD message added: an info message's (kind 0) text larger.
extern "C" REX_FUNC(sub_88B05950) {
  static const bool diag = REXCVAR_GET(mf2_diag_hint_text);
  const uint32_t kind = ctx.r4.u32, text_holder = ctx.r5.u32;
  if (diag) {
    // The text: a holder of a wide string ([holder] -> +4 its length, +8.. the characters, as sub_88B05950 reads it).
    const uint32_t str = text_holder ? Load32(base, text_holder) : 0;
    const uint32_t len = str ? (Load32(base, str + 4) >> 16) : 0;
    // Its first characters (UTF-16, big-endian, from +12: +4 / +6 its length and capacity; anything but ASCII as
    // '?'), and its first words.
    char text[49] = {};
    for (uint32_t i = 0; str && i < std::min<uint32_t>(len, 48); ++i) {
      const uint32_t c = (Load32(base, str + 12 + i * 2) >> 16) & 0xFFFF;
      text[i] = c >= 0x20 && c < 0x7F ? char(c) : '?';
    }
    static std::atomic<uint32_t> logs{0};
    if (logs.fetch_add(1) < 64)
      REXLOG_INFO("[hints] message of kind {} ({} characters), from {:08X}: {} (text object {:08X}: {:08X} {:08X} "
                  "{:08X}; \"{}\")",
                  kind, len, uint32_t(ctx.lr), kind == 0 && HintScale() != 1.0f ? "larger" : "as it is", str,
                  str ? Load32(base, str) : 0, str ? Load32(base, str + 4) : 0, str ? Load32(base, str + 8) : 0, text);
  }
  const bool all_kinds = AllKinds();
  const uint32_t messages = ctx.r3.u32;
  // Long messages' labels seen before: their height now (does anything put it back after the message is added?).
  struct Seen {
    uint32_t id, label;
    float height;
  };
  static Seen seen[16];
  static uint32_t seen_count = 0;
  if (diag)
    for (uint32_t i = 0; i < std::min<uint32_t>(seen_count, 16); ++i) {
      Seen &s = seen[i];
      const float now = LoadFloat(base, s.label + kLabelHeight);
      if (now != s.height) {
        REXLOG_INFO("[hints] long message {:08X}'s label {:08X}: height {:.4f} -> {:.4f} since", s.id, s.label,
                    s.height, now);
        s.height = now;
      }
    }
  if ((kind == 0 || all_kinds) && HintScale() != 1.0f)
    Scaled(ctx, base, __imp__sub_88B05950, HintScale(), "an info message's text");
  else
    __imp__sub_88B05950(ctx, base);
  if (diag && messages) {
    // The entry of the id returned (the messages' list at +60..+64; an entry: +12 a long text's label, +16 the id,
    // +24 the kind, +28 1 for a long text).
    const uint32_t id = ctx.r3.u32;
    for (uint32_t p = Load32(base, messages + 60), end = Load32(base, messages + 64); p && p < end; p += 4) {
      const uint32_t entry = Load32(base, p);
      if (!entry || Load32(base, entry + 16) != id)
        continue;
      const bool long_text = base[entry + 28] != 0;
      const uint32_t label = long_text ? Load32(base, entry + 12) : 0;
      REXLOG_INFO("[hints]   its entry {:08X}: kind {}, {}, label {:08X} height {:.4f}", entry, Load32(base, entry + 24),
                  long_text ? "long" : "short", label, label ? LoadFloat(base, label + kLabelHeight) : 0.0f);
      if (label && seen_count < 16)
        seen[seen_count++] = {id, label, LoadFloat(base, label + kLabelHeight)};
      break;
    }
  }
}
// A HUD message's text made (now, or later from the messages' update for a long one): an info message's larger.
extern "C" REX_FUNC(sub_88AF6A80) {
  const uint32_t entry = ctx.r4.u32;
  const uint32_t kind = entry ? Load32(base, entry + 24) : UINT32_MAX;
  static const bool diag = REXCVAR_GET(mf2_diag_hint_text);
  if (diag) {
    static std::atomic<uint32_t> logs{0};
    if (logs.fetch_add(1) < 64)
      REXLOG_INFO("[hints] a message's text made: entry {:08X}, kind {}, from {:08X}", entry, kind, uint32_t(ctx.lr));
  }
  if ((kind == 0 || (AllKinds() && entry)) && HintScale() != 1.0f)
    Scaled(ctx, base, __imp__sub_88AF6A80, HintScale(), "an info message's text");
  else
    __imp__sub_88AF6A80(ctx, base);
}
extern "C" REX_FUNC(sub_88A9E370) { Scaled(ctx, base, __imp__sub_88A9E370); }
extern "C" REX_FUNC(sub_88A9E4E0) { Scaled(ctx, base, __imp__sub_88A9E4E0); }
