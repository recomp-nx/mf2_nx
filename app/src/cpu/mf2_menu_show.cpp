// mf2_nx (2026-12-19, mf2_menu_show; the user: "make all options except for keyboard/mouse stuff visible in game own
// settings", then "Extras Benchmark, debug cheats and ingame statistics sounds nice"): menu items the Xbox 360 build
// keeps in its menus but hides, shown.
// The user, after run m1 (2026-12-19): the Profile Manager out (the PC's profiles), the pause menu's cheats out (the
// retail build has none: its list is empty, and the game crashed leaving it), "leave only benchmark". The others can
// still be named in mf2_menu_show (btnInGameStatistics, btnQuality, switchQuality, ...).
// Then the user: "Benchmark doesn't work, it gets stuck at loading screen, i think files are missing" (the 360's
// archives have no benchmark mission: missionscript has none). So nothing is shown by default.
//
// How the menus hide them (the screens' XML in gui.sds / gui-main.sds, Screens/...): a widget's "activate" event runs
// the action menu.visibility with a number (100, 106, 129, 130, 131, 145, ...), e.g. Extras btnBenchmark (100 or 106,
// by apexEnabled), the pause menu's btnCheatsGameMenu (145) and btnInGameStatistics (131), Audio btnQuality /
// switchQuality (100), Options btnProfileManager (106). The action (its object's virtual sub_88B2D6D8: r3 the action,
// r4 its context, whose +8 is its parameter: a variant with the type at +40, the number at +24) asks the menu which
// state the number stands for and then sets the widget's enabled state (sub_88A7D718, r4) and its visibility
// (sub_88629810, r4), both through a reference to the widget (r3: +12 the widget's handle, which holds its id at +8;
// the widget itself is the handle - 8, its name's FNV-1 hash at +24 as mf2_loading_text.cpp reads it).
// Here, while that action runs, the widgets named in mf2_menu_show are set enabled and visible whatever the number
// gave; every other use of the two setters is left alone.
// mf2_diag_menu_visibility logs each distinct (number, widget, state asked) the action sets ([menushow] lines).
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "mf2_once.h"

REXCVAR_DEFINE_STRING(mf2_menu_show, "", "Game/Enhancements",
                      "Menu items the game hides that are shown (their widget names, comma separated, e.g. "
                      "btnInGameStatistics); empty (the default): as the game shows them")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(mf2_diag_menu_visibility, false, "Game/Diagnostics",
                    "mf2_menu_show: logs each distinct number, widget and state the menus' menu.visibility action "
                    "sets ([menushow] lines)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_88B2D6D8);  // the action menu.visibility (r3 the action, r4 its context)
REX_EXTERN(__imp__sub_88A7D718);  // a widget reference's enabled state set (r3 the reference, r4 the state)
REX_EXTERN(__imp__sub_88629810);  // a widget reference's visibility set (r3 the reference, r4 the state)

namespace {

// A name's hash as the game keeps it (FNV-1, 64 bits; mf2_loading_text.cpp).
uint64_t Fnv1(const char *s, size_t n) {
  uint64_t h = 0xCBF29CE484222325ull;
  for (size_t i = 0; i < n; ++i)
    h = (h * 0x100000001B3ull) ^ uint8_t(s[i]);
  return h;
}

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
inline bool Guest(uint32_t p) { return p >= 0x10000u && p < 0xF0000000u; }

struct Name {
  uint64_t hash;
  std::string text;
};

std::vector<Name> Parse(const std::string &list) {
  std::vector<Name> out;
  size_t at = 0;
  while (at <= list.size()) {
    size_t end = list.find(',', at);
    if (end == std::string::npos)
      end = list.size();
    size_t a = at, b = end;
    while (a < b && list[a] == ' ')
      ++a;
    while (b > a && list[b - 1] == ' ')
      --b;
    if (b > a)
      out.push_back({Fnv1(list.data() + a, b - a), list.substr(a, b - a)});
    at = end + 1;
  }
  return out;
}

const std::vector<Name> &Shown() {
  static const std::vector<Name> v = Parse(REXCVAR_GET(mf2_menu_show));
  return v;
}

std::atomic<int8_t> g_on_flag{-1}, g_diag_flag{-1};
bool On() { return mf2::OnceFlag(g_on_flag, [] { return !Shown().empty(); }); }
bool Diag() { return mf2::OnceFlag(g_diag_flag, [] { return REXCVAR_GET(mf2_diag_menu_visibility); }); }

// The names the menus' menu.visibility widgets have, for the log.
const char *KnownName(uint64_t h) {
  static const std::vector<Name> known = Parse(
      "btnAccept,imgA,imgB,btnBack,imgX,btnResetToDefaults,btnQuality,switchQuality,btnProfileManager,"
      "btnDumpStatistics,btnCheats,btnConsoles,btnInGameStatistics,btnCheatsGameMenu,btnBenchmark,btnMakingOf,"
      "btnExit,btnDownloadableContent,btnExtras,btnFamilyAlbum,btnCollectibles,btnArtworks,btnLoadMission,GB_Buttons,"
      "btnInfo,LegendDefault,LegendRtR,DockList,black,gbSecurity,textCarPrice_Value,imgDPAD,btnAdvancedControls");
  for (const Name &n : known)
    if (n.hash == h)
      return n.text.c_str();
  return "?";
}

// The action running on this thread (its number), while menu.visibility runs.
struct Running {
  bool on = false;
  uint32_t number = 0;
};
thread_local Running t_running;

// The parameter's number: 0 none, ~0 a text.
uint32_t NumberOf(const uint8_t *base, uint32_t context) {
  if (!Guest(context))
    return 0;
  const uint32_t type = Ld32(base, context + 8 + 40);
  return type == 0 ? 0u : type == 6 ? ~0u : Ld32(base, context + 8 + 24);
}

// The widget's name hash through a reference (0: none).
uint64_t NameOf(const uint8_t *base, uint32_t ref) {
  if (!Guest(ref))
    return 0;
  const uint32_t handle = Ld32(base, ref + 12);
  return Guest(handle) ? Ld64(base, handle + 16) : 0;
}

bool IsShown(uint64_t name) {
  if (!name)
    return false;
  for (const Name &n : Shown())
    if (n.hash == name)
      return true;
  return false;
}

// A setter's call inside menu.visibility: the state to give (forced on for a shown widget), logged once per kind.
uint64_t Decide(const uint8_t *base, uint32_t ref, uint64_t state, const char *what) {
  const uint64_t name = NameOf(base, ref);
  const bool forced = IsShown(name) && (state & 0xFF) == 0;
  if (Diag()) {
    static std::mutex m;
    static std::set<std::tuple<uint32_t, uint64_t, uint32_t, const char *>> seen;
    std::lock_guard<std::mutex> lock(m);
    if (seen.size() < 512 && seen.insert({t_running.number, name, uint32_t(state & 0xFF), what}).second)
      REXLOG_INFO("[menushow] menu.visibility {}: {} {:016X} ({}) {} {}{}", int32_t(t_running.number), what, name,
                  KnownName(name), (state & 0xFF) ? "on" : "off", forced ? "-> on (mf2_menu_show)" : "",
                  IsShown(name) && !forced ? "(shown anyway)" : "");
  }
  return forced ? 1u : state;
}

}  // namespace

extern "C" REX_FUNC(sub_88B2D6D8) {
  if (!On() && !Diag())
    return __imp__sub_88B2D6D8(ctx, base);
  const Running saved = t_running;
  t_running = {true, NumberOf(base, ctx.r4.u32)};
  __imp__sub_88B2D6D8(ctx, base);
  t_running = saved;
}

extern "C" REX_FUNC(sub_88A7D718) {
  if (t_running.on)
    ctx.r4.u64 = Decide(base, ctx.r3.u32, ctx.r4.u64, "enabled");
  __imp__sub_88A7D718(ctx, base);
}

extern "C" REX_FUNC(sub_88629810) {
  if (t_running.on)
    ctx.r4.u64 = Decide(base, ctx.r3.u32, ctx.r4.u64, "visible");
  __imp__sub_88629810(ctx, base);
}
