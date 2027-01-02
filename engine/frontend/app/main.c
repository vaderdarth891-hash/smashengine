// main.c — smashengine frontend: SDL3 window, fixed 60 Hz loop, local play and netplay
// (FRONTEND §3.8 M1, M3).
//
//   smashengine                                                         the shell (FRONTEND §3.10): no session
//   smashengine [--rom smash_64.z64] [--iso melee.iso] [--brawl-iso brawl_folder] [--sm4sh-wua smash.wua]
//               [--ult-arc data.arc] [--games ssb64,melee,brawl,sm4sh,ultimate]
//               [--data DIR] [--cache-dir DIR | --no-cache]
//               [--quick [--game G] [--fighter ID] [--game2 G] [--fighter2 ID] [--stage N|NAME] [--stage-game G] [--demo-fight]]
//               [--inspector] [--lab] [--settings] [--css-panel] [--css-fallback] [--css-bg PRESET] [--css-theme-look THEME_DIR] [--css-window BACKDROP]
//               [--screenshot out.png [--ticks N] [--audio-wav out.wav] [--frames-out F.mp4|F.mov|PREFIX --frames-from T --frames-to T]
//                [--trailer FILE] [--trailer-log FILE]] (a trailer shot's camera keys, places, shades and its per-tick log: trailer.h,
//                tools/trailer/trailer.py, FRONTEND.md "Trailer shots")
//               [--screenshot out.png [--ticks N] [--audio-wav out.wav]] [--headless | --show]   local play (a screenshot run is
//               headless unless --show: no window shown, never the focus, drawn offscreen; FRONTEND §3.5 "Headless runs")
//               [--pacing display|timer] [--interpolate 0|1] [--normalize-music 0|1] [--gpu-sync 0|1] [--frame-limiter 0|1] [--no-pads]
//               (FRONTEND §3.9)
//               [--stage-select] (with --quick: open the stage select instead of loading)
//               [--event ID] (every stage select has that special event: tabuu) [--event-screen ID] (with --quick: start on its screen)
//               [--event-match ID] (with --quick: start the event's own match, its screen skipped)
//               [--stage-list FILE | --no-stage-list] [--sss-classic]   the stage select's stacks (default <data>/stage_select.toml;
//               picks.h StageList) and its earlier layout (a close-up, pages; the setting stage_select_classic). $SM_STAGE_ONLY[=ZOOM]:
//               the match drawn as the stage alone (no fighters), framed on its collision extent (the stage renders' bake,
//               tools/stagebake/stagebake.py; with $SM_MATCH_CAMERA, that camera); with $SM_NO_HUD. $SM_CAMERA_OUT=FILE: the
//               match's camera each frame (the bake's 1v1)
//               [--shell-screen home|device|online|settings|games|controls[:TAB]|profiles|inrule|storage] [--shell-open] [--shell-nav "STEP;..."] (screenshots of the shell; --shell-nav drives it: shell.h shell_drive)
//               [--themes-dir DIR] [--theme NAME] [--no-themes]       UI themes (theme.h; research/ui/party_flow.md)
//               [--picks FILE | --no-picks]   the stage and track picks (default <data>/picks.toml; picks.h)
//               [--skin-studio [--skins-dir DIR] [--studio-game G] [--studio-fighter F] [--studio-costume N] [--studio-tab paint|review|theme]
//                [--studio-texture N|NAME] [--studio-select ISLAND[:CLUSTER],...] [--studio-motion KIND] [--studio-yaw DEG]
//                [--studio-theme DIR] [--studio-grid a,b,c] [--studio-hue-cycle] [--studio-assign LABEL] [--studio-save]
//                [--studio-tab eyeline [--studio-frame F] [--studio-zoom head]] [--eyeline-auto GAME|all] [--eyeline-sheet GAME|all]
//                [--eyeline-out DIR] [--eyeline-dir DIR]]   (the eyeline anchors: FRONTEND §3.18 "Eyeline anchors")
//                [--studio-tab suit] [--suit-auto GAME|all] [--suit-sheet GAME|all [--shirt] [--shirt-theme DIR] [--decal-boxes DIR]] [--suit-set NAME] [--suit-dir DIR]
//               [--prop-studio [--prop-theme glasses|shirt|suit] [--prop-art DIR] [--studio-game G] [--studio-fighter F] [--studio-costume N]]
//                (the suits: FRONTEND §3.18 "Suits", data/suits/README.md; the sheets go to --eyeline-out)
//                                             the skin studio, no session (studio.h; FRONTEND §3.18 "Skin studio")
//               [--portraits FILE] [--portrait-studio [--studio-game G] [--studio-fighter ID] [--studio-costume N]]
//                                             the portraits' crop parameters (default <data>/css/portraits.toml) and
//                                             their studio, no session (FRONTEND §3.13 "Portrait crops")
//               [--wait-portraits]            a select-screen --screenshot waits for the derived portraits (and the live panels' models)
//               [--pose-studio [--studio-game G] [--studio-fighter ID] [--studio-costume N] [--studio-motion M]
//                [--studio-frame F] [--studio-view still|browse|sequence] [--bake-spec FILE]]
//                                             the baked portraits' poses, cameras and the select screen's live-fighter
//                                             sequence (default <data>/css/portrait_bake.toml), no session
//                                             (FRONTEND §3.13 "The pose studio")
//               [--bumper-studio [--studio-game G]]    the victory studio, no session (FRONTEND §3.10)
//               [--silhouette-lab]                      the silhouette lab's window (silab.cpp: action-silhouette scores of random poses)
//               [--look FILE] [--look-studio [--studio-view lineup|select] [--studio-game G] [--studio-fighter ID]]
//                                            the select screen's look file and its studio, no session
//                                            (FRONTEND §3.13 "The look studio")
//               [--popup track|theme --popup-at T [--popup-lock T] [--popup-preview T] [--popup-cursor N]]   (screenshots of
//               the party popups: opened at tick T; the chooser previews / locks its highlighted option then)
//   smashengine --join - --relay HOST[:PORT]                            netplay: join the room a player hosts there
//   smashengine --host-room [PORT] [--password PW]                      netplay: host a room on this app
//                                                                        (joiners: --relay THIS_HOST:PORT --join -)
//   smashengine --direct :PORT | --direct HOST:PORT                     netplay: direct UDP, two peers (a dev flag)
//     netplay options: [--delay N|auto] [--latency MS] [--jitter MS] [--loss PCT] [--bandwidth KB/S]
//                      [--record PATH] [--bot] [--shot-at T1,T2,... --shot-prefix P] [--quit-at T]
//                      [--fps-cap N] [--hitch MS:EVERY_S] (a slow client: the frame loop throttled, periodic stalls)
//
// Rooms are peer to peer, with no server: the menus host a room on this app (--host-room) or join a host's address (PLAY LAN,
// research/ui/netplay_hosting_plan.md); --relay is the address of the host's room a --join dials.
// Games (M6): the content is every game in --games (default all) whose data opens: SSB64 from the
// ROM ($SSB64_ROM), Melee from its disc ($MELEE_ISO) and Brawl from its extracted folder ($BRAWL_ISO), Smash 4 from its Cemu
// archive ($SM4SH_WUA), Ultimate from its data.arc ($ULT_ARC; its files
// and ACMD come through the import cache's ultimate/ tree). What is imported from
// them goes through the import cache (sm_cache.h: --cache-dir DIR, $SM_CACHE_DIR, else its default
// root; --no-cache imports everything afresh); `smcache prewarm`
// fills it ahead of time. --quick starts a
// match of --game (default the first one) between two --fighter (default Mario) on the n-th stage of
// its strip (--stage); --game2 / --fighter2 give P2 another game or fighter (a mixed match when the
// engine runs the mix: --stage-game picks whose strip --stage indexes, any game's stage that hosts mixed
// matches, css.c). --demo-fight: the screenshot demo's players close in and attack each other (also in
// live play, with --quit-at T to end it: perf runs). --demo-grab: P1 grabs P2 and throws it; --demo-reflect:
// P1 shoots its neutral special at P2, who reflects it (a cross-game throw and reflect, M7c).
// --demo-ko: P1 holds right from GO, runs off the stage and is KO'd (SSB64: the KO's camera quake and blast).
//
// SDL3's main-callback model (SDL_MAIN_USE_CALLBACKS): SDL owns the loop and calls
// SDL_AppIterate once per display frame, which is what a browser build needs and what keeps the
// game running through a macOS window drag (slosh main.c). No platform #ifdefs in this file.
//
// A frame is: events (SDL_AppEvent), then the frame's ticks, then one render and the swap. Input is
// sampled immediately before each tick. Two pacings (LocalSettings.pacing, FRONTEND §3.9):
//   - display (default, local play): one tick per display refresh at 60 Hz (every other one at 120 Hz),
//     as a console does: poll -> tick -> render -> swap, the newest tick on screen. It needs vsync that
//     really blocks (checked every frame; otherwise the timer runs) and an integer multiple of 60 Hz.
//     The refreshes are counted, not the frames: a frame that took two or three refreshes (a slow machine,
//     or the FRAME RATE at 30 / 20: perfgov.h frame_div, a swap interval of 2 / 3) steps two or three
//     ticks, so the game keeps the display's speed and only the drawing slows (render_decouple.md).
//   - timer (netplay, other refresh rates, inspector speed): the accumulator counts nanoseconds x 60, so
//     one tick is exactly 1e9 units: integer pacing with no drift, decoupled from the display.
// Rendering interpolation (off by default) draws between the last two ticks: smoother on a display
// that isn't a multiple of 60 Hz under the timer, but the picture then trails the newest tick.
//
// Layers, per FRONTEND §3.1:
//   - FSession (engine/frontend/fsession.c): synced state, stepped only by PadFrames. Local play
//     steps it directly; netplay steps it through the rollback session (netplay.c).
//   - input.c: devices -> PadFrames (local remaps).
//   - render (engine/render): world debug shapes, the synced draw list, the HUD and net panel.
//   - local surfaces: the shell (shell.c, FRONTEND §3.10: what the app opens on, with the devices, the
//     game library, PLAY LOCAL / PLAY LAN and the settings rows of overlay.c), the net panel and
//     the ImGui inspector (F3). Read-only towards the session; shellin.h keeps what is pressed for the
//     shell (or to summon it: L or R + START held 0.5 s) out of the session.
//   - audio.c: the session's sound events through the rollback queue into one SDL3 stream,
//     topped up once per render frame (presentation only, like the renderer).
//
// The playtest's diagnostics (applog.h, report.h): every run writes a log into the per-user log folder
// (--log-dir DIR another, --no-log none): everything printed, scrubbed of the user's paths and keys, with the
// build, the OS and the games opened in its header; netplay adds a NETSTATS line every 5 s, records each
// session there (match_*.smrep, unless --record names a file) and dumps a latched desync (desync_*.smds). The
// shell's SAVE A REPORT (and --send-report, no window: it prints where the zip is) zips the newest of them into the
// log folder's reports/, for the player to send by hand (reportsend.h); nothing is uploaded.
//
// Keys: F1 the shell's settings, F2 rewind (hold; local play), F3 inspector, F4 debug shapes over the
// models, F5 debug pause, F6 step one tick (local play), F11 fullscreen, Esc the shell over a session
// (on the shell's home page with no session: quit). Mouse: the top edge (or the MENU tab) opens the shell.
// While the skin studio is open (F3's button, --skin-studio) it takes the keyboard and mouse: its own keys.
//
// Rendering (FRONTEND §3.5, M5): with the ROM, the match draws SSB64's stage and fighter models
// (models.c, posed by the sim's joint matrices) and the menus show the game's art and 3D fighters;
// the debug shapes are an overlay (F4). Without models (a game
// whose renderer models.c doesn't have yet: Brawl, M6b) the debug shapes are the picture, framed
// in canonical units with the stage's game's unit_scale.
#define SDL_MAIN_USE_CALLBACKS 1
#include "sm_mii.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sevent.h"
#include "melee_ft_masterhand.h"
#include "applog.h"
#include "crashlog.h"
#include "hangwatch.h"
#include "labpanel.h"
#include "stutter.h"
#include "au_mix.h"
#include "au_wav.h"
#include "audio.h"
#include "uiplayer.h"
#include "uisfx.h"
#include "effects.h"
#include "libjobs.h"
#include "library.h"
#include "ultprep.h"
#include "importreport.h"
#include "audioown.h"
#include "bot.h"
#include "camera.h"
#include "challenger.h"
#include "cssview.h"
#include "bakedart.h"
#include "bakeport.h"
#include "bakeseq.h"
#include "matchcam.h"
#include "pausecam.h"
#include "entrycam.h"
#include "ssb64cam.h"
#include "stagecycle.h"
#include "timingtest.h"
#include "rhgmode.h"
#include "rhstudio.h"
#include "rhythm_chart.h"
#include "rhythmfight.h"
#include "rhythmfight_game.h"
#include "rfaudio.h"
#include "melee_quake.h"
#include "ddraw.h"
#include "debug_world.h"
#include "gamedata.h"
#include "hybriddef.h"
#include "gfx.h"
#include "gpuprof.h"
#include "mesh.h"
#include "hud.h"
#include "magnify.h"
#include "readygo.h"
#include "hudgame.h"
#include "debug_ui.h"
#include "csslayout.h"
#include "themebd.h"
#include "roster_spin.h"
#include "backdrop_stagebg.h"
#include "backdrop_mask.h"
#include "flag.h"
#include "imgui_ui.h"
#include "assetjobs.h"
#include "datamiss.h"
#include "victoryx.h"
#include "importer.h"
#include "loadtrace.h"
#include "ult_fighters.h"
#include "ult_lua.h"
#include "ult_article.h"
#include "gcadapter.h"
#include "input.h"
#include "models.h"
#include "shaderjob.h"
#include "gameprep.h"
#include "ladder.h"
#include "ssb64_game.h"
#include "ssb64_states.h"
#include "ssb64_stage.h"
#include "storage.h"
#include "postfx.h"
#include "perfgl.h"
#include "perfgov.h"
#include "netplay.h"
#include "ctlprofile.h"
#include "ctlmap.h"
#include "ctlroom.h"
#include "ctlscreen.h"
#include "packlib.h"
#include "overlay.h"
#include "marks.h"
#include "picks.h"
#include "notes.h"
#include "playtest.h"
#include "prclient.h"
#include "rotation.h"
#include "portrait.h"
#include "shell.h"
#include "trophy_providers.h"
#include "trophyscreen.h"
#include "asset.h"
#include "asset_providers.h"
#include "assetscreen.h"
#include "uitext.h"
#include "shellin.h"
#include "skinlabel.h"
#include "sm_worldfeed.h"
#include "studio.h"
#include "suitdraw.h"
#include "weebart.h"
#include "partner.h"
#include "simplegfx.h"
#include "stagemod.h"
#include "artfaces.h"
#include "reportsend.h"
#include "theme.h"
#include "themeplay.h"
#include "tvchan.h"
#include "ui/css_bg.h"
#include "themeview.h"
#include "hitmark.h"
#include "vicfx.h"
#include "victoryfx.h"
#include "daycam.h"
#include "gameend.h"
#include "ui/mlgcine.h"
#include "mlgdirector.h"
#include "mlg_hype.h"
#include "mlg_stills.h"
#include "mlg_victor.h"
#include "weeb_victor.h"
#include "matchshot.h"
#include "nightpool.h"
#include "nightpic.h"
#include "nightscene.h"
#include "nightvar.h"
#include "nightex.h"
#include "nightterm.h"
#include "nighttv.h"
#include "nightrec.h"
#include "ui/pausemenu.h"
#include "ui/results_pool.h"
#include "vtrans.h"
#include "trophy_brawl.h"
#include "brawl_article.h"
#include "brawl_enemy.h"
#include "brawl_game.h"
#include "melee_game.h"
#include "sm4sh_game.h"
#include "ssb64_tune.h"
#include "ult_tune.h"

#include "trophy_sm4sh.h"
#include "vmask.h"
#include "vmaskview.h"
#include "songart.h"
#include "sm_cache.h"
#include "sm_path.h"
#include "ui_render.h"
#include "drawlog.h"
#include "trailer.h"

#define TICK_UNITS 1000000000ull   // accumulator units per tick
#define MAX_TICKS_PER_FRAME 8      // catch-up cap; wall time beyond it is dropped
#define NET_MAX_TICKS_PER_FRAME 30 // ... in a room: half a second of slow frames still caught up (the peers wait on this side's
                                   // ticks, so time dropped here is time the whole room stalls)
#define NET_MAX_FRAME_NS 500000000ull   // and the frame's time counted in a room (250 ms locally)
#define REWIND_TICKS 600           // local F2 rewind depth: ten seconds of snapshots
#define MAX_SHOTS 2048   // (a short video of the victory screen as frames: --shot-at every other tick for a minute)
#define MLG_AT_MAX 2048   // --mlg-at's list (a range of frames expands into it)

#ifndef SM_SOURCE_DIR
#define SM_SOURCE_DIR "."
#endif

typedef struct TtScriptEv { u32 t; u16 buttons; s8 sx, sy; } TtScriptEv;   // $SM_TT_PAD / $SM_TT_LIVE: the pad held from tick t on

typedef struct App {
    SDL_Window *win;
    GfxDevice *gfx;
    bool imgui;
    LocalSettings settings;
    bool applied_vsync, applied_fullscreen;
    // the shell (FRONTEND §3.10): a local surface over everything; shellin keeps its input out of the session
    Shell shell;
    u32 debug_games_on;         // the F3 "loaded games" set the room was last built with (shell.debug_games)
    PadFrame studio_pads[LOCAL_PLAYERS];   // the pose studio's layout lab: the controllers polled at the iterate's top (studio_pads), never mid-frame
    ShellInput shellin;
    s32 sfx_loop_force;         // --shell-nav "sfxloop:on|off": the import loop held on (1) or off (2) for a capture (0: follows the library)
    ShellAction shell_action;   // what the last render's shell_frame asked for (acted on after the render)
    bool text_on;               // SDL text input on (a shell text field is being typed into)
    bool connecting;            // a connection started from the shell: close it once the room plays
    s32 room_specs;             // that room's spectator cap when this app hosts it (-1: not known here, a joiner)
    bool room_password;         // ... and whether it has a password
    ShellRoomView room_view;    // the room screen's view, refilled each frame (room_view_fill)
    GameDataPaths paths;
    u32 games;                  // ManifestGame bits of the game data open
    bool have_rom;
    const char *shell_screen;   // --shell-screen: a screenshot of the shell on that page
    const char *theme_cli;      // --theme NAME: the room's first theme when the settings name none (PLAY LOCAL; a screenshot run reads no settings)
    bool shot_live;             // --shell-nav's "live": the rest of the capture takes the live app's paths (transitions animate, PLAY LOCAL waits for the prewarm)
    const char *shell_nav;      // --shell-nav SCRIPT (or $SM_SHELL_NAV): the shell driven step by step before the screenshot (shell_drive)
    const char *assets_arg;     // --assets [GAME[:GROUP | :ID]]: the asset browser (assetscreen.h)
    const char *trophy_arg;     // --trophy GAME[:ID]: the trophy viewer on one trophy (trophyscreen.h); --trophy-gallery: the gallery
    bool trophy_gallery;
    const char *trophy_shots;   // --trophy-shots DIR: one screenshot per trophy of --trophy GAME into DIR (every --trophy-step'th)
    s32 trophy_step;
    bool shell_open_arg;        // --shell-open: the shell drawn over the --quick screenshot
    bool css_poster_cli;        // --css-poster: the poster character select layout whatever the theme (themes_first)
    bool sss_classic_cli;       // --sss-classic: the stage select's earlier layout (SESSION_CONTENT_SSS_CLASSIC; the setting stage_select_classic)
    bool css_train_cli;         // --css-train: the train character select layout whatever the theme (themes_first)
    bool css_profile_cli;       // --css-profile: the profile character select layout whatever the theme (themes_first)
    bool css_train_rel_cli;     // --css-train-rel: the same with the figures at their true relative sizes (theme.toml train_scale = "relative")
    bool stage_select;          // --stage-select: --quick opens the stage select
    const char *event_arg;      // --event ID, --event-screen ID: every stage select's Random tile is that special event (sevent.h; local sessions)
    bool event_screen;          // --event-screen: --quick starts on the event's screen itself
    bool event_match;           // --event-match: --quick starts the event's match at once (sevent_launch: the Tabuu fight), its screen skipped
    InspectorCtl insp;

    Manifest manifest;
    SessionContent content;
    AssetCache cache;
    FSession *local;            // local play's session (netplay's lives in np)
    Netplay *np;
    f32 net_drop_hold;   // the host's hold of Y on a gap's pause screen (0..1 over a second): netplay_drop at 1
    // The Sim one tick earlier, for interpolation. A whole Sim, not a bare World copy: world_assets()
    // and anything posing from the World (brawl_skel_pose) find their context through the enclosing Sim.
    Sim prev;
    UiDrawList hud_dl, overlay_dl;
    // the stage select's pop over the select screen's emptied grid (stage_present)
    UiDrawList *stage_dl, *stage_ghost;   // the copy to draw, and the last stage list (it goes out when B goes back)
    f32 stage_t;                          // the pop's timeline: 0 not on .. 1 in place (the TV switched on, its signal clear)
    bool stage_was, stage_out;            // the last frame was the stage select; its list is going out
    UiDrawList *tab_ghost;                // the tab swap: the last tab's list, its tiles swiping out
    f32 tab_t;                            // 0 .. 1 the swipe (1: none)
    s32 tab_dir, stage_tab;               // the swipe's way (+1 the new tab comes in from the right), the page / tab last drawn
    UiRect *stage_rect;                   // the tiles as last drawn (stagesel_tile_rects; SESSION_MAX_STAGES + 1): each pops on its own
    s32 stage_nrect;                      // how many (0: the classic layout, the list pops as one)
    UiDrawList *stage_part[3];            // the list cut in three for the per-tile pop: before the tiles, the tiles, after them
    u64 stage_ns;
    // the loading screen over the grid (stage_present) and the reveal when the match starts (the view opens hex holes over the match)
    f32 load_t;                           // the loading text: 0 off .. 1 in
    f32 reveal_s;                         // seconds since the match started under the view; < 0 none
    bool load_was;                        // the last frame was the loading screen (so the match's first frame starts the reveal)
    bool load_text;                       // and its loading text was on it (some of it, through the stage select's stencil): the reveal opens holes in that text, else in the view
    // the select screen appearing over the main menu / the victory screen (render): the screen it replaces is drawn first, the view's hexes close over it
    Shell *menu_snap;                     // the main menu as it was when PLAY LOCAL started a session (a copy, drawn under the select screen)
    bool menu_snap_on;
    UiDrawList *results_ghost;            // the victory screen's last list
    bool results_ghost_ok;
    s32 prev_phase;                       // the session's phase last frame, -1 none
    s32 appear_kind;                      // 0 none, 1 the victory screen under, 2 the main menu under, 3 the paused match under
    u8 *pause_world;                      // the match's World as it was paused (the pause menu's exit shows it under the select screen)
    MatchCam pause_mcam;                  // the game camera as it was paused (the match is drawn from it under the select screen)
    const MatchAssets *pause_assets;
    const VMask *pause_vmask;
    bool pause_valid, ghost_hold;
    f32 appear_s;
    u64 play_ns;                          // PLAY LOCAL pressed (SDL ticks, ns): the time to the select screen's first frame is logged
    PadFrame last_in[SESSION_MAX_PLAYERS];
    // The pause menu's local side (ui/pausemenu.h): the LAB MODE count last seen (and in which session), and a mouse click on RESUME or
    // QUIT waiting for the next tick as the owner's START or Z (pause_click: the buttons, 0 none; pause_click_stream: whose).
    const FSession *pause_lab_session;
    u8 pause_lab_seen;
    u16 pause_click;
    s32 pause_click_stream;

    // F2 rewind (local play): the session's snapshots, newest at ring_head-1
    u8 *ring;
    size_t ring_state;
    u64 ring_count, ring_head;
    bool rewinding;

    Models *models;             // render-side model/art cache (NULL: debug shapes only)
    // The background importer (importer.h): Brawl's, Smash 4's and Ultimate's models and art, and
    // every match's MatchAssets, off the main thread. NULL for --screenshot runs (all synchronous).
    Importer *imp;
    // Match start (FSESSION LOADING): when it began, how long its last tick was held for the assets
    // and models, and the progress shown meanwhile.
    u64 load_start_ns, hold_ns, last_hold_ns, load_dump_ns;
    u64 frames_iterated;   // SDL_AppIterate calls so far (the load trace's first frame)
    u64 load_frame0;       // frames_iterated when LOADING began
    bool lua_warm;         // this LOADING's Ultimate status modules loaded (match_ready)
    u32 lock_leak_logged;       // importer_main_held mask already reported (frame_work)
    // the match start's log line: when each part of this machine's side was first ready (ns after load_start_ns, 0 not
    // yet), and the shader programs built meanwhile
    u64 load_assets_ns, load_models_ns, load_progs_ns;
    u32 load_progs0;
    f64 load_compile0_ms;
    bool loading, holding;
    u32 load_done, load_total;
    bool load_assets;
    // SM_PERF=1: the worst frame (tick + render) each second, logged
    bool perf;
    // Frame pacing (the header above): the display's refresh, refreshes per tick in display pacing (0:
    // the refresh isn't a multiple of 60 Hz), the refresh count, the smoothed frame time, whether this
    // frame ran display-paced
    f32 refresh_hz;
    s32 vdiv, vcount;
    u64 refresh_check_ns, ema_dt;
    f64 vphase;                 // display pacing's refresh count: the fraction of a refresh since the last counted one (0.5 centred)
    s32 frame_div;              // the FRAME RATE in use (perfgov.h frame_div): a tick drawn every frame_div-th
    s32 swap_interval;          // the swap interval asked of the device (1: every refresh), and whether it took
    bool swap_interval_ok;
    u64 div_last_ns;            // the frame limiter's last frame start (a frame_div above 1 without a swap interval)
    bool locked;
    // SM_LATENCY=1: per-second pipeline timings; SM_LATPROBE=1 adds a synthetic input every few hundred
    // ms and measures when its tick reaches the screen (latency_frame)
    bool lat_log, lat_probe;
    u64 lat_poll_ns;                    // the last tick's input read
    u64 lat_probe_at, lat_probe_tick;   // the pending synthetic input: when it "arrived", the tick that read it
    u64 lat_sum[6], lat_max[6], lat_n[6];
    u32 lat_frames, lat_ticks, lat_hist[4];
    u64 lat_sec_ns, lat_quit_ns, lat_start_ns, lat_last_ns;
    u64 rng;
    u64 perf_worst_ns, perf_sec_ns, perf_drawn_ns;   // perf_drawn_ns: the last frame's draw done, before the swap
    // the quality (perfgov.h): this frame's knobs, the prefetch last given to the models (-1 none yet), the last frame's start
    PerfKnobs perf_knobs;
    s32 perf_prefetch;
    u64 perf_frame_ns;

    Camera cam;
    CameraParams cam_params;
    AppAudio *audio;            // NULL for --screenshot runs (unless --audio-wav)
    AppEffects *effects;        // the visual effects (effects.h): drawn after the match's models
    VicFx *vicfx;               // the select screen's live fighters' and the pose studio's victory effects (vicfx.h)
    const char *audio_wav;      // --audio-wav PATH: with --screenshot, the run's sound, rendered offline
    f32 *wav;                   // its frames (AU_RATE / 60 stereo frames per tick)
    u32 wav_frames;
    u32 wav_cap;                // frames the buffer holds (the timing test's restarts step more ticks than the run's --ticks)
    AppAudioView view;          // what the last render framed (the audio's positional pan)
    // The game's own match camera (Melee's), stepped once per displayed tick from the World shown,
    // never in a resimulation (matchcam.h). Presentation: outside the Session, never snapshotted.
    MatchCam mcam;
    PauseCamDraw pcam;                 // the pause camera's drawn pose (pausecam.h): eased toward the synced controls' view, and back
    f32 pcam_hud_gone;                 // the match HUD's fade under the pause camera: 1 hidden (paused), 0 shown; back in over PCAM_HUD_IN_TICKS
    bool pcam_hud_in;                  // ... the fade back in is running, from World time pcam_hud_t0 (tick + alpha)
    f32 pcam_hud_t0;
    // The camera frozen where the game was decided: from the tick after GAME! (FsState.timer 2 on: the victory lap, the sim running on) the framing
    // drawn is the one of the decision tick, whichever camera, its quakes included. Presentation only (rendered from the last frames' own outputs).
    u8 night_req;               // a local session's day / night asked for by the shell and not yet stamped (0 none, 1 day, 2 night; the host's own is Netplay.night_req)
    u8 theme_req;               // a local session's theme picked in the shell's list and not yet stamped (0 none, else content theme + 1; the host's own is Netplay.theme_req)
    // A local session's theme rotation as the settings say (daynight.h; PartyState.rot_*), stamped as PAD_SYS_THEMES frames on stream 0
    // while the session's state lacks it (fsession_rot_frame; a room's host: netplay_set_theme_rotation). Off in a replay.
    bool rot_on, rot_repeat;
    u32 rot_allow;
    s8 rot_map[SHELL_ROT_MAX];   // the shell's theme rows' content themes (rotation_view: the rows are in the list's order)
    u64 rot_sent;
    // A local session's players' input options and room rules as the profiles and the rules page now say (ctlroom.h), stamped on its
    // own streams as system frames while the session's state lacks them (fsession_opts_frame / fsession_inrule_frame; a room's:
    // Netplay's own). Off in a replay (its frames are the recording's).
    bool opts_on;
    SmInputOpts opt_want[SESSION_MAX_PLAYERS][MGAME_COUNT];
    SmInputRule inrule_want;
    FsOptStamp opt_stamp[SESSION_MAX_PLAYERS];
    bool rule_seeded;           // the rules page starts from --room-input-rule (once)
    bool opts_sending;          // frames of a change went out; logged once the session holds it
    bool fz_game;               // the frozen view is the game camera's (fz_cp) rather than the framing's (fz_cc, fz_ch)
    Vec2 fz_cc, fz_ch;
    CameraPersp fz_cp;
    bool debug_camera;          // --debug-camera: the follow-all framing even where a game camera exists
    bool sync_import;           // --sync-import: no importer threads (every import on the main thread, as before)
    bool no_prefetch;           // --no-prefetch: the select screen doesn't prefetch (this run only)
    bool no_pads;               // --no-pads: no gamepads, no adapter (a measurement run that must not take a controller)
    u64 last_ns, acc, last_render_ns;
    u64 sec_start;
    u32 ticks_this_sec, tps;

    // --screenshot: run `shot_ticks` ticks unpaced with the demo script, draw, save, quit
    const char *shot_path;
    s64 shot_ticks;
    bool quick;
    bool demo_sd;
    bool force_debug;           // --debug-shapes: start with the F4 overlay on (screenshots)
    s32 quick_stage;            // --stage N: the quick match's stage (n-th of its game's strip; -1 = default)
    s32 quick_stage_game;       // --stage-game G: whose strip --stage indexes (a mixed match: any game's; -1 = the match's)
    const char *quick_stage_name; // --stage NAME: by its picks/inventory id or its label (tools/emu_match.sh --engine)
    s32 quick_game;             // --game G: the quick match's game (ManifestGame; -1 = the content's first)
    const char *quick_fighter;  // --fighter ID: both quick-match fighters (canonical id)
    s32 quick_game2;            // --game2 G: P2's game instead (-1 = --game's)
    const char *quick_fighter2; // --fighter2 ID: P2's fighter instead (NULL = --fighter)
    bool demo_fight;            // --demo-fight: the screenshot demo's players attack each other
    f32 mlg_aspect;             // the last frame's aspect (mlgdirector.h's pre-frame work runs before the frame's size is known)
    bool demo_long;             // --demo-long-match: a CPU-style brawl with a rising percent (both fighters), two stocks: the MLG stills' longer dev match
    bool demo_final;            // --demo-final-blow: P2's first stock a lead-in of P1's jabs and up smashes, then at 300% on its last P1 smashes (the MLG cinematic's dev script; mlgdirector.h)
    bool demo_final_go;         // (its last stock's 300% is set: P1 may smash)
    f32 mlg_at[MLG_AT_MAX];      // --mlg-at S1,S2,..: with --screenshot, a picture at each song second of the MLG cinematic (mlgdirector.h)
    s32 nmlg_at, mlg_done;
    s32 css_x[2];               // --css-x N / --css-x2 N: a select-screen screenshot's P1 / P2 press X N times
                                // (with --fighter / --game: P1's cursor starts on that cell; --fighter2 / --game2:
                                // P2's, and P2 stays there)
    s32 css_random;             // --css-random hover|pick|again: a select-screen screenshot's P1 steers onto the Random
                                // button (FRONTEND §3.13 "Random"), presses A on it (tick 100), and again (tick 130)
    s32 css_cpu;                // --css-cpu carry|set: a select-screen screenshot's P1 adds CPUs on P2 (Melee's Fox, level
                                // 8) and P3 (Ultimate's Pikachu), its token still in P1's hand (carry) or placed (set)
    bool fullscreen_cli;        // --fullscreen: this run fullscreen (perf runs at the display's size)
    s32 music_norm_cli;         // --normalize-music 0|1: this run's music normalisation (-1: on, the default)
    s32 portrait_style_cli, portrait_light_cli;   // --portrait-style official|baked, --portrait-light PRESET (-1: the settings')
    s32 portrait_size_cli;                        // --portrait-size 1152|768 (0: the settings'; storage.h)
    bool no_frame_limiter;      // --frame-limiter 0: Windows' refresh-grid frame limiter off (gfx.h)
    s32 win_w, win_h;           // --window WxH: the window's size in points (default 1280x720; Retina doubles it)
    bool win_pos;               // --window-pos X,Y: the window's content at X,Y (points, the main display's top-left 0,0);
    s32 win_x, win_y;           //   this run windowed (the playtest launcher's layout, docs/PLAYTEST.md §9)
    bool headless, show;        // --headless (implied by --screenshot unless --show): hidden window, offscreen frames
    u64 prof_last_ns;           // SM_GPU_PROF: the last frame's end
    u32 prof_warm, prof_nprogs;
    s32 bench_frames;           // --bench-frames N: with --screenshot, time N more rendered frames first
    // netplay captures: at each tick in shot_at, save <shot_prefix>_<tick>.png
    u64 shot_at[MAX_SHOTS];
    s32 nshot_at, shots_done;
    u64 place_at[MAX_SHOTS];    // --place-at T,T,...: the playtest's "place" (place_command) at those session ticks (tests, captures)
    s32 nplace_at, place_done;
    // --rotate-list G:F,G:F,...: the playtest's rotating opponents (docs/PLAYTEST.md "Rotating the opponents"): P2-P4 are the list's
    // next three at each rotation command (the router's C-stick combo, `padrouter rotate`, Shift/Ctrl+F8, --rotate-at)
    const char *rotate_arg;
    struct RotItem { s32 game, cell, entry; char id[48]; } *rot;   // the list (cell -1: not runnable here: that opponent is left out)
    s32 nrot, rot_net;                                              // its length; the router's batch position (next minus previous)
    u64 rotate_at[MAX_SHOTS];   // --rotate-at T,T,...: a "next" at those session ticks (tests, captures)
    s32 nrotate_at, rotate_done;
    // The playtest's speed (docs/PLAYTEST.md "Speed, pause and step"): the pacing of this side's ticks and of the display clock
    // (the camera's smoothing) by the router's state (or the keys' own, no router). Pacing only: the sim never reads a clock.
    s32 pt_step;                // 0..3: 1x, 0.5x, 0.25x, 0.125x
    bool pt_paused;
    f32 pt_factor;              // pl_speed_factor(pt_step)
    u32 pt_pending;             // single steps asked for and not yet run (one a frame)
    s32 pt_seen_step;           // the router's state last seen while refusing in netplay (one note per change)
    bool pt_seen_paused;
    // The playtest's sound (docs/PLAYTEST.md "Sound"): this side muted by the router (its sound state; the chord + D-pad right,
    // `padrouter sound`, Shift+F9) or by --muted / Shift+F9 without one. As last logged (sound_update).
    bool pt_sound_off;
    s32 pt_emu_sound_off;       // the emulator's, as the router says (-1: unknown)
    // --speed-at MS:CMD,...: scripted speed commands at those wall-clock milliseconds since the match began (tests): CMD is
    // 1 / 0.5 / 0.25 / 0.125, pause, resume, stepN, mark (logs the tick and the time) or quit
    struct { u64 ms; char cmd[16]; } speed_at[24];
    s32 nspeed_at, speed_done;
    u64 speed_t0_ns;
    const char *shot_prefix;
    u64 quit_at;
    // Testing a slow client (--fps-cap N, --hitch MS:EVERY_S): the frame loop throttled to N frames a second, and
    // a stall of MS every EVERY_S seconds, as a weak or busy machine would run. Ticks still follow wall time
    // (the accumulator's catch-up, MAX_TICKS_PER_FRAME); netplay's time sync has to absorb the rest.
    u32 fps_cap, hitch_ms, hitch_every_s;
    u64 next_frame_ns, next_hitch_ns;
    u64 undrawn_since_ns;       // the window can't be drawn into since then (minimized, covered): render's work goes on
    bool captured;              // the last render(capture_path) wrote its file
    // --frames-out PATH (with --screenshot/--ticks): every match tick (World.tick) from --frames-from to --frames-to drawn and kept, 60 a second: PATH.mp4
    // through ffmpeg (raw frames piped, nothing on disk but the video), else PATH_<tick>.png. A trailer's frames (FRONTEND.md "Stage cycle").
    const char *frames_out;
    s64 frames_from, frames_to;
    FILE *frames_pipe;
    bool frames_seq;            // render(): this frame is one of them (the follow camera steps a tick's time, not none)
    bool load_drawn;            // this frame drew the loading screen's text (loading_build; a screenshot says so: tools/test_app_quickshot.py)
    bool bot_on;
    bool bot_room;              // --bot-room (dev, tests): a live local session from the character select, the --bots lanes (P1 by default) playing it, P1's bot adding a CPU on P2; the damage ramps (demo_long)
    char ts_costume[48], ts_props[48];   // the themes the costume rules and the props were last taken from (frame_work; the theme-switch test's state line)
    bool demo_attack;       // --demo-attack: the screenshot demo's fighters attack and shield (demo_input)
    bool demo_xg;           // --demo-xg: a mixed match's sound checks (research/crossgame.md §2.13): hits, a shield, a grab, pummels, a throw, a clank (demo_input)
    bool demo_pve;          // --demo-pve: P1 jabs at the enemies of --pve-enemy (demo_input)
    bool demo_tabuu;        // --demo-tabuu: in the Tabuu fight P1 spot-dodges each Off Waves pulse, P2 stands (demo_input)
    s32 boss_force;         // --boss-attack STATE (debug): the hand starts that attack whenever it waits
    bool demo_boss;         // --demo-boss: P1 runs to the boss of --boss and jabs, smashes and jumps at it (demo_input)
    bool demo_ko;           // --demo-ko: P1 runs right off the stage (after GO) and is KO'd at the blast line (the KO's quake)
    bool demo_grab;         // --demo-grab: P1 walks in, grabs P2 and throws it forward (demo_input; M7c)
    bool demo_reflect;      // --demo-reflect: P1 shoots its neutral special at P2, who reflects it (demo_input; M7c)
    bool demo_steve;        // --demo-steve: P1 (Steve) mines, then builds a stair of blocks toward P2, who climbs and hits them
    bool demo_lab;          // --demo-lab: P1 jumps, double jumps, forward smashes and fires a blaster shot (the lab chart's screenshot; below)
    bool demo_hybrid;       // --demo-hybrid: P1 (a hybrid, research/crossgame.md §19) runs through its donors' moves (below)
    s8 demo_shoot;          // --demo-shoot n|s|hi|lw|s4: P1 faces P2 and fires that special (s4: forward smash) every 50 ticks, P2 stands
    bool demo_roll;         // --demo-roll: P1 walks to the right edge and rolls into it twice (forward, then back)
    Bot bot;
    bool bot_ready;
    bool css_demo;               // --css-demo: a local session on the character select, four scripted players
    bool ui_demo;                // --ui-demo: the character select and the stage select driven through every menu sound
    const char *ui_sounds_dir;   // --ui-sounds-dir: the folder whose ui_sounds.toml goes over data/'s (default: the content folder)
    bool css_fallback;           // --css-fallback: the character select's synced draw list, not the view (app/css)
    // UI themes (theme.h; research/ui/party_flow.md): this machine's folders, their synced view, and the names
    // the shell's theme picker shows. --popup*: a scripted look at the party popups (screenshots).
    ThemeLib themes;
    ThemeView *tview;           // the theme's pictures: the chooser's video preview (themeview.h)
    HitMark *hmark;             // the sound pack's hit marker (hitmark.h)
    SongArt *sart;              // the stage-track popup's album art (songart.h)
    struct {                    // the shell's song card's cover: where the picture comes from (none: kind 0)
        s32 kind;               // 1 a theme's file, 2 a game's track, 3 the shell's own song (its art beside it in data/menu_music/)
        u64 key, theme;         // the cache key (songart.c's, shared with the popup's); the theme's id
        s32 file, game;         // the theme file's index; the game's index (ManifestGame)
        char track[96];         // the game track's id
        char path[4400];        // the shell song's art file
    } cover;
    SongLib *songs;             // the user content folder's song library (theme.h: songs.toml; the picked tracks' titles)
    SessionThemeSet *tset;
    const char *theme_names[THEME_MAX_LIB];
    s32 ntheme_names;
    s32 popup_kind;
    u64 popup_at, popup_lock_at, popup_preview_at;
    s32 popup_cursor;           // --popup-cursor N: the chooser highlights option N (screenshots)
    s32 quick_costume, quick_costume2;   // --costume, --costume2 (-1: the select screen's default)
    s32 css_layout_cli;          // --css-layout: 0 slices, 1 merged (FRONTEND §3.13; -1: the settings' css_layout)
    // the skin studio (studio.h, FRONTEND §3.18): --skin-studio opens it with no session; F3's button over one
    bool skin_studio;
    StudioArgs studio_args;
    char studio_user_themes[1024], studio_sample_themes[1024];
    // the art studio (studio.h): --art-studio, no session; the faces file (<data>/themes/launch_day/faces.toml)
    bool art_studio;
    char faces_path[1024];
    ArtFaces art_faces;
    ArtMasks art_masks;
    // the portrait studio (studio.h, FRONTEND §3.13 "Portrait crops"): --portrait-studio, no session
    bool portrait_studio;
    bool wait_portraits;         // --wait-portraits: a select-screen screenshot waits for the derived portraits
    char portraits_path[1024];   // the crop parameters (--portraits FILE, default <data>/css/portraits.toml)
    // the pose studio (studio.h, FRONTEND §3.13 "The pose studio"): --pose-studio, no session
    bool pose_studio;
    f32 studio_frame;            // --studio-frame
    const char *studio_view;     // --studio-view
    char bake_spec_path[1024];   // --bake-spec FILE (default <data>/css/portrait_bake.toml)
    // the look studio (studio.h, FRONTEND §3.13 "The look studio"): --look-studio, no session
    bool look_studio;
    bool look_match;             // the local session is the look studio's stage 3 (neutral input, no HUD)
    // --rhythm-fight's --no-click (no metronome click) and --beat-report (the conductor's report at the end)
    bool bc_no_click, bc_report, fighter_given;
    // --timing-test (timingtest.h): Melee practice at a slowed game speed with the user's music; D-pad down restarts, D-pad up plays the inputs back
    bool tt_on;
    TtConfig ttc;
    TimingTest *tt;
    u32 tt_clock;               // local ticks in the mode, never reset (SM_TT_PAD's clock)
    TtScriptEv tt_ev[64];       // SM_TT_PAD: P1's pad while recording (and anywhere no SM_TT_LIVE script applies)
    s32 tt_nev;
    TtScriptEv tt_live_ev[64];  // SM_TT_LIVE: the player's LIVE pad during a playback (tick = the playback's own), which must move nothing
    s32 tt_nlive;
    RhgMode rhg;                // the Rhythm Game mode (rhgmode.h): a song select in place of the stage select, the song's chart judged
    bool rh_studio;             // --rhythm-studio: the rhythm studio, no session (rhstudio.h)
    RhStudioPad rh_pads[8];     // the rhythm studio's record mode: every gamepad's state at the iterate's top (rh_studio_pad_poll)
    s32 rh_npads;
    const char *rh_record;      // --rh-record SONG: the studio opens on that song's Takes screen, recording armed (rhstudio.h)
    f32 rh_record_speed;        // --rh-speed S (0.5 .. 1.0; default 0.8)
    bool audio_offset_given;    // --audio-offset-ms was on the command line (else the rhythm mode and studio use rhythm/studio.toml's latency_ms)
    u8 turbo_arg;               // --turbo [--turbo-shield]: Project M's Turbo Mode (World.rules.turbo, Melee) in this machine's LOCAL matches (set on the live world each tick; never in a room)
    u8 wide_arg;                // --wide PCT: the wide rule (World.rules.wide, 101 .. 250) in this machine's LOCAL matches (as --items); a room's comes from its theme (theme.toml `wide`)
    u8 items_arg;               // --items N: the item switch (World.rules.items: Smash 4's item module) at frequency 1 .. 5 in this machine's LOCAL matches (as --turbo)
    // --rhythm-fight BPM (rhythmfight.h): two CPU fighters trade normals, every contact on a beat; --rf-every N, --rf-kinds MASK, --rf-no-pack, --rf-no-turbo
    bool rf_on, rf_logged, rf_no_pack, rf_no_turbo;
    RfConfig rfc;
    RhythmFight *rf;
    RfAudio rfa;                 // the hit sounds' peaks against the clicks (an offline --audio-wav run)
    // the fight's game sound (research/ui/rhythm_fight.md §11-13): RF_SND_* (--rf-sound; the studio's "hit sound"), the notes' shift after the
    // planned targets (ticks, --rf-shift; else the mode's default), the blob's envelope (ms; 0: the default), the other game sounds' level in
    // blob mode (0..1), how much of a late blob's start may be skipped (ms, with rf_blob_trim_set; else RF_BLOB_TRIM_MS), the plan moved for a
    // blob whose attack is past the shift (--rf-blob-align; off by default: it costs targets), and the last contact tick a blob or burst was
    // started for
    s32 rf_sound, rf_shift_arg, rfp_shift;   // (rfp_shift: the studio preview's, fixed when it starts)
    bool rf_shift_given;
    f32 rf_blob_hold, rf_blob_decay, rf_others, rf_blob_trim;
    bool rf_blob_trim_set, rf_blob_align;
    RfBlobState rf_blob;         // (rhythmfight_blob_pick's)
    u32 rf_blob_n, rf_blob_fallback;   // (the blobs given, and of them the fallbacks: rhythmfight_blob_pick)
    const char *rf_chart;        // --rf-chart PATH: --rhythm-fight's targets are the chart's notes (list mode), from 1 s after the conductor starts
    bool rf_chart_armed;
    // The rhythm studio's fight preview (rhstudio.h RhStudioMatch fight_*; research/ui/rhythm_fight.md §10): a->rf is its conductor in list mode
    // on the look studio's kind of local session. Until the conductor has started the match steps as usual (loading, the countdown); from then
    // on only rfp_pump steps it, to the song's clock once armed (a chart's notes as targets), and it holds otherwise.
    bool rfp, rfp_armed, rfp_click, rfp_sounds;
    s32 rfp_mode;                // the clock: 0 hold, 1 the song's render position, 2 rfp_ms (an offline run)
    f64 rfp_ms;
    s64 rfp_origin;              // the match tick of song tick 0
    // ...its SOUND GATE (rhstudio.h fight_gate; research/ui/rhythm_fight.md "Sound gate"): a game sound whose event's song time is within
    // [target - pre, target + post] of a target plays at full level, any other at rfp_gate_out (app_audio_set_event_gain); the targets are
    // the conductor's (the armed notes merged), match ticks, ascending.
    bool rfp_gate;
    f32 rfp_gate_pre, rfp_gate_post, rfp_gate_out;
    s32 rfp_sound;               // RF_SND_* (the studio's "hit sound"; the gate above applies in RF_SND_GATE)
    bool rfp_snap;               // the studio's "snap hits" (gate, all: §12's snap; blob: the plan moved for a late attack)
    u32 *rfp_tgt, rfp_ntgt;
    bool bumper_studio;          // --bumper-studio: the victory bumper's studio, no session
    bool silhouette_lab;         // --silhouette-lab: the silhouette lab's window (studio.h silab_*)
    // The victory studio (studio.h BumperStudioMatch, the bumper studio's Victory panel): its match is the look studio's local session with
    // each port a CPU or a pad; the match's last second is kept (a snapshot and the pads from there on) and played again full window as the
    // game plays it: the decision, the transition, the victory screen.
    bool vs_on;                  // the local session is the victory studio's
    u8 vs_cpu_req;               // ...its ports that are CPUs (bit per requested port), their level, the stocks, the stage (-1 the reference one)
    s32 vs_level, vs_stocks, vs_stage;
    bool vs_night;               // ...day (false) or night: set on the session's room before each ending (the transition and the victory screen read it)
    bool vs_ending;              // ...playing the kept ending (full window, the game's own presentation)
    bool vs_fast, vs_fast_quiet; // the studio's fast match (BumperVsSetup.fast): simulated unpaced and unseen until decided; the game muted meanwhile
    u64 vs_rec_ns;               // when the kept match's first tick was recorded (its speed, logged when it's kept)
    bool vs_parked;              // ...the session holds still and unseen (the ending was kept; between endings)
    bool vs_rec;                 // ...the match is on: its pads go into the clip until the results
    bool vs_clip_ok;             // ...the clip is whole (it reached the results)
    u8 *vs_snap;                 // ...the clip's start: a snapshot (fsession_state_size) at the match's first tick
    u64 vs_t0, vs_decided;       // ...its st.tick, and the tick the match was decided at (0: not yet)
    u32 vs_n, vs_cap;            // ...the pads kept from vs_t0 on (vs_clip[i] is tick vs_t0 + i's), to the results' first tick
    PadFrame (*vs_clip)[SESSION_MAX_PLAYERS];
    s32 vs_from;                 // ...where PLAY starts (studio.h BUMPER_FROM_*)
    bool vs_ff;                  // ...PLAY is replaying the match fast (no sound) to vs_ff_to, stopping a frame at each hit kept (matchshot.h)
    u64 vs_ff_to;
    s32 vs_ff_pass;              // ...1: the first replay, choosing the screenshots' frames (every fighter's body box a tick, vs_box); 2: taking them
    u64 vs_scan_to;              // ...where the first replay ends (a little past the decision)
    u32 vs_w0, vs_nbox, vs_capbox;   // ...vs_box[i] is World tick vs_w0 + i's
    MsBox (*vs_box)[KF_PORTS];
    // ...the gallery (vs_scan_done): every landed hit of the first replay (any player's), and the ones the victory screen shows
    NsHit *vs_hits;   // (nightscene.h)
    u32 vs_nhits, vs_caphits, vs_land_prev[KF_PORTS];
    KillRec vs_gal[KF_PER_PLAYER];
    s32 vs_gal_n;
    bool vs_gal_done;            // ...put into the session's kill log (at the decision: vs_gallery_inject)
    MatchDesc vs_desc;           // ...the kept ending's match (a saved one starts its loading from this)
    bool vs_pending;             // ...a saved ending's match is loading: at its first match tick the snapshot goes in and the ending plays
    s32 look_rect[4];            // its area (GL px: x, y from the bottom, w, h; w 0: the window)
    char look_path[1024];        // --look FILE (default <data>/css/look.toml)
    // the playtest (docs/PLAYTEST.md, playtest.h): the pad router's input, a local session's recording and replay,
    // the markers
    bool padrouter_cli;          // --padrouter: the router's input this run (else LocalSettings.padrouter)
    u16 padrouter_port;          // --padrouter-port N (0: the default)
    bool tick_lock;              // --tick-lock: a match's pads come from the router per tick, shared with the emulator (prclient.h)
    const char *lock_log;        // --lock-log FILE: a line per locked tick (tests)
    const char *record_path;     // --record FILE in local play: this session's frames, seed and setup
    PtRecord rec;
    PtReplay replay;             // --replay FILE: a recorded local session played again
    u64 replay_seek;             // --replay-seek TICK: unpaced up to there
    FILE *replay_trace;          // --replay-trace FILE: each replayed tick's fighters as trace lines (probes/TRACE.md)
    u32 seed_override;           // the replay's seed for the local session
    u32 local_seed;              // the local session's seed
    u32 markers_seen;            // the newest marker number already logged and shown
    // the playtest notes (notes.h; developer builds): every local match recorded, push-to-talk voice notes
    const char *notes_dir;       // --notes-dir DIR: the match folders' root (default <cache>/playtest_notes)
    const char *note_wav;        // --note-wav FILE: the microphone's stand-in (tests)
    u64 note_at[8][2];           // --note-at A:B,...: the key held over those match ticks (tests); n of them
    s32 nnote_at, note_at_i;
    bool note_at_down;
    bool note_kb_held;           // the push-to-talk key is down on the keyboard
    u64 pause_quit_at;           // --pause-quit-at T: the pause menu's quit at match tick T (tests); 0 none
    s32 pause_quit_step;
    u64 pause_resume_at, pause_resume_len;   // --pause-resume-at T[:N]: START at match tick T, START again N ticks later (60 by default; tests)
    s32 pause_resume_step;
    u64 notes_match_tick0;       // the session tick the current match began at (the hooks' match ticks count from it)
    u64 content_hash;            // the content table's hash (setup.json)
    bool replay_match;           // --replay of a match folder (notes.h): its snapshot goes in at the replayed match's first tick
    bool replay_match_pending;
    MatchDesc replay_desc;
    void *replay_snap;
    PtHud pthud;
    DataMiss dmiss;              // a game's files lost, a match that can't load: the line shown once (datamiss.h)
    // --players G:F[:C],... (up to four, P1 first; a verify session's cross-game testbed) and --bots LANES (1-based:
    // those players are the app's bot, bot.h, fighting; the others stand still unless a device is bound to them)
    const char *players_arg;
    // --input-opts P<n>[.GAME]:LIST (repeatable) and --room-input-rule NAME=force:V|default|choose,... (repeatable): the players'
    // sim-side input options over their port's default controls profile (ctlprofile.h) and the room's rules over them
    // (sm_inopts.h; research/ui/controls_plan.md). A replay's: the recorded staged bytes (inopts=, inrule= hex lines).
    const char *inopts_args[8], *inrule_args[8];
    s32 ninopts_args, ninrule_args;
    char replay_inopts[2 * sizeof(SmInputOpts) * SESSION_MAX_PLAYERS * MGAME_COUNT + 1];
    char replay_inrule[2 * sizeof(SmInputRule) + 1];
    // --split A,B (research/crossgame.md §18): a split match, P1 picking side A and P2 side B, each
    // GAME:FIGHTER[:COSTUME][@[GAME:]STAGE] (the stage's game: the fighter's unless named); --split-rules G,C,E,B,M (the
    // line's gain, clamp, ease, band, margin: sm_split.h SplitRule's bytes, 0 each default)
    const char *split_arg, *split_rules_arg;
    bool split;
    s32 split_sgame[2];
    char split_stage[2][64];
    u8 split_rule[5];
    s32 nplayers;
    bool split_pairs;   // --split with a pair for every player (a Half n Half match)
    s32 pl_game[SESSION_MAX_PLAYERS], pl_costume[SESSION_MAX_PLAYERS];
    char pl_fighter[SESSION_MAX_PLAYERS][64];
    char pl_hybrid[SESSION_MAX_PLAYERS][128];   // --players G:hybrid=ID: a hybrid's definition (research/crossgame.md §19)
    // --players G:F[:C]+G:F[:C]... : a to-the-beat rotation's other fighters (research/crossgame.md §20), with --beat
    // BPM[,EVERY[,OFFSET]][,late|skip] (sm_beat.h BeatRule)
    s32 pl_nrot[SESSION_MAX_PLAYERS];
    s32 pl_rot_game[SESSION_MAX_PLAYERS][MATCH_ROT_MAX - 1], pl_rot_costume[SESSION_MAX_PLAYERS][MATCH_ROT_MAX - 1];
    char pl_rot_fighter[SESSION_MAX_PLAYERS][MATCH_ROT_MAX - 1][64];
    const char *beat_arg;
    // --stage-cycle G:STAGE,G:STAGE,... (--stage-cycle-every N[s|b|t], --stage-cycle-defer N[s|b|t]): the match's stage changes to the next
    // of the list on a schedule, the fighters playing on (core/sm_cycle.h, app/stagecycle.h; FRONTEND.md "Stage cycle")
    const char *cycle_arg, *cycle_every_arg, *cycle_defer_arg;
    u8 pve_kind[BEN_KINDS];      // --pve-enemy brawl:NAME[,NAME..] | brawl:random[:SEED] --pve-count N (debug): Brawl's Subspace enemy kinds (kBrawlEnemyNames; brawl_enemy.h's kind list), all zero none
    bool pve_draw;               // brawl:random: each enemy's kind drawn from pve_kind (ben_draw) with pve_seed
    u32 pve_seed;
    s32 pve_count;               // how many the match starts with (the kinds taken in turn)
    s32 boss_kind, boss_level, boss_hp;   // --boss melee:NAME [--boss-level 1..6] [--boss-hp N] (debug): the boss's Melee fighter kind + 1 (kMeleeBosses), 0: none; level 0..5; the stamina, 0: by level
    const char *pack_arg;       // --pack: the param pack to play with (an id, a name or a hash in the packs), resolved after the store opens
    PackStore *packs;           // this machine's param packs (packlib.h)
    u64 pack_hash;              // the pack a local match, or a room this machine hosts, plays with (0 none)
    BeatRule beat_rule;
    // --video PATH [--video-hold N]: the video-mask stage (research/crossgame.md §21): each --players rotation of two is the
    // player's white and black fighter; the mask is the video's, preprocessed into the import cache (vmask.h)
    const char *vmask_path;
    s32 vmask_hold;
    s32 stocks_arg;             // --stocks N: the quick match's stocks per player (0: the menus' default, FSESSION_STOCKS)
    VMaskFile vmf;
    VmaskView *vmview;
    // --bots-idle: they stand (neutral input in a match) until toggled live (the router's chord + B/X/Y/A, `padrouter
    // bot`, Shift+F2..F4 / F10): bot_live is the lanes fighting now. Their frames are recorded either way (in[]).
    const char *bots_arg;
    u8 bot_lanes, bot_live;
    bool bots_idle;
    // --cpus LANES (1-based) [--cpu-level N]: those quick-match players are CPU players (FRONTEND §3.13 "CPU players"),
    // driven inside the session's tick (cpu.h), at level N (default 5)
    const char *cpus_arg;
    u8 cpu_lanes;
    s32 cpu_level;
    bool replay_no_cpus_key;     // a --replay whose descriptor predates the cpus= key (playtest.h): --cpus must be given again
    Bot lbot[SESSION_MAX_PLAYERS];
    // the playtest's diagnostics (applog.h, report.h): the log folder (also with --no-log: a report still reads it),
    // the room code the log's name already has, the report page's upload
    char log_dir[1024];
    char logged_room[16];
    ReportSend report;
} App;

// Whether a studio covers the window (it takes the keyboard and mouse; no shell under it).
static bool studio_up(void) { return rhstudio_is_open() || bumperstudio_is_open() || skinstudio_is_open() || portraitstudio_is_open() || posestudio_is_open() || lookstudio_is_open() || artstudio_is_open(); }

static App s_app;

static void stutter_sink(const char *line) { SDL_Log("%s", line); }

// A lab mode commit into the session: a room stamps it on the next tick (netplay_commit), a local match applies it now.
static bool lab_sink(void *user, u32 key, u32 owner, f32 value)
{
    App *a = user;
    if (a->np) return netplay_commit(a->np, key, owner, value);
    if (!a->local) return false;
    u32 bits;
    memcpy(&bits, &value, sizeof bits);
    SessionCommit c = { 0, key, owner, bits };
    fsession_apply_commits(a->local, &c, 1);
    return true;
}

static FSession *app_session(App *a) { return a->np ? netplay_fsession(a->np) : a->local; }

// The pause menu's local side (ui/pausemenu.h). Whether stream i plays on this machine: every stream of a local session, this
// machine's own in a room.
// Lab mode's panel opens only in a developer build (pausemenu.h: a room's LAB MODE row is N/A without it).
#if defined(SM_DEV_TOOLS) && SM_DEV_TOOLS
#define SM_DEV_LAB 1
#else
#define SM_DEV_LAB 0
#endif
static bool stream_is_local(const App *a, s32 i) { return a->np ? i == a->np->me && !netplay_watching(a->np) : a->local != NULL; }

// Once a frame: LAB MODE taken in the menu (a change of MenuState.pause_lab) by a player of this machine toggles the lab panel, as the
// shell's old toggle did (local UI only: it stays up after resuming); the menu's ON / OFF follows the panel.
static void pause_menu_frame(App *a)
{
    FSession *s = app_session(a);
    if (!s) {
        a->pause_lab_session = NULL;
        return;
    }
    const MenuState *m = &s->st.menus;
    if (a->pause_lab_session != s) a->pause_lab_session = s, a->pause_lab_seen = m->pause_lab;
    if (m->pause_lab != a->pause_lab_seen) {
        a->pause_lab_seen = m->pause_lab;
        if (stream_is_local(a, m->pause_lab_by) && !a->replay.on && SM_DEV_LAB) a->insp.lab.show = !a->insp.lab.show;
    }
    s->lab_shown = a->insp.lab.show;
    if (!(s->st.phase == SESSION_MATCH && m->paused) || a->shell.open) s->pause_hover = 0;
}

// The mouse over the pause menu (its rows are drawn by the session; the mouse is not in the input stream). Hover shows; a click on
// LAB MODE toggles this machine's panel at once (any machine: it is local UI), a click on RESUME or QUIT is the owner's START or Z
// on the next tick when the owner plays here. True when the event was the menu's.
static bool pause_menu_mouse(App *a, const SDL_Event *ev, f32 ww, f32 wh, const f32 vis[4])
{
    FSession *s = app_session(a);
    if (!s || a->shell.open || s->st.phase != SESSION_MATCH || !s->st.menus.paused) return false;
    f32 x, y;
    if (ev->type == SDL_EVENT_MOUSE_MOTION) x = ev->motion.x, y = ev->motion.y;
    else if (ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN && ev->button.button == SDL_BUTTON_LEFT) x = ev->button.x, y = ev->button.y;
    else return false;
    x = vis[0] + x / (ww > 0.0F ? ww : 1.0F) * (vis[2] - vis[0]);
    y = vis[1] + y / (wh > 0.0F ? wh : 1.0F) * (vis[3] - vis[1]);
    const s32 row = pausemenu_row_at(x, y, pausemenu_has_lab(s->networked));
    s->pause_hover = (u8)(row + 1);
    if (ev->type != SDL_EVENT_MOUSE_BUTTON_DOWN || row < 0) return false;
    const s32 o = s->st.menus.pause_owner;
    if (row == PAUSE_ROW_LAB) {
        if (!a->replay.on && SM_DEV_LAB) a->insp.lab.show = !a->insp.lab.show;
        s->lab_shown = a->insp.lab.show;
    } else if (stream_is_local(a, o) && !a->replay.on) {
        a->pause_click = row == PAUSE_ROW_QUIT ? PAD_Z : PAD_START;
        a->pause_click_stream = o;
    }
    return true;
}

// A pending click of the pause menu into this tick's frames (local: every stream's; a room: this machine's one frame, `own`).
static void pause_click_apply(App *a, PadFrame *in, s32 n, PadFrame *own)
{
    if (!a->pause_click) return;
    if (own) own->buttons |= a->pause_click;
    else if (a->pause_click_stream >= 0 && a->pause_click_stream < n) in[a->pause_click_stream].buttons |= a->pause_click;
    a->pause_click = 0;
}

// --- demo script (for --screenshot) ------------------------------------------------------------

// --css-cpu: P1's pad, from the screen it sees: join, A on P2's CPU tag, A on Melee's Fox (the token placed), A on the
// level's right half up to 8, A on P3's tag, then Ultimate's Pikachu: hovered with the token in hand (mode 1) or placed
// (mode 2, P1 then hovering its own fighter). A goes down only with the cursor inside, on even ticks (every press an edge).
static PadFrame css_cpu_script(const FSession *s, u64 t, s32 mode)
{
    PadFrame p;
    memset(&p, 0, sizeof p);
    const MenuState *m = &s->st.menus;
    const SessionContent *c = s->content;
    if (!m->active[0]) {
        if (t >= 2 && !(t & 1u)) p.buttons = PAD_A;
        return p;
    }
    const s32 g1 = (c->games & (1u << MGAME_MELEE)) ? MGAME_MELEE : c->default_game;
    const s32 g2 = (c->games & (1u << MGAME_ULTIMATE)) ? MGAME_ULTIMATE : c->default_game;
    s32 fox = session_cell_find_in(c, "fox", g1), pika = session_cell_find_in(c, "pikachu", g2);
    if (fox < 0) fox = session_cell_find(c, "fox");
    if (pika < 0) pika = session_cell_find(c, "pikachu");
    UiRect r;
    bool press = true;
    if (!css_is_cpu(m, 1)) r = css_cpu_toggle_rect(m, c, 1);
    else if (m->carry[0] == 1) r = css_cell_aim(m, c, 1, fox);
    else if (m->cpu_level[1] < 8) r = css_cpu_level_rect(m, c, 1), r.x += r.w * 0.6F, r.w *= 0.3F;
    else if (!css_is_cpu(m, 2)) r = css_cpu_toggle_rect(m, c, 2);
    else if (m->carry[0] == 2) r = css_cell_aim(m, c, 2, pika), press = mode >= 2;
    else r = css_cell_aim(m, c, 0, m->pick[0]), press = false;
    f32 dx = r.x + r.w * 0.5F - m->cursor_x[0], dy = r.y + r.h * 0.5F - m->cursor_y[0];
    p.sx = (s8)(dx > 6.0F ? 127 : dx < -6.0F ? -127 : dx > 0.4F ? 40 : dx < -0.4F ? -40 : 0);
    p.sy = (s8)(dy > 6.0F ? -127 : dy < -6.0F ? 127 : dy > 0.4F ? -40 : dy < -0.4F ? 40 : 0);
    UiRect in = { r.x + r.w * 0.2F, r.y + r.h * 0.2F, r.w * 0.6F, r.h * 0.6F };
    if (press && ui_hit(in, m->cursor_x[0], m->cursor_y[0]) && !(t & 1u)) p.buttons = PAD_A, p.sx = p.sy = 0;
    return p;
}

// --demo-fight's script (also the bumper studio's sample fights, which run without --quick): both players close in and
// attack each other.
static PadFrame demo_fight_pad(const App *a, u64 t, s32 port)
{
    PadFrame p;
    memset(&p, 0, sizeof p);
    if (a->demo_fight && t > 20) { // close in, then jabs and a forward smash now and then, both sides
        const World *w = a->local ? &a->local->sim.world : NULL;
        if (!w || w->nentities < 2) return p;
        if (a->demo_final && port != 0) {   // (--demo-final-blow: P2 stands; on its first stock it steps back toward the stage's middle, so the lead-in's hits
            // don't push it off (the replay's moments); on its last it walks off the revival platform (Ultimate's takes a stock from a fighter left standing on it)
            const Entity *me = player_active_c(w, port), *p1 = player_active_c(w, 0);
            const f32 us = me ? sm_game_scale(world_assets(w), me->game, w->rules.xg_size) : 1.0F;
            if (me && w->rules.stocks[port] > 1 && me->game != SM_GAME_SSB64) {   // (not on SSB64: the pipes of its --stage 2 would take it away)
                const f32 x = me->posture.pos.x * us;
                if (x > 10.0F || x < -10.0F) p.sx = x > 0.0F ? -127 : 127;
            } else if (me && p1 && !a->demo_final_go && (me->posture.pos.y - p1->posture.pos.y) * us > 3.0F) {
                p.sx = me->posture.pos.x > p1->posture.pos.x ? -127 : 127;   // (walked off it, onto the stage)
            }
            return p;
        }
        // each player's active body (a partner, form or companion takes a slot of its own), in canonical
        // units (a mixed match's fighters each have their own game's)
        const Entity *me = player_active_c(w, port), *them = player_active_c(w, port ^ 1);
        if (!me || !them) return p;
        const MatchAssets *as = world_assets(w);
        f32 dx = them->posture.pos.x * sm_game_scale(as, them->game, w->rules.xg_size) -
                 me->posture.pos.x * sm_game_scale(as, me->game, w->rules.xg_size);
        s8 toward = dx > 0.0F ? 127 : -127;
        u64 k = (t + (u64)port * 23u) % 60u;
        // (the match starts on a varying session tick: count from GO) --demo-final-blow: on P2's first stock jabs and up smashes (the replay's moments);
        // on its last, nothing until it stands at 300%, then a smash, no jabs
        const bool lead_in = a->demo_final && w->rules.stocks[1] > 1;
        if (a->demo_final) k = !w->go_tick || w->tick < w->go_tick ? 99u : lead_in ? (w->tick - w->go_tick) % 60u : a->demo_final_go ? (w->tick - w->go_tick) % 40u : 99u;
        // 12 canonical units apart (the game's own units: SSB64's are 1/30 of them)
        const GameModule *gm = me->game < SM_GAME_COUNT ? world_assets(w)->games[me->game] : NULL;
        f32 near = a->demo_final ? 12.0F : 12.0F / (gm && gm->unit_scale > 0.0F ? gm->unit_scale : 1.0F);   // (--demo-final-blow: dx is canonical; SSB64's P1 otherwise swings from its spawn)
        if (dx > near || dx < -near) p.sx = toward;
        else if (k < 3 && lead_in && me->game != SM_GAME_SSB64) p.cy = 127;   // (the lead-in: an up smash, so P2, who never recovers, stays on the stage; SSB64's C buttons jump)
        else if (k < 3) p.cx = toward;                                   // forward smash
        else if ((!a->demo_final || lead_in) && k > 20 && (k & 7u) == 0) p.buttons = PAD_A;   // jabs
        else if ((dx > 0.0F) != (me->posture.facing > 0)) p.sx = (s8)(toward / 3);   // face them
        return p;
    }
    return p;
}



// The match HUD under the pause camera (FRONTEND §3.10 "The pause menu"): gone while the pause camera frames the paused match,
// and from the first frame after the pause faded back in over PCAM_HUD_IN_TICKS of World time (`tw`: tick + alpha), while the camera
// eases back on its own. Presentation only. (Until 2026-12-20 the HUD waited for the camera's ease back, up to a second.)
#define PCAM_HUD_IN_TICKS 6.0F
static void pcam_hud_fade(App *a, f32 tw)
{
    if (a->pcam.on && a->pcam.paused) {
        a->pcam_hud_gone = 1.0F, a->pcam_hud_in = false;
        return;
    }
    if (a->pcam_hud_gone >= 1.0F && !a->pcam_hud_in) a->pcam_hud_in = true, a->pcam_hud_t0 = tw;   // (the first frame after it)
    if (!a->pcam_hud_in) return;
    const f32 k = (tw - a->pcam_hud_t0) / PCAM_HUD_IN_TICKS;
    if (k >= 1.0F || k < 0.0F) a->pcam_hud_gone = 0.0F, a->pcam_hud_in = false;   // (in; or time went back: a rewind, a seek)
    else a->pcam_hud_gone = 1.0F - k;
}

// $SM_DEMO_SCRIPT's `percent <port> <value>` lines (the tests' scripts have them: "percent 1 70"): the fighter of that port starts the match with that
// damage, set once when the countdown ends. Dev screenshots only (the sim is untouched: a frontend-side write of Fighter.percent between two steps).
static void demo_percent(App *a)
{
    if (a->demo_long && a->local) {   // --demo-long-match: every 120 World ticks from GO both fighters take 14% more ($SM_DEMO_RAMP: that many), so the brawl ends in KOs
        World *w = &a->local->sim.world;
        static u64 last_step = ~0ull;
        const u64 step = w->go_tick && w->tick >= w->go_tick ? (w->tick - w->go_tick) / 120u : ~0ull;
        if (step != ~0ull && step != last_step) {
            last_step = step;
            for (s32 i = 0; i < w->nentities; i++)
                if (w->entities[i].kind == SM_KIND_FIGHTER && w->entities[i].fighter.body == 0) w->entities[i].fighter.percent += SDL_getenv("SM_DEMO_RAMP") ? (f32)SDL_atof(SDL_getenv("SM_DEMO_RAMP")) : 14.0F;
        }
        return;
    }
    if (a->demo_final && a->local) {   // --demo-final-blow: P2's first stock takes P1's jabs and up smashes, at +200% from 12 s so the next hit KOs it (the MLG replay's
        // moments: mlgdirector.c "MLG_REPLAY"); 4 s after it lost it and back on the stage, 300% on its last (the final blow's smash: P1 waits for it)
        World *w = &a->local->sim.world;
        static u64 go;
        static u32 ko, step;
        if (!w->go_tick || w->tick < w->go_tick) return;
        if (go != w->go_tick) go = w->go_tick, ko = 0, step = 0, a->demo_final_go = false;
        // (the 300% once P2 is down from the revival platform, level with P1 on the stage: Ultimate takes a stock from a fighter whose percent is written there)
        const Entity *p1 = player_active_c(w, 0), *p2 = player_active_c(w, 1);
        const f32 dy = p1 && p2 ? (p2->posture.pos.y - p1->posture.pos.y) * sm_game_scale(world_assets(w), p2->game, w->rules.xg_size) : 1e9F;
        const s32 add = step == 0 && w->rules.stocks[1] > 1 && w->tick >= go + 720u ? 1 : ko && step < 2 && w->tick >= ko + 240u && dy < 3.0F && dy > -3.0F ? 2 : 0;
        if (w->rules.stocks[1] == 1 && !ko) ko = w->tick;
        if (!add) return;
        for (s32 i = 0; i < w->nentities; i++)
            if (w->entities[i].kind == SM_KIND_FIGHTER && w->entities[i].fighter.port == 1 && w->entities[i].fighter.body == 0)
                w->entities[i].fighter.percent = add == 1 ? w->entities[i].fighter.percent + 200.0F : 300.0F;
        step = (u32)add;
        SDL_Log("demo-final-blow: step %d at World tick %u (P2 %d stocks, P1 %d)", (int)add, (unsigned)w->tick, (int)w->rules.stocks[1], (int)w->rules.stocks[0]);
        if (add == 2) a->demo_final_go = true;
        return;
    }
    const char *path = SDL_getenv("SM_DEMO_SCRIPT");
    if (!a->quick || !path || !a->local) return;
    static struct { s32 port; f32 pct; } pc[8];
    static int n = -1;
    static u64 applied_go;
    if (n < 0) {
        n = 0;
        FILE *f = fopen(path, "r");
        char ln[256];
        while (f && fgets(ln, sizeof ln, f) && n < 8) {
            s32 pt;
            f32 v;
            if (sscanf(ln, "percent %d %f", &pt, &v) == 2) pc[n].port = pt, pc[n].pct = v, n++;
        }
        if (f) fclose(f);
    }
    World *w = &a->local->sim.world;
    if (!n || !w->go_tick || w->tick < w->go_tick || applied_go == w->go_tick) return;
    applied_go = w->go_tick;
    for (int k = 0; k < n; k++)
        for (s32 i = 0; i < w->nentities; i++)
            if (w->entities[i].kind == SM_KIND_FIGHTER && w->entities[i].fighter.port == pc[k].port && w->entities[i].fighter.body == 0) w->entities[i].fighter.percent = pc[k].pct;
}

// --event with --screenshot: the picker's cursor goes to the event's tile and picks it 3.5 s into the stage select; its screen ends by P1's press.
static PadFrame demo_event(const FSession *s, s32 port)
{
    PadFrame p;
    memset(&p, 0, sizeof p);
    const FsState *st = &s->st;
    if (st->phase == SESSION_EVENT) {
        if (port == 0 && st->timer == SEVENT_LEAD + SEVENT_READ_AT + 40u) p.buttons = PAD_A;
        return p;
    }
    if (st->party.picker != port) return p;
    const UiRect r = stagesel_random_rect(st, s->content);
    const f32 dx = r.x + r.w * 0.5F - st->menus.cursor_x[port], dy = r.y + r.h * 0.5F - st->menus.cursor_y[port];
    const u64 t = st->tick - st->phase_tick;
    if (t < 40) return p;
    if (fabsf(dx) > 3.0F) p.sx = dx > 0.0F ? 70 : -70;
    if (fabsf(dy) > 3.0F) p.sy = dy > 0.0F ? -70 : 70;   // (the stick's up is the screen's)
    if (!p.sx && !p.sy && t >= 210 && !(t & 1u)) p.buttons = PAD_A;
    return p;
}

static s32 find_stage(const SessionContent *c, s32 g, const char *name);

static PadFrame demo_input(const App *a, u64 t, s32 port)
{
    PadFrame p;
    memset(&p, 0, sizeof p);
    if (a->event_arg && a->local && (a->local->st.phase == SESSION_STAGE || a->local->st.phase == SESSION_EVENT)) return demo_event(a->local, port);
    // $SM_DEMO_START=TICK (dev, with --screenshot and $SM_CSS_TARGETS): P1 presses START at that tick, the select screen's confirm (a theme's music
    // from the select through LOADING into the match: tools' --audio-wav runs)
    if (port == 0 && !a->quick && SDL_getenv("SM_DEMO_START") && t == (u64)atoll(SDL_getenv("SM_DEMO_START"))) return (p.buttons = PAD_START, p);
    // $SM_DEMO_STAGE=N (dev captures, with $SM_DEMO_START: a stage picked for a whole flow into the match): N ticks into the stage select its picker presses A, every other tick, on whatever the
    // cursor rests on (it starts mid-screen, on a stage), and so through the music popup
    if (!a->quick && a->local && a->local->st.phase == SESSION_STAGE && SDL_getenv("SM_DEMO_STAGE") && port == a->local->st.party.picker &&
        a->local->st.tick >= a->local->st.phase_tick + (u64)atoll(SDL_getenv("SM_DEMO_STAGE")) && !(t & 1u))
        return (p.buttons = PAD_A, p);
    // $SM_DEMO_RESULTS_START=N (dev, captures): P1 presses START N ticks into the results, leaving the victory screen (its song's fade-out: audio.c nv_leave)
    if (port == 0 && a->local && a->local->st.phase == SESSION_RESULTS && SDL_getenv("SM_DEMO_RESULTS_START") &&
        a->local->st.timer >= (u32)atoi(SDL_getenv("SM_DEMO_RESULTS_START")) && (a->local->st.timer & 7u) < 2u)
        return (p.buttons = PAD_START, p);
    if (a->quick && SDL_getenv("SM_DEMO_SCRIPT")) {
        // $SM_DEMO_SCRIPT=FILE: a scenario's input lines ("<tick> <port> <buttons ABXYZLR (C-up U, C-down D) or -> <sx> <sy>", as the
        // tests' scripts), ticks counted from GO; the last line at or before the tick holds. Dev screenshots only.
        static struct { u32 t; s32 port, sx, sy, cx, cy; u32 b; } lines[512];
        static int n = -1;
        if (n < 0) {
            n = 0;
            FILE *f = fopen(SDL_getenv("SM_DEMO_SCRIPT"), "r");
            char ln[256], bt[32];
            while (f && fgets(ln, sizeof ln, f) && n < 512) {
                u32 tk; s32 pt, sx, sy, cx = 0, cy = 0;
                if (sscanf(ln, "%u %d %31s %d %d %d %d", &tk, &pt, bt, &sx, &sy, &cx, &cy) < 5) continue;   // + the C-stick
                u32 b = 0;
                for (char *c = bt; *c; c++) b |= *c == 'A' ? PAD_A : *c == 'B' ? PAD_B : *c == 'X' ? PAD_X : *c == 'Y' ? PAD_Y : *c == 'Z' ? PAD_Z : *c == 'L' ? PAD_L : *c == 'R' ? PAD_R : *c == 'U' ? PAD_CUP : *c == 'D' ? PAD_CDOWN : *c == 'u' ? PAD_DUP : *c == 'd' ? PAD_DDOWN : *c == 'l' ? PAD_DLEFT : *c == 'r' ? PAD_DRIGHT : *c == 'S' ? PAD_START : 0u;   // (lower case: the D-pad, the taunts; S: START)
                lines[n].t = tk, lines[n].port = pt, lines[n].sx = sx, lines[n].sy = sy, lines[n].cx = cx, lines[n].cy = cy, lines[n].b = b, n++;
            }
            if (f) fclose(f);
        }
        const World *w = a->local ? &a->local->sim.world : NULL;
        // (World.tick, not the session's: the match starts some ticks into the session, and go_tick counts World ticks)
        u64 wt = w ? w->tick : t, gt = w && w->go_tick ? (wt >= w->go_tick ? wt - w->go_tick : 0) : wt;
        // ($SM_DEMO_SESSION_TICKS: the session's ticks since the match began instead, which run on through a pause: the pause camera's shots)
        if (SDL_getenv("SM_DEMO_SESSION_TICKS") && a->local) gt = a->local->st.phase == SESSION_MATCH && t >= a->local->st.phase_tick ? t - a->local->st.phase_tick : 0;
        for (int i = 0; i < n; i++)
            if (lines[i].port == port && lines[i].t <= gt) p.buttons = (u16)lines[i].b, p.sx = (s8)lines[i].sx, p.sy = (s8)lines[i].sy, p.cx = (s8)lines[i].cx, p.cy = (s8)lines[i].cy;
        return p;
    }
    if (!a->quick && SDL_getenv("SM_CSS_SWEEP")) {
        // dev perf runs (tools/dev/csssweep.py; with --css-demo for a live session, $SM_CSS_LOADLOG for cssview's load lines):
        // $SM_CSS_SWEEP="id@game,id@game,..." P1 joins, then steers onto each fighter in turn and rests $SM_CSS_SWEEP_DWELL ticks
        // on it (default 90), then presses X every $SM_CSS_SWEEP_FLICK ticks (0, the default: none) $SM_CSS_SWEEP_FLICKS times
        // (default 8), rests the dwell again, and goes on to the next. Each step is logged with its tick ("cssweep:").
        // $SM_CSS_SWEEP_SELECT=N: A (the lock-in) N ticks after it lands on each one (a press while its model may still load).
        static s32 idx, phase, nfl;
        static u64 since;
        if (port != 0) return p;
        const FSession *s = app_session((App *)a);
        if (!s || !s->content || s->st.phase != SESSION_CSS) return p;
        const MenuState *m = &s->st.menus;
        if (!m->active[0]) {
            if (t >= 2 && !(t & 1u)) p.buttons = PAD_A;
            return p;
        }
        char spec[1024], id[48] = { 0 };
        snprintf(spec, sizeof spec, "%s", SDL_getenv("SM_CSS_SWEEP"));
        s32 n = 0, game = -1;
        for (char *tok = strtok(spec, ","); tok; tok = strtok(NULL, ","), n++)
            if (n == idx) {
                char *at = strchr(tok, '@');
                if (at) *at = 0, game = atoi(at + 1);
                snprintf(id, sizeof id, "%s", tok);
            }
        const s32 dwell = SDL_getenv("SM_CSS_SWEEP_DWELL") ? atoi(SDL_getenv("SM_CSS_SWEEP_DWELL")) : 90;
        const s32 flick = SDL_getenv("SM_CSS_SWEEP_FLICK") ? atoi(SDL_getenv("SM_CSS_SWEEP_FLICK")) : 0;
        const s32 flicks = SDL_getenv("SM_CSS_SWEEP_FLICKS") ? atoi(SDL_getenv("SM_CSS_SWEEP_FLICKS")) : 8;
        if (idx >= n) {
            if (phase != 9) phase = 9, SDL_Log("cssweep: tick %llu: done", (unsigned long long)t), ((App *)a)->quit_at = t + 30;
            return p;
        }
        const s32 cell = game >= 0 ? session_cell_find_in(s->content, id, game) : session_cell_find(s->content, id);
        if (cell < 0) {
            SDL_Log("cssweep: %s@%d: no such cell", id, (int)game);
            idx++, phase = 0;
            return p;
        }
        if (phase == 0) {   // steering onto it
            const UiRect r = css_cell_aim(m, s->content, 0, cell);
            const f32 dx = r.x + r.w * 0.5F - m->cursor_x[0], dy = r.y + r.h * 0.5F - m->cursor_y[0];
            p.sx = (s8)(dx > 6.0F ? 127 : dx < -6.0F ? -127 : dx > 0.4F ? 40 : dx < -0.4F ? -40 : 0);
            p.sy = (s8)(dy > 6.0F ? -127 : dy < -6.0F ? 127 : dy > 0.4F ? -40 : dy < -0.4F ? 40 : 0);
            if (ui_hit(r, m->cursor_x[0], m->cursor_y[0]) && m->pick[0] == cell) {
                phase = 1, since = t, nfl = 0;
                SDL_Log("cssweep: tick %llu: on %s@%d", (unsigned long long)t, id, (int)game);
            }
            return p;
        }
        const char *sel = SDL_getenv("SM_CSS_SWEEP_SELECT");
        if (phase == 1 && sel && t - since == (u64)atoi(sel)) {
            p.buttons = PAD_A;
            SDL_Log("cssweep: tick %llu: selecting %s@%d", (unsigned long long)t, id, (int)game);
            return p;
        }
        if (phase == 1 && t - since >= (u64)dwell) {
            if (flick > 0 && nfl == 0) phase = 2, since = t, SDL_Log("cssweep: tick %llu: flicking %s@%d", (unsigned long long)t, id, (int)game);
            else idx++, phase = 0, SDL_Log("cssweep: tick %llu: leaving %s@%d", (unsigned long long)t, id, (int)game);
            return p;
        }
        if (phase == 2) {
            if ((t - since) % (u64)flick == 0) {
                p.buttons = PAD_X, nfl++;
                if (nfl >= flicks) phase = 1, since = t;
            }
            return p;
        }
        return p;
    }
    if (a->css_demo && !SDL_getenv("SM_CSS_TARGETS")) { // character select, live: four players join and sweep their cursors (the lenses)
        // ($SM_CSS_TARGETS with --css-demo: that script instead, live: the stutter tests' skin flicking, tools/test_app_audio_load.py)
        if (t == (u64)(10 + 7 * port)) p.buttons = PAD_A;
        f32 ph = (f32)t * 0.013F * (1.0F + 0.3F * (f32)port) + (f32)port * 1.7F;
        p.sx = (s8)(90.0F * SDL_sinf(ph)), p.sy = (s8)(90.0F * SDL_cosf(ph * 1.3F));
        return p;
    }
    if (a->ui_demo && !a->quick) { // the menus' sounds (FRONTEND §3.19), each action at a known tick
        // (live, without --screenshot: the same script, then the match it starts runs on; FRONTEND §3.14 "Lifecycle")
        static const struct { u16 t; u8 port; u16 buttons; s8 sx, sy; u8 len; } kSteps[] = {
            { 2, 0, PAD_A, 0, 0, 1 },        // P1 joins: forward
            { 10, 0, 0, 127, 0, 30 },        // across the roster: css_hover
            { 41, 0, 0, -127, 0, 30 },       // and back onto Mario
            { 80, 0, PAD_X, 0, 0, 1 },       // css_costume
            { 90, 0, PAD_A, 0, 0, 1 },       // css_select
            { 100, 1, PAD_A, 0, 0, 1 },      // P2 joins: forward
            { 110, 1, PAD_B, 0, 0, 1 },      // and leaves: back
            { 120, 0, PAD_B, 0, 0, 1 },      // P1 unlocks: back
            { 130, 0, PAD_A, 0, 0, 1 },      // and locks again: css_select
            { 140, 0, PAD_START, 0, 0, 1 },  // confirm: the stage select
            { 160, 0, 0, 127, 127, 9 },      // stage_move (up-right over the first row)
            { 169, 0, 0, 127, 0, 20 },
            { 200, 0, PAD_B, 0, 0, 1 },      // back to the character select
            { 210, 0, PAD_START, 0, 0, 1 },  // confirm again
            { 230, 0, 0, 0, 127, 7 },        // stage_move (up from Dream Land)
            { 250, 0, PAD_A, 0, 0, 1 },      // stage_select (the track popup, if the theme has one)
            { 280, 0, PAD_DDOWN, 0, 0, 1 },  // its cursor
            { 300, 0, PAD_A, 0, 0, 1 },      // its choice: confirm
        };
        for (u32 k = 0; k < SM_ARRAY_COUNT(kSteps); k++)
            if ((s32)kSteps[k].port == port && t >= kSteps[k].t && t < (u64)kSteps[k].t + kSteps[k].len)
                p.buttons |= kSteps[k].buttons, p.sx = kSteps[k].sx ? kSteps[k].sx : p.sx, p.sy = kSteps[k].sy ? kSteps[k].sy : p.sy;
        if (port == 0 && SDL_getenv("SM_DEMO_PAUSE")) {   // dev: the match started at 250 is paused at 400 and quit to the select screen at 420
            // ($SM_DEMO_PAUSE=lab: down to LAB MODE at 410, A on it at 420 (the lab panel shows), START resumes at 440)
            const bool lab = !strcmp(SDL_getenv("SM_DEMO_PAUSE"), "lab");
            if (t == 400 || (lab && t == 440)) p.buttons |= PAD_START;
            if (lab && t == 410) p.buttons |= PAD_DDOWN;
            if (t == 420) p.buttons |= lab ? PAD_A : PAD_Z;
        }
        return p;
    }
    if (!a->quick && a->css_cpu) {   // character select: P1 adds two CPUs with its cursor (FRONTEND §3.13 "CPU players")
        const FSession *s = app_session((App *)a);
        if (port != 0 || !s || !s->content || s->st.phase != SESSION_CSS) return p;
        return css_cpu_script(s, t, a->css_cpu);
    }
    if (!a->quick && a->css_random) { // character select: P1 joins and steers onto the Random button (A on it), P2 hovers
        const FSession *s = app_session((App *)a);
        if (port == 0 && t == 2) p.buttons = PAD_A;
        if (port == 0 && t > 4 && s && s->content && s->st.phase == SESSION_CSS) {
            UiRect r = css_random_aim(&s->st.menus, s->content);
            f32 dx = r.x + r.w * 0.5F - s->st.menus.cursor_x[0], dy = r.y + r.h * 0.5F - s->st.menus.cursor_y[0];
            p.sx = (s8)(dx > 6.0F ? 127 : dx < -6.0F ? -127 : dx > 0.5F ? 40 : dx < -0.5F ? -40 : 0);
            p.sy = (s8)(dy > 6.0F ? -127 : dy < -6.0F ? 127 : dy > 0.5F ? -40 : dy < -0.5F ? 40 : 0);
            if ((t == 100 && a->css_random >= 2) || (t == 130 && a->css_random >= 3)) p.buttons = PAD_A;
        }
        if (port == 1 && t == 5) p.buttons = PAD_START;
        if (port == 1 && t > 8 && t < 40) p.sx = 127, p.sy = -60;
        return p;
    }
    if (!a->quick && SDL_getenv("SM_CSS_TARGETS")) {
        // dev screenshots: $SM_CSS_TARGETS="port:id[@game][:lock[N]],..." (e.g. "0:bowser@4:lock,1:kirby@1"; id "stock": the stock count): each port named joins and
        // steers its cursor onto that fighter's cell (game: ManifestGame, else the content's own pick), A on it with :lock;
        // "~N" after the game ("koopajr@4~1:lock") presses X on the cell until its costume is N (costname.h's shots)
        const FSession *s = app_session((App *)a);
        char spec[256], id[48] = { 0 };
        snprintf(spec, sizeof spec, "%s", SDL_getenv("SM_CSS_TARGETS"));
        // ":lockN" presses A no sooner than tick N (the players' lock-ins in a chosen order: the fighters' draw order)
        s32 game = -1, want_costume = -1, lock_at = 0;
        bool lock = false, mine = false;
        char want_mii[8] = { 0 };   // ":mii=3121": a Mii's loadout, set by its cursor on the four boxes once locked; ":hov=N": then the cursor rests on box N (0..3)
        s32 hov = -1, cycle = 0;   // ":cycle=N": once locked, the cursor goes to the player's box and A clicks it N times (the group's bodies, css.c)
        for (char *tok = strtok(spec, ","); tok && !mine; tok = strtok(NULL, ",")) {
            int pt = -1;
            char rest[64] = { 0 };
            if (sscanf(tok, "%d:%63s", &pt, rest) != 2 || pt != port) continue;
            // Half n Half: "A+B" is the first fighter's spec, then the second's (each "id[@game][~costume][:lock]"); the one being picked now steers
            char *plus = strchr(rest, '+');
            if (plus) {
                if (s && css_hnh_second(&s->st.menus, port)) memmove(rest, plus + 1, strlen(plus + 1) + 1);
                else *plus = 0;
            }
            const char *lk = strstr(rest, ":lock");
            if (strstr(rest, ":cycle=")) cycle = atoi(strstr(rest, ":cycle=") + 7);
            const char *mi = strstr(rest, ":mii="), *hv = strstr(rest, ":hov=");
            if (mi) snprintf(want_mii, sizeof want_mii, "%.4s", mi + 5);
            if (hv) hov = atoi(hv + 5);
            mine = true, lock = lk != NULL;
            if (lk) lock_at = atoi(lk + 5);
            char *c = strchr(rest, ':');
            if (c) *c = 0;
            if ((c = strchr(rest, '~'))) *c = 0, want_costume = atoi(c + 1);
            if ((c = strchr(rest, '@'))) *c = 0, game = atoi(c + 1);
            snprintf(id, sizeof id, "%s", rest);
        }
        if (!mine || !s || !s->content || s->st.phase != SESSION_CSS) return p;
        const MenuState *m = &s->st.menus;
        if (!m->active[port]) {
            if (t >= (u64)(2 + 4 * port) && !(t & 1u)) p.buttons = port == 0 ? PAD_A : PAD_START;
            return p;
        }
        if (s->content->css.profile) {   // the profile layout has no cursor to steer: the picks are --fighter / --fighter2 (and --game), :lock presses A
            if (lock && t >= 30 && !m->ready[port] && !(t & 1u)) p.buttons = PAD_A;
            return p;
        }
        if (!strncmp(id, "cpus=", 5)) {   // "port:cpus=N": its cursor adds N CPUs ("+ CPU") and places each one's token on a fighter
            const s32 want = atoi(id + 5);
            s32 ncpu = 0, carried = m->carry[port];
            for (s32 q = 0; q < UI_MAX_PLAYERS; q++) ncpu += css_is_cpu(m, q);
            UiRect r = { 0, 0, 0, 0 };
            if (carried >= 0) r = css_cell_aim(m, s->content, port, (s32)((7u + 11u * (u32)carried) % (u32)s->content->ncells));
            else if (ncpu < want)
                for (s32 q = 0; q < UI_MAX_PLAYERS && r.w <= 0.0F; q++)
                    if (!m->active[q]) r = css_cpu_toggle_rect(m, s->content, q);
            if (r.w <= 0.0F) return p;
            const f32 dx = r.x + r.w * 0.5F - m->cursor_x[port], dy = r.y + r.h * 0.5F - m->cursor_y[port];
            p.sx = (s8)(dx > 6.0F ? 127 : dx < -6.0F ? -127 : dx > 0.4F ? 40 : dx < -0.4F ? -40 : 0);
            p.sy = (s8)(dy > 6.0F ? -127 : dy < -6.0F ? 127 : dy > 0.4F ? -40 : dy < -0.4F ? 40 : 0);
            if (ui_hit(r, m->cursor_x[port], m->cursor_y[port]) && !(t & 1u) && t % 6u == 0u) p.buttons = PAD_A, p.sx = p.sy = 0;
            return p;
        }
        if (!strcmp(id, "stock")) {   // "port:stock": its cursor onto the stock count's right half (hovered, not pressed)
            const UiRect r = css_rules_rect(s->content);
            const f32 dx = r.x + r.w * 0.75F - m->cursor_x[port], dy = r.y + r.h * 0.5F - m->cursor_y[port];
            p.sx = (s8)(dx > 6.0F ? 127 : dx < -6.0F ? -127 : dx > 0.4F ? 40 : dx < -0.4F ? -40 : 0);
            p.sy = (s8)(dy > 6.0F ? -127 : dy < -6.0F ? 127 : dy > 0.4F ? -40 : dy < -0.4F ? 40 : 0);
            return p;
        }
        const s32 cell = game >= 0 ? session_cell_find_in(s->content, id, game) : session_cell_find(s->content, id);
        if (m->ready[port] && css_mii_class(m, s->content, port) >= 0 && (want_mii[0] || hov >= 0)) {   // a locked Mii: its loadout boxes
            char have[5];
            sm_loadout_digits(css_mii_loadout(m, s->content, port), have);
            s32 sl = -1;
            for (s32 k = 0; k < SM_MII_SLOTS && sl < 0 && want_mii[0]; k++)
                if (want_mii[k] != have[k]) sl = k;
            if (sl < 0) sl = hov;
            if (sl < 0) return p;
            const UiRect r = css_mii_rect(m, s->content, port, sl);
            const f32 dx = r.x + r.w * 0.5F - m->cursor_x[port], dy = r.y + r.h * 0.5F - m->cursor_y[port];
            p.sx = (s8)(dx > 6.0F ? 127 : dx < -6.0F ? -127 : dx > 0.4F ? 40 : dx < -0.4F ? -40 : 0);
            p.sy = (s8)(dy > 6.0F ? -127 : dy < -6.0F ? 127 : dy > 0.4F ? -40 : dy < -0.4F ? 40 : 0);
            const bool in = ui_hit((UiRect){ r.x + r.w * 0.3F, r.y + r.h * 0.3F, r.w * 0.4F, r.h * 0.4F }, m->cursor_x[port], m->cursor_y[port]);
            if (in && want_mii[0] && want_mii[sl] != have[sl] && t % 6u == 0u) p.buttons = PAD_A, p.sx = p.sy = 0;
            return p;
        }
        if (cycle > 0 && m->ready[port]) {
            static s32 clicks[UI_MAX_PLAYERS];
            f32 hx, hy, hr;
            if (!css_panel_hex(m, s->content, port, &hx, &hy, &hr) || clicks[port] >= cycle) return p;
            const f32 dx = hx - m->cursor_x[port], dy = hy - m->cursor_y[port];
            p.sx = (s8)(dx > 6.0F ? 127 : dx < -6.0F ? -127 : dx > 0.4F ? 40 : dx < -0.4F ? -40 : 0);
            p.sy = (s8)(dy > 6.0F ? -127 : dy < -6.0F ? 127 : dy > 0.4F ? -40 : dy < -0.4F ? 40 : 0);
            if (css_panel_hit(m, s->content, port, m->cursor_x[port], m->cursor_y[port]) && t % 8u == 0u) p.buttons = PAD_A, p.sx = p.sy = 0, clicks[port]++;
            return p;
        }
        if (cell < 0 || m->ready[port]) return p;
        // a group's body (css.c "Zones": "mythra", "ivysaur"): into its zone of the cell
        const s32 form = session_cell_form_of(s->content, cell, session_cell_game(s->content, cell) >= 0 ? session_cell_game(s->content, cell) : m->game[port], id);
        UiRect r = form >= 0 ? css_cell_aim_form(m, s->content, port, cell, form) : css_cell_aim(m, s->content, port, cell);
        f32 dx = r.x + r.w * 0.5F - m->cursor_x[port], dy = r.y + r.h * 0.5F - m->cursor_y[port];
        p.sx = (s8)(dx > 6.0F ? 127 : dx < -6.0F ? -127 : dx > 0.4F ? 40 : dx < -0.4F ? -40 : 0);
        p.sy = (s8)(dy > 6.0F ? -127 : dy < -6.0F ? 127 : dy > 0.4F ? -40 : dy < -0.4F ? 40 : 0);
        const bool there = ui_hit(r, m->cursor_x[port], m->cursor_y[port]) && m->pick[port] == cell && (form < 0 || m->form[port] == form);
        if (there && want_costume >= 0 && m->costume[port] != want_costume) {
            if (!(t & 1u)) p.buttons = PAD_X, p.sx = p.sy = 0;
            return p;
        }
        if (lock && there && t >= (u64)lock_at && !(t & 1u)) p.buttons = PAD_A, p.sx = p.sy = 0;
        return p;
    }
    if (!a->quick) { // character select: both players join, P2 hovers Fox, P1 locks Mario
        if (port == 0 && t == 2) p.buttons = PAD_A;
        if (port == 0 && t == 30) p.buttons = PAD_A;
        if (port == 1 && t == 5) p.buttons = PAD_START;
        // --css-x: X presses after joining (the costume cycle); --fighter2: P2 stays on its cell
        if (port < 2 && t >= (u64)(12 + port) && t < (u64)(12 + port + 2 * a->css_x[port]) && !((t - (u64)(12 + port)) & 1u)) p.buttons = PAD_X;
        if (port == 1 && t > 8 && t < 40 && !a->quick_fighter2) p.sx = 127, p.sy = -60;
        return p;
    }
    // quick match (from LOADING's end): P1 dashes right and jumps, P2 walks left
    t = t > FSESSION_LOAD_TICKS ? t - FSESSION_LOAD_TICKS : 0;
    if (SDL_getenv("SM_SHOT_IDLE")) return p;   // both stand in their wait (frames compared against an emulator's)
    if (a->demo_sd) { // P1 runs off the right edge every stock (and off the respawn platform)
        if (port == 0 && t > 20) p.sx = 127;
        if (port == 0 && t > 20 && t % 40 == 0) p.buttons = PAD_B;   // leaves the halo sooner
        return p;
    }
    if (a->demo_fight && t > 20) return demo_fight_pad(a, t, port);
    if (a->demo_steve && t > 20) {
        const World *w = a->local ? &a->local->sim.world : NULL;
        if (!w || w->nentities < 2) return p;
        const Entity *me = player_active_c(w, port), *them = player_active_c(w, port ^ 1);
        if (!me || !them) return p;
        if (w->go_tick && t < w->go_tick) return p;   // (the countdown)
        t -= w->go_tick;
        const MatchAssets *as = world_assets(w);
        f32 dx = them->posture.pos.x * sm_game_scale(as, them->game, w->rules.xg_size) -
                 me->posture.pos.x * sm_game_scale(as, me->game, w->rules.xg_size);
        s8 toward = dx > 0.0F ? 127 : -127;
        f32 adx = dx < 0.0F ? -dx : dx;
        if (port == 0) {   // Steve: mines for 2 s, then a block every 80 ticks, drifting toward P2 (a stair)
            if (t < 140 || t >= 140 + 80 * 4) { p.buttons = PAD_B; return p; }   // mining before and after
            u64 k = (t - 140) % 80u;
            if (k < 12) p.buttons = PAD_X;
            else if (k >= 26 && k < 29) p.buttons = PAD_B;
            else if (k >= 45 && k < 62 && adx > 24.0F) p.sx = (s8)(toward / 2);   // off the block, toward P2: a row
            return p;
        }
        // P2: waits, then comes over, hops onto the stair and jabs the blocks
        if (t < 480) return p;
        u64 k = t % 90u;
        if (adx > 30.0F) p.sx = (s8)(toward / 2);
        else if (k < 10) p.buttons = PAD_X, p.sx = (s8)(toward / 3);
        else if (k > 50 && (k & 7u) == 0) p.buttons = PAD_A;
        return p;
    }
    // --demo-hybrid (P2 stands), ticks after GO: 64 down smash, 120 a full hop, 128 forward air, 240 a full hop, 250 back
    // air, 380 a wavedash right
    if (a->demo_hybrid && port == 1) return p;
    if (a->demo_hybrid && port == 0 && t > 20) {
        const World *w = a->local ? &a->local->sim.world : NULL;
        const Entity *me = w ? player_active_c(w, 0) : NULL;
        if (!me || (w->go_tick && t < w->go_tick)) return p;
        t -= w->go_tick;
        s8 fwd = (s8)(me->posture.facing > 0 ? 127 : -127);
        if (t >= 64 && t < 66) p.buttons = PAD_A, p.sy = -127;
        else if ((t >= 120 && t < 126) || (t >= 240 && t < 246)) p.buttons = PAD_X;
        else if (t >= 128 && t < 130) p.buttons = PAD_A, p.sx = fwd;
        else if (t >= 250 && t < 252) p.buttons = PAD_A, p.sx = (s8)-fwd;
        else if (t == 380) p.buttons = PAD_X;
        else if (t >= 386 && t < 388) p.buttons = PAD_L, p.l = 255, p.sx = 90, p.sy = -90;
        return p;
    }
    // --demo-lab (P2 stands), ticks after GO: 20 a full jump, 45 the midair jump, 130 a forward smash toward P2, 200 a blaster shot
    // (lab mode's Recent chart: research/ui/modes_and_transitions.md "Action groups")
    if (a->demo_lab && port == 1) return p;
    if (a->demo_lab && port == 0 && t > 20) {
        const World *w = a->local ? &a->local->sim.world : NULL;
        const Entity *me = w ? player_active_c(w, 0) : NULL, *them = me ? player_active_c(w, 1) : NULL;
        if (!me || !them || (w->go_tick && t < w->go_tick)) return p;
        t -= w->go_tick;
        const s8 toward = them->posture.pos.x > me->posture.pos.x ? 127 : -128;
        if ((t >= 20 && t < 25) || (t >= 45 && t < 48)) p.buttons = PAD_X;
        else if (t >= 130 && t < 132) p.cx = toward;
        else if (t == 200) p.buttons = PAD_B;
        return p;
    }
    if (a->demo_shoot && t > 20) {   // P1: face P2, the special every 50 ticks (a tap: charges fire at once); P2 stands
        const World *w = a->local ? &a->local->sim.world : NULL;
        const Entity *me = w && port == 0 ? player_active_c(w, 0) : NULL, *them = me ? player_active_c(w, 1) : NULL;
        if (!me || !them) return p;
        const MatchAssets *as = world_assets(w);
        f32 dx = them->posture.pos.x * sm_game_scale(as, them->game, w->rules.xg_size) -
                 me->posture.pos.x * sm_game_scale(as, me->game, w->rules.xg_size);
        s8 toward = dx > 0.0F ? 127 : -127;
        // $SM_DEMO_HOLD=N: B held N ticks of each 50 (a charge: Shield Breaker's), else a tap
        const char *hold_env = SDL_getenv("SM_DEMO_HOLD");
        u64 hold = hold_env ? (u64)atoi(hold_env) : 2u, period = hold + 48u > 50u ? hold + 48u : 50u;
        u64 k = t % period;
        if (k > hold && (dx > 0.0F) != (me->posture.facing > 0)) p.sx = (s8)(toward / 3);
        else if (k < hold) {
            p.buttons = PAD_B;
            if (a->demo_shoot == 5) p.buttons = PAD_A, p.sx = toward;   // s4: the forward smash (stick and A at once)
            else if (a->demo_shoot == 2) p.sx = toward;
            else if (a->demo_shoot == 3) p.sy = 127;
            else if (a->demo_shoot == 4) p.sy = -127;
        }
        return p;
    }
    if ((a->demo_grab || a->demo_reflect) && t > 20) {
        const World *w = a->local ? &a->local->sim.world : NULL;
        if (!w || w->nentities < 2) return p;
        const Entity *me = player_active_c(w, port), *them = player_active_c(w, port ^ 1);
        if (!me || !them) return p;
        const MatchAssets *as = world_assets(w);
        f32 dx = them->posture.pos.x * sm_game_scale(as, them->game, w->rules.xg_size) -
                 me->posture.pos.x * sm_game_scale(as, me->game, w->rules.xg_size);
        s8 toward = dx > 0.0F ? 127 : -127;
        f32 adx = dx < 0.0F ? -dx : dx;
        if (a->demo_grab) {   // P1: walk in, grab, hold a moment, throw forward; P2 stands
            if (port != 0) return p;
            if (xg_holding(w, me) >= 0) {
                if ((t % 60u) > 40u) p.sx = toward;   // the throw
                return p;
            }
            if (adx > 7.0F) p.sx = toward;
            else if ((dx > 0.0F) != (me->posture.facing > 0)) p.sx = (s8)(toward / 3);
            else if ((t % 20u) == 0) p.buttons = PAD_Z;
            else if ((t % 20u) == 1) p.buttons = PAD_Z | PAD_A;
            return p;
        }
        // --demo-reflect: P1 keeps about 40 units away and shoots; P2 faces it and holds its reflector
        if (port == 0) {
            if (adx < 35.0F) p.sx = (s8)(-toward);
            else if (adx > 50.0F) p.sx = toward;
            else if ((dx > 0.0F) != (me->posture.facing > 0)) p.sx = (s8)(toward / 3);
            else if ((t % 60u) < 2u) p.buttons = PAD_B;
        } else {   // face P1, then a down special at tick 60 held for good (the reflector stays up)
            if (t < 60u && (dx > 0.0F) != (me->posture.facing > 0)) p.sx = (s8)(toward / 3);
            else if (t >= 60u && t < 62u) p.buttons = PAD_B, p.sy = -127;
            else if (t >= 62u) p.buttons = PAD_B;
        }
        return p;
    }
    // --demo-roll: the edge (P1 only; P2 stands where it spawned)
    if (a->demo_roll) {
        if (port != 0 || t <= 20) return p;
        const World *w = a->local ? &a->local->sim.world : NULL;
        const Entity *me = w ? player_active_c(w, 0) : NULL;
        if (!me) return p;
        {   // walk right until 4 from the floor's right end, then shield and roll right twice
            Stage v = world_stage_view_for(w, (GameId)me->game);
            s32 line = me->coll.floor_line;
            for (int g = 0; g < 64 && line >= 0 && line < v.nlines && v.lines[line].next >= 0 &&
                            v.lines[v.lines[line].next].kind == SM_LINE_FLOOR; g++)
                line = v.lines[line].next;
            f32 end = line >= 0 && line < v.nlines ? stage_line_end(&v, line, true).x : me->posture.pos.x;
            if (t < 200) {
                if (me->situation == SM_GROUND && end - me->posture.pos.x > 4.0F) p.sx = 90;
            } else if ((t >= 200 && t < 206) || (t >= 280 && t < 286)) {
                p.buttons = PAD_R, p.r = 255;
            } else if ((t >= 206 && t < 210) || (t >= 286 && t < 290)) {
                p.buttons = PAD_R, p.r = 255, p.sx = 127;
            }
        }
        return p;
    }
    if (a->demo_ko) {   // (the countdown holds the pads until GO)
        if (port == 0) p.sx = 127;
        return p;
    }
    if (port == 0 && t > 20 && t < 70) p.sx = 127;
    if (port == 0 && t >= 70 && t < 73) p.buttons = PAD_X;
    if (port == 1 && t > 20) p.sx = -50;
    // --demo-tabuu (the Off Waves' dodge, research/brawl/tabuu.md): P1 shields and holds down (a spot dodge) 4 frames before each of the three pulses (his status 29,
    // frames 140, 181, 223), P2 stands still; both otherwise stand
    if (a->demo_tabuu && t >= 240) {
        memset(&p, 0, sizeof p);
        const World *w = a->local ? &a->local->sim.world : NULL;
        for (s32 i = 0; w && port == 0 && i < w->nentities; i++) {
            const Entity *e = &w->entities[i];
            s32 bk, bs;
            f32 bf;
            Vec3 bp;
            bool br;
            if (e->kind != SM_KIND_ARTICLE || e->game != SM_GAME_BRAWL || !brawl_enemy_view(w, e, &bk, &bs, &bf, &bp, &br) || bk != BEN_KIND_TABUU) continue;
            if (brawl_cart(e)->en.status != 29) break;
            static const f32 kPulse[3] = { 140.0F, 181.0F, 223.0F };
            for (u32 k = 0; k < 3; k++)
                if (bf >= kPulse[k] - 4.0F && bf < kPulse[k] - 3.0F) p.buttons = PAD_R, p.r = 255, p.sy = -127;
            break;
        }
        return p;
    }
    // --demo-pve (the Subspace enemies' sound and effect checks, with --pve-enemy): once the match is on, P1 jabs every 14 ticks, turning to the side its
    // stick last pointed (left until tick 600, then right), so the enemies that come at it are hit, flinch, and are defeated
    if (a->demo_pve && port == 0 && t >= 240) {
        memset(&p, 0, sizeof p);
        s32 k = (s32)(t % 14);
        if (k == 0) p.sx = t < 600 ? -60 : 60;
        if (k >= 4 && k < 6) p.buttons = PAD_A;
        return p;
    }
    // --demo-boss (the boss's sound and effect checks, with --boss): once the match is on P1 runs right to the hand's waiting place, then jabs, forward-smashes,
    // jumps with an aerial and turns back and forth under it, so its hits land and its attacks (which come for the nearest fighter) land on P1
    if (a->demo_boss && port == 0 && t >= 240) {
        memset(&p, 0, sizeof p);
        s32 k = (s32)(t % 60), ph = (s32)((t / 240) % 2);
        p.sx = t < 300 ? (a->boss_kind - 1 == MELEE_FT_CRAZYHAND ? -127 : 127) : (ph ? -50 : 50);   // (Crazy Hand waits on the left)
        if (t >= 300 && k == 0) p.buttons = PAD_A;
        if (t >= 300 && (k == 10 || k == 22)) p.buttons = PAD_A;
        if (t >= 300 && k >= 34 && k < 37) p.cx = ph ? -127 : 127;
        if (t >= 300 && k >= 44 && k < 47) p.buttons = PAD_X;
        if (t >= 300 && k >= 52 && k < 54) p.buttons = PAD_A, p.sx = 0;
        return p;
    }
    // --demo-xg (the cross-game sound checks, --audio-wav, SM_AUDIO_HITLOG=1; research/crossgame.md §2.13): from T0 = $SM_DEMO_T0 (420: after a stage's
    // countdown) P1 walks in; P1 jabs twice, forward-smashes, uses neutral B; P2 shields while P1 jabs and smashes it; P1 grabs, pummels twice and throws
    // toward P2; both walk together and forward-smash on one tick (a clank, when the two meet); P1 forward-smashes again. The walks stop a few
    // widths apart
    if (a->demo_xg) {
        static s64 t0 = -1;
        if (t0 < 0) t0 = SDL_getenv("SM_DEMO_T0") ? atoi(SDL_getenv("SM_DEMO_T0")) : 420;
        memset(&p, 0, sizeof p);
        const s64 k = (s64)t - t0;
        if (k < 0) return p;
        // the gap from P1 to P2 in P1's units, and P1's width (its diamond's): the walks stop at a few widths, facing the other
        const World *w = a->local ? &a->local->sim.world : NULL;
        const Entity *me = w ? player_active_c(w, 0) : NULL, *you = w ? player_active_c(w, 1) : NULL;
        f32 gap = 0.0F, wid = 1.0F;
        if (me && you) {
            gap = you->posture.pos.x * xg_unit_ratio(w, you, me) - me->posture.pos.x;
            wid = (me->coll.diamond.right - me->coll.diamond.left) * (me->posture.scale > 0.0F ? me->posture.scale : 1.0F);
            if (wid < 1.0F) wid = 1.0F;
        }
        const s64 q = k - 150;   // (the walk in: until close, at most 150 ticks)
        // (the last walk, before the clank, stops at $SM_DEMO_CLANK_GAP widths: two swords meet before either reaches a body; P2 smashes
        // $SM_DEMO_CLANK_DT ticks after P1, so two moves of different startups are out on one tick)
        static f32 cg = -1.0F;
        if (cg < 0.0F) cg = SDL_getenv("SM_DEMO_CLANK_GAP") ? (f32)atof(SDL_getenv("SM_DEMO_CLANK_GAP")) : 2.5F;
        const f32 stop = q >= 500 ? cg : 2.5F;
        const s64 dt = SDL_getenv("SM_DEMO_CLANK_DT") ? atoi(SDL_getenv("SM_DEMO_CLANK_DT")) : 0;   // (P2's smash that many ticks later: startups differ)
        const bool far = gap > stop * wid || gap < -stop * wid;
        if (port == 0) {
            const bool walk = q < -10 || (q >= 28 && q < 46) || (q >= 140 && q < 176) || (q >= 225 && q < 258) || (q >= 345 && q < 376) || (q >= 520 && q < 595);
            if (walk && far) p.sx = gap > 0.0F ? 100 : -100;
            if (q == 0 || q == 20) p.buttons = PAD_A;
            if (q >= 50 && q < 53) p.cx = gap > 0.0F ? 127 : -127;
            if (q >= 180 && q < 182) p.buttons = PAD_B;
            if (q == 262 || q == 280) p.buttons = PAD_A;
            if (q >= 300 && q < 303) p.cx = gap > 0.0F ? 127 : -127;
            if (q >= 380 && q < 382) p.buttons = PAD_Z;
            if (q == 410 || q == 430) p.buttons = PAD_A;
            if (q >= 455 && q < 462) p.sx = gap > 0.0F ? 127 : -127;
            if (q >= 600 && q < 603) p.cx = gap > 0.0F ? 127 : -127;
            if (q >= 680 && q < 683) p.cx = gap > 0.0F ? 127 : -127;
        } else {
            if (k < 8) p.sy = -127;   // (off a platform it started on: Dream Land's)
            if (q >= 240 && q < 340) p.buttons = PAD_R, p.r = 255;
            if (q >= 520 && q < 595 && far) p.sx = gap > 0.0F ? -100 : 100;
            if (q >= 600 + dt && q < 603 + dt) p.cx = gap > 0.0F ? -127 : 127;
        }
        return p;
    }
    // --demo-attack (sound checks, --audio-wav): once landed, P1 jabs twice, forward-smashes (C-stick)
    // and uses neutral B; P2 walks in, jabs, then shields a while
    if (a->demo_attack && t >= 90) {
        memset(&p, 0, sizeof p);
        if (port == 0) {
            if (t == 110 || t == 125) p.buttons = PAD_A;
            if (t >= 160 && t < 163) p.cx = 127;
            if (t >= 230 && t < 232) p.buttons = PAD_B;
        } else {
            if (t < 150) p.sx = -50;
            if (t >= 150 && t < 152) p.buttons = PAD_A;
            if (t >= 190 && t < 215) p.buttons = PAD_R, p.r = 255;
        }
    }
    return p;
}

// --- the inspector's focus camera (imgui_ui.h InspectorCtl.focus_*) ------------------------------

// A perspective camera orbiting one player's fighter (its active body), in the stage game's units, between
// the last two displayed ticks. False when that player has no body in play.
static bool focus_camera(const InspectorCtl *in, const World *w, f32 alpha, CameraPersp *cp)
{
    const Entity *e = NULL;
    for (s32 i = 0; i < w->nentities && !e; i++)
        if (fsession_player_entity(w, &w->entities[i]) && w->entities[i].fighter.port == in->focus_port) e = &w->entities[i];
    if (!e) return false;
    const Posture *p = &e->posture;
    // The fighter's height: its hurtboxes' vertical extent (their bones' world positions and radii), which
    // follows the model in every game's units; else its collision diamond.
    f32 lo = p->pos.y, hi = p->pos.y;
    for (u32 k = 0; k < SM_HURTBOXES; k++) {
        const Hurtbox *hu = &e->hit.hurt[k];
        if (hu->state == SM_HURT_NONE) continue;
        f32 r = hu->radius > 0.0F ? hu->radius : hu->b.y;
        if (hu->pos.y + r > hi) hi = hu->pos.y + r;
        if (hu->pos.y - r < lo) lo = hu->pos.y - r;
    }
    f32 hgt = hi - lo;
    if (hgt < 1e-3F) hgt = (e->coll.diamond.top - e->coll.diamond.bottom) * (p->scale > 0.0F ? p->scale : 1.0F);
    if (hgt < 1e-3F) hgt = 10.0F;
    Vec3 at = { p->pos_prev.x + (p->pos.x - p->pos_prev.x) * alpha, p->pos_prev.y + (p->pos.y - p->pos_prev.y) * alpha + (lo - p->pos.y) + hgt * in->focus_height,
                p->pos_prev.z + (p->pos.z - p->pos_prev.z) * alpha };
    // a fighter of another game than the stage's (a mixed match) lives in its own units: the camera is the stage's
    const f32 k = sm_units_to_stage(world_assets(w), (GameId)e->game, w->rules.xg_size);
    at.x *= k, at.y *= k, at.z *= k, hgt *= k;
    const f32 d2r = 0.017453293F, lon = in->focus_lon * d2r, lat = in->focus_lat * d2r, r = hgt * in->focus_dist;
    cp->at = at;
    cp->eye = (Vec3){ at.x + r * cosf(lat) * sinf(lon), at.y + r * sinf(lat), at.z + r * cosf(lat) * cosf(lon) };
    cp->fovy_deg = in->focus_fov;
    return true;
}

// The results' live winner box's effects (models.c res_actor_scene -> effects.c app_effects_draw_box): the match's adapters, the display clock of the ticks shown.
static void box_effects(void *user, const FSession *s, const f32 view[16], const f32 proj[16], u32 w, u32 h)
{
    App *a = user;
    FSession *fs = (FSession *)s;
    app_effects_draw_box(a->effects, fs, a->np ? (a->np->last_confirmed_tick ? a->np->last_confirmed_tick - 1 : 0) : fs->st.tick, view, proj, w, h);
}

// --- the game's match camera -------------------------------------------------------------------

// Once per displayed tick, after the session advanced: the camera follows the World now shown.
// A rollback's resimulation happened inside the step, so the camera only ever sees its result.
static void game_camera_tick(App *a, const FSession *s)
{
    trailer_tick(s);   // (--trailer-log: a line per World tick)
    if (s && s->st.phase == SESSION_MATCH) {
        // (an Ultimate or Smash 4 stage's camera reads the stage's own parameters: its match id, its folder)
        const SessionContent *c = s->content;
        const s32 si = s->st.desc.stage;
        matchcam_ult_stage(&a->mcam, c && si >= 0 && si < c->nstages && c->stages[si].game == MGAME_ULTIMATE ? match_ult_stage(c->stages[si].gkind) : NULL);
        matchcam_sm4sh_stage(&a->mcam, c && si >= 0 && si < c->nstages && c->stages[si].game == MGAME_SM4SH ? match_sm4sh_stage(c->stages[si].gkind) : NULL);
        matchcam_tick(&a->mcam, &s->sim.world);
        // $SM_MATCHCAM_LOG=FILE: a line per stepped tick, the game camera's pose (eye, interest, fov; stage units), for comparing with
        // an emulator's camera
        static FILE *s_mclog;
        const char *mcl = SDL_getenv("SM_MATCHCAM_LOG");
        if (mcl && !s_mclog) s_mclog = fopen(mcl, "w");
        if (s_mclog && a->mcam.active) {
            Vec3 e, t;
            f32 fov;
            matchcam_view(&a->mcam, 1.0F, &e, &t, &fov);
            fprintf(s_mclog, "%u eye %.3f %.3f %.3f at %.3f %.3f %.3f fov %.3f\n", (unsigned)a->mcam.tick, (double)e.x, (double)e.y, (double)e.z,
                    (double)t.x, (double)t.y, (double)t.z, (double)fov);
            fflush(s_mclog);
        }
    } else if (a->mcam.active) matchcam_reset(&a->mcam);
}

// --- UI themes (theme.h; research/ui/party_flow.md) -----------------------------------------------

// The themes the shell offers as the room's first (its THEME cycler, the F3 panel's list): every theme whose `requires`
// games (theme.toml) a room on it would have, that is its own `games` (or every game) among the games open here. A
// room's own list is the content's (session_content_attach_themes drops the same themes there).
static void theme_names_refresh(App *a)
{
    a->ntheme_names = 0;
    if (!a->tset) return;
    u32 open = 0;
    for (s32 g = 0; g < MGAME_COUNT; g++)
        if (gamedata_is_open(g)) open |= 1u << g;
    for (s32 i = 0; i < a->tset->n; i++) {
        const SessionTheme *st = &a->tset->t[i];
        const Theme *t = theme_lib_find(&a->themes, st->id);
        const u32 room = t && t->def.games ? t->def.games & open : open;
        if (st->requires & ~room) continue;
        a->theme_names[a->ntheme_names++] = st->label;
    }
}

// This machine's theme folders: the user's content folder and the shipped samples. Their synced view goes to
// gamedata (every content it assembles offers them) and to netplay (what this peer has, for the exchange).
static void themes_load(App *a, const char *user_dir)
{
    char ud[1024], sd[1024];
    const char *dirs[2] = { theme_user_dir(user_dir, ud, sizeof ud), theme_sample_dir(sd, sizeof sd) };
    const u64 hashed0 = sm_cache_stats().files_hashed;
    theme_lib_scan(&a->themes, dirs, 2);
    const u64 hashed = sm_cache_stats().files_hashed - hashed0;   // (files read for their hashes: none on a warm launch, sm_cache_file_hash)
    // the song library (FRONTEND §3.12 "Song metadata"): the picked game tracks' titles and art
    char serr[200];
    theme_songlib_free(a->songs);
    if (!(a->songs = theme_songlib_load(dirs[0], serr, sizeof serr))) SDL_Log("songs: %s/songs.toml: %s", dirs[0], serr);
    gamedata_set_songs(a->songs);
    nightpool_set_songlib(a->songs);   // (the night jingles may name library songs, "song:<id>")
    if (!a->tset) a->tset = calloc(1, sizeof *a->tset);
    theme_lib_set(&a->themes, a->tset, 0);
    theme_names_refresh(a);
    gamedata_set_themes(a->tset);
    SDL_Log("themes: %d from %s and %s (%llu files read for their hashes)%s%s", (int)a->tset->n, dirs[0], dirs[1], (unsigned long long)hashed,
            a->themes.errors[0] ? "; not loaded: " : "", a->themes.errors);
}

// The poster's overflow layers (css.c css_set_overflow_hook): a cell's layer when its fighter has a painted mask (import/artfaces.h).
static App *s_art_app;
static s32 art_overflow_layer(const SessionContent *c, s32 cell, s32 slot)
{
    const App *a = s_art_app;
    if (!a || !c->manifest || cell < 0 || cell >= c->ncells || c->cells[cell].fighter < 0 || c->cells[cell].fighter >= c->manifest->count) return -1;
    const char *id = c->manifest->f[c->cells[cell].fighter].id;
    for (s32 i = 0; i < a->art_masks.n; i++)
        if (!strcmp(a->art_masks.m[i].id, id) && !artmask_empty(&a->art_masks.m[i])) return artfaces_layer(&a->art_faces, id, slot);
    return -1;
}

// The content the first theme `t` asks for: its games (theme.toml `games`) and select layout. Rebuilds a->content when either
// differs from what it holds; false (nothing changed) when the games asked for aren't open here.
static void theme_content(App *a, const Theme *t)
{
    u32 want = t && t->def.games ? t->def.games : GAMEDATA_ALL_GAMES;
    if (a->shell.debug_games && (want & a->shell.debug_games)) want &= a->shell.debug_games;   // F3's loaded games (a debug view)
    a->debug_games_on = a->shell.debug_games;
    const u32 had = gamedata_game_mask();
    u32 flags = a->content.flags & ~(u32)(SESSION_CONTENT_CSS_POSTER | SESSION_CONTENT_CSS_TRAIN | SESSION_CONTENT_CSS_PROFILE);
    if (a->css_poster_cli || (t && t->def.css_poster == 1)) flags |= SESSION_CONTENT_CSS_POSTER;
    if (a->css_train_cli || (t && t->def.css_poster == 2)) flags |= SESSION_CONTENT_CSS_TRAIN;
    if (a->css_profile_cli || (t && t->def.css_poster == 3)) flags |= SESSION_CONTENT_CSS_PROFILE;
    cssview_set_train_rel(a->css_train_rel_cli || (t && t->def.train_rel));   // (local presentation: the figures' sizes)
    if (want != had) {
        SessionContent *nc = malloc(sizeof *nc);
        char err[256];
        gamedata_set_game_mask(want);
        if (nc && gamedata_content(nc, &a->manifest, flags, err, sizeof err) == 0) {
            a->content = *nc;
            a->games = a->content.games;
        } else {
            SDL_Log("theme: %s's games aren't open here (%s); all games", t->def.name, err);
            gamedata_set_game_mask(GAMEDATA_ALL_GAMES);
        }
        free(nc);
    }
    session_content_attach_themes(&a->content, a->tset);
    session_content_set_css_layout(&a->content, flags);
}

// The pose studio's select screen tab (PoseStudioEnv.content_for): a content of some games in a layout, built as a room's is
// (the game mask set for the assembly and put back after: the app's own content is untouched).
static bool studio_content_for(void *user, u32 games, u32 layout, SessionContent *out)
{
    App *a = user;
    const u32 had = gamedata_game_mask();
    char err[256];
    gamedata_set_game_mask(games);
    const u32 base = a->content.flags & ~(u32)(SESSION_CONTENT_CSS_POSTER | SESSION_CONTENT_CSS_TRAIN | SESSION_CONTENT_CSS_PROFILE);
    const bool ok = gamedata_content(out, &a->manifest, base | layout, err, sizeof err) == 0 && out->nroster > 0;
    gamedata_set_game_mask(had);
    if (!ok) {
        SDL_Log("pose studio: no content of games %x: %s", (unsigned)games, err);
        return false;
    }
    session_content_attach_themes(out, a->tset);
    session_content_set_css_layout(out, base | layout);
    return true;
}

// The pose studio's layout lab (PoseStudioEnv.pads): the local controllers as a room's select screen reads them.
// (polled at the iterate's top, debug_games_frame's neighbour: input_poll pumps SDL's events, and on macOS a live resize runs a whole
// SDL_AppIterate from inside the pump, which mid-frame ended the studio's ImGui frame under it)
static void studio_pads(void *user, PadFrame *out, s32 n)
{
    App *a = user;
    for (s32 i = 0; i < n; i++) out[i] = i < LOCAL_PLAYERS ? a->studio_pads[i] : (PadFrame){ 0 };
}

// The room's first theme (the host's pick: PLAY LOCAL, CREATE ROOM, --theme): by display name or folder name. None picked (an
// empty LocalSettings.theme, a fresh settings file): the Default theme, not whichever the list has first.
#define THEME_FIRST_DEFAULT "Default"
static void themes_first(App *a, const char *name)
{
    const u64 tf0 = SDL_GetTicksNS();
    if (!a->tset || !a->tset->n) return;
    if (!name || !name[0]) name = THEME_FIRST_DEFAULT;
    theme_lib_set(&a->themes, a->tset, theme_lib_named(&a->themes, name));   // (an unlisted theme is in the set only as its first)
    theme_names_refresh(a);
    gamedata_set_themes(a->tset);
    if (!a->content.nroster) return;
    const Theme *t = theme_lib_find(&a->themes, a->tset->first);
    theme_content(a, t);
    SDL_Log("theme: first = %s (%.0f ms); games %x, poster select %s%s%s", t ? t->def.name : "(none)", (double)(SDL_GetTicksNS() - tf0) * 1e-6, a->content.games, a->content.css.poster ? "on" : "off",
            a->content.css.train ? ", train select on" : "",
            !a->content.css.poster && t && t->def.css_poster == 1 ? " (theme asks, but the content is not one game's cells)" : "");
}

// The room's theme rotation under the shell's day / night buttons (daynight.h; ship plan "Day and night mode"): in a session its
// content's themes (a guest sees the room's synced ticks and mode; the host's or a local session's are this machine's settings,
// handed to the session as PAD_SYS_THEMES frames), before one this machine's themes and the settings.
// The rotation's entry ss->rot_n (theme `id`): its group, whether it is a placeholder and its description, from this machine's copy
// of the theme (a room's themes are ones every peer has: theme.toml's id is its hash, so the copy is the same).
static void rotation_entry(App *a, ShellSession *ss, u64 id)
{
    const Theme *t = theme_lib_find(&a->themes, id);
    const s32 k = ss->rot_n;
    ss->rot_group[k] = t ? t->def.group : THEME_GROUP_USER;
    ss->rot_desc[k] = t && t->def.description[0] ? t->def.description : NULL;
    if (t && t->def.placeholder) ss->rot_soon |= 1u << k;
}

static void rotation_view(App *a, ShellSession *ss)
{
    FSession *rs = a->np ? netplay_fsession(a->np) : a->local;
    const SessionContent *rc = rs ? rs->content : NULL;
    ss->rot_n = 0, ss->rot_night = ss->rot_on = ss->rot_now = ss->rot_soon = 0;
    ss->rot_repeat = a->settings.theme_repeat;
    a->rot_on = false;
    if (rc && rc->nthemes) {
        // The rows in this machine's list order (theme_lib_set: group, `order`, name), as before a session, not the content's
        // (label, id) order: the list keeps its order when a session starts and while the shuffle runs. a->rot_map[row] is the
        // row's content theme (the masks on the wire and SHELL_ACT_THEME are by content index).
        s32 m = 0, perm[SHELL_ROT_MAX];
        for (s32 i = 0; i < rc->nthemes && i < SHELL_ROT_MAX && i < 24; i++) {
            const Theme *t = theme_lib_find(&a->themes, rc->themes[i].id);
            const s32 key = t ? (s32)t->def.group * 1000 + t->def.order : THEME_GROUP_USER * 1000 + 999;
            s32 at = m;
            while (at > 0) {
                const Theme *u = theme_lib_find(&a->themes, rc->themes[perm[at - 1]].id);
                const s32 ku = u ? (s32)u->def.group * 1000 + u->def.order : THEME_GROUP_USER * 1000 + 999;
                if (ku <= key) break;   // (ties keep the content's order: by label)
                at--;
            }
            memmove(&perm[at + 1], &perm[at], (size_t)(m - at) * sizeof perm[0]);
            perm[at] = i, m++;
        }
        u32 allow = 0;
        for (s32 k = 0; k < m; k++) {
            const s32 i = perm[k];
            a->rot_map[k] = (s8)i;
            ss->rot_name[ss->rot_n] = rc->themes[i].label;
            rotation_entry(a, ss, rc->themes[i].id);
            if (rc->themes[i].night_only) ss->rot_night |= 1u << k;
            if (rs->st.party.theme == i) ss->rot_now |= 1u << k;
            if (!settings_theme_off(&a->settings, rc->themes[i].label) && !((ss->rot_soon >> k) & 1u)) allow |= 1u << i;   // (a placeholder: never shuffled to)
            ss->rot_n++;
        }
        if (ss->night_mode == SHELL_NIGHT_READ) {   // a guest: the room's (every theme until the host's frame arrives)
            const PartyState *pa = &rs->st.party;
            const u32 on = (pa->rot_flags & PARTY_ROT_SET) ? party_rot_u32(pa->rot_allow) : 0xFFFFFFFFu;
            for (s32 k = 0; k < m; k++)
                if ((on >> perm[k]) & 1u) ss->rot_on |= 1u << k;
            ss->rot_repeat = (pa->rot_flags & PARTY_ROT_REPEAT) != 0;
        } else if (a->np) {
            netplay_set_theme_rotation(a->np, allow, a->settings.theme_repeat);
        } else if (a->local) {
            a->rot_on = true, a->rot_allow = allow, a->rot_repeat = a->settings.theme_repeat;
        }
        return;
    }
    if (a->np || !a->tset) return;   // (a room's lobby: no content yet)
    s32 now = 0;   // before a session: this machine's themes; the room's first one (LocalSettings.theme, as the THEME cycler: else the first) now
    for (s32 k = 0; k < a->ntheme_names && k < SHELL_ROT_MAX; k++)
        if (!strcmp(a->theme_names[k], a->settings.theme)) now = k;
    if (a->ntheme_names > 0) ss->rot_now = 1u << now;
    for (s32 k = 0; k < a->ntheme_names && ss->rot_n < SHELL_ROT_MAX; k++) {
        ss->rot_name[ss->rot_n] = a->theme_names[k];
        for (s32 i = 0; i < a->tset->n; i++)
            if (a->tset->t[i].label == a->theme_names[k]) {
                rotation_entry(a, ss, a->tset->t[i].id);
                if (a->tset->t[i].night_only) ss->rot_night |= 1u << ss->rot_n;
            }
        ss->rot_n++;
    }
}

// --- local play --------------------------------------------------------------------------------

static const MatchAssets *local_assets(void *user, const MatchKey *k)
{
    AssetEntry *e = asset_cache_get((AssetCache *)user, k, false);
    return e ? e->assets : NULL;
}

static void ring_push(App *a)
{
    if (!a->ring) return;
    fsession_save(a->local, a->ring + (a->ring_head % REWIND_TICKS) * a->ring_state);
    a->ring_head++;
    if (a->ring_count < REWIND_TICKS) a->ring_count++;
}

// Step back one tick: load the newest snapshot (the state before the last tick) and drop it.
static void ring_rewind(App *a)
{
    if (!a->ring || a->ring_count == 0) return;
    a->ring_head--;
    a->ring_count--;
    fsession_load(a->local, a->ring + (a->ring_head % REWIND_TICKS) * a->ring_state);
    a->prev = a->local->sim;
}

// --- match start: assets and models off the main thread (FRONTEND §3.5 "Async import") -----------

// This machine's side of the LOADING barrier (FRONTEND §3.10): the match's assets (netplay's own check
// asks for them itself: assets_too false) and, so that the match's first frame is drawn, its models.
// Nothing is held: the session keeps ticking while the barrier waits.
static bool match_ready(App *a, FSession *s, bool assets_too)
{
    u64 now = SDL_GetTicksNS();
    if (s && s->st.phase == SESSION_EVENT) return challenger_ready(a->imp, s);   // (a special event's screen: its own barrier)
    if (!s || s->st.phase != SESSION_LOADING) {
        if (a->loading && s && s->st.phase == SESSION_MATCH) {
            // what this machine's side waited for: the match's assets, its
            // models, the shader programs they need; then the others' ready frames
            u32 np_ = 0, nf = 0;
            f64 cms = 0.0;
            mesh_programs_stats(&np_, &nf, &cms);
            SDL_Log("match start: %.0f ms after the stage was drawn (LOADING at least %d ticks; waited %.0f ms for the room's ready frames) | "
                    "here: assets at %.0f ms, models at %.0f ms (%u of %u%s), programs at %.0f ms (%u built, %.0f ms compiling)",
                    (double)(now - a->load_start_ns) * 1e-6, FSESSION_LOAD_TICKS, (double)a->hold_ns * 1e-6, (double)a->load_assets_ns * 1e-6,
                    (double)a->load_models_ns * 1e-6, a->load_done, a->load_total, "",
                    (double)a->load_progs_ns * 1e-6, np_ - a->load_progs0, cms - a->load_compile0_ms);
            loadtrace_summary("match start");   // (every phase since the process started, or since the last match's start)
        }
        a->loading = a->holding = false;
        return true;
    }
    if (!a->loading) {
        a->loading = true;
        a->load_start_ns = now;
        a->hold_ns = 0;
        a->load_assets_ns = a->load_models_ns = a->load_progs_ns = 0;
        loadtrace_mark("LOADING");
        u32 nf = 0;
        mesh_programs_stats(&a->load_progs0, &nf, &a->load_compile0_ms);
        a->load_frame0 = a->frames_iterated;
        a->lua_warm = false;
    }
    // Ultimate's fighters' status modules (ult_lua.h), loaded here rather than in the match's first tick (100-600 ms there,
    // 2026-11-21), once LOADING's first frame is on screen: on this thread, between ticks, while the importer threads build
    // the match's models; the same cache the first tick would fill, so the match runs the same.
    // (the status modules, the asset cache and the models touch no audio: the device's thread may mix meanwhile, audioown.h)
    audioown_away_begin();
    if (!a->lua_warm && a->frames_iterated > a->load_frame0 + 1) {
        a->lua_warm = true;
        const MatchDesc *d = &s->st.desc;
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
            if (d->slot[p].active && d->slot[p].game == MGAME_ULTIMATE && d->slot[p].kind >= 0 && d->slot[p].kind < ULT_NKINDS)
                ult_lua_prewarm(kUltKindNames[d->slot[p].kind]);
        loadtrace_mark("Ultimate status modules");
    }
    bool assets = true;
    MatchKey k;
    if (assets_too && fsession_pending_key(s, &k)) assets = asset_cache_want(&a->cache, &k, true) != NULL;
    bool models = a->models ? models_match_ready(a->models, s, &a->load_done, &a->load_total) : true;
    a->load_assets = assets;
    MatchKey hk;   // (the match's assets in the cache: built here)
    const bool assets_here = assets && (!fsession_pending_key(s, &hk) || asset_cache_want(&a->cache, &hk, false) != NULL);
    if (assets_here && !a->load_assets_ns) a->load_assets_ns = now - a->load_start_ns + 1, loadtrace_mark("match assets");
    if (models && !a->load_models_ns) a->load_models_ns = now - a->load_start_ns + 1, loadtrace_mark("match models");
    if (models && !mesh_programs_pending() && !a->load_progs_ns) a->load_progs_ns = now - a->load_start_ns + 1, loadtrace_mark("shader programs");
    // (and the models' programs built, or the match's first frames draw with the shared one: mesh.h; a --screenshot
    // run's ticks come before any frame: built here)
    if (a->shot_path && models) mesh_programs_pump(1e6);
    audioown_away_end();
    // (and the match's effects and sound adapters: built at LOADING's first frame, or a few frames later when their game's
    // importer lock was busy then: effects.c, audio.c; the same adapters at the match's first tick either way)
    const bool present = app_effects_match_ready(a->effects) && app_audio_match_ready(a->audio);
    bool ok = assets && models && mesh_programs_pending() == 0 && present;
    // The loading watchdog: LOADING that lasts over 4 s says what it is waiting for, every 5 s (a stuck load leaves its cause in
    // the log: the match's assets, the model requests still waiting, the shader programs, the importer and the model cache, the barrier)
    if (!ok && now - a->load_start_ns > 4000000000ull && now - a->load_dump_ns > 5000000000ull) {
        a->load_dump_ns = now;
        char rep[240];
        if (a->models) models_loading_report(a->models, s, rep, sizeof rep);
        else rep[0] = 0;
        ModelsStats ms_ = a->models ? models_stats(a->models) : (ModelsStats){ 0 };
        ImporterStats is_ = a->imp ? importer_stats(a->imp) : (ImporterStats){ 0 };
        SDL_Log("loading: STILL WAITING after %.1f s (tick %llu, %s): assets %s%s; models %s (%u of %u) [%s]; programs pending %u; "
                "importer %u queued %u running %u done; model cache %u pending %u uploading %u evicted, %.0f/%.0f MB; "
                "barrier kind %d waiting %d timer %d room present %02x ready %02x; main thread holds importer domains %04x%s",
                (double)(now - a->load_start_ns) * 1e-9, (unsigned long long)s->st.tick, a->np ? "netplay" : "local",
                assets ? "ok" : "NOT READY", assets_too ? "" : " (netplay checks its own)", models ? "ok" : "NOT READY", a->load_done, a->load_total,
                rep, mesh_programs_pending(), is_.queued, is_.running, is_.done_total, ms_.pending, ms_.uploading, ms_.evicted,
                (double)ms_.cache_bytes / 1048576.0, (double)ms_.cache_budget / 1048576.0, fsession_barrier_kind(s),
                fsession_barrier_waiting(s) ? 1 : 0, (int)s->st.timer, (unsigned)s->st.room.present, (unsigned)s->st.room.ready,
                a->imp ? (unsigned)importer_main_held(a->imp) : 0u, a->np ? "" : "");
    }
    bool waiting = fsession_barrier_waiting(s) && s->st.timer <= 1;
    if (waiting && a->holding) a->hold_ns += now - a->last_hold_ns;
    a->holding = waiting && !ok;
    a->last_hold_ns = now;
    return ok;
}

// --replay (playtest.h): the recorded frame steps the session, after this machine's side of a loading barrier the
// recording answered is ready too (live: the next frame tries again; a --screenshot run waits here).
static void local_replay_tick(App *a)
{
    FSession *s = a->local;
    PadFrame in[SESSION_MAX_PLAYERS];
    u64 want;
    if (a->replay_match_pending) {
        // a match folder's replay (notes.h): its match loads as any match does (the barrier answered once its assets and
        // models are here), and at its first match tick the recorded snapshot replaces the state; the frames follow
        memset(in, 0, sizeof in);
        const s32 kind = fsession_barrier_kind(s);
        if (kind && (kind == 1 || match_ready(a, s, true))) in[0] = pad_sys(PAD_SYS_READY);
        ring_push(a);
        a->prev = s->sim;
        fsession_step(s, in);
        if (s->st.phase == SESSION_MATCH) {
            fsession_load(s, a->replay_snap);
            if (a->replay_desc.cycle.n >= 2 && !s->sim.world.cycle.on) {   // --stage-cycle over a match folder's replay (its snapshot holds none)
                if (fsession_cycle_start(s, &a->replay_desc.cycle)) SDL_Log("playtest: the stage cycle runs from tick %u: the recorded checksums no longer apply", (unsigned)s->sim.world.tick);
                else SDL_Log("playtest: the stage cycle couldn't start on this replay");
            }
            a->prev = s->sim;
            a->ring_count = a->ring_head = 0;
            a->cam.init = false;
            a->replay_match_pending = false;
            const u64 t0 = fsession_checksum(s);
            MatchKey k = fsession_match_key(&a->content, &s->st.desc);
            AssetEntry *e = asset_cache_get(&a->cache, &k, false);
            if (e && a->replay.h.assets_hash && e->hash != a->replay.h.assets_hash)
                // (a hint only: the checksums decide. Recordings made before 2026-12-05 hash Ultimate's assets differently from run to run:
                // the characters' serialization read past the leg IK arrays, so for those this hint is noise)
                SDL_Log("playtest: this match's assets hash differs from the recording's (%016llx, recorded %016llx): if the replay diverges, the game data differs",
                        (unsigned long long)e->hash, (unsigned long long)a->replay.h.assets_hash);
            SDL_Log("playtest: the recorded match's snapshot is in at tick %llu (checksum %016llx, recorded %016llx%s)", (unsigned long long)s->st.tick,
                    (unsigned long long)t0, (unsigned long long)a->replay.h.tick0_checksum, t0 == a->replay.h.tick0_checksum ? ", the same" : ": IT DIFFERS");
        }
        game_camera_tick(a, s);
        return;
    }
    if (!pt_replay_peek(&a->replay, in, SESSION_MAX_PLAYERS, &want)) {
        if (!a->insp.paused && !a->shot_path) a->insp.paused = true;   // the end: hold the last tick on screen
        return;
    }
    if (fsession_barrier_kind(s) && pad_sys_code(&in[0]) == PAD_SYS_READY) {
        u64 t0 = SDL_GetTicksNS();
        while (!match_ready(a, s, true)) {
            if (!a->shot_path) return;
            asset_cache_tick(&a->cache);
            mesh_programs_pump(1000.0);
            SDL_Delay(2);
            if (SDL_GetTicksNS() - t0 > 120000000000ull) {
                SDL_Log("playtest: the match's assets never loaded; replaying on without them");
                break;
            }
        }
    }
    memcpy(a->last_in, in, sizeof in);
    ring_push(a);
    a->prev = s->sim;
    if (a->replay.ncommits) fsession_apply_commits(s, a->replay.commits, a->replay.ncommits);
    fsession_step(s, in);
    pt_replay_stepped(&a->replay, s->st.tick, fsession_checksum(s));
    if (a->replay_trace) {   // (the fighters as each game's trace writes them: a recording's ticks inspected without the window)
        const World *w = &s->sim.world;
        fprintf(a->replay_trace, "{\"tick\":%llu,\"pads\":[", (unsigned long long)s->st.tick);   // (each port's recorded pad: sx, sy, cx, cy, buttons)
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
            fprintf(a->replay_trace, "%s[%d,%d,%d,%d,%u]", p ? "," : "", in[p].sx, in[p].sy, in[p].cx, in[p].cy, (unsigned)in[p].buttons);
        fputs("],\"fighters\":[", a->replay_trace);
        for (s32 i = 0, n = 0; i < w->nentities; i++) {
            const Entity *e = &w->entities[i];
            if (e->kind != SM_KIND_FIGHTER || !entity_game(w, e)->trace_fighter) continue;
            if (n++) fputc(',', a->replay_trace);
            entity_game(w, e)->trace_fighter(w, e, a->replay_trace);
        }
        fputc(']', a->replay_trace);
        for (s32 i = 0; i < w->nentities; i++)   // (Ultimate's articles too, as its trace lists them: the "items" list of probes/TRACE.md §2.2)
            if (w->entities[i].kind == SM_KIND_FIGHTER && w->entities[i].game == SM_GAME_ULTIMATE) { ult_trace_items(w, a->replay_trace); break; }
        fputs("}\n", a->replay_trace);
    }
    for (u32 i = 0; i < a->replay.nmarkers; i++)
        if (a->replay.markers[i].tick == s->st.tick) {
            pt_hud_marker(&a->pthud, a->replay.markers[i].n, SDL_GetTicksNS());
            SDL_Log("playtest: replay reached marker %u at tick %llu (checksum %016llx, recorded %016llx%s)", a->replay.markers[i].n,
                    (unsigned long long)s->st.tick, (unsigned long long)fsession_checksum(s), (unsigned long long)want,
                    a->replay.diverged ? "; diverged earlier" : "");
        }
    for (u32 i = 0; i < a->replay.nplaces; i++)   // the recorded session's place commands, after the tick they followed
        if (a->replay.places[i].tick == s->st.tick && sim_place_fighter(&s->sim, a->replay.places[i].port, a->replay.places[i].x, a->replay.places[i].y,
                                                                         a->replay.places[i].facing))
            SDL_Log("playtest: replay placed P%d at tick %llu", a->replay.places[i].port + 1, (unsigned long long)s->st.tick);
    game_camera_tick(a, s);
    asset_cache_tick(&a->cache);
    a->ticks_this_sec++;
}

// $SM_TT_PAD="tick:BTNS[:sx[:sy]];..." (development: the timing test's P1 pad without a controller): from `tick` (local ticks in the mode, never reset by a
// restart) the pad holds BTNS (letters A B X Y Z L R, lower case u d l r the D-pad, '-' none) with the main stick at sx, sy until the next entry.
static s32 tt_parse_events(const char *spec, TtScriptEv *ev, s32 max)
{
    s32 n = 0;
    for (const char *p = spec; *p && n < max;) {
        char *end;
        u32 t = (u32)strtoul(p, &end, 10);
        if (*end != ':') break;
        p = end + 1;
        u16 b = 0;
        for (; *p && *p != ':' && *p != ';'; p++)
            switch (*p) {
            case 'A': b |= PAD_A; break;
            case 'B': b |= PAD_B; break;
            case 'X': b |= PAD_X; break;
            case 'Y': b |= PAD_Y; break;
            case 'Z': b |= PAD_Z; break;
            case 'L': b |= PAD_L; break;
            case 'R': b |= PAD_R; break;
            case 'u': b |= PAD_DUP; break;
            case 'd': b |= PAD_DDOWN; break;
            case 'l': b |= PAD_DLEFT; break;
            case 'r': b |= PAD_DRIGHT; break;
            default: break;
            }
        s32 sx = 0, sy = 0;
        if (*p == ':') {
            sx = (s32)strtol(p + 1, &end, 10);
            p = end;
            if (*p == ':') sy = (s32)strtol(p + 1, &end, 10), p = end;
        }
        ev[n].t = t, ev[n].buttons = b;
        ev[n].sx = (s8)(sx < -127 ? -127 : sx > 127 ? 127 : sx), ev[n].sy = (s8)(sy < -127 ? -127 : sy > 127 ? 127 : sy);
        n++;
        while (*p && *p != ';') p++;
        if (*p == ';') p++;
    }
    return n;
}

static void tt_script_parse(App *a, const char *spec)
{
    a->tt_nev = tt_parse_events(spec, a->tt_ev, 64);
    SDL_Log("timing-test: SM_TT_PAD: %d pad entries", (int)a->tt_nev);
}

static const LocalSettings *audio_settings(App *a);
static PadFrame tt_pad_at(const TtScriptEv *ev, s32 n, u32 t)
{
    PadFrame f;
    memset(&f, 0, sizeof f);
    for (s32 i = 0; i < n; i++)
        if (ev[i].t <= t) f.buttons = ev[i].buttons, f.sx = ev[i].sx, f.sy = ev[i].sy;
    if (f.buttons & PAD_L) f.l = 255;
    if (f.buttons & PAD_R) f.r = 255;
    return f;
}

static PadFrame tt_script_pad(const App *a, u32 t) { return tt_pad_at(a->tt_ev, a->tt_nev, t); }

static void place_command(App *a, const char *by);

static void vs_pending_ready(App *a);
static void local_tick(App *a);

// The night victory screen's picture command: its experimental scenes when they drew this frame (nightscene.h), an exotic variation when
// one did (nightex.h), else the picture.
static void night_draw(const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    if (c->arg[1] == RESULTS_MLG_VICTOR_MAGIC && mlgvictor_draw(c, xform, fb_w, fb_h)) return;   // (the MLG theme's winner scene: mlg_victor.h)
    if (c->arg[1] == RESULTS_WEEB_DANCE_MAGIC && weebv_draw(c, xform, fb_w, fb_h)) return;   // (a theme's own screen, the dance: weeb_victor.h)
    if (nightscene_showing()) nightscene_draw(c, xform, fb_w, fb_h);
    else if (!nightex_draw(c, xform, fb_w, fb_h)) nightpic_draw(c, xform, fb_w, fb_h);
}

// --- the victory studio's match (studio.h; the App's vs_* fields) ----------------------------------------------------------------------
#define VS_LEAD 60u        // the ending starts this many ticks before the decision (a second)
#define VS_CLIP_MAX (60u * 60u * 60u)   // a saved match's pads at most (an hour)

// The presentation the look studio's match turns off (its sub-rect, its close camera, no HUD, no transition) is the game's own again while the
// victory studio plays its ending.
static bool look_pres(const App *a) { return a->look_match && !a->vs_ending; }
static void game_pitch_sync(App *a, const FSession *s);   // (below room_stage_mod)
// The victory studio between its endings: its session holds still (local_tick) and the window is the studio's (render).
static bool vs_hidden(const App *a) { return a->vs_on && !a->vs_ending && a->vs_parked; }
// The victory studio's fast match running (vs_fast_match): every port a CPU, simulated unpaced until the match is decided and kept.
static bool vs_fast_running(const App *a) { return a->vs_on && a->vs_fast && !a->vs_clip_ok && !a->vs_ending && a->local; }
// Not drawn: the studio between endings (vs_hidden: nothing steps either), its fast match being simulated, and PLAY's fast replay up to
// where it starts (drawing it would flash the match by).
static bool vs_unseen(const App *a) { return vs_hidden(a) || vs_fast_running(a) || (a->vs_ending && a->vs_ff); }

// The ports' pads: a CPU port's comes from the session (MSLOT_CPU); the pads in play go to the human ports in order (the first human the
// first lane's). In the ending the clip's pads, then (its results) the live ones. START never reaches the results: the studio leaves them.
static void vs_pads(App *a, const FSession *s, PadFrame in[SESSION_MAX_PLAYERS])
{
    if (a->vs_ending && s->st.tick >= a->vs_t0 && s->st.tick - a->vs_t0 < a->vs_n) {
        memcpy(in, a->vs_clip[s->st.tick - a->vs_t0], sizeof(PadFrame) * SESSION_MAX_PLAYERS);
    } else {
        u8 games[LOCAL_PLAYERS];
        PadFrame live[LOCAL_PLAYERS];
        for (s32 i = 0; i < LOCAL_PLAYERS; i++) games[i] = (u8)fsession_player_game(s, i);
        input_poll(&a->settings, games, live);
        s32 lane = 0;
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
            const MatchSlot *sl = &s->st.desc.slot[p];
            if (s->st.phase == SESSION_MATCH || s->st.phase == SESSION_RESULTS ? sl->active && !mslot_cpu(sl) : p < LOCAL_PLAYERS)
                in[p] = lane < LOCAL_PLAYERS ? live[lane++] : (PadFrame){ 0 };
        }
    }
    if (s->st.phase == SESSION_RESULTS)
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) in[p].buttons &= ~(u32)PAD_START;
}

// Around the session's step: the match's first tick starts the clip (its snapshot: the state this step began from, the rewind ring's newest),
// every step's pads go into it, the decision is noted, and the results close it and park the session.
static void vs_record(App *a, const FSession *s, const PadFrame in[SESSION_MAX_PLAYERS], u64 tick_before)
{
    if (a->vs_ending) return;
    if (!a->vs_rec && !a->vs_clip_ok && s->st.phase == SESSION_MATCH && a->ring_count > 0) {   // the match's first step
        if (!a->vs_snap) a->vs_snap = malloc(fsession_state_size());
        if (!a->vs_snap) return;
        memcpy(a->vs_snap, a->ring + ((a->ring_head - 1) % REWIND_TICKS) * a->ring_state, a->ring_state);
        a->vs_t0 = tick_before, a->vs_n = 0, a->vs_decided = 0, a->vs_desc = s->st.desc;
        a->vs_rec = true, a->vs_rec_ns = SDL_GetTicksNS();
    }
    if (!a->vs_rec) return;
    if (a->vs_n >= a->vs_cap) {
        const u32 cap = a->vs_cap ? a->vs_cap * 2u : 3600u;
        void *p = realloc(a->vs_clip, (size_t)cap * sizeof *a->vs_clip);
        if (!p) return;
        a->vs_clip = p, a->vs_cap = cap;
    }
    if (tick_before - a->vs_t0 == a->vs_n) memcpy(a->vs_clip[a->vs_n++], in, sizeof(PadFrame) * SESSION_MAX_PLAYERS);
    if (!a->vs_decided && s->st.phase == SESSION_MATCH && s->st.timer >= 1) {
        a->vs_decided = tick_before;
        SDL_Log("victory studio: decided at tick %llu (the match from %llu)", (unsigned long long)tick_before, (unsigned long long)a->vs_t0);
    }
    if (s->st.phase == SESSION_RESULTS) {
        a->vs_rec = false, a->vs_clip_ok = a->vs_decided != 0, a->vs_parked = true;
        const u64 ns = SDL_GetTicksNS() - a->vs_rec_ns;
        SDL_Log("victory studio: the match kept (%u ticks to the results, %.0f ms: %.0fx real time%s)", a->vs_n, (double)ns * 1e-6,
                ns ? (double)a->vs_n * 1e9 / 60.0 / (double)ns : 0.0, a->vs_fast ? ", fast" : "");
    }
}

// PLAY's fast part (once a frame): the match replayed from its start, unpaced and silent, up to where PLAY starts. A tick showing a hit the
// victory screen keeps stops it for this frame, which is drawn, and the screenshot is taken again (matchshot.h; the camera snapped to it).
static void vs_scan_record(App *a, const FSession *s);
static void vs_scan_done(App *a);
static void vs_fast_forward(App *a)
{
    FSession *s = a->local;
    if (!a->vs_ff || !s) return;
    const u64 t0 = SDL_GetTicksNS();
    if (a->vs_ff_pass == 1) {   // the first replay: no frame stops, every tick's bodies noted
        while (a->vs_ff_pass == 1 && s->st.tick < a->vs_scan_to && SDL_GetTicksNS() - t0 < 12000000ull) {   // (local_tick notes the bodies: vs_ff_check)
            const u64 before = s->st.tick;
            local_tick(a);
            if (s->st.tick == before) break;
        }
        return;
    }
    while (s->st.tick < a->vs_ff_to && SDL_GetTicksNS() - t0 < 12000000ull) {
        const u64 before = s->st.tick;
        local_tick(a);
        if (s->st.tick == before) break;
        // the effects stepped every tick too: their display clock only catches up a few ticks a drawn frame (VFX_MAX_CATCHUP), so
        // a replay drawing one frame in hundreds of ticks would show them lagging, lingering in the screenshots
        if (a->effects) app_effects_tick(a->effects, s, s->st.tick);
        if (matchshot_want(s)) {
            a->cam.init = false;
            break;
        }
    }
}

// The victory studio's fast match (BumperVsSetup.fast): every port a CPU, the match stepped unpaced (most of a frame's time) and not drawn
// (vs_unseen) until it's decided and its ending kept (vs_record, as a paced match's); the game's sound muted meanwhile.
static void vs_fast_match(App *a)
{
    if (!vs_fast_running(a)) {
        if (a->vs_fast_quiet) {   // (decided: the sound back, nothing of the unseen match's left ringing into the victory screen)
            app_audio_bake_reset(a->audio);
            app_audio_set_game_quiet(a->audio, false), a->vs_fast_quiet = false;
        }
        return;
    }
    FSession *s = a->local;
    if (!a->vs_fast_quiet) app_audio_set_game_quiet(a->audio, true), a->vs_fast_quiet = true;
    const u64 t0 = SDL_GetTicksNS();
    while (vs_fast_running(a) && SDL_GetTicksNS() - t0 < 14000000ull) {
        const u64 before = s->st.tick;
        local_tick(a);
        if (s->st.tick == before) break;   // (waiting on the match's assets)
    }
}

// A tick of the first replay: each player's body box (its collision diamond, canonical units) at this World tick.
static void vs_scan_record(App *a, const FSession *s)
{
    const World *w = &s->sim.world;
    if (s->st.phase != SESSION_MATCH || w->tick < a->vs_w0) return;
    const u32 i = w->tick - a->vs_w0;
    if (i >= a->vs_capbox) {
        const u32 cap = i + 3600u;
        void *p = realloc(a->vs_box, (size_t)cap * sizeof *a->vs_box);
        if (!p) return;
        a->vs_box = p;
        memset(a->vs_box + a->vs_capbox, 0, (size_t)(cap - a->vs_capbox) * sizeof *a->vs_box);
        a->vs_capbox = cap;
    }
    const MatchAssets *as = world_assets(w);
    for (s32 p = 0; p < KF_PORTS; p++) {
        const Entity *e = player_active_c(w, p);
        MsBox *b = &a->vs_box[i][p];
        if (!e) {
            b->ok = false;
            continue;
        }
        const f32 k = sm_game_scale(as, e->game, w->rules.xg_size), x = e->posture.pos.x * k, y = e->posture.pos.y * k;
        // (kb: knockback, launched with the hit's freeze over)
        *b = (MsBox){ true, e->fighter.hitstun > 0 && e->fighter.hitlag <= 0, x + e->coll.diamond.left * k, x + e->coll.diamond.right * k,
                      y + e->coll.diamond.bottom * k, y + e->coll.diamond.top * k, e->posture.facing, e->fighter.percent };
        const f32 cx = 0.5F * (b->l + b->r), hw = 0.5F * MS_BODY_W * (b->t - b->b);   // (the diamond is narrower than the body the camera sees)
        if (b->r - b->l < 2.0F * hw) b->l = cx - hw, b->r = cx + hw;
    }
    if (i + 1u > a->vs_nbox) a->vs_nbox = i + 1u;
    // the hits: an attacker's last landed hit changed (a multi-hit's hits on one victim, close together, are one: its last)
    const KillLog *l = &s->st.kills;
    for (s32 p = 0; p < KF_PORTS; p++) {
        const u32 lt = l->land_tick[p];
        if (!lt || lt == a->vs_land_prev[p]) continue;
        a->vs_land_prev[p] = lt;
        const u8 v = l->land_victim[p];
        if (v >= KF_PORTS || v == p) continue;
        NsHit *last = NULL;
        for (u32 h = a->vs_nhits; h-- > 0;)
            if (a->vs_hits[h].a == p) {
                last = &a->vs_hits[h];
                break;
            }
        if (last && last->v == v && lt - last->before < 20u) {
            last->before = lt;
            continue;
        }
        if (a->vs_nhits >= a->vs_caphits) {
            const u32 cap = a->vs_caphits ? a->vs_caphits * 2u : 256u;
            void *q = realloc(a->vs_hits, (size_t)cap * sizeof *a->vs_hits);
            if (!q) return;
            a->vs_hits = q, a->vs_caphits = cap;
        }
        a->vs_hits[a->vs_nhits++] = (NsHit){ lt, lt, (u8)p, v, false, 0.0F };
    }
}

// The first replay is over. The GALLERY: every landed hit of any player whose frame passes the rule (matchshot_pick: after the hit, the
// victim launched, close, in front of the attacker), the KOs first, then the hardest hits, each attacker in at least once where it can be,
// none within VS_GAL_APART ticks of another; at most KF_PER_PLAYER, in the match's order with the deciding KO last (the victory screen
// shows it first). Its frames are planned; then the match from its start again, the second replay taking them.
#define VS_GAL_APART 90u
#define VS_GAL_WANT 4   // frames the gallery fills up to with loosely framed hits when the spacing rule leaves fewer (vs_scan_done)
// The night screen's scenes (nightscene.h): chosen among every landed hit the first replay saw (nightscene_choose).
static void vs_scenes_plan(App *a)
{
    NsWindow w[NS_MAX_SCENES];
    const s32 n = nightscene_choose(a->vs_hits, a->vs_nhits, a->vs_w0, a->local ? a->local->st.kills.decided_tick : 0u, w);
    nightscene_plan(w, n);
    SDL_Log("victory studio: %d night scene(s) planned from %u hits", (int)n, a->vs_nhits);
}

static void vs_scan_done(App *a)
{
    FSession *s = a->local;
    const KillLog *l = &s->st.kills;
    const MsBox (*bx)[KF_PORTS] = (const MsBox (*)[KF_PORTS])a->vs_box;
    // each hit's damage (the victim's percent over it) and whether it was a KO
    for (u32 h = 0; h < a->vs_nhits; h++) {
        NsHit *H = &a->vs_hits[h];
        const u32 t0 = H->first > a->vs_w0 + 1u ? H->first - 1u : a->vs_w0, t1 = kf_moment_tick(H->before, KF_MOMENT_IMPACT) + 2u;
        if (t0 >= a->vs_w0 && t1 - a->vs_w0 < a->vs_nbox && t0 - a->vs_w0 < a->vs_nbox) H->dmg = bx[t1 - a->vs_w0][H->v].percent - bx[t0 - a->vs_w0][H->v].percent;
        for (s32 p = 0; p < KF_PORTS; p++) {
            const s32 nk = l->nkill[p] < KF_PER_PLAYER ? l->nkill[p] : KF_PER_PLAYER;
            for (s32 k = 0; k < nk; k++)
                if (l->kill[p][k].attacker == H->a && l->kill[p][k].victim == H->v && l->kill[p][k].tick == H->before) H->kill = true;
        }
    }
    // a KO whose hit the scan didn't see as its attacker's last landed hit (it hit two at once): the record is a hit of its own
    for (s32 p = 0; p < KF_PORTS; p++)
        for (s32 k = 0; k < (l->nkill[p] < KF_PER_PLAYER ? l->nkill[p] : KF_PER_PLAYER); k++) {
            const KillRec *r = &l->kill[p][k];
            bool seen = !r->tick;
            for (u32 h = 0; h < a->vs_nhits && !seen; h++) seen = a->vs_hits[h].kill && a->vs_hits[h].before == r->tick && a->vs_hits[h].v == r->victim;
            if (seen || a->vs_nhits >= a->vs_caphits) continue;
            a->vs_hits[a->vs_nhits++] = (NsHit){ r->tick, r->tick, r->attacker, r->victim, true, 0.0F };
        }
    // the candidates: the hits with a frame
    s32 cand[512], nc = 0;
    u32 at_of[512];
    for (u32 h = 0; h < a->vs_nhits && nc < 512; h++)
        if (matchshot_pick(kf_moment_tick(a->vs_hits[h].before, KF_MOMENT_IMPACT), a->vs_hits[h].a, a->vs_hits[h].v, a->vs_hits[h].kill, a->vs_w0, a->vs_nbox, bx,
                           &at_of[nc]))
            cand[nc++] = (s32)h;
    s32 pick[KF_PER_PLAYER], np = 0;
    u32 pick_at[KF_PER_PLAYER];
    const NsHit *H = a->vs_hits;
    bool used[512];
    memset(used, 0, sizeof used);
    // (one pass of the picking: `want` says which hits it takes; spaced from the ones taken)
#define VS_TAKE(cond)                                                                                                         for (s32 c = 0; c < nc && np < KF_PER_PLAYER; c++) {                                                                          if (used[c]) continue;                                                                                                    const NsHit *Hc = &H[cand[c]];                                                                                     if (!(cond)) continue;                                                                                                    bool near = false;                                                                                                        for (s32 q = 0; q < np; q++) {                                                                                                const u32 b0 = H[pick[q]].before, b1 = Hc->before;                                                                        near |= (b0 > b1 ? b0 - b1 : b1 - b0) < VS_GAL_APART;                                                                 }                                                                                                                         if (near && !Hc->kill) continue;                                                                                          used[c] = true, pick[np] = cand[c], pick_at[np++] = at_of[c];                                                         }
    VS_TAKE(Hc->kill)   // every KO
    // then the hardest hits: first each attacker's hardest (who isn't in yet), then any
    s32 order[512];
    for (s32 c = 0; c < nc; c++) order[c] = c;
    for (s32 x = 1; x < nc; x++)
        for (s32 y = x; y > 0 && H[cand[order[y]]].dmg > H[cand[order[y - 1]]].dmg; y--) {
            const s32 t = order[y];
            order[y] = order[y - 1], order[y - 1] = t;
        }
    for (s32 o = 0; o < nc && np < KF_PER_PLAYER; o++) {
        const s32 c = order[o];
        bool in = false;
        for (s32 q = 0; q < np; q++) in |= H[pick[q]].a == H[cand[c]].a;
        if (in || used[c]) continue;
        bool near = false;
        for (s32 q = 0; q < np; q++) near |= (H[pick[q]].before > H[cand[c]].before ? H[pick[q]].before - H[cand[c]].before : H[cand[c]].before - H[pick[q]].before) < VS_GAL_APART;
        if (near) continue;
        used[c] = true, pick[np] = cand[c], pick_at[np++] = at_of[c];
    }
    for (s32 o = 0; o < nc && np < KF_PER_PLAYER; o++) {
        const s32 c = order[o];
        if (used[c]) continue;
        bool near = false;
        for (s32 q = 0; q < np; q++) near |= (H[pick[q]].before > H[cand[c]].before ? H[pick[q]].before - H[cand[c]].before : H[cand[c]].before - H[pick[q]].before) < VS_GAL_APART;
        if (near) continue;
        used[c] = true, pick[np] = cand[c], pick_at[np++] = at_of[c];
    }
#undef VS_TAKE
    // still fewer than VS_GAL_WANT: the hits the spacing rule found no frame for, framed as a KO is (farther apart, then any distance, then the
    // first launched frame: matchshot_pick's KO fallbacks), the hardest first, spaced as the others (a 1-stock match has one KO: the screen
    // still gets a few frames to cycle)
    if (np < VS_GAL_WANT) {
        s32 loose[512], nl = 0;
        u32 loose_at[512];
        for (u32 h = 0; h < a->vs_nhits && nl < 512; h++) {
            bool in_cand = false;
            for (s32 c = 0; c < nc && !in_cand; c++) in_cand = cand[c] == (s32)h;
            if (in_cand || a->vs_hits[h].kill) continue;
            if (matchshot_pick(kf_moment_tick(a->vs_hits[h].before, KF_MOMENT_IMPACT), a->vs_hits[h].a, a->vs_hits[h].v, true, a->vs_w0, a->vs_nbox, bx, &loose_at[nl]))
                loose[nl++] = (s32)h;
        }
        for (s32 x = 1; x < nl; x++)
            for (s32 y = x; y > 0 && H[loose[y]].dmg > H[loose[y - 1]].dmg; y--) {
                const s32 t = loose[y];
                const u32 ta = loose_at[y];
                loose[y] = loose[y - 1], loose_at[y] = loose_at[y - 1], loose[y - 1] = t, loose_at[y - 1] = ta;
            }
        for (s32 o = 0; o < nl && np < VS_GAL_WANT; o++) {
            bool near = false;
            for (s32 q = 0; q < np; q++) near |= (H[pick[q]].before > H[loose[o]].before ? H[pick[q]].before - H[loose[o]].before : H[loose[o]].before - H[pick[q]].before) < VS_GAL_APART;
            if (near) continue;
            pick[np] = loose[o], pick_at[np++] = loose_at[o];
        }
    }
    // the match's order, the deciding KO (the last KO) last
    for (s32 x = 1; x < np; x++)
        for (s32 y = x; y > 0 && H[pick[y]].before < H[pick[y - 1]].before; y--) {
            const s32 t = pick[y];
            const u32 ta = pick_at[y];
            pick[y] = pick[y - 1], pick_at[y] = pick_at[y - 1], pick[y - 1] = t, pick_at[y - 1] = ta;
        }
    s32 last_ko = -1;
    for (s32 q = 0; q < np; q++)
        if (H[pick[q]].kill) last_ko = q;
    if (last_ko >= 0 && last_ko != np - 1) {
        const s32 t = pick[last_ko];
        const u32 ta = pick_at[last_ko];
        for (s32 q = last_ko; q + 1 < np; q++) pick[q] = pick[q + 1], pick_at[q] = pick_at[q + 1];
        pick[np - 1] = t, pick_at[np - 1] = ta;
    }
    u32 key[64], at[64];
    s32 n = 0;
    a->vs_gal_n = np, a->vs_gal_done = false;
    for (s32 q = 0; q < np; q++) {
        const NsHit *Hq = &H[pick[q]];
        a->vs_gal[q] = (KillRec){ Hq->before, Hq->a, Hq->v, (u8)(Hq->kill ? 0 : 1), 0 };
        key[n] = kf_moment_tick(Hq->before, KF_MOMENT_IMPACT), at[n++] = pick_at[q];
        SDL_Log("victory studio: gallery %d: P%d on P%d at %u%s (%.0f%%), its frame +%u", (int)q + 1, Hq->a + 1, Hq->v + 1, Hq->before, Hq->kill ? ", a KO" : "",
                (double)Hq->dmg, pick_at[q] - key[n - 1]);
    }
    if (l->decided_tick && n < 64) key[n] = at[n] = l->decided_tick, n++;   // (the decision: its own frame, the failsafe's)
    matchshot_plan(true, key, at, n);
    vs_scenes_plan(a);
    fsession_load(s, a->vs_snap);
    s->st.room.night = a->vs_night ? 1 : 0;
    a->prev = s->sim;
    a->ring_count = a->ring_head = 0;
    a->cam.init = false;
    a->vs_ff_pass = 2;
    SDL_Log("victory studio: %u hits, %d with a frame, %d in the gallery; replaying again to take them", a->vs_nhits, (int)nc, (int)np);
}

// The gallery into the session's kill log as the victory screen opens (the winner's kill list: the victory screen cycles through it, each
// record's attacker and whether it was a KO with it). The studio's own session: what it writes is a sandbox's.
static void vs_gallery_inject(App *a, FSession *s)
{
    if (!a->vs_ending || a->vs_gal_done || a->vs_gal_n <= 0 || a->vs_ff_pass != 2) return;
    if (s->st.phase != SESSION_RESULTS) return;   // (the winner settled: the victory screen's first tick, its list one tick behind)
    const u32 w = s->st.stats.winner;
    if (w >= KF_PORTS) return;
    KillLog *l = &s->st.kills;
    for (s32 q = 0; q < a->vs_gal_n; q++) l->kill[w][q] = a->vs_gal[q];
    l->nkill[w] = (u8)a->vs_gal_n;
    a->vs_gal_done = true;
    SDL_Log("victory studio: the gallery (%d) in the log as P%u's, at tick %llu (phase %d, timer %u)", (int)a->vs_gal_n, w + 1, (unsigned long long)s->st.tick,
            (int)s->st.phase, (unsigned)s->st.timer);
}

// The fast replay has reached where PLAY starts (after any step, however the session is stepped): live from here, with sound.
static void vs_ff_check(App *a, const FSession *s)
{
    if (a->vs_ff && a->vs_ff_pass == 1) {   // the first replay: this tick's bodies; at its end the frames are chosen and the second begins
        vs_scan_record(a, s);
        if (s->st.tick >= a->vs_scan_to) vs_scan_done(a);
        return;
    }
    if (!a->vs_ff || a->vs_ff_pass != 2 || s->st.tick < a->vs_ff_to) return;
    a->vs_ff = false;
    a->cam.init = false;
    app_audio_set_game_quiet(a->audio, false);
    SDL_Log("victory studio: replayed to tick %llu; PLAY goes on live", (unsigned long long)s->st.tick);
}

// The playtest notes (notes.h): a match's first step starts its recording (the content and assets hashes for its setup),
// every later step goes into it, and the test hooks' scripted key holds and pause-menu quit count match ticks from there.
static void notes_local_step(App *a, const FSession *s, u32 phase_before, u32 match_before, const PadFrame *in)
{
    if (notes_starts(s, phase_before, match_before)) {
        a->notes_match_tick0 = s->st.tick;
        a->note_at_i = 0, a->pause_quit_step = 0, a->pause_resume_step = 0;
        MatchKey k = fsession_match_key(&a->content, &s->st.desc);
        AssetEntry *e = asset_cache_get(&a->cache, &k, false);
        NotesMeta m = { a->content_hash, e ? e->hash : 0, a->local_seed, &a->content };
        notes_begin(s, &m);
    } else {
        notes_tick(s, in);
    }
}

// The test hooks (--note-at, --pause-quit-at): once a frame, by the current match's tick.
static void notes_scripted(App *a)
{
    const FSession *s = a->local;
    if (!s || a->np || a->replay.on || s->st.phase != SESSION_MATCH || s->st.tick < a->notes_match_tick0) return;
    const u64 mt = s->st.tick - a->notes_match_tick0;
    if (a->note_at_i < a->nnote_at) {
        if (!a->note_at_down && mt >= a->note_at[a->note_at_i][0]) notes_key(true, s), a->note_at_down = true;
        if (a->note_at_down && mt >= a->note_at[a->note_at_i][1]) notes_key(false, s), a->note_at_down = false, a->note_at_i++;
    }
    if (a->pause_quit_at && mt >= a->pause_quit_at && a->pause_quit_step < 2) {
        // START (the pause opens), then Z ten ticks later (the menu's quit from any row: pausemenu.h), as P1's presses
        s32 was = a->pause_quit_step;
        if (was == 0) a->pause_click = PAD_START, a->pause_click_stream = 0, a->pause_quit_step = 1;
        else if (s->st.menus.paused && mt >= a->pause_quit_at + 10) a->pause_click = PAD_Z, a->pause_click_stream = 0, a->pause_quit_step = 2;
        if (a->pause_quit_step != was) SDL_Log("notes: --pause-quit-at: %s at match tick %llu", a->pause_quit_step == 1 ? "START" : "Z (quit)", (unsigned long long)mt);
    }
    if (a->pause_resume_at && mt >= a->pause_resume_at && a->pause_resume_step < 2 && !a->pause_click) {
        // START (the pause opens), then START again N ticks later (the menu's RESUME), as P1's presses (the session's ticks run on while paused)
        const s32 was = a->pause_resume_step;
        if (was == 0 && !s->st.menus.paused) a->pause_click = PAD_START, a->pause_click_stream = 0, a->pause_resume_step = 1;
        else if (was == 1 && s->st.menus.paused && mt >= a->pause_resume_at + a->pause_resume_len) a->pause_click = PAD_START, a->pause_click_stream = 0, a->pause_resume_step = 2;
        if (a->pause_resume_step != was) SDL_Log("notes: --pause-resume-at: START (%s) at match tick %llu", was == 0 ? "pause" : "resume", (unsigned long long)mt);
    }
}

// The Rhythm Game's mode (rhgmode.h): the room's theme (night, local session) asks for it.
static const ThemeDef *room_theme_def(App *a, const FSession *s);
static bool rhg_active(App *a, const FSession *s)
{
    if (!s || s != a->local || a->np || a->replay.on) return false;
    const ThemeDef *d = room_theme_def(a, s);
    return d && d->rhythm;
}
static bool rhg_stage_hook(void *user, FSession *s, const PadFrame *in)
{
    App *a = user;
    return rhgm_stage(&a->rhg, a->audio, s, in, rhg_active(a, s));
}

// The fight's sound modes by name (--rf-sound; RF_SND_*), and the notes' shift after the planned targets (ticks): --rf-shift, else
// RF_BLOB_SHIFT for the blob and the burst (the hit sound starts up to a tick early and is delayed onto its note), 0 for the rest.
static const char *const kRfSoundNames[RF_SND_COUNT] = { "blob", "gate", "all", "burst" };
static s32 rf_sound_parse(const char *v)
{
    for (s32 i = 0; i < RF_SND_COUNT; i++)
        if (!strcmp(v, kRfSoundNames[i])) return i;
    return -1;
}
static s32 rf_shift_for(const App *a, s32 mode) { return a->rf_shift_given ? a->rf_shift_arg : mode == RF_SND_BLOB || mode == RF_SND_BURST ? RF_BLOB_SHIFT : 0; }
static s32 rf_shift(const App *a) { return a->rfp ? a->rfp_shift : rf_shift_for(a, a->rf_sound); }

static int cmp_u32_asc(const void *x, const void *y);

// --rf-chart: the chart's notes become the conductor's targets (list mode), the song's 0 a second after `tick`; the planner aims at each note
// less the shift; the notes (merged as the conductor merges them) are the sound gate's and the measure's.
static void rf_chart_arm(App *a, u64 tick)
{
    a->rf_chart_armed = true;
    static RhChart c;
    char err[256];
    if (rh_chart_load(&c, a->rf_chart, err, sizeof err)) {
        SDL_Log("--rf-chart: %s: %s", a->rf_chart, err);
        return;
    }
    u32 *t = malloc(sizeof *t * (c.nnote ? (u32)c.nnote : 1u)), m = 0;
    if (!t) return;
    a->rfp_origin = (s64)tick + 60;
    const s64 sh = rf_shift(a);
    for (s32 i = 0; i < c.nnote; i++) t[m++] = (u32)(a->rfp_origin + lround(c.note[i].ms * 0.06) - sh);
    rhythmfight_set_targets(a->rf, t, m, 0);
    qsort(t, m, sizeof *t, cmp_u32_asc);
    for (u32 i = 0; i < m; i++) t[i] += (u32)sh;
    free(a->rfp_tgt);
    a->rfp_tgt = t, a->rfp_ntgt = rhythmfight_merge_targets(t, m, RF_MERGE_GAP, t, NULL);
    a->rfp_armed = true;
    SDL_Log("--rf-chart: %s: %d notes, %u targets from match tick %lld", a->rf_chart, (int)c.nnote, (unsigned)a->rfp_ntgt, (long long)a->rfp_origin);
}

// --- the theme-switch test's hooks (dev: tools/test_app_theme_switch.py; FRONTEND "The theme switch") ---------------------
// $SM_THEME_AT="PHASE:VISIT:TICKS:NAME;...": the shell's theme list picks theme NAME (its display or folder name) TICKS session ticks into
// phase PHASE (css, stage, loading, results) while the session's match count is VISIT (0 the first select screen, 1 its match's results
// and the select screen after them, ...), as a player picking it in SETTINGS > THEME would (a->theme_req). $SM_THEME_STATE="PHASE:VISIT:TICKS,
// ...": at those points every theme-derived value the app holds goes to the log as one line, "themestate PHASE:VISIT:TICKS: ...", and with
// $SM_THEME_STATE_SHOT=PREFIX the frame to PREFIX_PHASE_VISIT_TICKS.png; $SM_THEME_STATE_QUIT=1 ends the run once every point is logged. A fresh
// start on the same theme must log the same values.
static void render(App *a, f32 alpha, const char *capture_path);
static const char *const kPhaseKeys[] = { "css", "loading", "match", "results", "stage", "event" };
typedef struct ThemePoint { s32 phase; u32 visit; u64 ticks; char name[48]; bool done; } ThemePoint;
static s32 theme_points(const char *env, ThemePoint *pt, s32 max, bool named)
{
    const char *v = SDL_getenv(env);
    s32 n = 0;
    for (const char *p = v; p && *p && n < max;) {
        char ph[16] = "", nm[48] = "";
        unsigned vis = 0;
        unsigned long long tk = 0;
        const char *e = p + strcspn(p, named ? ";" : ",");
        char item[128];
        snprintf(item, sizeof item, "%.*s", (int)(e - p), p);
        if (sscanf(item, "%15[a-z]:%u:%llu:%47[^;]", ph, &vis, &tk, nm) >= 3) {
            s32 k = -1;
            for (s32 i = 0; i < (s32)SM_ARRAY_COUNT(kPhaseKeys); i++)
                if (!strcmp(ph, kPhaseKeys[i])) k = i;
            if (k >= 0) pt[n++] = (ThemePoint){ k, vis, tk, "", false }, snprintf(pt[n - 1].name, sizeof pt[n - 1].name, "%s", nm);
        }
        p = *e ? e + 1 : e;
    }
    return n;
}
static bool theme_point_now(const FSession *s, const ThemePoint *p)
{
    return s && !p->done && (s32)s->st.phase == p->phase && s->st.match_count == p->visit && s->st.tick - s->st.phase_tick >= p->ticks;
}
static void theme_script(App *a, const FSession *s)
{
    static ThemePoint pt[16];
    static s32 n = -1;
    if (n < 0) {
        n = theme_points("SM_THEME_AT", pt, 16, true);
        if (n > 0 && s && s->content) {
            char l[1024] = "";
            for (s32 k = 0; k < s->content->nthemes; k++) snprintf(l + strlen(l), sizeof l - strlen(l), "%s%s", k ? ", " : "", s->content->themes[k].label);
            SDL_Log("themes: SM_THEME_AT: the room's themes: %s", l);
        }
    }
    for (s32 i = 0; i < n && s && s->content; i++) {
        if (!theme_point_now(s, &pt[i])) continue;
        pt[i].done = true;
        s32 found = -1;
        for (s32 k = 0; k < s->content->nthemes && found < 0; k++) {
            const Theme *t = theme_lib_find(&a->themes, s->content->themes[k].id);
            if (!SDL_strcasecmp(s->content->themes[k].label, pt[i].name) || (t && (!SDL_strcasecmp(t->def.name, pt[i].name) || !SDL_strcasecmp(t->folder, pt[i].name))))
                found = k;
        }
        SDL_Log("themes: SM_THEME_AT %s:%u:%llu picks %s (%s)", kPhaseKeys[pt[i].phase], (unsigned)pt[i].visit, (unsigned long long)pt[i].ticks, pt[i].name,
                found >= 0 ? "in the room's list" : "NOT in the room's list");
        if (found >= 0) a->theme_req = (u8)(found + 1);
    }
}
static u64 s_credit_theme = ~0ull;   // (credits_theme_sync's current theme: the state line's)
static bool theme_state_points(App *a)
{
    static ThemePoint pt[24];
    static s32 n = -1;
    if (n < 0) n = theme_points("SM_THEME_STATE", pt, 24, false);
    const FSession *s = app_session(a);
    static s32 last_phase = -1;
    static u32 last_visit;
    if (n > 0 && s && ((s32)s->st.phase != last_phase || s->st.match_count != last_visit)) {
        last_phase = (s32)s->st.phase, last_visit = s->st.match_count;
        SDL_Log("themestate phase %s:%u from session tick %llu", kPhaseKeys[last_phase], (unsigned)last_visit, (unsigned long long)s->st.phase_tick);
    }
    for (s32 i = 0; i < n; i++) {
        if (!theme_point_now(s, &pt[i])) continue;
        pt[i].done = true;
        char key[48], path[600] = "";
        snprintf(key, sizeof key, "%s:%u:%llu", kPhaseKeys[pt[i].phase], (unsigned)pt[i].visit, (unsigned long long)pt[i].ticks);
        const char *shot = SDL_getenv("SM_THEME_STATE_SHOT");
        if (shot) snprintf(path, sizeof path, "%s_%s_%u_%llu.png", shot, kPhaseKeys[pt[i].phase], (unsigned)pt[i].visit, (unsigned long long)pt[i].ticks);
        themeplay_apply(app_audio_theme(a->audio), s);   // (as the frame's own draw has it: the theme its ticks left)
        render(a, 1.0F, path[0] ? path : NULL);   // (the frame of this point; its draw may ask for what the state then holds)
        char cv[700], au[300];
        cssview_theme_state(cv, sizeof cv);
        if (a->audio) app_audio_theme_state(a->audio, au, sizeof au);
        else snprintf(au, sizeof au, "player=-");
        const SessionTheme *rt = s->content ? party_theme(&s->st, s->content) : NULL;
        const ThemeDef *rd = room_theme_def(a, s);
        const Theme *ct = s_credit_theme != ~0ull && s_credit_theme ? theme_lib_find(&a->themes, s_credit_theme) : NULL;
        SDL_Log("themestate %s: room=%s offered=%s night=%d %s costume=%s props=%s credits=%s %s", key, rt ? rt->label : "-", rd ? rd->name : "-",
                (int)session_night(&s->st), au, a->ts_costume, a->ts_props, ct ? ct->def.name : "-", cv);
    }
    bool all = n > 0;
    for (s32 i = 0; i < n; i++) all &= pt[i].done;
    return all;   // (every point logged: $SM_THEME_STATE_QUIT ends the run there)
}

// LOADING's match can't load on this machine: its assets' build failed (a game's files can't be read, a damaged cache entry;
// assetjobs.h), so its ready frame says so and the room goes back to the character select (fsession.h RoomState.load_cant).
// Said once (datamiss.h). A build that is still running, or one never tried, is not a failure.
static bool load_cant(App *a, FSession *s)
{
    MatchKey k;
    char err[160];
    if (!s || s->st.phase != SESSION_LOADING || !fsession_pending_key(s, &k) || !asset_jobs_failed(&a->cache, &k, err, sizeof err)) return false;
    datamiss_load_failed(&a->dmiss, k.stage_game >= 1 && k.stage_game <= MGAME_COUNT ? k.stage_game - 1 : -1, err, s->st.phase_tick, SDL_GetTicksNS());
    return true;
}

static void local_tick(App *a)
{
    if (a->replay.on) {
        local_replay_tick(a);
        return;
    }
    PadFrame in[SESSION_MAX_PLAYERS];
    memset(in, 0, sizeof in);
    FSession *s = a->local;
    if (vs_hidden(a)) return;   // (the victory studio between endings: nothing steps)
    bool scripted = a->shot_path || a->css_demo || (a->quick && (a->demo_fight || a->demo_hybrid || a->demo_shoot || a->demo_sd || a->demo_tabuu || SDL_getenv("SM_DEMO_SCRIPT"))) ||
                    (a->ui_demo && !a->quick);   // a live --quick --demo-fight, --demo-shoot, --demo-sd or --ui-demo plays its script too (perf runs, --shot-at series)
    if (a->vs_on) {
        vs_pads(a, s, in);   // the victory studio's: CPUs and pads, or the kept ending's
    } else if (a->look_match) {
        // the look studio's match: every fighter stands (neutral input; the barriers below still answered)
    } else if (scripted) {
        for (s32 i = 0; i < SESSION_MAX_PLAYERS; i++) in[i] = demo_input(a, s->st.tick, i);
        demo_percent(a);
    } else {
        u8 games[LOCAL_PLAYERS];
        for (s32 i = 0; i < LOCAL_PLAYERS; i++) games[i] = (u8)fsession_player_game(s, i);
        // The tick lock (--tick-lock, a verify session; padlock.h, docs/PLAYTEST.md §10): in a match the router's pads for this
        // tick are the ones it fixed for both sides, so the emulator's game takes the very pad this tick does. The match's
        // tick 0 is its first step (begin_match sets phase_tick in the step before it). Outside a match, and when the router
        // is gone, the live stream as before. WAIT: the router holds this tick for the emulator (it is behind); no step yet.
        PrLock lk = PRLOCK_OFF;
        if (prclient_lock_enabled() && s->st.phase == SESSION_MATCH && !a->shell.open) {
            lk = prclient_lock_tick((u32)s->st.match_count, (u32)(s->st.tick - s->st.phase_tick - 1));
            if (lk == PRLOCK_WAIT) return;
        }
        input_poll(&a->settings, games, in);
        if (lk == PRLOCK_READY) prclient_lock_end();
        // the shell's claim (shellin.h): neutral while it's open, its summon combo kept out
        if (shellin_filter(&a->shellin, a->shell.open, in, LOCAL_PLAYERS)) shell_open(&a->shell, SHELL_HOME);
        if (a->shell.open) return;   // local play pauses under the shell
        // --bots: the bot plays those lanes; an idle one (--bots-idle, toggled) stands with a neutral pad, also over a
        // device bound to its lane (the router's pad 2), but still goes through the results and picks its fighter
        bool menus = s->st.phase == SESSION_CSS || s->st.phase == SESSION_STAGE || s->st.phase == SESSION_EVENT || s->st.phase == SESSION_RESULTS;
        for (s32 i = 0; i < SESSION_MAX_PLAYERS; i++) {
            if (!(a->bot_lanes >> i & 1u)) continue;
            if (a->bot_live >> i & 1u || menus) in[i] = bot_pad(&a->lbot[i], s);
            else memset(&in[i], 0, sizeof in[i]);
        }
        if (a->bot_room) demo_percent(a);   // (--demo-long-match: the damage ramps, so the bot's matches end in KOs)
    }
    if (!a->vs_on && !a->look_match) {   // a game whose select-screen grid is still being made can't be picked or started here (gameprep.h)
        gameprep_set_content(&a->content, a->settings.portrait_style == PORTRAIT_STYLE_BAKED);   // (a tick may come before the first frame)
        s32 ports[SESSION_MAX_PLAYERS];
        for (s32 i = 0; i < SESSION_MAX_PLAYERS; i++) ports[i] = i;
        gameprep_filter(s, in, ports, SESSION_MAX_PLAYERS);
    }
    pause_click_apply(a, in, SESSION_MAX_PLAYERS, NULL);   // (a click on the pause menu's RESUME or QUIT: its owner's START or Z)
    a->lat_poll_ns = SDL_GetTicksNS();
    // SM_LATPROBE: a synthetic input "arrives" at lat_probe_at; the first tick polled after it reads it
    if (a->lat_probe && a->lat_probe_at && !a->lat_probe_tick && a->lat_poll_ns >= a->lat_probe_at)
        a->lat_probe_tick = s->st.tick + 1;   // the tick this step makes
    memcpy(a->last_in, in, sizeof in);
    // Outside the tick: the pending match's assets (FSession's LOADING window), built on an importer
    // thread, and its models. The room is this machine (stream 0): while a barrier is open its frame is
    // the ready frame once they are there (the stage select loads nothing yet).
    bool ready = match_ready(a, s, true);
    s32 kind = fsession_barrier_kind(s);
    if (kind) {
        memset(&in[0], 0, sizeof in[0]);
        if (kind == 1 || ready) in[0] = kind == 3 && challenger_cant() ? pad_sys_ready_cant() : pad_sys(PAD_SYS_READY);
        else if (kind == 2 && load_cant(a, s)) in[0] = pad_sys_ready_noload();   // (the match can't load here: back to the select screen)
    } else {
        if (a->night_req && s->st.phase != SESSION_MATCH) {   // the shell's day / night: a night frame on the one stream, over no match's input
            const bool night = a->night_req == 2;
            a->night_req = 0;
            if (night != session_night(&s->st)) in[0] = pad_sys_night(night);
        }
        theme_script(a, s);   // ($SM_THEME_AT, dev)
        if (a->theme_req && !a->replay.on && s->st.phase != SESSION_MATCH && !pad_sys_code(&in[0])) {   // the shell's theme list: the room's theme, now
            const u8 theme = (u8)(a->theme_req - 1);
            a->theme_req = 0;
            if (theme != s->st.party.theme) {
                in[0] = pad_sys_theme(theme);
                SDL_Log("themes: the room's theme goes to %u (%s) at tick %llu", (unsigned)theme,
                        s->content && theme < s->content->nthemes ? s->content->themes[theme].label : "?", (unsigned long long)s->st.tick);
            }
        }
        if (a->rot_on && !a->replay.on && !pad_sys_code(&in[0])) {   // the theme rotation (daynight.h), a tick in place of P1's pad
            PadFrame f;
            if (fsession_rot_frame(s, a->rot_allow, a->rot_repeat, &a->rot_sent, &f)) {
                in[0] = f;
                SDL_Log("themes: the rotation goes to the session at tick %llu: %s, themes %03x", (unsigned long long)s->st.tick,
                        a->rot_repeat ? "repeat" : "shuffle", (unsigned)a->rot_allow);
            }
        }
        // the players' input options and the room's rules, changed since the session began: each player's own stream (the rules
        // on the host's, stream 0), a piece a tick in place of that pad, never in a match (fsession_opts_frame)
        if (a->opts_on && !a->replay.on) {
            PadFrame f;
            bool owed = false;
            if (!pad_sys_code(&in[0]) && fsession_inrule_frame(s, &a->inrule_want, &a->opt_stamp[0], &f)) in[0] = f, owed = true;
            for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
                if (!pad_sys_code(&in[p]) && fsession_opts_frame(s, p, a->opt_want[p], &a->opt_stamp[p], &f)) in[p] = f, owed = true;
            if (owed) a->opts_sending = true;
            else if (a->opts_sending && s->st.phase != SESSION_MATCH) {   // (the change is in the session's state: said once)
                a->opts_sending = false;
                char t[300];
                SDL_Log("controls: the session holds the players' options (the ones not at a game's default follow)");
                for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
                    for (s32 g = 0; g < MGAME_COUNT; g++)
                        if (sm_inopts_format(&s->st.inopts[p][g], t, sizeof t)[0]) SDL_Log("controls: P%d %s: %s", (int)p + 1, ctlp_tab_name(CTLP_TAB_GAME(g)), t);
                if (sm_inrule_format(&s->st.inrule, SM_INRULE_NEW_ROOM, t, sizeof t)[0]) SDL_Log("controls: the session's room input rules: %s", t);
            }
        }
    }
    // --popup: a party popup at its tick, and the chooser's scripted X and A
    if (a->popup_kind && s->st.tick == a->popup_at)
        SDL_Log("popup %d: %s", (int)a->popup_kind, fsession_debug_popup(s, a->popup_kind) ? "open" : "nothing to choose");
    // dev: $SM_DECIDE_AT=T decides the match for P1 at session tick T (GAME!, the victory lap, the results: the end's sign in captures)
    if (getenv("SM_DECIDE_AT") && s->st.phase == SESSION_MATCH && !s->st.timer && s->st.tick == (u64)atoll(getenv("SM_DECIDE_AT")))
        (void)fsession_debug_popup(s, PARTY_POPUP_NONE);
    // dev: $SM_FINAL_BLOW_AT=T sets up the final blow at session tick T (gameend.h: the close-up in captures): P2 on its last stock at 300%
    // facing P1, ten units to its right, and P1's forward smash (the C-stick) 20 ticks later. Local sessions only (it writes the World).
    if (getenv("SM_FINAL_BLOW_AT") && s->st.phase == SESSION_MATCH && !s->st.timer && !a->np) {
        const u64 t0 = (u64)atoll(getenv("SM_FINAL_BLOW_AT"));
        if (s->st.tick == t0) {
            sim_place_fighter(&s->sim, 0, -10.0F, 0.0F, 1);
            sim_place_fighter(&s->sim, 1, 0.0F, 0.0F, -1);
            Entity *v = (Entity *)player_active_c(&s->sim.world, 1);
            if (v) v->fighter.percent = 300.0F;
            s->sim.world.rules.stocks[1] = 1;
        }
        if (s->st.tick >= t0 + 20u && s->st.tick < t0 + 23u) in[0].cx = 127;
    }
    if (s->st.party.popup && s->st.party.chooser >= 0) {
        s32 ch = s->st.party.chooser;
        if (a->popup_preview_at && s->st.tick == a->popup_preview_at) in[ch].buttons |= PAD_X;
        if (a->popup_lock_at && s->st.tick == a->popup_lock_at) in[ch].buttons |= PAD_A;
        // --popup-cursor N: the chooser moves down N options after the popup's grace (a press every other tick)
        u64 t0 = a->popup_at + PARTY_GRACE_TICKS + 1;
        if (a->popup_cursor > 0 && s->st.tick >= t0 && s->st.tick < t0 + 2u * (u64)a->popup_cursor && !((s->st.tick - t0) & 1u))
            in[ch].buttons |= PAD_DDOWN;
    }
    if (a->turbo_arg && s->st.phase == SESSION_MATCH) s->sim.world.rules.turbo = a->turbo_arg;   // --turbo (local sessions only: this is the local step)
    if (a->wide_arg && s->st.phase == SESSION_MATCH) s->sim.world.rules.wide = a->wide_arg;   // --wide (local sessions only, as --turbo)
    if (a->items_arg && s->st.phase == SESSION_MATCH) s->sim.world.rules.items = a->items_arg;   // --items (local sessions only, as --turbo)
    bool tt_restored = false;
    if (a->tt && s->st.phase == SESSION_MATCH) {   // --timing-test: P1 is the player (or SM_TT_PAD), the D-pad's up and down are the mode's, P2 stands
        PadFrame live = a->tt_nev || a->shot_path ? tt_script_pad(a, a->tt_clock) : in[0];
        if (a->tt_nlive && timingtest_play_pos(a->tt) > 0) live = tt_pad_at(a->tt_live_ev, a->tt_nlive, timingtest_play_pos(a->tt));   // (the play mode: the player's presses, by the playback's own tick)
        if (a->tt_nev || a->shot_path) live.buttons |= 0;   // (a script or an offline run: never the demo fight's pads)
        a->tt_clock++;
        const bool *kb = SDL_GetKeyboardState(NULL);
        const bool up = !a->shot_path && !a->tt_nev && kb && kb[SDL_SCANCODE_UP], dn = !a->shot_path && !a->tt_nev && kb && kb[SDL_SCANCODE_DOWN];
        memset(in, 0, sizeof in);
        in[0] = timingtest_step(a->tt, s, live, up, dn);
        tt_restored = timingtest_restored(a->tt);
        a->insp.speed_percent = (s32)lroundf(timingtest_speed(a->tt) * 100.0F);
    }
    if (a->rf && s->st.phase == SESSION_MATCH) {   // --rhythm-fight: both ports are the conductor's; the click on the beat's tick
        PadFrame out[2];
        rhythmfight_step(a->rf, s, out);
        in[0] = out[0], in[1] = out[1];
        if (rhythmfight_running(a->rf) && !a->rf_logged && !a->rfp) {
            a->rf_logged = true;
            SDL_Log("rhythm-fight: %g BPM, every exchange's contact on a beat; session tick %llu is match tick %llu (the beat grid counts match ticks; --shot-at counts session ticks)",
                    (double)a->rfc.bpm, (unsigned long long)s->st.tick, (unsigned long long)s->sim.world.tick);
        }
        bool accent = false;
        rfaudio_tick(&a->rfa, a->audio, a->rf, (u32)s->sim.world.tick);   // (the tick's first mixer frame; the sound leads measured so far go to the conductor)
        const u64 shift = (u64)rf_shift(a);   // (the click on the note: the planned target + the shift)
        if (a->audio && (a->rfp ? a->rfp_click : !a->bc_no_click) && s->sim.world.tick > s->sim.world.go_tick + shift && rhythmfight_beat(a->rf, s->sim.world.tick - shift, &accent))
            app_audio_click(a->audio, accent);
        if (a->rf_chart && !a->rf_chart_armed && rhythmfight_running(a->rf)) rf_chart_arm(a, s->sim.world.tick);
    }
    if (a->local) {   // the Rhythm Game's match: the song, the players' pads judged and kept out of the sim (rhgmode.h)
        if (s->st.phase == SESSION_CSS && a->rhg.match) rhgm_drop_match(&a->rhg, a->audio);
        rhgm_watch(&a->rhg, a->audio, s, rhg_active(a, s));   // (the song select's preview: off once the select is left any way)
        if (rhgm_match_tick(&a->rhg, a->audio, s, in, rhg_active(a, s))) {   // (its 3-2-1 after a pause: the match waits, as a room's after a gap)
            a->prev = s->sim;
            asset_cache_tick(&a->cache);
            return;
        }
    }
    ring_push(a);
    a->prev = s->sim;
    u64 t_step = SDL_GetTicksNS();
    const u64 tick_before = s->st.tick;
    const u32 phase_before = s->st.phase, match_before = s->st.match_count;
    fsession_step(s, in);
    if (a->vs_on && a->vs_pending && s->st.phase == SESSION_MATCH) vs_pending_ready(a);   // (a saved ending: its match is up, the snapshot goes in)
    else if (a->vs_on) vs_record(a, s, in, tick_before), vs_ff_check(a, s), vs_gallery_inject(a, s);
    gpuprof_cpu_add(GPC_TICK, SDL_GetTicksNS() - t_step);
    if (a->tt && s->st.phase == SESSION_MATCH) {
        timingtest_after(a->tt, s);
        if (a->audio) app_audio_tt_sync(a->audio, timingtest_media_s(a->tt, s), timingtest_speed(a->tt), timingtest_music_restart(a->tt));
    }
    (void)tt_restored;
    if (a->rec.on) pt_record_tick(&a->rec, s->st.tick, fsession_checksum(s), in, SESSION_MAX_PLAYERS);
    if (!a->look_match && !a->vs_on && !a->tt) notes_local_step(a, s, phase_before, match_before, in);   // (every match recorded: notes.h)
    game_camera_tick(a, s);
    asset_cache_tick(&a->cache);
    a->ticks_this_sec++;
}

// --- netplay -----------------------------------------------------------------------------------

static void net_tick(App *a)
{
    FSession *s = netplay_fsession(a->np);
    PadFrame pads[LOCAL_PLAYERS], pad;
    memset(pads, 0, sizeof pads);
    u8 games[LOCAL_PLAYERS];   // this machine plays its one stream: every local binding feeds it
    for (s32 i = 0; i < LOCAL_PLAYERS; i++) games[i] = (u8)(s ? fsession_player_game(s, a->np->me) : 0);
    input_poll(&a->settings, games, pads);
    if (s) {   // the grid gate on this machine's own stream only: the room's rule is each machine's own (gameprep.h)
        s32 ports[LOCAL_PLAYERS];
        for (s32 i = 0; i < LOCAL_PLAYERS; i++) ports[i] = a->np->me;
        gameprep_filter(s, pads, ports, LOCAL_PLAYERS);
    }
    // the shell's claim: neutral while it's open (the room plays on), its summon combo kept out
    if (shellin_filter(&a->shellin, a->shell.open, pads, LOCAL_PLAYERS)) shell_open(&a->shell, SHELL_HOME);
    pad = pads[0];
    if (a->bot_ready && a->bot.stream != a->np->me) a->bot_ready = false;   // a spectator seated: its bot plays its lane
    if (s && a->bot_on) {
        if (!a->bot_ready) {
            s32 rounds = a->bot.rounds;
            u64 mt = a->bot.match_ticks, hover = a->bot.hover_until, rest = a->bot.stage_rest;
            bot_init(&a->bot, a->np->me);
            a->bot.rounds = rounds;
            a->bot.match_ticks = mt;
            a->bot.hover_until = hover;
            a->bot.stage_rest = rest;
            // --game / --fighter pick the bot's game and fighter as they do the quick match's
            if (a->quick_game >= 0) a->bot.game = a->quick_game;
            a->bot.fighter = a->quick_fighter;
            a->bot.costume = a->quick_costume;
            a->bot_ready = true;
        }
        pad = bot_pad(&a->bot, s);
    }
    pause_click_apply(a, NULL, 0, &pad);   // (a click on the pause menu's RESUME or QUIT: this machine's START or Z)
    {   // a gap's pause screen (netplay_gap): the host holds Y for a second to drop the players it waits for
        NetplayGap g;
        const bool hold = netplay_gap(a->np, &g) && g.can_drop && !a->shell.open && (pads[0].buttons & PAD_Y);
        a->net_drop_hold = hold ? a->net_drop_hold + 1.0F / 60.0F : 0.0F;
        if (hold && a->net_drop_hold >= 1.0F) {
            SDL_Log("netplay: the host drops the players the gap waits for (%02x)", (unsigned)g.who);
            (void)netplay_drop(a->np, g.who);
            a->net_drop_hold = 0.0F;
        }
    }
    memset(a->last_in, 0, sizeof a->last_in);
    if (a->np->me >= 0 && a->np->me < SESSION_MAX_PLAYERS) a->last_in[a->np->me] = pad;
    if (s) a->prev = s->sim;
    // The match's models are this side of the LOADING barrier; netplay adds the assets and the room.
    netplay_set_ready(a->np, match_ready(a, s, false));
    netplay_set_event_cant(a->np, challenger_cant());
    netplay_set_load_cant(a->np, load_cant(a, s));
    SessionStep r = netplay_frame(a->np, &pad, true, SDL_GetTicksNS() / 1000000ull);
    if (r == SESSION_ADVANCED) {
        a->ticks_this_sec++;
        game_camera_tick(a, netplay_fsession(a->np));
    }
}

// The rhythm studio's fight preview: once its conductor has started, the match steps only to the song's clock (rfp_pump), never by the wall.
static bool rfp_held(const App *a) { return a->rfp && a->rf && a->local && rhythmfight_running(a->rf); }

static void ladder_frame(App *a);

static void tick(App *a)
{
    u64 t0 = SDL_GetTicksNS();
    if (a->np) net_tick(a);
    else if (a->local && !rfp_held(a)) local_tick(a);
    ladder_frame(a);
    u64 ns = SDL_GetTicksNS() - t0;
    FSession *fs = app_session(a);
    stutter_phase(ST_TICK, ns);
    stutter_ticks(1, ns, fs ? fs->st.tick : 0);
}

// --- sessions: the shell starts and stops them (FRONTEND §3.10) --------------------------------

// A local session: the room is this machine (stream 0 answers the barrier). --quick puts two players
// straight into LOADING (or the stage select, --stage-select).
// A stage name as --stage NAME compares it: lower case, letters and digits only.
static void stage_key(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (; *in && k + 1 < n; in++) {
        char ch = *in;
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) out[k++] = ch;
    }
    out[k] = 0;
}

// The local part of each port's default controls profile (button actions, deadzone: ctlmap.h) into the input layer, before the
// wire (FRONTEND §3.2). At start-up and whenever the controls screen changed a profile or a port's default.
// The layout stream p plays with (its GAMEPLAY options are what the stream stamps): its devices' names' layouts (input.h
// input_player_layout: the pad's, else the keyboard half's), the defaults with no name. Streams past the local ones: the defaults.
static bool port_profile(const App *a, s32 p, CtlProfile *prof)
{
    char name[CTLN_LEN];
    if (p < LOCAL_PLAYERS) return input_player_layout(&a->settings, p, prof, name), true;
    ctlp_init(prof, "");
    return true;
}

// A device's layout (input.h InputLayoutFn): the name on its position (LocalSettings.names) and that name's layout for its type.
static bool device_layout(void *user, CtlPos pos, CtlProfile *out, char name[CTLN_LEN])
{
    const App *a = user;
    const char *n = ctlpos_name(&a->settings.names, pos);
    snprintf(name, CTLN_LEN, "%s", n);
    if (!n[0]) return false;
    char dir[1024], err[300], pk[CTLPOS_KEY_LEN];
    settings_dir(dir, sizeof dir);
    if (ctln_load(dir, n, ctlpos_type(pos), out, err, sizeof err) != 0) {
        SDL_Log("controls: %s's name %s: %s (its defaults)", ctlpos_key(pos, pk, sizeof pk), n, err);
        return !ctln_exists(dir, n) ? false : true;   // (a malformed layout: the name stays, with the defaults)
    }
    return true;
}

static void controls_load_local(void) { input_layouts_reload(); }

// The one-time move of the controls profiles into controller names (settings before version 8; ctlname.h ctln_migrate_profiles):
// each profile a name, the ports' defaults onto the positions those ports read, the keyboard's keys and walk lean into the
// keyboard layouts. The old files stay where they are.
static void names_migrate(App *a)
{
    LocalSettings *ls = &a->settings;
    char dir[1024], err[300];
    settings_dir(dir, sizeof dir);
    s16 keys[2][CTLP_KEYS];
    for (s32 h = 0; h < 2; h++)
        for (s32 k = 0; k < CTLP_KEYS; k++) keys[h][k] = (s16)(ls->keys[h][k] != settings_default_keys(h)[k] ? ls->keys[h][k] : 0);
    const s32 made = ctln_migrate_profiles(dir, keys, ls->walk_percent, &ls->names, err, sizeof err);
    if (made < 0) SDL_Log("controls: the profiles not moved to names: %s", err);
    else if (made) SDL_Log("controls: %d controls profile(s) moved to controller names", (int)made);
    ls->names_migrate = false;
    settings_save(ls);
}

// The one-time move of the old device screen's pad remaps and deadzones (LocalSettings.pad_map / pad_deadzone, settings before
// version 6) into the profile of the player each pad slot is bound to: that port's default profile, else a "P<n>" profile made
// its default. The pad slots' remaps are then cleared (the profiles apply them now).
static void controls_migrate(App *a)
{
    LocalSettings *ls = &a->settings;
    char dir[1024], err[300];
    settings_dir(dir, sizeof dir);
    // the settings' old BRAWL SHIELD (every pad on the click alone, brawl_partial_shield=0; 2026-12-17) into the Brawl tab of P1's
    // default profile and of every port that has one (a port without a default plays the defaults: the partial press)
    for (s32 p = 0; p < LOCAL_PLAYERS && ls->brawl_click_migrate; p++) {
        char name[CTLP_NAME_MAX];
        if (p > 0 && !ctlp_port_default(dir, p, name, sizeof name)) continue;
        if (ctlp_port_adopt(dir, p, CTLP_TAB_GAME(MGAME_BRAWL), CTL_F_BRAWL_SHIELD, CTL_BRAWL_SHIELD_CLICK, err, sizeof err) < 0)
            SDL_Log("controls: the old BRAWL SHIELD setting not moved to P%d's profile: %s", (int)p + 1, err);
    }
    ls->brawl_click_migrate = false;
    for (s32 slot = 0; slot < PAD_SLOTS; slot++) {
        bool any = ls->pad_deadzone[slot] > 0;
        for (s32 b = 0; b < PAD_MAP_BUTTONS; b++) any |= ls->pad_map[slot][b] != b;
        if (!any) continue;
        s32 port = -1;
        for (s32 p = 0; p < LOCAL_PLAYERS; p++)
            if (ls->player[p].pad == slot) port = p;
        if (port < 0) {
            SDL_Log("controls: pad slot %d's remap is bound to no player: not moved to a profile", (int)slot + 1);
            continue;
        }
        CtlProfile prof;
        char name[CTLP_NAME_MAX];
        if (!ctlp_port_default(dir, port, name, sizeof name) || ctlp_load(dir, name, &prof, err, sizeof err) != 0) {
            snprintf(name, sizeof name, "P%d", (int)port + 1);
            if (ctlp_load(dir, name, &prof, err, sizeof err) != 0) ctlp_init(&prof, name);
        }
        s32 skipped = 0, set = ctlmap_from_padmap(ls->pad_map[slot], ls->pad_deadzone[slot], &prof, &skipped);
        if (ctlp_save(dir, &prof, err, sizeof err) != 0 || ctlp_set_port_default(dir, port, prof.name, err, sizeof err) != 0) {
            SDL_Log("controls: pad slot %d's remap not moved: %s", (int)slot + 1, err);
            continue;
        }
        SDL_Log("controls: pad slot %d's remap moved to P%d's profile '%s' (%d fields%s)", (int)slot + 1, (int)port + 1, prof.name, (int)set,
                skipped ? "; START remaps have no field and were dropped" : "");
    }
    for (s32 slot = 0; slot < PAD_SLOTS; slot++) {
        for (s32 b = 0; b < PAD_MAP_BUTTONS; b++) ls->pad_map[slot][b] = b;
        ls->pad_deadzone[slot] = 0;
    }
    ls->ctl_migrate = false;
    settings_save(ls);
}

// The room's input rules the rules page starts from (ctlroom.h), once: a new room's (SM_INRULE_NEW_ROOM), the saved setting
// (LocalSettings.room_rule) over them, --room-input-rule over that. The page's own after that (a local session's, the room this
// machine hosts), saved as it changes.
static bool rule_seed(App *a, char *err, size_t errlen)
{
    if (a->rule_seeded) return true;
    SmInputRule r0;
    sm_inrule_init(&r0, SM_INRULE_NEW_ROOM);
    if (a->settings.room_rule[0]) {
        char perr[300];
        SmInputRule saved = r0;
        if (sm_inrule_parse(&saved, a->settings.room_rule, perr, sizeof perr) == 0) r0 = saved;
        else SDL_Log("settings: room_input_rule %s ignored: %s", a->settings.room_rule, perr);
    }
    for (s32 k = 0; k < a->ninrule_args; k++) {
        char perr[300];
        if (sm_inrule_parse(&r0, a->inrule_args[k], perr, sizeof perr) != 0) {
            snprintf(err, errlen, "--room-input-rule %s: %s", a->inrule_args[k], perr);
            return false;
        }
    }
    ctlroom_set_rule(&r0);
    a->rule_seeded = true;
    return true;
}

// The players' sim-side input options (sm_inopts.h, research/ui/controls_plan.md §2, §3): each port's default controls profile on
// this machine (ctlprofile.h, under the settings folder; none: every game's defaults), resolved per game, then --input-opts
// P<n>[.GAME]:LIST over it (no GAME: every game); the profile is the select screen's pick when there is one (port_profile); and the
// room's rules as the rules page has them (rule_seed).
static bool input_opts_resolve(const App *a, SmInputOpts out[SESSION_MAX_PLAYERS][MGAME_COUNT], SmInputRule *rule, char *err, size_t errlen)
{
    char dir[1024];
    settings_dir(dir, sizeof dir);
    (void)dir;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        CtlProfile prof;
        port_profile(a, p, &prof);
        ctlp_resolve_all(&prof, out[p]);
    }
    for (s32 k = 0; k < a->ninopts_args; k++) {
        const char *v = a->inopts_args[k];
        const char *colon = strchr(v, ':');
        if ((v[0] != 'P' && v[0] != 'p') || v[1] < '1' || v[1] > '0' + SESSION_MAX_PLAYERS || !colon || (colon != v + 2 && v[2] != '.')) {
            snprintf(err, errlen, "--input-opts %s: expected P<n>[.GAME]:NAME=VALUE,... (GAME ssb64, melee, brawl, sm4sh, ultimate)", v);
            return false;
        }
        s32 p = v[1] - '1', game = -1;
        if (v[2] == '.') {
            s32 t = ctlp_tab_find(v + 3, (size_t)(colon - v - 3));
            if (t <= CTLP_TAB_ALL) {
                snprintf(err, errlen, "--input-opts %s: '%.*s' is not a game", v, (int)(colon - v - 3), v + 3);
                return false;
            }
            game = t - 1;
        }
        for (s32 g = 0; g < MGAME_COUNT; g++) {
            if (game >= 0 && g != game) continue;
            char perr[300];
            if (sm_inopts_parse(&out[p][g], colon + 1, perr, sizeof perr) != 0) {
                snprintf(err, errlen, "--input-opts %s: %s", v, perr);
                return false;
            }
        }
    }
    if (!rule_seed((App *)a, err, errlen)) return false;
    *rule = *ctlroom_rule();
    return true;
}

static void hex_put(char *out, const void *src, size_t n)
{
    static const char kHex[] = "0123456789abcdef";
    const u8 *b = src;
    for (size_t i = 0; i < n; i++) out[2 * i] = kHex[b[i] >> 4], out[2 * i + 1] = kHex[b[i] & 15];
    out[2 * n] = 0;
}

static bool hex_get(const char *in, void *dst, size_t n)
{
    u8 *b = dst;
    if (strlen(in) != 2 * n) return false;
    for (size_t i = 0; i < 2 * n; i++) {
        char c = in[i];
        s32 v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        if (v < 0) return false;
        b[i / 2] = (u8)(i & 1 ? (b[i / 2] | v) : v << 4);
    }
    return true;
}

// A local session's input options, before it runs (FsState.inopts / .inrule): a replay's recorded bytes, else the profiles and
// the command line's (input_opts_resolve).
static bool input_opts_stage_local(App *a, char *err, size_t errlen)
{
    FSession *s = a->local;
    if (a->replay.on && !a->replay_match) {
        if (a->replay_inopts[0] && !hex_get(a->replay_inopts, s->st.inopts, sizeof s->st.inopts)) SDL_Log("playtest: the recording's inopts line is damaged");
        if (a->replay_inrule[0] && !hex_get(a->replay_inrule, &s->st.inrule, sizeof s->st.inrule)) SDL_Log("playtest: the recording's inrule line is damaged");
        return true;
    }
    SmInputOpts o[SESSION_MAX_PLAYERS][MGAME_COUNT];
    SmInputRule r;
    if (!input_opts_resolve(a, o, &r, err, errlen)) return false;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
        for (s32 g = 0; g < MGAME_COUNT; g++) fsession_stage_input_opts(s, p, g, &o[p][g]);
    fsession_set_inrule(s, &r);
    // later changes (a pick on the select screen, a profile edited, the rules page) reach the session as frames (local_step)
    memcpy(a->opt_want, o, sizeof a->opt_want);
    a->inrule_want = r;
    memset(a->opt_stamp, 0, sizeof a->opt_stamp);
    a->opts_on = true;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        char t[200];
        for (s32 g = 0; g < MGAME_COUNT; g++)
            if (!sm_inopts_is_default(&s->st.inopts[p][g])) SDL_Log("controls: P%d %s: %s", (int)p + 1, ctlp_tab_name(CTLP_TAB_GAME(g)), sm_inopts_format(&s->st.inopts[p][g], t, sizeof t));
    }
    char t[300];
    if (sm_inrule_format(&s->st.inrule, SM_INRULE_NEW_ROOM, t, sizeof t)[0]) SDL_Log("controls: room input rules: %s", t);
    return true;
}

// The select screen's controls (ctlroom.h), once a frame before the shell draws: what the pages show of the session, and what
// they changed. A pick or an edited profile re-reads the ports' profiles (the local remaps) and re-resolves the sim options: a
// local session's own streams stamp them (local_step), a room's driver its player's (netplay_set_input_opts); the rules page's
// rules likewise (the host's frames). The controls screen shows the session's rules as "set by room".
static void controls_sync(App *a)
{
    const FSession *s = a->np ? netplay_fsession(a->np) : a->local;
    CtlRoomSession rs = { a->local || a->np, a->np != NULL, a->np ? a->np->me : 0, 0, true, s ? &s->st.inrule : NULL };
    if (a->np) rs.can_rule = a->np->host && !netplay_watching(a->np);
    if (a->replay.on) rs.can_rule = false;   // (a replay's rules are the recording's)
    for (s32 p = 0; s && p < SESSION_MAX_PLAYERS; p++)
        if (s->st.menus.active[p] && !css_is_cpu(&s->st.menus, p)) rs.joined |= (u8)(1u << p);
    ctlroom_set_session(&rs);
    ctlscreen_set_room_rule(s ? &s->st.inrule : NULL);
    const bool edited = ctlscreen_take_changed();
    if (edited) controls_load_local();   // (a name assigned, a layout saved: the devices read theirs again)
    if (input_take_layouts_changed() || edited) {
        SmInputOpts o[SESSION_MAX_PLAYERS][MGAME_COUNT];
        SmInputRule r;
        char err[300];
        if (input_opts_resolve(a, o, &r, err, sizeof err)) {
            if (a->local && a->opts_on) memcpy(a->opt_want, o, sizeof a->opt_want);
            if (a->np) netplay_set_input_opts(a->np, o[0]);
        }
    }
    if (ctlroom_take_rule_changed() && rs.can_rule) {
        const SmInputRule *r = ctlroom_rule();
        char txt[sizeof a->settings.room_rule];   // (the setting: what the page asks for, kept for the next run)
        sm_inrule_format(r, SM_INRULE_CHOOSE, txt, sizeof txt);
        if (strcmp(txt, a->settings.room_rule)) {
            snprintf(a->settings.room_rule, sizeof a->settings.room_rule, "%s", txt);
            a->shell.settings.dirty = true;
        }
        if (a->local && a->opts_on) a->inrule_want = *r;
        if (a->np) netplay_set_input_rule(a->np, r);
    }
}

static void render(App *a, f32 alpha, const char *capture_path);
#define PLAY_HOLD_MS 500   // PLAY LOCAL waits at most this long for the next room's background to be made (shell_prewarm)
static bool shell_prewarm(App *a);
static bool shell_act(App *a, ShellAction act);
static void net_room_ended(App *a);

// --shell-nav "STEP;STEP;..." (or $SM_SHELL_NAV) in a screenshot run: the shell driven a step a frame (shell.h shell_drive),
// "shot:PATH" a picture between steps, "ticks:N" the local session stepped N ticks, "wait:MS" a room run for MS milliseconds
// (netplay pumped a frame at a time: a connection made from the online pages gets on, fails or plays). What a step asks
// for (a connection, a kick) is done after it, as the frame loop does. Returns the steps that did nothing (no such stop drawn).
static void tv_sync(App *a, const FSession *s);
static void shell_menu_music(App *a);

// --shell-nav's "audio:MS": that long of the app's sound rendered offline into --audio-wav's buffer, a frame's worth at a time as the
// frame loop hears it (the shell's menu music, or the session's). Written out when the script ends.
static void shell_nav_audio(App *a, s32 ms)
{
    if (!a->audio || !a->audio_wav) return;
    const u32 nf = AU_RATE / 60;
    for (s32 k = 0; k < ms * 60 / 1000; k++) {
        if (a->wav_frames + nf > a->wav_cap) {
            const u32 cap = a->wav_cap * 2 + nf * 600u;
            f32 *grown = realloc(a->wav, (size_t)cap * 2 * sizeof(f32));
            if (!grown) return;
            a->wav = grown, a->wav_cap = cap;
        }
        FSession *fs = app_session(a);
        shell_menu_music(a);
        game_pitch_sync(a, fs);
        app_audio_frame(a->audio, fs, fs ? fs->st.tick : 0, audio_settings(a), &a->view);
        app_audio_render(a->audio, a->wav + 2 * a->wav_frames, nf);
        a->wav_frames += nf;
    }
}

// --shell-nav's "resize:WxH" (points, as --window): the window resized mid-run, as a player dragging its corner would. A headless
// run's drawable is its offscreen target, so that is made again at the new size (points times the display's density, as at start);
// the hidden window is resized too (nothing shows). Every frame after it reads the new size from gfx_frame_begin, as a live
// window's frames do after a resize: what this checks is that nothing drawn keeps the old one.
static void app_resize_window(App *a, const char *arg)
{
    int ww = 0, wh = 0;
    if (sscanf(arg, "%dx%d", &ww, &wh) != 2 || ww < 64 || wh < 64 || ww > 8192 || wh > 8192) {
        SDL_Log("shell-nav: resize:%s isn't WxH (64..8192)", arg);
        return;
    }
    a->win_w = ww, a->win_h = wh;
    if (a->win) SDL_SetWindowSize(a->win, ww, wh);
    if (a->headless) {
        f32 dens = a->win ? SDL_GetWindowPixelDensity(a->win) : 0.0F;   // (the start's: its drawable over its points)
        if (dens <= 0.0F) dens = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
        if (dens <= 0.0F) dens = 1.0F;
        const u32 pw = (u32)(ww * dens + 0.5F), ph = (u32)(wh * dens + 0.5F);
        if (!gfx_set_offscreen(a->gfx, pw, ph)) SDL_Log("shell-nav: resize: offscreen %ux%u failed", pw, ph);
        else SDL_Log("shell-nav: resized to %dx%d (offscreen %ux%u)", ww, wh, pw, ph);
    }
}

// $SM_LAUNCH_PROBE=menu | css (development; tools/dev/launchtime.py, research/perf/launch.md): the launch's phases as load trace
// marks, then the app quits. "menu ready": the first frame with the shell drawn and its music started. css: PLAY LOCAL asked for on
// that frame (a player pressing A as soon as they can), "select screen" when it opens, "select screen flowed in" when its flow-in is
// over (cssview_progress 1), "select screen drawn" on the first frame after it with every portrait and the live panel in (what
// --wait-portraits waits for) and no shader program left to build.
static bool launch_probe(App *a)
{
    static int mode = -1, step;
    static u32 css_frames;
    if (mode < 0) {
        const char *e = SDL_getenv("SM_LAUNCH_PROBE");
        mode = !e || !e[0] ? 0 : !strcmp(e, "css") ? 2 : 1;
    }
    if (!mode) return false;
    const FSession *s = app_session(a);
    if (step == 0 && a->shell.open && !s && (app_audio_menu_music_started() || !a->games)) {   // (no game: the shell has no music)
        loadtrace_mark("menu ready");
        step = 1;
        if (mode == 1) return loadtrace_summary("launch probe"), true;
        a->shell_action = SHELL_ACT_PLAY_LOCAL;
    }
    if (step == 1 && s && s->st.phase == SESSION_CSS) loadtrace_mark("select screen"), step = 2;
    if (step == 2 && cssview_progress() >= 1.0F) loadtrace_mark("select screen flowed in"), step = 3;   // (its flow-in: the design's length, not a load)
    if (step == 3 && ++css_frames > 1 && !mesh_programs_pending() && models_portraits_pending(a->models) == 0 && bakedart_pending() == 0 &&
        !models_css_sequence_pending(a->models)) {
        loadtrace_mark("select screen drawn");
        loadtrace_summary("launch probe");
        return true;
    }
    if (loadtrace_ms() > 60000.0) return SDL_Log("launch probe: timed out at step %d", step), true;
    return false;
}

static s32 shell_nav_run(App *a)
{
    const char *nav = a->shell_nav ? a->shell_nav : SDL_getenv("SM_SHELL_NAV");
    s32 nav_bad = 0;
    for (const char *p = nav; p && *p;) {
        const char *e = strchr(p, ';');
        char stp[256];
        snprintf(stp, sizeof stp, "%.*s", (int)(e ? e - p : (ptrdiff_t)strlen(p)), p);
        if (!strncmp(stp, "shot:", 5)) render(a, 1.0F, stp + 5);
        else if (!strncmp(stp, "audio:", 6)) shell_nav_audio(a, atoi(stp + 6));
        else if (!strncmp(stp, "resize:", 7)) app_resize_window(a, stp + 7);
        else if (!strncmp(stp, "sfxloop:", 8)) a->sfx_loop_force = !strcmp(stp + 8, "on") ? 1 : !strcmp(stp + 8, "off") ? 2 : 0;   // (the import loop on or off: no game need import)
        else if (!strcmp(stp, "live")) cssview_set_instant(false), a->shot_live = true;   // live: the select screen's transitions animate as in the app, not skipped for a screenshot (the next frames show them)
        else if (!strcmp(stp, "playlocal")) {   // playlocal: PLAY LOCAL's action at once, no frame drawn after it (a "seq:" next sees the select screen's very first frames)
            shell_act(a, SHELL_ACT_PLAY_LOCAL);
            p = e ? e + 1 : NULL;
            continue;
        }
        else if (!strncmp(stp, "seq:", 4)) {   // seq:N:PREFIX: N frames at the live loop's pace (16 ms apart), each one saved as PREFIX_0000.png ... (the transitions, a frame at a time;
                                                // $SM_SHOT_SEQ_EVERY=K: only every Kth saved, the others drawn alone: a slower animation's few seconds)
            const char *pre = strchr(stp + 4, ':');
            char path[300];
            const s32 every = SDL_getenv("SM_SHOT_SEQ_EVERY") && atoi(SDL_getenv("SM_SHOT_SEQ_EVERY")) > 1 ? atoi(SDL_getenv("SM_SHOT_SEQ_EVERY")) : 1;
            // ($SM_SHOT_SEQ_PACED=1: the session's ticks follow the wall clock, 60 a second (at most 8 a frame), as the live loop's do, so the
            // transitions timed by the clock and the phases timed by ticks keep the live app's proportions however slow a captured frame is)
            const bool paced = SDL_getenv("SM_SHOT_SEQ_PACED") && atoi(SDL_getenv("SM_SHOT_SEQ_PACED"));
            const u64 paced_ns = SDL_GetTicksNS();
            u64 paced_done = 0;
            for (s32 k = 0, n = atoi(stp + 4); pre && k < n; k++) {
                s32 nt = 1;
                if (paced) {
                    const u64 due = (SDL_GetTicksNS() - paced_ns) * 60ull / 1000000000ull;
                    nt = due > paced_done ? (s32)(due - paced_done) : 0;
                    if (nt > 8) nt = 8;
                    paced_done = due > paced_done + 8u ? due : paced_done + (u64)nt;
                }
                for (s32 j = 0; j < nt; j++) {
                    if (a->np) net_tick(a);
                    if (a->local) local_tick(a);   // (a tick a frame, as the live loop steps the session)
                }
                tv_sync(a, app_session(a));
                shell_nav_audio(a, 17);   // (with --audio-wav: a frame's sound, as the live loop's; it also runs the TV channel)
                snprintf(path, sizeof path, "%s_%04d.png", pre + 1, (int)k);
                SDL_Delay(16);
                render(a, 1.0F, k % every ? NULL : path);
                ShellAction act = a->shell_action;
                a->shell_action = SHELL_ACT_NONE;
                if (act != SHELL_ACT_NONE && act != SHELL_ACT_QUIT) shell_act(a, act);
            }
        }
        else if (!strncmp(stp, "credit:show:", 12)) {   // credit:show:SLOT:FILE / credit:hide:SLOT: the hooks a CSS cursor or the match calls (credits.h)
            char slot[48];
            const char *sl = stp + 12, *colon = strchr(sl, ':');
            snprintf(slot, sizeof slot, "%.*s", (int)(colon ? colon - sl : (ptrdiff_t)strlen(sl)), sl);
            credit_image_show(slot, colon ? colon + 1 : "");
        } else if (!strncmp(stp, "credit:hide:", 12)) credit_image_hide(stp + 12);
        else if (!strncmp(stp, "ticks:", 6) && a->local) {   // ticks:N: the local session steps N ticks (a change made on a page reaches it)
            for (s32 k = atoi(stp + 6); k > 0; k--) local_tick(a);
        } else if (!strncmp(stp, "wait:", 5)) {   // wait:MS: the room runs (lobby, handshake, the select screen) for that long
            for (const u64 t0 = SDL_GetTicksNS(); SDL_GetTicksNS() - t0 < (u64)atoi(stp + 5) * 1000000ull;) {
                if (a->np) net_tick(a);
                net_room_ended(a);
                if (a->connecting && a->np && a->np->phase == NP_PLAYING) a->connecting = false;   // (the shell stays: the pictures are of it)
                render(a, 1.0F, NULL);
                SDL_Delay(16);
            }
        } else if (stp[0] && !shell_drive(&a->shell, stp)) {
            SDL_Log("shell-nav: step '%s' did nothing (no such stop drawn)", stp), nav_bad++;
            if (getenv("SM_SHELL_NAV_STOPS"))   // (dev: the stops drawn last frame, the labels a step can name)
                for (s32 k = 0; k < a->shell.prev_nstops && k < SHELL_STOP_LABELS; k++) SDL_Log("shell-nav:   stop '%s'", a->shell.stop_label[k]);
        }
        render(a, 1.0F, NULL);   // (the step's frame, then one more: a stop the change adds or removes moves the next labels)
        {
            ShellAction act = a->shell_action;
            a->shell_action = SHELL_ACT_NONE;
            if (act != SHELL_ACT_NONE && act != SHELL_ACT_QUIT) shell_act(a, act);
        }
        render(a, 1.0F, NULL);
        controls_sync(a);
        p = e ? e + 1 : NULL;
    }
    if (a->wav && a->wav_frames && a->audio_wav && au_wav_write_f32(a->audio_wav, a->wav, a->wav_frames, 2, AU_RATE))   // ("audio:" steps)
        SDL_Log("audio: %s (%u frames)", a->audio_wav, a->wav_frames);
    return nav_bad;
}

// A --stage-cycle duration: N seconds (or Ns), Nb beats at --bpm, Nt ticks. 0: unreadable.
static u32 cycle_ticks(const App *a, const char *v)
{
    if (!v || !v[0]) return 0;
    char *end = NULL;
    const double n = strtod(v, &end);
    if (!end || end == v || n <= 0.0) return 0;
    double t = n * 60.0;
    if (*end == 'b') t = a->ttc.bpm > 0.0F ? n * 3600.0 / (double)a->ttc.bpm : 0.0;
    else if (*end == 't') t = n;
    else if (*end && *end != 's') return 0;
    return t >= 1.0 && t < 4.0e9 ? (u32)(t + 0.5) : 0;
}

// --stage-cycle (FRONTEND.md "Stage cycle"): the descriptor's cycle from the list, every stage named GAME:STAGE (a game as --game takes it, a stage
// as --stage does). A new match starts on the list's first; a match folder's replay (`replay`) keeps its own stage as the cycle's first
// and the list follows it (a first entry naming that stage is skipped).
static bool cycle_setup(App *a, const SessionContent *c, MatchDesc *d, bool replay, char *err, size_t errlen)
{
    MatchCycle cy;
    memset(&cy, 0, sizeof cy);
    if (replay) cy.stage[cy.n++] = d->stage;
    char tmp[400];
    snprintf(tmp, sizeof tmp, "%s", a->cycle_arg);
    for (char *save = NULL, *tok = strtok_r(tmp, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        char *colon = strchr(tok, ':');
        if (!colon) return snprintf(err, errlen, "--stage-cycle: '%s' isn't GAME:STAGE", tok), false;
        *colon = 0;
        const s32 g = gamedata_parse_game(tok);
        if (g < 0 || !(c->games & (1u << g))) return snprintf(err, errlen, "--stage-cycle: no open game '%s'", tok), false;
        const s32 si = find_stage(c, g, colon + 1);
        if (si < 0 || !c->stages[si].ok) return snprintf(err, errlen, "--stage-cycle: no playable %s stage '%s'", session_game_label(g), colon + 1), false;
        if (replay && cy.n == 1 && si == cy.stage[0]) continue;
        if (cy.n >= MATCH_CYCLE_MAX) return snprintf(err, errlen, "--stage-cycle: at most %d stages", MATCH_CYCLE_MAX), false;
        cy.stage[cy.n++] = (s16)si;
    }
    if (cy.n < 2) return snprintf(err, errlen, "--stage-cycle: name at least two stages"), false;
    if (a->split || d->split || d->vmask.on) return snprintf(err, errlen, "--stage-cycle: not with --split or --video"), false;
    cy.every = a->cycle_every_arg ? cycle_ticks(a, a->cycle_every_arg) : 8u * 60u;
    if (cy.every < 2) return snprintf(err, errlen, "--stage-cycle-every '%s': N seconds, Nb beats (with --bpm) or Nt ticks", a->cycle_every_arg), false;
    cy.defer = a->cycle_defer_arg ? cycle_ticks(a, a->cycle_defer_arg) : 3u * 60u;
    if (cy.defer >= cy.every) cy.defer = cy.every - 1;
    d->cycle = cy;
    if (!replay) d->stage = cy.stage[0], d->stage_game = (u8)c->stages[cy.stage[0]].game;
    SDL_Log("stage cycle: %d stages, a swap every %u ticks (each waiting up to %u for a safe moment)", (int)cy.n, (unsigned)cy.every, (unsigned)cy.defer);
    return true;
}

// --record in local play (playtest.h): this session from its first tick, with what rebuilds it (the seed and the quick
// match's setup as the command line gave it). A replay (--replay) checks the same tick-0 checksum.
static void playtest_session_started(App *a)
{
    FSession *s = a->local;
    if (a->replay.on && a->replay_match) {   // a match folder's: its match loads, then its snapshot goes in (local_replay_tick)
        char cerr[200];
        if (a->cycle_arg && s->content && !cycle_setup(a, s->content, &a->replay_desc, true, cerr, sizeof cerr)) SDL_Log("%s", cerr);
        fsession_start_loading(s, &a->replay_desc);
        a->replay_match_pending = true;
        return;
    }
    if (a->replay.on) {
        u64 t0 = fsession_checksum(s);
        if (t0 != a->replay.h.tick0_checksum) {
            SDL_Log("playtest: REPLAY tick 0 differs from the recording's (%016llx, recorded %016llx): the content (library, mods), "
                    "the build or the setup differs; it will diverge", (unsigned long long)t0, (unsigned long long)a->replay.h.tick0_checksum);
            if (a->replay_no_cpus_key)
                SDL_Log("playtest: this recording predates the cpus= key (2026-12-22) and doesn't say which players were CPUs: "
                        "if it was made with --cpus, replay it with the same --cpus and --cpu-level");
        }
        return;
    }
    for (s32 i = 0; i < SESSION_MAX_PLAYERS; i++) {   // --bots: the app's bot plays those lanes, fighting (bot.h)
        if (!(a->bot_lanes >> i & 1u)) continue;
        Bot *b = &a->lbot[i];
        bot_init(b, i);
        b->fighter = i < a->nplayers ? a->pl_fighter[i] : i == 1 && a->quick_fighter2 ? a->quick_fighter2 : a->quick_fighter;
        b->game = i < a->nplayers ? a->pl_game[i] : a->quick_game;
        b->rounds = 0;           // every match the session plays
        b->match_ticks = 0;      // never pauses
        b->fight = b->specials = true;
        if (a->bot_room && i == 0) {   // --bot-room: the room's first player adds a CPU on P2 (the session's own), then locks and starts
            b->cpus = 0x02;
            b->cpu_fighter = a->quick_fighter2 ? a->quick_fighter2 : a->quick_fighter;
            if (a->stocks_arg > 0) s->st.menus.stocks = (u8)(a->stocks_arg > 99 ? 99 : a->stocks_arg);
        }
    }
    if (!a->record_path || a->rec.on || a->rec.stopped) return;
    char desc[2400 + sizeof a->replay_inopts + sizeof a->replay_inrule + 32];
    char hx_opts[sizeof a->replay_inopts], hx_rule[sizeof a->replay_inrule];
    hex_put(hx_opts, s->st.inopts, sizeof s->st.inopts);
    hex_put(hx_rule, &s->st.inrule, sizeof s->st.inrule);
    // the --cpus players (1-based lanes) and their level: a CPU's pad is made inside the tick (cpu.h), so the recorded frames
    // don't hold it; a replay must set the same slots up as CPUs (2026-12-22: without these keys every CPU recording diverged at tick 1)
    char cpus[SESSION_MAX_PLAYERS + 1];
    s32 ncpus = 0;
    for (s32 i = 0; i < SESSION_MAX_PLAYERS; i++)
        if (a->cpu_lanes >> i & 1u) cpus[ncpus++] = (char)('1' + i);
    cpus[ncpus] = 0;
    snprintf(desc, sizeof desc,
             PT_DESC_MAGIC "quick=%d\ngame=%d\ngame2=%d\nfighter=%s\nfighter2=%s\ncostume=%d\ncostume2=%d\nstage=%d\nstage_game=%d\n"
             "stage_name=%s\nstage_select=%d\nplayers=%s\nsplit=%s\nsplit_rules=%s\nbeat=%s\nvideo=%s\nvideo_hold=%d\nstocks=%d\n"
             "inopts=%s\ninrule=%s\ncycle=%s\ncycle_every=%s\ncycle_defer=%s\ncpus=%s\ncpu_level=%d\n",
             a->quick ? 1 : 0, (int)a->quick_game, (int)a->quick_game2, a->quick_fighter ? a->quick_fighter : "",
             a->quick_fighter2 ? a->quick_fighter2 : "", (int)a->quick_costume, (int)a->quick_costume2, (int)a->quick_stage,
             (int)a->quick_stage_game, a->quick_stage_name ? a->quick_stage_name : "", a->stage_select ? 1 : 0,
             a->players_arg ? a->players_arg : "", a->split_arg ? a->split_arg : "", a->split_rules_arg ? a->split_rules_arg : "",
             a->beat_arg ? a->beat_arg : "", a->vmask_path ? a->vmask_path : "", (int)a->vmask_hold, (int)a->stocks_arg, hx_opts, hx_rule,
             a->cycle_arg ? a->cycle_arg : "", a->cycle_every_arg ? a->cycle_every_arg : "", a->cycle_defer_arg ? a->cycle_defer_arg : "",
             cpus, (int)a->cpu_level);
    pt_record_begin(&a->rec, a->record_path, SESSION_MAX_PLAYERS, a->local_seed, fsession_checksum(s), s->st.tick, desc);
}

// A CPU command (the router's chord + B/X/Y/A, `padrouter bot`, Shift+F2..F4 / F10 here; padlink.h PlBotOp) on the
// --bots lanes among `lanes`: each one's bot fighting or standing from the next tick. A toggle of several lanes is "all
// fighting if any stands, else all standing". The frames are recorded as they are stepped, so a replay needs none of it.
static void bots_command(App *a, u8 lanes, s32 op, const char *by)
{
    u8 m = lanes & a->bot_lanes;
    if (!m) {
        SDL_Log("playtest: CPU %s (%s): no CPU player there (--bots %s)", op == PL_BOT_ON ? "on" : op == PL_BOT_OFF ? "off" : "toggle", by,
                a->bots_arg ? a->bots_arg : "none");
        return;
    }
    a->bot_live = pl_bot_apply(a->bot_lanes, a->bot_live, m, op);   // (the emulator's probe applies the same rule)
    FSession *s = app_session(a);
    for (s32 i = 0; i < SESSION_MAX_PLAYERS; i++)
        if (m >> i & 1u)
            SDL_Log("playtest: P%d CPU %s (%s) at tick %llu", (int)i + 1, a->bot_live >> i & 1u ? "on" : "idle", by,
                    (unsigned long long)(s ? s->st.tick : 0));
    pt_hud_cpus(&a->pthud, a->bot_lanes, a->bot_live, m, SDL_GetTicksNS());
    prclient_set_bots(a->bot_lanes, a->bot_live);
}

// --- the playtest's speed (docs/PLAYTEST.md "Speed, pause and step") -------------------------------------------------
//
// The router holds the state (padlink.h PlRouter.speed / paused / step_seq) and both sides follow it; with no router the keys'
// own state does (prclient_speed). It changes only the PACING of this side: the accumulator that turns wall time into sim ticks
// runs at 1, 1/2, 1/4, 1/8 of its rate (or stops), a single step runs exactly one tick, and the display clock (the camera's
// smoothing, the only wall-clock-driven presentation here: the effects, sounds and animations are keyed by the sim tick) is
// scaled alike. The sim reads no clock, so the same ticks happen in the same order at any pace: a recording made slowed is
// the recording of normal play, and a replay may be slowed or paused too. Netplay refuses (every peer must tick in step with
// the others' clocks): a note on screen, the state ignored. The sound is muted while the speed is not 1x or paused: the
// original's is muted alike (the games' tick-keyed sounds would play at normal pitch in slow motion, a misleading thing to hear).
static void speed_update(App *a, u64 now)
{
    s32 step;
    bool paused;
    u32 steps = prclient_step_take();
    prclient_speed(&step, &paused);
    if (a->np) {   // refused: netplay
        if ((step || paused || steps) && (step != a->pt_seen_step || paused != a->pt_seen_paused || steps)) {
            SDL_Log("playtest: speed refused: netplay");
            pt_hud_note(&a->pthud, "SPEED: NOT IN NETPLAY", false, now);
        }
        a->pt_seen_step = step;
        a->pt_seen_paused = paused;
        step = 0, paused = false, steps = 0;
    }
    if (step != a->pt_step || paused != a->pt_paused) {
        FSession *s = app_session(a);
        SDL_Log("playtest: speed %s%s at tick %llu", pl_speed_name(step), paused ? ", paused" : "", (unsigned long long)(s ? s->st.tick : 0));
        if (a->audio && (step || paused) != (a->pt_step || a->pt_paused)) SDL_Log("playtest: sound %s", step || paused ? "muted" : "on again");
    }
    a->pt_step = step;
    a->pt_paused = paused;
    a->pt_factor = pl_speed_factor(step);
    a->pt_pending += steps;
    if (a->pt_pending > PL_STEP_MAX) a->pt_pending = PL_STEP_MAX;
    if (!paused) a->pt_pending = 0;
}

// The playtest's sound (docs/PLAYTEST.md "Sound"): a change of either side's mute logged and noted on the HUD. The mute
// itself is audio_settings' (the master gain at 0 for the frame: the mixer and its voices run on, only the output is zero).
static void sound_update(App *a, u64 now)
{
    bool off = prclient_sound_off();
    s32 emu = prclient_emu_sound_off();
    bool mine = off != a->pt_sound_off, theirs = emu >= 0 && a->pt_emu_sound_off >= 0 && emu != a->pt_emu_sound_off;
    if (mine || (emu >= 0 && emu != a->pt_emu_sound_off)) {
        SDL_Log("playtest: sound: our app %s, the emulator %s (%s)", off ? "muted" : "on", emu < 0 ? "unknown" : emu ? "muted" : "on",
                prclient_connected() ? "the router's state" : "this side's own");
        if (mine || theirs)   // (the emulator's first heard state is no change to show)
            pt_hud_note(&a->pthud, mine ? (off ? "OUR APP MUTED" : "OUR APP SOUND ON") : (emu ? "EMULATOR MUTED" : "EMULATOR SOUND ON"),
                        !(mine ? off : emu), now);
    }
    a->pt_sound_off = off;
    a->pt_emu_sound_off = emu;
}

// --speed-at: the scripted commands (a test hook, like --place-at). True when the script says to quit.
static bool speed_scripted(App *a, u64 now)
{
    FSession *s = app_session(a);
    if (!s || s->st.phase != SESSION_MATCH || !s->st.tick) return false;
    if (!a->speed_t0_ns) a->speed_t0_ns = now;
    u64 ms = (now - a->speed_t0_ns) / 1000000ull;
    while (a->speed_done < a->nspeed_at && ms >= a->speed_at[a->speed_done].ms) {
        const char *c = a->speed_at[a->speed_done++].cmd;
        bool paused = a->pt_paused;
        SDL_Log("speed-at: %s at tick %llu, %llu ms", c, (unsigned long long)s->st.tick, (unsigned long long)ms);
        if (!strcmp(c, "quit")) return true;
        if (!strcmp(c, "mark")) continue;
        if (!strcmp(c, "pause") && !paused) prclient_speed_cmd(PL_CMD_PAUSE);
        else if (!strcmp(c, "resume") && paused) prclient_speed_cmd(PL_CMD_PAUSE);
        else if (!strncmp(c, "step", 4)) {
            for (s32 k = 0, n = c[4] ? atoi(c + 4) : 1; k < n; k++) prclient_speed_cmd(PL_CMD_STEP);
        } else if (pl_speed_parse(c) >= 0) {
            prclient_speed_cmd(PL_CMD_NORMAL);
            for (s32 k = 0; k < pl_speed_parse(c); k++) prclient_speed_cmd(PL_CMD_SLOWER);
        }
    }
    return false;
}

// A place command (the router's chord + Start, `padrouter place`, F8, --place-at; padlink.h PlRouter.place_seq): every
// fighter in play goes to its mark (data/playtest/marks.toml, marks.h), standing on the floor there, so the same
// state can be compared with the emulator's (which gets the same command through its probe). It is a debug edit of the
// sim between two ticks (sim_place_fighter), not an input: a recording holds only the frames, so a session that is
// recorded (--record) or in netplay (every peer would need it, in order) REFUSES with a note on screen, and so does a
// replay (the recording says what happened). It keeps the playtest's main use, the local verify session, exact: the
// app's own saves and rewinds (F2) hold the placed state like any other.
static void place_command(App *a, const char *by)
{
    u64 now = SDL_GetTicksNS();
    FSession *s = app_session(a);
    const char *why = a->np ? "PLACE: NOT IN NETPLAY" : a->rec.on ? "PLACE: NOT WHILE RECORDING" : a->replay.on ? "PLACE: NOT IN A REPLAY"
                      : !s || s->st.phase != SESSION_MATCH ? "PLACE: NO MATCH YET" : NULL;
    if (why) {
        SDL_Log("playtest: place (%s) refused: %s", by, why + 7);
        pt_hud_note(&a->pthud, why, false, now);
        return;
    }
    char stage[48] = "", path[1100];
    const SessionContent *c = s->content;
    s32 si = s->st.desc.stage;
    if (c && si >= 0 && si < c->nstages && !picks_stage_id(c->stages[si].game, c->stages[si].gkind, stage, sizeof stage))
        snprintf(stage, sizeof stage, "%s", c->stages[si].label);
    snprintf(path, sizeof path, "%s/playtest/marks.toml", sm_data_dir());
    s32 placed = 0;
    for (s32 port = 0; port < PT_MARK_PORTS; port++) {
        if (!s->st.desc.slot[port].active) continue;
        s32 g = s->st.desc.slot[port].game;
        PtMark mk[PT_MARK_PORTS];
        if (g < 0 || g >= MGAME_COUNT || !ptmarks_resolve_file(path, kManifestGameKeys[g], stage, mk)) {
            SDL_Log("playtest: place: no marks for P%d (%s on %s)", port + 1, g >= 0 && g < MGAME_COUNT ? kManifestGameKeys[g] : "?", stage);
            continue;
        }
        if (sim_place_fighter(&s->sim, port, mk[port].x, mk[port].y, mk[port].facing)) {
            SDL_Log("playtest: place (%s): P%d %s on %s -> (%g, %g) facing %d at tick %llu", by, port + 1, kManifestGameKeys[g], stage,
                    (double)mk[port].x, (double)mk[port].y, (int)mk[port].facing, (unsigned long long)s->st.tick);
            notes_place(s, port, mk[port].x, mk[port].y, mk[port].facing);   // (the match's recording replays it: notes.h)
            placed++;
        }
    }
    pt_hud_note(&a->pthud, placed ? "PLACED" : "PLACE: NOBODY TO PLACE", placed > 0, now);
}

// --- the rotating opponents (docs/PLAYTEST.md "Rotating the opponents") --------------------------------------------------

// The list's entries as this app runs them (--rotate-list G:F,...), resolved once the content is known. An entry this app can't
// run keeps its place in the list (the emulator side counts the same entries) but leaves its opponent out of the match.
static bool rotate_setup(App *a, char *err, size_t errlen)
{
    const SessionContent *c = &a->content;
    size_t len = strlen(a->rotate_arg);
    char *tmp = malloc(len + 1);
    memcpy(tmp, a->rotate_arg, len + 1);
    s32 cap = 1;
    for (const char *p = tmp; *p; p++) cap += *p == ',';
    a->rot = calloc((size_t)cap, sizeof *a->rot);
    a->nrot = 0;
    for (char *save = NULL, *tok = strtok_r(tmp, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        char *f = strchr(tok, ':');
        if (!f) {
            snprintf(err, errlen, "--rotate-list: '%s' is not GAME:FIGHTER", tok);
            free(tmp);
            return false;
        }
        *f++ = 0;
        struct RotItem *it = &a->rot[a->nrot++];
        it->game = gamedata_parse_game(tok);
        if (it->game < 0) {
            snprintf(err, errlen, "--rotate-list: no game '%s'", tok);
            free(tmp);
            return false;
        }
        snprintf(it->id, sizeof it->id, "%s:%s", tok, f);
        it->cell = it->entry = -1;
        if (c->games & (1u << it->game)) {
            s32 cell = session_cell_find_in(c, f, it->game), e = cell >= 0 ? session_cell_entry(c, cell, it->game) : -1;
            if (e >= 0 && c->roster[e].ok) it->cell = cell, it->entry = e;
        }
        if (it->cell < 0) SDL_Log("rotate: %s isn't runnable here: that opponent is left out of its batch", it->id);
    }
    free(tmp);
    if (!a->nrot) {
        snprintf(err, errlen, "--rotate-list: empty");
        return false;
    }
    a->rot_net = 0;
    SDL_Log("rotate: %d opponents in %d batches of three (the router's position starts at batch 1)", (int)a->nrot, (int)rot_batches(a->nrot));
    return true;
}

// The HUD's rotation lines for the batch the position is on.
static void rotate_hud(App *a)
{
    int idx[ROT_OPPONENTS];
    int batch = rot_batch_of(a->nrot, a->rot_net);
    rot_batch_entries(a->nrot, batch, idx);
    const char *names[ROT_OPPONENTS];
    for (s32 i = 0; i < ROT_OPPONENTS; i++) {
        const struct RotItem *it = &a->rot[idx[i]];
        names[i] = it->cell >= 0 ? session_fighter_label(&a->content, it->game, a->content.roster[it->entry].kind) : "(NOT HERE)";
    }
    pt_hud_rotation(&a->pthud, batch + 1, rot_batches(a->nrot), names);
}

// A rotation command (the router's chord + the C-stick's upper diagonals, `padrouter rotate`, Shift/Ctrl+F8, --rotate-at): P2-P4
// become the list's next (previous) three and the match restarts with them on the same stage, loading as any match does; the
// session, the CPUs' idle / fighting states and the router go on, P1 takes the same fighter again (its stocks start over: a match
// holds the fighters' assets as loaded, and a batch is up to three more). It is a debug edit of the session between two ticks
// like place (fsession_restart_match), so a recording, a replay and netplay refuse it on screen. The emulator side follows the
// router's position through smdev, which restarts its own match (tools/dev/smdev_verify.py).
static void rotate_command(App *a, s32 steps, const char *by)
{
    u64 now = SDL_GetTicksNS();
    FSession *s = app_session(a);
    const char *why = !a->rot ? "ROTATE: NEEDS --ROTATE-LIST" : a->np ? "ROTATE: NOT IN NETPLAY" : a->rec.on ? "ROTATE: NOT WHILE RECORDING"
                      : a->replay.on ? "ROTATE: NOT IN A REPLAY" : !s || s->st.phase != SESSION_MATCH ? "ROTATE: NO MATCH YET" : NULL;
    if (why) {
        SDL_Log("playtest: rotate (%s) refused: %s", by, why + 8);
        pt_hud_note(&a->pthud, why, false, now);
        if (a->rot && !strcmp(why, "ROTATE: NO MATCH YET")) a->rot_net += steps;   // (the router's position still moved: stay in step)
        return;
    }
    a->rot_net += steps;
    int idx[ROT_OPPONENTS];
    int batch = rot_batch_of(a->nrot, a->rot_net);
    rot_batch_entries(a->nrot, batch, idx);
    MenuState *m = &s->st.menus;
    for (s32 i = 0; i < ROT_OPPONENTS; i++) {
        s32 port = 1 + i;
        const struct RotItem *it = &a->rot[idx[i]];
        s->st.hybrid[port] = (HybridDef){ 0 };
        s->st.rot[port] = (MatchRot){ 0 };
        m->costume[port] = -1;
        if (it->cell < 0) {
            m->active[port] = m->ready[port] = 0;
            continue;
        }
        m->active[port] = m->ready[port] = 1;
        m->pick[port] = (s16)it->cell;
        m->game[port] = (u8)it->game;
        const char *fid = strchr(it->id, ':');   // (a group's body: its zone, css.c "Zones")
        const s32 fz = fid ? session_cell_form_of(&a->content, it->cell, it->game, fid + 1) : -1;
        m->form[port] = (u8)(fz > 0 ? fz : 0);
    }
    MatchDesc d = fsession_desc_from_menus(s);
    if (!fsession_restart_match(s, &d)) {
        pt_hud_note(&a->pthud, "ROTATE: NO MATCH YET", false, now);
        return;
    }
    a->ring_count = a->ring_head = 0;   // (the rewind's states are of the match before)
    a->prev = s->sim;
    SDL_Log("playtest: rotate (%s): batch %d/%d (position %d) at tick %llu: P2 %s, P3 %s, P4 %s", by, batch + 1, (int)rot_batches(a->nrot),
            (int)a->rot_net, (unsigned long long)s->st.tick, a->rot[idx[0]].id, a->rot[idx[1]].id, a->rot[idx[2]].id);
    rotate_hud(a);
    char note[48];
    snprintf(note, sizeof note, "OPPONENTS %d/%d", batch + 1, (int)rot_batches(a->nrot));
    pt_hud_note(&a->pthud, note, true, now);
}

// --rotate-at T,T,...: the scripted rotations (tests and captures) at those session ticks, between two ticks.
static void rotate_scripted(App *a)
{
    FSession *s = app_session(a);
    while (s && a->rotate_done < a->nrotate_at && s->st.tick >= a->rotate_at[a->rotate_done]) {
        a->rotate_done++;
        rotate_command(a, 1, "script");
    }
}

// --place-at T,T,...: the scripted places (tests and captures) at those session ticks, between two ticks.
static void place_scripted(App *a)
{
    FSession *s = app_session(a);
    while (s && a->place_done < a->nplace_at && s->st.tick >= a->place_at[a->place_done]) {
        a->place_done++;
        place_command(a, "script");
    }
}

// A content stage of game g by its inventory id (picks.h) or its label, case and punctuation ignored ("fd", "bf" and
// the like too); -1 when g has no such playable stage.
static s32 find_stage(const SessionContent *c, s32 g, const char *name)
{
    char want[64], id[64], lab[64];
    stage_key(name, want, sizeof want);
    if (!strcmp(want, "fd") || !strcmp(want, "final") || !strcmp(want, "end") || !strcmp(want, "finaldestination"))
        snprintf(want, sizeof want, "finaldest");   // (the labels say FINAL DEST.)
    if (!strcmp(want, "bf") || !strcmp(want, "battle")) snprintf(want, sizeof want, "battlefield");
    if (!strcmp(want, "dl") || !strcmp(want, "dreamland64") || !strcmp(want, "pupupu")) snprintf(want, sizeof want, "dreamland");
    s32 found = -1;
    for (s32 i = 0; i < c->nstages && found < 0; i++) {
        if (c->stages[i].game != g || !c->stages[i].ok) continue;
        stage_key(c->stages[i].label, lab, sizeof lab);
        if (picks_stage_id(c->stages[i].game, c->stages[i].gkind, id, sizeof id)) stage_key(id, id, sizeof id);
        else id[0] = 0;
        // Ultimate's forms by their stage id ("smashville:battle", "kalos:end"): the key is the id's letters and digits
        char raw[64] = "";
        if (g == MGAME_ULTIMATE && match_ult_stage(c->stages[i].gkind) && strchr(match_ult_stage(c->stages[i].gkind), ':'))
            stage_key(match_ult_stage(c->stages[i].gkind), raw, sizeof raw);
        if (!strcmp(want, lab) || (id[0] && !strcmp(want, id) && !raw[0]) || (raw[0] && !strcmp(want, raw))) found = i;
    }
    return found;
}

// --beat with --players G:F+G:F...: the session's beat settings and each player's rotation (research/crossgame.md §20),
// checked here so a bad one is refused with a message before the match: every fighter runnable, none that brings bodies
// of its own (Ice Climbers, Zelda/Sheik, ...), no hybrid, no split,
// and the match's distinct fighters within the asset key (MATCH_KEY_CHARS).
static bool beat_setup(App *a, char *err, size_t errlen)
{
    const SessionContent *c = &a->content;
    FsState *st = &a->local->st;
    if (a->split) return snprintf(err, errlen, "--beat: not with --split"), false;
    st->beat = a->beat_rule;
    s32 games[MATCH_KEY_CHARS], kinds[MATCH_KEY_CHARS], nk = 0;
    bool any = false;
    for (s32 i = 0; i < a->nplayers; i++) {
        MatchRot *rt = &st->rot[i];
        memset(rt, 0, sizeof *rt);
        s32 n = 1 + a->pl_nrot[i];
        for (s32 j = 0; j < n; j++) {
            s32 g = j ? a->pl_rot_game[i][j - 1] : a->pl_game[i];
            const char *f = j ? a->pl_rot_fighter[i][j - 1] : a->pl_fighter[i];
            if (!(c->games & (1u << g))) return snprintf(err, errlen, "--players: %s isn't open (no game data)", session_game_label(g)), false;
            s32 cell = session_cell_find_in(c, f, g), e = session_cell_entry(c, cell, g);
            if (e < 0 || !c->roster[e].ok) return snprintf(err, errlen, "--players: %s isn't runnable in %s", f, session_game_label(g)), false;
            const GameModule *gm = fsession_game_module(g);
            SmBodySpec b[SM_PLAYER_BODIES];
            if (n >= 2 && (!gm || !gm->split || !gm->split->wake))
                return snprintf(err, errlen, "--beat: %s fighters don't swap (research/crossgame.md §20.5)", session_game_label(g)), false;
            if (n >= 2 && gm->bodies && gm->bodies(c->roster[e].kind, b, SM_PLAYER_BODIES - 1))
                return snprintf(err, errlen, "--beat: %s %s brings bodies of its own (research/crossgame.md §20.5)", session_game_label(g),
                                c->roster[e].label), false;
            if (n >= 2 && a->pl_hybrid[i][0]) return snprintf(err, errlen, "--beat: P%d is a hybrid: no rotation", (int)i + 1), false;
            rt->game[j] = (u8)g;
            rt->kind[j] = (s16)c->roster[e].kind;
            s32 ck = j ? a->pl_rot_costume[i][j - 1] : -1;
            if (ck >= c->roster[e].ncostumes) return snprintf(err, errlen, "--players: %s has %d costumes", c->roster[e].label, (int)c->roster[e].ncostumes), false;
            rt->costume[j] = (s8)ck;
            bool seen = false;
            for (s32 k = 0; k < nk; k++) seen |= games[k] == g && kinds[k] == rt->kind[j];
            if (!seen) {
                if (nk >= MATCH_KEY_CHARS)
                    return snprintf(err, errlen, "--beat: more than %d different fighters in the match (research/crossgame.md §20.5)", MATCH_KEY_CHARS), false;
                games[nk] = g, kinds[nk++] = rt->kind[j];
            }
        }
        if (n >= 2) rt->n = (u8)n, any = true;
    }
    if (a->beat_rule.mode == SM_BEAT_VIDEO) {   // (--video: the rotations are the white and black fighters)
        if (!any) SDL_Log("videomask: no player has a black fighter (--players G:F+G:F): nobody swaps");
        return true;
    }
    if (!any) SDL_Log("beat: no player has a rotation (--players G:F+G:F...): nobody swaps");
    SDL_Log("beat: %u.%02u BPM, a swap every %d beats, offset %d ticks, %s", (unsigned)(a->beat_rule.bpm100 / 100), (unsigned)(a->beat_rule.bpm100 % 100),
            (int)a->beat_rule.every, (int)a->beat_rule.offset, a->beat_rule.mode == SM_BEAT_SKIP ? "skip" : "late");
    return true;
}

static void vmask_progress(void *user, u32 done, u32 total)
{
    (void)user;
    if (total) SDL_Log("videomask: preprocessing %u / %u frames (%u%%)", (unsigned)done, (unsigned)total, (unsigned)(100u * done / total));
    else SDL_Log("videomask: preprocessing %u frames", (unsigned)done);
}

// --video PATH (research/crossgame.md §21): the mask (from the import cache, else preprocessed now, logged), each player's
// rotation of two as its white and black fighters (beat_setup checks them), the mask's hash and the hysteresis into the
// session's state; a player with one fighter is that fighter on both colours.
static bool vmask_setup(App *a, char *err, size_t errlen)
{
    if (a->split) return snprintf(err, errlen, "--video: not with --split"), false;
    if (a->beat_arg) return snprintf(err, errlen, "--video: not with --beat (the video decides the swaps)"), false;
    for (s32 i = 0; i < a->nplayers; i++)
        if (a->pl_nrot[i] > 1)
            return snprintf(err, errlen, "--video: P%d has %d fighters: a white one and a black one (G:F+G:F)", (int)i + 1, (int)a->pl_nrot[i] + 1), false;
    if (!a->vmf.data) {
        u64 t0 = SDL_GetTicksNS();
        SDL_Log("videomask: %s", a->vmask_path);
        if (!vmask_prepare(a->vmask_path, &a->vmf, vmask_progress, a, err, errlen)) return false;
        const VMask *m = &a->vmf.m;
        SDL_Log("videomask: %ux%u, %u frames at %.3f fps (%.1f s), mask %016llx, %s in %.1f s", (unsigned)m->w, (unsigned)m->h, (unsigned)m->nframes,
                (double)m->fps_num / (double)m->fps_den, (double)m->nframes * m->fps_den / m->fps_num, (unsigned long long)m->hash,
                a->vmf.from_cache ? "from the cache" : "preprocessed", (double)(SDL_GetTicksNS() - t0) * 1e-9);
        SDL_Log("videomask: kept at %s", a->vmf.cache_path);
    }
    a->beat_rule = (BeatRule){ .on = 1, .mode = SM_BEAT_VIDEO };
    FsState *st = &a->local->st;
    st->vmask = (VmaskRule){ .on = 1, .hold = (u8)(a->vmask_hold < 0 ? 0 : a->vmask_hold > SM_VMASK_HOLD_MAX ? SM_VMASK_HOLD_MAX : a->vmask_hold) };
    vmask_rule_set_hash(&st->vmask, a->vmf.m.hash);
    fsession_set_vmask(a->local, &a->vmf.m);
    return true;
}

// The room's day / night is seeded from the setting into the content's flags (RoomState.night starts from them: fsession_init; netplay takes the host's).
// ($SM_NIGHT=1, dev: night whatever the settings say; a --quick session starts before the settings are read)
static void night_flag(App *a)
{
    const bool night = a->settings.night || (SDL_getenv("SM_NIGHT") && atoi(SDL_getenv("SM_NIGHT")));
    a->content.flags = (a->content.flags & ~(u32)SESSION_CONTENT_NIGHT) | (night ? (u32)SESSION_CONTENT_NIGHT : 0u);
}

static void session_stop(App *a, const char *msg);
static bool s_metal_mario;   // 1P ladder: player 2 is drawn as Metal Mario
static bool s_giant_dk;      // 1P ladder: player 2 has Giant DK's stats
static int s_allies, s_enemies;   // 1P ladder: the fight's allies (on the ports after the enemies) and enemies
static bool s_polygons;      // 1P ladder: the enemies are Fighting Polygons
static u8 s_team_loadout;     // 1P ladder: the enemy team's mark (ssb64_game.h ssb64_1p_team), 0 none

static bool session_start_local(App *a, char *err, size_t errlen)
{
    if (a->local || a->np) return false;
    night_flag(a);
    if (!a->content.nroster) {
        snprintf(err, errlen, "no game data is open");
        return false;
    }
    if (a->tt_on && !(a->content.games & (1u << MGAME_MELEE))) {
        snprintf(err, errlen, "--timing-test plays Melee, and Melee's data isn't open (the Melee disc: --iso PATH or $SM_MELEE_ISO)");
        return false;
    }
    if (a->rf_on && !(a->content.games & (1u << a->quick_game))) {
        snprintf(err, errlen, "--rhythm-fight: %s's data isn't open", session_game_label(a->quick_game));
        return false;
    }
    a->local = calloc(1, sizeof *a->local);
    u32 seed = a->seed_override ? a->seed_override : (u32)SDL_GetTicks() | 1u;   // (a replay's: the recorded one)
    a->local_seed = seed;
    const u64 si0 = SDL_GetTicksNS();
    a->content.pack_hash = a->pack_hash;   // (a room's agreed content may have changed it)
    fsession_init(a->local, &a->content, (FSessionAssets){ local_assets, &a->cache }, seed);
    SDL_Log("session: init %.0f ms", (double)(SDL_GetTicksNS() - si0) * 1e-6);
    if (!input_opts_stage_local(a, err, errlen)) return false;   // (the players' input options and the room's rules: before any descriptor)
    fsession_set_packs(a->local, a->packs);
    fsession_set_pve(a->local, a->pve_kind, a->pve_count, a->pve_draw, a->pve_seed);   // (the debug enemies: off unless --pve-enemy)
    fsession_set_boss(a->local, a->boss_kind, a->boss_level > 0 ? a->boss_level - 1 : 2, a->boss_hp);
    a->local->boss_force = a->boss_force;   // (the debug boss: off unless --boss)
    fsession_set_room(a->local, 1u);
    if (a->rf_on && !a->rf) {
        a->rfc.seed = seed;
        a->rf = rhythmfight_create(&a->rfc);
    }
    a->ring_state = fsession_state_size();
    if (!a->ring) a->ring = malloc(a->ring_state * REWIND_TICKS);
    a->ring_count = a->ring_head = 0;
    if (!a->quick) {
        // a select-screen screenshot: the cursors start on --fighter in --game (P1) and --fighter2 in --game2 (P2)
        const SessionContent *c = &a->content;
        for (s32 i = 0; a->shot_path && i < 2; i++) {
            const char *fi = i ? a->quick_fighter2 : a->quick_fighter;
            s32 gi = i && a->quick_game2 >= 0 ? a->quick_game2 : a->quick_game >= 0 ? a->quick_game : c->default_game;
            s32 cell = fi && gi >= 0 && (c->games & (1u << gi)) ? session_cell_find_in(c, fi, gi) : -1;
            if (cell < 0) continue;
            a->local->st.menus.pick[i] = (s16)cell, a->local->st.menus.game[i] = (u8)gi;
            const s32 fz = session_cell_form_of(c, cell, gi, fi);   // (a group's body: its zone)
            a->local->st.menus.form[i] = (u8)(fz > 0 ? fz : 0);
            css_cursor_to_cell(&a->local->st.menus, c, i, cell);
        }
        playtest_session_started(a);
        return true;
    }
    // Two of --fighter (Mario) in --game on its default stage (SSB64: Dream Land, Melee and
    // Brawl: Final Destination), both players already in the select screen's state.
    MenuState *m = &a->local->st.menus;
    const SessionContent *c = &a->content;
    s32 g = a->quick_game >= 0 && (c->games & (1u << a->quick_game)) ? a->quick_game : c->default_game;
    s32 nq = a->nplayers ? a->nplayers : 2;
    if (a->nplayers) g = a->pl_game[0];   // (the stage's game: P1's unless --stage-game)
    for (s32 i = 0; i < nq; i++) {
        s32 gi = i == 1 && a->quick_game2 >= 0 && (c->games & (1u << a->quick_game2)) ? a->quick_game2 : g;
        const char *fi = i == 1 && a->quick_fighter2 ? a->quick_fighter2 : a->quick_fighter;
        HybridDef hyb;
        memset(&hyb, 0, sizeof hyb);
        if (a->nplayers) {   // --players
            gi = a->pl_game[i];
            fi = a->pl_fighter[i];
            if (!(c->games & (1u << gi))) {
                snprintf(err, errlen, "--players: %s isn't open (no game data)", session_game_label(gi));
                return false;
            }
            if (a->pl_hybrid[i][0]) {   // a hybrid (research/crossgame.md §19): its base is the pick
                if (hybrid_def_load(&hyb, a->pl_hybrid[i], c, err, errlen)) return false;
                if (hyb.game != fsession_sm_game(gi)) {
                    snprintf(err, errlen, "--players: hybrid %s is a %s definition", hyb.name, session_game_label((s32)hyb.game - 1));
                    return false;
                }
                SDL_Log("players: P%d is hybrid %s (%d fighters, file hash %08x)", (int)i + 1, hyb.name, (int)hyb.nbodies, (unsigned)hyb.hash);
            }
        }
        s32 cell = hyb.on ? -1 : session_cell_find_in(c, fi, gi), e = -1;
        for (s32 k = 0; hyb.on && k < c->ncells && cell < 0; k++) {   // (the base's cell)
            s32 r = session_cell_entry(c, k, gi);
            if (r >= 0 && c->roster[r].kind == hyb.kind[0]) cell = k;
        }
        e = session_cell_entry(c, cell, gi);
        a->local->st.hybrid[i] = hyb;
        if (e < 0 || !c->roster[e].ok) {
            snprintf(err, errlen, "--fighter %s: not runnable in %s", fi, session_game_label(gi));
            return false;
        }
        m->active[i] = m->ready[i] = 1, m->pick[i] = (s16)cell, m->game[i] = (u8)gi;
        if (i == 0 && SDL_getenv("SM_QUICK_MII")) {   // dev: $SM_QUICK_MII=2131, P1's Mii loadout (the four specials' variants, as the CSS boxes; R6-U-MIIARTS captures)
            const s32 cls = session_mii_class(c, e);
            if (cls >= 0) m->mii[i][(c->roster[e].game == MGAME_ULTIMATE ? 3 : 0) + cls] = sm_loadout_parse(SDL_getenv("SM_QUICK_MII"));
        }
        {
            const s32 fz = hyb.on ? -1 : session_cell_form_of(c, cell, gi, fi);   // (a group's body: its zone, css.c "Zones")
            m->form[i] = (u8)(fz > 0 ? fz : 0);
        }
        if (a->cpu_lanes >> i & 1u) {   // --cpus
            m->cpu |= (u8)(1u << i);
            m->cpu_level[i] = (u8)(a->cpu_level >= CSS_CPU_LEVEL_MIN && a->cpu_level <= CSS_CPU_LEVEL_MAX ? a->cpu_level : CSS_CPU_LEVEL_DEFAULT);
        }
        // --costume K (--costume2): the fighter's costume K of the content 
        s32 ck = a->nplayers ? a->pl_costume[i] : i == 1 ? a->quick_costume2 : a->quick_costume;
        if (ck >= 0) {
            if (ck >= c->roster[e].ncostumes) {
                snprintf(err, errlen, "--costume %d: %s has %d costumes", (int)ck, c->roster[e].label, (int)c->roster[e].ncostumes);
                return false;
            }
            m->costume[i] = (s8)ck;
        }
    }
    if (css_mixed(m, c)) {
        snprintf(err, errlen, "--game2: %s with %s isn't a mix the engine runs", session_game_label(m->game[0]), session_game_label(m->game[1]));
        return false;
    }
    g = css_match_game(m, c);   // a mixed match's stage game (the first of its strip)
    if (a->nplayers && a->quick_stage_game < 0) g = a->pl_game[0];   // --players: P1's game's stage by default
    if (a->quick_stage_game >= 0 && (c->games & (1u << a->quick_stage_game))) g = a->quick_stage_game;
    m->stage = (s16)c->default_stage[g];
    for (s32 i = 0, k = 0; i < c->nstages && a->quick_stage >= 0; i++)
        if (c->stages[i].game == g && k++ == a->quick_stage && c->stages[i].ok) m->stage = (s16)i;
    if (a->quick_stage_name) {   // --stage NAME: the stage's inventory id (picks.h) or its label, case and punctuation ignored
        s32 found = find_stage(c, g, a->quick_stage_name);
        if (found < 0) {
            snprintf(err, errlen, "--stage %s: no such playable %s stage", a->quick_stage_name, session_game_label(g));
            return false;
        }
        m->stage = (s16)found;
    }
    // a weird theme's set stage and track when no stage was asked for (the character select's START does the same: weird_start)
    if (a->quick_stage < 0 && !a->quick_stage_name && a->quick_stage_game < 0 && !a->stage_select) {
        const s32 ws = party_weird_stage(&a->local->st, c);
        u8 tr;
        if (ws >= 0) m->stage = (s16)ws, SDL_Log("quick: the theme's set stage, %s %s", session_game_label(c->stages[ws].game), c->stages[ws].label);
        if (ws >= 0 && party_weird_track(&a->local->st, c, &tr)) a->local->st.party.track = tr;
    }
    if (css_mixed(m, c) || (m->game[0] != m->game[1] && !css_stage_offered(m, c, m->stage))) {
        snprintf(err, errlen, "--stage: %s isn't a stage mixed matches play on", c->stages[m->stage].label);
        return false;
    }
    if (a->stocks_arg > 0) m->stocks = (u8)(a->stocks_arg > 99 ? 99 : a->stocks_arg);   // --stocks (past the menus' 1-9)
    if (a->vmask_path && !vmask_setup(a, err, errlen)) return false;
    if (a->beat_rule.on && !beat_setup(a, err, errlen)) return false;
    if (a->rotate_arg) {   // --rotate-list (the match's first batch is --players' P2-P4)
        if (a->split || a->beat_rule.on || a->vmask_path) {
            snprintf(err, errlen, "--rotate-list: not with --split, --beat or --video");
            return false;
        }
        if (!rotate_setup(a, err, errlen)) return false;
        rotate_hud(a);
    }
    MatchDesc d = fsession_desc_from_menus(a->local);
    if (a->cycle_arg && !cycle_setup(a, c, &d, false, err, errlen)) return false;
    if (a->split) {   // --split: side B's stage, the line's rules (research/crossgame.md §18)
        s32 gb = a->split_sgame[a->nplayers > 1 ? 1 : 0];
        if (gb < 0 || !(c->games & (1u << gb))) {
            snprintf(err, errlen, "--split: side B's stage game isn't open");
            return false;
        }
        const char *sbn = a->split_stage[a->nplayers > 1 ? 1 : 0];
        s32 sb = sbn[0] ? find_stage(c, gb, sbn) : c->default_stage[gb];
        if (sb < 0 || !c->stages[sb].ok) {
            snprintf(err, errlen, "--split: no such playable %s stage '%s'", session_game_label(gb), sbn);
            return false;
        }
        if (a->split_pairs) {   // every player a pair (Half n Half's descriptor: the slot is the first pick, MatchDesc.rot the pair)
            for (s32 i = 0; i < a->nplayers; i++) {
                const s32 g2 = a->pl_rot_game[i][0];
                const s32 cell = session_cell_find_in(c, a->pl_rot_fighter[i][0], g2), e2 = cell >= 0 ? session_cell_entry(c, cell, g2) : -1;
                if (!(c->games & (1u << g2)) || e2 < 0 || !c->roster[e2].ok) {
                    snprintf(err, errlen, "--split: %s isn't runnable in %s", a->pl_rot_fighter[i][0], session_game_label(g2));
                    return false;
                }
                MatchRot *rt = &d.rot[i];
                rt->n = 2;
                rt->game[0] = d.slot[i].game, rt->kind[0] = d.slot[i].kind, rt->costume[0] = d.slot[i].costume;
                rt->game[1] = (u8)g2, rt->kind[1] = (s16)c->roster[e2].kind, rt->costume[1] = (s8)a->pl_rot_costume[i][0];
            }
        }
        d.split = 1;
        d.split_stage_game = (u8)gb;
        d.split_stage = (s16)sb;
        memcpy(d.split_rule, a->split_rule, sizeof d.split_rule);
        SDL_Log("split: %s %s on %s | %s on %s (%d players%s)", session_game_label(m->game[0]), a->pl_fighter[0], c->stages[d.stage].label,
                session_game_label(gb), c->stages[sb].label, (int)a->nplayers, a->split_pairs ? ", each a pair" : "");
    }
    if (s_metal_mario) d.slot[1].costume = 15, d.slot[1].loadout = 0xFF;   // SSB64_COSTUME_METAL, SSB64_LOADOUT_METAL
    if (s_giant_dk) d.slot[1].loadout = 0xFF;
    for (s32 i = 1; s_team_loadout && i < a->nplayers; i++) d.slot[i].loadout = s_team_loadout;
    if (s_allies) {   // you and your allies on one side; the CPU levels are the original's
        d.slot[0].loadout = 0xC0;
        for (s32 i = 1; i <= s_enemies; i++)
            if (s_enemies > 1) d.slot[i].loadout = 0xB0;
        static const u8 kMario[9] = { 5, 5, 5, 5, 5, 4, 4, 2, 2 }, kKong[9] = { 4, 4, 4, 4, 4, 3, 3, 2, 2 };
        for (s32 i = s_enemies + 1; i <= s_enemies + s_allies; i++) {
            d.slot[i].loadout = 0xC0;
            const u32 level = (s_enemies > 1 ? kMario : kKong)[(ladder_level - 1) % 9];
            d.slot[i].flags = (d.slot[i].flags & 15) | (level << 4);
        }
    }
    for (s32 i = 1; s_polygons && i < a->nplayers; i++) d.slot[i].costume = 14;   // SSB64_COSTUME_POLY
    a->local->event_force = sevent_find(a->event_arg);   // --event, --event-screen
    if (a->stage_select) fsession_open_stage_select(a->local, &d);
    else fsession_start_loading(a->local, &d);
    if (a->event_screen && a->stage_select) {   // --event-screen: straight to it
        if (a->local->st.party.event && a->event_match) sevent_launch(a->local);
        else if (a->local->st.party.event) sevent_open(a->local);
        else SDL_Log("--event-screen %s: this session can't run it (an unknown event, or its game's files aren't all here)", a->event_arg);
    }
    playtest_session_started(a);
    return true;
}

// --- 1P GAME (ladder.h) ------------------------------------------------------------------------

typedef struct LadderFight { const char *stage; int n, kind[3], stocks, allies; } LadderFight;
static const LadderFight kLadder[] = {   // kinds: 0 Mario, 1 Fox, 2 DK, 3 Samus, 4 Luigi, 5 Link, 6 Yoshi, 8 Kirby, 9 Pikachu
    { "HYRULE",     1, { 5 },       2 },
    { "YOSHI",      3, { 6, 6, 6 }, 2 },
    { "SECTOR Z",   1, { 1 },       2 },
    { "CASTLE",     2, { 0, 4 },    2, 1 },
    { "SAFFRON",    1, { 9 },       2 },
    { "JUNGLE",     1, { 2 },       2, 2 },
    { "DREAM LAND", 2, { 8, 8 },    2 },
    { "ZEBES",      1, { 3 },       2 },
    { "META CRYSTAL", 1, { 0 },     2 },   // Metal Mario
    { "DUEL ZONE",  3, { -1, -1, -1 }, 2 },   // Fighting Polygon Team: three kinds drawn each time
};
static struct { bool on, results, won; int step; } s_ladder;

// The team fights as the original has them (decomp sc1pgame.c). Yoshi Team: the six colours shuffled, that order three
// times over, 18 in all, three out at once. Kirby Team: 8 in all, two at once, hats in a fixed order and a random last
// one; pink, or yellow against a pink Kirby. Each defeated one is replaced; an enemy port holds 2 stocks while more wait.
#define TEAM_MAX 30
static int s_poly[3];   // the Polygon Team's kinds on ports 1..3
static int team_kind(int port) { const int k = kLadder[s_ladder.step].kind[port - 1]; return k < 0 ? s_poly[port - 1] : k; }
static struct { bool set; int total, out, next, pool, stocks[SM_MAX_PORTS], color[TEAM_MAX], hat[TEAM_MAX], give[SM_MAX_PORTS], wear[SM_MAX_PORTS]; } s_team;

// The fight's team size (0: not a team fight).
static int ladder_team(void)
{
    const LadderFight *f = &kLadder[s_ladder.step];
    return f->kind[0] < 0 ? 30 : f->n > 1 && f->kind[0] == 6 ? 18 : f->n > 1 && f->kind[0] == 8 ? 8 : 0;
}

static void team_deal(void)
{
    static const int kHat[7] = { 0, 2, 5, 3, 6, 1, 9 };   // Mario, DK, Link, Samus, Yoshi, Fox, Pikachu
    int order[6] = { 0, 1, 2, 3, 4, 5 };
    for (int i = 5; i > 0; i--) {   // a new order each time
        const int j = (int)SDL_rand(i + 1), t = order[i];
        order[i] = order[j], order[j] = t;
    }
    memset(&s_team, 0, sizeof s_team);
    s_team.total = ladder_team();
    s_team.out = kLadder[s_ladder.step].n;
    for (int i = 0; i < s_team.total; i++) {
        s_team.color[i] = s_team.total == 30 ? 14 : s_team.total == 18 ? order[i % 6] : ladder_pick == 8 ? 1 : 0;
        s_team.hat[i] = s_team.total == 8 ? (i < 7 ? kHat[i] : (int)SDL_rand(LADDER_FIGHTERS)) : -1;
    }
}

static void ladder_out(World *w, int port)
{
    if (w->rules.out[port]) return;
    Entity *e = player_active(w, port);
    w->rules.stocks[port] = 0, w->rules.out[port] = 1;
    if (e) e->kind = SM_KIND_NONE;
}

static void team_frame(App *a)
{
    if (a->local->st.phase != SESSION_MATCH) return;
    World *w = &a->local->sim.world;
    MatchDesc *d = &a->local->st.desc;
    if (!s_team.set) {
        if (w->rules.stocks[1] != kLadder[s_ladder.step].stocks) return;   // (the match's stocks aren't dealt yet)
        s_team.set = true;
        if (!s_team.total) {   // as the original: every enemy has one stock
            for (int i = 1; i <= kLadder[s_ladder.step].n + kLadder[s_ladder.step].allies; i++) w->rules.stocks[i] = 1;
            return;
        }
        for (int i = 1; i <= s_team.out; i++) {
            d->slot[i].costume = s_team.color[i - 1];
            s_team.give[i] = s_team.hat[i - 1] + 1;   // (0: none to give)
            w->rules.stocks[i] = 2, s_team.stocks[i] = 2;
        }
        s_team.next = s_team.out, s_team.pool = s_team.total - s_team.out;
        for (int i = 0; i < s_team.total; i++) ladder_yoshi_icon[i] = team_kind(i % s_team.out + 1) << 8 | s_team.color[i];
        ladder_yoshi_count = s_team.total;
    }
    if (!s_team.total) {
        const LadderFight *f = &kLadder[s_ladder.step];
        if (!f->allies) return;
        bool enemies = false;
        for (int i = 1; i <= f->n; i++) enemies |= !w->rules.out[i];
        if (!enemies)   // won: the allies leave, so you're the last one
            for (int i = f->n + 1; i <= f->n + f->allies; i++) ladder_out(w, i);
        else if (w->rules.out[0]) {   // lost: one enemy stays as the winner
            int keep = 0;
            for (int i = 1; i <= f->n + f->allies; i++) {
                if (!keep && i <= f->n && !w->rules.out[i]) keep = i;
                else ladder_out(w, i);
            }
        }
        return;
    }
    for (int i = 1; i <= s_team.out; i++) {
        Entity *e = player_active(w, i);
        const bool back = e && e->sm.id != SSB64_ST_DEADDOWN && e->sm.id != SSB64_ST_DEADLEFTRIGHT &&
                          e->sm.id != SSB64_ST_DEADUPSTAR && e->sm.id != SSB64_ST_DEADUPFALL;   // (dropped in)
        // the hat goes on the first Kirby at once, on a replacement when it comes back
        if (s_team.give[i] > 0 && e) ssb64_kirby_give_copy(e, s_team.give[i] - 1), s_team.give[i] = 0;
        else if (s_team.give[i] < 0 && back) ssb64_kirby_give_copy(e, -s_team.give[i] - 1), s_team.give[i] = 0;
        // the next one's colour goes on once the defeated one is gone (it keeps its own while it flies off)
        if (s_team.wear[i] && back) d->slot[i].costume = s_team.wear[i] - 1, s_team.wear[i] = 0;
        if (w->rules.stocks[i] >= s_team.stocks[i]) continue;
        if (ladder_yoshi_count > 0) {   // the defeated one's icon goes (the last one, if none matches)
            int k = 0;
            while (k < ladder_yoshi_count - 1 && ladder_yoshi_icon[k] != (team_kind(i) << 8 | d->slot[i].costume)) k++;
            memmove(&ladder_yoshi_icon[k], &ladder_yoshi_icon[k + 1], (size_t)(--ladder_yoshi_count - k) * sizeof(int));
        }
        if (s_team.pool > 0 && w->rules.stocks[i] > 0) {   // the next one comes in on this port
            s_team.wear[i] = s_team.color[s_team.next] + 1;
            s_team.give[i] = -(s_team.hat[s_team.next] + 1);
            s_team.next++, s_team.pool--;
            if (s_team.pool > 0) w->rules.stocks[i] = 2;
        }
        s_team.stocks[i] = w->rules.stocks[i];
    }
    if (s_team.pool == 0)   // nobody left waiting: those out are the last
        for (int i = 1; i <= s_team.out; i++)
            if (w->rules.stocks[i] > 1) w->rules.stocks[i] = 1, s_team.stocks[i] = 1;
}
_Static_assert(SM_ARRAY_COUNT(kLadder) == LADDER_FIGHTS, "ladder.h counts the fights");

// The select screen's id for an SSB64 fighter kind.
static const char *ladder_id(const SessionContent *c, int kind)
{
    for (s32 k = 0; k < c->ncells; k++) {
        const s32 r = session_cell_entry(c, k, MGAME_SSB64);
        if (r >= 0 && c->roster[r].kind == kind && c->cells[k].fighter >= 0) return c->manifest->f[c->cells[k].fighter].id;
    }
    return NULL;
}

// The current fight, started through the same path as --players / --cpus, whose settings are put back afterwards.
static bool ladder_start(App *a, char *err, size_t errlen)
{
    const LadderFight *f = &kLadder[s_ladder.step];
    const bool quick = a->quick, select = a->stage_select;
    const s32 np = a->nplayers, level = a->cpu_level, stocks = a->stocks_arg, game = a->quick_game, sg = a->quick_stage_game;
    const u32 lanes = a->cpu_lanes;
    const char *stage = a->quick_stage_name;
    bool ok = a->content.manifest != NULL && (a->content.games & (1u << MGAME_SSB64));
    int ally[2] = { 0, 0 };   // random, never your fighter (nor Mario against the Mario Bros.), no two alike
    for (int i = 0; i < 3; i++)   // the Polygon Team: three different kinds
        do s_poly[i] = (int)SDL_rand(LADDER_FIGHTERS);
        while ((i > 0 && s_poly[i] == s_poly[0]) || (i > 1 && s_poly[i] == s_poly[1]));
    for (int i = 0; i < f->allies; i++)
        do ally[i] = (int)SDL_rand(LADDER_FIGHTERS);
        while (ally[i] == ladder_pick || (f->n > 1 && ally[i] == 0) || (i && ally[i] == ally[0]));
    for (int i = 0; ok && i <= f->n + f->allies; i++) {
        const int kind = !i ? ladder_pick : i <= f->n ? team_kind(i) : ally[i - f->n - 1];
        a->pl_game[i] = MGAME_SSB64;
        const char *id = ladder_id(&a->content, kind);
        snprintf(a->pl_fighter[i], sizeof a->pl_fighter[i], "%s", id ? id : "");
        a->pl_hybrid[i][0] = 0;
        a->pl_costume[i] = i == 0 ? 0 : (kind == ladder_pick ? 1 : 0);
        if (i > f->n) a->pl_costume[i] = f->n > 1 && kind == 4 ? 1 : 0;   // (an ally; Luigi beside the Mario Bros. changes)
        if (i == 1 && f->n == 1 && kind == 2) a->pl_costume[i] = 0;       // (Giant DK is his own fighter: never recoloured)
        ok = id != NULL;
    }
    if (ok) {
        a->quick = true, a->stage_select = false;
        a->quick_game = a->quick_stage_game = MGAME_SSB64;
        a->nplayers = f->n + 1 + f->allies;
        a->cpu_lanes = ((1u << (f->n + f->allies)) - 1u) << 1;
        a->cpu_level = ladder_level + (f->n > 1 && f->kind[0] == 8 && ladder_level < 9);   // (Kirby Team: more aggressive)
        a->stocks_arg = f->stocks;
        a->quick_stage_name = f->stage;
        // Duel Zone missing from the stage list: say why (at the end of smash log), and play on Meta Crystal meanwhile
        if (!strcmp(f->stage, "DUEL ZONE") && find_stage(&a->content, MGAME_SSB64, f->stage) < 0) {
            Stage tmp;
            char why[256] = "no error";
            const int rc = ssb64_stage_load(&tmp, SSB64_GR_ZAKO, why, sizeof why);
            if (rc == 0) ssb64_stage_free(&tmp);
            int listed = -1;
            for (s32 i = 0; i < a->content.nstages; i++)
                if (a->content.stages[i].game == MGAME_SSB64 && a->content.stages[i].gkind == SSB64_GR_ZAKO) listed = a->content.stages[i].ok;
            fprintf(stderr, "1P DUEL ZONE problem: load %d (%s), listed %d\n", rc, why, listed);
            a->quick_stage_name = "META CRYSTAL";
        }
        s_metal_mario = strcmp(f->stage, "META CRYSTAL") == 0;
        s_giant_dk = f->n == 1 && f->kind[0] == 2;
        static const u8 kDiff[9] = { 0, 0, 1, 1, 2, 3, 3, 4, 4 };   // CPU level -> the original's difficulty
        const u8 d = kDiff[(ladder_level - 1) % 9];
        s_team_loadout = ladder_team() == 30 ? (u8)(0xA0 + d) : ladder_team() == 18 ? (u8)(0xE0 + d) : ladder_team() == 8 ? (u8)(0xD0 + d) : 0;
        s_allies = f->allies, s_enemies = f->n;
        s_polygons = ladder_team() == 30;
        static const u8 kPolyLevel[5] = { 2, 3, 4, 5, 7 };   // (the original's CPU levels for them)
        if (s_polygons) a->cpu_level = kPolyLevel[d];
        ok = session_start_local(a, err, errlen);
        s_allies = 0;
        s_polygons = false;
        s_metal_mario = s_giant_dk = false;
        s_team_loadout = 0;
        if (!ok && a->local) session_stop(a, NULL);
    } else {
        snprintf(err, errlen, "1P GAME needs your Smash 64 ROM");
    }
    a->quick = quick, a->stage_select = select, a->nplayers = np, a->cpu_level = level, a->stocks_arg = stocks;
    a->quick_game = game, a->quick_stage_game = sg, a->cpu_lanes = lanes, a->quick_stage_name = stage;
    s_ladder.results = false;
    ladder_yoshi_count = 0;
    team_deal();
    return ok;
}

// Once a frame: when a fight's results are left, the next fight (or the same one again after a loss).
static void ladder_frame(App *a)
{
    if (!s_ladder.on) return;
    if (!a->local) { s_ladder.on = false, ladder_yoshi_count = 0; return; }   // (STOP GAME)
    team_frame(a);
    // The engine skips the results screen when nobody placed 2nd (allied fights), so watch the match itself end; the
    // winner stays in the stats. 0xFE: not decided (you quit from the pause menu).
    const SessionPhase ph = a->local->st.phase;
    if (ph == SESSION_MATCH) {
        if (!s_ladder.results) a->local->st.stats.winner = 0xFE;
        s_ladder.results = true;
        return;
    }
    if (!s_ladder.results || ph == SESSION_RESULTS) return;
    if (a->local->st.stats.winner == 0xFE) { s_ladder.on = false, ladder_yoshi_count = 0; return; }
    s_ladder.won = a->local->st.stats.winner == 0;
    if (s_ladder.won) s_ladder.step++;
    session_stop(a, NULL);
    if (s_ladder.step >= (int)SM_ARRAY_COUNT(kLadder)) {
        s_ladder.on = false;
        ladder_yoshi_count = 0;
        shell_message(&a->shell, "1P GAME CLEAR!");
        return;
    }
    char err[256];
    if (ladder_start(a, err, sizeof err)) shell_close(&a->shell);
    else s_ladder.on = false, shell_message(&a->shell, err);
}

// Netplay, from the command line or the shell's online pages.
static bool session_start_net(App *a, const NetplayConfig *nc_in, char *err, size_t errlen)
{
    if (a->local || a->np) return false;
    night_flag(a);
    NetplayConfig nc = *nc_in;
    if (a->log_dir[0]) {   // every session recorded (unless --record names a file), a latched desync dumped, NETSTATS every 5 s
        if (!nc.record_path) nc.record_dir = a->log_dir;
        nc.desync_dir = a->log_dir;
        nc.stats_every_ms = 5000;
    }
    nc.manifest = &a->manifest;
    nc.content = &a->content;
    nc.cache = &a->cache;
    nc.themes = a->tset;
    nc.packs = a->packs;
    nc.pack_hash = a->pack_hash;   // (only the host's counts)
    a->np = netplay_create(&nc, err, errlen);
    a->bot_ready = false;
    if (a->np) {   // this machine's player (its port 1 profile, --input-opts P1) and, if it hosts, --room-input-rule
        SmInputOpts o[SESSION_MAX_PLAYERS][MGAME_COUNT];
        SmInputRule r;
        if (!input_opts_resolve(a, o, &r, err, errlen)) return false;
        netplay_set_input_opts(a->np, o[0]);
        netplay_set_input_rule(a->np, &r);   // (stamped only if this machine hosts; a new room's rules are nothing to stamp)
    }
    return a->np != NULL;
}

// Back to the shell with no session: a local session is dropped, a room is left (a BYE first, so the
// others retire this stream at once).
static void session_stop(App *a, const char *msg)
{
    app_audio_detach(a->audio);   // (before the session below is freed: the audio kept a pointer to it)
    if (a->np) {
        netplay_leave(a->np);
        netplay_destroy(a->np);
        a->np = NULL;
    }
    pt_record_end(&a->rec);   // (one session per recording)
    notes_session_end();      // (a match's recording closes: queued, notes.h)
    if (a->rhg.match) rhgm_drop_match(&a->rhg, a->audio);   // (the Rhythm Game's match left for the shell: its song, music_quiet and fighter level go with it)
    fsession_free(a->local);
    free(a->local);
    a->local = NULL;
    a->ring_count = a->ring_head = 0;
    a->loading = a->holding = a->rewinding = a->connecting = false;
    a->load_was = false, a->reveal_s = -1.0F, a->load_t = 0.0F;
    if (a->mcam.active) matchcam_reset(&a->mcam);
    cssview_leave();   // (the select screen's view forgets the visit: the next room starts from the empty grid)
    a->appear_kind = 0, a->appear_s = 0.0F, a->menu_snap_on = false, a->prev_phase = -1;
    a->pause_valid = a->ghost_hold = a->results_ghost_ok = false;   // (the last room's copies of its screens)
    // (and its stage select's: a room left at the stage select slid that list out over the next room's appearing select screen, and a
    // next room going straight to LOADING (a weird theme) stenciled the old list into its loading text)
    a->stage_was = a->stage_out = false, a->stage_t = 0.0F, a->tab_t = 1.0F;
    if (a->stage_ghost) a->stage_ghost->count = 0;
    if (a->tab_ghost) a->tab_ghost->count = 0;
    shell_open(&a->shell, SHELL_HOME);
    if (msg) shell_message(&a->shell, msg);
}

// report.txt's first lines (report.h): the build, the OS, when, and the room this machine is in.
static void report_about(App *a, char *out, size_t n)
{
    char os[96], when[40];
    applog_os(os, sizeof os);
    applog_stamp(when, sizeof when);
    int k = snprintf(out, n, "smashengine report\nbuild    netplay %s (%016llx)  git %s\nos       %s\nsent     %s\n", applog_build_short(),
                     (unsigned long long)NETPLAY_BUILD_ID, applog_git_rev()[0] ? applog_git_rev() : "?", os, when);
    if (k > 0 && (size_t)k < n && a && a->np)
        snprintf(out + k, n - (size_t)k, "room     %s (stream %d, %s)\n", a->np->room_code[0] ? a->np->room_code : "-", (int)a->np->me,
                 netplay_phase_name(a->np->phase));
}

// SDL_Log's lines through stderr, which the log's tee copies (applog.h): SDL's own output on Windows goes to the
// debugger and the console handle, past the C library's stderr.
static void log_output(void *user, int category, SDL_LogPriority priority, const char *message)
{
    (void)user, (void)category;
    fprintf(stderr, "%s%s\n", priority >= SDL_LOG_PRIORITY_WARN ? (priority >= SDL_LOG_PRIORITY_ERROR ? "ERROR: " : "WARN: ") : "", message);
}

// --send-report: the report from the command line, no window: what goes, then where the zip is kept (nothing is uploaded).
static SDL_AppResult send_report_cli(App *a)
{
    reportsend_plan(&a->report, a->log_dir);
    printf("report: %d files from %s (%.1f MB before compression)\n", (int)a->report.plan.n, a->log_dir,
           (double)a->report.plan.total / 1048576.0);
    for (s32 i = 0; i < a->report.plan.n; i++)
        printf("  %10llu  %s\n", (unsigned long long)a->report.plan.item[i].size, a->report.plan.item[i].name);
    char about[1024];
    report_about(NULL, about, sizeof about);
    if (reportsend_start(&a->report, about)) {
        while (reportsend_state(&a->report) == REPORT_ZIPPING) SDL_Delay(100);
        ReportState end = reportsend_state(&a->report);
        reportsend_reset(&a->report);   // (the thread has ended)
        SDL_SetAtomicInt(&a->report.state, end);
    }
    if (reportsend_state(&a->report) == REPORT_SAVED) {
        printf("REPORT SAVED %s  (this build uploads nothing; send the zip by hand)\n", a->report.zip);
        fflush(stdout);
        return SDL_APP_SUCCESS;
    }
    printf("REPORT FAILED: %s\n", a->report.error);
    fflush(stdout);
    return SDL_APP_FAILURE;
}

// --- the stage select over the select screen's grid ----------------------------------------------------------------------------

#define STAGE_IN_S 0.55F    // the pop-in: each tile a TV switching on (its squeeze opening over STAGE_POP_S, past full and back), its signal clear at its end
#define STAGE_POP_S 0.24F
#define STAGE_STAGGER_S 0.14F   // the tiles' starts, spread over this (left to right, then down): each tile's own pop is STAGE_IN_S less this
#define STAGE_FADE_S 0.12F  // the header and the tab bar (no TV) fade in over this
#define STAGE_OUT_S 0.20F   // B back to the character select: the same backwards, quicker
#define STAGE_AT 0.30F      // the select screen's flow is this close to empty when it starts
#define TAB_SWIPE_S 0.16F   // a tab swap (L / R, the tab bar): the tiles swipe across

static f32 ease_out3(f32 t)
{
    t = 1.0F - (t < 0.0F ? 0.0F : t > 1.0F ? 1.0F : t);
    return 1.0F - t * t * t;
}

// A pop `u` seconds into it, `len` seconds long: the picture's height `sy` (0 a line .. 1, about 1.1 at the overshoot) and the bad signal's
// strength (cssview_tv_tiles / _layer: whole for the first tenth of a second, clear at the end).
static void stage_pop(f32 u, f32 len, f32 *sy, f32 *amount)
{
    u = u < 0.0F ? 0.0F : u > len ? len : u;
    const f32 p = u / STAGE_POP_S > 1.0F ? 1.0F : u / STAGE_POP_S;
    const f32 c1 = 1.70158F, c3 = c1 + 1.0F, q = p - 1.0F;   // (ease out back: about 10% past full)
    *sy = 1.0F + c3 * q * q * q + c1 * q * q;
    f32 k = (u - 0.10F) / (len - 0.10F);
    k = k < 0.0F ? 0.0F : k > 1.0F ? 1.0F : k;
    *amount = 1.0F - k * k * (3.0F - 2.0F * k);
}

// `src` copied to `dst` from the screen's own background on (what the list holds before it is the select screen's, on the tick that opened
// it: not drawn), that background left out when the grid is behind it; the tiles (UI_GRP_RIGHT) moved `dx` sideways, and with `tiles_only`
// nothing else kept (the last tab's tiles swiping out).
static void stage_copy(UiDrawList *dst, const UiDrawList *src, bool grid_behind, f32 dx, bool tiles_only)
{
    s32 from = 0;
    for (s32 i = 0; i < src->count; i++)
        if (src->cmd[i].grp == UI_GRP_BACKDROP) {
            from = i;
            break;
        }
    dst->count = 0;
    for (s32 i = from; i < src->count; i++) {
        const UiCmd *sc = &src->cmd[i];
        if ((tiles_only && sc->grp != UI_GRP_RIGHT) || (grid_behind && sc->grp == UI_GRP_BACKDROP)) continue;
        UiCmd *c = &dst->cmd[dst->count++];
        *c = *sc;
        if (dx != 0.0F && c->grp == UI_GRP_RIGHT) {
            c->x += dx;
            if (c->kind == UI_CMD_LINE || c->kind == UI_CMD_TRI) c->w += dx;   // (a line's second end, a triangle's second and third)
            if (c->kind == UI_CMD_TRI) {
                f32 x2;
                memcpy(&x2, &c->arg[0], sizeof x2);
                x2 += dx;
                memcpy(&c->arg[0], &x2, sizeof x2);
            }
        }
    }
}

// The pop per tile (2026-12-20, the player: "for the stage select transition, do it on each box instead of a whole-screen effect"): the list
// cut where its tiles (UI_GRP_RIGHT) start and end; what comes before and after (the header, the tab bar, the cursor) drawn plainly, fading in
// over STAGE_FADE_S, and the tiles through cssview_tv_tiles, each on its own clock: started STAGE_STAGGER_S x its place across the grid later
// (left to right, then a little down), STAGE_IN_S - STAGE_STAGGER_S long. `dx`: the tiles' sideways offset (a tab swipe). False: not drawn.
static bool stage_tiles(App *a, const UiDrawList *dl, f32 t, f32 dx, u32 w, u32 h)
{
    for (s32 k = 0; k < 3; k++)
        if (!a->stage_part[k] && !(a->stage_part[k] = calloc(1, sizeof *a->stage_part[k]))) return false;
    s32 i0 = -1, i1 = -1;
    for (s32 i = 0; i < dl->count; i++)
        if (dl->cmd[i].grp == UI_GRP_RIGHT) i1 = i, i0 = i0 < 0 ? i : i0;
    if (i0 < 0) return false;
    const f32 u = t * STAGE_IN_S, fade = u / STAGE_FADE_S > 1.0F ? 1.0F : u / STAGE_FADE_S;
    for (s32 k = 0; k < 3; k++) a->stage_part[k]->count = 0;
    for (s32 i = 0; i < dl->count; i++) {
        UiDrawList *o = a->stage_part[i < i0 ? 0 : i <= i1 ? 1 : 2];
        UiCmd *c = &o->cmd[o->count++];
        *c = dl->cmd[i];
        if (i < i0 || i > i1) c->rgba = (c->rgba & 0x00FFFFFFu) | (u32)((f32)(c->rgba >> 24) * fade + 0.5F) << 24;
    }
    static f32 rect[4 * (SESSION_MAX_STAGES + 1)], sy[SESSION_MAX_STAGES + 1], amount[SESSION_MAX_STAGES + 1];
    f32 x0, y0, x1, y1;
    ui_render_visible(w, h, &x0, &y0, &x1, &y1);
    const f32 kx = (f32)w / (x1 - x0), ky = (f32)h / (y1 - y0);
    const s32 n = a->stage_nrect;
    for (s32 k = 0; k < n; k++) {
        const UiRect r = a->stage_rect[k];
        rect[4 * k] = (r.x + dx - x0) * kx, rect[4 * k + 1] = (r.y - y0) * ky, rect[4 * k + 2] = (r.x + r.w + dx - x0) * kx, rect[4 * k + 3] = (r.y + r.h - y0) * ky;
        f32 ax = (r.x + 0.5F * r.w) / UI_SPACE_W, ay = (r.y + 0.5F * r.h) / UI_SPACE_H;
        ax = ax < 0.0F ? 0.0F : ax > 1.0F ? 1.0F : ax, ay = ay < 0.0F ? 0.0F : ay > 1.0F ? 1.0F : ay;
        stage_pop(u - STAGE_STAGGER_S * (0.7F * ax + 0.3F * ay), STAGE_IN_S - STAGE_STAGGER_S, &sy[k], &amount[k]);
    }
    ui_render_draw(a->stage_part[0], w, h);
    if (!cssview_tv_tiles(a->stage_part[1], rect, sy, amount, n, w, h)) {
        ui_render_draw(a->stage_part[1], w, h);   // (can't be had, GL: plainly)
    }
    ui_render_draw(a->stage_part[2], w, h);
    return true;
}

// The list drawn: per tile (stage_tiles) while the pop runs (t < 1) over the grid; the classic layout through the TV as one
// (cssview_tv_layer); else plainly.
static void stage_draw(App *a, const UiDrawList *dl, f32 t, bool behind, f32 dx, u32 w, u32 h)
{
    if (behind && t < 1.0F) {
        if (a->stage_nrect > 0 && stage_tiles(a, dl, t, dx, w, h)) return;
        f32 sy, amount;
        stage_pop(t * STAGE_IN_S, STAGE_IN_S, &sy, &amount);
        if (cssview_tv_layer(dl, sy, amount, w, h)) return;
    }
    ui_render_draw(dl, w, h);
}

#define LOAD_IN_S 0.25F     // the hex stencil from the stage select to the loading text
#define REVEAL_HOLD_S 0.12F // the grid stays whole over the match this long, then
#define REVEAL_S 0.25F      // opens its holes, left to right (the stencil to the match)

static void load_text(UiDrawList *dl, u32 face, f32 y, f32 h, u32 col, const char *s)
{
    uidl_text_face(dl, face, (UI_SPACE_W - ui_text_w_face(face, s, h)) * 0.5F, y, h, col, s);
}

// The loading screen: what the session's own list showed in the stroke font (the stage, the players, who the room waits for) and this
// machine's side (models, programs) in the app's faces, over the grid and its background. `k`: 0..1 how much of it is shown.
static void loading_build(App *a, const FSession *s, bool plain, f32 k, UiDrawList *out)
{
    a->load_drawn = true;
    UiDrawList *const pdl = out;
    pdl->count = 0;
    if (plain) uidl_rect(pdl, 0.0F, 0.0F, UI_SPACE_W, UI_SPACE_H, ui_rgba(14, 14, 24, 255));
    const SessionContent *c = s->content;
    const MatchDesc *d = &s->st.desc;
    const u32 al = (u32)(255.0F * (k < 0.0F ? 0.0F : k > 1.0F ? 1.0F : k));
    char buf[96];
    load_text(pdl, UI_FACE_TITLE, 52.0F, 13.0F, ui_rgba(235, 235, 245, al), "LOADING");
    if (d->stage >= 0 && d->stage < c->nstages) {
        load_text(pdl, UI_FACE_BODY, 76.0F, 8.0F, ui_rgba(235, 235, 245, al), c->stages[d->stage].label);
        load_text(pdl, UI_FACE_BODY, 87.0F, 4.5F, ui_rgba(160, 165, 185, al), session_game_label(c->stages[d->stage].game));
    }
    s32 n = 0, at[SESSION_MAX_PLAYERS];
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
        if (d->slot[p].active) at[n++] = p;
    for (s32 i = 0; i < n; i++) {
        const s32 p = at[i];
        snprintf(buf, sizeof buf, "P%d  %s", (int)p + 1, session_slot_label(c, &d->slot[p]));
        const u32 pc = (ui_player_color(p) & 0x00FFFFFFu) | al << 24;
        const f32 cx = 0.5F * UI_SPACE_W + ((f32)i - 0.5F * (f32)(n - 1)) * 58.0F, th = 4.5F, tw = ui_text_w_face(UI_FACE_BODY, buf, th);
        uidl_text_face(pdl, UI_FACE_BODY, cx - 0.5F * tw, 104.0F, th, pc, buf);
    }
    buf[0] = 0;
    const u8 miss = fsession_barrier_missing(s);
    if (s->st.room.barrier && miss) {
        snprintf(buf, sizeof buf, "WAITING FOR");
        for (s32 p = 0; p < 8; p++)
            if ((miss >> p) & 1u) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), "  P%d", (int)p + 1);
    } else if (a->np && a->np->status[0] && s->st.timer <= 1) {
        snprintf(buf, sizeof buf, "%s", a->np->status);
    } else if (a->holding) {
        snprintf(buf, sizeof buf, "MODELS %u OF %u%s", a->load_done, a->load_total, a->load_assets ? "" : "   ASSETS");
    }
    if (buf[0]) load_text(pdl, UI_FACE_BODY, 124.0F, 4.5F, ui_rgba(240, 200, 90, al), buf);
}

static UiDrawList s_load_dl;
static void loading_draw(App *a, const FSession *s, bool css_view, f32 k, u32 w, u32 h)
{
    loading_build(a, s, !css_view, k, &s_load_dl);
    ui_render_draw(&s_load_dl, w, h);
}

// The stage select (the session's list) drawn over the grid view: its sides slide in once the select screen's flow is nearly empty;
// B back to the character select slides the last list out as the select screen flows in again.
static void stage_present(App *a, const FSession *s, bool css_view, u32 w, u32 h)
{
    if (!a->stage_dl) a->stage_dl = calloc(1, sizeof *a->stage_dl), a->stage_ghost = calloc(1, sizeof *a->stage_ghost);
    if (!a->stage_dl || !a->stage_ghost) {
        ui_render_draw(&s->dl, w, h);
        return;
    }
    const u64 now = SDL_GetTicksNS();
    const f32 dt = a->stage_ns ? (f32)((f64)(now - a->stage_ns) * 1e-9) : 0.0F;
    a->stage_ns = now;
    f32 step = dt < 0.0F ? 0.0F : dt > 0.05F ? 0.05F : dt;
    static f32 slow = -1.0F;   // dev: $SM_STAGE_SLOW=N runs the pop and the tab swipe N times slower (frame sequences: $SM_SHOT_SEQ)
    if (slow < 0.0F) slow = getenv("SM_STAGE_SLOW") && atof(getenv("SM_STAGE_SLOW")) >= 1.0 ? (f32)atof(getenv("SM_STAGE_SLOW")) : 1.0F;
    step /= slow;
    const bool in_stage = s->st.phase == SESSION_STAGE;
    const bool loading = s->st.phase == SESSION_LOADING;
    if (s->st.phase == SESSION_MATCH) {   // the reveal's frames: the view draws the loading text itself (cssview_stencil) and opens holes in it
        a->stage_was = false;
        if (!css_view) ui_render_draw(&s->dl, w, h);   // (the match's own list: the pause menu)
        return;
    }
    if (in_stage) {
        if (!a->stage_was && !a->stage_out) a->stage_t = 0.0F, a->tab_t = 1.0F;   // (a stage select that opens starts off: after a match, or a back-out cut short, it held whatever the last one left)
        const bool behind = css_view && cssview_behind_stage();
        if (!behind || (a->shot_path && !a->shot_live && !getenv("SM_SHOT_SEQ"))) a->stage_t = 1.0F;   // (no view under it: a plain screen; a screenshot run draws it in place)
        else if (cssview_progress() < STAGE_AT) a->stage_t += step / STAGE_IN_S;
        else a->stage_t -= step / STAGE_OUT_S;
        a->stage_t = a->stage_t < 0.0F ? 0.0F : a->stage_t > 1.0F ? 1.0F : a->stage_t;
        // a tab swap (the synced page changed): the last list's tiles swipe out, the new ones in from the other side
        const s32 tab = s->st.party.page;
        if (a->stage_was && tab != a->stage_tab && a->stage_ghost->count && (a->tab_ghost || (a->tab_ghost = calloc(1, sizeof *a->tab_ghost)))) {
            memcpy(a->tab_ghost->cmd, a->stage_ghost->cmd, (size_t)a->stage_ghost->count * sizeof a->stage_ghost->cmd[0]);
            a->tab_ghost->count = a->stage_ghost->count;
            a->tab_dir = tab > a->stage_tab ? 1 : -1, a->tab_t = 0.0F;
        }
        a->stage_tab = tab;
        if (a->tab_t < 1.0F) a->tab_t = (a->shot_path && !a->shot_live && !getenv("SM_SHOT_SEQ")) ? 1.0F : a->tab_t + step / TAB_SWIPE_S;
        memcpy(a->stage_ghost->cmd, s->dl.cmd, (size_t)s->dl.count * sizeof s->dl.cmd[0]);
        a->stage_ghost->count = s->dl.count;
        a->stage_was = true, a->stage_out = false;
        if (!a->stage_rect) a->stage_rect = calloc(SESSION_MAX_STAGES + 1, sizeof *a->stage_rect);
        a->stage_nrect = a->stage_rect ? stagesel_tile_rects(&s->st, s->content, a->stage_rect, SESSION_MAX_STAGES + 1) : 0;
        f32 dx = 0.0F;
        if (a->tab_t < 1.0F && a->tab_ghost) {
            const f32 e = ease_out3(a->tab_t), span = UI_SPACE_W + 40.0F;
            stage_copy(a->stage_dl, a->tab_ghost, behind, -(f32)a->tab_dir * e * span, true);
            ui_render_draw(a->stage_dl, w, h);
            dx = (f32)a->tab_dir * (1.0F - e) * span;
        }
        stage_copy(a->stage_dl, &s->dl, behind, dx, false);
        stage_draw(a, a->stage_dl, a->stage_t, behind, dx, w, h);
        a->load_t = 0.0F;
        return;
    }
    if (a->stage_was && s->st.phase == SESSION_CSS && css_view) a->stage_out = true;   // B: back to the select screen
    a->stage_was = false;
    if (a->stage_out) {
        a->stage_t -= step / STAGE_OUT_S;
        if (a->stage_t <= 0.0F) a->stage_t = 0.0F, a->stage_out = false;
        else {
            stage_copy(a->stage_dl, a->stage_ghost, true, 0.0F, false);
            stage_draw(a, a->stage_dl, a->stage_t, true, 0.0F, w, h);
        }
    }
    if (!in_stage && !a->stage_out) a->stage_t = 0.0F;
    if (loading) {   // the loading screen: the stage select's stencil to it runs in the view (render); once through, its text is plain on the grid
        a->load_was = css_view;
        if (!css_view || a->load_t >= 1.0F) loading_draw(a, s, css_view, 1.0F, w, h);
        return;
    }
    if (!css_view) ui_render_draw(&s->dl, w, h);
}

// What the shell asked for this frame.
static bool shell_act(App *a, ShellAction act)
{
    char err[256];
    switch (act) {
    case SHELL_ACT_PLAY_1P:
        themes_first(a, a->settings.theme[0] ? a->settings.theme : a->theme_cli);
        s_ladder.on = true, s_ladder.step = ladder_first;
        if (ladder_start(a, err, sizeof err)) shell_close(&a->shell);
        else s_ladder.on = false, shell_message(&a->shell, err);
        break;
    case SHELL_ACT_PLAY_LOCAL: {
        s_ladder.on = false;
        // (the room's background still being made ahead: the start waits for it, at most PLAY_HOLD_MS, so nothing comes in late over the hexes)
        static u64 hold_ns;
        if (!hold_ns) hold_ns = SDL_GetTicksNS();
        if ((!a->shot_path || a->shot_live) && !a->css_fallback && !gfx_backend_is_gl() && !shell_prewarm(a) && SDL_GetTicksNS() - hold_ns < PLAY_HOLD_MS * 1000000ull) {
            a->shell_action = SHELL_ACT_PLAY_LOCAL;   // (asked again next frame)
            break;
        }
        if (hold_ns && SDL_GetTicksNS() - hold_ns > 20000000ull)
            SDL_Log("play local: start held %.0f ms for the background", (double)(SDL_GetTicksNS() - hold_ns) * 1e-6);
        hold_ns = 0;
        a->play_ns = SDL_GetTicksNS();
        themes_first(a, a->settings.theme[0] ? a->settings.theme : a->theme_cli);
        SDL_Log("play local: theme content %.0f ms", (double)(SDL_GetTicksNS() - a->play_ns) * 1e-6);
        if (!a->menu_snap) a->menu_snap = malloc(sizeof *a->menu_snap);
        if (a->menu_snap) *a->menu_snap = a->shell;   // (the select screen appears over this)
        if (session_start_local(a, err, sizeof err)) shell_close(&a->shell), a->menu_snap_on = a->menu_snap != NULL;
        else shell_message(&a->shell, err);
        break;
    }
    case SHELL_ACT_CONNECT: {   // the online pages (shell_online.c): host a room here or join one by the host's address
        const ShellConnect *c = &a->shell.conn;
        NetplayConfig nc;
        memset(&nc, 0, sizeof nc);
        nc.mode = c->create ? NP_RELAY_HOST : NP_RELAY_JOIN;
        nc.relay = c->create ? NULL : c->server;
        nc.room = "-";   // (no code: the host's only room, by its address)
        nc.password = c->password;
        nc.slots = (u8)c->players;
        nc.wait = (u8)c->players;
        nc.delay = a->settings.host_delay ? a->settings.host_delay : NETPLAY_DELAY_AUTO;   // (a host's: the room's; a joiner's is not used)
        nc.drop_s = (u32)a->settings.host_drop_s;   // (the same: the host's drop timeout is the room's)
        if (c->create) {   // this app hosts the room
            nc.host_port = (u16)c->port;
            nc.max_specs = (u8)c->specs;
        }
        a->room_specs = c->create ? c->specs : -1;
        a->room_password = c->password[0] != 0;
        if (c->create) themes_first(a, a->settings.theme);   // the host picks the room's first theme
        if (session_start_net(a, &nc, err, sizeof err)) {
            if (!c->create) settings_join_used(&a->settings, c->server);
            if (!a->shot_path) settings_save(&a->settings);
            a->connecting = true;
            shell_message(&a->shell, "");
        } else {
            shell_fail(&a->shell, err);
        }
        break;
    }
    case SHELL_ACT_KICK:
        if (a->np && !netplay_kick(a->np, (u8)a->shell.kick_slot)) shell_message(&a->shell, "NOBODY THERE TO REMOVE");
        break;
    case SHELL_ACT_START_ROOM:
        if (a->np && !netplay_start_room(a->np)) shell_message(&a->shell, "THE ROOM CANNOT START YET: IT NEEDS TWO PLAYERS");
        break;
    case SHELL_ACT_DELAY:   // (the setting changed on the room screen; a room that has started keeps its agreed delay)
        if (a->np) netplay_set_delay(a->np, a->settings.host_delay ? a->settings.host_delay : NETPLAY_DELAY_AUTO);
        break;
    case SHELL_ACT_LEAVE: session_stop(a, a->np ? "you left the room" : NULL); break;
    case SHELL_ACT_SEAT: netplay_request_seat(a->np); break;
    case SHELL_ACT_NIGHT:   // (only the host's in a room; a local session's follows the setting too)
        if (a->np) netplay_request_night(a->np, a->shell.night_to);
        else if (a->local) a->settings.night = a->shell.night_to, a->shell.settings.dirty = true, a->night_req = a->shell.night_to ? 2 : 1;
        break;
    case SHELL_ACT_THEME:   // (only the host's in a room)
        if (a->shell.theme_to >= 0 && a->shell.theme_to < SHELL_ROT_MAX) {   // (a row: its content theme, rotation_view)
            const s32 ct = a->rot_map[a->shell.theme_to];
            if (a->np) netplay_request_theme(a->np, ct);
            else if (a->local && ct >= 0 && ct < 24) a->theme_req = (u8)(ct + 1);
        }
        break;
    case SHELL_ACT_REPORT_OPEN: {
        ReportState st = reportsend_state(&a->report);
        if (st != REPORT_ZIPPING) reportsend_plan(&a->report, a->log_dir);
        break;
    }
    case SHELL_ACT_REPORT_SEND: {
        ReportState st = reportsend_state(&a->report);
        if (st == REPORT_ZIPPING) break;   // (one at a time: the thread reads the plan)
        char about[1024];
        report_about(a, about, sizeof about);
        reportsend_plan(&a->report, a->log_dir);   // (what's there now: this run's log has grown)
        reportsend_start(&a->report, about);
        break;
    }
    case SHELL_ACT_REPORT_FOLDER: reportsend_open_folder(&a->report); break;
    case SHELL_ACT_IMPORT_REPORTS: reportsend_open_dir(importreport_dir()); break;
    case SHELL_ACT_QUIT: return false;
    default: break;
    }
    return true;
}

// The room ended (a failure, a refusal, the host left, a kick): back to the shell, saying why. A connection made from the
// online pages that never got to play goes back to the page it was made from, the reason shown there (shell_fail).
static void net_room_ended(App *a)
{
    if (!a->np || (a->np->phase != NP_FAILED && a->np->phase != NP_CLOSED)) return;
    char m[200];
    snprintf(m, sizeof m, "%s", a->np->status);
    const bool from_pages = a->connecting;
    session_stop(a, from_pages ? NULL : m);
    if (from_pages) shell_fail(&a->shell, m);
}

// The room screen's view (shell.h ShellRoomView): who is in and their round trips. A host reads its room's members (their
// addresses, how long since each was heard); everyone reads the session's streams once the room has started.
static void room_view_fill(App *a)
{
    ShellRoomView *v = &a->room_view;
    memset(v, 0, sizeof *v);
    Netplay *np = a->np;
    if (!np) return;
    v->hosting = np->hostrelay != NULL;
    v->port = netplay_host_port(np);
    v->dialed = np->relay ? np->dialed : NULL;
    v->password = a->room_password;
    v->specs_max = a->room_specs;
    v->cap = np->lanes ? np->lanes : np->cfg.slots;
    v->started = np->phase != NP_LOBBY;
    v->delay_host = np->cfg.mode == NP_RELAY_HOST;
    v->delay_agreed = np->delay_agreed || (np->watching && np->w.have_room && np->w.room.delay);
    if (v->delay_agreed) {
        v->delay = np->delay_agreed ? np->delay : np->w.room.delay;
        v->delay_auto = np->delay_agreed && np->delay_auto;
        v->delay_link_ms = np->delay_auto ? np->delay_link_ms : -1;
    }
    const bool live = np->phase == NP_PLAYING && !np->watching;
    const u64 now = netplay_now_ms();
    if (v->hosting) {
        HostRelayRoom r;
        if (hostrelay_rooms(np->hostrelay, &r, 1) < 1) return;
        v->can_start = !r.started && r.clients >= 2;
        v->cap = r.cap;
        if (!v->started) {   // the automatic delay the room would get now
            u16 worst;
            v->delay = netplay_delay_estimate(np, &worst);
            v->delay_link_ms = worst == HS_RTT_NONE ? -1 : (s32)worst;
        }
        NetplayLink nl[RELAY_MAX_SLOTS * RELAY_MAX_SLOTS / 2];
        const s32 nn = netplay_links(np, nl, (s32)(sizeof nl / sizeof nl[0]));
        for (s32 i = 0; i < nn && v->nlinks < (s32)(sizeof v->links / sizeof v->links[0]); i++) {
            if (nl[i].host_leg) continue;   // (on the players' rows: each one's round trip is the host leg)
            ShellRoomLink *l = &v->links[v->nlinks++];
            l->a = nl[i].a, l->b = nl[i].b;
            l->via_ms = nl[i].via_host_ms == RELAY_RTT_NONE ? -1 : nl[i].via_host_ms;
            l->direct_ms = nl[i].direct_ms == RELAY_RTT_NONE ? -1 : nl[i].direct_ms;
            l->direct_known = nl[i].direct_known;
        }
        for (s32 i = 0; i < r.nmembers && v->nmembers < SHELL_ROOM_MEMBERS; i++) {
            const HostRelayMember *hm = &r.members[i];
            ShellRoomMember *m = &v->m[v->nmembers++];
            m->spectator = hm->listener;
            m->slot = hm->listener ? hm->addr : hm->base;
            m->host = !hm->listener && hm->base == 0;
            m->me = m->host;   // (the host's own app holds lane 0 of the room it made)
            snprintf(m->where, sizeof m->where, "%s:%u", hm->ip, (unsigned)hm->port);
            m->heard_s = now >= hm->last_ms ? (f32)(now - hm->last_ms) / 1000.0F : 0.0F;
            m->ping_ms = m->jitter_ms = -1.0F;
            if (!m->host && hm->rtt_ms != RELAY_RTT_NONE) m->ping_ms = hm->rtt_ms;   // (its leg to this app)
            if (live && !hm->listener && hm->base < NET_MAX_STREAMS && np->st.ping_ms[hm->base] > 0.0F)
                m->ping_ms = np->st.ping_ms[hm->base], m->jitter_ms = np->st.jitter_ms[hm->base];
        }
        return;
    }
    if (!v->started) {   // a joiner still in the lobby: the host, and this machine once seated
        ShellRoomMember *h = &v->m[v->nmembers++];
        *h = (ShellRoomMember){ .slot = 0, .host = true, .ping_ms = -1.0F, .jitter_ms = -1.0F, .heard_s = -1.0F };
        if (relay_client_rtt(&np->rc) != RELAY_RTT_NONE) h->ping_ms = relay_client_rtt(&np->rc);   // (to the host's room)
        if (np->rc.state == RC_SEATED && np->rc.joined.base != 0)
            v->m[v->nmembers++] = (ShellRoomMember){ .slot = np->rc.joined.base, .me = true, .ping_ms = -1.0F, .jitter_ms = -1.0F, .heard_s = -1.0F };
        return;
    }
    for (s32 d = 0; d < np->streams && d < NET_MAX_STREAMS && v->nmembers < SHELL_ROOM_MEMBERS; d++) {
        if (np->gone_tick[d]) continue;
        ShellRoomMember *m = &v->m[v->nmembers++];
        *m = (ShellRoomMember){ .slot = d, .host = d == 0, .me = d == np->me, .ping_ms = -1.0F, .jitter_ms = -1.0F, .heard_s = -1.0F };
        if (live && d != np->me && np->st.ping_ms[d] > 0.0F) m->ping_ms = np->st.ping_ms[d], m->jitter_ms = np->st.jitter_ms[d];
    }
    if (np->watching && v->nmembers < SHELL_ROOM_MEMBERS)
        v->m[v->nmembers++] = (ShellRoomMember){ .slot = np->w.addr, .spectator = true, .me = true, .ping_ms = -1.0F, .jitter_ms = -1.0F, .heard_s = -1.0F };
}

// --- render ------------------------------------------------------------------------------------

// Canonical units per unit of the stage's game (GameModule.unit_scale: 1/30 SSB64, 1 Melee and Brawl).
static f32 stage_scale(const World *w)
{
    const MatchAssets *as = world_assets(w);
    const GameModule *g = as && as->stage_game ? as->games[as->stage_game] : NULL;
    return g ? sm_game_scale(as, as->stage_game, w->rules.xg_size) : 1.0F;   // (xgame.size)
}

// A split match's divide (research/crossgame.md §18.5): a thin line at the line, the band's edges fainter.
static void split_marker(const World *w, Vec2 cc, Vec2 ch)
{
    f32 l = w->split.line, b = w->split.band, y0 = cc.y - ch.y * 2.0F, y1 = cc.y + ch.y * 2.0F;
    ddraw_line((Vec2){ l, y0 }, (Vec2){ l, y1 }, dd_rgba(255, 255, 255, 200));
    ddraw_line((Vec2){ l - b, y0 }, (Vec2){ l - b, y1 }, dd_rgba(255, 255, 255, 50));
    ddraw_line((Vec2){ l + b, y0 }, (Vec2){ l + b, y1 }, dd_rgba(255, 255, 255, 50));
}

// --frames-out's video: ffmpeg reading raw RGBA frames of this size at 60 a second (opened on the first frame: the size is the drawn one).
static bool frames_pipe_frame(App *a, u32 w, u32 h, const void *px)
{
    static u32 pw, ph;
    if (!a->frames_pipe) {
        const char *ff = SDL_getenv("SM_FFMPEG");
        char cmd[1400];
        // ($SM_FRAMES_ENC: the encoder's arguments instead, e.g. "-c:v libx265 -crf 12 -pix_fmt yuv420p10le -tag:v hvc1" or ProRes for a .mov)
        const char *enc = SDL_getenv("SM_FRAMES_ENC");
        snprintf(cmd, sizeof cmd, "'%s' -hide_banner -loglevel error -y -f rawvideo -pix_fmt rgba -s %ux%u -r 60 -i - %s '%s'",
                 ff && ff[0] ? ff : "ffmpeg", (unsigned)w, (unsigned)h, enc && enc[0] ? enc : "-c:v libx264 -preset medium -crf 16 -pix_fmt yuv420p", a->frames_out);
        a->frames_pipe = popen(cmd, "w");
        if (!a->frames_pipe) {
            SDL_Log("--frames-out: ffmpeg didn't start");
            return false;
        }
        pw = w, ph = h;
        SDL_Log("--frames-out: %s, %ux%u at 60 fps", a->frames_out, (unsigned)w, (unsigned)h);
    }
    if (w != pw || h != ph) return false;   // (the window changed size: the video keeps its first)
    return fwrite(px, (size_t)w * 4, h, a->frames_pipe) == h;
}

static void capture(App *a, u32 w, u32 h, const char *path, u64 tick)
{
    if (a->frames_seq && !strcmp(path, "|")) {   // (--frames-out's video)
        u8 *px = malloc((size_t)w * h * 4);
        if (px && gfx_read_pixels(a->gfx, w, h, px)) {
            for (size_t i = 0; i < (size_t)w * h; i++) px[i * 4 + 3] = 255;
            if (frames_pipe_frame(a, w, h, px)) a->captured = true;
        }
        free(px);
        return;
    }
    SDL_Surface *surf = SDL_CreateSurface((int)w, (int)h, SDL_PIXELFORMAT_RGBA32);
    bool read = surf && gfx_read_pixels(a->gfx, w, h, surf->pixels);
    // The window shows the colour alone: materials leave all kinds of alpha in the framebuffer (a
    // GameCube TEV program's alpha output of 0 on an opaque draw), which image viewers would blend.
    for (size_t i = 0; read && i < (size_t)w * h; i++) ((u8 *)surf->pixels)[i * 4 + 3] = 255;
    if (read && SDL_SavePNG(surf, path))
        SDL_Log("screenshot: %s (%ux%u, tick %llu)", path, w, h, (unsigned long long)tick), a->captured = true;
    else
        SDL_Log("screenshot failed: %s", SDL_GetError());
    if (read && a->load_drawn) SDL_Log("screenshot: the loading screen's text is in this picture");
    SDL_DestroySurface(surf);
}

static void studio_open(App *a, const StudioArgs *args);

// A frame's work besides drawing: the importer's deliveries, the models' imports and uploads, a loading screen's
// effects and programs. Done also while the window can't be drawn into (render): a match's LOADING barrier waits for
// them (match_ready), and would otherwise wait until the window showed again.
// (stutter.h: time spent in a phase nested inside render(), taken off render's own share)
static u64 g_st_nested;

// The select motion a locked fighter plays (uiplayer.h UiPlayerMotionFn): the port's live sequence's, else its pose studio
// spec's (bakeport.h; costume 0).
static bool css_select_motion(void *u, s32 port, s32 game, const char *fighter, char *out, size_t n)
{
    App *a = u;
    const char *m = models_css_sequence_select(a->models, port, game);
    BakeSpec sp;
    if (!m && fighter && bakedart_spec(game, fighter, 0, &sp)) m = bake_seq_motion(&sp, game, BSEQ_SELECT);
    if (!m && fighter) {   // (no bakes: the specs' defaults, the fighter's own victory pose)
        static BakeSpecs none;
        sp = bake_spec_resolve(&none, game, fighter, 0);
        m = bake_seq_motion(&sp, game, BSEQ_SELECT);
    }
    if (!m || !m[0]) return false;
    snprintf(out, n, "%s", m);
    return true;
}

// The room's theme's [stage_mod] (stagemod.h: a weird theme's stage changes), while the theme is offered (a night-only one at
// night); NULL none. The session's own theme, so a headless run draws it too.
static const ThemeDef *room_theme_def(App *a, const FSession *s)
{
    if (!s || !s->content) return NULL;
    const SessionTheme *st = party_theme(&s->st, s->content);
    if (!st || !session_theme_offered(&s->st, s->content, s->st.party.theme)) return NULL;
    const Theme *t = theme_lib_find(&a->themes, st->id);
    return t ? &t->def : NULL;
}
static const ThemeStageMod *room_stage_mod(App *a, const FSession *s)
{
    const ThemeDef *d = room_theme_def(a, s);
    return d && d->stage_mod.on ? &d->stage_mod : NULL;
}

// A weird theme's sfx_pitch (theme.toml [stage_mod]): the games' sounds lower in a match on its set stage (the set stage or one of its
// stage_alt, as party_weird_stage picked it), the music left alone (app_audio_set_game_pitch). Each machine its own playing theme's; nothing synced.
static void game_pitch_sync(App *a, const FSession *s)
{
    f32 pitch = 1.0F;
    const ThemeStageMod *m = s && !look_pres(a) ? room_stage_mod(a, s) : NULL;
    static f32 dev = -1.0F;   // $SM_SFX_PITCH (dev, tools/test_app_sfx_pitch.py): the theme's value replaced on its set stage (1: off)
    if (dev < 0.0F) dev = getenv("SM_SFX_PITCH") ? (f32)atof(getenv("SM_SFX_PITCH")) : 0.0F;
    if (m && (m->sfx_pitch > 0.0F || dev > 0.0F)) {
        const SessionTheme *st = party_theme(&s->st, s->content);
        for (s32 k = 0; st && k < st->nset && k < THEME_MAX_SET; k++)
            if (st->set_stages[k] >= 0 && st->set_stages[k] == s->st.desc.stage) pitch = dev > 0.0F ? dev : m->sfx_pitch;
    }
    app_audio_set_game_pitch(a->audio, pitch);
}

// (the effects' stage hider: a silhouette stage's own ambient effects are left out, effects.h)
// The roster wall backdrop's figures (roster_spin.h): SSB64's, costume 0, by the models' own call.
static bool roster_figure(void *ctx, s32 game, s32 kind, f32 frames, f32 aspect, f32 height, const RosterSpinPlace *at, s32 n)
{
    return game == MGAME_SSB64 && models_draw_ssb64_roster(ctx, kind, 0, frames, aspect, height, at, n);
}

static bool roster_height(void *ctx, s32 game, s32 kind, f32 *h)
{
    return game == MGAME_SSB64 && models_ssb64_roster_height(ctx, kind, 0, h);
}

// The trophy galleries' Final Destination background (backdrop_stagebg.h), by the models' own call.
static bool stage_bg_figure(void *ctx, s32 game, f32 frames, f32 aspect) { return models_draw_stage_bg(ctx, game, frames, aspect); }

static bool stage_fx_hidden(const FSession *s)
{
    return s_app.settings.gfx_simple || stagemod_silhouette(room_stage_mod(&s_app, s));   // (SIMPLE graphics: no stage effects either)
}

static void frame_work(App *a, FSession *s)
{
    u64 st_t0 = SDL_GetTicksNS();
    // where a long one went (logged past 250 ms): models_frame, the theme's props, the importer's deliveries, the uploads, the rest
    u64 st_mark[5] = { 0 };
    models_set_portraits(a->models, a->settings.portrait_effect, a->settings.portrait_game_art);
    cssview_set_portrait_style(a->settings.portrait_style, a->settings.portrait_light);
    models_frame(a->models, s ? s : posestudio_models_session());   // (the pose studio's: its mod fighters' files)
    for (s32 p = 0; p < 8 && a->audio; p++)   // victory_start = "after_call": a lock-in's select motion waits for its victory sounds' shift
        models_css_select_delay(a->models, p, uiplayer_select_delay(app_audio_ui(a->audio), p), uiplayer_victory_after_call(app_audio_ui(a->audio)));
    st_mark[0] = SDL_GetTicksNS();
    if (!skinstudio_is_open()) {   // the room theme's costume rules (FRONTEND §3.18): presentation only (the studio sets its own)
        const ThemeDef *td = themeplay_def(app_audio_theme(a->audio));
        models_set_costume_theme(a->models, td ? td->costume : NULL, td ? td->ncostume : 0);
        // the suits and the glasses (suitdraw.h): the playing theme's props, else the room's first theme's (no audio: a headless run)
        const Theme *rt = !td && a->tset ? theme_lib_find(&a->themes, a->tset->first) : NULL;
        const ThemeDef *pd = td ? td : rt ? &rt->def : NULL;
        char tfolder[512] = "";
        if (td) themeplay_folder(app_audio_theme(a->audio), tfolder, sizeof tfolder);
        else if (rt) snprintf(tfolder, sizeof tfolder, "%s", rt->dir);
        suitdraw_set_wide(pd ? pd->wide : 0);
        suitdraw_set_props(pd ? pd->props : NULL, pd ? pd->nprops : 0, tfolder);
        snprintf(a->ts_costume, sizeof a->ts_costume, "%s", td ? td->name : "-");
        snprintf(a->ts_props, sizeof a->ts_props, "%s", pd ? pd->name : "-");
    }
    suitdraw_pump();
    st_mark[1] = SDL_GetTicksNS();
    if (a->imp) {
        // Deliver what the importer finished, prefetch what the select screen will want, then upload
        // within the frame's budget (models.h).
        importer_pump(a->imp, 10, 0.0);
        st_mark[2] = SDL_GetTicksNS();
        models_prefetch(a->models, s);
        if (s && s->st.phase == SESSION_CSS && a->perf_knobs.prefetch && !a->no_prefetch) {
            const MenuState *ms = &s->st.menus;
            bool any = false, all = true;
            for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
                if (ms->active[p]) any = true, all &= ms->ready[p] != 0;
            if (any && all && !css_mixed(ms, s->content)) {   // everyone locked in: the match's assets too
                MatchDesc d = fsession_desc_from_menus(s);
                MatchKey k = fsession_match_key(s->content, &d);
                fsession_key_enemies(s, &d, k.enemies);
                k.boss = s->boss_kind;
                if (d.stage >= 0) asset_cache_want(&a->cache, &k, true);
            }
        }
        st_mark[3] = SDL_GetTicksNS();
        models_pump(a->models, 3.0);
    }
    st_mark[4] = SDL_GetTicksNS();
    challenger_frame(a->imp, s);   // (a special event the stage select offers: its screen loads ahead)
    // The uploaded models' programs (mesh.h): a loading screen builds them in bulk; elsewhere mesh_draw's one a frame
    // (a match's new materials, its effects', wait for the next loading screen: a build would miss a frame)
    if (s && s->st.phase == SESSION_LOADING) {
        // the match's effects built now (their models' programs with the rest), not at its first frame
        app_effects_tick(a->effects, s, a->np ? (a->np->last_confirmed_tick ? a->np->last_confirmed_tick - 1 : 0) : s->st.tick - mlgdir_fx_shift(s));
        mesh_programs_pump(10.0);
    }
    mesh_programs_defer(s && s->st.phase == SESSION_MATCH && !a->shot_path);
    {   // (the background preparation, paused while a match loads and runs)
        const bool busy = s && (s->st.phase == SESSION_LOADING || s->st.phase == SESSION_MATCH);
        if (s && s->content && s->st.phase == SESSION_CSS) {   // the fighter a player rests on: its programs first
            const MenuState *ms = &s->st.menus;
            for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
                if (!ms->active[p] || ms->ready[p] || !(ms->hover >> p & 1u) || ms->pick[p] < 0) continue;
                const s32 e = css_pick_entry(ms, s->content, p);
                if (e >= 0) shaderjob_hover(s->content->roster[e].game, s->content->roster[e].kind, ms->costume[p] < 0 ? 0 : ms->costume[p]);
                break;
            }
        }
        shaderjob_frame(busy);
        gameprep_set_content(&a->content, a->settings.portrait_style == PORTRAIT_STYLE_BAKED);
        gameprep_frame(busy);
        storage_frame(busy);   // (the storage page's deletions, and a moving portrait size settled)
    }
    if (a->imp) {   // the main thread takes importer domain locks only inside one call: one still held now was never released
        u32 held = importer_main_held(a->imp);
        if (held && held != a->lock_leak_logged) {
            SDL_Log("importer: BUG: the main thread still holds the domain lock(s) %04x between frames (a leaked lock: importer jobs of those games never run)", (unsigned)held);
            a->lock_leak_logged = held;
        }
    }
    u64 st_ns = SDL_GetTicksNS() - st_t0;
    if (st_ns > 250000000ull) {
        u64 prev = st_t0, ms[6];
        for (int i = 0; i < 5; i++) {
            u64 m = st_mark[i] ? st_mark[i] : prev;
            ms[i] = m - prev, prev = m;
        }
        ms[5] = st_t0 + st_ns - prev;
        SDL_Log("stutter: the asset work's %.0f ms: models_frame %.0f, theme props %.0f, importer deliveries %.0f, prefetch %.0f, "
                "uploads %.0f, the rest (programs, effects) %.0f", (double)st_ns * 1e-6, ms[0] * 1e-6, ms[1] * 1e-6, ms[2] * 1e-6,
                ms[3] * 1e-6, ms[4] * 1e-6, ms[5] * 1e-6);
    }
    stutter_phase(ST_ASSETS, st_ns);
    g_st_nested += st_ns;
    if (st_ns > 4000000ull) stutter_note("asset work (importer deliveries, model uploads, program builds)", (double)st_ns * 1e-6);
    {   // the main thread's waits for a game's lock another thread held (an import job, the victory extraction) since the last frame
        static const char *const kDom[SM_GAME_COUNT] = { [SM_GAME_SSB64] = "SSB64's", [SM_GAME_MELEE] = "Melee's", [SM_GAME_BRAWL] = "Brawl's",
                                                          [SM_GAME_SM4SH] = "Smash 4's", [SM_GAME_ULTIMATE] = "Ultimate's" };
        static char what[96];
        s32 dom = -1;
        const f64 waited = importer_main_waited(&dom);
        if (waited > 4.0) {
            snprintf(what, sizeof what, "waiting for %s lock (another thread reading the game)", dom > SM_GAME_NONE && dom < SM_GAME_COUNT ? kDom[dom] : "a shared");
            stutter_note(what, waited);
        }
    }
}

// The cover file of the shell's current song (songart_draw_at asks only for a cover it has not cached).
static bool cover_path(void *user, char *path, size_t n)
{
    App *a = user;
    if (a->cover.kind == 1) {
        const Theme *t = theme_lib_find(&a->themes, a->cover.theme);
        return t && theme_file_path(t, a->cover.file, path, n);
    }
    if (a->cover.kind == 3) return snprintf(path, n, "%s", a->cover.path) < (int)n;
    return a->cover.kind == 2 && a->songs && theme_songlib_track_art(a->songs, a->cover.game, a->cover.track, path, n);
}

// The shell's background (flag.c: the default Flag theme's torn banner, shattered disc or scattered keys), under the shell while
// there is no session. Always the Flag theme's, whatever theme the room will start on (research/ui/ship_plan.md "High-level UI"):
// a theme's own backdrop (themebd.h) belongs to its room's select screens. Drawn into the screen's open pass. The mouse stirs it
// (flag_mouse); a screenshot holds it at one instant.
// $SM_FLOW_DEBUG=1 (development, tools/flow_check.py): the screens the select screen's transitions open over or onto (the shell, the main
// menu's snapshot under the appearing hexes, the victory screen's) are pure white, and the view's background pure black (cssview.c), so a
// capture's pixel counts give each frame's share of old and new screen
static bool flow_debug(void)
{
    static s32 v = -1;
    if (v < 0) v = SDL_getenv("SM_FLOW_DEBUG") && SDL_getenv("SM_FLOW_DEBUG")[0] && SDL_getenv("SM_FLOW_DEBUG")[0] != '0';
    return v == 1;
}
static void flow_debug_white(u32 w, u32 h)
{
    static UiDrawList dl;
    f32 x0, y0, x1, y1;
    ui_render_visible(w, h, &x0, &y0, &x1, &y1);
    dl.count = 0;
    uidl_rect(&dl, x0 - 1.0F, y0 - 1.0F, x1 - x0 + 2.0F, y1 - y0 + 2.0F, 0xFFFFFFFFu);
    ui_render_draw(&dl, w, h);
}

static void theme_backdrop(App *a, u32 w, u32 h)
{
    float mx = 0, my = 0;
    int ww = 1, wh = 1;
    SDL_GetMouseState(&mx, &my);
    SDL_GetWindowSize(a->win, &ww, &wh);
    const bool present = (SDL_GetWindowFlags(a->win) & SDL_WINDOW_MOUSE_FOCUS) != 0 && !a->shot_path;
    const u64 now = SDL_GetTicksNS();
    static u64 last_ns;
    const f32 dt = last_ns && !a->shot_path ? (f32)((f64)(now - last_ns) * 1e-9) : 0.016F;
    last_ns = now;
    flag_mouse(2.0F * mx / (f32)ww - 1.0F, 1.0F - 2.0F * my / (f32)wh, present, dt);
    flag_draw(a->shot_path ? 10.0F : (f32)((f64)now * 1e-9), w, h);
    if (flow_debug()) flow_debug_white(w, h);   // (drawn as always, then covered)
}

// The background the next room will open on (the setting's theme; none named: the default one's), as cssview_prewarm wants it: a preset or game
// backdrop name, "" for a theme whose background is an image or video.
static const char *next_room_bg(App *a)
{
    const Theme *t = theme_lib_find(&a->themes, theme_lib_named(&a->themes, a->settings.theme));
    if (!t) return kThemeBgNames[THEME_BG_DEFAULT];
    if (t->def.bg >= THEME_BG_COUNT || t->def.bg == THEME_BG_IMAGE) return "";
    return strchr(t->def.background, '@') ? t->def.background : kThemeBgNames[t->def.bg];   // (a look: "brawl_css@brawl_dark_navy")
}

// While the shell is all there is: the next room's background made ahead (cssview_prewarm), once (again when the setting's theme changes).
// PLAY LOCAL holds its start for it (shell_act), so the hexes open over a finished background.
static bool shell_prewarm(App *a)
{
    static char done[64];
    const char *bg = next_room_bg(a);
    if (!strcmp(done, bg)) return true;
    static u64 t0;
    if (!t0) t0 = SDL_GetTicksNS();
    if (!cssview_prewarm(bg)) return false;
    SDL_Log("prewarm: the next room's background (%s) ready %.0f ms after the shell began asking", bg[0] ? bg : "image or video", (double)(SDL_GetTicksNS() - t0) * 1e-6);
    if (!done[0] && !done[1]) loadtrace_mark("room background made ahead");   // (the first time: the load trace's)
    t0 = 0;
    snprintf(done, sizeof done, "%s", bg);
    return true;
}

// The shell's menu music (audio.h app_audio_menu_music): asked for while the shell is all there is (no session, no room, no studio
// over it): the shell's own songs when this machine has them (shellsong.h), else one of the installed games' menu tracks (the library's
// open ones). $SM_MENU_MUSIC=0 turns it off (development). Also where the shell's background is drawn (below).
static void shell_menu_music(App *a)
{
    static u32 rev = ~0u, games;
    if (library_revision() != rev) {
        rev = library_revision();
        LibraryEntry le[LIBRARY_MAX];
        const s32 n = library_list(le, LIBRARY_MAX);
        games = 0;
        for (s32 i = 0; i < n; i++)
            if (le[i].state == LIB_READY && le[i].game >= 0 && le[i].game < MGAME_COUNT) games |= 1u << le[i].game;
    }
    // The shell's background (flag.h flag_bg_roll): drawn once each time the shell becomes all there is (launch, back from a session or a room).
    static bool was_shell;
    const bool is_shell = !app_session(a) && !a->np && a->shell.open;
    if (is_shell && !was_shell) {
        flag_bg_roll(!a->headless && games);   // (no game to play yet: always the plain banner, mode 0)
        SDL_Log("shell: background mode %d (%s)", (int)flag_bg_mode(), games ? "games available" : "no game imported");
    }
    was_shell = is_shell;
    const char *off = SDL_getenv("SM_MENU_MUSIC");
    app_audio_menu_data(a->audio, a->shell.open && a->shell.screen == SHELL_CHARACTERS);
    app_audio_menu_music(a->audio, !app_session(a) && !a->np && !studio_up() && a->shell.open && !(off && !strcmp(off, "0")), games,
                         a->settings.night);
}

// --- attribution cards (credits.h) -------------------------------------------------------------------------------------------

// The current theme's [[credit]] table, kept pushed while that theme is current: in a session the room's (the theme player's), else the
// one the settings name. Presentation only: a changed theme swaps the cards, nothing reaches the session.
static void credits_theme_sync(App *a, const FSession *s)
{
    static u64 cur = ~0ull;
    u64 id = s && a->audio ? themeplay_theme_id(app_audio_theme(a->audio)) : theme_lib_named(&a->themes, a->settings.theme);
    if (id == cur) return;
    cur = id;
    s_credit_theme = id;
    const Theme *t = id ? theme_lib_find(&a->themes, id) : NULL;
    if (t && t->def.ncredit) credit_theme_set(t->dir, t->def.credit, t->def.ncredit);
    else credit_theme_clear();
}

// The song heard now as the "music" card: its title and artist, and where known its source link and credit line (the shell's own song:
// data/menu_music.txt's info line; a game track or a theme's library song: songs.toml's url and credit). No song, no card.
static void credits_now_card(App *a, const SessionSong *song, bool have)
{
    if (!have || !song->title[0]) {
        credit_remove("music", "now");
        return;
    }
    CreditCard c;
    memset(&c, 0, sizeof c);
    ShellSongInfo si;
    if (a->audio && app_audio_menu_song(a->audio, &si)) {   // (in a room too: a theme without music of its own keeps the shell's song)
        snprintf(c.title, sizeof c.title, "%s", si.title);
        snprintf(c.artist, sizeof c.artist, "%s", si.artist);
        if (si.url[0]) snprintf(c.url[c.nurl++], CREDIT_URL, "%s", si.url);
        snprintf(c.licence, sizeof c.licence, "%s", si.licence);
        char art[4400];
        if (app_audio_menu_song_art(a->audio, art, sizeof art) && strlen(art) < sizeof c.image) snprintf(c.image, sizeof c.image, "%s", art);   // (the card's picture: the display's cover)
    } else {
        const char *gk, *gid;
        bool found = false;
        if (a->songs && a->audio && app_audio_game_music(a->audio, &gk, &gid))
            for (s32 g = 0; g < MGAME_COUNT && !found; g++)
                if (!strcmp(kManifestGameKeys[g], gk)) found = theme_songlib_track_credit(a->songs, g, gid, &c);
        if (!found && a->songs) found = theme_songlib_song_credit(a->songs, song->title, song->artist, &c);
        if (!c.title[0]) snprintf(c.title, sizeof c.title, "%s", song->title);
        if (!c.artist[0]) snprintf(c.artist, sizeof c.artist, "%s", song->artist);
    }
    c.now = true;
    credit_push("music", "now", &c);
}


// The night victory screen's song when it is a library song (nightpool.h "song:<id>": the victory songs, tools/music/import_victory_songs.py, and
// the night bumps): its title and artist for the music display and its card (songs.toml's url and credit line, its art as the thumbnail),
// while the screen plays it. False otherwise (the caller's own song and card stand).
static bool night_jingle_card(const FSession *s, SessionSong *song, CreditCard *c)
{
    char ref[NIGHT_NAME_MAX], path[1300];
    if (!s || s->st.phase != SESSION_RESULTS || !session_night(&s->st) || !nightpool_jingle_ref(ref, sizeof ref, path, sizeof path)) return false;
    const SongLibSong *so = nightpool_jingle_song(ref);
    if (!so || !so->title[0]) return false;
    memset(song, 0, sizeof *song);
    snprintf(song->title, sizeof song->title, "%s", so->title);
    snprintf(song->artist, sizeof song->artist, "%s", so->artist);
    song->art = -1;
    memset(c, 0, sizeof *c);
    snprintf(c->title, sizeof c->title, "%s", so->title);
    snprintf(c->artist, sizeof c->artist, "%s", so->artist);
    if (so->url[0]) snprintf(c->url[c->nurl++], CREDIT_URL, "%s", so->url);
    if (so->credit[0]) snprintf(c->lines[c->nlines++], CREDIT_LINE, "%s", so->credit);
    char art[1300];
    if (nightpool_song_art_path(ref, art, sizeof art) && strlen(art) < sizeof c->image) snprintf(c->image, sizeof c->image, "%s", art);
    c->now = true;
    return true;
}

// The Random button's TV channel (tvchan.h, FRONTEND §3.13 "The TV"): whether a local cursor rests on the button goes to the audio (which
// owns the channel and crossfades the music with its sound), the clip's picture goes to the button, and while the sound is coming in the
// clip is a card over the music display ("tv", "now": its title and uploader, a link to the video), taken away when the cursor leaves.
// Once a frame, before app_audio_frame (the card is the audio's last frame's: one frame behind). Presentation only, local.
static void tv_sync(App *a, const FSession *s)
{
    if (!a->audio) return;
    bool hover = false;
    if (s && s->st.phase == SESSION_CSS) {
        const MenuState *m = &s->st.menus;
        const u8 local = a->np ? (a->np->me >= 0 && a->np->me < 8 ? (u8)(1u << a->np->me) : 0) : 0x0F;
        for (s32 p = 0; p < UI_MAX_PLAYERS; p++)
            if (m->active[p] && (local >> p & 1u) && !css_is_cpu(m, p) && (m->rnd_hover >> p & 1u)) hover = true;
    }
    app_audio_tv_hover(a->audio, hover);
    css_random_set_tv(app_audio_tv_video(a->audio), app_audio_tv_live(a->audio));
    static const TvItem *shown;
    const TvItem *it = hover ? app_audio_tv_card(a->audio) : NULL;
    if (it == shown) return;
    shown = it;
    if (!it) {
        credit_remove("tv", "now");
        return;
    }
    CreditCard c;
    memset(&c, 0, sizeof c);
    snprintf(c.title, sizeof c.title, "%s", it->title);
    snprintf(c.artist, sizeof c.artist, "%s", it->uploader);
    snprintf(c.url[c.nurl++], CREDIT_URL, "%s", it->url);
    snprintf(c.notes, sizeof c.notes, "%s", strlen(it->title) >= sizeof c.title ? it->title : "On the Random button's TV.");   // (the whole title where the card's is cut)
    credit_push("tv", "now", &c);
}

// The WEEB TRASH theme's pictures on the select screen (weebart.h): each one a player's box shows is a card over the screen (owner "weeb", the
// character's tag the id: a character in two boxes is one card), taken away when no box shows it. Local presentation, like the TV's.
static void weeb_art_sync(bool css_view)
{
    static char shown[CREDIT_MAX][CREDIT_ID];
    static s32 nshown;
    const WeebArt *now[16];
    const s32 n = css_view && weebart_count() ? cssview_art_shown(now, 16) : 0;
    char keep[16][CREDIT_ID];
    for (s32 i = 0; i < n; i++) snprintf(keep[i], sizeof keep[i], "%s", now[i]->tag);
    for (s32 j = 0; j < nshown; j++) {   // (the cards of pictures no longer shown)
        bool still = false;
        for (s32 i = 0; i < n; i++) still |= !strcmp(keep[i], shown[j]);
        if (!still) credit_remove("weeb", shown[j]);
    }
    for (s32 i = 0; i < n; i++) {   // (a box's picture new this frame: logged, so a capture can be matched to the shirt's: "suitdraw: ... shirt of")
        bool was = false;
        for (s32 j = 0; j < nshown; j++) was |= !strcmp(keep[i], shown[j]);
        if (!was) SDL_Log("weeb box: %s %s costume %d: %s (mal %ld)", kManifestGameKeys[now[i]->game], now[i]->fighter, now[i]->costume, now[i]->character, now[i]->mal);
    }
    nshown = 0;
    for (s32 i = 0; i < n && nshown < CREDIT_MAX; i++) {
        CreditCard c;
        weebart_card(now[i], &c);
        credit_push("weeb", keep[i], &c);
        snprintf(shown[nshown++], sizeof shown[0], "%s", keep[i]);
    }
}

static u64 s_credit_thumb_key;
static bool credit_thumb_path(void *user, char *path, size_t n)
{
    (void)user;
    return credit_image_path(s_credit_thumb_key, path, n);
}

// SDL_OpenURL is the one place a card's link opens, and only on a player's click or select (shellcredits.c). A screenshot run or a
// headless one installs no opener: nothing launches a browser from a test.
static bool credit_open_sdl(const char *url) { return SDL_OpenURL(url); }

// The shell's song card while the menu music plays (no session): its track's title from the song library, else its id.
static void shell_menu_song(App *a, SessionSong *song, bool *have)
{
    const char *gk, *gid;
    ShellSongInfo si;
    if (!*have && a->audio && app_audio_menu_song(a->audio, &si)) {   // the shell's own song: its info line's title and artist
        memset(song, 0, sizeof *song);
        song->art = -1;
        snprintf(song->title, sizeof song->title, "%s", si.title);
        snprintf(song->artist, sizeof song->artist, "%s", si.artist);
        for (char *c = song->title; *c; c++) *c = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);   // (the UI's type is capitals)
        for (char *c = song->artist; *c; c++) *c = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
        *have = true;
        if (app_audio_menu_song_art(a->audio, a->cover.path, sizeof a->cover.path)) {   // its album art beside it (shellsong.h): the display's cover
            a->cover.kind = 3;
            a->cover.key = sm_hash64(a->cover.path, strlen(a->cover.path), 0x41525433ull);
        }
        return;
    }
    if (*have || app_session(a) || !a->audio || !app_audio_game_music(a->audio, &gk, &gid)) return;
    for (s32 g = 0; g < MGAME_COUNT && !*have; g++)
        if (!strcmp(kManifestGameKeys[g], gk)) {
            if (!a->songs || !theme_songlib_track(a->songs, g, gid, song)) {
                snprintf(song->title, sizeof song->title, "%s", gid);
                snprintf(song->artist, sizeof song->artist, "%s", kManifestGameKeys[g]);
            }
            for (char *c = song->title; *c; c++) *c = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);   // (the UI's type is capitals)
            for (char *c = song->artist; *c; c++) *c = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
            *have = true;
        }
}

// The shell's look from the theme (what the mockup's main set each frame): colours, wisp buttons, the label.
static void theme_shell_style(Shell *sh)
{
    const FlagParams *p = flag_params();
    *shell_colors() = p->ui;
    sh->wisp = p->btn_wisp;
    sh->wisp_fill = p->btn_fill;
    sh->label_alpha = p->label_alpha;
    sh->label_size = p->label_size;
    sh->wisp_shade = p->btn_shade;
    sh->wisp_shadow = p->btn_shadow;
    sh->wisp_cut = p->btn_cut;
    const f32 k = 0.7F;   // the backing under a button: a deep shade of the background
    sh->wisp_back = ((u32)(p->bg[0] * k * 255.0F) << 16) | ((u32)(p->bg[1] * k * 255.0F) << 8) | (u32)(p->bg[2] * k * 255.0F);
}

// Can the select screen appear through the hex stencil here (the view is up: SDL_GPU, the hex layout)?
static bool appear_can(const App *a, const FSession *s)
{
    return s && !a->css_fallback && !gfx_backend_is_gl() && s->content->css.ok && !s->content->css.poster && !s->content->css.profile && (!a->shot_path || a->shot_live || getenv("SM_SHOT_SEQ"));
}

// $SM_WORLD_FEED (world_feed_run): the feed's tick being drawn (-1: no feed) and its camera ($SM_MATCH_CAMERA_FILE's line for it, an
// SM_MATCH_CAMERA string; empty: none). Capture tooling only.
static struct { s64 tick; char cam[192]; } s_feed = { -1, "" };

// The rhythm fights' planners (the --rhythm-fight conductor, the Rhythm Game's) plan while the frame waits for the display: the swap and
// the swapchain image run none of the engine's code (rhythmfight_idle_begin).
static void rf_idle(App *a, bool on)
{
    RhythmFight *const r[2] = { a->rf, a->rhg.rf };
    for (s32 i = 0; i < 2; i++) {   // (one at a time: two planners' sims never step at once)
        if (!r[i]) continue;
        if (!on) rhythmfight_idle_end(r[i]);
        else if (rhythmfight_idle_begin(r[i])) break;
    }
}

// The quality (perfgov.h): the game of a live match being drawn (its stage's: MGAME_*), or -1 (the menus, loading, a paused match,
// the results, the studios' matches).
static s32 perf_match_game(const App *a, const FSession *s, bool not_live)
{
    if (not_live || !s || s->st.phase != SESSION_MATCH || s->st.menus.paused || a->insp.paused || a->pt_paused || a->rewinding || look_pres(a) ||
        vs_unseen(a) || !s->content)
        return -1;
    const s32 si = s->st.desc.stage;
    return si >= 0 && si < s->content->nstages ? (s32)s->content->stages[si].game : -1;
}

// A frame where a change of quality won't pop in the middle of a hit: no player hit within its hitlag and a few ticks, no close-up.
static bool perf_safe(const FSession *s)
{
    if (!s || s->st.phase != SESSION_MATCH) return true;
    if (s->st.closeup || s->st.cine_end) return false;
    const u32 t = s->sim.world.tick;
    for (int p = 0; p < SESSION_MAX_PLAYERS; p++)
        if (s->st.hit_tick[p] && t < s->st.hit_tick[p] + (u32)s->st.hit_stop[p] + 6u) return false;
    return true;
}

// This frame's knobs, for the renderers that read them (the scene's scale is read by the match's draw).
static void perf_knobs_apply(App *a, s32 game)
{
    a->perf_knobs = perfgov_knobs(&a->settings, game);
    if (a->settings.gfx_simple) a->perf_knobs.shadows = PERF_SHADOWS_OFF, a->perf_knobs.bloom = false;   // (SIMPLE graphics: simplegfx.h)
    models_set_shadow_quality(a->perf_knobs.shadows);
    models_set_lazy_stage(a->settings.gfx_simple);   // (SIMPLE: the stage's models are never drawn; their programs aren't built at the load)
    const bool pf = a->perf_knobs.prefetch && !a->no_prefetch;
    if (a->models && (s32)pf != a->perf_prefetch) {
        models_set_budget(a->models, (size_t)a->settings.model_cache_mb << 20, pf);
        a->perf_prefetch = pf;
    }
}

// The gpu backend's device was lost (a GPU hang or reset: gfx_gpu.h; nothing more is sent to it): remembered in the settings, so the
// next default start on this renderer draws with GL (settings.h gpu_lost), even from a capture run (it is a fact about the machine).
// True once lost: the app quits (app_iterate). The synchronous capture loops (headless shots) call render() and never return to
// app_iterate: they exit here at once, with status 3.
static bool gpu_lost_check(App *a)
{
    static bool noted;
    const char *why = a->gfx ? gfx_device_lost() : NULL;
    if (!why) return false;
    if (!noted) {
        noted = true;
        snprintf(a->settings.gpu_lost, sizeof a->settings.gpu_lost, "%s", perfgl_renderer());
        LocalSettings t;   // (the file as it is, this one field changed: a capture run's own settings are the defaults, never written)
        settings_load(&t);
        snprintf(t.gpu_lost, sizeof t.gpu_lost, "%s", a->settings.gpu_lost);
        settings_save(&t);
        SDL_Log("gfx: quitting: the gpu device is lost (%s). Remembered in the settings (gfx.gpu_lost=%s): the next start uses GL", why,
                a->settings.gpu_lost);
    }
    if (a->headless) {
        fflush(stdout);
        exit(3);
    }
    return true;
}

// The Rhythm Game's song covers (UI_IMG_APP_PIC(track), rhgame_ui.c; rhgame.h rhg_track_art): this machine's files through the shared
// cover cache (songart.h), decoded on a thread (in place for a screenshot), so a spin never waits for one.
static u64 rhg_art_key(const RhgTrack *t) { return t->art_path[0] ? sm_hash64(t->art_path, strlen(t->art_path), 0x52484731ull) : 0; }
static const char *s_rhg_art_path;
static bool rhg_art_path(void *user, char *path, size_t n)
{
    (void)user;
    return s_rhg_art_path && snprintf(path, n, "%s", s_rhg_art_path) < (int)n;
}
static struct MeshImage *rhg_pic(void *user, u32 n)   // (the UI's image hook, inside a draw: what is cached only)
{
    App *a = user;
    const RhgTrackList *l = a->rhg.tracks;
    return a->sart && l && (s32)n < l->n ? songart_image(a->sart, rhg_art_key(&l->t[n]), NULL, NULL, false, false) : NULL;
}
// Once a frame before the draw while the song select is up: the selected track's cover and the two either side of it asked for.
static void rhg_art_fetch(App *a)
{
    const RhgTrackList *l = a->rhg.tracks;
    if (!a->rhg.open || !l || l->n <= 0) return;
    if (!a->sart && !(a->sart = songart_create())) return;
    static const s32 kOff[5] = { 0, 1, -1, 2, -2 };
    for (s32 k = 0; k < 5 && k < l->n; k++) {
        const RhgTrack *t = &l->t[((a->rhg.sel.sel + kOff[k]) % l->n + l->n) % l->n];
        s_rhg_art_path = t->art_path;
        songart_image(a->sart, rhg_art_key(t), rhg_art_path, a, a->shot_path != NULL, true);
    }
    s_rhg_art_path = NULL;
}

static void render(App *a, f32 alpha, const char *capture_path)
{
    u32 w, h;
    u64 t_render = SDL_GetTicksNS();
    a->load_drawn = false;
    rhg_art_fetch(a);
    if (bumperstudio_is_open()) bumperstudio_pre_frame();
    if (silab_is_open()) silab_pre_frame();   // (its captures read the GPU back)
    if (posestudio_is_open()) posestudio_pre_frame();   // (its GPU readbacks can't run inside a frame)
    if (skinstudio_is_open()) skinstudio_pre_frame();   // (the eyeline batch's contact sheets read the GPU back)
    {   // the night victory screen's variation (nightvar.h) decides whose it is: the scenes take the whole screen, else the picture
        const FSession *ns = app_session(a);
        nightterm_frame(ns, a->np);   // (the room's netplay state and results history, for the variations' conditions: nightterm.h)
        nightrec_frame(ns, a->vs_on);   // (a live match's scenes, from its log: chosen and built while the transition covers the screen)
        results_night_scenes(ns && ns->st.phase == SESSION_RESULTS && session_night(&ns->st) && nightvar_fullscreen(nightvar_pick(ns)));
        const bool night_res = ns && ns->st.phase == SESSION_RESULTS && session_night(&ns->st);
        const bool wide = night_res && (nightvar_pick(ns) == NV_HEXTV || (nightvar_pick(ns) == NV_SCENESWIRE && nightscene_ready() > 0) || nightvar_pick(ns) == NV_WIRECU);   // (the wire look fills the window)
        u32 ground = 0;
        if (wide && nighttv_on(ns) && victoryfx_wire_ready(ns)) {   // (the match end's dark ground lingers with the wireframe, fading to black with it)
            const f32 k = nighttv_wire_fade((f32)(VT_GAME_TICKS + 1u + ns->st.timer));
            ground = ui_rgba((u8)(NTV_GROUND_R * k), (u8)(NTV_GROUND_G * k), (u8)(NTV_GROUND_B * k), 255);
        }
        results_night_wide(wide, ground);
    }
    // the room theme's own night victory screen (weeb_victor.h: WEEB TRASH's dance) stands in for the variations, as the MLG winner's scene does
    const ThemeDef *dance_td = app_session(a) ? room_theme_def(a, app_session(a)) : NULL;
    const bool dance = app_session(a) && weebv_applies(&app_session(a)->st, dance_td);
    // (on for the whole night room on a dance theme, so the results' first list, built before this frame's draw, already has it: the emit checks the rest)
    {
        const bool on = dance_td && dance_td->victory_screen == THEME_VICTORY_DANCE && app_session(a)->st.room.night != 0 && !app_session(a)->st.cine_end;
        static int was = -1;
        if (was != (int)on && SDL_getenv("SM_WEEBV_DBG")) SDL_Log("weeb victor: the dance's flag %d (phase %d timer %u)", (int)on, (int)app_session(a)->st.phase, (unsigned)app_session(a)->st.timer);
        was = on;
        results_night_dance(on);
    }
    if (dance) results_night_scenes(false), results_night_wide(false, 0u);
    if (!app_session(a) || (!mlgvictor_applies(&app_session(a)->st) && !dance)) {   // (the MLG winner's scene stands in for all of them: their pictures took 100 ms on its first frame)
        nightpic_pre_frame(a->models, app_session(a));   // (the night victory screen's picture: its captures read the GPU back)
        {
            int pw = 0, ph = 0;
            if (a->win) SDL_GetWindowSizeInPixels(a->win, &pw, &ph);
            nightscene_set_view((u32)pw, (u32)ph);
        }
        nightscene_pre_frame(a->models, app_session(a));   // (its experimental scenes: drawn into targets before the frame)
        nightex_pre_frame(a->models, app_session(a));   // (its exotic variations: likewise)
    }
    themeview_set_player(a->audio ? app_audio_theme(a->audio) : NULL, &a->themes);   // (the theme's picture behind a set stage's silhouette, for the draws without the app: themeview.h)
    mlgvictor_pre_frame(a->models, app_session(a));   // (the MLG theme's winner scene: planned from the cinematic's end, mlg_victor.h)
    weebv_pre_frame(a->models, app_session(a), dance ? dance_td : NULL);   // (the dance: the winner drawn into its target)
    if (a->shell.open && a->shell.screen == SHELL_ASSETS) assetscreen_prepare();   // (thumbnails render outside the frame's pass)
    {   // the MLG final blow's shot modules and rim lights' targets (mlgdirector.h), before the frame's pass
        static f32 mlg_aspect = 16.0F / 9.0F;
        const FSession *ms = app_session(a);
        mlgdir_pre_frame(a->models, ms, alpha, mlg_aspect, NULL);
        mlg_aspect = a->mlg_aspect > 0.1F ? a->mlg_aspect : mlg_aspect;
    }
    rf_idle(a, true);   // (the swapchain's wait: the rhythm fight's planner plans meanwhile)
    GfxFrameResult fr = gfx_frame_begin(a->gfx, &w, &h);
    rf_idle(a, false);
    if (fr == GFX_FRAME_FAIL && gpu_lost_check(a)) return;
    if (fr == GFX_FRAME_OK) mesh_viewport_forget();   // (nothing from the last frame's viewport: its size may be from before a resize)
    if (fr == GFX_FRAME_OK) perfgl_frame_begin();
    if (fr == GFX_FRAME_OK && !capture_path && SDL_getenv("SM_TEST_OCCLUDED")) fr = GFX_FRAME_SKIP;   // (tests: a covered window)
    FSession *s = app_session(a);
    if (fr != GFX_FRAME_OK) {
        // Nothing to draw into: the window minimized or covered (a playtest's emulator window over ours). The loading
        // goes on regardless.
        if (!a->undrawn_since_ns) {
            a->undrawn_since_ns = t_render;
            SDL_Log("window: hidden or covered; not drawing (the session and its loading go on)");
        }
        frame_work(a, s);
        SDL_Delay(8);
        return;
    }
    if (a->undrawn_since_ns) {
        SDL_Log("window: drawing again after %.1f s", (double)(t_render - a->undrawn_since_ns) * 1e-9);
        a->undrawn_since_ns = 0;
    }
    gpuprof_frame_begin();
    gpuprof_section(GP_CLEAR);
    {   // no session: the theme's background colour (and its banner, below); else the game's dark
        const f32 *bg = flag_params()->bg;
        if (s) gfx_clear(0.055F, 0.06F, 0.085F);
        else gfx_clear(bg[0], bg[1], bg[2]);
    }
    if (!gfx_backend_is_gl()) {   // gpu backend: the screen's pass, open for every renderer that draws below (closed before Dear ImGui's own)
        // The screen's pass carries depth (D32F) for the mesh renderer (mesh_gpu.c): cleared to 1 here, KEPT (keep_depth) because every
        // vertex-ring write of a 2D renderer ends the pass and begins it again (gfx_gpu_stream_write), and a later pass of the frame
        // (the VFX renderer's effects, drawn after the meshes) tests against what the meshes wrote: it must be loaded, never discarded.
        // The 2D renderers' pipelines are built for this pass's formats (with depth, test and write off).
        GfxPassDesc pd = { 0 };
        pd.depth_load = GFX_LOAD_CLEAR;
        pd.clear_depth = 1.0F;
        pd.keep_depth = true;
        gfx_pass_begin(a->gfx, &pd);
    }
    if (!s && !studio_up()) theme_backdrop(a, w, h);
    if (!s && !studio_up() && a->shell.open && (!a->shot_path || a->shot_live) && !a->css_fallback && !gfx_backend_is_gl()) shell_prewarm(a);   // (a capture draws its flames on the spot)
    // The paused match, kept: its World is copied when the pause opens; leaving the match from the pause menu starts the select screen over it
    // (appear_kind 3: the match is drawn again from that copy under the view's stencil, then the World goes back to what the session holds)
    bool ghost_match = false;
    if (s && s->st.phase == SESSION_MATCH) {
        if (s->st.menus.paused && !a->pause_valid) {
            if (!a->pause_world) a->pause_world = malloc(fsession_world_bytes());
            if (a->pause_world) {
                memcpy(a->pause_world, &s->sim.world, fsession_world_bytes());
                a->pause_assets = s->sim.assets, a->pause_vmask = s->sim.vmask, a->pause_mcam = a->mcam, a->pause_valid = true;
            }
        } else if (!s->st.menus.paused) {
            a->pause_valid = false;
        }
    }
    if (s && s->st.phase == SESSION_CSS && a->appear_kind == 0 && a->prev_phase == SESSION_MATCH && a->pause_valid && appear_can(a, s))
        a->appear_kind = 3, a->appear_s = 0.0F, a->pause_valid = false, a->ghost_hold = true;
    if (s && s->st.phase == SESSION_CSS && a->appear_kind == 3 && a->ghost_hold) {
        ghost_match = true;
        s->st.phase = SESSION_MATCH;
        memcpy(&s->sim.world, a->pause_world, fsession_world_bytes());
        s->sim.assets = a->pause_assets, s->sim.vmask = a->pause_vmask;
        a->mcam = a->pause_mcam;   // (the tick that left the match reset it)
    }
    // the day victory scene (dayhit.h, daycam.h): the session's World at the results is a match's, drawn through the match's own path (stage, fighters, effects, its camera
    // replaced) with the phase read as MATCH for the world's draw, put back after it; no interpolation (the previous World isn't kept past the match)
    const bool day_scene = s && s->st.phase == SESSION_RESULTS && s->st.dh.on && s->sim.assets && !look_pres(a) && !vs_unseen(a);
    if (day_scene) s->st.phase = SESSION_MATCH;
    const World *prev = a->settings.interpolate && !ghost_match && !day_scene ? &a->prev.world : NULL;
    if (!prev) alpha = 1.0F;
    // the MLG final blow (mlgdirector.h): its frame's route, the pose's interpolation across a gap and the grade
    MlgFrame mf;
    const bool mlg = s && s->st.phase == SESSION_MATCH && !ghost_match && !day_scene && !look_pres(a) && !vs_unseen(a);
    mlgdir_observe(mlg ? s : NULL, prev ? &a->prev : NULL);
    const bool mlg_on = mlg && mlgdir_frame(s, alpha, &mf);
    const bool mlg_own = mlg_on && mf.route == MLGR_OWN;
    bool mlg_own_ok = false;
    // a rewind (the final blow nobody predicted): the sim holds at the KO and this frame is of the match's copy at the hit: its World stands in for the session's for the
    // frame's draws (as the ghost match does), put back at the end of the frame
    static void *rw_backup;
    const World *rw_world = mlg_on ? mlgdir_rewind_world(s) : NULL;
    if (rw_world) {
        if (!rw_backup) rw_backup = malloc(fsession_world_bytes());
        if (rw_backup) memcpy(rw_backup, &s->sim.world, fsession_world_bytes()), memcpy(&s->sim.world, rw_world, fsession_world_bytes());
        else rw_world = NULL;
    }
    const World *dprev = mlg_on && mf.route == MLGR_LIVE && mf.prev ? mf.prev : prev;
    const f32 dalpha = mlg_on && mf.route == MLGR_LIVE && mf.prev ? mf.alpha : alpha;
    // a theme's [chaos] look (mlgchaos.h: the MLG theme's shaky camera, rainbow hits and blasts): its strengths for this frame, off through the
    // final blow's cinematic and the winner's scene (they keep their own pictures), and in anything that isn't the room's live match
    {
        const ThemeDef *cdef = s && s->st.phase == SESSION_MATCH && !ghost_match && !day_scene && !look_pres(a) && !vs_unseen(a) ? room_theme_def(a, s) : NULL;
        const ThemeChaos *ch0 = cdef && cdef->chaos.on ? &cdef->chaos : NULL;
        const bool gate = !s || s->st.closeup != 0 || s->st.cine_end || mlg_on;
        if (a->effects) app_effects_set_chaos(a->effects, ch0 ? ch0->shake : 0.0F, ch0 ? ch0->hue : 0.0F, ch0 ? ch0->blasts : 0.0F, gate, dalpha);
    }
    gpuprof_section(GP_ASSETS);
    frame_work(a, s);
    perf_knobs_apply(a, perf_match_game(a, s, ghost_match || day_scene));
    gpuprof_section(GP_STAGE);
    Vec2 cc = { 0, 0 }, ch = { 1, 1 };
    f32 vp[16];
    bool game_cam = false;
    // (the victory studio's unseen match, vs_unseen: not drawn; PLAY's fast replay only on the frames its screenshots are taken, cleared after)
    const bool unseen_shot = a->vs_ending && a->vs_ff && s && matchshot_want(s);
    const Stage *st = s && s->st.phase == SESSION_MATCH && (!vs_unseen(a) || unseen_shot) ? world_stage(&s->sim.world) : NULL;
    // the match's area: the window, or the look studio's (stage 3 leaves room for its portraits and controls)
    u32 mw = w, mh = h;
    const bool sub_rect = st && look_pres(a) && a->look_rect[2] > 0 && a->look_rect[3] > 0;
    if (sub_rect) {
        mw = (u32)a->look_rect[2] < w ? (u32)a->look_rect[2] : w, mh = (u32)a->look_rect[3] < h ? (u32)a->look_rect[3] : h;
        mesh_viewport(a->look_rect[0], a->look_rect[1], (s32)mw, (s32)mh, false);
    }
    if (st) {
        const World *wd = &s->sim.world;
        f32 sc = stage_scale(wd);
        // the match's end (victoryfx.h): the victory lap draws live, the burst into a copy over the edges, then the edges alone
        const s32 vfx = victoryfx_mode(s, !sub_rect && !look_pres(a) && !ghost_match && !day_scene);
        CameraBox t[SM_MAX_ENTITIES];
        // $SM_STAGE_ONLY (the stage renders' bake, tools/ui/stagebake.py; FRONTEND §3.12 "Stage renders"): the stage alone, no
        // fighters, framed on its collision extent by the plain camera (no game camera, no entrance camera). Presentation only.
        // Its value scales the framing (1: the collision extent with a margin; 2: twice as wide).
        static int stage_only = -1;
        static f32 stage_zoom = 1.0F;
        if (stage_only < 0) {
            const char *so = SDL_getenv("SM_STAGE_ONLY");
            stage_only = so != NULL;
            if (so && SDL_atof(so) > 0.05) stage_zoom = (f32)SDL_atof(so);
        }
        if (a->models) models_set_fighters_hidden(a->models, stage_only != 0);
        s32 n = stage_only ? 0 : debug_camera_targets(wd, prev, alpha, t, SM_MAX_ENTITIES - 1);
        // The stage's collision extent is always in frame, so the camera shows the stage
        // with the fighters rather than zooming onto them.
        const StageRect *sb = &st->bounds;
        if (!look_pres(a)) t[n++] = (CameraBox){ sb->left * sc, sb->right * sc, sb->bottom * sc, sb->top * sc };   // (the look studio's: the fighters close)
        // a Subspace boss in frame (Tabuu: his own arena's camera range, cameraRangeSet, is not read; his body from his feet to his head, about 55 units at his
        // scale 1.2: inferred from the model's bounds). Presentation only
        for (s32 i = 0; !stage_only && !look_pres(a) && i < wd->nentities && n < SM_MAX_ENTITIES - 2; i++) {
            const Entity *be = &wd->entities[i];
            s32 bk, bs;
            f32 bf;
            Vec3 bp;
            bool br;
            if (be->kind != SM_KIND_ARTICLE || be->game != SM_GAME_BRAWL || !brawl_enemy_view(wd, be, &bk, &bs, &bf, &bp, &br) || !brawl_enemy_is_boss(bk)) continue;
            Vec2 lo, hi;
            if (brawl_enemy_extent(be, &lo, &hi)) t[n++] = (CameraBox){ (lo.x - 6.0F) * sc, (hi.x + 6.0F) * sc, (lo.y - 6.0F) * sc, (hi.y + 6.0F) * sc };   // (his posed hurt parts)
            else t[n++] = (CameraBox){ (bp.x - 20.0F) * sc, (bp.x + 20.0F) * sc, bp.y * sc, (bp.y + 55.0F) * sc };
        }
        // a split match (research/crossgame.md §18.3 rule 6): side B's stage in frame and the limit over both stages
        const MatchAssets *sbA = wd->split.on ? s->sim.split_assets[1] : NULL;
        f32 scB = sbA ? sm_game_scale(sbA, sbA->stage_game, wd->rules.xg_size) : 1.0F;
        if (sbA && !look_pres(a))
            t[n++] = (CameraBox){ sbA->stage.bounds.left * scB, sbA->stage.bounds.right * scB, sbA->stage.bounds.bottom * scB, sbA->stage.bounds.top * scB };
        CameraBox lim = debug_camera_limit(st, sc);
        if (sbA) {
            CameraBox lb = debug_camera_limit(&sbA->stage, scB);
            lim.left = lb.left < lim.left ? lb.left : lim.left, lim.right = lb.right > lim.right ? lb.right : lim.right;
            lim.bottom = lb.bottom < lim.bottom ? lb.bottom : lim.bottom, lim.top = lb.top > lim.top ? lb.top : lim.top;
        }
        u64 now = SDL_GetTicksNS();
        f32 dt = a->last_render_ns ? (f32)((f64)(now - a->last_render_ns) * 1e-9) : 0.0F;
        a->last_render_ns = now;
        // SSB64's stage: the game's own framing of the fighters (ssb64cam.h) instead of the follow-all one, which keeps the whole stage in view
        Vec2 g64c, g64h;
        const bool g64 = !stage_only && !look_pres(a) && !sbA && ssb64cam_box(wd, prev, alpha, &g64c, &g64h);
        if (g64) camera_fit_limit(lim, &g64c, &g64h);
        if (vfx != VFX_FROZEN && g64)
            camera_update_box(&a->cam, &a->cam_params, g64c, g64h, capture_path ? (a->frames_seq ? 1.0F / 60.0F : 0.0F) : a->pt_paused ? dt : dt * a->pt_factor);
        else if (vfx != VFX_FROZEN)   // (after the victory lap: the camera stays where the last live frame saw it)
            camera_update(&a->cam, &a->cam_params, t, n, lim, capture_path ? (a->frames_seq ? 1.0F / 60.0F : 0.0F) : a->pt_paused ? dt : dt * a->pt_factor);   // (the display clock at the speed; paused: real time, so it settles on the stepped tick)
        // the match start's entrance camera of the games framed here (SSB64, Smash 4, Ultimate: entrycam.h), over the framing it starts from
        Camera ecam = a->cam;
        if (!stage_only && !look_pres(a) && !wd->vmask.on && entrycam_box(wd, (f32)wd->tick - 1.0F + alpha, a->cam.center, a->cam.half, &ecam.center, &ecam.half)) ecam.init = true;
        camera_view(&ecam, mw, mh, &cc, &ch);
        if (stage_only) {   // the whole stage's collision extent, a margin around it, the picture's aspect (the follow camera's minimum would be loose)
            const f32 hw = (sb->right - sb->left) * 0.5F * sc * 1.18F * stage_zoom, ar = mw ? (f32)mh / (f32)mw : 9.0F / 16.0F;
            f32 hh = (sb->top - sb->bottom) * 0.5F * sc * 1.3F * stage_zoom;
            if (hh < hw * ar) hh = hw * ar;
            cc = (Vec2){ (sb->left + sb->right) * 0.5F * sc, (sb->bottom + sb->top) * 0.5F * sc };
            ch = (Vec2){ hh / ar, hh };
        }
        if (wd->vmask.on) vmaskview_camera(wd, mw, mh, &cc, &ch);   // the video-mask stage's fixed camera (research/crossgame.md §21)
        // The stage game's camera quakes (SSB64's efManagerQuake: KOs, wall and floor bounces, big blasts): the look-at
        // point displaced by the effects' display-clock shake, in the framing's units. Presentation only. The effects'
        // clock steps first so this frame's shake is the displayed tick's.
        if (a->effects && !wd->vmask.on && !look_pres(a)) {
            app_effects_tick(a->effects, s, a->np ? (a->np->last_confirmed_tick ? a->np->last_confirmed_tick - 1 : 0) : s->st.tick - mlgdir_fx_shift(s));
            f32 hy = ch.y / (sc > 0.0F ? sc : 1.0F), sh[2];
            if (app_effects_camera_shake(a->effects, s, hy / tanf(15.0F * 3.14159265F / 180.0F), sh)) cc.x += sh[0] * sc, cc.y += sh[1] * sc;
        }
        // The camera stays where it was on the tick the game was decided (timer 1) through the victory lap: until then its outputs are kept.
        const bool cam_frozen = s->st.timer >= 2 && !look_pres(a) && !ghost_match && !day_scene;
        if (cam_frozen) cc = a->fz_cc, ch = a->fz_ch;
        else a->fz_cc = cc, a->fz_ch = ch, a->fz_game = false;
        a->view = (AppAudioView){ cc, ch, sc, true };
        // The game's own camera where there is one (Melee), between the last two displayed ticks.
        // The debug framing above keeps running, so switching back (F7) doesn't jump.
        CameraPersp cp = { 0 };
        // $SM_MATCH_CAMERA="ex,ey,ez,ax,ay,az,fovy" (the stage's units, degrees): a fixed camera over every other, for
        // comparing a frame against an emulator's (research/sm4sh/graphics.md). Presentation only.
        const char *fixcam = SDL_getenv("SM_MATCH_CAMERA");
        if (s_feed.tick >= 0 && s_feed.cam[0]) fixcam = s_feed.cam;   // ($SM_WORLD_FEED with $SM_MATCH_CAMERA_FILE: the camera of the feed's tick)
        if (fixcam && sscanf(fixcam, "%f,%f,%f,%f,%f,%f,%f", &cp.eye.x, &cp.eye.y, &cp.eye.z, &cp.at.x, &cp.at.y, &cp.at.z,
                             &cp.fovy_deg) == 7) {
            f32 view[16], proj[16], aspect = mh ? (f32)mw / (f32)mh : CAMERA_ASPECT;
            camera_persp_matrices(&cp, aspect, sc, view, proj, vp);
            models_set_match_camera(a->models, &cp, aspect);
            game_cam = true;
        } else if (stage_only) {   // the stage renders' camera: over the framing above, looking down a little as the games' cameras do
            const f32 us = sc > 0.0F ? sc : 1.0F, pitch = 10.0F * 3.14159265F / 180.0F;
            const f32 dist = (ch.y / us) / tanf(15.0F * 3.14159265F / 180.0F);
            cp.at = (Vec3){ cc.x / us, cc.y / us, 0.0F };
            cp.eye = (Vec3){ cp.at.x, cp.at.y + dist * sinf(pitch), dist * cosf(pitch) };
            cp.fovy_deg = 30.0F;
            f32 view[16], proj[16], aspect = mh ? (f32)mw / (f32)mh : CAMERA_ASPECT;
            camera_persp_matrices(&cp, aspect, sc, view, proj, vp);
            models_set_match_camera(a->models, &cp, aspect);
            game_cam = true;
        } else if (trailer_camera(wd, alpha, &cp)) {   // a trailer shot's keyed camera (trailer.h), over the game's
            f32 view[16], proj[16], aspect = mh ? (f32)mw / (f32)mh : CAMERA_ASPECT;
            camera_persp_matrices(&cp, aspect, sc, view, proj, vp);
            models_set_match_camera(a->models, &cp, aspect);
            game_cam = true;
        } else if (a->insp.focus_cam && focus_camera(&a->insp, wd, alpha, &cp)) {   // the inspector's, over any other
            f32 view[16], proj[16], aspect = mh ? (f32)mw / (f32)mh : CAMERA_ASPECT;
            camera_persp_matrices(&cp, aspect, sc, view, proj, vp);
            models_set_match_camera(a->models, &cp, aspect);
            game_cam = true;
        } else if (day_scene && daycam_camera(s, alpha, mh ? (f32)mw / (f32)mh : CAMERA_ASPECT, &cp)) {   // the day scene's own camera (daycam.h)
            f32 view[16], proj[16], aspect = mh ? (f32)mw / (f32)mh : CAMERA_ASPECT;
            camera_persp_matrices(&cp, aspect, sc, view, proj, vp);
            models_set_match_camera(a->models, &cp, aspect);
            game_cam = true;
        } else if (a->settings.game_camera && !a->debug_camera && !stage_only && a->mcam.active && !wd->split.on && !wd->vmask.on) {
            matchcam_view(&a->mcam, alpha, &cp.eye, &cp.at, &cp.fovy_deg);
            if (cam_frozen && a->fz_game) cp = a->fz_cp;
            else a->fz_cp = cp, a->fz_game = true;
            if (!cam_frozen) {   // (no quake under the frozen camera: GAME! holds the picture)
                // Brawl's (and Smash 4's and Ultimate's) camera quake (cmAIController::setQuakeAtOffset: the offset moves the eye; the interest keeps the view's direction): the effects' display-clock
                // shake, in world units at the focus distance. Presentation only.
                if ((a->mcam.brawl || a->mcam.ult || a->mcam.sm4) && a->effects && !a->look_match) {
                    f32 dx = cp.eye.x - cp.at.x, dy = cp.eye.y - cp.at.y, dz = cp.eye.z - cp.at.z, sh[2];
                    f32 dist = sqrtf(dx * dx + dy * dy + dz * dz), th = tanf(cp.fovy_deg * 0.5F * 3.14159265F / 180.0F);
                    if (app_effects_camera_shake(a->effects, s, dist * th / tanf(15.0F * 3.14159265F / 180.0F), sh)) {
                        cp.eye.x += sh[0], cp.at.x += sh[0], cp.eye.y += sh[1], cp.at.y += sh[1];
                    }
                }
                // The game's camera quake (Camera_ApplyQuake): the eye and the interest move together by the shake's offset
                // at this depth, over the tick shown (not interpolated: the game adds it to the CObj each frame)
                f32 qo[2], qt[2];
                if (!a->mcam.brawl && !a->mcam.ult && !a->mcam.sm4 && a->effects && app_effects_camera_quake(a->effects, s, qo)) {
                    melee_quake_translation(qo[0], qo[1], 1.0F, mcam_quake_depth(&a->mcam.cam, &a->mcam.stage), a->mcam.cam.t.fov, a->mcam.stage.zoom_min, a->mcam.stage.zoom_max, qt);
                    cp.eye.x += qt[0], cp.eye.y += qt[1], cp.at.x += qt[0], cp.at.y += qt[1];
                }
            }
            f32 view[16], proj[16], aspect = mh ? (f32)mw / (f32)mh : CAMERA_ASPECT;
            camera_persp_matrices(&cp, aspect, sc, view, proj, vp);
            models_set_match_camera(a->models, &cp, aspect);
            game_cam = true;
        } else {
            models_set_match_camera(a->models, NULL, 0.0F);
        }
        // the pause camera (pausecam.h): while the match is paused the owner's synced controls frame a fighter (or the stage); after it
        // the view eases back to whichever camera framed the match
        if (!fixcam && !stage_only && !a->insp.focus_cam && !look_pres(a) && !ghost_match && !day_scene && !wd->vmask.on && !wd->split.on) {
            CameraPersp base = game_cam ? cp : (CameraPersp){ { 0 } }, pv;
            if (!game_cam) {   // (the debug framing: the 30-degree view over (cc, ch), as models.c match_view draws it)
                const f32 us = sc > 0.0F ? sc : 1.0F;
                base.at = (Vec3){ cc.x / us, cc.y / us, 0.0F };
                base.eye = (Vec3){ cc.x / us, cc.y / us, (ch.y / us) / tanf(15.0F * 3.14159265F / 180.0F) };
                base.fovy_deg = 30.0F;
            }
            const bool paused = s->st.phase == SESSION_MATCH && s->st.menus.paused;
            if (pausecam_frame(&a->pcam, &s->st.menus, wd, paused, alpha, dt * 60.0F, &base, &pv)) {
                f32 view[16], proj[16], aspect = mh ? (f32)mw / (f32)mh : CAMERA_ASPECT;
                camera_persp_matrices(&pv, aspect, sc, view, proj, vp);
                models_set_match_camera(a->models, &pv, aspect);
                cp = pv;
                game_cam = true;
            }
        } else a->pcam.on = false;
        // $SM_CAMERA_OUT=FILE: the camera this frame draws the match with (before the final blow's close-up), rewritten each frame as
        // "ex,ey,ez,ax,ay,az,fovy tick T bounds L R B T" (the stage's units, degrees; $SM_MATCH_CAMERA's format, then the World's tick and
        // the stage's collision extent), the game's own camera where the stage's
        // game has one, else the debug framing's 30-degree view over (cc, ch). The stage renders' bake reads it from a 1v1 at its
        // spawns and draws the stage alone with it (tools/stagebake/stagebake.py; FRONTEND §3.12 "Stage renders"). Capture tooling only.
        static const char *s_camout = (const char *)-1;
        if (s_camout == (const char *)-1) s_camout = SDL_getenv("SM_CAMERA_OUT");
        if (s_camout && s_camout[0]) {
            CameraPersp oc = cp;
            if (!game_cam) {
                const f32 us = sc > 0.0F ? sc : 1.0F;
                oc.at = (Vec3){ cc.x / us, cc.y / us, 0.0F };
                oc.eye = (Vec3){ cc.x / us, cc.y / us, (ch.y / us) / tanf(15.0F * 3.14159265F / 180.0F) };
                oc.fovy_deg = 30.0F;
            }
            FILE *cf = fopen(s_camout, "w");
            if (cf) {
                fprintf(cf, "%.4f,%.4f,%.4f,%.4f,%.4f,%.4f,%.4f tick %u bounds %.4f %.4f %.4f %.4f\n", (double)oc.eye.x, (double)oc.eye.y, (double)oc.eye.z,
                        (double)oc.at.x, (double)oc.at.y, (double)oc.at.z, (double)oc.fovy_deg, (unsigned)wd->tick, (double)sb->left, (double)sb->right,
                        (double)sb->bottom, (double)sb->top);
                fclose(cf);
            }
        }
        pcam_hud_fade(a, (f32)wd->tick + alpha);
        // the final blow's close-up (gameend.h, ui/vtrans.h VTC_*): the camera on the two fighters, from whichever camera framed the match
        // (the debug framing is the 30-degree view over (cc, ch): models.c match_view)
        if (!fixcam && !a->insp.focus_cam && !look_pres(a) && !ghost_match && !day_scene && !wd->vmask.on && !wd->split.on) {
            CameraPersp base = game_cam ? cp : (CameraPersp){ { 0 } }, close = { 0 };
            if (!game_cam) {
                const f32 us = sc > 0.0F ? sc : 1.0F;
                base.at = (Vec3){ cc.x / us, cc.y / us, 0.0F };
                base.eye = (Vec3){ cc.x / us, cc.y / us, (ch.y / us) / tanf(15.0F * 3.14159265F / 180.0F) };
                base.fovy_deg = 30.0F;
            }
            const f32 aspect = mh ? (f32)mw / (f32)mh : CAMERA_ASPECT;
            a->mlg_aspect = aspect;
            if (mlg_on && mf.route == MLGR_LIVE ? mlgdir_camera(&mf, s, &base, aspect, &close) : gameend_closeup_camera(s, alpha, &base, aspect, &close)) {
                if (mlg_on && mf.route == MLGR_LIVE) mlgdir_note_camera(&close, sc, cc, ch, mw, mh);
                f32 view[16], proj[16];
                camera_persp_matrices(&close, aspect, sc, view, proj, vp);
                models_set_match_camera(a->models, &close, aspect);
                game_cam = true;
            } else {
                close = base;
                bool moved = mlgdir_shake(s, alpha, &close);   // the KO's rumble
                // a theme's [chaos] camera (mlgchaos.h): the hand-held wobble, the hits' kicks and punch-ins, over the camera of the frame (its own quakes
                // included); not while the pause camera frames the match
                if (!a->pcam.on && !s->st.menus.paused && a->effects) moved |= app_effects_chaos_camera(a->effects, s, alpha, sc, &close);
                if (moved) {
                    f32 view[16], proj[16];
                    camera_persp_matrices(&close, aspect, sc, view, proj, vp);
                    models_set_match_camera(a->models, &close, aspect);
                    cp = close;
                    game_cam = true;
                }
            }
        }
        // the SIMPLE graphics (simplegfx.h): the stage as flat shapes from its live collision, no stage models, effects, shadows, bloom
        // or theme stage look (not in the look studio, the stage renders' bake, the video-mask stage, a split or the victory day scene)
        const bool simple = a->settings.gfx_simple && !look_pres(a) && !stage_only && !wd->vmask.on && !wd->split.on && !day_scene && !mlg_own;
        // a stage cycle's swap (stagecycle.h, FRONTEND.md "Stage cycle"): the camera eased across it from the last frame's before it, and the
        // old stage kept for the hex wipe (drawn below)
        StageCycleFrame scf;
        CameraPersp sc_cam = cp;
        const bool sc_live = vfx == VFX_LIVE && wd->cycle.on && !fixcam && !stage_only && !sub_rect && !a->insp.focus_cam && !look_pres(a) && !ghost_match &&
                             !day_scene && !wd->vmask.on && !wd->split.on && !mlg_own;
        const bool sc_on = sc_live && stagecycle_frame(s, &a->prev, alpha, &scf);
        if (sc_live) {
            if (!game_cam) {   // (the debug framing: the 30-degree view over (cc, ch), as models.c match_view draws it)
                const f32 us = sc > 0.0F ? sc : 1.0F;
                sc_cam.at = (Vec3){ cc.x / us, cc.y / us, 0.0F };
                sc_cam.eye = (Vec3){ cc.x / us, cc.y / us, (ch.y / us) / tanf(15.0F * 3.14159265F / 180.0F) };
                sc_cam.fovy_deg = 30.0F;
                sc_cam.up = (Vec3){ 0 };
            }
            stagecycle_camera(sc_on ? &scf : NULL, sc, &sc_cam);
            if (sc_on && scf.blend) {
                f32 view[16], proj[16], aspect = mh ? (f32)mw / (f32)mh : CAMERA_ASPECT;
                camera_persp_matrices(&sc_cam, aspect, sc, view, proj, vp);
                models_set_match_camera(a->models, &sc_cam, aspect);
                cp = sc_cam;
                game_cam = true;
            }
        }
        // the victory screen's picture (matchshot.h): a frame showing a hit the kill log keeps is captured as it is drawn
        const bool mshot = vfx == VFX_LIVE && !ghost_match && !day_scene && matchshot_want(s) && matchshot_begin();
        // the WEEB TRASH partners' backdrop (partner.h): every other frame the world is drawn into the screen's capture, its colours kept small
        const bool pcap = !mshot && vfx == VFX_LIVE && !mlg_own && !sub_rect && !ghost_match && !day_scene && !look_pres(a) && partner_capture_begin(s);
        if (mlg_on) mlgdir_warm(&mf), mlg_stills_set_pack(a->audio ? app_audio_pack(a->audio) : NULL);
        if (mlg_own) {   // a shot of the cinematic that draws the whole frame (a module, else the placeholder card, below)
            mlg_own_ok = mlgdir_draw_own(a->models, s, &mf, alpha, w, h);
        } else if (vfx == VFX_FROZEN) {
            victoryfx_draw(s, alpha, w, h);
        } else {
            if (vfx == VFX_CAPTURE) victoryfx_capture_begin(w, h);
            // the stage cycle's wipe, pass 1 (stagecycle.h): the old stage alone, from the World kept before the swap, through this frame's
            // camera carried back by the swap's offset and into its stage's units, into the screen's capture
            bool sc_cap = false;
            if (sc_on && scf.wipe && a->models && !simple && stagecycle_capture_begin()) {   // (SIMPLE: no old stage's models to wipe from)
                const f32 k = sc > 0.0F ? sc : 1.0F, ko = scf.old_scale > 0.0F ? scf.old_scale : 1.0F;
                CameraPersp oc = sc_cam;
                oc.eye = (Vec3){ (oc.eye.x * k - scf.d.x) / ko, (oc.eye.y * k - scf.d.y) / ko, oc.eye.z * k / ko };
                oc.at = (Vec3){ (oc.at.x * k - scf.d.x) / ko, (oc.at.y * k - scf.d.y) / ko, oc.at.z * k / ko };
                models_set_stage_hidden(a->models, false);
                sc_cap = models_draw_stage_world(a->models, s, scf.old_si, scf.old, &oc, mh ? (f32)mw / (f32)mh : CAMERA_ASPECT, mw, mh, ko);
                stagecycle_capture_end();
                if (game_cam) models_set_match_camera(a->models, &cp, mh ? (f32)mw / (f32)mh : CAMERA_ASPECT);
                else models_set_match_camera(a->models, NULL, 0.0F);
            }
            // the quality's render scale (perfgov.h): the plain live match's scene (the stage, the fighters, their effects) drawn smaller
            // and scaled into the window, the HUD after it at full size. Not under the frames that capture or composite the scene
            // themselves (the stage cycle's wipe, the victory screen's picture, the partners' capture, the video mask, a split, the MLG cinematic).
            const u32 full_w = w, full_h = h, full_mw = mw, full_mh = mh;
            u32 rs_w = 0, rs_h = 0;
            const bool rs_on = vfx == VFX_LIVE && !sc_on && !sub_rect && !mshot && !pcap && !look_pres(a) && !ghost_match && !day_scene &&
                               !wd->vmask.on && !wd->split.on && !mlg_on && perfgov_scaled(&a->perf_knobs, w, h, &rs_w, &rs_h) &&
                               perfgl_scene_begin(rs_w, rs_h, 0.055F, 0.06F, 0.085F);
            if (rs_on) w = mw = rs_w, h = mh = rs_h;
            gpuprof_section(GP_STAGE);
            // the video-mask stage (research/crossgame.md §21): the video on R, the floors as bands, then the fighters alone
            if (wd->vmask.on) {
                if (!a->vmview) a->vmview = vmaskview_create();
                vmaskview_draw(a->vmview, a->vmask_path, wd, cc, ch, capture_path != NULL || a->shot_path != NULL);
                ddraw_begin();
                vmaskview_platforms(wd, sc);
                ddraw_flush(cc, ch);
            }
            // the final blow's close-up hides the stage behind its burst (Ultimate's finish camera: gameend.h)
            const bool closeup_bg = !look_pres(a) && !ghost_match && !wd->vmask.on && gameend_closeup_hides_stage(s, alpha);
            if (closeup_bg) gameend_closeup_backdrop(s, alpha, 0, 0, (s32)mw, (s32)mh);
            const ThemeStageMod *smod = look_pres(a) || ghost_match || simple ? NULL : room_stage_mod(a, s);   // (a weird theme's stage changes)
            if (a->models) models_set_stage_hidden(a->models, wd->vmask.on || closeup_bg || simple || stagemod_hides_stage(smod));
            if (simple && !closeup_bg) simplegfx_stage_draw(wd, sc, game_cam ? vp : NULL, cc, ch);
            const bool sil = stagemod_silhouette(smod) && !closeup_bg && !wd->vmask.on;
            // the MLG final blow's grade rides the scene pass (postfx.h PostGrade), begun before a silhouette's backdrop so that is graded too
            if (mlg_on && mf.route == MLGR_LIVE && a->models) mlgdir_rim_capture(a->models, s, &mf);   // (this frame's camera and pose, before the scene pass opens)
            const bool scene_bloom = a->models && !sil && !simple && models_match_bloom(a->models, s) && postfx_bloom_wanted(a->perf_knobs.bloom);
            if (mlg_on && mf.route == MLGR_LIVE) mf.grade.bloom = scene_bloom ? 1.0F : 0.0F, postfx_set_grade(&mf.grade);
            else postfx_set_grade(NULL);
            const bool bloom_pre = sil && postfx_grade_on() && a->models && !sub_rect && postfx_scene_begin(w, h, 0.055F, 0.06F, 0.085F);
            if (sil) {
                // a weird theme's set stage as a silhouette (stagemod.h): the theme's own background behind it, then the stage's collision as solid shapes
                const SessionTheme *sst = party_theme(&s->st, s->content);
                themeview_backdrop(NULL, sst, mlgdir_bg_time(s, alpha), mw, mh);
                f32 kox = 0.0F, koy = 0.0F;
                const bool kop = mlgdir_ko_point(s, &kox, &koy);
                if (s->st.cine_end && s->st.timer >= VT_START && kop) {   // the KO: the stage bursts into faces over the background
                    const f32 t = ((f32)(s->st.timer - VT_START) + alpha) / 60.0F;
                    stagemod_burst_draw(wd, sc, game_cam ? vp : NULL, cc, ch, (Vec2){ kox, koy }, t, s->st.match_count);
                } else {
                    stagemod_silhouette_draw(wd, smod, sc, game_cam ? vp : NULL, cc, ch);
                }
            }
            // the effects' display clock first: the fighters drawn next take this frame's colour overlays from it
            app_effects_tick(a->effects, s, a->np ? (a->np->last_confirmed_tick ? a->np->last_confirmed_tick - 1 : 0) : s->st.tick - mlgdir_fx_shift(s));
            // the Ultimate scene's bloom (postfx.h): the scene goes to a canvas / is copied, the bloom added, before the effects
            const bool bloom = bloom_pre || (a->models && !wd->vmask.on && !closeup_bg && !sil && !sub_rect && (scene_bloom || postfx_grade_on()) &&
                               postfx_scene_begin(w, h, 0.055F, 0.06F, 0.085F));
            if (a->models) models_set_hdr(bloom && postfx_hdr_active());
            bool drew = a->models && models_draw_match(a->models, s, dprev, dalpha, cc, ch, sc, mw, mh);
            if (a->models) models_set_hdr(false);
            // the visual effects over the models (effects.h): their display clock steps with the ticks shown. Under the bloom (an Ultimate
            // scene) they draw into the scene's target before the bloom, as the game draws its effects into its HDR scene before its bloom and
            // tone map (research/ultimate/stage_effects.md section 9; $SM_FX_HDR=0: after the bloom, the earlier order)
            static int fx_hdr = -1;
            if (fx_hdr < 0) fx_hdr = !getenv("SM_FX_HDR") || atoi(getenv("SM_FX_HDR")) != 0;
            f32 sview[16], sproj[16];
            bool scam = false;
            for (int fx_pass = 0; fx_pass < 2; fx_pass++) {
                if (fx_pass == 1 && bloom) postfx_scene_end(w, h);
                // the stage cycle's wipe, pass 3 (stagecycle.h): the old stage outside the holes over the new scene, its depth far, then the
                // fighters alone over both (the effects after them, so they're never under the old stage)
                if (fx_pass == 1 && sc_cap && drew && stagecycle_composite(scf.t, w, h))
                    models_draw_fighters_over(a->models, s, dprev, dalpha, &sc_cam, mh ? (f32)mw / (f32)mh : CAMERA_ASPECT, mw, mh, sc, cc, ch);
                if (fx_pass != (bloom && fx_hdr && !sc_cap ? 0 : 1)) continue;
                scam = drew && models_scene_camera(a->models, sview, sproj);
                const struct MeshView *flights[VFX_LIGHT_GAMES];
                models_fighter_lights(a->models, flights, VFX_LIGHT_GAMES);
                gpuprof_section(GP_EFFECTS);
                if (drew && !mlgdir_hides_fx(s))
                    app_effects_draw(a->effects, s, a->np ? (a->np->last_confirmed_tick ? a->np->last_confirmed_tick - 1 : 0) : s->st.tick,
                                     scam ? sview : NULL, scam ? sproj : NULL, game_cam ? &cp : NULL, cc, ch, sc, mw, mh, flights);
            }
            if (drew && smod && !closeup_bg) stagemod_draw(smod, mh ? (f32)mw / (f32)mh : CAMERA_ASPECT);   // (over the scene and its effects, under the HUD)
            if (pcap) partner_capture_end();
            if (drew && !closeup_bg && !ghost_match && !day_scene && !look_pres(a) && !wd->vmask.on && !wd->split.on) {   // the WEEB TRASH partners (partner.h): under the hit markers and the HUD
                const PartnerView pv = { game_cam ? vp : NULL, cc, ch, w, h, prev, alpha };
                partner_draw(a->models, s, &a->manifest, &pv);
            } else partner_draw(NULL, NULL, NULL, NULL);
            if (rs_on) perfgl_scene_end(full_w, full_h), w = full_w, h = full_h, mw = full_mw, mh = full_mh;
            if (drew && a->audio && vfx == VFX_LIVE && !closeup_bg && !ghost_match && !day_scene && !look_pres(a) && app_audio_pack(a->audio)) {   // the sound pack's hit markers (hitmark.h)
                if (!a->hmark) a->hmark = hitmark_create();
                hitmark_draw(a->hmark, app_audio_pack(a->audio), s->st.tick, alpha, game_cam ? vp : NULL, cc, ch, w, h);
            }
            {   // the MLG final blow's replay overlays (mlg_hype.h): over the replayed kill, the pause and the resume, fading at the KO
                MlgHype hy;
                if (drew && !ghost_match && !day_scene && !look_pres(a) && !vs_unseen(a) && mlgdir_hype(s, alpha, &hy))
                    mlg_hype_draw(&hy, a->audio ? app_audio_pack(a->audio) : NULL, game_cam ? vp : NULL, cc, ch, sc, w, h);
            }
            gpuprof_section(GP_DEBUG);
            if (!drew || a->settings.debug_shapes) {
                ddraw_begin();
                debug_draw_world(wd, prev, alpha, sc, &a->settings.layers);
                debug_draw_pieces(wd, false);
                if (game_cam) ddraw_flush_vp(vp);
                else ddraw_flush(cc, ch);
            } else {
                // In a mixed match every game's articles' shapes over the models (its articles' own effects aren't drawn in
                // another game's scene: M7c). A Brawl match draws none: its articles have their models and effects now (the
                // shapes were the Thunder bolt's "red rings": its hitboxes, root diamond and velocity arrow in the port colour)
                ddraw_begin();
                if (match_assets_mixed(world_assets(wd)))
                    for (GameId g = 1; g < SM_GAME_COUNT; g++) debug_draw_articles(wd, prev, alpha, g);
                debug_draw_pieces(wd, true);   // the runtime pieces without models of their own
                if (simple) debug_draw_stage_entities(wd, prev, alpha);   // (SIMPLE graphics: the stage's hazards as their hit shapes)
                if (wd->split.on) split_marker(wd, cc, ch);
                if (game_cam) ddraw_flush_vp(vp);
                else ddraw_flush(cc, ch);
            }
            // the off-screen magnifier (magnify.h): who is off the screen, their bubbles and pictures, the tick sound; the HUD draws them
            {
                f32 mx0, my0, mx1, my1;
                ui_render_visible(w, h, &mx0, &my0, &mx1, &my1);
                const MagnifyView mv = { game_cam ? vp : NULL, cc, ch, sc, w, h, mx0, my0, mx1, my1, prev, alpha };
                magnify_update(a->models, s, &mv, drew && vfx == VFX_LIVE && a->settings.hud && !SDL_getenv("SM_NO_HUD") && !look_pres(a) && !vs_unseen(a) && !wd->vmask.on && !ghost_match && !day_scene);
                s32 mg;
                const char *mclip;
                if (magnify_take_sound(&mg, &mclip) && a->audio) app_audio_hud_clip(a->audio, mg, mclip);
            }
            if (vfx == VFX_CAPTURE) {
                // the match's UI goes into the copy with the world (victoryfx.h victoryfx_ui_gone): the wipe takes it away with the live frame
                if (victoryfx_ui_gone(s) && !look_pres(a) && !vs_unseen(a)) {
                    f32 cx0, cy0, cx1, cy1;
                    ui_render_visible(w, h, &cx0, &cy0, &cx1, &cy1);
                    const bool hud_on = a->settings.hud && !SDL_getenv("SM_NO_HUD");
                    if (hud_on && !mlgdir_hides_hud(s)) hudgame_present(s, 0, 0, (s32)w, (s32)h);
                    if (!mlgdir_hides_hud(s)) readygo_end_present(s, 0, 0, (s32)w, (s32)h);
                    HudView cv = { cc, ch, game_cam ? vp : NULL, w, h, cx0, cy0, cx1, cy1, prev, alpha, a->insp.paused && !a->np, a->rewinding, a->tps, a->models };
                    a->hud_dl.count = 0;
                    if (hud_on) hud_build(s, &cv, &a->hud_dl);
                    if (!mlgdir_hides_hud(s)) readygo_end_hud(s, &cv, a->models, &a->hud_dl);
                    ui_render_draw(&a->hud_dl, w, h);
                    a->hud_dl.count = 0;
                }
                victoryfx_capture_end(w, h);
                victoryfx_draw(s, alpha, w, h);
            }
            if (mshot) matchshot_end(s, sub_rect ? a->look_rect : NULL, w, h);
            if (unseen_shot) mesh_clear_color(0.0F, 0.0F, 0.0F);   // (taken; not shown)
        }
    } else {
        a->cam.init = false;
        a->view.valid = false;
    }
    if (sub_rect) mesh_viewport_reset(w, h);
    if (day_scene) s->st.phase = SESSION_RESULTS;   // (the World's draw is done: the results' own screen from here)
    if (ghost_match) {   // the session's own state again
        s->st.phase = SESSION_CSS;
        memset(&s->sim.world, 0, fsession_world_bytes());
        s->sim.assets = NULL, s->sim.vmask = NULL;
    }
    // The character select (and its out transition) is the app's own view (app/css); the session's draw
    // list is its plain fallback.
    gpuprof_section(GP_UI);
    {   // the reveal over the match's first moments (cssview_reveal): the view stays whole while the loading text fades, then opens its holes
        static u64 reveal_ns;
        const u64 rn = SDL_GetTicksNS();
        const f32 rdt = reveal_ns ? (f32)((f64)(rn - reveal_ns) * 1e-9) : 0.0F;
        reveal_ns = rn;
        const bool match = s && s->st.phase == SESSION_MATCH;
        if (a->rfp) a->load_was = false;   // (the fight preview: no reveal)
        if (match && a->load_was && a->reveal_s < 0.0F) a->reveal_s = 0.0F;
        if (!s || (s->st.phase != SESSION_MATCH && s->st.phase != SESSION_LOADING)) a->load_was = false;
        if (match) a->load_was = false;
        if (!match) a->reveal_s = -1.0F;
        if (a->reveal_s >= 0.0F) {
            a->reveal_s += rdt > 0.05F ? 0.05F : rdt;
            if (a->reveal_s >= REVEAL_HOLD_S + REVEAL_S) a->reveal_s = -1.0F;
        }
        // the stencils (cssview_stencil): stage select -> loading text; loading text -> the match
        const bool loading_ph = s && s->st.phase == SESSION_LOADING && !a->rfp;
        // (the last round's stage select is no picture for this one: a round going straight from the select screen to LOADING (a weird
        // theme, the Subspace Army) stenciled the earlier round's list into its loading text. Kept while that list slides out on B.)
        if (s && s->st.phase == SESSION_CSS && !a->stage_was && !a->stage_out && a->stage_ghost) a->stage_ghost->count = 0;
        if (!loading_ph) a->load_t = 0.0F;
        else if (a->load_t < 1.0F && cssview_behind_stage() && cssview_progress() < STAGE_AT) {
            a->load_t += (rdt > 0.05F ? 0.05F : rdt) / LOAD_IN_S;
            if (a->load_t > 1.0F) a->load_t = 1.0F;
        }
        static UiDrawList stage_top;
        const bool ghost = loading_ph && a->load_t < 1.0F && a->stage_ghost && a->stage_ghost->count;
        if (loading_ph) a->load_text = a->load_t >= 1.0F || (ghost && a->load_t > 0.0F);   // (the text is drawn once load_t is through, or through the stencil)
        else if (!match) a->load_text = false;
        if (ghost) {
            stage_copy(&stage_top, a->stage_ghost, true, 0.0F, false);
            loading_build(a, s, false, 1.0F, &s_load_dl);
            cssview_stencil(&stage_top, &s_load_dl, a->load_t);
        } else if (match && a->reveal_s >= 0.0F) {
            // the loading text the holes open in: the one on screen. A LOADING shorter than the select screen's out flow and the stencil after
            // it (a weird theme's straight start, its loads already in: 30 ticks) never showed it, so the holes open in the view as it stands
            // instead (the flow's tail on the theme's background), not in a loading text that would pop in for the match's first moments
            if (a->load_text) loading_build(a, s, false, 1.0F, &s_load_dl);
            const f32 rt = (a->reveal_s - REVEAL_HOLD_S) / REVEAL_S;
            cssview_stencil(a->load_text ? &s_load_dl : NULL, NULL, rt < 0.0F ? 0.0F : rt);
        } else {
            cssview_stencil(NULL, NULL, -1.0F);
        }
    }
    {   // the select screen appearing over the victory screen / the main menu: that screen first, then the view's hexes close over it
        static u64 appear_ns;
        const u64 an = SDL_GetTicksNS();
        const f32 adt = appear_ns ? (f32)((f64)(an - appear_ns) * 1e-9) : 0.0F;
        appear_ns = an;
        const s32 ph = s ? (s32)s->st.phase : -1;
        if (ph == SESSION_RESULTS) {
            if (!a->results_ghost) a->results_ghost = calloc(1, sizeof *a->results_ghost);
            if (a->results_ghost && s->dl.count) {
                memcpy(a->results_ghost->cmd, s->dl.cmd, (size_t)s->dl.count * sizeof s->dl.cmd[0]);
                a->results_ghost->count = s->dl.count, a->results_ghost_ok = true;
            }
        }
        const bool can = appear_can(a, s);
        if (a->play_ns && ph == SESSION_CSS) {
            SDL_Log("play local: select screen's first frame %.0f ms after the press", (double)(an - a->play_ns) * 1e-6);
            a->play_ns = 0;
        }
        if (can && ph == SESSION_CSS && a->appear_kind == 0) {
            if (a->prev_phase == SESSION_RESULTS && a->results_ghost_ok) a->appear_kind = 1, a->appear_s = 0.0F;
            else if (a->menu_snap_on && a->menu_snap) a->appear_kind = 2, a->appear_s = 0.0F;
        }
        if (ph != SESSION_CSS || !can) a->appear_kind = 0;
        if ((ph != -1 && ph != SESSION_CSS) || (ph == SESSION_CSS && !can)) a->menu_snap_on = false;
        a->prev_phase = ph;
        if (a->appear_kind) {
            a->appear_s += adt > 0.05F ? 0.05F : adt;
            if (a->appear_s >= cssview_in_seconds() + 0.1F) a->appear_kind = 0, a->menu_snap_on = false;
        }
        if (a->appear_kind == 1) {
            cssview_backdrop(w, h);   // (the victory screen's ground under its last list)
            ui_render_draw(a->results_ghost, w, h);
        } else if (a->appear_kind == 2) {
            f32 gx0, gy0, gx1, gy1;
            ui_render_visible(w, h, &gx0, &gy0, &gx1, &gy1);
            theme_backdrop(a, w, h);
            const f32 gvis[4] = { gx0, gy0, gx1, gy1 };
            ShellSession gs = { false, false, false, NULL, "", a->content.nroster > 0, false, -1, a->theme_names, a->ntheme_names, &a->report };
            static UiDrawList gdl;
            theme_shell_style(a->menu_snap);
            shell_frame(a->menu_snap, &gs, gvis, &gdl, an);
            ui_render_draw(&gdl, w, h);
            flag_wisps(a->menu_snap->wisps, a->menu_snap->nwisps, (f32)((f64)an * 1e-9), gvis, w, h);
        }
        if (a->appear_kind && flow_debug()) flow_debug_white(w, h);   // (the screen under the appearing hexes, covered)
        cssview_appear(a->appear_kind ? a->appear_s / cssview_in_seconds() : -1.0F);
    }
    // the match start's countdown sign (readygo.h): the stage game's own, over the match and under the HUD (and, in the
    // match's first moments, under the select screen's view opening onto it)
    if (s && s->st.phase == SESSION_MATCH && a->settings.hud && !SDL_getenv("SM_NO_HUD") && !look_pres(a) && !vs_unseen(a))
        readygo_present(s, 0, 0, (s32)w, (s32)h);
    // (the panels' fade under the fighters, hudgame.h: the fighters' boxes through this frame's camera against the panels' boxes)
    if (s && s->st.phase == SESSION_MATCH) {
        f32 fx0, fy0, fx1, fy1;
        ui_render_visible(w, h, &fx0, &fy0, &fx1, &fy1);
        const HudView fv = { cc, ch, game_cam ? vp : NULL, w, h, fx0, fy0, fx1, fy1, prev, alpha, false, false, a->tps, a->models };
        hudgame_fade_update(s, &fv);
    } else hudgame_fade_update(NULL, NULL);
    // the players' panels in the stage game's own HUD, its 3D parts (hudgame.h), under the 2D HUD (not under Ultimate's finish camera:
    // its burst has the screen to itself, gameend.h)
    // (and the pause camera's view: the games hide it; it fades back in after, pcam_hud_fade)
    const bool closeup_hud = gameend_closeup_hides_stage(s, alpha) || mlgdir_hides_hud(s) || a->pcam_hud_gone >= 1.0F;
    if (s && s->st.phase == SESSION_MATCH && a->settings.hud && !SDL_getenv("SM_NO_HUD") && !look_pres(a) && !vs_unseen(a) && !closeup_hud && !victoryfx_ui_gone(s))
        hudgame_present_faded(s, 0, 0, (s32)w, (s32)h, 1.0F - a->pcam_hud_gone);
    // the match end's sign (readygo.h): the stage game's own "GAME!" in the same place, whatever the HUD's setting
    if (s && s->st.phase == SESSION_MATCH && !look_pres(a) && !vs_unseen(a) && !mlgdir_hides_hud(s) && !victoryfx_ui_gone(s)) readygo_end_present(s, 0, 0, (s32)w, (s32)h);
    // the HUD under the stencil (the match's first moments): drawn before the view, fading in, the holes show it
    bool hud_under = false;
    if (s && a->reveal_s >= 0.0F && a->settings.hud && !SDL_getenv("SM_NO_HUD") && !look_pres(a)) {
        f32 hx0, hy0, hx1, hy1;
        ui_render_visible(w, h, &hx0, &hy0, &hx1, &hy1);
        HudView hv = { cc, ch, game_cam ? vp : NULL, w, h, hx0, hy0, hx1, hy1, prev, alpha, a->insp.paused && !a->np, a->rewinding, a->tps, a->models };
        a->hud_dl.count = 0;
        hud_build(s, &hv, &a->hud_dl);
        const f32 fk = a->reveal_s / (REVEAL_HOLD_S + REVEAL_S);
        for (s32 i = 0; i < a->hud_dl.count; i++) {
            UiCmd *hc = &a->hud_dl.cmd[i];
            hc->rgba = (hc->rgba & 0x00FFFFFFu) | (u32)((f32)(hc->rgba >> 24) * (fk > 1.0F ? 1.0F : fk)) << 24;
        }
        ui_render_draw(&a->hud_dl, w, h);
        hud_under = true;
    }
    const u64 cv_t0 = SDL_GetTicksNS();
    // (the rhythm studio's fight preview: the studio over the window, its match in a sub-rect; no select view, loading screen or reveal)
    const bool event_view = s && s->st.phase == SESSION_EVENT;   // a special event's screen (challenger.h): all of the window's
    // (the Random button's TV clip as the audio holds it now: tv_sync hands it over before app_audio_frame, which closes the clip when the
    // select screen goes (START into LOADING), so the next frame's view drew a closed clip's picture: a crash in rnd_art, 2026-12-26)
    if (a->audio) css_random_set_tv(app_audio_tv_video(a->audio), app_audio_tv_live(a->audio));
    bool css_view = s && !a->css_fallback && !a->rfp && !event_view && cssview_frame(s, a->models, w, h);
    if (flow_debug() && s)   // ($SM_FLOW_DEBUG: each frame's phase, and whether the select screen's view drew and its reveal ran: tools/mode_flow_check.py)
        SDL_Log("flow: frame tick %llu phase %d view %d reveal %.3f", (unsigned long long)s->st.tick, (int)s->st.phase, (int)css_view, (double)a->reveal_s);
    weeb_art_sync(css_view);   // (the select screen's WEEB TRASH pictures as cards, before the shell draws them)
    if (a->appear_kind && a->appear_s < 0.5F) {
        static s32 logged;
        if (logged++ < 4) SDL_Log("select screen appearing: frame %d: view %.0f ms, whole render so far %.0f ms", (int)logged, (double)(SDL_GetTicksNS() - cv_t0) * 1e-6, (double)(SDL_GetTicksNS() - t_render) * 1e-6);
    }
    if (s && !css_view && s->st.phase == SESSION_RESULTS && !vs_unseen(a) && !session_night(&s->st) && !s->st.dh.on) cssview_backdrop(w, h);   // (night: its own black)   // the victory screen's ground: the theme's background
    if (vs_unseen(a) || a->rfp) {   // (the victory studio between its endings, its fast match, PLAY's fast replay: unseen, the studio over the window)
    } else if (event_view) {
        challenger_draw(s, w, h);
        a->stage_was = a->stage_out = false;
        if (a->stage_ghost) a->stage_ghost->count = 0;   // (the loading screen after it comes from black, not from the stage select's last picture)
    } else if (s && (!css_view || cssview_behind_stage() || a->stage_out || a->stage_was)) stage_present(a, s, css_view, w, h);
    else if (s && !css_view) ui_render_draw(&s->dl, w, h);
    if (s && !vs_unseen(a)) nighttv_bridge_draw(w, h);
    if (s && !vs_unseen(a)) victoryfx_results_draw(s, alpha, w, h);   // (light mode: the frozen frame's pieces over the opening results)
    f32 ux0, uy0, ux1, uy1;
    ui_render_visible(w, h, &ux0, &uy0, &ux1, &uy1);
    gpuprof_section(GP_HUD);
    a->hud_dl.count = 0;
    HudView v = { cc, ch, game_cam ? vp : NULL, w, h, ux0, uy0, ux1, uy1, prev, alpha, a->insp.paused && !a->np, a->rewinding, a->tps, a->models };
    if (s && !event_view && a->settings.hud && !SDL_getenv("SM_NO_HUD") && !look_pres(a) && !hud_under && !victoryfx_hud_hidden(s, alpha) && !closeup_hud && !vs_unseen(a)) {   // $SM_NO_HUD: comparison frames
        const s32 from = a->hud_dl.count;
        hud_build(s, &v, &a->hud_dl);
        if (a->pcam_hud_gone > 0.0F)   // (fading back in after the pause camera)
            for (s32 i = from; i < a->hud_dl.count; i++) {
                UiCmd *hc = &a->hud_dl.cmd[i];
                hc->rgba = (hc->rgba & 0x00FFFFFFu) | (u32)((f32)(hc->rgba >> 24) * (1.0F - a->pcam_hud_gone)) << 24;
            }
    }
    if (s && s->st.phase == SESSION_MATCH && !look_pres(a) && !vs_unseen(a) && !mlgdir_hides_hud(s) && !victoryfx_ui_gone(s)) readygo_end_hud(s, &v, a->models, &a->hud_dl);   // (GAME!: readygo.h)
    if (mlg_own && !mlg_own_ok) mlgdir_placeholder(&mf, &a->hud_dl, ux0, uy0, ux1, uy1);   // (a shot with no module yet)
    hud_net(a->np, &v, &a->hud_dl);
    hud_net_gap(a->np, a->net_drop_hold, &a->hud_dl);   // (a gap: the pause screen over everything, then the countdown)
    if (a->rf && !a->rfp && s && s->st.phase == SESSION_MATCH && rhythmfight_running(a->rf)) rhythmfight_overlay(a->rf, s->sim.world.tick, &a->hud_dl);
    if (a->tt && s && s->st.phase == SESSION_MATCH) timingtest_overlay(a->tt, s, &a->hud_dl);
    if (a->rhg.match && s && s == a->local && !look_pres(a) && !vs_unseen(a)) rhgm_overlay(&a->rhg, s, ux0, ux1, &a->hud_dl);   // (the Rhythm Game's highway, scores and judgments; its results)
    if (prclient_enabled() || a->replay.on || a->pthud.marker_n || a->bots_idle || a->pthud.speed[0] || prclient_sound_off() || a->pthud.rot[0][0])   // the playtest's line (playtest.h)
        pt_hud_draw(&a->pthud, &a->replay, s ? s->st.tick : 0, SDL_GetTicksNS(), ux0, uy0, ux1, &a->hud_dl);
    notes_hud_draw(&a->hud_dl, ux0, uy0, ux1, uy1, SDL_GetTicksNS());   // (the playtest notes' badge and transcript: notes.h)
    ui_render_draw(&a->hud_dl, w, h);
    // the stage game's own match end (gameend.h: Ultimate's ink and card, Smash 4's white), over the match and its HUD
    if (s && !look_pres(a) && !vs_unseen(a)) gameend_present(s, alpha, 0, 0, (s32)w, (s32)h);
    gpuprof_section(GP_SHELL);
    // the chooser's video preview by its popup
    if (s && a->audio) {
        if (!a->tview) a->tview = themeview_create();
        themeview_draw(a->tview, app_audio_theme(a->audio), s, w, h);
    }
    // the stage-track popup's album art, over its frame
    if (s && s->st.party.popup) {
        if (!a->sart) a->sart = songart_create();
        songart_draw(a->sart, &a->themes, a->songs, s, w, h, a->shot_path != NULL);
    }
    // the shell over everything (FRONTEND §3.10); its request is acted on after the frame
    a->overlay_dl.count = 0;
    library_poll();
    datamiss_poll(&a->dmiss, SDL_GetTicksNS());   // (a game's files lost or back: its line, once)
    if (a->audio) {   // the import loop (uisfx.h): while a game imports
        bool busy = a->sfx_loop_force == 1;
        if (!a->sfx_loop_force) {
            LibraryEntry le[LIBRARY_MAX];
            const s32 n = library_list(le, LIBRARY_MAX);
            for (s32 i = 0; i < n && !busy; i++) busy = le[i].state == LIB_BUSY;
        }
        app_audio_ui_sfx_loop(a->audio, busy);
    }
    // A finished import's game joins the content: a local session's at its next character select, the app's
    // for the next session. A netplay room keeps the games it agreed on when it was made or joined.
    // The character select's layout switched on the settings page (FRONTEND §3.13): a content rule, so a content
    // change (a local session's at its next character select). Netplay keeps the layout its room agreed on.
    if (!a->np && !a->shot_path && a->css_layout_cli < 0 && a->content.ncells &&
        a->settings.css_merged != ((a->content.flags & SESSION_CONTENT_CSS_MERGED) != 0)) {
        a->content.flags ^= SESSION_CONTENT_CSS_MERGED;
        library_request_content_change();
    }
    if (libjobs_frame(a->local, a->np != NULL, &a->content, &a->cache, &a->manifest)) {
        a->games = a->content.games;
        a->have_rom = a->content.nroster > 0;
    }
    const char *room = a->np ? a->np->room_code : "";
    theme_names_refresh(a);   // (a game opened or closed since: its themes come and go)
    ShellSession ss = { a->local || a->np, a->np != NULL, a->np && a->np->phase == NP_PLAYING, a->np ? a->np->status : NULL, room,
                        a->content.nroster > 0, netplay_watching(a->np), -1, a->theme_names, a->ntheme_names, &a->report };
    if (ss.spectating) ss.seat = a->np->w.seat_full ? 2 : a->np->w.seat_lane >= 0 ? 1 : a->np->w.want_seat ? 0 : -1;
    if (a->np) room_view_fill(a), ss.room_view = &a->room_view;
    ss.themes = a->theme_names;
    ss.nthemes = a->ntheme_names;
    {   // the shell's day / night button (FRONTEND §3.10 "Day and night"): the session's value where there is one, the setting's before it
        ss.night = a->settings.night;
        ss.night_mode = SHELL_NIGHT_SETTING;
        if (a->np) {   // a room: the host asks, everyone else reads (the lobby has no session yet: read-only at the host's value)
            const FSession *ns = netplay_fsession(a->np);
            const bool host = a->np->host && !netplay_watching(a->np) && ns;
            ss.night_mode = host ? SHELL_NIGHT_HOST : SHELL_NIGHT_READ;
            ss.night = ns ? session_night(&ns->st) : (a->content.flags & SESSION_CONTENT_NIGHT) != 0;
            bool pend;
            if (host && netplay_night_pending(a->np, &pend)) ss.night = pend;
        } else if (a->local) {
            ss.night_mode = SHELL_NIGHT_LOCAL;
            ss.night = a->night_req ? a->night_req == 2 : session_night(&a->local->st);
        }
    }
    rotation_view(a, &ss);
    SessionSong song = { 0 };   // the song heard now, for the shell's audio panel: the theme's, else the game's stage music
    credits_theme_sync(a, s);
    a->cover.kind = 0;
    if (s && a->audio) {
        u64 tid = 0;
        bool have = themeplay_now_playing(app_audio_theme(a->audio), s, &song, &tid);
        if (have && tid && song.art >= 0) {   // a theme's song: its art is one of the theme's files (the popup's key, so the cache is shared)
            a->cover.kind = 1, a->cover.theme = tid, a->cover.file = song.art;
            a->cover.key = sm_hash64(&tid, sizeof tid, 0x41525431ull + (u64)song.art);
        }
        const char *gk, *gid;
        if (!have && !themeplay_mutes_game_music(app_audio_theme(a->audio)) && app_audio_game_music(a->audio, &gk, &gid)) {
            for (s32 g = 0; g < MGAME_COUNT && !have; g++)
                if (!strcmp(kManifestGameKeys[g], gk) && a->songs) have = theme_songlib_track(a->songs, g, gid, &song) || song.title[0];
            for (s32 g = 0; g < MGAME_COUNT && have; g++)
                if (!strcmp(kManifestGameKeys[g], gk) && song.art >= 0) {
                    a->cover.kind = 2, a->cover.game = g;
                    snprintf(a->cover.track, sizeof a->cover.track, "%s", gid);
                    a->cover.key = sm_hash64(gid, strlen(gid), 0x41525432ull + (u64)g);
                }
        }
        if (!have) shell_menu_song(a, &song, &have);   // (a room on a theme with no music of its own: the shell's song plays on)
        CreditCard nc;
        const bool night_song = night_jingle_card(s, &song, &nc);   // (the night victory screen's song, a library song: its card instead)
        if (night_song) have = true, a->cover.kind = 0;
        if (have) ss.song_title = song.title, ss.song_artist = song.artist;
        if (night_song) credit_push("music", "now", &nc);
        else credits_now_card(a, &song, have);
    } else {
        bool have = false;
        shell_menu_song(a, &song, &have);
        if (have) ss.song_title = song.title, ss.song_artist = song.artist;
        credits_now_card(a, &song, have);
    }
    // the room's code into the log's name, once known (applog.h)
    if (a->np && a->np->room_code[0] && strcmp(a->logged_room, a->np->room_code)) {
        snprintf(a->logged_room, sizeof a->logged_room, "%s", a->np->room_code);
        applog_room(a->logged_room);
    }
    if (!studio_up()) {   // (the studio covers the window: no shell under it)
        if (!ss.running && !a->shell.open) shell_open(&a->shell, SHELL_HOME);   // no session: the shell is all there is
        f32 vis[4] = { ux0, uy0, ux1, uy1 };
        u64 st_t0 = SDL_GetTicksNS();
        theme_shell_style(&a->shell);
        // (the select screen's "CONTROLS P1: ..." line is no longer drawn: ctlroom_css_line stays for a later use)
        controls_sync(a);   // (before the pages draw: the session's state; after the last frame's changes: the frames owed)
        ShellAction act = shell_frame(&a->shell, &ss, vis, &a->overlay_dl, st_t0);   // (no menu sounds here: the game's screens only)
        if (act != SHELL_ACT_NONE) a->shell_action = act;
        {   // the shell's own sounds (uisfx.h): the frame's event
            const UiSfxEvent ev = shell_sfx_take(&a->shell);
            if (ev != UISFX_NONE && a->audio) app_audio_ui_sfx(a->audio, (s32)ev);
        }
        controls_sync(a);   // (a profile, a pick or the rules changed on the pages: the remaps, the frames owed)
        if (!a->insp.hide_shell && !(flow_debug() && !s)) {   // ($SM_FLOW_DEBUG: the shell alone is its white backdrop)
            ui_render_draw(&a->overlay_dl, w, h);
            if (a->shell.open && a->shell.screen == SHELL_TROPHY) trophyscreen_scene(w, h, vis);   // (the trophy on its stand, over the page's stage)
            if (a->shell.open && a->shell.screen == SHELL_ASSETS) assetscreen_scene(w, h, vis);    // (the thumbnails, or the viewer's model)
            if (a->shell.cover_on && a->cover.kind) {   // the song card's real cover over its placeholder
                if (!a->sart) a->sart = songart_create();
                songart_draw_at(a->sart, a->cover.key, cover_path, a, a->shell.cover[0], a->shell.cover[1], a->shell.cover[2], a->shell.cover[3], w, h,
                                a->shot_path != NULL, a->shell.cover_alpha);
            }
            for (s32 i = 0; i < a->shell.ncredit_thumb; i++) {   // the attribution cards' pictures over their frames
                if (!a->sart) a->sart = songart_create();
                s_credit_thumb_key = a->shell.credit_thumb[i].key;
                const f32 *r = a->shell.credit_thumb[i].r;
                songart_draw_at(a->sart, s_credit_thumb_key, credit_thumb_path, a, r[0], r[1], r[2], r[3], w, h, a->shot_path != NULL, 1.0F);
            }
            flag_wisps(a->shell.wisps, a->shell.nwisps, a->shot_path ? 10.0F : (f32)((f64)st_t0 * 1e-9), vis, w, h);   // the buttons' outlines
        }
        u64 st_ns = SDL_GetTicksNS() - st_t0;
        stutter_phase(ST_SHELL, st_ns);
        g_st_nested += st_ns;
    }
    {   // a game's files lost, a match that couldn't load (datamiss.h): its line over everything for a few seconds
        const char *line = datamiss_line(&a->dmiss, SDL_GetTicksNS());
        if (line) {   // (two rows split at a space near the middle; each drawn in pieces, a text command holding UI_TEXT_MAX - 1 bytes)
            a->hud_dl.count = 0;
            const size_t len = strlen(line);
            size_t cut = len / 2;
            while (cut < len && line[cut] != ' ') cut++;
            const char *row[2] = { line, cut < len ? line + cut + 1 : "" };
            const size_t rlen[2] = { cut, cut < len ? len - cut - 1 : 0 };
            const size_t most = rlen[0] > rlen[1] ? rlen[0] : rlen[1];
            const f32 avail = ux1 - ux0 - 8.0F, tw = (f32)most * 2.6F * UI_TEXT_ADVANCE, th = tw > avail ? 2.6F * avail / tw : 2.6F;
            const f32 bw = (f32)most * th * UI_TEXT_ADVANCE + 4.0F, bx = (ux0 + ux1 - bw) * 0.5F, by = uy0 + 3.0F;
            uidl_rect(&a->hud_dl, bx, by, bw, 2.0F * th + 4.0F, ui_rgba(60, 14, 14, 230));
            for (s32 r = 0; r < 2; r++)
                for (size_t at = 0; at < rlen[r]; at += 40) {
                    char piece[48];
                    snprintf(piece, sizeof piece, "%.*s", (int)(rlen[r] - at < 40 ? rlen[r] - at : 40), row[r] + at);
                    uidl_text(&a->hud_dl, bx + 2.0F + (f32)at * th * UI_TEXT_ADVANCE, by + 1.5F + (f32)r * (th + 1.0F), th, ui_rgba(255, 220, 200, 255), piece);
                }
            ui_render_draw(&a->hud_dl, w, h);
        }
    }
    if (rw_world && rw_backup) memcpy(&s->sim.world, rw_backup, fsession_world_bytes());   // (the rewind's frame is drawn: the session's World back)
    gpuprof_section(GP_IMGUI);
    gfx_pass_end(a->gfx);   // (gpu backend: ends the screen's pass; a no-op when none is open)
    a->shell.theme_names = a->theme_names;
    a->shell.ntheme_names = a->ntheme_names;
    // lab mode (labctl.h): this machine may edit while it plays (a local match, or a seat in a room that is playing); the panel's
    // queued commits go to the session one at a time, as it takes them
    a->insp.lab.packs = a->packs;
    a->insp.lab.in_room = a->np != NULL;
    if (!a->insp.lab.next_pack_set) a->insp.lab.next_pack = a->pack_hash;
    a->insp.lab.can_edit = a->np ? a->np->phase == NP_PLAYING && !netplay_watching(a->np) : a->local != NULL;
    if (a->imgui) imgui_ui_frame(s, a->last_in, &a->insp, &a->shell);
    pause_menu_frame(a);   // (LAB MODE taken in the pause menu: the panel shows or hides)
    lab_drain(&a->insp.lab, lab_sink, a);
    if (a->insp.lab.next_pack_set) {   // (the Packs tab's pick: the next game or room, and the room this machine hosts when it is at its character select)
        a->pack_hash = a->insp.lab.next_pack;
        a->insp.lab.next_pack_set = false;
        if (a->np && a->np->me == 0 && !netplay_set_pack(a->np, a->pack_hash))
            snprintf(a->insp.lab.save_note, sizeof a->insp.lab.save_note, "The room's pack changes only at the character select; it is kept for the next room you host.");
    }
    if (a->insp.skin_studio) {   // the inspector's button
        a->insp.skin_studio = false;
        studio_open(a, NULL);
    }
    gpuprof_frame_end();
    if (capture_path) capture(a, w, h, capture_path, s ? s->st.tick : 0);
    a->perf_drawn_ns = SDL_GetTicksNS();
    gpuprof_cpu_add(GPC_RENDER, a->perf_drawn_ns - t_render);
    perfgl_frame_end();
    rf_idle(a, true);   // (the swap's wait for the display)
    gfx_frame_submit(a->gfx);
    rf_idle(a, false);
    mesh_frame_end();
    u64 swap_ns, sync_ns;
    gfx_last_submit(a->gfx, &swap_ns, &sync_ns);
    {   // the governor (perfgov.h): this frame's cost, a live match's game
        const u64 fs_ns = a->last_ns;
        PerfFrame pf = { perf_match_game(a, s, false), perf_safe(s), (f32)((f64)(a->perf_drawn_ns - fs_ns) * 1e-6), perfgl_gpu_ms(),
                         a->perf_frame_ns && fs_ns > a->perf_frame_ns ? (f32)((f64)(fs_ns - a->perf_frame_ns) * 1e-6) : 0.0F };
        a->perf_frame_ns = fs_ns;
        if (perfgov_frame(&a->settings, &pf) && !a->shot_path) a->shell.settings.dirty = true;
    }
    {   // the stutter log's shares: the draw (less the nested assets and shell), the swap and its waits
        u64 drawn = a->perf_drawn_ns - t_render;
        stutter_phase(ST_RENDER, drawn > g_st_nested ? drawn - g_st_nested : 0);
        stutter_phase(ST_SWAP, swap_ns + sync_ns + gfx_last_pace(a->gfx));
        g_st_nested = 0;
    }
    gpuprof_cpu_add(GPC_SWAP, swap_ns + sync_ns + gfx_last_pace(a->gfx));
}

// --- frame pacing and latency (FRONTEND §3.9) ----------------------------------------------------

// Whether this frame is display-paced (the header above): local play, the setting on with vsync, a
// refresh that is a multiple of 60 Hz, 100% speed, and swaps that really wait for the display (the
// smoothed frame time at least 70% of a refresh; an occluded window's swap doesn't wait).
static bool display_paced(App *a, u64 now, u64 dt)
{
    if (!a->refresh_check_ns || now - a->refresh_check_ns > 1000000000ull) {
        a->refresh_check_ns = now;
        const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(a->win));
        f32 hz = m ? m->refresh_rate : 0.0F;
        s32 div = (s32)(hz / 60.0F + 0.5F);
        if (hz != a->refresh_hz) SDL_Log("display: %.2f Hz", (double)hz);
        a->refresh_hz = hz;
        a->vdiv = div >= 1 && div <= 4 && hz > 58.0F * (f32)div && hz < 62.0F * (f32)div ? div : 0;
    }
    a->ema_dt = a->ema_dt ? (u64)((s64)a->ema_dt + ((s64)dt - (s64)a->ema_dt) / 8) : dt;
    if (a->np || a->settings.pacing != PACING_DISPLAY || !a->settings.vsync || !a->vdiv || a->insp.speed_percent != 100 || a->pt_step)
        return false;
    f64 period = 1e9 / (f64)a->refresh_hz;
    return (f64)a->ema_dt > 0.7 * period;
}

// The FRAME RATE (perfgov.h frame_div: the knob, or the governor's step below its ladder): a tick drawn every 2nd or 3rd. With vsync
// on and display pacing, the device presents every frame_div-th refresh (a swap interval) and display pacing counts the refreshes, so
// each frame steps frame_div ticks at the display's speed. Without a swap interval (the gpu backend, a driver without the control,
// vsync off) the frame waits here: under vsync to a refresh short of its slot (the swap waits the rest), else to frame_div ticks of
// the clock since the last frame began. Before the frame's clock is read, as --fps-cap.
static void frame_rate_pace(App *a)
{
    const s32 div = a->headless && !SDL_getenv("SM_PERF_DIV") ? 1 : perfgov_knobs(&a->settings, perf_match_game(a, app_session(a), false)).frame_div;
    a->frame_div = div >= 1 && div <= 3 ? div : 1;
    const s32 want = a->settings.vsync && a->applied_vsync && a->frame_div > 1 && a->vdiv ? a->frame_div * a->vdiv : 1;
    if (want != a->swap_interval && a->gfx && !a->headless) {
        a->swap_interval_ok = gfx_set_swap_interval(a->gfx, want);
        a->swap_interval = want;
        if (want > 1) SDL_Log("pacing: frame rate %d fps (%s)", 60 / a->frame_div, a->swap_interval_ok ? "the swap every few refreshes" : "the frame loop waits");
    }
    if (a->frame_div <= 1) {
        a->div_last_ns = 0;
        return;
    }
    if (a->swap_interval > 1 && a->swap_interval_ok && a->locked) return;
    const u64 t = SDL_GetTicksNS();
    // (does the swap wait for the display? the last frame's swap, GPU sync and limiter time against a refresh: a hidden window's,
    // vsync off or an occluded one doesn't, and then this wait is the whole of the frame's slot)
    u64 sw = 0, sy = 0;
    if (a->gfx) gfx_last_submit(a->gfx, &sw, &sy);
    const f64 per = a->refresh_hz > 20.0F ? 1e9 / (f64)a->refresh_hz * (f64)(a->vdiv ? a->vdiv : 1) : 1e9 / 60.0;
    const bool swap_waits = a->settings.vsync && !a->headless && (f64)(sw + sy + (a->gfx ? gfx_last_pace(a->gfx) : 0)) > 0.25 * per;
    const u64 wait = (u64)(swap_waits ? ((f64)(a->frame_div - 1) + 0.125) * per : (f64)a->frame_div * 1e9 / 60.0);
    if (a->div_last_ns && t < a->div_last_ns + wait) {   // (an away section: the device's thread mixes meanwhile, audioown.h)
        audioown_away_begin();
        SDL_DelayPrecise(a->div_last_ns + wait - t);
        audioown_away_end();
    }
    a->div_last_ns = SDL_GetTicksNS();
}

static u64 rng_next(App *a)
{
    a->rng ^= a->rng << 13;
    a->rng ^= a->rng >> 7;
    a->rng ^= a->rng << 17;
    return a->rng;
}

enum { LAT_POLL_TO_SWAP, LAT_SWAP, LAT_SYNC, LAT_PACE, LAT_FRAME, LAT_PROBE, LAT_PROBE_FRAMES, LAT_N };
static void lat_add(App *a, s32 k, u64 v)
{
    a->lat_sum[k] += v;
    a->lat_n[k]++;
    if (v > a->lat_max[k]) a->lat_max[k] = v;
}

// SM_LATENCY: per second, the pipeline's timings. poll->swap: the last tick's input read to the swap
// call that shows it; swap / sync: the swap call and the GPU wait; pace: the Windows frame limiter's sleep
// after them (gfx.h); frame: the loop period.
// SM_LATPROBE: a synthetic input arrives at a random moment (uniform against the frame phase); probe
// is its arrival to the return of the first swap whose picture holds its tick, plus, interpolated,
// the (1 - alpha) of a tick that picture trails it by; in ms and refreshes. On this Mac the swap
// returns when its frame flips (FRONTEND §3.9), so that is the frame's hand-over to the compositor; on
// Windows the limiter's sleep after the swap isn't counted (the frame was handed over before it).
// SM_LATPROBE_SECS=N quits after N s with the totals.
// Returns true when the run should quit.
static bool latency_frame(App *a, u64 now, s32 ticks, f32 alpha)
{
    u64 swap, sync, end = SDL_GetTicksNS();
    gfx_last_submit(a->gfx, &swap, &sync);
    if (!a->lat_start_ns) a->lat_start_ns = end;
    a->lat_frames++;
    a->lat_ticks += (u32)ticks;
    a->lat_hist[ticks < 3 ? ticks : 3]++;
    if (ticks > 0 && a->perf_drawn_ns > a->lat_poll_ns) lat_add(a, LAT_POLL_TO_SWAP, a->perf_drawn_ns - a->lat_poll_ns);
    lat_add(a, LAT_SWAP, swap);
    lat_add(a, LAT_SYNC, sync);
    lat_add(a, LAT_PACE, gfx_last_pace(a->gfx));
    if (a->lat_last_ns) lat_add(a, LAT_FRAME, now - a->lat_last_ns);
    a->lat_last_ns = now;
    FSession *s = app_session(a);
    if (a->lat_probe_tick && s) {
        bool interp = a->settings.interpolate && !a->locked;
        u64 t = s->st.tick;
        if (t >= a->lat_probe_tick) {
            // interpolated, the picture is the state (1 - alpha) of a tick behind the newest one
            u64 v = end - gfx_last_pace(a->gfx) - a->lat_probe_at + (interp ? (u64)((1.0 - (f64)alpha) * 1e9 / 60.0) : 0);
            lat_add(a, LAT_PROBE, v);
            f64 period = a->refresh_hz > 0.0F ? 1e9 / (f64)a->refresh_hz : 1e9 / 60.0;
            lat_add(a, LAT_PROBE_FRAMES, (u64)((f64)v / period * 1000.0));
            a->lat_probe_at = a->lat_probe_tick = 0;
        }
    }
    if (!a->lat_sec_ns) a->lat_sec_ns = end;
    if (end - a->lat_sec_ns >= 1000000000ull) {
        f64 ms[LAT_N], mx[LAT_N];
        for (s32 k = 0; k < LAT_N; k++) {
            ms[k] = a->lat_n[k] ? (f64)a->lat_sum[k] / (f64)a->lat_n[k] * 1e-6 : 0.0;
            mx[k] = (f64)a->lat_max[k] * 1e-6;
        }
        SDL_Log("latency: %s pacing (%.2f Hz, vdiv %d), interp %d, gpu sync %d: %u frames %u ticks [0:%u 1:%u 2:%u 3+:%u]; "
                "poll->swap %.2f (max %.2f) ms; swap %.2f (max %.2f); sync %.2f (max %.2f); pace %.2f (max %.2f); frame %.2f (max %.2f); adapter %s",
                a->locked ? "display" : "timer", (double)a->refresh_hz, (int)a->vdiv, a->settings.interpolate ? 1 : 0,
                a->settings.gpu_sync ? 1 : 0, a->lat_frames, a->lat_ticks, a->lat_hist[0], a->lat_hist[1], a->lat_hist[2],
                a->lat_hist[3], ms[LAT_POLL_TO_SWAP], mx[LAT_POLL_TO_SWAP], ms[LAT_SWAP], mx[LAT_SWAP], ms[LAT_SYNC],
                mx[LAT_SYNC], ms[LAT_PACE], mx[LAT_PACE], ms[LAT_FRAME], mx[LAT_FRAME], gcadapter_open() ? "open" : "none");
        if (a->lat_n[LAT_PROBE])
            SDL_Log("latency probe: %llu inputs so far, arrival -> swap return %.2f ms avg (max %.2f), %.2f refreshes avg",
                    (unsigned long long)a->lat_n[LAT_PROBE], ms[LAT_PROBE], mx[LAT_PROBE], ms[LAT_PROBE_FRAMES]);
        // the run's probe totals stay; the rest restarts each second
        for (s32 k = 0; k < LAT_PROBE; k++) a->lat_sum[k] = a->lat_max[k] = a->lat_n[k] = 0;
        a->lat_frames = a->lat_ticks = 0;
        memset(a->lat_hist, 0, sizeof a->lat_hist);
        a->lat_sec_ns = end;
    }
    if (!a->lat_quit_ns || end - a->lat_start_ns < a->lat_quit_ns) return false;
    if (a->lat_n[LAT_PROBE])
        printf("LATPROBE pacing=%s interp=%d gpu_sync=%d hz=%.2f n=%llu avg_ms=%.2f max_ms=%.2f avg_refreshes=%.3f\n",
               a->locked ? "display" : "timer", a->settings.interpolate ? 1 : 0, a->settings.gpu_sync ? 1 : 0,
               (double)a->refresh_hz, (unsigned long long)a->lat_n[LAT_PROBE],
               (f64)a->lat_sum[LAT_PROBE] / (f64)a->lat_n[LAT_PROBE] * 1e-6, (f64)a->lat_max[LAT_PROBE] * 1e-6,
               (f64)a->lat_sum[LAT_PROBE_FRAMES] / (f64)a->lat_n[LAT_PROBE] * 1e-3);
    fflush(stdout);
    return true;
}

// --- SDL callbacks -----------------------------------------------------------------------------

// The sound's settings this frame: off while the playtest mutes this side (docs/PLAYTEST.md "Sound": the router's state,
// by default off while it plays the emulator alone, so only the live side is heard; --muted; Shift+F9), and off while the
// playtest's speed is not 1x or is paused (speed_update). Off is the master gain at 0 (audio.c): the mixer keeps running.
static const LocalSettings *audio_settings(App *a)
{
    static LocalSettings muted;
    if (!prclient_sound_off() && !a->pt_step && !a->pt_paused) return &a->settings;
    muted = a->settings;
    muted.sound = false;
    return &muted;
}

static void apply_settings(App *a)
{
    if (a->settings.vsync != a->applied_vsync) {
        gfx_set_vsync(a->gfx, a->settings.vsync);
        a->applied_vsync = a->settings.vsync;
    }
    gfx_set_gpu_sync(a->gfx, a->settings.gpu_sync);
    input_set_gc_direct(a->settings.gc_direct && !a->no_pads && !a->shot_path);
    input_set_padrouter((a->padrouter_cli || a->settings.padrouter) && !a->shot_path, a->padrouter_port);
    if (a->settings.fullscreen != a->applied_fullscreen && !a->headless) {
        SDL_SetWindowFullscreen(a->win, a->settings.fullscreen);
        a->applied_fullscreen = a->settings.fullscreen;
    }
}

// The skin studio over everything (studio.h): --skin-studio, or the inspector's button.
static void studio_open(App *a, const StudioArgs *args)
{
    StudioEnv env;
    memset(&env, 0, sizeof env);
    env.models = a->models;
    env.imp = a->imp;
    env.manifest = &a->manifest;
    env.themes_user_dir = a->studio_user_themes;
    env.themes_sample_dir = a->studio_sample_themes;
    env.synchronous = a->imp == NULL;
    skinstudio_open(&env, args);
}

// The portrait studio over everything (studio.h): --portrait-studio.
static void portrait_studio_open(App *a, const PortraitStudioArgs *args)
{
    PortraitStudioEnv env;
    memset(&env, 0, sizeof env);
    env.models = a->models;
    env.imp = a->imp;
    env.content = &a->content;
    env.path = a->portraits_path;
    portraitstudio_open(&env, args);
}

// The art studio over everything (studio.h): --art-studio.
static void art_studio_open(App *a)
{
    ArtStudioEnv env;
    memset(&env, 0, sizeof env);
    env.models = a->models;
    env.content = &a->content;
    env.faces = &a->art_faces;
    env.masks = &a->art_masks;
    env.path = a->faces_path;
    ArtStudioArgs aa = { a->studio_args.fighter, a->studio_args.costume < 0 ? 0 : a->studio_args.costume };
    artstudio_open(&env, &aa);
}

// The pose studio over everything (studio.h): --pose-studio.
static void pose_studio_open(App *a)
{
    PoseStudioEnv env;
    memset(&env, 0, sizeof env);
    env.models = a->models;
    env.imp = a->imp;
    env.content = &a->content;
    env.path = a->bake_spec_path;
    env.content_for = studio_content_for;
    env.pads = studio_pads;
    env.user = a;
    PoseStudioArgs pa = { a->studio_args.game, a->studio_args.fighter, a->studio_args.costume < 0 ? 0 : a->studio_args.costume, a->studio_args.motion,
                          a->studio_frame, a->studio_view };
    posestudio_open(&env, &pa);
}

// The look studio's stage 3 (studio.h LookStudioMatch): a local session of its own, straight into LOADING on the game's
// reference stage with up to four of the twelve, every player standing (neutral input, a->look_match), no HUD.
static void look_match_stop(void *user)
{
    App *a = user;
    if (!a->look_match) return;
    app_audio_detach(a->audio);
    fsession_free(a->local);
    free(a->local);
    a->local = NULL;
    a->ring_count = a->ring_head = 0;
    a->loading = a->holding = false;
    if (a->mcam.active) matchcam_reset(&a->mcam);
    a->look_match = false;
    a->vs_ending = a->vs_parked = a->vs_rec = a->vs_clip_ok = a->vs_pending = false;   // (the kept ending was this session's)
    if (a->vs_ff) app_audio_set_game_quiet(a->audio, false);
    a->vs_ff = false;
    matchshot_plan(false, NULL, NULL, 0);
    a->vs_n = 0, a->vs_decided = 0;
}

static bool look_match_start(void *user, s32 game, const s32 *cells, s32 n)
{
    App *a = user;
    look_match_stop(a);
    const SessionContent *c = &a->content;
    s32 si = models_ref_stage(c, game);
    if (a->local || a->np || si < 0 || n < 1) return false;
    a->local = calloc(1, sizeof *a->local);
    a->content.pack_hash = 0;   // (the look studio's matches never use a pack)
    const char *seed = getenv("SM_VS_SEED");   // dev: the same match every run (the studio's comparisons)
    fsession_init(a->local, &a->content, (FSessionAssets){ local_assets, &a->cache }, seed ? (u32)strtoul(seed, NULL, 0) | 1u : (u32)SDL_GetTicks() | 1u);
    fsession_set_packs(a->local, a->packs);
    fsession_set_room(a->local, 1u);
    a->ring_state = fsession_state_size();
    if (!a->ring) a->ring = malloc(a->ring_state * REWIND_TICKS);
    a->ring_count = a->ring_head = 0;
    MenuState *m = &a->local->st.menus;
    s32 np = 0;
    for (s32 i = 0; i < n && np < SESSION_MAX_PLAYERS; i++) {
        const s32 e = cells[i] >= 0 ? session_cell_entry(c, cells[i], game) : -1;
        if (e < 0 || !c->roster[e].ok) continue;
        m->active[np] = m->ready[np] = 1, m->pick[np] = (s16)cells[i], m->game[np] = (u8)game;
        if (a->vs_on && (a->vs_cpu_req >> i & 1u)) m->cpu |= (u8)(1u << np), m->cpu_level[np] = (u8)a->vs_level;   // (the victory studio's CPUs)
        np++;
    }
    if (a->vs_on) {   // the victory studio's rules: its stocks and stage, its day or night
        if (a->vs_stocks > 0) m->stocks = (u8)a->vs_stocks;
        if (a->vs_stage >= 0 && a->vs_stage < c->nstages && c->stages[a->vs_stage].ok) si = a->vs_stage;
        a->local->st.room.night = a->vs_night ? 1 : 0;
    }
    if (!np) {
        fsession_free(a->local);
        free(a->local);
        a->local = NULL;
        return false;
    }
    m->stage = (s16)si;
    a->look_match = true;
    MatchDesc d = fsession_desc_from_menus(a->local);
    fsession_start_loading(a->local, &d);
    return true;
}

static s32 look_match_phase(void *user)
{
    App *a = user;
    return a->look_match && a->local ? (s32)a->local->st.phase : -1;
}

static void look_match_rect(void *user, s32 x, s32 y, s32 w, s32 h)
{
    App *a = user;
    a->look_rect[0] = x, a->look_rect[1] = y, a->look_rect[2] = w, a->look_rect[3] = h;
}

// The rhythm studio's scene preview (rhstudio.h RhStudioMatch): the look studio's kind of local session (a sub-rect, neutral input, no HUD) on
// The rhythm studio's record mode (RhStudioEnv.pads): every connected gamepad (SDL pads, each adapter port, the router's ports), as Melee
// reads it; never the keyboard (its keys are the studio's). Read at the iterate's top (rh_studio_pad_poll), with its time.
static void rh_studio_pad_poll(App *a)
{
    a->rh_npads = 0;
    InputDevice dev[16];
    const s32 n = input_devices(dev, 16);
    for (s32 i = 0; i < n && a->rh_npads < (s32)(sizeof a->rh_pads / sizeof a->rh_pads[0]); i++) {
        RhStudioPad *p = &a->rh_pads[a->rh_npads];
        if (dev[i].kind != INPUT_DEV_PAD || !input_device_state(&a->settings, dev[i].kind, dev[i].index, MGAME_MELEE, &p->pad)) continue;
        p->slot = dev[i].index, p->ns = SDL_GetTicksNS();
        snprintf(p->name, sizeof p->name, "%s", dev[i].name);
        if (dev[i].gc_port >= 0) snprintf(p->tag, sizeof p->tag, "port %d", (int)dev[i].gc_port + 1);
        else if (dev[i].rt_port >= 0) snprintf(p->tag, sizeof p->tag, "router %d", (int)dev[i].rt_port + 1);
        else snprintf(p->tag, sizeof p->tag, "pad %d", (int)dev[i].index + 1);
        a->rh_npads++;
    }
}

static s32 rh_studio_pads(void *user, RhStudioPad *out, s32 max)
{
    App *a = user;
    const s32 n = a->rh_npads < max ? a->rh_npads : max;
    memcpy(out, a->rh_pads, (size_t)n * sizeof *out);
    return n;
}

// (RhStudioEnv.pad_samples: a pad's time-stamped changes, input.h)
static s32 rh_studio_pad_samples(void *user, s32 slot, RhPadSample *out, s32 cap, const char **timing, const char **label)
{
    App *a = user;
    const InputTiming tm = input_stamp_timing(slot);
    *timing = input_timing_key(tm), *label = input_timing_label(tm);
    if (tm == INPUT_TIMING_FRAME) return -1;
    static InputStamped buf[512];
    const s32 n = input_stamp_drain(&a->settings, slot, MGAME_MELEE, buf, cap < 512 ? cap : 512);
    for (s32 i = 0; i < n; i++) out[i].ns = buf[i].ns, out[i].pad = buf[i].pad;
    return n;
}

// The rhythm studio's fight preview ends (RhStudioMatch stop): its conductor and its match.
static void rh_preview_stop(void *user)
{
    App *a = user;
    if (a->rfp) {   // (the fight preview's conductor goes with its match)
        if (a->rfa.on) {   // (an offline preview's --audio-wav: its hit sounds against the notes, as --rhythm-fight reports them)
            rfaudio_finish(&a->rfa, a->rf, stdout);
            printf("rhythm studio: fight sound: %s, %u blobs (%u fallbacks)\n", kRfSoundNames[a->rfp_sound], (unsigned)a->rf_blob_n, (unsigned)a->rf_blob_fallback);
            fflush(stdout);
            rfaudio_free(&a->rfa);
            a->rfp_sounds = false;
        }
        rhythmfight_destroy(a->rf);
        a->rf = NULL, a->rfp = a->rfp_armed = false, a->rfp_mode = 0;
        app_audio_set_music_quiet(a->audio, false);
        app_audio_set_event_shape(a->audio, NULL, NULL);
        free(a->rfp_tgt);
        a->rfp_tgt = NULL, a->rfp_ntgt = 0;
    }
    look_match_stop(a);
}

// The rhythm fight's snapped hit sound (RfConfig.snap_peaks; research/ui/rhythm_fight.md §12): a contact planned whole ticks early has its hit
// sound delayed by the rest, its peak on the beat. (The game's sound effect events: rhythmfight_sfx, the id and its flags.)
static f32 rf_snap_ms(const App *a, const AppAudioEvent *e)
{
    u32 id, flags;
    return a->rf && rhythmfight_sfx(a->rf, e->kind, e->args, (u32)(sizeof e->args / sizeof e->args[0]), &id, &flags) ? rhythmfight_snap_delay(a->rf, e->tick, id) : 0.0F;
}

// The BLOB (research/ui/rhythm_fight.md §13, §13.1; RF_SND_BLOB, and RF_SND_BURST's synthetic hit): each planned contact's one sound
// (rhythmfight_blob_pick: its hit sound, else, a dodge too, the loudest one around it; never none while the contact starts any) is the only game
// sound heard. Its voices keep one envelope (rf_blob_hold, then a fall over rf_blob_decay) and the mixer delays them, at the first one's start,
// so its anchor (rfaudio's measured attack) lands on the note's first frame: the planned target + the shift; a late one plays at once (trimmed),
// never muted. Every other game sound plays at rf_others (0: muted). The note's time from now: the song's
// render position in the studio's live preview, else whole ticks from the event's (an offline run renders each tick's audio after its step).
static void rf_blob_shape(App *a, const AppAudioEvent *e, AppAudioShape *s, s32 mode)
{
    u32 hit, flags;
    if (!rhythmfight_sfx(a->rf, e->kind, e->args, (u32)(sizeof e->args / sizeof e->args[0]), &hit, &flags)) return;   // (not a game sound effect: the announcer's calls)
    u64 target = 0;
    const s32 pick = rhythmfight_blob_pick(a->rf, e->tick, hit, flags, &a->rf_blob, &target);
    if (!pick) {
        s->gain = a->rf_others;
        return;
    }
    a->rf_blob_n++, a->rf_blob_fallback += pick == 2;
    const u64 note = target + (u64)rf_shift(a);
    f64 note_ms = ((f64)(s64)(note - e->tick)) * 1000.0 / 60.0;
    f64 render_s;
    if (a->rfp && a->rfp_mode == 1 && app_audio_rhythm_render(a->audio, &render_s)) note_ms = (f64)((s64)note - a->rfp_origin) / 0.06 - render_s * 1000.0;
    if (note_ms < 0.0) note_ms = 0.0;
    if (mode == RF_SND_BURST) {   // (the comparison: a synthetic hit on the note, the game's own muted)
        s->gain = 0.0F;
        app_audio_burst(a->audio, (f32)note_ms - 0.5F, 0.9F);
        return;
    }
    s->hold_ms = a->rf_blob_hold > 0.0F ? a->rf_blob_hold : RF_BLOB_HOLD_MS, s->decay_ms = a->rf_blob_decay > 0.0F ? a->rf_blob_decay : RF_BLOB_DECAY_MS;
    s->note_ms = (f32)note_ms, s->anchor_ms = rfaudio_blob_anchor(&a->rfa, hit), s->trim_ms = a->rf_blob_trim_set ? a->rf_blob_trim : RF_BLOB_TRIM_MS;
    if (SDL_getenv("SM_RF_GATE_LOG"))
        SDL_Log("rhythm fight: blob: tick %u sound %u note %llu in %.1f ms, anchor %.1f ms%s", (unsigned)e->tick, (unsigned)hit, (unsigned long long)note, note_ms, (double)s->anchor_ms,
                pick == 2 ? " (fallback)" : "");
}

// The fight's sound mode now: the studio's (rfp_sound) in its preview, else --rf-sound.
static s32 rf_sound_mode(const App *a) { return a->rfp ? a->rfp_sound : a->rf_sound; }

// The fight's game sounds (app_audio_set_event_shape): the blob or burst (above), or the snap's delay and the sound gate: an event's level
// from its time against the nearest targets (the studio: its song time, its match tick from the armed origin as the targets were mapped;
// --rhythm-fight: its tick against the notes). Before the arm, or with the gate off, every sound plays at 1.
static void rf_event_shape(void *user, const AppAudioEvent *e, AppAudioShape *s)
{
    App *a = user;
    if (!a->rf) return;
    const s32 mode = rf_sound_mode(a);
    if (mode == RF_SND_BLOB || mode == RF_SND_BURST) {
        rf_blob_shape(a, e, s, mode);
        return;
    }
    s->delay_ms = rf_snap_ms(a, e);
    const bool log = SDL_getenv("SM_RF_GATE_LOG") != NULL;   // (dev: every sound event's place, the gate on or off)
    const bool gate = a->rfp ? a->rfp_gate : mode == RF_SND_GATE;
    if (!a->rfp && gate && !a->rf_chart) {   // (--rhythm-fight on the BPM grid: the nearest notes, the beats + the shift)
        const f64 tpb = 3600.0 / (f64)a->rfc.bpm, t = (f64)e->tick - (f64)rf_shift(a);
        const s64 n0 = (s64)floor(t / tpb);
        bool in = false;
        for (s64 n = n0; n <= n0 + 1 && !in; n++) {
            const f64 b = floor((f64)n * tpb + 0.5);
            in = (t - b) * 1000.0 / 60.0 >= -(f64)a->rfp_gate_pre && (t - b) * 1000.0 / 60.0 <= (f64)a->rfp_gate_post;
        }
        if (!in) s->gain = a->rfp_gate_out;
        return;
    }
    if (!a->rfp_armed || (!gate && !log)) return;
    const f64 ms = (f64)((s64)e->tick - a->rfp_origin) / 0.06;
    u32 lo = 0, hi = a->rfp_ntgt;   // (the first target at or after the event's tick: it and the one before are the nearest)
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (a->rfp_tgt[mid] < e->tick) lo = mid + 1;
        else hi = mid;
    }
    bool in = false;
    for (u32 k = lo > 0 ? lo - 1 : 0; k <= lo && k < a->rfp_ntgt && !in; k++) {
        const f64 t = (f64)((s64)a->rfp_tgt[k] - a->rfp_origin) / 0.06;
        in = ms >= t - (f64)a->rfp_gate_pre && ms <= t + (f64)a->rfp_gate_post;
    }
    if (log)
        SDL_Log("rhythm studio: fight: sound gate: tick %u song %.1f ms kind %#x sound %u %s%s", (unsigned)e->tick, ms, (unsigned)e->kind, (unsigned)e->args[0], in ? "inside" : "outside",
                s->delay_ms > 0.0F ? " (snapped)" : "");
    if (gate && !in) s->gain = a->rfp_gate_out;
}

// The conductor's alignment and rfaudio's leads for a sound mode: with `snap`, the blob moves a contact only when its anchor (plus the script
// slot) is past the shift's slack (rfaudio_set_blob), rounded up; without, such a blob's start is trimmed instead. Gate and all: §12's snap.
static void rf_sound_apply(App *a, s32 mode, bool snap)
{
    const bool blob = mode == RF_SND_BLOB;
    rfaudio_set_blob(&a->rfa, blob, (f32)rf_shift(a) * 1000.0F / 60.0F, (u32)rf_shift(a));
    const bool align = blob ? snap || a->rf_blob_align : snap;   // (the blob's "snap": the plan moved for a late attack)
    if (a->rf) rhythmfight_set_align(a->rf, align, align);   // (from the next plan on)
}

static void rh_fight_sound(void *user, s32 mode, bool gate, f32 pre_ms, f32 post_ms, f32 outside_db, bool snap)
{
    App *a = user;
    a->rfp_gate = gate && mode == RF_SND_GATE, a->rfp_gate_pre = pre_ms, a->rfp_gate_post = post_ms;
    a->rfp_gate_out = outside_db <= RHS_GATE_MUTE_DB ? 0.0F : powf(10.0F, outside_db / 20.0F);
    if (!a->rfp || !a->rf) return;
    const bool change = mode != a->rfp_sound || a->rfa.blob_mode != (mode == RF_SND_BLOB) || snap != a->rfp_snap;
    a->rfp_snap = snap;
    if (mode != a->rfp_sound && a->rfp_armed && (mode == RF_SND_BLOB || mode == RF_SND_BURST || a->rfp_sound == RF_SND_BLOB || a->rfp_sound == RF_SND_BURST))
        SDL_Log("rhythm studio: fight: the hit sound's mode changed; the notes' shift applies from the next preview");
    a->rfp_sound = mode;
    if (change) rf_sound_apply(a, mode, snap);
}

static int cmp_u32_asc(const void *x, const void *y) { const u32 p = *(const u32 *)x, q = *(const u32 *)y; return (p > q) - (p < q); }

// A studio fight id: "fox" (Melee's) or "<game>:<id>" ("ssb64:mario"): its game (MGAME_*) and the fighter's id in *id. -1: no game the fight plays.
static s32 rh_fight_id(const char *s, char *id, size_t n)
{
    const char *colon = strchr(s, ':');
    if (!colon) return snprintf(id, n, "%s", s), (s32)MGAME_MELEE;
    char g[16];
    snprintf(g, sizeof g, "%.*s", (int)(colon - s), s);
    snprintf(id, n, "%s", colon + 1);
    const s32 mg = gamedata_parse_game(g);
    return rf_game_ops_mgame(mg) ? mg : -1;
}

// The takes screen's fight preview (RhStudioMatch fight_*; research/ui/rhythm_fight.md §10, §16): a match of f1 against f2 (one game the fight
// plays: P1's; Melee's ids plain, the others "<game>:<id>") on that game's stage (RfGameOps.stage: Melee's Final Destination, SSB64's Dream
// Land), both ports the rhythm fight's conductor in list mode (as --rhythm-fight, its rules and pack), the game's own sounds on.
static bool rh_fight_start(void *user, const char *f1, const char *f2, char *err, size_t errlen)
{
    App *a = user;
    rh_preview_stop(a);
    const SessionContent *c = &a->content;
    char fid[2][32];
    const s32 g = rh_fight_id(f1 && *f1 ? f1 : "fox", fid[0], sizeof fid[0]), g2 = rh_fight_id(f2 && *f2 ? f2 : "marth", fid[1], sizeof fid[1]);
    const RfGameOps *rg = rf_game_ops_mgame(g);
    if (!rg) return snprintf(err, errlen, "the fight doesn't play %s's game", f1), false;
    if (g2 != g) return snprintf(err, errlen, "both fighters must be of one game (%s)", rg->name), false;
    if (!(c->games & (1u << g))) return snprintf(err, errlen, "the fight plays %s, and %s's data isn't open", rg->name, rg->name), false;
    if (a->local || a->np || a->rf) return snprintf(err, errlen, "a session is running"), false;
    const char *fi[2] = { fid[0], fid[1] };
    s32 cell[2];
    for (s32 i = 0; i < 2; i++) {
        cell[i] = session_cell_find_in(c, fi[i], g);
        const s32 e = cell[i] >= 0 ? session_cell_entry(c, cell[i], g) : -1;
        if (e < 0 || !c->roster[e].ok) return snprintf(err, errlen, "%s isn't runnable in %s", fi[i], rg->name), false;
    }
    const s32 st = find_stage(c, g, rg->stage);
    if (st < 0) return snprintf(err, errlen, "%s isn't playable", rg->stage_label), false;
    a->local = calloc(1, sizeof *a->local);
    const char *dev_seed = SDL_getenv("SM_RF_PREVIEW_SEED");   // (dev: a fixed seed, to compare two offline runs)
    const u32 seed = dev_seed ? (u32)strtoul(dev_seed, NULL, 10) | 1u : (u32)SDL_GetTicks() | 1u;
    fsession_init(a->local, c, (FSessionAssets){ local_assets, &a->cache }, seed);
    fsession_set_room(a->local, 1u);
    a->ring_state = fsession_state_size();
    if (!a->ring) a->ring = malloc(a->ring_state * REWIND_TICKS);
    a->ring_count = a->ring_head = 0;
    MenuState *m = &a->local->st.menus;
    for (s32 i = 0; i < 2; i++) {
        m->active[i] = m->ready[i] = 1, m->pick[i] = (s16)cell[i], m->game[i] = (u8)g;
        const s32 fz = session_cell_form_of(c, cell[i], g, fi[i]);
        m->form[i] = (u8)(fz > 0 ? fz : 0);
    }
    m->stage = (s8)st;
    m->stocks = 99;
    RfConfig rc = { .bpm = 120.0F, .pack_params = true, .pack_turbo = true, .list = true, .seed = seed };
    a->rf = rhythmfight_create(&rc);
    if (!a->rf) {
        fsession_free(a->local);
        free(a->local);
        a->local = NULL;
        return snprintf(err, errlen, "no memory"), false;
    }
    if (a->audio_wav && a->audio && !a->rfa.on) rfaudio_attach(&a->rfa, a->audio);   // (an offline preview's render: measured as --rhythm-fight's, rh_preview_stop)
    if (a->rfa.game != rg) rfaudio_set_game(&a->rfa, rg), a->rfp_sounds = false;   // (the game's own cached leads)
    if (!a->rfp_sounds) rfaudio_load(&a->rfa), a->rfp_sounds = true;   // (the cached hit-sound leads, as --rhythm-fight has them)
    a->rfp = true, a->rfp_armed = false, a->rfp_mode = 0, a->rfp_click = false, a->rf_blob = (RfBlobState){ 0 }, a->rf_blob_n = a->rf_blob_fallback = 0;
    a->rfp_shift = rf_shift_for(a, a->rfp_sound);   // (the notes' shift for this preview: its targets are armed with it)
    rf_sound_apply(a, a->rfp_sound, a->rfp_snap);
    app_audio_set_event_shape(a->audio, rf_event_shape, a);   // (the blob, or the sound gate (inert until armed) and the snap once alignment is on)
    a->look_match = true;
    app_audio_set_game_quiet(a->audio, false);   // (the hit sounds are the fight's)
    app_audio_set_music_quiet(a->audio, true);   // (the chart's song is the music: the stage's would play over it)
    MatchDesc d = fsession_desc_from_menus(a->local);
    fsession_start_loading(a->local, &d);
    SDL_Log("rhythm studio: fight preview: %s vs %s on %s (%s), seed %u", fi[0], fi[1], rg->stage_label, rg->name, (unsigned)seed);
    return true;
}

static s32 rh_fight_state(void *user)
{
    App *a = user;
    if (!a->rfp || !a->rf || !a->local) return -1;
    return a->local->st.phase == SESSION_MATCH && rhythmfight_running(a->rf) ? 1 : 0;
}

static void rh_fight_arm(void *user, const s32 *song_ticks, u32 n, s32 gap, f64 from_ms, bool click)
{
    App *a = user;
    if (rh_fight_state(a) != 1) return;
    const s64 w = (s64)a->local->sim.world.tick;   // (the next step runs this tick: it is song ms from_ms's)
    a->rfp_origin = w - 1 - (s64)floor(from_ms * 0.06);
    u32 *t = malloc(sizeof *t * (n ? n : 1)), m = 0;
    const s64 sh = a->rfp_shift;   // (the conductor aims at the note's tick - the shift: rf_shift)
    for (u32 i = 0; t && i < n; i++) {
        const s64 mt = a->rfp_origin + song_ticks[i];
        if (mt - sh > w) t[m++] = (u32)(mt - sh);   // (a note before the first step can't be reached)
    }
    rhythmfight_set_targets(a->rf, t, t ? m : 0, gap);
    for (u32 i = 0; t && i < m; i++) t[i] += (u32)sh;   // (the sound gate's windows: the notes themselves)
    if (t && m) qsort(t, m, sizeof *t, cmp_u32_asc);   // (the sound gate's windows: the same targets, merged as the conductor merges them)
    free(a->rfp_tgt);
    a->rfp_tgt = t, a->rfp_ntgt = t && m ? rhythmfight_merge_targets(t, m, gap > 0 ? (gap < RF_MERGE_GAP_MAX ? gap : RF_MERGE_GAP_MAX) : RF_MERGE_GAP, t, NULL) : 0;
    a->rfp_armed = true, a->rfp_click = click, a->rfp_mode = 0;
}

static void rh_fight_clock(void *user, s32 mode, f64 ms) { App *a = user; a->rfp_mode = mode, a->rfp_ms = ms; }

static bool rh_fight_stats(void *user, RfStats *out)
{
    App *a = user;
    if (!a->rfp || !a->rf) return false;
    *out = *rhythmfight_stats(a->rf);
    return true;
}

static s32 rh_fight_roster(void *user, char (*ids)[24], char (*labels)[24], s32 max)
{
    App *a = user;
    const SessionContent *c = &a->content;
    s32 n = 0;
    u32 ng = 0;
    const RfGameOps *const *gl = rf_game_list(&ng);
    for (s32 pass = 0; pass < 2; pass++)   // (Melee's first, its ids plain: the studio's defaults; then each other game the fight plays, "<game>:<id>")
        for (u32 k = 0; k < ng; k++) {
            const RfGameOps *rg = gl[k];
            if ((rg->mgame == MGAME_MELEE) != (pass == 0)) continue;
            for (s32 r = 0; r < c->nroster && n < max; r++) {
                const SessionFighter *f = &c->roster[r];
                if (f->game != rg->mgame || !f->ok || !f->avail || f->fighter < 0 || !c->manifest || f->fighter >= c->manifest->count) continue;
                if (pass == 0) snprintf(ids[n], 24, "%s", c->manifest->f[f->fighter].id), snprintf(labels[n], 24, "%s", f->label);
                else snprintf(ids[n], 24, "%s:%s", rg->id, c->manifest->f[f->fighter].id), snprintf(labels[n], 24, "%.15s (%s)", f->label, rg->name);
                n++;
            }
        }
    return n;
}

// An offline fight preview's sound (--audio-wav with $SM_RHS_LV and $SM_RHS_FIGHT): a tick's worth after each step. Only the match's sounds
// (the song isn't playing in an offline run: it shows the preview paused), so the file is the game sounds and the clicks the fight makes.
static void rfp_wav_tick(App *a)
{
    const u32 nf = AU_RATE / 60;
    if (!a->wav_frames)
        SDL_Log("rhythm studio: fight: wav frame 0 is match tick %llu, song %.1f ms (%u frames a tick)", (unsigned long long)a->local->sim.world.tick,
                (double)((s64)a->local->sim.world.tick - 1 - a->rfp_origin) / 0.06, (unsigned)nf);
    game_pitch_sync(a, a->local);
    app_audio_frame(a->audio, a->local, a->local->st.tick, audio_settings(a), &a->view);
    if (a->wav_frames + nf > a->wav_cap) {
        const u32 cap = a->wav_cap * 2 + nf * 600u;
        f32 *grown = realloc(a->wav, (size_t)cap * 2 * sizeof(f32));
        if (!grown) return;
        a->wav = grown, a->wav_cap = cap;
    }
    app_audio_render(a->audio, a->wav + 2 * a->wav_frames, nf);
    a->wav_frames += nf;
}

// The fight preview's match to the song's clock (once a frame, and in an offline run's loop): every tick up to the one the clock is on, a
// few a frame live (the conductor's first plan is a hitch: it catches up), all of them offline.
static void rfp_pump(App *a)
{
    if (!rfp_held(a) || !a->rfp_armed || a->local->st.phase != SESSION_MATCH) return;
    f64 ms;
    if (a->rfp_mode == 1) {
        f64 r;
        if (!app_audio_rhythm_render(a->audio, &r)) return;
        ms = r * 1000.0;
    } else if (a->rfp_mode == 2)
        ms = a->rfp_ms;
    else
        return;
    // (the tick whose start is nearest the clock: a step's sounds start within half a tick of their time, give or take the frame's)
    const s64 want = a->rfp_origin + (s64)floor(ms * 0.06 + 0.5);
    const s32 cap = a->rfp_mode == 2 ? 1 << 20 : 12;
    const bool logt = SDL_getenv("SM_RF_PREVIEW_LOG") != NULL;   // (dev: each target's step against the clock it ran at)
    for (s32 k = 0; k < cap && (s64)a->local->sim.world.tick <= want; k++) {
        const u64 before = a->local->st.tick;
        const u64 wt = a->local->sim.world.tick;
        local_tick(a);
        if (a->rfp_mode == 2 && a->wav && a->audio) rfp_wav_tick(a);
        if (logt && a->rfp_mode == 1 && rhythmfight_beat(a->rf, wt, NULL))
            SDL_Log("rhythm studio: fight: target at song %.1f ms stepped at render %.1f ms (%+.1f)", (double)(wt - a->rfp_origin) / 0.06, ms, ms - (double)(wt - a->rfp_origin) / 0.06);
        if (a->local->st.tick == before) break;
    }
}

// The look studio over everything (studio.h): --look-studio.
static void look_studio_open(App *a)
{
    LookStudioEnv env;
    memset(&env, 0, sizeof env);
    env.models = a->models;
    env.content = &a->content;
    env.path = cssview_look_path();
    env.portrait_light = &a->settings.portrait_light;
    env.match = (LookStudioMatch){ a, look_match_start, look_match_stop, look_match_phase, look_match_rect };
    LookStudioArgs la = { a->studio_view, a->studio_args.game, a->studio_args.fighter };
    lookstudio_open(&env, &la);
}

// The bumper studio's Victory panel (studio.h BumperStudioMatch): the look studio's local session, each port a CPU or a pad (vs_pads), the
// match's ending kept (vs_record) and played again full window (vs_ending_play).
static bool vs_start(void *user, const BumperVsSetup *v)
{
    App *a = user;
    look_match_stop(a);
    a->vs_on = true;
    a->vs_cpu_req = v->cpu, a->vs_level = v->level, a->vs_stocks = v->stocks, a->vs_stage = v->stage, a->vs_night = v->night;
    a->vs_fast = v->fast && v->n > 0 && v->cpu == (u8)((1u << v->n) - 1u);   // (a pad in play needs real time)
    if (a->vs_fast_quiet) app_audio_set_game_quiet(a->audio, false), a->vs_fast_quiet = false;
    if (!look_match_start(a, v->game, v->cells, v->n)) return a->vs_on = false, false;
    a->vs_on = true;   // (look_match_start's stop kept it; said again for the reader)
    return true;
}

static void vs_stop(void *user)
{
    App *a = user;
    look_match_stop(a);
    a->vs_on = false;
    if (a->vs_fast_quiet) app_audio_set_game_quiet(a->audio, false), a->vs_fast_quiet = false;
}

static bool vs_ending_play(void *user, bool play)
{
    App *a = user;
    if (!play) {   // back to the studio: the session holds where it is, unseen
        if (a->vs_ending) a->vs_ending = false, a->vs_parked = true;
        if (a->vs_ff) app_audio_set_game_quiet(a->audio, false);
        a->vs_ff = false;
        return true;
    }
    if (!a->vs_on || !a->vs_clip_ok || !a->local || !a->vs_snap) return false;
    fsession_load(a->local, a->vs_snap);
    a->local->st.room.night = a->vs_night ? 1 : 0;   // (the day or night asked for now: the transition and the victory screen read it)
    a->prev = a->local->sim;
    a->ring_count = a->ring_head = 0;
    a->cam.init = false;
    a->vs_ending = true, a->vs_parked = false;
    // from the match's start, replayed fast to where PLAY starts: the screenshots are all taken again by this build's rules (matchshot.h)
    matchshot_clear();
    matchshot_plan(true, NULL, NULL, 0);   // (the first replay takes nothing: it chooses the frames, vs_scan_done)
    nightpool_reroll();   // (every PLAY / replay draws the night images and jingle anew)
    a->vs_ff_pass = 1, a->vs_nbox = 0, a->vs_w0 = a->local->sim.world.tick;
    a->vs_nhits = 0, a->vs_gal_n = 0, a->vs_gal_done = false;
    memset(a->vs_land_prev, 0, sizeof a->vs_land_prev);
    a->vs_scan_to = a->vs_decided + 30u < a->vs_t0 + a->vs_n ? a->vs_decided + 30u : a->vs_t0 + a->vs_n;
    const u64 lead = a->vs_decided > a->vs_t0 + VS_LEAD ? a->vs_decided - VS_LEAD : a->vs_t0;
    a->vs_ff_to = a->vs_from == BUMPER_FROM_TRANSITION ? a->vs_decided : a->vs_from == BUMPER_FROM_VICTORY ? a->vs_t0 + a->vs_n : lead;
    a->vs_ff = true;   // (always: the first replay chooses the screenshots' frames even when PLAY starts at the match's start)
    if (a->vs_ff) app_audio_set_game_quiet(a->audio, true);
    SDL_Log("victory studio: PLAY from tick %llu (%s; %s)", (unsigned long long)a->vs_ff_to,
            a->vs_from == BUMPER_FROM_TRANSITION ? "the transition" : a->vs_from == BUMPER_FROM_VICTORY ? "the victory screen" : "the last second",
            a->vs_night ? "night" : "day");
    return true;
}

static void vs_set_night(void *user, bool night)
{
    App *a = user;
    a->vs_night = night;
    if (a->local && a->vs_on && !a->vs_ending) a->local->st.room.night = night ? 1 : 0;
}

static void vs_set_from(void *user, s32 from)
{
    App *a = user;
    a->vs_from = from;
}

static void vs_status(void *user, BumperVsStatus *o)
{
    const App *a = user;
    memset(o, 0, sizeof *o);
    const FSession *s = a->vs_on ? a->local : NULL;
    o->on = s != NULL;
    o->phase = s ? (s32)s->st.phase : -1;
    o->recording = a->vs_rec, o->clip = a->vs_clip_ok, o->ending = a->vs_ending, o->parked = a->vs_parked, o->night = a->vs_night;
    o->winner = s && s->st.stats.winner < SESSION_MAX_PLAYERS ? (s32)s->st.stats.winner : -1;
    o->clip_ticks = a->vs_n;
    o->pending = a->vs_pending;
    o->replaying = a->vs_ff;
    o->simulating = vs_fast_running(a);
    o->choosing = a->vs_ff && a->vs_ff_pass == 1;
    {
        const u64 to = a->vs_ff_pass == 1 ? a->vs_scan_to : a->vs_ff_to;
        o->replay_left = a->vs_ff && a->local && to > a->local->st.tick ? (u32)(to - a->local->st.tick) : 0u;
    }
    o->tick = s ? s->st.tick : 0;
    o->decided = a->vs_decided;
}

// --- saved endings (studio.h BumperVsFileHead) ---

static bool vs_save(void *user, char *path, size_t n)
{
    App *a = user;
    if (!a->vs_clip_ok || !a->vs_snap || !a->vs_clip) return false;
    char dir[1024];
    if (!sm_cache_path(dir, sizeof dir, "victory_matches")) return false;
    SDL_CreateDirectory(dir);
    BumperVsFileHead h;
    memset(&h, 0, sizeof h);
    h.magic = BUMPER_VS_MAGIC, h.version = BUMPER_VS_VERSION, h.state_size = (u32)fsession_state_size(), h.desc_size = (u32)sizeof(MatchDesc);
    h.build = NETPLAY_BUILD_ID, h.t0 = a->vs_t0, h.decided = a->vs_decided, h.n = a->vs_n, h.night = a->vs_night;
    const MatchDesc *d = &a->vs_desc;
    const s32 w = a->local && a->local->st.stats.winner < SESSION_MAX_PLAYERS ? (s32)a->local->st.stats.winner : -1;
    h.winner = w, h.game = w >= 0 ? d->slot[w].game : d->slot[0].game;
    char beaten[64] = "";
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        if (!d->slot[p].active || p == w) continue;
        const size_t k = strlen(beaten);
        snprintf(beaten + k, sizeof beaten - k, "%s%s", k ? ", " : "", session_slot_label(&a->content, &d->slot[p]));
    }
    const s32 si = d->stage;
    snprintf(h.label, sizeof h.label, "%s beats %s · %s%s%s", w >= 0 ? session_slot_label(&a->content, &d->slot[w]) : "?", beaten,
             session_game_label(h.game), si >= 0 && si < a->content.nstages ? " · " : "", si >= 0 && si < a->content.nstages ? a->content.stages[si].label : "");
    SDL_Time now = 0;
    SDL_DateTime dt;
    SDL_GetCurrentTime(&now);
    if (SDL_TimeToDateTime(now, &dt, true))
        snprintf(h.when, sizeof h.when, "%04d-%02d-%02d %02d:%02d:%02d", dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
    snprintf(path, n, "%s/%04d%02d%02d_%02d%02d%02d.smvs", dir, dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(d, sizeof *d, 1, f) == 1 && fwrite(a->vs_snap, h.state_size, 1, f) == 1 &&
              fwrite(a->vs_clip, sizeof(PadFrame) * SESSION_MAX_PLAYERS, h.n, f) == h.n;
    ok = fclose(f) == 0 && ok;
    if (!ok) remove(path);
    SDL_Log("victory studio: %s %s", ok ? "saved" : "couldn't save", path);
    return ok;
}

// A saved ending: a new hidden session on its descriptor goes through LOADING (the assets and models, as any match), and at its first match
// tick (vs_pending_ready) its snapshot replaces the World and the ending plays.
static bool vs_play_file(void *user, const char *path, char *err, size_t errlen)
{
    App *a = user;
    FILE *f = fopen(path, "rb");
    if (!f) return snprintf(err, errlen, "can't open %s", path), false;
    BumperVsFileHead h;
    MatchDesc d;
    bool ok = fread(&h, sizeof h, 1, f) == 1 && h.magic == BUMPER_VS_MAGIC && (h.version == BUMPER_VS_VERSION || h.version == 1u);   // (1: from a second before the end)
    if (ok && (h.build != NETPLAY_BUILD_ID || h.state_size != fsession_state_size() || h.desc_size != sizeof d)) {
        fclose(f);
        return snprintf(err, errlen, "saved by another build (its state doesn't fit this one)"), false;
    }
    if (ok && (h.n > VS_CLIP_MAX || !h.n)) ok = false;
    if (ok) ok = fread(&d, sizeof d, 1, f) == 1;
    look_match_stop(a);
    if (a->local || a->np) return fclose(f), snprintf(err, errlen, "a session is running"), false;
    if (!a->vs_snap) a->vs_snap = malloc(fsession_state_size());
    if (ok && h.n > a->vs_cap) {
        void *p = realloc(a->vs_clip, (size_t)h.n * sizeof *a->vs_clip);
        if (p) a->vs_clip = p, a->vs_cap = h.n;
        else ok = false;
    }
    if (ok) ok = a->vs_snap && a->vs_clip && fread(a->vs_snap, h.state_size, 1, f) == 1 &&
                 fread(a->vs_clip, sizeof(PadFrame) * SESSION_MAX_PLAYERS, h.n, f) == h.n;
    fclose(f);
    if (!ok) return snprintf(err, errlen, "not a whole saved ending"), false;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
        if (d.slot[p].active && !(a->content.games & (1u << d.slot[p].game)))
            return snprintf(err, errlen, "%s: its data isn't open", session_game_label(d.slot[p].game)), false;
    a->local = calloc(1, sizeof *a->local);
    fsession_init(a->local, &a->content, (FSessionAssets){ local_assets, &a->cache }, (u32)SDL_GetTicks() | 1u);
    fsession_set_room(a->local, 1u);
    a->ring_state = fsession_state_size();
    if (!a->ring) a->ring = malloc(a->ring_state * REWIND_TICKS);
    a->ring_count = a->ring_head = 0;
    a->look_match = true, a->vs_on = true;
    a->vs_t0 = h.t0, a->vs_decided = h.decided, a->vs_n = h.n, a->vs_desc = d;
    a->vs_pending = true, a->vs_parked = false, a->vs_clip_ok = false, a->vs_rec = false;
    fsession_start_loading(a->local, &d);
    SDL_Log("victory studio: loading the saved ending %s (%s)", path, h.label);
    return true;
}

static void vs_pending_ready(App *a)
{
    a->vs_pending = false;
    a->vs_clip_ok = true;
    vs_ending_play(a, true);
}

static const FSession *bumper_match_session(void *user)
{
    const App *a = user;
    return a->look_match ? a->local : NULL;
}

static void bumper_studio_open(App *a)
{
    BumperStudioEnv env;
    memset(&env, 0, sizeof env);
    env.models = a->models;
    env.content = &a->content;
    env.data_dir = sm_data_dir();
    env.audio = a->audio;
    env.match = (BumperStudioMatch){ a, vs_start, vs_stop, bumper_match_session, look_match_rect, vs_ending_play, vs_set_night, vs_status,
                                     vs_save, vs_play_file, vs_set_from };
    bumperstudio_open(&env, a->studio_args.game);
}

// The log's games: each opened game's image (by its scrubbed name), version and fingerprint (applog.h).
static void log_games(u32 games)
{
    LibraryEntry e[LIBRARY_MAX];
    s32 n = library_list(e, LIBRARY_MAX);
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        if (!(games & (1u << g))) continue;
        const char *path = gamedata_open_path(g);
        applog_scrub_image(kManifestGameKeys[g], path);
        const char *ver = "";
        for (s32 i = 0; i < n; i++)
            if (e[i].game == g) ver = e[i].version;
        SDL_Log("game %s: %s, image %016llx, %s", kManifestGameKeys[g], ver[0] ? ver : "version unknown",
                (unsigned long long)(path ? sm_cache_fingerprint_file(path) : 0), path ? path : "(no path)");
    }
}

// The usage's netplay and report lines.
#define USAGE_NETPLAY                                                                                                      \
    "       netplay: (--host-room [PORT] | --join - --relay HOST[:PORT]) [--password PW] [--delay N|auto]\n"           \
    "                (--relay is the address of the host's room)\n"
#define USAGE_REPORT                                                                                                        \
    "       diagnostics: [--log-dir DIR | --no-log]; --send-report (the logs, recordings and desync dumps in one zip,\n"  \
    "                saved in the log folder's reports/ to send by hand; this build uploads nothing)\n"
static int usage(void)
{
    fprintf(stderr,
            "usage: smashengine " GAMEDATA_USAGE " " SM_CACHE_USAGE "\n"
            "                   [--games ssb64,melee,brawl,sm4sh,ultimate] [--quick | --demo-sd] [--game G]\n"
            "                   [--fighter ID] [--game2 G] [--fighter2 ID] [--demo-fight]\n"
            "                   [--timing-test --music FILE [--bpm N] [--offset-ms N] [--speed S] [--audio-offset-ms N] [--tt-subdiv 1|2] [--tt-visual-lead N]]  (Melee practice at a slowed game speed with your music slaved to it; arrow DOWN / pad D-pad down restarts, arrow UP / D-pad up plays your inputs back at regular speed as a rhythm chart: press them again in time for EXCELLENT / GREAT / GOOD / MISS, your presses move nothing)\n"
            "                   [--rhythm-studio] [--rh-record SONG [--rh-speed 0.8]]  (the Rhythm Game's studio: tap beats, record takes on a pad and combine them)\n"
            "                   [--wide PCT]  (the wide rule in local matches: every skeleton stretched on x and z by PCT / 100, 101 .. 250; theme.toml `wide` in a room)\n"
            "                   [--turbo-always]  (Melee: any move can be left at any frame for a NEW input, hit or not)\n"
            "                   [--turbo [--turbo-shield]]  (Melee: Project M's Turbo Mode in local matches: a move that connects can be left for any action at the first frame out of hitlag)\n"
            "                   [--items N]  (Smash 4: the item switch on in local matches, frequency 1 .. 5)\n"
            "                   [--rhythm-fight BPM [--rf-every N] [--rf-kinds MASK] [--rf-groups MASK] [--rf-no-pack] [--rf-no-turbo] [--rf-rules MASK] [--rf-hitstun F] [--rf-heal PCT] [--rf-air MASK] [--rf-air-jumps N] [--rf-air-speed X] [--rf-air-friction X] [--rf-kb X] [--rf-align] [--rf-snap] [--rf-idle] [--rf-filler] [--rf-sound blob|gate|all|burst] [--rf-shift N] [--rf-blob-hold MS] [--rf-blob-decay MS] [--rf-blob-trim MS] [--rf-blob-align] [--rf-blob-peak] [--rf-others DB] [--rf-chart PATH] [--no-click] [--beat-report]]  (Melee: two CPU fighters trade normals, a contact on every beat; rhythmfight.h)\n"
            "                   [--stage N] [--debug-shapes] [--debug-camera] [--data DIR] [--screenshot out.png [--ticks N] [--audio-wav out.wav] [--headless | --show]\n"
            "                   [--graphics full|simple]  (SETTINGS > VIDEO > GRAPHICS for this run; $SM_GRAPHICS=simple the same)\n"
            "                   [--demo-attack] [--demo-xg] [--demo-roll] [--demo-steve] [--demo-lab]\n"
            "                   [--demo-shoot n|s|hi|lw|s4]]\n"
            "                   [--boss melee:NAME|melee:list [--boss-hp N] [--boss-level 1..6] [--boss-attack STATE] [--demo-boss]] (debug: Melee's Master Hand, Crazy Hand or both, a boss fight)\n"
            "                   [--inspector] [--lab] [--lab-tab TITLE] [--settings] [--partner] [--pve-enemy brawl:NAME[,NAME..]|brawl:random[:SEED]|brawl:list [--pve-count N] [--demo-pve]] (debug: Brawl's Subspace enemies; a list's kinds taken in turn, random: all but the Jyakeel, each enemy's kind drawn from the seed)\n"
            "                   [--css-layout slices|merged]\n"
            "                   [--css-panel] [--css-fallback] [--css-bg PRESET] [--css-window BACKDROP] [--css-demo] [--css-hold U] [--css-tunes FILE] [--ui-demo] [--ui-sounds-dir DIR]\n"
            "                   [--pacing display|timer] [--interpolate 0|1] [--gpu-sync 0|1] [--frame-limiter 0|1] [--vsync 0|1] [--no-pads] [--xg-hit-sound attacker|victim|stage]\n"
            "                   [--stage-select] [--stage-list FILE | --no-stage-list] [--sss-classic] [--shell-screen home|device|online|host|join|room|settings|games|report|report-send|controls[:TAB]|profiles|inrule|storage] [--shell-open] [--shell-nav STEP;STEP...]\n"
            "                   [--window WxH] [--window-pos X,Y] [--fullscreen]\n"
            "                   [--skin-studio [--skins-dir DIR] [--studio-game G] [--studio-fighter F] [--studio-costume N] [--studio-tab paint|review|theme]\n"
            "                    [--studio-texture N|NAME] [--studio-select ISLAND[:CLUSTER],...] [--studio-motion KIND] [--studio-yaw DEG]\n"
            "                    [--studio-theme DIR] [--studio-grid a,b,c] [--studio-hue-cycle] [--studio-assign LABEL] [--studio-save]\n"
            "                    [--studio-tab eyeline [--studio-frame F] [--studio-zoom head]] [--eyeline-auto GAME|all] [--eyeline-sheet GAME|all] [--eye-xfer SRC:DST]\n"
            "                    [--eyeline-out DIR] [--eyeline-dir DIR]]\n"
            "                    [--studio-tab suit] [--suit-auto GAME|all] [--suit-sheet GAME|all [--shirt] [--shirt-theme DIR] [--decal-boxes DIR]] [--suit-set NAME] [--suit-dir DIR]\n"
            "                   [--prop-studio [--prop-theme glasses|shirt|suit] [--prop-art DIR] [--studio-game G] [--studio-fighter F] [--studio-costume N]]\n"
            "                   [--portraits FILE] [--portrait-studio [--studio-game G] [--studio-fighter ID] [--studio-costume N]] [--wait-portraits]\n"
            "                   [--portrait-style baked|official] [--portrait-light game|portrait|studio|warm|rim|flat] [--portrait-size 1152|768]\n"
            "                   [--pose-studio [--studio-game G] [--studio-fighter ID] [--studio-costume N] [--studio-motion M] [--studio-frame F]\n"
            "                    [--studio-view still|browse|sequence] [--bake-spec FILE]]\n"
            "                   [--bumper-studio [--studio-game G]] [--silhouette-lab]\n"
            "                   [--look FILE] [--look-studio [--studio-view lineup|select] [--studio-game G] [--studio-fighter ID]]\n"
            USAGE_NETPLAY
            "                --host-room: this app hosts the room (UDP PORT, default 43434 or the next free one); joiners use\n"
            "                --join - --relay THIS_HOST:PORT\n"
            "                [--latency MS] [--jitter MS] [--loss PCT] [--bandwidth KB/S] [--record PATH] [--bot [--bot-hover FRAMES] [--bot-stage-rest FRAMES]] [--rounds N] [--match-ticks N]\n"
            "                [--shot-at T1,T2,... --shot-prefix P] [--quit-at T] [--seed N] [--title TEXT] [--fps-cap N] [--hitch MS:EVERY_S]\n"
            "                a --join on a room already playing watches it: [--seat] (a seat at its next character select)\n"
            "                [--spectate-log] (replay the room's retained log from tick 0, not a peer's snapshot)\n"
            "       playtest (docs/PLAYTEST.md): [--padrouter [--padrouter-port N] [--tick-lock [--lock-log FILE]]] (tools/padrouter's pads;\n"
            "                --tick-lock: a match's pads per tick from the router, the same ones the emulator's game gets) [--record FILE]\n"
            "                (a local session's frames) | --replay FILE [--replay-seek TICK] [--replay-trace OUT.jsonl]; F9 drops a marker, F8 places every fighter\n"
            "                every local match recorded (developer builds; notes.h): [--notes-dir DIR] (default <cache>/playtest_notes), --replay FOLDER\n"
            "                plays one; the backtick held records a voice note on the match tick (settings.ini note_key); tests: [--note-wav FILE]\n"
            "                (in place of the microphone) [--note-at A:B,...] (the key held over those match ticks) [--pause-quit-at T] [--pause-resume-at T[:N]]\n"
            "                [--muted] (start muted; Shift+F9 mutes / unmutes our app, Ctrl+F9 the emulator through the router, as the\n"
            "                chord + D-pad right and `padrouter sound` do)\n"
            "                [--players G:F[:C],...] [--bots LANES [--bots-idle]] (the app's bot plays those players; idle: they\n"
            "                stand until toggled: the router's combo, `padrouter bot`, Shift+F2/F3/F4, F10 for all)\n"
            "                [--rotate-list G:F,G:F,...] [--rotate-at T1,T2,...] (the rotating opponents: P2-P4 are the list's next three at each\n"
            "                rotation command, a match restart with them: the chord + the C-stick's up-right (next) / up-left (previous),\n"
            "                `padrouter rotate`, Shift+F8 / Ctrl+F8; --players has the first three; --rotate-at: a next at those session ticks)\n"
            "                [--place-at T1,T2,...] (the router's place command at those session ticks: every fighter to its mark,\n"
            "                data/playtest/marks.toml; also the chord + Start, `padrouter place`, F8; refused when recording)\n"
            "                the speed of both sides (the chord + the C-stick, `padrouter speed|pause|resume|step`): F12 pause / resume, Shift+F12 one\n"
            "                tick, Ctrl+F12 slower, Ctrl+Shift+F12 faster, Alt+F12 1x [--speed-at MS:CMD,...] (tests: 1|0.5|0.25|0.125, pause,\n"
            "                resume, stepN, mark, quit at those wall-clock ms since the match began)\n"
            "                a player G:hybrid=ID is a hybrid fighter (research/crossgame.md §19): data/hybrids/ID.toml or a path\n"
            "       to the beat (research/crossgame.md §20): --players G:F[:C]+G:F[:C]...,... (each player's rotation, 2-4\n"
            "                fighters of any games) --beat BPM[,EVERY[,OFFSET]][,late|skip] (default 120,2,0,late: every player\n"
            "                swaps to its next fighter every EVERY beats; OFFSET ticks after GO; a locked body swaps late or skips)\n"
            "       video-mask stage (research/crossgame.md §21): --video PATH --players G:F+G:F,G:F+G:F [--video-hold N]\n"
            "                (each player's first fighter in front of white, its second in front of black; the video plays\n"
            "                behind the --stage, default Final Destination, under a fixed camera; preprocessed once into\n"
            "                the import cache's videomask/; N ticks a colour must hold, default 3)\n"
            "       input options (research/ui/controls_plan.md): --input-opts P<n>[.GAME]:NAME=VALUE,... (repeatable) over the port's\n"
            "                default controls profile (<settings folder>/controls/); names buffer, hold, shorthop, tapjump, cstick_hold,\n"
            "                ab_smash, ucf, cstick, sensitivity, layout (0 / default: the game's own), pack_buffer (the buffer under a pack\n"
            "                that takes it over: default off, game, or frames), delay (the player's input delay, 0-10 ticks);\n"
            "                in a room P1 is this machine's player.\n"
            "                --room-input-rule NAME=force:VALUE|default|choose,... (repeatable): the local match's, or the room you host's\n"
            "       param pack (research/ui/modes_and_transitions.md): --pack ID|NAME|HASH plays with a pack of tuned values: a local\n"
            "                match, or the room you host (its players are sent it). Packs: packs/ in your content folder, data/packs,\n"
            "                and the ones received from rooms; the format is documented in data/README.md\n"
            "       split match (research/crossgame.md §18): --split G:F[:C][@[G:]STAGE],G:F[:C][@[G:]STAGE] (P1 picks side A,\n"
            "                P2 side B; two games) [--split-rules GAIN,CLAMP,EASE,BAND,MARGIN] (0 each default)\n"
            USAGE_REPORT);
    return 1;
}

static char s_css_tunes[1024];   // --css-tunes FILE: the layout tunes read from it instead of data/css/layout.toml

// The developer tools' options (FRONTEND "Developer tools and the release build"): a build without SM_DEV_TOOLS (the distributed
// Release builds) refuses them, by name or by prefix, before anything opens. The tools themselves are not compiled there (app/devtools_off.c); the features kept
// in the code but not shipped (lab mode, param packs, hybrids, beat swap, turbo and items, the video mask) are refused the same way.
static bool dev_option_refused(const char *o)
{
#if defined(SM_DEV_TOOLS) && SM_DEV_TOOLS
    (void)o;
    return false;
#else
    static const char *const kNames[] = {
        // the studios
        "--rhythm-studio", "--rh-record", "--rh-speed", "--skin-studio", "--prop-studio", "--prop-art", "--prop-theme", "--eye-xfer", "--shirt",
        "--shirt-theme", "--pose-studio", "--bake-spec", "--bumper-studio", "--look-studio", "--look", "--portrait-studio", "--silhouette-lab",
        "--art-studio",
        // the asset browser, the trophy gallery, trailer shots and the stage cycle
        "--asset-view", "--assets", "--trailer", "--trailer-log",
        // the playtest router's glue, the timing test, the demo drivers
        "--tick-lock", "--lock-log", "--place-at", "--speed-at", "--timing-test", "--css-demo", "--ui-demo", "--rhythm-fight", "--pve-enemy",
        "--pve-count",
        // netplay's test transport: direct UDP between two peers (no room; the e2e scripts' smpeer keeps it)
        "--direct",
        // kept in the code, not shipped: lab mode, param packs, beat swap, turbo and items, the video mask
        "--lab", "--lab-tab", "--pack", "--beat", "--beat-report", "--turbo", "--turbo-always", "--turbo-shield", "--items", "--video",
        "--video-hold", NULL };
    static const char *const kPrefixes[] = { "--studio-", "--eyeline-", "--suit-", "--trophy", "--stage-cycle", "--padrouter", "--rotate-",
                                             "--tt-", "--demo-", "--rf-", "--boss", NULL };
    for (int i = 0; kNames[i]; i++)
        if (!strcmp(o, kNames[i])) return true;
    for (int i = 0; kPrefixes[i]; i++)
        if (!strncmp(o, kPrefixes[i], strlen(kPrefixes[i]))) return true;
    return false;
#endif
}

// The developer tools' environment switches (the demo drivers' and the studios'; FRONTEND "Developer tools and the release build"):
// a build without SM_DEV_TOOLS says so for each one set and removes it from the environment before anything reads it, so none of
// them changes that build.
static void dev_env_refuse(void)
{
#if !(defined(SM_DEV_TOOLS) && SM_DEV_TOOLS)
    static const char *const kPrefixes[] = { "SM_DEMO_", "SM_CSS_SWEEP", "SM_RHG_BOT", "SM_RHG_SCRIPT", "SM_TT_", "SM_RHS_", "SM_LOOK_",
                                             "SM_SILAB_", "SM_POSE_STUDIO_", "SM_VS_", "SM_WIRE_CLOTH", NULL };
    char **vars = SDL_GetEnvironmentVariables(SDL_GetEnvironment());
    for (s32 i = 0; vars && vars[i]; i++) {
        char name[128];
        const char *eq = strchr(vars[i], '=');
        const size_t n = eq ? (size_t)(eq - vars[i]) : strlen(vars[i]);
        if (n == 0 || n >= sizeof name) continue;
        memcpy(name, vars[i], n), name[n] = 0;
        for (s32 k = 0; kPrefixes[k]; k++)
            if (!strncmp(name, kPrefixes[k], strlen(kPrefixes[k]))) {
                SDL_Log("%s: a developer switch, not in this build (SM_DEV_TOOLS is off): ignored", name);
                SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), name);
                unsetenv(name);
                break;
            }
    }
    SDL_free(vars);
#endif
}

SDL_AppResult SDL_AppInit(void **appstate, int argc, char *argv[])
{
    App *a = &s_app;
    *appstate = a;
    loadtrace_mark("main");   // (docs/PLAYTEST.md "Our app's load": the phases to a playable match; SM_LOADTRACE=1 prints each)
    {   // the log first, so it holds everything (applog.h): --log-dir DIR, --no-log
        const char *log_dir = NULL;
        bool no_log = false, unattended = false;
        for (int i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "--log-dir") && i + 1 < argc) log_dir = argv[++i];
            else if (!strcmp(argv[i], "--no-log")) no_log = true;
            // (an unattended run, a test's or a capture's, keeps out of the user's folder unless --log-dir names one)
            else if (!strcmp(argv[i], "--screenshot") || !strcmp(argv[i], "--shot-at") || !strcmp(argv[i], "--quit-at") ||
                     !strcmp(argv[i], "--bench-frames"))
                unattended = true;
        }
        if (unattended && !log_dir) no_log = true;
        if (log_dir) snprintf(a->log_dir, sizeof a->log_dir, "%s", log_dir);
        else if (!applog_default_dir(a->log_dir, sizeof a->log_dir)) a->log_dir[0] = 0;
        SDL_SetLogOutputFunction(log_output, NULL);
        stutter_init(stutter_sink);
        if (!no_log && a->log_dir[0]) {
            const char *lp = applog_open(a->log_dir, argc, argv);
            if (lp) applog_tee_start();
            else fprintf(stderr, "log: can't write in %s (this run has no log file)\n", a->log_dir);
        }
        crashlog_install();   // (a crash's stack, place and tick into this log, else on the console: crashlog.h)
        hangwatch_start();    // (a long frame's main-thread stacks into this log: hangwatch.h)
        dev_env_refuse();
        // the library's images, by their folder too, before the library says anything about them
        char *pref = SDL_GetPrefPath("smashengine", "frontend");
        char lib[1100];
        snprintf(lib, sizeof lib, "%slibrary.txt", pref ? pref : "");
        SDL_free(pref);
        for (int i = 1; i + 1 < argc; i++)
            if (!strcmp(argv[i], "--library")) snprintf(lib, sizeof lib, "%s", argv[i + 1]);
        applog_scrub_library(lib);
        SDL_Log("log: %s", applog_path()[0] ? applog_path() : "(none)");
    }
    GameDataPaths paths = { { 0 } };
    u32 want_games = GAMEDATA_ALL_GAMES;
    const char *data = sm_data_dir();
    const char *title = "smashengine";
    const char *themes_dir = NULL, *theme_arg = NULL, *picks_arg = NULL, *stage_list_arg = NULL;
    bool no_stage_list = false;
    const char *library_arg = NULL;                      // another library list
    const char *replay_arg = NULL;                       // --replay FILE (playtest.h)
    bool no_themes = false, no_picks = false, css_poster_cli = false;
    a->shot_ticks = 240;
    a->reveal_s = -1.0F;   // (no loading-to-match reveal running: a zeroed App held one at 0 s, and a --screenshot run, whose first frame is
                           // already the match, drew the loading text over it: every game's --quick picture was the loading screen)
    a->css_layout_cli = -1;
    a->quick_stage = -1;
    a->quick_stage_game = -1;
    a->quick_game = -1;
    a->quick_fighter = "mario";
    a->quick_game2 = -1;
    NetplayConfig nc;
    memset(&nc, 0, sizeof nc);
    bool net = false, partner = false, send_report = false;
    s32 pacing_arg = -1, interp_arg = -1, gpusync_arg = -1, vsync_arg = -1, xgsnd_arg = -1, graphics_arg = -1;   // this run only (saved only if F1 changes something)
    a->bot.rounds = 0;
    a->bot.match_ticks = 0;
    a->quick_costume = a->quick_costume2 = -1;
    a->music_norm_cli = -1;
    a->portrait_style_cli = a->portrait_light_cli = -1;
    for (int i = 1; i < argc; i++) {
        const char *o = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (dev_option_refused(o)) {
            SDL_Log("%s: a developer option, not in this build (SM_DEV_TOOLS is off)", o);
            return SDL_APP_FAILURE;
        }
        if (gamedata_arg(&paths, argc, argv, &i)) continue;
        else if (sm_cache_arg(argc, argv, &i)) continue;
        else if (!strcmp(o, "--games") && v) want_games = gamedata_parse_games(v), i++;
        else if (!strcmp(o, "--game") && v) {
            s32 g = gamedata_parse_game(v);
            a->quick_game = g >= 0 ? g : -2;
            i++;
        } else if (!strcmp(o, "--fighter") && v) a->quick_fighter = v, a->fighter_given = true, i++;
        else if (!strcmp(o, "--rhythm-fight") && v) {
            a->rf_on = true;
            a->rfc.bpm = (f32)atof(v);
            i++;
        } else if (!strcmp(o, "--rf-every") && v) a->rfc.every = atoi(v), i++;
        else if (!strcmp(o, "--rf-kinds") && v) a->rfc.kinds = (u32)strtoul(v, NULL, 0), i++;
        else if (!strcmp(o, "--rf-groups") && v) a->rfc.pack_groups = (u32)strtoul(v, NULL, 0), i++;
        else if (!strcmp(o, "--rf-no-pack")) a->rf_no_pack = true;
        else if (!strcmp(o, "--rf-no-turbo")) a->rf_no_turbo = true;
        else if (!strcmp(o, "--rf-align")) a->rfc.align_peaks = true;
        else if (!strcmp(o, "--rf-snap")) a->rfc.align_peaks = a->rfc.snap_peaks = true;   // (research/ui/rhythm_fight.md §12)
        else if (!strcmp(o, "--rf-idle")) a->rfc.filler = -1;     // (§14: no filler, the fighters stand between the exchanges as before)
        else if (!strcmp(o, "--rf-filler")) a->rfc.filler = 1;    // (filler on a BPM grid too)
        else if (!strcmp(o, "--rf-sound") && v) {   // (research/ui/rhythm_fight.md §13: blob (the default), gate, all, burst)
            a->rf_sound = rf_sound_parse(v);
            if (a->rf_sound < 0) {
                SDL_Log("--rf-sound: %s isn't blob, gate, all or burst", v);
                return SDL_APP_FAILURE;
            }
            i++;
        } else if (!strcmp(o, "--rf-blob-hold") && v) a->rf_blob_hold = (f32)atof(v), i++;
        else if (!strcmp(o, "--rf-blob-decay") && v) a->rf_blob_decay = (f32)atof(v), i++;
        else if (!strcmp(o, "--rf-shift") && v) a->rf_shift_arg = atoi(v) < 0 ? 0 : atoi(v) > 6 ? 6 : atoi(v), a->rf_shift_given = true, i++;
        else if (!strcmp(o, "--rf-others") && v) a->rf_others = (f32)atof(v) <= -60.0F ? 0.0F : powf(10.0F, (f32)atof(v) / 20.0F), i++;   // (dB)
        else if (!strcmp(o, "--rf-blob-align")) a->rf_blob_align = true;
        else if (!strcmp(o, "--rf-blob-trim") && v) a->rf_blob_trim = (f32)atof(v), a->rf_blob_trim_set = true, i++;
        else if (!strcmp(o, "--rf-blob-peak")) a->rfa.blob_peak = true;
        else if (!strcmp(o, "--rf-chart") && v) a->rf_chart = v, a->rfc.list = true, i++;
        else if (!strcmp(o, "--rf-rules") && v) {   // (the act-out rules, RFR_* bits; 0: none)
            a->rfc.rules = (u32)strtoul(v, NULL, 0);
            if (!a->rfc.rules) a->rfc.rules = RFR_NONE;
            i++;
        } else if (!strcmp(o, "--rf-hitstun") && v) a->rfc.hitstun_from = atoi(v), i++;
        else if (!strcmp(o, "--rf-heal") && v) a->rfc.heal_pct = (f32)atof(v), i++;   // (both percents reset past this; rhythmfight.h RfConfig)
        else if (!strcmp(o, "--rf-air") && v) {   // (the air params, RFA_* bits; 0: none)
            a->rfc.air = (u32)strtoul(v, NULL, 0);
            if (!a->rfc.air) a->rfc.air = RFA_NONE;
            i++;
        } else if (!strcmp(o, "--rf-air-jumps") && v) a->rfc.air_jumps = atoi(v), i++;
        else if (!strcmp(o, "--rf-air-speed") && v) a->rfc.air_speed = (f32)atof(v), i++;
        else if (!strcmp(o, "--rf-air-friction") && v) a->rfc.air_friction = (f32)atof(v), i++;
        else if (!strcmp(o, "--rf-kb") && v) a->rfc.kb = (f32)atof(v), i++;
        else if (!strcmp(o, "--seed") && v) a->seed_override = (u32)strtoul(v, NULL, 10), i++;   // (a fixed session seed: two runs alike)
        else if (!strcmp(o, "--timing-test")) a->tt_on = true;
        else if (!strcmp(o, "--rhythm-studio")) a->rh_studio = true;
        else if (!strcmp(o, "--rh-record") && v) a->rh_studio = true, a->rh_record = v, i++;
        else if (!strcmp(o, "--rh-speed") && v) a->rh_record_speed = (f32)atof(v), i++;
        else if (!strcmp(o, "--music") && v) a->ttc.music = v, i++;
        else if (!strcmp(o, "--bpm") && v) a->ttc.bpm = (f32)atof(v), i++;
        else if (!strcmp(o, "--offset-ms") && v) a->ttc.offset_ms = (f32)atof(v), a->ttc.offset_given = true, i++;
        else if (!strcmp(o, "--speed") && v) a->ttc.speed = (f32)atof(v), i++;
        else if (!strcmp(o, "--audio-offset-ms") && v) a->ttc.audio_offset_ms = (f32)atof(v), a->audio_offset_given = true, i++;
        else if (!strcmp(o, "--tt-subdiv") && v) a->ttc.subdiv = atoi(v), i++;
        else if (!strcmp(o, "--tt-visual-lead") && v) a->ttc.visual_lead = atoi(v), i++;
        else if (!strcmp(o, "--wide") && v) a->wide_arg = (u8)atoi(v), i++;
        else if (!strcmp(o, "--turbo-always")) a->turbo_arg |= 5;
        else if (!strcmp(o, "--turbo")) a->turbo_arg |= 1;
        else if (!strcmp(o, "--items") && v) a->items_arg = (u8)(atoi(v) < 0 ? 0 : atoi(v) > 5 ? 5 : atoi(v)), i++;
        else if (!strcmp(o, "--turbo-shield")) a->turbo_arg |= 3, a->ttc.turbo_shield = true;
        else if (!strcmp(o, "--no-click")) a->bc_no_click = true;
        else if (!strcmp(o, "--beat-report")) a->bc_report = true;
        else if (!strcmp(o, "--costume") && v) a->quick_costume = atoi(v), i++;
        else if (!strcmp(o, "--costume2") && v) a->quick_costume2 = atoi(v), i++;
        else if (!strcmp(o, "--game2") && v) {
            s32 g = gamedata_parse_game(v);
            a->quick_game2 = g >= 0 ? g : -2;
            i++;
        } else if (!strcmp(o, "--fighter2") && v) a->quick_fighter2 = v, i++;
        else if (!strcmp(o, "--demo-fight")) a->demo_fight = true;
        else if (!strcmp(o, "--demo-long-match")) a->demo_long = a->demo_fight = a->quick = true, a->stocks_arg = 2, setenv("SM_MLG", "2", 0);
        else if (!strcmp(o, "--demo-final-blow")) a->demo_final = a->demo_fight = a->quick = true, a->stocks_arg = 2, setenv("SM_MLG", "2", 0);
        else if (!strcmp(o, "--mlg-at") && v) {   // (seconds into the song; "k<N>": N ticks after the decision; "c<N>": the close-up's drawn tick N, a rewind's intro included)
            for (const char *q = v; *q && a->nmlg_at < MLG_AT_MAX;) {
                // "A:B:S" is a range: A, A + S, ... up to B (a video's frames: S = 1/60)
                const char *c1 = *q == 'k' || *q == 'r' || *q == 'c' || *q == 'j' || *q == 't' ? NULL : strchr(q, ':');
                const char *cm = strchr(q, ',');
                if (c1 && (!cm || c1 < cm)) {
                    const f64 lo = atof(q), hi = atof(c1 + 1);
                    const char *c2 = strchr(c1 + 1, ':');
                    const f64 stp = c2 ? atof(c2 + 1) : 0.5;
                    for (s32 n = 0; stp > 0.0 && lo + (f64)n * stp <= hi + 1e-6 && a->nmlg_at < MLG_AT_MAX; n++) a->mlg_at[a->nmlg_at++] = (f32)(lo + (f64)n * stp);
                } else {
                    a->mlg_at[a->nmlg_at++] = *q == 'k' ? -1.0F - (f32)atof(q + 1) : *q == 'r' ? -1001.0F - (f32)atof(q + 1) : *q == 'j' ? -3000.0F - 1000.0F - (f32)atof(q + 1) : *q == 'c' ? 100000.0F + (f32)atof(q + 1) : *q == 't' ? 200000.0F + (f32)atof(q + 1) : (f32)atof(q);
                }
                const char *comma = strchr(q, ',');
                if (!comma) break;
                q = comma + 1;
            }
            i++;
        }
        else if (!strcmp(o, "--css-x") && v) a->css_x[0] = atoi(v), i++;
        else if (!strcmp(o, "--css-x2") && v) a->css_x[1] = atoi(v), i++;
        else if (!strcmp(o, "--css-random") && v) a->css_random = !strcmp(v, "again") ? 3 : !strcmp(v, "pick") ? 2 : 1, i++;
        else if (!strcmp(o, "--css-cpu") && v) a->css_cpu = !strcmp(v, "set") ? 2 : 1, i++;
        else if (!strcmp(o, "--data") && v) data = v, i++;
        else if (!strcmp(o, "--quick")) a->quick = true;
        else if (!strcmp(o, "--demo-sd")) a->quick = a->demo_sd = true;
        else if (!strcmp(o, "--debug-shapes")) a->force_debug = true;
        else if (!strcmp(o, "--debug-camera")) a->debug_camera = true;
        else if (!strcmp(o, "--stage") && v) {
            char *end = NULL;
            long n = strtol(v, &end, 10);
            if (end && !*end) a->quick_stage = (s32)n;
            else a->quick_stage_name = v;   // a name: matched when the content is known (quick_start)
            i++;
        }
        else if (!strcmp(o, "--stage-game") && v) a->quick_stage_game = gamedata_parse_game(v), i++;
        else if (!strcmp(o, "--bench-frames") && v) a->bench_frames = atoi(v), i++;
        else if (!strcmp(o, "--window") && v) sscanf(v, "%dx%d", &a->win_w, &a->win_h), i++;
        else if (!strcmp(o, "--window-pos") && v) a->win_pos = sscanf(v, "%d,%d", &a->win_x, &a->win_y) == 2, i++;
        else if (!strcmp(o, "--headless")) a->headless = true;
        else if (!strcmp(o, "--show")) a->show = true;
        else if (!strcmp(o, "--fullscreen")) a->fullscreen_cli = true;
        else if (!strcmp(o, "--normalize-music") && v) a->music_norm_cli = atoi(v) != 0, i++;
        else if (!strcmp(o, "--portrait-style") && v) {   // the select screen's portraits (bakedart.h): official or baked
            a->portrait_style_cli = !strcmp(v, "baked") ? PORTRAIT_STYLE_BAKED : PORTRAIT_STYLE_OFFICIAL;
            i++;
        } else if (!strcmp(o, "--portrait-light") && v) {
            for (s32 k = 0; k < BAKE_LIGHT_COUNT; k++)
                if (!strcmp(v, kBakeLightNames[k])) a->portrait_light_cli = k;
            i++;
        } else if (!strcmp(o, "--portrait-size") && v) {   // the baked portraits' size (storage.h): 1152 or 768, this run's only
            a->portrait_size_cli = bake_size_index((u32)atoi(v)) >= 0 ? atoi(v) : 0;
            if (!a->portrait_size_cli) SDL_Log("--portrait-size %s: 1152 or 768", v);
            i++;
        }
        else if (!strcmp(o, "--sync-import")) a->sync_import = true;
        else if (!strcmp(o, "--no-prefetch")) a->no_prefetch = true;
        else if (!strcmp(o, "--inspector")) a->insp.show = true;
        else if (!strcmp(o, "--lab-tab") && v) a->insp.lab.show = true, labpanel_select_tab(v), i++;   // the lab panel up on that tab (screenshots)
        else if (!strcmp(o, "--lab")) a->insp.lab.show = true;   // the lab mode panel up from the start (its Recent tab: what the sim reads)
        else if (!strcmp(o, "--focus-cam") && v) {   // the inspector's focus camera: PORT[:LON[:LAT[:DIST[:AT[:FOV]]]]] (1-based port, degrees, heights; AT the aim's fraction of the height)
            f32 lon = 0.0F, lat = 10.0F, dist = 4.0F, at = 0.55F, fov = 30.0F;
            int port = 1;
            sscanf(v, "%d:%f:%f:%f:%f:%f", &port, &lon, &lat, &dist, &at, &fov);
            a->insp.focus_cam = true, a->insp.focus_port = port - 1, a->insp.focus_lon = lon, a->insp.focus_lat = lat, a->insp.focus_dist = dist;
            a->insp.focus_height = at, a->insp.focus_fov = fov;
            i++;
        }
        else if (!strcmp(o, "--css-panel")) a->insp.css_panel = true;       // the character select view's developer panel
        else if (!strcmp(o, "--css-fallback")) a->css_fallback = true;
        else if (!strcmp(o, "--css-demo")) a->css_demo = true;     // the synced draw list instead of the view
        else if (!strcmp(o, "--ui-demo")) a->ui_demo = true;       // (--screenshot --audio-wav: the menus' sounds; live: perf runs)
        else if (!strcmp(o, "--ui-sounds-dir") && v) a->ui_sounds_dir = v, i++;
        else if (!strcmp(o, "--css-theme-look") && v) css_theme_look_set(v, strrchr(v, '/') ? strrchr(v, '/') + 1 : v), i++;   // a theme folder's look.toml / style.txt over the global ones, for captures
        else if (!strcmp(o, "--css-window") && v) css_bg_set_window(v), i++;   // the cell windows' backdrop (theme.toml cell_window), for captures
        else if (!strcmp(o, "--css-bg") && v) css_bg_set(v), i++;          // the character select's background preset
        else if (!strcmp(o, "--css-bg-image") && v) css_bg_set_image(v), i++;   // ... or an image
        else if (!strcmp(o, "--css-hold") && v) cssview_hold((f32)atof(v)), i++;   // screenshots: the in transition held at u
        else if (!strcmp(o, "--css-tunes") && v) snprintf(s_css_tunes, sizeof s_css_tunes, "%s", v), i++;   // the layout tunes from FILE, not data/css/layout.toml (screenshots, A/B)
        else if (!strcmp(o, "--settings")) a->shell_screen = a->shell_screen ? a->shell_screen : "settings-open";
        else if (!strcmp(o, "--shell-screen") && v) a->shell_screen = v, i++;
        else if (!strcmp(o, "--assets")) {   // [GAME[:GROUP | :ID]]: the asset browser (an id opens its viewer)
            a->shell_screen = "assets";
            if (v && v[0] != '-') a->assets_arg = v, i++;
        } else if (!strcmp(o, "--asset-view") && v) {   // CLIP,FRAME,FLAGS,YAW,LIGHT: the viewer held for a screenshot (assetscreen_set_view)
            int c = -1, fl = 0, li = -1;
            float fr = 0.0F, yw = 35.0F;
            sscanf(v, "%d,%f,%d,%f,%d", &c, &fr, &fl, &yw, &li);
            assetscreen_set_view(c, fr, (u32)fl, yw, li);
            i++;
        } else if (!strcmp(o, "--trophy") && v) a->trophy_arg = v, a->shell_screen = "trophy", i++;   // GAME[:ID]: one trophy on its stand
        else if (!strcmp(o, "--trophy-gallery")) a->trophy_gallery = true, a->shell_screen = "trophy";
        else if (!strcmp(o, "--trophy-yaw") && v) trophyscreen_set_yaw((f32)atof(v)), i++;   // the turntable held at DEG (screenshots)
        else if (!strcmp(o, "--trophy-shots") && v) a->trophy_shots = a->shot_path = v, a->shell_screen = "trophy", i++;
        else if (!strcmp(o, "--trophy-step") && v) a->trophy_step = atoi(v), i++;
        else if (!strcmp(o, "--shell-open")) a->shell_open_arg = true;
        else if (!strcmp(o, "--shell-nav") && v) a->shell_nav = v, i++;
        else if (!strcmp(o, "--css-poster")) css_poster_cli = a->css_poster_cli = true;   // the poster character select layout (theme.toml `character_select` asks for it too)
        else if (!strcmp(o, "--css-profile")) a->css_profile_cli = true;   // the profile character select layout (theme.toml `character_select = "profile"` asks for it too)
        else if (!strcmp(o, "--sss-classic")) a->sss_classic_cli = true;   // the stage select's earlier layout (a close-up, pages) instead of the stacks' grid
        else if (!strcmp(o, "--stage-list") && v) stage_list_arg = v, i++;     // the stage select's stacks (default <data>/stage_select.toml; picks.h StageList)
        else if (!strcmp(o, "--no-stage-list")) no_stage_list = true;
        else if (!strcmp(o, "--css-train")) a->css_train_cli = true;   // the train character select layout (theme.toml `character_select = "train"` asks for it too)
        else if (!strcmp(o, "--css-train-rel")) a->css_train_cli = a->css_train_rel_cli = true;   // ... its figures at their true relative sizes (theme.toml `train_scale = "relative"`; portraitbake --relative's bakes)
        else if (!strcmp(o, "--stage-select")) a->stage_select = true;
        else if (!strcmp(o, "--event") && v) a->event_arg = v, i++;   // a special event on every stage select (sevent.h: tabuu)
        else if (!strcmp(o, "--event-screen") && v) a->event_arg = v, a->event_screen = a->stage_select = a->quick = true, i++;   // its screen at once, then its match
        else if (!strcmp(o, "--event-match") && v) a->event_arg = v, a->event_screen = a->event_match = a->stage_select = a->quick = true, i++;   // its match at once
        else if (!strcmp(o, "--screenshot") && v) a->shot_path = v, i++;
        else if (!strcmp(o, "--ticks") && v) a->shot_ticks = atol(v), i++;
        else if (!strcmp(o, "--audio-wav") && v) a->audio_wav = v, i++;
        else if (!strcmp(o, "--host-room")) {   // [PORT]: this app hosts the room (hostrelay.h)
            net = true, nc.mode = NP_RELAY_HOST;
            if (v && v[0] >= '0' && v[0] <= '9') nc.host_port = (u16)atoi(v), i++;
        } else if (!strcmp(o, "--password") && v) nc.password = v, i++;
        else if (!strcmp(o, "--join") && v) {
            if (strcmp(v, "-") != 0) {   // a host's room is joined by its address alone
                SDL_Log("--join %s: rooms have no codes to join by: --join - --relay HOST[:PORT] joins the room a player hosts there", v);
                return SDL_APP_FAILURE;
            }
            net = true, nc.mode = NP_RELAY_JOIN, nc.room = v, i++;
        }
        else if (!strcmp(o, "--direct") && v) net = true, nc.mode = v[0] == ':' ? NP_DIRECT_HOST : NP_DIRECT_JOIN, nc.direct = v, i++;
        else if (!strcmp(o, "--relay") && v) nc.relay = v, i++;   // (the host's address, for --join -)
        else if (!strcmp(o, "--seat")) nc.want_seat = true;              // a spectator: a seat at the next CSS
        else if (!strcmp(o, "--spectate-log")) nc.spectate_log = true;   // a spectator: replay the room's retained log
        else if (!strcmp(o, "--delay") && v) nc.delay = !strcmp(v, "auto") ? NETPLAY_DELAY_AUTO : atoi(v), i++;
        else if (!strcmp(o, "--latency") && v) nc.latency_ms = (u32)atoi(v), i++;
        else if (!strcmp(o, "--jitter") && v) nc.jitter_ms = (u32)atoi(v), i++;
        else if (!strcmp(o, "--loss") && v) nc.loss_pct = (u32)atoi(v), i++;
        else if (!strcmp(o, "--bandwidth") && v) nc.bandwidth_kbs = (u32)atoi(v), i++;
        else if (!strcmp(o, "--record") && v) nc.record_path = v, i++;
        else if (!strcmp(o, "--code-file") && v) nc.code_path = v, i++;
        else if (!strcmp(o, "--sums") && v) nc.sums_path = v, i++;
        else if (!strcmp(o, "--bot")) a->bot_on = true;
        else if (!strcmp(o, "--bot-room")) a->bot_room = a->demo_long = true;   // (dev, tests: tools/test_app_theme_switch.py; the damage ramps as --demo-long-match's, $SM_DEMO_RAMP)
        else if (!strcmp(o, "--partner")) partner = true;
        else if (!strcmp(o, "--css-layout") && v) {   // the character select's layout (a content rule: FRONTEND §3.13)
            a->css_layout_cli = !strcmp(v, "merged") ? 1 : !strcmp(v, "slices") ? 0 : -2, i++;
            if (a->css_layout_cli == -2) {
                usage();
                return SDL_APP_FAILURE;
            }
        }
        else if (!strcmp(o, "--demo-ko")) a->demo_ko = true;
        else if (!strcmp(o, "--demo-attack")) a->demo_attack = true;
        else if (!strcmp(o, "--demo-xg")) a->demo_xg = true;
        else if (!strcmp(o, "--demo-pve")) a->demo_pve = true;
        else if (!strcmp(o, "--demo-tabuu")) a->demo_tabuu = true;
        else if (!strcmp(o, "--demo-grab")) a->demo_grab = true;
        else if (!strcmp(o, "--demo-reflect")) a->demo_reflect = true;
        else if (!strcmp(o, "--demo-steve")) a->demo_steve = true;
        else if (!strcmp(o, "--demo-lab")) a->demo_lab = true;   // P1 jumps, double jumps, forward smashes, fires (lab mode's chart)
        else if (!strcmp(o, "--demo-hybrid")) a->demo_hybrid = true;   // P1 a hybrid's moves (research/crossgame.md §19)
        else if (!strcmp(o, "--demo-shoot") && v) a->demo_shoot = !strcmp(v, "s") ? 2 : !strcmp(v, "hi") ? 3 : !strcmp(v, "lw") ? 4 : !strcmp(v, "s4") ? 5 : 1, i++;
        else if (!strcmp(o, "--demo-roll")) a->demo_roll = true;
        else if (!strcmp(o, "--rounds") && v) a->bot.rounds = atoi(v), i++;
        else if (!strcmp(o, "--track-popup")) party_track_popup = true;
        else if (!strcmp(o, "--no-track-popup")) party_track_popup = false;   // (the track drawn instead: every peer must pass it)
        else if (!strcmp(o, "--match-ticks") && v) a->bot.match_ticks = (u64)atoll(v), i++;
        else if (!strcmp(o, "--bot-hover") && v) a->bot.hover_until = (u64)atoll(v), i++;
        else if (!strcmp(o, "--bot-stage-rest") && v) a->bot.stage_rest = (u64)atoll(v), i++;
        else if (!strcmp(o, "--shot-prefix") && v) a->shot_prefix = v, i++;
        else if (!strcmp(o, "--quit-at") && v) a->quit_at = (u64)atoll(v), i++;
        else if (!strcmp(o, "--seed") && v) a->seed_override = (u32)strtoul(v, NULL, 0), i++;   // local play's seed (wait variants, random picks): two captures show the same pose
        else if (!strcmp(o, "--fps-cap") && v) a->fps_cap = (u32)atoi(v), i++;
        else if (!strcmp(o, "--hitch") && v) {
            unsigned ms = 0, ev = 0;
            sscanf(v, "%u:%u", &ms, &ev);
            a->hitch_ms = ms, a->hitch_every_s = ev ? ev : 5;
            i++;
        }
        else if (!strcmp(o, "--title") && v) title = v, i++;
        else if (!strcmp(o, "--log-dir") && v) i++;          // (read before everything: the log opens first)
        else if (!strcmp(o, "--no-log")) {
        } else if (!strcmp(o, "--send-report")) send_report = true;
        else if (!strcmp(o, "--pacing") && v) pacing_arg = !strcmp(v, "timer") ? PACING_TIMER : PACING_DISPLAY, i++;
        else if (!strcmp(o, "--interpolate") && v) interp_arg = atoi(v), i++;
        else if (!strcmp(o, "--xg-hit-sound") && v) xgsnd_arg = !strcmp(v, "victim") ? 1 : !strcmp(v, "stage") ? 2 : 0, i++;   // (this run only: sm_xhit.h SM_XS_*)
        else if (!strcmp(o, "--gpu-sync") && v) gpusync_arg = atoi(v), i++;
        else if (!strcmp(o, "--frame-limiter") && v) a->no_frame_limiter = atoi(v) == 0, i++;
        else if (!strcmp(o, "--vsync") && v) vsync_arg = atoi(v), i++;   // (unattended runs: a display that sleeps)
        else if (!strcmp(o, "--graphics") && v) graphics_arg = !strcmp(v, "simple"), i++;   // GRAPHICS for this run: full | simple (simplegfx.h)
        else if (!strcmp(o, "--no-pads")) a->no_pads = true;
        else if (!strcmp(o, "--padrouter")) a->padrouter_cli = true;                    // tools/padrouter's pads (docs/PLAYTEST.md)
        else if (!strcmp(o, "--padrouter-port") && v) a->padrouter_port = (u16)atoi(v), a->padrouter_cli = true, i++;
        else if (!strcmp(o, "--tick-lock")) a->tick_lock = true;   // the match's pads per tick from the router, shared with the emulator
        else if (!strcmp(o, "--lock-log") && v) a->lock_log = v, i++;
        else if (!strcmp(o, "--replay") && v) replay_arg = v, i++;                       // a local session's recording (playtest.h)
        else if (!strcmp(o, "--replay-seek") && v) a->replay_seek = (u64)atoll(v), i++;
        else if (!strcmp(o, "--notes-dir") && v) a->notes_dir = v, i++;                  // the match folders' root (notes.h)
        else if (!strcmp(o, "--note-wav") && v) a->note_wav = v, i++;                    // test hook: the microphone's stand-in
        else if (!strcmp(o, "--pause-quit-at") && v) a->pause_quit_at = (u64)atoll(v), i++;   // test hook: the pause menu's quit at match tick T
        else if (!strcmp(o, "--pause-resume-at") && v) {   // test hook: a pause at match tick T, resumed N ticks later (T[:N], N 60 by default)
            unsigned long long t = 0, n = 60;
            if (sscanf(v, "%llu:%llu", &t, &n) >= 1) a->pause_resume_at = t, a->pause_resume_len = n;
            i++;
        }
        else if (!strcmp(o, "--note-at") && v) {                                          // test hook: the note key held over match ticks A:B,...
            for (const char *q = v; *q && a->nnote_at < 8;) {
                unsigned long long x = 0, y = 0;
                if (sscanf(q, "%llu:%llu", &x, &y) == 2 && y > x) a->note_at[a->nnote_at][0] = x, a->note_at[a->nnote_at][1] = y, a->nnote_at++;
                const char *c = strchr(q, ',');
                if (!c) break;
                q = c + 1;
            }
            i++;
        }
        else if (!strcmp(o, "--replay-trace") && v) {
            if (!(a->replay_trace = fopen(v, "w"))) SDL_Log("--replay-trace %s: can't write it", v);
            i++;
        }
        else if (!strcmp(o, "--pack") && v) a->pack_arg = v, i++;   // ID|NAME|HASH: a param pack (packlib.h)
        else if (!strcmp(o, "--pve-enemy") && v) {   // brawl:NAME[,NAME..] (up to BEN_KINDS; kBrawlEnemyNames), brawl:random[:SEED], brawl:list names them (research/brawl/subspace.md §20)
            char names[512];
            snprintf(names, sizeof names, "%s", v);
            memset(a->pve_kind, 0, sizeof a->pve_kind);
            a->pve_draw = false;
            s32 nk = 0;
            bool bad = strncmp(names, "brawl:", 6) != 0;
            // brawl:random[:SEED]: the whole pool (kBrawlEnemyNames, less the Jyakeel, which takes no damage) in the match, each of the --pve-count enemies (6 unless given)
            // of a kind drawn from it by the match seed, SEED and its number (ben_draw; the spawn logs the kinds it made). SEED repeats a draw; it is logged here
            if (!bad && !strncmp(names + 6, "random", 6) && (names[12] == 0 || names[12] == ':')) {
                for (u32 k = 0; kBrawlEnemyNames[k].name; k++)
                    if (strcmp(kBrawlEnemyNames[k].name, "jyakeel")) ben_list_add(a->pve_kind, kBrawlEnemyNames[k].kind);
                a->pve_seed = names[12] == ':' ? (u32)strtoul(names + 13, NULL, 10) : (u32)(SDL_GetTicksNS() ^ (u64)SDL_GetPerformanceCounter());
                a->pve_draw = true;
                SDL_Log("--pve-enemy brawl:random:%u: %u kinds, each enemy's drawn from them", (unsigned)a->pve_seed, (unsigned)ben_list_len(a->pve_kind));
                if (!a->pve_count) a->pve_count = 6;
                i++;
                continue;
            }
            for (char *t = bad ? NULL : strtok(names + 6, ","); t; t = strtok(NULL, ",")) {
                if (!strncmp(t, "brawl:", 6)) t += 6;
                s32 kind = brawl_enemy_kind_by_name(t);
                if (kind < 0 || !ben_list_add(a->pve_kind, kind)) {
                    bad = true;
                    break;
                }
                nk++;
            }
            if (bad || !nk) {
                char list[2048] = "";
                for (u32 k = 0; kBrawlEnemyNames[k].name; k++)
                    snprintf(list + strlen(list), sizeof list - strlen(list), "  brawl:%-16s %s (kind %d)\n", kBrawlEnemyNames[k].name,
                             kBrawlEnemyNames[k].title, (int)kBrawlEnemyNames[k].kind);
                if (strcmp(v, "brawl:list")) SDL_Log("--pve-enemy: '%s' isn't a list of up to %d enemies the engine has", v, BEN_KINDS);
                fprintf(stdout, "Subspace enemies (--pve-enemy brawl:NAME[,NAME..]: up to %d, the enemies taking them in turn; or brawl:random[:SEED]: all of them but the "
                                "Jyakeel, each enemy's kind drawn from the seed):\n%s", BEN_KINDS, list);
                return strcmp(v, "brawl:list") ? (usage(), SDL_APP_FAILURE) : SDL_APP_SUCCESS;
            }
            if (!a->pve_count) a->pve_count = 1;
            i++;
        } else if (!strcmp(o, "--boss") && v) {   // melee:NAME, melee:list names them (research/melee/boss.md)
            a->boss_kind = 0;
            const char *nm = !strncmp(v, "melee:", 6) ? v + 6 : NULL;
            for (u32 k = 0; nm && kMeleeBosses[k].name; k++)
                if (!strcmp(nm, kMeleeBosses[k].name)) a->boss_kind = kMeleeBosses[k].kind + 1;
            if (!a->boss_kind) {
                fprintf(stdout, "Bosses (--boss melee:NAME):\n");
                for (u32 k = 0; kMeleeBosses[k].name; k++) fprintf(stdout, "  melee:%-12s %s\n", kMeleeBosses[k].name, kMeleeBosses[k].title);
                if (strcmp(v, "melee:list")) SDL_Log("--boss: '%s' isn't a boss the engine has", v);
                return strcmp(v, "melee:list") ? (usage(), SDL_APP_FAILURE) : SDL_APP_SUCCESS;
            }
            if (!a->boss_level) a->boss_level = 3;
            i++;
        } else if (!strcmp(o, "--boss-hp") && v) a->boss_hp = atoi(v) < 0 ? 0 : atoi(v), i++;
        else if (!strcmp(o, "--boss-level") && v) a->boss_level = atoi(v) < 1 ? 1 : atoi(v) > 6 ? 6 : atoi(v), i++;   // 1 very easy .. 5 very hard, 6 intense (ftBossLib_8015C530)
        else if (!strcmp(o, "--boss-attack") && v) a->boss_force = atoi(v), i++;
        else if (!strcmp(o, "--demo-boss")) a->demo_boss = true;
        else if (!strcmp(o, "--pve-count") && v) a->pve_count = atoi(v) < 0 ? 0 : atoi(v) > 12 ? 12 : atoi(v), i++;
        else if (!strcmp(o, "--beat") && v) a->beat_arg = v, i++;
        else if (!strcmp(o, "--stage-cycle") && v) a->cycle_arg = v, i++;
        else if (!strcmp(o, "--frames-out") && v) a->frames_out = v, i++;
        else if (!strcmp(o, "--trailer") && v) {   // a trailer shot's camera keys, places and shades (trailer.h; tools/trailer/trailer.py)
            char terr[256];
            if (!trailer_load(v, terr, sizeof terr)) {
                fprintf(stderr, "%s\n", terr);
                return SDL_APP_FAILURE;
            }
            models_set_fighter_shade(trailer_shade);
            models_set_hide_table(trailer_hide_table());
            i++;
        } else if (!strcmp(o, "--trailer-log") && v) trailer_log_open(v), i++;   // a line per World tick (trailer.h)
        else if (!strcmp(o, "--frames-from") && v) a->frames_from = atoll(v), i++;
        else if (!strcmp(o, "--frames-to") && v) a->frames_to = atoll(v), i++;
        else if (!strcmp(o, "--stage-cycle-every") && v) a->cycle_every_arg = v, i++;
        else if (!strcmp(o, "--stage-cycle-defer") && v) a->cycle_defer_arg = v, i++;   // BPM[,EVERY[,OFFSET]][,late|skip] (crossgame.md §20)
        else if (!strcmp(o, "--video") && v) a->vmask_path = v, a->quick = true, i++;   // the video-mask stage (crossgame.md §21)
        else if (!strcmp(o, "--video-hold") && v) a->vmask_hold = atoi(v), i++;   // ticks a colour must hold (default 3)
        else if (!strcmp(o, "--stocks") && v) a->stocks_arg = atoi(v), i++;   // a quick match's stocks (a verify session's 10)
        else if (!strcmp(o, "--players") && v) a->players_arg = v, a->quick = true, i++;   // G:F[:C],... (docs/PLAYTEST.md)
        else if (!strcmp(o, "--input-opts") && v && a->ninopts_args < 8) a->inopts_args[a->ninopts_args++] = v, i++;   // P1:buffer=3,hold=off (sm_inopts.h)
        else if (!strcmp(o, "--room-input-rule") && v && a->ninrule_args < 8) a->inrule_args[a->ninrule_args++] = v, i++;   // buffer=force:1,ucf=default
        else if (!strcmp(o, "--split") && v) a->split_arg = v, a->quick = true, i++;      // G:F[:C][@[G:]S],G:F... (crossgame.md §18)
        else if (!strcmp(o, "--split-rules") && v) a->split_rules_arg = v, i++;
        else if (!strcmp(o, "--bots") && v) a->bots_arg = v, i++;
        else if (!strcmp(o, "--bots-idle")) a->bots_idle = true;   // the --bots players stand until toggled (docs/PLAYTEST.md)
        else if (!strcmp(o, "--muted")) prclient_sound_start(true);   // start muted (the playtest's sound, Shift+F9: docs/PLAYTEST.md)
        else if (!strcmp(o, "--cpus") && v) a->cpus_arg = v, i++;                         // 1-based lanes: CPU players (cpu.h)
        else if (!strcmp(o, "--cpu-level") && v) a->cpu_level = atoi(v), i++;                         // 1-based lanes: the app's bot fights
        else if (!strcmp(o, "--skin-studio")) a->skin_studio = true;              // the skin studio, no session
        else if (!strcmp(o, "--portrait-studio")) a->portrait_studio = true;      // the portrait studio, no session
        else if (!strcmp(o, "--art-studio")) a->art_studio = true, want_games = 1u << MGAME_ULTIMATE, css_poster_cli = a->css_poster_cli = true;   // the art studio (the Launch Day art's faces): Ultimate, the poster layout, no session
        else if (!strcmp(o, "--pose-studio")) a->pose_studio = true;              // the pose studio, no session
        else if (!strcmp(o, "--bumper-studio")) a->bumper_studio = true;          // the victory bumper studio, no session
        else if (!strcmp(o, "--silhouette-lab")) a->silhouette_lab = true;        // the silhouette lab's window
        else if (!strcmp(o, "--look-studio")) a->look_studio = true;              // the look studio, no session
        else if (!strcmp(o, "--look") && v) snprintf(a->look_path, sizeof a->look_path, "%s", v), i++;   // the look file
        else if (!strcmp(o, "--bake-spec") && v) snprintf(a->bake_spec_path, sizeof a->bake_spec_path, "%s", v), i++;
        else if (!strcmp(o, "--studio-frame") && v) a->studio_frame = (f32)atof(v), a->studio_args.frame = (f32)atof(v), i++;
        else if (!strcmp(o, "--studio-view") && v) a->studio_view = v, i++;
        else if (!strcmp(o, "--portraits") && v) snprintf(a->portraits_path, sizeof a->portraits_path, "%s", v), i++;
        else if (!strcmp(o, "--wait-portraits")) a->wait_portraits = true;
        else if (!strcmp(o, "--skins-dir") && v) sk_set_skins_dir(v), i++;       // labels.toml, species, overrides
        else if (!strcmp(o, "--studio-fighter") && v) a->studio_args.fighter = v, i++;
        else if (!strcmp(o, "--studio-game") && v) a->studio_args.game = v, i++;
        else if (!strcmp(o, "--studio-costume") && v) a->studio_args.costume = atoi(v), i++;
        else if (!strcmp(o, "--studio-tab") && v) a->studio_args.tab = v, i++;   // paint, review, theme
        else if (!strcmp(o, "--studio-texture") && v) a->studio_args.texture = v, i++;
        else if (!strcmp(o, "--studio-select") && v) a->studio_args.select = v, i++;   // ISLAND[:CLUSTER]
        else if (!strcmp(o, "--studio-motion") && v) a->studio_args.motion = v, i++;
        else if (!strcmp(o, "--studio-theme") && v) a->studio_args.theme = v, i++;
        else if (!strcmp(o, "--studio-grid") && v) a->studio_args.grid = v, i++;
        else if (!strcmp(o, "--studio-yaw") && v) a->studio_args.yaw = (f32)atof(v), a->studio_args.yaw_given = true, i++;
        else if (!strcmp(o, "--studio-hue-cycle")) a->studio_args.hue_cycle = true;
        else if (!strcmp(o, "--studio-assign") && v) a->studio_args.assign = v, i++;
        else if (!strcmp(o, "--studio-save")) a->studio_args.save = true;
        else if (!strcmp(o, "--studio-zoom") && v) a->studio_args.zoom = v, i++;   // head: the eyeline tab's close-up
        else if (!strcmp(o, "--eyeline-auto") && v) a->studio_args.eyeline_auto = v, a->skin_studio = true, i++;
        else if (!strcmp(o, "--eyeline-sheet") && v) a->studio_args.eyeline_sheet = v, a->skin_studio = true, i++;
        else if (!strcmp(o, "--eye-xfer") && v) a->studio_args.eyeline_xfer = v, a->skin_studio = true, i++;
        else if (!strcmp(o, "--eyeline-out") && v) a->studio_args.eyeline_out = v, i++;
        else if (!strcmp(o, "--eyeline-dir") && v) a->studio_args.eyeline_dir = v, i++;
        else if (!strcmp(o, "--suit-auto") && v) a->studio_args.suit_auto = v, a->skin_studio = true, i++;
        else if (!strcmp(o, "--suit-sheet") && v) a->studio_args.suit_sheet = v, a->skin_studio = true, i++;
        else if (!strcmp(o, "--shirt")) a->studio_args.suit_shirt = a->studio_args.suit_shirt ? a->studio_args.suit_shirt : "weeb_trash";
        else if (!strcmp(o, "--shirt-theme") && v) a->studio_args.suit_shirt = v, i++;
        else if (!strcmp(o, "--decal-boxes") && v) a->studio_args.decal_boxes = v, i++;
        else if (!strcmp(o, "--prop-studio")) a->skin_studio = true, a->studio_args.tab = "prop";   // the prop studio (the skin studio's props tab)
        else if (!strcmp(o, "--prop-theme") && v) a->studio_args.prop_theme = v, i++;
        else if (!strcmp(o, "--prop-art") && v) a->studio_args.prop_art = v, i++;
        else if (!strcmp(o, "--suit-set") && v) a->studio_args.suit_set = v, i++;
        else if (!strcmp(o, "--suit-dir") && v) a->studio_args.suit_dir = v, i++;
        else if (!strcmp(o, "--themes-dir") && v) themes_dir = v, i++;
        else if (!strcmp(o, "--theme") && v) theme_arg = v, a->theme_cli = v, i++;
        else if (!strcmp(o, "--library") && v) library_arg = v, i++;
        else if (!strcmp(o, "--no-themes")) no_themes = true;
        else if (!strcmp(o, "--picks") && v) picks_arg = v, i++;
        else if (!strcmp(o, "--no-picks")) no_picks = true;
        else if (!strcmp(o, "--popup") && v) {
            a->popup_kind = !strcmp(v, "track") ? PARTY_POPUP_TRACK : !strcmp(v, "theme") ? PARTY_POPUP_THEME : -1;
            if (a->popup_kind < 0) return usage(), SDL_APP_FAILURE;
            i++;
        } else if (!strcmp(o, "--rotate-list") && v) {
            a->rotate_arg = v;
            i++;
        } else if (!strcmp(o, "--rotate-at") && v) {
            for (const char *p = v; *p && a->nrotate_at < MAX_SHOTS;) {
                a->rotate_at[a->nrotate_at++] = (u64)atoll(p);
                p = strchr(p, ',');
                if (!p) break;
                p++;
            }
            i++;
        } else if (!strcmp(o, "--place-at") && v) {
            for (const char *p = v; *p && a->nplace_at < MAX_SHOTS;) {
                a->place_at[a->nplace_at++] = (u64)atoll(p);
                p = strchr(p, ',');
                if (!p) break;
                p++;
            }
            i++;
        } else if (!strcmp(o, "--speed-at") && v) {
            for (const char *p = v; *p && a->nspeed_at < 24;) {
                const char *colon = strchr(p, ':'), *comma = strchr(p, ',');
                if (!colon || (comma && comma < colon)) break;
                a->speed_at[a->nspeed_at].ms = (u64)atoll(p);
                size_t n = comma ? (size_t)(comma - colon - 1) : strlen(colon + 1);
                snprintf(a->speed_at[a->nspeed_at].cmd, sizeof a->speed_at[0].cmd, "%.*s", (int)(n < 15 ? n : 15), colon + 1);
                a->nspeed_at++;
                if (!comma) break;
                p = comma + 1;
            }
            i++;
        } else if (!strcmp(o, "--popup-at") && v) a->popup_at = (u64)atoll(v), i++;
        else if (!strcmp(o, "--popup-lock") && v) a->popup_lock_at = (u64)atoll(v), i++;
        else if (!strcmp(o, "--popup-preview") && v) a->popup_preview_at = (u64)atoll(v), i++;
        else if (!strcmp(o, "--popup-cursor") && v) a->popup_cursor = atoi(v), i++;
        else if (!strcmp(o, "--shot-at") && v) {
            for (const char *p = v; *p && a->nshot_at < MAX_SHOTS;) {
                a->shot_at[a->nshot_at++] = (u64)atoll(p);
                const char *comma = strchr(p, ',');
                if (!comma) break;
                p = comma + 1;
            }
            i++;
        } else {
            usage();
            return SDL_APP_FAILURE;
        }
    }
    if (a->rf_on) {   // --rhythm-fight: a quick match of a game the fight plays (rhythmfight_game.h; --game, Melee by default), its default pair on its stage
        if (a->rfc.bpm < 40.0F || a->rfc.bpm > 300.0F) {
            SDL_Log("--rhythm-fight: BPM %g isn't 40..300", (double)a->rfc.bpm);
            return SDL_APP_FAILURE;
        }
        a->quick = true;
        if (a->quick_game < 0) a->quick_game = MGAME_MELEE;
        const RfGameOps *rg = rf_game_ops_mgame(a->quick_game);
        if (!rg) {
            SDL_Log("--rhythm-fight: it doesn't play %s yet (rf_games.c)", session_game_label(a->quick_game));
            return SDL_APP_FAILURE;
        }
        rfaudio_set_game(&a->rfa, rg);
        if (!a->fighter_given) a->quick_fighter = rg->f1;
        if (!a->quick_fighter2) a->quick_fighter2 = rg->f2;
        if (!a->quick_stage_name && a->quick_stage < 0) a->quick_stage_name = rg->stage;
        if (a->stocks_arg <= 0) a->stocks_arg = 99;
        a->rfc.pack_params = !a->rf_no_pack;
        a->rfc.pack_turbo = !a->rf_no_turbo;
        app_audio_tt_quiet(true);   // (no backing track: the stage's own music stays off, the clicks are the beat)
    }
    if (a->tt_on) {   // --timing-test: a quick Melee match, Fox against a standing Marth on Final Destination unless told otherwise
        char terr[300];
        a->quick = true;
        if (a->quick_game < 0) a->quick_game = MGAME_MELEE;
        if (!a->fighter_given) a->quick_fighter = "fox";
        if (!a->quick_fighter2) a->quick_fighter2 = "marth";
        if (!a->quick_stage_name && a->quick_stage < 0) a->quick_stage_name = "fd";
        if (a->stocks_arg <= 0) a->stocks_arg = 99;
        if (a->ttc.speed <= 0.0F) a->ttc.speed = 0.5F;
        a->ttc.log = SDL_getenv("SM_TT_LOG") != NULL || SDL_getenv("SM_TT_PAD") != NULL;
        a->turbo_arg |= 5;   // (a move is always cancellable here: Turbo-always; the hit-gated cancel too)
        a->tt = timingtest_create(&a->ttc, terr, sizeof terr);
        if (!a->tt) {
            SDL_Log("--timing-test: %s", terr);
            return SDL_APP_FAILURE;
        }
        SDL_Log("timing-test: %g BPM%s, first beat %.0f ms, grid 1/%d, game speed x%.2f, music %s", timingtest_bpm(a->tt), timingtest_estimated(a->tt) ? " (estimated)" : "",
                timingtest_first_beat_ms(a->tt), a->ttc.subdiv > 1 ? 8 : 4, (double)a->ttc.speed, a->ttc.music);
        app_audio_tt_quiet(true);   // (the stage's own music stays off: the file is the music)
        const char *tt_spec = SDL_getenv("SM_TT_PAD");
        if (tt_spec) tt_script_parse(a, tt_spec);
        const char *tt_live = SDL_getenv("SM_TT_LIVE");
        if (tt_live) {
            a->tt_nlive = tt_parse_events(tt_live, a->tt_live_ev, 64);
            a->ttc.log = true;
            SDL_Log("timing-test: SM_TT_LIVE: %d live pad entries (the player's presses in the play mode)", (int)a->tt_nlive);
        }
    }
    if (!want_games || a->quick_game == -2) {
        usage();
        return SDL_APP_FAILURE;
    }
    if (send_report) return send_report_cli(a);
    // the playtest (docs/PLAYTEST.md): --record in local play records this session; --replay plays one again, its
    // quick match set up as it was recorded (the descriptor's keys, playtest.h)
    if (!net) a->record_path = nc.record_path;
    if (replay_arg) {
        if (net) {
            SDL_Log("--replay plays a local session's recording (smpeer --replay checks a netplay one)");
            return SDL_APP_FAILURE;
        }
        char rerr[300], val[160];
        static char rpath[1100];
        replay_arg = notes_replay_path(replay_arg, rpath, sizeof rpath);   // (a match folder: its match.smrep)
        if (!pt_replay_open(&a->replay, replay_arg, rerr, sizeof rerr)) {
            SDL_Log("%s", rerr);
            return SDL_APP_FAILURE;
        }
        if (pt_replay_desc(&a->replay, "kind", val, sizeof val) && !strcmp(val, "match")) {
            // a match folder's recording (notes.h): the match's descriptor and its first state, not a quick match's setup
            if (!notes_replay_load(replay_arg, &a->replay_desc, &a->replay_snap, rerr, sizeof rerr)) {
                SDL_Log("--replay %s: %s", replay_arg, rerr);
                return SDL_APP_FAILURE;
            }
            a->replay_match = true;
            a->quick = false, a->players_arg = NULL, a->bots_arg = NULL, a->record_path = NULL;
            a->seed_override = (u32)a->replay.h.seed;
            a->replay.seek = a->replay_seek;
            SDL_Log("playtest: a match recording, from tick %llu", (unsigned long long)a->replay.h.start_tick);
        } else {
        static char rfighter[64], rfighter2[64], rstage[64];
        a->quick = pt_replay_desc(&a->replay, "quick", val, sizeof val) && atoi(val) != 0;
        if (pt_replay_desc(&a->replay, "game", val, sizeof val)) a->quick_game = atoi(val);
        if (pt_replay_desc(&a->replay, "game2", val, sizeof val)) a->quick_game2 = atoi(val);
        if (pt_replay_desc(&a->replay, "fighter", rfighter, sizeof rfighter)) a->quick_fighter = rfighter;
        a->quick_fighter2 = pt_replay_desc(&a->replay, "fighter2", rfighter2, sizeof rfighter2) && rfighter2[0] ? rfighter2 : NULL;
        if (pt_replay_desc(&a->replay, "costume", val, sizeof val)) a->quick_costume = atoi(val);
        if (pt_replay_desc(&a->replay, "costume2", val, sizeof val)) a->quick_costume2 = atoi(val);
        if (pt_replay_desc(&a->replay, "stage", val, sizeof val)) a->quick_stage = atoi(val);
        if (pt_replay_desc(&a->replay, "stage_game", val, sizeof val)) a->quick_stage_game = atoi(val);
        a->quick_stage_name = pt_replay_desc(&a->replay, "stage_name", rstage, sizeof rstage) && rstage[0] ? rstage : NULL;
        if (pt_replay_desc(&a->replay, "stage_select", val, sizeof val)) a->stage_select = atoi(val) != 0;
        static char rplayers[300];
        a->players_arg = pt_replay_desc(&a->replay, "players", rplayers, sizeof rplayers) && rplayers[0] ? rplayers : NULL;
        static char rsplit[300], rsplit_rules[64];   // (a split match's: research/crossgame.md §18)
        a->split_arg = pt_replay_desc(&a->replay, "split", rsplit, sizeof rsplit) && rsplit[0] ? rsplit : NULL;
        a->split_rules_arg = pt_replay_desc(&a->replay, "split_rules", rsplit_rules, sizeof rsplit_rules) && rsplit_rules[0] ? rsplit_rules : NULL;
        static char rbeat[64];   // (a to-the-beat match's: research/crossgame.md §20)
        a->beat_arg = pt_replay_desc(&a->replay, "beat", rbeat, sizeof rbeat) && rbeat[0] ? rbeat : NULL;
        static char rvideo[1024];   // (a video-mask match's: research/crossgame.md §21; the same file is needed)
        a->vmask_path = pt_replay_desc(&a->replay, "video", rvideo, sizeof rvideo) && rvideo[0] ? rvideo : NULL;
        if (pt_replay_desc(&a->replay, "video_hold", val, sizeof val)) a->vmask_hold = atoi(val);
        if (pt_replay_desc(&a->replay, "stocks", val, sizeof val)) a->stocks_arg = atoi(val);
        static char rcycle[400], rcycle_every[32], rcycle_defer[32];   // (a stage cycle's: FRONTEND.md "Stage cycle")
        if (pt_replay_desc(&a->replay, "cycle", rcycle, sizeof rcycle) && rcycle[0]) {
            a->cycle_arg = rcycle;
            a->cycle_every_arg = pt_replay_desc(&a->replay, "cycle_every", rcycle_every, sizeof rcycle_every) && rcycle_every[0] ? rcycle_every : NULL;
            a->cycle_defer_arg = pt_replay_desc(&a->replay, "cycle_defer", rcycle_defer, sizeof rcycle_defer) && rcycle_defer[0] ? rcycle_defer : NULL;
        }
        if (!pt_replay_desc(&a->replay, "inopts", a->replay_inopts, sizeof a->replay_inopts)) a->replay_inopts[0] = 0;   // (sm_inopts.h)
        if (!pt_replay_desc(&a->replay, "inrule", a->replay_inrule, sizeof a->replay_inrule)) a->replay_inrule[0] = 0;
        static char rcpus[SESSION_MAX_PLAYERS + 1];   // (the CPU players: their pads are made in the tick, not recorded)
        if (pt_replay_desc(&a->replay, "cpus", rcpus, sizeof rcpus)) {
            a->cpus_arg = rcpus;   // (the recording's, over any --cpus given with --replay)
            a->cpu_level = pt_replay_desc(&a->replay, "cpu_level", val, sizeof val) ? atoi(val) : 0;
        } else a->replay_no_cpus_key = true;   // (a recording from before 2026-12-22: the --cpus / --cpu-level given now stand in)
        a->bots_arg = NULL;   // (the bots' frames are in the recording)
        a->seed_override = (u32)a->replay.h.seed;
        a->record_path = NULL;   // (a replay is never recorded over)
        a->replay.seek = a->replay_seek;
        }
    }
    if (a->players_arg) {   // G:F[:C],...
        char tmp[300];
        snprintf(tmp, sizeof tmp, "%s", a->players_arg);
        a->nplayers = 0;
        for (char *save = NULL, *tok = strtok_r(tmp, ",", &save); tok && a->nplayers < SESSION_MAX_PLAYERS; tok = strtok_r(NULL, ",", &save)) {
            // G:F[:C]+G:F[:C]...: a to-the-beat rotation (research/crossgame.md §20), its first the player's pick
            s32 np = a->nplayers;
            a->pl_nrot[np] = 0;
            char *plus = strchr(tok, '+');
            if (plus) *plus++ = 0;
            while (plus) {
                char *nx = strchr(plus, '+');
                if (nx) *nx++ = 0;
                if (a->pl_nrot[np] >= MATCH_ROT_MAX - 1) {
                    SDL_Log("--players: a rotation has at most %d fighters", MATCH_ROT_MAX);
                    return SDL_APP_FAILURE;
                }
                char *rf = strchr(plus, ':');
                if (!rf) {
                    SDL_Log("--players: '%s' is not GAME:FIGHTER[:COSTUME]", plus);
                    return SDL_APP_FAILURE;
                }
                *rf++ = 0;
                char *rc = strchr(rf, ':');
                if (rc) *rc++ = 0;
                s32 r = a->pl_nrot[np]++;
                a->pl_rot_game[np][r] = gamedata_parse_game(plus);
                if (a->pl_rot_game[np][r] < 0) {
                    SDL_Log("--players: no game '%s'", plus);
                    return SDL_APP_FAILURE;
                }
                snprintf(a->pl_rot_fighter[np][r], sizeof a->pl_rot_fighter[np][r], "%s", rf);
                a->pl_rot_costume[np][r] = rc ? atoi(rc) : -1;
                plus = nx;
            }
            char *f = strchr(tok, ':');
            if (!f) {
                SDL_Log("--players: '%s' is not GAME:FIGHTER[:COSTUME]", tok);
                return SDL_APP_FAILURE;
            }
            *f++ = 0;
            char *ck = strchr(f, ':');
            if (ck) *ck++ = 0;
            s32 n = a->nplayers++;
            a->pl_game[n] = gamedata_parse_game(tok);
            if (a->pl_game[n] < 0) {
                SDL_Log("--players: no game '%s'", tok);
                return SDL_APP_FAILURE;
            }
            snprintf(a->pl_fighter[n], sizeof a->pl_fighter[n], "%s", f);
            a->pl_costume[n] = ck ? atoi(ck) : -1;
            // G:hybrid=ID (a file id under data/hybrids, or a path): research/crossgame.md §19
            a->pl_hybrid[n][0] = 0;
            if (!strncmp(f, "hybrid=", 7)) {
#if !(defined(SM_DEV_TOOLS) && SM_DEV_TOOLS)
                SDL_Log("--players %s: hybrid fighters are a developer feature, not in this build (SM_DEV_TOOLS is off)", tok);
                return SDL_APP_FAILURE;
#endif
                snprintf(a->pl_hybrid[n], sizeof a->pl_hybrid[n], "%s", f + 7);
            }
        }
    }
    if (a->quick_stage_name && !SDL_strcasecmp(a->quick_stage_name, "videomask")) {   // (--stage videomask: --video's host, FD)
        if (!a->vmask_path) {
            SDL_Log("--stage videomask: needs --video PATH (research/crossgame.md §21)");
            return SDL_APP_FAILURE;
        }
        a->quick_stage_name = "fd";
    }
    if (a->beat_arg) {   // --beat BPM[,EVERY[,OFFSET]][,late|skip] (research/crossgame.md §20)
        char tmp[64];
        snprintf(tmp, sizeof tmp, "%s", a->beat_arg);
        BeatRule r = { 0 };
        r.on = 1;
        s32 field = 0;
        for (char *save = NULL, *tok = strtok_r(tmp, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
            if (!strcmp(tok, "late") || !strcmp(tok, "skip")) {
                r.mode = !strcmp(tok, "skip") ? SM_BEAT_SKIP : SM_BEAT_LATE;
                continue;
            }
            char *end = NULL;
            double x = strtod(tok, &end);
            if (!end || *end || field > 2) {
                SDL_Log("--beat: '%s' isn't BPM[,EVERY[,OFFSET]][,late|skip]", a->beat_arg);
                return SDL_APP_FAILURE;
            }
            if (field == 0) {
                if (x * 100.0 < SM_BEAT_BPM100_MIN || x * 100.0 > SM_BEAT_BPM100_MAX) {
                    SDL_Log("--beat: BPM %s outside %d..%d", tok, SM_BEAT_BPM100_MIN / 100, SM_BEAT_BPM100_MAX / 100);
                    return SDL_APP_FAILURE;
                }
                r.bpm100 = (u16)(x * 100.0 + 0.5);
            } else if (field == 1) {
                if (x < 1 || x > SM_BEAT_EVERY_MAX || x != (double)(s32)x) {
                    SDL_Log("--beat: EVERY %s outside 1..%d", tok, SM_BEAT_EVERY_MAX);
                    return SDL_APP_FAILURE;
                }
                r.every = (u8)x;
            } else {
                if (x < 0 || x > 32767 || x != (double)(s32)x) {
                    SDL_Log("--beat: OFFSET %s outside 0..32767 ticks", tok);
                    return SDL_APP_FAILURE;
                }
                r.offset = (s16)x;
            }
            field++;
        }
        a->beat_rule = beat_rule_resolved(r);
    }
    if (a->split_arg) {   // --split A,B: two players, each GAME:FIGHTER[:COSTUME][@[GAME:]STAGE]
        char tmp[300];
        snprintf(tmp, sizeof tmp, "%s", a->split_arg);
        a->nplayers = 0;
        a->split = true;
        for (char *save = NULL, *tok = strtok_r(tmp, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
            if (a->nplayers >= SESSION_MAX_PLAYERS) {
                SDL_Log("--split: at most %d players", SESSION_MAX_PLAYERS);
                return SDL_APP_FAILURE;
            }
            s32 n = a->nplayers++;
            char *at = strchr(tok, '@');
            if (at) *at++ = 0;
            // GAME:FIGHTER[:COSTUME]+GAME:FIGHTER[:COSTUME]: the player's pair (Half n Half's), first pick starts; a pair for one, a pair for all
            char *plus = strchr(tok, '+');
            a->pl_nrot[n] = 0;
            if (plus) {
                *plus++ = 0;
                char *rf = strchr(plus, ':');
                if (!rf) {
                    SDL_Log("--split: '%s' is not GAME:FIGHTER[:COSTUME]", plus);
                    return SDL_APP_FAILURE;
                }
                *rf++ = 0;
                char *rc = strchr(rf, ':');
                if (rc) *rc++ = 0;
                a->pl_rot_game[n][0] = gamedata_parse_game(plus);
                if (a->pl_rot_game[n][0] < 0) {
                    SDL_Log("--split: no game '%s'", plus);
                    return SDL_APP_FAILURE;
                }
                snprintf(a->pl_rot_fighter[n][0], sizeof a->pl_rot_fighter[n][0], "%s", rf);
                a->pl_rot_costume[n][0] = rc ? atoi(rc) : -1;
                a->pl_nrot[n] = 1;
            }
            char *f = strchr(tok, ':');
            if (!f) {
                SDL_Log("--split: '%s' is not GAME:FIGHTER[:COSTUME][@[GAME:]STAGE]", tok);
                return SDL_APP_FAILURE;
            }
            *f++ = 0;
            char *ck = strchr(f, ':');
            if (ck) *ck++ = 0;
            a->pl_game[n] = gamedata_parse_game(tok);
            if (a->pl_game[n] < 0) {
                SDL_Log("--split: no game '%s'", tok);
                return SDL_APP_FAILURE;
            }
            snprintf(a->pl_fighter[n], sizeof a->pl_fighter[n], "%s", f);
            a->pl_costume[n] = ck ? atoi(ck) : -1;
            if (n < 2) a->split_sgame[n] = a->pl_game[n];   // (only the first two players' @ name the two stages)
            if (n < 2) a->split_stage[n][0] = 0;
            if (n < 2 && at && *at) {
                char *sc = strchr(at, ':');
                if (sc) {
                    *sc++ = 0;
                    a->split_sgame[n] = gamedata_parse_game(at);
                    if (a->split_sgame[n] < 0) {
                        SDL_Log("--split: no game '%s'", at);
                        return SDL_APP_FAILURE;
                    }
                    at = sc;
                }
                snprintf(a->split_stage[n], sizeof a->split_stage[n], "%s", at);
            }
        }
        for (s32 i = 0; i < a->nplayers; i++) a->split_pairs |= a->pl_nrot[i] > 0;
        for (s32 i = 0; i < a->nplayers; i++)
            if (a->split_pairs && !a->pl_nrot[i]) {
                SDL_Log("--split: P%d has no pair (GAME:FIGHTER+GAME:FIGHTER): one player's pair means every player's", (int)i + 1);
                return SDL_APP_FAILURE;
            }
        if (!a->split_pairs && a->nplayers != 2) {
            SDL_Log("--split: two sides, A,B (or a pair a player: GAME:FIGHTER+GAME:FIGHTER)");
            return SDL_APP_FAILURE;
        }
        if (a->split_rules_arg) {
            int r[5] = { 0, 0, 0, 0, 0 };
            sscanf(a->split_rules_arg, "%d,%d,%d,%d,%d", &r[0], &r[1], &r[2], &r[3], &r[4]);
            for (int k = 0; k < 5; k++) a->split_rule[k] = (u8)(r[k] < 0 ? 0 : r[k] > 255 ? 255 : r[k]);
        }
        a->players_arg = NULL;
        a->stage_select = false;
        a->quick_stage = -1;
        a->quick_stage_game = a->split_sgame[0];
        a->quick_stage_name = a->split_stage[0][0] ? a->split_stage[0] : NULL;
    }
    for (const char *b = a->bots_arg; b && *b; b++)
        if (*b >= '1' && *b <= '0' + SESSION_MAX_PLAYERS) a->bot_lanes |= (u8)(1u << (*b - '1'));
    if (a->bot_room && !a->bot_lanes) a->bot_lanes = 1u;   // (--bot-room: P1's bot by default)
    a->bot_live = a->bots_idle ? 0 : a->bot_lanes;
    prclient_set_bots(a->bot_lanes, a->bot_live);   // (the router's status and log: sent with the hellos)
    pt_hud_cpus(&a->pthud, a->bot_lanes, a->bot_live, 0, 0);
    for (const char *b = a->cpus_arg; b && *b; b++)
        if (*b >= '1' && *b <= '0' + SESSION_MAX_PLAYERS) a->cpu_lanes |= (u8)(1u << (*b - '1'));

    // Content first: it is what every peer must agree on, and it needs no window. With no game data the
    // shell still opens (its library says what's missing); a session needs content.
    char err[256], path[1024];
    // (a screenshot run leaves the settings out of the content, so its frames don't depend on them; a replay's content is
    // the recording's, which had this machine's settings: --replay --screenshot reads them too)
    const bool content_settings = !a->shot_path || replay_arg;
    {   // the Rhythm Game's mode: its charts are in the content folder's rhythm/ (rhgmode.h); its stage select is the song select (fsession.h FsStageHook)
        LocalSettings rs = settings_default();
        if (content_settings) settings_load(&rs);
        char rud[1024];
        theme_user_dir(themes_dir ? themes_dir : rs.themes_dir, rud, sizeof rud);
        rhgm_init(&a->rhg, rud, a->headless || a->shot_path != NULL);
        fsession_set_stage_hook(rhg_stage_hook, a);
    }
    // UI themes before the content (it offers them): the folder from --themes-dir or the settings
    if (!no_themes) {
        LocalSettings ts = settings_default();
        if (content_settings) settings_load(&ts);
        themes_load(a, themes_dir ? themes_dir : ts.themes_dir);
        theme_lib_set(&a->themes, a->tset, theme_lib_named(&a->themes, theme_arg ? theme_arg : ts.theme[0] ? ts.theme : THEME_FIRST_DEFAULT));
        theme_names_refresh(a);
        gamedata_set_themes(a->tset);
    }
    // the stage and track picks (data/picks.toml, picks.h): the stage lists and the stages' own tracks
    if (!no_picks && !gamedata_load_picks(picks_arg, data)) return SDL_APP_FAILURE;
    // the stage select's stacks (data/stage_select.toml, picks.h StageList): resolved with the picks, so they ride the host's
    if (!no_stage_list && !gamedata_load_stage_list(stage_list_arg, data)) return SDL_APP_FAILURE;
    {   // the select screen's layout tunes by game set (data/css/layout.toml, csslayout.h): before any content's lattice is built
        char lp[1024];
        if (s_css_tunes[0]) snprintf(lp, sizeof lp, "%s", s_css_tunes);
        else snprintf(lp, sizeof lp, "%s/css/layout.toml", data);
        csslayout_load(lp);
    }
    snprintf(path, sizeof path, "%s/fighters.toml", data);
    if (manifest_load(&a->manifest, path, err, sizeof err)) SDL_Log("manifest: %s (names fall back to kinds)", err);
    weebart_set_manifest(&a->manifest);   // (the theme's shirt pictures: the playable roster only, a form wearing its fighter's)
    {   // the portraits' crop parameters (portraitparams.h; FRONTEND §3.13 "Portrait crops"): presentation only
        if (!a->portraits_path[0]) snprintf(a->portraits_path, sizeof a->portraits_path, "%s/css/portraits.toml", data);
        if (!a->bake_spec_path[0]) snprintf(a->bake_spec_path, sizeof a->bake_spec_path, "%s/css/portrait_bake.toml", data);
        bakedart_set_path(a->bake_spec_path);   // (the baked portraits' parameters: the select screen's and the pose studio's)
        bakedart_preload();   // (their finished pictures from the last run, read while the rest starts: the select screen's first frame)
        PortraitParams *pp = malloc(sizeof *pp);
        if (pp && portrait_params_load(pp, a->portraits_path, err, sizeof err)) SDL_Log("portraits: %s: %s (the defaults)", a->portraits_path, err);
        else if (pp && pp->n + (pp->zoom != 1.0F) + (pp->offset_y != 0.0F)) SDL_Log("portraits: %s (%d tables)", a->portraits_path, (int)pp->n);
        if (pp) portrait_params_set(pp);
        free(pp);
    }
    {   // where the face is in the official artwork (artfaces.h): the Launch Day poster select centres on it
        if (!a->faces_path[0]) snprintf(a->faces_path, sizeof a->faces_path, "%s/themes/launch_day/faces.toml", data);
        if (artfaces_load(&a->art_faces, a->faces_path, err, sizeof err)) SDL_Log("art faces: %s: %s (none)", a->faces_path, err), artfaces_init(&a->art_faces);
        artfaces_bind(&a->art_faces, &a->manifest);
        artmasks_load(&a->art_masks, a->faces_path, &a->manifest);
        s_art_app = a;
        css_set_overflow_hook(art_overflow_layer);
    }
    {   // the skin studio's theme folders (its editor writes into the user's)
        LocalSettings ts = settings_default();
        if (!a->shot_path) settings_load(&ts);
        theme_user_dir(themes_dir ? themes_dir : ts.themes_dir, a->studio_user_themes, sizeof a->studio_user_themes);
        theme_sample_dir(a->studio_sample_themes, sizeof a->studio_sample_themes);
    }
    {   // the param packs (packlib.h): the user's content folder's packs/, the shipped data/packs, and the cache of ones received
        // Every game's key spaces first: the listing parses and hashes each pack, and a key whose space is not registered yet
        // is skipped, so a pack with fighter keys would list under another hash than it loads with (the match never loads).
        ssb64_tune_register(), melee_tune_register(), brawl_tune_register(), sm4sh_tune_register(), ult_tune_register();
        char user[PACKLIB_PATH], shipped[PACKLIB_PATH];
        snprintf(user, sizeof user, "%s/packs", a->studio_user_themes);
        snprintf(shipped, sizeof shipped, "%s/packs", sm_data_dir());
        a->packs = packstore_new(user, shipped, sm_cache_default_dir(5, "packs"));
        if (a->pack_arg) {
            const PackLib *lib = packstore_lib(a->packs);
            const PackEntry *pe = packlib_find_id(lib, a->pack_arg);
            for (u32 k = 0; !pe && k < lib->n; k++)
                if (!strcmp(lib->e[k].name, a->pack_arg)) pe = &lib->e[k];
            char *end = NULL;
            u64 want = strtoull(a->pack_arg, &end, 16);
            if (!pe && end && !*end && strlen(a->pack_arg) >= 8) pe = packlib_find_hash(lib, want);
            if (!pe) {
                fprintf(stderr, "--pack %s: no such pack (looked in %s, %s and the received packs)\n", a->pack_arg, user, shipped);
                return 1;
            }
            a->pack_hash = pe->hash;
            printf("PACK %s (%s, %u entries, hash %016llx)\n", pe->id, pe->name, (unsigned)pe->n, (unsigned long long)pe->hash);
        }
    }
    loadtrace_mark("data files");
    bool want_session = net || a->quick || a->css_demo || a->ui_demo || a->replay_match || a->bot_room ||
                        (a->shot_path && !a->shell_screen && !a->skin_studio && !a->portrait_studio && !a->pose_studio && !a->look_studio && !a->bumper_studio && !a->silhouette_lab && !a->art_studio &&
                         !a->rh_studio);
    u32 games = 0;
    bool css_merged = a->css_layout_cli == 1;
    a->paths = paths;
    // The game library (library.h): the default source of every game no flag or variable names.
    libjobs_init(&a->manifest, library_arg);
    {
        // Ultimate from the library whose preparation must run first (a new or replaced data.arc: ultprep.h): the shell starts
        // without it and its import job prepares and opens it, with its progress on the GAMES card (gamedata_open_game would
        // prepare it here, holding the start for as long). A run that needs a session now (a scripted match) opens it here.
        u32 open_now = want_games;
        if (!want_session && (want_games & (1u << MGAME_ULTIMATE)) && gamedata_origin(&paths, MGAME_ULTIMATE) == GAMEDATA_FROM_LIBRARY &&
            ultprep_needed(gamedata_path(&paths, MGAME_ULTIMATE)) && library_open_later(MGAME_ULTIMATE)) {
            open_now &= ~(1u << MGAME_ULTIMATE);
            SDL_Log("gamedata: Ultimate: its preparation runs in the library first (a new or replaced data.arc)");
        }
        games = gamedata_open(&paths, open_now);
        trophy_melee_register();   // (the games' trophy providers read their data when asked: trophy.h)
        trophy_brawl_register();
        asset_melee_register();   // (the asset catalogue: asset.h; built from the disc's data when first listed)
        asset_brawl_register();
        asset_sm4sh_register();
        asset_ult_register();     // (Ultimate's: from data.arc's listing, when first listed)
        asset_register_trophies();   // (the trophies as assets; again once Smash 4's provider is in)
        if (!games && want_session) {
            SDL_Log("no game data opened (add games to the library, pass --rom / --iso / --brawl-iso / --sm4sh-wua / --ult-arc / "
                    "or set SSB64_ROM / MELEE_ISO / BRAWL_ISO / SM4SH_WUA / ULT_ARC)");
            return SDL_APP_FAILURE;
        }
        for (s32 g = 0; g < MGAME_COUNT; g++) {
            if (!(games & (1u << g))) continue;
            if (gamedata_origin(&paths, g) != GAMEDATA_FROM_LIBRARY) library_note_external(g, gamedata_open_path(g));
        }
        // Each game's content part (per-fighter availability), assembled; later imports add parts (libjobs).
        gamedata_build_parts(&a->manifest, games);
        {
            LocalSettings ms = settings_default();
            if (content_settings) settings_load(&ms);
            css_merged = a->css_layout_cli >= 0 ? a->css_layout_cli == 1 : ms.css_merged;
            library_pump();
        }
        for (s32 g = 0; g < MGAME_COUNT; g++)
            if (games & (1u << g)) library_mark_open(g);
        log_games(games);
        // --partner: every player's fighter gets a partner copy (the double-fruit testbed, ARCHITECTURE
        // §2.9). A content rule: netplay peers must agree on it (the content table carries it).
        // The character select's layout (FRONTEND §3.13): slices unless --css-layout or the settings say merged. A
        // content rule too (netplay: the host's).
        u32 cflags = (partner ? SESSION_CONTENT_PARTNER : 0) | (css_merged ? SESSION_CONTENT_CSS_MERGED : 0) | (css_poster_cli ? SESSION_CONTENT_CSS_POSTER : 0);
        if (content_settings) {   // (the room's day / night: the setting's, seeding the first session; session_start_* refreshes it)
            LocalSettings ns = settings_default();
            settings_load(&ns);
            if (ns.night) cflags |= SESSION_CONTENT_NIGHT;
            if (ns.sss_classic) cflags |= SESSION_CONTENT_SSS_CLASSIC;
        }
        if (a->sss_classic_cli) cflags |= SESSION_CONTENT_SSS_CLASSIC;   // (the stage select's layout: a content rule, the host's in netplay)
        {   // the first theme's select layout (theme.toml `character_select`); themes_first does the same when the shell picks one
            const Theme *ft = a->tset ? theme_lib_find(&a->themes, a->tset->first) : NULL;
            if (ft && ft->def.css_poster == 1) cflags |= SESSION_CONTENT_CSS_POSTER;
            if (a->css_train_cli || (ft && ft->def.css_poster == 2)) cflags |= SESSION_CONTENT_CSS_TRAIN;
            if (a->css_profile_cli || (ft && ft->def.css_poster == 3)) cflags |= SESSION_CONTENT_CSS_PROFILE;
            cssview_set_train_rel(a->css_train_rel_cli || (ft && ft->def.train_rel));
        }
        {   // the first theme's games (theme.toml `games`); none of them open here: all
            const Theme *ft = a->tset ? theme_lib_find(&a->themes, a->tset->first) : NULL;
            if (ft && ft->def.games & games) gamedata_set_game_mask(ft->def.games);
        }
        if (games && gamedata_content(&a->content, &a->manifest, cflags, err, sizeof err)) {
            SDL_Log("content: %s", err);
            if (want_session) return SDL_APP_FAILURE;
            memset(&a->content, 0, sizeof a->content);
        }
        a->have_rom = games != 0;
        // --partner: every player's fighter gets a partner copy (the double-fruit testbed, ARCHITECTURE
        // §2.9). A content rule: netplay peers must agree on it (the content table carries it).
        if (partner) a->content.flags |= SESSION_CONTENT_PARTNER;
        if (css_merged) a->content.flags |= SESSION_CONTENT_CSS_MERGED;
        if (a->content.ncells) {
            s32 per[MGAME_COUNT] = { 0 };
            for (s32 i = 0; i < a->content.ncells; i++) per[a->content.cells[i].game >= 0 ? a->content.cells[i].game : 0]++;
            SDL_Log("content: %d cells, %s layout (64 %d, melee %d, brawl %d, sm4sh %d, ult %d)", (int)a->content.ncells,
                    css_merged ? "merged" : "slices", per[0], per[1], per[2], per[3], per[4]);
            static u8 table[SESSION_TABLE_MAX];
            size_t tl = session_content_table(&a->content, table, sizeof table);
            if (tl <= sizeof table) {
                a->content_hash = content_id(table, tl).hash;
                SDL_Log("content: table hash %016llx (%zu bytes)", (unsigned long long)a->content_hash, tl);
            }
        }
    }
    a->games = games;
    bool have_rom = a->have_rom;
    asset_cache_init(&a->cache, have_rom);
    loadtrace_mark("content");

    if (net) {
        a->room_specs = nc.mode == NP_RELAY_HOST ? (nc.max_specs ? nc.max_specs : NET_MAX_SPECS) : -1;   // (the room screen's)
        a->room_password = nc.password && nc.password[0];
        if (!session_start_net(a, &nc, err, sizeof err)) {
            SDL_Log("netplay: %s", err);
            return SDL_APP_FAILURE;
        }
    } else if (want_session) {
        if (!session_start_local(a, err, sizeof err)) {
            SDL_Log("%s", err);
            return SDL_APP_FAILURE;
        }
    }

    loadtrace_mark("session");
    settings_load(&a->settings);
    // (a screenshot run writes no settings but a file of its own: $SMASHENGINE_SETTINGS, the tests')
    if ((a->settings.ctl_migrate || a->settings.brawl_click_migrate) && (!a->shot_path || SDL_getenv("SMASHENGINE_SETTINGS"))) controls_migrate(a);
    if (a->settings.names_migrate && (!a->shot_path || SDL_getenv("SMASHENGINE_SETTINGS"))) names_migrate(a);   // (after: it reads the profiles)
    // the playtest notes (notes.h, developer builds): on in a played run; an unattended one (headless, a capture, --quit-at)
    // records only when asked (--notes-dir, --note-wav), so tests and captures leave no folders behind
    if (a->nnote_at && !a->note_wav) {
        SDL_Log("--note-at needs --note-wav (a scripted note never opens the real microphone)");
        a->nnote_at = 0;
    }
    if (!net && !a->replay.on && ((!a->headless && !a->shot_path && !a->quit_at) || a->notes_dir || a->note_wav)) {
        NotesConfig nc_ = { a->notes_dir, a->note_wav };
        notes_init(&nc_);
    }
    if (a->shot_path) {   // (the goldens' defaults; a run with its own settings file, the tests', keeps its controller names)
        const CtlAssignments names = a->settings.names;
        char lost[sizeof a->settings.gpu_lost];
        snprintf(lost, sizeof lost, "%s", a->settings.gpu_lost);
        a->settings = settings_default();
        if (SDL_getenv("SMASHENGINE_SETTINGS")) a->settings.names = names;
        snprintf(a->settings.gpu_lost, sizeof a->settings.gpu_lost, "%s", lost);   // (the machine's: a lost gpu device, below)
    }
    if (a->fullscreen_cli) a->settings.fullscreen = true;   // (this run's: not saved unless a setting changes)
    else if (a->win_pos) a->settings.fullscreen = false;    // (the same: a placed window is a window)
    if (a->music_norm_cli >= 0) a->settings.normalize_music = a->music_norm_cli != 0;   // (the same)
    if (a->portrait_style_cli >= 0) a->settings.portrait_style = a->portrait_style_cli;   // (the same)
    if (a->portrait_light_cli >= 0) a->settings.portrait_light = a->portrait_light_cli;
    if (a->portrait_size_cli) a->settings.portrait_size = a->portrait_size_cli, a->settings.portrait_size_from = 0;   // (the same)
    storage_init(&a->settings);   // (the portraits' size applied before gameprep and the select screen look a bake up: storage.h)
    storage_set_quiet(a->shot_path || a->headless);
    shell_init(&a->shell, &a->settings);
    credit_set_url_opener(a->shot_path || a->headless ? NULL : credit_open_sdl);   // (attribution cards: no browser from a capture or a headless run)
    {   // the rules page's first value (the command line's)
        char rerr[300];
        if (!rule_seed(a, rerr, sizeof rerr)) {
            SDL_Log("%s", rerr);
            return SDL_APP_FAILURE;
        }
    }
    if (!a->local && !a->np) shell_open(&a->shell, SHELL_HOME);
    if (a->shell_screen) {
        const char *sc = a->shell_screen;
        shell_open(&a->shell, !strcmp(sc, "device") ? SHELL_DEVICE : !strcmp(sc, "online") ? SHELL_ONLINE
                              : !strcmp(sc, "host") ? SHELL_HOSTROOM : !strcmp(sc, "join") ? SHELL_JOINROOM
                              : !strcmp(sc, "room") ? SHELL_ROOM
                              : !strncmp(sc, "settings", 8) ? SHELL_SETTINGS : !strncmp(sc, "report", 6) ? SHELL_REPORT
                              : !strcmp(sc, "games") ? SHELL_GAMES : SHELL_HOME);
        if (!strncmp(sc, "controls", 8)) {   // controls[:TAB]: the controls screen on a tab (all, ssb64, melee, brawl, sm4sh, ultimate)
            if (a->shot_path && !SDL_getenv("SMASHENGINE_SETTINGS")) {   // (it writes profiles: never into the user's folder from a capture)
                SDL_Log("controls: a capture of the controls screen needs $SMASHENGINE_SETTINGS (a settings file of its own)");
                return SDL_APP_FAILURE;
            }
            ctlscreen_open(&a->shell);
            if (sc[8] == ':') ctlscreen_set_tab(ctlp_tab_find(sc + 9, strlen(sc + 9)));
        }
        if (!strcmp(sc, "inrule")) ctlroom_open_rules(&a->shell);   // the room's input rules (ctlroom.h)
        if (!strcmp(sc, "storage")) storage_open(&a->shell);   // the cache's use and the portraits' size (storage.h)
        if (!strcmp(sc, "trophy")) {   // --trophy GAME[:ID] / --trophy-gallery / --trophy-shots: the trophy screen (trophyscreen.h)
            char spec[96] = "";
            if (a->trophy_arg) snprintf(spec, sizeof spec, "%s", a->trophy_arg);
            char *colon = strchr(spec, ':');
            if (colon) *colon = 0;
            s32 tg = spec[0] ? gamedata_parse_game(spec) : -1;
            const char *tid = colon && colon[1] ? colon + 1 : NULL;
            if ((spec[0] && tg < 0) || !trophyscreen_open(&a->shell, tg, tid, a->trophy_arg && tid && !a->trophy_shots)) {
                SDL_Log("trophy: nothing to show for '%s' (a game with trophies and its image are needed)", a->trophy_arg ? a->trophy_arg : "");
                return SDL_APP_FAILURE;
            }
        }
        if (!strcmp(sc, "assets")) {   // --assets [GAME[:GROUP | :ID]]: the asset browser (assetscreen.h)
            s32 ag = -1;
            const char *spec = NULL;
            char gk[16] = "";
            if (a->assets_arg) {
                const char *colon = strchr(a->assets_arg, ':');
                snprintf(gk, sizeof gk, "%.*s", colon ? (int)(colon - a->assets_arg) : (int)strlen(a->assets_arg), a->assets_arg);
                ag = gamedata_parse_game(gk);
                spec = colon && colon[1] ? (strchr(a->assets_arg, '#') ? a->assets_arg : colon + 1) : NULL;
            }
            if ((a->assets_arg && ag < 0) || !assetscreen_open(&a->shell, ag, spec)) {
                SDL_Log("assets: nothing to show for '%s' (a game with a catalogue and its image are needed)", a->assets_arg ? a->assets_arg : "");
                return SDL_APP_FAILURE;
            }
            if (a->shot_path) assetscreen_thumbs_all();   // (a screenshot: the grid's thumbnails all rendered before its frame)
        }
        if (!strncmp(sc, "report", 6)) reportsend_plan(&a->report, a->log_dir);   // (the report page: what a report holds now)
        if (!strcmp(sc, "report-send")) {   // (a capture of the page sending)
            char about[1024];
            report_about(a, about, sizeof about);
            reportsend_start(&a->report, about);
        }
        if (!strcmp(sc, "settings-open")) a->shell_screen = NULL;   // --settings: open there, not a screenshot
    }
    if (a->shell_open_arg && (a->local || a->np)) shell_open(&a->shell, SHELL_HOME);
    if (pacing_arg >= 0) a->settings.pacing = pacing_arg;
    if (interp_arg >= 0) a->settings.interpolate = interp_arg != 0;
    if (xgsnd_arg >= 0) a->settings.xg_hit_sound = xgsnd_arg;
    if (gpusync_arg >= 0) a->settings.gpu_sync = gpusync_arg != 0;
    if (vsync_arg >= 0) a->settings.vsync = vsync_arg != 0;
    if (graphics_arg < 0 && SDL_getenv("SM_GRAPHICS")) graphics_arg = !strcmp(SDL_getenv("SM_GRAPHICS"), "simple");
    if (graphics_arg >= 0) a->settings.gfx_simple = graphics_arg != 0;
    a->lat_log = SDL_getenv("SM_LATENCY") != NULL;
    a->lat_probe = SDL_getenv("SM_LATPROBE") != NULL;
    if (a->lat_probe) a->lat_log = true;
    if (SDL_getenv("SM_LATPROBE_SECS")) a->lat_quit_ns = (u64)atoi(SDL_getenv("SM_LATPROBE_SECS")) * 1000000000ull;
    if (a->lat_probe) SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");   // don't take the focus
    // Headless (FRONTEND §3.5 "Headless runs"): a --screenshot run unless --show, or --headless: the window hidden, the app never
    // activated, every frame drawn offscreen at the window's drawable size and the screenshot read from there
    if ((a->studio_args.eyeline_auto || a->studio_args.eyeline_sheet || a->studio_args.eyeline_xfer || a->studio_args.suit_auto || a->studio_args.suit_sheet) && !a->shot_path) {   // (the eyeline batch is a screenshot run: synchronous, headless; the picture is the studio's last frame)
        static char eye_shot[800];
        snprintf(eye_shot, sizeof eye_shot, "%s/eyeline_last.png", a->studio_args.eyeline_out ? a->studio_args.eyeline_out : ".");
        a->shot_path = eye_shot;
    }
    if ((a->shot_path || a->nshot_at > 0) && !a->show) a->headless = true;   // (--shot-at too: the netplay captures)
    if (a->show) a->headless = false;
    gfx_backend_select_from_env();   // SM_GFX=gl|gpu (gfx.h): the backend this run draws with
    if (a->headless) gfx_headless_hints();
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");   // (macOS: the click that brings the window forward also clicks what is under it)
    if (a->headless) SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy");   // (a headless run is never heard: the output exists, nothing plays; $SDL_AUDIO_DRIVER still wins)
    a->rng = 0x9E3779B97F4A7C15ull;
    // The adapter reader first: SDL's own GameCube driver must not claim the adapter at SDL_Init.
    input_init(a->settings.gc_direct && !a->no_pads && !a->shot_path && !a->padrouter_cli && !a->settings.padrouter);
    input_set_layout_source(device_layout, a);   // (each device's name and its layout: ctlname.h, ctlmap.h)
    if ((a->padrouter_cli || a->settings.padrouter) && !a->shot_path) input_set_padrouter(true, a->padrouter_port);
    if (a->tick_lock && prclient_enabled()) {
        if (a->lock_log) prclient_lock_log(fopen(a->lock_log, "w"));
        prclient_lock_enable(true);
    }
    if (a->force_debug) a->settings.debug_shapes = true;
    if (a->no_prefetch) a->settings.prefetch = false;
    a->insp.speed_percent = 100;
    a->pt_factor = 1.0F;
    a->pt_emu_sound_off = -1;
    if (!a->insp.focus_cam)   // (--focus-cam set its own)
        a->insp.focus_lon = 0.0F, a->insp.focus_lat = 10.0F, a->insp.focus_dist = 4.0F, a->insp.focus_height = 0.55F, a->insp.focus_fov = 30.0F;
    a->cam_params = camera_default_params();

    if (!SDL_Init(SDL_INIT_VIDEO | (a->no_pads ? 0 : SDL_INIT_GAMEPAD))) {
        SDL_Log("SDL_Init: %s", SDL_GetError());
        return SDL_APP_FAILURE;
    }
    if (SDL_getenv("SM_VPAD")) input_dev_vpad(SDL_getenv("SM_VPAD"), 1500);   // (dev: a scripted virtual gamepad, then quit: input.h)
    for (int attempt = 0;; attempt++) {   // (the default backend, SDL_GPU, may have no device here: then once more with GL)
#ifdef __ANDROID__
        SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
        gfx_pre_window_setup();
        SDL_WindowFlags wf = gfx_window_flags() | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (a->headless ? SDL_WINDOW_HIDDEN : 0);
        {
            SDL_PropertiesID wp = SDL_CreateProperties();
            SDL_SetStringProperty(wp, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
            SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, a->win_w > 0 ? a->win_w : 1280);
            SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, a->win_h > 0 ? a->win_h : 720);
            SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, (Sint64)wf);
            if (a->win_pos) {   // (--window-pos: where the playtest launcher puts it)
                SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_X_NUMBER, a->win_x);
                SDL_SetNumberProperty(wp, SDL_PROP_WINDOW_CREATE_Y_NUMBER, a->win_y);
            }
            a->win = SDL_CreateWindowWithProperties(wp);
            SDL_DestroyProperties(wp);
        }
        if (!a->win) {
            SDL_Log("window: %s", SDL_GetError());
            return SDL_APP_FAILURE;
        }
        if (!a->headless && !a->lat_probe) SDL_RaiseWindow(a->win);   // (a live window takes the focus: on macOS a window the app never activated for ignores clicks until another app has been focused)
        if (a->win_pos) {
            int x = 0, y = 0, w = 0, h = 0;
            SDL_GetWindowPosition(a->win, &x, &y);
            SDL_GetWindowSize(a->win, &w, &h);
            SDL_Log("window: at %d,%d, %dx%d (--window-pos %d,%d)", x, y, w, h, (int)a->win_x, (int)a->win_y);
        }
        a->gfx = gfx_device_create(a->win, a->settings.vsync && !a->shot_path);
        if (a->gfx && !gfx_backend_is_gl() && a->settings.gpu_lost[0]) {   // (the device was lost in an earlier run: settings.h gpu_lost)
            const char *r = perfgl_renderer();
            if (strcmp(r, a->settings.gpu_lost) != 0) {
                SDL_Log("gfx: the gpu device was lost in an earlier run on \"%s\"; this is \"%s\" (a new driver or GPU): the gpu backend again",
                        a->settings.gpu_lost, r);
                a->settings.gpu_lost[0] = 0;
                LocalSettings t;   // (as above: the file, this field changed)
                settings_load(&t);
                t.gpu_lost[0] = 0;
                settings_save(&t);
            } else if (gfx_backend_is_auto()) {
                SDL_Log("gfx: the gpu device was lost in an earlier run on this renderer (\"%s\", settings gfx.gpu_lost): falling back to GL "
                        "(SM_GFX=gpu tries the gpu backend anyway; a new driver tries it again)", r);
                gfx_device_destroy(a->gfx);
                a->gfx = NULL;
                SDL_DestroyWindow(a->win);
                a->win = NULL;
                gfx_backend_force_gl_because("the fallback: the gpu device was lost on this renderer in an earlier run");
                continue;
            } else {
                SDL_Log("gfx: the gpu device was lost in an earlier run on this renderer (\"%s\"); SM_GFX=gpu: trying it anyway", r);
            }
        }
        if (a->gfx) break;
        SDL_DestroyWindow(a->win);
        a->win = NULL;
        if (attempt == 0 && gfx_backend_is_auto() && !gfx_backend_is_gl()) {
            SDL_Log("gfx: no SDL_GPU device (%s); falling back to GL (SM_GFX=gl to choose it)", SDL_GetError());
            gfx_backend_force_gl();
            continue;
        }
        return SDL_APP_FAILURE;
    }
    if (a->headless) {
        // the drawable the window would have: its size in points times the display's pixel density (a hidden window
        // may report none)
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(a->win, &pw, &ph);
        f32 dens = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
        s32 ww = a->win_w > 0 ? a->win_w : 1280, wh = a->win_h > 0 ? a->win_h : 720;
        if (dens <= 0.0F) dens = 1.0F;
        if (pw < (int)(ww * dens + 0.5F)) pw = (int)(ww * dens + 0.5F), ph = (int)(wh * dens + 0.5F);
        if (!gfx_set_offscreen(a->gfx, (u32)pw, (u32)ph)) return SDL_APP_FAILURE;
        SDL_Log("gfx: headless, offscreen %dx%d", pw, ph);
    }
    loadtrace_mark("window and GPU device");
    gfx_set_frame_limiter(a->gfx, !a->no_frame_limiter);
    a->applied_vsync = a->settings.vsync;
    SDL_Log("gfx: %s: the %s backend (%s)", gfx_device_driver(a->gfx), gfx_backend_name(), gfx_backend_reason());
    importreport_set_gpu(gfx_device_driver(a->gfx));   // (import reports' platform line)
    // the quality's tier (perfgov.h): probed at the first launch and when the renderer changes; a capture run draws at the top level
    if (perfgov_init(&a->settings, gfx_backend_is_gl(), a->shot_path != NULL || a->nshot_at > 0) && !a->shot_path) settings_save(&a->settings);
    a->perf_knobs = perfgov_knobs(&a->settings, -1);
    // (the GL-only renderers say "gpu backend: <name> not ported yet" and fail their init on the gpu backend, until their ports)
    const bool gl = gfx_backend_is_gl();
    if (!ddraw_init() && gl) SDL_Log("ddraw: init failed; world shapes disabled");
    if (!ui_render_init() && gl) SDL_Log("ui_render: init failed; menus will not draw");
    trophy_sm4sh_register();   // (the trophy gallery asks the registry, trophy.h)
    asset_register_trophies();
    if (!uitext_install() && gl) SDL_Log("uitext: fonts missing; the shell keeps the stroke font");   // (the shell's type, uitext.h)
    if (!flag_init()) SDL_Log("flag: init failed; the shell has no animated background");   // (the UI theme's backgrounds; also reads its saved parameters)
    debug_ui_apply_saved_fonts();
#ifdef SM_GPU
    // (after the renderers' inits, which build their pipelines up front: a pipeline built in-frame lands in the stutter log)
    if (!gfx_backend_is_gl()) gfx_set_miss_hook(stutter_note);
#endif
    if (a->look_path[0]) cssview_set_look_path(a->look_path);   // (the select screen's look file, css/look.h)
    cssview_look_init();   // (the look file now: its [game.*] tables light the matches too, meshlook.h)
    if (!a->css_fallback && !cssview_init() && gl) SDL_Log("cssview: init failed; the character select draws its fallback");
    cssview_set_instant(a->shot_path != NULL);   // a screenshot's ticks run before its one frame
    postfx_set_sync(a->shot_path != NULL);   // (a screenshot's bloom is waited for, as before; a live run's builds on the shader workers from now)
    postfx_prewarm();
    // (a launch to the shell: the next room's background starts being made now, on its worker, through the rest of the start-up and
    // not from the shell's first frame: PLAY LOCAL waits for it; research/perf/launch.md)
    if (a->shell.open && !a->local && !a->np && !studio_up() && !a->shot_path && !a->css_fallback && !gfx_backend_is_gl()) shell_prewarm(a);
    loadtrace_mark("renderers");
    a->models = models_create((games & (1u << MGAME_SSB64)) != 0);   // models.c imports SSB64's only
    models_set_art_faces(a->models, &a->art_faces);
    models_set_art_masks(a->models, &a->art_masks);
    models_install_ui_hooks(a->models);
    models_set_pic_source(a->models, rhg_pic, a);   // (the Rhythm Game's song covers)
    roster_spin_set_figure(roster_figure, roster_height, a->models);   // (the roster wall backdrop's figures)
    stagebg_set(stage_bg_figure, a->models);   // (the trophy galleries' Final Destination)
    a->effects = app_effects_create();
    app_effects_set_stage_hidden_fn(stage_fx_hidden);
    models_set_overlay_source(a->models, app_effects_overlay, a->effects);   // the fighters' flashes and glows
    models_set_skeleton_source(a->models, app_effects_skeleton_id, a->effects);
    models_set_shake_source(a->models, app_effects_body_shake, a->effects);
    models_set_effects_source(a->models, box_effects, a);
    a->vicfx = vicfx_create();   // the posed fighters' own effects (vicfx.h: their victory / select motions' scripts)
    vicfx_install(a->vicfx, a->models);
    models_set_night_draw(night_draw);
    models_set_magnify_draw(magnify_draw);
    nightrec_init();   // (every match's log for the night screen's replayed variations: nightrec.h)   // the night victory screen's picture (nightpic.h), or its scenes (nightscene.h)
    models_set_shot_draw(matchshot_draw);   // the victory screen's picture (matchshot.h)   // the results' live winner box's effects
    suitdraw_models_hooks(a->models);   // (the suits and the sunglasses: a scripted --screenshot run too, which has no importer)
    suitdraw_set_dirs(a->studio_args.suit_dir, a->studio_args.eyeline_dir);
    // every game's programs built ahead on this machine, in the background (shaderjob.h)
    // (and the portrait bakes the select screen's grid needs: gameprep.h); a scripted --screenshot run reads their progress only
    // (--headless and --screenshot, the tests' and the tools' runs: progress only, unless $SM_SHADER_JOB=1 / $SM_GAMEPREP=1)
    {
        const char *sj = SDL_getenv("SM_SHADER_JOB"), *gp = SDL_getenv("SM_GAMEPREP");
        shaderjob_init((a->shot_path || a->headless) && !(sj && sj[0] == '1'));
        gameprep_init(NULL, (a->shot_path || a->headless) && !(gp && gp[0] == '1'));
    }
    // The importer threads (importer.h), after models_create (which fills Ultimate's hash table first).
    // A --screenshot run stays synchronous: its scripted ticks run unpaced, before any frame.
    // Without any game yet one runs too: the library's imports run on it (library.h).
    if (!a->shot_path && !a->sync_import) {
        a->imp = importer_create(2);
        models_set_importer(a->models, a->imp);
        suitdraw_set_importer(a->imp);
        libjobs_attach(a->imp);
        asset_jobs_install(&a->cache, a->imp);
        app_effects_set_importer(a->effects, a->imp);   // (Ultimate's effect models load there, not in the step that asks)
        victoryx_set_yield(importer_domain_wanted);   // (the victory sound extraction waits for the games' imports: importer.h)
    }
    suitdraw_models_hooks(a->models);   // (also in a --screenshot run, which has no importer threads: the suits build on the worker without the game locks)
    suitdraw_set_dirs(a->studio_args.suit_dir, a->studio_args.eyeline_dir);
    models_set_budget(a->models, (size_t)a->settings.model_cache_mb << 20, a->settings.prefetch && a->perf_knobs.prefetch);
    a->perf_prefetch = a->settings.prefetch && a->perf_knobs.prefetch;
    a->perf = SDL_getenv("SM_PERF") != NULL;
    loadtrace_mark("models and importer");
    a->imgui = imgui_ui_init(a->win, a->gfx);
    if (a->insp.lab.show) sm_param_enable(true);   // --lab: the Recent list records from the first tick (a --screenshot run's ticks run before any frame)
    if (!a->shot_path && !a->lat_probe) a->audio = app_audio_create();   // a latency probe run stays silent
    else if (a->audio_wav) a->audio = app_audio_create_offline();
    if (a->rf_on && a->audio_wav && a->audio && !a->rfa.on) rfaudio_attach(&a->rfa, a->audio);   // (--rhythm-fight: the hit sounds against the clicks)
    if (a->rf_on) rfaudio_load(&a->rfa);   // (the cached sound leads: --rf-align uses them live too)
    if (a->rf_on && a->audio) {   // (the fight's sound: the blob by default, --rf-sound; with gate or all, --rf-snap's delay)
        const bool snap = a->rfc.snap_peaks || (a->rf_sound == RF_SND_BLOB && a->rfc.align_peaks);   // (the blob's alignment is always rounded up)
        rf_sound_apply(a, a->rf_sound, snap);
        if (a->rf_sound == RF_SND_BLOB) a->rfc.align_peaks = a->rfc.snap_peaks = snap || a->rf_blob_align;   // (the conductor is made later, from rfc)
        if (a->rf_sound == RF_SND_GATE) a->rfp_gate_pre = RHS_GATE_PRE_MS, a->rfp_gate_post = RHS_GATE_POST_MS, a->rfp_gate_out = powf(10.0F, RHS_GATE_OUT_DB / 20.0F);
        app_audio_set_event_shape(a->audio, rf_event_shape, a);
    }
    if (a->tt && a->audio) {   // the timing test's music: the decoded file on the mixer, slaved to the sim clock each tick
        u32 mf, mr, mc;
        const s16 *mp = timingtest_pcm(a->tt, &mf, &mr, &mc);
        app_audio_tt_set(a->audio, mp, mf, mr, mc);
    }
    themeplay_set_lib(app_audio_theme(a->audio), &a->themes);
    // the menus' sounds (FRONTEND §3.19): data/ui_sounds.toml, the content folder's over it
    if (a->audio) uiplayer_load_maps(app_audio_ui(a->audio), data, a->ui_sounds_dir ? a->ui_sounds_dir : a->studio_user_themes);
    // the character select's own sounds (data/css/select_sounds.toml, the content folder's over it): extracted into the cache when missing
    if (a->audio) uiplayer_load_picks(app_audio_ui(a->audio), data, a->ui_sounds_dir ? a->ui_sounds_dir : a->studio_user_themes);
    // and the select motion a lock-in's victory sounds follow: the live model's (uiplayer.h)
    if (a->audio) uiplayer_set_motion_fn(app_audio_ui(a->audio), css_select_motion, a);
    apply_settings(a);
    loadtrace_mark("ui and audio device");
    a->last_ns = a->sec_start = SDL_GetTicksNS();
    if (a->skin_studio) studio_open(a, &a->studio_args);
    if (a->portrait_studio) {
        PortraitStudioArgs pa = { a->studio_args.game, a->studio_args.fighter, a->studio_args.costume < 0 ? 0 : a->studio_args.costume };
        portrait_studio_open(a, &pa);
    }
    if (a->pose_studio) pose_studio_open(a);
    if (a->look_studio) look_studio_open(a);
    if (a->bumper_studio) bumper_studio_open(a);
    if (a->silhouette_lab) silab_open(a->models, &a->content);
    if (a->art_studio) art_studio_open(a);
    if (a->rh_studio) {   // the rhythm studio (rhstudio.h): the themes' songs, the charts in the content folder's rhythm/
        RhStudioEnv env = { a->audio, &a->themes, a->songs, a->studio_user_themes, a->ttc.audio_offset_ms,
                            { a, rh_preview_stop, look_match_rect, rh_fight_start, rh_fight_state, rh_fight_arm, rh_fight_clock, rh_fight_stats,
                              rh_fight_roster, rh_fight_sound },
                            rh_studio_pads, rh_studio_pad_samples, a->rh_record,
                            a->rh_record_speed, a->audio_offset_given };
        if (!SDL_getenv("SM_INPUT_FRAME")) input_stamp_begin();   // (its pad read at its events' times: the sampler thread, stopped by input_shutdown; $SM_INPUT_FRAME: polled a frame)
        rhstudio_open(&env);
    }
    return SDL_APP_CONTINUE;
}

// A pad's Back toggles the shell (over a session); while it's open, the D-pad and A / B drive it.
static void gamepad_nav(App *a, const SDL_Event *ev)
{
    if (ev->type == SDL_EVENT_GAMEPAD_AXIS_MOTION && ev->gaxis.axis <= SDL_GAMEPAD_AXIS_LEFTY) {
        static int held[2];
        int i = ev->gaxis.axis, d = ev->gaxis.value > 20000 ? 1 : ev->gaxis.value < -20000 ? -1 : 0;
        if (d && d != held[i]) shell_nav(&a->shell, i ? d : 0, i ? 0 : d, false, false);
        held[i] = d;
        return;
    }
    if (ev->type != SDL_EVENT_GAMEPAD_BUTTON_DOWN) return;
    Uint8 b = ev->gbutton.button;
    bool session = a->local || a->np;
    if (b == SDL_GAMEPAD_BUTTON_START) {   // (the device screen's capture toggles with it: shell.h shell_nav_start)
        shell_nav_start(&a->shell);
        return;
    }
    if (shell_pad_captured(&a->shell)) return;   // (the device screen is showing this pad's buttons: none of them is a menu event, Back included)
    if (b == SDL_GAMEPAD_BUTTON_BACK) {
        if (a->shell.open && session) shell_close(&a->shell);
        else shell_open(&a->shell, SHELL_HOME);
        return;
    }
    s32 dy = b == SDL_GAMEPAD_BUTTON_DPAD_UP ? -1 : b == SDL_GAMEPAD_BUTTON_DPAD_DOWN ? 1 : 0;
    s32 dx = b == SDL_GAMEPAD_BUTTON_DPAD_LEFT ? -1 : b == SDL_GAMEPAD_BUTTON_DPAD_RIGHT ? 1 : 0;
    shell_nav(&a->shell, dy, dx, b == SDL_GAMEPAD_BUTTON_SOUTH, b == SDL_GAMEPAD_BUTTON_EAST);
    // the shoulders step a page's tabs (the controls screen), the west button is its secondary action (reset the row)
    s32 page = b == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER ? -1 : b == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER ? 1 : 0;
    if (page || b == SDL_GAMEPAD_BUTTON_WEST) shell_nav_page(&a->shell, page, b == SDL_GAMEPAD_BUTTON_WEST);
}

// The window size and the visible UI rectangle, for the shell's mouse.
static void shell_view(App *a, f32 *ww, f32 *wh, f32 vis[4])
{
    int w = 1, h = 1, pw = 1, ph = 1;
    SDL_GetWindowSize(a->win, &w, &h);
    SDL_GetWindowSizeInPixels(a->win, &pw, &ph);
    *ww = (f32)w, *wh = (f32)h;
    ui_render_visible((u32)(pw > 0 ? pw : 1), (u32)(ph > 0 ? ph : 1), &vis[0], &vis[1], &vis[2], &vis[3]);
}

// The mouse cursor hides after MOUSE_IDLE_MS without mouse activity and comes back on the next (the user's: "make sure
// mouse in sdl gets hidden after mouse inactivity"); never in a headless run (no window to show it in).
#define MOUSE_IDLE_MS 2000
static u64 s_mouse_ms;
static bool s_cursor_hidden;
static void cursor_activity(void)
{
    s_mouse_ms = SDL_GetTicks();
    if (s_cursor_hidden) SDL_ShowCursor(), imgui_ui_cursor_hidden(false), s_cursor_hidden = false;
}
static void cursor_idle(const App *a)
{
    if (s_cursor_hidden || a->headless || SDL_GetTicks() - s_mouse_ms < MOUSE_IDLE_MS) return;
    SDL_HideCursor(), imgui_ui_cursor_hidden(true), s_cursor_hidden = true;
}

static SDL_AppResult app_event(App *a, SDL_Event *ev);

SDL_AppResult SDL_AppEvent(void *appstate, SDL_Event *ev)
{
    App *a = appstate;
    if (ev->type == SDL_EVENT_QUIT) return rhstudio_hold_quit() ? SDL_APP_CONTINUE : SDL_APP_SUCCESS;   // (the studio's unsaved edits: asked first)
    u64 st_ev0 = SDL_GetTicksNS();
    SDL_AppResult st_res = app_event(a, ev);
    stutter_phase(ST_EVENTS, SDL_GetTicksNS() - st_ev0);
    return st_res;
}

static SDL_AppResult app_event(App *a, SDL_Event *ev)
{
    if (ev->type == SDL_EVENT_MOUSE_MOTION || ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev->type == SDL_EVENT_MOUSE_BUTTON_UP ||
        ev->type == SDL_EVENT_MOUSE_WHEEL)
        cursor_activity();
    input_event(ev);
    if (ev->type == SDL_EVENT_DROP_FILE && bumperstudio_is_open()) {   // a stock image dropped on the bumper studio
        bumperstudio_drop(ev->drop.data);
        return SDL_APP_CONTINUE;
    }
    if (studio_up()) {   // the skin studio takes the keyboard and mouse (its own keys: FRONTEND §3.18)
        if (a->imgui) imgui_ui_event(ev);
        if (rhstudio_event(ev)) return SDL_APP_CONTINUE;   // (the rhythm studio's keys: a tap timed by its event)
        return SDL_APP_CONTINUE;
    }
    gamepad_nav(a, ev);
    if (a->imgui) imgui_ui_event(ev);
    bool session = a->local || a->np;
    // The inspector's focus camera: right-drag orbits, the wheel zooms (not over the inspector itself).
    if (a->insp.focus_cam && session && !imgui_ui_wants_mouse()) {
        if (ev->type == SDL_EVENT_MOUSE_MOTION && (ev->motion.state & SDL_BUTTON_RMASK)) {
            a->insp.focus_lon += ev->motion.xrel * 0.4F;
            a->insp.focus_lat += ev->motion.yrel * 0.4F;
            if (a->insp.focus_lon > 180.0F) a->insp.focus_lon -= 360.0F;
            if (a->insp.focus_lon < -180.0F) a->insp.focus_lon += 360.0F;
            a->insp.focus_lat = a->insp.focus_lat < -89.0F ? -89.0F : a->insp.focus_lat > 89.0F ? 89.0F : a->insp.focus_lat;
            return SDL_APP_CONTINUE;
        }
        if (ev->type == SDL_EVENT_MOUSE_WHEEL) {
            a->insp.focus_dist *= ev->wheel.y > 0 ? 0.9F : ev->wheel.y < 0 ? 1.0F / 0.9F : 1.0F;
            a->insp.focus_dist = a->insp.focus_dist < 0.3F ? 0.3F : a->insp.focus_dist > 12.0F ? 12.0F : a->insp.focus_dist;
            return SDL_APP_CONTINUE;
        }
        if ((ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev->type == SDL_EVENT_MOUSE_BUTTON_UP) && ev->button.button == SDL_BUTTON_RIGHT)
            return SDL_APP_CONTINUE;
    }
    if (ev->type == SDL_EVENT_DROP_FILE) { // the library panel's import (library.h)
        char err[256];
        if (library_import(ev->drop.data, err, sizeof err)) snprintf(err, sizeof err, "importing %s", ev->drop.data);
        if (!a->shell.open) shell_open(&a->shell, SHELL_GAMES);   // (the games page shows the import; a page already open stays: several drops in a row)
        shell_message(&a->shell, err);
        return SDL_APP_CONTINUE;
    }
    if (ev->type == SDL_EVENT_KEY_DOWN && !ev->key.repeat && a->shell.editing < 0 && a->shell.bind_action < 0) {
        SDL_Scancode sc = ev->key.scancode;
        if (sc == SDL_SCANCODE_F1) { // the shell's settings
            if (a->shell.open && a->shell.screen == SHELL_SETTINGS && session) shell_close(&a->shell);
            else shell_open(&a->shell, SHELL_SETTINGS);
            return SDL_APP_CONTINUE;
        }
        if (sc == SDL_SCANCODE_ESCAPE && !a->shell.open && session) {
            shell_open(&a->shell, SHELL_HOME);
            return SDL_APP_CONTINUE;
        }
        // (Escape on the home screen outside a session no longer quits the app: a player pressing it to back out lost the app. QUIT is a button.)
    }
    f32 ww, wh, vis[4];
    shell_view(a, &ww, &wh, vis);
    if ((ev->type == SDL_EVENT_KEY_DOWN || ev->type == SDL_EVENT_KEY_UP) && notes_on() && a->settings.note_key > 0 &&
        ev->key.scancode == (SDL_Scancode)a->settings.note_key && a->shell.editing < 0 && a->shell.bind_action < 0 && !imgui_ui_wants_text()) {
        // the playtest notes' push-to-talk (notes.h): held, a voice note on the match tick (before the shell and the debug
        // windows, which would take the key; a release lost to a focus change is caught in the frame: note_kb_held)
        if (!ev->key.repeat) {
            a->note_kb_held = ev->type == SDL_EVENT_KEY_DOWN;
            notes_key(a->note_kb_held, a->np ? NULL : a->local);
        }
        return SDL_APP_CONTINUE;
    }
    if (ev->type == SDL_EVENT_KEY_DOWN && !ev->key.repeat && ev->key.scancode == SDL_SCANCODE_F3 && a->shell.editing < 0 &&
        a->shell.bind_action < 0 && !imgui_ui_wants_text()) {   // (before the shell, which takes every key while it is open; not wants_keyboard: any held or
                                                              // focused widget sets that, and the toggle must still open and close the windows then)
        a->insp.show = !a->insp.show;
        return SDL_APP_CONTINUE;
    }
    if (a->imgui && a->insp.show) {   // the debug windows over the shell take their own mouse and keys
        const bool mouse_ev = ev->type == SDL_EVENT_MOUSE_MOTION || ev->type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                              ev->type == SDL_EVENT_MOUSE_BUTTON_UP || ev->type == SDL_EVENT_MOUSE_WHEEL;
        const bool key_ev = ev->type == SDL_EVENT_KEY_DOWN || ev->type == SDL_EVENT_KEY_UP || ev->type == SDL_EVENT_TEXT_INPUT;
        if ((mouse_ev && imgui_ui_wants_mouse()) || (key_ev && imgui_ui_wants_keyboard())) return SDL_APP_CONTINUE;
    }
    if (pause_menu_mouse(a, ev, ww, wh, vis)) return SDL_APP_CONTINUE;
    if (!a->shell.open && a->rhg.open && rhgm_mouse(&a->rhg, ev, ww, wh, vis)) return SDL_APP_CONTINUE;   // (the Rhythm Game's song select: wheel, drag, click)
    if (shell_event(&a->shell, ev, ww, wh, vis)) return SDL_APP_CONTINUE;
    if (ev->type == SDL_EVENT_KEY_UP && ev->key.scancode == SDL_SCANCODE_F2) a->rewinding = false;
    if (ev->type == SDL_EVENT_KEY_DOWN && !ev->key.repeat && !imgui_ui_wants_keyboard() && a->bot_lanes && a->local &&
        ((ev->key.mod & SDL_KMOD_SHIFT && ev->key.scancode >= SDL_SCANCODE_F2 && ev->key.scancode <= SDL_SCANCODE_F4) ||
         ev->key.scancode == SDL_SCANCODE_F10)) {
        // the CPUs (--bots): Shift+F2..F4 that player's, F10 all (docs/PLAYTEST.md; the router's combo does the same)
        u8 lanes = ev->key.scancode == SDL_SCANCODE_F10 ? (u8)PL_BOT_ALL : (u8)(1u << (ev->key.scancode - SDL_SCANCODE_F1));
        bots_command(a, lanes, PL_BOT_TOGGLE, "keyboard");
        return SDL_APP_CONTINUE;
    }
    if (ev->type == SDL_EVENT_KEY_DOWN && ev->key.scancode == SDL_SCANCODE_F12 && !imgui_ui_wants_keyboard() && (a->local || a->np)) {
        // the speed of both sides (docs/PLAYTEST.md): F12 pause / resume, Shift+F12 one tick (repeats while held), Ctrl+F12 slower,
        // Ctrl+Shift+F12 faster, Alt+F12 back to 1x; the router tells both sides, and without one this side alone changes
        bool shift = (ev->key.mod & SDL_KMOD_SHIFT) != 0, ctrl = (ev->key.mod & SDL_KMOD_CTRL) != 0, alt = (ev->key.mod & SDL_KMOD_ALT) != 0;
        if (shift && !ctrl && !alt) prclient_speed_cmd(PL_CMD_STEP);
        else if (!ev->key.repeat) prclient_speed_cmd(alt ? PL_CMD_NORMAL : ctrl ? (shift ? PL_CMD_FASTER : PL_CMD_SLOWER) : PL_CMD_PAUSE);
        return SDL_APP_CONTINUE;
    }
    if (ev->type == SDL_EVENT_KEY_DOWN && !ev->key.repeat && !imgui_ui_wants_keyboard() && ev->key.scancode == SDL_SCANCODE_F9 &&
        (ev->key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL))) {
        // the playtest's sound (docs/PLAYTEST.md "Sound"): Shift+F9 our app's, Ctrl+F9 the emulator's (through the router)
        prclient_sound_cmd(ev->key.mod & SDL_KMOD_CTRL ? PL_SIDE_EMU : PL_SIDE_ENGINE);
        return SDL_APP_CONTINUE;
    }
    if (ev->type == SDL_EVENT_KEY_DOWN && !ev->key.repeat && !imgui_ui_wants_keyboard() && ev->key.scancode == SDL_SCANCODE_F8 &&
        (ev->key.mod & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL)) && a->local) {
        // the rotating opponents (docs/PLAYTEST.md "Rotating the opponents"): Shift+F8 the next three, Ctrl+F8 the previous three
        // (through the router when it is there: the emulator side follows)
        prclient_rotate((ev->key.mod & SDL_KMOD_CTRL) != 0);
        return SDL_APP_CONTINUE;
    }
    if (ev->type == SDL_EVENT_KEY_DOWN && !ev->key.repeat && !imgui_ui_wants_keyboard()) {
        switch (ev->key.scancode) {
        case SDL_SCANCODE_F2: a->rewinding = a->local != NULL; break; // netplay has no rewind: it would desync
        case SDL_SCANCODE_F4: a->settings.debug_shapes = !a->settings.debug_shapes; settings_save(&a->settings); break;
        case SDL_SCANCODE_F7: a->settings.game_camera = !a->settings.game_camera; settings_save(&a->settings); break;
        case SDL_SCANCODE_F5: if (!a->np) a->insp.paused = !a->insp.paused; break;
        case SDL_SCANCODE_F6: if (!a->np) { a->insp.paused = true; a->insp.step++; } break;
        case SDL_SCANCODE_F11: a->settings.fullscreen = !a->settings.fullscreen; settings_save(&a->settings); break;
        case SDL_SCANCODE_F8: if (a->local || a->np) prclient_place(); break;   // every fighter to its mark (docs/PLAYTEST.md): the router tells both sides
        case SDL_SCANCODE_F9: prclient_mark(); break;   // a playtest marker (docs/PLAYTEST.md): the router numbers it
        default: break;
        }
    }
    return SDL_APP_CONTINUE;
}

// $SM_DRAWLOG: the frame's world for the draw comparison tools (drawlog.h `W`): ticks since GO and every fighter's place, facing and state.
static void drawlog_world(const World *w)
{
    char ln[512];
    int n = SDL_snprintf(ln, sizeof ln, "W t=%llu go=%lld", (unsigned long long)drawlog_tick(), w->go_tick ? (long long)w->tick - (long long)w->go_tick : -1LL);
    for (s32 i = 0; i < SM_MAX_ENTITIES && n > 0 && n < (int)sizeof ln - 96; i++) {
        const Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_FIGHTER) continue;
        n += SDL_snprintf(ln + n, sizeof ln - (size_t)n, " f%d=%.4f,%.4f,%.4f,%d,%d", (int)e->fighter.port, (double)e->posture.pos.x, (double)e->posture.pos.y, (double)e->posture.pos.z,
                          (int)e->posture.facing, (int)e->sm.id);
    }
    drawlog_line(ln);
}

static bool drawlog_live_on(void)
{
    static int v = -1;
    if (v < 0) v = SDL_getenv("SM_DRAWLOG_EVERY") && drawlog_enabled();
    return v != 0;
}

// $SM_DRAWLOG with $SM_DRAWLOG_EVERY=N in a live run (--quick with --quit-at; no --screenshot): the frame of every N-th tick since GO
// from $SM_DRAWLOG_FROM to $SM_DRAWLOG_TO is logged, once (tools/gfxref/fxdrawdiff.py: a move's effect draws tick by tick). Presentation only.
static bool drawlog_live(App *a)
{
    static s64 every = -1, from, to, last = -1;
    if (every < 0) {
        const char *e = SDL_getenv("SM_DRAWLOG_EVERY"), *f = SDL_getenv("SM_DRAWLOG_FROM"), *t = SDL_getenv("SM_DRAWLOG_TO");
        every = e && drawlog_enabled() ? SDL_atoi(e) : 0, from = f ? SDL_atoi(f) : 0, to = t ? SDL_atoi(t) : 0x7FFFFFFF;
    }
    if (every <= 0 || !a->local || a->shot_path) return false;
    const World *w = &a->local->sim.world;
    if (!w->go_tick || w->tick < w->go_tick) return false;
    const s64 gt = (s64)(w->tick - w->go_tick);
    if (gt == last || gt < from || gt > to || gt % every) return false;
    last = gt;
    drawlog_arm((u64)gt);
    drawlog_world(w);
    return true;
}

// --mlg-at with --screenshot (app/mlgdirector.h): a picture of the match as drawn at each song second of the MLG cinematic ("<stem>_<sec>.png"),
// "k<N>" the Nth tick after the decision ("<stem>_k<N>.png": the KO's burst), "r<N>" the Nth results tick ("<stem>_r<N>.png"). Called after each tick of the offline run.
static void mlg_dev_shots(App *a)
{
    FSession *s = a->local;
    // $SM_MLG_COLD: play it as a player sees it: one frame a tick at about real time (what the shots prepare in their earlier frames is
    // prepared), and a picture takes the frame of its tick as it is, with no waiting
    if (s && getenv("SM_MLG_COLD") && s->st.closeup_kind == VTC_MLG && s->st.closeup && a->mlg_done < a->nmlg_at) render(a, 1.0F, NULL), SDL_Delay(16);
    while (s && a->mlg_done < a->nmlg_at) {
        const f32 v = a->mlg_at[a->mlg_done];
        char name[48], path[600], stem[560];
        if (v < -2500.0F) {   // "j<N>": N ticks after the winner scene's jump (N may be negative), once the scene is planned
            if (s->st.phase != SESSION_RESULTS) break;
            for (int i = 0; i < 900 && mlgvictor_applies(&s->st) && !mlgvictor_ready(s); i++) render(a, 1.0F, NULL), mesh_programs_pump(1000.0);
            const s32 jt = mlgvictor_jump_tick(s), off = (s32)(-3000.0F - v) - 1000;
            if (jt < 0 || (s32)s->st.timer < jt + off) break;
            snprintf(name, sizeof name, "j%d", (int)off);
        } else if (v < -500.0F) {   // "r<N>": the Nth results tick (the winner's scene, app/mlg_victor.h)
            const u32 n = (u32)(-1001.0F - v + 0.5F);
            if (s->st.phase != SESSION_RESULTS || s->st.timer < n) break;
            snprintf(name, sizeof name, "r%u", n);
        } else if (v < 0.0F) {
            const u32 n = (u32)(-1.0F - v + 0.5F);
            if (s->st.phase != SESSION_MATCH && s->st.phase != SESSION_RESULTS) break;
            if (!(s->st.phase == SESSION_RESULTS ? 1 : s->st.timer) || (s->st.phase == SESSION_MATCH && s->st.timer < n)) break;
            snprintf(name, sizeof name, "k%u", n);
        } else if (v >= 200000.0F) {   // t<N>: the session's own tick N (a video's frames: every picture at a tick of the match)
            const u64 tn = (u64)(v - 200000.0F + 0.5F);
            if (s->st.tick < tn) break;
            snprintf(name, sizeof name, "t%05u", (unsigned)tn);
        } else if (v >= 100000.0F) {   // c<N>: the close-up's own tick
            if (s->st.closeup_kind != VTC_MLG || !s->st.closeup || s->st.closeup - 1u < (u32)(v - 100000.0F + 0.5F)) break;
            snprintf(name, sizeof name, "c%u", (unsigned)(v - 100000.0F + 0.5F));
        } else {
            if (s->st.closeup_kind != VTC_MLG || !s->st.closeup || s->st.closeup - 1u < (u32)((v - MLG_SONG_AT) * 60.0F + 0.5F)) break;
            snprintf(name, sizeof name, "%g", (double)v);
        }
        snprintf(stem, sizeof stem, "%s", a->shot_path);
        char *dot = strrchr(stem, '.');
        if (dot) *dot = 0;
        snprintf(path, sizeof path, "%s_%s.png", stem, name);
        const bool cold = getenv("SM_MLG_COLD") != NULL;   // dev: the very first frame the shot draws (no waiting for programs, suits or the winner scene)
        if (!cold) {
        for (int i = 0; i < 600 && mesh_programs_pending(); i++) render(a, 1.0F, NULL), mesh_programs_pump(1000.0);
        for (int i = 0; i < 900 && mlgvictor_applies(&s->st) && !mlgvictor_ready(s); i++) render(a, 1.0F, NULL), mesh_programs_pump(1000.0);   // (the winner scene's plan)
        for (int i = 0; i < 900 && weebv_applies(&s->st, room_theme_def(a, s)) && !weebv_ready(s); i++) render(a, 1.0F, NULL), mesh_programs_pump(1000.0);   // (the dance's)
        render(a, 1.0F, NULL);   // (asks for the shot's suits and sunglasses)
        for (int i = 0; i < 500 && (suitdraw_pump(), suitdraw_pending()); i++) SDL_Delay(10);   // (built in the background: the capture's steps outrun them)
        for (int i = 0; i < 8; i++) render(a, 1.0F, NULL), SDL_Delay(40);
        for (int i = 0; i < 600 && mesh_programs_pending(); i++) render(a, 1.0F, NULL), mesh_programs_pump(1000.0);   // (the glasses' and suits' programs are asked for by those draws)   // (a program the shot draws first compiles asynchronously: a missed pipeline draws nothing that frame)
        }
        render(a, 1.0F, path);
        SDL_Log("mlg: %s at session tick %llu (close-up %u, timer %u)", path, (unsigned long long)s->st.tick, (unsigned)s->st.closeup, (unsigned)s->st.timer);
        a->mlg_done++;
    }
}

// Netplay captures and the scripted exit: by this machine's session tick.
static bool net_captures(App *a)
{
    FSession *s = app_session(a);
    u64 t = s ? s->st.tick : 0;
    if (s && getenv("SM_SHOT_RESULTS")) t = s->st.phase == SESSION_RESULTS ? (u64)s->st.timer + 1u : 0u;   // dev: --shot-at / --quit-at count ticks into the victory screen (0 before it)
    if (s && getenv("SM_SHOT_END"))   // dev: --shot-at / --quit-at count the GAME! timer (1 on the tick after the decision), then on through the results (FSESSION_GAME_TICKS + 1 + the results' tick)
        t = s->st.phase == SESSION_MATCH ? s->st.timer : s->st.phase == SESSION_RESULTS ? (u64)FSESSION_GAME_TICKS + 1u + s->st.timer : 0u;
    if (s && a->local && getenv("SM_SHOT_WORLD")) { const World *sw = &a->local->sim.world; t = sw->go_tick && sw->tick >= sw->go_tick ? sw->tick - sw->go_tick : 0; }   // dev: --shot-at / --quit-at count World ticks from GO (the match starts a varying number of session ticks in)
    if (s && a->local && getenv("SM_SHOT_WORLD_TICK")) t = s->st.phase == SESSION_MATCH ? a->local->sim.world.tick : 0u;   // dev: count the match's World ticks from its first (the countdown and the entrances; 0 before the match: shoot from 1)
    // dev: $SM_SHOT_GAP makes --shot-at / --quit-at count a gap's milliseconds (netplay_gap: the pause screen's waited time, then 10000 + the
    // countdown's elapsed time; the highest so far, so --quit-at ends after it)
    if (a->np && getenv("SM_SHOT_GAP")) {
        static u64 s_gap_t;
        NetplayGap g;
        if (netplay_gap(a->np, &g)) {
            const u64 gt = g.waiting ? g.waited_ms : 10000u + (NETPLAY_RESUME_MS - (g.resume_ms < NETPLAY_RESUME_MS ? g.resume_ms : NETPLAY_RESUME_MS));
            if (gt > s_gap_t) s_gap_t = gt;
        }
        t = s_gap_t;
    }
    // dev: $SM_TT_SHOT_PLAY makes --shot-at / --quit-at count the timing test's playback ticks (0 outside one; 10000 once its result panel is up)
    if (s && a->tt && getenv("SM_TT_SHOT_PLAY")) t = timingtest_play_active(a->tt) ? timingtest_play_pos(a->tt) : timingtest_judge(a->tt) ? 10000u : 0u;
    while (a->shots_done < a->nshot_at && s && t >= a->shot_at[a->shots_done]) {
        char p[512];
        snprintf(p, sizeof p, "%s_%llu.png", a->shot_prefix ? a->shot_prefix : "shot", (unsigned long long)a->shot_at[a->shots_done]);
        a->captured = false;
        if (getenv("SM_ULTFX_DBG") && a->local) fprintf(stderr, "uvshot %s world tick %llu\n", p, (unsigned long long)a->local->sim.world.tick);
        render(a, 1.0F, p);
        if (!a->captured) break;   // no frame to draw into this time (the window hidden): again next frame
        a->shots_done++;
    }
    // dev: $SM_PARTNER_KO_SHOT=D1,D2,...: a shot D World ticks after each of the partners' first KO reactions (partner.h), <shot_prefix>_ko<D>.png
    static const char *s_koshot = (const char *)-1;
    if (s_koshot == (const char *)-1) s_koshot = getenv("SM_PARTNER_KO_SHOT");
    static u32 s_koshot_done;
    u64 kt;
    if (s_koshot && s && a->local && partner_ko_count(&kt) > 0 && s_koshot_done < 8) {
        const u64 wt = a->local->sim.world.tick;
        u32 k = 0;
        for (const char *q = s_koshot; *q && k < 8; k++) {
            const u64 d = (u64)atoll(q);
            if (k == s_koshot_done && wt >= kt + d) {
                char p[512];
                snprintf(p, sizeof p, "%s_ko%llu.png", a->shot_prefix ? a->shot_prefix : "shot", (unsigned long long)d);
                a->captured = false;
                render(a, 1.0F, p);
                if (a->captured) s_koshot_done++;
                break;
            }
            const char *c = strchr(q, ',');
            if (!c) break;
            q = c + 1;
        }
        u32 nd = 1;
        for (const char *q = s_koshot; *q; q++) nd += *q == ',';
        if (s_koshot_done >= nd && a->shots_done >= a->nshot_at) return true;   // (every shot taken: done)
    }
    return a->quit_at && s && t >= a->quit_at;
}

// "200-235,250" -> is tick t in it
static bool feed_tick_wanted(const char *spec, s64 t)
{
    for (const char *q = spec; q && *q;) {
        char *end;
        long a0 = strtol(q, &end, 10), b0 = a0;
        if (end == q) break;
        if (*end == '-') {
            const char *r = end + 1;
            b0 = strtol(r, &end, 10);
        }
        if (t >= a0 && t <= b0) return true;
        q = *end == ',' ? end + 1 : end + strlen(end);
    }
    return false;
}

// $SM_MATCH_CAMERA_FILE lines "TICK ex,ey,ez,ax,ay,az,fovy": the camera of the last line at or before tick t (into s_feed.cam)
static void feed_camera(const char *path, s64 t)
{
    static char *text;
    static bool tried;
    if (!tried) {
        tried = true;
        size_t n = 0;
        text = path ? SDL_LoadFile(path, &n) : NULL;
        if (path && !text) SDL_Log("world feed: cannot read the camera file %s", path);
    }
    s_feed.cam[0] = 0;
    for (const char *l = text; l && *l;) {
        char *end;
        long lt = strtol(l, &end, 10);
        const char *nl = strchr(l, '\n');
        if (end != l && lt <= t) {
            while (*end == ' ' || *end == '\t') end++;
            size_t len = nl ? (size_t)(nl - end) : strlen(end);
            if (len >= sizeof s_feed.cam) len = sizeof s_feed.cam - 1;
            memcpy(s_feed.cam, end, len);
            s_feed.cam[len] = 0;
        }
        l = nl ? nl + 1 : l + strlen(l);
    }
}

// A feed's shot waits for what it draws: the model pass's programs (built within a budget a frame) and the asynchronous
// models the frame asks for (the fighters', their articles' and the stage's: imported on the importer's threads). Without the wait the shots of
// a feed's first ticks (a match start's entrances) showed the stage half loaded and no fighter (S4-ENTRY3).
static void feed_warm(App *a, bool warm)
{
    for (int i = 0; !warm && (i < 3 || (mesh_programs_pending() && i < 600)); i++) render(a, 1.0F, NULL), mesh_programs_pump(1000.0);
    for (int i = 0; i < 1000; i++) {   // (at most about 10 s)
        render(a, 1.0F, NULL);
        models_pump(a->models, 50.0);
        mesh_programs_pump(1000.0);
        const ModelsStats ms = models_stats(a->models);
        if (i >= (warm ? 1 : 3) && !ms.pending && !ms.uploading && !mesh_programs_pending()) break;
        SDL_Delay(10);
    }
}

// $SM_WORLD_FEED=FILE (with --screenshot and a --quick match of the scenario's fighters and stage): the match is begun as usual, then
// every tick its World is replaced by the next record of a game simulator's `--world-feed` (sm_worldfeed.h: the very states its trace
// records, tick for tick, from the trace's own start) while the effects' clock steps once per record; the frame of every tick in
// $SM_WORLD_FEED_SHOTS ("776-782,358") goes to $SM_WORLD_FEED_PREFIX_<tick>.png, and the last record's to the --screenshot path.
// $SM_MATCH_CAMERA_FILE gives the camera per feed tick (tools/sidebyside.py, docs/porting/sidebyside.md). Capture tooling only: the
// app's own sim is not stepped while it feeds, and nothing here runs without the variable.
static SDL_AppResult world_feed_run(App *a)
{
    const char *path = SDL_getenv("SM_WORLD_FEED"), *spec = SDL_getenv("SM_WORLD_FEED_SHOTS");
    const char *prefix = SDL_getenv("SM_WORLD_FEED_PREFIX"), *camf = SDL_getenv("SM_MATCH_CAMERA_FILE");
    FSession *s = a->local;
    for (int i = 0; i < 4000 && s->st.phase != SESSION_MATCH; i++) {   // (the match's loading and its first step)
        place_scripted(a);
        local_tick(a);
    }
    if (s->st.phase != SESSION_MATCH) {
        SDL_Log("world feed: the match never began");
        return SDL_APP_FAILURE;
    }
    app_effects_tick(a->effects, s, s->st.tick);   // (the effects' presenter attached before the first record)
    // (the app's own first step runs with the presenters' event hooks off: its tick-0 events are the feed's first record's too, and presented
    // twice they drew every entrance effect twice, twice as bright and dense: Marth's and Ike's pillars, Zelda's light, Bowser's flames)
    void (*hook[FSESSION_PRESENTERS])(void *, const SimEvent *);
    for (s32 i = 0; i < FSESSION_PRESENTERS; i++) hook[i] = s->present[i].event, s->present[i].event = NULL;
    local_tick(a);
    for (s32 i = 0; i < FSESSION_PRESENTERS; i++) s->present[i].event = hook[i];
    a->load_was = false;   // (no loading-to-match reveal: it runs on the wall clock, and the feed's first shots come within it)
    a->reveal_s = -1.0F;
    FILE *f = fopen(path, "rb");
    if (!f) {
        SDL_Log("world feed: cannot open %s", path);
        return SDL_APP_FAILURE;
    }
    Sim *was = malloc(sizeof *was);
    SimEvent *ev = NULL;
    u32 nev = 0, evcap = 0;
    bool warm = false, any = false;
    s64 t = -1;
    u32 shots = 0;
    for (;;) {
        *was = s->sim;
        s64 nt;
        const char *why;
        if (!worldfeed_read(f, &s->sim, &nt, &ev, &nev, &evcap, &why)) {
            if (!any || strcmp(why, "end of the feed")) SDL_Log("world feed: %s", why);
            s->sim = *was;
            break;
        }
        a->prev = *was;
        any = true;
        t = nt;
        // the tick's cosmetic events to the presenters, bracketed by the step as fsession_step brackets them
        for (s32 i = 0; i < FSESSION_PRESENTERS; i++)
            if (s->present[i].step_begin) s->present[i].step_begin(s->present[i].user, s->st.tick);
        for (u32 k = 0; k < nev; k++)
            for (s32 i = 0; i < FSESSION_PRESENTERS; i++)
                if (s->present[i].event) s->present[i].event(s->present[i].user, &ev[k]);
        for (s32 i = 0; i < FSESSION_PRESENTERS; i++)
            if (s->present[i].step_end) s->present[i].step_end(s->present[i].user, s->st.tick);
        s->st.tick++;
        game_camera_tick(a, s);   // (our match camera over every record: tools/sidebyside.py --own-camera)
        app_effects_tick(a->effects, s, s->st.tick);   // the effects' clock, record by record
        asset_cache_tick(&a->cache);
        if (spec && feed_tick_wanted(spec, t)) {
            s_feed.tick = t;
            feed_camera(camf, t);
            feed_warm(a, warm);   // (every shot: a model first asked for on this tick, an entrance's article, is waited for too)
            warm = true;
            char shot[600];
            SDL_snprintf(shot, sizeof shot, "%s_%lld.png", prefix ? prefix : "feed", (long long)t);
            drawlog_arm((u64)t);   // ($SM_DRAWLOG: the shot's draws, tagged by tick: tools/gfxref/fxdrawdiff.py's "ours")
            render(a, 1.0F, shot);
            drawlog_disarm();
            shots++;
        } else if (spec && !SDL_getenv("SM_WORLD_FEED_NOHIST")) {
            // a tick within 64 before a shot is drawn too (not saved): an effect whose particles stay where they were made (Ultimate's flyroll smoke, claim
            // ult.vfx.particle-follow) reads the frames it was drawn on, so with the shot ticks alone its trail stood on the fighter (PB-U-LAUNCHFX)
            bool soon = false;
            for (s64 k = 1; k <= 64 && !soon; k++) soon = feed_tick_wanted(spec, t + k);
            if (soon) {
                s_feed.tick = t;
                feed_camera(camf, t);
                if (!warm) feed_warm(a, false), warm = true;
                render(a, 1.0F, NULL);
            }
        }
    }
    free(was);
    free(ev);
    fclose(f);
    if (any && a->shot_path) {
        s_feed.tick = t;
        feed_camera(camf, t);
        for (int i = 0; i < 3 || (mesh_programs_pending() && i < 600); i++) render(a, 1.0F, NULL), mesh_programs_pump(1000.0);
        render(a, 1.0F, a->shot_path);
    }
    SDL_Log("world feed: %u shots, last tick %lld", shots, (long long)t);
    return any ? SDL_APP_SUCCESS : SDL_APP_FAILURE;
}

// F3's "loaded games" changed: the room's content is built again for them, now if a local room is on its select screen (it
// restarts there), else at the next PLAY LOCAL (themes_first). A debug view: a netplay room keeps its agreed content.
static void debug_games_frame(App *a)
{
    if (a->shell.debug_games == a->debug_games_on || a->np || a->shot_path) return;
    if (!a->debug_games_on || !a->local) {   // (the first frame: what the room was built with)
        a->debug_games_on = a->shell.debug_games;
        return;
    }
    if (a->local->st.phase != SESSION_CSS) return;   // (applied once the room is back on its select screen)
    session_stop(a, NULL);
    shell_act(a, SHELL_ACT_PLAY_LOCAL);
}

static SDL_AppResult app_iterate(App *a);

// One frame. A pump of SDL's events inside a frame (a live resize on macOS runs the app's iterate from inside it) must not start a second
// frame within the first: that one returns at once.
SDL_AppResult SDL_AppIterate(void *appstate)
{
    static bool inside;
    if (inside) return SDL_APP_CONTINUE;
    inside = true;
    const SDL_AppResult r = app_iterate(appstate);
    inside = false;
    return r;
}

static SDL_AppResult app_iterate(App *a)
{
    if (gpu_lost_check(a)) return SDL_APP_FAILURE;
    {   // (dev, $SM_FRAME_HZ: frames at that rate, as a display's would come, for a headless run whose hidden window never waits)
        static u64 next;
        static f64 hz = -1.0;
        if (hz < 0.0) hz = SDL_getenv("SM_FRAME_HZ") ? atof(SDL_getenv("SM_FRAME_HZ")) : 0.0;
        if (hz > 0.0) {
            const u64 now = SDL_GetTicksNS(), per = (u64)(1e9 / hz);
            if (next > now) SDL_DelayPrecise(next - now);
            next = (next > now ? next : now) + per;
        }
    }
    debug_games_frame(a);
    if (posestudio_is_open()) {   // the layout lab's controllers (studio_pads), before the frame
        u8 games[LOCAL_PLAYERS];
        memset(games, 0, sizeof games);
        input_poll(&a->settings, games, a->studio_pads);
    }
    if (rhstudio_is_open()) rh_studio_pad_poll(a);   // (the record mode's pad, before the frame)
    if (!a->frames_iterated++) loadtrace_mark("first frame");   // (its start: the init before it, the frame's own work after)
    cursor_idle(a);
    if (a->shot_path && a->local && SDL_getenv("SM_WORLD_FEED")) return world_feed_run(a);
    if (a->shot_path && a->local) {
        // (the timing test renders AU_RATE / 60 / speed frames a tick: the offline clock is the sim's, so a slowed game takes proportionally more audio)
        const u32 wav_per_tick = a->tt ? (u32)(((f32)AU_RATE / 60.0F) / (a->ttc.speed < 0.1F ? 0.1F : a->ttc.speed > 1.0F ? 1.0F : a->ttc.speed)) + 2u : AU_RATE / 60;
        if (a->audio_wav && !a->wav) a->wav_cap = (u32)(a->shot_ticks + 1) * wav_per_tick, a->wav = calloc((size_t)a->wav_cap * 2, sizeof(f32));
        // $SM_TT_SHOT_PLAYBACK=N (development): the timing test's offline run stops N ticks into a playback, to see its overlay
        const char *tt_pb = a->tt ? SDL_getenv("SM_TT_SHOT_PLAYBACK") : NULL;
        const u32 tt_pb_n = tt_pb ? (u32)atoi(tt_pb) : 0;
        // $SM_DRAWLOG with $SM_DRAWLOG_EVERY=N: a frame drawn and logged every N ticks on the way (from $SM_DRAWLOG_FROM to
        // $SM_DRAWLOG_TO), for the call-level comparison with an emulator's draw log over time (tools/gfxref/fddiff.py);
        // Presentation only.
        const char *dle = SDL_getenv("SM_DRAWLOG_EVERY"), *dlf = SDL_getenv("SM_DRAWLOG_FROM"), *dlt = SDL_getenv("SM_DRAWLOG_TO");
        const s64 dl_every = dle && drawlog_enabled() ? SDL_atoi(dle) : 0, dl_from = dlf ? SDL_atoi(dlf) : 0, dl_to = dlt ? SDL_atoi(dlt) : (s64)a->shot_ticks;
        if (a->rfp) {   // the rhythm studio's fight preview offline ($SM_RHS_LV with $SM_RHS_FIGHT): the match loads and its conductor starts, the
            // studio arms it on its first frames after that, then it is stepped to the studio's clock (rfp_pump); --ticks doesn't apply
            for (u64 t0 = SDL_GetTicksNS(); a->rfp && (rhstudio_busy() || !a->rfp_armed) && SDL_GetTicksNS() - t0 < 120000000000ull;) {
                if (!rfp_held(a)) local_tick(a);
                render(a, 1.0F, NULL);
            }
            rfp_pump(a);
        }
        while (!a->rfp && ((s64)a->local->st.tick < a->shot_ticks || (a->mlg_done < a->nmlg_at && a->local->st.tick < 30000u)) &&
               !(tt_pb && timingtest_play_pos(a->tt) > tt_pb_n)) {
            place_scripted(a);
            rotate_scripted(a);
            notes_scripted(a);   // (the pause hooks' presses: --pause-quit-at, --pause-resume-at)
            trailer_between(a->local);
            local_tick(a);
            mlgdir_observe(a->local, &a->prev);
            if (a->nmlg_at) mlg_dev_shots(a);
            app_effects_tick(a->effects, a->local, a->local->st.tick - mlgdir_fx_shift(a->local));   // the effects' clock, tick by tick
            const s64 dtk = (s64)a->local->st.tick;
            if (dl_every > 0 && dtk >= dl_from && dtk <= dl_to && dtk < (s64)a->shot_ticks && dtk % dl_every == 0) {
                if (dtk == dl_from)
                    for (int i = 0; i < 600 && mesh_programs_pending(); i++) render(a, 1.0F, NULL), mesh_programs_pump(1000.0);
                drawlog_arm((u64)dtk);
                render(a, 1.0F, NULL);
                drawlog_disarm();
            }
            // (--frames-from/to count the match's ticks; with $SM_SHOT_RESULTS the victory screen's instead, as --shot-at's, from 1)
            // ($SM_FRAMES_STEPS: the offline loop's steps from 1 instead, a step that waits counted too: the Rhythm Game's 3-2-1 after a pause)
            static s64 s_steps;
            s_steps++;
            const s64 mtk = getenv("SM_FRAMES_STEPS") ? s_steps
                            : getenv("SM_SHOT_RESULTS") ? (a->local->st.phase == SESSION_RESULTS ? (s64)a->local->st.timer + 1 : -1)
                                                      : a->local->st.phase == SESSION_MATCH ? (s64)a->local->sim.world.tick : -1;
            if (a->frames_out && mtk >= 0 && mtk >= a->frames_from && (a->frames_to <= 0 || mtk <= a->frames_to)) {   // --frames-out: this tick's frame
                static bool warmed;
                if (!warmed)   // (the programs the first frames need: built before the first is kept)
                    for (int i = 0; i < 600 && (i < 3 || mesh_programs_pending()); i++) render(a, 1.0F, NULL), mesh_programs_pump(1000.0);
                warmed = true;
                const size_t fl = strlen(a->frames_out);
                const bool video = fl > 4 && (!strcmp(a->frames_out + fl - 4, ".mp4") || !strcmp(a->frames_out + fl - 4, ".mov"));
                char fp[600];
                // $SM_FRAMES_SLOW="FROM:TO:K" (a trailer's slow motion): the ticks FROM..TO each kept as K frames, between the last two ticks
                // (the display's interpolation: positions and poses blend, the effects keep the tick's); a PNG run names them TICK_J
                s32 slow = 1;
                long long sf = 0, st = -1;
                int sk = 1;
                if (SDL_getenv("SM_FRAMES_SLOW") && sscanf(SDL_getenv("SM_FRAMES_SLOW"), "%lld:%lld:%d", &sf, &st, &sk) == 3 && mtk >= sf && mtk <= st && sk > 1 && sk <= 16)
                    slow = sk;
                for (s32 j = 1; j <= slow; j++) {
                    if (!video) {
                        if (slow > 1) snprintf(fp, sizeof fp, "%s_%06lld_%02d.png", a->frames_out, (long long)mtk, (int)j);
                        else snprintf(fp, sizeof fp, "%s_%06lld.png", a->frames_out, (long long)mtk);
                    }
                    a->frames_seq = true;
                    render(a, (f32)j / (f32)slow, video ? "|" : fp);
                    a->frames_seq = false;
                }
            }
            if (a->wav) {   // the sound of that tick, offline (--audio-wav)
                themeplay_set_local(app_audio_theme(a->audio), 0x0F);
                uiplayer_set_local(app_audio_ui(a->audio), 0x0F);
                tv_sync(a, a->local);
                game_pitch_sync(a, a->local);
                app_audio_frame(a->audio, a->local, a->local->st.tick, audio_settings(a), &a->view);
                const u32 nf = a->tt ? (u32)lroundf(((f32)AU_RATE / 60.0F) / timingtest_speed(a->tt)) : AU_RATE / 60;
                if (a->wav_frames + nf > a->wav_cap) {   // (a restart steps ticks again: the buffer grows)
                    u32 cap = a->wav_cap * 2 + nf;
                    f32 *grown = realloc(a->wav, (size_t)cap * 2 * sizeof(f32));
                    if (!grown) break;
                    a->wav = grown, a->wav_cap = cap;
                }
                app_audio_render(a->audio, a->wav + 2 * a->wav_frames, nf);
                a->wav_frames += nf;
            }
        }
        if (a->wav && au_wav_write_f32(a->audio_wav, a->wav, a->wav_frames, 2, AU_RATE))
            SDL_Log("audio: %s (%u frames)", a->audio_wav, a->wav_frames);
        if (a->frames_pipe) {
            const int rc = pclose(a->frames_pipe);
            a->frames_pipe = NULL;
            SDL_Log("--frames-out: %s %s", a->frames_out, rc == 0 ? "written" : "FAILED (ffmpeg's exit)");
        }
        if (a->shell_open_arg) shell_open(&a->shell, SHELL_HOME);   // --shell-open: the shell over the match
        // A few frames first: ImGui sizes windows and tables from the previous frame.
        // (and the model pass's programs are built within a budget a frame: until they all are)
        // (--wait-portraits: the select screen's derived portraits too, built or read back over frames)
        for (int i = 0; i < (a->bench_frames > 0 ? 30 : 3) || (mesh_programs_pending() && i < 600) ||
                        (a->wait_portraits && i < 6000 && (i < 30 || models_portraits_pending(a->models) > 0 || bakedart_pending() > 0 || models_css_sequence_pending(a->models) || suitdraw_pending())) ||
                        (a->look_match && i < 6000 && lookstudio_busy()) || (a->bumper_studio && i < 6000 && bumperstudio_busy());
             i++) {
            render(a, 1.0F, NULL);
            mesh_programs_pump(1000.0);
            if (a->wait_portraits) models_seq_props_pump(a->models);   // (the live panel's props: their place measured between frames)
        }
        if (a->bench_frames > 0) { // CPU+GPU time per frame, vsync off (swap included)
            u32 np, nf;
            f64 cms;
            mesh_programs_stats(&np, &nf, &cms);
            SDL_Log("bench: %u specialised programs (%u failed), %.1f ms compiling", np, nf, cms);
            gpuprof_report("warmup");
            u64 t0 = SDL_GetTicksNS();
            for (s32 i = 0; i < a->bench_frames; i++) render(a, 1.0F, NULL);
            f64 ms = (f64)(SDL_GetTicksNS() - t0) * 1e-6 / (f64)a->bench_frames;
            ModelsStats ms_ = models_stats(a->models);
            SDL_Log("bench: %.3f ms/frame over %d frames; models: %u fighters, %u stages, %u images, %.1f MB GPU, "
                    "%.1f ms import total, %u model draws/frame",
                    ms, (int)a->bench_frames, ms_.fighters, ms_.stages, ms_.images, (double)ms_.gpu_bytes / 1048576.0,
                    (double)ms_.total_load_ms, ms_.draws);
            gpuprof_report("bench");
        }
        if (a->nspeed_at) {   // --speed-at with --screenshot: the commands at 0 ms applied, for a picture of the speed badge
            speed_scripted(a, SDL_GetTicksNS());
            speed_update(a, SDL_GetTicksNS());
            pt_hud_speed(&a->pthud, a->pt_step, a->pt_paused, a->pt_pending ? 1 : 0, SDL_GetTicksNS());
        }
        if (getenv("SM_SHOT_SEQ") && a->local) {   // dev: after the warm-up, one frame a tick at the render clock, a picture at the ticks listed
            // ($SM_SHOT_SEQ="141,142": run with --ticks just before them; the transitions animate as live: this is how to look at a flash)
            cssview_set_instant(false);
            char dir[512];
            snprintf(dir, sizeof dir, "%s", a->shot_path);
            char *dot = strrchr(dir, '.');
            if (dot) *dot = 0;
            for (const char *p = getenv("SM_SHOT_SEQ"); p && *p;) {
                const u64 want = (u64)atoll(p);
                while (a->local->st.tick < want) {
                    place_scripted(a);
                    local_tick(a);
                    SDL_Delay(16);
                    render(a, 1.0F, NULL);
                }
                char fp[560];
                snprintf(fp, sizeof fp, "%s_%llu.png", dir, (unsigned long long)want);
                render(a, 1.0F, fp);
                const char *c = strchr(p, ',');
                p = c ? c + 1 : NULL;
            }
            return SDL_APP_SUCCESS;
        }
        sound_update(a, SDL_GetTicksNS());   // (the playtest sound tag on the picture: --muted)
        const s32 nav_bad = shell_nav_run(a);   // (--shell-open --shell-nav: the shell's pages over the session)
        drawlog_arm(a->local->st.tick);   // ($SM_DRAWLOG: the screenshot's own frame too)
        render(a, 1.0F, a->shot_path);
        drawlog_disarm();
        return nav_bad ? SDL_APP_FAILURE : SDL_APP_SUCCESS;
    }
    if (a->shot_path && !a->local && !a->np) { // --screenshot --shell-screen: the shell alone; --skin-studio: the studio
        // (the studio's loads, its grid's models and thumbnails arrive over frames: drawn until they're in)
        for (int i = 0; i < 400000 && skinstudio_busy(); i++) render(a, 1.0F, NULL);
        // (the portrait studio's renders and registrations: by time, a cold one takes a while)
        for (u64 t0 = SDL_GetTicksNS(); portraitstudio_busy() && SDL_GetTicksNS() - t0 < 300000000000ull;) render(a, 1.0F, NULL);
        // (the pose studio's model, its motions and bakes: by time too)
        for (u64 t0 = SDL_GetTicksNS(); posestudio_busy() && SDL_GetTicksNS() - t0 < 120000000000ull;) render(a, 1.0F, NULL);
        // (the look studio's portraits: composited over frames)
        for (u64 t0 = SDL_GetTicksNS(); lookstudio_busy() && SDL_GetTicksNS() - t0 < 120000000000ull;) render(a, 1.0F, NULL);
        for (u64 t0 = SDL_GetTicksNS(); silab_busy() && SDL_GetTicksNS() - t0 < 600000000000ull;) render(a, 1.0F, NULL);   // ($SM_SILAB_AUTO: its samples)
        // (the victory studio: its first frames)
        for (u64 t0 = SDL_GetTicksNS(); bumperstudio_busy() && SDL_GetTicksNS() - t0 < 900000000000ull;) {   // ($SM_VS_AUTO: a whole CPU match, then its ending)
            if (a->vs_ff) vs_fast_forward(a);
            vs_fast_match(a);
            if (a->local && a->look_match) local_tick(a);
            if (a->audio && a->audio_wav && a->local) {   // (--audio-wav: the studio's sound, a tick's worth a pass, offline)
                game_pitch_sync(a, a->local);
                app_audio_frame(a->audio, a->local, a->local->st.tick, audio_settings(a), &a->view);
                const u32 nf = AU_RATE / 60;
                if (a->wav_frames + nf > a->wav_cap) {
                    const u32 cap = a->wav_cap * 2 + nf * 600u;
                    f32 *grown = realloc(a->wav, (size_t)cap * 2 * sizeof(f32));
                    if (grown) a->wav = grown, a->wav_cap = cap;
                }
                if (a->wav_frames + nf <= a->wav_cap) app_audio_render(a->audio, a->wav + 2 * a->wav_frames, nf), a->wav_frames += nf;
            }
            render(a, 1.0F, NULL);
        }
        if (a->wav && a->bumper_studio && au_wav_write_f32(a->audio_wav, a->wav, a->wav_frames, 2, AU_RATE)) SDL_Log("audio: %s (%u frames)", a->audio_wav, a->wav_frames);
        for (u64 t0 = SDL_GetTicksNS(); artstudio_busy() && SDL_GetTicksNS() - t0 < 60000000000ull;) render(a, 1.0F, NULL);
        // (the rhythm studio's scene preview: its match loading and its scenes baking, stepped here as the live loop does; then a few frames)
        for (s32 k = 0; a->rh_studio && k < 3; k++) render(a, 1.0F, NULL);   // (its first frames open the screen asked for, and the preview with it)
        for (u64 t0 = SDL_GetTicksNS(); rhstudio_busy() && SDL_GetTicksNS() - t0 < 120000000000ull;) {
            if (a->local && a->look_match && !rfp_held(a)) local_tick(a);
            rfp_pump(a);   // (the fight preview: its match to the clock the studio set, unpaced)
            if (a->rh_studio && !a->local && a->audio && a->audio_wav) {   // (--audio-wav, no match: the studio's own sound a frame's worth a pass, offline;
                app_audio_frame(a->audio, NULL, 0, audio_settings(a), &a->view);   // $SM_RHS_SCRUB's grains)
                const u32 nf = AU_RATE / 60;
                if (a->wav_frames + nf > a->wav_cap) {
                    const u32 cap = a->wav_cap * 2 + nf * 600u;
                    f32 *grown = realloc(a->wav, (size_t)cap * 2 * sizeof(f32));
                    if (grown) a->wav = grown, a->wav_cap = cap;
                }
                if (a->wav_frames + nf <= a->wav_cap) app_audio_render(a->audio, a->wav + 2 * a->wav_frames, nf), a->wav_frames += nf;
            }
            render(a, 1.0F, NULL);
        }
        if (a->wav && a->rh_studio && !a->local && au_wav_write_f32(a->audio_wav, a->wav, a->wav_frames, 2, AU_RATE)) SDL_Log("audio: %s (%u frames)", a->audio_wav, a->wav_frames);
        for (s32 k = 0; a->rfp && k < 4; k++) rfp_pump(a), render(a, 1.0F, NULL);   // (the fight preview: its last frames at the clock)
        // (the report page's save: until it's saved or failed)
        for (u64 t0 = SDL_GetTicksNS(); reportsend_state(&a->report) == REPORT_ZIPPING &&
                                        SDL_GetTicksNS() - t0 < 120000000000ull;)
            render(a, 1.0F, NULL);
        if (a->trophy_shots) {   // --trophy-shots: one picture a trophy (the current game's, every --trophy-step'th), named game_id.png
            SDL_CreateDirectory(a->trophy_shots);
            const s32 step = a->trophy_step > 0 ? a->trophy_step : 1, n = trophyscreen_count();
            for (s32 i = 0; i < n; i += step) {
                trophyscreen_select(i);
                for (int k = 0; k < 4; k++) render(a, 1.0F, NULL);
                char id[48], path[1024];
                s32 g = 0;
                if (!trophyscreen_current(&g, NULL, id, sizeof id)) continue;
                snprintf(path, sizeof path, "%s/%s_%03d_%s.png", a->trophy_shots, kManifestGameKeys[g], (int)i, id);
                render(a, 1.0F, path);
            }
            return SDL_APP_SUCCESS;
        }
        for (int i = 0; i < 4; i++) render(a, 1.0F, NULL);
        const s32 nav_bad = shell_nav_run(a);
        render(a, 1.0F, a->shot_path);
        return nav_bad ? SDL_APP_FAILURE : SDL_APP_SUCCESS;
    }
    apply_settings(a);
    if (a->fps_cap) {   // --fps-cap: a slow client's frame loop
        u64 t = SDL_GetTicksNS(), step = 1000000000ull / a->fps_cap;
        if (a->next_frame_ns > t) SDL_DelayNS(a->next_frame_ns - t);
        a->next_frame_ns = (a->next_frame_ns > t ? a->next_frame_ns : t) + step;
    }
    if (a->hitch_ms) {   // --hitch: a periodic stall
        u64 t = SDL_GetTicksNS();
        if (!a->next_hitch_ns) a->next_hitch_ns = t + (u64)a->hitch_every_s * 1000000000ull;
        if (t >= a->next_hitch_ns) {
            // ($SM_HITCH_LOAD=1: the stall stands for a load that touches no audio, an away section (audioown.h), as the importer's
            // deliveries and the models' uploads are: tools/test_app_audio_load.py)
            static int load = -1;
            if (load < 0) load = SDL_getenv("SM_HITCH_LOAD") && atoi(SDL_getenv("SM_HITCH_LOAD")) != 0;
            if (load) audioown_away_begin();
            SDL_DelayNS((u64)a->hitch_ms * 1000000ull);
            if (load) audioown_away_end();
            a->next_hitch_ns = t + (u64)a->hitch_every_s * 1000000000ull;
        }
    }
    frame_rate_pace(a);
    u64 now = SDL_GetTicksNS(), dt = now - a->last_ns;
    a->last_ns = now;
    {   // the stutter log (stutter.h): a new frame, and what it is showing
        FSession *ss_ = app_session(a);
        const char *where = !ss_ ? "shell" : ss_->st.phase == SESSION_MATCH ? (a->insp.paused || a->pt_paused || a->rewinding ? "paused" : "match")
                          : ss_->st.phase == SESSION_LOADING ? "loading" : ss_->st.phase == SESSION_CSS ? "css"
                          : ss_->st.phase == SESSION_STAGE ? "stage" : ss_->st.phase == SESSION_EVENT ? "event" : "results";
        stutter_begin(now, where, ss_ ? ss_->st.tick : 0);
        hangwatch_frame(where, ss_ ? ss_->st.tick : 0);
        g_st_nested = 0;
    }
    if (dt > (a->np ? NET_MAX_FRAME_NS : 250000000ull)) dt = a->np ? NET_MAX_FRAME_NS : 250000000ull; // a stall (breakpoint, drag) is not catch-up time
    static s32 world_tick = -1;
    if (world_tick < 0) world_tick = getenv("SM_SHOT_WORLD_TICK") != NULL;
    if (world_tick) dt = 16666667ull;   // (dev captures by World tick: one tick a frame, so every --shot-at lands on its tick)
    InputNav nav;
    u64 st_in0 = SDL_GetTicksNS();
    input_frame(now, &nav);
    stutter_phase(ST_INPUT, SDL_GetTicksNS() - st_in0);
    // playtest markers (the router's combo, `padrouter mark`, F9): logged at this tick beside the recording, shown
    u32 mk = prclient_markers();
    if (mk != a->markers_seen) {
        FSession *ms = app_session(a);
        for (u32 m = a->markers_seen + 1; m <= mk && mk > a->markers_seen; m++) {
            pt_record_marker(&a->rec, m, ms ? ms->st.tick : 0);
            SDL_Log("playtest: marker %u at tick %llu", m, (unsigned long long)(ms ? ms->st.tick : 0));
        }
        pt_hud_marker(&a->pthud, mk, now);
        a->markers_seen = mk;
    }
    // the router's CPU commands (its chord + B/X/Y/A, `padrouter bot`), in order
    for (u8 lanes; ;) {
        s32 op;
        if (!prclient_bot_command(&lanes, &op)) break;
        bots_command(a, lanes, op, "router");
    }
    // the router's place commands (its chord + Start, `padrouter place`, F8): once for however many came, between two ticks
    for (u32 n = prclient_place_take(); n; n = 0) place_command(a, "router");
    for (s32 n = prclient_rotate_take(); n; n = 0) rotate_command(a, n, "router");   // (several at once: the net steps, one restart)
    place_scripted(a);
    rotate_scripted(a);
    notes_scripted(a);
    if (a->note_kb_held && a->settings.note_key > 0 && a->settings.note_key < SDL_SCANCODE_COUNT && !SDL_GetKeyboardState(NULL)[a->settings.note_key])
        a->note_kb_held = false, notes_key(false, a->np ? NULL : a->local);   // (the key's release went elsewhere: a focus change)
    speed_update(a, now);
    sound_update(a, now);
    if (speed_scripted(a, now)) return SDL_APP_SUCCESS;
    // --replay-seek: the recording run unpaced up to the tick asked for (a few hundred ticks a frame)
    if (a->replay.on && a->local && !a->replay.ended && a->local->st.tick + 1 < a->replay.seek)
        for (s32 k = 0; k < 300 && a->local->st.tick + 1 < a->replay.seek && !a->replay.ended; k++) {
            u64 before = a->local->st.tick;
            local_tick(a);
            if (a->local->st.tick == before) break;   // (waiting on a match's assets)
        }
    if (a->vs_ff) vs_fast_forward(a);   // (the victory studio's PLAY: the match replayed fast up to where it starts)
    vs_fast_match(a);   // (the victory studio's fast match: unpaced until decided)
    rfp_pump(a);   // (the rhythm studio's fight preview: its match to the song's clock)
    if (nav.start) shell_nav_start(&a->shell);
    if (nav.dy || nav.dx || nav.accept || nav.back) shell_nav(&a->shell, nav.dy, nav.dx, nav.accept, nav.back);
    bool was_locked = a->locked;
    u32 stepped = 0;
    bool hold = a->insp.paused || a->pt_paused;   // (pt_paused is never set in netplay: speed_update)
    rhgm_cover(&a->rhg, hold || a->shell.open);   // the Rhythm Game's song select: no preview under the shell's pages or while paused, none once left
    rhgm_watch(&a->rhg, a->audio, a->local, a->local && rhg_active(a, a->local));
    a->locked = display_paced(a, now, dt);
    stutter_display(a->refresh_hz, a->locked, a->locked ? a->vdiv : 0);
    stutter_frame_div(a->frame_div);
    if (a->lat_probe && !a->lat_probe_at) a->lat_probe_at = now + 200000000ull + rng_next(a) % 400000000ull;
    int n = 0;
    if (a->rewinding) {
        ring_rewind(a); // one tick back per display frame while F2 is held
        a->acc = TICK_UNITS;
    } else if ((!hold || a->np) && a->locked) {
        // Display pacing: a tick every vdiv-th refresh, the newest state drawn. The refreshes since the last frame are counted (the
        // interval in refreshes, the phase kept half a refresh from a boundary, so a frame's jitter doesn't move it): a frame that took
        // two refreshes steps two ticks (catch-up capped). One a frame for the captures by World tick and the live draw log.
        if (!was_locked) a->vcount = 0, a->vphase = 0.5;
        u32 refr = 1;
        if (!world_tick && !drawlog_live_on()) {
            a->vphase += (f64)dt * (f64)a->refresh_hz * 1e-9;
            refr = (u32)a->vphase;
            a->vphase -= (f64)refr;
        }
        for (u32 k = 0; k < refr && n < MAX_TICKS_PER_FRAME; k++)
            if (a->vcount++ % a->vdiv == 0) {
                tick(a);
                n++;
            }
        a->acc = TICK_UNITS;
    } else if (!hold || a->np) {
        if (was_locked) a->acc = 0;
        // the rate in thousandths of a tick per 1/60 s: the inspector's percent, halved pt_step times (the router's speed)
        a->acc += dt * 60ull * ((u64)(a->np ? 100 : a->insp.speed_percent) * 10ull >> a->pt_step) / 1000ull;
        const int cap = a->np ? NET_MAX_TICKS_PER_FRAME : MAX_TICKS_PER_FRAME;
        while (a->acc >= TICK_UNITS && n < cap) {
            a->acc -= TICK_UNITS;
            tick(a);
            n++;
            if (drawlog_live_on()) {   // ($SM_DRAWLOG_EVERY live: one tick a frame, so every tick of the span is drawn and logged whatever the machine's load)
                a->acc = 0;
                break;
            }
        }
        if (n == cap) a->acc = 0;
        if (a->np && n == 0) netplay_pump(a->np, now / 1000000ull);
    } else {
        a->acc = TICK_UNITS; // show the latest state while paused
        if (a->insp.step > 0) {
            tick(a);
            a->insp.step--;
        } else if (a->pt_pending > 0 && a->pt_paused) {   // the router's single step: exactly one tick (the next frame's for another)
            a->pt_pending--;
            tick(a);
            stepped = 1;
            SDL_Log("playtest: step to tick %llu", (unsigned long long)(app_session(a) ? app_session(a)->st.tick : 0));
        }
    }
    // A playtest's LOADING (--players, local; docs/PLAYTEST.md "Our app's load"): once this side is ready, the rest of LOADING's
    // window runs at once. The window (FSESSION_LOAD_TICKS) is there for a room's ready frames; locally nothing waits in it, and
    // its ticks read no pads (fsession.c loading_step: the timer and the barrier's ready frame only), so the session and a
    // recording are the same tick for tick, only sooner (at most 0.5 s: about 200 ms of each Ultimate start, 2026-11-21).
    if (a->players_arg && a->local && !a->np && !a->replay.on && !hold && a->local->st.phase == SESSION_LOADING &&
        match_ready(a, a->local, true))
        for (s32 k = 0; k < FSESSION_LOAD_TICKS + 2 && a->local->st.phase == SESSION_LOADING; k++) tick(a);
    pt_hud_speed(&a->pthud, a->pt_step, a->pt_paused, stepped, now);
    if (now - a->sec_start >= 1000000000ull) {
        a->tps = a->ticks_this_sec;
        a->ticks_this_sec = 0;
        a->sec_start = now;
    }
    if (a->np && net_captures(a)) return SDL_APP_SUCCESS;
    if (!a->np && a->local && a->nshot_at) net_captures(a);   // (local play: --shot-at too; --quit-at below)
    if (!a->np && a->local && theme_state_points(a) && SDL_getenv("SM_THEME_STATE_QUIT")) return SDL_APP_SUCCESS;   // ($SM_THEME_STATE, dev)
    if (!a->np && a->local && a->quit_at &&
        (getenv("SM_SHOT_RESULTS") ? a->local->st.phase == SESSION_RESULTS && (u64)a->local->st.timer + 1u >= a->quit_at
         : getenv("SM_SHOT_END")   ? a->local->st.phase == SESSION_RESULTS && (u64)FSESSION_GAME_TICKS + 1u + a->local->st.timer >= a->quit_at
                                   : a->local->st.tick >= a->quit_at))
        return SDL_APP_SUCCESS;   // --quit-at in local play ($SM_SHOT_RESULTS: ticks into the victory screen)
    if (a->headless && a->replay.on && a->replay.ended) return SDL_APP_SUCCESS;   // (a headless replay: nobody watches its last tick)
    if (a->np && a->np->phase == NP_FAILED && a->quit_at) return SDL_APP_FAILURE;
    if (a->np && a->np->phase == NP_CLOSED && a->quit_at) return SDL_APP_SUCCESS;
    // The room ended (a failure, the host left): back to the shell, saying why.
    net_room_ended(a);
    // A connection made from the shell: once the room plays, the shell steps aside.
    if (a->connecting && a->np && a->np->phase == NP_PLAYING) {
        a->connecting = false;
        shell_close(&a->shell);
    }
    // SDL's text input while a shell text field is being typed into
    bool text = a->shell.open && a->shell.editing >= 0;
    if (text != a->text_on) {
        if (text) SDL_StartTextInput(a->win);
        else SDL_StopTextInput(a->win);
        a->text_on = text;
    }
    f32 alpha = (f32)((f64)a->acc / (f64)TICK_UNITS);
    if (alpha > 1.0F) alpha = 1.0F;
    u64 t_frame = SDL_GetTicksNS();
    u32 st_np0, st_nf0;
    f64 st_cms0;
    mesh_programs_stats(&st_np0, &st_nf0, &st_cms0);
    const bool dl_live = drawlog_live(a);
    // The frame's draw (its loads too: the importer's deliveries, the models' uploads, the programs' builds; frame_work) and the
    // swap: the frame's longest stretch on a loading or a select screen. It reads the audio's pictures and song names only; what
    // it asks of the audio's state (AU_OWN, au_own.h) takes the audio back for the rest of it. Meanwhile the device's thread
    // may mix when this frame runs late (audioown.h).
    // The room theme the ticks just left is the one drawn: a switch shows from the frame it lands on, never a frame of the last theme's look
    // (themeplay.h themeplay_apply; FRONTEND "The theme switch").
    themeplay_apply(app_audio_theme(a->audio), app_session(a));
    audioown_away_begin();
    render(a, alpha, NULL);
    audioown_away_end();
    if (dl_live) drawlog_disarm();
    {   // shader builds inside this frame's render (a new material's program: a hitch the first time)
        u32 np1, nf1;
        f64 cms1;
        mesh_programs_stats(&np1, &nf1, &cms1);
        if (cms1 - st_cms0 > 0.5) {
            char nm[48];
            snprintf(nm, sizeof nm, "shader compile (%u program%s)", np1 - st_np0, np1 - st_np0 == 1 ? "" : "s");
            stutter_note(nm, cms1 - st_cms0);
        }
    }
    if (gpuprof_on()) {   // SM_GPU_PROF: the frame interval, its long ones logged, and the breakdown every 5 s
        u64 end = SDL_GetTicksNS(), iv = a->prof_last_ns ? end - a->prof_last_ns : 0;
        a->prof_last_ns = end;
        gpuprof_cpu_add(GPC_FRAME, iv);
        u32 np, nf;
        f64 cms;
        mesh_programs_stats(&np, &nf, &cms);
        if (a->prof_warm++ > 30 && iv > 20000000ull) {
            u64 swap_ns, sync_ns;
            gfx_last_submit(a->gfx, &swap_ns, &sync_ns);
            char cpu[512];
            gpuprof_last_cpu(cpu, sizeof cpu);
            u64 pace_ns = gfx_last_pace(a->gfx);
            SDL_Log("gpuprof: long frame %.2f ms (%d ticks %.2f ms, render %.2f ms, swap %.2f ms, gpu sync %.2f ms, pace %.2f ms) at tick %llu; "
                    "%u programs (%u new); cpu ms:%s",
                    (double)iv * 1e-6, n, (double)(t_frame - now) * 1e-6, (double)(end - t_frame - swap_ns - sync_ns - pace_ns) * 1e-6,
                    (double)swap_ns * 1e-6, (double)sync_ns * 1e-6, (double)pace_ns * 1e-6,
                    (unsigned long long)(app_session(a) ? app_session(a)->st.tick : 0), np, np - a->prof_nprogs, cpu);
        }
        a->prof_nprogs = np;
        if (gpuprof_frames() >= 300) {
            FSession *ps = app_session(a);
            gpuprof_report(ps && ps->st.phase == SESSION_MATCH ? "match" : "menus");
        }
    }
    ShellAction act = a->shell_action;
    a->shell_action = SHELL_ACT_NONE;
    if (act != SHELL_ACT_NONE && !shell_act(a, act)) return SDL_APP_SUCCESS;
    if (a->lat_log && latency_frame(a, now, n, alpha)) return SDL_APP_SUCCESS;
    // Sound: netplay's confirmed tick is final (a session tick t's events are keyed t - 1); local
    // play's every tick is (an F2 rewind can still fade a sound out).
    FSession *fs = app_session(a);
    u64 final_tick = a->np ? (a->np->last_confirmed_tick ? a->np->last_confirmed_tick - 1 : 0) : (fs ? fs->st.tick : 0);
    // the party popups' previews are heard on the chooser's own machine: its streams
    themeplay_set_local(app_audio_theme(a->audio), a->np ? (a->np->me >= 0 && a->np->me < 8 ? (u8)(1u << a->np->me) : 0) : 0x0F);
    uiplayer_set_local(app_audio_ui(a->audio), a->np ? (a->np->me >= 0 && a->np->me < 8 ? (u8)(1u << a->np->me) : 0) : 0x0F);
    u64 st_au0 = SDL_GetTicksNS();
    shell_menu_music(a);
    tv_sync(a, fs);
    game_pitch_sync(a, fs);
    app_audio_frame(a->audio, fs, final_tick, audio_settings(a), &a->view);
    stutter_phase(ST_AUDIO, SDL_GetTicksNS() - st_au0);
    if (a->perf) { // SM_PERF: the worst main-thread frame (its ticks and its draw, up to the swap) each second
        u64 end = SDL_GetTicksNS(), ft = a->perf_drawn_ns > now ? a->perf_drawn_ns - now : end - now;
        if (ft > a->perf_worst_ns) a->perf_worst_ns = ft;
        if (end - a->perf_sec_ns >= 1000000000ull) {
            ModelsStats ms = models_stats(a->models);
            ImporterStats is = importer_stats(a->imp);
            SDL_Log("perf: worst frame %.2f ms; importer %u queued %u running, %u done (worst %.1f ms); models %.1f/%.0f MB, "
                    "%u pending %u uploading, %u evicted, last ready %.1f ms after its request",
                    (double)a->perf_worst_ns * 1e-6, is.queued, is.running, is.done_total, is.max_run_ms,
                    (double)ms.cache_bytes / 1048576.0, (double)ms.cache_budget / 1048576.0, ms.pending, ms.uploading, ms.evicted,
                    (double)ms.last_ready_ms);
            a->perf_worst_ns = 0;
            a->perf_sec_ns = end;
        }
    }
    notes_frame(SDL_GetTicksNS() - now, now);   // (the frame's work: the notes' frame-time log around a match's end and a note)
    if (launch_probe(a)) return SDL_APP_SUCCESS;
    return SDL_APP_CONTINUE;
}

void SDL_AppQuit(void *appstate, SDL_AppResult result)
{
    App *a = appstate;
    (void)result;
    if (!a) return;
    hangwatch_stop();
    pt_record_end(&a->rec);
    notes_shutdown();   // (the queued writes and transcriptions finish first)
    pt_replay_free(&a->replay);
    free(a->replay_snap);
    portraitstudio_shutdown();
    posestudio_shutdown();
    lookstudio_shutdown();
    bumperstudio_shutdown();
    silab_shutdown();
    matchshot_shutdown();
    nightpic_shutdown();
    nightscene_shutdown();
    magnify_shutdown();
    nightex_shutdown();
    mlgvictor_shutdown();
    weebv_shutdown();
    challenger_shutdown();
    nightrec_shutdown();
    rhstudio_close();
    rhgm_free(&a->rhg, a->audio);
    if (a->tt) {
        timingtest_report(a->tt, stdout);
        fflush(stdout);
        timingtest_destroy(a->tt);
        a->tt = NULL;
    }
    if (a->rf) {
        rfaudio_finish(&a->rfa, a->rf, stdout);   // (an offline run's sounds: before the report, which prints their offsets)
        u32 bn, bl, bt;
        f32 blm;
        app_audio_blob_stats(a->audio, &bn, &bl, &blm, &bt);
        if (a->audio && a->rfa.on)
            printf("rhythm-fight sound: %s (anchor: %s), shift %d tick(s); %u blobs (%u fallbacks), %u aligned, %u trimmed, %u still late (the latest %.1f ms)\n", kRfSoundNames[rf_sound_mode(a)],
                   a->rfa.blob_peak ? "peak" : "attack", rf_shift(a), (unsigned)a->rf_blob_n, (unsigned)a->rf_blob_fallback, (unsigned)bn, (unsigned)bt, (unsigned)bl, (double)blm);
        if (a->bc_report) rhythmfight_report(a->rf, stdout, true);
        fflush(stdout);
        rhythmfight_destroy(a->rf);
        a->rf = NULL;
        rfaudio_free(&a->rfa);
    }
    artstudio_shutdown();
    bakedart_shutdown();     // (the pictures composited this run kept for the next: the cell cache)
    skinstudio_shutdown();   // (a load thread of its own holds a game's lock: before the importer and the games go)
    suitdraw_shutdown();   // (its worker too)
    if (a->np) {
        const NetplayStats *st = &a->np->st;
        printf("RESULT confirmed=%llu desync=%d rollbacks=%llu resim=%llu max_depth=%llu\n", (unsigned long long)st->confirmed,
               st->desynced ? 1 : 0, (unsigned long long)st->rollbacks, (unsigned long long)st->resim_ticks,
               (unsigned long long)st->max_depth);
        fflush(stdout);
        netplay_leave(a->np);   // a BYE: the others retire this stream at once
        app_effects_set_importer(a->effects, NULL);
        importer_destroy(a->imp);
        a->imp = NULL;
        netplay_destroy(a->np);
    }
    if (a->shell.settings.dirty) settings_save(&a->settings);
    app_audio_destroy(a->audio);
    free(a->wav);
    if (a->imgui) imgui_ui_shutdown();
    input_shutdown();
    importer_destroy(a->imp);   // first: its last deliveries land in the models and the asset cache
    storage_shutdown();   // (a deletion still running finishes first: its thread is joined)
    gameprep_shutdown();
    shaderjob_shutdown();   // (before the renderer: its builds end)
    libjobs_shutdown();
    asset_jobs_uninstall(&a->cache);
    app_effects_destroy(a->effects);   // before the models: its model effects are meshes
    vicfx_destroy(a->vicfx);           // (the same)
    trophy_sm4sh_shutdown();
    readygo_shutdown();
    hudgame_shutdown();
    gameend_shutdown();
    models_destroy(a->models);
    themeview_destroy(a->tview);
    hitmark_destroy(a->hmark);
    partner_shutdown();
    vmaskview_destroy(a->vmview);
    vmask_free(&a->vmf);
    songart_destroy(a->sart);
    gamedata_set_songs(NULL);
    theme_songlib_free(a->songs);
    cssview_shutdown();
    flag_shutdown();
    themebd_shutdown();
    bgmask_shutdown();
    ui_render_shutdown();
    ddraw_shutdown();
    gfx_device_destroy(a->gfx);
    if (a->win) SDL_DestroyWindow(a->win);
    fsession_free(a->local);
    free(a->local);
    free(a->ring);
    asset_cache_free(&a->cache);
    session_content_free(&a->content);
    gamedata_close();
    // a report still being zipped is left to the process's end (its zip goes in <log folder>/reports); the log last
    ReportState rs = reportsend_state(&a->report);
    if (rs == REPORT_ZIPPING) SDL_DetachThread(a->report.thread);
    else reportsend_reset(&a->report);
    stutter_summary();
    applog_close();
}
