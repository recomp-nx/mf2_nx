// mf2: an Xbox 360 game on the ReXGlue SDK, with reNut's Direct3D-level renderer
// (renut_engine/gpu, from mf2 / reNut by masterspike52) as the alternative to the SDK's emulated Xenos GPU.
//
//   mf2_renderer = "native"  the SDK's GPU emulation (rexgpu-xenos: D3D12 / Vulkan on the PC) - the reference
//   mf2_renderer = "renut"   Renut's renderer through plume (Vulkan on the PC, deko3d on the Switch)
#pragma once

#include <rex/filesystem.h>
#include <rex/platform.h>
#include <rex/rex_app.h>
#include <rex/ui/window.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <system_error>

#include <rex/cvar.h>
#include <rex/logging.h>  // mf2 (2026-12-01): the common pool's line
REXCVAR_DECLARE(bool, log_diagnostics);  // mf2 (2026-10-26): sdk/src/system/xobject.cpp
REXCVAR_DECLARE(std::string, content_alternate_roots);  // mf2 (2026-11-10): sdk/src/system/xam/content_manager.cpp
#if REX_PLATFORM_SWITCH
extern "C" void RexSwitchStackWatermarks(bool on);  // mf2 (2026-10-26): sdk/src/core/threading_posix.cpp
extern "C" void RexSwitchPerfAsyncPresentHold(int hold);  // mf2_nx (2026-12-17): sdk/src/ui/switch_perf.cpp
#endif

#include "cpu/mf2_enhancements.h"
#include "mf2_romfs.h"  // mf2 (2026-11-09): Preload
#include "cpu/mf2_glyphs.h"  // mf2 (2026-10-25): GlyphsInit
#include "cpu/mf2_handheld_gpu.h"  // mf2 (2026-10-25): HandheldGpuInit
#include "cpu/mf2_texts.h"  // mf2 (2026-10-25): TextsInit
#include "cpu/mf2_images.h"  // mf2 (2026-10-25): ImagesInit
#include "cpu/mf2_layouts.h"  // mf2 (2026-10-25): LayoutsInit
#include "cpu/mf2_switch_buttons.h"  // mf2 (2026-10-25): SwitchButtonsInit
#include "cpu/mf2_texture_sources.h"
#include "profiler/profiler.h"
#include "pgo_switch.h"
#if MF2_RENUT_RENDERER
#include "renut_engine/gpu/mf2_renut_select.h"
#include "renut_engine/gpu/overlay/app_integration.h"
#if REX_PLATFORM_SWITCH
#include "renut_engine/gpu/nx_shaders/shader_prepass_switch.h"
#include "renut_engine/gpu/nx_shaders/boot_menu_switch.h"
#include "renut_engine/gpu/nx_shaders/thread_alloc.h"  // mf2 (2026-10-26): HeapSitesEnable
#endif
#endif

class Mf2App : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<Mf2App>(new Mf2App(ctx, "mf2", PPCImageConfig));
  }

  void OnPreSetup(rex::RuntimeConfig& config) override {
    mf2::romfs::Preload();  // mf2 (2026-11-09): the NRO's romfs into RAM, the NRO file closed
#if REX_PLATFORM_SWITCH && MF2_RENUT_RENDERER
    // mf2 (2026-10-26): the memory report's heap sites (renut::nxs::HeapSitesReport), from here on: before the
    // shader store, the DKSH cache and the rest of the start-up's big blocks.
    if (REXCVAR_GET(log_diagnostics)) {
      renut::nxs::HeapSitesEnable();
      RexSwitchStackWatermarks(true);  // mf2 (2026-10-26): the report's host stack depths
    }
#endif
#if MF2_PGO_GENERATE
    mf2::StartPgoDumper();
#endif
    mf2::ApplyMasterSwitches();
    mf2::HandheldGpuInit();  // mf2 (2026-10-25): mf2_handheld_gpu_460
#if MF2_RENUT_RENDERER
    if (mf2::renut_gpu::Active()) {
      // No SDK graphics system and no GPU plugin: the renderer is the app's.
      renut::gpu::ConfigureRuntime(config);
#if REX_PLATFORM_SWITCH
      // mf2 (2026-10-25): the boot menu (language, frame interval, resolution, anti-aliasing, upscaler): at the
      // first start (no mf2_settings.ini) or with the left stick held pressed in; its settings applied at every
      // start. Before the shader pre-pass: when the shaders have to be compiled again (a new build), the menu does
      // not wait for it (the pre-pass reads none of the menu's settings).
      // mf2_nx (2026-12-17, from FNXF XIII-2 of 2026-12-02): the window's present helper (mf2_async_present) is not
      // started by the menu's or the pre-pass's frames: its thread's memory would be made among what they build and
      // stay there for the whole run. The game's first frame starts it.
      RexSwitchPerfAsyncPresentHold(1);
      renut::nxs::RunBootMenu(user_data_root());  // mf2 (2026-10-28): the achievements
      // mf2 (2026-10-21): the game's shaders, found in its files, translated and compiled on the console before
      // the window exists (the pre-pass draws on it itself); at once when they all are already.
      // mf2_nx (2026-12-13): Mafia II's shaders are all in assets/shaders/ShaderCache.sc (nx_shaders/shader_scan.h
      // ScanShaderCache), the only file the pre-pass reads: no other game file and no DLC package has shaders (LR
      // scanned every .bin and its DLC folders). The DLC packages themselves are read by the content manager as LR's:
      // /switch/mf2_nx/dlcs/<package>/ (sdk content_manager.cpp content_dlc_root; the extracted package: its
      // "content" list, sds*, game_edit; no Headers needed, the folder's name is the package's).
      renut::nxs::RunSwitchShaderPrepass("sdmc:/switch/mf2_nx/assets");
#if MF2_PGO_GENERATE
      // mf2 (2026-10-26): the counts up to here (the pre-pass, when it compiled) as a part of their own.
      mf2::PgoDump("prepass");
#endif
      // mf2 (2026-12-01): the common pool (nx_shaders/thread_alloc.h) is made only here. The boot menu and the shader
      // pre-pass above (one screen, one heap) have the whole heap to themselves, and what they held is freed by now;
      // before, the pool's 1,920 MB was reserved at the process's first allocation and a pre-pass with no shader
      // stored yet ran out of heap beside it. Then the game's start-up and the renderer's device take theirs from it.
      // mf2 (2026-12-02): with the heap's state in the line (what the pre-pass left: the pool takes fewer
      // pieces where the game's own large blocks would not fit beside it, thread_alloc.h kGameBlocksMB).
      RexSwitchPerfAsyncPresentHold(0);  // mf2_nx (2026-12-17): the game's first queue call decides and starts it
      {
        renut::nxs::PoolStartInfo pool{};
        renut::nxs::PoolStart(&pool);
        REXLOG_INFO("[pool] common pool made after the boot menu and the shader pre-pass: {} of {} pieces of 64 MB{}{}; "
                    "the heap before it: {} MB in use, largest free block {} MB, {} empty slab chunks given back; after "
                    "it: largest free block {} MB",
                    pool.pieces, renut::nxs::kPoolPieces,
                    pool.pieces ? "" : " (no room for it in one piece: the reservations of before)",
                    pool.pieces && !pool.game_blocks_fit ? " (the game's large blocks do NOT fit beside it)" : "",
                    pool.heap_in_use >> 20, pool.largest_before >> 20, pool.chunks_freed, pool.largest_after >> 20);
      }
#endif
    }
#endif
    // mf2 (2026-10-25): the language pack (mf2_lang, which the boot menu sets: so after it): its characters,
    // then its texts (written with them), its pictures and layouts, then the file reads watched (for its changes to
    // the game's files: mf2_wpd_patch.cpp; and mf2_diag_texture_sources).
    mf2::GlyphsInit();
    mf2::TextsInit();
    mf2::ImagesInit();
    mf2::LayoutsInit();
    mf2::SwitchButtonsInit();  // mf2 (2026-10-25): the controller picture
    mf2::TextureSourcesInit();
    rex::QuietUnlessAsked();  // mf2_nx (2026-12-26, the user): the menu's logging options are set by now
  }

#if MF2_RENUT_RENDERER
  void OnWindowPixelSizeChanged(uint32_t pixel_width, uint32_t pixel_height) override {
    rex::ReXApp::OnWindowPixelSizeChanged(pixel_width, pixel_height);
    if (mf2::renut_gpu::Active()) renut::gpu::OnWindowResized();
  }
#endif

  void OnPostSetup() override {
    mf2::LogEnhancements();
    mf2::profiler::Start();  // mf2 (2026-10-24): the Switch CPU profiler, when mf2_cpu_profiler asks for it
  }

  void OnShutdown() override {
#if MF2_PGO_GENERATE
    mf2::PgoDump();
#endif
#if MF2_RENUT_RENDERER
    if (mf2::renut_gpu::Active()) renut::gpu::ShutdownRenderer();
#endif
  }

  // The game's files. Switch: always sdmc:/switch/mf2_nx/assets. PC: game_data_root from mf2.toml, else an
  // "assets" folder next to the executable.
  void OnConfigurePaths(rex::PathConfig& paths) override {
#if REX_PLATFORM_SWITCH
    // The rooted form: libstdc++ takes "sdmc:/..." for a relative path and std::filesystem::absolute put the current
    // directory in front of it (Runtime::SetupVfs threw: "sdmc:/switch/mf2_nx/sdmc:/switch/mf2_nx/assets").
    // newlib resolves "/switch/..." on the SD card.
    paths.game_data_root = "/switch/mf2_nx/assets";
    // mf2 (2026-11-10): the title update's data files (filelist_patch_e / _scr_e, white_patch_e / _scr_e) sit
    // next to default.xex, and LR opens them through UPDATE:\ (with no update: device the patch's files were never
    // read). An update_data_root in mf2.toml still wins.
    if (paths.update_data_root.empty())
      paths.update_data_root = paths.game_data_root;
    // mf2 (2026-10-23): the user data (saves, achievements, the runtime's cache) in a "User" folder next to the
    // NRO, not in "mf2" (the SDK's default: the app's name under the user folder, which on the Switch is the NRO's
    // folder). A user_data_root / cache_root in mf2.toml still wins (rex_app.cpp applies it after this).
    paths.user_data_root = "/switch/mf2_nx/User";
    paths.cache_root = "/switch/mf2_nx/User/cache";
    // mf2 (2026-11-10): the saves of FF XIII (535107E4) and FF XIII-2 (53510806), this game's XEX alternate
    // title IDs, from FNXF XIII's and FNXF XIII-2's folders, unless mf2.toml names others (FF XIII-2 reads FF
    // XIII's the same way: the XDK's cross-title enumeration, XamContentAggregateCreateEnumerator). Not tested in LR yet.
    if (REXCVAR_GET(content_alternate_roots).empty())
      REXCVAR_SET(content_alternate_roots,
                  std::string("535107E4=/switch/fnxf_xiii/User;53510806=/switch/fnxf_xiii-2/User"));
#else
    if (!paths.game_data_root.empty()) return;
    const auto folder = rex::filesystem::GetExecutableFolder();
    std::error_code ec;
    if (!folder.empty() && std::filesystem::is_directory(folder / "assets", ec))
      paths.game_data_root = folder / "assets";
    if (paths.update_data_root.empty())
      paths.update_data_root = paths.game_data_root;  // the title update's data files (see the Switch branch)
#endif
  }

  std::optional<rex::PathConfig> OnFinalizePaths(const rex::PathConfig& defaults,
                                                 std::function<void(rex::PathConfig)> resume) override {
#if MF2_RENUT_RENDERER
    // The window exists here: Renut's renderer comes up before the game starts.
    if (mf2::renut_gpu::Active())
      renut::gpu::StartRenderer();
#endif
    return rex::ReXApp::OnFinalizePaths(defaults, std::move(resume));
  }
};
