// mf2_nx (2026-12-16, mf2_loading_no_esrb): the first loading picture without the ESRB rating.
//
// Mafia2LoaderLib's sub_830977C8 picks the first loading picture: "maps/loading/loadingScreenA_ESRB" when sub_83090EF0
// says the console's locale is an ESRB one (XGetLocale 5, Canada, or 36, the United States), "maps/loading/
// loadingScreenA" otherwise; each first with the game's language added ("_Polish"), then the ESRB one without it. The
// boot menu gives every language with an Xbox 360 language the country 103 (the United States), so ESRB; the EN-DE-IT
// release has the ESRB picture in English, German, French, Italian and Spanish only (PL-CZ-RU's in Polish, Czech and
// Russian), so Polish and Russian showed the English one, where every language has its picture without the rating.
// The user: "edit code to load non ESRB". sub_830977C8 is the function's one caller in the three modules.
#include <rex/cvar.h>
#include <rex/hook.h>

REXCVAR_DEFINE_BOOL(mf2_loading_no_esrb, true, "Game/Enhancements",
                    "The first loading picture without the ESRB rating, in the game's language (the EN-DE-IT release has "
                    "the rated one in five languages only)")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REX_EXTERN(__imp__sub_83090EF0);

// The loader's "is the console's locale an ESRB one" (XGetLocale 5 or 36): no.
extern "C" REX_FUNC(sub_83090EF0) {
  static const bool on = REXCVAR_GET(mf2_loading_no_esrb);
  if (!on)
    return __imp__sub_83090EF0(ctx, base);
  ctx.r3.u64 = 0;
}
