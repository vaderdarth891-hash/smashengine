// overlay.c — the local settings rows (see overlay.h).
#include "overlay.h"

#include <stdio.h>
#include <string.h>

#include "input.h"
#include "perfgov.h"
#define MODELS_PORTRAIT_EFFECTS PORTRAIT_EFFECT_COUNT   // (mockup: no models.h)
extern const char *const kPortraitEffectNames[MODELS_PORTRAIT_EFFECTS];

const char *const kOverlaySectionNames[OV_SECTIONS] = { "VIDEO", "AUDIO", "NETWORK", "FOLDERS", "DEBUG" };

// How a row's value steps.
typedef enum RowType {
    T_BOOL,      // a bool: `on` / `off` words (NULL: ON / OFF)
    T_PERCENT,   // an s32 percent, 0..100 in steps of 5
    T_RANGE,     // an s32 from lo to hi, wrapping; names[] for some values (NULL: the number), unit after the number
    T_SPECIAL,   // drawn by the page (OverlayKind)
    T_LIST,      // an s32 that takes the values vals[0..nnames) (names[] theirs), stepping through them in order
} RowType;

typedef struct Row {
    u8 section;
    u8 type;
    u8 kind;     // OverlayKind
    const char *label, *help;
    size_t off;
    s32 lo, hi, step;
    const char *on, *off_word;
    const char *const *names;   // T_RANGE: the names of values lo, lo+1, .. (nnames of them; the rest are numbers)
    s32 nnames;
    const char *unit;
    const s32 *vals;            // T_LIST: the values
} Row;

#define OFF(f) offsetof(LocalSettings, f)
#define BOOLROW(sec, lab, f, help) { sec, T_BOOL, OVK_CYCLE, lab, help, OFF(f), 0, 0, 0, NULL, NULL, NULL, 0, NULL, NULL }
#define BOOLW(sec, lab, f, on, off, help) { sec, T_BOOL, OVK_CYCLE, lab, help, OFF(f), 0, 0, 0, on, off, NULL, 0, NULL, NULL }
#define PCTROW(sec, lab, f, help) { sec, T_PERCENT, OVK_CYCLE, lab, help, OFF(f), 0, 100, 5, NULL, NULL, NULL, 0, NULL, NULL }
#define RANGE(sec, lab, f, lo, hi, step, names, nnames, unit, help) { sec, T_RANGE, OVK_CYCLE, lab, help, OFF(f), lo, hi, step, NULL, NULL, names, nnames, unit, NULL }
#define SPECIAL(sec, lab, kind, help) { sec, T_SPECIAL, kind, lab, help, 0, 0, 0, 0, NULL, NULL, NULL, 0, NULL, NULL }
#define LIST(sec, lab, f, vals, names, n, help) { sec, T_LIST, OVK_CYCLE, lab, help, OFF(f), 0, 0, 0, NULL, NULL, names, n, NULL, vals }

static const char *const kDelayNames[] = { "AUTOMATIC" };
static const char *const kOffName[] = { "NONE" };
// The quality (perfgov.h): AUTO, or a tier; each knob AUTO or pinned.
static const s32 kQualityVals[] = { 0, 1, 2, 3 };
static const char *const kQualityNames[] = { "AUTO", "LOW", "MEDIUM", "HIGH" };
static const s32 kScaleVals[] = { 0, 50, 60, 75, 85, 100 };
static const char *const kScaleNames[] = { "AUTO", "50%", "60%", "75%", "85%", "100%" };
static const s32 kShadowVals[] = { 0, 1, 2, 3 };
static const char *const kShadowNames[] = { "AUTO", "OFF", "LOW", "HIGH" };
static const s32 kFpsVals[] = { 0, 1, 2, 3 };   // (LocalSettings.q_fps: a tick drawn every 1st, 2nd or 3rd)
static const char *const kFpsNames[] = { "AUTO", "60", "30", "20" };
static const s32 kAutoOffOnVals[] = { 0, 1, 2 };
static const char *const kAutoOffOnNames[] = { "AUTO", "OFF", "ON" };
static const char *const kXgSoundNames[] = { "ATTACKER'S GAME", "VICTIM'S GAME", "STAGE'S GAME" };   // (sm_xhit.h SM_XS_*)

static const Row kRows[] = {
    // VIDEO
    BOOLROW(OV_VIDEO, "FULLSCREEN", fullscreen, "THE WINDOW FILLS THE SCREEN"),
    BOOLROW(OV_VIDEO, "VSYNC", vsync, "WAIT FOR THE DISPLAY'S REFRESH: NO TEARING"),
    RANGE(OV_VIDEO, "FRAME PACING", pacing, 0, PACING_COUNT - 1, 1, kPacingNames, PACING_COUNT, NULL,
          "DISPLAY: A TICK PER REFRESH, LIKE A CONSOLE. TIMER: 60 A SECOND BY THE CLOCK, ANY DISPLAY"),
    BOOLROW(OV_VIDEO, "GPU SYNC", gpu_sync, "WAIT FOR EACH FRAME TO FINISH: LESS INPUT LAG"),
    BOOLROW(OV_VIDEO, "INTERPOLATE", interpolate, "SMOOTHER MOTION ON FAST DISPLAYS, UP TO A FRAME LATER"),
    BOOLROW(OV_VIDEO, "HUD", hud, "DAMAGE, STOCKS AND THE TIMER OVER A MATCH"),
    BOOLW(OV_VIDEO, "GRAPHICS", gfx_simple, "SIMPLE", "FULL",
          "SIMPLE: THE STAGE AS FLAT SHAPES, NO SHADOWS OR GLOW. FAR LESS FOR THE GPU: SLOW COMPUTERS, HIGH REFRESH RATES"),
    LIST(OV_VIDEO, "QUALITY", quality, kQualityVals, kQualityNames, 4,
         "AUTO: MEASURED ON THIS COMPUTER, THEN KEPT AT A STEADY 60 IN MATCHES. A TIER: ITS SETTINGS, NEVER CHANGED"),
    LIST(OV_VIDEO, "3D RESOLUTION", q_scale, kScaleVals, kScaleNames, 6, "THE MATCH'S STAGE AND FIGHTERS, DRAWN SMALLER AND SCALED UP (OPENGL ONLY)"),
    LIST(OV_VIDEO, "SHADOWS", q_shadows, kShadowVals, kShadowNames, 4, "THE FIGHTERS' SHADOWS ON THE STAGE (SSB64'S ARE ALWAYS DRAWN)"),
    LIST(OV_VIDEO, "BLOOM (ULTIMATE)", q_bloom, kAutoOffOnVals, kAutoOffOnNames, 3, "THE GLOW ON ULTIMATE'S STAGES"),
    LIST(OV_VIDEO, "FRAME RATE", q_fps, kFpsVals, kFpsNames, 4,
         "FRAMES DRAWN A SECOND IN A MATCH. THE GAME ALWAYS RUNS AT FULL SPEED: A SLOW COMPUTER DRAWS FEWER FRAMES"),
    LIST(OV_VIDEO, "SELECT SCREEN PREFETCH", q_prefetch, kAutoOffOnVals, kAutoOffOnNames, 3,
         "MAKE THE NEARBY FIGHTERS' MODELS AND PICTURES AHEAD (OFF: LESS WORK ON A SLOW COMPUTER)"),
    // (CHARACTER SELECT, css_layout, and PORTRAITS, css.portrait_game_art, are hidden since 2026-12-17: the default select screen
    // is the one to play on. Their settings.ini keys are still read and written.)
    // AUDIO
    BOOLW(OV_AUDIO, "SOUND", sound, "ON", "MUTED", "EVERYTHING ON OR OFF AT ONCE; THE VOLUMES ARE KEPT"),
    BOOLW(OV_AUDIO, "OUTPUT", audio_mono, "MONO", "STEREO", "MONO: LEFT AND RIGHT MIXED, THE SAME SOUND ON BOTH SIDES"),
    PCTROW(OV_AUDIO, "MASTER VOLUME", vol_master, "ALL OF THIS COMPUTER'S SOUND"),
    PCTROW(OV_AUDIO, "MUSIC", vol_music, "THE MENUS' AND STAGES' MUSIC"),
    PCTROW(OV_AUDIO, "EFFECTS", vol_sfx, "HITS, STEPS, ITEMS AND THE MENUS' SOUNDS"),
    PCTROW(OV_AUDIO, "VOICES", vol_voice, "THE FIGHTERS' VOICES AND THE ANNOUNCER"),
    RANGE(OV_AUDIO, "CROSS-GAME HIT SOUNDS", xg_hit_sound, 0, 2, 1, kXgSoundNames, 3, NULL,
          "IN A MATCH OF SEVERAL GAMES: WHOSE GAME A HIT'S SOUND COMES FROM (THE ATTACKER'S PLAYS ITS OWN MOVE'S SOUND)"),
    BOOLW(OV_AUDIO, "MENU SOUNDS", ui_sfx, "ON", "OFF", "THE HOME SCREEN'S BUTTON, BACK AND LOADING SOUNDS (WHEN THIS COMPUTER HAS THEM)"),
    // (CONTROLS, 2026-12-17: the ports' rows are gone, KEYBOARD WALK is a keyboard layout's WALK LEAN, BRAWL SHIELD the layouts'
    // Brawl TRIGGER SHIELD, GAMECUBE ADAPTER is under DEBUG)
    // NETWORK
    RANGE(OV_NETWORK, "INPUT DELAY", host_delay, 0, 8, 1, kDelayNames, 1, " FRAMES",
          "ROOMS YOU HOST START WITH IT; AUTOMATIC PICKS IT FROM THE ROUND TRIPS"),
    RANGE(OV_NETWORK, "DROP AFTER", host_drop_s, 5, 60, 5, NULL, 0, " S",
          "ROOMS YOU HOST: A PLAYER WHOSE INPUT STOPS IS DROPPED AFTER THIS LONG (THE PAUSE SCREEN COUNTS IT DOWN)"),
    RANGE(OV_NETWORK, "ROOM SIZE", room_players, 2, 4, 1, NULL, 0, " PLAYERS", "THE PLAYERS A ROOM YOU HOST TAKES"),
    RANGE(OV_NETWORK, "SPECTATORS", host_specs, 0, HOST_SPECS_MAX, 1, kOffName, 1, NULL, "THE WATCHERS A ROOM HOSTED ON THIS COMPUTER ADMITS"),
    SPECIAL(OV_NETWORK, "ROOM INPUT RULES", OVK_INRULE, "A LOCAL SESSION'S OR A ROOM YOU HOST'S: PER GAMEPLAY OPTION, THE PLAYERS, THE GAME OR A FORCED VALUE"),
    SPECIAL(OV_NETWORK, "UDP PORT", OVK_PORT, "WHERE A ROOM HOSTED HERE LISTENS (1024-65535; THE NEXT FREE ONE IF TAKEN)"),
    // FOLDERS
    SPECIAL(OV_FOLDERS, "GAMES", OVK_GAMES, "YOUR GAME FILES: DROP ONE ON THE WINDOW TO ADD IT"),
    SPECIAL(OV_FOLDERS, "THEMES FOLDER", OVK_THEMES_DIR, "YOUR OWN UI THEMES (EMPTY: THE DEFAULT, SHOWN FAINT); READ AT LAUNCH"),
    SPECIAL(OV_FOLDERS, "IMPORT CACHE", OVK_CACHE, "WHAT THE APP MAKES FROM YOUR GAME FILES (MODELS, SOUNDS, PICTURES)"),
    SPECIAL(OV_FOLDERS, "STORAGE", OVK_STORAGE, "THE CACHE'S SPACE PER GAME, THE PORTRAITS' SIZE, AND MAKING THEM AGAIN"),
    SPECIAL(OV_FOLDERS, "SETTINGS", OVK_SETTINGS_DIR, "THIS FILE'S FOLDER, AND THE CONTROLLER NAMES' LAYOUTS"),
    // DEBUG ($SM_SHELL_DEBUG)
    BOOLW(OV_DEBUG, "GAMECUBE ADAPTER", gc_direct, "READ DIRECTLY", "SYSTEM DRIVER",
          "DIRECT: EXACT ORIGINS AND THE TRIGGERS' CLICKS (FALLS BACK TO THE SYSTEM DRIVER BY ITSELF). SYSTEM: THE OS'S DRIVER"),
    BOOLROW(OV_DEBUG, "PADROUTER INPUT (PLAYTEST)", padrouter, "THE PAD ROUTER'S PORTS AS PADS (DOCS/PLAYTEST.MD)"),
    BOOLROW(OV_DEBUG, "DEBUG SHAPES (F4)", debug_shapes, "COLLISION SHAPES OVER THE MODELS"),
    BOOLROW(OV_DEBUG, "GAME CAMERA (F7)", game_camera, "THE GAME'S OWN MATCH CAMERA; OFF: THE DEBUG FRAMING"),
    RANGE(OV_DEBUG, "PORTRAIT EFFECT", portrait_effect, 0, PORTRAIT_EFFECT_COUNT - 1, 1, kPortraitEffectNames, PORTRAIT_EFFECT_COUNT, NULL, "THE SELECT SCREEN'S PORTRAIT TEST EFFECTS"),
    BOOLROW(OV_DEBUG, "SHOW STAGE LINES", layers.stage, "THE STAGE'S COLLISION LINES"),
    BOOLROW(OV_DEBUG, "SHOW LEDGES", layers.ledges, "THE LEDGES"),
    BOOLROW(OV_DEBUG, "SHOW SPAWN POINTS", layers.points, "THE SPAWN AND RESPAWN POINTS"),
    BOOLROW(OV_DEBUG, "SHOW BLAST ZONE", layers.blast, "THE BLAST ZONE'S RECTANGLE"),
    BOOLROW(OV_DEBUG, "SHOW CAMERA RECT", layers.camera_rect, "THE CAMERA'S LIMITS"),
    BOOLROW(OV_DEBUG, "SHOW DIAMONDS", layers.diamond, "THE FIGHTERS' ENVIRONMENT DIAMONDS"),
    BOOLROW(OV_DEBUG, "SHOW ROOT + FACING", layers.root, "EACH FIGHTER'S ROOT AND FACING"),
    BOOLROW(OV_DEBUG, "SHOW LEDGE PROBE", layers.cliffcatch, "THE LEDGE GRAB BOXES"),
    BOOLROW(OV_DEBUG, "SHOW FLOOR LINE", layers.floor_link, "THE FLOOR LINE EACH FIGHTER STANDS ON"),
    BOOLROW(OV_DEBUG, "SHOW SKELETON", layers.bones, "THE MODELS' BONES"),
    BOOLROW(OV_DEBUG, "SHOW HURTBOXES + SHIELD", layers.hurtboxes, "THE HURTBOXES AND SHIELDS"),
    BOOLROW(OV_DEBUG, "SHOW HITBOXES", layers.hitboxes, "THE HITBOXES"),
};
#define ROW_COUNT ((s32)(sizeof kRows / sizeof kRows[0]))

static s32 wrap(s32 v, s32 lo, s32 hi) { return v < lo ? hi : v > hi ? lo : v; }

s32 overlay_section_rows(s32 section, s32 *rows, s32 cap)
{
    s32 n = 0;
    for (s32 i = 0; i < ROW_COUNT && n < cap; i++)
        if (kRows[i].section == section) rows[n++] = i;
    return n;
}

OverlayKind overlay_kind(s32 row) { return row >= 0 && row < ROW_COUNT ? (OverlayKind)kRows[row].kind : OVK_CYCLE; }
const char *overlay_help(s32 row) { return row >= 0 && row < ROW_COUNT ? kRows[row].help : ""; }

void overlay_describe(const LocalSettings *s, s32 row, char *label, char *value, size_t n)
{
    label[0] = value[0] = 0;
    if (row < 0 || row >= ROW_COUNT) return;
    const Row *r = &kRows[row];
    snprintf(label, n, "%s", r->label);
    const void *f = (const u8 *)s + r->off;
    switch (r->type) {
    case T_BOOL: {
        const bool on = *(const bool *)f;
        snprintf(value, n, "%s", on ? (r->on ? r->on : "ON") : (r->off_word ? r->off_word : "OFF"));
        break;
    }
    case T_PERCENT: snprintf(value, n, "%d%%", (int)*(const s32 *)f); break;
    case T_RANGE: {
        const s32 v = *(const s32 *)f;
        if (r->names && v - r->lo >= 0 && v - r->lo < r->nnames) snprintf(value, n, "%s", r->names[v - r->lo]);
        else snprintf(value, n, "%d%s", (int)v, r->unit ? r->unit : "");
        if (r->unit && !strcmp(r->unit, " FRAMES") && v == 1) snprintf(value, n, "1 FRAME");
        break;
    }
    case T_LIST: {
        const s32 v = *(const s32 *)f;
        s32 k = 0;
        while (k < r->nnames && r->vals[k] != v) k++;
        snprintf(value, n, "%s", k < r->nnames ? r->names[k] : "?");
        if (v == 0 && r->off == OFF(quality)) {   // AUTO: the tier the probe chose
            snprintf(value, n, "AUTO: %s", kPerfTierNames[perfgov_tier(s)]);
        } else if (v == 0) {   // an automatic knob: where the menus' level has it
            const PerfKnobs kn = perfgov_knobs(s, -1);
            static const char *const kSh[] = { "OFF", "LOW", "HIGH" };
            if (r->off == OFF(q_scale)) snprintf(value, n, "AUTO (%d%%)", (int)kn.scale_pct);
            else if (r->off == OFF(q_shadows)) snprintf(value, n, "AUTO (%s)", kSh[kn.shadows < 0 || kn.shadows > 2 ? 2 : kn.shadows]);
            else if (r->off == OFF(q_bloom)) snprintf(value, n, "AUTO (%s)", kn.bloom ? "ON" : "OFF");
            else if (r->off == OFF(q_prefetch)) snprintf(value, n, "AUTO (%s)", kn.prefetch ? "ON" : "OFF");
            else if (r->off == OFF(q_fps)) snprintf(value, n, "AUTO (%d)", 60 / (kn.frame_div >= 1 && kn.frame_div <= 3 ? (int)kn.frame_div : 1));
        }
        break;
    }
    default: break;
    }
}

void overlay_change(Overlay *o, LocalSettings *s, s32 row, s32 d)
{
    if (row < 0 || row >= ROW_COUNT || !d) return;
    const Row *r = &kRows[row];
    void *f = (u8 *)s + r->off;
    switch (r->type) {
    case T_BOOL: *(bool *)f = !*(bool *)f; break;
    case T_PERCENT: {
        s32 *v = f;
        *v = *v + 5 * d < 0 ? 0 : *v + 5 * d > 100 ? 100 : *v + 5 * d;
        break;
    }
    case T_RANGE: {
        s32 *v = f;
        *v = wrap(*v + r->step * d, r->lo, r->hi);
        break;
    }
    case T_LIST: {
        s32 *v = f, k = 0;
        while (k < r->nnames && r->vals[k] != *v) k++;
        k = k >= r->nnames ? 0 : wrap(k + (d > 0 ? 1 : -1), 0, r->nnames - 1);
        *v = r->vals[k];
        break;
    }
    default: return;
    }
    o->dirty = true;
}
