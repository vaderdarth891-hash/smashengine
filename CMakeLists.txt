cmake_minimum_required(VERSION 3.20)
project(smashengine C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# zlib: the session's asset streams and Smash 4 (below).
find_package(ZLIB)

# Sim fidelity (DESIGN §2): never let the compiler fuse multiply-adds or reassociate float math.
add_compile_options(-ffp-contract=off -fno-fast-math -Wall -Wextra -Wno-unused-parameter)

# Developer tools (DESIGN "Release branch", FRONTEND "Developer tools and the release build"): the studios, the asset browser,
# the trophy gallery, the demo drivers, lab mode and the other entry points listed there, and the environment switches the
# sims read for tests, tools and diagnostics (engine/core/sm_devenv.h). On in the local builds (RelWithDebInfo, Debug), off in
# the distributed ones (tools/windows/build.sh and tools/linux/build.sh build Release). Off, a release build's sims read no
# environment at all and every such switch takes its default branch: the same results, so NETPLAY_BUILD_ID does not depend on it.
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  set(_sm_dev_default OFF)
else()
  set(_sm_dev_default ON)
endif()
option(SM_DEV_TOOLS "Developer tools: studios, demo drivers, lab mode, the sims' test and diagnostic switches" ${_sm_dev_default})
if(SM_DEV_TOOLS)
  add_compile_definitions(SM_DEV_TOOLS=1)
endif()
if(MINGW)
  # Windows (tools/windows/build.sh): clock_gettime and nanosleep come from winpthreads.
  link_libraries(winpthread)
  # The POSIX calls Windows spells differently (mkdir's mode, setenv, localtime_r, strcasestr), in every file: engine/core/sm_wincompat.h.
  add_compile_options(-include ${CMAKE_SOURCE_DIR}/engine/core/sm_wincompat.h)
  # macOS's main-thread stack (8 MB), not Windows' default 1 MB: code and tests sized on the Mac keep their large locals
  # (uiart_bakeport overflowed 1 MB). Reserved address space only; pages are committed as they are touched.
  add_link_options(-Wl,--stack,8388608)
endif()

# --- N64 probe frontend (needs mupen64plus built with DEBUGGER=1) ---
set(M64P_PREFIX "$ENV{HOME}/emulator_codebases/n64/install" CACHE PATH "mupen64plus install prefix")
if(EXISTS "${M64P_PREFIX}/include/mupen64plus/m64p_debugger.h" AND NOT WIN32)
  add_executable(m64probe probes/n64/m64probe.c probes/n64/m64offscreen.c probes/n64/ssb64_probe.c engine/frontend/padlock.c engine/frontend/padlink.c tools/padrouter/prcpu.c)
  target_include_directories(m64probe PRIVATE "${M64P_PREFIX}/include/mupen64plus" probes/n64 engine/frontend engine/session tools/padrouter)
  if(APPLE)
    target_link_libraries(m64probe PRIVATE "-framework OpenGL")   # (--offscreen: m64offscreen.c's CGL context)
  endif()
  # The pad router's N64 input plugin (tools/padrouter/m64input.c, docs/PLAYTEST.md): m64probe --input-plugin
  add_library(m64input_padrouter MODULE tools/padrouter/m64input.c engine/frontend/padlink.c)
  target_include_directories(m64input_padrouter PRIVATE "${M64P_PREFIX}/include/mupen64plus" engine/frontend engine/session)
  set_target_properties(m64input_padrouter PROPERTIES OUTPUT_NAME mupen64plus-input-padrouter PREFIX "" SUFFIX ".dylib"
                        C_VISIBILITY_PRESET default)
else()
  message(STATUS "mupen64plus headers not found under ${M64P_PREFIX}; skipping m64probe")
endif()

# Where the programs find the source tree's files at run time (data/, tests/ fixtures, the ultx build):
# this checkout, unless the binaries run on another machine (the Windows cross build's tests,
# tools/windows/build.sh, name the directory the fixtures are copied to there).
set(SM_RUNTIME_SOURCE_DIR "${CMAKE_SOURCE_DIR}" CACHE STRING "Source tree path the built programs read at run time")

# The tests' theme fixtures (Sine Party, Night Drive, Grid Minimal, I'm Blue, Pink Natural): generated into the build
# tree by tools/themes/make_samples.py --fixtures (synthesised tones and ffmpeg's own test patterns, ~2 s), again
# whenever the script changes. data/themes ships only the Default theme. The tests that use them (audio_clip,
# frontend_party, app_video; sm_test_themes below) SKIP that part when they're missing (no Python 3 or ffmpeg).
set(SM_TEST_THEMES_DIR "${CMAKE_BINARY_DIR}/test_themes" CACHE PATH "The tests' generated theme fixtures")
find_package(Python3 COMPONENTS Interpreter QUIET)
find_program(SM_FFMPEG ffmpeg)
if(Python3_Interpreter_FOUND AND SM_FFMPEG AND NOT CMAKE_CROSSCOMPILING)
  get_filename_component(SM_FFMPEG_DIR "${SM_FFMPEG}" DIRECTORY)
  add_custom_command(OUTPUT ${SM_TEST_THEMES_DIR}/.stamp
    COMMAND ${CMAKE_COMMAND} -E rm -rf ${SM_TEST_THEMES_DIR}
    COMMAND ${CMAKE_COMMAND} -E env "PATH=${SM_FFMPEG_DIR}:$ENV{PATH}"
            ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/themes/make_samples.py --fixtures ${SM_TEST_THEMES_DIR}
    COMMAND ${CMAKE_COMMAND} -E touch ${SM_TEST_THEMES_DIR}/.stamp
    DEPENDS ${CMAKE_SOURCE_DIR}/tools/themes/make_samples.py
    COMMENT "The tests' theme fixtures (make_samples.py --fixtures)" VERBATIM)
  add_custom_target(test_themes ALL DEPENDS ${SM_TEST_THEMES_DIR}/.stamp)
else()
  message(STATUS "test_themes: needs Python 3 and ffmpeg; the theme-fixture tests SKIP")
endif()
function(sm_test_themes target)
  target_compile_definitions(${target} PRIVATE SM_TEST_THEMES="${SM_TEST_THEMES_DIR}")
  if(TARGET test_themes)
    add_dependencies(${target} test_themes)
  endif()
endfunction()

# --- shared core (ARCHITECTURE §2) ---
file(GLOB SMCORE_SOURCES CONFIGURE_DEPENDS engine/core/*.c)
add_library(smcore STATIC ${SMCORE_SOURCES})
target_include_directories(smcore PUBLIC engine/core)
# The import cache's fallback root is the source tree's cache/ (sm_cache.h), and data/ is read from the
# source tree unless a packaged build has it next to the exe (sm_path.h).
set_source_files_properties(engine/core/sm_cache.c engine/core/sm_path.c PROPERTIES COMPILE_DEFINITIONS SM_SOURCE_DIR="${SM_RUNTIME_SOURCE_DIR}")
# World's structs have no implicit padding (snapshot bytes and checksums, sm_sim.h). Clang only: it checks a
# struct when its layout is computed (sizeof World, sm_layout_check.c), while GCC's -Wpadded flags every struct
# the headers define (the rule tables, the vtables). The Mac and Windows builds are Clang; GCC's x86-64 layout
# is the same ABI's, so the Linux build needs no check of its own.
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
  set_source_files_properties(engine/core/sm_layout_check.c PROPERTIES COMPILE_OPTIONS "-Wpadded;-Werror=padded")
endif()

# --- fighter behaviour shared across games (engine/games/shared/shf.h; research/crossgame.md §16) ---
# A special written once against each game's module ops; Smash 4 and Ultimate link it.
file(GLOB SMSHARED_SOURCES CONFIGURE_DEPENDS engine/games/shared/*.c)
add_library(smshared STATIC ${SMSHARED_SOURCES})
target_include_directories(smshared PUBLIC engine/games/shared)
target_link_libraries(smshared PUBLIC smcore)

# Each engine/core/tests/<name>.c is a standalone test of the core: build/core_<name>.
file(GLOB CORE_TESTS CONFIGURE_DEPENDS engine/core/tests/*.c)
foreach(t ${CORE_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(core_${n} ${t})
  target_link_libraries(core_${n} PRIVATE smcore)
  if(UNIX AND NOT APPLE)
    target_link_libraries(core_${n} PRIVATE m)   # reference values in the test, not the code under test
  endif()
  add_test(NAME core_${n} COMMAND core_${n})
endforeach()
find_package(Threads REQUIRED)
target_link_libraries(core_filepack PRIVATE Threads::Threads)   # (its concurrent reads)

# --- shared audio layer (research/survey/audio.md §4.1): the rollback event queue (au_fx), the
# mixer (au_mix) and the codecs (au_dsp). Presentation only and headless (no SDL): the app pushes the
# mixer's output to SDL3 (engine/frontend/app/audio.c); the tests render to memory and WAV files.
file(GLOB SMAUDIO_SOURCES CONFIGURE_DEPENDS engine/audio/*.c)
# The UI themes' audio decoders (au_clip.c: dr_wav, dr_mp3, stb_vorbis; engine/audio/vendor/README.md),
# third-party single files compiled once, without our warnings.
add_library(smaudio STATIC ${SMAUDIO_SOURCES} engine/audio/vendor/au_vendor.c)
set_source_files_properties(engine/audio/vendor/au_vendor.c PROPERTIES COMPILE_OPTIONS "-w")
target_include_directories(smaudio PUBLIC engine/audio)
target_link_libraries(smaudio PUBLIC smcore)
if(UNIX AND NOT APPLE)
  target_link_libraries(smaudio PUBLIC m)   # presentation code, never sim code
endif()

# --- shared visual effects layer (engine/fx, vfx.h): effects as cosmetic events under rollback, the
# display clock, and the draw list the renderer draws. Presentation only and headless; it keeps its
# rollback bookkeeping in the audio layer's event queue (au_fx).
file(GLOB SMFX_SOURCES CONFIGURE_DEPENDS engine/fx/*.c)
add_library(smfx STATIC ${SMFX_SOURCES})
target_include_directories(smfx PUBLIC engine/fx engine/render)
target_link_libraries(smfx PUBLIC smaudio smcore)
file(GLOB FX_TESTS CONFIGURE_DEPENDS engine/fx/tests/*.c)
foreach(t ${FX_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(fx_${n} ${t})
  target_link_libraries(fx_${n} PRIVATE meleefx)
  add_test(NAME fx_${n} COMMAND fx_${n})
endforeach()

# --- SSB64 game module + importer ---
# Every .c under engine/games/ssb64 except tools and tests.
file(GLOB_RECURSE SSB64_SOURCES CONFIGURE_DEPENDS engine/games/ssb64/*.c)
list(FILTER SSB64_SOURCES EXCLUDE REGEX "/(ssb64tool|ssb64sim|ssb64modeltool|ssb64_gbi|ssb64_model|ssb64_skin|ssb64_ptcl|ssb64_vfx|ssb64_wpmodel)\\.c$|/tests/|/fxtests/|/ssb64_audio[a-z0-9_]*\\.c$")
add_library(ssb64 STATIC ${SSB64_SOURCES})
target_include_directories(ssb64 PUBLIC engine/games/ssb64 engine/games/ssb64/sys)
target_link_libraries(ssb64 PUBLIC smcore)
add_executable(ssb64tool engine/games/ssb64/ssb64tool.c)
target_link_libraries(ssb64tool PRIVATE ssb64)
# Render-side importers (FRONTEND §3.5, M5): display lists, textures and UI sprites from the ROM into
# the shared render model (engine/render/rmodel.h). Kept out of the sim library: nothing in the sim
# links them. No GPU code, so the headless tools and tests can use them too.
# The shared render model, the GX texture decoders, the BCn decoders (BC1-5 bctex.c, BC6H/BC7
# bc7tex.c) and the Switch's block-linear layout, the import cache's render-model streams and the
# tools' PNG writer: CPU-only, used by every game's render-side importer.
# Also Melee's match camera (melee_camera.c): presentation math, no GPU code, so the headless check
# tool (meleecam) and the frontend's tests run it.
add_library(rmodel STATIC engine/render/rmodel.c engine/render/gxtex.c engine/render/bctex.c engine/render/rm_png.c
            engine/render/rm_cache.c engine/render/tegra_swizzle.c engine/render/bc7tex.c engine/render/melee_camera.c engine/render/brawl_camera.c
            engine/render/rm_fit.c engine/render/rm_soft.c engine/render/skinlabel.c engine/render/skinedit.c
            engine/render/skinbuild.c engine/render/miihead.c engine/render/meshwire.c)
target_include_directories(rmodel PUBLIC engine/render)
if(UNIX AND NOT APPLE)
  target_link_libraries(rmodel PUBLIC m)   # render-side math (the camera's tanf, atan2f), never sim code
endif()
# Each engine/render/tests/<name>.c is a standalone test of the CPU-side render code: build/render_<name>.
file(GLOB RENDER_TESTS CONFIGURE_DEPENDS engine/render/tests/*.c)
foreach(t ${RENDER_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(render_${n} ${t})
  target_link_libraries(render_${n} PRIVATE rmodel)
  add_test(NAME render_${n} COMMAND render_${n} ${SM_RUNTIME_SOURCE_DIR}/engine/render/tests)   # (the camera tests read data/ there; the rest ignore it)
endforeach()
target_link_libraries(rmodel PUBLIC smcore)
if(ZLIB_FOUND)   # the UI images' cache entries compressed (rm_cache.c RIMZ)
  target_link_libraries(rmodel PUBLIC ZLIB::ZLIB)
  target_compile_definitions(rmodel PUBLIC RM_ZLIB=1)
endif()
add_library(ssb64render STATIC engine/games/ssb64/ssb64_gbi.c engine/games/ssb64/ssb64_model.c engine/games/ssb64/ssb64_skin.c
            engine/games/ssb64/ssb64_wpmodel.c)   # (ssb64_aobj.c is in the sim library: the stage's moving collision plays it too)
target_include_directories(ssb64render PUBLIC engine/render)
target_link_libraries(ssb64render PUBLIC ssb64 rmodel)
if(UNIX AND NOT APPLE)
  target_link_libraries(ssb64render PUBLIC m)   # render-side math (sqrtf, fmodf), never sim code
endif()
# SSB64's effects, presentation side (ssb64_vfx.c: the effect manager's effects, model effects;
# ssb64_ptcl.c: the lbParticle system and the ROM's particle banks) over the shared visual effects layer
# (smfx). GPU-free: the renderer draws their draw list, and the tests run them headless.
add_library(ssb64fx STATIC engine/games/ssb64/ssb64_ptcl.c engine/games/ssb64/ssb64_vfx.c)
target_link_libraries(ssb64fx PUBLIC ssb64render smfx)
# engine/games/ssb64/fxtests/<name>.c: ssb64fx_<name> (SKIPs, passing, without the ROM).
file(GLOB SSB64FX_TESTS CONFIGURE_DEPENDS engine/games/ssb64/fxtests/*.c)
foreach(t ${SSB64FX_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(ssb64fx_${n} ${t})
  target_link_libraries(ssb64fx_${n} PRIVATE ssb64fx)
  add_test(NAME ssb64fx_${n} COMMAND ssb64fx_${n})
endforeach()
add_executable(ssb64modeltool engine/games/ssb64/ssb64modeltool.c)
target_link_libraries(ssb64modeltool PRIVATE ssb64render)
if(EXISTS "${CMAKE_SOURCE_DIR}/engine/games/ssb64/ssb64sim.c")
  add_executable(ssb64sim engine/games/ssb64/ssb64sim.c)
  target_link_libraries(ssb64sim PRIVATE ssb64)
endif()

# Each engine/games/ssb64/tests/<name>.c is a standalone test program: build/ssb64_<name>.
# ssb64_netplay also drives the netplay session (engine/session) over its in-memory channel.
file(GLOB SSB64_TESTS CONFIGURE_DEPENDS engine/games/ssb64/tests/*.c)
foreach(t ${SSB64_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(ssb64_${n} ${t})
  target_link_libraries(ssb64_${n} PRIVATE ssb64)
  if(n STREQUAL "netplay")
    target_link_libraries(ssb64_${n} PRIVATE smsession)
    target_include_directories(ssb64_${n} PRIVATE engine/session/tests)
  endif()
  if(n STREQUAL "models")
    target_link_libraries(ssb64_${n} PRIVATE ssb64render)
  endif()
  if(n STREQUAL "allchars" OR n STREQUAL "rebirth" OR n STREQUAL "specials" OR n STREQUAL "effects" OR n STREQUAL "models")
    add_test(NAME ssb64_${n} COMMAND ssb64_${n})   # SKIPs (passes) without the ROM
  endif()
endforeach()

# --- Melee game module + importer ---
file(GLOB MELEE_SOURCES CONFIGURE_DEPENDS engine/games/melee/*.c)
list(FILTER MELEE_SOURCES EXCLUDE REGEX "/(meleetool|meleeimport|meleesim|meleemodeltool|melee_hsd|melee_model|melee_skin|melee_stagegfx|melee_audio|melee_ptcl|melee_vfx|melee_colanim|melee_quake|melee_trophy|melee_assets|melee_assets_fx)\\.c$")
add_library(melee STATIC ${MELEE_SOURCES})
target_include_directories(melee PUBLIC engine/games/melee)
target_link_libraries(melee PUBLIC smcore)
# Melee's sound, presentation side (melee_audio.c): the disc's banks and the sound driver's behaviour
# over the shared mixer. Kept out of the sim library, like meleerender.
add_library(meleeaudio STATIC engine/games/melee/melee_audio.c)
target_link_libraries(meleeaudio PUBLIC melee smaudio)
foreach(tool meleetool meleeimport)
  add_executable(${tool} engine/games/melee/${tool}.c)
  target_link_libraries(${tool} PRIVATE melee)
endforeach()
add_executable(meleesim engine/games/melee/meleesim.c)
target_link_libraries(meleesim PRIVATE meleeaudio)   # melee, and --sfx-out resolves footsteps as the app does
# Smoke test of the approximate special moves (engine/games/melee/tests/specials.c): SKIPs without the disc.
add_executable(melee_specials engine/games/melee/tests/specials.c)
target_link_libraries(melee_specials PRIVATE melee)
add_test(NAME melee_specials COMMAND melee_specials)
# Master Hand, the Classic-mode boss (research/melee/boss.md): engine/games/melee/tests/boss.c
add_executable(melee_boss engine/games/melee/tests/boss.c)
target_link_libraries(melee_boss PRIVATE melee)
add_test(NAME melee_boss COMMAND melee_boss)
add_executable(melee_boss_kb engine/games/melee/tests/boss_kb.c)
target_link_libraries(melee_boss_kb PRIVATE melee)
add_test(NAME melee_boss_kb COMMAND melee_boss_kb)
# The wide rule in the Melee sim (engine/games/melee/tests/wide.c): SKIPs without the disc.
add_executable(melee_wide engine/games/melee/tests/wide.c)
target_link_libraries(melee_wide PRIVATE melee)
add_test(NAME melee_wide COMMAND melee_wide)

# Melee's UCF 0.84 option reaches the sim (default on, set off / on, room rules, the harness pin): engine/games/melee/tests/ucf.c
add_executable(melee_ucf engine/games/melee/tests/ucf.c)
target_link_libraries(melee_ucf PRIVATE melee)
add_test(NAME melee_ucf COMMAND melee_ucf)
add_executable(melee_absorb engine/games/melee/tests/absorb.c)
target_link_libraries(melee_absorb PRIVATE melee)
add_test(NAME melee_absorb COMMAND melee_absorb)
# Melee's tap jump option reaches the sim (default on, set on / off, a room forcing it off): engine/games/melee/tests/tapjump.c
add_executable(melee_tapjump engine/games/melee/tests/tapjump.c)
target_link_libraries(melee_tapjump PRIVATE melee)
add_test(NAME melee_tapjump COMMAND melee_tapjump)
# Lab-mode commits to the fighter attribute block (engine/games/melee/tests/attr_tune.c): needs no game data.
add_executable(melee_attr_tune engine/games/melee/tests/attr_tune.c)
target_link_libraries(melee_attr_tune PRIVATE melee)
add_test(NAME melee_attr_tune COMMAND melee_attr_tune)
# Each engine/audio/tests/<name>.c is a standalone test of the audio layer: build/audio_<name>
# (every game's adapter linked: gameaudio, at the end; the ones on game data SKIP, and pass, without it).
file(GLOB AUDIO_TESTS CONFIGURE_DEPENDS engine/audio/tests/*.c)
foreach(t ${AUDIO_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(audio_${n} ${t})
  target_link_libraries(audio_${n} PRIVATE gameaudio)
  add_test(NAME audio_${n} COMMAND audio_${n})
endforeach()
sm_test_themes(audio_clip)   # (the fixture themes' WAV, OGG and MP3 files)
# Render-side importer (FRONTEND §3.5, M6): HSD models, GX textures and the menu art from the disc
# into the shared render model. Kept out of the sim library, like ssb64render.
add_library(meleerender STATIC engine/games/melee/melee_hsd.c engine/games/melee/melee_model.c engine/games/melee/melee_skin.c
            engine/games/melee/melee_stagegfx.c engine/games/melee/melee_trophy.c engine/games/melee/melee_assets.c
            engine/games/melee/melee_assets_fx.c)
target_include_directories(meleerender PUBLIC engine/render)
target_link_libraries(meleerender PUBLIC melee rmodel)
if(UNIX AND NOT APPLE)
  target_link_libraries(meleerender PUBLIC m)   # render-side math, never sim code
endif()
# Mr. Game & Watch's articles as drawn: colours, outline shell, the Judge's face and turn, bucket, attack articles, the food's spin
# (engine/games/melee/tests/gw_articles.c): SKIPs without the disc.
add_executable(melee_gw_articles engine/games/melee/tests/gw_articles.c)
target_link_libraries(melee_gw_articles PRIVATE meleerender)
add_test(NAME melee_gw_articles COMMAND melee_gw_articles)
# Melee's asset catalogue (engine/games/melee/tests/assets.c, melee_assets.h): counts, known roles, stable ids, model loads; SKIPs without the disc.
add_executable(melee_assets engine/games/melee/tests/assets.c)
target_link_libraries(melee_assets PRIVATE meleerender)
add_test(NAME melee_assets COMMAND melee_assets)
set_tests_properties(melee_assets PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
add_executable(melee_points engine/games/melee/tests/points.c)
target_link_libraries(melee_points PRIVATE meleerender)
add_test(NAME melee_points COMMAND melee_points)
set_tests_properties(melee_points PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
# Melee's trophies (engine/games/melee/tests/trophy.c, melee_trophy.h): the list, text, placement and models; SKIPs without the disc.
add_executable(melee_trophy engine/games/melee/tests/trophy.c)
target_link_libraries(melee_trophy PRIVATE meleerender)
add_test(NAME melee_trophy COMMAND melee_trophy)
# Melee's match-start entrance as drawn: its effect, colour animation and trophy stand
# (engine/games/melee/tests/entry_fx.c): SKIPs without the disc.
add_executable(melee_entry_fx engine/games/melee/tests/entry_fx.c)
target_link_libraries(melee_entry_fx PRIVATE meleerender)
add_test(NAME melee_entry_fx COMMAND melee_entry_fx)
# Melee's camera quake animations in the stage files (engine/games/melee/tests/quake.c): SKIPs without the disc.
add_executable(melee_quake engine/games/melee/tests/quake.c)
target_link_libraries(melee_quake PRIVATE meleefx)
add_test(NAME melee_quake COMMAND melee_quake)
# What a charging smash attack hands the presentation: its colour animation and sound, over the traced scenario
# (engine/games/melee/tests/smash_fx.c, meleesim's run built in). SKIPs without the disc or the trace.
add_executable(melee_smash_fx engine/games/melee/tests/smash_fx.c engine/games/melee/meleesim.c)
target_compile_definitions(melee_smash_fx PRIVATE MELEESIM_EMBED=1 SM_SOURCE_DIR="${CMAKE_SOURCE_DIR}" SM_BUILD_SIM="${CMAKE_SOURCE_DIR}/build-sim")
target_link_libraries(melee_smash_fx PRIVATE meleeaudio)
add_test(NAME melee_smash_fx COMMAND melee_smash_fx)
# What the presentation reads off Melee items over traced scenarios (engine/games/melee/tests/item_views.c, meleesim's run
# built in): PK Fire's angle, the arrow's trail models. SKIPs without the disc or the traces.
add_executable(melee_item_views engine/games/melee/tests/item_views.c engine/games/melee/meleesim.c)
target_compile_definitions(melee_item_views PRIVATE MELEESIM_EMBED=1 SM_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(melee_item_views PRIVATE meleeaudio)
add_test(NAME melee_item_views COMMAND melee_item_views)
# Kirby's copy abilities as drawn: the hats' visibility lists, the sword and blasters, the parts hats, the props' views over
# traced scenarios (engine/games/melee/tests/kirby_props.c). SKIPs without the disc or the traces.
add_executable(melee_kirby_props engine/games/melee/tests/kirby_props.c engine/games/melee/meleesim.c)
target_compile_definitions(melee_kirby_props PRIVATE MELEESIM_EMBED=1 SM_SOURCE_DIR="${CMAKE_SOURCE_DIR}" SM_BUILD_SIM="${CMAKE_SOURCE_DIR}/build-sim")
target_link_libraries(melee_kirby_props PRIVATE meleerender meleeaudio)
add_test(NAME melee_kirby_props COMMAND melee_kirby_props)
add_executable(meleemodeltool engine/games/melee/meleemodeltool.c)
target_link_libraries(meleemodeltool PRIVATE meleerender)
# Melee's effects, presentation side (melee_vfx.c: the effect banks, the gfx ids' effects, model effects;
# melee_ptcl.c: the HSD particle system) over the shared visual effects layer (smfx). GPU-free: the
# renderer draws their draw list, and the tests run them headless.
add_library(meleefx STATIC engine/games/melee/melee_ptcl.c engine/games/melee/melee_vfx.c engine/games/melee/melee_colanim.c engine/games/melee/melee_quake.c)
target_link_libraries(meleefx PUBLIC meleerender smfx)

# --- Brawl game module + importer ---
file(GLOB BRAWL_SOURCES CONFIGURE_DEPENDS engine/games/brawl/*.c)
list(FILTER BRAWL_SOURCES EXCLUDE REGEX "/(brawltool|brawlimport|brawlsim|brawlefls|brawlmodeltool|brawl_mdl0|brawl_model|brawl_hair|brawl_skin|brawl_trophy|brawl_advinfo|brawl_raster|brawl_reff|brawl_ptcl|brawl_vfx|brawl_trail|brawl_infotag|brawl_assets|brawl_assets_fx|brawl_quake)\\.c$|/brawl_audio[a-z0-9_]*\\.c$")
add_library(brawl STATIC ${BRAWL_SOURCES})
target_include_directories(brawl PUBLIC engine/games/brawl engine/render)   # (brawl_cam.h: the camera's structs)
target_link_libraries(brawl PUBLIC smcore)
foreach(tool brawltool brawlimport brawlsim)
  add_executable(${tool} engine/games/brawl/${tool}.c)
  target_link_libraries(${tool} PRIVATE brawl)
endforeach()
# Render-side importer (FRONTEND §3.5, §3.6): MDL0 models, TEX0/PLT0 textures, stages and the menu art
# from the disc into the shared render model. Kept out of the sim library, like meleerender.
add_library(brawlrender STATIC engine/games/brawl/brawl_mdl0.c engine/games/brawl/brawl_model.c engine/games/brawl/brawl_hair.c engine/games/brawl/brawl_skin.c engine/games/brawl/brawl_trophy.c engine/games/brawl/brawl_advinfo.c engine/games/brawl/brawl_infotag.c
            engine/games/brawl/brawl_assets.c engine/games/brawl/brawl_assets_fx.c)
target_include_directories(brawlrender PUBLIC engine/render)
target_link_libraries(brawlrender PUBLIC brawl rmodel)
if(UNIX AND NOT APPLE)
  target_link_libraries(brawlrender PUBLIC m)   # render-side math, never sim code
endif()
# brawl_raster.c is the tools' CPU rasterizer (a posed model as a picture, no GL).
add_library(brawlraster STATIC engine/games/brawl/brawl_raster.c)
target_link_libraries(brawlraster PUBLIC brawlrender)
# Brawl's effects, presentation side (brawl_reff.c: the EFLS/REFF/REFT readers; brawl_ptcl.c: NW4R's particle
# system; brawl_vfx.c: the adapter over the shared effects layer, smfx). GPU-free; the renderer draws the draw list.
add_library(brawlfx STATIC engine/games/brawl/brawl_reff.c engine/games/brawl/brawl_ptcl.c engine/games/brawl/brawl_vfx.c engine/games/brawl/brawl_trail.c engine/games/brawl/brawl_quake.c)
target_link_libraries(brawlfx PUBLIC brawlrender smfx)
if(UNIX)
  target_link_libraries(brawlfx PUBLIC m)   # presentation code, never sim code
endif()
target_link_libraries(brawlsim PRIVATE brawlfx rmodel)   # --fx-life-out runs the effects adapter headless; --cam-out the match camera (brawl_camera.c)
add_executable(brawlefls engine/games/brawl/brawlefls.c)   # EFLS id tables as text (tools/fxdiff.py: effect ids -> names)
target_link_libraries(brawlefls PRIVATE brawlfx)
add_executable(brawl_trail_test engine/games/brawl/tests/trail/trail_test.c)   # weapon-trail strip geometry (brawl_trail.h)
target_link_libraries(brawl_trail_test PRIVATE brawlfx)
add_test(NAME brawl_trail_test COMMAND brawl_trail_test)
# The Subspace Emissary's Primid (brawl_enemy.h, research/brawl/subspace.md): import from the user's files and the sim core's determinism. SKIPs without BRAWL_ISO.
add_executable(brawl_enemy_test engine/games/brawl/tests/enemy/enemy_test.c)
target_link_libraries(brawl_enemy_test PRIVATE brawl)
add_test(NAME brawl_enemy_test COMMAND brawl_enemy_test)
# The Subspace levels' placement data (brawl_adventure.h): every level's BLOCs, a known level's records, the step jumps. SKIPs without the game folder.
add_executable(brawl_adventure_test engine/games/brawl/tests/adventure/adventure_test.c)
target_link_libraries(brawl_adventure_test PRIVATE brawl)
add_test(NAME brawl_adventure_test COMMAND brawl_adventure_test)
set_tests_properties(brawl_adventure_test PROPERTIES SKIP_RETURN_CODE 77)
add_executable(brawlmodeltool engine/games/brawl/brawlmodeltool.c)
target_link_libraries(brawlmodeltool PRIVATE brawlraster)
add_executable(brawl_mdl0_tev engine/games/brawl/tests/mdl0/tev_test.c)   # synthetic MDL0: TEV split destinations, swap tables
target_link_libraries(brawl_mdl0_tev PRIVATE brawlrender)
add_test(NAME brawl_mdl0_tev COMMAND brawl_mdl0_tev)
add_executable(brawl_trophy_test engine/games/brawl/tests/trophy/trophy_test.c)   # the trophy list, text and models on the user's own files (skips without them)
target_link_libraries(brawl_trophy_test PRIVATE brawlrender)
add_test(NAME brawl_trophy_test COMMAND brawl_trophy_test)
set_tests_properties(brawl_trophy_test PROPERTIES SKIP_RETURN_CODE 77)
# Brawl's asset catalogue (engine/games/brawl/tests/assets/assets_test.c, brawl_assets.h): counts, known roles, stable ids, model loads; SKIPs without the game folder.
add_executable(brawl_assets engine/games/brawl/tests/assets/assets_test.c)
target_link_libraries(brawl_assets PRIVATE brawlrender)
add_test(NAME brawl_assets COMMAND brawl_assets)
set_tests_properties(brawl_assets PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
# Each engine/games/brawl/tests/<name>.c is a standalone test program: build/brawl_<name>.
file(GLOB BRAWL_TESTS CONFIGURE_DEPENDS engine/games/brawl/tests/*.c)
foreach(t ${BRAWL_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(brawl_${n} ${t})
  target_link_libraries(brawl_${n} PRIVATE brawl)
endforeach()
# The wide rule in the Brawl sim (engine/games/brawl/tests/wide.c): SKIPs without the game folder.
add_test(NAME brawl_wide COMMAND brawl_wide)
set_tests_properties(brawl_wide PROPERTIES SKIP_RETURN_CODE 77)

# --- netplay session (FRONTEND §3.1): rollback protocol, snapshot ring, replays, transports ---
# Independent of engine/core: it drives any sim through SessionSimIface (engine/session/session.h).
file(GLOB SMSESSION_SOURCES CONFIGURE_DEPENDS engine/session/*.c)
add_library(smsession STATIC ${SMSESSION_SOURCES})
target_include_directories(smsession PUBLIC engine/session)
# The host's embedded room server (hostrelay.c) runs on a thread of its own.
find_package(Threads REQUIRED)
target_link_libraries(smsession PUBLIC Threads::Threads)
# Compression for the spectators' snapshot transfers (engine/session/asset_codec.c): zlib and zstd when
# found (Homebrew: /opt/homebrew), raw otherwise. Peers negotiate the codec in the HELLO, so a build
# without one still plays with one that has it. Smash 4's importer uses both too (below).
find_package(ZLIB)
find_path(ZSTD_INCLUDE_DIR zstd.h)
find_library(ZSTD_LIBRARY NAMES zstd)
if(ZLIB_FOUND)
  target_link_libraries(smsession PUBLIC ZLIB::ZLIB)
  target_compile_definitions(smsession PRIVATE SS_HAVE_ZLIB=1)
endif()
if(ZSTD_INCLUDE_DIR AND ZSTD_LIBRARY)
  target_include_directories(smsession PRIVATE ${ZSTD_INCLUDE_DIR})
  target_link_libraries(smsession PUBLIC ${ZSTD_LIBRARY})
  target_compile_definitions(smsession PRIVATE SS_HAVE_ZSTD=1)
else()
  message(STATUS "zstd not found; snapshot transfers fall back to deflate")
endif()
if(WIN32)
  target_link_libraries(smsession PUBLIC ws2_32 iphlpapi)
endif()
# Headless netplay peer over the relay or direct UDP, with the mock sim (engine/session/README.md).
add_executable(sessionpeer engine/session/tools/sessionpeer.c)
target_link_libraries(sessionpeer PRIVATE smsession)
# Each engine/session/tests/<name>.c is a standalone headless test: build/session_<name>, also a ctest.
enable_testing()
# The porting helpers (tools/dev/smdev.py, docs/PORTING.md): every subcommand's --help, the trace runners' --help and
# `smdev selftest` (its parsers and writers on built-in samples; no game data, no emulator).
if(Python3_Interpreter_FOUND)
  add_test(NAME tools_smdev COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/dev/test_smdev.py)
  add_test(NAME tools_mlg_pack COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/themes/test_mlg_pack.py)
  add_test(NAME tools_weeb_import COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/themes/test_weeb_import.py)
  # emu_match.py --window: the window frames written into each emulator's settings copy (temporary folders only)
  add_test(NAME tools_emu_window COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_window.py)
  # tools/brawl_lift.py (the Brawl PowerPC lifter): its decoder and a synthetic function, no dump needed
  add_test(NAME tools_brawl_lift COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_brawl_lift.py)
  # tools/phasefind.py (which stage of the tick a value comes from) on synthetic traces: no emulator, sim or game image
  add_test(NAME tools_phasefind COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_phasefind.py)
  # research/movesets (SSBWiki moveset tables, tools/moveset.py): every fighters.toml fighter has a file per game and
  # every file parses; no network
  add_test(NAME tools_moveset COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_moveset.py)
  # Melee effect events and the taunt pill from the 2026-11-21 playtest notes (meleesim; SKIPs without the disc or traces)
  add_test(NAME tools_melee_gfx1 COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_melee_gfx1.py
           --build ${CMAKE_BINARY_DIR})
  # Marth's / Roy's neutral-B sweep events and the Ice Climbers riding Poke Floats (PB-M-ROY; SKIPs without the disc)
  add_test(NAME tools_melee_roy COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_melee_roy.py
           --build ${CMAKE_BINARY_DIR})
endif()
# The playtest launcher's logic without a window (tools/playtest/plan.h): the layout, each game's session command,
# a queue's sessions, and reading smdev's lines, the router's status and its log's markers.
add_executable(tools_playtest_plan tools/playtest/tests/plan_test.c tools/playtest/plan.c)
target_include_directories(tools_playtest_plan PRIVATE tools/playtest engine/frontend)
add_test(NAME tools_playtest_plan COMMAND tools_playtest_plan)
file(GLOB SESSION_TESTS CONFIGURE_DEPENDS engine/session/tests/*.c)
foreach(t ${SESSION_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(session_${n} ${t})
  target_link_libraries(session_${n} PRIVATE smsession)
  add_test(NAME session_${n} COMMAND session_${n})
endforeach()

# --- Smash 4 (Wii U) game module + importer ---
if(ZLIB_FOUND)
  file(GLOB SM4SH_SOURCES CONFIGURE_DEPENDS engine/games/sm4sh/*.c)
  list(FILTER SM4SH_SOURCES EXCLUDE REGEX "/(sm4shtool|sm4shimport|sm4shsim|sm4shmodeltool|sm4shfxtool|sm4sh_ptcl|sm4sh_efc|sm4sh_vfx|sm4sh_nud|sm4sh_model|sm4sh_artmodel|sm4sh_skin|sm4sh_miiverse|sm4sh_figure|sm4sh_assets)\\.c$|/sm4sh_audio[a-z0-9_]*\\.c$")
  add_library(sm4sh STATIC ${SM4SH_SOURCES})
  target_include_directories(sm4sh PUBLIC engine/games/sm4sh)
  target_link_libraries(sm4sh PUBLIC smcore smshared ZLIB::ZLIB)
  # zstd (optional) reads Cemu .wua archives (base game + update + DLC); without it only
  # folders of extracted titles open. Found as a system library (Homebrew: /opt/homebrew).
  if(ZSTD_INCLUDE_DIR AND ZSTD_LIBRARY)
    target_include_directories(sm4sh PRIVATE ${ZSTD_INCLUDE_DIR})
    target_link_libraries(sm4sh PUBLIC ${ZSTD_LIBRARY})
    target_compile_definitions(sm4sh PRIVATE SM4SH_HAVE_ZSTD=1)
  else()
    message(STATUS "zstd not found; the Smash 4 importer won't read .wua archives")
  endif()
  foreach(tool sm4shtool sm4shimport sm4shsim)
    if(EXISTS "${CMAKE_SOURCE_DIR}/engine/games/sm4sh/${tool}.c")
      add_executable(${tool} engine/games/sm4sh/${tool}.c)
      target_link_libraries(${tool} PRIVATE sm4sh)
    endif()
  endforeach()
  # The shared fighter code against Fox's own MSC bytecode (tests/sm4sh/shf/oracle.sh; research/crossgame.md
  # §16): the same bytes from both. SKIPs (passes) without the traces or the image.
  add_test(NAME sm4sh_shf_oracle COMMAND bash ${CMAKE_SOURCE_DIR}/tests/sm4sh/shf/oracle.sh $<TARGET_FILE:sm4shsim>
           ${CMAKE_BINARY_DIR}/sm4sh_shf_oracle)
  # The smoke scenarios of tests/sm4sh/smoke (inputs only, no game trace: Ryu's light and strong normals, Olimar's grab and
  # throws; claims sm4sh.ryu.*, sm4sh.pikmin.stub). SKIPs (passes) without the traces or the image.
  add_test(NAME sm4sh_smoke COMMAND bash ${CMAKE_SOURCE_DIR}/tests/sm4sh/smoke/run.sh $<TARGET_FILE:sm4shsim>
           ${CMAKE_BINARY_DIR}/sm4sh_smoke)
  # PB-CTL-ULTIN: Smash 4's A + B smash and its option (--input-opts; research/ui/controls_plan.md 4.4). SKIPs (77) without the traces or the image.
  add_test(NAME tools_sm4sh_ctlin COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/test_sm4sh_ctlin.py $<TARGET_FILE:sm4shsim>)
  set_tests_properties(tools_sm4sh_ctlin PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # Render-side importer (FRONTEND §3.5): NUD/NUT/VBN fighter and stage models and the UI art into the
  # shared render model. Kept out of the sim library, like brawlrender.
  add_library(sm4shrender STATIC engine/games/sm4sh/sm4sh_nud.c engine/games/sm4sh/sm4sh_model.c engine/games/sm4sh/sm4sh_artmodel.c engine/games/sm4sh/sm4sh_miiverse.c engine/games/sm4sh/sm4sh_skin.c engine/games/sm4sh/sm4sh_figure.c
              engine/games/sm4sh/sm4sh_assets.c)
  target_include_directories(sm4shrender PUBLIC engine/render)
  target_link_libraries(sm4shrender PUBLIC sm4sh rmodel)
  if(UNIX AND NOT APPLE)
    target_link_libraries(sm4shrender PUBLIC m)   # render-side math, never sim code
  endif()
  add_executable(sm4shmodeltool engine/games/sm4sh/sm4shmodeltool.c)
  target_link_libraries(sm4shmodeltool PRIVATE sm4shrender)
  # Smash 4's effects over the shared layer (sm4sh_vfx.h): the game's own effect banks (sm4sh_ptcl.h), drawn by the VFX layer.
  add_library(sm4shfx STATIC engine/games/sm4sh/sm4sh_ptcl.c engine/games/sm4sh/sm4sh_efc.c engine/games/sm4sh/sm4sh_vfx.c)
  target_link_libraries(sm4shfx PUBLIC sm4shrender smfx)
  add_executable(sm4shfxtool engine/games/sm4sh/sm4shfxtool.c)
  target_link_libraries(sm4shfxtool PRIVATE sm4shfx)
  # sm4shsim with --fx-out: the effect requests each weapon's motion derives (the census of PB-S4-WPNFX; tools/s4wpncensus.py)
  add_executable(sm4shsim_fx engine/games/sm4sh/sm4shsim.c)
  target_compile_definitions(sm4shsim_fx PRIVATE SM4SHSIM_FX=1)
  target_link_libraries(sm4shsim_fx PRIVATE sm4shfx sm4shaudio)
  # The effect banks on the game's data (engine/games/sm4sh/tests/fx/ptcl.c): the common bank's hit spark and Mario's Fireball
  # play, their counts and bounds in range, the replay deterministic. SKIPs without the image.
  add_executable(sm4sh_fx_ptcl engine/games/sm4sh/tests/fx/ptcl.c)
  target_link_libraries(sm4sh_fx_ptcl PRIVATE sm4shfx)
  add_test(NAME sm4sh_fx_ptcl COMMAND sm4sh_fx_ptcl)
  set_tests_properties(sm4sh_fx_ptcl PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # A stage's effect bank in a match (engine/games/sm4sh/tests/fx/stage.c, claim sm4sh.stage.ambient-sets): the ambient sets start at
  # their locators, a rollback does not start them twice, the emitters drawing equal the game's instanced draws. SKIPs without the image.
  add_executable(sm4sh_fx_stage engine/games/sm4sh/tests/fx/stage.c)
  target_link_libraries(sm4sh_fx_stage PRIVATE sm4shfx)
  add_test(NAME sm4sh_fx_stage COMMAND sm4sh_fx_stage)
  set_tests_properties(sm4sh_fx_stage PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # Smash 4's asset catalogue (engine/games/sm4sh/tests/assets/catalogue.c, sm4sh_assets.h): counts, known roles traced to the
  # stages' collision files, stable ids, model loads; SKIPs without the image.
  add_executable(sm4sh_assets engine/games/sm4sh/tests/assets/catalogue.c)
  target_link_libraries(sm4sh_assets PRIVATE sm4shrender)
  add_test(NAME sm4sh_assets COMMAND sm4sh_assets)
  set_tests_properties(sm4sh_assets PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
  # The render-side readers' tests on synthetic files (no game data): build/sm4sh_render_<name>.
  file(GLOB SM4SH_RENDER_TESTS CONFIGURE_DEPENDS engine/games/sm4sh/tests/render/*.c)
  foreach(t ${SM4SH_RENDER_TESTS})
    get_filename_component(n ${t} NAME_WE)
    add_executable(sm4sh_render_${n} ${t})
    target_link_libraries(sm4sh_render_${n} PRIVATE sm4shrender)
    add_test(NAME sm4sh_render_${n} COMMAND sm4sh_render_${n})
  endforeach()
  # Each engine/games/sm4sh/tests/<name>.c is a standalone test program: build/sm4sh_<name>.
  file(GLOB SM4SH_TESTS CONFIGURE_DEPENDS engine/games/sm4sh/tests/*.c)
  foreach(t ${SM4SH_TESTS})
    get_filename_component(n ${t} NAME_WE)
    add_executable(sm4sh_${n} ${t})
    target_link_libraries(sm4sh_${n} PRIVATE sm4sh)
  endforeach()
  # Smash 4 as folders of extracted titles (engine/games/sm4sh/tests/disc_folder.c): the titles' ids from code/app.xml, the
  # folder's import-cache identity (sm4sh_disc_folder_fingerprint). A made-up layout: needs no game data.
  add_test(NAME sm4sh_disc_folder COMMAND sm4sh_disc_folder ${CMAKE_BINARY_DIR}/sm4sh_disc_folder.d)
  # Lab-mode commits to Smash 4's parameters (engine/games/sm4sh/tests/lab_tune.c): needs no game data.
  add_test(NAME sm4sh_lab_tune COMMAND sm4sh_lab_tune)
  # The wide rule in the Smash 4 sim (engine/games/sm4sh/tests/wide.c): SKIPs without the image.
  add_test(NAME sm4sh_wide COMMAND sm4sh_wide)
  set_tests_properties(sm4sh_wide PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # Every Omega form's collision (engine/games/sm4sh/tests/omega.c, research/sm4sh/stages.md): counts, bounds, spawns, ledges,
  # blast zone, camera; SKIPs without the image.
  add_test(NAME sm4sh_omega COMMAND sm4sh_omega)
  set_tests_properties(sm4sh_omega PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  # The normal-form stages with moving parts (engine/games/sm4sh/tests/stage_normal.c, research/sm4sh/stages.md "stage_normal"):
  # collision, the moving parts at a few ticks, a match with restores and resimulations, a ride on each moving floor; one per stage.
  foreach(stg Midgar_f DKReturns Wufu 64Jungle)
    add_test(NAME sm4sh_stage_${stg} COMMAND sm4sh_stage_normal ${stg})
    set_tests_properties(sm4sh_stage_${stg} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
  endforeach()
else()
  message(STATUS "zlib not found; skipping the Smash 4 importer")
endif()

# --- frontend session, synced menus, fighter manifest, netplay driver (FRONTEND §3.1): headless ---
# engine/frontend/fsession.c is the unit that rolls back (menus plus a Sim); netplay.c drives it
# through engine/session. No SDL here: the tests and the headless peer (smpeer) link it as the app does.
file(GLOB SMFRONTEND_SOURCES CONFIGURE_DEPENDS engine/frontend/*.c engine/frontend/ui/*.c)
add_library(smfrontend STATIC ${SMFRONTEND_SOURCES})
target_include_directories(smfrontend PUBLIC engine/frontend engine/render)
# The git revision for the log header and the title screen (applog.h): sm_gitrev.h, refreshed every build.
add_custom_target(sm_gitrev BYPRODUCTS ${CMAKE_BINARY_DIR}/gen/sm_gitrev.h
                  COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR} -DOUT=${CMAKE_BINARY_DIR}/gen/sm_gitrev.h
                          -P ${CMAKE_SOURCE_DIR}/tools/gitrev.cmake)
add_dependencies(smfrontend sm_gitrev)
target_include_directories(smfrontend PRIVATE ${CMAKE_BINARY_DIR}/gen)
# The report's zip (report.c) deflates with zlib when it's here (else it stores).
if(ZLIB_FOUND)
  target_link_libraries(smfrontend PUBLIC ZLIB::ZLIB)
  target_compile_definitions(smfrontend PRIVATE SM_REPORT_ZLIB=1)
endif()
# The character select's roster order (ui/csslattice.c) is synced layout: compiled in from
# data/css/roster_order.txt as a string, so every peer of one build places the cells alike.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/data/css/roster_order.txt)
file(READ ${CMAKE_SOURCE_DIR}/data/css/roster_order.txt SM_CSS_ORDER)
string(REPLACE "\\" "\\\\" SM_CSS_ORDER "${SM_CSS_ORDER}")
string(REPLACE "\"" "\\\"" SM_CSS_ORDER "${SM_CSS_ORDER}")
string(REPLACE "\n" "\\n\"\n    \"" SM_CSS_ORDER "${SM_CSS_ORDER}")
file(CONFIGURE OUTPUT ${CMAKE_BINARY_DIR}/gen/css_roster_order.h
     CONTENT "// generated from data/css/roster_order.txt (CMakeLists.txt); do not edit\nstatic const char kCssRosterOrder[] =\n    \"${SM_CSS_ORDER}\";\n" @ONLY)
target_include_directories(smfrontend PRIVATE ${CMAKE_BINARY_DIR}/gen)
# Smash 4's module needs zlib (above); the frontend takes it as a hard dependency, like the others.
if(NOT TARGET sm4sh)
  message(FATAL_ERROR "the frontend needs the Smash 4 module (zlib not found)")
endif()
target_link_libraries(smfrontend PUBLIC ssb64 melee brawl sm4sh ultimate smsession rmodel)
# The render-side importers (GPU-free).
target_link_libraries(smfrontend PUBLIC ssb64render meleerender brawlrender ultimaterender sm4shrender)
target_compile_definitions(smfrontend PUBLIC SM_SOURCE_DIR="${SM_RUNTIME_SOURCE_DIR}")
# Each engine/frontend/tests/<name>.c is a standalone test program: build/frontend_<name>.
file(GLOB FRONTEND_TESTS CONFIGURE_DEPENDS engine/frontend/tests/*.c)
foreach(t ${FRONTEND_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(frontend_${n} ${t})
  target_link_libraries(frontend_${n} PRIVATE smfrontend gameaudio)
  target_include_directories(frontend_${n} PRIVATE engine/games/melee engine/games/brawl engine/session/tests)
  add_test(NAME frontend_${n} COMMAND frontend_${n})   # SKIPs (passes) without the ROM
endforeach()
# The tests of the old day screens (the live winner on its flat floor, the stage games' own ends, the photo transition) run with the day scene's dev switch
# off ($SM_DAY_CLASSIC=1: fsession.c day_scene_begin); the scene has frontend_dayhit.
foreach(n resactor reslive results laststock resultspool cpu party xgame melee brawl sm4sh ultimate dropout)
  if(TEST frontend_${n})
    set_tests_properties(frontend_${n} PROPERTIES ENVIRONMENT "SM_DAY_CLASSIC=1")
  endif()
endforeach()
# The Ultimate stage smoke test (engine/frontend/tests/ultimate.c --stages): every MATCH_ULT_STAGES stage, two fighters through the entrance
# and 900 ticks, nobody KO'd, moving collision live (research/ultimate/status_interpreter.md 30a). SKIPs without data.arc.
add_test(NAME frontend_ultimate_stages COMMAND frontend_ultimate --stages)
# The Brawl / Smash 4 stages' Ultimate versions (Lylat Cruise with its tilt, Yoshi's Island, WarioWare, Flat Zone X, Boxing Ring): the lvds' counts,
# spawns on floors, a 1200-tick match saved and replayed, Lylat's roll in range (research/ultimate/stages.md). SKIPs without data.arc.
add_test(NAME frontend_ultimate_stagebx COMMAND frontend_ultimate --stagebx)
# Every normal-form Ultimate stage's collision against the model sets drawn (STAGE-ULT; engine/frontend/tests/ultimate.c --stagemesh): the floors drawn
# over ticks 0 .. 1200 (moving platforms on the collision's clock), the spawns on a floor. SKIPs without data.arc.
add_test(NAME frontend_ultimate_stagemesh COMMAND frontend_ultimate --stagemesh)
# Brawl's Delfino Plaza (its platform tour), Luigi's Mansion and PictoChat (engine/frontend/tests/brawl.c --stages2a): counts, blast zones,
# spawns on floors, the parts off at the start, Delfino's platform at the probe's heights, a 1300-tick match saved and replayed. SKIPs without the disc.
add_test(NAME frontend_brawl_stages2a COMMAND frontend_brawl --stages2a)
sm_test_themes(frontend_party)   # (the fixture themes: two content folders, the sound map)
if(TARGET frontend_party)   # (the other peer's content folder, written by the test: one per build tree, not shared across worktrees)
  target_compile_definitions(frontend_party PRIVATE SM_PARTY_SCRATCH="${CMAKE_BINARY_DIR}/party_test")
endif()
# Runtime pieces under every game's fighters (engine/frontend/tests/pieces.c, research/crossgame.md §15).
if(TARGET frontend_pieces)
  target_include_directories(frontend_pieces PRIVATE engine/games/ssb64 engine/games/sm4sh engine/games/ultimate)
endif()
if(TARGET frontend_brawl_gimmicks)   # (Norfair, Hanenbow, Green Hill with every game's fighters: engine/frontend/tests/brawl_gimmicks.c)
  target_include_directories(frontend_brawl_gimmicks PRIVATE engine/games/sm4sh engine/games/ultimate)
endif()
# The Subspace Emissary Primid in matches of every game (engine/frontend/tests/enemy.c, research/brawl/subspace.md).
if(TARGET frontend_enemy)
  target_include_directories(frontend_enemy PRIVATE engine/games/ssb64 engine/games/sm4sh engine/games/ultimate)
endif()
# Master Hand in matches of every game (engine/frontend/tests/boss.c, research/melee/boss.md).
if(TARGET frontend_boss)
  target_include_directories(frontend_boss PRIVATE engine/games/ssb64 engine/games/sm4sh engine/games/ultimate)
endif()
# Steve's specials' state machines (engine/frontend/tests/pickel.c).
if(TARGET frontend_pickel)
  target_include_directories(frontend_pickel PRIVATE engine/games/ultimate)
endif()
# Each game's texture labeller on its data (engine/frontend/tests/skins.c): the render-side importers.
if(TARGET frontend_skins AND TARGET sm4shrender)
  target_link_libraries(frontend_skins PRIVATE sm4shrender brawlrender meleerender ssb64render)
endif()
# The move audit's grabs and Ryu's dash attack under two process environments (a minimal one, a padded and reordered one with the allocator scribbling): the same
# lines, and every grab catches (tools/dev/test_moveaudit_env.py; research/ultimate/audit/moves-2026-12-20.md "Determinism"). SKIPs without the game data.
if(Python3_Interpreter_FOUND AND TARGET frontend_ultimate_moveaudit AND TARGET frontend_sm4sh_moveaudit)
  add_test(NAME tools_moveaudit_env COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/dev/test_moveaudit_env.py ${CMAKE_BINARY_DIR})
endif()
# Melee's match camera against a probe trace (engine/frontend/tools/meleecam.c): headless.
add_executable(meleecam engine/frontend/tools/meleecam.c)
target_link_libraries(meleecam PRIVATE smfrontend)
# Melee's camera quake against a probe trace's camera translation (engine/frontend/tools/quakecheck.c): headless.
add_executable(quakecheck engine/frontend/tools/quakecheck.c engine/games/melee/meleesim.c)
target_compile_definitions(quakecheck PRIVATE MELEESIM_EMBED=1)
target_compile_definitions(quakecheck PRIVATE SM_SOURCE_DIR="${CMAKE_SOURCE_DIR}" SM_BUILD_SIM="${CMAKE_SOURCE_DIR}/build-sim")
target_link_libraries(quakecheck PRIVATE smfrontend meleeaudio meleefx)
# Scenarios whose traced camera translation it must reproduce exactly (SKIP without the disc or the main checkout's traces): a
# script's quake (Yoshi's down B, Pikachu's Thunder, Falcon's up B), a throw's, an item's (Ness's PK Flash), Din's Fire, a KO's.
foreach(q specials_yoshi_lw specials_yoshi_lw_air specials_pikachu_lw specials_falcon_hi_fox)
  add_test(NAME melee_quake_${q} COMMAND quakecheck --scenario ${q})
endforeach()
foreach(q hits_throw_back specials_fox_throw_b specials_koopa_s_throw_f specials_ness_n_hit specials_zelda_s specials_peach_s_explode)
  add_test(NAME melee_quake_${q} COMMAND quakecheck --scenario ${q} --feed-hits)
endforeach()
# Mixed-game matches through the Sim API (research/crossgame.md §7): invariants, fuzz, symmetry, rollback.
add_executable(xgamesim engine/frontend/tools/xgamesim.c engine/frontend/tools/xgamesim_hits.c engine/frontend/tools/xgamesim_cam.c tools/fuzz/fuzz_adapt.c)
target_link_libraries(xgamesim PRIVATE smfrontend)
target_include_directories(xgamesim PRIVATE tools/fuzz engine/frontend/tools engine/games/ssb64 engine/games/melee engine/games/brawl engine/games/sm4sh engine/games/ultimate)
# The standing check (docs/PORTING.md "The standing check"): every rotation stage's floors, sampled, stood on by a fighter of each game.
# Needs all five games' data (skipped without); tests/xgame/stand_known.txt lists the accepted failures.
add_test(NAME xgame_stand COMMAND xgamesim --stand-list ${CMAKE_SOURCE_DIR}/data/stage_select.toml --stand-known ${CMAKE_SOURCE_DIR}/tests/xgame/stand_known.txt)
set_tests_properties(xgame_stand PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
# The same with small, floaty and big fighters in Mario's place (each game's own one is the native fighter on its stages): they found
# what Mario didn't (a rising floor met by a falling body, a moving floor's end passing a slow fall, the catch boxes' reach).
add_test(NAME xgame_stand_mix1 COMMAND xgamesim --stand-list ${CMAKE_SOURCE_DIR}/data/stage_select.toml --stand-known ${CMAKE_SOURCE_DIR}/tests/xgame/stand_known.txt
         --p ssb64:kirby --p melee:ganon --p brawl:pikachu --p sm4sh:donkey --p ultimate:kirby)
add_test(NAME xgame_stand_mix2 COMMAND xgamesim --stand-list ${CMAKE_SOURCE_DIR}/data/stage_select.toml --stand-known ${CMAKE_SOURCE_DIR}/tests/xgame/stand_known.txt
         --p ssb64:donkey --p melee:kirby --p brawl:donkey --p sm4sh:ganon --p ultimate:donkey)
set_tests_properties(xgame_stand_mix1 xgame_stand_mix2 PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")

# The hit check (docs/PORTING.md "The hit check", research/crossgame.md §24): each game's attackers (Mario, the command grabs, Marth) against a
# Mario of every game standing in the place of its own game's; tests/xgame/hits_known.txt lists the accepted and open failures. ~25 s.
add_test(NAME xgame_hits COMMAND xgamesim --hits --hits-all --hits-known ${CMAKE_SOURCE_DIR}/tests/xgame/hits_known.txt)
set_tests_properties(xgame_hits PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
# The defence check on one defender of each counter and reflector path across games (the full matrix, --defend-all, takes 5 minutes)
add_test(NAME xgame_defend COMMAND xgamesim --defend --def brawl:marth,sm4sh:marth,ultimate:marth,melee:zelda,melee:ness,brawl:wolf
         --hits-known ${CMAKE_SOURCE_DIR}/tests/xgame/hits_known.txt)
set_tests_properties(xgame_defend PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
# The mixed match's camera on every game's stage (xgamesim_cam.c): its own Mario and three others, spread, one off the side, a foreign
# and a native KO and revival; every fighter in play stays in view. Skips without the frontend's render library. ~10 s.
add_test(NAME xgame_camera COMMAND xgamesim --camera)
set_tests_properties(xgame_camera PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
# The sounds on every game's stage (sndaudit --hosts): each game's Mario plays its normals, its Fireball, a launch, a far launch and a KO on
# each game's stage, and each move's sounds (the launch's and the KO's too) must be the ones it makes on its own game's stage. Needs all five
# games' data (skipped without). ~5 s; label xgame_audio (ctest -LE xgame_audio leaves it out).
add_test(NAME xgame_sounds COMMAND sndaudit --hosts)
set_tests_properties(xgame_sounds PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180 LABELS xgame_audio ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
# The fuzzer: every fighter's moves against bad states (softlocks, bind poses, stuck objects, NaNs, nondeterminism), headless (docs/FUZZ.md)
add_executable(smfuzz tools/fuzz/smfuzz.c tools/fuzz/fuzz_adapt.c tools/fuzz/fuzz_vfx.c)
target_link_libraries(smfuzz PRIVATE smfrontend ssb64fx meleefx brawlfx ultimatefx sm4shfx smfx ultimateaudio)   # (ultimateaudio: the missing-request audit resolves sound labels, docs/FUZZ.md §9)
target_include_directories(smfuzz PRIVATE tools/fuzz engine/games/ssb64 engine/games/melee engine/games/brawl engine/games/sm4sh engine/games/ultimate)
# simbench: the sims' per-tick and snapshot cost, headless (research/perf/ultimate_sim.md). Not a test: a measuring tool.
add_executable(simbench tools/fuzz/simbench.c tools/fuzz/fuzz_adapt.c)
target_link_libraries(simbench PRIVATE smfrontend)
target_include_directories(simbench PRIVATE tools/fuzz engine/games/ssb64 engine/games/melee engine/games/brawl engine/games/sm4sh engine/games/ultimate)
# smspecials: every special of one fighter measured in our own sim against a dummy (the directors' specials table:
# tools/specials.py, research/ui/specials.md). Headless, nothing audible.
add_executable(smspecials tools/specials/smspecials.c tools/fuzz/fuzz_adapt.c)
target_link_libraries(smspecials PRIVATE smfrontend)
target_include_directories(smspecials PRIVATE tools/fuzz engine/games/ssb64 engine/games/melee engine/games/brawl engine/games/sm4sh engine/games/ultimate)
# (its smoke test: one special of one fighter, no sweeps; skipped without Melee's disc)
add_test(NAME tools_specials_smoke COMMAND smspecials --game melee --p mario --only n --no-sweep)
set_tests_properties(tools_specials_smoke PROPERTIES SKIP_RETURN_CODE 77 PASS_REGULAR_EXPRESSION "\"special\":\"n\"")
# Its smoke test, per game: one fighter for a few seconds and a record/replay round trip (docs/FUZZ.md). It checks the tool,
# not the sim: findings don't fail it. Skipped (77) without the game's data.
if(Python3_Interpreter_FOUND)
  foreach(g ssb64 melee brawl sm4sh ultimate)
    add_test(NAME fuzz_smoke_${g} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py ${g} --smoke --bin $<TARGET_FILE:smfuzz>)
    set_tests_properties(fuzz_smoke_${g} PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 180 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    # the fixed findings' replays (tools/fuzz/regress/<game>/*.txt): each must no longer trip the oracle it names
    if(EXISTS ${CMAKE_SOURCE_DIR}/tools/fuzz/regress/${g})
      add_test(NAME fuzz_regress_${g} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py ${g} --regress --bin $<TARGET_FILE:smfuzz>)
      set_tests_properties(fuzz_regress_${g} PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    endif()
  endforeach()
  # The effect oracles' proofs: smfuzz's test hook plants a stuck effect and one past the blast zone, which they must report
  foreach(o fx_stuck fx_off_blast floor_through ground_no_floor hit_insane unseen_free)
    add_test(NAME fuzz_inject_${o} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py melee --inject ${o} --bin $<TARGET_FILE:smfuzz>)
    set_tests_properties(fuzz_inject_${o} PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  endforeach()
  # The missing-request audit's oracle (docs/FUZZ.md §9, Ultimate): an unresolved effect planted through the audit's own note must come out as
  # unrealised_fx; and a short audit of one fighter must classify requests (the smoke: realised and unbound both seen)
  add_test(NAME fuzz_inject_unrealised_fx COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py ultimate --inject unrealised_fx --bin $<TARGET_FILE:smfuzz>)
  set_tests_properties(fuzz_inject_unrealised_fx PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 180 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME fuzz_audit_smoke_ultimate COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py ultimate --audit --smoke --bin $<TARGET_FILE:smfuzz>)
  set_tests_properties(fuzz_audit_smoke_ultimate PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # Smash 4's audit (§9.1): six fighters that called most of the roster-wide native table; none of its natives may come out unbound
  add_test(NAME fuzz_audit_smoke_sm4sh COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py sm4sh --audit --smoke --bin $<TARGET_FILE:smfuzz>)
  set_tests_properties(fuzz_audit_smoke_sm4sh PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # The interaction families (docs/FUZZ.md §8): a short run of each per game, and a mixed-game one (the next game's fighter
  # on a third game's stage), each with a record/replay round trip and the determinism check
  foreach(g ssb64 melee brawl sm4sh ultimate)
    foreach(fam stage char item)
      add_test(NAME fuzz_ix_${g}_${fam} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py ${g} --smoke --interact ${fam} --bin $<TARGET_FILE:smfuzz>)
      set_tests_properties(fuzz_ix_${g}_${fam} PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    endforeach()
    add_test(NAME fuzz_ix_${g}_cross COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py ${g} --smoke --cross --interact all --bin $<TARGET_FILE:smfuzz>)
    set_tests_properties(fuzz_ix_${g}_cross PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  endforeach()
  # The families of docs/FUZZ.md §10 (the match's items, the cross-game paths, the stage cycle, moving stages with other games'
  # fighters): one short run each with Melee's fighters, the determinism check and a record/replay round trip
  foreach(fam pickup xpath cycle moving hnh)
    add_test(NAME fuzz_new_${fam} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py melee --smoke --interact ${fam} --bin $<TARGET_FILE:smfuzz>)
    set_tests_properties(fuzz_new_${fam} PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  endforeach()
  # The Half n Half spawn sweep's sample (docs/FUZZ.md §11 "The spawn sweep"): a few stages of each game as each half, idle players
  # starting and reviving in their own halves, no self-destruct; known.toml's oracle "hnh_spawn" entries left out
  add_test(NAME fuzz_hnh_spawn COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py all --hnh-spawn --smoke -j 4 --bin $<TARGET_FILE:smfuzz>)
  set_tests_properties(fuzz_hnh_spawn PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # The Half n Half driver's own placing, played live (a replay keeps the recorded places): a body put over SSB64 Peach's
  # Castle's tower stands on its top, not inside it (HNH-FIX-A; docs/FUZZ.md §11)
  add_test(NAME fuzz_hnh_place_castle COMMAND $<TARGET_FILE:smfuzz> --game ssb64 --p x --seed 3 --hnh ssb64:mario+ssb64:samus,ssb64:fox+ssb64:donkey
           --stage ssb64:castle --stage2 ssb64:castle --max-ticks 900)
  set_tests_properties(fuzz_hnh_place_castle PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 60 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
                       FAIL_REGULAR_EXPRESSION "\"type\":\"finding\"")
  # Fixed findings' shrunk repro scripts (tests/fuzz/GAME/NAME.txt): each replays with the fuzzer's oracles and must find
  # nothing. Skipped (77) without the game's data.
  file(GLOB fuzz_repros ${CMAKE_SOURCE_DIR}/tests/fuzz/*/*.txt)
  foreach(f ${fuzz_repros})
    get_filename_component(n ${f} NAME_WE)
    get_filename_component(d ${f} DIRECTORY)
    get_filename_component(g ${d} NAME)
    add_test(NAME fuzz_repro_${g}_${n} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py ${g} --replay ${f} --expect-clean --bin $<TARGET_FILE:smfuzz>)
    set_tests_properties(fuzz_repro_${g}_${n} PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  endforeach()
  # Its regression tests: a fixed finding's (shrunk) script, tests/fuzz/<game>/<name>.txt, must replay with no finding.
  file(GLOB SM_FUZZ_REGRESS CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/tests/fuzz/*/*.txt)
  foreach(s ${SM_FUZZ_REGRESS})
    get_filename_component(n ${s} NAME_WE)
    get_filename_component(gd ${s} DIRECTORY)
    get_filename_component(g ${gd} NAME)
    add_test(NAME fuzz_regress_${g}_${n} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py ${g} --regress-script ${s} --bin $<TARGET_FILE:smfuzz>)
    set_tests_properties(fuzz_regress_${g}_${n} PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 180 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  endforeach()
  # The fixed findings: tests/<game>/fuzz/*.txt replay without the findings their '# expect-none' lines name (docs/FUZZ.md §5)
  foreach(g ultimate brawl sm4sh)
    add_test(NAME fuzz_expectnone_${g} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/fuzz/fuzz.py ${g} --regress-expect-none -j 4 --bin $<TARGET_FILE:smfuzz>)
    set_tests_properties(fuzz_expectnone_${g} PROPERTIES SKIP_RETURN_CODE 77 LABELS fuzz TIMEOUT 600 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  endforeach()
endif()
# Every fighter's moves against the sounds its scripts declare, headless (research/audio_audit.md).
# The menus' sounds (FRONTEND §3.19): the player and the games' menu sounds' extraction (their audio adapters)
add_library(smuisound STATIC engine/frontend/uisound/uiplayer.c engine/frontend/uisound/uisndx.c engine/frontend/uisound/selpicks.c
            engine/frontend/uisound/selpicksx.c engine/frontend/uisound/victory.c engine/frontend/uisound/victoryx.c
            engine/frontend/uisound/victoryx_brawl.c engine/frontend/uisound/victoryx_sm4sh.c engine/frontend/uisound/victoryx_ult.c
            engine/frontend/uisound/vicfxindex.c engine/frontend/uisound/vicnorm.c)
target_sources(smuisound PRIVATE engine/frontend/uisound/vicfxindex_ult.c)   # (Ultimate's victory effects' collector)
target_sources(smuisound PRIVATE engine/frontend/uisound/vicfxindex_brawl.c)   # (Brawl's victory effects collector)

target_sources(smuisound PRIVATE engine/frontend/uisound/vicfxindex_ssb64.c)   # (SSB64's victory effects' collector)
target_include_directories(smuisound PUBLIC engine/frontend/uisound)
target_include_directories(smuisound PRIVATE engine/games/ssb64 engine/games/melee engine/games/brawl engine/games/sm4sh engine/games/ultimate)
target_link_libraries(smuisound PUBLIC smfrontend gameaudio)
target_sources(smuisound PRIVATE engine/frontend/uisound/vicfxindex_sm4sh.c)   # (Smash 4's victory effects: the match adapter's parse)
target_link_libraries(smuisound PUBLIC sm4shfx)
if(TARGET frontend_selpicks)
  target_link_libraries(frontend_selpicks PRIVATE smuisound)
endif()
if(TARGET frontend_vicfx)   # (the victory motions' effects' index: uisound/vicfxindex.h)
  target_link_libraries(frontend_vicfx PRIVATE smuisound)
endif()
if(TARGET frontend_victory)
  target_link_libraries(frontend_victory PRIVATE smuisound)
endif()
if(TARGET frontend_cssbalance)   # (the select screen's level balance: uisound/vicnorm.h, the player's duck and room)
  target_link_libraries(frontend_cssbalance PRIVATE smuisound)
endif()
if(TARGET frontend_uisnd)
  target_link_libraries(frontend_uisnd PRIVATE smuisound)
endif()
# sysaudio: each game's narrator and system sounds as WAV files in the import cache (<cache>/<game>/sysaudio)
add_executable(sysaudio engine/frontend/tools/sysaudio.c)
target_link_libraries(sysaudio PRIVATE smfrontend gameaudio smuisound)
target_include_directories(sysaudio PRIVATE engine/games/ssb64 engine/games/melee engine/games/brawl engine/games/sm4sh engine/games/ultimate)
add_executable(sndaudit engine/frontend/tools/sndaudit.c)
target_link_libraries(sndaudit PRIVATE smfrontend gameaudio)
target_include_directories(sndaudit PRIVATE engine/games/ssb64 engine/games/melee engine/games/brawl engine/games/sm4sh engine/games/ultimate)
# hitloud: every game's common hit sounds rendered alone and measured (the mixed match's per-game hit levels; research/crossgame.md §2.13)
add_executable(hitloud engine/frontend/tools/hitloud.c)
target_link_libraries(hitloud PRIVATE smfrontend gameaudio)
target_include_directories(hitloud PRIVATE engine/games/ssb64 engine/games/melee engine/games/brawl engine/games/sm4sh engine/games/ultimate)
# Headless netplay peer: the real FSession over the relay or direct UDP (engine/frontend/tools).
add_executable(smpeer engine/frontend/tools/smpeer.c)
target_link_libraries(smpeer PRIVATE smfrontend smuiart gameaudio)
# Two peers' desync dumps diffed: the first differing part (engine/frontend/desyncdump.h; `smdev desync A B`).
add_executable(smdesync engine/frontend/tools/smdesync.c)
target_link_libraries(smdesync PRIVATE smfrontend)

# The synced surfaces' art imported through the import cache (engine/frontend/import): GPU-free, so
# the app's model cache and the headless cache tool (smcache) share it.
add_library(smuiart STATIC engine/frontend/import/ui_art.c engine/frontend/import/portrait.c engine/frontend/import/portraitparams.c
            engine/frontend/import/recolor2d.c engine/frontend/import/bakeport.c
            engine/frontend/import/bakeseq.c engine/frontend/import/bakecells.c engine/frontend/import/artfaces.c
            engine/frontend/import/challenger_art.c engine/frontend/import/cachestore.c)
target_include_directories(smuiart PUBLIC engine/frontend/import engine/frontend)
target_link_libraries(smuiart PUBLIC ssb64render meleerender brawlrender ultimaterender)
if(ZLIB_FOUND)
  target_link_libraries(smuiart PUBLIC ZLIB::ZLIB)   # the baked portraits' layers (bakeport.c)
endif()
if(TARGET sm4shrender)
  target_link_libraries(smuiart PUBLIC sm4shrender)
  target_compile_definitions(smuiart PRIVATE SM_HAVE_SM4SH=1)
endif()
# The portrait layers' cache key and entry, and the crop parameters (data/css/portraits.toml: the parse, the
# override math, the carry to costumes, the keys an edit moves) (engine/frontend/import/tests/portrait.c): no game data.
add_executable(uiart_portrait engine/frontend/import/tests/portrait.c)
target_link_libraries(uiart_portrait PRIVATE smuiart)
add_test(NAME uiart_portrait COMMAND uiart_portrait ${SM_RUNTIME_SOURCE_DIR}/data/css/portraits.toml)
# The theme costume's 2D recolour (engine/frontend/import/recolor2d.h) on a made-up fighter: no game data.
add_executable(uiart_recolor2d engine/frontend/import/tests/recolor2d.c)
target_link_libraries(uiart_recolor2d PRIVATE smuiart)
add_test(NAME uiart_recolor2d COMMAND uiart_recolor2d)
# The baked portraits' parameters, layered payload, composite and recolour (engine/frontend/import/bakeport.h) on a
# made-up portrait, and the shipped data/css/portrait_bake.toml: no game data.
add_executable(uiart_bakeport engine/frontend/import/tests/bakeport.c)
target_link_libraries(uiart_bakeport PRIVATE smuiart)
add_test(NAME uiart_bakeport COMMAND uiart_bakeport ${CMAKE_SOURCE_DIR}/data/css/portrait_bake.toml)
# The baked portraits' cell cache (engine/frontend/import/bakecells.h): the keys (each input moves exactly the pictures
# it affects), the pack's round trip, its limits, a damaged pack refused, and the pack through the import cache (a
# scratch root in the build tree). No game data.
add_executable(uiart_bakecells engine/frontend/import/tests/bakecells.c)
target_link_libraries(uiart_bakecells PRIVATE smuiart)
add_test(NAME uiart_bakecells COMMAND uiart_bakecells ${CMAKE_BINARY_DIR}/test_bakecells_cache)
# The storage page's logic (engine/frontend/import/cachestore.h, FRONTEND "Storage"): the use per game and kind of a made-up cache
# (a scratch root in the build tree), what a prune frees, a re-render removing the portraits' kinds alone and a clear the game data
# alone (never another file), and the portrait size moving the bake's key the same for every consumer. No game data.
add_executable(uiart_cachestore engine/frontend/import/tests/cachestore.c)
target_link_libraries(uiart_cachestore PRIVATE smuiart)
add_test(NAME uiart_cachestore COMMAND uiart_cachestore ${CMAKE_BINARY_DIR}/test_cachestore_cache)
# The pose studio's half of it (engine/frontend/import/bakeseq.h): the new keys' parse, the file rewritten in place
# (only the edited tables, comments kept) and its round trip, and the select screen's live-fighter state machine
# (hover, still, loaded, still_play, idle; press, select, idle; another fighter starts over; the spin). No game data.
add_executable(uiart_bakeseq engine/frontend/import/tests/bakeseq.c)
target_link_libraries(uiart_bakeseq PRIVATE smuiart)
add_test(NAME uiart_bakeseq COMMAND uiart_bakeseq ${CMAKE_SOURCE_DIR}/data/css/portrait_bake.toml)
# The character select's look file (engine/frontend/app/css/look.h, FRONTEND §3.13 "The look studio"): the defaults are
# today's look, the parse and write round trip, the errors and the shipped data/css/look.toml. No GL, no game data.
add_executable(app_look engine/frontend/app/tests/look.c engine/frontend/app/css/look.c engine/frontend/app/css/bg_params.c
               engine/render/meshlook.c)
target_include_directories(app_look PRIVATE engine/frontend/app/css engine/render)
target_link_libraries(app_look PRIVATE smuiart)
add_test(NAME app_look COMMAND app_look ${SM_RUNTIME_SOURCE_DIR}/data/css/look.toml)
# Per-theme look and style overrides (app/css/themelook.h, FRONTEND §3.13 "Per-theme look"): a theme folder's look.toml / style.txt
# apply over the global files while it is active, and switching restores the global values. No GL, no game data.
add_executable(app_themelook engine/frontend/app/tests/themelook.c engine/frontend/app/css/themelook.c engine/frontend/app/css/look.c
               engine/frontend/app/css/bg_params.c engine/render/meshlook.c)
target_include_directories(app_themelook PRIVATE engine/frontend/app/css engine/render)
target_link_libraries(app_themelook PRIVATE smuiart)
add_test(NAME app_themelook COMMAND app_themelook ${CMAKE_CURRENT_BINARY_DIR})
# The suits (engine/frontend/app/suit.h, data/suits/README.md): the joints' classes, the regions file, the shell over a
# synthetic body, the skirt's chains. No GL, no game data.
add_executable(app_suit engine/frontend/app/tests/suit.c engine/frontend/app/suit.c engine/frontend/weebcut.c)   # (weebcut: a cut-out's mask joined)
target_include_directories(app_suit PRIVATE engine/frontend/app engine/frontend/app/css engine/frontend engine/render engine/core)
target_link_libraries(app_suit PRIVATE rmodel smcore)
add_test(NAME app_suit COMMAND app_suit ${CMAKE_CURRENT_BINARY_DIR})
# The prop studio's files (FRONTEND §3.18 "The prop studio"): data/anchors/*.toml and data/suits/decal_boxes.toml read and written back
# byte for byte, a block's edit keeping its notes and the other blocks, a new block in its sorted place
add_executable(app_propfiles engine/frontend/app/tests/propfiles.c engine/frontend/app/decalbox.c engine/frontend/app/eyeline.c
               engine/frontend/app/suit.c engine/frontend/app/suitedit.c engine/frontend/weebcut.c)
target_include_directories(app_propfiles PRIVATE engine/frontend/app engine/frontend/app/css engine/frontend engine/render engine/core)
target_link_libraries(app_propfiles PRIVATE rmodel smcore)
add_test(NAME app_propfiles COMMAND app_propfiles ${CMAKE_SOURCE_DIR}/data ${CMAKE_CURRENT_BINARY_DIR})
# The wire close-up's traced lines (engine/frontend/app/wiretrace.h): the count, the spread by area, the grid. No GL, no game data.
add_executable(app_wiretrace engine/frontend/app/tests/wiretrace.c engine/frontend/app/wiretrace.c)
target_include_directories(app_wiretrace PRIVATE engine/frontend/app engine/core)
target_link_libraries(app_wiretrace PRIVATE m)
add_test(NAME app_wiretrace COMMAND app_wiretrace)
# The import cache tool: prewarm, stats, clear, bench (engine/frontend/tools/smcache.c).
add_executable(smcache engine/frontend/tools/smcache.c)
target_link_libraries(smcache PRIVATE smfrontend smuiart)
# The game library from the command line: detect, import, list (engine/frontend/tools/smlibrary.c).
add_executable(smlibrary engine/frontend/tools/smlibrary.c)
target_link_libraries(smlibrary PRIVATE smfrontend)
# The music tool's engine helper: loudness gains and loading a themes folder (tools/music; never plays).
add_executable(smsong tools/music/smsong.c)
target_link_libraries(smsong PRIVATE smfrontend smaudio gameaudio)
target_include_directories(smsong PRIVATE engine/games/melee engine/games/brawl engine/games/sm4sh engine/games/ultimate)
# The music tool's theme editor and theme writes (tools/music/test_musictool.py: a temporary content folder,
# smsong parse as the check, ffmpeg conversions SKIPped without it).
if(Python3_Interpreter_FOUND)
  add_test(NAME tools_musictool COMMAND ${CMAKE_COMMAND} -E env SMSONG=$<TARGET_FILE:smsong>
           ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/music/test_musictool.py)
endif()

# --- the SDL3 frontend: window, input, debug renderer, local UI (FRONTEND §3.8 M1) ---
# Off by default so the headless tools never need SDL. Configure with -DSM_FRONTEND=ON.
# SDL3 and Dear ImGui are vendored outside the tree, as slosh does (its build.sh): SDL3 from a
# local install prefix (slosh uses a libusb-enabled build for GameCube adapters), ImGui from a
# source drop. Override the paths for another machine; an empty SM_IMGUI_DIR builds without the
# inspector.
option(SM_FRONTEND "Build the SDL3 frontend (engine/frontend/app, engine/render)" OFF)
if(SM_FRONTEND)
  enable_language(CXX)
  set(CMAKE_CXX_STANDARD 17)
  set(SM_SDL3_DIR "$ENV{HOME}/sync/extern/sdl3-libusb" CACHE PATH "SDL3 install prefix (empty: system SDL3)")
  set(SM_IMGUI_DIR "$ENV{HOME}/sync/extern/imgui-1.92.5" CACHE PATH "Dear ImGui source directory (empty: no inspector)")
  if(SM_SDL3_DIR)
    list(PREPEND CMAKE_PREFIX_PATH "${SM_SDL3_DIR}")
  endif()
  find_package(SDL3 CONFIG REQUIRED)
  if(ANDROID)
    add_library(OpenGL::GL INTERFACE IMPORTED)
    add_compile_definitions(_GNU_SOURCE)
    target_link_libraries(OpenGL::GL INTERFACE GLESv3)
  else()
    find_package(OpenGL REQUIRED)
  endif()

  # The SDL_GPU backend (docs/sdl_gpu_port.md, FRONTEND §3.4 "SDL_GPU"): the GLSL -> SPIR-V -> MSL shader chain needs glslang
  # (C API), SPIRV-Cross (C API) and SPIRV-Tools' optimizer, from Homebrew on the Mac (override the cached variables for another
  # layout). SM_GPU defaults to ON when all are found; OFF builds everything as before and SM_GFX=gpu says "not built".
  set(SM_GPU_PREFIX "/opt/homebrew" CACHE PATH "Where glslang, SPIRV-Cross and SPIRV-Tools are installed (include/ and lib/)")
  set(_gpu_hints ${SM_GPU_PREFIX} /usr/local /usr)
  # SM_GPU_PREFIX first and alone (the Linux build's own static libraries must win over a distribution's older shared ones), then
  # the usual search (the calls below find nothing new once a variable is set)
  find_path(SM_GLSLANG_INCLUDE glslang/Include/glslang_c_interface.h PATHS ${SM_GPU_PREFIX}/include NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_library(SM_GLSLANG_LIB glslang PATHS ${SM_GPU_PREFIX}/lib NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_library(SM_GLSLANG_LIMITS_LIB glslang-default-resource-limits PATHS ${SM_GPU_PREFIX}/lib NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_path(SM_SPIRV_CROSS_INCLUDE spirv_cross/spirv_cross_c.h PATHS ${SM_GPU_PREFIX}/include NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_library(SM_SPIRV_CROSS_C_LIB spirv-cross-c PATHS ${SM_GPU_PREFIX}/lib NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_path(SM_SPIRV_TOOLS_INCLUDE spirv-tools/optimizer.hpp PATHS ${SM_GPU_PREFIX}/include NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_library(SM_SPIRV_TOOLS_OPT_LIB SPIRV-Tools-opt PATHS ${SM_GPU_PREFIX}/lib NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_library(SM_SPIRV_TOOLS_LIB SPIRV-Tools PATHS ${SM_GPU_PREFIX}/lib NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_path(SM_GLSLANG_INCLUDE glslang/Include/glslang_c_interface.h HINTS ${_gpu_hints} PATH_SUFFIXES include)
  find_library(SM_GLSLANG_LIB glslang HINTS ${_gpu_hints} PATH_SUFFIXES lib)
  find_library(SM_GLSLANG_LIMITS_LIB glslang-default-resource-limits HINTS ${_gpu_hints} PATH_SUFFIXES lib)
  find_path(SM_SPIRV_CROSS_INCLUDE spirv_cross/spirv_cross_c.h HINTS ${_gpu_hints} PATH_SUFFIXES include)
  find_library(SM_SPIRV_CROSS_C_LIB spirv-cross-c HINTS ${_gpu_hints} PATH_SUFFIXES lib)
  find_path(SM_SPIRV_TOOLS_INCLUDE spirv-tools/optimizer.hpp HINTS ${_gpu_hints} PATH_SUFFIXES include)
  find_library(SM_SPIRV_TOOLS_OPT_LIB SPIRV-Tools-opt HINTS ${_gpu_hints} PATH_SUFFIXES lib)
  find_library(SM_SPIRV_TOOLS_LIB SPIRV-Tools HINTS ${_gpu_hints} PATH_SUFFIXES lib)
  set(_gpu_found OFF)
  if(SM_GLSLANG_INCLUDE AND SM_GLSLANG_LIB AND SM_GLSLANG_LIMITS_LIB AND SM_SPIRV_CROSS_INCLUDE AND SM_SPIRV_CROSS_C_LIB
     AND SM_SPIRV_TOOLS_INCLUDE AND SM_SPIRV_TOOLS_OPT_LIB AND SM_SPIRV_TOOLS_LIB)
    set(_gpu_found ON)
  endif()
  set(SM_GPU ${_gpu_found} CACHE BOOL "Build the SDL_GPU graphics backend (SM_GFX=gpu)")
  if(SM_GPU AND NOT _gpu_found)
    message(FATAL_ERROR "SM_GPU=ON but glslang / SPIRV-Cross / SPIRV-Tools were not found under ${SM_GPU_PREFIX} (set SM_GPU_PREFIX or the SM_GLSLANG_* / SM_SPIRV_* cache entries)")
  endif()
  if(SM_GPU)
    # SPIRV-Cross ships static libraries: the C API on top of the core and the MSL / GLSL / HLSL / reflect back ends.
    # (in dependency order, the core last: GNU ld on Linux resolves static archives left to right)
    set(_cross_libs ${SM_SPIRV_CROSS_C_LIB})
    foreach(_n cpp reflect msl hlsl glsl util core)
      find_library(SM_SPIRV_CROSS_${_n}_LIB spirv-cross-${_n} PATHS ${SM_GPU_PREFIX}/lib NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
      find_library(SM_SPIRV_CROSS_${_n}_LIB spirv-cross-${_n} HINTS ${_gpu_hints} PATH_SUFFIXES lib)
      if(SM_SPIRV_CROSS_${_n}_LIB)
        list(APPEND _cross_libs ${SM_SPIRV_CROSS_${_n}_LIB})
      endif()
    endforeach()
    set(SM_GPU_LIBS ${SM_GLSLANG_LIB} ${SM_GLSLANG_LIMITS_LIB} ${_cross_libs} ${SM_SPIRV_TOOLS_OPT_LIB} ${SM_SPIRV_TOOLS_LIB})
    if(NOT APPLE)
      # static glslang / SPIRV-Tools (tools/windows/build.sh, tools/linux/build.sh) use the C++ runtime's threads
      find_package(Threads REQUIRED)
      list(APPEND SM_GPU_LIBS Threads::Threads)
    endif()
    message(STATUS "SM_GPU: SDL_GPU backend on (glslang ${SM_GLSLANG_LIB}, SPIRV-Cross ${SM_SPIRV_CROSS_C_LIB}, SPIRV-Tools ${SM_SPIRV_TOOLS_OPT_LIB})")
  else()
    message(STATUS "SM_GPU: off (SM_GFX=gpu will say 'not built' and use gl)")
  endif()

  file(GLOB SMRENDER_SOURCES CONFIGURE_DEPENDS engine/render/*.c)
  list(FILTER SMRENDER_SOURCES EXCLUDE REGEX "/(rmodel|gxtex|bctex|rm_png|rm_cache|tegra_swizzle|bc7tex|melee_camera|brawl_camera|rm_fit|rm_soft|skinlabel|skinedit|skinbuild|meshwire|miihead)\\.c$")   # in rmodel (no GPU code)
  add_library(smrender STATIC ${SMRENDER_SOURCES})
  target_include_directories(smrender PUBLIC engine/render)
  # (ultimatefx: models.c's Ultimate draws use the effects layer's calibration and article joints; every target that builds
# models.c links smrender)
target_link_libraries(smrender PUBLIC smcore ssb64render meleerender brawlrender ultimaterender ultimatefx smuiart smfx SDL3::SDL3)
  if(SM_GPU)
    target_sources(smrender PRIVATE engine/render/gfx_spvopt.cpp)
    target_compile_definitions(smrender PUBLIC SM_GPU=1)
    target_include_directories(smrender SYSTEM PUBLIC ${SM_GLSLANG_INCLUDE} ${SM_SPIRV_CROSS_INCLUDE} ${SM_SPIRV_TOOLS_INCLUDE})
    target_link_libraries(smrender PUBLIC ${SM_GPU_LIBS})
  endif()
  if(TARGET sm4shrender)
    # Smash 4 models in the frontend's model pass (models.c's Smash 4 hooks).
    target_link_libraries(smrender PUBLIC sm4shrender)
    target_compile_definitions(smrender PUBLIC SM_HAVE_SM4SH=1)
  endif()
  target_link_libraries(smrender PUBLIC OpenGL::GL)
  # xgamesim --camera (xgamesim_cam.c): the app's match cameras (matchcam, ssb64cam, camera.h's framing) need the render library's
  # camera math; without the frontend the mode skips
  target_link_libraries(xgamesim PRIVATE smrender)
  target_compile_definitions(xgamesim PRIVATE XGAMESIM_CAMERA=1)

  # app/css: the character select's view (cssview.h), local presentation.
  file(GLOB SMAPP_SOURCES CONFIGURE_DEPENDS engine/frontend/app/*.c engine/frontend/app/*.cpp engine/frontend/app/css/*.c
       engine/frontend/app/css/*.cpp)
  # Without SM_DEV_TOOLS the studios, the asset browser, the trophy gallery, wire trace, the trailer and the stage cycle are
  # not compiled: app/devtools_off.c stands in for their entry points, and main.c refuses their options ("not in this build").
  # assetjobs.c is not a tool: it builds a match's assets on an importer thread (the select screen's lock-in, LOADING, netplay's
  # content round), and without it every build ran on the main thread under every game's lock (research/perf/ult_lock_css.md).
  # studio_games.c and studio_ult.c (the studio backends) are not tools either: the theme props' suits, shirts and glasses
  # (suitdraw.c sd_get_kind) are built on them in a match and on the select screen.
  set(SM_DEV_APP_REGEX "/(rhstudio|rhstudio_edit|rhythm_wave|rhythm_sections|skinstudio|suitedit|posestudio|bumperstudio|lookstudio|portraitstudio|silab|artstudio|assetscreen|assetthumb|asset_[a-z0-9_]+|trophyscreen|trailer|stagecycle)\\.(c|cpp)$")
  if(SM_DEV_TOOLS)
    list(FILTER SMAPP_SOURCES EXCLUDE REGEX "/devtools_off\\.c$")
  else()
    list(FILTER SMAPP_SOURCES EXCLUDE REGEX "${SM_DEV_APP_REGEX}")
  endif()
  if(ANDROID)
    add_library(smashengine SHARED ${SMAPP_SOURCES})
    set_target_properties(smashengine PROPERTIES OUTPUT_NAME main)
  else()
    add_executable(smashengine ${SMAPP_SOURCES})
  endif()
  target_include_directories(smashengine PRIVATE engine/frontend/app engine/frontend/app/css engine/frontend/ui)
  target_link_libraries(smashengine PRIVATE smfrontend smrender gameaudio meleefx brawlfx ultimatefx sm4shfx ssb64fx smuisound)
  # Playtest notes (app/notes.h, docs/PLAYTEST.md "Voice notes"): every local match recorded into the cache, push-to-talk
  # voice notes on the match tick (the microphone, whisper.cpp). A developer tool: on in the local builds (RelWithDebInfo,
  # Debug), off in the distributed ones (tools/windows/build.sh and tools/linux/build.sh build Release).
  if(CMAKE_BUILD_TYPE STREQUAL "Release")
    set(_sm_notes_default OFF)
  else()
    set(_sm_notes_default ON)
  endif()
  option(SM_PLAYTEST_NOTES "Record every local match and take push-to-talk voice notes (developer builds)" ${_sm_notes_default})
  if(SM_PLAYTEST_NOTES)
    target_compile_definitions(smashengine PRIVATE SM_PLAYTEST_NOTES=1)
  endif()
  # Video clips for the UI themes (app/video.c, FRONTEND §3.14): libav (FFmpeg) through pkg-config, Homebrew's
  # on the Mac, the trimmed LGPL build tools/windows/build.sh cross-compiles on Windows. OFF: libav isn't
  # linked at all and the themes play their fallbacks (a still image, an audio file).
  option(SM_VIDEO "Video clips in the UI themes (libav)" ON)
  if(SM_VIDEO)
    find_package(PkgConfig)
    if(PKG_CONFIG_FOUND)
      pkg_check_modules(LIBAV IMPORTED_TARGET libavformat libavcodec libavutil libswscale libswresample)
    endif()
    if(NOT LIBAV_FOUND)
      message(WARNING "SM_VIDEO: libav (libavformat libavcodec libavutil libswscale libswresample) not found through pkg-config; building without video (-DSM_VIDEO=OFF to silence this)")
      set(SM_VIDEO OFF CACHE BOOL "Video clips in the UI themes (libav)" FORCE)
    endif()
  endif()
  set(SM_VIDEO_LIBS "")
  if(SM_VIDEO)
    list(APPEND SM_VIDEO_LIBS PkgConfig::LIBAV)
    if(APPLE)
      list(APPEND SM_VIDEO_LIBS "-framework VideoToolbox" "-framework CoreFoundation")   # the decoder pick (VTIsHardwareDecodeSupported)
    endif()
    set_property(SOURCE engine/frontend/app/video.c APPEND PROPERTY COMPILE_DEFINITIONS SM_VIDEO=1)
    message(STATUS "SM_VIDEO: libavformat ${LIBAV_libavformat_VERSION} (${LIBAV_LIBRARY_DIRS})")
  endif()
  target_link_libraries(smashengine PRIVATE ${SM_VIDEO_LIBS})
  # The theme player and the clip player without a window (engine/frontend/app/tests/video.c): decode, loop,
  # seek, the hardening, the fallbacks and the setting. SKIPs its decode parts without ffmpeg or SM_VIDEO.
  add_executable(app_video engine/frontend/app/tests/video.c engine/frontend/app/video.c engine/frontend/app/themeplay.c engine/frontend/app/gamesong.c)
  target_include_directories(app_video PRIVATE engine/frontend/app engine/frontend/ui)
  target_link_libraries(app_video PRIVATE smfrontend gameaudio SDL3::SDL3 ${SM_VIDEO_LIBS})
  add_test(NAME app_video COMMAND app_video)
  # The timing-test mode's beat grid and tempo estimate (engine/frontend/app/timingtest.c, tests/timingtest.c): synthetic click and drum tracks.
  add_executable(app_timingtest engine/frontend/app/tests/timingtest.c engine/frontend/app/timingtest.c engine/frontend/app/rhythm_highway.c)
  target_include_directories(app_timingtest PRIVATE engine/frontend/app)
  target_link_libraries(app_timingtest PRIVATE smfrontend gameaudio m)
  add_test(NAME app_timingtest COMMAND app_timingtest)
  # The narrator module (engine/frontend/app/narrator.c, tests/narrator.c): a voice's clips, the lead and the name, the calls under rollback
  # through the real queue; Daniel's clips against every game's countdown when this machine has them.
  add_executable(app_narrator engine/frontend/app/tests/narrator.c engine/frontend/app/narrator.c)
  target_include_directories(app_narrator PRIVATE engine/frontend/app)
  target_link_libraries(app_narrator PRIVATE smfrontend gameaudio smcore SDL3::SDL3 m)
  add_test(NAME app_narrator COMMAND app_narrator)
  # The shell's song draw and the flag background's draw, flag.params's round trip (engine/frontend/app/shellsong.c, flag.c, tests/shellsong.c).
  add_executable(app_shellsong engine/frontend/app/tests/shellsong.c engine/frontend/app/shellsong.c engine/frontend/app/flag.c)
  target_include_directories(app_shellsong PRIVATE engine/frontend/app)
  target_link_libraries(app_shellsong PRIVATE smfrontend smrender smcore SDL3::SDL3 m)
  add_test(NAME app_shellsong COMMAND app_shellsong ${SM_RUNTIME_SOURCE_DIR}/data/menu_music.txt)
  # The Random button's TV channel: the playlist's parse and the wall-clock schedule (engine/frontend/app/tvchan.c, tests/tvchan.c).
  add_executable(app_tvchan engine/frontend/app/tests/tvchan.c engine/frontend/app/tvchan.c engine/frontend/app/video.c)
  target_include_directories(app_tvchan PRIVATE engine/frontend/app)
  target_link_libraries(app_tvchan PRIVATE smfrontend gameaudio smcore SDL3::SDL3 ${SM_VIDEO_LIBS} m)
  add_test(NAME app_tvchan COMMAND app_tvchan ${SM_RUNTIME_SOURCE_DIR}/data/tv/playlist.toml)
  # The TV's bad-signal look (engine/frontend/app/css/tvfx.c, tests/tvfx.c): clean at 0, choppy and torn at 1, a pure function.
  add_executable(app_tvfx engine/frontend/app/tests/tvfx.c engine/frontend/app/css/tvfx.c)
  target_include_directories(app_tvfx PRIVATE engine/frontend/app/css engine/core)
  target_link_libraries(app_tvfx PRIVATE m)
  add_test(NAME app_tvfx COMMAND app_tvfx)
  # The high-level UI's sounds: the data file's parse (the shipped one too), the loop's cut and seam, the event latch's priority, the mix
  # (engine/frontend/app/uisfx.c, tests/uisfx.c).
  add_executable(app_uisfx engine/frontend/app/tests/uisfx.c engine/frontend/app/uisfx.c)
  target_include_directories(app_uisfx PRIVATE engine/frontend/app)
  target_link_libraries(app_uisfx PRIVATE smaudio smcore SDL3::SDL3 m)
  add_test(NAME app_uisfx COMMAND app_uisfx ${SM_RUNTIME_SOURCE_DIR}/data/ui_sfx.toml)
  # The quality governor's frame rate below its ladder (engine/frontend/app/perfgov.c, tests/perfgov.c; the GL timings stubbed)
  add_executable(app_perfgov engine/frontend/app/tests/perfgov.c engine/frontend/app/perfgov.c)
  target_include_directories(app_perfgov PRIVATE engine/frontend/app engine/render)
  target_link_libraries(app_perfgov PRIVATE smfrontend smcore SDL3::SDL3 m)
  add_test(NAME app_perfgov COMMAND app_perfgov)
  # the SIMPLE graphics' stage shapes (simplegfx.h): a closed loop filled to its area, platforms, ledges, moving objects
  add_executable(app_simplegfx engine/frontend/app/tests/simplegfx.c engine/frontend/app/simplegfx.c)
  target_include_directories(app_simplegfx PRIVATE engine/frontend/app engine/frontend engine/render)
  target_link_libraries(app_simplegfx PRIVATE smfrontend smcore m)
  add_test(NAME app_simplegfx COMMAND app_simplegfx)
  # A cinematic's song on its picture's clock (engine/frontend/app/cinesync.h)
  add_executable(app_cinesync engine/frontend/app/tests/cinesync.c)
  target_include_directories(app_cinesync PRIVATE engine/frontend/app)
  target_link_libraries(app_cinesync PRIVATE smcore)
  add_test(NAME app_cinesync COMMAND app_cinesync)
  # The Lumen player (engine/frontend/app/lumen.c: Smash 4's .lm and flx2 movies) on synthetic movies (tests/lumen.c).
  add_executable(app_lumen engine/frontend/app/tests/lumen.c engine/frontend/app/lumen.c)
  target_include_directories(app_lumen PRIVATE engine/frontend/app)
  target_link_libraries(app_lumen PRIVATE smcore m)
  add_test(NAME app_lumen COMMAND app_lumen)
  # The rhythm mode's chart and play rules, the hit detector, takes and combine (engine/frontend/app/rhythm_chart.c, rhythm_take.c, tests/rhythm.c).
  add_executable(app_rhythm engine/frontend/app/tests/rhythm.c engine/frontend/app/rhythm_chart.c engine/frontend/app/rhythm_take.c engine/frontend/app/timingtest.c engine/frontend/app/rhythm_highway.c)
  target_include_directories(app_rhythm PRIVATE engine/frontend/app)
  target_link_libraries(app_rhythm PRIVATE smfrontend gameaudio m)
  add_test(NAME app_rhythm COMMAND app_rhythm)
  file(GLOB RHG_SRCS engine/frontend/app/rhgame.c engine/frontend/app/rhgsel.c engine/frontend/app/rhgame_ui.c engine/frontend/app/rhgpreview.c engine/frontend/app/covertag.c)
  add_executable(app_rhgame engine/frontend/app/tests/rhgame.c ${RHG_SRCS} engine/frontend/app/rhythm_chart.c engine/frontend/app/rhythm_take.c engine/frontend/app/timingtest.c engine/frontend/app/rhythm_highway.c)
  target_include_directories(app_rhgame PRIVATE engine/frontend/app)
  target_link_libraries(app_rhgame PRIVATE smfrontend gameaudio SDL3::SDL3 m)
  add_test(NAME app_rhgame COMMAND app_rhgame)
  # The rhythm fight on a chart's notes (rhythmfight.c list mode, engine/frontend/app/tests/chartfight.c): the merge rule always; with the Melee
  # disc, the conductor on data/rhythm/fight_test.toml (every contact on a merged target's tick). SKIPs its Melee part without the disc.
  add_executable(app_chartfight engine/frontend/app/tests/chartfight.c engine/frontend/app/rhythm_chart.c engine/frontend/app/rhythm_take.c engine/frontend/app/timingtest.c engine/frontend/app/rhythm_highway.c)
  target_include_directories(app_chartfight PRIVATE engine/frontend/app engine/games/melee)
  target_link_libraries(app_chartfight PRIVATE smfrontend gameaudio m)
  add_test(NAME app_chartfight COMMAND app_chartfight)
  if(NOT WIN32)
    # The pad router's datagrams with their kernel receive times (engine/frontend/app/prclient.c, netsock_recv_at): a fake router on a free port.
    add_executable(app_prclient_stamps engine/frontend/app/tests/prclient_stamps.c engine/frontend/app/prclient.c)
    target_include_directories(app_prclient_stamps PRIVATE engine/frontend/app)
    target_link_libraries(app_prclient_stamps PRIVATE smfrontend smsession SDL3::SDL3)
    add_test(NAME app_prclient_stamps COMMAND app_prclient_stamps)
  endif()
  # The rhythm studio's beat finding (engine/frontend/app/rhythm_beats.c): synthetic songs with known beats.
  add_executable(app_rhythm_beats engine/frontend/app/tests/rhythm_beats.c engine/frontend/app/rhythm_beats.c)
  target_include_directories(app_rhythm_beats PRIVATE engine/frontend/app engine/core)
  target_link_libraries(app_rhythm_beats PRIVATE m)
  add_test(NAME app_rhythm_beats COMMAND app_rhythm_beats)
  # The rhythm studio's section notes file (engine/frontend/app/rhythm_sections.c): round-trips, edits, edge cases, hand-edited files, errors.
  add_executable(app_rhythm_sections engine/frontend/app/tests/rhythm_sections.c engine/frontend/app/rhythm_sections.c)
  target_include_directories(app_rhythm_sections PRIVATE engine/frontend/app engine/core)
  target_link_libraries(app_rhythm_sections PRIVATE m)
  add_test(NAME app_rhythm_sections COMMAND app_rhythm_sections)
  # The rhythm studio's waveform views and scrubbing (engine/frontend/app/rhythm_wave.c): the band split, per-band attacks, the
  # spectrogram's rows, columns and timing, the scrub step and grid, the grain and the grain through the mixer.
  add_executable(app_rhythm_wave engine/frontend/app/tests/rhythm_wave.c engine/frontend/app/rhythm_wave.c)
  target_include_directories(app_rhythm_wave PRIVATE engine/frontend/app engine/core engine/audio)
  target_link_libraries(app_rhythm_wave PRIVATE smaudio m)
  add_test(NAME app_rhythm_wave COMMAND app_rhythm_wave)
  # The rhythm studio's Takes screen editing (engine/frontend/app/rhstudio_edit.cpp): paste offsets and snap, replace-on-collision, the
  # D-pad padding on a paste, the takes' collapsed state file.
  add_executable(app_rhstudio_edit engine/frontend/app/tests/rhstudio_edit.cpp engine/frontend/app/rhstudio_edit.cpp engine/frontend/app/rhythm_take.c
                 engine/frontend/app/rhythm_chart.c engine/frontend/app/timingtest.c engine/frontend/app/rhythm_highway.c)
  target_include_directories(app_rhstudio_edit PRIVATE engine/frontend/app engine/core)
  target_link_libraries(app_rhstudio_edit PRIVATE smfrontend gameaudio m)
  add_test(NAME app_rhstudio_edit COMMAND app_rhstudio_edit)
  sm_test_themes(app_video)   # (Grid Minimal's video, its still and the Random button's loop)
  # The trophy registry and Melee's trophy provider (engine/frontend/app/tests/trophy_melee.c): count, info and lookup without
  # a GL context; SKIPs its disc part without the disc.
  add_executable(app_trophy_melee engine/frontend/app/tests/trophy_melee.c engine/frontend/app/trophy_melee.c)
  target_include_directories(app_trophy_melee PRIVATE engine/frontend/app)
  target_link_libraries(app_trophy_melee PRIVATE smfrontend smrender)
  add_test(NAME app_trophy_melee COMMAND app_trophy_melee)
  add_test(NAME app_backdrop_sm4sh COMMAND backdropshot --test sm4sh:css_flame --size 960x540)   # (PB-BD-SM4SH's check, through --test)
  set_tests_properties(app_backdrop_sm4sh PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME app_backdrop_sm4sh_sky COMMAND backdropshot --test sm4sh:css_sky --size 960x540)   # (the select's sky, backdrop_sm4sh_sky.c)
  add_test(NAME app_backdrop_sm4sh_css COMMAND backdropshot --test sm4sh:css --size 960x540)   # (the sky and the flame band)
  set_tests_properties(app_backdrop_sm4sh_sky app_backdrop_sm4sh_css PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # Offscreen-ish look at the Melee models through the app's model pass (engine/frontend/tools).
  add_executable(meleeshot engine/frontend/tools/meleeshot.c engine/frontend/app/models.c engine/frontend/app/importer.c engine/frontend/app/assetjobs.c)
  target_include_directories(meleeshot PRIVATE engine/frontend/app)
  target_link_libraries(meleeshot PRIVATE smfrontend smrender)
  # A Melee probe scenario rendered with the game's camera at chosen ticks, for comparison with
  # Dolphin's frame dumps (engine/frontend/tools/meleegfx.c; meleesim's harness built in).
  add_executable(meleegfx engine/frontend/tools/meleegfx.c engine/frontend/app/models.c engine/frontend/app/importer.c
                 engine/frontend/app/assetjobs.c)
  target_include_directories(meleegfx PRIVATE engine/frontend/app)
  target_link_libraries(meleegfx PRIVATE smfrontend smrender meleeaudio)
  # A Melee scenario run as meleesim runs it, drawn with the match camera, models and visual effects at
  # chosen ticks, for comparison with the emulator's frames (engine/frontend/tools/meleefxshot.c).
  add_executable(meleefxshot engine/frontend/tools/meleefxshot.c engine/games/melee/meleesim.c engine/frontend/app/models.c
                 engine/frontend/app/importer.c engine/frontend/app/assetjobs.c)
  target_compile_definitions(meleefxshot PRIVATE MELEESIM_EMBED=1)
  target_include_directories(meleefxshot PRIVATE engine/frontend/app)
  target_link_libraries(meleefxshot PRIVATE smfrontend smrender meleeaudio meleefx)
  # The same for SSB64 (engine/frontend/tools/ssb64fxshot.c: ssb64sim's harness built in; the game's camera
  # from the trace), for comparison with m64probe --frames (tools/ssb64fx_compare.sh).
  add_executable(ssb64fxshot engine/frontend/tools/ssb64fxshot.c engine/games/ssb64/ssb64sim.c engine/frontend/app/models.c
                 engine/frontend/app/importer.c engine/frontend/app/assetjobs.c)
  target_compile_definitions(ssb64fxshot PRIVATE SSB64SIM_EMBED=1)
  target_include_directories(ssb64fxshot PRIVATE engine/frontend/app)
  target_link_libraries(ssb64fxshot PRIVATE smfrontend smrender ssb64audio ssb64fx)
  # Recorded effect draw lists (SM_VFX_DUMP=dir in the app, render/vfx_dump.h) drawn on the backend SM_GFX picks, to PNGs: gl vs gpu on
  # the same effects (engine/frontend/tools/vfxreplay.c).
  add_executable(vfxreplay engine/frontend/tools/vfxreplay.c)
  target_link_libraries(vfxreplay PRIVATE smfrontend smrender)
  # The games' menu backdrops (engine/frontend/app/backdrop.h) rendered headless to PNGs, and each one's ctest
  # (engine/frontend/tools/backdropshot.c --test: created from the user's image, a skip without it; non-empty,
  # deterministic, animated). Every backdrop*.c is picked up here.
  # Ultimate's 2D layouts (engine/frontend/ult_layout.h) played headless to PNGs and contact sheets through the app's layout
  # player (app/lytplay.c): engine/frontend/tools/ultlytshot.c, on a layout.arc from the user's own data.
  add_executable(ultlytshot engine/frontend/tools/ultlytshot.c engine/frontend/app/lytplay.c)
  target_include_directories(ultlytshot PRIVATE engine/frontend/app engine/games/ultimate)
  target_link_libraries(ultlytshot PRIVATE smfrontend smrender)
  file(GLOB SM_BACKDROP_SOURCES CONFIGURE_DEPENDS engine/frontend/app/backdrop*.c)
  list(APPEND SM_BACKDROP_SOURCES engine/frontend/app/lytplay.c)   # (backdrop_ult_css.c plays its layouts through the layout player)
  set(SM_TROPHY_SOURCES engine/frontend/app/trophy_melee.c engine/frontend/app/trophy_brawl.c engine/frontend/app/trophy_sm4sh.c)
  add_executable(backdropshot engine/frontend/tools/backdropshot.c engine/frontend/app/css/bg_params.c ${SM_BACKDROP_SOURCES} ${SM_TROPHY_SOURCES} engine/frontend/app/lumen.c)
  target_include_directories(backdropshot PRIVATE engine/frontend/app)
  target_link_libraries(backdropshot PRIVATE smfrontend smrender)
  # The trophy rain themes (backdrop_trophy_rain.c): each one drawn from the user's image (a skip without it), and
  # (engine/frontend/app/tests/trophy_rain.c, no game needed) the themes parse, the schedule steps and the backdrop falls back
  # cleanly without the game.
  foreach(g melee brawl sm4sh)
    add_test(NAME app_backdrop_${g}_trophy_rain COMMAND backdropshot --test ${g}:trophy_rain --size 960x540)
    set_tests_properties(app_backdrop_${g}_trophy_rain PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 180 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  endforeach()
  add_executable(app_trophy_rain engine/frontend/app/tests/trophy_rain.c ${SM_BACKDROP_SOURCES} ${SM_TROPHY_SOURCES} engine/frontend/app/lumen.c
                 engine/frontend/app/themebd.c engine/frontend/app/gamesong.c)
  target_include_directories(app_trophy_rain PRIVATE engine/frontend/app)
  target_link_libraries(app_trophy_rain PRIVATE smfrontend smrender gameaudio)
  add_test(NAME app_trophy_rain COMMAND app_trophy_rain)
  set_tests_properties(app_trophy_rain PROPERTIES TIMEOUT 180 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # The Downward Spiral DMCA background's picture schedule (backdrop_dmca.c): a pure function of time, every picture before a repeat,
  # entering outside the screen, 8 to 12 on screen, no long overlaps. No GPU, no media.
  add_executable(app_dmca_vortex engine/frontend/app/tests/dmca_vortex.c engine/frontend/app/backdrop_dmca.c engine/frontend/app/backdrop_pics.c engine/frontend/app/backdrop_mask.c)
  target_include_directories(app_dmca_vortex PRIVATE engine/frontend/app)
  target_link_libraries(app_dmca_vortex PRIVATE smfrontend smrender)
  add_test(NAME app_dmca_vortex COMMAND app_dmca_vortex)
  set_tests_properties(app_dmca_vortex PROPERTIES TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME app_backdrop_melee COMMAND backdropshot --test melee:menu)
  set_tests_properties(app_backdrop_melee PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME app_backdrop_ultimate COMMAND backdropshot --test ultimate:css_flame --size 960x540 --own-mask)   # (PB-BD-ULT's check, through --test)
  set_tests_properties(app_backdrop_ultimate PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME app_backdrop_ultimate_css COMMAND backdropshot --test ultimate:css --size 960x540)   # (the whole select backdrop)
  set_tests_properties(app_backdrop_ultimate_css PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME app_backdrop_ultimate_smash COMMAND backdropshot --test ultimate:smash_tri --size 960x540)   # (the Smash mode's triangles)
  set_tests_properties(app_backdrop_ultimate_smash PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  if(SM_GPU)   # the two flames under SDL_GPU (the app's renderer; the tests above are GL's): PB-W-FLAMEGPU
    add_test(NAME app_backdrop_sm4sh_gpu COMMAND backdropshot --test sm4sh:css_flame --size 960x540)
    add_test(NAME app_backdrop_ultimate_gpu COMMAND backdropshot --test ultimate:css_flame --size 960x540)
    add_test(NAME app_backdrop_ultimate_gpu_mask COMMAND backdropshot --test ultimate:css_flame --size 960x540 --own-mask)
    add_test(NAME app_backdrop_ultimate_smash_gpu COMMAND backdropshot --test ultimate:smash_tri --size 960x540)
    add_test(NAME app_backdrop_sm4sh_sky_gpu COMMAND backdropshot --test sm4sh:css_sky --size 960x540)
    add_test(NAME app_backdrop_sm4sh_css_gpu COMMAND backdropshot --test sm4sh:css --size 960x540)
    set_tests_properties(app_backdrop_sm4sh_sky_gpu app_backdrop_sm4sh_css_gpu app_backdrop_sm4sh_gpu app_backdrop_ultimate_gpu app_backdrop_ultimate_gpu_mask app_backdrop_ultimate_smash_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120
                         ENVIRONMENT "SDL_AUDIO_DRIVER=dummy;SM_GFX=gpu")
  endif()
  # The same for the Brawl models, stages and art (engine/frontend/tools/brawlshot.c).
  add_executable(brawlshot engine/frontend/tools/brawlshot.c engine/frontend/app/models.c engine/frontend/app/importer.c engine/frontend/app/assetjobs.c)
  target_include_directories(brawlshot PRIVATE engine/frontend/app)
  target_link_libraries(brawlshot PRIVATE smfrontend smrender)
  # Render the Brawl boot intro through its SCN0 cameras (engine/frontend/tools/brawlintroshot.c).
  add_executable(brawlintroshot engine/frontend/tools/brawlintroshot.c)
  target_include_directories(brawlintroshot PRIVATE engine/frontend/app/css)   # stb_image (--ult-cast reads PNGs)
  target_link_libraries(brawlintroshot PRIVATE smfrontend smrender)
  # The asset catalogue headless (engine/frontend/tools/assetshot.c, asset.h): list, shots, thumbnails, and the lookup-and-draw
  # test (one Melee backdrop layer drawn by id); SKIPs without the disc.
  add_executable(assetshot engine/frontend/tools/assetshot.c engine/frontend/app/asset_melee.c engine/frontend/app/asset_melee_fx.c engine/frontend/app/assetthumb.c
                 engine/frontend/app/trophy_melee.c engine/frontend/app/asset_brawl.c engine/frontend/app/asset_brawl_fx.c engine/frontend/app/trophy_brawl.c
                 engine/frontend/app/asset_sm4sh.c engine/frontend/app/asset_ult.c)
  target_include_directories(assetshot PRIVATE engine/frontend/app)
  target_link_libraries(assetshot PRIVATE smfrontend smrender meleefx brawlfx ultimatefx sm4shfx)
  add_test(NAME app_asset_draw COMMAND assetshot --test)
  set_tests_properties(app_asset_draw PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # Melee effects replayed by id through AssetProvider.effect_replay (a hit spark, Fox's blaster shot, a stage's particles):
  # something plays and a frame drawn twice is the same picture; SKIPs without the disc.
  add_test(NAME app_asset_effects COMMAND assetshot --test-effects)
  set_tests_properties(app_asset_effects PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # Brawl's: a hit spark (ef_common 1), Fox's blaster shot (ef_fox 11) and a Final Destination stage effect replayed through brawl_vfx
  add_test(NAME app_asset_effects_brawl COMMAND assetshot --game brawl --test-effects)
  set_tests_properties(app_asset_effects_brawl PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME app_asset_draw_brawl COMMAND assetshot --game brawl --test)   # (Brawl's: Final Destination's stage by id)
  set_tests_properties(app_asset_draw_brawl PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # The same for Smash 4 (Final Destination's main platform by id); SKIPs without the image.
  add_test(NAME app_asset_draw_sm4sh COMMAND assetshot --test --game sm4sh)
  set_tests_properties(app_asset_draw_sm4sh PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # The same for Ultimate: one stage set (Final Destination's ring) looked up by id and drawn; SKIPs without data.arc
  add_test(NAME app_asset_draw_ult COMMAND assetshot --game ultimate --test)
  set_tests_properties(app_asset_draw_ult PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME app_asset_effects_ultimate COMMAND assetshot --game ultimate --test-effects)   # (ef_common's hit, Mario's fireball, Final Destination's swirl replayed)
  set_tests_properties(app_asset_effects_ultimate PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # The asset registry, the id scheme and the trophy wrapper with stand-in providers (engine/frontend/app/tests/asset.c): no game data.
  add_executable(app_asset engine/frontend/app/tests/asset.c)
  target_include_directories(app_asset PRIVATE engine/frontend/app)
  target_link_libraries(app_asset PRIVATE smfrontend smrender)
  add_test(NAME app_asset COMMAND app_asset)
  # Brawl's trophies through their provider, one PNG each (engine/frontend/tools/brawltrophyshot.c).
  add_executable(brawltrophyshot engine/frontend/tools/brawltrophyshot.c engine/frontend/app/trophy_brawl.c)
  target_include_directories(brawltrophyshot PRIVATE engine/frontend/app)
  target_link_libraries(brawltrophyshot PRIVATE smfrontend smrender)
  add_executable(app_trophy_brawl engine/frontend/app/tests/trophy_brawl.c engine/frontend/app/trophy_brawl.c)   # the provider's count / info / find (skips without the game folder)
  target_include_directories(app_trophy_brawl PRIVATE engine/frontend/app)
  target_link_libraries(app_trophy_brawl PRIVATE smfrontend smrender)
  add_test(NAME app_trophy_brawl COMMAND app_trophy_brawl)
  set_tests_properties(app_trophy_brawl PROPERTIES SKIP_RETURN_CODE 77)
  add_test(NAME app_backdrop_brawl_css COMMAND backdropshot --test brawl:css)   # (PB-BD-BRAWL's check, through PB-BD-MELEE's --test)
  set_tests_properties(app_backdrop_brawl_css PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME app_backdrop_brawl_subspace COMMAND backdropshot --test brawl:subspace --size 960x540)   # (the Subspace theme's backdrop)
  set_tests_properties(app_backdrop_brawl_subspace PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  add_test(NAME app_backdrop_ssb64_css COMMAND backdropshot --test ssb64:css --size 960x540 --still)   # (the SSB64 theme's backdrop)
  set_tests_properties(app_backdrop_ssb64_css PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  # The same for the Ultimate models, stage, art and a sim-driven match (engine/frontend/tools/ultshot.c).
  add_executable(ultshot engine/frontend/tools/ultshot.c engine/frontend/app/models.c engine/frontend/app/importer.c engine/frontend/app/assetjobs.c)
  target_include_directories(ultshot PRIVATE engine/frontend/app)
  target_link_libraries(ultshot PRIVATE smfrontend smrender)
  # The character select's portraits derived from the full-body renders: contact sheets, the registration
  # report, timings and the select screen with its portrait effects (engine/frontend/tools/cssportraits.c).
  add_executable(cssportraits engine/frontend/tools/cssportraits.c engine/frontend/app/models.c engine/frontend/app/importer.c
                 engine/frontend/app/assetjobs.c)
  target_include_directories(cssportraits PRIVATE engine/frontend/app)
  target_link_libraries(cssportraits PRIVATE smfrontend smrender)
  # The same for Smash 4 (engine/frontend/tools/sm4shshot.c).
  if(TARGET sm4shrender)
    add_executable(sm4shshot engine/frontend/tools/sm4shshot.c engine/frontend/app/models.c engine/frontend/app/importer.c engine/frontend/app/assetjobs.c)
    target_include_directories(sm4shshot PRIVATE engine/frontend/app)
    target_link_libraries(sm4shshot PRIVATE smfrontend smrender)
    # The trophy provider drawn headless into contact sheets (engine/frontend/tools/sm4shtrophyshot.c).
    add_executable(sm4shtrophyshot engine/frontend/tools/sm4shtrophyshot.c engine/frontend/app/trophy_sm4sh.c)
    target_include_directories(sm4shtrophyshot PRIVATE engine/frontend/app)
    target_link_libraries(sm4shtrophyshot PRIVATE smfrontend smrender)
    # Its list, text and model import (engine/frontend/app/tests/trophy_sm4sh.c); SKIPs the image part without game data.
    add_executable(app_trophy_sm4sh engine/frontend/app/tests/trophy_sm4sh.c engine/frontend/app/trophy_sm4sh.c)
    target_include_directories(app_trophy_sm4sh PRIVATE engine/frontend/app)
    target_link_libraries(app_trophy_sm4sh PRIVATE smfrontend smrender)
    add_test(NAME app_trophy_sm4sh COMMAND app_trophy_sm4sh)
    # The character select's fighter panel and the background importer: contact sheets and timings
    # (engine/frontend/tools/csspanelshot.c).
    add_executable(csspanelshot engine/frontend/tools/csspanelshot.c engine/frontend/app/models.c engine/frontend/app/importer.c
                   engine/frontend/app/assetjobs.c)
    target_include_directories(csspanelshot PRIVATE engine/frontend/app)
    target_link_libraries(csspanelshot PRIVATE smfrontend smrender)
    # The baked portraits (prototype, research/ui/baked_portraits.md): every game's fighters baked from their models
    # into layers in the import cache, and the comparison sheets' pieces (engine/frontend/tools/portraitbake.c).
    set(SM_BAKE_SRC engine/frontend/tools/portraitbake.c engine/frontend/app/models.c engine/frontend/app/importer.c
                   engine/frontend/app/assetjobs.c engine/frontend/app/css/look.c engine/frontend/app/css/bg_params.c
                   engine/frontend/app/vicfx.c engine/frontend/app/vicfx_melee.c engine/frontend/app/progset.c)
    if(ANDROID)   # its own library, run by BakeActivity in a second process
      add_library(portraitbake SHARED ${SM_BAKE_SRC} engine/frontend/tools/android_bake.c)
      set_source_files_properties(engine/frontend/tools/portraitbake.c PROPERTIES COMPILE_DEFINITIONS main=SDL_main)
    else()
      add_executable(portraitbake ${SM_BAKE_SRC})
    endif()
    target_include_directories(portraitbake PRIVATE engine/frontend/app engine/frontend/app/css engine/frontend/ui)
    target_sources(portraitbake PRIVATE engine/frontend/app/vicfx_ult.c)   # (Ultimate's victory effects' backend and its effect layer)
    target_link_libraries(portraitbake PRIVATE ultimatefx)
    # (the still's own effects: vicfx.h over the victory effects' index, smuisound's, and Melee's effect layer)
    target_link_libraries(portraitbake PRIVATE smfrontend smrender meleefx smuisound)
    target_sources(portraitbake PRIVATE engine/frontend/app/vicfx_brawl.c)   # (Brawl's victory effects backend)
    target_link_libraries(portraitbake PRIVATE brawlfx)

    target_sources(portraitbake PRIVATE engine/frontend/app/vicfx_ssb64.c)   # (SSB64's backend)
    target_link_libraries(portraitbake PRIVATE ssb64fx)

    target_sources(portraitbake PRIVATE engine/frontend/app/vicfx_sm4sh.c)   # (Smash 4's effect layer: sm4shfx, through smuisound)
    # (the themed variant, --theme-props: suitdraw.h's suits and sunglasses over the studio's per-game backends)
    target_sources(portraitbake PRIVATE engine/frontend/app/suitdraw.c engine/frontend/app/suit.c engine/frontend/app/eyeline.c engine/frontend/app/decalbox.c
                   engine/frontend/tools/partner_stub.c engine/frontend/app/studio_games.c engine/frontend/app/studio_ult.c)
  endif()
  if(SM_IMGUI_DIR AND EXISTS "${SM_IMGUI_DIR}/imgui.h")
    add_library(sm_imgui STATIC
      ${SM_IMGUI_DIR}/imgui.cpp ${SM_IMGUI_DIR}/imgui_draw.cpp ${SM_IMGUI_DIR}/imgui_tables.cpp
      ${SM_IMGUI_DIR}/imgui_widgets.cpp ${SM_IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
      ${SM_IMGUI_DIR}/backends/imgui_impl_opengl3.cpp)
    if(SM_GPU)
      target_sources(sm_imgui PRIVATE ${SM_IMGUI_DIR}/backends/imgui_impl_sdlgpu3.cpp)   # gpu mode's renderer backend (imgui_ui.cpp)
    endif()
    # Third-party: system includes and no warnings, so -Wall stays about our code.
    target_include_directories(sm_imgui SYSTEM PUBLIC ${SM_IMGUI_DIR} ${SM_IMGUI_DIR}/backends)
    target_compile_options(sm_imgui PRIVATE -w)
    target_link_libraries(sm_imgui PUBLIC SDL3::SDL3)
    target_link_libraries(smashengine PRIVATE sm_imgui)
    target_compile_definitions(smashengine PRIVATE SM_IMGUI=1)
  else()
    message(STATUS "Dear ImGui not found at '${SM_IMGUI_DIR}'; building without the inspector")
  endif()
  # The GL-to-Vulkan GLSL rewrite (render/gfx_dialect.c) on its own: a pure string transform, tested without a GPU.
  add_executable(render_gfx_dialect engine/render/gputests/dialect.c engine/render/gfx_dialect.c)
  target_include_directories(render_gfx_dialect PRIVATE engine/render)
  add_test(NAME render_gfx_dialect COMMAND render_gfx_dialect)
  # The model pass's program sources (the shared one, specialised ones over every stage input) through tools/dev/glsl_index_check.py:
  # no constant array index out of range once a specialisation's constants are folded, in taken branches or not (NVIDIA's
  # "error C1068" link failure). SKIPs (77) without glslangValidator / spirv-opt / spirv-dis.
  add_executable(render_mesh_spec_src engine/render/gputests/spec_src.c)
  target_link_libraries(render_mesh_spec_src PRIVATE smrender)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME render_mesh_spec_index COMMAND sh -c "rm -rf \"$1\" && mkdir -p \"$1\" && \"$2\" \"$1\" && \"$3\" \"$4\" \"$1\""
             sh ${CMAKE_BINARY_DIR}/mesh_spec_src $<TARGET_FILE:render_mesh_spec_src> ${Python3_EXECUTABLE}
             ${CMAKE_SOURCE_DIR}/tools/dev/glsl_index_check.py)
    set_tests_properties(render_mesh_spec_index PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
  endif()
  if(SM_GPU)
    # The SDL_GPU backend, headless: a device with no window, the shader chain, pipelines with blend / depth / bias, exact
    # pixel readback, the upload budget, the shader disk cache (render/gputests/gpu.c). SKIPs (77) without a GPU device.
    add_executable(render_gfx_gpu engine/render/gputests/gpu.c)
    target_link_libraries(render_gfx_gpu PRIVATE smrender SDL3::SDL3)
    add_test(NAME render_gfx_gpu COMMAND render_gfx_gpu ${CMAKE_BINARY_DIR}/gfx_gpu_cache)
    set_tests_properties(render_gfx_gpu PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu TIMEOUT 300
                         ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    # The 2D renderers on the gpu backend (phase 2a): ui_render, ddraw, imgarray, the vertex ring and pass splits, a scissor;
    # exact pixel compare (render/gputests/gpu2d.c).
    add_executable(render_gfx_gpu2d engine/render/gputests/gpu2d.c)
    target_link_libraries(render_gfx_gpu2d PRIVATE smrender SDL3::SDL3)
    add_test(NAME render_gfx_gpu2d COMMAND render_gfx_gpu2d ${CMAKE_BINARY_DIR}/gfx_gpu2d_cache)
    set_tests_properties(render_gfx_gpu2d PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu TIMEOUT 300
                         ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    # The model pass on the gpu backend (phase 4): shared vs specialised programs, state, skinning, capture, sampled targets, the cache
    # (render/gputests/mesh.c).
    add_executable(render_gfx_gpu_mesh engine/render/gputests/mesh.c)
    target_link_libraries(render_gfx_gpu_mesh PRIVATE smrender SDL3::SDL3)
    add_test(NAME render_gfx_gpu_mesh COMMAND render_gfx_gpu_mesh ${CMAKE_BINARY_DIR}/gfx_gpu_mesh_cache)
    set_tests_properties(render_gfx_gpu_mesh PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    # The effects pass on the gpu backend (phase 3): every blend, the alpha test, depth test / write, a pass without depth, the mask, the
    # frame-buffer refraction, wraps, a pass split; exact pixels (render/gputests/vfx.c).
    add_executable(render_gfx_vfx engine/render/gputests/vfx.c)
    target_link_libraries(render_gfx_vfx PRIVATE smrender SDL3::SDL3)
    add_test(NAME render_gfx_vfx COMMAND render_gfx_vfx ${CMAKE_BINARY_DIR}/gfx_vfx_cache)
    set_tests_properties(render_gfx_vfx PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
    # The character select's gpu plumbing (phase 2b): the canvas, a flipped target sampled, blends, the stall-free readback, a copy in a
    # pass, mips (app/tests/gpu2b.c, with app/css/cssgpu.c).
    add_executable(app_gpu2b engine/frontend/app/tests/gpu2b.c engine/frontend/app/css/cssgpu.c)
    target_include_directories(app_gpu2b PRIVATE engine/frontend/app/css engine/render)
    target_link_libraries(app_gpu2b PRIVATE smrender SDL3::SDL3)
    add_test(NAME app_gpu2b COMMAND app_gpu2b ${CMAKE_BINARY_DIR}/gfx_gpu2b_cache)
    set_tests_properties(app_gpu2b PROPERTIES SKIP_RETURN_CODE 77 LABELS gpu TIMEOUT 300 ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
  endif()
  # The pad router (tools/padrouter, docs/PLAYTEST.md): owns the GameCube adapter (SDL's hid API) and routes it to
  # our app, the emulators' DSU clients and the N64 plugin. A Mac/Linux tool (POSIX sockets and threads). It and the playtest
  # launcher below are developer tools: a build without SM_DEV_TOOLS has neither (nor their tests), and its app opens no
  # socket for the router (app/prclient.c; research/release/network_ffmpeg_audit.md).
  if(NOT WIN32 AND SM_DEV_TOOLS)
    add_executable(padrouter tools/padrouter/padrouter.c)
    target_link_libraries(padrouter PRIVATE smfrontend SDL3::SDL3)
    # The tick lock (docs/PLAYTEST.md §10): a stand-in for one side of a verify session on the real client, and the test
    # that runs two of them (different clocks, start times, stalls) against the router's --fake pads and checks that
    # both consumed the router's table, tick for tick; plain (no game images, headless, a minute)
    add_executable(padlock_client tools/padrouter/padlock_client.c)
    target_link_libraries(padlock_client PRIVATE smfrontend)
    if(Python3_Interpreter_FOUND)
      add_test(NAME tools_ticklock COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_ticklock.py
               $<TARGET_FILE:padrouter> $<TARGET_FILE:padlock_client>)
      set_tests_properties(tools_ticklock PROPERTIES TIMEOUT 300)
    endif()
    # The emulator's CPU in a verify session (docs/PLAYTEST.md §2): Melee in Dolphin's no-GUI build (no window, no
    # sound) with its CPU idle, then toggled by the router's CPU commands (about 40 s; skipped without the game image)
    if(Python3_Interpreter_FOUND)
      add_test(NAME tools_emu_cpu_idle COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_cpu_idle.py
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_emu_cpu_idle PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 300)
      # The router's place command (docs/PLAYTEST.md "place"): Melee's fighters go to their marks and stand (about 60 s)
      add_test(NAME tools_emu_place COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_place.py
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_emu_place PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 300)
      add_test(NAME tools_emu_place_brawl COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_place.py --game brawl
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_emu_place_brawl PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 600)
      # a place leaves the status request queue as the game would: Egg Lay's escape, Samus's Bomb and Pit's Wings after it (30 s)
      add_test(NAME tools_emu_place_brawl_specials COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_place.py --game brawl-specials)
      set_tests_properties(tools_emu_place_brawl_specials PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 300)
      # Ultimate (Eden slot, offscreen: no window): the router's place in a play session through emu_match.py's subscription
      # (about 80 s), and tick-exact places out of grabs, Egg Lay, a ledge, a tether, Link's bow and bomb, the air and a hitlag,
      # with the moves after them and our app's place against the game's (six Eden boots, about 2 minutes)
      add_test(NAME tools_emu_place_ultimate COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_place.py --game ultimate
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_emu_place_ultimate PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 600)
      add_test(NAME tools_emu_place_ultimate_specials COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_place.py --game ultimate-specials)
      set_tests_properties(tools_emu_place_ultimate_specials PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 900)
      # The router's speed, pause and step (docs/PLAYTEST.md "Speed, pause and step"): the C-stick combos, the stream and the CLI
      # on a scripted pad (plain, 8 s); our app paced by --speed-at (rates, pause, exact steps; headless, 25 s, skipped without
      # the Melee image); and each emulator throttled, paused and stepped (ticks per second at each speed, the tick counter
      # stopping, exactly N ticks per step; several minutes each, label emulator)
      add_test(NAME tools_padrouter_speed COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_padrouter_speed.py
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_padrouter_speed PROPERTIES TIMEOUT 120)
      # The router's rotation command (docs/PLAYTEST.md "Rotating the opponents"): the C-stick's upper diagonals, the stream, the CLI
      # and our app's keys on a scripted pad (plain, 6 s); our app restarting its match with the next three (headless, skipped
      # without the Melee image)
      add_test(NAME tools_padrouter_rotate COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_padrouter_rotate.py
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_padrouter_rotate PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
      add_test(NAME tools_app_rotate COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_rotate.py $<TARGET_FILE:smashengine>
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_app_rotate PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      # The controls screen (research/ui/controls_plan.md §5, app/ctlscreen.h) driven headless through the shell's UI driver
      # (--shell-nav): profiles made, copied, renamed and deleted, a game tab's overrides, their reset and copy, every tab captured
      # (a temporary settings folder, no game data; about 15 s)
      # The device screen's controller capture (app/shell.c, shellcap.h) driven headless with a made-up pad (about 10 s)
      add_test(NAME tools_app_device COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_device.py $<TARGET_FILE:smashengine>)
      # No compiled-in developer location (engine/core/sm_imagepath.h, sm_cache.h): headless with every game variable, $SM_GAMEDATA_DIR
      # and $SM_CACHE_DIR unset and an empty library, every game is reported not found and nothing names a developer path (about 2 s)
      add_test(NAME tools_app_nodefaults COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_nodefaults.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_nodefaults PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
      # Quitting with a session open (the character select, a fighter picked, mid-transition, a match): exit 0, no crash at teardown
      # (2026-12-27's report: the audio freed before the session called its hook). Build with -fsanitize=address to catch a use after
      # free there; a plain build checks the exit only. SSB64's data, headless, a fresh cache folder (about 30 s; skips without it)
      add_test(NAME tools_app_quit COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_quit.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_quit PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      # Game files and cache files going missing (FRONTEND "Game files and cache files going missing"): Melee's image gone or cut short at
      # start, its reads failing at the character select and back again (tools/dev/iofault.c, an interposer that fails a path's opens and
      # reads once a trigger file exists), the cache's files cut short or emptied. Skipped without $MELEE_ISO (each under 30 s).
      if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_library(iofault SHARED tools/dev/iofault.c)   # (SHARED: a macOS bundle (MODULE) can't be inserted)
        if(NOT APPLE)
          target_link_libraries(iofault PRIVATE dl)
        endif()
      endif()
      foreach(c startup-missing startup-corrupt midmatch-missing cache-damaged)
        string(REPLACE "-" "_" n ${c})
        add_test(NAME tools_app_missing_${n} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_missing_data.py ${c}
                 $<TARGET_FILE:smashengine> $<$<TARGET_EXISTS:iofault>:$<TARGET_FILE:iofault>>)
        set_tests_properties(tools_app_missing_${n} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
      endforeach()
      # SETTINGS > FOLDERS > STORAGE (app/storage.h, FRONTEND "Storage"): a few Melee bakes at LARGE, the size switched to MEDIUM and
      # re-baked in the background (one copy per item left, the size settled), then RE-RENDER MELEE confirmed in the page's box and
      # baked again. Headless, its own settings and cache; skipped without $MELEE_ISO (about 80 s)
      if(TARGET portraitbake)
        add_test(NAME tools_app_storage COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_storage.py $<TARGET_FILE:smashengine>
                 $<TARGET_FILE:portraitbake>)
        set_tests_properties(tools_app_storage PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
        # Ultimate's Miis: `portraitbake --games ultimate` (the app's background bake) opens Smash 4 too, so the Miis' bakes are keyed
        # as the app (both games open) looks them up (FRONTEND §5.32). Its own scratch cache; skipped without $ULT_ARC and $SM4SH_WUA
        add_test(NAME tools_mii_keys COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_mii_keys.py $<TARGET_FILE:portraitbake>)
        set_tests_properties(tools_mii_keys PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      endif()
      add_test(NAME tools_flow_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/flow_check.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_flow_check PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      # A weird theme's straight start (no stage select) after a room left at its stage select: no frame of the old stage select, and
      # the select screen's view never back over the match's countdown once its reveal is over (Melee; about 15 s)
      add_test(NAME tools_mode_flow_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/mode_flow_check.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_mode_flow_check PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      set_tests_properties(tools_app_device PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      add_test(NAME tools_app_controls COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_controls.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_controls PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      # The select screen's controls pages (app/ctlroom.h): the players' profiles and the room input rules driven headless, then a
      # local SSB64 session where a pick made over the select screen reaches the session's state as its stream's frames
      # (a temporary settings folder; the session part skipped without SSB64's data; about 6 s)
      add_test(NAME tools_app_roomui COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_roomui.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_roomui PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      # HOME's day and night buttons, the theme rotation under them and the first night's popup (app/daynight.h): the popup once,
      # the night-only theme listed only at night, the rotation's settings kept, a local SSB64 session taking the rotation from its
      # stream's frame (a temporary settings and themes folder; the session part skipped without SSB64's data; about 10 s)
      add_test(NAME tools_app_daynight COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_daynight.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_daynight PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      # The prop studio (FRONTEND.md "The prop studio"): glasses and decal tee edits scripted on SSB64's Mario, saved into scratch copies of
      # data/anchors and data/suits, loaded back; a generated stand-in picture. SKIPs without SSB64's data; about 10 s.
      add_test(NAME tools_app_propstudio COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_propstudio.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_propstudio PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      add_test(NAME tools_padrouter_sound COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_padrouter_sound.py
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_padrouter_sound PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
      add_test(NAME tools_eden_mute COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_eden_mute.py $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_eden_mute PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 900)
      add_test(NAME tools_emu_mute_ssb64 COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_mute_ssb64.py $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_emu_mute_ssb64 PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 600)
      add_test(NAME tools_app_speed COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_speed.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_speed PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 400)
      # The playtest notes (docs/PLAYTEST.md "Voice notes", app/notes.h): an Ultimate and a Melee match recorded headless, a
      # voice note fed from whisper.cpp's sample WAV on a scripted key hold, a pause-menu quit, the folder, the transcript
      # and a replay reaching the note's tick with its checksum (skipped without the games or the sample; about 2 min)
      if(SM_PLAYTEST_NOTES)
        add_test(NAME tools_app_notes COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_notes.py $<TARGET_FILE:smashengine>)
        set_tests_properties(tools_app_notes PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      endif()
      # The MLG theme's narrator (Daniel) in a quick match of each game: every countdown call by it, none by the games' announcers; with the
      # clips missing the games' own speak. SKIPs without the Daniel clips (tools/voice/render_voice.py) or a game's data; about 40 s.
      add_test(NAME tools_app_narrator COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_narrator.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_narrator PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      # The night victory screen holds the games' sounds off (FRONTEND.md "The games' sounds held off"): a night match of a fighter of each game
      # (Ridley and Charizard among them) decided for P1, its pad scripted on the screen: no game voice starts there, the render (song left out) is
      # silent, the song still plays; with the hold switched off the same scenario is heard. SKIPs games without data; about 30 s.
      add_test(NAME tools_app_night_mute COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_night_mute.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_night_mute PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      # A weird theme's [stage_mod] sfx_pitch (data/themes/README.md "Weird themes"): WEEB TRASH's set stage in each game, the same CPU match with
      # the key and without ($SM_SFX_PITCH=1): every game voice at rate 0.8, the narrator's at 1, the games' sounds' spectral centroid and zero
      # crossings lower, the music alone the same render. Offline renders only; SKIPs games without data; a few minutes.
      add_test(NAME tools_app_sfx_pitch COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_sfx_pitch.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_sfx_pitch PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1200)
      # Smash 4 Bayonetta's Witch Time on SSB64 Pikachu (trailer shot 8's script): his clock asked at a world point on his side, drawn
      # through the whole slow (past her own clock's end), its hand once round; again with the trailer's `param` lengthening the slow.
      # SKIPs without SSB64's and Smash 4's data; about 30 s.
      add_test(NAME tools_app_witch_clock COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_witch_clock.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_witch_clock PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      # A room that switches its theme (at the character select, the stage select, the victory screen) shows what a room started on the new
      # theme shows: every theme-derived value of the frame ($SM_THEME_STATE) the same in both (FRONTEND "The theme switch"). Live --bot-room
      # rooms, dummy audio; SKIPs without the binary; about 40 s.
      add_test(NAME tools_app_theme_switch COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_theme_switch.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_theme_switch PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      # The Rhythm Game's sound in a Melee match: no music but the chart's song (a library song drawn for the stage stays hushed), the fighters'
      # sounds at studio.toml fighter_sfx_gain (3 dB under 1.0 by default). Synthetic tones only; SKIPs without Melee's data; about 15 s.
      add_test(NAME tools_app_rhythm_audio COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_rhythm_audio.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_rhythm_audio PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      add_test(NAME tools_app_rhythm_pause COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_rhythm_pause.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_rhythm_pause PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      add_test(NAME tools_app_mute COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_mute.py $<TARGET_FILE:smashengine>
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_app_mute PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      # A load doesn't starve the sound (audioown.h): a Melee quick match with 150 ms stalls inside an away section, the device's output
      # (SDL's disk driver) without a silent gap and no underrun, where the old push model ($SM_AUDIO_RESCUE=0) has them; an Ultimate (else
      # Melee) match load without an underrun. Live, headless, nothing audible; SKIPs without Melee's data; about a minute. Serial: a
      # starved CPU would starve the device's thread too.
      add_test(NAME tools_app_audio_load COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_audio_load.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_audio_load PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)
      # A warm launch reads no theme file for its hash and finds the room background's flames made (research/perf/launch.md;
      # $SM_LAUNCH_PROBE=menu twice on a fresh cache; headless, nothing audible, no game data; about 5 s)
      add_test(NAME tools_app_launch COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_launch.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_launch PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
      # A --quick --screenshot of a match in each game whose data opens shows the match, not the loading screen (headless;
      # games without data skipped; about 15 s)
      add_test(NAME tools_app_quickshot COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_quickshot.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_quickshot PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
      # A --record of a quick match with a CPU player (--cpus 2) replays with --replay, every tick's checksum the recorded one to the
      # end, in each game whose data opens; Melee also without CPUs (docs/PLAYTEST.md §6 "CPU players in a recording"; headless,
      # nothing audible; games without data skipped; about 15 s a game)
      add_test(NAME tools_app_replay_cpu COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_replay_cpu.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_replay_cpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      # Half n Half's second bodies play their own game's effects on other games' stages (research/crossgame.md §18.13; headless,
      # nothing audible; cases whose games don't open skipped; about 10 s)
      add_test(NAME tools_app_split_fx COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_app_split_fx.py $<TARGET_FILE:smashengine>)
      set_tests_properties(tools_app_split_fx PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
      foreach(g melee brawl ssb64)
        add_test(NAME tools_emu_speed_${g} COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_speed.py --game ${g}
                 $<TARGET_FILE:padrouter>)
        set_tests_properties(tools_emu_speed_${g} PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 900)
      endforeach()
      # Verify sessions' fast boot (docs/PLAYTEST.md §1): Melee and Brawl reach the match within a bound and then run
      # at speed 1.0; Brawl's save is made headless first (about 20 s; skipped without the game images)
      add_test(NAME tools_emu_fast_boot COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_fast_boot.py)
      set_tests_properties(tools_emu_fast_boot PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 300)
      # SSB64 in mupen64plus boots into the match (docs/PLAYTEST.md §8): Final Destination with 10 stocks and 10
      # minutes, the padrouter plugin, and a headless `smdev verify --no-engine` session (about 15 s; skipped without
      # the ROM)
      add_test(NAME tools_emu_ssb64_boot COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_ssb64_boot.py
               $<TARGET_FILE:padrouter>)
      set_tests_properties(tools_emu_ssb64_boot PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 300)
      # The tick lock with the real games (docs/PLAYTEST.md §10): SSB64, Melee and Brawl each in a headless verify session
      # with our app, a scripted --fake pad, both sides' logs compared with the router's table (several minutes; skipped
      # without the game images, the emulators or smashengine)
      add_test(NAME tools_emu_ticklock COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_ticklock.py)
      set_tests_properties(tools_emu_ticklock PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 1500)
      # The original game's music off keeps its effects (docs/PLAYTEST.md §1): SSB64, Melee and Brawl headless, a match
      # captured with --music on and off (SDL disk audio / Dolphin's DSP dump, nothing audible), compared by RMS per
      # second (about 4 minutes; skipped without the game images)
      add_test(NAME tools_emu_music COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_emu_music.py)
      set_tests_properties(tools_emu_music PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 900)
    endif()
    # The playtest launcher (tools/playtest, docs/PLAYTEST.md §9): a Dear ImGui window in front of `smdev verify` that
    # starts a session (or a queue: one fighter through several games), lays the windows out and shows the router live.
    if(TARGET sm_imgui)
      add_executable(playtest tools/playtest/playtest.cpp tools/playtest/plan.c)
      target_include_directories(playtest PRIVATE tools/playtest)
      target_link_libraries(playtest PRIVATE smfrontend sm_imgui SDL3::SDL3 OpenGL::GL)
      target_compile_definitions(playtest PRIVATE PT_TOOLS_ROOT="${CMAKE_SOURCE_DIR}" GL_SILENCE_DEPRECATION=1)
      # Ultimate's warm pool through the launcher (docs/PLAYTEST.md "Warm pool"): a Melee session while the pool's one Eden
      # boots offscreen in a pool slot, Next fighter onto it, a quit and a crash while it is warm (no orphan, slots freed), a
      # warm item stopped before its boot, a crashed and a stalled boot relaunched (Next fighter onto the stalled one); never two
      # Edens at once; about five minutes, skipped without the images
      if(TARGET padrouter)
        add_test(NAME tools_eden_pool COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_eden_pool.py $<TARGET_FILE:playtest>)
        set_tests_properties(tools_eden_pool PROPERTIES SKIP_RETURN_CODE 77 LABELS emulator TIMEOUT 900)
      endif()
    endif()
  endif()
endif()

# --- Ultimate (Switch) game module + importer ---
# The archive (data.arc) is read through the Rust tool ultx (tools/import/ultimate; build it with
# cargo), which the importer runs as a child process; every format inside is parsed here in C.
file(GLOB ULTIMATE_SOURCES CONFIGURE_DEPENDS engine/games/ultimate/*.c)
list(FILTER ULTIMATE_SOURCES EXCLUDE REGEX "/(ultimatetool|ultimateimport|ultimatesim|ultmodeltool|ulteffecttool|ult_tex|ult_mdl|ult_model|ult_skin|ult_eff|ult_effmodel|ult_vfx|ult_hitdir|ult_assets|ult_assets_fx|ult_exefs|ult_swing|ult_bodyfx|ult_xmb|ult_vfx_(atk_smoke|burn|calib|cond|emitter_size|models|stun))\\.c$|/ult_audio[a-z0-9_]*\\.c$")
add_library(ultimate STATIC ${ULTIMATE_SOURCES})
target_include_directories(ultimate PUBLIC engine/games/ultimate)
target_link_libraries(ultimate PUBLIC smcore smshared)
if(UNIX AND NOT APPLE)
  target_link_libraries(ultimate PUBLIC m)   # importer-side quaternion/matrix math, not sim code
endif()
target_compile_definitions(ultimate PRIVATE SM_SOURCE_DIR="${SM_RUNTIME_SOURCE_DIR}")
foreach(tool ultimatetool ultimateimport ultimatesim)
  if(EXISTS "${CMAKE_SOURCE_DIR}/engine/games/ultimate/${tool}.c")
    add_executable(${tool} engine/games/ultimate/${tool}.c)
    target_link_libraries(${tool} PRIVATE ultimate)
    target_compile_definitions(${tool} PRIVATE SM_SOURCE_DIR="${SM_RUNTIME_SOURCE_DIR}")
  endif()
endforeach()
# Render-side importer (FRONTEND §3.5, §3.6): SSBH models (numdlb/numshb/numatb), nutexb and bntx
# textures, stages and the UI art from data.arc into the shared render model. Kept out of the sim
# library, like brawlrender.
add_library(ultimaterender STATIC engine/games/ultimate/ult_tex.c engine/games/ultimate/ult_mdl.c
            engine/games/ultimate/ult_model.c engine/games/ultimate/ult_effmodel.c engine/games/ultimate/ult_skin.c engine/games/ultimate/ult_eff.c engine/games/ultimate/ult_bodyfx.c
            engine/games/ultimate/ult_xmb.c engine/games/ultimate/ult_assets.c engine/games/ultimate/ult_assets_fx.c engine/games/ultimate/ult_exefs.c
            engine/games/ultimate/ult_swing.c)
target_include_directories(ultimaterender PUBLIC engine/render engine/games/ultimate)
target_link_libraries(ultimaterender PUBLIC ultimate rmodel)
if(UNIX AND NOT APPLE)
  target_link_libraries(ultimaterender PUBLIC m)   # render-side math, never sim code
endif()
add_executable(ultmodeltool engine/games/ultimate/ultmodeltool.c)
target_link_libraries(ultmodeltool PRIVATE ultimaterender)
# Ultimate's effects over the shared layer (ult_vfx.h): the game's own effect packages, drawn by the VFX layer.
add_library(ultimatefx STATIC engine/games/ultimate/ult_vfx.c engine/games/ultimate/ult_vfx_models.c engine/games/ultimate/ult_vfx_atk_smoke.c engine/games/ultimate/ult_vfx_burn.c engine/games/ultimate/ult_vfx_emitter_size.c engine/games/ultimate/ult_vfx_stun.c engine/games/ultimate/ult_vfx_calib.c)
target_link_libraries(ultimatefx PUBLIC ultimaterender smfx)
target_link_libraries(ultimatesim PRIVATE ultimatefx)   # --fx-out: the effect-script commands per tick (ult_vfx_life_log)
if(UNIX AND NOT APPLE)
  target_link_libraries(ultimatefx PUBLIC m)   # presentation code, never sim code
endif()
add_executable(ulteffecttool engine/games/ultimate/ulteffecttool.c)
target_link_libraries(ulteffecttool PRIVATE ultimaterender)
# Each engine/games/ultimate/tests/<name>.c is a standalone test program: build/ultimate_<name>.
file(GLOB ULTIMATE_TESTS CONFIGURE_DEPENDS engine/games/ultimate/tests/*.c)
foreach(t ${ULTIMATE_TESTS})
  get_filename_component(n ${t} NAME_WE)
  add_executable(ultimate_${n} ${t})
  target_link_libraries(ultimate_${n} PRIVATE ultimate)
  add_test(NAME ultimate_${n} COMMAND ultimate_${n})
endforeach()
# Ultimate's asset catalogue (tests/assets.c, ult_assets.h): counts, known roles, stable ids, model loads; SKIPs without data.arc
target_link_libraries(ultimate_assets PRIVATE ultimaterender)
set_tests_properties(ultimate_assets PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900)
# The curl-noise table from the user's own extracted executable (tests/exefs_curl.c, ult_exefs.h); SKIPs without $SM_ULT_EXEFS
target_link_libraries(ultimate_exefs_curl PRIVATE ultimaterender)
set_tests_properties(ultimate_exefs_curl PROPERTIES SKIP_RETURN_CODE 77)
# Fighters' metal_ mesh parts drawn at rest (tests/fighter_meshes.c, claim ult.model.metal-twin refuted); SKIPs without data.arc
target_link_libraries(ultimate_fighter_meshes PRIVATE ultimaterender)
set_tests_properties(ultimate_fighter_meshes PROPERTIES SKIP_RETURN_CODE 77)
# The articles' drawn models (tests/art_draw.c): the effects layer's weapon-model agents (ult_vfx_models.c)
target_link_libraries(ultimate_art_draw PRIVATE ultimatefx)
set_tests_properties(ultimate_stages64 PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)   # (PB-U-STG64: the SSB64 / Melee stages' LVDs and moving parts)
set_tests_properties(ultimate_lua_agents PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)   # (the interpreter's module cache over many fighters; skipped without the modules)
set_tests_properties(ultimate_wide PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)   # (the wide rule in the Ultimate sim, tests/wide.c; SKIPs without data.arc)
set_tests_properties(ultimate_stage_forms PROPERTIES SKIP_RETURN_CODE 77)   # (tests/stage_forms.c: SKIPs without data.arc)
set_tests_properties(ultimate_match_hash PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)   # (the same match built twice hashes the same; SKIPs without data.arc)
# PB-NOTES (2026-11-21): presentation fixes checked on ultimatesim's own sound and effect logs (skipped without ULTX and the traces)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
  add_test(NAME tools_ult_notes COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_ult_notes.py $<TARGET_FILE:ultimatesim>)
  set_tests_properties(tools_ult_notes PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
  # PB-CTL-CSTICK: the C-stick smash hold and C-stick modes of Melee, Brawl, Smash 4 and Ultimate (--input-opts; research/ui/controls_plan.md 3, 4)
  if(TARGET sm4shsim)
    add_test(NAME tools_cstick_opts COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_cstick_opts.py $<TARGET_FILE:meleesim>
             $<TARGET_FILE:brawlsim> $<TARGET_FILE:sm4shsim> $<TARGET_FILE:ultimatesim>)
    set_tests_properties(tools_cstick_opts PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
  endif()
  # PB-CTL-ULTIN: Ultimate's tap jump, stick sensitivity and A + B smash options (--input-opts; research/ui/controls_plan.md 4.5)
  add_test(NAME tools_ult_ctlin COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_ult_ctlin.py $<TARGET_FILE:ultimatesim>)
  set_tests_properties(tools_ult_ctlin PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
  # PB-U-BUG-LOOK: the effect adapter on the World's clock whatever tick the host hands it (ultimatesim --host-tick-offset); PB-W-UFX-TINT: the house's hit events too
  add_test(NAME tools_ult_host_clock COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_ult_host_clock.py $<TARGET_FILE:ultimatesim>)
  set_tests_properties(tools_ult_host_clock PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
  # PB-U-DRAWDIFF: the effect draw comparison's parsers, matching and discrepancy kinds on a synthetic pair (docs/porting/ult-effects/drawdiff.md)
  add_test(NAME tools_fxdrawdiff COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/gfxref/fxdrawdiff.py selftest)
  # PB-E-MT: format-level rules (docs/porting/ult-effects/FORMAT.md) checked on ultimatesim's trace
  add_test(NAME tools_ult_formats COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_ult_formats.py $<TARGET_FILE:ultimatesim>)
  set_tests_properties(tools_ult_formats PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
  # PB-U-TETHER3: the air tethers' rope against the recordings (the suite leaves the hanging place out)
  add_test(NAME tools_ult_tether COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_ult_tether.py $<TARGET_FILE:ultimatesim>)
  set_tests_properties(tools_ult_tether PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
  # PB-CTL-ULTBUF: Ultimate's buffer frames, hold buffer and short-hop macro (--input-opts) and the short-hop multiplier lab parameter (research/ui/controls_plan.md 4.5)
  add_test(NAME tools_ult_inopts COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/test_ult_inopts.py $<TARGET_FILE:ultimatesim>)
  set_tests_properties(tools_ult_inopts PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)
endif()

# --- every game's sound, presentation side (research/survey/audio.md) ---
# Each game's adapter over the shared mixer (engine/audio), kept out of its sim library like
# meleeaudio: engine/games/<game>/<prefix>_audio*.c. The frontend, its tests and the audio tests
# link them all through gameaudio.
foreach(g ssb64 brawl sm4sh ultimate)
  set(p ${g})
  if(g STREQUAL "ultimate")
    set(p ult)
  endif()
  file(GLOB ${g}_AUDIO_SOURCES CONFIGURE_DEPENDS engine/games/${g}/${p}_audio*.c)
  add_library(${g}audio STATIC ${${g}_AUDIO_SOURCES})
  target_link_libraries(${g}audio PUBLIC ${g} smaudio)
endforeach()
# Ultimate's stage sounds (ult_audio_stage.c) read the stage's world cycle and its sets' bones from the render-side loader
target_link_libraries(ultimateaudio PUBLIC ultimaterender)
# Ultimate's music is Opus (the Switch's wrapper around it): libopus, a system library (Homebrew).
find_path(OPUS_INCLUDE_DIR opus.h PATH_SUFFIXES opus HINTS /opt/homebrew/include /usr/local/include)
find_library(OPUS_LIBRARY NAMES opus HINTS /opt/homebrew/lib /usr/local/lib)
if(OPUS_INCLUDE_DIR AND OPUS_LIBRARY)
  target_include_directories(ultimateaudio PRIVATE ${OPUS_INCLUDE_DIR})
  target_link_libraries(ultimateaudio PUBLIC ${OPUS_LIBRARY})
  target_compile_definitions(ultimateaudio PRIVATE ULT_HAVE_OPUS=1)
  # (the UI themes' and the night pool's .opus files too: au_clip.c)
  target_include_directories(smaudio PRIVATE ${OPUS_INCLUDE_DIR})
  target_link_libraries(smaudio PUBLIC ${OPUS_LIBRARY})
  target_compile_definitions(smaudio PRIVATE AU_HAVE_OPUS=1)
else()
  message(STATUS "libopus not found; Ultimate's music stays silent")
endif()
add_library(gameaudio INTERFACE)
target_link_libraries(gameaudio INTERFACE meleeaudio ssb64audio brawlaudio sm4shaudio ultimateaudio)
if(APPLE)
  # each adapter repeats its game's library after the frontend's: harmless, but ld64 says so
  target_link_options(gameaudio INTERFACE LINKER:-no_warn_duplicate_libraries)
endif()
# The simulators' --sfx-out / --wav-out render their game's sound events offline, as meleesim does.
foreach(g ssb64 brawl sm4sh ultimate)
  set(sim ${g}sim)
  if(TARGET ${sim})
    target_link_libraries(${sim} PRIVATE ${g}audio)
    if(APPLE)
      target_link_options(${sim} PRIVATE LINKER:-no_warn_duplicate_libraries)
    endif()
  endif()
endforeach()

# The stage and music inventory's helper (tools/inventory: inventory.py runs it; FRONTEND §3.16): the engine's
# stage lists, the games' music decoded into preview clips (ffmpeg encodes them), never played. Not part of the app.
if(TARGET sm4shrender AND NOT WIN32)   # (a Mac tool: POSIX pipes and setenv)
  file(GLOB SMINV_SOURCES CONFIGURE_DEPENDS tools/inventory/sminv*.c)
  add_executable(sminv ${SMINV_SOURCES})
  target_include_directories(sminv PRIVATE tools/inventory engine/games/ssb64 engine/games/melee engine/games/brawl
                             engine/games/sm4sh engine/games/ultimate)
  target_link_libraries(sminv PRIVATE smfrontend smuiart gameaudio brawlrender meleerender ultimaterender sm4shrender)
endif()

# tools/inventory/artdec: official UI art decoded to PNGs for the inventory (the art stays outside the repo). Not part of
# the app.
if(TARGET sm4shrender)
  add_executable(artdec tools/inventory/artdec.c)
  target_link_libraries(artdec PRIVATE brawlrender meleerender ultimaterender sm4shrender)
endif()

target_sources(ultimatefx PRIVATE engine/games/ultimate/ult_vfx_cond.c)   # Ultimate effects round 31b
target_sources(ultimatefx PRIVATE engine/games/ultimate/ult_hitdir.c)   # PB-X-HITFX: the hit effects' frame (VfxHouseSetup.hit_rot, claim ult.vfx.hit-dir)
# Corneria and Jungle Japes (engine/games/melee/tests/stages2.c): collision, the Great Fox's drift and scrolling backgrounds, the Klaptrap's
# hitbox, the river's current, restore and resim byte-identical. SKIPs without the disc.
add_executable(melee_stages2 engine/games/melee/tests/stages2.c)
target_link_libraries(melee_stages2 PRIVATE melee)
add_test(NAME melee_stages2 COMMAND melee_stages2)

# A build without SM_DEV_TOOLS (FRONTEND "Developer tools and the release build") skips the tests that drive a developer tool or
# read a developer switch (the pad router and the rotate glue, the prop studio, --speed-at, the demo drivers' and the Rhythm
# Game bot's variables, the Ultimate interpreter's ULT_LUA runs, SM_PARAM_OVERRIDE, Smash 4's bytecode oracle): not run, not failed.
if(NOT SM_DEV_TOOLS)
  foreach(t tools_app_rotate tools_app_propstudio tools_app_speed tools_app_mute tools_app_rhythm_audio tools_app_rhythm_pause tools_app_split_fx
            tools_ult_notes tools_ult_tether tools_ult_inopts sm4sh_shf_oracle)
    if(TEST ${t})
      set_tests_properties(${t} PROPERTIES DISABLED TRUE)
    endif()
  endforeach()
endif()
