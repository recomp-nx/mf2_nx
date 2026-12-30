# mf2: an Xbox 360 game recompiled with ReXGlue, for the Nintendo Switch (only: no PC build since 2026-10-29).
#
# The renderer: reNut's Direct3D-level renderer through plume's deko3d back end.

cmake_minimum_required(VERSION 3.25)
project(mf2 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT REXGLUE_PLATFORM_SWITCH)
    message(FATAL_ERROR "mf2 builds for the Nintendo Switch only: configure with "
                        "tools/switch/cmake/switch-devkitA64.cmake (build_switch.py does it)")
endif()

# Switch toolchain flags (see the measurements behind them in the project's history).
add_compile_options(-mearly-ra=none -mno-outline-atomics)
add_link_options(-mearly-ra=none)

# mf2 (2026-10-30): the optimisation level and link-time optimisation (build_switch.py --opt O2|O3 --lto, the
# build_switch_o2_lto.bat / build_switch_o3_lto.bat builds, each in a folder of its own). Set before the SDK is added,
# so its targets get them too. MF2_OPT empty: as before (-O3: CMake's Release flags and the SDK's own).
# uam keeps its own -O2 (its CMakeLists), the function registration its -O0 (below). With MF2_LTO, every C and C++
# object but uam's (thirdparty/plume/CMakeLists.txt: Mesa's front end came out wrong with it) holds GCC's intermediate
# code (no machine code: -flto's default, no fat objects) and the NRO's link compiles
# the whole program at once, with the same level (-flto=auto: the link uses as many jobs as there are cores), and
# -fipa-pta. With PGO: the counters are placed when each file is compiled, so a profile made at the same level without
# LTO fits (build_switch.py: pgo/ for -O3, pgo-o2/ for -O2).
set(MF2_OPT "" CACHE STRING "Optimisation level of every target: O2, O3, or empty (O3, as before)")
option(MF2_LTO "Link-time optimisation of the whole NRO" OFF)
if(MF2_OPT)
    if(NOT MF2_OPT MATCHES "^O[23]$")
        message(FATAL_ERROR "MF2_OPT is O2, O3 or empty, not '${MF2_OPT}'")
    endif()
    set(CMAKE_C_FLAGS_RELEASE "-${MF2_OPT} -DNDEBUG")
    set(CMAKE_CXX_FLAGS_RELEASE "-${MF2_OPT} -DNDEBUG")
    set(REXGLUE_RELEASE_OPT "-${MF2_OPT}")
endif()
set(MF2_OPT_FLAG "-O3")
if(MF2_OPT)
    set(MF2_OPT_FLAG "-${MF2_OPT}")
endif()
if(MF2_LTO)
    # -fipa-pta: points-to analysis across functions (and, at the LTO link, across the whole program): which memory a
    # pointer can reach, so loads and stores through others may move past it. Its cost grows with the program: the
    # link's time and memory above all.
    add_compile_options($<$<COMPILE_LANGUAGE:C,CXX>:-flto=auto> $<$<COMPILE_LANGUAGE:C,CXX>:-fipa-pta>)
    # The link compiles the code: the same level, and the options the results depend on given again (GCC keeps them
    # with each function too): no fused multiply-add (the guest's float results), no outline atomics.
    add_link_options(-flto=auto ${MF2_OPT_FLAG} -fipa-pta -ffp-contract=off -fno-strict-aliasing
                     -mno-outline-atomics)
    # mf2_nx (2026-12-20, the user: "incremental lto"): GCC 15's incremental LTO (devkitA64 is GCC 16.1). The link's
    # code generation (LTRANS) results are cached per partition in <build folder>/lto-cache, a folder that must exist
    # (made here, at configure time); a partition the next link produces again is taken from the cache instead of
    # being compiled. The whole-program analysis (WPA, one thread, with -fipa-pta) still runs at every link.
    # -flto-partition=cache: GCC's partitioning made for the cache (related symbols kept together, so a small change
    # touches few partitions); the default is "balanced". -flto-incremental-cache-size: entries (one a partition)
    # after which the oldest are pruned, a soft limit: 512 is about four links' partitions (128 each by default).
    # Several links may share the cache (GCC locks it). MF2_LTO_INCREMENTAL=OFF: the links as before.
    option(MF2_LTO_INCREMENTAL "With MF2_LTO: cache the link's code generation per partition (GCC -flto-incremental)" ON)
    if(MF2_LTO_INCREMENTAL)
        set(MF2_LTO_CACHE "${CMAKE_BINARY_DIR}/lto-cache")
        file(MAKE_DIRECTORY "${MF2_LTO_CACHE}")
        add_link_options("-flto-incremental=${MF2_LTO_CACHE}" -flto-incremental-cache-size=512 -flto-partition=cache)
    endif()
endif()
message(STATUS "mf2: optimisation ${MF2_OPT_FLAG}, link-time optimisation ${MF2_LTO} (incremental: ${MF2_LTO_INCREMENTAL})")

# mf2 (2026-10-21): profile-guided optimisation (src/pgo_switch.h). MF2_PGO=generate: every target (set before the SDK is added, so its targets too) compiled
# and linked with -fprofile-generate (the counts go to /switch/mf2_nx/pgo on the SD card); MF2_PGO=use: with
# -fprofile-use from MF2_PGO_DIR (the folder copied back from the console), in the same build folder (GCC names a
# profile after the object's path).
set(MF2_PGO "" CACHE STRING "Profile-guided optimisation: generate, use or empty")
set(MF2_PGO_DIR "${CMAKE_BINARY_DIR}/pgo" CACHE PATH "The profile (MF2_PGO=use)")
# mf2 (2026-10-25): the prefix as GCC sees the object's path. GCC compares it byte for byte with its working
# folder (getpwd: backslashes on Windows) joined to the object's name, so a prefix with forward slashes never matched
# there ("does not start with profile prefix"): every profile kept the whole path, out#switch-pgo#... in the profiling
# build, which the release in out/switch then looked for as out#switch#... and never found.
if(CMAKE_HOST_WIN32)
    file(TO_NATIVE_PATH "${CMAKE_BINARY_DIR}" MF2_PGO_PREFIX)
else()
    set(MF2_PGO_PREFIX "${CMAKE_BINARY_DIR}")
endif()
# mf2 (2026-10-26): the profiling build numbers its functions inside their file (the same wherever the project
# is) and writes each object's function list (-ftest-coverage: a .gcno beside it, the code unchanged); the release
# keeps GCC's own ids (a hash of the name, and for a function not visible outside its file also of its source's path),
# and tools/pgo_unpack.py gives every function of the profile the id the release looks for (tools/pgo_functions.py).
# The release cannot number them too: GCC crashes at -fprofile-use on a file with a C++ thunk when it does
# (read_thunk_profile; threading_posix.cpp, "internal compiler error: Segmentation fault").
set(MF2_PGO_ID --param=profile-func-internal-id=1 -ftest-coverage)
# mf2 (2026-12-06, from FNXF XIII-2): the indirect-call census (tools/indirect_calls.py) in the Switch build, only
# while app/indirect_census_on.txt exists (a diagnostic build: every bctrl reports its target).
# mf2 (2026-12-06, from FNXF XIII-2's 2026-11-19): the dead-register passes (tools/leaf_dead_stores.py,
# tools/dead_ctx_defs.py). app/dead_defs_off.txt: every register written as before. app/dead_defs_poison.txt: a TEST
# build: each register the passes call dead gets 0xDEADBEEF... (a signalling NaN for floats).
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/dead_defs_off.txt")
    add_compile_definitions(REX_DEAD_DEFS_KEEP=1 REX_LEAF_DEAD_KEEP=1)
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/dead_defs_poison.txt")
    add_compile_definitions(REX_DEAD_DEFS_POISON=1 REX_LEAF_DEAD_POISON=1)
endif()
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/indirect_census_on.txt")
    add_compile_definitions(REX_INDIRECT_CENSUS_ON=1)
endif()
# mf2_nx (2026-12-16, the door test): app/passes_off.txt: a TEST build with the post-codegen passes' forms off, each
# macro back to the generated behaviour (dead register writes kept, read-only constants loaded, no loop / leaf locals,
# the full loop barrier, no inline copies of leaves or memcpy / memset, the legacy CAS, the full MSR fence, integer
# float loads, the plain vsel / vperm / NEON forms, double-precision single arithmetic, no promoted indirect calls,
# guest accesses volatile). The store cards stay (Renut relies on them).
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/passes_off.txt")
    add_compile_definitions(REX_DEAD_DEFS_KEEP=1 REX_LEAF_DEAD_KEEP=1 REX_RO_CONSTANTS_OFF=1 REX_RO_CFG_OFF=1
        REX_LEAF_LOCALS_OFF=1 REX_LOOP_LOCALS_OFF=1 REX_LOOP_BARRIER_FULL=1 REX_INLINE_LEAVES_OFF=1
        REX_INLINE_MEMCALLS_OFF=1 REX_GUEST_CAS_LEGACY=1 REX_MSR_FENCE_FULL=1 REX_FLOAT_LOADS_INTEGER=1 REX_VSEL_OFF=1
        REX_VPERM1_OFF=1 REX_VEC_NEON_FORMS_OFF=1 REX_SINGLE_FLOATS_OFF=1 REX_PROMOTED_CALLS_OFF=1
        REX_GUEST_VOLATILE=volatile)
endif()
# mf2 (2026-12-12): the direct-call edge census (tools/edge_census.py tags the sites only while the file exists;
# src/cpu/mf2_edge_census.cpp counts and writes them with mf2_diag_edge_census).
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/edge_census_on.txt")
    add_compile_definitions(REX_EDGE_CENSUS_ON=1)
endif()
if(MF2_PGO STREQUAL "generate")
    # 2026-10-22: no value profiling (-fno-profile-values): its indirect-call profiler in devkitA64's prebuilt libgcov
    # reads its thread-local through TPIDR_EL0, which Horizon does not set for homebrew (libnx's TLS is behind
    # TPIDRRO_EL0, -mtp=soft): the first indirect call faulted and the instrumented build hung before its log
    # mf2 (2026-10-24): -fprofile-prefix-path: each profile named after its object's path inside the build folder
    # (a#b#c.gcda), not the whole path of this PC: the profiling build has a folder of its own (build_switch.py --pgo
    # generate: out/switch-pgo) and the release finds the counts by the same names in out/switch.
    add_compile_options(-fprofile-generate=/switch/mf2_nx/pgo -fprofile-update=prefer-atomic -fno-profile-values
                        -fprofile-prefix-path=${MF2_PGO_PREFIX} ${MF2_PGO_ID})
    # mf2 (2026-10-25): every object's profile registered with src/pgo_switch.cpp instead of libgcov (one file per
    # run written there; libgcov's one file per object never finished on the SD card).
    add_link_options(-fprofile-generate=/switch/mf2_nx/pgo -fno-profile-values -Wl,--wrap=__gcov_init)
    add_compile_definitions(MF2_PGO_GENERATE=1)
    # mf2 (2026-10-30): where src/pgo_switch.cpp writes its runs (the -O2 profiling build: /switch/mf2_nx/pgo-o2,
    # build_switch.py). The counters' own names keep /switch/mf2_nx/pgo (tools/pgo_unpack.py reads them so).
    set(MF2_PGO_RUN_DIR "/switch/mf2_nx/pgo" CACHE STRING "The SD card's folder for the profiling build's runs")
    add_compile_definitions(MF2_PGO_RUN_DIR="${MF2_PGO_RUN_DIR}")
elseif(MF2_PGO STREQUAL "use")
    # 2026-10-25: -Wno-missing-profile dropped: an object without its counts is now reported (a path mismatch showed
    # nothing before).
    # mf2 (2026-10-26): -fprofile-correction: counts that do not add up (a branch's edges against its block's
    # count) are smoothed instead of stopping the build ("corrupted profile info: profile data is not flow-consistent",
    # glcpp-parse.y): the pre-pass part scaled down by tools/pgo_unpack.py rounds each count on its own, its snapshot
    # was taken while threads ran, and the counters of code several threads run are not updated as one.
    add_compile_options(-fprofile-use=${MF2_PGO_DIR} -fprofile-partial-training -fprofile-correction
                        -fno-profile-values -Wno-coverage-mismatch -fprofile-prefix-path=${MF2_PGO_PREFIX})
    add_link_options(-fprofile-use=${MF2_PGO_DIR} -fprofile-partial-training -fprofile-correction
                     -fno-profile-values)
    # mf2 (2026-10-26): the profile's id (build_switch.py: from pgo/'s runs) in every compile line: a new
    # profile compiles everything again with it, the same one nothing (the .gcda files are not in ninja's dependencies).
    if(MF2_PGO_PROFILE_ID)
        add_compile_definitions(MF2_PGO_PROFILE_ID=${MF2_PGO_PROFILE_ID})
    endif()
endif()

include(generated/rexglue.cmake)
# mf2 (2026-10-26): the function registration (one function of about 44 000 calls, run once at start) without
# optimisation: GCC's -O2 on it took 81 minutes on one core, the build's longest step by far. Appended to the generated
# sources' options, so it comes after -O2 and wins. Without the precompiled header (made with -O2, GCC refuses it for
# -O0: "not used because '__OPTIMIZE__' not defined"); the file includes the same headers itself (mf2_init.h).
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/generated/default/mf2_register.cpp" APPEND PROPERTY COMPILE_OPTIONS -O0)
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/generated/default/mf2_register.cpp" PROPERTY SKIP_PRECOMPILE_HEADERS ON)
# mf2_nx (2026-12-13): the same for the two DLLs' registrations (Mafia2LoaderLib: 6 851 functions, 0.37 MB;
# Mafia2_ReleaseDLL: 69 055, 3.6 MB). At -O3 the release's held the first full build at step 1121/1147.
foreach(_mf2_module loaderlib release)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/generated/${_mf2_module}/mf2_register.cpp" APPEND PROPERTY COMPILE_OPTIONS -O0)
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/generated/${_mf2_module}/mf2_register.cpp" PROPERTY SKIP_PRECOMPILE_HEADERS ON)
endforeach()
set(MF2_SOURCES
    src/main.cpp
    src/cpu/mf2_enhancements.cpp
    src/mf2_renderer_shared.cpp
    src/mf2_stall_dump.cpp
    src/cpu/mf2_native_zlib.cpp  # mf2_nx (2026-12-14): ported to MF2 (the release DLL's zlib and the loader's first)
    src/cpu/mf2_native_cull.cpp  # mf2_nx (2026-12-14): the render layer's box-against-planes tests (mf2_native_cull)
    src/cpu/mf2_native_render.cpp  # mf2_nx (2026-12-14): the render layer's hottest functions (mf2_native_render, C4)
    src/cpu/mf2_native_device.cpp  # mf2_nx (2026-12-26): the engine's Direct3D object read directly (mf2_native_device_verify)
    src/cpu/mf2_native_collide.cpp  # mf2_nx (2026-12-17): the PhysX step's box-against-tree collider (mf2_native_collide)
    src/cpu/mf2_native_fmod_reverb.cpp  # mf2_nx (2026-12-17): FMOD's SFX reverb, the mixer thread's hottest function (mf2_native_fmod_reverb)
    src/cpu/mf2_fmod_doubles.cpp  # mf2_nx (2026-12-17): the mixer's two low-pass units and its connection mix without the round trips to float (mf2_fmod_doubles)
    src/cpu/mf2_native_physx_solve.cpp  # mf2_nx (2026-12-17): two row loops of the PhysX solver (mf2_native_physx_solve)
    src/cpu/mf2_native_cloth.cpp  # mf2_nx (2026-12-18): the cloth solver's constraint pass (mf2_native_cloth)
    src/cpu/mf2_indirect_census.cpp  # mf2 (2026-12-06, from FNXF XIII-2): mf2_diag_indirect_census
    src/cpu/mf2_edge_census.cpp  # mf2 (2026-12-12): mf2_diag_edge_census (app/edge_census_on.txt)
    src/cpu/mf2_parallel_memmove.cpp  # mf2 (2026-11-06): the game's large memmoves on 3 cores
    src/mf2_romfs.cpp  # mf2 (2026-11-06): the port's own files in the NRO's romfs
    src/cpu/mf2_texture_sources.cpp  # mf2 (2026-10-25): mf2_diag_texture_sources
    src/cpu/mf2_lang_pack.cpp  # mf2 (2026-10-25): mf2_lang (lang/<name>.zip)
    src/cpu/mf2_glyphs.cpp  # mf2 (2026-10-25): the language pack's characters in the game's fonts
    src/cpu/mf2_images.cpp  # mf2 (2026-10-25): the language pack's pictures
    src/cpu/mf2_layouts.cpp  # mf2 (2026-10-25): the language pack's UI layout changes
    src/cpu/mf2_wpd_patch.cpp  # mf2 (2026-10-25): changes to the game's WPD files as they load
    src/cpu/mf2_switch_buttons.cpp  # mf2 (2026-10-25): mf2_switch_buttons
    src/cpu/mf2_switch_controller.cpp  # mf2_nx (2026-12-14): mf2_switch_controller (the Controls screen's Pro Controller)
    src/cpu/mf2_press_start.cpp  # mf2_nx (2026-12-16): mf2_press_start_plus (the start screen's "Press START" with a +)
    src/cpu/mf2_main_menu.cpp  # mf2_nx (2026-12-14): mf2_main_menu_no_dlc (no DOWNLOADABLE CONTENT in the main menu)
    src/cpu/mf2_loading_screen.cpp  # mf2_nx (2026-12-16): mf2_loading_no_esrb (the first loading picture without the rating)
    src/cpu/mf2_subtitles.cpp  # mf2_nx (2026-12-16): mf2_subtitle_scale (the subtitles' text height)
    src/cpu/mf2_frame_step.cpp  # mf2_nx (2026-12-29): a locked frame's step of time never shorter than it is shown
    src/cpu/mf2_movie_wait.cpp  # mf2_nx (2026-12-16): mf2_movie_frame_sleep (a movie's frame wait sleeps)
    src/cpu/mf2_present_hold.cpp  # mf2_nx (2026-12-17): mf2_present_no_vblank_hold (the game's present thread without its vblank hold)
    src/cpu/mf2_dialog_text.cpp  # mf2_nx (2026-12-17): mf2_dialog_message_larger (the simple dialogs' message at 0.04, in code)
    src/cpu/mf2_loading_text.cpp  # mf2_nx (2026-12-18): mf2_loading_text_scale (the loading screens' texts 1.5x, in code)
    src/cpu/mf2_menu_show.cpp  # mf2_nx (2026-12-19): mf2_menu_show (menu items the 360 build hides, shown)
    src/cpu/mf2_hd_fonts.cpp  # mf2_nx (2026-12-18): mf2_hd_fonts (the font atlases made from TrueType fonts)
    src/cpu/mf2_hd_fonts_gen.cpp  # mf2_nx (2026-12-18): mf2_hd_fonts' atlas generation (stb_truetype)
    src/cpu/mf2_door_diag.cpp  # mf2_nx (2026-12-16): mf2_diag_doors (the doors' objects logged)
    src/cpu/mf2_frame_diag.cpp  # mf2_nx (2026-12-16): mf2_diag_render_frames (the Render thread's frame timed)
    src/cpu/mf2_scene_size.cpp  # mf2_nx (2026-12-14): the game's scene size (mf2_render_height)
    src/cpu/mf2_stubs.cpp  # mf2_nx (2026-12-13): the names the renderer, the boot menu and main.cpp use from the files left out
    src/cpu/mf2_handheld_gpu.cpp  # mf2 (2026-10-25): mf2_handheld_gpu_460
    src/cpu/mf2_bink_ffmpeg.cpp  # mf2_nx (2026-12-14): the Bink 1 movies' video by FFmpeg (mf2_bink_ffmpeg)
    # mf2 (2026-10-24): the CPU profiler (mf2_cpu_profiler: the sampler, slow-frame reports, stall watchdog)
    src/profiler/profiler.cpp
    src/profiler/cpu_profiler_switch.cpp
    src/profiler/stall_watch_switch.cpp
)

if(MF2_PGO STREQUAL "generate")
    list(APPEND MF2_SOURCES src/pgo_switch.cpp)
endif()

add_executable(mf2 ${MF2_SOURCES})
# mf2 (2026-12-17, gameplay CPU): line tables for the profiler (-g1; the code is the same).
target_compile_options(mf2 PRIVATE $<$<COMPILE_LANG_AND_ID:CXX,GNU>:-g1>)

# mf2 (2026-11-09): FF XIII's budgeted heap compaction walk (made here from its sub_8279A0B8, with
# cpu/mf2_mover_diag.cpp) is out until that function is found in FF XIII-2.
rexglue_setup_target(mf2 GPU_PLUGINS xenos)
# mf2 (2026-10-24): the linked Switch executable as out/switch/mf2_nx.elf (it had no extension); the NRO is made
# from it (rexglue_switch.cmake) and keeps its name, mf2.nro.
set_target_properties(mf2 PROPERTIES SUFFIX ".elf")

if(TARGET rexcore)
    target_compile_definitions(rexcore PRIVATE REX_SWITCH_FALLBACK_EXE="/switch/mf2_nx/mf2_nx.nro")
endif()

# The renderer: reNut's Direct3D-level renderer on plume's deko3d back end.
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/mf2_renut_gpu.cmake")

# The guest's float results must not change (no fused multiply-add it did not have), and the translated code reads
# the same memory as different types.
# mf2_nx (2026-12-13): the two DLLs' generated code too (their object libraries from generated/default/dll_targets.cmake):
# the first full build compiled them without these two options (fused multiply-adds, strict aliasing).
set(MF2_GENERATED_TARGETS mf2 mf2_recomp mf2_Mafia2LoaderLib mf2_Mafia2_ReleaseDLL)
foreach(_t ${MF2_GENERATED_TARGETS})
    if(TARGET ${_t})
        target_compile_options(${_t} PRIVATE -ffp-contract=off -fno-strict-aliasing)
    endif()
endforeach()
# mf2 (2026-11-01, diagnostic): build_switch.py --portable-fp: the instruction helpers of rex/ppc in their portable
# form (the expressions the code generator emitted before the AArch64 ones: as on x86, close to Xenia) instead of the
# AArch64 forms (vmx_fp.h's NEON paths, fpu_est.h's hardware tables, intrinsics.h's NEON helpers, context.h's record
# form). To tell whether one of those changes what the game does.
# mf2_nx (2026-12-15, renut_nx_ultimate_base's idea 258, RENUT_HIDDEN_SYMBOLS): every declaration after rex/platform.h
# hidden on the Switch (sdk/include/rex/platform.h), so a variable of another file is read without loading its address from
# the global offset table first. Exact. OFF: default visibility, as before.
# mf2_nx (2026-12-15, later): OFF by default: no measurable gain (runs cpu_base2 / hs1), and 8,526 -Wattributes
# warnings in a full build ("declared with greater visibility than the type of its field").
# mf2_nx (2026-12-15, later): opt-in (REX_HIDDEN_VISIBILITY; it was opt-out, which the SDK's targets, made before this
# line, never got). ON reaches this directory's targets only; the SDK's would need it before rexglue.cmake.
option(MF2_HIDDEN_SYMBOLS "Switch: the program's own symbols hidden (exact)" OFF)
if(MF2_HIDDEN_SYMBOLS)
    add_compile_definitions(REX_HIDDEN_VISIBILITY)
endif()
# mf2_nx (2026-12-15, renut_nx_ultimate_base's idea 259, its RENUT_HOT_DATA; here MF2_HOT_DATA): the runtime's busy
# variables (app/config/hot_data.txt, made from a console profile by tools/hot_data_mf2.py) side by side at the front of
# .data, by who uses them: the build's switch.specs links with switch-hot.ld, libnx's switch.ld with those input sections
# first (tools/hot_data_ld.py, the base's). The same variables and code, other addresses. Names a build does not have are
# ignored. OFF: libnx's script, as before.
# mf2_nx (2026-12-15, later): OFF by default: no measurable gain (runs hs1 / hot1), and the linker's warning
# "section `.data' type changed to PROGBITS".
option(MF2_HOT_DATA "Switch: the busy variables of app/config/hot_data.txt on cache lines of their own (exact)" OFF)
if(MF2_HOT_DATA AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/config/hot_data.txt")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    file(READ "${CMAKE_BINARY_DIR}/switch.specs" _mf2_specs)
    string(REGEX MATCH "-T ([^ ]*\\.ld)" _mf2_hot_match "${_mf2_specs}")
    set(_mf2_hot_in "${CMAKE_MATCH_1}")
    set(_mf2_hot_out "${CMAKE_BINARY_DIR}/switch-hot.ld")
    if(Python3_EXECUTABLE AND _mf2_hot_in AND NOT _mf2_hot_in STREQUAL _mf2_hot_out)
        execute_process(
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/../tools/hot_data_ld.py" --ld "${_mf2_hot_in}"
                    --list "${CMAKE_CURRENT_SOURCE_DIR}/config/hot_data.txt" --out "${_mf2_hot_out}"
            RESULT_VARIABLE _mf2_hot_result OUTPUT_VARIABLE _mf2_hot_text ERROR_VARIABLE _mf2_hot_text
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(NOT _mf2_hot_result EQUAL 0)
            message(FATAL_ERROR "MF2_HOT_DATA: ${_mf2_hot_text}")
        endif()
        string(REPLACE "${CMAKE_MATCH_0}" "-T ${_mf2_hot_out}" _mf2_specs "${_mf2_specs}")
        file(WRITE "${CMAKE_BINARY_DIR}/switch.specs" "${_mf2_specs}")
        set_property(TARGET mf2 APPEND PROPERTY LINK_DEPENDS "${_mf2_hot_out}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/config/hot_data.txt")
        message(STATUS "${_mf2_hot_text} (MF2_HOT_DATA)")
    else()
        message(STATUS "MF2_HOT_DATA: no Python or no linker script in switch.specs, the variables stay where they are")
    endif()
endif()
# mf2_nx (2026-12-20): the prefetch rules in the generated code (tools/prefetch_ahead.py, app/config/prefetch_ahead.txt):
# compiled in, with no run-time test (the user tested them on the console, 2026-12-20), and the natives' lines from the
# same search (mf2_native_render.cpp, mf2_native_fmod_reverb). OFF: neither. MF2_PREFETCH_AHEAD_L2: every rule's line
# into the L2 only.
option(MF2_PREFETCH_AHEAD "The prefetch rules in the generated code and the natives" ON)
option(MF2_PREFETCH_AHEAD_L2 "With MF2_PREFETCH_AHEAD: every rule's line into the L2 only (a measurement)" OFF)
if(MF2_PREFETCH_AHEAD)
    foreach(_t ${MF2_GENERATED_TARGETS})
        if(TARGET ${_t})
            target_compile_definitions(${_t} PRIVATE MF2_PREFETCH_AHEAD=1)
            if(MF2_PREFETCH_AHEAD_L2)
                target_compile_definitions(${_t} PRIVATE MF2_PREFETCH_AHEAD_L2=1)
            endif()
        endif()
    endforeach()
endif()
message(STATUS "mf2: prefetch rules ${MF2_PREFETCH_AHEAD} (L2 only: ${MF2_PREFETCH_AHEAD_L2})")
# mf2_nx (2026-12-20, the user: "mode 0 - ok, dcbt make this on ..., cas barrier - ok"): three run-time switches of the
# generated code fixed at compile time (each was a load and a branch at every site; tools/msr_fences.py,
# tools/guest_cas.py, rex/ppc/context.h, rex/ppc/interlocked.h). Each option brings its run-time form back.
option(MF2_GUEST_ATOMIC_LOCK_SWITCH "Diagnostic: the run-time guest lock mode (mf2_guest_atomic_lock); OFF: mode 0" OFF)
option(MF2_ATOMIC_LEGACY_BARRIER_SWITCH "Diagnostic: the run-time dmb after the guest's atomic pairs (g_rex_atomic_legacy_barrier)" OFF)
option(MF2_DCBT_PREFETCH "The game's dcbt / dcbtst as host prefetches (OFF: they do nothing)" ON)
foreach(_t ${MF2_GENERATED_TARGETS})
    if(TARGET ${_t})
        if(MF2_GUEST_ATOMIC_LOCK_SWITCH)
            target_compile_definitions(${_t} PRIVATE REX_GUEST_ATOMIC_LOCK_SWITCH=1)
        endif()
        if(MF2_ATOMIC_LEGACY_BARRIER_SWITCH)
            target_compile_definitions(${_t} PRIVATE REX_ATOMIC_LEGACY_BARRIER_SWITCH=1)
        endif()
        if(NOT MF2_DCBT_PREFETCH)
            target_compile_definitions(${_t} PRIVATE REX_DCBT_PREFETCH_OFF=1)
        endif()
    endif()
endforeach()
message(STATUS "mf2: guest lock switch ${MF2_GUEST_ATOMIC_LOCK_SWITCH}, legacy barrier switch "
               "${MF2_ATOMIC_LEGACY_BARRIER_SWITCH}, dcbt prefetch ${MF2_DCBT_PREFETCH}")
option(MF2_OLD_RENDER_PATH "Debugging: the old way of drawing built in too (src/mf2_render_path.h; build_switch.py --old-render-path)" OFF)
if(MF2_OLD_RENDER_PATH)
    foreach(_t mf2 mf2_renut_gpu)
        if(TARGET ${_t})
            target_compile_definitions(${_t} PRIVATE MF2_OLD_RENDER_PATH=1)
        endif()
    endforeach()
endif()
option(MF2_PORTABLE_FP "Diagnostic: the portable forms of the PowerPC instruction helpers" OFF)
if(MF2_PORTABLE_FP)
    foreach(_t ${MF2_GENERATED_TARGETS})
        if(TARGET ${_t})
            target_compile_definitions(${_t} PRIVATE REX_VMX_FP_PORTABLE=1 REX_VMX_HELPERS_X86_FORM=1
                                                     REX_SETFROMMASK_MOVEMASK=1)
        endif()
    endforeach()
    message(STATUS "mf2: MF2_PORTABLE_FP: the portable instruction helpers (diagnostic)")
endif()

target_include_directories(mf2 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${REXSDK_DIR}/src/core"
    "${REXSDK_DIR}/thirdparty/stb")  # mf2 (2026-10-25): stb_image for the language pack's glyphs
# mf2 (2026-10-23): native zlib for the game's decompression (src/cpu/mf2_native_zlib.cpp).
target_link_libraries(mf2 PRIVATE "${DEVKITPRO}/portlibs/switch/lib/libz.a")
# mf2_nx (2026-12-14): the SDK's FFmpeg (src/cpu/mf2_bink_ffmpeg.cpp: Bink 1 video)
if(TARGET libavcodec)
    target_link_libraries(mf2 PRIVATE libavcodec libavutil)
endif()
target_include_directories(mf2 PRIVATE "${DEVKITPRO}/portlibs/switch/include")
foreach(_dep xxhash)
    if(TARGET ${_dep})
        target_include_directories(mf2 PRIVATE $<TARGET_PROPERTY:${_dep},INTERFACE_INCLUDE_DIRECTORIES>)
    endif()
endforeach()

# mf2 (2026-10-27): the NRO's icon, app/icon/icon.jpg (256x256 JPEG) when there is one (libnx's default
# otherwise). The
# folder is a configure dependency, so an icon put there later is picked up (a changed one relinks: LINK_DEPENDS).
# mf2_nx (2026-12-19): a changed icon packs the NRO again, no link (sdk/cmake/rexglue_switch.cmake: the NRO is a step
# of its own); an icon put into a build folder configured without one configures it again (build_switch.py's stamp).
# mf2 (2026-11-08): app/icon/icon.png, when there is one, comes first: at build time scaled to 256x256 and saved as
# a JPEG of at most 100 kB (102,400 bytes) (tools/make_icon.py: the highest quality that fits; the Python standard library only)
# into the build folder; a changed PNG makes it again.
set(MF2_ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon/icon.jpg")
set(MF2_ICON_PNG "${CMAKE_CURRENT_SOURCE_DIR}/icon/icon.png")
set(MF2_ICON_ARG)
if(EXISTS "${MF2_ICON_PNG}")
    find_program(MF2_PYTHON NAMES python3 python py NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    set(MF2_ICON_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/../tools/make_icon.py")
    set(MF2_ICON "${CMAKE_CURRENT_BINARY_DIR}/icon/icon.jpg")
    add_custom_command(OUTPUT "${MF2_ICON}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/icon"
        COMMAND "${MF2_PYTHON}" "${MF2_ICON_SCRIPT}" "${MF2_ICON_PNG}" "${MF2_ICON}" 256 102400
        DEPENDS "${MF2_ICON_PNG}" "${MF2_ICON_SCRIPT}"
        COMMENT "Making the NRO's icon from app/icon/icon.png"
        VERBATIM)
    set(MF2_ICON_ARG ICON "${MF2_ICON}")  # mf2_nx (2026-12-19): a dependency of the NRO's step, not of the link
elseif(EXISTS "${MF2_ICON}")
    set(MF2_ICON_ARG ICON "${MF2_ICON}")
endif()
if(IS_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/icon")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/icon")
endif()
# mf2 (2026-11-06): the port's own files in the NRO's romfs (src/mf2_romfs.h): the repository's tex folder
# as romfs:/tex, and Renut's own shaders' DKSH (made with uam at build time: gpu.cmake renut_host_shader) as
# romfs:/shaders. Copied into a staging folder before each packaging; a changed or new file in tex relinks
# (LINK_DEPENDS, the folder a configure dependency), a changed shader is compiled again (a dependency of the target).
# Not game data: that never goes in the NRO (the game's shaders are translated and compiled on the console).
# mf2_nx (2026-12-13): the tex folder is gone (it held only LR's controller.png / .ini): the romfs is the shaders.
set(MF2_TEX_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../tex")
set(MF2_ROMFS_DIR "${CMAKE_CURRENT_BINARY_DIR}/romfs")
get_property(MF2_ROMFS_SHADER_FILES GLOBAL PROPERTY MF2_ROMFS_SHADERS)
set(MF2_ROMFS_ARG)
if(IS_DIRECTORY "${MF2_TEX_DIR}" OR MF2_ROMFS_SHADER_FILES)
    set(MF2_ROMFS_STAGE
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${MF2_ROMFS_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${MF2_ROMFS_DIR}")
    if(IS_DIRECTORY "${MF2_TEX_DIR}")
        file(GLOB MF2_TEX_FILES CONFIGURE_DEPENDS "${MF2_TEX_DIR}/*")
        list(APPEND MF2_ROMFS_STAGE
            COMMAND "${CMAKE_COMMAND}" -E copy_directory "${MF2_TEX_DIR}" "${MF2_ROMFS_DIR}/tex")
    endif()
    if(MF2_ROMFS_SHADER_FILES)
        list(APPEND MF2_ROMFS_STAGE
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${MF2_ROMFS_DIR}/shaders"
            COMMAND "${CMAKE_COMMAND}" -E copy ${MF2_ROMFS_SHADER_FILES} "${MF2_ROMFS_DIR}/shaders")
    else()
        message(STATUS "mf2: no MF2_UAM (the PC uam, build_switch.py): Renut's shaders are compiled on the console")
    endif()
    # mf2_nx (2026-12-19): staged in a step of its own (a stamp file), before the NRO's step and not after the link: a
    # changed shader or tex file packs the NRO again with no link.
    set(MF2_ROMFS_STAMP "${CMAKE_CURRENT_BINARY_DIR}/romfs.stamp")
    add_custom_command(OUTPUT "${MF2_ROMFS_STAMP}" ${MF2_ROMFS_STAGE}
        COMMAND "${CMAKE_COMMAND}" -E touch "${MF2_ROMFS_STAMP}"
        DEPENDS ${MF2_TEX_FILES} ${MF2_ROMFS_SHADER_FILES}
        COMMENT "Staging the NRO's romfs (tex, shaders)"
        VERBATIM)
    set(MF2_ROMFS_ARG ROMFS "${MF2_ROMFS_DIR}" ROMFS_DEPENDS "${MF2_ROMFS_STAMP}")
endif()
rexglue_switch_add_nro(mf2
    NAME "MF2 NX"
    AUTHOR "recomp-nx"
    VERSION "0.3.0"
    ${MF2_ICON_ARG}
    ${MF2_ROMFS_ARG})

# mf2 (2026-10-26): MF2_PGO=use: no "profile count data file not found" for code the profiling build never
# had in the game (the linker's --gc-sections dropped it: no profile written), the warning kept for everything else (a
# profile name that does not match shows there). zstd's and xxHash's copies of the shader recompiler, tiny-AES, plume's
# frame generation stub.
if(MF2_PGO STREQUAL "use")
    foreach(_unused_target renut_zstd renut_xxhash tiny-aes)
        if(TARGET ${_unused_target})
            target_compile_options(${_unused_target} PRIVATE -Wno-missing-profile)
        endif()
    endforeach()
    if(TARGET plume)
        set_property(SOURCE "${CMAKE_SOURCE_DIR}/thirdparty/plume/plume_lsfg_stub.cpp"
                     DIRECTORY "${CMAKE_SOURCE_DIR}/thirdparty/plume" APPEND PROPERTY COMPILE_OPTIONS -Wno-missing-profile)
    endif()
endif()
