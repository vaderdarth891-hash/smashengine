// cssview.c — the character select as the app draws it (cssview.h). Ported from the former cssmock mockup
// mockup's main.c (research/ui/css_prototypes/README.md): its update and drawing, driven by the synced
// menus instead of its own input.
//
// The synced state says where everything is (ui/csslattice.h: the lattice, the placement for the joined
// players, each lens's centre and strength; ui/css.c: cursors, picks, locks, costumes, games). This file
// only animates towards it on the render clock:
//   - the grid in pixels, over the whole window (the bleed) and the flow's torus;
//   - fighters gliding to their new cells when a join re-places the roster (the cursor that hovers one
//     drawn riding along: the synced cursor already jumped);
//   - the lenses easing in, out and between cells (at rest they match the synced ones exactly);
//   - the waviness (travelling waves, jitter, the background's bright parts), the cursors nudged with it;
//   - the in/out flow transition, the hexagons popping in, the lock flash, the READY bar;
//   - portraits composited onto the background's palette (draw.c), the background itself (bg.c).
#include "sm_mii.h"
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>

#include "bakedart.h"
#include "bakeport.h"
#include "bakeseq.h"
#include "bg.h"
#ifdef SM_GPU
#include "bg_gpu.h"
#endif
#include "css_int.h"
#include "themelook.h"
#include "cssview.h"
#include "../csslayout.h"
#include "../flag.h"
#include "fsession.h"
#include "gfx_gl.h"
#ifdef SM_GPU
#include "cssgpu.h"
#endif
#include "mesh.h"
#include "models.h"
#include "../gameprep.h"
#include "backdrop_mask.h"
#include "themebd.h"
#include "tvfx.h"
#include "../backdrop_stagebg.h"
#include "sm_path.h"
#include "ui_render.h"
#include "video.h"
#include "weebart.h"

// stb_image's declarations; the implementation is models.c's.
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#include "stb_image.h"
#include "smimg.h"   // (the pictures loose or in a pack)
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const u32 kPlayerRGB[CSSV_NP] = { 0xe8413c, 0x3c78e8, 0xf0c030, 0x3cc060 };
#define SUBDIV_MAXV 96
// (the transition lengths, landing width, lens easing, cell gap, outlines, tint and name size: g_css_style)
CssStyle g_css_style = { 1.8F, 0.9F, 0.12F, 26.0F, 18.0F, 0.93F, 2.0F, 1.5F, 0.22F, 0.7F, 0.12F, 1.0F };


// The look (look.h; FRONTEND §3.13 "The look studio"): the file's (data/css/look.toml, --look FILE) or the look studio's
// working one, and this frame's resolution of it against the background and the style (what the drawing reads).
static CssLook s_look;     // what the select screen draws: the global look under the active theme's overrides, with the panel's edits
static CssLook s_lk;
static bool s_look_loaded;
static char s_look_path[1024];

void cssview_set_look_path(const char *path) { snprintf(s_look_path, sizeof s_look_path, "%s", path ? path : ""); }
const char *cssview_look_path(void)
{
    if (!s_look_path[0]) snprintf(s_look_path, sizeof s_look_path, "%s/css/look.toml", sm_data_dir());
    return s_look_path;
}
static void tl_ensure(void);
static void look_load(void) { tl_ensure(); }   // data/css/look.toml and style.txt under the theme's overrides (--look FILE: the global look's path)
void cssview_look_init(void)
{
    if (!s_look_loaded) look_load();
}
void cssview_set_look(const CssLook *l)
{
    if (!s_look_loaded) look_load();
    s_look = *l;
    game_look_set_current(&s_look.game);
}
void cssview_get_look(CssLook *l)
{
    if (!s_look_loaded) look_load();
    *l = s_look;
}
static void look_resolve(void);
void cssview_resolved_look(CssLook *out)
{
    look_resolve();
    *out = s_lk;
}

static void style_global_path(char *path, size_t n) { snprintf(path, n, "%s/css/style.txt", sm_data_dir()); }


// ---- per-theme overrides (themelook.h; FRONTEND 3.13 "Per-theme look") ----
//
// The global look and style, the active theme's overrides and the effective values (s_look, g_css_style) are themelook's.
// The panel edits the effective values and saves through it.
static ThemeLook s_tl;
static bool s_tl_init;
static void tl_ensure(void)
{
    if (s_tl_init) return;
    char sp[1024];
    style_global_path(sp, sizeof sp);
    themelook_init(&s_tl, cssview_look_path(), sp, &s_look, &g_css_style);
    s_tl_init = true;
    s_look_loaded = true;
    game_look_set_current(&s_look.game);   // (the game look: the match renderer's and the portraits')
}
static void tl_changed(void) { game_look_set_current(&s_look.game); }
void css_theme_look_set(const char *dir, const char *name)
{
    tl_ensure();
    if (!strcmp(dir ? dir : "", s_tl.dir)) return;
    themelook_set_theme(&s_tl, dir, name, &s_look, &g_css_style);
    tl_changed();
}
const char *cssview_theme_name(void) { return s_tl.name; }
const char *cssview_theme_dir(void) { return s_tl.dir; }
bool cssview_theme_look_marked(s32 k) { return themelook_look_marked(&s_tl, k); }
bool cssview_theme_style_marked(s32 i) { return themelook_style_marked(&s_tl, i); }
bool cssview_theme_look_differs(s32 k) { return themelook_look_differs(&s_tl, &s_look, k); }
bool cssview_theme_style_differs(s32 i) { return themelook_style_differs(&s_tl, &g_css_style, i); }
s32 cssview_style_key_index(const f32 *field)   // a CssStyle field of g_css_style -> its key index (-1)
{
    for (s32 i = 0; i < css_style_key_count(); i++)
        if (css_style_key_ptr(&g_css_style, i) == field) return i;
    return -1;
}
bool cssview_theme_save(s32 which, char *err, size_t en) { return tl_ensure(), themelook_save_theme(&s_tl, &s_look, &g_css_style, which, err, en); }
bool cssview_save_global(s32 which, char *err, size_t en) { return tl_ensure(), themelook_save_global(&s_tl, &s_look, &g_css_style, which, err, en); }
void cssview_theme_reset(s32 which) { tl_ensure(), themelook_reset(&s_tl, which, &s_look, &g_css_style), tl_changed(); }
void cssview_theme_reload(void) { tl_ensure(), themelook_reload(&s_tl, &s_look, &g_css_style), tl_changed(); }

typedef struct Player {
    bool active, locked;
    f32 cx, cy;              // the synced cursor (px)
    f32 px, py;              // where it shows: riding a glide, nudged by the grid's turbulence
    s32 slot, fighter;       // the hovered grid slot (-1: none); the locked cell
    s32 fighter1;            // Half n Half: the cell of the first fighter, locked while the second is picked (-1: none; the pair is fighter1 and fighter)
    f32 lx, ly, ld;          // the lens: its centre and strength, eased
    f32 lock_t;              // seconds since locking in
    u32 sel_seq;             // the lock-in's number (S.sel_next): the fighters are drawn in this order, the latest on top
    f32 pop_t;               // its hexagon's way in (0 away, 1 in place)
    f32 bx, bs;              // the wings layout's box: where its centre is (px) and how wide it is (0 away, 1 full; it grows from its middle)
} Player;

typedef struct DCell {
    s32 q, slot, fighter, n;
    bool hidden, moving;
    f32 wx, wy, sc, land;
    f32 hx, hy;   // its point before the lenses and the wave (the roster region's membership: draw_roster)
    f32 rot;
    f32 poly[2 * SUBDIV_MAXV];
} DCell;

static struct {
    bool ready, bg_ok;
    Params p;
    Grid g;
    Flow flow;
    Vor vor;
    Player pl[CSSV_NP];
    struct { f32 bx, bs; } tb[8];   // F3's test boxes (css_debug_extra_boxes): where each is and how wide
    u32 sel_next;                   // lock-ins counted (Player.sel_seq)
    bool flow_dirty;
    f32 u, tau;
    s32 tdir;
    f32 time, W, H;
    f32 *xy;
    s32 nxy;
    BgParams bg;
    char bg_name[256];
    char bg_want[256];
    bool bg_want_set;
    // what the grid was built for
    const SessionContent *content;
    u32 content_epoch;
    // the menus drawn (the last character select's, kept through the out transition)
    MenuState m;
    const SessionContent *mc;
    bool shown;              // drew last frame
    bool need_in, need_out;  // a transition to start
    bool img_want;           // css_bg_set_image: (re)load on the next frame
    uintptr_t img_tex;       // a GL texture name, or an SDL_GPUTexture* (gpu backend)
    GLuint img_prog;         // (gl) the cover program; gpu: img_prog is 1 once its program is built
    s32 img_w, img_h;
    Video *video;            // css_bg_set_video: a clip over the preset and the image
    uintptr_t vid_tex;
    u32 vid_w, vid_h, vid_serial;
    bool instant;            // transitions jump to their end

    u32 last_phase;
    u64 last_ns;
    f32 fpos[CSS_LAT_CELLS][2];
    bool fpos_ok;
    Models *models;
    f32 view_ms, bg_ms;
    u32 fbo;
    s32 body_font;
} S;

static f32 s_hold = -1.0F;   // >= 0: the in transition held there (screenshots)
static bool s_settle;        // transitions jump to their end (the look studio), the rest animates
static s32 s_style, s_light; // the portraits: official or baked (bakedart.h), the baked ones' light
static DCell s_cells[CSSV_MAXPTS];
static s32 s_ncells, s_cell_of_slot[CSSV_MAXPTS], s_draw_order[CSSV_MAXPTS];
static bool s_cells_rest;   // the cells are the grid's hexagons at rest (each poly 6 x sub vertices), not the flow's Voronoi cells
static bool s_names = true;   // the grid's character names on the cells, a ring round each (the pose studio toggles it: cssview_set_names)

static const char *s_win_req;   // theme.toml cell_window: the backdrop id shown through the grid's cells (css_bg_set_window), NULL none
static const char *s_bd_req;   // a game's own menu backdrop as the background (themebd.h: "melee_menu", "brawl_css"), its backdrop id
static bool s_flagbg, s_flag_req;   // the Flag theme: the menu's torn banner and insects as the background, the hexagons' outlines as wisps (css_bg_try "flag")
static bool s_behind;   // the last frame drew the grid behind the stage select (phase STAGE) or the loading screen
static f32 s_reveal = -1.0F;   // >= 0: the view is opening hex holes in its top layer (cssview_stencil)
static const UiDrawList *s_top, *s_below;
#define APPEAR_EMPTY_LAG_S 0.1F   // the empty hexes' stencil follows the characters' by this long
#define APPEAR_SPEED 1.8F   // the flow-in runs this much faster when the select screen appears over the menu / victory screen
static f32 s_appear = -1.0F;   // >= 0: the select screen is appearing through shrinking hex holes (cssview_appear)
static bool s_appear_was;      // the last frame drew the select screen appearing (its flow-in starts with the stencil)
// $SM_FLOW_DEBUG=1 (development, tools/flow_check.py): the view's background is covered pure black, so with the app's screens under the transitions
// drawn pure white (main.c flow_debug) a frame's black and white pixels say how much of it is the select screen and how much the screen
// it opens over or onto
static bool flow_debug(void)
{
    static s32 v = -1;
    if (v < 0) v = SDL_getenv("SM_FLOW_DEBUG") && SDL_getenv("SM_FLOW_DEBUG")[0] && SDL_getenv("SM_FLOW_DEBUG")[0] != '0';
    return v == 1;
}
static f32 clampf(f32 x, f32 a, f32 b) { return x < a ? a : x > b ? b : x; }
static void look_resolve(void)
{
    if (!s_look_loaded) look_load();
    css_look_resolve(&s_look, &S.bg, &g_css_style, &s_lk);
}
static f32 uu(void) { return S.H / CSSV_REF_H; }
static bool wave_on(void);
static void wave_warp(f32 x, f32 y, f32 *ox, f32 *oy);

static f32 fit_text(f32 h, f32 w, const char *s)
{
    const f32 tw = dr_text_w(h, s);
    return tw > w ? h * w / tw : h;
}
static u32 pal(const f32 *c, f32 a)
{
    return rgba((u32)(clampf(c[0], 0, 1) * 255.0F + 0.5F), (u32)(clampf(c[1], 0, 1) * 255.0F + 0.5F), (u32)(clampf(c[2], 0, 1) * 255.0F + 0.5F),
                (u32)(clampf(a, 0, 1) * 255.0F + 0.5F));
}
static u32 fg(f32 a) { return pal(S.bg.fg, a); }

static u32 franchise_color(s32 cell, u32 a)
{
    const CssLattice *L = &S.mc->css;
    s32 fr = L->franchise[cell];
    if (fr < 0) return hsv(0.6F, 0.08F, 0.45F, a);
    bool nin = L->nintendo[cell] != 0;
    return hsv((f32)fr * 0.618034F + 0.07F, nin ? 0.46F : 0.34F, nin ? 0.56F : 0.47F, a);
}

static u32 fighter_variant(s32 cell)
{
    u32 h = 2166136261u;
    for (const char *s = S.mc->cells[cell].label; *s; s++) h = (h ^ (u8)*s) * 16777619u;
    return h >> 7;
}

// ---- the grid: the synced lattice in pixels ----

s32 grid_at(const Grid *g, s32 i, s32 j)
{
    i -= g->i0, j -= g->j0;
    if (i < 0 || j < 0 || i >= g->ni || j >= g->nj) return -1;
    return g->lut[i + j * g->ni];
}

static void to_px(f32 ux, f32 uy, f32 *x, f32 *y)
{
    *x = (ux - S.g.ux0) * S.g.k, *y = (uy - S.g.uy0) * S.g.k;
}

static void place(u32 joined)
{
    Grid *g = &S.g;
    const CssLattice *L = &S.mc->css;
    g->joined = joined;
    for (s32 q = 0; q < g->n; q++) {
        Slot *sl = &g->s[q];
        sl->fighter = -1;
        sl->reserved = sl->owner >= 0 && (joined >> sl->owner & 1u);
    }
    for (s32 i = 0; i < CSS_LAT_CELLS; i++) g->slot_of[i] = -1;
    static s32 of_lat[CSS_LAT_SLOTS];
    for (s32 q = 0; q < CSS_LAT_SLOTS; q++) of_lat[q] = -1;
    for (s32 q = 0; q < g->n; q++)
        if (g->s[q].lat >= 0) of_lat[g->s[q].lat] = q;
    for (s32 i = 0; i < g->ncell; i++) {
        s32 ls = L->cell_slot[joined & (CSS_LAT_MASKS - 1)][i], q = ls >= 0 ? of_lat[ls] : -1;
        if (q < 0) continue;
        g->s[q].fighter = i, g->slot_of[i] = q;
    }
    for (s32 p = 0; p < CSSV_NP; p++)
        for (s32 k = 0; k < 7; k++) g->flower[p][k] = L->flower[p][k] >= 0 ? of_lat[L->flower[p][k]] : -1;
    // the slices layout's bands (FRONTEND §3.13): every lattice point in a game's columns, the bleed too
    const s32 mk = (s32)(joined & (CSS_LAT_MASKS - 1));
    for (s32 q = 0; q < g->n; q++) {
        Slot *sl = &g->s[q];
        sl->band = -1;
        if (!L->slices || sl->reserved) continue;
        s32 col = css_lat_column(L, sl->x / g->k + g->ux0, sl->y / g->k + g->uy0);
        for (s32 gg = 0; gg < CSS_LAT_GAMES; gg++)
            if (L->band[mk][gg][0] >= 0 && col >= L->band[mk][gg][0] && col <= L->band[mk][gg][1]) sl->band = gg;
    }
}

// A slice's colour (the slices layout): the game's own (css_game_accent, the games page's).
static u32 slice_color(s32 game, f32 a)
{
    f32 c[3];
    css_game_accent(game, c);
    return pal(c, a);
}

// The select screen's accent (the look's [colors]: a game's colour, a colour of its own, else the background preset's accent): the
// ready-to-fight bar, the TV, the Random button's "?" and stripes, the roster region's theme mode.
static const f32 *ui_accent(void)
{
    static f32 c[3];
    if (s_lk.accent_game > 0) return css_game_accent(s_lk.accent_game - 1, c), c;
    return s_lk.accent;
}

// The slices layout's labels: each game's name over its band, in the strip above the roster, with a rule
// across the band's width.
static void draw_slice_labels(void)
{
    const CssLattice *L = &S.mc->css;
    if (!L->slices || S.u <= 0.0F || L->tune.labels < 0.5F) return;   // (the tune's labels = 0: no strip)
    static const char *const kName[CSS_LAT_GAMES] = { "SMASH 64", "MELEE", "BRAWL", "SMASH 4", "ULTIMATE" };
    const s32 mk = (s32)(S.g.joined & (CSS_LAT_MASKS - 1));
    const f32 col = 0.5F * 1.7320508F * L->R * L->sx, u = uu(), a = clampf(S.u * 1.5F - 0.5F, 0.0F, 1.0F);
    const f32 yu = L->label_y;   // the label's middle (UI units: just above the roster's area, csslattice.c)
    dr_font(DR_FONT_TITLE);
    for (s32 gg = 0; gg < CSS_LAT_GAMES; gg++) {
        if (L->band[mk][gg][0] < 0) continue;
        // a bucket's centre line at the label's height: x cos + y sin = bucket * col
        f32 b0 = (f32)L->band[mk][gg][0] - 0.5F, b1 = (f32)L->band[mk][gg][1] + 0.5F;
        f32 x0u = (b0 * col - yu * L->ts) / L->tc, x1u = (b1 * col - yu * L->ts) / L->tc;
        f32 x0, x1, y;
        to_px(x0u, yu, &x0, &y);
        to_px(x1u, yu, &x1, &y);
        x0 = fmaxf(x0, 4.0F * u), x1 = fminf(x1, S.W - 4.0F * u);
        if (x1 - x0 < 8.0F * u) continue;
        const char *t = kName[gg];
        f32 h = fit_text(CSS_SLICE_HEAD * 0.4F * S.g.k, (x1 - x0) * 0.92F, t);
        dr_rect(x0 + 2.0F * u, y + 0.62F * h, x1 - x0 - 4.0F * u, 2.0F * u, slice_color(gg, 0.75F * a));
        dr_text_c((x0 + x1) * 0.5F, y - 0.55F * h, h, slice_color(gg, a), t);
    }
    dr_font(DR_FONT_UI);
}

static void rebuild(void)
{
    if (getenv("SM_CSS_TRACE")) SDL_Log("css rebuild: content %p size %.0fx%.0f", (void *)S.mc, (double)S.W, (double)S.H);
    Grid *g = &S.g;
    const CssLattice *L = &S.mc->css;
    free(g->lut);
    g->lut = NULL;
    f32 x0, y0, x1, y1;
    ui_render_visible((u32)S.W, (u32)S.H, &x0, &y0, &x1, &y1);
    g->k = S.W / (x1 - x0), g->ux0 = x0, g->uy0 = y0;
    g->W = S.W, g->H = S.H;
    g->R = L->R * g->k, g->th = L->tilt * (f32)M_PI / 180.0F, g->sx = L->sx, g->sy = L->sy;
    g->ax = L->ax * g->k, g->ay = L->ay * g->k, g->bx = L->bx * g->k, g->by = L->by * g->k;
    to_px(L->ox, L->oy, &g->ox, &g->oy);
    g->ncell = S.mc->ncells;
    const f32 R = g->R, W = S.W, H = S.H;
    // The torus: the window plus 2.5 cells, or for TRANS_SETTLE (whose characters wait off screen) a
    // band wide enough to hold them all with room to spare: 4m^2 + 2m(W + H) = 1.6 N hexes.
    f32 m = 2.5F * R;
    if (trans_offscreen(S.p.trans)) {
        f32 A = 1.6F * (f32)g->ncell * 2.598F * R * R, WH = W + H;
        f32 need = (-2.0F * WH + sqrtf(4.0F * WH * WH + 16.0F * A)) / 8.0F + 1.5F * R;
        m = need > m ? need : m;
    }
    g->X0 = -m, g->Y0 = -m, g->Lx = W + 2.0F * m, g->Ly = H + 2.0F * m;
    const s32 K = (s32)ceilf((g->Lx > g->Ly ? g->Lx : g->Ly) / R) + 4;
    g->i0 = -2 * K, g->j0 = -K, g->ni = 4 * K + 1, g->nj = 2 * K + 1;
    g->lut = malloc((size_t)g->ni * (size_t)g->nj * sizeof *g->lut);
    memset(g->lut, 0xff, (size_t)g->ni * (size_t)g->nj * sizeof *g->lut);
    g->n = 0;
    for (s32 j = -K; j <= K; j++)
        for (s32 i = -2 * K; i <= 2 * K; i++) {
            f32 x = g->ox + (f32)i * g->ax + (f32)j * g->bx, y = g->oy + (f32)i * g->ay + (f32)j * g->by;
            if (x < g->X0 || x >= g->X0 + g->Lx || y < g->Y0 || y >= g->Y0 + g->Ly || g->n >= CSSV_MAXPTS) continue;
            Slot *sl = &g->s[g->n];
            memset(sl, 0, sizeof *sl);
            sl->x = x, sl->y = y, sl->i = i, sl->j = j, sl->fighter = -1, sl->owner = -1;
            sl->lat = L->train ? -1 : css_lat_find(L, i, j);   // (the train layout's slots aren't lattice points: the grid is only the stencils')
            sl->full = sl->lat >= 0;
            if (sl->full) sl->owner = L->slot[sl->lat].owner;
            g->lut[(i - g->i0) + (j - g->j0) * g->ni] = g->n++;
        }
    place(css_joined_mask(&S.m));
    if (S.nxy < g->n) free(S.xy), S.xy = malloc((size_t)g->n * 2 * sizeof *S.xy), S.nxy = g->n;
    S.fpos_ok = false;
    s_ncells = 0;
    S.flow_dirty = true;
}

static void ensure_flow(void)
{
    if (!S.flow_dirty) return;
    if (getenv("SM_CSS_TRACE")) SDL_Log("css flow rebuilt at u %.3f tdir %d joined %x n %d", (double)S.u, (int)S.tdir, (unsigned)S.g.joined, (int)S.g.n);
    flow_build(&S.flow, &S.g, &S.p);
    S.flow_dirty = false;
}

// The transition's clock: tau runs linearly and the timeline position follows an ease-out (u = 1 -
// (1 - tau)^4 in, mirrored out). Starting mid-way (reversing) picks up at the tau for the current u.
static f32 trans_ease(f32 t)
{
    t = 1.0F - clampf(t, 0.0F, 1.0F);
    return 1.0F - t * t * t * t;
}
static void trans_start(s32 dir)
{
    ensure_flow();
    if (dir > 0 && S.u >= 1.0F) S.u = 0.0F;
    if (dir < 0 && S.u <= 0.0F) S.u = 1.0F;
    S.tau = dir > 0 ? 1.0F - powf(1.0F - S.u, 0.25F) : 1.0F - powf(S.u, 0.25F);
    S.tdir = dir;
}

// ---- update: towards the synced menus ----

static void update(f32 dt)
{
    const MenuState *m = &S.m;
    const SessionContent *c = S.mc;
    S.time += dt;
    if (S.tdir) {
        ensure_flow();
        static f32 slow = -1.0F;   // dev: $SM_CSS_TRANS_SLOW=N runs the in / out flow N times slower (frame sequences: $SM_SHOT_SEQ)
        if (slow < 0.0F) slow = SDL_getenv("SM_CSS_TRANS_SLOW") && atof(SDL_getenv("SM_CSS_TRANS_SLOW")) >= 1.0 ? (f32)atof(SDL_getenv("SM_CSS_TRANS_SLOW")) : 1.0F;
        if (s_hold < 0.0F) S.tau += dt / slow * (s_appear >= 0.0F && S.tdir > 0 ? APPEAR_SPEED : 1.0F) / fmaxf(S.tdir > 0 ? g_css_style.trans_in_s : g_css_style.trans_out_s, 0.05F);
        S.u = S.tdir > 0 ? trans_ease(S.tau) : 1.0F - trans_ease(S.tau);
        if (S.tau >= 1.0F && s_hold < 0.0F) S.u = S.tdir > 0 ? 1.0F : 0.0F, S.tdir = 0;
    }
    const bool rest = S.u >= 1.0F && !S.tdir;
    u32 mask = css_joined_mask(m);
    if (mask != S.g.joined) place(mask), S.flow_dirty = true;
    // fighters glide to their slots (a join or leave re-placed them)
    for (s32 f = 0; f < S.g.ncell; f++) {
        s32 q = S.g.slot_of[f];
        if (q < 0) continue;
        f32 tx = S.g.s[q].x, ty = S.g.s[q].y, k = clampf(dt * 7.0F, 0.0F, 1.0F);
        if (!S.fpos_ok || !rest) S.fpos[f][0] = tx, S.fpos[f][1] = ty;
        else S.fpos[f][0] += (tx - S.fpos[f][0]) * k, S.fpos[f][1] += (ty - S.fpos[f][1]) * k;
    }
    S.fpos_ok = true;
    for (s32 k = 0; k < 8 && c->css.wings; k++) {   // F3's test boxes grow and slide like the players'
        f32 hx, hy, hr, tx, ty;
        const bool on = css_wing_test_box(m, c, k, &hx, &hy, &hr);
        if (on) {
            to_px(hx, hy, &tx, &ty);
            if (S.tb[k].bs <= 0.0F || S.instant) S.tb[k].bx = tx;
            S.tb[k].bx += (tx - S.tb[k].bx) * clampf(dt * 12.0F, 0.0F, 1.0F);
        }
        S.tb[k].bs = clampf(S.tb[k].bs + (on ? dt : -dt) / 0.22F, 0.0F, 1.0F);
        if (S.instant) S.tb[k].bs = on ? 1.0F : 0.0F;
    }
    for (s32 i = 0; i < CSSV_NP; i++) {
        Player *pl = &S.pl[i];
        bool was = pl->locked;
        pl->active = m->active[i] != 0;
        pl->locked = pl->active && m->ready[i];
        if (pl->locked && !was) pl->lock_t = 0.0F, pl->sel_seq = ++S.sel_next;
        pl->lock_t += dt;
        pl->pop_t = clampf(pl->pop_t + (pl->active ? dt : -dt) / (S.bg.panel_pop > 0.05F ? S.bg.panel_pop : 0.05F), 0.0F, 1.0F);
        if (S.instant) pl->pop_t = pl->active ? 1.0F : 0.0F, pl->lock_t = 10.0F;
        if (c->css.wings) {   // its box: grows from its middle where the centred row will have it; the others slide along (they stack: a box still growing is pushed too)
            f32 hx, hy, hr, tx, ty;
            if (pl->active && css_panel_hex(m, c, i, &hx, &hy, &hr)) {
                to_px(hx, hy, &tx, &ty);
                if (pl->bs <= 0.0F || S.instant) pl->bx = tx;
                pl->bx += (tx - pl->bx) * clampf(dt * 12.0F, 0.0F, 1.0F);
            }
            pl->bs = clampf(pl->bs + (pl->active ? dt : -dt) / 0.22F, 0.0F, 1.0F);
            if (S.instant) pl->bs = pl->active ? 1.0F : 0.0F;
        }
        to_px(m->cursor_x[i], m->cursor_y[i], &pl->cx, &pl->cy);
        s32 pick = m->pick[i];
        pl->fighter = pick;
        pl->fighter1 = pl->active && m->hnh && css_hnh_second(m, i) && m->pick1[i] >= 0 && m->pick1[i] < c->ncells ? m->pick1[i] : -1;
        pl->slot = pl->active && !pl->locked && (m->hover >> i & 1u) && pick >= 0 && pick < c->ncells ? S.g.slot_of[pick] : -1;
        // the cursor rides its fighter's glide (the synced one is already at the new place)
        pl->px = pl->cx, pl->py = pl->cy;
        if (pl->slot >= 0 && rest) pl->px += S.fpos[pick][0] - S.g.s[pl->slot].x, pl->py += S.fpos[pick][1] - S.g.s[pl->slot].y;
        if (wave_on()) {   // the turbulence nudges the cursor as it moves the cells
            f32 wx, wy;
            wave_warp(pl->px, pl->py, &wx, &wy);
            pl->px += (wx - pl->px) * 0.85F, pl->py += (wy - pl->py) * 0.85F;
        }
        // The lens: the synced one's centre (the hovered cell, leaning at most a cell towards the cursor),
        // eased; on only at rest.
        f32 want = pl->active && rest && pl->slot >= 0 ? CSS_LENS_MAG - 1.0F : 0.0F;
        if (pl->slot >= 0) {
            f32 hx = S.fpos[pick][0], hy = S.fpos[pick][1];
            f32 lx = (pl->cx - S.g.s[pl->slot].x) * CSS_LENS_FOLLOW, ly = (pl->cy - S.g.s[pl->slot].y) * CSS_LENS_FOLLOW, l2 = lx * lx + ly * ly;
            if (l2 > S.g.R * S.g.R) lx *= S.g.R / sqrtf(l2), ly *= S.g.R / sqrtf(l2);
            f32 tx = hx + lx, ty = hy + ly, k = clampf(dt * g_css_style.lens_follow, 0.0F, 1.0F);
            if (pl->ld < 0.02F) pl->lx = tx, pl->ly = ty;
            pl->lx += (tx - pl->lx) * k, pl->ly += (ty - pl->ly) * k;
        }
        pl->ld += (want - pl->ld) * clampf(dt * g_css_style.lens_fade, 0.0F, 1.0F);
        if (S.instant) pl->ld = want;
    }
}

// ---- drawing (the mockup's) ----

static f32 ease_back(f32 t)
{
    const f32 c1 = 1.9F, c3 = c1 + 1.0F;
    return 1.0F + c3 * powf(t - 1.0F, 3.0F) + c1 * powf(t - 1.0F, 2.0F);
}

static f32 land_progress(s32 q, s32 f)
{
    (void)f;
    if (trans_offscreen(S.p.trans)) return 1.0F;
    if (S.u >= 1.0F) return 1.0F;
    if (S.u <= 0.0F) return 0.0F;
    f32 ul = S.flow.uland[q];
    if (ul < S.flow.u_ident) ul = S.flow.u_ident;
    return clampf((S.u - ul) / fmaxf(g_css_style.land_w, 0.01F), 0.0F, 1.0F);
}

static f32 poly_area(const f32 *xy, s32 n)
{
    f32 a = 0.0F;
    for (s32 i = 0, j = n - 1; i < n; j = i++) a += xy[2 * j] * xy[2 * i + 1] - xy[2 * i] * xy[2 * j + 1];
    return fabsf(a) * 0.5F;
}

static void inset(const f32 *xy, s32 n, f32 k, f32 *out, f32 *cx, f32 *cy)
{
    f32 mx = 0, my = 0;
    for (s32 i = 0; i < n; i++) mx += xy[2 * i], my += xy[2 * i + 1];
    mx /= (f32)n, my /= (f32)n;
    for (s32 i = 0; i < n; i++) out[2 * i] = mx + (xy[2 * i] - mx) * k, out[2 * i + 1] = my + (xy[2 * i + 1] - my) * k;
    if (cx) *cx = mx, *cy = my;
}

static int cmp_scale(const void *a, const void *b)
{
    const DCell *ca = &s_cells[*(const s32 *)a], *cb = &s_cells[*(const s32 *)b];
    f32 x = ca->sc + (ca->moving ? 10.0F : 0.0F), y = cb->sc + (cb->moving ? 10.0F : 0.0F);
    return (x > y) - (x < y);
}

// ---- the grid's waviness: a displacement field on the tessellation, after the lenses ----
static f32 vhash(s32 x, s32 y)
{
    u32 h = (u32)x * 374761393u + (u32)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (f32)(h & 0xffff) / 32767.5F - 1.0F;
}
static f32 vnoise2(f32 x, f32 y)
{
    s32 ix = (s32)floorf(x), iy = (s32)floorf(y);
    f32 fx = x - (f32)ix, fy = y - (f32)iy;
    fx = fx * fx * (3 - 2 * fx), fy = fy * fy * (3 - 2 * fy);
    f32 a = vhash(ix, iy) + (vhash(ix + 1, iy) - vhash(ix, iy)) * fx;
    f32 b = vhash(ix, iy + 1) + (vhash(ix + 1, iy + 1) - vhash(ix, iy + 1)) * fx;
    return a + (b - a) * fy;
}
static bool bright_on(void) { return S.bg.grid_bright_amp > 0.01F || fabsf(S.bg.grid_bright_push) > 0.01F; }
static bool wave_on(void) { return S.bg.grid_wave > 0.01F || S.bg.grid_jitter > 0.01F || (bright_on() && bg_brightness()); }

static f32 bright_at(const f32 *m, f32 x, f32 y)
{
    f32 fx = clampf(x / S.W * BG_LUM_W - 0.5F, 0.0F, BG_LUM_W - 1.001F), fy = clampf(y / S.H * BG_LUM_H - 0.5F, 0.0F, BG_LUM_H - 1.001F);
    s32 ix = (s32)fx, iy = (s32)fy;
    fx -= (f32)ix, fy -= (f32)iy;
    const f32 *r0 = m + iy * BG_LUM_W + ix, *r1 = r0 + BG_LUM_W;
    f32 l = (r0[0] + (r0[1] - r0[0]) * fx) * (1 - fy) + (r1[0] + (r1[1] - r1[0]) * fx) * fy;
    f32 t = S.bg.grid_bright_thresh;
    return clampf((l - t) / (1.0F - t + 1e-3F), 0.0F, 1.0F);
}
static void wave_warp(f32 x, f32 y, f32 *ox, f32 *oy)
{
    const BgParams *b = &S.bg;
    const f32 u = uu(), t = S.time;
    const f32 *m = bright_on() ? bg_brightness() : NULL;
    f32 dx = 0, dy = 0, B = m ? bright_at(m, x, y) : 0.0F;
    if (b->grid_wave > 0.01F) {
        static const f32 kAng[3] = { 0.35F, 2.4F, 4.3F };
        for (s32 i = 0; i < 3; i++) {
            f32 ca = cosf(kAng[i]), sa = sinf(kAng[i]), k = 6.2831853F / (b->grid_wavelen * u * (1.0F + 0.37F * (f32)i));
            f32 ph = k * (x * ca + y * sa) - t * b->grid_wave_speed * (1.0F + 0.23F * (f32)i) * 6.2831853F * 0.25F;
            f32 a = b->grid_wave * u * (i == 0 ? 1.0F : 0.55F);
            dx += -sa * a * sinf(ph), dy += ca * a * sinf(ph);
        }
    }
    if (b->grid_jitter > 0.01F) {
        f32 s = 1.0F / (b->grid_jitter_scale * u), d = t * b->grid_jitter_speed;
        dx += b->grid_jitter * u * vnoise2(x * s + d, y * s + 3.1F);
        dy += b->grid_jitter * u * vnoise2(x * s + 17.3F, y * s - d);
    }
    f32 k = 1.0F + b->grid_bright_amp * B;
    dx *= k, dy *= k;
    if (m && fabsf(b->grid_bright_push) > 0.01F) {
        f32 h = S.W / BG_LUM_W;
        f32 gx = (bright_at(m, x + h, y) - bright_at(m, x - h, y)) * 0.5F, gy = (bright_at(m, x, y + h) - bright_at(m, x, y - h)) * 0.5F;
        f32 g = sqrtf(gx * gx + gy * gy), cap = 0.35F;
        if (g > cap) gx *= cap / g, gy *= cap / g;
        dx -= b->grid_bright_push * u * gx / cap, dy -= b->grid_bright_push * u * gy / cap;
    }
    *ox = x + dx, *oy = y + dy;
}

// ---- the players' hexagons, parented to their flowers ----
static f32 smooth01(f32 x)
{
    x = clampf(x, 0.0F, 1.0F);
    return x * x * (3.0F - 2.0F * x);
}
// How much of the chrome (the players' hexagons, the rules bar and its banner) is on screen through the in / out flow: the
// hexagons drop away and the bar slides down in the flow's first part and come back in its last (1 at rest).
static f32 ui_k(void) { return S.u >= 1.0F ? 1.0F : smooth01(clampf(S.u * 1.6F, 0.0F, 1.0F)); }

static void slot_centre(s32 q, f32 *x, f32 *y)
{
    s32 c = S.u >= 1.0F && S.g.s[q].reserved ? s_cell_of_slot[q] : -1;
    if (c >= 0) *x = s_cells[c].wx, *y = s_cells[c].wy;
    else *x = S.g.s[q].x, *y = S.g.s[q].y;
}

static bool panel_poly(s32 i, f32 *v, f32 *pcx, f32 *pcy, f32 *prad)
{
    const Player *pl = &S.pl[i];
    const s32 *fl = S.g.flower[i];
    const CssLattice *Lc = &S.mc->css;
    const f32 pt = (Lc->wings ? 1.0F : pl->pop_t) * ui_k();   // (the flow takes them away and brings them back)
    if (pt <= 0.0F) return false;
    if (Lc->wings) {   // the wings layout: a rectangle (six corners, two of them mid-edge, so the hexagon's code serves) growing sideways from its middle
        const f32 sx = smooth01(pl->bs);   // (joining and leaving: the width; the flow to and from the stage select: the box rises from below and drops away)
        if (sx <= 0.001F || ui_k() <= 0.0F) return false;
        const f32 r0 = Lc->panel_r * S.g.k, hw = 0.9F * r0 * sx * (S.m.hnh ? CSS_HNH_BOX_K : 1.0F), hh = 0.9F * r0 * Lc->panel_k;   // (Half n Half: one and a half times as wide, two fighters)
        f32 cx, cy;
        to_px(Lc->panel[i][0], Lc->panel[i][1], &cx, &cy);
        cx = pl->bx;
        // (off the bottom: the box and the fighter standing up out of it, 2026-12-20 "need to go way lower to account for fighter 3d models
        // that stick above the box". The fighter's frame (draw_panel_hex: css_wing_frame's square, radius fr, its feet on the box's bottom)
        // grown by its live area's margin (CSS_LIVE_MARGIN of the frame's side, models_css_sequence_area) reaches at most about 3 fr above the
        // box's bottom; a half frame more for a fighter's player_zoom. The same curve, a longer way.)
        const f32 fr = 0.5F * css_wing_frame(Lc) * r0 / Lc->panel_r, reach = 3.5F * fr;
        const f32 from = S.H + fmaxf(hh, reach - hh);
        cy = from + (cy - from) * smooth01(clampf(ui_k() * 1.4F, 0.0F, 1.0F));
        const f32 rx[6] = { -1, 0, 1, 1, 0, -1 }, ry[6] = { -1, -1, -1, 1, 1, 1 };
        for (s32 j = 0; j < 6; j++) v[2 * j] = cx + rx[j] * hw, v[2 * j + 1] = cy + ry[j] * hh;
        *pcx = cx, *pcy = cy, *prad = r0;
        return true;
    }
    if (Lc->strip) {   // the slices layout: a hexagon in the bottom row, its corners along the lattice's neighbours
        static const s32 kDirS[6][2] = { { 1, 0 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { 0, -1 }, { 1, -1 } };
        const f32 tw = S.bg.panel_angle * (f32)M_PI / 180.0F, ct = cosf(tw), st = sinf(tw), pop = ease_back(pt);
        const f32 nd = sqrtf(S.g.ax * S.g.ax + S.g.ay * S.g.ay), k = Lc->panel_r * S.g.k / nd;
        f32 cx, cy;
        to_px(Lc->panel[i][0], Lc->panel[i][1], &cx, &cy);
        const f32 dy0 = S.H + 2.0F * Lc->panel_r * S.g.k + (cy - S.H - 2.0F * Lc->panel_r * S.g.k) * smooth01(pt * 1.4F);   // rising from below
        f32 rad = 0.0F;
        for (s32 j = 0; j < 6; j++) {
            f32 dx = ((f32)kDirS[j][0] * S.g.ax + (f32)kDirS[j][1] * S.g.bx) * k, dy = ((f32)kDirS[j][0] * S.g.ay + (f32)kDirS[j][1] * S.g.by) * k;
            v[2 * j] = cx + pop * (ct * dx - st * dy), v[2 * j + 1] = dy0 + pop * (st * dx + ct * dy);
            rad += sqrtf(dx * dx + dy * dy) * pop / 6.0F;
        }
        *pcx = cx, *pcy = dy0, *prad = rad;
        return true;
    }
    if (fl[0] < 0) return false;
    for (s32 k = 1; k < 7; k++)
        if (fl[k] < 0) return false;
    const f32 R = S.g.R, k = CSS_PANEL_SIZE / 1.7320508F, tw = S.bg.panel_angle * (f32)M_PI / 180.0F;
    const f32 ct = cosf(tw), st = sinf(tw), pop = ease_back(pt);
    f32 cx, cy;
    slot_centre(fl[0], &cx, &cy);
    f32 dx0 = -3.5F * R + (cx + 3.5F * R) * smooth01(pt * 1.4F);   // flying in from the left
    f32 rad = 0.0F;
    for (s32 j = 0; j < 6; j++) {
        f32 nx, ny;
        slot_centre(fl[j + 1], &nx, &ny);
        f32 dx = (nx - cx) * k, dy = (ny - cy) * k;
        v[2 * j] = dx0 + pop * (ct * dx - st * dy), v[2 * j + 1] = cy + pop * (st * dx + ct * dy);
        rad += sqrtf(dx * dx + dy * dy) * pop / 6.0F;
    }
    *pcx = dx0, *pcy = cy, *prad = rad;
    return true;
}

static void aspect_map(f32 x, f32 y, s32 dir, f32 *ox, f32 *oy)
{
    const Grid *g = &S.g;
    const f32 c = cosf(g->th), s = sinf(g->th), dx = x - g->ox, dy = y - g->oy;
    f32 lx = c * dx + s * dy, ly = -s * dx + c * dy;
    if (dir > 0) lx *= g->sx, ly *= g->sy;
    else lx /= g->sx, ly /= g->sy;
    *ox = g->ox + c * lx - s * ly, *oy = g->oy + s * lx + c * ly;
}

// The look's top padding (CssLook.top_pad): a cell's top half pulled in along its own up, so a hexagon point in its own frame (y
// down, before the rows' turn) at ly < 0 moves to ly x (1 - top_pad); turned with the rows, the padding is up and to the left.
static f32 pad_ly(f32 ly) { return ly < 0.0F ? ly * (1.0F - s_lk.top_pad) : ly; }

static void build_cells(const CssLens *L, s32 nl)
{
    const Grid *g = &S.g;
    const bool rest = S.u >= 1.0F || (S.u <= 0.0F && !trans_offscreen(S.p.trans));
    const f32 R = g->R;
    f32 hx[6], hy[6];
    for (s32 k = 0; k < 6; k++) {
        const f32 a = (f32)M_PI / 6.0F + (f32)k * (f32)M_PI / 3.0F, lx = R * g->sx * cosf(a), ly = pad_ly(R * g->sy * sinf(a));
        hx[k] = lx * cosf(g->th) - ly * sinf(g->th), hy[k] = lx * sinf(g->th) + ly * cosf(g->th);
    }
    const bool aspect = fabsf(g->sx - 1.0F) > 1e-4F;
    static f32 *s_xyu;
    static s32 s_nxyu;
    if (!rest) {
        ensure_flow();
        flow_sample(&S.flow, g, S.u, S.xy);
        if (aspect) {
            if (s_nxyu < g->n) free(s_xyu), s_xyu = malloc((size_t)g->n * 2 * sizeof *s_xyu), s_nxyu = g->n;
            f32 x0 = 1e30F, y0 = 1e30F, x1 = -1e30F, y1 = -1e30F;
            for (s32 k = 0; k < 4; k++) {
                f32 cx2, cy2;
                aspect_map(g->X0 + (k & 1 ? g->Lx : 0.0F), g->Y0 + (k & 2 ? g->Ly : 0.0F), -1, &cx2, &cy2);
                x0 = fminf(x0, cx2), y0 = fminf(y0, cy2), x1 = fmaxf(x1, cx2), y1 = fmaxf(y1, cy2);
            }
            for (s32 i = 0; i < g->n; i++) aspect_map(S.xy[2 * i], S.xy[2 * i + 1], -1, &s_xyu[2 * i], &s_xyu[2 * i + 1]);
            vor_build(&S.vor, s_xyu, g->n, x0, y0, x1 - x0, y1 - y0, R);
        } else {
            vor_build(&S.vor, S.xy, g->n, g->X0, g->Y0, g->Lx, g->Ly, R);
        }
    }
    for (s32 i = 0; i < g->n; i++) s_cell_of_slot[i] = -1;
    s_ncells = 0;
    s_cells_rest = rest;
    f32 raw[2 * 64];
    const bool wav = wave_on();
    const f32 rigid = clampf(S.bg.grid_rigid, 0.0F, 1.0F);
    for (s32 q = 0; q < g->n; q++) {
        f32 x = rest ? g->s[q].x : S.xy[2 * q], y = rest ? g->s[q].y : S.xy[2 * q + 1];
        if (rest && g->s[q].fighter >= 0 && S.fpos_ok) x = S.fpos[g->s[q].fighter][0], y = S.fpos[g->s[q].fighter][1];
        if (x < -2.0F * R || x > S.W + 2.0F * R || y < -2.0F * R || y > S.H + 2.0F * R) continue;
        s32 nv;
        if (rest) {
            nv = 6;
            for (s32 k = 0; k < 6; k++) raw[2 * k] = x + hx[k], raw[2 * k + 1] = y + hy[k];
        } else {
            nv = vor_cell(&S.vor, q, raw, 64);
            if (nv < 3) continue;
            if (aspect)
                for (s32 k = 0; k < nv; k++) aspect_map(raw[2 * k], raw[2 * k + 1], 1, &raw[2 * k], &raw[2 * k + 1]);
        }
        DCell *d = &s_cells[s_ncells];
        d->q = q;
        d->slot = rest ? q : S.u >= S.flow.u_ident || S.flow.fighter_of[q] >= 0 ? S.flow.home[q] : -1;
        d->fighter = d->slot >= 0 ? g->s[d->slot].fighter : -1;
        d->land = d->fighter >= 0 ? land_progress(q, d->fighter) : 0.0F;
        d->hidden = d->slot >= 0 && g->s[d->slot].reserved;
        d->moving = rest && d->fighter >= 0 && fabsf(x - g->s[q].x) + fabsf(y - g->s[q].y) > 1.0F;
        s32 sub = nl || (wav && rigid < 0.999F) ? SUBDIV_MAXV / nv : 1;
        if (sub > 4) sub = 4;
        d->n = 0;
        for (s32 k = 0; k < nv; k++) {
            f32 x0 = raw[2 * k], y0 = raw[2 * k + 1], x1 = raw[2 * ((k + 1) % nv)], y1 = raw[2 * ((k + 1) % nv) + 1];
            for (s32 s = 0; s < sub; s++) {
                d->poly[2 * d->n] = x0 + (x1 - x0) * (f32)s / (f32)sub, d->poly[2 * d->n + 1] = y0 + (y1 - y0) * (f32)s / (f32)sub, d->n++;
            }
        }
        d->wx = x, d->wy = y, d->hx = x, d->hy = y, d->sc = 1.0F, d->rot = g->th;
        if (nl) {
            // under the lenses the cell bends vertex by vertex (gapless: one map for every cell); its
            // centre and drawn size are the synced hover test's
            f32 k;
            css_lens_tile(L, nl, x, y, 0.5F * R, &d->wx, &d->wy, &k);
            for (s32 v = 0; v < d->n; v++) css_lens_warp(L, nl, d->poly[2 * v], d->poly[2 * v + 1], &d->poly[2 * v], &d->poly[2 * v + 1]);
            d->sc = k;
        }
        if (wav) {
            f32 cx = d->wx, cy = d->wy, ox, oy, e = 0.5F * R, ax, ay, bx, by, qx, qy, rx, ry;
            wave_warp(cx, cy, &ox, &oy);
            wave_warp(cx + e, cy, &ax, &ay), wave_warp(cx - e, cy, &bx, &by);
            wave_warp(cx, cy + e, &qx, &qy), wave_warp(cx, cy - e, &rx, &ry);
            f32 th = clampf(0.5F * (((ay - by) - (qx - rx)) / (2.0F * e)), -0.25F, 0.25F), ct = cosf(th), st = sinf(th);
            for (s32 k = 0; k < d->n; k++) {
                f32 vx = d->poly[2 * k], vy = d->poly[2 * k + 1], wx, wy;
                f32 rx2 = ox + ct * (vx - cx) - st * (vy - cy), ry2 = oy + st * (vx - cx) + ct * (vy - cy);
                if (rigid < 0.999F) wave_warp(vx, vy, &wx, &wy);
                else wx = rx2, wy = ry2;
                d->poly[2 * k] = wx + (rx2 - wx) * rigid, d->poly[2 * k + 1] = wy + (ry2 - wy) * rigid;
            }
            d->wx = ox, d->wy = oy, d->rot += th * rigid;
        }
        if (d->slot >= 0) s_cell_of_slot[d->slot] = s_ncells;
        s_draw_order[s_ncells] = s_ncells;
        s_ncells++;
    }
    qsort(s_draw_order, (size_t)s_ncells, sizeof *s_draw_order, cmp_scale);
    // the grid mask for the 3D backdrops (backdrop_mask.h): the cells holding a fighter, as drawn this frame, only while a backdrop asks
    if (bgmask_wanted()) {
        bgmask_begin(S.W, S.H);
        for (s32 c = 0; c < s_ncells; c++)
            if (s_cells[c].fighter >= 0 && !s_cells[c].hidden) bgmask_cell(s_cells[c].poly, s_cells[c].n);
        bgmask_end();
    }
}

static f32 cell_colour(const DCell *d)
{
    f32 c = clampf((d->sc - 1.0F) / 0.45F, 0.0F, 1.0F);
    for (s32 i = 0; i < CSSV_NP; i++) {
        const Player *pl = &S.pl[i];
        if (pl->active && ((pl->slot >= 0 && pl->slot == d->slot) || (pl->locked && pl->fighter == d->fighter) || (pl->fighter1 >= 0 && pl->fighter1 == d->fighter))) c = 1.0F;
    }
    return c;
}

static void composite_setup(void)
{
    // (the look's composite keys: unset, the background preset's comp_* and the palette's tritone, look.h)
    const f32 u = uu();
    DrComposite c = { s_lk.comp_rim, s_lk.grade, s_lk.duotone, s_lk.black, s_lk.white, s_lk.gamma, s_lk.brightness, s_lk.contrast,
                      s_lk.ishadow, s_lk.ishadow_size * u, s_lk.ishadow_tint, { 0 }, { 0 }, { 0 }, { 0 }, 0.0F, 0.0F, 0.0F, { 0 } };
    memcpy(c.dark, s_lk.tone_dark, sizeof c.dark), memcpy(c.mid, s_lk.tone_mid, sizeof c.mid), memcpy(c.bright_col, s_lk.tone_bright, sizeof c.bright_col);
    memcpy(c.ishadow_col, s_lk.ishadow_color, sizeof c.ishadow_col);
    c.shadow_size = s_lk.pop_shadow_size * u, c.shadow_dx = s_lk.pop_shadow_dx * u, c.shadow_dy = s_lk.pop_shadow_dy * u;
    memcpy(c.shadow_col, s_lk.pop_shadow_color, sizeof c.shadow_col);
    c.rim_px = s_lk.pop_rim_size * u, c.rim_col[3] = s_lk.pop_rim;
    if (css_look_is_set(&s_lk, css_look_find("tile", "pop_rim_color"))) memcpy(c.rim_col, s_lk.pop_rim_color, 3 * sizeof(f32));
    else c.rim_col[0] = c.rim_col[1] = c.rim_col[2] = 1.0F;   // (white unless the look names a colour)
    dr_composite(&c);
}

static s32 clip_convex(f32 *p, s32 n, const f32 *c, s32 m, s32 max)
{
    f32 cxm = 0, cym = 0;
    for (s32 k = 0; k < m; k++) cxm += c[2 * k] / (f32)m, cym += c[2 * k + 1] / (f32)m;
    static f32 tmp[2 * 256];
    for (s32 e = 0; e < m && n > 0; e++) {
        const f32 ax = c[2 * e], ay = c[2 * e + 1], bx = c[2 * ((e + 1) % m)], by = c[2 * ((e + 1) % m) + 1];
        const f32 side = (bx - ax) * (cym - ay) - (by - ay) * (cxm - ax);
        s32 o = 0;
        for (s32 i = 0; i < n; i++) {
            const f32 px = p[2 * i], py = p[2 * i + 1], qx = p[2 * ((i + 1) % n)], qy = p[2 * ((i + 1) % n) + 1];
            const f32 dp = ((bx - ax) * (py - ay) - (by - ay) * (px - ax)) * side, dq = ((bx - ax) * (qy - ay) - (by - ay) * (qx - ax)) * side;
            if (dp >= 0 && o < 255) tmp[2 * o] = px, tmp[2 * o + 1] = py, o++;
            if ((dp >= 0) != (dq >= 0) && o < 255) {
                const f32 t = dp / (dp - dq);
                tmp[2 * o] = px + (qx - px) * t, tmp[2 * o + 1] = py + (qy - py) * t, o++;
            }
        }
        n = o < max ? o : max;
        for (s32 i = 0; i < 2 * n; i++) p[i] = tmp[i];
    }
    return n;
}

// The name a cell shows: the costume's own (costname.h: Larry, Alph, Alex) of the first player locked on it, else hovering
// it, where that costume has one; else the cell's. A group's cell (FRONTEND §3.13 "Zones": the Pokemon Trainer's, Pyra's) keeps
// the group's name whatever body a player's zone picks (POKEMON TRAINER, PYRA/MYTHRA: fsession.c fighter_labels); the player's
// box names the body.
static const char *cell_label(s32 cell)
{
    for (s32 pass = 0; pass < 2; pass++)
        for (s32 i = 0; i < CSSV_NP && i < UI_MAX_PLAYERS; i++) {
            if (!S.pl[i].active || S.pl[i].fighter != cell || S.m.pick[i] != cell) continue;
            if (pass == 0 ? !S.pl[i].locked : (S.pl[i].locked || !(S.m.hover >> i & 1u))) continue;
            const s32 e = css_pick_entry(&S.m, S.mc, i);
            s16 forms[SESSION_CELL_FORMS];
            if (e >= 0 && session_cell_forms(S.mc, cell, S.mc->roster[e].game, forms) >= 2) return S.mc->cells[cell].label;
            if (e >= 0) return session_costume_label(S.mc, e, css_costume_index(&S.m, i));
        }
    return S.mc->cells[cell].label;
}

// The cell's name as a thin ring of letters round the top right of the portrait: a circle about the cell's centre just outside
// its hexagon, the letters upright on it (their tops outward) reading clockwise, the arc centred on the top right (48
// degrees above the horizontal). A long name is set smaller to fit the arc
// (at most 100 degrees); one that would be too small to read isn't drawn. The ring turns with the cell (ang).
static void cell_name(f32 cx, f32 cy, f32 Rs, f32 ang, f32 sx, f32 sy, const char *name, f32 alpha, bool art, s32 phase)
{
    // phase 0: the cut-out band alone (names_draw, before the rest), 1: the tinted band and the letters
    const bool cut = s_lk.backing_mode == 1 && dr_bg_full_ready();
    if (!s_lk.names || (phase == 0 && !cut)) return;
    dr_font_look(s_lk.name_font);
    const f32 rr = s_lk.name_radius * Rs * 0.5F * (sx + sy), spread = 0.16F, maxarc = 100.0F * (f32)M_PI / 180.0F;   // (the look's ring)
    f32 th = 0.14F * s_lk.name_size * Rs * fminf(sx, sy);
    char cs[2] = { 0, 0 };
    const size_t n = strlen(name);
    f32 adv[64];
    f32 total = 0.0F;
    if (n == 0 || n >= sizeof adv / sizeof adv[0]) {
        dr_font(DR_FONT_UI);
        return;
    }
    for (size_t i = 0; i < n; i++) cs[0] = name[i], adv[i] = dr_text_w(th, cs) + spread * th, total += adv[i];
    total -= spread * th;
    f32 k = 1.0F;
    if (total / rr > maxarc) k = maxarc * rr / total;   // (shrunk to the arc: the letters and their gaps with it)
    th *= k, total *= k;
    if (th < 4.0F * uu()) {
        dr_font(DR_FONT_UI);
        return;
    }
    const f32 ux = cosf(ang), uy = sinf(ang), nx = -uy, ny = ux;
    const f32 mid = -48.0F * (f32)M_PI / 180.0F;   // (the cell's own frame: y down, so -90 degrees is the top, 0 the right)
    f32 a0 = mid - 0.5F * total / rr, s0 = 0.0F;
    const u32 ink = pal(s_lk.name_color, s_lk.name_alpha * alpha);
    const f32 tint = s_lk.backing_mode == 1 ? s_lk.backing_tint : s_lk.backing;   // (the cut-out has its own tint: backing is the solid band's)
    if (tint > 0.0F || cut) {   // the look's band behind the name: its ring's slice from the letters' baseline (rr) to their tops (rr + th), padded
        const f32 pad = s_lk.backing_pad * th, r0 = fmaxf(0.0F, rr - pad), r1 = rr + th + pad, pa = pad / fmaxf(rr, 1e-3F);
        const f32 A0 = a0 - pa, A1 = a0 + total / rr + pa;
        const u32 bc = pal(s_lk.backing_color, tint * alpha);
        const s32 seg = 16;
        f32 px[2][2], qx[2][2];
        for (s32 i = 0; i <= seg; i++) {
            const f32 t = A0 + (A1 - A0) * (f32)i / (f32)seg, ct = cosf(t), st = sinf(t);
            for (s32 e = 0; e < 2; e++) {
                const f32 r = e ? r1 : r0, lx = r * ct, ly = r * st;
                qx[e][0] = cx + ux * lx + nx * ly, qx[e][1] = cy + uy * lx + ny * ly;
            }
            if (i && phase == 0) {   // (the stencil: the background through everything under the band; a quad a segment, sharing its points exactly)
                const f32 q[8] = { px[0][0], px[0][1], px[1][0], px[1][1], qx[1][0], qx[1][1], qx[0][0], qx[0][1] };
                dr_cutout_quad(q, 4, fminf(alpha, 1.0F));
            } else if (i && phase == 1 && tint > 0.0F) {   // (over the portraits, under the text: dr_flush's order)
                dr_tri_over(px[0][0], px[0][1], bc, px[1][0], px[1][1], bc, qx[1][0], qx[1][1], bc);
                dr_tri_over(px[0][0], px[0][1], bc, qx[1][0], qx[1][1], bc, qx[0][0], qx[0][1], bc);
            }
            memcpy(px, qx, sizeof px);
        }
    }
    if (phase == 0) {
        dr_font(DR_FONT_UI);
        return;
    }
    static const s8 kRing[8][2] = { { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 }, { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
    const s32 nring = s_lk.shadow_ring <= 0 ? 0 : s_lk.shadow_ring == 1 ? 4 : 8;
    for (size_t i = 0; i < n; i++) {
        const f32 w = adv[i] * k - spread * th;
        const f32 th_a = a0 + (s0 + 0.5F * w) / rr;                       // (the letter's middle on the ring)
        const f32 gx = cosf(th_a), gy = sinf(th_a);
        // the letter's own frame: along the ring's tangent (clockwise), its top outward; its origin is its top left
        const f32 tx = -gy, ty = gx;
        const f32 lx = (rr + th) * gx - tx * 0.5F * w, ly = (rr + th) * gy - ty * 0.5F * w;
        const f32 x = cx + ux * lx + nx * ly, y = cy + uy * lx + ny * ly;
        const f32 gang = ang + th_a + 0.5F * (f32)M_PI;
        cs[0] = name[i];
        if (cs[0] != ' ') {
            if (art) {   // over the art: a shadow in the paper colour (the look's: hard copies, a soft spread, dropped)
                const f32 o = fmaxf(1.0F, s_lk.shadow_offset * th), dx = s_lk.shadow_dx * th, dy = s_lk.shadow_dy * th;
                if (s_lk.shadow_blur > 0.0F) {   // soft: rings of eight copies out to the blur's spread, fading by the falloff's power
                    const s32 N = 4;
                    const f32 B = s_lk.shadow_blur * th;
                    dr_text_rot(x + dx, y + dy, th, pal(s_lk.shadow_color, s_lk.shadow_alpha * alpha * 0.5F), cs, gang);
                    for (s32 r = 1; r <= N; r++) {
                        const f32 rad = B * (f32)r / (f32)N, w = powf(1.0F - ((f32)r - 0.5F) / (f32)N, s_lk.shadow_falloff);
                        const u32 sc = pal(s_lk.shadow_color, s_lk.shadow_alpha * alpha * 0.3F * w);
                        for (s32 q = 0; q < 8; q++)
                            dr_text_rot(x + dx + (f32)kRing[q][0] * rad * (q < 4 ? 0.7071F : 1.0F), y + dy + (f32)kRing[q][1] * rad * (q < 4 ? 0.7071F : 1.0F), th, sc, cs, gang);
                    }
                }
                for (s32 q = 0; q < nring; q++)
                    dr_text_rot(x + dx + (f32)kRing[q][0] * o, y + dy + (f32)kRing[q][1] * o, th, pal(s_lk.shadow_color, s_lk.shadow_alpha * alpha), cs, gang);
            }
            dr_text_blend(s_lk.name_blend);
            dr_text_rot(x, y, th, ink, cs, gang);
            dr_text_blend(CSS_LOOK_BLEND_NORMAL);
        }
        s0 += adv[i] * k;
    }
    dr_font(DR_FONT_UI);
}

// The names are queued by the tiles and drawn once every cell and pop-out is (a name is above every fighter): names_draw, after the cells.
typedef struct NameQ { f32 cx, cy, Rs, ang, sx, sy, alpha; bool art; char name[64]; } NameQ;
static NameQ s_nameq[1024];
static s32 s_nname;
static void name_queue(f32 cx, f32 cy, f32 Rs, f32 ang, f32 sx, f32 sy, const char *name, f32 alpha, bool art)
{
    if (s_nname >= (s32)(sizeof s_nameq / sizeof s_nameq[0])) return;
    NameQ *q = &s_nameq[s_nname++];
    *q = (NameQ){ cx, cy, Rs, ang, sx, sy, alpha, art, { 0 } };
    snprintf(q->name, sizeof q->name, "%s", name ? name : "");
}
static void names_draw(void)
{
    if (s_nname > 0 && s_lk.names && s_lk.backing_mode == 1 && dr_bg_full_ready()) {   // the cut-outs first, in one go over what is drawn so far
        dr_cutout_begin();
        for (s32 i = 0; i < s_nname; i++) cell_name(s_nameq[i].cx, s_nameq[i].cy, s_nameq[i].Rs, s_nameq[i].ang, s_nameq[i].sx, s_nameq[i].sy, s_nameq[i].name, s_nameq[i].alpha, s_nameq[i].art, 0);
        dr_cutout_end();
    }
    for (s32 i = 0; i < s_nname; i++) cell_name(s_nameq[i].cx, s_nameq[i].cy, s_nameq[i].Rs, s_nameq[i].ang, s_nameq[i].sx, s_nameq[i].sy, s_nameq[i].name, s_nameq[i].alpha, s_nameq[i].art, 1);
    s_nname = 0;
}

// A roster entry's manifest id (data/css/portrait_bake.toml's tables).
static const char *fighter_id(const SessionFighter *f)
{
    const Manifest *mf = S.mc ? S.mc->manifest : NULL;
    if (mf && f->fighter >= 0 && f->fighter < mf->count) return mf->f[f->fighter].id;
    return NULL;
}

// The fighters whose motion's objects and effects are cut to the player's box (Steve's house, Sephiroth's flames): their scene fills the
// frame, so it is bounded; the others' (Wario's bike, Inkling's weapon, Ike's blade trails) draw past its edges.
static bool box_cuts_props(const char *id)
{
    static const char *const kBoxedProps[] = { "steve", "sephiroth" };
    if (SDL_getenv("SM_CSS_BOX_ALL")) return true;   // (A/B captures: the rule before 2026-12-17, every fighter's objects and effects cut)
    for (size_t i = 0; id && i < sizeof kBoxedProps / sizeof *kBoxedProps; i++)
        if (!strcmp(id, kBoxedProps[i])) return true;
    return false;
}

void cssview_set_portrait_style(s32 style, s32 light)
{
    s_style = style;
    s_light = light;
}

// The art a cell shows (models.h): its top game's cell art in the default costume, whoever hovers it (a player's
// own choice shows on their hexagon): the room theme's costume, approximated in 2D (models_theme_art), when the theme
// has [[costume]] rules, costume 0's meanwhile and without them. A baked portrait still being made: none, *wait (a
// neutral placeholder, never the official art it would replace a moment later).
static bool cell_art(s32 cell, DrTex *t, f32 *aspect, bool *dim, bool *wait)
{
    s32 who;
    u32 flags;
    s32 game = css_cell_top_game(&S.m, S.mc, cell, &who, &flags);
    *dim = false, *wait = false;
    if (game < 0 || (!S.models && gfx_backend_is_gl())) return false;   // (gpu: no models, the baked cells still show)
    s32 e = session_cell_entry(S.mc, cell, game);
    if (e < 0) return false;
    const SessionFighter *f = &S.mc->roster[e];
    *dim = !f->ok;
    ModelsTex mt;
    const s32 costume = 0;
    BakedTex bt;   // the baked portrait (the theme costume's recoloured exactly, per region), else the official art
    const s32 bs = s_style == PORTRAIT_STYLE_BAKED ? bakedart_cell(game, f->kind, costume, fighter_id(f), S.m.theme_costume != 0, &bt) : BAKEDART_NONE;
    if (bs == BAKEDART_READY) {
        *t = (DrTex){ bt.tex, false, bt.premul, 0.0F, { bt.cell[0], bt.cell[1], bt.cell[2], bt.cell[3] } };
        *aspect = (bt.cell[2] - bt.cell[0]) * (f32)bt.w / fmaxf((bt.cell[3] - bt.cell[1]) * (f32)bt.h, 1e-3F);
        return true;
    }
    if (bs == BAKEDART_WAIT) {
        *wait = true;
        return false;
    }
    if (S.models && S.m.theme_costume && models_theme_art(S.models, S.mc, game, f->kind, MODELS_ART_CELL, &mt)) {
        *t = (DrTex){ mt.tex, false, false, 0.0F, { 0, 0, 1, 1 } };
        *aspect = mt.h ? (f32)mt.w / (f32)mt.h : 1.0F;
        return true;
    }
    if (!models_cell_art(S.models, game, f->kind, costume, who >= 0, &mt)) return false;
    *t = (DrTex){ mt.tex, mt.array, mt.premul, mt.layer, { 0, 0, 1, 1 } };
    *aspect = mt.h ? (f32)mt.w / (f32)mt.h : 1.0F;
    return true;
}

// A cell's edge expansion (bakeport.h BakeSpec.expand: a head over the hexagon's top): the fighter's baked cell picture and the
// amounts its spec names per edge. False: none, or (ready) the portrait isn't ready (the cell as usual meanwhile).
static bool cell_expand(s32 cell, BakedTex *bt, f32 amt[6], bool ready)
{
    if (s_style != PORTRAIT_STYLE_BAKED || !S.mc || cell < 0) return false;
    s32 who;
    u32 flags;
    const s32 game = css_cell_top_game(&S.m, S.mc, cell, &who, &flags);
    if (game < 0) return false;
    const s32 e = session_cell_entry(S.mc, cell, game);
    if (e < 0) return false;
    const SessionFighter *f = &S.mc->roster[e];
    const char *id = fighter_id(f);
    BakeSpec sp;
    if (!id || !bakedart_spec(game, id, 0, &sp)) return false;
    if (!bake_spec_expands(&sp)) return false;
    memcpy(amt, sp.expand, sizeof sp.expand);
    return !ready || bakedart_cell(game, f->kind, 0, id, S.m.theme_costume != 0, bt) == BAKEDART_READY;   // (its picture holds the margin the edges reach into)
}

// A cell's pop-out (bakeport.h BakeSpec.popout): its baked cell (bt.pop the pop-out's picture, bt.cell the crop in both) when it has one.
static bool cell_pop(s32 cell, BakedTex *bt)
{
    if (s_style != PORTRAIT_STYLE_BAKED || !S.mc || cell < 0) return false;
    s32 who;
    u32 flags;
    const s32 game = css_cell_top_game(&S.m, S.mc, cell, &who, &flags);
    if (game < 0) return false;
    const s32 e = session_cell_entry(S.mc, cell, game);
    if (e < 0 || !S.mc->roster[e].ok) return false;
    const SessionFighter *f = &S.mc->roster[e];
    const char *id = fighter_id(f);
    return id && bakedart_cell(game, f->kind, 0, id, S.m.theme_costume != 0, bt) == BAKEDART_READY && bt->pop;
}

// The pop-out of a cell (after every cell, over its neighbours): its picture wherever it lies outside the cell's art polygon (clip, n
// points, convex), the picture's quad the cell's art's grown to the window (art: the crop's quad, centre and size; bt.cell its uv).
// The outside is cut in convex pieces that share their points exactly (bake_pop_pieces), so they and the art's own polygon meet
// with no crack, and only the pieces over what the pop-out covers (bt.pop_rect) are drawn; with open edges, so no inner shadow.
// The soft shadow of a picture standing over the cells beside it (the look's pop_shadow*): the picture's alpha blurred and dropped (the shader's
// shadow mode, one more draw of the same picture, no baked copy), over the same outside of the cell's polygon (clip, n points) as the picture
// itself, so none inside its own hexagon. keep: the picture's extent (the pop-out's rect), grown here by what the blur and the drop reach, which
// bounds the pieces (NULL: the whole rect); bound (nb points, convex): a shape the shadow stays inside (an expansion's hexagon).
static void pop_shadow(const DrTex *t, const f32 *clip, s32 n, const f32 rect[4], const f32 *keep, const f32 *bound, s32 nb, f32 alpha)
{
    enum { MAXP = 2 * SUBDIV_MAXV };
    if (s_lk.pop_shadow <= 0.0F || alpha <= 0.0F || n < 3 || n > MAXP) return;
    // the shadow's geometry reaches past the picture's rect by its blur, drop and contour (the shader reads 0 outside the art, so it
    // fades to nothing there instead of ending on the rect's straight edge): the pieces are cut from the rect grown by that much
    const f32 reach = (s_lk.pop_shadow_size + fmaxf(fabsf(s_lk.pop_shadow_dx), fabsf(s_lk.pop_shadow_dy)) + s_lk.pop_rim_size) * uu();
    const f32 gr[4] = { rect[0] - reach, rect[1] - reach, rect[2] + reach, rect[3] + reach };
    f32 kg[4] = { gr[0], gr[1], gr[2], gr[3] };
    if (keep) kg[0] = keep[0] - reach, kg[1] = keep[1] - reach, kg[2] = keep[2] + reach, kg[3] = keep[3] + reach;
    if (kg[2] <= kg[0] || kg[3] <= kg[1]) return;
    const f32 box[8] = { kg[0], kg[1], kg[2], kg[1], kg[2], kg[3], kg[0], kg[3] };
    static f32 pts[MAXP * 2 * BAKE_POP_PIECE_PTS];
    static s32 np[MAXP];
    const s32 m = bake_pop_pieces(clip, n, gr, kg, pts, np, MAXP);
    dr_portrait_shadow(true);
    for (s32 k = 0; k < m; k++) {
        f32 q[2 * 24];
        s32 c = np[k];
        memcpy(q, pts + 2 * BAKE_POP_PIECE_PTS * k, sizeof(f32) * 2 * (size_t)c);
        c = clip_convex(q, c, box, 4, 12);
        if (c >= 3 && bound) c = clip_convex(q, c, bound, nb, 12);
        if (c >= 3) dr_portrait(t, q, c, 0.5F * (rect[0] + rect[2]), 0.5F * (rect[1] + rect[3]), rect[2] - rect[0], rect[3] - rect[1], alpha * s_lk.pop_shadow, 1.0F);
    }
    dr_portrait_shadow(false);
}

static void draw_pop(const BakedTex *bt, const f32 *clip, s32 n, f32 cx, f32 cy, f32 w, f32 h, f32 alpha, f32 colour)
{
    enum { MAXP = 2 * SUBDIV_MAXV };
    if (n < 3 || n > MAXP) return;
    const f32 du = (bt->cell[2] - bt->cell[0]) / w, dv = (bt->cell[3] - bt->cell[1]) / h;
    if (du <= 0.0F || dv <= 0.0F) return;
    const f32 x0 = cx - 0.5F * w - bt->cell[0] / du, y0 = cy - 0.5F * h - bt->cell[1] / dv, x1 = x0 + 1.0F / du, y1 = y0 + 1.0F / dv;
    const f32 rect[4] = { x0, y0, x1, y1 };
    const f32 keep[4] = { x0 + bt->pop_rect[0] / du, y0 + bt->pop_rect[1] / dv, x0 + bt->pop_rect[2] / du, y0 + bt->pop_rect[3] / dv };
    const bool has_keep = bt->pop_rect[2] > bt->pop_rect[0] && bt->pop_rect[3] > bt->pop_rect[1];
    static f32 pts[MAXP * 2 * BAKE_POP_PIECE_PTS];
    static s32 np[MAXP];
    const s32 m = bake_pop_pieces(clip, n, rect, has_keep ? keep : NULL, pts, np, MAXP);
    const DrTex t = { bt->tex ? bt->pop : 0, false, bt->premul, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
    pop_shadow(&t, clip, n, rect, has_keep ? keep : NULL, NULL, 0, alpha);
    dr_portrait_open(true);
    for (s32 k = 0; k < m; k++) dr_portrait(&t, pts + 2 * BAKE_POP_PIECE_PTS * k, np[k], 0.5F * (x0 + x1), 0.5F * (y0 + y1), x1 - x0, y1 - y0, alpha, colour);
    dr_portrait_open(false);
}

// The border's colour (the look's, by default the background's fg).
static u32 border(f32 a) { return pal(s_lk.border_color, a * s_lk.border_alpha); }

// A glass sheen over a tile: white at its top edge (across the rows) fading out by its middle, over the art.
static void glass(const f32 *xy, s32 n, f32 rot, f32 amt)
{
    f32 cx = 0, cy = 0, ext = 1e-3F;
    for (s32 k = 0; k < n; k++) cx += xy[2 * k] / (f32)n, cy += xy[2 * k + 1] / (f32)n;
    const f32 nx = -sinf(rot), ny = cosf(rot);   // down, across the rows
    for (s32 k = 0; k < n; k++) ext = fmaxf(ext, fabsf((xy[2 * k] - cx) * nx + (xy[2 * k + 1] - cy) * ny));
    const u32 c0 = rgba(255, 255, 255, 0);
    for (s32 k = 0; k < n; k++) {
        const s32 j = (k + 1) % n;
        const f32 tk = ((xy[2 * k] - cx) * nx + (xy[2 * k + 1] - cy) * ny) / ext, tj = ((xy[2 * j] - cx) * nx + (xy[2 * j + 1] - cy) * ny) / ext;
        const u32 ck = rgba(255, 255, 255, (u32)(clampf(-tk, 0.0F, 1.0F) * amt * 150.0F + 0.5F));
        const u32 cj = rgba(255, 255, 255, (u32)(clampf(-tj, 0.0F, 1.0F) * amt * 150.0F + 0.5F));
        dr_tri_over(cx, cy, c0, xy[2 * k], xy[2 * k + 1], ck, xy[2 * j], xy[2 * j + 1], cj);
    }
}

// A cell's tile (the grid's, and the look studio's lineup): the slice's tint, the border, a fill under the art, the
// art composited (or the placeholder), the glass over it, the name. poly: its outline (n points); (wx, wy) its centre,
// rot its rows' angle, R its circumradius at rest, sc its lensed scale, (sx, sy) the lattice's stretch, L its landing
// (0..1), band its slice's game (-1 none), colour the duotone's way out (1: full colour).
typedef struct Tile { const f32 *poly; s32 n; f32 wx, wy, rot, R, sc, sx, sy, L, colour; s32 fighter, band; bool pop_only; } Tile;
static u32 disco_fill(s32 fighter);   // (the theme's disco tile: below)

static void draw_tile(const Tile *d)
{
    const f32 R = d->R, u = uu();
    f32 in[2 * SUBDIV_MAXV];
    inset(d->poly, d->n, s_lk.gap, in, NULL, NULL);
    const f32 L = d->L;
    if (d->pop_only) {   // the pop-out alone (draw_cells' second pass): the art's geometry as below, the picture past its polygon
        BakedTex pb;
        if (d->fighter < 0 || L <= 0.0F || !cell_pop(d->fighter, &pb)) return;
        f32 sc = d->sc;
        const f32 scale = ease_back(L);
        if (S.u < 1.0F) sc = fminf(sc, sqrtf(poly_area(d->poly, d->n) / (2.598F * R * R)));
        f32 clip[2 * SUBDIV_MAXV], hex[12];
        inset(d->poly, d->n, 0.9F, clip, NULL, NULL);
        for (s32 k = 0; k < 6; k++) {
            const f32 a = (f32)M_PI / 6.0F + (f32)k * (f32)M_PI / 3.0F, rr = 0.9F * R * sc * scale;
            const f32 lx = rr * d->sx * cosf(a), ly = pad_ly(rr * d->sy * sinf(a));
            hex[2 * k] = d->wx + lx * cosf(d->rot) - ly * sinf(d->rot), hex[2 * k + 1] = d->wy + lx * sinf(d->rot) + ly * cosf(d->rot);
        }
        const s32 nclip = clip_convex(clip, d->n, hex, 6, SUBDIV_MAXV);
        const f32 asp = (pb.cell[2] - pb.cell[0]) * (f32)pb.w / fmaxf((pb.cell[3] - pb.cell[1]) * (f32)pb.h, 1e-3F);
        f32 h = 1.9F * R * sc * scale * d->sy * s_lk.art_zoom, w = h * asp, wmin = 1.75F * R * sc * scale * d->sx * s_lk.art_zoom;
        if (w < wmin) h *= wmin / w, w = wmin;
        draw_pop(&pb, clip, nclip, d->wx, d->wy, w, h, 1.0F, d->colour);
        return;
    }
    if (d->band >= 0) dr_poly(in, d->n, slice_color(d->band, s_lk.slice_tint * fminf(S.u, 1.0F)));   // the slice's tint
    if (d->fighter < 0 || L <= 0.0F) {
        // a fighter's cell on its way (not landed): its name is there already, at the size it will have, masked and moved with the cell
        if (d->fighter >= 0 && s_names && d->n >= 3) name_queue(d->wx, d->wy, R * fminf(d->sc, sqrtf(poly_area(d->poly, d->n) / (2.598F * R * R))), d->rot, d->sx, d->sy, cell_label(d->fighter), 0.55F, false);
        if (!s_flagbg && poly_area(in, d->n) > 0.12F * R * R * d->sc * d->sc) dr_outline(in, d->n, s_lk.empty_outline_w * u, border(s_lk.outline_dim));   // (the Flag theme: a wisp, draw_cells)
        return;
    }
    if (s_lk.fill_alpha > 0.0F) dr_poly(in, d->n, pal(s_lk.fill_color, s_lk.fill_alpha));   // a fill under the art
    if (!d->pop_only && (disco_fill(d->fighter) >> 24)) dr_poly(in, d->n, disco_fill(d->fighter));   // (the theme's disco tile)
    f32 fill = clampf(L * 4.0F, 0.0F, 1.0F);
    u32 lit = border(s_lk.outline_lit);
    if (s_lk.outline_series > 0.0F && S.mc->css.franchise[d->fighter] >= 0)   // the series' tint (the look's opacity)
        lit = mixc(lit, with_alpha(mixc(franchise_color(d->fighter, 255), fg(1.0F), 0.35F), s_lk.outline_lit * s_lk.border_alpha),
                   s_lk.outline_series);
    if (!s_flagbg) dr_outline(in, d->n, s_lk.outline_w * u * d->sc, mixc(border(s_lk.outline_dim), lit, fill));
    f32 sc = d->sc, scale = ease_back(L), alpha = 1.0F;
    if (S.u < 1.0F) sc = fminf(sc, sqrtf(poly_area(d->poly, d->n) / (2.598F * R * R)));
    DrTex t;
    f32 asp;
    bool dim, wait;
    bool art = cell_art(d->fighter, &t, &asp, &dim, &wait);
    if (art) {
        f32 clip[2 * SUBDIV_MAXV];
        inset(d->poly, d->n, 0.9F, clip, NULL, NULL);
        f32 hex[12];
        for (s32 k = 0; k < 6; k++) {
            const f32 a = (f32)M_PI / 6.0F + (f32)k * (f32)M_PI / 3.0F, rr = 0.9F * R * sc * scale;
            const f32 lx = rr * d->sx * cosf(a), ly = pad_ly(rr * d->sy * sinf(a));
            hex[2 * k] = d->wx + lx * cosf(d->rot) - ly * sinf(d->rot), hex[2 * k + 1] = d->wy + lx * sinf(d->rot) + ly * cosf(d->rot);
        }
        s32 nclip = clip_convex(clip, d->n, hex, 6, SUBDIV_MAXV);
        // the art covers the hexagon (its framing is the game's cell's), keeping its proportions
        f32 h = 1.9F * R * sc * scale * d->sy * s_lk.art_zoom, w = h * asp, wmin = 1.75F * R * sc * scale * d->sx * s_lk.art_zoom;
        if (w < wmin) h *= wmin / w, w = wmin;
        BakedTex xb;
        f32 xamt[6];
        if (!dim && cell_expand(d->fighter, &xb, xamt, true)) {
            // the edge expansion: the art over a hexagon with those edges pushed out, from the full portrait's crop grown the same way
            // (the picture is not turned: its up is the screen's)
            const f32 rr = 0.9F * R * sc * scale, cr = cosf(d->rot), sr = sinf(d->rot);
            f32 vtx[6][2];
            for (s32 k = 0; k < 6; k++) {
                const f32 a = (f32)M_PI / 6.0F + (f32)k * (f32)M_PI / 3.0F, lx = rr * d->sx * cosf(a), ly = pad_ly(rr * d->sy * sinf(a));
                vtx[k][0] = lx * cr - ly * sr, vtx[k][1] = lx * sr + ly * cr;
            }
            BakeExpand ex;
            bake_expand_geom(vtx, xamt, 1.8F * rr, &ex);   // (a hexagon's height is 1.73 of its radius)
            f32 hx[12];
            for (s32 k = 0; k < 12; k += 2) hx[k] = d->wx + ex.hex[k], hx[k + 1] = d->wy + ex.hex[k + 1];
            // the crop in the full portrait, grown by what the edges need on each side, kept inside the picture
            f32 u0 = xb.cell[0], v0 = xb.cell[1], u1 = xb.cell[2], v1 = xb.cell[3];
            const f32 asp2 = (u1 - u0) * (f32)xb.w / fmaxf((v1 - v0) * (f32)xb.h, 1e-3F);
            f32 h2 = 1.9F * R * sc * scale * d->sy * s_lk.art_zoom, w2 = h2 * asp2, wmin2 = 1.75F * R * sc * scale * d->sx * s_lk.art_zoom;
            if (w2 < wmin2) h2 *= wmin2 / w2, w2 = wmin2;
            const f32 du = (u1 - u0) / w2, dv = (v1 - v0) / h2;
            f32 x0 = d->wx - 0.5F * w2, x1 = d->wx + 0.5F * w2, y0 = d->wy - 0.5F * h2, y1 = d->wy + 0.5F * h2;
            const f32 nu0 = fmaxf(0.0F, u0 - ex.grow[0] * du), nv0 = fmaxf(0.0F, v0 - ex.grow[1] * dv);
            const f32 nu1 = fminf(1.0F, u1 + ex.grow[2] * du), nv1 = fminf(1.0F, v1 + ex.grow[3] * dv);
            x0 -= (u0 - nu0) / du, x1 += (nu1 - u1) / du, y0 -= (v0 - nv0) / dv, y1 += (nv1 - v1) / dv;
            DrTex t2 = { xb.tex, false, xb.premul, 0.0F, { nu0, nv0, nu1, nv1 } };
            if (s_lk.pop_shadow > 0.0F) {   // (the same shadow on the neighbours: outside the cell's own polygon and inside the expanded hexagon, where the art is cut:
                // past it the art isn't drawn, and the contour's solid silhouette would show in its place)
                const f32 rect[4] = { x0, y0, x1, y1 };
                pop_shadow(&t2, clip, nclip, rect, NULL, hx, 6, scale);
            }
            dr_portrait(&t2, hx, 6, 0.5F * (x0 + x1), 0.5F * (y0 + y1), x1 - x0, y1 - y0, alpha, d->colour);
            if (s_lk.glass > 0.0F) glass(clip, nclip, d->rot, s_lk.glass);
        } else {
            dr_portrait(&t, clip, nclip, d->wx, d->wy, w, h, alpha * (dim ? 0.45F : 1.0F), dim ? 0.0F : d->colour);
            if (s_lk.glass > 0.0F) glass(clip, nclip, d->rot, s_lk.glass);
        }
    } else if (!wait) {   // (a baked portrait on its way: the tile's fill alone meanwhile)
        dr_figure(d->wx, d->wy - 0.58F * R * sc * scale, 0.9F * R * sc * scale, fg(0.27F * alpha), fighter_variant(d->fighter));
    }
    if (s_names) name_queue(d->wx, d->wy, R * sc, d->rot, d->sx, d->sy, cell_label(d->fighter), dim ? 0.55F : alpha, art || wait);
}

static void draw_players(bool rings);

static void draw_cells(void)
{
    dr_outline_fade(s_lk.outline_fade);   // (the look's fade of the grid's outlines toward the cells' top; not the hovered and locked ones' glows)
    for (s32 pass = 0; pass < 3; pass++) {   // (a cell with an edge expansion over its neighbours: after them; a pop-out after those)
        // the players' selection hexagons (ring, glow, lock flash) lie over every cell's body and expansion but under the pop-outs and
        // the names, so a head, a wing or a name stays readable over the ring (the cursors and badges come last: draw_players' tokens)
        if (pass == 2 && !(s_behind && !S.tdir)) {
            dr_outline_fade(0.0F);
            draw_players(true);
            dr_outline_fade(s_lk.outline_fade);
        }
        for (s32 c = 0; c < s_ncells; c++) {
            const DCell *d = &s_cells[s_draw_order[c]];
            if (d->hidden) continue;
            BakedTex xb;
            f32 xa[6];
            const bool ex = d->fighter >= 0 && cell_expand(d->fighter, &xb, xa, false), pop = !ex && pass == 2 && d->fighter >= 0 && cell_pop(d->fighter, &xb);
            if (pass == 2 ? !pop : ex != (pass == 1)) continue;
            const Tile t = { d->poly, d->n, d->wx, d->wy, d->rot, S.g.R, d->sc, S.g.sx, S.g.sy, d->land, d->fighter >= 0 ? cell_colour(d) : 0.0F,
                             d->fighter, d->slot >= 0 ? S.g.s[d->slot].band : -1, pop };
            draw_tile(&t);
        }
    }
    dr_outline_fade(0.0F);
    names_draw();   // (above every cell, pop-out and shadow)
    if (!s_flagbg) return;
    // the Flag theme: every hexagon's outline drawn as the menu's buttons are (flag.c: strands that weave and part, fray, insects),
    // the hovered and locked ones lit, the empty slots dim
    dr_flush();
    const f32 vis[4] = { S.g.ux0, S.g.uy0, S.g.ux0 + S.W / S.g.k, S.g.uy0 + S.H / S.g.k };
    flag_wisp_begin(vis, (u32)S.W, (u32)S.H);
    for (s32 c = 0; c < s_ncells; c++) {
        const DCell *d = &s_cells[s_draw_order[c]];
        if (d->hidden || d->n < 3 || d->n > 64) continue;
        f32 minx = 1e30F, maxx = -1e30F, miny = 1e30F, maxy = -1e30F;
        for (s32 k = 0; k < d->n; k++)
            minx = fminf(minx, d->poly[2 * k]), maxx = fmaxf(maxx, d->poly[2 * k]), miny = fminf(miny, d->poly[2 * k + 1]), maxy = fmaxf(maxy, d->poly[2 * k + 1]);
        if (maxx < 0.0F || minx > S.W || maxy < 0.0F || miny > S.H) continue;
        f32 in[2 * SUBDIV_MAXV], ui[2 * SUBDIV_MAXV];
        inset(d->poly, d->n, s_lk.gap, in, NULL, NULL);
        if (d->fighter < 0 && poly_area(in, d->n) <= 0.12F * S.g.R * S.g.R * d->sc * d->sc) continue;
        for (s32 k = 0; k < d->n; k++) ui[2 * k] = in[2 * k] / S.g.k + S.g.ux0, ui[2 * k + 1] = in[2 * k + 1] / S.g.k + S.g.uy0;
        s32 state = d->fighter < 0 ? 2 : 0;
        for (s32 i = 0; i < CSSV_NP; i++) {
            const Player *pl = &S.pl[i];
            if (d->fighter >= 0 && pl->active && ((pl->fighter == d->fighter && (pl->locked || pl->slot >= 0)) || (pl->fighter1 >= 0 && pl->fighter1 == d->fighter))) state = 1;
        }
        flag_wisp_poly(ui, d->n, state, (u32)(d->fighter >= 0 ? d->fighter + 1 : 5000 + s_draw_order[c]), S.time);
    }
#ifdef SM_GPU
    cg_canvas_pass(false, 0, 0, 0);   // (the wisps draw into the open canvas pass)
#endif
    flag_wisp_end();
#ifdef SM_GPU
    cg_pass_end();   // (a pass of its own: what draws next binds its own state again)
    cg_canvas_pass(false, 0, 0, 0);
#endif
}

// A hovered cell of a game whose grid is still being made (gameprep.h: it can't be picked until it is): dimmed, and "PREPARING BRAWL 42%"
// across it, in the hovering player's colour.
static void draw_preparing(void)
{
    static const char *const kName[5] = { "SSB64", "MELEE", "BRAWL", "SMASH 4", "ULTIMATE" };
    const f32 u = uu();
    for (s32 i = 0; i < CSSV_NP; i++) {
        const Player *pl = &S.pl[i];
        if (!pl->active || pl->locked || pl->slot < 0 || s_cell_of_slot[pl->slot] < 0) continue;
        const s32 g = S.m.game[i];
        if (g < 0 || g > 4 || gameprep_ready(g)) continue;
        const DCell *d = &s_cells[s_cell_of_slot[pl->slot]];
        f32 in[2 * SUBDIV_MAXV];
        inset(d->poly, d->n, 0.95F, in, NULL, NULL);
        dr_poly(in, d->n, rgba(0, 0, 0, 150));
        char t[40];
        const f32 h = 5.0F * u * d->sc;   // (two short lines inside the hexagon)
        dr_text_c(d->wx, d->wy - 1.3F * h, h, hexc(kPlayerRGB[i], 255), "PREPARING");
        snprintf(t, sizeof t, "%s %d%%", kName[g], (int)gameprep_grid_pct(g));
        dr_text_c(d->wx, d->wy + 0.3F * h, h, rgba(255, 255, 255, 235), t);
    }
}

// A player's token: its colour, "P2"; a CPU's says "CP2" on a grey rim (as the games mark theirs).
static void token(f32 x, f32 y, s32 i, s32 tag)
{
    const f32 u = uu(), tr = 11.0F * u;
    const bool cpu = css_is_cpu(&S.m, i);
    dr_disc(x, y, tr + 2.0F * u, cpu ? rgba(150, 150, 160, 235) : rgba(0, 0, 0, 220));
    dr_disc(x, y, tr, hexc(kPlayerRGB[i], 255));
    char t[4] = { 'P', (char)('1' + i), 0 };
    char tc[4] = { 'C', 'P', (char)('1' + i), 0 };
    dr_text_c(x, y - (cpu ? 4.0F : 5.0F) * u, (cpu ? 8.0F : 10.0F) * u, rgba(0, 0, 0, 255), cpu ? tc : t);
    if (tag > 0) {   // Half n Half: which of the player's two fighters this cell is, a small white badge on the token's lower right
        const f32 bx = x + 0.8F * tr, by = y + 0.8F * tr, br = 6.5F * u;
        char n[2] = { (char)('0' + tag), 0 };
        dr_disc(bx, by, br + 1.5F * u, rgba(0, 0, 0, 230));
        dr_disc(bx, by, br, rgba(255, 255, 255, 255));
        dr_text_c(bx, by - 4.5F * u, 9.0F * u, rgba(0, 0, 0, 255), n);
    }
}

// rings: the players' selection hexagons (the hover's glow and outline, the lock's flash and outline); else the locked players' tokens ("P1" badges).
static void draw_players(bool rings)
{
    const f32 u = uu(), R = S.g.R;
    f32 in[2 * SUBDIV_MAXV], out[2 * SUBDIV_MAXV];
    const f32 pulse = 0.8F + 0.2F * sinf(S.time * 6.0F);
    static const f32 kAng[CSSV_NP] = { 3.927F, 5.498F, 2.967F, 0.175F };
    for (s32 i = 0; i < CSSV_NP; i++) {
        const Player *pl = &S.pl[i];
        if (!pl->active) continue;
        // the player's locked cells: its fighter (once ready), and in Half n Half the first of its pair too, tagged "1" and "2"
        s32 cells[2], tags[2], nc = 0;
        if (pl->fighter1 >= 0) cells[nc] = pl->fighter1, tags[nc++] = 1;
        if (pl->locked && pl->fighter >= 0) cells[nc] = pl->fighter, tags[nc++] = S.m.hnh ? 2 : 0;
        for (s32 k = 0; k < nc; k++) {
            if (cells[k] < 0 || cells[k] >= S.g.ncell) continue;
            s32 q = S.g.slot_of[cells[k]], c = q >= 0 ? s_cell_of_slot[q] : -1;
            if (c < 0) continue;
            const DCell *d = &s_cells[c];
            const u32 pc = hexc(kPlayerRGB[i], 255);
            inset(d->poly, d->n, 0.95F, in, NULL, NULL);
            if (rings) {
                f32 a = pl->lock_t / 0.25F, b = pl->lock_t / 0.45F;
                if (tags[k] == 1) a = b = 1.0F;   // (the first fighter's lock was a while ago: no flash)
                if (a < 1.0F) dr_poly(in, d->n, rgba(255, 255, 255, (u32)(180.0F * (1.0F - a))));
                if (b < 1.0F) {
                    inset(d->poly, d->n, g_css_style.cell_gap + 0.9F * b, out, NULL, NULL);
                    dr_outline(out, d->n, 5.0F * u * (1.0F - b) + 1.0F, with_alpha(pc, 1.0F - b));
                }
                dr_outline(in, d->n, 4.0F * u * d->sc, pc);
            } else {
                f32 r = 0.68F * R * d->sc;
                // (both of a player's fighters on one cell: the second's token a little round from the first's)
                const f32 ang = kAng[i] + (k == 1 && cells[0] == cells[1] ? 0.55F : 0.0F);
                token(d->wx + r * cosf(ang + S.g.th), d->wy + r * sinf(ang + S.g.th), i, tags[k]);
            }
        }
    }
    if (!rings) return;
    for (s32 i = 0; i < CSSV_NP; i++) {
        const Player *pl = &S.pl[i];
        if (!pl->active || pl->locked || pl->slot < 0 || s_cell_of_slot[pl->slot] < 0) continue;
        s32 stack = 0;
        for (s32 k = 0; k < i; k++) stack += S.pl[k].active && !S.pl[k].locked && S.pl[k].slot == pl->slot;
        const DCell *d = &s_cells[s_cell_of_slot[pl->slot]];
        const u32 pc = hexc(kPlayerRGB[i], 255);
        inset(d->poly, d->n, 0.95F - 0.07F * (f32)stack, in, NULL, NULL);
        inset(d->poly, d->n, 1.0F + 0.02F * (f32)stack, out, NULL, NULL);
        dr_outline(out, d->n, 16.0F * u * d->sc, with_alpha(pc, 0.14F * pulse));
        dr_outline(out, d->n, 9.0F * u * d->sc, with_alpha(pc, 0.3F * pulse));
        dr_outline(in, d->n, 3.0F * u * d->sc, pc);
    }
}

static void draw_cursors(void)
{
    const f32 u = uu();
    for (s32 i = CSSV_NP - 1; i >= 0; i--) {
        const Player *pl = &S.pl[i];
        if (!pl->active || css_is_cpu(&S.m, i)) continue;   // (a CPU has no cursor)
        // a locked player's cursor is put away: a small ghost (it can still reach the rules and tabs)
        const f32 x = pl->px, y = pl->py, k = (pl->locked ? 0.6F : 1.15F) * u, e = 2.2F * u * (pl->locked ? 0.6F : 1.0F);
        const u32 pc = hexc(kPlayerRGB[i], pl->locked ? 150 : 255), ink = rgba(0, 0, 0, pl->locked ? 120 : 230);
        dr_tri(x - e * 0.6F, y - e * 1.4F, x - e * 0.6F, y + 24 * k + e, x + 18 * k + e * 1.3F, y + 17 * k + e * 0.4F, ink);
        dr_tri(x + 6 * k, y + 14 * k, x + 11 * k, y + 13 * k, x + 15 * k + e, y + 27 * k + e, ink);
        dr_tri(x + 6 * k, y + 14 * k, x + 15 * k + e, y + 27 * k + e, x + 10 * k - e, y + 29 * k + e, ink);
        dr_tri(x, y, x, y + 24 * k, x + 18 * k, y + 17 * k, pc);
        dr_tri(x + 7 * k, y + 15 * k, x + 10 * k, y + 14 * k, x + 14 * k, y + 26 * k, pc);
        dr_tri(x + 7 * k, y + 15 * k, x + 14 * k, y + 26 * k, x + 11 * k, y + 27 * k, pc);
        const s32 cq = S.m.carry[i];
        if (cq >= 0 && css_is_cpu(&S.m, cq)) {   // carrying a CPU's token: it hangs off the cursor (its own put away)
            const f32 kk = 1.15F * u;
            token(x + 26 * kk, y + 30 * kk, cq, 0);
        } else if (!pl->locked) {
            token(x + 26 * k, y + 30 * k, i, 0);
        }
    }
}

// A fighter's full art for the player's hexagon: its game's render (the selected-fighter art); the theme costume's
// is costume 0's recoloured toward the theme (models_theme_art), costume 0's own until that is ready.
static bool body_art_w(s32 game, s32 kind, s32 costume, bool themed, const SessionFighter *f, DrTex *t, f32 *aspect, bool *wait)
{
    BakedTex bt;
    const s32 bs = s_style == PORTRAIT_STYLE_BAKED && f && costume < 256 ? bakedart_full(game, kind, costume, fighter_id(f), themed, &bt) : BAKEDART_NONE;
    if (wait) *wait = bs == BAKEDART_WAIT;
    if (bs == BAKEDART_READY) {
        // the whole bake: it is the hexagon's frame (bakeport.h bake_frame_projection), drawn on the frame's square
        *t = (DrTex){ bt.tex, false, bt.premul, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
        *aspect = 1.0F;
        return true;
    }
    if (bs == BAKEDART_WAIT) return false;   // (on its way: nothing meanwhile, never the official render it replaces)
    ModelsTex tm;
    if (themed && S.models && models_theme_art(S.models, S.mc, game, kind, MODELS_ART_RENDER, &tm)) {
        *t = (DrTex){ tm.tex, false, false, 0.0F, { 0, 0, 1, 1 } };
        *aspect = tm.h ? (f32)tm.w / (f32)tm.h : 1.0F;
        return true;
    }
    u32 id = game == MGAME_ULTIMATE ? UI_IMG_ULT_RENDER(kind, costume)
             : game == MGAME_SM4SH  ? UI_IMG_SM4SH_RENDER(kind, costume)
             : game == MGAME_BRAWL  ? UI_IMG_BRAWL_RENDER(kind, costume)
             : game == MGAME_MELEE  ? UI_IMG_MELEE_RENDER(kind, costume)
                                    : 0;
    ModelsTex mt;
    if (!id || !S.models || !models_ui_image(S.models, id, &mt)) return false;
    *t = (DrTex){ mt.tex, mt.array, mt.premul, mt.layer, { 0, 0, 1, 1 } };
    *aspect = mt.h ? (f32)mt.w / (f32)mt.h : 1.0F;
    return true;
}
static bool body_art(s32 game, s32 kind, s32 costume, bool themed, const SessionFighter *f, DrTex *t, f32 *aspect)
{
    return body_art_w(game, kind, costume, themed, f, t, aspect, NULL);
}

// While a player's new pick or costume has its baked portrait on the way (BAKEDART_WAIT: a few frames when it isn't in the cell cache), its
// box keeps what it showed: the picture it last showed, or the same fighter in another costume whose picture is up, and the live model the
// still had handed over to keeps playing (handoff on the shown fighter's own still). The placeholder figure comes only after a real wait:
// FB_SAME_S for the same fighter (a costume cycle), FB_OTHER_S for another fighter (the cursor moved on); with nothing to show meanwhile the
// box stays empty for FB_EMPTY_S first. Before this a fast flick through the costumes showed a frame or more of the placeholder before each
// picture (the player's 2026-12-23 note). Local presentation only.
#define FB_SAME_S 1.0F
#define FB_OTHER_S 0.25F
#define FB_EMPTY_S 0.15F
static struct {
    const SessionContent *mc;   // what e indexes
    s32 e, game, ck;            // the roster entry, its game and costume last shown (e < 0: none)
    bool themed;
    u64 key;                    // what the slot wants now (game, entry, costume, theme), and since when it has waited for it
    u64 wait_ns;
    u64 own_key, own_ns;        // the pick whose own picture shows, since when (the costumes either side are prefetched after FB_DWELL_S)
} s_fb[CSSV_NP * 2];
#define FB_DWELL_S 0.1F

// The picture the slot shows for (game, e, ck, themed): its own (true), else, while that is being made, what it showed before. The shown
// fighter comes back in *sgame, *sf, *sck, *sthemed (the caller draws that one, its still and its live model); *empty: nothing to draw yet.
static bool panel_art(s32 ki, s32 game, s32 e, s32 ck, bool themed, DrTex *t, f32 *asp, s32 *sgame, const SessionFighter **sf, s32 *sck,
                      bool *sthemed, bool *empty)
{
    const SessionFighter *f = e >= 0 ? &S.mc->roster[e] : NULL;
    *sgame = game, *sf = f, *sck = ck, *sthemed = themed, *empty = false;
    if (!f) return false;
    bool wait = false;
    const u64 key = (u64)(u32)game << 48 | (u64)(u32)(e & 0xFFFF) << 16 | (u64)(u32)(ck & 0x7FFF) << 1 | (themed ? 1u : 0u);
    if (ki < 0 || ki >= CSSV_NP * 2) return body_art(game, f->kind, ck, themed, f, t, asp);
    if (s_fb[ki].key != key) s_fb[ki].key = key, s_fb[ki].wait_ns = 0;
    if (body_art_w(game, f->kind, ck, themed, f, t, asp, &wait)) {
        s_fb[ki].mc = S.mc, s_fb[ki].e = e, s_fb[ki].game = game, s_fb[ki].ck = ck, s_fb[ki].themed = themed, s_fb[ki].wait_ns = 0;
        const u64 now = SDL_GetTicksNS();
        if (s_fb[ki].own_key != key) s_fb[ki].own_key = key, s_fb[ki].own_ns = now;
        // resting on it: the costumes X and Y go to next, made ahead (the cell cache's, else composited in the frames' spare budget)
        const s32 nc = f->ncostumes;
        if (s_style == PORTRAIT_STYLE_BAKED && (f32)(now - s_fb[ki].own_ns) * 1e-9F >= FB_DWELL_S && nc > 1 && f->kind <= 0xFFFF)
            for (s32 d = 1; d >= -1; d = d == 1 ? 2 : d == 2 ? -1 : -2) {   // (X's next two, then Y's one back)
                const s32 oc = ((themed ? 0 : ck) + d + 2 * nc) % nc;
                if (oc != ck || themed) bakedart_prefetch_full(game, f->kind, oc, fighter_id(f), false);
            }
        return true;
    }
    if (!wait) return false;   // (no bake, no art: the placeholder, as before)
    const u64 now = SDL_GetTicksNS();
    if (!s_fb[ki].wait_ns) s_fb[ki].wait_ns = now;
    const f32 waited = (f32)(now - s_fb[ki].wait_ns) * 1e-9F;
    const bool had = s_fb[ki].mc == S.mc && s_fb[ki].e >= 0 && s_fb[ki].e < S.mc->nroster && s_fb[ki].mc;
    const bool same = had && s_fb[ki].e == e;
    if (had && waited < (same ? FB_SAME_S : FB_OTHER_S)) {   // what it showed last
        const SessionFighter *pf = &S.mc->roster[s_fb[ki].e];
        if (body_art(s_fb[ki].game, pf->kind, s_fb[ki].ck, s_fb[ki].themed, pf, t, asp)) {
            *sgame = s_fb[ki].game, *sf = pf, *sck = s_fb[ki].ck, *sthemed = s_fb[ki].themed;
            return true;
        }
    }
    if (waited < FB_SAME_S && (ck != 0 || themed) &&   // the fighter in the cells' own costume (0), when its picture is up
        bakedart_full(game, f->kind, 0, fighter_id(f), false, NULL) == BAKEDART_READY && body_art(game, f->kind, 0, false, f, t, asp)) {
        *sck = 0, *sthemed = false;
        return true;
    }
    *empty = waited < FB_EMPTY_S;
    return false;
}

// The live model taking over from a baked still in a player's hexagon (FRONTEND §3.13 "The pose studio"; bakeseq.h),
// every game: from the moment the cursor is on the fighter the select screen's live panel (models.c seq_scene) asks
// for its model while the still shows; once the model is drawable it appears exactly where the still is (its rect,
// the bake's camera and pose: models_css_sequence), the still fades out above it over HO_FADE, and the model plays the
// fighter's spec (data/css/portrait_bake.toml): the still's motion on for still_play, into the idle loop; a press (the
// player locking in) into the select motion and back. Returns the still's opacity (1: only the still).
// $SM_CSS_SEQ="t[,press]" fixes the sequence's clock at t seconds after the hover, pressed from `press` on
// (screenshots). Local presentation only.
#define HO_FADE 0.3F
// Whether the hexagon's art is a baked still the 3D panel can take over from.
static bool handoff_able(s32 game, const SessionFighter *f, const DrTex *t)
{
    if (s_style != PORTRAIT_STYLE_BAKED || game < MGAME_SSB64 || game > MGAME_ULTIMATE || f->kind > 0xFFFF) return false;
    return bakedart_is_tex(t->tex);
}

static f32 handoff(s32 i, s32 game, const SessionFighter *f, s32 ck, bool themed, f32 icx, f32 icy, f32 w, f32 h, const DrTex *t)
{
    if (!S.models || !handoff_able(game, f, t)) return 1.0F;
    BakedTex bt;
    BakeSpec spec;
    const s32 cos = themed ? 0 : ck;
    if (!bakedart_get(game, f->kind, ck, fighter_id(f), themed, &bt) || bt.tex != t->tex || !bakedart_spec(game, fighter_id(f), cos, &spec)) return 1.0F;
    BakeStill still;   // what the bake shows: the spec's still, or the pose an older bake fell back to (the sequence starts there)
    memset(&still, 0, sizeof still);
    snprintf(still.motion, sizeof still.motion, "%s", bt.motion);
    snprintf(still.face, sizeof still.face, "%s", bt.face);
    still.frame = bt.frame, still.yaw = bt.yaw, still.face_frame = bt.face_frame;
    {   // the team preview's places (a group's cell: models.h "The team preview"), the layout file's over the defaults
        f32 tp[MODELS_TEAM_PLACES][4];
        _Static_assert(MODELS_TEAM_PLACES == CSS_TEAM_PLACES, "the team places agree");
        models_css_team_default(game, tp);
        csslayout_team_get(game, tp);
        models_css_team_set(game, tp);
    }
    models_css_sequence(S.models, i, game, f->kind, cos, themed, bt.view, bt.proj, &spec, &still);
    const char *env = SDL_getenv("SM_CSS_SEQ");
    if (env) {
        f32 ft = -1.0F, fp = -1.0F;
        sscanf(env, "%f,%f", &ft, &fp);
        models_css_sequence_clock(S.models, i, ft, fp);
    }
    // $SM_CSS_HANDOFF=still|live (screenshots: the still alone, or the live model alone, without the fade; with SM_CSS_SEQ=0 the model's first frame)
    const char *only = SDL_getenv("SM_CSS_HANDOFF");
    if (only && !strcmp(only, "still")) return 1.0F;
    // the model in the square the whole bake fills (the hexagon's frame: the still is all of it)
    f32 fw = w / (t->uv[2] - t->uv[0]), fh = h / (t->uv[3] - t->uv[1]);
    f32 x0 = icx - 0.5F * w - t->uv[0] * fw, y0 = icy - 0.5F * h - t->uv[1] * fh;
    dr_flush();
    static UiDrawList dl;
    dl.count = 0;
    uidl_model(&dl, x0 / S.g.k + S.g.ux0, y0 / S.g.k + S.g.uy0, fw / S.g.k, fh / S.g.k, UI_MODEL_SEQ_FIGHTER,
               (u32)(u8)f->kind | (u32)(u8)cos << 8 | (u32)i << 16 |
                   (u32)((S.m.ready[i % CSSV_NP] || (i < CSSV_NP && css_hnh_second(&S.m, i)) ? UI_MODELF_SELECTED : 0) | (themed ? UI_MODELF_THEME : 0) | UI_MODELF_HANDOFF) << 24,
               f->kind > 255 ? UI_MODEL_KIND_EXT | (u32)f->kind : 0, (u32)game);
    ui_render_draw(&dl, (u32)S.W, (u32)S.H);
    if (only && !strcmp(only, "live")) return 0.0F;
    if (models_css_sequence_carried(S.models, i)) return 0.0F;   // (a costume change mid-select: the models alone, no still)
    f32 live = models_css_sequence_live(S.models, i) / 60.0F;   // (seconds the model has shown)
    return 1.0F - clampf(live / HO_FADE, 0.0F, 1.0F);
}

// ---- the load log ($SM_CSS_LOADLOG: tools/dev/csssweep.py's measurements) ----
// Per player's fighter slot: from the frame its fighter, costume or theme changed, how long until its box showed a picture (the
// baked still or the official render), until the live model took over, and how many frames meanwhile showed the placeholder
// figure. One line per hover, when the model shows or the hover moves on. Local presentation only (wall-clock times, a log).
enum { LP_PLACEHOLDER, LP_EMPTY, LP_HELD, LP_IMAGE, LP_MODEL };
static struct {
    u64 key, t0, t_img, t_model;
    s32 frames, ph_frames, ph_after_img, held, empty;
    bool logged;
} s_lp[CSSV_NP * 2];
static s32 s_lp_on = -1;

static void lp_flush(s32 ki)
{
    if (!s_lp[ki].key || s_lp[ki].logged) return;
    const u64 k = s_lp[ki].key, now = SDL_GetTicksNS();
    const f64 img = s_lp[ki].t_img ? (f64)(s_lp[ki].t_img - s_lp[ki].t0) * 1e-6 : -1.0, mdl = s_lp[ki].t_model ? (f64)(s_lp[ki].t_model - s_lp[ki].t0) * 1e-6 : -1.0;
    SDL_Log("cssload: P%d game %d kind %d c%d%s: image %.1f ms, model %.1f ms, %d placeholder frames (%d after an image) of %d, %d held, %d empty, shown %.0f ms",
            (int)(ki % CSSV_NP) + 1, (int)(k >> 40 & 0xFF), (int)(k >> 8 & 0xFFFF), (int)(k >> 1 & 0x7F), (k & 1u) ? " themed" : "", img, mdl, (int)s_lp[ki].ph_frames,
            (int)s_lp[ki].ph_after_img, (int)s_lp[ki].frames, (int)s_lp[ki].held, (int)s_lp[ki].empty, (double)(now - s_lp[ki].t0) * 1e-6);
    s_lp[ki].logged = true;
}

static void lp_note(s32 ki, s32 game, s32 kind, s32 ck, bool themed, s32 what)
{
    if (s_lp_on < 0) s_lp_on = SDL_getenv("SM_CSS_LOADLOG") != NULL;
    if (!s_lp_on || ki < 0 || ki >= CSSV_NP * 2) return;
    const u64 key = (u64)(u32)game << 40 | (u64)(u32)(kind & 0xFFFF) << 8 | (u64)(u32)(ck & 0x7F) << 1 | (themed ? 1u : 0u) | 1ull << 60;
    if (s_lp[ki].key != key) {
        lp_flush(ki);
        memset(&s_lp[ki], 0, sizeof s_lp[ki]);
        s_lp[ki].key = key, s_lp[ki].t0 = SDL_GetTicksNS();
    }
    s_lp[ki].frames++;
    if (what == LP_PLACEHOLDER) s_lp[ki].ph_frames++, s_lp[ki].ph_after_img += s_lp[ki].t_img != 0;
    if (what == LP_HELD) s_lp[ki].held++;
    if (what == LP_EMPTY) s_lp[ki].empty++;
    if (what >= LP_IMAGE && !s_lp[ki].t_img) s_lp[ki].t_img = SDL_GetTicksNS();
    if (what == LP_MODEL && !s_lp[ki].t_model) s_lp[ki].t_model = SDL_GetTicksNS(), lp_flush(ki);
}

// ---- the train layout (csslattice.h "The train layout"): full-body renders standing in overlapping rows ----
//
// Each figure is its full portrait (bakedart_full: the whole bake square) scaled so the silhouette's box (the bake's alpha
// bounding box, BakedTex.bake_body) is the row's figure height, its bottom middle on the box's baseline. A wide fighter
// (Bowser, King Dedede) is drawn smaller to stay within TRAIN_WCAP box widths, never under TRAIN_HMIN of the height, so its
// head clears the row in front. Rows back to front; in a row, left to right with the hovered and locked figures last.
#define TRAIN_WCAP 1.35F    // a figure's widest, in box widths
#define TRAIN_HMIN 0.62F    // ... the least it is shrunk to for that, in figure heights
#define TRAIN_XRAY 0.5F     // ... and drawn again this faint over the rows in front of it
#define TRAIN_LIFT 1.08F    // a hovered or locked figure, grown about its feet (its head over its neighbours')
// train_scale = "relative" (cssview_set_train_rel): the relative-scale bakes (bakedart_full_rel, bakeport.h) instead, every one
// through the same camera, drawn at ONE scale: the frame BAKE_REL_FILL figure heights, so the roster's biggest fighter stands the
// row's figure height and every other its true size beside it, its feet (the frame's row BAKE_REL_GROUND) on the box's baseline.
// No widths capped: a wide fighter is wide. Without its bake a fighter is the placeholder at half the figure height.
static bool s_train_rel;

// A cell's full-body picture: t, its aspect (width over height), the silhouette's box in it (u0, v0, u1, v1). False: none (*wait:
// a bake being made: the placeholder).
static bool train_art(s32 cell, DrTex *t, f32 *aspect, f32 box[4], bool *dim, bool *wait)
{
    s32 who;
    u32 flags;
    const s32 game = css_cell_top_game(&S.m, S.mc, cell, &who, &flags);
    *dim = false, *wait = false;
    if (s_train_rel) {   // (the relative-scale bake or nothing: a fitted picture would lie about its size)
        if (game < 0) return false;
        const s32 e = session_cell_entry(S.mc, cell, game);
        if (e < 0) return false;
        const SessionFighter *f = &S.mc->roster[e];
        *dim = !f->ok;
        BakedTex bt;
        const s32 bs = bakedart_full_rel(game, f->kind, 0, fighter_id(f), S.m.theme_costume != 0, &bt);
        if (bs == BAKEDART_READY && bt.bake_body[2] > bt.bake_body[0] + 1e-3F && bt.bake_body[3] > bt.bake_body[1] + 1e-3F) {
            *t = (DrTex){ bt.tex, false, bt.premul, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
            *aspect = 1.0F;
            memcpy(box, bt.bake_body, 4 * sizeof *box);
            return true;
        }
        *wait = bs == BAKEDART_WAIT;
        return false;
    }
    if (game < 0) return false;
    const s32 e = session_cell_entry(S.mc, cell, game);
    if (e < 0) return false;
    const SessionFighter *f = &S.mc->roster[e];
    *dim = !f->ok;
    const bool themed = S.m.theme_costume != 0;
    BakedTex bt;
    const s32 bs = s_style == PORTRAIT_STYLE_BAKED ? bakedart_full(game, f->kind, 0, fighter_id(f), themed, &bt) : BAKEDART_NONE;
    if (bs == BAKEDART_READY && bt.bake_body[2] > bt.bake_body[0] + 1e-3F && bt.bake_body[3] > bt.bake_body[1] + 1e-3F) {
        *t = (DrTex){ bt.tex, false, bt.premul, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
        *aspect = 1.0F;
        memcpy(box, bt.bake_body, 4 * sizeof *box);
        return true;
    }
    if (bs == BAKEDART_WAIT || bs == BAKEDART_READY) {
        *wait = true;
        return false;
    }
    // no bake: the game's own render (cut close round the fighter: all of it is the box); SSB64 has none (the placeholder)
    if (!body_art(game, f->kind, 0, themed, f, t, aspect)) return false;
    box[0] = box[1] = 0.0F, box[2] = box[3] = 1.0F;
    return true;
}

// The first player locked on a cell (*locked) or else hovering it, -1 none.
static s32 train_player(s32 cell, bool *locked)
{
    *locked = false;
    for (s32 i = 0; i < CSSV_NP; i++)
        if (S.pl[i].active && S.pl[i].locked && S.pl[i].fighter == cell) return *locked = true, i;
    for (s32 i = 0; i < CSSV_NP; i++)
        if (S.pl[i].active && !S.pl[i].locked && (S.m.hover >> i & 1u) && S.pl[i].fighter == cell) return i;
    return -1;
}

// An ellipse (n points) about (cx, cy).
static void train_ellipse(f32 cx, f32 cy, f32 rx, f32 ry, u32 c)
{
    f32 v[2 * 40];
    for (s32 k = 0; k < 40; k++) {
        const f32 a = (f32)k * 2.0F * (f32)M_PI / 40.0F;
        v[2 * k] = cx + rx * cosf(a), v[2 * k + 1] = cy + ry * sinf(a);
    }
    dr_poly(v, 40, c);
}

// One figure standing on (cx, base) at figure height fh (px) in a box cw wide; `hl` its player (-1 none); ghost > 0: the x-ray pass
// (over the rows in front, that faint, no glow). Returns the silhouette's drawn box (x0, y0, x1, y1).
static void train_figure(s32 cell, f32 cx, f32 base, f32 fh, f32 cw, f32 alpha, s32 hl, bool locked, f32 ghost, f32 out[4])
{
    DrTex t;
    f32 asp = 1.0F, bx[4];
    bool dim, wait;
    const bool art = train_art(cell, &t, &asp, bx, &dim, &wait);
    f32 h = fh, w = 0.42F * fh;
    if (s_train_rel) {   // one scale for every figure: the frame's side in pixels, the silhouette's size from it
        if (art) {
            const f32 side = fh / BAKE_REL_FILL * (hl >= 0 ? TRAIN_LIFT : 1.0F);
            h = (bx[3] - bx[1]) * side, w = (bx[2] - bx[0]) * side;
        } else {
            h = 0.5F * fh, w = 0.4F * h;
        }
    } else if (art) {
        const f32 bw = (bx[2] - bx[0]) * asp, bh = bx[3] - bx[1];   // (in the picture's heights)
        w = h * bw / bh;
        if (w > TRAIN_WCAP * cw) h = fmaxf(TRAIN_WCAP * cw * bh / bw, TRAIN_HMIN * fh), w = h * bw / bh;
    } else {
        h = 0.86F * fh, w = 0.4F * h;
    }
    if (hl >= 0 && !(s_train_rel && art)) h *= TRAIN_LIFT, w *= TRAIN_LIFT;
    f32 rel_x0 = 0.0F, rel_y0 = 0.0F, rel_side = 0.0F;   // (rel: the frame's place; the silhouette's box in it)
    if (s_train_rel && art) {
        rel_side = fh / BAKE_REL_FILL * (hl >= 0 ? TRAIN_LIFT : 1.0F);
        rel_x0 = cx - 0.5F * rel_side, rel_y0 = base - BAKE_REL_GROUND * rel_side;
        out[0] = rel_x0 + bx[0] * rel_side, out[1] = rel_y0 + bx[1] * rel_side, out[2] = rel_x0 + bx[2] * rel_side, out[3] = rel_y0 + bx[3] * rel_side;
    } else {
        out[0] = cx - 0.5F * w, out[1] = base - h, out[2] = cx + 0.5F * w, out[3] = base;
    }
    if (ghost > 0.0F) {
        if (!art) return;
        alpha *= ghost;
    } else if (hl >= 0) {   // the player's glow behind it (over its row's neighbours: drawn after them) and a lit floor under its feet
        dr_flush();
        const u32 pc = hexc(kPlayerRGB[hl], 255);
        const f32 pulse = locked ? 1.0F : 0.8F + 0.2F * sinf(S.time * 6.0F), flash = locked ? clampf(1.0F - S.pl[hl].lock_t / 0.3F, 0.0F, 1.0F) : 0.0F;
        for (s32 k = 3; k >= 0; k--)
            train_ellipse(cx, base - 0.52F * h, (0.5F * w + 0.12F * h) * (1.0F + 0.12F * (f32)k), 0.58F * h * (1.0F + 0.05F * (f32)k),
                          with_alpha(mixc(pc, rgba(255, 255, 255, 255), 0.25F + 0.6F * flash), alpha * pulse * (0.3F - 0.05F * (f32)k + 0.2F * flash)));
        train_ellipse(cx, base - 0.02F * h, 0.5F * w + 0.2F * h, 0.07F * h, with_alpha(pc, alpha * 0.8F));
    }
    if (!art) {   // (a bake on its way or none at all: a neutral silhouette, never the official art it would replace)
        dr_figure(cx, base - h, h, fg((hl >= 0 ? 0.5F : 0.27F) * alpha), fighter_variant(cell));
        return;
    }
    const f32 th = rel_side > 0.0F ? rel_side : h / (bx[3] - bx[1]), tw = th * asp;   // the picture's drawn size
    const f32 tx0 = rel_side > 0.0F ? rel_x0 : cx - 0.5F * (bx[0] + bx[2]) * tw, ty0 = rel_side > 0.0F ? rel_y0 : base - bx[3] * th;
    // the silhouette's box with a small margin, inside the picture
    const f32 m = 0.02F * h;
    const f32 x0 = fmaxf(out[0] - m, tx0), x1 = fminf(out[2] + m, tx0 + tw), y0 = fmaxf(out[1] - m, ty0), y1 = fminf(out[3] + m, ty0 + th);
    const f32 poly[8] = { x0, y0, x1, y0, x1, y1, x0, y1 };
    dr_portrait(&t, poly, 4, tx0 + 0.5F * tw, ty0 + 0.5F * th, tw, th, alpha * (dim ? 0.45F : 1.0F), dim ? 0.0F : hl >= 0 ? 1.0F : 0.0F);
}

static void draw_train(void)
{
    const CssLattice *L = &S.mc->css;
    if (!L->train || S.u <= 0.0F) return;
    const u32 mask = S.g.joined & (CSS_LAT_MASKS - 1);
    static s32 cell_of[CSS_LAT_SLOTS];
    for (s32 q = 0; q < L->nslot; q++) cell_of[q] = -1;
    for (s32 i = 0; i < S.mc->ncells; i++) {
        const s32 q = L->cell_slot[mask][i];
        if (q >= 0 && q < L->nslot) cell_of[q] = i;
    }
    const f32 k = S.g.k, fh = L->ph * k, cw = L->pw * k, u = uu();
    static f32 drawn[CSS_LAT_SLOTS][4];
    s32 hl_slot[CSSV_NP * 2], nhl = 0;
    f32 hl_base[CSSV_NP * 2], hl_alpha[CSSV_NP * 2];
    for (s32 q0 = 0; q0 < L->nslot;) {
        s32 q1 = q0;
        while (q1 < L->nslot && L->slot[q1].j == L->slot[q0].j) q1++;
        for (s32 pass = 0; pass < 2; pass++)   // (the row's plain figures, then its hovered and locked ones over them)
            for (s32 q = q0; q < q1; q++) {
                const s32 cell = cell_of[q];
                if (cell < 0) continue;
                bool locked;
                const s32 hl = train_player(cell, &locked);
                if ((hl >= 0) != (pass == 1)) continue;
                f32 bx[4], x, base;
                css_train_box(L, q, bx);
                to_px(L->slot[q].x, bx[3], &x, &base);
                // the way in: each figure rises into place, left to right
                const f32 p = clampf((S.u - 0.45F * clampf(x / S.W, 0.0F, 1.0F)) / 0.55F, 0.0F, 1.0F), e = 1.0F - (1.0F - p) * (1.0F - p);
                if (p <= 0.0F) continue;
                train_figure(cell, x, base + (1.0F - e) * 0.3F * fh, fh, cw, e, hl, locked, 0.0F, drawn[q]);
                if (hl >= 0 && nhl < CSSV_NP * 2) hl_slot[nhl++] = q, hl_base[nhl - 1] = base + (1.0F - e) * 0.3F * fh, hl_alpha[nhl - 1] = e;
            }
        q0 = q1;
    }
    dr_flush();
    // the hovered and locked figures once more over the rows in front of them, faint (an x-ray: where they are behind the crowd)
    for (s32 h = 0; h < nhl; h++) {
        const s32 q = hl_slot[h], cell = cell_of[q];
        bool locked;
        const s32 pl = train_player(cell, &locked);
        f32 tmp[4];
        if (pl >= 0) train_figure(cell, 0.5F * (drawn[q][0] + drawn[q][2]), hl_base[h], fh, cw, hl_alpha[h], pl, locked, TRAIN_XRAY, tmp);
    }
    dr_flush();
    // over every row: the hovered and locked figures' names above their heads, a locked player's token beside it (a name moved down
    // off another's)
    f32 placed[CSSV_NP * 2][4];
    s32 nplaced = 0;
    for (s32 h = 0; h < nhl; h++) {
        const s32 q = hl_slot[h], cell = cell_of[q];
        bool locked;
        const s32 pl = train_player(cell, &locked);
        if (pl < 0) continue;
        const f32 *d = drawn[q], cx = 0.5F * (d[0] + d[2]);
        const char *name = cell_label(cell);
        const f32 th = fminf(26.0F * u, 0.11F * fh), tw = dr_text_w(th, name), pad = 0.3F * th;
        f32 ty = fmaxf(d[1] - th - 2.4F * pad, 3.0F * u);
        const f32 tx = clampf(cx, 0.5F * tw + 2.0F * pad, S.W - 0.5F * tw - 2.0F * pad);
        for (s32 again = 1; again;) {
            again = 0;
            for (s32 o = 0; o < nplaced; o++)
                if (tx - 0.5F * tw - pad < placed[o][2] && tx + 0.5F * tw + pad > placed[o][0] && ty - pad < placed[o][3] && ty + th + 3.0F * pad > placed[o][1])
                    ty = placed[o][3] + pad, again = 1;
        }
        placed[nplaced][0] = tx - 0.5F * tw - pad, placed[nplaced][1] = ty - pad, placed[nplaced][2] = tx + 0.5F * tw + pad, placed[nplaced][3] = ty + th + 2.0F * pad;
        nplaced++;
        const u32 pc = hexc(kPlayerRGB[pl], 255);
        dr_rect(tx - 0.5F * tw - pad, ty - pad, tw + 2.0F * pad, th + 2.0F * pad, rgba(0, 0, 0, 200));
        dr_rect(tx - 0.5F * tw - pad, ty + th + pad, tw + 2.0F * pad, 2.0F * u, pc);
        dr_text_c(tx, ty, th, rgba(255, 255, 255, 255), name);
        if (locked) token(fminf(d[2], S.W - 14.0F * u), fmaxf(d[1] + 12.0F * u, 14.0F * u), pl, 0);
    }
    dr_flush();
}

// ---- CPU players' chips (FRONTEND §3.13 "CPU players"): the synced rects css.c hit-tests, drawn ----

// A synced rect in pixels; `ride`: on port i's hexagon as drawn (its pop-in and the grid's waves move it).
static void synced_px(UiRect r, s32 i, bool ride, f32 pcx, f32 pcy, f32 *x, f32 *y, f32 *w, f32 *h)
{
    to_px(r.x, r.y, x, y);
    f32 hx, hy, hr;
    if (ride && css_panel_hex(&S.m, S.mc, i, &hx, &hy, &hr)) {
        f32 ox, oy;
        to_px(hx, hy, &ox, &oy);
        *x += pcx - ox, *y += pcy - oy;
    }
    *w = r.w * S.g.k, *h = r.h * S.g.k;
}

// A human's cursor over a synced rect (-1 none): the first such player.
static s32 cursor_over(UiRect r)
{
    for (s32 p = 0; p < CSSV_NP; p++)
        if (S.m.active[p] && !css_is_cpu(&S.m, p) && r.w > 0.0F && ui_hit(r, S.m.cursor_x[p], S.m.cursor_y[p])) return p;
    return -1;
}

static void chip_w(f32 x, f32 y, f32 w, f32 h, u32 col, bool filled, s32 hot, const char *t, f32 tw)
{
    const f32 u = uu();
    dr_rect(x, y, w, h, filled ? col : pal(S.bg.paper, 0.72F));
    dr_frame(x, y, w, h, (hot >= 0 ? 2.5F : 1.5F) * u, hot >= 0 ? hexc(kPlayerRGB[hot], 255) : with_alpha(col, 0.9F));
    dr_font(DR_FONT_TITLE);
    f32 th = fit_text(h * 0.62F, w * tw, t);
    dr_text_c(x + w * 0.5F, y + (h - th) * 0.5F, th, filled ? rgba(0, 0, 0, 255) : fg(0.9F), t);
    dr_font(DR_FONT_UI);
}
static void chip(f32 x, f32 y, f32 w, f32 h, u32 col, bool filled, s32 hot, const char *t) { chip_w(x, y, w, h, col, filled, hot, t, 0.9F); }

static void draw_cpu_chips(s32 i, f32 cx, f32 cy, f32 r)
{
    const MenuState *m = &S.m;
    const SessionContent *c = S.mc;
    const u32 pc = hexc(kPlayerRGB[i], 255);
    f32 x, y, w, h;
    UiRect tr = css_cpu_toggle_rect(m, c, i), lr = css_cpu_level_rect(m, c, i);
    s32 hot = cursor_over(tr);
    char t[32];
    snprintf(t, sizeof t, hot >= 0 ? "A: REMOVE CPU" : "P%d  CPU", i + 1);
    synced_px(tr, i, true, cx, cy, &x, &y, &w, &h);
    chip(x, y, w, h, pc, true, hot, t);
    hot = cursor_over(lr);
    synced_px(lr, i, true, cx, cy, &x, &y, &w, &h);
    snprintf(t, sizeof t, "LV %d", (int)m->cpu_level[i]);
    chip_w(x, y, w, h, pc, false, hot, t, 0.55F);
    {   // the arrows at its ends (A on that half); the half A would take lit
        const bool lo = hot >= 0 && m->cursor_x[hot] < lr.x + lr.w * 0.5F, hi = hot >= 0 && !lo;
        const f32 ah = h * 0.24F, ay = y + h * 0.5F, aw = h * 0.3F;
        const u32 dim = fg(0.75F);
        dr_tri(x + 0.06F * w, ay, x + 0.06F * w + aw, ay - ah, x + 0.06F * w + aw, ay + ah,
               m->cpu_level[i] > CSS_CPU_LEVEL_MIN ? (lo ? hexc(kPlayerRGB[hot], 255) : dim) : fg(0.25F));
        dr_tri(x + 0.94F * w, ay, x + 0.94F * w - aw, ay - ah, x + 0.94F * w - aw, ay + ah,
               m->cpu_level[i] < CSS_CPU_LEVEL_MAX ? (hi ? hexc(kPlayerRGB[hot], 255) : dim) : fg(0.25F));
    }
    // who places its token, or what A does over its hexagon
    s32 carrier = css_carrier(m, i), over = -1;
    for (s32 p = 0; p < CSSV_NP && over < 0; p++)
        if (m->active[p] && !css_is_cpu(m, p) && m->carry[p] < 0 && css_panel_hit(m, c, i, m->cursor_x[p], m->cursor_y[p])) over = p;
    const char *hint = NULL;
    char hb[48];
    if (carrier >= 0) snprintf(hb, sizeof hb, "P%d PLACES ITS TOKEN: A ON A FIGHTER", carrier + 1), hint = hb;
    else if (over >= 0) hint = "A: CHOOSE ITS FIGHTER   X/Y: COLOR";
    if (hint) {
        f32 th = fit_text(0.075F * r, 1.45F * r, hint);
        dr_rect(cx - 0.75F * r, cy + 0.42F * r - 0.01F * r, 1.5F * r, th * 1.5F, pal(S.bg.paper, 0.8F));
        dr_text_c(cx, cy + 0.42F * r + th * 0.2F, th, carrier >= 0 ? hexc(kPlayerRGB[carrier], 255) : fg(0.85F), hint);
    }
}

// The Mii special-move loadout (css.c css_mii_rect; sm_mii.h): four small boxes down the right edge of a human player's box while its pick is a
// Mii of Smash 4 or Ultimate, each showing its slot's variant digit (neutral, side, up, down from the top). A on one cycles it. With a cursor over
// one, a card at its left lists the slot's three moves: the chosen one lit, the ones the game's module doesn't run greyed.
static void draw_mii_boxes(s32 i, f32 cx, f32 cy, f32 r)
{
    const MenuState *m = &S.m;
    const SessionContent *c = S.mc;
    const s32 cls = css_mii_class(m, c, i);
    if (cls < 0) return;
    const s32 e = css_pick_entry(m, c, i), game = c->roster[e].game == MGAME_ULTIMATE ? SM_GAME_ULTIMATE : SM_GAME_SM4SH;
    const u8 lo = css_mii_loadout(m, c, i);
    const u32 pc = hexc(kPlayerRGB[i], 255);
    static const char *const kSlot[SM_MII_SLOTS] = { "NEUTRAL", "SIDE", "UP", "DOWN" };
    f32 hx = 0.0F, hy = 0.0F, hw = 0.0F, hh = 0.0F;
    s32 hot_slot = -1, hot_by = -1;
    for (s32 sl = 0; sl < SM_MII_SLOTS; sl++) {
        UiRect t = css_mii_rect(m, c, i, sl);
        if (t.w <= 0.0F) continue;
        f32 x, y, w, h;
        synced_px(t, i, true, cx, cy, &x, &y, &w, &h);
        s32 hot = cursor_over(t);
        char d[2] = { (char)('1' + sm_loadout_variant(lo, sl)), 0 };
        dr_rect(x, y, w, h, pal(S.bg.paper, 0.85F));
        dr_frame(x, y, w, h, (hot >= 0 ? 2.5F : 1.5F) * uu(), hot >= 0 ? hexc(kPlayerRGB[hot], 255) : with_alpha(pc, 0.9F));
        dr_font(DR_FONT_TITLE);
        f32 th = fit_text(h * 0.62F, w * 0.6F, d);
        dr_text_c(x + w * 0.5F, y + (h - th) * 0.5F, th, fg(0.95F), d);
        dr_font(DR_FONT_UI);
        if (hot >= 0) hot_slot = sl, hot_by = hot, hx = x, hy = y, hw = w, hh = h;
    }
    if (hot_slot < 0) return;
    // the card: three lines, right edge at the box's left
    const f32 line = hh * 0.62F, pad = 0.3F * line, cw = line * 11.0F, ch = 4.0F * line + 2.0F * pad;
    const f32 x0 = hx - cw - 0.3F * hw, y0 = hy - 0.5F * (ch - hh);
    dr_rect(x0, y0, cw, ch, pal(S.bg.paper, 0.94F));
    dr_frame(x0, y0, cw, ch, 1.5F * uu(), hexc(kPlayerRGB[hot_by], 255));
    f32 ty = y0 + pad;
    dr_font(DR_FONT_TITLE);
    dr_text(x0 + pad, ty, line * 0.8F, fg(0.6F), kSlot[hot_slot]);
    ty += line;
    f32 lh = line * 0.85F;   // (one height for the three lines: the longest name's fit)
    for (s32 v = 0; v < SM_MII_VARIANTS; v++) {
        char ln[64];
        snprintf(ln, sizeof ln, "%d  %s", v + 1, sm_mii_move_name(cls, hot_slot, v));
        const f32 fh = fit_text(line * 0.85F, cw - 2.0F * pad, ln);
        if (fh < lh) lh = fh;
    }
    for (s32 v = 0; v < SM_MII_VARIANTS; v++, ty += line) {
        const bool ok = sm_mii_variant_ok(game, cls, hot_slot, v), on = sm_loadout_variant(lo, hot_slot) == v;
        char ln[64];
        snprintf(ln, sizeof ln, "%d  %s", v + 1, sm_mii_move_name(cls, hot_slot, v));
        u32 col = on ? hexc(kPlayerRGB[hot_by], 255) : ok ? fg(0.9F) : fg(0.3F);
        dr_text(x0 + pad, ty, lh, col, ln);
    }
    dr_font(DR_FONT_UI);
}

// F3's test boxes (the wings layout): empty frames after the players', for watching the row and the Random button with more of them in.
static void draw_test_boxes(void)
{
    const CssLattice *L = &S.mc->css;
    if (!L->wings) return;
    const f32 u = uu(), r0 = L->panel_r * S.g.k;
    s32 nreal = 0;
    for (s32 q = 0; q < CSSV_NP; q++) nreal += S.m.active[q] != 0;
    for (s32 k = 0; k < 8; k++) {
        const f32 sx = smooth01(S.tb[k].bs);
        if (sx <= 0.001F || ui_k() <= 0.0F) continue;
        f32 cx, cy;
        to_px(L->panel[0][0], L->panel[0][1], &cx, &cy);
        cx = S.tb[k].bx;
        const f32 hw = 0.9F * r0 * sx, hh = 0.9F * r0 * L->panel_k, from = S.H + hh;
        cy = from + (cy - from) * smooth01(clampf(ui_k() * 1.4F, 0.0F, 1.0F));
        const u32 pc = hexc(0x9aa3b8, 255);
        dr_rect(cx - hw, cy - hh, 2.0F * hw, 2.0F * hh, pal(S.bg.paper, s_lk.panel_fill));
        dr_frame(cx - hw, cy - hh, 2.0F * hw, 2.0F * hh, s_lk.panel_outline * u, pc);
        if (sx > 0.97F) {
            char t[8];
            snprintf(t, sizeof t, "P%d", nreal + k + 1);
            dr_font(DR_FONT_TITLE);
            dr_text_c(cx, cy - 0.1F * r0, 0.3F * r0, pc, t);
            dr_font(DR_FONT_UI);
        }
    }
}

// The hexagon window (FRONTEND §3.13 "The wings' hexagon window"): where a fighter's picture t (asp: its width over its height) is
// drawn so the window's framing (csslattice.h css_hex_framing) fills the hexagon's bounding box (hex_h tall, win_aspect wide, centred
// on (hcx, hcy)): its centre and size (pixels). A baked still frames from its bake's rects (the roster cell's crop with the layout's
// framing, the silhouette). A baked picture without its crop rect is the cell's picture standing in for the full one (SSB64's
// Jigglypuff's, in the shots): it is the crop, shown whole as the cell shows it. An official render frames from a stand-in crop (its
// top, 0.8 of its width, the cell's shape), its silhouette all of it (renders are cut close), so its share of the figure follows the
// render's shape (a round one is shown whole). The layout's zoom and the fighter's own override on top.
#define CSS_HEX_TURNTABLE 2.4F       // SSB64's turntable (no crop): its panel this many times the window's height
#define CSS_HEX_TURNTABLE_LOW 0.6F   // ... its bottom (the feet) this many window heights under the window's
static void hex_window_place(s32 game, const SessionFighter *f, s32 ck, bool themed, const DrTex *t, f32 asp, f32 hex_h, f32 hcx, f32 hcy,
                             f32 win_aspect, const CssWingHex *wh, f32 *ox, f32 *oy, f32 *ow, f32 *oh)
{
    f32 crop[4] = { 0.0F, 0.0F, 0.0F, 0.0F }, body[4] = { 0.0F, 0.0F, 1.0F, 1.0F }, src[4];
    f32 ia = asp > 0.0F ? asp : 1.0F;
    BakedTex bt;
    if (bakedart_is_tex(t->tex) && ck < 256 && bakedart_full(game, f->kind, ck, fighter_id(f), themed, &bt) == BAKEDART_READY && bt.tex == t->tex) {
        ia = 1.0F;   // (the full bake: the frame's square)
        if (bt.cell[3] - bt.cell[1] > 1e-3F && bt.cell[2] - bt.cell[0] > 1e-3F) {
            memcpy(crop, bt.cell, sizeof crop);
            if (bt.bake_body[3] - bt.bake_body[1] > 1e-3F && bt.bake_body[2] - bt.bake_body[0] > 1e-3F) memcpy(body, bt.bake_body, sizeof body);
        } else {
            crop[2] = crop[3] = 1.0F;   // (the cell's picture standing in: it is the crop, and the figure)
        }
    }
    if (crop[3] - crop[1] < 1e-3F || crop[2] - crop[0] < 1e-3F) {
        const f32 cw = 0.8F * (body[2] - body[0]), ch = fminf(body[3] - body[1], cw * ia / CSS_CELL_ASPECT), mx = 0.5F * (body[0] + body[2]);
        crop[0] = mx - 0.5F * cw, crop[2] = mx + 0.5F * cw, crop[1] = body[1], crop[3] = body[1] + ch;
    }
    CssFrame own;
    csslayout_hex_frame_get(S.mc->css.games, fighter_id(f), &own);
    css_hex_framing(crop, body, ia, win_aspect, CSS_HEX_ZOOM_MAX, wh->zoom * own.zoom, own.x, own.y, src, NULL);
    const f32 ph = hex_h / fmaxf(src[3] - src[1], 1e-3F), pw = ph * ia;   // (the whole picture's size on screen)
    *oh = ph, *ow = pw;
    *ox = hcx + (0.5F - 0.5F * (src[0] + src[2])) * pw;
    *oy = hcy + (0.5F - 0.5F * (src[1] + src[3])) * ph;
}

// The players' boxes are drawn in three passes over every port (draw_body; FRONTEND §3.13 "The wings' standing fighters"): the boxes,
// then the fighters (stills, live models, renders) in the selection order (panel_order), then every player's text, tabs, port
// number and CPU chips over all of it. A fighter spills over the roster and its neighbours' boxes (the user's: "that's part of what
// looks cool"), so a box drawn with its own fighter put the next port's box over it; and the text over everything keeps each player's
// name, costume and notes readable wherever a neighbour's fighter reaches (they are small and shadowed: they hide little of it).
enum { PANEL_PASS_BOX, PANEL_PASS_FIGHTER, PANEL_PASS_TEXT };

// The ports in the order their fighters are drawn: the ones not locked in first (port order), then the locked ones in the order
// they locked in (Player.sel_seq), the latest on top.
static void panel_order(s32 ord[CSSV_NP])
{
    for (s32 i = 0; i < CSSV_NP; i++) ord[i] = i;
    for (s32 a = 1; a < CSSV_NP; a++)   // (insertion sort: stable, so ties keep the port order)
        for (s32 b = a; b > 0; b--) {
            const Player *p = &S.pl[ord[b - 1]], *q = &S.pl[ord[b]];
            const u32 kp = p->locked ? p->sel_seq : 0u, kq = q->locked ? q->sel_seq : 0u;
            if (kp <= kq) break;
            const s32 t = ord[b - 1];
            ord[b - 1] = ord[b], ord[b] = t;
        }
}

// One fighter of a player's box: a plain box's one, or Half n Half's two (side by side in the box one and a half times as wide). `ki` keys the
// live model's slot (models.h MODELS_CSS_SLOTS: the port, +CSSV_NP for the second fighter).
typedef struct PSlot {
    const WeebArt *art;           // the WEEB TRASH theme's picture for this fighter in this game (weebart.h): beside it, the fighter shifted left
    f32 cx;
    s32 cell, game, e, ck, ki;
    const SessionFighter *f;
    bool any, themed, sel;
} PSlot;

static bool weeb_art_tex(const WeebArt *a, DrTex *t, f32 *aspect);
static void weeb_art_note(const WeebArt *a);

#define WEEB_SHIFT 0.12F   // the fighter's step left (of the box's radius): the picture sits behind it, in the box's top right

static void pslot(const Player *pl, s32 i, s32 sl, f32 cx0, f32 r, PSlot *o)
{
    const MenuState *m = &S.m;
    const SessionContent *c = S.mc;
    s16 cell;
    u8 game, form;
    s8 cs;
    o->ki = i + sl * CSSV_NP;
    o->cx = m->hnh ? cx0 + (sl ? 0.675F : -0.675F) * r : cx0;
    if (m->hnh) {
        css_slot_pick(m, i, sl, &cell, &game, &cs, &form);
        o->e = css_slot_entry(m, c, i, sl);
    } else {
        cell = m->pick[i], game = m->game[i], cs = m->costume[i];
        o->e = cell >= 0 && cell < c->ncells ? css_pick_entry(m, c, i) : -1;   // (a group's cell: its zone's body)
    }
    o->cell = cell, o->game = game, o->f = o->e >= 0 ? &c->roster[o->e] : NULL;
    o->ck = cs < 0 ? 0 : cs;
    o->themed = cs < 0 && m->theme_costume;
    const bool live = pl->locked || pl->slot >= 0 || (m->hover >> i & 1u) || (m->active[i] && m->carry[i] >= 0);
    const bool first_kept = m->hnh && sl == 0 && css_hnh_second(m, i);   // (locked in while the second is picked)
    o->any = cell >= 0 && cell < c->ncells && (first_kept || live);
    o->sel = m->ready[i] || first_kept;
    o->art = NULL;
    if (o->any && o->f && !m->hnh && weebart_count()) {   // (a fighter with no pick for its game: no picture, no shift)
        o->art = weebart_find((ManifestGame)game, fighter_id(o->f), (int)o->ck);
        if (o->art) o->cx -= WEEB_SHIFT * r;
    }
}

// The chosen fighter's series emblem inside a player's box (FRONTEND §3.13 "Series emblems"): the fighter's own game's mark (ui_art.c
// ART_SERIES: SSB64's FTSprites emblem, Melee's DmgMrk, Brawl's InfMark, Smash 4's mark_60, Ultimate's series_1), white, drawn in the port's
// colour at the look's [panel] emblem opacity, emblem_size of the box's (the slot's, in Half n Half) shorter side, behind the fighter
// and the text. It fades in over EMBLEM_FADE once its picture is in (a new fighter: from nothing). A fighter whose game has no mark for
// it, a fighter from no game's roster, and an empty slot: none. Local presentation only (the synced pick, drawn).
#define EMBLEM_FADE 0.25F
static struct { u32 id; f32 since; } s_emblem[CSSV_NP * 2];

static void draw_emblem(s32 i, s32 sl, const PSlot *ps, const f32 *v, u32 pc)
{
    const s32 k = i + sl * CSSV_NP;
    const u32 id = ps->any && ps->f && ps->f->kind >= 0 && ps->f->kind < 0x200 && ps->game >= 0 && ps->game < MGAME_COUNT
                       ? UI_IMG_SERIES(ps->game, ps->f->kind) : 0u;
    if (id != s_emblem[k].id) s_emblem[k].id = id, s_emblem[k].since = -1.0F;
    u32 iw = 0, ih = 0;
    if (!id || s_lk.emblem <= 0.0F || !S.models || !models_ui_image_size(S.models, id, &iw, &ih)) return;
    if (s_emblem[k].since < 0.0F) s_emblem[k].since = S.time;   // (the picture is in: the fade starts)
    const f32 a = s_lk.emblem * smooth01(clampf((S.time - s_emblem[k].since) / EMBLEM_FADE, 0.0F, 1.0F));
    if (a <= 0.0F) return;
    f32 x0 = v[0], x1 = v[0], y0 = v[1], y1 = v[1];
    for (s32 j = 1; j < 6; j++) x0 = fminf(x0, v[2 * j]), x1 = fmaxf(x1, v[2 * j]), y0 = fminf(y0, v[2 * j + 1]), y1 = fmaxf(y1, v[2 * j + 1]);
    const f32 bw = S.m.hnh ? 0.5F * (x1 - x0) : x1 - x0, bh = y1 - y0;
    const f32 side = s_lk.emblem_size * fminf(bw, bh), ex = ps->cx, ey = 0.5F * (y0 + y1) + s_lk.emblem_y * bh;
    dr_flush();
    static UiDrawList dl;
    dl.count = 0;
    uidl_image(&dl, (ex - 0.5F * side) / S.g.k + S.g.ux0, (ey - 0.5F * side) / S.g.k + S.g.uy0, side / S.g.k, side / S.g.k, id, with_alpha(pc, a),
               UI_IMGF_CONTAIN);
    ui_render_draw(&dl, (u32)S.W, (u32)S.H);
}

// The disco tile (theme.toml `css_disco`, css_bg.h; the Rhythm Game theme): one fighter's tile on the roster at a time gets a flat fill
// under its art whose hue flickers (a new hue DISCO_STEPS times a second, each a step round the wheel). Each turn lasts DISCO_TURN
// seconds, faded in and out over DISCO_FADE; then the next turn's tile is drawn at random from the roster's other fighters (a hash of the
// turn's number and DISCO_SEED). Local presentation: the view's clock (S.time), nothing synced. Captures: SM_CSS_DISCO=1 turns it on
// without the theme, SM_CSS_DISCO_TIME=<seconds> sets its clock (a screenshot's clock stands still).
#define DISCO_TURN 5.0F
#define DISCO_FADE 0.4F
#define DISCO_STEPS 8.0F
#define DISCO_SEED 0x5D15C0u
static bool s_disco_on;
static struct { s32 turn, cell; } s_disco = { -1, -1 };

void css_disco_set(bool on) { s_disco_on = on; }

static bool disco_enabled(void)
{
    static s32 env = -1;
    if (env < 0) env = getenv("SM_CSS_DISCO") && atoi(getenv("SM_CSS_DISCO")) ? 1 : 0;
    return s_disco_on || env;
}
static f32 disco_time(void)
{
    const char *e = getenv("SM_CSS_DISCO_TIME");
    return e ? (f32)atof(e) : S.time;
}

// Before the tiles are drawn: the turn's fighter (a new turn: another one).
static void disco_tick(void)
{
    const s32 n = S.mc ? S.mc->ncells : 0;
    if (!disco_enabled() || n < 2) {
        s_disco.turn = -1, s_disco.cell = -1;
        return;
    }
    const s32 turn = (s32)floorf(disco_time() / DISCO_TURN);
    if (turn == s_disco.turn) return;
    u32 h = (u32)turn * 2654435761u ^ DISCO_SEED;
    h = (h ^ (h >> 15)) * 2246822519u;
    h ^= h >> 13;
    s32 c = (s32)(h % (u32)n);
    if (c == s_disco.cell) c = (c + 1) % n;
    s_disco.turn = turn, s_disco.cell = c;
}

// The disco tile's fill colour now (alpha 0: not this tile, or between turns).
static u32 disco_fill(s32 fighter)
{
    if (!disco_enabled() || fighter < 0 || fighter != s_disco.cell) return 0;
    const f32 t = disco_time(), ph = t - DISCO_TURN * floorf(t / DISCO_TURN);
    const f32 env = smooth01(fminf(fminf(ph, DISCO_TURN - ph) / DISCO_FADE, 1.0F));
    const f32 hue = floorf(t * DISCO_STEPS) * 0.137F;
    return hsv(hue - floorf(hue), 0.8F, 0.95F, (u32)(235.0F * env));
}

// The box's pop on locking in: its length (seconds). 0.32 until the 2026-12-20 playtest ("make the square size bob when you select a fighter
// happen faster"): the same shape in half the time.
#define PANEL_POP_S 0.16F

// The cells round a resting cursor (FB_DWELL_S in one cell): their fighters' full portraits in the default costume made ahead
// (bakedart_prefetch_full: the cell cache's, else composited in the frames' spare budget), so the next cell the cursor steps onto
// shows its picture on its first frame. CSS_NEIGHBOURS nearest; none while locked in, in Half n Half or in the train layout.
#define CSS_NEIGHBOURS 6
static void prefetch_neighbours(void)
{
    static struct { s32 slot; u64 since; } rest[CSSV_NP];
    if (s_style != PORTRAIT_STYLE_BAKED || !S.mc || S.mc->css.train || S.m.hnh) return;
    const u64 now = SDL_GetTicksNS();
    for (s32 i = 0; i < CSSV_NP; i++) {
        const Player *pl = &S.pl[i];
        if (!pl->active || pl->locked || pl->slot < 0) {
            rest[i].slot = -1;
            continue;
        }
        if (rest[i].slot != pl->slot) rest[i].slot = pl->slot, rest[i].since = now;
        if ((f32)(now - rest[i].since) * 1e-9F < FB_DWELL_S) continue;
        s32 best[CSS_NEIGHBOURS], nb = 0;
        f32 bd[CSS_NEIGHBOURS];
        for (s32 c = 0; c < s_ncells; c++) {
            const DCell *d = &s_cells[c];
            if (d->fighter < 0 || d->hidden || d->slot == pl->slot) continue;
            const f32 dd = (d->wx - pl->px) * (d->wx - pl->px) + (d->wy - pl->py) * (d->wy - pl->py);
            s32 k = nb < CSS_NEIGHBOURS ? nb++ : CSS_NEIGHBOURS;
            if (k == CSS_NEIGHBOURS && dd >= bd[CSS_NEIGHBOURS - 1]) continue;
            if (k == CSS_NEIGHBOURS) k = CSS_NEIGHBOURS - 1;
            for (; k > 0 && bd[k - 1] > dd; k--) best[k] = best[k - 1], bd[k] = bd[k - 1];
            best[k] = d->fighter, bd[k] = dd;
        }
        for (s32 k = 0; k < nb; k++) {
            s32 who;
            u32 flags;
            const s32 game = css_cell_top_game(&S.m, S.mc, best[k], &who, &flags);
            const s32 e = game >= 0 ? session_cell_entry(S.mc, best[k], game) : -1;
            if (e < 0 || !S.mc->roster[e].ok || S.mc->roster[e].kind > 0xFFFF) continue;
            bakedart_prefetch_full(game, S.mc->roster[e].kind, 0, fighter_id(&S.mc->roster[e]), S.m.theme_costume != 0);
        }
    }
}

static void draw_panel_hex(s32 i, s32 pass)
{
    f32 v[12], gl[12], cx, cy, r;
    if (!panel_poly(i, v, &cx, &cy, &r)) return;
    const Player *pl = &S.pl[i];
    const MenuState *m = &S.m;
    const SessionContent *c = S.mc;
    const f32 u = uu();
    const u32 pc = hexc(kPlayerRGB[i], 255);
    if (pl->locked) {   // locking in: the box pops (out, then back, over PANEL_POP_S) and keeps a glow in the player's colour
        const f32 t = clampf(pl->lock_t / PANEL_POP_S, 0.0F, 1.0F), pop = 1.0F + 0.09F * sinf(t * (f32)M_PI) * (1.0F - 0.3F * t);
        for (s32 k = 0; k < 6; k++) v[2 * k] = cx + (v[2 * k] - cx) * pop, v[2 * k + 1] = cy + (v[2 * k + 1] - cy) * pop;
        r *= pop;
    }
    if (pass == PANEL_PASS_BOX) {
        for (s32 k = 0; k < 6; k++) gl[2 * k] = cx + (v[2 * k] - cx) * 1.04F, gl[2 * k + 1] = cy + (v[2 * k + 1] - cy) * 1.04F;
        dr_outline(gl, 6, 12.0F * u, with_alpha(pc, s_lk.panel_glow));
        if (pl->locked) {   // the glow: wide soft outlines out from the edge, brightening as the box pops
            const f32 g = clampf(pl->lock_t / (PANEL_POP_S * 0.6F), 0.0F, 1.0F);
            static const f32 kW[4] = { 34.0F, 24.0F, 15.0F, 8.0F }, kA[4] = { 0.07F, 0.11F, 0.18F, 0.3F };
            for (s32 k = 0; k < 4; k++) dr_outline(v, 6, kW[k] * u, with_alpha(pc, kA[k] * g));
        }
        dr_poly(v, 6, pal(S.bg.paper, s_lk.panel_fill));
        for (s32 sl = 0; sl < (m->hnh ? 2 : 1); sl++) {   // the fighters' series emblems on the box's paper, under everything else in it
            PSlot ps;
            pslot(pl, i, sl, cx, r, &ps);
            if (!m->hnh) ps.cx = cx;   // (the box's middle: the WEEB TRASH picture's shift moves the fighter, not the box)
            draw_emblem(i, sl, &ps, v, pc);
        }
        dr_outline(v, 6, (s_lk.panel_outline + (pl->locked ? 1.5F : 0.0F)) * u, pc);
        if (m->hnh) {   // Half n Half: the box's two halves, the one being picked lit in the player's colour, the divider between them
            f32 x0 = v[0], x1 = v[0], y0 = v[1], y1 = v[1];
            for (s32 k = 1; k < 6; k++) x0 = fminf(x0, v[2 * k]), x1 = fmaxf(x1, v[2 * k]), y0 = fminf(y0, v[2 * k + 1]), y1 = fmaxf(y1, v[2 * k + 1]);
            const f32 mid = 0.5F * (x0 + x1);
            if (!m->ready[i]) {
                const bool second = css_hnh_second(m, i);
                dr_rect(second ? mid : x0, y0, 0.5F * (x1 - x0), y1 - y0, with_alpha(pc, 0.12F));
                dr_rect(second ? mid : x0, y0, 0.5F * (x1 - x0), 3.0F * u, with_alpha(pc, 0.9F));
            }
            dr_rect(mid - 0.75F * u, y0 + 0.05F * (y1 - y0), 1.5F * u, 0.9F * (y1 - y0), with_alpha(pc, 0.45F));
        }
        return;
    }
    if (c->css.wings && smooth01(pl->bs) < 0.97F) return;   // (a box still growing is the empty frame: its contents wait for its width)
    // The fighter's render is laid out in its frame: the square of radius fr about (cx, fcy); the hexagon's (its radius r, its middle) in the
    // hex layouts. In the wings (FRONTEND §3.13 "The wings' standing fighters") the frame is css_wing_frame's square (CssTune.wing_view_h, at
    // least the box's width), placed so the fighter's feet (the bake's framed box: bakeport.h BAKE_FRAME_*) stand on the box's bottom (on the
    // game tabs' top when the box has them): the fighter stands up out of a box shorter than it, over the roster (drawn after the cells),
    // its picture cut only at the box's bottom (spilling over its neighbours: the fighter pass, panel_order). The text (the franchise line, the
    // notes, the name, the costume) sits at the box's bottom in front of the fighter's legs, shadowed. The port's number, the CPU chips and
    // the game tabs stay in the box. Input is the box's alone (css_panel_hit): the cells under a standing fighter stay hoverable.
    f32 by1 = v[1];   // (the box's bottom)
    for (s32 k = 1; k < 6; k++) by1 = fmaxf(by1, v[2 * k + 1]);
    f32 fcy = cy, fr = r, tcy = cy, vb = by1;   // the frame's middle and radius, the text's anchor (the old box's middle), the feet's line
    const bool wg = c->css.wings;
    if (wg) {
        f32 hx, hy, hr;
        for (s32 g = 0; g < MGAME_COUNT; g++) {
            const UiRect tr = css_game_tab_rect(m, c, i, g);
            if (tr.w > 0.0F && css_panel_hex(m, c, i, &hx, &hy, &hr)) {
                vb = fminf(vb, cy + (tr.y - hy) * S.g.k - 0.3F * u);
                break;
            }
        }
        fr = 0.5F * css_wing_frame(&c->css) * r / c->css.panel_r;   // (r: the box's radius, popped)
        fcy = vb - 0.03F * r - (0.5F * BAKE_FRAME_FILL_H - BAKE_FRAME_RISE) * fr;   // (the framed box's bottom, the feet, a little over vb)
        tcy = vb - 0.87F * r;
    }
    // The hexagon window (FRONTEND §3.13 "The wings' hexagon window"; the layout's wing_frame = "hex", csslayout.h CssWingHex): the
    // fighter framed waist-up in a hexagon of the lattice's shape and tilt, hex_size of the standing frame's side tall, its lowest
    // corner on the feet's line, rising out of the box over the roster; the picture (still, render, live model) clipped to it.
    CssWingHex wh = { 0 };
    f32 hexp[12], hex_h = 0.0F, hex_cy = cy;
    if (wg) csslayout_wing_hex(c->css.games, &wh);
    const bool hexw = wg && wh.hex && !S.m.hnh;   // (Half n Half: no hexagon window)
    if (hexw) {
        hex_h = wh.size * 2.0F * fr;
        hex_cy = css_wing_hex(&c->css, hex_h, cx, vb - 0.03F * r, hexp);
    }
    const f32 note_y = wg ? tcy + 0.55F * r : cy - 0.66F * r;   // (the notes' line: the wings', right above the name)
    // the text over the fighter: in the wings four dark copies under it, a little off each way, outline it on the render
    #define PANEL_TEXT(x_, y_, h_, col_, s_)                                                                                       \
        do {                                                                                                                      \
            const f32 o_ = 0.07F * (h_) > 0.8F * u ? 0.07F * (h_) : 0.8F * u;                                                     \
            const u32 sh_ = rgba(0, 0, 0, (u32)(0.8F * (f32)((col_) >> 24)));                                                     \
            for (s32 d_ = 0; d_ < 4 && wg; d_++) dr_text_c((x_) + ((d_ & 1) ? o_ : -o_), (y_) + ((d_ & 2) ? o_ : -o_), (h_), sh_, (s_)); \
            dr_text_c((x_), (y_), (h_), (col_), (s_));                                                                             \
        } while (0)
    const s32 nsl = m->hnh ? 2 : 1;
    const f32 cx0 = cx;
    for (s32 sl = 0; sl < nsl; sl++) {   // (the box's fighters: one, or Half n Half's two, each about its own middle)
    PSlot ps;
    pslot(pl, i, sl, cx0, r, &ps);
    const f32 cx = ps.cx;
    const s32 cell = ps.cell, e = ps.e, ki = ps.ki;
    s32 game = ps.game, ck = ps.ck;   // (the fighter drawn: the pick's, or while its picture is on the way what the box showed: panel_art)
    const SessionFighter *f = ps.f;
    const bool any = ps.any;
    bool themed = ps.themed;
    if (any && pass == PANEL_PASS_FIGHTER) {
        if (!wg) dr_rect(cx - 0.42F * r, tcy + 0.30F * r, 0.84F * r, 1.5F * u, with_alpha(franchise_color(cell, 255), 0.8F));
        DrTex t;
        f32 asp;
        if (hexw) dr_poly(hexp, 6, pal(S.bg.paper, s_lk.panel_fill));   // (the window's backing, over the roster's cells)
        if (ps.art) {   // WEEB TRASH: the character's picture in the box's top right, behind the fighter (2026-12-22; it was over it, on the right)
            DrTex at;
            f32 aasp;
            if (weeb_art_tex(ps.art, &at, &aasp)) {
                f32 top = v[1];
                for (s32 k = 1; k < 6; k++) top = fminf(top, v[2 * k + 1]);
                const f32 rw = 0.8F * r, rh = fminf(1.1F * r, rw / aasp);
                const f32 iw = fminf(rw, rh * aasp), ih = iw / aasp;
                const f32 rx = cx0 + 0.85F * r - 0.5F * iw, ry = top + 0.06F * r + 0.5F * ih;
                const f32 q[8] = { rx - 0.5F * iw, ry - 0.5F * ih, rx + 0.5F * iw, ry - 0.5F * ih, rx + 0.5F * iw, ry + 0.5F * ih, rx - 0.5F * iw, ry + 0.5F * ih };
                dr_portrait(&at, q, 4, rx, ry, iw, ih, f && f->ok ? 1.0F : 0.5F, 1.0F);
                dr_outline(q, 4, 1.5F * u, with_alpha(pc, 0.9F));
                weeb_art_note(ps.art);
            }
        }
        bool fb_empty = false;
        const SessionFighter *const pf = f;   // (the pick, for the load log)
        const s32 pgame = game, pck = ck;
        const bool pthemed = themed;
        if (f && panel_art(ki, game, e, ck, themed, &t, &asp, &game, &f, &ck, &themed, &fb_empty)) {
            f32 clip[12];
            s32 nclip = 6;
            for (s32 k = 0; k < 6; k++) clip[2 * k] = cx0 + (v[2 * k] - cx0) * 0.94F, clip[2 * k + 1] = cy + (v[2 * k + 1] - cy) * 0.94F;
            f32 h = 1.3F * fr, w = h * asp, ay = fcy - 0.15F * fr, ax = cx;
            if (w > 1.6F * fr) h *= 1.6F * fr / w, w = 1.6F * fr;
            if (bakedart_is_tex(t.tex)) {   // a baked still is the hexagon's frame: the square holding the hexagon (the wings: the frame)
                f32 sq[3];
                if (wg) sq[2] = 2.0F * fr;
                else bake_frame_square(v, 6, cx, cy, sq);
                w = h = sq[2], ay = fcy;
            }
            const bool stand = wg && !hexw;
            f32 area[4] = { -1e6F, -1e6F, 1e6F, fcy + fr };   // (the live model's clip: no limit but the frame's bottom, the old square's)
            if (stand) {
                // the standing fighter (FRONTEND §3.13 "The wings' standing fighters"): no clip at the sides (the fighters spill over the
                // roster and their neighbours' boxes) nor at the top; the box's bottom (the tabs' top) kept. The fighter's own limits
                // (portrait_bake.toml draw_top, draw_left, draw_right: past the frame, in frames) cut the still and the live model alike.
                f32 lo = -1.0F, hi = (f32)S.W + 1.0F, top = -1.0F;
                BakeSpec sp;
                const bool has_sp = f->kind <= 0xFFFF && bakedart_spec(game, fighter_id(f), themed ? 0 : ck, &sp);
                if (has_sp) {
                    if (sp.has_limit[BAKE_LIMIT_TOP]) top = fmaxf(top, fcy - fr - sp.limit[BAKE_LIMIT_TOP] * 2.0F * fr);
                    if (sp.has_limit[BAKE_LIMIT_LEFT]) lo = fmaxf(lo, cx - fr - sp.limit[BAKE_LIMIT_LEFT] * 2.0F * fr);
                    if (sp.has_limit[BAKE_LIMIT_RIGHT]) hi = fminf(hi, cx + fr + sp.limit[BAKE_LIMIT_RIGHT] * 2.0F * fr);
                }
                const f32 rc[8] = { lo, top, hi, top, hi, vb, lo, vb };
                memcpy(clip, rc, sizeof rc), nclip = 4;
                area[0] = lo, area[1] = top, area[2] = hi;
                // the player's frame (bakeport.h bake_player_frame): the bake's square placed again so the body (not the box the whole
                // pose fills: an arm or a weapon held out) is on the frame's middle and the feet-to-head height sets the size, then the
                // fighter's player_zoom / player_offset; an affine of the square, so the still and the live model move together
                BakedTex bt;
                if (bakedart_is_tex(t.tex) && ck < 256 && bakedart_full(game, f->kind, ck, fighter_id(f), themed, &bt) == BAKEDART_READY && bt.tex == t.tex) {
                    const bool hd = has_sp && sp.has_head;
                    const f32 *head = hd ? sp.head : bt.head_method != BAKE_HEAD_NONE ? bt.bake_head : NULL;
                    f32 pf[3];
                    bake_player_frame(bt.bake_body, head, bt.bake_feet_x, has_sp ? &sp : NULL, pf);
                    static u64 logged[CSSV_NP];   // ($SM_CSS_FRAME_LOG: each port's frame once per fighter and costume, for the reports)
                    const u64 key = (u64)(u32)game << 40 | (u64)(u32)f->kind << 8 | (u64)(u32)ck << 1 | 1u;
                    if (SDL_getenv("SM_CSS_FRAME_LOG") && logged[i] != key) {
                        logged[i] = key;
                        SDL_Log("css frame: P%d %s game %d: scale %.3f at (%.3f, %.3f); body x %.3f..%.3f y %.3f..%.3f, head %s y %.3f x mid %.3f, feet x %.3f, "
                                "axis %.3f (the box fit's middle %.3f)", (int)i + 1, fighter_id(f), (int)game, (double)pf[2], (double)pf[0], (double)pf[1],
                                (double)bt.bake_body[0], (double)bt.bake_body[2], (double)bt.bake_body[1], (double)bt.bake_body[3],
                                head ? (hd ? "marked" : "bake") : "none", head ? (double)head[1] : -1.0, head ? 0.5 * (double)(head[0] + head[2]) : -1.0,
                                (double)bt.bake_feet_x, (double)bake_body_axis(bt.bake_body, head, bt.bake_feet_x),
                                0.5 * (double)(bt.bake_body[0] + bt.bake_body[2]));
                    }
                    const f32 side = 2.0F * fr;
                    w = h = side * pf[2];
                    ax = cx - fr + side * (pf[0] + 0.5F * pf[2]);
                    ay = fcy - fr + side * (pf[1] + 0.5F * pf[2]);
                }
            }
            if (S.models) {   // the live model's draw area: in the standing frame grown by CSS_LIVE_MARGIN frames and cut to the limits
                if (stand) models_css_sequence_area(S.models, ki, CSS_LIVE_MARGIN * 2.0F * fr / fmaxf(w, 1.0F), area);
                else models_css_sequence_area(S.models, ki, 0.0F, NULL);
                // a group's cell (the team preview): its others cut to the box (the front fighter keeps its own area), and the player's frame
                // square for the front one's own framing (models.h models_css_sequence_team); the hexagon window's mask cuts them all already
                if (stand) {
                    f32 bx0 = v[0], bx1 = v[0], by0 = v[1];
                    for (s32 k = 1; k < 6; k++) bx0 = fminf(bx0, v[2 * k]), bx1 = fmaxf(bx1, v[2 * k]), by0 = fminf(by0, v[2 * k + 1]);
                    const f32 box[4] = { bx0, by0, bx1, vb }, frame[3] = { cx - fr, fcy - fr, 2.0F * fr };
                    models_css_sequence_team(S.models, ki, box, frame);
                } else models_css_sequence_team(S.models, ki, NULL, NULL);
                // the motion's objects and effects (Steve's house, a wall of flames) are cut to the player's box interior (the hexagon in the hexagon
                // layout) and drawn behind the fighter; his own body, hair and held weapon are not (models.h models_css_sequence_props_clip)
                // only the fighters in kBoxedProps (2026-12-17): the rest's trails, vehicles and weapons draw past the box's edges
                if (stand && !hexw && box_cuts_props(fighter_id(f))) {   // (the hexagon window's mask already cuts the whole model to the hexagon)
                    f32 pk[12];
                    const f32 *src = v;
                    for (s32 k = 0; k < 6; k++) pk[2 * k] = src[2 * k], pk[2 * k + 1] = (f32)S.H - src[2 * k + 1];
                    models_css_sequence_props_clip(S.models, ki, pk, 6);
                } else models_css_sequence_props_clip(S.models, ki, NULL, 0);
            }
            if (hexw) {   // the window's framing: the portrait's crop zoomed out to the hips (css_hex_framing), its box the hexagon's
                hex_window_place(game, f, ck, themed, &t, asp, hex_h, cx, hex_cy, css_wing_hex_aspect(&c->css), &wh, &ax, &ay, &w, &h);
                memcpy(clip, hexp, sizeof clip);
                f32 mk[12];   // (the live model's mask: the hexagon in framebuffer pixels, origin bottom-left)
                for (s32 k = 0; k < 6; k++) mk[2 * k] = hexp[2 * k], mk[2 * k + 1] = S.H - hexp[2 * k + 1];
                mesh_viewport_mask(mk, 6);
            }
            f32 still = handoff(ki, game, f, ck, themed, ax, ay, w, h, &t);   // the 3D panel taking over a baked still
            if (hexw) mesh_viewport_mask(NULL, 0);
            if (f == pf && ck == pck && game == pgame && themed == pthemed) lp_note(ki, game, f->kind, ck, themed, still < 1.0F ? LP_MODEL : LP_IMAGE);
            else lp_note(ki, pgame, pf->kind, pck, pthemed, LP_HELD);
            if (still > 0.0F && still <= 1.0F && handoff_able(game, f, &t)) {
                // a still the 3D model may take over from: drawn as the model is, without the palette's grade
                DrComposite keep, plain;
                dr_flush();
                dr_composite_get(&keep);
                plain = keep;
                plain.grade = plain.duo = plain.rim = plain.ishadow = 0.0F;
                plain.black = 0.0F, plain.white = 1.0F, plain.gamma = 1.0F, plain.bright = 0.0F, plain.contrast = 1.0F;
                dr_composite(&plain);
                dr_portrait(&t, clip, nclip, ax, ay, w, h, (f->ok ? 1.0F : 0.5F) * still, 1.0F);
                dr_flush();
                dr_composite(&keep);
            } else if (still > 0.0F) {
                dr_portrait(&t, clip, nclip, ax, ay, w, h, (f->ok ? 1.0F : 0.5F) * still, 1.0F);
            }
        } else if (f && f->ok && game == MGAME_SSB64) {
            // SSB64 has no renders: its live model, on the turntable (models.c), over the frame's middle (in the wings its feet on the line)
            dr_flush();
            static UiDrawList dl;
            dl.count = 0;
            f32 my = wg ? vb - 0.03F * r - 1.15F * fr : fcy - 0.85F * fr, mh = 1.15F * fr;
            if (hexw) {   // the hexagon window: no crop to frame from (a turntable): its panel CSS_HEX_TURNTABLE window heights tall, its bottom
                          // (the feet) CSS_HEX_TURNTABLE_LOW under the window's, so the window shows the upper part; masked to the hexagon
                mh = CSS_HEX_TURNTABLE * hex_h, my = hex_cy + (0.5F + CSS_HEX_TURNTABLE_LOW) * hex_h - mh;
                f32 mk[12];
                for (s32 k = 0; k < 6; k++) mk[2 * k] = hexp[2 * k], mk[2 * k + 1] = S.H - hexp[2 * k + 1];
                mesh_viewport_mask(mk, 6);
            }
            f32 bx = (cx - 0.5F * (1.24F / 1.15F) * mh) / S.g.k + S.g.ux0, by = my / S.g.k + S.g.uy0, bw = (1.24F / 1.15F) * mh / S.g.k, bh = mh / S.g.k;
            uidl_model(&dl, bx, by, bw, bh, UI_MODEL_CSS_FIGHTER,
                       (u32)(u8)f->kind | (u32)(u8)ck << 8 | (u32)ki << 16 |
                           (u32)((ps.sel ? UI_MODELF_SELECTED : 0) | (themed ? UI_MODELF_THEME : 0)) << 24, 0,
                       f->kind > 255 ? UI_MODEL_KIND_EXT | (u32)f->kind : 0);
            ui_render_draw(&dl, (u32)S.W, (u32)S.H);
            if (hexw) mesh_viewport_mask(NULL, 0);
            lp_note(ki, game, f->kind, ck, themed, LP_MODEL);
        } else if (fb_empty) {
            lp_note(ki, game, f->kind, ck, themed, LP_EMPTY);   // (its picture on the way: the box empty a moment before the placeholder)
        } else {
            if (f) lp_note(ki, game, f->kind, ck, themed, LP_PLACEHOLDER);
            u32 cc = hsv((f32)(c->css.franchise[cell] < 0 ? 0 : c->css.franchise[cell]) * 0.618034F + 0.07F + (f32)ck * 0.125F, 0.55F, 0.75F, 255);
            if (hexw) dr_figure(cx, hex_cy - 0.42F * hex_h, 0.9F * hex_h, cc, fighter_variant(cell));
            else dr_figure(cx, fcy - 0.62F * fr, 0.9F * fr, cc, fighter_variant(cell));
        }
        if (hexw) dr_outline(hexp, 6, s_lk.panel_outline * u, with_alpha(pc, 0.85F));   // the window's edge, the player's colour
    }
    }   // (the slot loop)
    if (pass != PANEL_PASS_TEXT) return;
    for (s32 sl = 0; sl < nsl; sl++) {
    PSlot ps;
    pslot(pl, i, sl, cx0, r, &ps);
    const f32 cx = ps.cx;
    const s32 cell = ps.cell, e = ps.e;
    const SessionFighter *f = ps.f;
    const bool any = ps.any;
    const s32 ck = ps.ck;
    if (any) {
        const char *name = f ? session_costume_label(c, e, ck) : c->cells[cell].label;
        dr_font_look(s_lk.name_font);   // (the fighters' names in one face, the cells' rings' too: Rajdhani Bold by default)
        f32 th = fit_text(0.1F * r, 1.3F * r, name);
        PANEL_TEXT(cx, tcy + 0.62F * r, th, fg(f && f->ok ? 1.0F : 0.5F), name);   // (low, where the costume dots were)
        dr_font(DR_FONT_UI);
        const bool picking = m->hnh && sl == (css_hnh_second(m, i) ? 1 : 0) && !m->ready[i];   // (the slot being picked: why a lock would be refused)
        const char *why = !f                                     ? "NOT IN THIS GAME"
                          : !f->ok                               ? "NOT RUNNABLE YET"
                          : picking                              ? css_hnh_why(m, c, i)
                                                                 : NULL;
        if (css_is_cpu(m, i)) {
            // (its chips sit where these notes would)
        } else if (why) PANEL_TEXT(cx, note_y, 0.055F * r, f && f->ok ? hexc(0xebaa3c, 230) : fg(0.6F), why);
        // (no specials note, no costume label, no franchise line: the box shows the fighter and its name only)
    } else if (m->hnh) {   // (Half n Half: the slot waiting for its pick)
        dr_text_c(cx, cy - 0.05F * r, 0.12F * r, fg(0.5F), sl ? "PICK FIGHTER 2" : "PICK FIGHTER 1");
    } else {
        dr_text_c(cx, cy - 0.05F * r, 0.14F * r, fg(0.5F), "---");
    }
    }   // (the slot loop)
    if (m->hnh) {   // Half n Half: each half's number and where it stands (the text pass: over the fighters, shadowed)
        f32 top = v[1];
        for (s32 k = 1; k < 6; k++) top = fminf(top, v[2 * k + 1]);
        const bool second = css_hnh_second(m, i);
        for (s32 sl = 0; sl < 2; sl++) {
            const f32 sx = cx0 + (sl ? 0.675F : -0.675F) * r;
            const bool locked = sl == 0 ? second : m->ready[i] != 0, cur = !m->ready[i] && sl == (second ? 1 : 0);
            char t[40];
            snprintf(t, sizeof t, "FIGHTER %d", sl + 1);
            dr_font(DR_FONT_TITLE);
            const f32 tx = sx + (sl ? 0.0F : 0.22F * r);   // (the first's tag clear of the box's "P1")
            PANEL_TEXT(tx, top + 0.15F * r, 0.085F * r, cur ? pc : fg(locked ? 0.9F : 0.5F), t);
            dr_font(DR_FONT_UI);
            const char *st = locked ? (sl == 1 ? "LOCKED (B: UNLOCK)" : "LOCKED") : cur ? (sl == 1 ? "PICKING (B: FIGHTER 1)" : "PICKING (A: LOCK)") : "NEXT";
            PANEL_TEXT(tx, top + 0.255F * r, 0.058F * r, locked ? hexc(0x8cdca0, 230) : cur ? with_alpha(pc, 0.95F) : fg(0.5F), st);
        }
    }
    #undef PANEL_TEXT
    const s32 game = m->game[i];
    // the game picker: the synced tabs (A on one), lit for this player's game
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        UiRect tr = css_game_tab_rect(m, c, i, g);
        if (tr.w <= 0.0F) continue;
        f32 x, y;
        to_px(tr.x, tr.y, &x, &y);
        // the tabs ride the hexagon (its pop-in and the grid's waves)
        f32 hx, hy, hr;
        if (css_panel_hex(m, c, i, &hx, &hy, &hr)) {
            f32 ox, oy;
            to_px(hx, hy, &ox, &oy);
            x += cx - ox, y += cy - oy;
        }
        f32 w = tr.w * S.g.k, h = tr.h * S.g.k;
        bool on = g == game;
        dr_rect(x, y, w, h, on ? pc : with_alpha(pal(S.bg.fg, 1.0F), 0.12F));
        f32 th2 = fit_text(h * 0.6F, w * 0.9F, session_game_label(g));
        dr_text_c(x + w * 0.5F, y + (h - th2) * 0.5F, th2, on ? rgba(0, 0, 0, 255) : fg(0.7F), session_game_label(g));
    }
    draw_mii_boxes(i, cx, cy, r);
    if (css_is_cpu(m, i)) {
        draw_cpu_chips(i, cx, cy, r);
    } else {
        char label[8];
        snprintf(label, sizeof label, "P%d", i + 1);
        dr_font(DR_FONT_TITLE);
        if (c->css.wings) {   // the wings' box: the number in its top left corner
            f32 left = v[0], top = v[1];
            for (s32 k = 1; k < 6; k++) left = fminf(left, v[2 * k]), top = fminf(top, v[2 * k + 1]);
            dr_text(left + 0.1F * r, top + 0.08F * r, 0.1F * r, pc, label);
        } else dr_text_c(cx, cy - 0.84F * r, 0.1F * r, pc, label);
        dr_font(DR_FONT_UI);
    }
}

// Players not in: a hint where their hexagon would come in.
static void draw_join_hints(void)
{
    const MenuState *m = &S.m;
    const f32 u = uu();
    if (S.mc->css.wings) {   // the wings: no outlines for the ports not in; one "+ CPU" in the last box's bottom right corner, riding it as it grows and slides
        s32 last = CSSV_NP - 1;
        while (last >= 0 && !m->active[last]) last--;
        for (s32 i = 0; i < CSSV_NP && last >= 0; i++) {
            UiRect tr = css_cpu_toggle_rect(m, S.mc, i);
            f32 hx, hy, hr, tx, ty;
            if (m->active[i] || tr.w <= 0.0F || !css_panel_hex(m, S.mc, last, &hx, &hy, &hr)) continue;
            to_px(hx, hy, &tx, &ty);
            const f32 sx = smooth01(S.pl[last].bs);
            f32 bx, by, bw, bh;
            synced_px(tr, i, false, 0.0F, 0.0F, &bx, &by, &bw, &bh);
            bx += S.pl[last].bx - tx + (sx - 1.0F) * 0.9F * hr * S.g.k * (m->hnh ? CSS_HNH_BOX_K : 1.0F);
            if (sx < 0.6F) continue;
            s32 hot = cursor_over(tr);
            chip(bx, by, bw, bh, with_alpha(hexc(kPlayerRGB[i], 255), 0.6F), false, hot, hot >= 0 ? "A: ADD CPU" : "+ CPU");
        }
        return;
    }
    for (s32 i = 0; i < CSSV_NP; i++) {
        f32 hx, hy, hr, x, y;
        if (m->active[i] || S.pl[i].pop_t > 0.0F || !css_panel_hex(&S.m, S.mc, i, &hx, &hy, &hr)) continue;
        to_px(hx, hy, &x, &y);
        {   // A here (a joined player's cursor): a CPU on this port
            UiRect tr = css_cpu_toggle_rect(m, S.mc, i);
            if (tr.w > 0.0F && css_joined_mask(m)) {
                f32 bx, by, bw, bh;
                synced_px(tr, i, false, 0.0F, 0.0F, &bx, &by, &bw, &bh);
                s32 hot = cursor_over(tr);
                chip(bx, by, bw, bh, with_alpha(hexc(kPlayerRGB[i], 255), 0.6F), false, hot, hot >= 0 ? "A: ADD CPU" : "+ CPU");
            }
        }
        char t[24];
        snprintf(t, sizeof t, "P%d", i + 1);
        if (S.mc->css.wings) {   // the wings: an empty box's outline where the player's comes in
            const f32 r0 = hr * S.g.k, hw = 0.9F * r0 * (m->hnh ? CSS_HNH_BOX_K : 1.0F), hh = 0.9F * r0 * S.mc->css.panel_k;
            dr_rect(x - hw, y - hh, 2.0F * hw, 2.0F * hh, pal(S.bg.paper, 0.45F * ui_k()));
            dr_frame(x - hw, y - hh, 2.0F * hw, 2.0F * hh, 2.0F * u, with_alpha(hexc(kPlayerRGB[i], 255), 0.5F * ui_k()));
            dr_font(DR_FONT_TITLE);
            dr_text_c(x, y - 0.35F * r0, 0.28F * r0, with_alpha(hexc(kPlayerRGB[i], 255), 0.85F * ui_k()), t);
            dr_font(DR_FONT_UI);
            dr_text_c(x, y + 0.12F * r0, 0.16F * r0, fg(0.6F * ui_k()), "PRESS A");
            continue;
        }
        if (S.mc->css.strip) {   // the bottom row: an empty hexagon's outline where the player's comes in
            f32 v[12], r = hr * S.g.k;
            for (s32 k = 0; k < 6; k++) {
                const f32 a = S.g.th + (f32)k * (f32)M_PI / 3.0F;
                v[2 * k] = x + r * cosf(a), v[2 * k + 1] = y + r * sinf(a);
            }
            dr_poly(v, 6, pal(S.bg.paper, 0.45F));
            dr_outline(v, 6, 2.0F * u, with_alpha(hexc(kPlayerRGB[i], 255), 0.5F));
            dr_font(DR_FONT_TITLE);
            dr_text_c(x, y - 0.35F * r, 0.28F * r, with_alpha(hexc(kPlayerRGB[i], 255), 0.85F), t);
            dr_font(DR_FONT_UI);
            dr_text_c(x, y + 0.12F * r, 0.16F * r, fg(0.6F), "PRESS A");
            continue;
        }
        f32 h = 16.0F * u, x0 = fmaxf(8.0F * u, 0.0F);
        dr_rect(0.0F, y - 14.0F * u, x0 + dr_text_w(9.0F * u, "PRESS A") + 22.0F * u, 34.0F * u, pal(S.bg.paper, 0.55F));
        dr_font(DR_FONT_TITLE);
        dr_text(x0, y - 10.0F * u, h * 0.8F, with_alpha(hexc(kPlayerRGB[i], 255), 0.8F), t);
        dr_font(DR_FONT_UI);
        dr_text(x0 + 2.0F * u, y + 7.0F * u, 9.0F * u, fg(0.6F), "PRESS A");
    }
}

// The stock count (and the cross-game rules when the content shows them): no bar along the bottom (FRONTEND §3.13 "The stock count"),
// boxes of their own at the synced rects (css_rules_rect: the room the players' row keeps at its left end), drawn as the players'
// boxes are, rising from below with them in the flow; and the banner.
// The strip under the players' row (CssTune.bottom_h, 0 none): padding between the boxes and the screen's bottom edge, the old rules
// bar's look; it drops away with the chrome.
static void draw_bottom_strip(void)
{
    const f32 bh = S.mc->css.tune.bottom_h;
    if (bh <= 0.0F) return;
    const f32 u = uu();
    f32 x0, y0;
    to_px(0.0F, UI_SPACE_H - bh, &x0, &y0);
    y0 += (1.0F - ui_k()) * (S.H - y0 + 4.0F * u);
    dr_rect(0.0F, y0, S.W, S.H - y0, pal(S.bg.paper, 0.72F));
    dr_rect(0.0F, y0, S.W, 1.5F * u, fg(0.25F));
}

static void draw_bar(void)
{
    const MenuState *m = &S.m;
    const SessionContent *c = S.mc;
    const f32 u = uu();
    const f32 kb = ui_k(), obx = (1.0F - kb) * S.W;   // (the banner leaves to the right)
    const f32 rise = smooth01(clampf(kb * 1.4F, 0.0F, 1.0F)), pulse = 0.8F + 0.2F * sinf(S.time * 6.0F);   // (the boxes' rise: panel_poly)
    for (s32 r = -1; r < CSS_XG_RULES && kb > 0.0F; r++) {
        UiRect rr = r < 0 ? css_rules_rect(c) : css_xg_rect(c, r);
        if (rr.w <= 0.0F) continue;
        f32 x, y;
        to_px(rr.x, rr.y, &x, &y);
        const f32 w = rr.w * S.g.k, h = rr.h * S.g.k;
        y = S.H + 4.0F * u + (y - S.H - 4.0F * u) * rise;
        const bool live = r < 0 || css_rule_live(m, c);
        s32 who = -1;   // (the first player pointing at it: its colour lights it, as the Random button's)
        for (s32 p = 0; p < CSSV_NP && who < 0; p++)
            if (m->active[p] && ui_hit(rr, m->cursor_x[p], m->cursor_y[p])) who = p;
        const u32 lit = who >= 0 ? hexc(kPlayerRGB[who], 255) : fg(live ? 0.55F : 0.25F);
        const f32 q[8] = { x, y, x + w, y, x + w, y + h, x, y + h };
        if (who >= 0) {
            const f32 g = 3.0F * u, o[8] = { x - g, y - g, x + w + g, y - g, x + w + g, y + h + g, x - g, y + h + g };
            dr_outline(o, 4, 9.0F * u, with_alpha(lit, 0.3F * pulse));
        }
        dr_rect(x, y, w, h, pal(S.bg.paper, s_lk.panel_fill));
        if (r < 0 && who >= 0) {   // (the half A presses: left one fewer, right one more)
            const f32 hx = m->cursor_x[who] < rr.x + 0.5F * rr.w ? x : x + 0.5F * w;
            dr_rect(hx, y, 0.5F * w, h, with_alpha(lit, 0.16F));
        }
        dr_outline(q, 4, (who >= 0 ? s_lk.panel_outline + 1.0F : s_lk.panel_outline) * u, lit);
        if (r >= 0 || w > 2.0F * h) {   // a wide box (a cross-game rule's toggle): its label on one line
            const char *t = css_rule_label(m, r);
            f32 t2 = fit_text(h * 0.5F, w * 0.9F, t);
            dr_text_c(x + w * 0.5F, y + (h - t2) * 0.5F, t2, fg(live ? 0.95F : 0.45F), t);
            continue;
        }
        // the stock count's box (tall and narrow): the count big in the middle between its arrows, STOCK (or STOCKS) over it
        const u8 n = m->stocks < CSS_STOCKS_MIN ? CSS_STOCKS_MIN : m->stocks > CSS_STOCKS_MAX ? CSS_STOCKS_MAX : m->stocks;
        char num[8];
        snprintf(num, sizeof num, "%u", (unsigned)n);
        const char *cap = n == 1 ? "STOCK" : "STOCKS";
        const f32 cx = x + 0.5F * w, cy = y + 0.56F * h;
        dr_font(DR_FONT_TITLE);
        const f32 nh = fit_text(0.36F * h, 0.46F * w, num);
        dr_text_c(cx, cy - 0.5F * nh, nh, who >= 0 ? lit : fg(0.95F), num);
        dr_font(DR_FONT_UI);
        const f32 ch = fit_text(0.1F * h, 0.86F * w, cap);
        dr_text_c(cx, y + 0.1F * h, ch, fg(0.7F), cap);
        const f32 ah = fit_text(0.2F * h, 0.24F * w, "<");
        dr_text_c(x + 0.13F * w, cy - 0.5F * ah, ah, fg(0.8F), "<");
        dr_text_c(x + 0.87F * w, cy - 0.5F * ah, ah, fg(0.8F), ">");
    }
    // the banner: ready, or why it can't start
    bool mixed = css_mixed(m, c), ready = m->css_phase == CSS_READY || m->css_phase == CSS_START;
    if (mixed || ready) {
        f32 bh = 70.0F * u, y = S.H * 0.47F - bh * 0.5F;
        dr_rect(obx, y, S.W, bh, mixed ? rgba(150, 95, 20, 225) : with_alpha(pal(ui_accent(), 1.0F), 0.88F));
        dr_rect(obx, y - 3.0F * u, S.W, 2.0F * u, fg(0.8F));
        dr_rect(obx, y + bh + 1.0F * u, S.W, 2.0F * u, fg(0.8F));
        const char *t = mixed ? "THIS MIX ISN'T SUPPORTED" : "READY TO FIGHT";
        dr_font(DR_FONT_TITLE);
        f32 h = fit_text(mixed ? 18.0F * u : 34.0F * u, S.W * 0.9F, t);
        dr_text_c(S.W * 0.5F + obx, y + (bh - h) * 0.5F - (mixed ? 0.0F : 6.0F * u), h, pal(S.bg.paper, 1.0F), t);
        dr_font(DR_FONT_UI);
        if (!mixed) dr_text_c(S.W * 0.5F + obx, y + bh - 17.0F * u, 11.0F * u, pal(S.bg.paper, 0.9F), "PRESS START");
    }
}

// ---- the background API ----

// The theme names (fsession.h kThemeBgNames) and the presets they stand for. A game backdrop's name (themebd.h) draws its backdrop
// (bd_bg) and stands for its preset only when the backdrop can't be made (its game's files not open).
static const char *const kThemeBg[][2] = { { "default", "10_flame_tunnel" }, { "rainbow", "rainbow" }, { "night", "10_flame_tunnel_violet" },
                                           { "sunset", "10_flame_tunnel_sky_dawn" }, { "grid", "grid" }, { "flag", "flag_dark" },
                                           { "melee_menu", "10_flame_tunnel" }, { "brawl_css", "10_flame_tunnel" },
                                           { "brawl_subspace", "10_flame_tunnel_violet" }, { "ssb64_css", "10_flame_tunnel" },
                                           { "sm4sh_flame", "10_flame_tunnel_gold" }, { "ultimate_flame", "10_flame_tunnel_sky_golden" },
                                           { "trophy_rain:melee", "10_flame_tunnel" }, { "trophy_rain:brawl", "10_flame_tunnel" },
                                           { "trophy_rain:sm4sh", "10_flame_tunnel" }, { "mlg", "rainbow" }, { "dmca", "10_flame_tunnel_violet" },
                                           { "roster_spin:ssb64", "10_flame_tunnel" }, { "ultimate_smash", "10_flame_tunnel_crimson" }, { "sm4sh_css", "10_flame_tunnel_gold" },
                                           { "sm4sh_sky", "10_flame_tunnel_gold" }, { "ultimate_css", "10_flame_tunnel_sky_golden" } };
// The preset file a theme background name stands for: a name with a look ("brawl_css@brawl_dark_navy": a game backdrop and the preset
// that colours the screen over it and the backdrop itself, bd_*) is that preset; else the table's (the name itself when not in it).
static const char *bg_preset_name(const char *preset)
{
    static char look[64];
    const char *l = themebd_look_name(preset);
    if (l && strlen(l) < sizeof look) return snprintf(look, sizeof look, "%s", l), look;
    for (size_t i = 0; i < sizeof kThemeBg / sizeof kThemeBg[0]; i++)
        if (!strcmp(preset, kThemeBg[i][0])) return kThemeBg[i][1];
    return preset;
}
static char s_req_preset[256] = "default", s_req_image[1024];
static u8 *s_req_bytes;   // css_bg_set_image_bytes (owned)
static size_t s_req_len;

bool css_bg_try(const char *preset)
{
    if (!preset || !preset[0]) return false;
    const char *name = bg_preset_name(preset);
    BgParams p;
    if (!bg_preset_load(&p, name)) return false;
    snprintf(s_req_preset, sizeof s_req_preset, "%s", preset);
    s_flag_req = !strcmp(preset, "flag");
    s_bd_req = themebd_id(preset);
    snprintf(S.bg_want, sizeof S.bg_want, "%s", name);
    S.bg_want_set = true;
    return true;
}
void css_bg_set(const char *preset)
{
    if (!css_bg_try(preset)) css_bg_try("default");
}
void css_bg_set_window(const char *bg)
{
    s_win_req = bg && bg[0] ? themebd_id(bg) : NULL;
}
void css_bg_set_image(const char *path)
{
    snprintf(s_req_image, sizeof s_req_image, "%s", path ? path : "");
    free(s_req_bytes), s_req_bytes = NULL, s_req_len = 0;
    S.img_want = true;
}
void css_bg_set_image_bytes(const unsigned char *bytes, size_t len)
{
    free(s_req_bytes), s_req_bytes = NULL, s_req_len = 0;
    if (bytes && len && (s_req_bytes = malloc(len))) memcpy(s_req_bytes, bytes, len), s_req_len = len;
    snprintf(s_req_image, sizeof s_req_image, "%s", s_req_bytes ? "(bytes)" : "");
    S.img_want = true;
}
void css_bg_set_video(Video *v)
{
    if (S.video == v) return;
    S.video = v;
    S.vid_serial = 0;
    if (!v) bg_brightness_override(NULL), S.img_want = true;   // (the image's map comes back with it)
}
void css_bg_current(const char **preset, const char **image)
{
    if (preset) *preset = s_req_preset;
    if (image) *image = s_req_image;
}


// ---- the Random button (FRONTEND §3.13 "Random") ----
//
// The synced wide hexagon (css_random_poly) at the bottom right: a big "?" at its top left, RANDOM at its bottom
// left, and on its right the room theme's random_art (css_random_set_*: an image, or a clip the theme player loops
// muted), cropped to cover; without one, the button's own: slow stripes in the background's accent under a faint
// "?". Lit by the players whose cursors are over it (MenuState.rnd_hover), a flash when one picks from it.

#define TV_EASE_S 0.25F     // the idle look (the bad signal, tvfx.h) eases in and out over this
#define TV_SALT 0x7E1E7u   // (the TV's signal on the view's clock; the stage select's has its own)
static struct {
    char req[1024];          // css_random_set_image: a file ("" none), "(bytes)" for s_rnd.bytes
    u8 *bytes;               // css_random_set_image_bytes (owned)
    size_t len;
    bool want;               // (re)load the image on the next frame drawn
    uintptr_t img_tex, vid_tex;
    s32 img_w, img_h;
    bool tv_live;            // the TV is hovered with its sound in (the app's): the picture plays clean
    f32 mono;                // 0 clean .. 1 the idle look (the bad signal, tvfx.h), eased (draw_random)
    u32 held_frame;          // the TvFx frame of the picture shown (choppy: a new one only when the frame changes)
    uintptr_t noise_tex;
    u32 noise_w, noise_h, noise_seed;
    Video *video, *tv;       // the theme's clip; the TV channel's (css_random_set_tv: drawn in its place while set)
    u32 vid_w, vid_h, vid_serial;
    u8 picked;               // the players whose lock came from the button, last frame
    f32 flash;               // seconds since one picked
} s_rnd = { .flash = 10.0F };

void css_random_set_image(const char *path)
{
    snprintf(s_rnd.req, sizeof s_rnd.req, "%s", path ? path : "");
    free(s_rnd.bytes), s_rnd.bytes = NULL, s_rnd.len = 0;
    s_rnd.want = true;
}
void css_random_set_image_bytes(const unsigned char *bytes, size_t len)
{
    free(s_rnd.bytes), s_rnd.bytes = NULL, s_rnd.len = 0;
    if (bytes && len && (s_rnd.bytes = malloc(len))) memcpy(s_rnd.bytes, bytes, len), s_rnd.len = len;
    snprintf(s_rnd.req, sizeof s_rnd.req, "%s", s_rnd.bytes ? "(bytes)" : "");
    s_rnd.want = true;
}
void css_random_set_video(Video *v)
{
    s_rnd.video = v;
    s_rnd.vid_serial = 0;
}
void css_random_set_tv(Video *v, bool live)
{
    s_rnd.tv_live = live;
    if (s_rnd.tv == v) return;
    s_rnd.tv = v;
    s_rnd.vid_serial = 0;
}

// Every theme-derived value the view holds, as one line (cssview.h cssview_theme_state; the theme-switch test compares it with a fresh start's).
// The look's and the style's values as hashes: the effective (global under the theme's overrides) and the resolved one (unset keys from the
// background and the style).
static u64 look_hash(const CssLook *l, u64 h)
{
    for (s32 k = 0; k < kCssLookKeyCount; k++) {
        const CssLookKey *key = &kCssLookKeys[k];
        const size_t sz = key->type == CSS_LK_C ? 3 * sizeof(f32) : key->type == CSS_LK_G ? CSS_LOOK_GAMES * sizeof(f32) : sizeof(f32);
        h = sm_hash64(css_look_cptr(l, key), sz, h);
        const u8 on = css_look_is_set(l, k);
        h = sm_hash64(&on, 1, h);
    }
    return h;
}
void cssview_theme_state(char *out, size_t n)
{
    const bool pend = S.bg_want_set;
    if (pend && bg_preset_load(&S.bg, S.bg_want)) snprintf(S.bg_name, sizeof S.bg_name, "%s", S.bg_want);   // (what the next frame draws)
    S.bg_want_set = false;
    if (pend) s_flagbg = s_flag_req && !gfx_backend_is_gl();
    tl_ensure();
    look_resolve();
    u64 st = 1469598103934665603ull;
    for (s32 i = 0; i < css_style_key_count(); i++) st = sm_hash64(css_style_key_cptr(&g_css_style, i), sizeof(f32), st);
    snprintf(out, n, "preset=%s bg=%s pal=%016llx image=%s video=%d backdrop=%s flag=%d window=%s disco=%d train_rel=%d theme_look=%s look=%016llx "
             "style=%016llx resolved=%016llx random=%s random_video=%d",
             s_req_preset, S.bg_name, (unsigned long long)sm_hash64(&S.bg, sizeof S.bg, 7), s_req_image[0] ? s_req_image : "-", S.video != NULL,
             s_bd_req ? s_bd_req : "-", (int)(s_flag_req && !gfx_backend_is_gl()), s_win_req ? s_win_req : "-", (int)s_disco_on, (int)s_train_rel,
             s_tl.name[0] ? s_tl.name : "-", (unsigned long long)look_hash(&s_look, 3), (unsigned long long)st,
             (unsigned long long)look_hash(&s_lk, 5), s_rnd.req[0] ? s_rnd.req : "-", s_rnd.video != NULL);
}

// ---- RGBA8 textures of the select screen's own (the random art, the image and clip backgrounds), on either backend ----
// gpu: the upload goes through the ring (a picture over 10 MB is halved first), is recorded at once (the open pass splits) and the
// mips are made on the GPU. A failure (the frame's budget) returns 0: the caller tries again next frame.
static void ctex_free(uintptr_t t)
{
    if (!t) return;
#ifdef SM_GPU
    if (!gfx_backend_is_gl()) {
        SDL_ReleaseGPUTexture(gfx_gpu_device(cg_dev()), (SDL_GPUTexture *)t);
        return;
    }
#endif
    GLuint g = (GLuint)t;
    glDeleteTextures(1, &g);
}

#ifdef SM_GPU
static uintptr_t gctex_new(u32 w, u32 h, const u8 *px, bool mips)
{
    GfxDevice *dev = cg_dev();
    u8 *tmp = NULL;
    while ((size_t)w * h * 4 > (10u << 20) && w > 1 && h > 1) {   // (the ring's slot is 16 MB: a 2x2 box until it fits)
        const u32 nw = w / 2, nh = h / 2;
        u8 *n = malloc((size_t)nw * nh * 4);
        if (!n) break;
        for (u32 y = 0; y < nh; y++)
            for (u32 x = 0; x < nw; x++)
                for (u32 c = 0; c < 4; c++) {
                    const u8 *a = px + (((size_t)2 * y) * w + 2 * x) * 4 + c;
                    n[((size_t)y * nw + x) * 4 + c] = (u8)(((u32)a[0] + a[4] + a[(size_t)w * 4] + a[(size_t)w * 4 + 4] + 2) / 4);
                }
        free(tmp);
        tmp = n, px = n, w = nw, h = nh;
    }
    u32 levels = 1;
    if (mips)
        for (u32 n = w > h ? w : h; n > 1; n >>= 1) levels++;
    SDL_GPUTextureCreateInfo ci;
    SDL_zero(ci);
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    ci.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | (mips ? SDL_GPU_TEXTUREUSAGE_COLOR_TARGET : 0);
    ci.width = w, ci.height = h, ci.layer_count_or_depth = 1, ci.num_levels = levels;
    SDL_GPUTexture *t = SDL_CreateGPUTexture(gfx_gpu_device(dev), &ci);
    uintptr_t out = 0;
    if (t) {
        SDL_GPUTextureRegion r;
        SDL_zero(r);
        r.texture = t, r.w = w, r.h = h, r.d = 1;
        if (gfx_gpu_upload_texture(dev, &r, px, (size_t)w * h * 4)) {
            gfx_gpu_pass_sync(dev);   // (recorded now: a draw right after samples it)
            if (mips) gfx_gpu_generate_mips(dev, t);
            out = (uintptr_t)t;
        } else {
            SDL_ReleaseGPUTexture(gfx_gpu_device(dev), t);
        }
    }
    free(tmp);
    return out;
}
#endif

static GLuint rnd_texture_gl(GLuint tex, u32 w, u32 h, const u8 *px, bool mips)
{
    if (!tex) glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (mips) glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

static uintptr_t rnd_texture(uintptr_t tex, u32 w, u32 h, const u8 *px, bool mips)
{
#ifdef SM_GPU
    if (!gfx_backend_is_gl()) {
        ctex_free(tex);
        return gctex_new(w, h, px, mips);
    }
#endif
    return rnd_texture_gl((GLuint)tex, w, h, px, mips);
}

// Put a w x h RGBA picture in *tex: into the texture when it is that size (cw x ch), else a new one.
static void rnd_update(uintptr_t *tex, u32 cw, u32 ch, u32 w, u32 h, const u8 *px)
{
    if (*tex && w == cw && h == ch && !gfx_backend_is_gl()) {
#ifdef SM_GPU
        SDL_GPUTextureRegion r;
        SDL_zero(r);
        r.texture = (SDL_GPUTexture *)*tex, r.w = w, r.h = h, r.d = 1;
        if (gfx_gpu_upload_texture(cg_dev(), &r, px, (size_t)w * h * 4)) gfx_gpu_pass_sync(cg_dev());
#endif
    } else if (*tex && w == cw && h == ch) {
        glBindTexture(GL_TEXTURE_2D, (GLuint)*tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glBindTexture(GL_TEXTURE_2D, 0);
    } else {
        *tex = rnd_texture(*tex, w, h, px, false);
    }
}

// The art this frame: the clip's latest picture, else the image; false for the drawn default.
static bool rnd_art(DrTex *t, f32 *aspect)
{
    if (s_rnd.want) {
        s_rnd.want = false;
        ctex_free(s_rnd.img_tex), s_rnd.img_tex = 0;
        if (s_rnd.req[0]) {
            int w, h, n;
            u8 *px = s_rnd.bytes ? stbi_load_from_memory(s_rnd.bytes, (int)s_rnd.len, &w, &h, &n, 4) : smimg_load(s_rnd.req, &w, &h, &n, 4);
            if (px) {
                s_rnd.img_tex = rnd_texture(0, (u32)w, (u32)h, px, true), s_rnd.img_w = w, s_rnd.img_h = h;
                if (!s_rnd.img_tex) s_rnd.want = true;   // (gpu: the upload budget; again next frame)
                stbi_image_free(px);
            } else {
                SDL_Log("cssview: random art %s: %s (the drawn default)", s_rnd.req, stbi_failure_reason());
            }
        }
    }
    u32 w = 0, h = 0, serial = 0;
    Video *const vid = s_rnd.tv ? s_rnd.tv : s_rnd.video;
    const u8 *px = vid ? video_picture(vid, &w, &h, &serial) : NULL;
    if (px && w && h) {
        // the TV under the bad signal is choppy: it takes a new picture only when the signal's frame changes (the clip plays on unseen
        // between); clean, or with nothing shown yet, every new picture
        const f32 mono = vid == s_rnd.tv ? s_rnd.mono : 0.0F;
        TvFx fx;
        tvfx_at(&fx, mono, (f64)S.time, TV_SALT);
        const bool held = mono > 0.0F && s_rnd.vid_tex && w == s_rnd.vid_w && h == s_rnd.vid_h && fx.frame == s_rnd.held_frame;
        if (!held && (!s_rnd.vid_tex || w != s_rnd.vid_w || h != s_rnd.vid_h || serial != s_rnd.vid_serial)) {
            s_rnd.held_frame = fx.frame;
            rnd_update(&s_rnd.vid_tex, s_rnd.vid_w, s_rnd.vid_h, w, h, px);
            s_rnd.vid_w = w, s_rnd.vid_h = h, s_rnd.vid_serial = serial;
        }
        *t = (DrTex){ s_rnd.vid_tex, false, false, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
        *aspect = (f32)w / (f32)h;
        return true;
    }
    if (!s_rnd.img_tex) return false;
    *t = (DrTex){ s_rnd.img_tex, false, false, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
    *aspect = (f32)s_rnd.img_w / (f32)(s_rnd.img_h ? s_rnd.img_h : 1);
    return true;
}

// The idle TV's look (FRONTEND "The TV"; 2026-12-17 monochrome and static, 2026-12-20 the bad signal: "make it distorted and choppy until
// you hover over it"): the picture through tvfx.h while no cursor is on the button, clean when one is. `mono` eases 0 (clean) .. 1 (the
// whole distortion); only the TV's picture has it.
static f32 rnd_mono(void) { return s_rnd.tv && s_rnd.vid_tex ? s_rnd.mono : 0.0F; }

// The static: a small grey noise picture, new for each seed the signal gives.
static bool tv_noise(DrTex *t, u32 seed)
{
    enum { NW = 160, NH = 90 };
    // tinted by the theme's accent (2026-12-20 "make the static from the tv more blue/theme color tinted"): each grain's grey times the accent
    // normalised to its brightest channel, mixed a tenth back toward grey; the texture is remade when the accent changes
    f32 tint[3];
    const f32 am = fmaxf(fmaxf(ui_accent()[0], ui_accent()[1]), fmaxf(ui_accent()[2], 1e-3F));
    u32 key = seed;
    for (s32 ch = 0; ch < 3; ch++) {
        tint[ch] = 0.1F + 0.9F * clampf(ui_accent()[ch] / am, 0.0F, 1.0F);
        key = key * 16777619u ^ (u32)(tint[ch] * 255.0F);
    }
    if (!s_rnd.noise_tex || key != s_rnd.noise_seed) {
        static u8 px[NW * NH * 4];
        u32 x = seed | 1u;
        for (s32 i = 0; i < NW * NH; i++) {
            x ^= x << 13, x ^= x >> 17, x ^= x << 5;
            const f32 v = 40.0F + (f32)((x >> 8) & 255u) * 110.0F / 255.0F;   // (a narrow range: the static is low contrast too)
            for (s32 ch = 0; ch < 3; ch++) px[4 * i + ch] = (u8)(v * tint[ch] + 0.5F);
            px[4 * i + 3] = 255;
        }
        rnd_update(&s_rnd.noise_tex, s_rnd.noise_w, s_rnd.noise_h, NW, NH, px);
        s_rnd.noise_w = NW, s_rnd.noise_h = NH, s_rnd.noise_seed = key;
    }
    if (!s_rnd.noise_tex) return false;
    *t = (DrTex){ s_rnd.noise_tex, false, false, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
    return true;
}

static s32 clip_convex(f32 *p, s32 n, const f32 *c, s32 m, s32 max);

// A strip across the picture's rows: from `a0` to `a1` along n (from the centre), cut to the convex `clip`. Returns its corner count.
static s32 tv_strip(f32 *q, const f32 *clip, s32 n, f32 cx, f32 cy, f32 ux, f32 uy, f32 umid, f32 L, f32 a0, f32 a1)
{
    const f32 nx = -uy, ny = ux, bx = cx + ux * umid, by = cy + uy * umid;
    q[0] = bx - ux * L + nx * a0, q[1] = by - uy * L + ny * a0, q[2] = bx + ux * L + nx * a0, q[3] = by + uy * L + ny * a0;
    q[4] = bx + ux * L + nx * a1, q[5] = by + uy * L + ny * a1, q[6] = bx - ux * L + nx * a1, q[7] = by - uy * L + ny * a1;
    return clip_convex(q, 4, clip, n, 32);
}

// The picture `t` (its centre cx, cy, its size w x h, its width along (ux, uy)) cut to the convex `clip` (n corners, pixels) and seen
// through the bad signal `fx` (tvfx.h): the rows in TVFX_BANDS bands, each shifted sideways by its own amount and the whole slipped
// down by the roll; each band's shade, the hum bar, the scanlines and the static over it. The composite is the caller's (plain for the
// TV and the stage select). At amount 0 it is the picture alone.
// `rw` x `rh`: what the signal's shifts (picture widths) and slips (picture heights) are measured in: the picture's own size for the TV, a
// tile's for the stage select's tiles (cssview_tv_tiles: the picture is the whole screen, each tile a window on it).
static void tv_draw_in(const DrTex *t, const f32 *clip, s32 n, f32 cx, f32 cy, f32 w, f32 h, f32 ux, f32 uy, f32 alpha, const TvFx *fx, f32 rw, f32 rh)
{
    if (fx->amount <= 0.001F) {
        dr_portrait_rot(t, clip, n, cx, cy, w, h, ux, uy, alpha, 0.0F);
        return;
    }
    const f32 nx = -uy, ny = ux;
    f32 n0 = 1e30F, n1 = -1e30F, u0 = 1e30F, u1 = -1e30F;   // the clip's extent across the rows and along them, from the centre
    for (s32 k = 0; k < n; k++) {
        const f32 dx = clip[2 * k] - cx, dy = clip[2 * k + 1] - cy, a = dx * nx + dy * ny, b = dx * ux + dy * uy;
        n0 = fminf(n0, a), n1 = fmaxf(n1, a), u0 = fminf(u0, b), u1 = fmaxf(u1, b);
    }
    if (n1 - n0 < 1.0F) return;
    const f32 umid = 0.5F * (u0 + u1), L = 0.5F * (u1 - u0) + 2.0F, bh = (n1 - n0) / (f32)TVFX_BANDS, roll = fx->roll * rh;
    f32 q[2 * 32];
    dr_portrait_open(true);   // (the bands meet: no inner shadow or rim along their cuts)
    for (s32 b = 0; b < TVFX_BANDS; b++) {
        const f32 a0 = n0 + (f32)b * bh, a1 = b == TVFX_BANDS - 1 ? n1 : a0 + bh + 0.5F;   // (a half pixel over the next: no seams)
        const s32 m = tv_strip(q, clip, n, cx, cy, ux, uy, umid, L, a0, a1);
        if (m < 3) continue;
        const f32 sh = fx->shift[b] * rw, dn = roll + fx->lift[b] * rh;
        dr_portrait_rot(t, q, m, cx + ux * sh + nx * dn, cy + uy * sh + ny * dn, w, h, ux, uy, alpha, 0.0F);
    }
    dr_flush();
    dr_portrait_open(false);
    for (s32 b = 0; b < TVFX_BANDS; b++) {   // the bands' shades
        if (fabsf(fx->shade[b]) < 0.01F) continue;
        const f32 a0 = n0 + (f32)b * bh;
        const s32 m = tv_strip(q, clip, n, cx, cy, ux, uy, umid, L, a0, a0 + bh);
        if (m >= 3) dr_poly(q, m, fx->shade[b] < 0.0F ? rgba(0, 0, 0, (u32)(255.0F * -fx->shade[b] * alpha)) : rgba(255, 255, 255, (u32)(255.0F * fx->shade[b] * alpha)));
    }
    if (fx->bar_a > 0.0F) {   // the hum bar: a soft light band rolling down (three steps of a ramp)
        for (s32 k = 0; k < 3; k++) {
            const f32 hb = fx->bar_h * (n1 - n0) * (1.0F - 0.3F * (f32)k), c0 = n0 + fx->bar_y * (n1 - n0);
            const s32 m = tv_strip(q, clip, n, cx, cy, ux, uy, umid, L, c0 - 0.5F * hb, c0 + 0.5F * hb);
            if (m >= 3) dr_poly(q, m, rgba(255, 255, 255, (u32)(255.0F * fx->bar_a * 0.4F * alpha)));
        }
    }
    if (fx->scan > 0.0F) {   // the scanlines: a dark line every 3 px
        const f32 step = 3.0F;
        for (f32 a = n0; a < n1 && (a - n0) < 3000.0F; a += step) {
            const s32 m = tv_strip(q, clip, n, cx, cy, ux, uy, umid, L, a, a + 1.0F);
            if (m >= 3) dr_poly(q, m, rgba(0, 0, 0, (u32)(255.0F * fx->scan * alpha)));
        }
    }
    dr_flush();
    DrTex nt;
    if (fx->noise > 0.0F && tv_noise(&nt, fx->seed)) {   // the static, stretched over the clip
        DrComposite cur, tinted;   // (its own tint kept: the picture's grey duotone, tv_quiet, would take the accent back out of it)
        dr_composite_get(&cur);
        tinted = cur, tinted.duo = 0.0F;
        dr_composite(&tinted);
        f32 c[2 * 32];
        memcpy(c, clip, sizeof(f32) * 2 * (size_t)(n < 32 ? n : 32));
        dr_portrait_rot(&nt, c, n < 32 ? n : 32, cx + ux * umid + nx * 0.5F * (n0 + n1), cy + uy * umid + ny * 0.5F * (n0 + n1), u1 - u0, n1 - n0, ux, uy,
                        fx->noise * alpha, 1.0F);
        dr_flush();
        dr_composite(&cur);
    }
}

static void tv_draw(const DrTex *t, const f32 *clip, s32 n, f32 cx, f32 cy, f32 w, f32 h, f32 ux, f32 uy, f32 alpha, const TvFx *fx)
{
    tv_draw_in(t, clip, n, cx, cy, w, h, ux, uy, alpha, fx, w, h);
}

// The signal's grey (TvFx.quiet; 2026-12-20 "low contrast and very hue desaturated"): the composite's duotone onto a narrow grey ramp (dark
// 0.12 .. light 0.38: about a quarter of the picture's range) with a tenth of the theme's accent in it, by `k`. `c` is a plain composite.
static void tv_quiet(DrComposite *c, f32 k)
{
    if (k <= 0.0F) return;
    static const f32 lv[3] = { 0.12F, 0.23F, 0.38F };
    for (s32 j = 0; j < 3; j++) {
        f32 *d = j == 0 ? c->dark : j == 1 ? c->mid : c->bright_col;
        for (s32 ch = 0; ch < 3; ch++) d[ch] = lv[j] * (0.9F + 0.2F * clampf(ui_accent()[ch], 0.0F, 1.0F));
    }
    c->duo = clampf(k, 0.0F, 1.0F);
}

// The TV's picture where the button shows it: tv_draw through the idle look's signal (clean while hovered), under the plain composite
// (the theme's own clip and image art have no signal: mono is 0 for them).
static void rnd_picture(const DrTex *t, const f32 *clip, s32 n, f32 cx, f32 cy, f32 w, f32 h, f32 ux, f32 uy, f32 a)
{
    DrComposite keep, plain;
    dr_flush();
    dr_composite_get(&keep);
    plain = keep;
    plain.grade = plain.duo = plain.rim = plain.ishadow = 0.0F;
    plain.black = 0.0F, plain.white = 1.0F, plain.gamma = 1.0F, plain.bright = 0.0F, plain.contrast = 1.0F;
    TvFx fx;
    tvfx_at(&fx, rnd_mono(), (f64)S.time, TV_SALT);
    tv_quiet(&plain, fx.quiet);
    dr_composite(&plain);
    tv_draw(t, clip, n, cx, cy, w, h, ux, uy, a, &fx);
    dr_flush();
    dr_composite(&keep);
}

// ---- the WEEB TRASH picture beside a fighter (weebart.h) ----
// Each picture's texture is made when first asked for and kept (a few at once: one per box); a file that can't be read is asked for once.
static struct {
    char path[CREDIT_PATH];
    uintptr_t tex;
    s32 w, h;
    bool failed;
} s_wa[16];
static s32 s_wa_next;
static const WeebArt *s_wa_shown[CSSV_NP * 2];   // the pictures drawn this frame (css_art_shown)
static s32 s_wa_nshown;

static bool weeb_art_tex(const WeebArt *a, DrTex *t, f32 *aspect)
{
    s32 k = -1;
    for (s32 j = 0; j < 16; j++)
        if (s_wa[j].path[0] && !strcmp(s_wa[j].path, a->image)) k = j;
    if (k < 0) {   // (the oldest entry out)
        k = s_wa_next++ % 16;
        ctex_free(s_wa[k].tex);
        memset(&s_wa[k], 0, sizeof s_wa[k]);
        snprintf(s_wa[k].path, sizeof s_wa[k].path, "%s", a->image);
        int w, h, n;
        u8 *px = smimg_load(a->image, &w, &h, &n, 4);
        if (px) {
            s_wa[k].tex = rnd_texture(0, (u32)w, (u32)h, px, true), s_wa[k].w = w, s_wa[k].h = h;
            if (!s_wa[k].tex) s_wa[k].path[0] = 0;   // (gpu: the upload budget; again next frame)
            stbi_image_free(px);
        } else s_wa[k].failed = true;
    }
    if (!s_wa[k].tex || s_wa[k].failed || s_wa[k].h <= 0) return false;
    *t = (DrTex){ s_wa[k].tex, false, false, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
    *aspect = (f32)s_wa[k].w / (f32)s_wa[k].h;
    return true;
}

static void weeb_art_note(const WeebArt *a)
{
    for (s32 j = 0; j < s_wa_nshown; j++)
        if (s_wa_shown[j] == a) return;
    if (s_wa_nshown < (s32)(sizeof s_wa_shown / sizeof s_wa_shown[0])) s_wa_shown[s_wa_nshown++] = a;
}

s32 cssview_art_shown(const WeebArt **out, s32 max)
{
    s32 n = s_wa_nshown < max ? s_wa_nshown : max;
    for (s32 j = 0; j < n; j++) out[j] = s_wa_shown[j];
    return n;
}

// The wings layout's button: the hexagon turned with the rows (csslattice.c wing_hex), its left part the black one with the "?" and RANDOM
// standing up it, as wide as the whole button is at eight boxes; what the row of boxes leaves of the button beyond that is the theme's
// picture, pushed to the right as the left part is pushed in.
static void draw_random_wings(const f32 *v, f32 a, s32 who, u32 lit, f32 pulse)
{
    const f32 u = uu(), ux = S.mc ? S.mc->css.tc : CSS_LAT_COS, uy = S.mc ? S.mc->css.ts : CSS_LAT_SIN, nx = -uy, ny = ux;   // (the rows' tilt)
    const f32 cx = 0.5F * (v[0] + v[6]), cy = 0.5F * (v[1] + v[7]);
    const f32 ha = (v[0] - cx) * ux + (v[1] - cy) * uy, hb = (v[2] - cx) * nx + (v[3] - cy) * ny, hh = 2.0F * hb;
    const f32 slice = css_wing_slice(&S.mc->css) * S.g.k;
    const f32 xd = fminf(-ha + slice, ha), flat = (v[2] - cx) * ux + (v[3] - cy) * uy, sl = ha - flat;   // the divider and the flat edges' half length
#define WX(x, y) (cx + (x) * ux + (y) * nx)
#define WY(x, y) (cy + (x) * uy + (y) * ny)
    const f32 hx = xd < -ha ? 0.0F : fminf(1.0F, (ha - fabsf(xd)) / fmaxf(sl, 0.01F));   // (the hexagon's half height at the divider, over hb)
    const f32 yd = hb * hx;
    if (xd < ha - 0.5F) {   // the media's part: the hexagon right of the divider
        f32 media[16], mi[16], mcx, mcy;
        s32 nm = 0;
        const f32 qx[8] = { xd, -flat, flat, ha, flat, -flat, xd, 0 }, qy[8] = { -yd, -hb, -hb, 0.0F, hb, hb, yd, 0 };
        for (s32 k = 0; k < 7; k++) {
            if (k > 0 && k < 6 && qx[k] <= xd) continue;   // (a corner left of the divider is cut off)
            media[2 * nm] = WX(qx[k], qy[k]), media[2 * nm + 1] = WY(qx[k], qy[k]), nm++;
        }
        inset(media, nm, 0.94F, mi, &mcx, &mcy);
        f32 mx0 = 1e30F, my0 = 1e30F, mx1 = -1e30F, my1 = -1e30F;
        for (s32 k = 0; k < nm; k++) mx0 = fminf(mx0, mi[2 * k]), mx1 = fmaxf(mx1, mi[2 * k]), my0 = fminf(my0, mi[2 * k + 1]), my1 = fmaxf(my1, mi[2 * k + 1]);
        DrTex t;
        f32 asp;
        if (rnd_art(&t, &asp)) {   // the picture keeps its size (laid for the widest button) and is anchored at the right end: the left part pushes it, it isn't scaled
            f32 h = 2.0F * hb, w = h * asp;
            const f32 full = h * (16.0F / 9.0F);
            if (w < full) w = full, h = w / asp;
            rnd_picture(&t, mi, nm, WX(ha - 0.5F * w, 0.0F), WY(ha - 0.5F * w, 0.0F), w, h, ux, uy, a);   // (turned with the button, its right end at the corner)
        } else {   // the default: drifting stripes in the accent's tones
            dr_poly(mi, nm, with_alpha(pal(ui_accent(), 1.0F), 0.30F * a));
            const f32 sw = 0.16F * 2.0F * hb, drift = fmodf(S.time * 0.35F * 2.0F * hb, 2.0F * sw);
            for (s32 k = -12; k < 12; k++) {
                const f32 s0 = (f32)k * 2.0F * sw + drift, dx = ux + 0.55F * nx, dy = uy + 0.55F * ny, L = 8.0F * hb;
                f32 band[2 * 32] = { mcx + dx * s0 - nx * L, mcy + dy * s0 - ny * L, mcx + dx * (s0 + sw) - nx * L, mcy + dy * (s0 + sw) - ny * L,
                                     mcx + dx * (s0 + sw) + nx * L, mcy + dy * (s0 + sw) + ny * L, mcx + dx * s0 + nx * L, mcy + dy * s0 + ny * L };
                const s32 n = clip_convex(band, 4, mi, nm, 32);
                if (n >= 3) dr_poly(band, n, with_alpha(pal(ui_accent(), 1.0F), 0.22F * a));
            }
        }
        const f32 lw = 2.0F * u, tx = WX(xd, -yd), ty = WY(xd, -yd), bx = WX(xd, yd), by = WY(xd, yd);
        f32 q[8] = { tx - ux * lw * 0.5F, ty - uy * lw * 0.5F, tx + ux * lw * 0.5F, ty + uy * lw * 0.5F,
                     bx + ux * lw * 0.5F, by + uy * lw * 0.5F, bx - ux * lw * 0.5F, by - uy * lw * 0.5F };
        dr_poly(q, 4, with_alpha(lit, 0.6F * a));
    }
    if (who >= 0) {
        f32 o[12];
        inset(v, 6, 1.015F, o, NULL, NULL);
        dr_outline(o, 6, 9.0F * u, with_alpha(lit, 0.3F * pulse * a));
    }
    dr_outline(v, 6, (who >= 0 ? 3.5F : 2.5F) * u, with_alpha(lit, a));
    if (s_rnd.flash < 0.35F) dr_poly(v, 6, rgba(255, 255, 255, (u32)(170.0F * (1.0F - s_rnd.flash / 0.35F) * a)));
    // the black part's type: a "?" centred on the line between the two corners next to the left point
    dr_font(DR_FONT_TITLE);
    const f32 qh = 0.26F * hh, qw = dr_text_w(qh, "?");
    dr_text_rot(WX(-flat - 0.5F * qw, -0.5F * qh), WY(-flat - 0.5F * qw, -0.5F * qh), qh, who >= 0 ? lit : with_alpha(pal(ui_accent(), 1.0F), a), "?", S.g.th);
    dr_font(DR_FONT_UI);
#undef WX
#undef WY
}

static void draw_random(f32 dt)
{
    const MenuState *m = &S.m;
    f32 ru[12], v[12];
    if (!css_random_poly(m, S.mc, ru) || S.u <= 0.0F) return;
    const f32 u = uu(), a = clampf(S.u * 1.6F - 0.6F, 0.0F, 1.0F), slide = (1.0F - smooth01(a)) * 40.0F * u;
    for (s32 k = 0; k < 6; k++) to_px(ru[2 * k], ru[2 * k + 1], &v[2 * k], &v[2 * k + 1]), v[2 * k] += slide;
    // who is on it (the first player's colour lights it), and a flash when someone picks from it
    s32 who = -1;
    for (s32 p = 0; p < CSSV_NP; p++)
        if (m->active[p] && (m->rnd_hover >> p & 1u) && who < 0) who = p;
    const u8 picked = (u8)(m->rnd_pick & css_joined_mask(m));
    if (picked & (u8)~s_rnd.picked) s_rnd.flash = 0.0F;
    s_rnd.picked = picked;
    s_rnd.flash += dt;
    {   // the TV's idle look eases with whether it is live
        const bool clean = s_rnd.tv_live || (m->rnd_hover & css_joined_mask(m)) != 0;   // (a cursor on the button: any player's)
        const f32 target = s_rnd.tv && !clean ? 1.0F : 0.0F, step = (S.instant ? 1.0F : dt / TV_EASE_S);
        s_rnd.mono = target > s_rnd.mono ? fminf(target, s_rnd.mono + step) : fmaxf(target, s_rnd.mono - step);
    }
    if (S.instant) s_rnd.flash = 10.0F;
    const f32 pulse = 0.8F + 0.2F * sinf(S.time * 6.0F);
    const u32 lit = who >= 0 ? hexc(kPlayerRGB[who], 255) : fg(0.55F);
    f32 gl[12], cx, cy;
    inset(v, 6, 1.04F, gl, &cx, &cy);
    dr_outline(gl, 6, 12.0F * u, who >= 0 ? with_alpha(lit, 0.3F * pulse * a) : fg(0.12F * a));
    dr_poly(v, 6, pal(S.bg.paper, s_lk.random_fill * a));
    if (S.mc->css.wings) {
        draw_random_wings(v, a, who, lit, pulse);
        return;
    }
    // the frame along the rows: origin the left corner, ux the rows' direction, n across them (down)
    const f32 ux = cosf(S.g.th), uy = sinf(S.g.th), nx = -uy, ny = ux, ox = v[6], oy = v[7];
    const f32 top = (v[9] - oy) * ny + (v[8] - ox) * nx, bot = (v[5] - oy) * ny + (v[4] - ox) * nx, hh = bot - top;
    const f32 f = 0.40F;   // the divider: this far along the top and bottom edges
    const f32 tx = v[8] + (v[10] - v[8]) * f, ty = v[9] + (v[11] - v[9]) * f, bx = v[4] + (v[2] - v[4]) * f, by = v[5] + (v[3] - v[5]) * f;
    f32 media[10] = { tx, ty, v[10], v[11], v[0], v[1], v[2], v[3], bx, by }, mi[10], mcx, mcy;
    inset(media, 5, 0.94F, mi, &mcx, &mcy);
    f32 mx0 = 1e30F, my0 = 1e30F, mx1 = -1e30F, my1 = -1e30F;
    for (s32 k = 0; k < 5; k++) mx0 = fminf(mx0, mi[2 * k]), mx1 = fmaxf(mx1, mi[2 * k]), my0 = fminf(my0, mi[2 * k + 1]), my1 = fmaxf(my1, mi[2 * k + 1]);
    DrTex t;
    f32 asp;
    if (rnd_art(&t, &asp)) {
        // the theme's picture, upright, covering the media area's box and cut to it, without the palette's grade
        f32 w = mx1 - mx0, h = w / asp;
        if (h < my1 - my0) h = my1 - my0, w = h * asp;
        rnd_picture(&t, mi, 5, 0.5F * (mx0 + mx1), 0.5F * (my0 + my1), w, h, 1.0F, 0.0F, a);
    } else {
        // the default: stripes across the rows in the accent's two tones, drifting, under a big faint "?"
        dr_poly(mi, 5, with_alpha(pal(ui_accent(), 1.0F), 0.30F * a));
        const f32 sw = 0.16F * hh, drift = fmodf(S.time * 0.35F * hh, 2.0F * sw);
        for (s32 k = -12; k < 12; k++) {
            const f32 s0 = (f32)k * 2.0F * sw + drift;
            // a band between s0 and s0 + sw along the slanted axis (the rows' direction, tilted to the divider's)
            const f32 dx = ux + 0.55F * nx, dy = uy + 0.55F * ny, L = 4.0F * hh;
            f32 band[2 * 32] = { mcx + dx * s0 - nx * L, mcy + dy * s0 - ny * L, mcx + dx * (s0 + sw) - nx * L, mcy + dy * (s0 + sw) - ny * L,
                                 mcx + dx * (s0 + sw) + nx * L, mcy + dy * (s0 + sw) + ny * L, mcx + dx * s0 + nx * L, mcy + dy * s0 + ny * L };
            s32 n = clip_convex(band, 4, mi, 5, 32);
            if (n >= 3) dr_poly(band, n, with_alpha(pal(ui_accent(), 1.0F), 0.22F * a));
        }
        dr_font(DR_FONT_TITLE);
        const f32 qh = 0.72F * hh, qw = dr_text_w(qh, "?"), qx = 0.5F * (mx0 + mx1), qy = 0.5F * (my0 + my1);
        dr_text_rot(qx - ux * 0.5F * qw - nx * 0.5F * qh, qy - uy * 0.5F * qw - ny * 0.5F * qh, qh, fg(0.16F * a), "?", S.g.th);
        dr_font(DR_FONT_UI);
    }
    // the divider, the outline (the hovering player's colour), the flash
    {
        f32 d[4] = { tx, ty, bx, by };
        const f32 lw = 2.0F * u;
        f32 q[8] = { d[0] - ux * lw * 0.5F, d[1] - uy * lw * 0.5F, d[0] + ux * lw * 0.5F, d[1] + uy * lw * 0.5F,
                     d[2] + ux * lw * 0.5F, d[3] + uy * lw * 0.5F, d[2] - ux * lw * 0.5F, d[3] - uy * lw * 0.5F };
        dr_poly(q, 4, with_alpha(lit, 0.6F * a));
    }
    if (who >= 0) {
        f32 o[12];
        inset(v, 6, 1.015F, o, NULL, NULL);
        dr_outline(o, 6, 9.0F * u, with_alpha(lit, 0.3F * pulse * a));
    }
    dr_outline(v, 6, (who >= 0 ? 3.5F : 2.5F) * u, with_alpha(lit, a));
    if (s_rnd.flash < 0.35F) dr_poly(v, 6, rgba(255, 255, 255, (u32)(170.0F * (1.0F - s_rnd.flash / 0.35F) * a)));
    // the type: a big "?" at the top left, RANDOM along the bottom left, both along the rows
    dr_font(DR_FONT_TITLE);
    {
        const f32 lu = (v[8] - ox) * ux + (v[9] - oy) * uy;   // the upper-left corner, along the rows
        const f32 qh = 0.62F * hh, x0 = lu + 0.02F * hh, y0 = top + 0.06F * hh;
        dr_text_rot(ox + ux * x0 + nx * y0, oy + uy * x0 + ny * y0, qh, who >= 0 ? lit : with_alpha(pal(ui_accent(), 1.0F), a), "?", S.g.th);
        const f32 bu = (v[4] - ox) * ux + (v[5] - oy) * uy, du = (bx - ox) * ux + (by - oy) * uy;   // lower-left corner, divider
        const f32 rh = fit_text(0.2F * hh, (du - bu) - 0.12F * hh, "RANDOM"), x1 = bu + 0.04F * hh, y1 = bot - 0.08F * hh - rh;
        dr_text_rot(ox + ux * x1 + nx * y1, oy + uy * x1 + ny * y1, rh, fg(0.95F * a), "RANDOM", S.g.th);
    }
    dr_font(DR_FONT_UI);
}

// The image background: decoded on the frame after the request (stb_image), a GL texture drawn to cover the
// window, and its luminance as the grid's brightness map.
static const char *kImageGLSL =
    "#ifdef VERTEX\n"
    "out vec2 v_uv;\n"
    "uniform vec4 u_cover;   // uv scale, offset\n"
    "void main() { vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)); v_uv = vec2(p.x, 1.0 - p.y) * u_cover.xy + u_cover.zw;\n"
    "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n"
    "#endif\n"
    "#ifdef FRAGMENT\n"
    "in vec2 v_uv;\n"
    "uniform sampler2D u_tex;\n"
    "layout(location = 0) out vec4 o;\n"
    "void main() { o = vec4(texture(u_tex, v_uv).rgb, 1.0); }\n"
    "#endif\n";

#ifdef SM_GPU
static CgProg s_img_gpu;
#endif
// The cover program (S.img_prog != 0 once it is there; gpu: one pipeline into the canvas, built here, at the first image).
static void img_program(void)
{
    if (S.img_prog) return;
#ifdef SM_GPU
    if (!gfx_backend_is_gl()) {
        if (cg_compile(&s_img_gpu, kImageGLSL, false, NULL, "css background image")) {
            cg_warm(&s_img_gpu, CG_OPAQUE, cg_fmt(GFX_FMT_RGBA8), SDL_GPU_TEXTUREFORMAT_INVALID);
            S.img_prog = 1;
        }
        return;
    }
#endif
    S.img_prog = gfx_gl_program(kImageGLSL, "css background image");
}

static void image_load(void)
{
    S.img_want = false;
    ctex_free(S.img_tex), S.img_tex = 0;
    bg_brightness_override(NULL);
    if (!s_req_image[0]) return;
    int w, h, n;
    u8 *px = s_req_bytes ? stbi_load_from_memory(s_req_bytes, (int)s_req_len, &w, &h, &n, 4) : smimg_load(s_req_image, &w, &h, &n, 4);
    if (!px) {
        SDL_Log("cssview: background image %s: %s (the preset stays)", s_req_image, stbi_failure_reason());
        return;
    }
#ifdef SM_GPU
    if (!gfx_backend_is_gl()) {
        S.img_tex = gctex_new((u32)w, (u32)h, px, true);
        if (!S.img_tex) {   // (the frame's upload budget: the request stands, the next frame tries again)
            stbi_image_free(px);
            S.img_want = true;
            return;
        }
    } else
#endif
    {
        GLuint g;
        glGenTextures(1, &g);
        S.img_tex = g;
        glBindTexture(GL_TEXTURE_2D, g);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    S.img_w = w, S.img_h = h;
    // the brightness map: box-averaged luminance (sRGB values, as the grade's map is), whole image
    static f32 lum[BG_LUM_W * BG_LUM_H];
    for (s32 y = 0; y < BG_LUM_H; y++)
        for (s32 x = 0; x < BG_LUM_W; x++) {
            s32 x0 = x * w / BG_LUM_W, x1 = (x + 1) * w / BG_LUM_W, y0 = y * h / BG_LUM_H, y1 = (y + 1) * h / BG_LUM_H;
            f64 sum = 0;
            s32 cnt = 0;
            for (s32 yy = y0; yy < y1 || yy == y0; yy++)
                for (s32 xx = x0; xx < x1 || xx == x0; xx++, cnt++) {
                    const u8 *p = px + ((size_t)(yy < h ? yy : h - 1) * (size_t)w + (size_t)(xx < w ? xx : w - 1)) * 4;
                    sum += (0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]) / 255.0;
                }
            lum[y * BG_LUM_W + x] = (f32)(sum / (cnt ? cnt : 1));
        }
    bg_brightness_override(lum);
    stbi_image_free(px);
    img_program();
}

static void image_draw_tex(uintptr_t tex, s32 iw, s32 ih, u32 fb_w, u32 fb_h);
static void image_draw(u32 fb_w, u32 fb_h) { image_draw_tex(S.img_tex, S.img_w, S.img_h, fb_w, fb_h); }

// The clip's picture, uploaded when it changed (RGBA, rows top-down like the image's), and its luminance map
// as the grid's brightness. False until its first picture.
static bool video_bg_update(void)
{
    u32 w, h, serial;
    const u8 *px = video_picture(S.video, &w, &h, &serial);
    if (!px) return false;
    img_program();
#ifdef SM_GPU
    if (!gfx_backend_is_gl()) {
        if (!S.img_prog) return false;
        if (!S.vid_tex || w != S.vid_w || h != S.vid_h || serial != S.vid_serial) {
            if (S.vid_tex && w == S.vid_w && h == S.vid_h) {
                SDL_GPUTextureRegion r;
                SDL_zero(r);
                r.texture = (SDL_GPUTexture *)S.vid_tex, r.w = w, r.h = h, r.d = 1;
                if (gfx_gpu_upload_texture(cg_dev(), &r, px, (size_t)w * h * 4)) S.vid_serial = serial;
            } else {
                ctex_free(S.vid_tex);
                S.vid_tex = gctex_new(w, h, px, false);
                S.vid_w = w, S.vid_h = h, S.vid_serial = S.vid_tex ? serial : 0;
            }
        }
        if (!S.vid_tex) return false;
        bg_brightness_override(video_luma(S.video, NULL));
        return true;
    }
#endif
    if (!S.vid_tex || w != S.vid_w || h != S.vid_h) {
        GLuint g = (GLuint)S.vid_tex;
        if (!g) glGenTextures(1, &g), S.vid_tex = g;
        glBindTexture(GL_TEXTURE_2D, g);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        S.vid_w = w, S.vid_h = h, S.vid_serial = 0;
    }
    if (serial != S.vid_serial) {
        glBindTexture(GL_TEXTURE_2D, (GLuint)S.vid_tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        S.vid_serial = serial;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    bg_brightness_override(video_luma(S.video, NULL));
    return S.img_prog != 0;
}

static void image_draw_tex(uintptr_t tex, s32 iw, s32 ih, u32 fb_w, u32 fb_h)
{
#ifdef SM_GPU
    if (!gfx_backend_is_gl()) {   // cover: the same program; the canvas pass is opened here (clearing: the picture covers it)
        if (!cg_canvas_pass(true, 0, 0, 0)) return;
        f32 sa = (f32)fb_w / (f32)fb_h, ia = (f32)iw / (f32)(ih ? ih : 1), su = 1.0F, sv = 1.0F;
        if (ia > sa) su = sa / ia;
        else sv = ia / sa;
        const f32 cover[4] = { su, sv, (1.0F - su) * 0.5F, (1.0F - sv) * 0.5F };
        Gpu2DBlocks u;
        gpu2d_blocks_init(&u);
        cg_set(&u, &s_img_gpu, "u_cover", cover, 16);
        CgTex t = { "u_tex", (SDL_GPUTexture *)tex, true, true };
        cg_draw(&s_img_gpu, cg_pipeline(&s_img_gpu, CG_OPAQUE, cg_fmt(GFX_FMT_RGBA8), SDL_GPU_TEXTUREFORMAT_INVALID, false), &u, &t, 1, NULL, 3);
        return;
    }
#endif
    glBindFramebuffer(GL_FRAMEBUFFER, S.fbo);
    glViewport(0, 0, (GLsizei)fb_w, (GLsizei)fb_h);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    // cover: the image fills the window, cropped along its longer side
    f32 sa = (f32)fb_w / (f32)fb_h, ia = (f32)iw / (f32)(ih ? ih : 1), su = 1.0F, sv = 1.0F;
    if (ia > sa) su = sa / ia;
    else sv = ia / sa;
    glUseProgram(S.img_prog);
    glUniform4f(glGetUniformLocation(S.img_prog, "u_cover"), su, sv, (1.0F - su) * 0.5F, (1.0F - sv) * 0.5F);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
    glUniform1i(glGetUniformLocation(S.img_prog, "u_tex"), 0);
    static GLuint vao;
    if (!vao) glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
}

const char *css_bg_get(void) { return S.bg_name[0] ? S.bg_name : "10_flame_tunnel"; }
s32 css_bg_list(char names[][64], s32 max) { return bg_preset_list(names, max); }

void cssview_set_instant(bool on) { S.instant = on, bg_set_sync(on); }
void cssview_hold(f32 u) { s_hold = u; }
void cssview_set_settle(bool on) { s_settle = on; }
void cssview_set_names(bool on) { s_names = on; }
void cssview_set_train_rel(bool on) { s_train_rel = on; }
bool cssview_names(void) { return s_names; }

void cssview_timing(f32 *view_ms, f32 *bg_ms)
{
    if (view_ms) *view_ms = S.view_ms;
    if (bg_ms) *bg_ms = S.bg_ms;
}

// ---- the frame ----

bool cssview_init(void)
{
    if (S.ready) return true;
#ifdef SM_GPU
    if (!gfx_backend_is_gl()) {
        if (!cg_init()) return false;
        img_program();   // (built now, with the other pipelines: never in a frame)
        bakedart_warm();
    } else
#endif
    if (!gfx_gl_guard("css")) return false;
    S.p = (Params){ TRANS_SETTLE, MIX_BANDS_SWIRL, 2.5F, 1.8F };
    if (!s_look_loaded) look_load();   // data/css/look.toml (--look FILE): the look studio's, and data/css/style.txt, under the theme's overrides
    S.u = 0.0F;
    bg_params_default(&S.bg);
    if (!bg_preset_load(&S.bg, "10_flame_tunnel")) {
        char names[64][64];
        if (bg_preset_list(names, 64) && bg_preset_load(&S.bg, names[0])) snprintf(S.bg_name, sizeof S.bg_name, "%s", names[0]);
    } else {
        snprintf(S.bg_name, sizeof S.bg_name, "10_flame_tunnel");
    }
    if (S.bg_want_set) {   // a theme asked before init
        if (bg_preset_load(&S.bg, S.bg_want)) snprintf(S.bg_name, sizeof S.bg_name, "%s", S.bg_want);
        S.bg_want_set = false;
        s_flagbg = s_flag_req && !gfx_backend_is_gl();
    }
    dr_init();
    S.bg_ok = bg_init();
    if (!S.bg_ok) SDL_Log("cssview: background shaders failed; a plain backdrop");
    for (s32 i = 0; i < CSSV_NP; i++) S.pl[i].slot = -1, S.pl[i].lock_t = 10.0F;
    S.ready = true;
    return true;
}

void cssview_shutdown(void)
{
    flow_free(&S.flow);
    vor_free(&S.vor);
    free(S.g.lut), S.g.lut = NULL;
    free(S.xy), S.xy = NULL, S.nxy = 0;
    S.ready = false;
}

static bool s_prof;          // the bench's per-part timing (glFinish between parts)
static f64 s_prof_ms[4];     // background, lattice (cells built and drawn), players and the rest
static u64 s_prof_t;
static void prof(s32 k)
{
    if (!s_prof) return;
    if (gfx_backend_is_gl()) glFinish();
    u64 t = SDL_GetTicksNS();
    if (k >= 0) s_prof_ms[k] += (f64)(t - s_prof_t) / 1e6;
    s_prof_t = t;
}

#ifdef SM_GPU
// The theme's game menu backdrop (themebd.h) over a black ground; false (and not asked for again) when it can't be drawn.
// window: the cell window's backdrop (theme.toml cell_window) is drawn first, alone, and captured whole (dr_capture_window): the cells show
// it later (draw_windows) as holes in this one. False from it (its files aren't open) leaves the cells showing the main backdrop.
static bool bd_bg(u32 fb_w, u32 fb_h, bool window)
{
    cg_canvas_pass(true, 0.0F, 0.0F, 0.0F);
    const BackdropLook lk = { S.bg.bd_on > 0.5F, { S.bg.bd_base[0], S.bg.bd_base[1], S.bg.bd_base[2] },
                              { S.bg.bd_ink[0], S.bg.bd_ink[1], S.bg.bd_ink[2] }, S.bg.bd_gain };
    const UltSmashParams ut = { S.bg.ut_on > 0.5F,
                                { S.bg.ut_top[0], S.bg.ut_top[1], S.bg.ut_top[2] }, { S.bg.ut_bot[0], S.bg.ut_bot[1], S.bg.ut_bot[2] },
                                { S.bg.ut_white[0], S.bg.ut_white[1], S.bg.ut_white[2] }, { S.bg.ut_black[0], S.bg.ut_black[1], S.bg.ut_black[2] },
                                S.bg.ut_bright, S.bg.ut_alpha, S.bg.ut_speed, S.bg.ut_spin, S.bg.ut_drift,
                                S.bg.ut_size, S.bg.ut_density, S.bg.ut_spread, S.bg.ut_fov };
    BackdropBrawl bb;
    bg_params_brawl(&S.bg, &bb);
    themebd_set_brawl(&bb);
    stagebg_tune(MGAME_BRAWL, S.bg.sb_brawl_speed, S.bg.sb_brawl_start);   // (the Brawl trophy gallery's Final Destination: the panel's sliders)
    dr_window_drop();
    if (window && s_win_req) {
        themebd_set_look(NULL);
        themebd_set_ult_params(NULL);
        if (themebd_draw_in(1, s_win_req, S.time, fb_w, fb_h)) dr_capture_window(S.fbo, (s32)fb_w, (s32)fb_h);
        else s_win_req = NULL;   // (not asked for again)
    }
    themebd_set_look(&lk);   // (a night variant's colours, from its preset)
    themebd_set_ult_params(&ut);
    themebd_set_ult_band(S.bg.uc_band > 0.5F);
    if (themebd_draw(s_bd_req, S.time, fb_w, fb_h)) return true;
    s_bd_req = NULL;
    return false;
}
#endif

// `xy` pushed out by `w` along its edges' outward normals (mitred corners, the mitre held to 2 w): a convex cell polygon's
// outline offset by a constant width, unlike inset's scale about the centroid (which would grow a big cell's border more).
static void outset(const f32 *xy, s32 n, f32 w, f32 *out)
{
    f32 mx = 0.0F, my = 0.0F;
    for (s32 i = 0; i < n; i++) mx += xy[2 * i], my += xy[2 * i + 1];
    mx /= (f32)n, my /= (f32)n;
    f32 nx[SUBDIV_MAXV], ny[SUBDIV_MAXV];   // edge i: vertex i to i + 1
    f32 lx = 0.0F, ly = 0.0F;
    for (s32 i = 0; i < n; i++) {
        const s32 j = (i + 1) % n;
        const f32 dx = xy[2 * j] - xy[2 * i], dy = xy[2 * j + 1] - xy[2 * i + 1], len = sqrtf(dx * dx + dy * dy);
        if (len < 1e-4F) {
            nx[i] = lx, ny[i] = ly;   // (a repeated vertex: its neighbour's normal)
            continue;
        }
        f32 ex = dy / len, ey = -dx / len;
        if (ex * (0.5F * (xy[2 * i] + xy[2 * j]) - mx) + ey * (0.5F * (xy[2 * i + 1] + xy[2 * j + 1]) - my) < 0.0F) ex = -ex, ey = -ey;
        nx[i] = lx = ex, ny[i] = ly = ey;
    }
    for (s32 i = 0; i < n; i++) {
        const s32 p = (i + n - 1) % n;
        const f32 d = fmaxf(1.0F + nx[p] * nx[i] + ny[p] * ny[i], 0.5F);
        out[2 * i] = xy[2 * i] + (nx[p] + nx[i]) * w / d, out[2 * i + 1] = xy[2 * i + 1] + (ny[p] + ny[i]) * w / d;
    }
}

// The cells' backing (the look's [tile] backing*): a solid hexagon behind every cell holding a fighter, its outline pushed out by
// backing_size, so the filled cells sit on one dark border (wider than the gap, neighbours' backings join) and read as tiles over
// a busy background. Comes in with each cell's landing; over the backdrop, under the cell windows and everything else.
static void draw_backing(void)
{
    if (s_lk.cell_backing <= 0.0F) return;
    const f32 u = uu();
    for (s32 c = 0; c < s_ncells; c++) {
        const DCell *d = &s_cells[c];
        if (d->hidden || d->n < 3 || d->fighter < 0 || d->land <= 0.0F) continue;
        f32 in[2 * SUBDIV_MAXV], out[2 * SUBDIV_MAXV];
        inset(d->poly, d->n, s_lk.gap, in, NULL, NULL);
        outset(in, d->n, s_lk.cell_backing_size * u * d->sc, out);
        dr_poly(out, d->n, pal(s_lk.cell_backing_color, s_lk.cell_backing * clampf(d->land * 4.0F, 0.0F, 1.0F)));
    }
}

// ---- the roster region (the look's [roster]: FRONTEND §3.13 "The roster region") ----
// One region behind the whole roster: every grid hex, filled or empty, whose point lies in a rectangle round the roster's cells (out
// `margin` columns to the left and right, `pad` rows above and below), so the game columns, the gaps between them and the margins
// read as one panel. It is a tint, not a fill: the background shows through, pulled toward a colour. In the games mode the colour is
// each game's own (slice_color, the games page's) across that game's column buckets, blended over the gaps; in the theme mode one
// colour. The hex shape is the union of the region's cells as drawn this frame (the flow, the lenses and the wave move it with the
// grid); the rect shape is a plain rectangle round the same cells. Local presentation only.
typedef struct Roster {
    f32 x0, x1, y0, y1;   // the region's test rectangle (the cells' points, px)
    f32 cw, rh;           // a column's and a row's spacing (px)
    s32 n;                // the games' bands, left to right
    f32 b0[CSS_LAT_GAMES], b1[CSS_LAT_GAMES];   // each band's column extent (buckets, continuous)
    f32 rgb[CSS_LAT_GAMES][3];
} Roster;

static bool roster_in(const Roster *r, f32 x, f32 y) { return x >= r->x0 && x <= r->x1 && y >= r->y0 && y <= r->y1; }

static void rgb_of(u32 c, f32 *o) { o[0] = (f32)(c & 255u) / 255.0F, o[1] = (f32)(c >> 8 & 255u) / 255.0F, o[2] = (f32)(c >> 16 & 255u) / 255.0F; }

// The tint's colour at a pixel: the theme mode's one colour, or the games' across the column buckets (a smooth step over each gap,
// `blend` columns into the bands either side, never past a band's middle).
static void roster_rgb(const Roster *r, f32 x, f32 y, f32 *o)
{
    if (s_lk.roster_mode == 1 || r->n == 0) {   // (the theme's colour: the roster's own if set, else the screen's accent)
        static s32 kc = -2;
        if (kc == -2) kc = css_look_find("roster", "color");
        memcpy(o, kc >= 0 && css_look_is_set(&s_lk, kc) ? s_lk.roster_color : ui_accent(), 3 * sizeof *o);
        return;
    }
    const CssLattice *L = &S.mc->css;
    const f32 ux = x / S.g.k + S.g.ux0, uy = y / S.g.k + S.g.uy0;
    const f32 cf = (ux * L->tc + uy * L->ts) / (0.5F * 1.7320508F * L->R * L->sx);
    memcpy(o, r->rgb[0], 3 * sizeof *o);
    for (s32 i = 0; i + 1 < r->n; i++) {
        const f32 e = r->b1[i], st = r->b0[i + 1], m = 0.5F * (e + st);
        f32 w = 0.5F * fmaxf(st - e, 0.0F) + s_lk.roster_blend;
        w = fminf(w, fminf(m - 0.5F * (r->b0[i] + r->b1[i]), 0.5F * (r->b0[i + 1] + r->b1[i + 1]) - m));
        f32 t = w > 1e-3F ? smooth01(clampf((cf - (m - w)) / (2.0F * w), 0.0F, 1.0F)) : cf >= m ? 1.0F : 0.0F;
        for (s32 c = 0; c < 3; c++) o[c] += (r->rgb[i + 1][c] - o[c]) * t;
    }
}

static u32 roster_col(const Roster *r, f32 x, f32 y, f32 a)
{
    f32 c[3];
    roster_rgb(r, x, y, c);
    return pal(c, a);
}

// A straight band along a segment (the edge line), its ends pushed out half its width so the corners close.
static void roster_seg(const Roster *r, f32 ax, f32 ay, f32 bx, f32 by, f32 w, f32 a)
{
    f32 dx = bx - ax, dy = by - ay, len = sqrtf(dx * dx + dy * dy);
    if (len < 1e-3F) return;
    dx /= len, dy /= len;
    const f32 h = 0.5F * w, nx = -dy * h, ny = dx * h;
    ax -= dx * h, ay -= dy * h, bx += dx * h, by += dy * h;
    const u32 ca = roster_col(r, ax, ay, a), cb = roster_col(r, bx, by, a);
    dr_tri3(ax + nx, ay + ny, ca, bx + nx, by + ny, cb, bx - nx, by - ny, cb);
    dr_tri3(ax + nx, ay + ny, ca, bx - nx, by - ny, cb, ax - nx, ay - ny, ca);
}

static void draw_roster_shapes(const Roster *rp, f32 tint, f32 la, f32 soft, f32 lw);

// The region's rectangle round the roster's cells at home (margin, pad) and the games' bands; false: no fighter on the grid.
static bool roster_build(Roster *r)
{
    const Grid *g = &S.g;
    const CssLattice *L = &S.mc->css;
    *r = (Roster){ 1e30F, -1e30F, 1e30F, -1e30F, 0.5F * 1.7320508F * g->R * g->sx, 1.5F * g->R * g->sy, 0, { 0 }, { 0 }, { { 0 } } };
    for (s32 q = 0; q < g->n; q++)   // the roster's cells at home
        if (g->s[q].fighter >= 0) r->x0 = fminf(r->x0, g->s[q].x), r->x1 = fmaxf(r->x1, g->s[q].x), r->y0 = fminf(r->y0, g->s[q].y), r->y1 = fmaxf(r->y1, g->s[q].y);
    if (r->x0 > r->x1) return false;
    const f32 ex = (s_lk.roster_margin + 0.25F) * r->cw, ey = s_lk.roster_pad * r->rh + 0.25F * r->rh;
    r->x0 -= ex, r->x1 += ex, r->y0 -= ey, r->y1 += ey;
    const s32 mk = (s32)(g->joined & (CSS_LAT_MASKS - 1));
    for (s32 gg = 0; gg < CSS_LAT_GAMES && L->slices; gg++) {   // the bands, in column order (the games' order)
        if (L->band[mk][gg][0] < 0) continue;
        r->b0[r->n] = (f32)L->band[mk][gg][0] - 0.5F, r->b1[r->n] = (f32)L->band[mk][gg][1] + 0.5F;
        rgb_of(slice_color(gg, 1.0F), r->rgb[r->n]);
        r->n++;
    }
    return true;
}

// The rect shape's rectangle (px): the region's cell points, out to the hexes' own edges.
static void roster_rect(const Roster *r, f32 *X0, f32 *X1, f32 *Y0, f32 *Y1)
{
    *X0 = r->x0 - 0.75F * r->cw, *X1 = r->x1 + 0.75F * r->cw, *Y0 = r->y0 - 0.5F * r->rh, *Y1 = r->y1 + 0.5F * r->rh;
}

static void draw_roster(void)
{
    if (!s_lk.roster_on || S.mc->css.train || S.mc->css.poster) return;
    const f32 fade = smooth01(clampf(S.u * 1.25F - 0.25F, 0.0F, 1.0F)), tint = s_lk.roster_tint * fade, la = s_lk.roster_line_alpha * fade;
    const f32 u = uu(), soft = s_lk.roster_soft * u, lw = s_lk.roster_line * u;
    if (fade <= 0.0F || (tint <= 0.0F && (lw <= 0.0F || la <= 0.0F))) return;
    Roster r;
    if (!roster_build(&r)) return;
    dr_blend_begin(s_lk.roster_bmode);   // (the blend modes past normal: the region's triangles blended onto what is under them)
    draw_roster_shapes(&r, tint, la, soft, lw);
    dr_blend_end();
}

static void draw_roster_shapes(const Roster *rp, f32 tint, f32 la, f32 soft, f32 lw)
{
    const Roster r = *rp;
    const Grid *g = &S.g;
    if (s_lk.roster_shape == 1) {   // a rectangle round the region's hexes: a grid of strips, the colour and the feather per corner
        f32 X0, X1, Y0, Y1;
        roster_rect(&r, &X0, &X1, &Y0, &Y1);
        f32 xs[160], ys[4];
        s32 nx = 0, ny = 0;
        const f32 ox0 = X0 - soft, ox1 = X1 + soft, step = fmaxf(0.25F * r.cw, (ox1 - ox0) / 150.0F);
        for (f32 x = ox0; x < ox1 && nx < 158; x += step) xs[nx++] = x;
        xs[nx++] = ox1;
        ys[ny++] = Y0 - soft;
        if (soft > 0.0F) ys[ny++] = Y0;
        if (soft > 0.0F) ys[ny++] = Y1;
        ys[ny++] = Y1 + soft;
        for (s32 j = 0; j + 1 < ny && tint > 0.0F; j++)
            for (s32 i = 0; i + 1 < nx; i++) {
                f32 vx[4] = { xs[i], xs[i + 1], xs[i + 1], xs[i] }, vy[4] = { ys[j], ys[j], ys[j + 1], ys[j + 1] };
                u32 c[4];
                for (s32 k = 0; k < 4; k++) {
                    const f32 d = fminf(fminf(vx[k] - ox0, ox1 - vx[k]), fminf(vy[k] - ys[0], ys[ny - 1] - vy[k]));   // inside the outer edge
                    c[k] = roster_col(&r, vx[k], vy[k], tint * (soft > 0.0F ? clampf(d / soft, 0.0F, 1.0F) : 1.0F));
                }
                dr_tri3(vx[0], vy[0], c[0], vx[1], vy[1], c[1], vx[2], vy[2], c[2]);
                dr_tri3(vx[0], vy[0], c[0], vx[2], vy[2], c[2], vx[3], vy[3], c[3]);
            }
        if (lw > 0.0F && la > 0.0F) {
            roster_seg(&r, X0, Y0, X1, Y0, lw, la), roster_seg(&r, X1, Y0, X1, Y1, lw, la);
            roster_seg(&r, X1, Y1, X0, Y1, lw, la), roster_seg(&r, X0, Y1, X0, Y0, lw, la);
        }
        return;
    }
    // the hex shape: each region cell's polygon as drawn (whole: the gaps between cells are inside), a fan with the colour per corner
    f32 off[6][2];   // the neighbour across side k (vertex k to k + 1) at rest: sqrt3 R along 60 + 60k degrees, stretched and turned with the rows
    for (s32 k = 0; k < 6; k++) {
        const f32 a = (f32)M_PI / 3.0F * (f32)(k + 1), lx = 1.7320508F * g->R * g->sx * cosf(a), ly = 1.7320508F * g->R * g->sy * sinf(a);
        off[k][0] = lx * cosf(g->th) - ly * sinf(g->th), off[k][1] = lx * sinf(g->th) + ly * cosf(g->th);
    }
    for (s32 c = 0; c < s_ncells; c++) {
        const DCell *d = &s_cells[c];
        if (d->n < 3 || !roster_in(&r, d->hx, d->hy)) continue;
        u32 col[SUBDIV_MAXV];
        for (s32 v = 0; v < d->n; v++) col[v] = roster_col(&r, d->poly[2 * v], d->poly[2 * v + 1], tint);
        if (tint > 0.0F)
            for (s32 v = 1; v + 1 < d->n; v++)
                dr_tri3(d->poly[0], d->poly[1], col[0], d->poly[2 * v], d->poly[2 * v + 1], col[v], d->poly[2 * v + 2], d->poly[2 * v + 3], col[v + 1]);
        if ((soft <= 0.0F && lw <= 0.0F) || !s_cells_rest || d->n % 6) continue;
        // the region's outline: the sides whose neighbour is outside it (at rest, where the cells are the lattice's hexagons)
        const s32 sub = d->n / 6;
        bool out[6];
        for (s32 k = 0; k < 6; k++) out[k] = !roster_in(&r, d->hx + off[k][0], d->hy + off[k][1]);
        for (s32 k = 0; k < 6; k++) {
            if (!out[k]) continue;
            for (s32 sgi = 0; sgi < sub; sgi++) {
                const s32 i0 = k * sub + sgi, i1 = (i0 + 1) % d->n;
                const f32 ax = d->poly[2 * i0], ay = d->poly[2 * i0 + 1], bx = d->poly[2 * i1], by = d->poly[2 * i1 + 1];
                if (soft > 0.0F && tint > 0.0F) {   // the feather: outward from the side, the tint to nothing
                    f32 dx = bx - ax, dy = by - ay, len = sqrtf(dx * dx + dy * dy);
                    if (len < 1e-3F) continue;
                    f32 nx = dy / len, ny = -dx / len;
                    if (nx * (0.5F * (ax + bx) - d->wx) + ny * (0.5F * (ay + by) - d->wy) < 0.0F) nx = -nx, ny = -ny;
                    const u32 z0 = col[i0] & 0x00FFFFFFu, z1 = col[i1] & 0x00FFFFFFu;
                    dr_tri3(ax, ay, col[i0], bx, by, col[i1], bx + nx * soft, by + ny * soft, z1);
                    dr_tri3(ax, ay, col[i0], bx + nx * soft, by + ny * soft, z1, ax + nx * soft, ay + ny * soft, z0);
                    if (sgi + 1 == sub && out[(k + 1) % 6]) {   // a corner between two outside sides of this cell: the wedge between their feathers
                        const s32 i2 = (i1 + 1) % d->n;
                        f32 ex2 = d->poly[2 * i2] - bx, ey2 = d->poly[2 * i2 + 1] - by, l2 = sqrtf(ex2 * ex2 + ey2 * ey2);
                        if (l2 > 1e-3F) {
                            f32 mx = ey2 / l2, my = -ex2 / l2;
                            if (mx * nx + my * ny < 0.0F) mx = -mx, my = -my;
                            dr_tri3(bx, by, col[i1], bx + nx * soft, by + ny * soft, z1, bx + mx * soft, by + my * soft, z1);
                        }
                    }
                }
                if (lw > 0.0F && la > 0.0F) roster_seg(&r, ax, ay, bx, by, lw, la);
            }
        }
    }
}

// The cell windows: every cell holding a fighter shows the captured window picture (dr_capture_window), cut exactly to the cell's drawn hexagon
// (the outline's polygon, draw_tile's inset by the look's gap; the cell's own scale and landing animate the art inside it, not the
// outline). Fades with the grid's flow (S.u) so it leaves with the cells for the stage select. Over the backdrop, under everything else.
// The look's [roster] window picks the extent: those cells (the original), the roster region's hexes (every cell whose point is in its
// rectangle, empty ones too, whole: the gaps between them belong to it as they do to the region's tint; each grown a pixel so neighbours
// meet with no anti-aliased seam), or with the region's rect shape its rectangle; or none.
static void draw_windows(void)
{
    if (!dr_window_ready() || s_lk.roster_window == CSS_ROSTER_WIN_OFF) return;
    const f32 a = clampf(S.u * 2.0F, 0.0F, 1.0F);
    if (a <= 0.0F) return;
    Roster r;
    if (s_lk.roster_window == CSS_ROSTER_WIN_REGION && !S.mc->css.poster && roster_build(&r)) {
        dr_window_begin();
        if (s_lk.roster_shape == 1) {
            f32 X0, X1, Y0, Y1;
            roster_rect(&r, &X0, &X1, &Y0, &Y1);
            const f32 q[8] = { X0, Y0, X1, Y0, X1, Y1, X0, Y1 };
            dr_window_poly(q, 4, a);
        } else {
            for (s32 c = 0; c < s_ncells; c++) {
                const DCell *d = &s_cells[c];
                if (d->n < 3 || !roster_in(&r, d->hx, d->hy)) continue;
                f32 out[2 * SUBDIV_MAXV];
                outset(d->poly, d->n, 1.0F, out);
                dr_window_poly(out, d->n, a);
            }
        }
        dr_window_end();
        return;
    }
    dr_window_begin();
    for (s32 c = 0; c < s_ncells; c++) {
        const DCell *d = &s_cells[c];
        if (d->hidden || d->n < 3 || d->fighter < 0) continue;   // (an empty cell is no window: the main backdrop shows through it)
        f32 in[2 * SUBDIV_MAXV];
        inset(d->poly, d->n, s_lk.gap, in, NULL, NULL);
        dr_window_poly(in, d->n, a);
    }
    dr_window_end();
}

static void draw_body(u32 fb_w, u32 fb_h, bool css, f32 dt)
{
    prof(-1);
    dr_set_target(S.fbo);
    update(dt);
    look_resolve();
    dr_window_drop();
    // (the cells come first: the cell windows' backdrop is drawn only if there are cells, and the lenses and cells need no drawing)
    // the lenses, as the players' eased ones (players on one cell share one), composed in player order
    CssLens L[CSSV_NP];
    s32 nl = 0;
    for (s32 i = 0; i < CSSV_NP; i++) {
        const Player *pl = &S.pl[i];
        if (pl->ld <= 0.002F) continue;
        s32 k = 0;
        for (; k < nl; k++)
            if (fabsf(L[k].x - pl->lx) + fabsf(L[k].y - pl->ly) < 0.5F * S.g.R) break;
        if (k < nl) L[k].d = fmaxf(L[k].d, pl->ld);
        else L[nl++] = (CssLens){ pl->lx, pl->ly, pl->ld, CSS_LENS_R * S.g.R };
    }
    css_lens_prepare(L, nl);
    build_cells(L, nl);   // (the train layout: the grid's hexes are only the stencils' holes, cssview_stencil / cssview_appear)
    const bool gl = gfx_backend_is_gl();
#ifdef SM_GPU
    if (s_bd_req && !gl && !S.video && !S.img_tex && bd_bg(fb_w, fb_h, css && s_ncells > 0 && !S.mc->css.train)) {
        S.bg_ms = 0.0F;   // a game's menu backdrop (themebd.h)
        if (s_lk.comp_rim > 0.0F) dr_capture_backdrop(S.fbo, (s32)fb_w, (s32)fb_h);
    } else if (s_flagbg && !gl && !S.video && !S.img_tex) {   // the Flag theme: the menu's own backdrop (flag.c), over its dark ground
        const FlagParams *fp = flag_params();
        cg_canvas_pass(true, fp->bg[0], fp->bg[1], fp->bg[2]);
        flag_draw(S.time, fb_w, fb_h);
        S.bg_ms = 0.0F;
        if (s_lk.comp_rim > 0.0F) dr_capture_backdrop(S.fbo, (s32)fb_w, (s32)fb_h);
    } else
#endif
    if (S.video && video_bg_update()) {
        image_draw_tex(S.vid_tex, (s32)S.vid_w, (s32)S.vid_h, fb_w, fb_h);
        if (s_lk.comp_rim > 0.0F) dr_capture_backdrop(S.fbo, (s32)fb_w, (s32)fb_h);
    } else if (S.img_tex && S.img_prog) {
        image_draw(fb_w, fb_h);
        if (s_lk.comp_rim > 0.0F) dr_capture_backdrop(S.fbo, (s32)fb_w, (s32)fb_h);
    } else if (S.bg_ok) {
        bg_want_brightness(bright_on());
        bg_render(&S.bg, S.time, fb_w, fb_h, S.fbo);
        S.bg_ms = bg_last_ms();
        if (s_lk.comp_rim > 0.0F) dr_capture_backdrop(S.fbo, (s32)fb_w, (s32)fb_h);
    } else if (gl) {
        glClearColor(0x0e / 255.0F, 0x0e / 255.0F, 0x18 / 255.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    if (gl) glViewport(0, 0, (GLsizei)fb_w, (GLsizei)fb_h);
#ifdef SM_GPU
    else {
        cg_canvas_pass(true, 0x0e / 255.0F, 0x0e / 255.0F, 0x18 / 255.0F);   // (open already after any background: this clears only a plain one)
    }
#endif
    prof(0);
    if (s_lk.names && s_lk.backing_mode == 1) dr_capture_bg_full(S.fbo, (s32)fb_w, (s32)fb_h);   // (the names' cut-out bands show it)
    else dr_bg_full_drop();
    dr_begin(S.W, S.H);
    composite_setup();
    if (flow_debug()) {   // ($SM_FLOW_DEBUG: the background drawn as always, then covered black)
        const f32 bk[8] = { -4.0F, -4.0F, S.W + 4.0F, -4.0F, S.W + 4.0F, S.H + 4.0F, -4.0F, S.H + 4.0F };
        dr_poly(bk, 4, 0xFF000000u);
        dr_flush();
    } else {
        bg_hud(&S.bg, S.time, S.W, S.H);
    }
    if (S.mc->css.train) {
        draw_train();
    } else {
        if (s_lk.roster_layer == 1) draw_roster();   // (under: the windows cover the region's tint, as it first was)
        draw_backing();
        draw_windows();
        if (s_lk.roster_layer != 1) draw_roster();   // (over: the region's gradient over the masked background, its blend mode acting on it)
        draw_cells();
        draw_preparing();
        draw_slice_labels();
    }
    dr_flush();
    prof(1);
    // behind the stage select (flow done) it is the grid alone: no players' hexagons, Random button or rules bar
    const bool bare = s_behind && !S.tdir;
    if (!bare) {
        draw_bottom_strip();
        dr_flush();
        if (S.mc->css.train) draw_players(true);   // (the train layout draws no cells here: its hexagons come with the tokens)
        draw_players(false);   // (the tokens; the selection hexagons are draw_cells')
        dr_flush();
        // the boxes, then the fighters in the selection order, then the text over all of it (draw_panel_hex's passes)
        s_wa_nshown = 0;
        disco_tick();
        for (s32 i = 0; i < CSSV_NP; i++) draw_panel_hex(i, PANEL_PASS_BOX);
        draw_test_boxes();
        s32 ord[CSSV_NP];
        panel_order(ord);
        for (s32 k = 0; k < CSSV_NP; k++) draw_panel_hex(ord[k], PANEL_PASS_FIGHTER);
        prefetch_neighbours();   // (after the boxes asked for theirs: what is shown keeps its place on the GPU first)
        for (s32 i = 0; i < CSSV_NP; i++) draw_panel_hex(i, PANEL_PASS_TEXT);
        if (ui_k() >= 1.0F) draw_join_hints();
        draw_random(dt);   // (the Random button)
        dr_flush();
        draw_bar();
        dr_flush();
    }
    if (css) draw_cursors();
    dr_flush();
    prof(2);
    if (gl) {
        glBindFramebuffer(GL_FRAMEBUFFER, S.fbo);
        glViewport(0, 0, (GLsizei)fb_w, (GLsizei)fb_h);
    }
}

// The baked portraits (bakedart.h): this frame's budget, the content, the light, the theme, the look.
static void baked_frame(Models *models)
{
    if (s_style != PORTRAIT_STYLE_BAKED || !bakedart_init()) return;
    const struct SkRule *rules;
    u64 gen;
    s32 nr = models_costume_rules(models, &rules, &gen);
    bakedart_frame();
    // the train layout shows every fighter's full portrait at once (the default keeps a few, the players' boxes')
    static bool train_fulls;
    const bool train = S.mc && S.mc->css.train;
    if (train) bakedart_set_full_max(S.mc->ncells + 16);
    else if (train_fulls) bakedart_set_full_max(0);
    train_fulls = train;
    bakedart_set_content(S.mc);
    bakedart_set_light(s_light);
    if (s_light == BAKE_LIGHT_GAME)   // each game's reference light (its stage loads once, then the import cache has it)
        for (s32 g = 0; g < GAME_LOOK_GAMES; g++) bakedart_set_game_light(g, models_game_light(models, S.mc, g));
    const bool still_lit = !SDL_getenv("SM_STILL_LIGHT") || strcmp(SDL_getenv("SM_STILL_LIGHT"), "0");   // ($SM_STILL_LIGHT=0: the stills in the cells' light, for comparisons)
    for (s32 g = 0; g < GAME_LOOK_GAMES; g++) bakedart_set_still_light(g, still_lit ? models_game_light_still(g) : NULL);   // (the stills: the live panel's own light)
    bakedart_set_rules(rules, nr, gen);
    if (!s_look_loaded) look_load();
    bakedart_set_look(&s_look);
}

bool cssview_behind_stage(void) { return s_behind; }
f32 cssview_progress(void) { return S.u; }

void cssview_appear(f32 t) { s_appear = t; }

// The next room's background made ahead, in the shell's idle frames (the app calls this each frame until it is true). `theme_bg` is the room's
// first theme's background name (kThemeBgNames: "default", "mlg", ...). The default theme's flames (three 1024 px fractal flames, rendered on a
// worker thread: 0.9 s on this Mac) used to start with the room's first frame, so its wisps came in about a second after the hexes; a game
// backdrop (themebd.h) is created now too. A background that is an image or video (not in the preset list) has nothing to make.
bool cssview_prewarm(const char *theme_bg)
{
    if (!S.ready || !theme_bg || !theme_bg[0]) return true;
    static char last[64];
    static BgParams p;
    static bool ok;
    if (strcmp(last, theme_bg)) {
        snprintf(last, sizeof last, "%s", theme_bg);
        ok = bg_preset_load(&p, bg_preset_name(theme_bg));
    }
    if (!ok) return true;
    const char *bd = themebd_id(theme_bg);
    if (bd) themebd_prepare(bd);
#ifdef SM_GPU
    if (!gfx_backend_is_gl() && !bd && !S.video && !S.img_tex) return bg_flames_prewarm(&p, 0.0F);
#endif
    return true;
}

// A room was closed (the app's session_stop): the view forgets that visit, so the next room's select screen starts from the empty grid
// as the first one did. Without it the view still counted as shown and at rest (u = 1, the last room's lens, glides and fighter slots)
// and the next room's first frames drew from that state under the appearing stencil.
void cssview_leave(void)
{
    S.shown = false;
    S.need_in = S.need_out = false;
    S.tdir = 0, S.u = 0.0F, S.tau = 0.0F;
    S.fpos_ok = false, S.flow_dirty = true, S.content = NULL;   // (the next entry rebuilds the grid: cssview_frame)
    memset(S.pl, 0, sizeof S.pl), memset(S.tb, 0, sizeof S.tb);
    S.last_phase = SESSION_LOADING;   // (not the select screen: the next room's first frame starts its flow-in)
    s_appear = s_reveal = -1.0F, s_appear_was = false, s_behind = false;
    s_top = s_below = NULL;
}
f32 cssview_in_seconds(void) { return fmaxf(g_css_style.trans_in_s, 0.05F) / APPEAR_SPEED; }
void cssview_stencil(const UiDrawList *top, const UiDrawList *below, f32 t) { s_top = top, s_below = below, s_reveal = t; }

#ifdef SM_GPU
// The stencil (cssview_stencil): every hexagon of the grid opens a hole in the canvas, a wave left to right; each hole grows from the cell's
// centre past its outline (so the grid's lines go with it) until the neighbours' meet. The canvas is premultiplied-consistent after the
// erase (colour and alpha both scaled), which cg_blit_alpha composites over the match.
// The select screen's appearing (cssview_appear): the same holes, the other way round: each starts as big as the stencil's end and shrinks to
// nothing, the left first: the characters' hexes over the first three quarters of the flow-in, the empty ones APPEAR_EMPTY_LAG_S behind them.
static void appear_holes(f32 t)
{
    if (!cg_canvas_pass(false, 0, 0, 0)) return;
    dr_flush();
    ui_render_set_erase(true);
    for (s32 c = 0; c < s_ncells; c++) {
        const DCell *d = &s_cells[c];
        if (d->n < 3 || d->n > SUBDIV_MAXV) continue;
        const f32 thr = clampf(d->wx / S.W, 0.0F, 1.0F) * 0.55F, tt = (d->fighter >= 0 ? t : t - APPEAR_EMPTY_LAG_S / cssview_in_seconds()) / 0.75F;
        const f32 p = clampf((tt - thr) / 0.45F, 0.0F, 1.0F), e = 1.0F - p * p * (3.0F - 2.0F * p);
        if (e <= 0.0F) continue;
        f32 v[2 * SUBDIV_MAXV];
        for (s32 k = 0; k < d->n; k++) v[2 * k] = d->wx + (d->poly[2 * k] - d->wx) * e * 1.35F, v[2 * k + 1] = d->wy + (d->poly[2 * k + 1] - d->wy) * e * 1.35F;
        dr_poly(v, d->n, 0xFFFFFFFFu);
    }
    dr_flush();
    ui_render_set_erase(false);
}

static void reveal_holes(f32 t, u32 fb_w, u32 fb_h)
{
    if (s_below) {   // the lower layer: the grid as drawn so far, on the screen, with `below` over it; then the top layer goes into the canvas
        dr_flush();
        cg_blit_now();
        ui_render_draw(s_below, fb_w, fb_h);
    }
    if (!cg_canvas_pass(false, 0, 0, 0)) return;
    if (s_top && s_top->count) ui_render_draw(s_top, fb_w, fb_h);
    dr_flush();
    ui_render_set_erase(true);
    for (s32 c = 0; c < s_ncells; c++) {
        const DCell *d = &s_cells[c];
        if (d->n < 3 || d->n > SUBDIV_MAXV) continue;
        const f32 thr = clampf(d->wx / S.W, 0.0F, 1.0F) * 0.55F;
        const f32 p = clampf((t - thr) / 0.45F, 0.0F, 1.0F), e = p * p * (3.0F - 2.0F * p);
        if (e <= 0.0F) continue;
        f32 v[2 * SUBDIV_MAXV];
        for (s32 k = 0; k < d->n; k++) v[2 * k] = d->wx + (d->poly[2 * k] - d->wx) * e * 1.35F, v[2 * k + 1] = d->wy + (d->poly[2 * k + 1] - d->wy) * e * 1.35F;
        dr_poly(v, d->n, 0xFFFFFFFFu);
    }
    dr_flush();
    ui_render_set_erase(false);
}
#endif

// The stage select's pop-in and -out (cssview.h): the list alone drawn onto a transparent canvas and kept as a picture (cg_capture_bg_full's
// slot 2), the canvas cleared, the picture drawn back squeezed to `sy` of the screen's height about its middle through the bad signal
// (tv_draw, tvfx.h at `amount`), and the canvas composited over the screen (premultiplied: the grid under it shows where the list has none).
bool cssview_tv_layer(const UiDrawList *dl, f32 sy, f32 amount, u32 fb_w, u32 fb_h)
{
#ifdef SM_GPU
    if (gfx_backend_is_gl() || !S.ready || !dl || !fb_w || !fb_h) return false;
    if (sy <= 0.002F) return true;   // (a line too thin to see: nothing)
    if (!cg_frame_begin(fb_w, fb_h)) return false;
    cg_pass_end();
    cg_canvas_pass_rgba(true, 0.0F, 0.0F, 0.0F, 0.0F);
    ui_render_draw(dl, fb_w, fb_h);
    SDL_GPUTexture *pic = cg_capture_bg_full(2);
    cg_pass_end();
    cg_canvas_pass_rgba(true, 0.0F, 0.0F, 0.0F, 0.0F);
    if (pic) {
        const f32 W = (f32)fb_w, H = (f32)fb_h, hh = H * sy, y0 = 0.5F * (H - hh), y1 = 0.5F * (H + hh);
        const f32 clip[8] = { 0.0F, fmaxf(y0, 0.0F), W, fmaxf(y0, 0.0F), W, fminf(y1, H), 0.0F, fminf(y1, H) };
        dr_set_target(S.fbo);
        dr_begin(W, H);
        DrComposite keep, plain;
        dr_composite_get(&keep);
        plain = keep;
        plain.grade = plain.duo = plain.rim = plain.ishadow = 0.0F;
        plain.black = 0.0F, plain.white = 1.0F, plain.gamma = 1.0F, plain.bright = 0.0F, plain.contrast = 1.0F;
        dr_composite(&plain);
        static u64 t0;
        const u64 now = SDL_GetTicksNS();
        if (!t0) t0 = now;
        TvFx fx;
        tvfx_at(&fx, amount, (f64)(now - t0) * 1e-9, 0x57A6Eu);
        const DrTex t = { (uintptr_t)pic, false, true, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
        tv_draw(&t, clip, 4, 0.5F * W, 0.5F * H, W, hh, 1.0F, 0.0F, 1.0F, &fx);
        dr_flush();
        dr_composite(&keep);
    }
    cg_blit_alpha(true);
    cg_frame_end(true);
    cg_blit_alpha(false);
    return true;
#else
    (void)dl, (void)sy, (void)amount, (void)fb_w, (void)fb_h;
    return false;
#endif
}

// The stage select's pop-in per tile (cssview.h; 2026-12-20 "do it on each box instead of a whole-screen effect"): the tiles alone drawn onto a
// transparent canvas and kept as a picture (slot 2, as cssview_tv_layer), the canvas cleared, and each tile's window on that picture drawn
// back squeezed to sy[k] of its own height about its own middle through its own bad signal (tv_draw_in at amount[k], measured in the tile:
// its bands, tears and slips are the tile's), greyed by the signal's quiet; then the canvas composited over the screen.
bool cssview_tv_tiles(const UiDrawList *dl, const f32 *rect, const f32 *sy, const f32 *amount, s32 n, u32 fb_w, u32 fb_h)
{
#ifdef SM_GPU
    if (gfx_backend_is_gl() || !S.ready || !dl || !fb_w || !fb_h || n <= 0) return false;
    if (!cg_frame_begin(fb_w, fb_h)) return false;
    cg_pass_end();
    cg_canvas_pass_rgba(true, 0.0F, 0.0F, 0.0F, 0.0F);
    ui_render_draw(dl, fb_w, fb_h);
    SDL_GPUTexture *pic = cg_capture_bg_full(2);
    cg_pass_end();
    cg_canvas_pass_rgba(true, 0.0F, 0.0F, 0.0F, 0.0F);
    if (pic) {
        const f32 W = (f32)fb_w, H = (f32)fb_h;
        dr_set_target(S.fbo);
        dr_begin(W, H);
        DrComposite keep, plain;
        dr_composite_get(&keep);
        plain = keep;
        plain.grade = plain.duo = plain.rim = plain.ishadow = 0.0F;
        plain.black = 0.0F, plain.white = 1.0F, plain.gamma = 1.0F, plain.bright = 0.0F, plain.contrast = 1.0F;
        static u64 t0;
        const u64 now = SDL_GetTicksNS();
        if (!t0) t0 = now;
        const f64 tt = (f64)(now - t0) * 1e-9;
        const DrTex t = { (uintptr_t)pic, false, true, 0.0F, { 0.0F, 0.0F, 1.0F, 1.0F } };
        u32 seed = 0;
        for (s32 k = 0; k < n; k++) {
            if (sy[k] <= 0.002F) continue;   // (a line too thin to see: nothing)
            const f32 *r = rect + 4 * k, yc = 0.5F * (r[1] + r[3]), y0 = yc + (r[1] - yc) * sy[k], y1 = yc + (r[3] - yc) * sy[k];
            const f32 clip[8] = { r[0], y0, r[2], y0, r[2], y1, r[0], y1 };
            TvFx fx;
            tvfx_at(&fx, amount[k], tt, 0x57A6Eu + 0x9E37u * (u32)k);
            if (!seed) seed = fx.seed | 1u;
            fx.seed = seed;   // (one static for every tile: its picture is made once a signal tick)
            DrComposite c = plain;
            tv_quiet(&c, fx.quiet);
            dr_composite(&c);
            tv_draw_in(&t, clip, 4, 0.5F * W, yc + (0.5F * H - yc) * sy[k], W, H * sy[k], 1.0F, 0.0F, 1.0F, &fx, r[2] - r[0], (r[3] - r[1]) * sy[k]);
            dr_flush();
        }
        dr_composite(&keep);
    }
    cg_blit_alpha(true);
    cg_frame_end(true);
    cg_blit_alpha(false);
    return true;
#else
    (void)dl, (void)rect, (void)sy, (void)amount, (void)n, (void)fb_w, (void)fb_h;
    return false;
#endif
}

// The theme's background alone (the select screen's: a preset, an image, a video or the Flag theme's backdrop) over the whole screen: the
// victory screen's ground (cssview.h). Its clock is the view's (S.time), so the select screen appearing over it carries on from here.
bool cssview_backdrop(u32 fb_w, u32 fb_h)
{
    if (!S.ready || !fb_w || !fb_h) return false;
    const u64 now = SDL_GetTicksNS();
    S.time += S.last_ns ? clampf((f32)((f64)(now - S.last_ns) * 1e-9), 0.0F, 0.05F) : 1.0F / 60.0F;
    S.last_ns = now;
    if (S.bg_want_set) {
        if (bg_preset_load(&S.bg, S.bg_want)) snprintf(S.bg_name, sizeof S.bg_name, "%s", S.bg_want);
        S.bg_want_set = false;
        s_flagbg = s_flag_req && !gfx_backend_is_gl();
    }
    const bool gl = gfx_backend_is_gl();
#ifdef SM_GPU
    if (!gl && !cg_frame_begin(fb_w, fb_h)) return false;
#endif
    if (S.img_want && !S.video) image_load();
    if (gl) {
        GLint fbo = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
        S.fbo = (u32)fbo;
    }
    dr_set_target(S.fbo);
#ifdef SM_GPU
    if (s_bd_req && !gl && !S.video && !S.img_tex && bd_bg(fb_w, fb_h, false)) {
    } else if (s_flagbg && !gl && !S.video && !S.img_tex) {
        const FlagParams *fp = flag_params();
        cg_canvas_pass(true, fp->bg[0], fp->bg[1], fp->bg[2]);
        flag_draw(S.time, fb_w, fb_h);
    } else
#endif
    if (S.video && video_bg_update()) {
        image_draw_tex(S.vid_tex, (s32)S.vid_w, (s32)S.vid_h, fb_w, fb_h);
    } else if (S.img_tex && S.img_prog) {
        image_draw(fb_w, fb_h);
    } else if (S.bg_ok) {
        bg_want_brightness(false);
        bg_render(&S.bg, S.time, fb_w, fb_h, S.fbo);
    } else if (gl) {
        glClearColor(0x0e / 255.0F, 0x0e / 255.0F, 0x18 / 255.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    if (gl) glViewport(0, 0, (GLsizei)fb_w, (GLsizei)fb_h);
#ifdef SM_GPU
    else {
        cg_canvas_pass(true, 0x0e / 255.0F, 0x0e / 255.0F, 0x18 / 255.0F);   // (open already after any background: this clears only a plain one)
        cg_frame_end(true);
        cg_screen_pass_depth();   // (the victory screen's fighters draw next: cg_frame_end's pass has no depth, they'd draw inside out)
    }
#endif
    return true;
}

bool cssview_frame(const FSession *s, Models *models, u32 fb_w, u32 fb_h)
{
    if (!S.ready || !s || !s->content || !s->content->css.ok || !fb_w || !fb_h) return false;
    if (s->content->css.poster || s->content->css.profile) return false;   // the poster layout (csslattice.h) is the session's own draw list
    u64 now = SDL_GetTicksNS();
    f32 dt = S.last_ns ? clampf((f32)((f64)(now - S.last_ns) * 1e-9), 0.0F, 0.05F) : 1.0F / 60.0F;
    S.last_ns = now;
    const bool css = s->st.phase == SESSION_CSS;
    const bool reveal = s_reveal >= 0.0F && (s->st.phase == SESSION_MATCH || s->st.phase == SESSION_LOADING) && !gfx_backend_is_gl();
    const bool stage = s->st.phase == SESSION_STAGE || s->st.phase == SESSION_LOADING || reveal;
    s_behind = false;
    if (css) {
        S.m = s->st.menus, S.mc = s->content;
        if (!S.shown) {   // a fresh entry (after a match, the results, the menu): nothing of the last visit's lens, hexagon pop or glides carries over
            memset(S.pl, 0, sizeof S.pl), memset(S.tb, 0, sizeof S.tb);
            S.fpos_ok = false;
            S.tdir = 0, S.u = 0.0F;
            // the grid and its flow are the last visit's (its joined players' slots, and its lattice: a theme picked since may have rebuilt the
            // content's in place, same pointer): rebuilt below for this room's content and menus, so the flow-in starts from the empty grid
            S.content = NULL, S.flow_dirty = true;
        }
        if (!S.shown || S.last_phase != SESSION_CSS) S.need_in = true;
    } else {
        if (stage && S.instant && !S.shown) {   // a screenshot run reaches the stage select without drawing the select screen: the empty grid anyway
            S.m = s->st.menus, S.mc = s->content, S.shown = true, S.u = 0.0F, S.last_phase = SESSION_STAGE;
        }
        if (!S.shown || !S.mc) {
            S.last_phase = s->st.phase;
            return false;
        }
        // just left: the out transition, over the next screen (the menus as they were)
        if (S.last_phase == SESSION_CSS) S.need_out = true;
    }
    S.last_phase = s->st.phase;
    if (getenv("SM_CSS_TRACE")) SDL_Log("css frame: phase %d shown %d u %.3f tdir %d tau %.3f need_in %d need_out %d appear %.2f inst %d", (int)s->st.phase, (int)S.shown, (double)S.u, (int)S.tdir, (double)S.tau, (int)S.need_in, (int)S.need_out, (double)s_appear, (int)S.instant);
    if (!S.mc) return false;
    if (S.bg_want_set) {
        if (bg_preset_load(&S.bg, S.bg_want)) snprintf(S.bg_name, sizeof S.bg_name, "%s", S.bg_want);
        S.bg_want_set = false;
        s_flagbg = s_flag_req && !gfx_backend_is_gl();
    }
    S.models = models;
#ifdef SM_GPU
    if (!gfx_backend_is_gl() && !cg_frame_begin(fb_w, fb_h)) return false;   // (the app's screen pass ends here: the rest of the work records copies and uploads)
#endif
    baked_frame(models);
    if (S.img_want && !S.video) image_load();
    bool size = (f32)fb_w != S.W || (f32)fb_h != S.H;
    S.W = (f32)fb_w, S.H = (f32)fb_h;
    if (size || S.content != S.mc || !S.g.lut) S.content = S.mc, rebuild();
    const bool appear = s_appear >= 0.0F && css && !gfx_backend_is_gl();
    if (appear && !s_appear_was) S.need_in = true;   // (the flow-in starts with the stencil, as it does on entering the select screen)
    s_appear_was = appear;
    if (S.need_in) {
        S.need_in = false;
        trans_start(1);
    }
    if (S.need_out) S.need_out = false, trans_start(-1);
    if (s_hold >= 0.0F) S.tdir = 1, S.tau = 1.0F - powf(1.0F - clampf(s_hold, 0.0F, 0.999F), 0.25F), dt = 0.0F;
    else if ((S.instant || s_settle) && S.tdir) S.tau = 1.0F;
    // The match with no reveal running (it's over, or there is none): the view is gone, an out flow still under way with it. A select screen
    // that goes straight to LOADING (a weird theme's set stage, the Subspace Army) starts that flow at START, and a LOADING whose loads are
    // already in lasts 30 ticks, less than the flow: the reveal opened its holes over the match, then the rest of the flow (the theme's
    // background, the grid's last cells) covered the match again for a few frames of its countdown.
    if (s->st.phase == SESSION_MATCH && !reveal && S.tdir < 0) S.tdir = 0, S.u = 0.0F;
    if (!css && !S.tdir && stage) {   // the stage select is on: the empty grid stays behind it (it slides in over it)
        s_behind = true;
        S.u = 0.0F;
    }
    if (!css && !S.tdir && !stage) {   // the out transition is over
        S.shown = false;
#ifdef SM_GPU
        if (!gfx_backend_is_gl()) cg_frame_end(false);
#endif
        return false;
    }
    if (stage && !s_behind) s_behind = true;   // (its out transition is still running: the stage waits for it, see cssview_progress)
    u64 t0 = SDL_GetTicksNS();
    if (gfx_backend_is_gl()) {
        GLint fbo = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
        S.fbo = (u32)fbo;
    }
    // $SM_CSS_BENCH with a screenshot run: before its frame, 300 frames at rest (the lenses as the menus
    // have them) and 300 through the in transition's flow, timed with the GPU's work (glFinish)
    static bool benched;
    if (!benched && S.instant && SDL_getenv("SM_CSS_BENCH")) {
        benched = true;
        s_prof = true;
        for (s32 m = 0; m < 2; m++) {
            f64 sum = 0, worst = 0;
            memset(s_prof_ms, 0, sizeof s_prof_ms);
            for (s32 i = 0; i < 360; i++) {
                if (m == 1) s_hold = 0.1F + 0.8F * (f32)(i % 300) / 300.0F, S.tdir = 1, S.tau = 1.0F - powf(1.0F - s_hold, 0.25F);
                u64 a0 = SDL_GetTicksNS();
                draw_body(fb_w, fb_h, css, m == 1 ? 0.0F : 1.0F / 60.0F);
                if (gfx_backend_is_gl()) glFinish();   // (gpu: the times are the CPU's)
                f64 ms = (f64)(SDL_GetTicksNS() - a0) / 1e6;
                if (i >= 60) sum += ms, worst = ms > worst ? ms : worst;
            }
            SDL_Log("cssview bench %s: %ux%u, %d lattice points, %d cells drawn, %d cells: avg %.2f ms, worst %.2f ms (cpu+gpu, glFinish); "
                    "background %.2f, lattice %.2f, players and bar %.2f",
                    m ? "flow" : "rest", fb_w, fb_h, (int)S.g.n, (int)s_ncells, (int)S.g.ncell, sum / 300.0, worst, s_prof_ms[0] / 360.0,
                    s_prof_ms[1] / 360.0, s_prof_ms[2] / 360.0);
        }
        s_hold = -1.0F, S.tdir = 0, S.u = 1.0F, s_prof = false;
        t0 = SDL_GetTicksNS();
    }
    draw_body(fb_w, fb_h, css, dt);
#ifdef SM_GPU
    if (reveal) reveal_holes(s_reveal, fb_w, fb_h);
    else if (appear) appear_holes(s_appear);
#endif
    S.view_ms = S.view_ms * 0.9F + (f32)(SDL_GetTicksNS() - t0) / 1e6F * 0.1F;
    S.shown = true;
#ifdef SM_GPU
    if (!gfx_backend_is_gl()) cg_blit_alpha(reveal || appear), cg_frame_end(true), cg_blit_alpha(false);
#endif
    return true;
}

bool cssview_load_preset(const char *name)
{
    BgParams p;
    if (!name || !bg_preset_load(&p, name)) return false;
    S.bg = p;
    snprintf(S.bg_name, sizeof S.bg_name, "%s", name);
    S.bg_want_set = false;
    return true;
}

void cssview_texture_nearest(u32 tex)
{
    if (!gfx_backend_is_gl()) return;
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
}

// ---- the look studio's lineup (cssview.h CssLineup) ----
//
// Rows of the original twelve, one row per game, drawn by the grid's own tile code (draw_tile: the look, the composite
// and the names exactly as the select screen has them) or as each bake's full portrait, over the background, a grey,
// black or a checkerboard. The select screen's own state (its size, menus, content) is put back afterwards.
bool cssview_lineup_frame(const CssLineup *l, Models *models, u32 fb_w, u32 fb_h)
{
    if (!S.ready || !l || !l->content || !fb_w || !fb_h) return false;
    static u64 last;
    static MenuState lm;
    static const SessionContent *lmc;
    const u64 now = SDL_GetTicksNS();
    const f32 dt = last ? clampf((f32)((f64)(now - last) * 1e-9), 0.0F, 0.05F) : 1.0F / 60.0F;
    last = now;
    if (S.bg_want_set) {
        if (bg_preset_load(&S.bg, S.bg_want)) snprintf(S.bg_name, sizeof S.bg_name, "%s", S.bg_want);
        S.bg_want_set = false;
    }
    const f32 W0 = S.W, H0 = S.H, u0 = S.u;
    const SessionContent *mc0 = S.mc;
    const MenuState m0 = S.m;
    Models *md0 = S.models;
    if (lmc != l->content) css_open(&lm, l->content), lmc = l->content;
    S.W = (f32)fb_w, S.H = (f32)fb_h, S.u = 1.0F, S.mc = l->content, S.m = lm, S.models = models;
    S.time += dt;
    const bool gl = gfx_backend_is_gl();
#ifdef SM_GPU
    if (!gl && !cg_frame_begin(fb_w, fb_h)) return false;
#endif
    baked_frame(models);
    look_resolve();
    if (gl) {
        GLint fbo = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
        S.fbo = (u32)fbo;
    }
    dr_set_target(S.fbo);
    if (gl) glViewport(0, 0, (GLsizei)fb_w, (GLsizei)fb_h);
    // the backdrop
    const f32 gv = l->backdrop == CSSV_BACK_GREY ? clampf(l->grey, 0.0F, 1.0F) : 0.0F;
    if (l->backdrop == CSSV_BACK_PRESET && S.bg_ok) {
        bg_want_brightness(false);
        bg_render(&S.bg, S.time, fb_w, fb_h, S.fbo);
        S.bg_ms = bg_last_ms();
    } else if (gl) {
        glBindFramebuffer(GL_FRAMEBUFFER, S.fbo);
        glClearColor(gv, gv, gv, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
    }
#ifdef SM_GPU
    else {
        cg_canvas_pass(true, gv, gv, gv);   // (open already after a preset background)
    }
#endif
    if (gl) glViewport(0, 0, (GLsizei)fb_w, (GLsizei)fb_h);
    if (l->backdrop == CSSV_BACK_CHECKER) {
        dr_begin(S.W, S.H);
        const f32 q = 16.0F * uu();
        for (s32 y = 0; (f32)y * q < S.H; y++)
            for (s32 x = 0; (f32)x * q < S.W; x++) dr_rect((f32)x * q, (f32)y * q, q, q, (x + y) & 1 ? rgba(150, 150, 150, 255) : rgba(95, 95, 95, 255));
        dr_flush();
    }
    if (s_lk.comp_rim > 0.0F) dr_capture_backdrop(S.fbo, (s32)fb_w, (s32)fb_h);
    if (s_lk.names && s_lk.backing_mode == 1) dr_capture_bg_full(S.fbo, (s32)fb_w, (s32)fb_h);   // (the names' cut-out bands show it)
    else dr_bg_full_drop();
    dr_begin(S.W, S.H);
    composite_setup();
    // the layout: a label column, then twelve columns; a row per game
    const s32 rows = l->rows < 1 ? 1 : l->rows > CSSV_LINEUP_ROWS ? CSSV_LINEUP_ROWS : l->rows;
    const f32 ax0 = l->area[2] > 0.0F ? l->area[0] : 0.0F, ay0 = l->area[2] > 0.0F ? l->area[1] : 0.0F;
    const f32 AW = l->area[2] > 0.0F ? l->area[2] : S.W, AH = l->area[2] > 0.0F ? l->area[3] : S.H;
    const f32 u = uu(), lw = l->no_labels ? 0.0F : 0.1F * AW, top = 0.04F * AH, aw = AW - lw - 0.02F * AW, ah = AH - 2.0F * top;
    const s32 ncols = l->cols > 0 && l->cols < CSSV_LINEUP_COLS ? l->cols : CSSV_LINEUP_COLS;
    const f32 px = aw / (f32)ncols, py = ah / (f32)rows, size = l->size > 0.05F ? l->size : 1.0F;
    const f32 sx = CSS_LAT_SX, sy = CSS_LAT_SY, th = CSS_LATTICE_DEG * (f32)M_PI / 180.0F;
    const f32 R = fminf(px / (1.7320508F * sx), py / (2.0F * sy)) * 0.97F * size;
    static const char *const kName[CSS_LAT_GAMES] = { "SMASH 64", "MELEE", "BRAWL", "SMASH 4", "ULTIMATE" };
    for (s32 r = 0; r < rows; r++) {
        const s32 game = l->game[r];
        const f32 cy = ay0 + top + py * ((f32)r + 0.5F);
        dr_font(DR_FONT_TITLE);
        const char *gl = game >= 0 && game < CSS_LAT_GAMES ? kName[game] : "?";
        f32 h = fit_text(14.0F * u, lw * 0.85F, gl);
        if (!l->no_labels) dr_text(ax0 + 0.012F * AW, cy - 0.5F * h, h, slice_color(game, 1.0F), gl);
        dr_font(DR_FONT_UI);
        for (s32 c = 0; c < ncols; c++) {
            const s32 cell = l->cell[r][c];
            const f32 cx = ax0 + lw + px * ((f32)c + 0.5F);
            if (!l->portraits) continue;
            if (cell < 0 || cell >= S.mc->ncells) {
                dr_text_c(cx, cy - 6.0F * u, 12.0F * u, fg(0.35F), "-");
                continue;
            }
            if (l->art == 0) {   // the cell as the grid draws it
                f32 poly[12];
                for (s32 k = 0; k < 6; k++) {
                    const f32 a = (f32)M_PI / 6.0F + (f32)k * (f32)M_PI / 3.0F, lx = R * sx * cosf(a), ly = R * sy * sinf(a);
                    poly[2 * k] = cx + lx * cosf(th) - ly * sinf(th), poly[2 * k + 1] = cy + lx * sinf(th) + ly * cosf(th);
                }
                Tile t = { poly, 6, cx, cy, th, R, 1.0F, sx, sy, 1.0F, clampf(l->colour, 0.0F, 1.0F), cell, game, false };
                draw_tile(&t);
                t.pop_only = true;   // (its pop-out, if it has one)
                draw_tile(&t);
                continue;
            }
            // the full portrait with its alpha, in a square
            const s32 e = session_cell_entry(S.mc, cell, game);
            const SessionFighter *f = e >= 0 ? &S.mc->roster[e] : NULL;
            const f32 side = fminf(px, py) * 0.98F * size;
            f32 rc[8] = { cx - 0.5F * side, cy - 0.5F * side, cx + 0.5F * side, cy - 0.5F * side, cx + 0.5F * side, cy + 0.5F * side, cx - 0.5F * side, cy + 0.5F * side };
            DrTex t;
            f32 asp;
            BakedTex bt;
            bool got = false;
            if (f && s_style == PORTRAIT_STYLE_BAKED && bakedart_get(game, f->kind, 0, fighter_id(f), false, &bt)) {   // framed to its silhouette
                t = (DrTex){ bt.tex, false, bt.premul, 0.0F, { bt.body[0], bt.body[1], bt.body[2], bt.body[3] } };
                asp = (bt.body[2] - bt.body[0]) / fmaxf(bt.body[3] - bt.body[1], 1e-3F);
                got = true;
            } else {
                got = f && body_art(game, f->kind, 0, false, f, &t, &asp);
            }
            if (got) {
                f32 w = side, hh = side;
                if (asp > 1.0F) hh = side / asp;
                else w = side * asp;
                if (!l->full_graded) {   // as the player's hexagon shows a still: without the palette's grade
                    DrComposite keep, plain;
                    dr_flush();
                    dr_composite_get(&keep);
                    plain = keep;
                    plain.grade = plain.duo = plain.rim = plain.ishadow = 0.0F;
                    plain.black = 0.0F, plain.white = 1.0F, plain.gamma = 1.0F, plain.bright = 0.0F, plain.contrast = 1.0F;
                    dr_composite(&plain);
                    dr_portrait(&t, rc, 4, cx, cy, w, hh, 1.0F, 1.0F);
                    dr_flush();
                    dr_composite(&keep);
                } else {
                    dr_portrait(&t, rc, 4, cx, cy, w, hh, 1.0F, clampf(l->colour, 0.0F, 1.0F));
                }
            } else {
                dr_figure(cx, cy - 0.4F * side, 0.8F * side, fg(0.27F), fighter_variant(cell));
            }
            dr_outline(rc, 4, 1.0F * u, border(0.25F));
            const char *nm = f ? f->label : S.mc->cells[cell].label;
            dr_text_c(cx, cy + 0.5F * side - 14.0F * u, 10.0F * u, fg(0.8F), nm);
        }
    }
    names_draw();
    dr_flush();
    if (gl) {
        glBindFramebuffer(GL_FRAMEBUFFER, S.fbo);
        glViewport(0, 0, (GLsizei)fb_w, (GLsizei)fb_h);
    }
#ifdef SM_GPU
    else cg_frame_end(true);
#endif
    lm = S.m;
    S.W = W0, S.H = H0, S.u = u0, S.mc = mc0, S.m = m0, S.models = md0;
    return true;
}

// The parameters the developer panel edits (cssui.cpp).
BgParams *cssview_bg_params(void) { return &S.bg; }
void cssview_set_bg_name(const char *name) { snprintf(S.bg_name, sizeof S.bg_name, "%s", name ? name : ""); }
void cssview_play(s32 dir) { trans_start(dir); }
void cssview_set_body_font(s32 which) { S.body_font = which, tx_body(which); }
