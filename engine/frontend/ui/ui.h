// ui.h — the synced-menu substrate (FRONTEND §1.4, §4 decision 1; slosh DESIGN §7).
//
// Synced surfaces (character select, stage strip, pause, later results) are sim code: they run
// inside the session tick, read PadFrames and declared MenuState, and emit a draw list. Rules:
//   1. Immediate mode inside the tick. No retained widget tree.
//   2. MenuState below is the only UI state that persists between ticks. It is fixed-capacity
//      POD and rolls back with the Session.
//   3. The draw list (render/uidl.h) is the UI's pose: rebuilt every tick and every resim, never
//      snapshotted.
//   4. No glyph measurement. Text is a position and a height.
// Plus: no SDL, no libm, no wall clock, no I/O here. Every pointer (cursor) is driven by an input
// stream, and concurrent actions resolve in stream-index order.
//
// Local surfaces (settings overlay, ImGui inspector) are NOT here: they may read the Session and
// never write it (engine/frontend/overlay.c, imgui_ui.cpp).
#pragma once
#include "pad.h"
#include "uidl.h"

#define UI_MAX_PLAYERS 4
#define UI_CURSOR_SPEED 4.0F   // UI units per tick at full deflection (slosh's value)
#define UI_STICK_DEADZONE 0.25F

typedef struct UiRect { f32 x, y, w, h; } UiRect;

// Character-select phases. START is latched for the session, which applies the match boundary
// on the same tick (slosh RELAY §6.1a: the handoff runs inside the resim loop).
enum { CSS_SELECT, CSS_READY, CSS_START };
// The cross-game rule toggles (MenuState.xg, MatchDesc.xg, World.rules.xg_*): xgame.hitlag,
// xgame.ledge_trump, xgame.size, xgame.grab_priority.
enum { CSS_XG_HITLAG, CSS_XG_LEDGE_TRUMP, CSS_XG_SIZE, CSS_XG_GRAB_PRIORITY, CSS_XG_RULES };
// The stock count's range on the rules bar (MenuState.stocks, MatchDesc.stocks).
enum { CSS_STOCKS_MIN = 1, CSS_STOCKS_MAX = 99 };
// A CPU player's level (MenuState.cpu_level, MatchSlot.flags' top four bits): 1 (barely fights) to 9.
enum { CSS_CPU_LEVEL_MIN = 1, CSS_CPU_LEVEL_MAX = 9, CSS_CPU_LEVEL_DEFAULT = 5 };

typedef struct MenuState {
    // press-edge history, one per stream
    u16 prev_buttons[UI_MAX_PLAYERS];
    // character select (css.c)
    s16 pick[UI_MAX_PLAYERS];      // cell hovered / locked (a canonical fighter; SESSION_MAX_CELLS)
    s16 stage;                     // index into the content's stages (SESSION_MAX_STAGES)
    u8 css_phase;
    u8 active[UI_MAX_PLAYERS];     // stream has joined the screen
    u8 ready[UI_MAX_PLAYERS];      // locked in
    s8 costume[UI_MAX_PLAYERS];    // the pick's costume: (SESSION_MAX_COSTUMES), or
                                   // CSS_COSTUME_DEFAULT (below)
    u8 game[UI_MAX_PLAYERS];       // the game picker: which game's fighter (ManifestGame)
    u8 tiebreak;                   // the match rule (SM_TIEBREAK_*, sm_world.h): same-frame ties
    // the cross-game match rules (research/crossgame.md §9; sm_xhit.h SM_XG_*), indexed by CSS_XG_*
    u8 xg[4];
    u8 hover;                      // character select: bit per stream, its cursor is over its pick (the lens, csslattice.h)
    // the pause menu's rows (ui/pausemenu.h), from the padding
    u8 pause_row;                  // the highlighted row (PAUSE_ROW_*)
    u8 pause_lab;                  // LAB MODE taken so far (wraps): the app toggles its panel on a change
    u8 pause_lab_by;               // the stream that took it last (read only on a change of pause_lab)
    f32 cursor_x[UI_MAX_PLAYERS], cursor_y[UI_MAX_PLAYERS];
    // match pause (synced: everyone pauses on the same tick)
    u8 paused;
    s8 pause_owner;
    u8 stocks;                     // the match rule: stocks per player (CSS_STOCKS_MIN..MAX)
    u8 theme_costume;              // the room's theme has [[costume]] rules: the default costume is its "theme"
                                   // costume (party_theme_costume; the session copies it in at every tick)
    // the Random button (css.c, FRONTEND §3.13 "Random"), from the padding: bit per stream
    u8 rnd_hover;                  // its cursor is over the button
    u8 rnd_pick;                   // its lock came from the button (A on it: a random fighter, locked in)
    // CPU players (css.c "CPU players", FRONTEND §3.13 "CPU players"): a port with its bit set is a computer player
    // (also `active`; ready unless a human carries its token). Its stream's own presses don't steer it.
    u8 cpu;                        // bit per port
    u8 prof_focus;                 // the profile layout (ui/cssprofile.h): bit per port, set = that player's GAMES list has the focus (clear: its fighters)
    u8 cpu_level[UI_MAX_PLAYERS];  // CSS_CPU_LEVEL_MIN..MAX, kept while the port is off (the next CPU there starts on it)
    s8 carry[UI_MAX_PLAYERS];      // per human: the CPU port whose token it carries (choosing its fighter), -1 none
    u8 form[UI_MAX_PLAYERS];       // the body a group's cell picks (css.c "Zones": Pyra / Mythra, the Pokemon Trainer's three): the
                                   // zone of the cell the cursor is in (session_cell_forms' index), kept while locked
    u8 mii[UI_MAX_PLAYERS][6];     // the Mii special-move loadouts (css.c, sm_mii.h): per player, [game: Smash 4 0, Ultimate 1] * 3 + Mii class, the packed byte
    // Half n Half (the room theme's mode: css.c "Half n Half"): every player picks two fighters. While a player picks its
    // second, its first is kept here (pick / costume / game / form above are then the second's); `second` has its bit.
    s16 pick1[UI_MAX_PLAYERS];     // the first fighter's cell
    s8 costume1[UI_MAX_PLAYERS];
    u8 game1[UI_MAX_PLAYERS];
    u8 form1[UI_MAX_PLAYERS];
    u8 second;                     // bit per port: the first fighter is locked in and the pick above is the second (ready: both)
    u8 hnh;                        // the room's theme is Half n Half (the session copies it in every tick: party_hnh)
    u8 form_pin;                   // bit per port: a click on its box chose the body of the group's cell (css.c "Zones"): the
                                   // cursor's place in the cell no longer picks it, until the pick moves to another cell
    // the pause camera's controls (pausecam.h), from the pause owner's pad: synced like the menu's row; the pose drawn is the app's
    s8 pcam_target;                // the port it centres on, PCAM_STAGE_VIEW (the match camera's view) or PCAM_NONE
    f32 pcam_yaw, pcam_pitch;      // degrees: round the centre (+ the eye to the right) and above it
    f32 pcam_dist;                 // the eye's distance (the stage game's units)
    f32 pcam_pan_x, pcam_pan_y;    // the centre moved along the view's right and up (stage units)
} MenuState;                       // (the size stays 4 past a multiple of 8: FsState's MatchDesc after it is 8-aligned)
#ifndef __cplusplus
_Static_assert(sizeof(MenuState) == 164, "MenuState has no implicit padding");
#endif

// A player's costume (FRONTEND §3.13 "Costumes"): CSS_COSTUME_DEFAULT is where a player starts and where hovering
// another fighter puts them back. It is the room theme's costume when the theme has [[costume]] rules
// (MenuState.theme_costume: costume 0 recoloured by them, MSLOT_THEME in the match), else the game's costume 0.
// X cycles the default, then the fighter's costumes 0.. (the official ones, then the packs'), skipping costume 0
// when the default already is it.
#define CSS_COSTUME_DEFAULT (-1)
// The costume index a player's choice draws its files from (the theme costume is costume 0's).
static inline s32 css_costume_index(const MenuState *m, s32 p) { return m->costume[p] < 0 ? 0 : m->costume[p]; }
// Whether a player is on the theme costume (recoloured by the room theme's rules).
static inline bool css_costume_themed(const MenuState *m, s32 p) { return m->costume[p] < 0 && m->theme_costume; }
// Whether port p is a CPU player on the character select.
static inline bool css_is_cpu(const MenuState *m, s32 p) { return p >= 0 && p < UI_MAX_PLAYERS && m->active[p] && ((m->cpu >> p) & 1u); }

// Press edges for stream i this tick (call before ui_end_tick).
static inline u16 ui_pressed(const MenuState *m, const PadFrame *in, s32 i)
{
    return (u16)(in[i].buttons & ~m->prev_buttons[i]);
}
static inline void ui_end_tick(MenuState *m, const PadFrame *in, s32 n)
{
    for (s32 i = 0; i < n; i++) m->prev_buttons[i] = in[i].buttons;
}

static inline bool ui_hit(UiRect r, f32 x, f32 y) { return x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h; }

// Stick axis -> cursor speed factor: deadzone, then a linear ramp to 1 (slosh ui__axis).
f32 ui_axis(s8 v);
// Move stream i's cursor by its stick (D-pad counts as full deflection), clamped to the space.
void ui_move_cursor(MenuState *m, const PadFrame *in, s32 i);

// Player colours (P1 red, P2 blue, P3 yellow, P4 green: the SSB64 port colours).
u32 ui_player_color(s32 i);
