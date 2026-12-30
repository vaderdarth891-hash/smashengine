// settings.h — per-user local settings: device bindings, remaps, graphics (FRONTEND §4 dec. 5).
//
// Local, never synced: nothing here enters the Session. A remap only changes which PadFrame this
// machine sends, so peers stay in agreement without knowing about it. Saved as key=value text in
// SDL's per-user pref directory.
#pragma once
#include "ctlpos.h"
#include "debug_world.h"

#define LOCAL_PLAYERS 4

// The C-stick's mode on SSB64 is no longer a local setting: it is the sim option SmInputOpts.cstick in the player's controls
// profile (ctlprofile.h; research/ui/controls_plan.md §4.1). An old file's p<n>.cstick is ignored (nothing shipped with it).

typedef enum Pacing { PACING_DISPLAY, PACING_TIMER, PACING_COUNT } Pacing;
extern const char *const kPacingNames[PACING_COUNT];

// 2 (2026-09-29): interpolation off by default (it shows the newest tick up to a frame late)
// 3 (2026-10-03): the select screen's portraits baked by default, under the portrait light
// 6 (2026-12-07): p<n>.cstick dropped (the controls profiles' SSB64 C-stick); the pad slots' button remaps and deadzones
//                 moved to the players' controls profiles (ctlprofile.h; moved once by the app: LocalSettings.ctl_migrate) and are
//                 no longer written here
// 7 (2026-12-08): rooms are hosted by this app (research/ui/netplay_hosting_plan.md). Since 2026-12-26 there is no relay
//                 server setting: an older file's `relay` and `relay.recent.<i>` are ignored (not written), and its
//                 `relay_players` is read as `room_players`
// 8 (2026-12-17): controller names on positions (`name.<position> = NAME`, ctlpos.h) replace the ports' profiles; the profiles,
//                 the ports' defaults and the keyboard's keys and walk lean move into names once (LocalSettings.names_migrate,
//                 ctln_migrate_profiles); p<n>.keys / p<n>.pad, keys.<h>.<a> and walk_percent are no longer written (read for the move)
// 9 (2026-12-23): the quality knobs are automatic by default (perfgov.h): `bloom=0` from an older file pins BLOOM off (q.bloom),
//                 `prefetch=0` pins the select screen's prefetch off (q.prefetch)
#define SETTINGS_VERSION 9

#define PERF_GAMES 5   // (MGAME_COUNT: the learned quality level per game)

#define PORTRAIT_EFFECT_COUNT 5   // models.h MODELS_PORTRAIT_EFFECTS

// The keyboard's actions, per half (input.h has the defaults): stick left, right, down, up, walk, A, B,
// jump (X), shield, grab, C-stick left, right, down, up, START. The device screen rebinds them.
#define KEY_ACTIONS 15
extern const char *const kKeyActionNames[KEY_ACTIONS];
// A gamepad's remappable buttons: the PadFrame's first eight (A B X Y Z L R START), by bit.
#define PAD_MAP_BUTTONS 8
extern const char *const kPadButtonNames[PAD_MAP_BUTTONS];
#define PAD_SLOTS 4
#define JOIN_RECENT 4
#define SETTINGS_STR 128
#define THEME_OFF_MAX 32   // (LocalSettings.theme_off: themes left out of the rotation)
#define THEME_OFF_LEN 48
#define HOST_PORT_DEFAULT 43434   // a hosted room's UDP port (hostrelay.h HOSTRELAY_DEFAULT_PORT)
#define HOST_SPECS_MAX 8          // spectators a hosted room can admit (NET_MAX_SPECS)

typedef struct PlayerBinding {
    s32 keys;          // keyboard half: -1 none, 0 left (WASD), 1 right (arrows)
    s32 pad;           // gamepad slot: -1 none, 0..3 in connection order
} PlayerBinding;

typedef struct LocalSettings {
    // Which devices feed which local stream: fixed, not a setting since 2026-12-17 (the left half and pad slot 1 stream 1, the
    // right half and pad slot 2 stream 2, pad slots 3 and 4 streams 3 and 4; input.h input_device_player). An older file's
    // p<n>.keys / p<n>.pad are ignored.
    PlayerBinding player[LOCAL_PLAYERS];
    // The controller names on this machine's device positions (ctlpos.h; `name.<position key> = NAME`): local, never synced.
    CtlAssignments names;
    bool names_migrate;   // (not saved) the file predates version 8: move the controls profiles into names once (main.c)
    s32 walk_percent;  // (read from files before version 8 only, for the move: a name's keyboard layout holds it now)
    bool vsync, interpolate, hud, fullscreen;
    bool bloom;        // (before version 9: the Ultimate scene's bloom; read once into q_bloom. Not used since: q_bloom is the setting)
    // The room's DAY / NIGHT switch (the sun / moon button, top right of the shell's HOME): off (day) is the plain Smash UI, on (night) the
    // experimental one. Nothing is gated by it yet.
    bool night;
    bool night_warned;   // the first-night popup was shown (ship plan "Day and night mode": once per user)
    // Frame pacing and latency (FRONTEND §3.9): PACING_DISPLAY ticks once per display refresh at 60 Hz
    // (every other one at 120 Hz), input read right before the tick, as a console does; PACING_TIMER is
    // the wall-clock accumulator (any refresh rate). gpu_sync waits for each frame to finish after the
    // swap, so no frames queue up ahead of the display.
    s32 pacing;
    bool gpu_sync;
    // Read the GameCube adapter directly (gcadapter.h): raw bytes and the console's origin, the
    // triggers' real clicks. Off: SDL's driver (auto-calibrated axes).
    bool gc_direct;
    // The pad router's input (tools/padrouter, docs/PLAYTEST.md): its ports as pads, the adapter left to it.
    bool padrouter;
    // The playtest notes' push-to-talk key (notes.h, developer builds): an SDL scancode, the backtick (SDL_SCANCODE_GRAVE) by default.
    s32 note_key;
    s32 version;       // settings_load's migrations (SETTINGS_VERSION)
    bool debug_shapes;  // F4: debug shapes over the models (always on when there are no models)
    bool game_camera;   // F7: the game's own match camera (Melee's: matchcam.h); off, the debug follow-all framing
    // `stage_select_classic`: the stage select's earlier layout (a close-up and pages: ui/stagesel.c) instead of the stacks' grid. A
    // content rule (SESSION_CONTENT_SSS_CLASSIC): in netplay the host's applies. Off by default.
    bool sss_classic;
    DebugLayers layers;
    // sound (audio.c): on or off, and the local volumes in percent (the game's own mix under them)
    bool sound;
    s32 vol_master, vol_sfx, vol_voice, vol_music;
    // "Cross-game hit sounds" (sm_xhit.h SM_XS_*; research/crossgame.md §2.13): in a mixed match, whose game plays a hit's sound:
    // the attacker's (0, default), the victim's (1) or the stage's game (2). Presentation only: the sim's events, never its state.
    s32 xg_hit_sound;
    // the games' own stage music loudness-normalised to the themes' level (au_musnorm.h). Not saved (2026-12-17: the setting was
    // removed, it is always on; an older file's normalize_music line is ignored): only --music-norm 0 and the rhythm bake turn it off.
    bool normalize_music;
    // the high-level UI's own sounds (uisfx.h: buttons, backing out, PLAY, DAY / NIGHT, the import loop; data/ui_sfx.toml): on by default
    bool ui_sfx;
    bool audio_mono;   // left and right mixed into both (SETTINGS > AUDIO, "OUTPUT")
    // the character select's Brawl, Smash 4 and Ultimate cells (models.h MODELS_PORTRAIT_*): the
    // portraits derived from the full-body renders (default) or the games' own cell art, and an effect
    s32 portrait_effect;
    bool portrait_game_art;
    // the select screen's portraits: the games' official art (0) or baked from the models (1, default: app/bakedart.h,
    // research/ui/baked_portraits.md), and the baked ones' light (bakeport.h BAKE_LIGHT_*, default BAKE_LIGHT_DEFAULT)
    s32 portrait_style;
    s32 portrait_light;
    // the baked portraits' size (bakeport.h kBakeSizes: 1152 LARGE, the default; 768 MEDIUM), the bake's side before a tall
    // fighter's raise: SETTINGS > FOLDERS > STORAGE (app/storage.h). portrait_size_from: a change is under way from that size (0: none;
    // the old size's bakes stand in until the new ones are made: gameprep.h settles it once they are)
    s32 portrait_size;
    s32 portrait_size_from;
    // imported models (models.h): the cache's byte budget in MB, and the select screen's prefetch
    s32 model_cache_mb;
    bool prefetch;     // (the run's: --no-prefetch turns it off; q_prefetch is the player's setting)
    // Quality (perfgov.h, research/perf/auto_settings.md; presentation only, never synced): `quality` 0 AUTO (the probed tier, then the
    // governor's level per game), 1 LOW, 2 MEDIUM, 3 HIGH (that tier's knobs, no governor). Each knob can be pinned: q_scale the 3D
    // scene's resolution in percent (0 auto; the gl renderer only), q_shadows 0 auto / 1 off / 2 low / 3 high, q_bloom 0 auto /
    // 1 off / 2 on, q_prefetch 0 auto / 1 off / 2 on (the select screen's models and pictures made ahead), q_fps 0 auto / 1 60 /
    // 2 30 / 3 20 (the frames drawn a second: a tick drawn every 1st, 2nd or 3rd; the game runs 60 ticks a second at any). A pinned knob
    // is never changed.
    s32 quality;
    s32 q_scale, q_shadows, q_bloom, q_prefetch, q_fps;
    // GRAPHICS (simplegfx.h, research/perf/simple_gfx.md): false FULL, true SIMPLE (the stage drawn as flat shapes from its live
    // collision, the fighters with no shadows or bloom). The player's own choice, never AUTO's or the governor's; presentation only.
    bool gfx_simple;
    // The probe's result (perfgov_probe): the tier (-1: not probed yet), the renderer it was measured on (probed again when it changes),
    // its two timings in hundredths of a ms; and the governor's learned level per game (-1: none yet; the tier's start level)
    s32 perf_tier;
    char perf_gpu[SETTINGS_STR * 2];
    s32 perf_fill_x100, perf_submit_x100;
    s32 perf_level[PERF_GAMES];
    s32 perf_futile[PERF_GAMES];   // the knobs a step down didn't pay for in that game (perfgov.c FUT_*): not tried again on this renderer
    s32 perf_div[PERF_GAMES];      // the governor's learned frame rate per game: ticks a drawn frame, 1..3 (0: none yet, 1)
    // The gpu backend's device was lost on this renderer (main.c, gfx_device_lost: a GPU hang or reset): its "SDL_GPU <driver> |
    // <device> | <driver version>" (perfgl_renderer). A default start on that same renderer then draws with GL; a new driver, or
    // SM_GFX=gpu, tries the gpu backend again. Empty: none.
    char gpu_lost[SETTINGS_STR * 2];
    // (Before version 8: a name's keyboard layout holds them now, CtlProfile.keys; read from an older file for the move.) The
    // keyboard halves' keys (SDL scancodes, by KEY_ACTIONS), each pad slot's button remap (for each PadFrame button 0..7, the button it sends,
    // -1 none) and its main-stick deadzone (PadFrame units; 0 none: the games' own deadzones apply after).
    s32 keys[2][KEY_ACTIONS];
    // (Before version 6: since then the controls profiles hold the buttons' actions and the deadzone, per player: ctlprofile.h,
    // ctlmap.h. These are read from an older file only, for the app's one-time move into the profiles, and never written.)
    s32 pad_map[PAD_SLOTS][PAD_MAP_BUTTONS];
    s32 pad_deadzone[PAD_SLOTS];
    bool ctl_migrate;  // (not saved) the file loaded predates version 6 and holds a pad remap or deadzone to move to the profiles
    // (not saved) An older file's `brawl_partial_shield=0`: Brawl's shield on the click alone for every pad. Since 2026-12-17 it is
    // each controls profile's Brawl SHIELD (ctlprofile.h CTL_F_BRAWL_SHIELD); the app moves it there once (main.c controls_migrate).
    bool brawl_click_migrate;
    // The online pages (shell.h): the room size and spectators a room hosted here takes; its UDP port; the addresses joined
    // lately (HOST[:PORT], newest first). Passwords are never saved.
    s32 room_players;
    s32 host_specs;
    s32 host_port;
    s32 host_delay;   // the input delay a room hosted here starts with: 0 automatic (from the round trips), 1..8 frames
    s32 host_drop_s;  // a room hosted here drops a player whose input has not come for this many seconds (NETPLAY_DROP_S_MIN..MAX)
    char join_recent[JOIN_RECENT][SETTINGS_STR];
    // UI themes (theme.h; research/ui/party_flow.md): the user's content folder ("" = the default under the
    // import cache's root) and the theme a room this machine creates starts on (its name; "" = the Default theme)
    char themes_dir[SETTINGS_STR];
    char theme[SETTINGS_STR];
    // The room's theme rotation, as this machine hosts it (ship plan "Day and night mode"; PartyState.rot_*): the themes left out of
    // the shuffle (their names, as theme_names shows them; `theme.off.<i>`) and repeat (stay on the room's theme; the default) or shuffle
    char theme_off[THEME_OFF_MAX][THEME_OFF_LEN];
    bool theme_repeat;
    // The character select's layout (FRONTEND §3.13), `css_layout = slices|merged`: a cell per fighter per game in
    // a slice per game (false, the default) or one cell per fighter with a game picker. It rides the content, so
    // in netplay the host's applies.
    bool css_merged;
    // The room's input rules (ctlroom.h; SETTINGS > NETWORK > ROOM INPUT RULES): for a local session or a room this machine hosts,
    // per sim option who decides, as sm_inrule_format writes them over PLAYERS CHOOSE (`room_input_rule = buffer=force:1,ucf=default`;
    // "" every option the players'). --room-input-rule goes over it for a run.
    char room_rule[SETTINGS_STR * 2];   // (every option forced runs past SETTINGS_STR)
} LocalSettings;

// Put `addr` first in the recent joins (the join page, after a connection starts).
void settings_join_used(LocalSettings *s, const char *addr);

// The theme rotation's list (LocalSettings.theme_off): whether `name` is left out, and leaving it out or putting it back (false
// when the list is full).
bool settings_theme_off(const LocalSettings *s, const char *name);
bool settings_theme_set_off(LocalSettings *s, const char *name, bool off);

LocalSettings settings_default(void);
// A keyboard half's default keys (KEY_ACTIONS scancodes; input.h's layout): what a keyboard layout's unset key is.
const s32 *settings_default_keys(s32 half);
// Load from the pref path (missing file or keys keep defaults). Returns the path used.
const char *settings_load(LocalSettings *s);
bool settings_save(const LocalSettings *s);
// The folder settings.ini is in (the pref path, or $SMASHENGINE_SETTINGS's folder): the controls profiles live under it
// (ctlprofile.h: <dir>/controls/). Returns out.
const char *settings_dir(char *out, size_t n);
