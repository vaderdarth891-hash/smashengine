// settings.c — local settings persistence (see settings.h).
#include "settings.h"

#include "bakedart.h"   // PORTRAIT_STYLE_*
#include "bakeport.h"   // BAKE_LIGHT_*
#include "ctlprofile.h"   // CTL_WALK_*

#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const kPacingNames[PACING_COUNT] = { "DISPLAY", "TIMER" };
const char *const kKeyActionNames[KEY_ACTIONS] = { "STICK LEFT", "STICK RIGHT", "STICK DOWN", "STICK UP", "WALK", "A", "B", "JUMP (X)",
                                                   "SHIELD", "GRAB", "C LEFT", "C RIGHT", "C DOWN", "C UP", "START" };
const char *const kPadButtonNames[PAD_MAP_BUTTONS] = { "A", "B", "X", "Y", "Z", "L", "R", "START" };

// The keyboard halves' default keys (input.h's layout).
static const s32 kDefaultKeys[2][KEY_ACTIONS] = {
    { SDL_SCANCODE_A, SDL_SCANCODE_D, SDL_SCANCODE_S, SDL_SCANCODE_W, SDL_SCANCODE_LSHIFT, SDL_SCANCODE_J, SDL_SCANCODE_K,
      SDL_SCANCODE_SPACE, SDL_SCANCODE_L, SDL_SCANCODE_I, SDL_SCANCODE_F, SDL_SCANCODE_H, SDL_SCANCODE_G, SDL_SCANCODE_T,
      SDL_SCANCODE_TAB },
    { SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT, SDL_SCANCODE_DOWN, SDL_SCANCODE_UP, SDL_SCANCODE_RCTRL, SDL_SCANCODE_COMMA,
      SDL_SCANCODE_PERIOD, SDL_SCANCODE_RSHIFT, SDL_SCANCODE_SLASH, SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_KP_4,
      SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_5, SDL_SCANCODE_KP_8, SDL_SCANCODE_RETURN },
};

const s32 *settings_default_keys(s32 half) { return kDefaultKeys[half & 1]; }

LocalSettings settings_default(void)
{
    LocalSettings s;
    memset(&s, 0, sizeof s);
    for (int i = 0; i < LOCAL_PLAYERS; i++) {
        s.player[i].keys = i < 2 ? i : -1;
        s.player[i].pad = i;
    }
    s.walk_percent = 45;
    s.vsync = true;
    s.interpolate = false;
    s.pacing = PACING_DISPLAY;
    s.gpu_sync = true;
    s.gc_direct = true;
    s.version = SETTINGS_VERSION;
    s.hud = true;
    s.bloom = true;
    s.game_camera = true;
    s.layers = debug_layers_default();
    s.sound = true;
    s.normalize_music = true;
    s.ui_sfx = true;
    s.audio_mono = false;
    s.vol_master = 80;
    s.vol_sfx = 100;
    s.vol_voice = 100;
    s.vol_music = 70;
    s.model_cache_mb = 384;
    s.portrait_style = PORTRAIT_STYLE_BAKED;
    s.portrait_light = BAKE_LIGHT_APP_DEFAULT;
    s.portrait_size = (s32)BAKE_RES;
    s.prefetch = true;
    s.perf_tier = -1;
    for (int g = 0; g < PERF_GAMES; g++) s.perf_level[g] = -1;
    s.note_key = SDL_SCANCODE_GRAVE;
    memcpy(s.keys, kDefaultKeys, sizeof s.keys);
    for (int p = 0; p < PAD_SLOTS; p++)
        for (int b = 0; b < PAD_MAP_BUTTONS; b++) s.pad_map[p][b] = b;
    s.room_players = 2;
    s.host_specs = 4;
    s.host_port = HOST_PORT_DEFAULT;
    s.theme_repeat = true;   // (2026-12-20: a fresh settings file repeats the room's theme; a saved theme_repeat=0 stays)
    return s;
}

// One table drives both load and save, so a new setting cannot be saved but not loaded.
typedef struct Field { const char *key; int kind; size_t off; } Field; // kind 0 = s32, 1 = bool
#define FI(k, m) { k, 0, offsetof(LocalSettings, m) }
#define FB(k, m) { k, 1, offsetof(LocalSettings, m) }
static const Field kFields[] = {
    FB("vsync", vsync), FB("interpolate", interpolate), FB("hud", hud), FB("bloom", bloom), FB("night", night), FB("night_warned", night_warned), FB("theme_repeat", theme_repeat),FB("fullscreen", fullscreen), FB("debug_shapes", debug_shapes),
    FB("game_camera", game_camera), FB("stage_select_classic", sss_classic),
    FI("pacing", pacing), FB("gpu_sync", gpu_sync), FB("gc_direct", gc_direct), FB("padrouter", padrouter), FI("note_key", note_key), FI("version", version),
    FB("layer.stage", layers.stage), FB("layer.ledges", layers.ledges), FB("layer.points", layers.points),
    FB("layer.blast", layers.blast), FB("layer.camera_rect", layers.camera_rect), FB("layer.diamond", layers.diamond),
    FB("layer.root", layers.root), FB("layer.cliffcatch", layers.cliffcatch), FB("layer.floor_link", layers.floor_link),
    FB("layer.bones", layers.bones), FB("layer.hurtboxes", layers.hurtboxes), FB("layer.hitboxes", layers.hitboxes),
    FB("sound", sound), FI("vol.master", vol_master), FI("vol.sfx", vol_sfx), FI("vol.voice", vol_voice),
    FI("vol.music", vol_music), FB("ui_sfx", ui_sfx), FB("audio_mono", audio_mono), FI("xg_hit_sound", xg_hit_sound),
    FI("css.portrait_effect", portrait_effect), FB("css.portrait_game_art", portrait_game_art),
    FI("css.portrait_style", portrait_style), FI("css.portrait_light", portrait_light),
    FI("css.portrait_size", portrait_size), FI("css.portrait_size_from", portrait_size_from),
    FI("model_cache_mb", model_cache_mb), FB("prefetch", prefetch), FI("room_players", room_players),
    FI("host_specs", host_specs), FI("host_port", host_port), FI("host_delay", host_delay), FI("host_drop_s", host_drop_s),
    FI("quality", quality), FI("q.scale", q_scale), FI("q.shadows", q_shadows), FI("q.bloom", q_bloom), FI("q.prefetch", q_prefetch), FI("q.fps", q_fps),
    FB("gfx.simple", gfx_simple),
    FI("perf.tier", perf_tier), FI("perf.fill_x100", perf_fill_x100), FI("perf.submit_x100", perf_submit_x100),
};

// The arrays and strings, by generated key: keys.<half>.<action>, pad.<slot>.map.<button>,
// pad.<slot>.deadzone; join.recent.<i>.
static bool load_extra(LocalSettings *s, const char *key, const char *val)
{
    int a, b;
    char tail[8];
    if (ctlpos_load_kv(&s->names, key, val)) return true;
    if (!strcmp(key, "walk_percent")) {   // (before version 8: read for the move into names)
        s->walk_percent = atoi(val);
        return true;
    }
    if (sscanf(key, "keys.%d.%d%1s", &a, &b, tail) == 2 && a >= 0 && a < 2 && b >= 0 && b < KEY_ACTIONS) {
        s->keys[a][b] = atoi(val);
        return true;
    }
    if (sscanf(key, "pad.%d.map.%d%1s", &a, &b, tail) == 2 && a >= 0 && a < PAD_SLOTS && b >= 0 && b < PAD_MAP_BUTTONS) {
        s->pad_map[a][b] = atoi(val);
        return true;
    }
    if (sscanf(key, "pad.%d.deadzone%1s", &a, tail) == 1 && a >= 0 && a < PAD_SLOTS) {
        s->pad_deadzone[a] = atoi(val);
        return true;
    }
    if (sscanf(key, "theme.off.%d%1s", &a, tail) == 1 && a >= 0 && a < THEME_OFF_MAX) {
        snprintf(s->theme_off[a], THEME_OFF_LEN, "%s", val);
        s->theme_off[a][strcspn(s->theme_off[a], "\r\n")] = 0;
        return true;
    }
    if (!strcmp(key, "brawl_partial_shield")) {   // (before 2026-12-17: now the profiles' Brawl SHIELD; never written)
        s->brawl_click_migrate = atoi(val) == 0;
        return true;
    }
    if (!strcmp(key, "room_input_rule")) {
        snprintf(s->room_rule, sizeof s->room_rule, "%s", val);
        s->room_rule[strcspn(s->room_rule, "\r\n")] = 0;
        return true;
    }
    if (sscanf(key, "perf.level.%d%1s", &a, tail) == 1 && a >= 0 && a < PERF_GAMES) {
        s->perf_level[a] = atoi(val);
        return true;
    }
    if (sscanf(key, "perf.div.%d%1s", &a, tail) == 1 && a >= 0 && a < PERF_GAMES) {
        s->perf_div[a] = atoi(val);
        return true;
    }
    if (sscanf(key, "perf.futile.%d%1s", &a, tail) == 1 && a >= 0 && a < PERF_GAMES) {
        s->perf_futile[a] = atoi(val) & 7;
        return true;
    }
    if (!strcmp(key, "perf.gpu")) {
        snprintf(s->perf_gpu, sizeof s->perf_gpu, "%s", val);
        s->perf_gpu[strcspn(s->perf_gpu, "\r\n")] = 0;
        return true;
    }
    if (!strcmp(key, "gfx.gpu_lost")) {
        snprintf(s->gpu_lost, sizeof s->gpu_lost, "%s", val);
        s->gpu_lost[strcspn(s->gpu_lost, "\r\n")] = 0;
        return true;
    }
    if (!strcmp(key, "relay_players")) {   // (before 2026-12-26: room_players)
        s->room_players = atoi(val);
        return true;
    }
    if (!strcmp(key, "css_layout")) {
        s->css_merged = !strncmp(val, "merged", 6);
        return true;
    }
    char *dst = NULL;
    if (!strcmp(key, "themes_dir")) dst = s->themes_dir;
    else if (!strcmp(key, "theme")) dst = s->theme;
    else if (sscanf(key, "join.recent.%d%1s", &a, tail) == 1 && a >= 0 && a < JOIN_RECENT) dst = s->join_recent[a];
    if (!dst) return false;
    snprintf(dst, SETTINGS_STR, "%s", val);
    dst[strcspn(dst, "\r\n")] = 0;
    return true;
}

static void put_kv(void *user, const char *key, const char *val) { fprintf((FILE *)user, "%s=%s\n", key, val); }

static void save_extra(const LocalSettings *s, FILE *f)
{
    // (keys.H.A and walk_percent: read from files before version 8 only, a name's keyboard layout holds them now; pad.N.map.B /
    // pad.N.deadzone: before version 6 only, the controls profiles took them)
    ctlpos_save_each(&s->names, put_kv, f);
    fprintf(f, "themes_dir=%s\n", s->themes_dir);
    fprintf(f, "theme=%s\n", s->theme);
    fprintf(f, "room_input_rule=%s\n", s->room_rule);
    for (int a = 0; a < THEME_OFF_MAX; a++)
        if (s->theme_off[a][0]) fprintf(f, "theme.off.%d=%s\n", a, s->theme_off[a]);
    fprintf(f, "css_layout=%s\n", s->css_merged ? "merged" : "slices");
    fprintf(f, "perf.gpu=%s\n", s->perf_gpu);
    if (s->gpu_lost[0]) fprintf(f, "gfx.gpu_lost=%s\n", s->gpu_lost);
    for (int a = 0; a < PERF_GAMES; a++) fprintf(f, "perf.level.%d=%d\n", a, (int)s->perf_level[a]);
    for (int a = 0; a < PERF_GAMES; a++) fprintf(f, "perf.futile.%d=%d\n", a, (int)s->perf_futile[a]);
    for (int a = 0; a < PERF_GAMES; a++) fprintf(f, "perf.div.%d=%d\n", a, (int)s->perf_div[a]);
    for (int a = 0; a < JOIN_RECENT; a++) fprintf(f, "join.recent.%d=%s\n", a, s->join_recent[a]);
}

bool settings_theme_off(const LocalSettings *s, const char *name)
{
    for (int a = 0; a < THEME_OFF_MAX && name && name[0]; a++)
        if (!strcmp(s->theme_off[a], name)) return true;
    return false;
}

bool settings_theme_set_off(LocalSettings *s, const char *name, bool off)
{
    if (!name || !name[0]) return false;
    int free_at = -1;
    for (int a = 0; a < THEME_OFF_MAX; a++) {
        if (!strcmp(s->theme_off[a], name)) {
            if (!off) s->theme_off[a][0] = 0;
            return true;
        }
        if (!s->theme_off[a][0] && free_at < 0) free_at = a;
    }
    if (!off) return true;
    if (free_at < 0) return false;
    snprintf(s->theme_off[free_at], THEME_OFF_LEN, "%s", name);
    return true;
}

// `item` first in a recent list, the rest closed up behind it.
static void recent_push(char list[JOIN_RECENT][SETTINGS_STR], const char *item)
{
    char keep[SETTINGS_STR];
    snprintf(keep, sizeof keep, "%s", item);
    int w = JOIN_RECENT - 1;
    for (int i = 0; i < JOIN_RECENT - 1; i++)   // where it is now (or the last slot) closes up
        if (!strcmp(list[i], keep)) { w = i; break; }
    for (int i = w; i > 0; i--) memcpy(list[i], list[i - 1], SETTINGS_STR);
    snprintf(list[0], SETTINGS_STR, "%s", keep);
}

void settings_join_used(LocalSettings *s, const char *addr)
{
    if (addr && addr[0]) recent_push(s->join_recent, addr);
}

static char s_path[1024];

static const char *path(void)
{
    if (!s_path[0]) {
        // $SMASHENGINE_SETTINGS: another settings file (headless tests and agents never read or write the user's)
        const char *over = SDL_getenv("SMASHENGINE_SETTINGS");
        if (over && *over) {
            snprintf(s_path, sizeof s_path, "%s", over);
            return s_path;
        }
        char *dir = SDL_GetPrefPath("smashengine", "frontend");
        snprintf(s_path, sizeof s_path, "%ssettings.ini", dir ? dir : "");
        SDL_free(dir);
    }
    return s_path;
}

const char *settings_dir(char *out, size_t n)
{
    snprintf(out, n, "%s", path());
    char *slash = strrchr(out, '/');
#ifdef _WIN32
    char *bs = strrchr(out, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
#endif
    if (slash) *slash = 0;
    else snprintf(out, n, ".");
    return out;
}

const char *settings_load(LocalSettings *s)
{
    *s = settings_default();
    FILE *f = fopen(path(), "r");
    if (!f) return path();
    s->version = 1;   // a file without the key predates versions
    char line[4352];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        if (load_extra(s, line, eq + 1)) continue;
        for (int i = 0; i < SM_ARRAY_COUNT(kFields); i++) {
            if (strcmp(line, kFields[i].key)) continue;
            u8 *p = (u8 *)s + kFields[i].off;
            if (kFields[i].kind == 0) *(s32 *)p = (s32)atoi(eq + 1);
            else *(bool *)p = atoi(eq + 1) != 0;
        }
    }
    fclose(f);
    s32 *vol[] = { &s->vol_master, &s->vol_sfx, &s->vol_voice, &s->vol_music };
    for (int i = 0; i < 4; i++) *vol[i] = *vol[i] < 0 ? 0 : *vol[i] > 100 ? 100 : *vol[i];
    if (s->xg_hit_sound < 0 || s->xg_hit_sound > 2) s->xg_hit_sound = 0;
    if (s->version < 2) s->interpolate = false;   // the old default (on) adds up to a frame of lag
    if (s->version < 3) s->portrait_style = PORTRAIT_STYLE_BAKED, s->portrait_light = BAKE_LIGHT_DEFAULT;   // (the prototype's: official)
    if (s->version < 4 && s->portrait_light == BAKE_LIGHT_PORTRAIT) s->portrait_light = BAKE_LIGHT_GAME;   // (the studio rig: now game-lit)
    if (s->version < 5 && s->portrait_light == BAKE_LIGHT_GAME) s->portrait_light = BAKE_LIGHT_PORTRAIT;   // (and back: the user's default)
    const bool pre_profiles = s->version < 6;   // (the pad remaps are checked below, once sanitized)
    s->names_migrate = s->version < 8;
    if (s->version < 9 && !s->bloom && s->q_bloom == 0) s->q_bloom = 1;          // (the old BLOOM row's off: pinned off)
    if (s->version < 9 && !s->prefetch && s->q_prefetch == 0) s->q_prefetch = 1;  // (likewise the prefetch)
    s->bloom = true, s->prefetch = true;   // (the run's own; the q_ pins carry the player's choice from here)
    {   // (the streams' devices are fixed: an older file's p<n>.keys / p<n>.pad are not read)
        const LocalSettings d = settings_default();
        memcpy(s->player, d.player, sizeof s->player);
    }
    if (s->walk_percent < CTL_WALK_MIN || s->walk_percent > CTL_WALK_MAX) s->walk_percent = CTL_WALK_DEFAULT;
    s->version = SETTINGS_VERSION;
    if (s->pacing < 0 || s->pacing >= PACING_COUNT) s->pacing = PACING_DISPLAY;
    if (s->portrait_effect < 0 || s->portrait_effect >= PORTRAIT_EFFECT_COUNT) s->portrait_effect = 0;
    if (s->portrait_style < 0 || s->portrait_style >= PORTRAIT_STYLE_COUNT) s->portrait_style = PORTRAIT_STYLE_BAKED;
    if (s->portrait_light < 0 || s->portrait_light >= BAKE_LIGHT_COUNT) s->portrait_light = BAKE_LIGHT_APP_DEFAULT;
    if (bake_size_index((u32)s->portrait_size) < 0) s->portrait_size = (s32)BAKE_RES, s->portrait_size_from = 0;   // (not offered: LARGE)
    if (s->portrait_size_from == s->portrait_size || bake_size_index((u32)s->portrait_size_from) < 0) s->portrait_size_from = 0;
    for (int a = 0; a < 2; a++)
        for (int b = 0; b < KEY_ACTIONS; b++)
            if (s->keys[a][b] < 0 || s->keys[a][b] >= SDL_SCANCODE_COUNT) s->keys[a][b] = kDefaultKeys[a][b];
    for (int a = 0; a < PAD_SLOTS; a++) {
        for (int b = 0; b < PAD_MAP_BUTTONS; b++)
            if (s->pad_map[a][b] < -1 || s->pad_map[a][b] >= PAD_MAP_BUTTONS) s->pad_map[a][b] = b;
        if (s->pad_deadzone[a] < 0 || s->pad_deadzone[a] > 60) s->pad_deadzone[a] = 0;
        for (int b = 0; b < PAD_MAP_BUTTONS && pre_profiles; b++) s->ctl_migrate |= s->pad_map[a][b] != b;
        s->ctl_migrate |= pre_profiles && s->pad_deadzone[a] > 0;
    }
    if (!pre_profiles)   // (a newer file has none; a stray key is ignored)
        for (int a = 0; a < PAD_SLOTS; a++) {
            for (int b = 0; b < PAD_MAP_BUTTONS; b++) s->pad_map[a][b] = b;
            s->pad_deadzone[a] = 0;
        }
    if (s->room_players < 2 || s->room_players > 4) s->room_players = 2;
    if (s->host_specs < 0 || s->host_specs > HOST_SPECS_MAX) s->host_specs = 4;
    if (s->host_port < 1024 || s->host_port > 65535) s->host_port = HOST_PORT_DEFAULT;
    if (s->host_delay < 0 || s->host_delay > 8) s->host_delay = 0;
    if (s->host_drop_s < 2 || s->host_drop_s > 120) s->host_drop_s = 15;   // (netplay.h NETPLAY_DROP_S_MIN..MAX, NETPLAY_DROP_S)
    if (s->quality < 0 || s->quality > 3) s->quality = 0;
    if (s->q_scale != 0 && (s->q_scale < 25 || s->q_scale > 100)) s->q_scale = 0;
    if (s->q_shadows < 0 || s->q_shadows > 3) s->q_shadows = 0;
    if (s->q_bloom < 0 || s->q_bloom > 2) s->q_bloom = 0;
    if (s->q_prefetch < 0 || s->q_prefetch > 2) s->q_prefetch = 0;
    if (s->q_fps < 0 || s->q_fps > 3) s->q_fps = 0;
    if (s->perf_tier < -1 || s->perf_tier > 2) s->perf_tier = -1;
    for (int g = 0; g < PERF_GAMES; g++)
        if (s->perf_level[g] < -1 || s->perf_level[g] > 6) s->perf_level[g] = -1;
    for (int g = 0; g < PERF_GAMES; g++)
        if (s->perf_div[g] < 0 || s->perf_div[g] > 3) s->perf_div[g] = 0;
    return path();
}

bool settings_save(const LocalSettings *s)
{
    FILE *f = fopen(path(), "w");
    if (!f) return false;
    for (int i = 0; i < SM_ARRAY_COUNT(kFields); i++) {
        const u8 *p = (const u8 *)s + kFields[i].off;
        fprintf(f, "%s=%d\n", kFields[i].key, kFields[i].kind == 0 ? (int)*(const s32 *)p : (int)*(const bool *)p);
    }
    save_extra(s, f);
    fclose(f);
    return true;
}
