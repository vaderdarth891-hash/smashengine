// css.c — the character select with its game picker: a synced surface (ui.h rules). The stage is
// picked next, on the stage select (stagesel.c, FRONTEND §3.10); this file says which stages it offers.
//
// Cells (FRONTEND §3.13). The slices layout (the default): a cell is a fighter of one game (Melee's Fox, Brawl's
// Fox), laid out in a vertical slice per game; hovering a cell picks its game too (MenuState.game follows the
// pick), so there is no game picker. The merged layout (SESSION_CONTENT_CSS_MERGED): cells are canonical fighters
// (data/fighters.toml, FRONTEND §3.6), Fox is one cell whichever game he comes from, and each player picks the
// game on their own hexagon (the game picker: a tab per game the content has, or Y to cycle). Either way a cell
// is lockable when its fighter runs in that player's game.
// Mixed games (FRONTEND §3.7): the joined players may pick different games when the engine runs the
// mix (css_host_game: match_key_mixed_ok; M7b, any fighters of SSB64, Melee, Brawl, Smash 4 and
// Ultimate). The stage select offers every game's stages whatever the roster (css_stage_offered: every
// stage of the five games hosts a mix since research/crossgame.md §17, Poke Floats, Kongo Jungle and Pokemon
// Stadium among them; a one-game roster on another game's stage plays as a mix on it does), each with its
// game's badge, and the match's game is the drawn stage's. A mix the engine doesn't run: the banner says so
// and START is refused.
//
// Layout (FRONTEND §3.13, the former cssmock mockup): an angled hex lattice over the whole screen
// (csslattice.h: the fit, the roster order, the placement), the players' hexagons down the left edge,
// each hung off a 7-cell flower that a join reserves (the roster is placed again round it, and every
// hovering cursor rides its fighter to the new place), and the rules bar along the bottom (TIES and
// the cross-game rules). The cursors are free; a cell is hovered through the players' magnifiers
// (csslattice.h: the lenses are synced, so what a cursor points at is the same on every peer).
//
// Drawing. The app draws this screen itself (app/cssview.c: the background, the waves, the lenses'
// easing, the in/out flow, the portraits' compositing; all local presentation, read from MenuState
// and never written back). The draw list emitted here is the plain fallback the headless tools and
// tests render: cells as rects at their lensed places with the game's art, the players' boxes on
// their flowers, the rules bar, the banner and the cursors.
//
// Controls, per stream: any of A/START joins (and is consumed), the stick or D-pad moves the
// cursor, A on a hovered cell locks in, A on the Random button locks a random fighter in (below), B unlocks (the cursor
// back on the fighter) or leaves, X cycles
// the costume (hovering another fighter, or joining, puts the player back on its default: ui.h CSS_COSTUME_DEFAULT), Y cycles the game (or A on a game tab; in the slices layout Y cycles the costume back), A on the stock count's left / right half takes one /
// adds one (the tiebreak rule and the cross-game rules are off the bar for now, at their defaults), START with every joined player locked on one game (or a
// mix the engine runs) starts the stage select. Concurrent presses resolve in stream order.
// CPU players (below, "CPU players"): A on an empty port's CPU tag makes it a CPU and hands its token to the one who
// pressed; A on a fighter places the token there (the CPU's fighter), A on the CPU's hexagon picks the token up again,
// A on its level arrows sets its level, X / Y over its hexagon (or while carrying its token) its costume, A on its tag
// again turns it off. A or START on the port's own controller takes the slot over (a human joins there).
#include "sm_mii.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../fsession.h"
#include "cssprofile.h"
#include "sm_xhit.h"
#include "ssb64_stage.h"

// The costumes X cycles: the default (the room theme's costume when the theme has [[costume]] rules), then the
// picked fighter's own (its game's).
static s32 costume_count(const MenuState *m, const SessionContent *c, s32 p)
{
    s32 e = css_pick_entry(m, c, p);
    if (e < 0) {   // a cell without the player's game: its first game's fighter
        for (s32 g = 0; g < MGAME_COUNT && e < 0; g++) e = session_cell_entry(c, m->pick[p], g);
    }
    return e >= 0 && c->roster[e].ncostumes ? c->roster[e].ncostumes : 1;
}

static s32 ngames(const SessionContent *c)
{
    s32 n = 0;
    for (s32 g = 0; g < MGAME_COUNT; g++) n += (c->games >> g) & 1u;
    return n;
}

// The stages a mixed match may be on (research/crossgame.md §10, §13): each game's Final Destination and
// Battlefield-likes, whose geometry every game's fighters walk, land on and hang from. The others (SSB64's hazard stages, Pokemon Stadium's transformations) stay single-game.
static bool mix_stage(const MenuState *m, const SessionContent *c, s32 i)
{
    if (i < 0 || i >= c->nstages || !c->stages[i].ok) return false;
    const SessionStage *st = &c->stages[i];
    // every stage the five games play hosts a mix (research/crossgame.md §17: moving floors, their carry and the
    // stage's scripts answer every game's fighters, revivals start inside the stage)
    bool ok;
    switch (st->game) {
    case MGAME_SSB64: case MGAME_MELEE: case MGAME_BRAWL: case MGAME_SM4SH: case MGAME_ULTIMATE: ok = true; break;
    default: ok = false; break;
    }
    return ok;
}

// The first stage of the strip that hosts mixed matches, -1 none.
static s32 first_mix_stage(const MenuState *m, const SessionContent *c)
{
    for (s32 i = 0; i < c->nstages; i++)
        if (mix_stage(m, c, i)) return i;
    return -1;
}

s32 css_host_game(const MenuState *m, const SessionContent *c)
{
    if (m->hnh) {   // Half n Half: the games mix by its own rules (a split); the stage strip is every stage that hosts a mix
        if (mix_stage(m, c, m->stage)) return c->stages[m->stage].game;
        const s32 f = first_mix_stage(m, c);
        return f >= 0 ? c->stages[f].game : -1;
    }
    s32 first = -1;
    bool mixed = false;
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        if (!m->active[p]) continue;
        if (first < 0) first = m->game[p];
        else mixed |= m->game[p] != first;
    }
    if (first < 0 || !mixed) return first;
    // A mix: every player's game must mix (match_key_mixed_ok: only the games matter, so the key names
    // them and no kinds); the match is then on the picked stage when it hosts mixed matches, else on the
    // first one that does.
    MatchKey k;
    memset(&k, 0, sizeof k);
    k.stage_game = SM_GAME_MELEE;
    k.stage = -1;
    for (s32 i = 0; i < MATCH_KEY_CHARS; i++) k.kinds[i] = -1;
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++)
        if (m->active[p]) k.games[k.nchars++] = fsession_sm_game(m->game[p]);
    if (!match_key_mixed_ok(&k)) return -1;
    if (mix_stage(m, c, m->stage)) return c->stages[m->stage].game;
    s32 f = first_mix_stage(m, c);
    return f >= 0 ? c->stages[f].game : -1;
}

s32 css_match_game(const MenuState *m, const SessionContent *c)
{
    s32 h = css_host_game(m, c);
    if (h >= 0) return h;
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++)
        if (m->active[p]) return m->game[p];
    return m->stage >= 0 && m->stage < c->nstages ? c->stages[m->stage].game : c->default_game;
}

bool css_mixed(const MenuState *m, const SessionContent *c)
{
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++)
        if (m->active[p]) return css_host_game(m, c) < 0;
    return false;
}

// Several games among the joined players (a mix the engine runs, or one it refuses).
static bool several_games(const MenuState *m)
{
    s32 first = -1;
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        if (!m->active[p]) continue;
        if (first < 0) first = m->game[p];
        else if (m->game[p] != first) return true;
    }
    return false;
}

// The stage strip: the match game's stages, left to right; in a mixed match every game's that hosts one.
static bool in_strip(const MenuState *m, const SessionContent *c, s32 i, s32 game, bool mix)
{
    if (session_stage_event_only(&c->stages[i])) return false;   // (a special event's own stage: Tabuu's arena)
    return mix ? mix_stage(m, c, i) : c->stages[i].game == game;
}

// A mix the engine runs is being picked: the strip lists every game's mixed-match stages.
static bool mix_running(const MenuState *m, const SessionContent *c) { return m->hnh || (several_games(m) && !css_mixed(m, c)); }

bool css_stage_native(const MenuState *m, const SessionContent *c, s32 i)
{
    return i >= 0 && i < c->nstages && in_strip(m, c, i, css_match_game(m, c), mix_running(m, c));
}

// A stage of another game than the roster's (2026-12-20, the player: "no stage restriction on the stage select based on the
// roster"): the match is then a cross-game one, played as a mix on that stage is (the stage's game hosts, every fighter in its
// own game's rules: FRONTEND §3.7). Offered when the engine runs the joined players' games on that game's stage
// (match_key_mixed_ok: today every stage of the five games, research/crossgame.md §17); nobody joined, any.
static bool stage_hosts(const MenuState *m, const SessionContent *c, s32 i)
{
    if (!mix_stage(m, c, i)) return false;
    MatchKey k;
    memset(&k, 0, sizeof k);
    k.stage_game = fsession_sm_game(c->stages[i].game);
    k.stage = -1;
    for (s32 j = 0; j < MATCH_KEY_CHARS; j++) k.kinds[j] = -1;
    for (s32 p = 0; p < UI_MAX_PLAYERS && k.nchars < MATCH_KEY_CHARS; p++)
        if (m->active[p]) k.games[k.nchars++] = fsession_sm_game(m->game[p]);
    return match_key_mixed_ok(&k);
}

bool css_stage_offered(const MenuState *m, const SessionContent *c, s32 i)
{
    if (i < 0 || i >= c->nstages || session_stage_event_only(&c->stages[i])) return false;
    return css_stage_native(m, c, i) || stage_hosts(m, c, i);
}


// ---- the lattice under the menus ----

u32 css_joined_mask(const MenuState *m)
{
    u32 k = 0;
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) k |= (m->active[p] ? 1u : 0u) << p;
    return k;
}

s32 css_cell_slot(const MenuState *m, const SessionContent *c, s32 cell)
{
    if (!c->css.ok || cell < 0 || cell >= c->ncells) return -1;
    return c->css.cell_slot[css_joined_mask(m)][cell];
}

static bool cell_home_mask(const SessionContent *c, u32 mask, s32 cell, f32 *x, f32 *y)
{
    s32 q = c->css.ok && cell >= 0 && cell < c->ncells ? c->css.cell_slot[mask][cell] : -1;
    if (q < 0) {
        *x = UI_SPACE_W * 0.5F, *y = UI_SPACE_H * 0.5F;
        return false;
    }
    *x = c->css.slot[q].x, *y = c->css.slot[q].y;
    return true;
}

// The magnifiers: one per joined, unlocked player over its pick (players on one cell share one),
// composed in player order (csslattice.h). owner[k]: the first player of lens k.
s32 css_lenses_owned(const MenuState *m, const SessionContent *c, CssLens out[UI_MAX_PLAYERS], s32 owner[UI_MAX_PLAYERS])
{
    const CssLattice *L = &c->css;
    u32 mask = css_joined_mask(m);
    s32 n = 0;
    if (!L->ok || L->poster || L->train) return 0;   // (the poster and train layouts have no lens)
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        f32 hx, hy;
        if (!m->active[p] || m->ready[p] || !(m->hover >> p & 1u) || !cell_home_mask(c, mask, m->pick[p], &hx, &hy)) continue;
        // the lean, at most a cell (the cursor is over the cell, but for a tick's movement)
        f32 lx = (m->cursor_x[p] - hx) * CSS_LENS_FOLLOW, ly = (m->cursor_y[p] - hy) * CSS_LENS_FOLLOW, l2 = lx * lx + ly * ly;
        if (l2 > L->R * L->R) {
            f32 k = L->R / sm_sqrtf(l2);
            lx *= k, ly *= k;
        }
        f32 x = hx + lx, y = hy + ly;
        s32 k = 0;
        for (; k < n; k++) {
            f32 dx = out[k].x - x, dy = out[k].y - y;
            if ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) < 0.5F * L->R) break;
        }
        if (k < n) continue;
        if (owner) owner[n] = p;
        out[n++] = (CssLens){ x, y, CSS_LENS_MAG - 1.0F, CSS_LENS_R * L->R };
    }
    css_lens_prepare(out, n);
    return n;
}
s32 css_lenses(const MenuState *m, const SessionContent *c, CssLens out[UI_MAX_PLAYERS]) { return css_lenses_owned(m, c, out, NULL); }

// The cell a point hovers through the lenses (the nearest lensed centre in units of its drawn size;
// `keep`, the player's current cell, favoured: its distance weighed by CSS_HOVER_KEEP), -1 none. (Until 2026-12-21 the
// weight divided the kept cell's reach instead, so a cursor near a hovered cell's edge with an empty slot beside it lost
// the cell, then found it again unweighed: hovered and not, every tick, Smash 4's King Dedede's corner.)
static s32 hover_at(const MenuState *m, const SessionContent *c, const CssLens *l, s32 nl, f32 x, f32 y, s32 keep)
{
    const CssLattice *L = &c->css;
    if (!L->ok) return -1;
    u32 mask = css_joined_mask(m);
    s32 best = -1;
    f32 bd = CSS_HOVER_MAX * CSS_HOVER_MAX;
    if (L->poster) {   // the rectangle under the point (they don't overlap)
        for (s32 i = 0; i < c->ncells; i++) {
            s32 q = L->cell_slot[mask][i];
            if (q < 0) continue;
            f32 dx = x - L->slot[q].x, dy = y - L->slot[q].y;
            if ((dx < 0 ? -dx : dx) <= 0.5F * L->pw && (dy < 0 ? -dy : dy) <= 0.5F * L->ph) return i;
        }
        return -1;
    }
    if (L->train) {   // the figure box under the point, the front-most row's (csslattice.h "The train layout")
        const s32 q = css_train_hit(L, x, y);
        for (s32 i = 0; q >= 0 && i < c->ncells; i++)
            if (L->cell_slot[mask][i] == q) return i;
        return -1;
    }
    for (s32 i = 0; i < c->ncells; i++) {
        s32 q = L->cell_slot[mask][i];
        if (q < 0) continue;
        f32 wx, wy, k;
        css_lens_tile(l, nl, L->slot[q].x, L->slot[q].y, 0.5F * L->R, &wx, &wy, &k);
        f32 dx = x - wx, dy = y - wy, s = L->R * k / (i == keep ? CSS_HOVER_KEEP : 1.0F);
        f32 d = (dx * dx + dy * dy) / (s * s);
        if (d < bd) bd = d, best = i;
    }
    return best;
}

s32 css_hover_cell(const MenuState *m, const SessionContent *c, s32 p)
{
    CssLens l[UI_MAX_PLAYERS];
    s32 nl = css_lenses(m, c, l);
    return hover_at(m, c, l, nl, m->cursor_x[p], m->cursor_y[p], (m->hover >> p & 1u) ? m->pick[p] : -1);
}

// ---- rects (synced: they are what A hits) ----

// A player's hexagon at rest: centred on its flower, corners out towards the flower's neighbours.
static f32 fabsf_(f32 v) { return v < 0.0F ? -v : v; }
static f32 panel_k(const SessionContent *c) { return c->css.panel_k > 0.0F ? c->css.panel_k : 1.0F; }

// The wings layout's row: only the joined players' boxes, centred; port p's index in it, and how many boxes it holds (an empty port's: the one
// that would be added after the last).
// F3's test boxes (the debug panel): placeholder players after the real ones, so the row, its centring and the Random button can be watched
// at up to eight. Local and for the eye only: a session that uses it is not one to play online.
static s32 s_dbg_extra;
void css_debug_extra_boxes(s32 n) { s_dbg_extra = n < 0 ? 0 : n > 7 ? 7 : n; }
s32 css_debug_extra_boxes_get(void) { return s_dbg_extra; }
static s32 dbg_extra(const MenuState *m)   // (the row holds eight)
{
    s32 n = 0;
    for (s32 q = 0; q < UI_MAX_PLAYERS; q++) n += m->active[q] != 0;
    return s_dbg_extra > 8 - n ? 8 - n : s_dbg_extra;
}

static s32 wing_index(const MenuState *m, s32 p, s32 *count)
{
    s32 idx = 0, n = 0;
    for (s32 q = 0; q < UI_MAX_PLAYERS; q++) {
        if (!m->active[q]) continue;
        if (q < p) idx++;
        n++;
    }
    if (!m->active[p]) idx = n, n++;
    *count = n + dbg_extra(m);
    return idx;
}

// The wings' boxes' pitch: Half n Half's boxes are one and a half times as wide (two fighters in each), the gap the same.
static f32 wing_pitch_of(const MenuState *m, const CssLattice *L)
{
    return m && m->hnh ? CSS_HNH_BOX_K * 1.8F * L->panel_r + (L->wing_pitch - 1.8F * L->panel_r) : L->wing_pitch;
}

static bool panel_at(const MenuState *m, const SessionContent *c, s32 p, f32 *cx, f32 *cy, f32 *r)
{
    const CssLattice *L = &c->css;
    if (!L->ok || p < 0 || p >= UI_MAX_PLAYERS) return false;
    if (L->wings && m) {
        s32 n;
        const s32 idx = wing_index(m, p, &n);
        *cx = L->wing_cx + ((f32)idx - 0.5F * (f32)(n - 1)) * wing_pitch_of(m, L), *cy = L->panel[p][1], *r = L->panel_r;
        return true;
    }
    if (L->strip) {   // the slices layout: in the row along the bottom
        *cx = L->panel[p][0], *cy = L->panel[p][1], *r = L->panel_r;
        return true;
    }
    if (L->flower[p][0] < 0) return false;
    *cx = L->slot[L->flower[p][0]].x, *cy = L->slot[L->flower[p][0]].y;
    *r = CSS_PANEL_SIZE * L->R;
    return true;
}

bool css_panel_hex(const MenuState *m, const SessionContent *c, s32 p, f32 *cx, f32 *cy, f32 *r) { return panel_at(m, c, p, cx, cy, r); }

// A test box's place (F3): its k-th after the joined players'.
bool css_wing_test_box(const MenuState *m, const SessionContent *c, s32 k, f32 *cx, f32 *cy, f32 *r)
{
    const CssLattice *L = &c->css;
    if (!L->ok || !L->wings || k < 0 || k >= dbg_extra(m)) return false;
    s32 n = 0;
    for (s32 q = 0; q < UI_MAX_PLAYERS; q++) n += m->active[q] != 0;
    *cx = L->wing_cx + ((f32)(n + k) - 0.5F * (f32)(n + dbg_extra(m) - 1)) * wing_pitch_of(m, L), *cy = L->panel[0][1], *r = L->panel_r;
    return true;
}

// The game picker (merged layout): one tab per game the content has, in a row across the hexagon's lower part.
static UiRect tab_rect(const MenuState *m, const SessionContent *c, s32 port, s32 game)
{
    UiRect none = { 0, 0, 0, 0 };
    f32 cx, cy, r;
    if (ngames(c) < 2 || session_css_slices(c) || game < 0 || game >= MGAME_COUNT || !(c->games & (1u << game)) || !panel_at(m, c, port, &cx, &cy, &r)) return none;
    s32 k = 0, n = ngames(c);
    for (s32 g = 0; g < game; g++) k += (c->games >> g) & 1u;
    // big enough to aim at with a stick (scripted players crawl about a unit a tick)
    const f32 total = 1.3F * r, gap = 0.03F * r, w = (total - gap * (f32)(n - 1)) / (f32)n, h = 0.2F * r > 4.5F ? 0.2F * r : 4.5F;
    UiRect t = { cx - total * 0.5F + (w + gap) * (f32)k, cy + 0.5F * r, w, h };
    if (c->css.wings) t.y = cy + 0.9F * r * panel_k(c) - h - 0.6F;   // (the wings: along the box's bottom, inside it; the fighter stands on them)
    return t;
}

// The stock count (A on its left half takes one, on its right half adds one): no bar along the bottom (FRONTEND §3.13 "The stock
// count"), a box of its own: in the wings the room the players' row keeps at its left end, the Random button's mirror; in the poster
// along the top of the hole (CssLattice.rules, built with the lattice). The tiebreak is off the screen for now (random ties); the
// cross-game rules too (every rule's zero) unless the content sets SESSION_CONTENT_XG_BAR, which stacks their toggles up the left
// edge above the stock count (over the roster's corner: only the cross-game test content shows them).
static const u8 kXgOptions[CSS_XG_RULES] = { 2, 2, 2, 4 };
static UiRect rules_rect(const SessionContent *c)
{
    const CssLattice *L = &c->css;
    if (L->rules[2] > 0.0F) {
        UiRect r = { L->rules[0], L->rules[1], L->rules[2], L->rules[3] };
        return r;
    }
    UiRect r = { 2.0F, UI_SPACE_H - 9.0F, 40.0F, 7.0F };   // (a lattice built without a players' row: the bottom left corner)
    return r;
}
static UiRect xg_rect(const SessionContent *c, s32 rule)
{
    UiRect none = { 0, 0, 0, 0 };
    if (!(c->flags & SESSION_CONTENT_XG_BAR) || ngames(c) < 2 || rule < 0 || rule >= CSS_XG_RULES) return none;
    const f32 w = 40.0F, h = 5.0F, gap = 1.0F;
    UiRect t = rules_rect(c);
    UiRect r = { t.x, t.y - (h + gap) * (f32)(rule + 1), w, h };
    return r;
}

const char *css_rule_label(const MenuState *m, s32 rule)
{
    if (rule < 0) { // the stock count
        static char buf[CSS_STOCKS_MAX + 1][24];
        u8 n = m->stocks < CSS_STOCKS_MIN ? CSS_STOCKS_MIN : m->stocks > CSS_STOCKS_MAX ? CSS_STOCKS_MAX : m->stocks;
        if (!buf[n][0]) snprintf(buf[n], sizeof buf[n], "<   %u STOCK%s   >", (unsigned)n, n == 1 ? "" : "S");
        return buf[n];
    }
    u8 v = m->xg[rule];
    switch (rule) {
    case CSS_XG_HITLAG: return v == SM_XG_HITLAG_LONGER ? "HITLAG: LONGER" : "HITLAG: VICTIM";
    case CSS_XG_LEDGE_TRUMP: return v == SM_XG_TRUMP_EXCLUSIVE ? "LEDGE: EXCLUSIVE" : "LEDGE: TRUMP";
    case CSS_XG_SIZE: return v == SM_XG_SIZE_NORMALISED ? "SIZE: NORMALISED" : "SIZE: HOME";
    default:
        return v == SM_XG_GRAB_WINS ? "GRAB: GRAB WINS" : v == SM_XG_GRAB_HIT_WINS ? "GRAB: HIT WINS" : v == SM_XG_GRAB_BOTH ? "GRAB: BOTH"
                                                                                                                           : "GRAB: GRABBER";
    }
}
bool css_rule_live(const MenuState *m, const SessionContent *c) { return mix_running(m, c); }

static s32 tab_at(const MenuState *m, const SessionContent *c, s32 port, f32 x, f32 y)
{
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        UiRect r = tab_rect(m, c, port, g);
        if (r.w > 0.0F && ui_hit(r, x, y)) return g;
    }
    return -1;
}

// The roster entry player p would lock on cell `cell`, if it runs (else -1).
static s32 lockable(const SessionContent *c, s32 cell, s32 game)
{
    s32 e = session_cell_entry(c, cell, game);
    return e >= 0 && c->roster[e].ok ? e : -1;
}

// Player p's pick: a slices cell brings its game. Another fighter (cell or game) starts on its default costume (and a group's
// cell on its first body until the cursor's zone says otherwise: set_form).
static void set_pick(MenuState *m, const SessionContent *c, s32 p, s32 cell)
{
    s32 g = session_cell_game(c, cell);
    if (cell != m->pick[p] || (g >= 0 && g != m->game[p])) m->costume[p] = CSS_COSTUME_DEFAULT;
    if (cell != m->pick[p]) m->form[p] = 0, m->form_pin &= (u8)~(1u << p);
    m->pick[p] = (s16)cell;
    if (g >= 0) m->game[p] = (u8)g;
}

// ---- Zones (FRONTEND §3.13 "Zones") ----
//
// Pyra and Mythra share one cell, as the Pokemon Trainer's three Pokemon do (fsession.c cell_root); where the cursor is inside
// it picks the body, with nothing drawn to show the split: Pyra on the left half, Mythra on the right; Squirtle at the top,
// Ivysaur at the bottom left, Charizard at the bottom right (a triangle about the cell's centre). The hovered body is the
// player's fighter (its name, its 3D preview), A locks it in, and the zone is kept while locked (MenuState.form). Synced: the
// zone is a function of the synced cursor and the lattice, so every peer picks the same body.

s32 css_form_zone(s32 n, f32 cx, f32 cy, f32 x, f32 y)
{
    const f32 dx = x - cx, dy = y - cy;
    if (n == 2) return dx < 0.0F ? 0 : 1;
    if (n == 3) return -dy > 0.57735027F * (dx < 0.0F ? -dx : dx) ? 0 : dx < 0.0F ? 1 : 2;   // (above the two 30 degree lines: the top)
    return 0;
}

// q's zone of its pick from point x, y: the cell where it is drawn (through the lenses), its zones about that centre.
static void set_form(MenuState *m, const SessionContent *c, s32 q, const CssLens *l, s32 nl, f32 x, f32 y)
{
    s16 f[SESSION_CELL_FORMS];
    const s32 n = session_cell_forms(c, m->pick[q], m->game[q], f);
    f32 cx, cy, k;
    if (n && (m->form_pin >> q & 1u)) return;   // (a click on the box chose the body: the cursor's place in the cell no longer does)
    if (!n || !cell_home_mask(c, css_joined_mask(m), m->pick[q], &cx, &cy)) {
        m->form[q] = 0;
        return;
    }
    if (!c->css.poster && !c->css.train) css_lens_tile(l, nl, cx, cy, 0.5F * c->css.R, &cx, &cy, &k);
    m->form[q] = (u8)css_form_zone(n, cx, cy, x, y);
}

s32 css_pick_entry(const MenuState *m, const SessionContent *c, s32 p)
{
    if (p < 0 || p >= UI_MAX_PLAYERS) return -1;
    const s32 e = session_cell_entry(c, m->pick[p], m->game[p]);
    s16 f[SESSION_CELL_FORMS];
    const s32 n = e >= 0 ? session_cell_forms(c, m->pick[p], m->game[p], f) : 0;
    return n ? f[m->form[p] % n] : e;
}

static void cursor_to_cell(MenuState *m, const SessionContent *c, s32 p, s32 cell);

// ---- Half n Half ----
//
// The room theme's mode (MenuState.hnh, ThemeDef.mode "half_n_half"; the match is a split: research/crossgame.md §18): every player picks
// TWO fighters, any two of any games (a pair of one game, or one fighter twice), and the match runs both stages at once, a body of each fighter per player. A on a
// fighter locks the FIRST in (MenuState.pick1 and the rest keep it, `second` has the player's bit), the pick above is then the second
// (hovered, A locks it: ready, both locked); B unlocks the second, B again takes the first back (unlocked, hovered), and so on.
// A lock is refused (nothing happens) only when the fighter brings bodies of its own (a split has two bodies a player: Ice Climbers, the
// Pokemon Trainer, Pyra and Mythra, Zelda and Sheik, a Charizard's partner) or its game has no split rules: css_hnh_why says which. A CPU
// can't be added (nobody picks its two; research/crossgame.md §18.12 for what it would take).

bool css_hnh_second(const MenuState *m, s32 p) { return m->hnh && p >= 0 && p < UI_MAX_PLAYERS && (m->second >> p & 1u); }
bool css_hnh_done(const MenuState *m, s32 p) { return css_hnh_second(m, p) && m->ready[p]; }

void css_slot_pick(const MenuState *m, s32 p, s32 slot, s16 *cell, u8 *game, s8 *costume, u8 *form)
{
    const bool two = css_hnh_second(m, p);
    if (slot == 0 && two) *cell = m->pick1[p], *game = m->game1[p], *costume = m->costume1[p], *form = m->form1[p];
    else if (slot == 0 || (two && (m->ready[p] || m->pick[p] != m->pick1[p] || m->game[p] != m->game1[p])))
        *cell = m->pick[p], *game = m->game[p], *costume = m->costume[p], *form = m->form[p];   // (the second's slot is empty while the pick is still the first's)
    else *cell = -1, *game = m->game[p], *costume = CSS_COSTUME_DEFAULT, *form = 0;
}

s32 css_slot_entry(const MenuState *m, const SessionContent *c, s32 p, s32 slot)
{
    s16 cell;
    u8 game, form;
    s8 cs;
    css_slot_pick(m, p, slot, &cell, &game, &cs, &form);
    if (cell < 0 || cell >= c->ncells) return -1;
    const s32 e = session_cell_entry(c, cell, game);
    s16 f[SESSION_CELL_FORMS];
    const s32 n = e >= 0 ? session_cell_forms(c, cell, game, f) : 0;
    return n ? f[form % n] : e;
}

// The games of the fighters locked in by every player but `skip` (and `skip`'s own first when it picks its second).
static u32 hnh_games_locked(const MenuState *m, s32 skip)
{
    u32 u = 0;
    for (s32 q = 0; q < UI_MAX_PLAYERS; q++) {
        if (!m->active[q] || !css_hnh_second(m, q)) continue;
        u |= 1u << (m->game1[q] & 31u);
        if (q != skip && m->ready[q]) u |= 1u << (m->game[q] & 31u);
    }
    return u;
}
u32 css_hnh_games(const MenuState *m) { return hnh_games_locked(m, -1); }

// Why player p can't lock roster entry e (of game g) as its next fighter in Half n Half: NULL when it can.
const char *css_hnh_refuse(s32 g, s32 kind)
{
    const GameModule *gm = fsession_game_module(g);
    SmBodySpec b[SM_PLAYER_BODIES];
    if (!gm || !gm->split) return "CAN'T SPLIT";
    if (gm->bodies && gm->bodies(kind, b, SM_PLAYER_BODIES - 1)) return "BRINGS A PARTNER: NOT IN HALF N HALF";
    return NULL;
}
const char *css_hnh_why_entry(const MenuState *m, const SessionContent *c, s32 p, s32 e, s32 g)
{
    if (!m->hnh || e < 0) return NULL;
    (void)p;
    return css_hnh_refuse(g, c->roster[e].kind);
}
const char *css_hnh_why(const MenuState *m, const SessionContent *c, s32 p)
{
    if (!m->hnh) return NULL;
    return css_hnh_why_entry(m, c, p, css_pick_entry(m, c, p), m->game[p]);
}

bool css_hnh_valid(const MenuState *m, const SessionContent *c)
{
    (void)c;
    s32 n = 0;
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        if (!m->active[p]) continue;
        if (!css_hnh_done(m, p)) return false;   // (every player has both fighters locked: any pair is a match)
        n++;
    }
    return n > 0;
}

// A on a fighter p can lock: the first goes in the stash and the second is picked next, or (the second, or outside the mode) p is ready.
static void hnh_lock(MenuState *m, s32 p)
{
    const u8 bit = (u8)(1u << p);
    m->rnd_pick &= (u8)~bit;
    if (m->hnh && !(m->second & bit)) {
        m->pick1[p] = m->pick[p], m->costume1[p] = m->costume[p], m->game1[p] = m->game[p], m->form1[p] = m->form[p];
        m->second |= bit;
        m->ready[p] = 0;
        m->costume[p] = CSS_COSTUME_DEFAULT;
        m->form_pin &= (u8)~bit;
    } else {
        m->ready[p] = 1;
    }
}

// B with the second fighter unlocked: back to the first (unlocked, hovered again).
static void hnh_back(MenuState *m, const SessionContent *c, s32 p)
{
    const u8 bit = (u8)(1u << p);
    m->pick[p] = m->pick1[p], m->costume[p] = m->costume1[p], m->game[p] = m->game1[p], m->form[p] = m->form1[p];
    m->second &= (u8)~bit;
    m->form_pin &= (u8)~bit;
    m->rnd_pick &= (u8)~bit;
    cursor_to_cell(m, c, p, m->pick[p]);
}

// Whether p's fighter (its zone's body) runs: what A locks.
static bool pick_lockable(const MenuState *m, const SessionContent *c, s32 p)
{
    const s32 e = css_pick_entry(m, c, p);
    return e >= 0 && c->roster[e].ok && !css_hnh_why_entry(m, c, p, e, m->game[p]);
}

bool css_cycle_form(MenuState *m, const SessionContent *c, s32 p)
{
    s16 f[SESSION_CELL_FORMS];
    if (p < 0 || p >= UI_MAX_PLAYERS || m->pick[p] < 0 || m->pick[p] >= c->ncells) return false;
    const s32 n = session_cell_forms(c, m->pick[p], m->game[p], f);
    if (!n) return false;
    for (s32 k = 1; k <= n; k++) {   // (the next body that runs)
        const s32 nf = (m->form[p] + k) % n;
        if (c->roster[f[nf]].ok) {
            m->form[p] = (u8)nf;
            break;
        }
    }
    m->form_pin |= (u8)(1u << p);
    return true;
}

static void cursor_to_cell(MenuState *m, const SessionContent *c, s32 p, s32 cell)
{
    cell_home_mask(c, css_joined_mask(m), cell, &m->cursor_x[p], &m->cursor_y[p]);
    m->hover |= (u8)(1u << p);
}
void css_cursor_to_cell(MenuState *m, const SessionContent *c, s32 p, s32 cell) { cursor_to_cell(m, c, p, cell); }

// ---- the Random button (FRONTEND §3.13 "Random") ----
//
// A wide hexagon at the bottom right (CssLattice.rnd). A cursor over it lights it (MenuState.rnd_hover; no cell is
// hovered then, so no lens); A on it, locked in or not, picks a fighter at random among those the player can lock
// (a placed cell whose fighter runs and this copy of its game has: in the slices layout every game's, in the merged
// layout the player's game's), never the one the player had when there is another, on its default costume, and
// locks it in as A on that cell would (MenuState.rnd_pick says the lock came from here). The draw is a hash of the
// session's seed and tick (css_step's `seed`) and the player's port, so every peer, spectator and resimulation picks
// the same. B then unlocks as after any lock: the cursor comes back out on the fighter.

bool css_random_poly(const MenuState *m, const SessionContent *c, f32 out[12])
{
    if (!c->css.ok || !c->css.rnd_ok) return false;
    const CssLattice *L = &c->css;
    if (L->wings && m) {   // the wings: as wide as the row of boxes leaves room (down to a tall sliver at eight)
        s32 n = dbg_extra(m);
        for (s32 q = 0; q < UI_MAX_PLAYERS; q++) n += m->active[q] != 0;
        f32 w = L->wing_rw1;
        if (n > 0) {   // (the row's last box: the row is centred, so it is half the row's pitches right of the middle)
            const f32 avail = L->wing_rx - (L->wing_cx + 0.5F * (f32)(n - 1) * wing_pitch_of(m, L) + 0.9F * L->panel_r * (m->hnh ? CSS_HNH_BOX_K : 1.0F) + CSS_WING_GAP);
            w = avail < L->wing_rw0 ? L->wing_rw0 : avail > L->wing_rw1 ? L->wing_rw1 : avail;
        }
        css_wing_random(L, w, out);
        return true;
    }
    memcpy(out, L->rnd, sizeof L->rnd);
    return true;
}

bool css_random_hit(const MenuState *m, const SessionContent *c, f32 x, f32 y)
{
    f32 p[12];
    return css_random_poly(m, c, p) && css_lat_in_convex(p, 6, x, y);
}

UiRect css_random_aim(const MenuState *m, const SessionContent *c)
{
    UiRect none = { 0, 0, 0, 0 };
    f32 p[12];
    if (!css_random_poly(m, c, p)) return none;
    f32 x = 0.0F, y = 0.0F;
    for (s32 k = 0; k < 6; k++) x += p[2 * k] / 6.0F, y += p[2 * k + 1] / 6.0F;
    const f32 h = 0.5F * c->css.R;
    UiRect r = { x - h, y - h, 2.0F * h, 2.0F * h };
    return r;
}

static u32 rnd_hash(u32 seed, s32 p)
{
    u32 h = seed ^ (u32)(p + 1) * 0x9E3779B9u;
    h ^= h >> 16, h *= 0x85EBCA6Bu, h ^= h >> 13, h *= 0xC2B2AE35u, h ^= h >> 16;
    return h;
}

// The game player p would lock cell `cell` in (slices: the cell's own; merged: the player's), -1 when it can't.
static s32 random_game(const MenuState *m, const SessionContent *c, s32 p, s32 cell)
{
    s32 g = session_cell_game(c, cell) >= 0 ? session_cell_game(c, cell) : m->game[p];
    s32 e = lockable(c, cell, g);
    if (e >= 0 && m->hnh && css_hnh_why_entry(m, c, p, e, g)) return -1;   // (Half n Half: a fighter p could lock)
    return e >= 0 && c->roster[e].avail ? g : -1;
}

s32 css_random_candidates(const MenuState *m, const SessionContent *c, s32 p, s32 *out, s32 max)
{
    u32 mask = css_joined_mask(m);
    s32 n = 0;
    for (s32 i = 0; i < c->ncells; i++) {
        if (!c->css.ok || c->css.cell_slot[mask][i] < 0 || random_game(m, c, p, i) < 0) continue;
        if (out && n < max) out[n] = i;
        n++;
    }
    return n;
}

// A on the button: a random fighter for player p, locked in. False when there is none.
static bool random_pick(MenuState *m, const SessionContent *c, s32 p, u32 seed)
{
    const u32 mask = css_joined_mask(m);
    const s32 n = css_random_candidates(m, c, p, NULL, 0), had = m->pick[p];
    const bool skip = n > 1 && had >= 0 && had < c->ncells && c->css.cell_slot[mask][had] >= 0 && random_game(m, c, p, had) >= 0;
    const s32 nn = n - (skip ? 1 : 0);
    if (nn <= 0) return false;
    s32 k = (s32)(rnd_hash(seed, p) % (u32)nn), cell = -1;
    for (s32 i = 0; i < c->ncells && cell < 0; i++) {
        if (c->css.cell_slot[mask][i] < 0 || random_game(m, c, p, i) < 0 || (skip && i == had)) continue;
        if (k-- == 0) cell = i;
    }
    if (cell < 0) return false;
    if (session_cell_game(c, cell) < 0) m->game[p] = (u8)random_game(m, c, p, cell);
    set_pick(m, c, p, cell);
    s16 f[SESSION_CELL_FORMS];
    const s32 nf = session_cell_forms(c, cell, m->game[p], f);
    m->form[p] = (u8)(nf ? rnd_hash(seed ^ 0x464F524Du, p) % (u32)nf : 0);   // (a group's cell: one of its bodies)
    if (nf && !c->roster[f[m->form[p]]].ok) m->form[p] = 0;
    m->costume[p] = CSS_COSTUME_DEFAULT;
    m->ready[p] = 1;
    m->hover &= (u8) ~(1u << p);
    hnh_lock(m, p);   // (Half n Half: the first fighter goes in the stash and the second is next)
    m->rnd_pick |= (u8)(1u << p);
    return true;
}

// ---- CPU players (FRONTEND §3.13 "CPU players") ----
//
// A port no human holds can be a CPU: MenuState.cpu (a bit per port) with `active` set, so the lattice, the game
// rules, the descriptor and the stage select see one more player. It has no cursor. Its token (the chip a human
// places on a fighter, as in the games) is carried by at most one human (MenuState.carry): while carried the CPU is
// unlocked and hovers what its carrier points at (its lens), and the carrier's A on a fighter it can lock places the
// token there (the CPU locked on it), B puts it down on the fighter it shows. Otherwise a CPU is locked in. A human
// whose controller is the CPU's port presses A or START: the CPU goes and the human joins there. Everything here is
// synced (the ui.h rules): every peer and spectator sees the same CPUs and the same fighters.

static UiRect rect_none(void)
{
    UiRect r = { 0, 0, 0, 0 };
    return r;
}

UiRect css_cpu_toggle_rect(const MenuState *m, const SessionContent *c, s32 q)
{
    f32 cx, cy, r;
    if (m->hnh || q < 0 || q >= UI_MAX_PLAYERS || (m->active[q] && !css_is_cpu(m, q)) || !panel_at(m, c, q, &cx, &cy, &r)) return rect_none();   // (no CPUs in Half n Half: two fighters each)
    if (c->css.wings && !m->active[q]) {   // the wings: one "+ CPU" for the next free port, at the last box's bottom right corner
        s32 first = 0;
        while (first < UI_MAX_PLAYERS && m->active[first]) first++;
        s32 n = 0;
        for (s32 k = 0; k < UI_MAX_PLAYERS; k++) n += m->active[k] != 0;
        if (q != first || n == 0) return rect_none();
        f32 lx, ly, lr;   // (the last box: the one at the end of the row)
        s32 last = UI_MAX_PLAYERS - 1;
        while (last >= 0 && !m->active[last]) last--;
        if (!panel_at(m, c, last, &lx, &ly, &lr)) return rect_none();
        const f32 w = 0.8F * lr, h = 0.2F * lr > 4.0F ? 0.2F * lr : 4.0F, hw = 0.9F * lr, hh = hw * panel_k(c);
        UiRect t = { lx + hw + 0.6F, ly + hh - h, w, h };   // (just outside the corner: the name and costume run along the box's bottom)
        return t;
    }
    if (!m->active[q] && !c->css.strip) {   // the merged layout's empty port: its flower holds cells; a tag under its join hint
        UiRect t = { 0.8F, cy + 3.8F, 15.0F, 4.5F };
        return t;
    }
    if (c->css.wings) {   // the wings' box: a small tag in its top left corner (where a human's P1 sits), clear of the fighter's face
        const f32 hw = 0.9F * r, hh = hw * panel_k(c), th = 0.13F * r > 2.6F ? 0.13F * r : 2.6F;
        UiRect t = { cx - hw + 0.06F * r, cy - hh + 0.05F * r, 0.46F * r, th };
        return t;
    }
    // the top of its hexagon (big enough to aim at with a stick)
    const f32 h = 0.2F * r > 4.0F ? 0.2F * r : 4.0F, w = 0.8F * r;
    UiRect t = { cx - 0.5F * w, cy - 0.8F * r * panel_k(c), w, h };
    return t;
}

UiRect css_cpu_level_rect(const MenuState *m, const SessionContent *c, s32 q)
{
    if (!css_is_cpu(m, q)) return rect_none();
    UiRect t = css_cpu_toggle_rect(m, c, q);
    f32 cx, cy, r;
    if (t.w <= 0.0F || !panel_at(m, c, q, &cx, &cy, &r)) return rect_none();
    if (c->css.wings) {   // the wings: beside the tag, the same height (the box's top left row)
        t.x += t.w + 0.04F * r, t.w = 0.5F * r;
        return t;
    }
    t.y += t.h + 0.6F;
    t.w = 1.2F * r, t.x = cx - 0.6F * r;   // (wider than the tag: the hexagon is, that far down)
    return t;
}

// --- the Mii special-move loadouts (sm_mii.h) ---------------------------------------------------------------------------------------
// MenuState.mii[q][game * 3 + class]: the packed loadout the player last set on that Mii. Synced with the rest of the select screen: the
// presses that change it ride the pad streams, so every peer and a replay's CSS holds the same bytes.

s32 css_mii_class(const MenuState *m, const SessionContent *c, s32 q)
{
    if (m->hnh || q < 0 || q >= UI_MAX_PLAYERS || !m->active[q] || css_is_cpu(m, q)) return -1;   // (Half n Half: the Mii's default loadout)
    return session_mii_class(c, css_pick_entry(m, c, q));
}

static s32 mii_game(const SessionContent *c, s32 entry) { return c->roster[entry].game == MGAME_ULTIMATE ? SM_GAME_ULTIMATE : SM_GAME_SM4SH; }

static u8 *mii_mem(MenuState *m, const SessionContent *c, s32 q)
{
    s32 e = css_pick_entry(m, c, q), cls = session_mii_class(c, e);
    return cls < 0 ? NULL : &m->mii[q][(c->roster[e].game == MGAME_ULTIMATE ? 3 : 0) + cls];
}

u8 css_mii_loadout(const MenuState *m, const SessionContent *c, s32 q)
{
    s32 e = css_pick_entry(m, c, q), cls = session_mii_class(c, e);
    if (cls < 0 || q < 0 || q >= UI_MAX_PLAYERS) return 0;
    u8 v = m->mii[q][(c->roster[e].game == MGAME_ULTIMATE ? 3 : 0) + cls], out = 0;
    for (s32 sl = 0; sl < SM_MII_SLOTS; sl++) {   // (a slot's variant the game's module doesn't run plays as the first)
        s32 k = sm_loadout_variant(v, sl);
        if (k < SM_MII_VARIANTS && sm_mii_variant_ok(mii_game(c, e), cls, sl, k)) out = sm_loadout_with(out, sl, k);
    }
    return out;
}

UiRect css_mii_rect(const MenuState *m, const SessionContent *c, s32 q, s32 slot)
{
    f32 cx, cy, r;
    if (slot < 0 || slot >= SM_MII_SLOTS || css_mii_class(m, c, q) < 0 || !panel_at(m, c, q, &cx, &cy, &r)) return rect_none();
    // the right edge inside the player's box, centred on its height: the wings' box is a rectangle of half-width 0.9 r, the poster's 0.8 r, the
    // hexagon's right side stands at 0.68 r (the stack's corners stay inside its inscribed circle)
    const f32 right = cx + (c->css.wings ? 0.9F * r : c->css.rect ? 0.8F * r : 0.68F * r) - 0.05F * r;
    const f32 sz = 0.18F * r > 2.8F ? 0.18F * r : 2.8F, gap = 0.03F * r;
    const f32 top = cy - (4.0F * sz + 3.0F * gap) * 0.5F;
    UiRect t = { right - sz, top + (f32)slot * (sz + gap), sz, sz };
    return t;
}

s32 css_mii_hit(const MenuState *m, const SessionContent *c, s32 q, f32 x, f32 y)
{
    for (s32 sl = 0; sl < SM_MII_SLOTS; sl++) {
        UiRect t = css_mii_rect(m, c, q, sl);
        if (t.w > 0.0F && ui_hit(t, x, y)) return sl;
    }
    return -1;
}

// A on a slot's box: its next variant the game runs.
static void mii_cycle(MenuState *m, const SessionContent *c, s32 q, s32 slot)
{
    u8 *mem = mii_mem(m, c, q);
    s32 e = css_pick_entry(m, c, q), cls = session_mii_class(c, e);
    if (!mem || cls < 0) return;
    s32 k = sm_loadout_variant(*mem, slot);
    for (s32 i = 1; i <= SM_MII_VARIANTS; i++) {
        s32 n = (k + i) % SM_MII_VARIANTS;
        if (n == k || sm_mii_variant_ok(mii_game(c, e), cls, slot, n)) {
            *mem = sm_loadout_with(*mem, slot, n);
            return;
        }
    }
}

bool css_panel_hit(const MenuState *m, const SessionContent *c, s32 q, f32 x, f32 y)
{
    f32 cx, cy, r;
    if (!panel_at(m, c, q, &cx, &cy, &r)) return false;
    if (c->css.rect) return fabsf_(x - cx) <= 0.8F * r && fabsf_(y - cy) <= 0.8F * r * panel_k(c);   // (the poster's boxes are rectangles)
    const f32 dx = x - cx, dy = y - cy, k = 0.86F * r;   // (its inscribed circle)
    return dx * dx + dy * dy <= k * k;
}

s32 css_carrier(const MenuState *m, s32 q)
{
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++)
        if (m->active[p] && !css_is_cpu(m, p) && m->carry[p] == q) return p;
    return -1;
}

// The game a CPU (or anyone) locks cell `cell` in: a slices cell's own, else the player's.
static s32 cell_lock_game(const MenuState *m, const SessionContent *c, s32 q, s32 cell)
{
    s32 g = session_cell_game(c, cell);
    return g >= 0 ? g : m->game[q];
}


// p adds a CPU on port q: on p's fighter (and game) when it can lock it, else one drawn as the Random button draws;
// p carries its token (A on a fighter places it). Unlocked until then.
static void cpu_add(MenuState *m, const SessionContent *c, s32 p, s32 q, u32 seed)
{
    const u8 bit = (u8)(1u << q);
    if (m->hnh) return;
    m->active[q] = 1;
    m->cpu |= bit;
    m->ready[q] = 0;
    m->hover &= (u8)~bit;
    m->rnd_hover &= (u8)~bit;
    m->rnd_pick &= (u8)~bit;
    m->carry[q] = -1;
    if (m->cpu_level[q] < CSS_CPU_LEVEL_MIN || m->cpu_level[q] > CSS_CPU_LEVEL_MAX) m->cpu_level[q] = CSS_CPU_LEVEL_DEFAULT;
    m->game[q] = m->game[p];
    s32 cell = m->pick[p];
    if (cell >= 0 && cell < c->ncells && css_cell_slot(m, c, cell) >= 0 && lockable(c, cell, cell_lock_game(m, c, q, cell)) >= 0) {
        set_pick(m, c, q, cell);
        m->form[q] = m->form[p];
    } else if (random_pick(m, c, q, seed ^ 0x43505521u)) {
        m->ready[q] = 0;
        m->rnd_pick &= (u8)~bit;
    }
    m->costume[q] = CSS_COSTUME_DEFAULT;
    m->cursor_x[q] = m->cursor_x[p], m->cursor_y[q] = m->cursor_y[p];
    m->carry[p] = (s8)q;
}

// CPU q goes (A on its tag, or a human taking the port over): whoever carried its token has nothing in hand.
static void cpu_remove(MenuState *m, s32 q)
{
    const u8 bit = (u8)(1u << q);
    m->active[q] = m->ready[q] = 0;
    m->cpu &= (u8)~bit;
    m->hover &= (u8)~bit;
    m->rnd_hover &= (u8)~bit;
    m->rnd_pick &= (u8)~bit;
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++)
        if (m->carry[p] == q) m->carry[p] = -1;
}

// p puts the carried token down: the CPU locks on the fighter it shows (only lockable ones are shown while carried).
static void cpu_drop(MenuState *m, s32 p)
{
    s32 q = m->carry[p];
    m->carry[p] = -1;
    if (!css_is_cpu(m, q)) return;
    m->ready[q] = 1;
    m->hover &= (u8)~(1u << q);
}

void css_open(MenuState *m, const SessionContent *c)
{
    // Everyone starts on Mario (every game has him), in the content's first game.
    s32 start = session_cell_find(c, "mario");
    if (start < 0) start = 0;
    m->hover = m->rnd_hover = m->rnd_pick = 0;
    m->second = m->form_pin = 0;
    m->cpu = 0;
    for (s32 i = 0; i < UI_MAX_PLAYERS; i++) {
        m->carry[i] = -1;
        if (m->cpu_level[i] < CSS_CPU_LEVEL_MIN || m->cpu_level[i] > CSS_CPU_LEVEL_MAX) m->cpu_level[i] = CSS_CPU_LEVEL_DEFAULT;
    }
    for (s32 i = 0; i < UI_MAX_PLAYERS; i++) {
        m->active[i] = m->ready[i] = 0;
        m->form[i] = 0;
        m->pick1[i] = -1, m->costume1[i] = CSS_COSTUME_DEFAULT, m->game1[i] = 0, m->form1[i] = 0;
        m->costume[i] = CSS_COSTUME_DEFAULT;
        m->game[i] = (u8)c->default_game;
        set_pick(m, c, i, start);
    }
    for (s32 i = 0; i < UI_MAX_PLAYERS; i++) cursor_to_cell(m, c, i, m->pick[i]);
    m->stage = (s16)c->default_stage[c->default_game];
    m->tiebreak = SM_TIEBREAK_RANDOM;   // normal play; the trace harnesses are faithful
    m->stocks = FSESSION_STOCKS;
    memset(m->xg, 0, sizeof m->xg);     // every cross-game rule's default (crossgame.md §9)
    m->css_phase = CSS_SELECT;
    m->paused = 0;
    m->pause_owner = -1;
}

// ---- the fallback draw list ----

static void text_fit(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h_max, u32 col, const char *s)
{
    f32 h = h_max, tw = uidl_text_w(s, 1.0F);
    if (tw * h > w) h = w / tw;
    uidl_text(dl, x + (w - tw * h) * 0.5F, y, h, col, s);
}

static u32 game_art(s32 game, s32 kind)
{
    switch (game) {
    case MGAME_SSB64: return UI_IMG_PORTRAIT(kind);
    case MGAME_MELEE: return UI_IMG_MELEE_PORTRAIT(kind);
    case MGAME_BRAWL: return UI_IMG_BRAWL_PORTRAIT(kind);
    case MGAME_SM4SH: return UI_IMG_SM4SH_ICON(kind, 0);
    case MGAME_ULTIMATE: return UI_IMG_ULT_ICON(kind, 0);
    default: return 0;
    }
}

s32 css_cell_top_game(const MenuState *m, const SessionContent *c, s32 cell, s32 *player, u32 *flags)
{
    // the hovering (else locking) player's game, if the fighter is in it
    s32 who = -1;
    u32 fl = 0;
    for (s32 p = 0; p < UI_MAX_PLAYERS && who < 0; p++)
        if (m->active[p] && !m->ready[p] && (m->hover >> p & 1u) && m->pick[p] == cell) who = p, fl = UI_PORTRAITF_HOVER;
    for (s32 p = 0; p < UI_MAX_PLAYERS && who < 0; p++)
        if (m->active[p] && m->ready[p] && m->pick[p] == cell) who = p, fl = UI_PORTRAITF_LOCK;
    if (player) *player = who;
    if (flags) *flags = fl;
    if (session_cell_game(c, cell) >= 0) return session_cell_game(c, cell);   // slices: the cell's own game
    s32 mg = who >= 0 ? m->game[who] : css_match_game(m, c);
    s32 e = session_cell_entry(c, cell, mg);
    if (e >= 0 && c->roster[e].kind >= 0) return mg;
    // else the newest game that has the fighter
    static const s32 kPref[MGAME_COUNT] = { MGAME_ULTIMATE, MGAME_SM4SH, MGAME_BRAWL, MGAME_MELEE, MGAME_SSB64 };
    for (s32 k = 0; k < MGAME_COUNT; k++) {
        e = session_cell_entry(c, cell, kPref[k]);
        if (e >= 0 && c->roster[e].kind >= 0) return kPref[k];
    }
    return -1;
}

// The poster layout's text is in the app's own faces (the text hook; the stroke font where there is none): presentation only, laid
// out from an estimate of a face's width (a capital is about FACE_W of its cap height wide), so no renderer is asked.
#define FACE_W 1.0F          // (an upper bound for Rajdhani Bold, the names' face, and close to Orbitron's; Michroma, the title face, is wider: face_w)
static f32 face_w(u32 face) { return face == UI_FACE_TITLE ? 1.6F : FACE_W; }
static void ptext(UiDrawList *dl, u32 face, f32 x, f32 y, f32 h, u32 col, const char *s) { uidl_text_face(dl, face, x, y, h, col, s); }
// Fitted to w (shrunk, never grown past h_max), centred.
static void ptext_fit(UiDrawList *dl, u32 face, f32 x, f32 y, f32 w, f32 h_max, u32 col, const char *s)
{
    f32 h = h_max;
    const f32 tw = face_w(face) * (f32)strlen(s);
    if (tw * h > w) h = w / tw;
    ptext(dl, face, x + (w - tw * h) * 0.5F, y, h, col, s);
}

// The poster's overflow layers (presentation: the app's painted masks): the layer of a cell whose render's masked part draws over the
// neighbours, or -1 (artfaces.h). A larger layer is on top.
static CssOverflowFn s_overflow;
void css_set_overflow_hook(CssOverflowFn fn) { s_overflow = fn; }

// A poster-layout cell (csslattice.h): its game's full render over a gradient of the render's average colour (the renderer
// makes the gradient: UI_IMGF_GRADIENT; the plain fill shows until the art is here), the name turned up the side at half strength,
// a border in the colour of the player over it (hovering or locked in).
static void emit_poster_cell(const MenuState *m, const SessionContent *c, UiDrawList *dl, s32 i, UiRect r, bool ok)
{
    s32 who;
    u32 pf;
    s32 top = css_cell_top_game(m, c, i, &who, &pf);
    const u32 fill = ui_rgba(26, 26, 36, 255);
    uidl_rect(dl, r.x, r.y, r.w, r.h, fill);
    if (top >= 0) {
        const SessionFighter *f = &c->roster[session_cell_entry(c, i, top)];
        u32 tint = f->ok ? ui_rgba(255, 255, 255, 255) : ui_rgba(90, 90, 90, 255);
        if (top == MGAME_ULTIMATE)
            uidl_image_backdrop_f(dl, r.x, r.y, r.w, r.h, UI_IMG_ULT_RENDER(f->kind, 0), tint, fill, UI_IMGF_COVER | UI_IMGF_GRADIENT | UI_IMGF_FACE);
        else if (game_art(top, f->kind))
            uidl_image_backdrop_f(dl, r.x, r.y, r.w, r.h, game_art(top, f->kind), tint, fill, UI_IMGF_COVER);
    }
    // the name up the tile's left edge, reading upward, half transparent over the art
    const f32 th = r.w * 0.2F, room = r.h - 3.0F, tw = FACE_W * (f32)strlen(c->cells[i].label);
    const f32 h = tw * th > room ? room / tw : th;
    uidl_text_face_rot(dl, UI_FACE_NAME, r.x + 0.9F, r.y + r.h - 1.5F, h, ok ? ui_rgba(255, 255, 255, 140) : ui_rgba(200, 200, 210, 80), c->cells[i].label, -90.0F);
    if (who >= 0) uidl_border(dl, r.x, r.y, r.w, r.h, ui_player_color(who));
}

// The Mii loadout's four boxes (css_mii_rect): each its slot's variant digit; a cursor over one lists the slot's moves (the plain view; the app's
// own is app/css/cssview.c draw_mii_boxes).
static void emit_mii(const MenuState *m, const SessionContent *c, UiDrawList *dl, s32 p)
{
    const s32 cls = css_mii_class(m, c, p);
    if (cls < 0) return;
    const u8 lo = css_mii_loadout(m, c, p);
    const u32 pc = ui_player_color(p);
    for (s32 sl = 0; sl < SM_MII_SLOTS; sl++) {
        UiRect t = css_mii_rect(m, c, p, sl);
        char d[2] = { (char)('1' + sm_loadout_variant(lo, sl)), 0 };
        uidl_rect(dl, t.x, t.y, t.w, t.h, ui_rgba(30, 30, 46, 255));
        uidl_border(dl, t.x, t.y, t.w, t.h, pc);
        text_fit(dl, t.x + 0.3F, t.y + 0.3F, t.w - 0.6F, t.h - 0.6F, ui_rgba(235, 235, 245, 255), d);
        if (ui_hit(t, m->cursor_x[p], m->cursor_y[p])) {
            const s32 e = css_pick_entry(m, c, p), game = c->roster[e].game == MGAME_ULTIMATE ? SM_GAME_ULTIMATE : SM_GAME_SM4SH;
            const f32 lh = t.h * 0.7F, w = 34.0F;
            for (s32 v = 0; v < SM_MII_VARIANTS; v++) {
                char ln[64];
                snprintf(ln, sizeof ln, "%d %s", v + 1, sm_mii_move_name(cls, sl, v));
                const bool on = sm_loadout_variant(lo, sl) == v;
                uidl_rect(dl, t.x - w - 0.5F, t.y + (f32)v * lh, w, lh, ui_rgba(16, 16, 26, 240));
                text_fit(dl, t.x - w - 0.2F, t.y + (f32)v * lh + 0.1F, w - 0.4F, lh - 0.2F,
                         on ? pc : sm_mii_variant_ok(game, cls, sl, v) ? ui_rgba(225, 225, 238, 255) : ui_rgba(90, 90, 100, 255), ln);
            }
        }
    }
}

// A poster-layout player box (the hole's): the fighter's official portrait in the chosen costume (X and Y flip through them) over the
// same average-colour gradient, the port, name, costume and ready state in the faces.
static void emit_poster_panel(const MenuState *m, const SessionContent *c, UiDrawList *dl, s32 p, f32 cx, f32 cy, f32 r)
{
    const u32 text = ui_rgba(235, 235, 245, 255), dim = ui_rgba(150, 150, 170, 255), pc = ui_player_color(p);
    const f32 hh = 0.8F * r * panel_k(c);
    UiRect b = { cx - 0.8F * r, cy - hh, 1.6F * r, 2.0F * hh };
    char buf[48];
    snprintf(buf, sizeof buf, "P%d", (int)p + 1);
    uidl_rect(dl, b.x, b.y, b.w, b.h, ui_rgba(16, 16, 26, 240));
    UiRect tg = css_cpu_toggle_rect(m, c, p);
    if (!m->active[p]) {
        ptext(dl, UI_FACE_TITLE, b.x + 0.5F * (b.w - 1.6F * 3.2F * (f32)strlen(buf)), cy - 1.6F, 3.2F, dim, buf);
        if (tg.w > 0.0F) {   // A here: a CPU on this port
            uidl_rect(dl, tg.x, tg.y, tg.w, tg.h, ui_rgba(30, 30, 46, 255));
            ptext_fit(dl, UI_FACE_BODY, tg.x + 0.5F, tg.y + 0.4F, tg.w - 1.0F, tg.h - 0.8F, dim, "+ CPU");
        }
        uidl_border(dl, b.x, b.y, b.w, b.h, ui_rgba(60, 60, 80, 255));
        return;
    }
    const bool cpu = css_is_cpu(m, p);
    const s32 g = m->game[p], e = css_pick_entry(m, c, p);
    const SessionFighter *f = e >= 0 ? &c->roster[e] : NULL;
    if (f && g == MGAME_ULTIMATE) {
        const s32 cs = css_costume_index(m, p);
        uidl_image_backdrop_f(dl, b.x, b.y, b.w, b.h, UI_IMG_ULT_RENDER(f->kind, cs < 0 ? 0 : cs > 7 ? 7 : cs), f->ok ? ui_rgba(255, 255, 255, 255) : ui_rgba(90, 90, 90, 255),
                              ui_rgba(26, 26, 36, 255), UI_IMGF_COVER | UI_IMGF_GRADIENT | UI_IMGF_FACE);
    }
    const f32 sh = b.h * 0.12F;   // the name's band along the bottom
    uidl_rect(dl, b.x, b.y + b.h - sh, b.w, sh, ui_rgba(0, 0, 0, 150));
    const char *name = f ? session_costume_label(c, e, css_costume_index(m, p)) : m->pick[p] >= 0 && m->pick[p] < c->ncells ? c->cells[m->pick[p]].label : "?";
    ptext_fit(dl, UI_FACE_NAME, b.x + 1.0F, b.y + b.h - sh + 0.3F * sh, b.w - 2.0F, 0.5F * sh, f && f->ok ? text : dim, name);
    if (css_costume_themed(m, p)) snprintf(buf, sizeof buf, "THEME");
    else snprintf(buf, sizeof buf, "COLOR %d", (int)css_costume_index(m, p) + 1);
    ptext(dl, UI_FACE_BODY, b.x + 1.5F, b.y + b.h - sh - 4.2F, 2.4F, ui_rgba(255, 255, 255, 190), buf);
    uidl_rect(dl, b.x, b.y, b.w, 6.0F, ui_rgba(0, 0, 0, 150));
    snprintf(buf, sizeof buf, "P%d", (int)p + 1);
    ptext(dl, UI_FACE_TITLE, b.x + 1.5F, b.y + 1.4F, 3.2F, pc, buf);
    if (cpu) {   // its tag (A: off) and its level (A on the left / right half)
        UiRect lv = css_cpu_level_rect(m, c, p);
        uidl_rect(dl, tg.x, tg.y, tg.w, tg.h, ui_rgba(60, 60, 92, 235));
        uidl_border(dl, tg.x, tg.y, tg.w, tg.h, pc);
        ptext_fit(dl, UI_FACE_BODY, tg.x + 0.5F, tg.y + 0.4F, tg.w - 1.0F, tg.h - 0.8F, text, "CPU");
        char lb[16];
        snprintf(lb, sizeof lb, "<  LV %d  >", (int)m->cpu_level[p]);
        uidl_rect(dl, lv.x, lv.y, lv.w, lv.h, ui_rgba(30, 30, 46, 235));
        uidl_border(dl, lv.x, lv.y, lv.w, lv.h, ui_rgba(90, 90, 120, 255));
        ptext_fit(dl, UI_FACE_BODY, lv.x + 0.5F, lv.y + 0.4F, lv.w - 1.0F, lv.h - 0.8F, text, lb);
    }
    emit_mii(m, c, dl, p);
    if (m->ready[p]) {
        uidl_rect(dl, b.x, cy - 0.06F * b.h, b.w, 0.12F * b.h, ui_rgba(0, 0, 0, 170));
        ptext_fit(dl, UI_FACE_TITLE, b.x + 1.0F, cy - 0.035F * b.h, b.w - 2.0F, 0.07F * b.h, pc, "READY");
    }
    uidl_border(dl, b.x, b.y, b.w, b.h, pc);
}

static void emit(const MenuState *m, const SessionContent *c, UiDrawList *dl)
{
    const CssLattice *L = &c->css;
    if (L->profile && L->ok) {   // the profile layout: its own draw (cssprofile.c)
        css_profile_emit(m, c, dl);
        return;
    }
    const u32 text = ui_rgba(225, 225, 238, 255), dim = ui_rgba(130, 130, 150, 255), cellc = ui_rgba(30, 30, 46, 255),
              frame = ui_rgba(90, 90, 120, 255);
    uidl_rect(dl, -200.0F, -100.0F, UI_SPACE_W + 400.0F, UI_SPACE_H + 200.0F, ui_rgba(14, 14, 24, 255));
    if (!L->ok) return;
    CssLens l[UI_MAX_PLAYERS];
    s32 nl = css_lenses(m, c, l);
    u32 mask = css_joined_mask(m);
    struct { s32 z, cell; UiRect r; } ov[256];
    s32 nov = 0;
    for (s32 k2 = 0; L->poster && k2 < L->nres; k2++) {   // the poster's reserved slots: an empty tile with the name up its side
        const CssLatSlot *sl = &L->slot[L->res[k2].slot];
        const u32 rc = ui_rgba(22, 22, 32, 255);
        uidl_rect(dl, sl->x - L->pw * 0.5F, sl->y - L->ph * 0.5F, L->pw, L->ph, rc);
        if (L->res[k2].kind >= 0)   // (the fighter's art, dimmed: shown, not selectable)
            uidl_image_backdrop_f(dl, sl->x - L->pw * 0.5F, sl->y - L->ph * 0.5F, L->pw, L->ph, UI_IMG_ULT_RENDER(L->res[k2].kind, 0), ui_rgba(90, 90, 90, 255), rc,
                                  UI_IMGF_COVER | UI_IMGF_GRADIENT | UI_IMGF_FACE);
        uidl_border(dl, sl->x - L->pw * 0.5F, sl->y - L->ph * 0.5F, L->pw, L->ph, ui_rgba(44, 44, 62, 255));
        const f32 th = L->pw * 0.2F, room = L->ph - 3.0F, tw = (f32)strlen(L->res[k2].label);
        const f32 hh = tw * th > room ? room / tw : th;
        uidl_text_face_rot(dl, UI_FACE_BODY, sl->x - L->pw * 0.5F + 0.9F, sl->y + L->ph * 0.5F - 1.5F, hh, ui_rgba(120, 120, 140, 110), L->res[k2].label, -90.0F);
    }
    for (s32 i = 0; i < c->ncells; i++) {
        s32 q = L->cell_slot[mask][i];
        if (q < 0) continue;
        f32 x, y, k;
        css_lens_tile(l, nl, L->slot[q].x, L->slot[q].y, 0.5F * L->R, &x, &y, &k);
        f32 w = 1.5F * L->R * k * L->sx, h = 1.5F * L->R * k * L->sy;
        if (L->poster) w = L->pw, h = L->ph;
        UiRect r = { x - w * 0.5F, y - h * 0.5F, w, h };
        if (L->train) {   // (the app draws the figures, cssview.c; this is the plain fallback: each figure's box, back rows first)
            f32 bx[4];
            css_train_box(L, q, bx);
            r = (UiRect){ bx[0], bx[1], bx[2] - bx[0], bx[3] - bx[1] };
        }
        bool any_ok = false;
        for (s32 g = 0; g < MGAME_COUNT; g++) any_ok |= lockable(c, i, g) >= 0;
        if (L->poster) {
            emit_poster_cell(m, c, dl, i, r, any_ok);
            if (s_overflow && nov < 256) {
                const s32 z = s_overflow(c, i, q);
                if (z >= 0) ov[nov].z = z, ov[nov].cell = i, ov[nov].r = r, nov++;
            }
            continue;
        }
        uidl_rect(dl, r.x, r.y, r.w, r.h, cellc);
        text_fit(dl, r.x + 1.0F, r.y + r.h - 4.0F, r.w - 2.0F, 3.0F, any_ok ? text : dim, c->cells[i].label);
        s32 who;
        u32 pf;
        s32 top = css_cell_top_game(m, c, i, &who, &pf);
        if (top >= 0) {
            const SessionFighter *f = &c->roster[session_cell_entry(c, i, top)];
            // the grid shows the default costume whoever hovers it (the theme's when the room has one), never a
            // player's choice: that is the player's hexagon's
            if (m->theme_costume) pf |= UI_PORTRAITF_THEME;
            if (top == MGAME_BRAWL || top == MGAME_SM4SH || top == MGAME_ULTIMATE)
                uidl_portrait(dl, r.x, r.y, r.w, r.h, top, f->kind, 0, pf | (f->ok ? 0u : UI_PORTRAITF_DIM),
                              who >= 0 ? who : 0, who >= 0 ? ui_player_color(who) : 0, cellc, i);
            else if (game_art(top, f->kind))
                uidl_image_backdrop(dl, r.x, r.y, r.w, r.h, game_art(top, f->kind), f->ok ? ui_rgba(255, 255, 255, 255) : ui_rgba(90, 90, 90, 255), cellc);
        }
        uidl_border(dl, r.x, r.y, r.w, r.h, who >= 0 ? ui_player_color(who) : frame);
    }
    // the poster's masked parts, over every cell, in layer order (the larger on top)
    for (s32 a = 1; a < nov; a++)
        for (s32 b = a; b > 0 && ov[b].z < ov[b - 1].z; b--) {
            const s32 tz = ov[b].z, tc = ov[b].cell;
            const UiRect tr = ov[b].r;
            ov[b].z = ov[b - 1].z, ov[b].cell = ov[b - 1].cell, ov[b].r = ov[b - 1].r;
            ov[b - 1].z = tz, ov[b - 1].cell = tc, ov[b - 1].r = tr;
        }
    for (s32 k = 0; k < nov; k++) {
        s32 who;
        u32 pf;
        const s32 top = css_cell_top_game(m, c, ov[k].cell, &who, &pf);
        if (top != MGAME_ULTIMATE) continue;
        const SessionFighter *f = &c->roster[session_cell_entry(c, ov[k].cell, top)];
        uidl_image_backdrop_f(dl, ov[k].r.x, ov[k].r.y, ov[k].r.w, ov[k].r.h, UI_IMG_ULT_RENDER(f->kind, 0) | UI_IMG_OVERFLOW,
                              f->ok ? ui_rgba(255, 255, 255, 255) : ui_rgba(90, 90, 90, 255), 0, UI_IMGF_OVERFLOW);
    }
    // the players: a box on each joined player's flower
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        f32 cx, cy, r;
        if (!panel_at(m, c, p, &cx, &cy, &r)) continue;
        if (L->poster) {
            emit_poster_panel(m, c, dl, p, cx, cy, r);
            continue;
        }
        u32 pc = ui_player_color(p);
        char buf[48];
        snprintf(buf, sizeof buf, "P%d", (int)p + 1);
        UiRect tg = css_cpu_toggle_rect(m, c, p);
        if (!m->active[p]) {
            uidl_text(dl, 1.0F, cy - 2.0F, 3.0F, dim, buf);
            if (tg.w > 0.0F) {   // A here: a CPU on this port
                uidl_rect(dl, tg.x, tg.y, tg.w, tg.h, cellc);
                uidl_border(dl, tg.x, tg.y, tg.w, tg.h, frame);
                text_fit(dl, tg.x + 0.5F, tg.y + 0.5F, tg.w - 1.0F, tg.h - 1.0F, dim, "+ CPU");
            }
            continue;
        }
        const bool cpu = css_is_cpu(m, p);
        UiRect b = { cx - 0.8F * r, cy - 0.8F * r, 1.6F * r, 1.6F * r };
        uidl_rect(dl, b.x, b.y, b.w, b.h, ui_rgba(16, 16, 26, 240));
        uidl_border(dl, b.x, b.y, b.w, b.h, pc);
        uidl_text(dl, b.x + 1.5F, b.y + 1.5F, 4.0F, pc, buf);
        if (cpu) {   // its tag (A: off) and its level (A on the left / right half)
            UiRect lv = css_cpu_level_rect(m, c, p);
            uidl_rect(dl, tg.x, tg.y, tg.w, tg.h, ui_rgba(60, 60, 92, 235));
            uidl_border(dl, tg.x, tg.y, tg.w, tg.h, pc);
            text_fit(dl, tg.x + 0.5F, tg.y + 0.5F, tg.w - 1.0F, tg.h - 1.0F, text, "CPU");
            char lb[16];
            snprintf(lb, sizeof lb, "<  LV %d  >", (int)m->cpu_level[p]);
            uidl_rect(dl, lv.x, lv.y, lv.w, lv.h, cellc);
            uidl_border(dl, lv.x, lv.y, lv.w, lv.h, frame);
            text_fit(dl, lv.x + 0.5F, lv.y + 0.5F, lv.w - 1.0F, lv.h - 1.0F, text, lb);
        }
        s32 g = m->game[p], e = css_pick_entry(m, c, p);
        const SessionFighter *f = e >= 0 ? &c->roster[e] : NULL;
        const char *name = f ? session_costume_label(c, e, css_costume_index(m, p)) : m->pick[p] >= 0 && m->pick[p] < c->ncells ? c->cells[m->pick[p]].label : "?";
        text_fit(dl, b.x + 1.0F, cy + 0.25F * r, b.w - 2.0F, 4.0F, f && f->ok ? text : dim, name);
        if (css_costume_themed(m, p)) snprintf(buf, sizeof buf, "THEME");
        else snprintf(buf, sizeof buf, "COLOR %d", (int)css_costume_index(m, p) + 1);
        uidl_text(dl, b.x + b.w - 1.5F - uidl_text_w(buf, 2.5F), b.y + 2.0F, 2.5F, dim, buf);
        for (s32 gg = 0; gg < MGAME_COUNT; gg++) {
            UiRect t = tab_rect(m, c, p, gg);
            if (t.w <= 0.0F) continue;
            bool on = gg == g;
            uidl_rect(dl, t.x, t.y, t.w, t.h, on ? ui_rgba(60, 60, 92, 235) : ui_rgba(12, 12, 20, 200));
            uidl_border(dl, t.x, t.y, t.w, t.h, on ? pc : frame);
            text_fit(dl, t.x + 0.5F, t.y + 0.5F, t.w - 1.0F, t.h - 1.0F, on ? text : dim, session_game_label(gg));
        }
        emit_mii(m, c, dl, p);
        if (m->ready[p]) text_fit(dl, b.x + 1.0F, cy - 3.0F, b.w - 2.0F, 5.0F, pc, "READY");
    }
    // the Random button: its hexagon's box, lit while a cursor is over it
    if (L->rnd_ok) {
        f32 x0 = 1e30F, y0 = 1e30F, x1 = -1e30F, y1 = -1e30F;
        for (s32 k = 0; k < 6; k++) {
            x0 = L->rnd[2 * k] < x0 ? L->rnd[2 * k] : x0, x1 = L->rnd[2 * k] > x1 ? L->rnd[2 * k] : x1;
            y0 = L->rnd[2 * k + 1] < y0 ? L->rnd[2 * k + 1] : y0, y1 = L->rnd[2 * k + 1] > y1 ? L->rnd[2 * k + 1] : y1;
        }
        s32 who = -1;
        for (s32 p = 0; p < UI_MAX_PLAYERS && who < 0; p++)
            if (m->active[p] && (m->rnd_hover >> p & 1u)) who = p;
        uidl_rect(dl, x0, y0, x1 - x0, y1 - y0, who >= 0 ? ui_rgba(60, 60, 92, 235) : cellc);
        uidl_border(dl, x0, y0, x1 - x0, y1 - y0, who >= 0 ? ui_player_color(who) : frame);
        uidl_text(dl, x0 + 2.0F, y0 + 1.5F, 0.45F * (y1 - y0), text, "?");
        text_fit(dl, x0 + 1.0F, y1 - 5.0F, 0.5F * (x1 - x0), 3.5F, text, "RANDOM");
    }
    // the stock count (and the cross-game rules when shown)
    {
        UiRect rr = rules_rect(c);
        uidl_rect(dl, rr.x, rr.y, rr.w, rr.h, cellc);
        uidl_border(dl, rr.x, rr.y, rr.w, rr.h, frame);
        if (rr.w > 2.0F * rr.h) text_fit(dl, rr.x + 1.0F, rr.y + 0.5F * rr.h - 1.2F, rr.w - 2.0F, 2.4F, text, css_rule_label(m, -1));
        else {   // (the wings' tall box: STOCKS over the count between its arrows)
            char buf[12];
            snprintf(buf, sizeof buf, "<%u>", (unsigned)(m->stocks < CSS_STOCKS_MIN ? CSS_STOCKS_MIN : m->stocks > CSS_STOCKS_MAX ? CSS_STOCKS_MAX : m->stocks));
            text_fit(dl, rr.x + 0.5F, rr.y + 1.0F, rr.w - 1.0F, 2.0F, dim, "STOCKS");
            text_fit(dl, rr.x + 0.5F, rr.y + 0.4F * rr.h, rr.w - 1.0F, 0.3F * rr.h, text, buf);
        }
        for (s32 i = 0; i < CSS_XG_RULES; i++) {
            UiRect xr = xg_rect(c, i);
            if (xr.w <= 0.0F) continue;
            uidl_rect(dl, xr.x, xr.y, xr.w, xr.h, cellc);
            uidl_border(dl, xr.x, xr.y, xr.w, xr.h, frame);
            text_fit(dl, xr.x + 1.0F, xr.y + 1.0F, xr.w - 2.0F, 2.4F, mix_running(m, c) ? text : dim, css_rule_label(m, i));
        }
    }
    if (css_mixed(m, c)) {
        const char *t = "THIS MIX ISN'T SUPPORTED";
        uidl_rect(dl, 0.0F, 80.0F, UI_SPACE_W, 12.0F, ui_rgba(120, 80, 20, 235));
        text_fit(dl, 4.0F, 83.0F, UI_SPACE_W - 8.0F, 5.0F, text, t);
    } else if (m->css_phase == CSS_READY || m->css_phase == CSS_START) {
        const char *t = "READY TO FIGHT  PRESS START";
        uidl_rect(dl, 0.0F, 80.0F, UI_SPACE_W, 12.0F, ui_rgba(150, 30, 30, 235));
        uidl_text(dl, (UI_SPACE_W - uidl_text_w(t, 7.0F)) * 0.5F, 82.5F, 7.0F, text, t);
    }
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        if (!m->active[p] || css_is_cpu(m, p)) continue;   // (a CPU has no cursor)
        f32 x = m->cursor_x[p], y = m->cursor_y[p];
        u32 pc = ui_player_color(p);
        uidl_line(dl, x, y, x + 3.0F, y + 8.0F, pc);
        uidl_line(dl, x, y, x + 8.0F, y + 3.0F, pc);
        uidl_line(dl, x + 3.0F, y + 8.0F, x + 8.0F, y + 3.0F, pc);
        char tag[4] = { 'P', (char)('1' + p), 0, 0 };
        uidl_text(dl, x + 7.0F, y + 7.0F, 4.0F, pc, tag);
        if (m->carry[p] >= 0 && css_is_cpu(m, m->carry[p])) {   // the CPU's token in hand
            char ct[8] = { 'C', 'P', (char)('1' + m->carry[p]), 0 };
            uidl_text(dl, x + 7.0F, y + 11.5F, 4.0F, ui_player_color(m->carry[p]), ct);
        }
    }
}

// Player p changes game: a lock that doesn't run in the new game comes undone.
static void set_game(MenuState *m, const SessionContent *c, s32 p, s32 g)
{
    if (g < 0 || g >= MGAME_COUNT || !(c->games & (1u << g))) return;
    if (g != m->game[p]) m->costume[p] = CSS_COSTUME_DEFAULT;   // another game's fighter
    m->game[p] = (u8)g;
    if (m->ready[p] && lockable(c, m->pick[p], g) < 0) m->ready[p] = 0;
}

// The profile layout's step (cssprofile.h): per joined human, the D-pad and stick as list steps (the dominant axis: up / down walks the list that has
// the focus, left / right moves the focus to the GAMES / FIGHTERS list), A locks the selected fighter, B unlocks, X / Y the costume. The picks go
// through set_pick, the lock through the rules A on a hovered cell has, so the stage select and the match see the same MenuState as ever. MenuState's
// cursor fields hold the two axes' hold counters (the cursor itself is unused here).
static void profile_step(MenuState *m, const SessionContent *c, const PadFrame *in, const u16 *pr, u32 mask0, u8 took)
{
    s32 games[MGAME_COUNT];
    const s32 ng = css_profile_games(c, games);
    static s16 cells[SESSION_MAX_CELLS];
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        if (!m->active[p] || css_is_cpu(m, p)) continue;
        const u8 bit = (u8)(1u << p);
        if (!(mask0 >> p & 1u) || (took >> p & 1u)) {   // just joined: on its pick, in the fighters list, the stick at rest
            m->cursor_x[p] = m->cursor_y[p] = 0.0F;
            m->prof_focus &= (u8)~bit;
        }
        f32 dx = ui_axis(in[p].sx), dy = ui_axis(in[p].sy);
        if (in[p].buttons & PAD_DLEFT) dx = -1.0F;
        if (in[p].buttons & PAD_DRIGHT) dx = 1.0F;
        if (in[p].buttons & PAD_DUP) dy = 1.0F;
        if (in[p].buttons & PAD_DDOWN) dy = -1.0F;
        if ((dx < 0.0F ? -dx : dx) > (dy < 0.0F ? -dy : dy)) dy = 0.0F;
        else dx = 0.0F;
        const s32 sv = css_profile_nav(&m->cursor_y[p], dy), sh = css_profile_nav(&m->cursor_x[p], dx);
        if (m->ready[p]) {
            if (pr[p] & PAD_B) {   // unlock: back on the lists
                m->ready[p] = 0;
                m->rnd_pick &= (u8)~bit;
            }
        } else {
            if (sh < 0) m->prof_focus |= bit;
            else if (sh > 0) m->prof_focus &= (u8)~bit;
            if (sv != 0) {   // up (+) is the entry before
                const s32 dir = sv > 0 ? -1 : 1, g = m->game[p];
                if (m->prof_focus >> p & 1u) {   // the games list: the same fighter (by name) in the next game, else its first
                    s32 gi = 0;
                    for (s32 i = 0; i < ng; i++)
                        if (games[i] == g) gi = i;
                    const s32 ng2 = ng > 0 ? games[css_profile_wrap(ng, gi, dir)] : -1;
                    if (ng2 >= 0 && ng2 != g) {
                        const s32 nf = css_profile_fighters(c, ng2, cells, SESSION_MAX_CELLS);
                        s32 pick = nf > 0 ? cells[0] : -1;
                        for (s32 i = 0; i < nf && m->pick[p] >= 0 && m->pick[p] < c->ncells; i++)
                            if (!strcmp(c->cells[cells[i]].label, c->cells[m->pick[p]].label)) pick = cells[i];
                        if (pick >= 0) set_pick(m, c, p, pick);
                    }
                } else {
                    const s32 nf = css_profile_fighters(c, g, cells, SESSION_MAX_CELLS);
                    const s32 at = css_profile_index(cells, nf, m->pick[p]);
                    if (nf > 0) set_pick(m, c, p, cells[css_profile_wrap(nf, at < 0 ? 0 : at, dir)]);
                }
            }
            if ((pr[p] & PAD_A) && m->pick[p] >= 0 && m->pick[p] < c->ncells && lockable(c, m->pick[p], m->game[p]) >= 0) {
                m->ready[p] = 1;
                m->rnd_pick &= (u8)~bit;
            }
        }
        if (m->ready[p]) m->hover &= (u8)~bit;
        else m->hover |= bit;
        if (pr[p] & PAD_X) {   // the default, then costumes 0..nc-1, back to the default (as X on the other layouts)
            const s32 nc = costume_count(m, c, p);
            s32 k = m->costume[p] < 0 ? 0 : m->costume[p] + 1;
            if (k == 0 && m->costume[p] < 0 && !m->theme_costume) k = 1;
            m->costume[p] = (s8)(k < nc ? k : CSS_COSTUME_DEFAULT);
        }
        if (pr[p] & PAD_Y) {   // the other way round
            const s32 nc = costume_count(m, c, p), lo = m->theme_costume ? 0 : 1;
            const s32 k = m->costume[p] < 0 ? nc - 1 : m->costume[p] - 1;
            m->costume[p] = (s8)(k >= lo && k < nc ? k : CSS_COSTUME_DEFAULT);
        }
    }
}

void css_step(MenuState *m, const SessionContent *c, const PadFrame *in, UiDrawList *dl, u32 seed)
{
    u16 pr[UI_MAX_PLAYERS];
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) pr[p] = ui_pressed(m, in, p);

    // Half n Half: a player locked in as outside the mode has one fighter (not a pair), and no CPUs (nobody picks their two); outside the
    // mode nobody keeps a first fighter's stash (the pick above is the one that stays).
    for (s32 q = 0; q < UI_MAX_PLAYERS; q++) {
        const u8 bit = (u8)(1u << q);
        if (m->hnh) {
            if (css_is_cpu(m, q)) cpu_remove(m, q);
            else if (m->active[q] && m->ready[q] && !(m->second & bit)) m->ready[q] = 0;
        } else if (m->second & bit) {
            m->second &= (u8)~bit;
            m->ready[q] = 0;
        }
    }
    // CPU ports: their streams' presses don't steer them; A or START there takes the port over (the CPU goes, and the
    // human joins below). A token whose CPU or carrier is gone is put down; a CPU nobody carries is locked in.
    u32 mask0 = css_joined_mask(m);
    u8 took = 0;
    for (s32 q = 0; q < UI_MAX_PLAYERS; q++) {
        if (m->carry[q] >= 0 && (!m->active[q] || css_is_cpu(m, q) || !css_is_cpu(m, m->carry[q]))) m->carry[q] = -1;
        if (!css_is_cpu(m, q)) continue;
        if (pr[q] & (PAD_A | PAD_START)) {
            cpu_remove(m, q);
            took |= (u8)(1u << q);
        } else {
            pr[q] = 0;
        }
    }
    for (s32 q = 0; q < UI_MAX_PLAYERS; q++) {
        if (!css_is_cpu(m, q) || m->ready[q] || css_carrier(m, q) >= 0) continue;
        m->hover &= (u8)~(1u << q);
        // on a fighter it can lock (a content change may have taken it away: one drawn instead, else it goes)
        if (m->pick[q] >= 0 && m->pick[q] < c->ncells && lockable(c, m->pick[q], cell_lock_game(m, c, q, m->pick[q])) >= 0) m->ready[q] = 1;
        else if (random_pick(m, c, q, seed ^ 0x43505521u)) m->rnd_pick &= (u8)~(1u << q);
        else cpu_remove(m, q);
    }

    // Arrivals consume the press that announced them and take the match's game; B takes an
    // unlocked player back out. A join or a leave places the roster again (the flowers): every
    // hovering cursor rides its fighter to its new place.
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        if (!m->active[p]) {
            if (pr[p] & (PAD_A | PAD_START)) {
                bool others = false;
                for (s32 q = 0; q < UI_MAX_PLAYERS; q++) others |= m->active[q] != 0;
                if (others && !session_css_slices(c)) m->game[p] = (u8)css_match_game(m, c);   // (slices: the pick's)
                m->active[p] = 1;
                m->ready[p] = 0;
                m->second &= (u8) ~(1u << p), m->form_pin &= (u8) ~(1u << p);
                m->costume[p] = CSS_COSTUME_DEFAULT;
                m->rnd_pick &= (u8) ~(1u << p);
                m->carry[p] = -1;
                pr[p] = 0;
            }
        } else if (!css_is_cpu(m, p) && !m->ready[p] && m->carry[p] < 0 && (pr[p] & PAD_B) && !css_hnh_second(m, p)) {
            m->active[p] = 0;
            m->second &= (u8) ~(1u << p), m->form_pin &= (u8) ~(1u << p);
            m->hover &= (u8) ~(1u << p);
            m->rnd_hover &= (u8) ~(1u << p);
            m->rnd_pick &= (u8) ~(1u << p);
            pr[p] = 0;
        }
    }
    u32 mask1 = css_joined_mask(m);
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        if (!m->active[p] || css_is_cpu(m, p)) continue;
        if (!(mask0 >> p & 1u) || (took >> p & 1u)) {   // just joined: the cursor in the screen's middle (2026-12-20; until then on its pick)
            m->cursor_x[p] = UI_SPACE_W * 0.5F, m->cursor_y[p] = UI_SPACE_H * 0.5F;
            m->hover &= (u8)~(1u << p);
        } else if (mask0 != mask1 && (m->hover >> p & 1u) && !m->ready[p]) {
            f32 x0, y0, x1, y1;
            if (cell_home_mask(c, mask0, m->pick[p], &x0, &y0) && cell_home_mask(c, mask1, m->pick[p], &x1, &y1))
                m->cursor_x[p] += x1 - x0, m->cursor_y[p] += y1 - y0;
        }
    }
    if (c->css.profile && c->css.ok) {   // the profile layout: the pad walks each player's own lists (cssprofile.h); no cursor, no lens
        profile_step(m, c, in, pr, mask0, took);
    } else {
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++)
        if (m->active[p] && !css_is_cpu(m, p)) ui_move_cursor(m, in, p);
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++)   // a carried token rides its carrier's cursor (the CPU's lens leans to it)
        if (m->active[p] && m->carry[p] >= 0) m->cursor_x[m->carry[p]] = m->cursor_x[p], m->cursor_y[m->carry[p]] = m->cursor_y[p];
    // The lenses as they stand (last tick's picks, this tick's cursors), then each player's actions.
    CssLens lens[UI_MAX_PLAYERS];
    s32 nl = css_lenses(m, c, lens);
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        if (!m->active[p] || css_is_cpu(m, p)) continue;
        f32 x = m->cursor_x[p], y = m->cursor_y[p];
        const s32 cq = m->carry[p];
        // whose costume and game X and Y change: the CPU whose token p carries, else a CPU whose hexagon p's cursor is
        // on, else p's own
        s32 tq = cq;
        for (s32 q = 0; q < UI_MAX_PLAYERS && tq < 0; q++)
            if (css_is_cpu(m, q) && css_panel_hit(m, c, q, x, y)) tq = q;
        if (tq < 0) tq = p;
        // The group's bodies (Pokemon Trainer's three, Pyra / Mythra): Z, or A on the player's own box, takes the next (it stays chosen
        // while the cursor wanders the cell; a pick on another cell starts again): the body a locked pick plays first as well
        const bool box_click = tq == p && cq < 0 && (pr[p] & PAD_A) && css_panel_hit(m, c, p, x, y);
        const bool cycled = tq == p && ((pr[p] & PAD_Z) || box_click) && css_cycle_form(m, c, p);
        if (pr[p] & PAD_X) {
            // the default, then costumes 0..nc-1 (costume 0 skipped when the default is it), back to the default
            s32 nc = costume_count(m, c, tq), k = m->costume[tq] < 0 ? 0 : m->costume[tq] + 1;
            if (k == 0 && m->costume[tq] < 0 && !m->theme_costume) k = 1;
            m->costume[tq] = (s8)(k < nc ? k : CSS_COSTUME_DEFAULT);
        }
        if ((pr[p] & PAD_Y) && session_css_slices(c)) {
            // the slices layout (its games are columns): Y cycles the costume back, X's order reversed
            s32 nc = costume_count(m, c, tq), lo = m->theme_costume ? 0 : 1;
            s32 k = m->costume[tq] < 0 ? nc - 1 : m->costume[tq] - 1;
            m->costume[tq] = (s8)(k >= lo && k < nc ? k : CSS_COSTUME_DEFAULT);
        }
        if ((pr[p] & PAD_Y) && ngames(c) > 1 && !session_css_slices(c)) { // cycle to the next game the content has
            for (s32 k = 1; k <= MGAME_COUNT; k++) {
                s32 g = (m->game[tq] + k) % MGAME_COUNT;
                if (c->games & (1u << g)) {
                    // (a CPU not in hand takes only a game its fighter is in: it stays locked)
                    if (tq == p || tq == cq || lockable(c, m->pick[tq], g) >= 0) set_game(m, c, tq, g);
                    break;
                }
            }
        }
        // the game tabs: p's own, and a CPU's on its hexagon
        s32 tab = tab_at(m, c, p, x, y), tab_of = p;
        for (s32 q = 0; q < UI_MAX_PLAYERS && tab < 0; q++)
            if (css_is_cpu(m, q) && (tab = tab_at(m, c, q, x, y)) >= 0) tab_of = q;
        s32 xg = -1;
        for (s32 i = 0; i < CSS_XG_RULES && xg < 0; i++)
            if (xg_rect(c, i).w > 0.0F && ui_hit(xg_rect(c, i), x, y)) xg = i;
        // a port's CPU tag, a CPU's level arrows
        s32 tog = -1, lv = -1;
        for (s32 q = 0; q < UI_MAX_PLAYERS; q++) {
            if (q == p) continue;
            UiRect t = css_cpu_toggle_rect(m, c, q), l = css_cpu_level_rect(m, c, q);
            if (tog < 0 && t.w > 0.0F && ui_hit(t, x, y)) tog = q;
            if (lv < 0 && l.w > 0.0F && ui_hit(l, x, y)) lv = q;
        }
        const s32 mii = cq < 0 ? css_mii_hit(m, c, p, x, y) : -1;
        const bool rnd = css_random_hit(m, c, x, y);
        if (rnd) m->rnd_hover |= (u8)(1u << p);
        else m->rnd_hover &= (u8) ~(1u << p);
        if (rnd && (pr[p] & PAD_A)) {
            if (cq >= 0) {   // the carried CPU draws a fighter: its token placed there
                if (random_pick(m, c, cq, seed ^ 0x43505521u)) m->carry[p] = -1;
            } else {
                random_pick(m, c, p, seed);
            }
        } else if (tog >= 0 && (pr[p] & PAD_A)) {
            if (css_is_cpu(m, tog)) cpu_remove(m, tog);
            else if (cq < 0) cpu_add(m, c, p, tog, seed), m->hover &= (u8) ~(1u << p);
        } else if (lv >= 0 && (pr[p] & PAD_A)) {
            UiRect l = css_cpu_level_rect(m, c, lv);
            s32 n = (s32)m->cpu_level[lv] + (x < l.x + l.w * 0.5F ? -1 : 1);
            m->cpu_level[lv] = (u8)(n < CSS_CPU_LEVEL_MIN ? CSS_CPU_LEVEL_MIN : n > CSS_CPU_LEVEL_MAX ? CSS_CPU_LEVEL_MAX : n);
        } else if (mii >= 0 && (pr[p] & PAD_A)) {
            mii_cycle(m, c, p, mii);   // (the Mii's special loadout: A on one of its four boxes)
        } else if (tab >= 0 && (pr[p] & PAD_A)) {
            if (tab_of == p || tab_of == cq || lockable(c, m->pick[tab_of], tab) >= 0) set_game(m, c, tab_of, tab);   // (as Y)
        } else if (ui_hit(rules_rect(c), x, y) && (pr[p] & PAD_A)) {
            UiRect rr = rules_rect(c);
            s32 n = (s32)m->stocks + (x < rr.x + rr.w * 0.5F ? -1 : 1);
            m->stocks = (u8)(n < CSS_STOCKS_MIN ? CSS_STOCKS_MAX : n > CSS_STOCKS_MAX ? CSS_STOCKS_MIN : n);
        } else if (xg >= 0 && (pr[p] & PAD_A)) {
            m->xg[xg] = (u8)((m->xg[xg] + 1u) % kXgOptions[xg]);
        } else if (cq >= 0) {
            // carrying a CPU's token: the CPU hovers what p points at (only fighters it can lock); A places the token
            // there, B puts it down on the fighter the CPU shows
            m->hover &= (u8) ~(1u << p);
            s32 cell = rnd ? -1 : hover_at(m, c, lens, nl, x, y, (m->hover >> cq & 1u) ? m->pick[cq] : -1);
            bool ok = cell >= 0 && lockable(c, cell, cell_lock_game(m, c, cq, cell)) >= 0;
            if (ok) {
                set_pick(m, c, cq, cell), set_form(m, c, cq, lens, nl, x, y), m->hover |= (u8)(1u << cq);
                if (!pick_lockable(m, c, cq)) m->form[cq] = 0;   // (a zone whose body doesn't run: the cell's first)
            } else {
                m->hover &= (u8) ~(1u << cq);
            }
            if ((ok && (pr[p] & PAD_A)) || (pr[p] & PAD_B)) cpu_drop(m, p);
        } else if (cycled && box_click) {
            // (A on the box: the body was cycled above)
        } else if ((pr[p] & PAD_A) && tq != p) {
            // A on a CPU's hexagon: its token in hand again (p chooses its fighter)
            if (css_carrier(m, tq) < 0) {
                m->carry[p] = (s8)tq;
                m->ready[tq] = 0;
                m->rnd_pick &= (u8) ~(1u << tq);
                m->cursor_x[tq] = x, m->cursor_y[tq] = y;
                m->hover &= (u8) ~(1u << p);
            }
        } else if (!m->ready[p]) {
            // (over the Random button no cell is hovered: the lens goes, the pick stays)
            s32 cell = rnd ? -1 : hover_at(m, c, lens, nl, x, y, (m->hover >> p & 1u) ? m->pick[p] : -1);
            if (cell >= 0) set_pick(m, c, p, cell), set_form(m, c, p, lens, nl, x, y), m->hover |= (u8)(1u << p);
            else m->hover &= (u8) ~(1u << p);
            if (cell >= 0 && (pr[p] & PAD_A) && pick_lockable(m, c, p)) hnh_lock(m, p);
            else if (css_hnh_second(m, p) && (pr[p] & PAD_B)) hnh_back(m, c, p);   // (Half n Half: the first fighter taken back)
        } else if (pr[p] & PAD_B) {
            m->ready[p] = 0;   // the cursor comes back out on the fighter it had locked
            m->rnd_pick &= (u8) ~(1u << p);
            cursor_to_cell(m, c, p, m->pick[p]);
        }
    }
    }
    // The stage follows the match's game; a mixed match keeps a stage that hosts one (else its game's
    // default when that does, else the first that does).
    s32 mg = css_match_game(m, c);
    if (mg < 0) mg = c->default_game;
    if (mix_running(m, c)) {
        if (!mix_stage(m, c, m->stage)) {
            s32 d = mg >= 0 && mg < MGAME_COUNT ? c->default_stage[mg] : -1;
            if (!mix_stage(m, c, d)) d = first_mix_stage(m, c);
            if (d >= 0) m->stage = (s16)d;
        }
    } else if ((m->stage < 0 || m->stage >= c->nstages || c->stages[m->stage].game != mg) && c->default_stage[mg] >= 0) {
        m->stage = (s16)c->default_stage[mg];
    }
    // Phase: every joined player locked, on one game or a mix the engine runs, arms START.
    s32 joined = 0;
    bool all_ready = true, start = false;
    for (s32 p = 0; p < UI_MAX_PLAYERS; p++) {
        if (!m->active[p]) continue;
        joined++;
        if (!m->ready[p]) all_ready = false;
        if (pr[p] & PAD_START) start = true;
    }
    if (!joined || css_mixed(m, c)) all_ready = false;   // a mix the engine doesn't run
    if (m->hnh && all_ready && !css_hnh_valid(m, c)) all_ready = false;   // (Half n Half: every pair of two games, two games in all)
    if (m->css_phase == CSS_SELECT && all_ready) m->css_phase = CSS_READY;
    else if (m->css_phase == CSS_READY) {
        if (!all_ready) m->css_phase = CSS_SELECT;
        else if (start) m->css_phase = CSS_START;
    } else if (m->css_phase == CSS_START && !all_ready) {
        m->css_phase = CSS_SELECT;   // (START held for a player's options still arriving, fsession_opts_pending: an unlock cancels it)
    }
    emit(m, c, dl);
}

UiRect css_cell_rect(const MenuState *m, const SessionContent *c, s32 cell)
{
    f32 x, y;
    cell_home_mask(c, css_joined_mask(m), cell, &x, &y);
    const f32 h = c->css.train ? 0.3F * c->css.pw : 0.45F * c->css.R;   // (train: inside the strip of the figure the row in front leaves)
    UiRect r = { x - h, y - h, 2.0F * h, 2.0F * h };
    return r;
}

UiRect css_cell_aim(const MenuState *m, const SessionContent *c, s32 p, s32 cell)
{
    (void)p;
    f32 x, y, k;
    cell_home_mask(c, css_joined_mask(m), cell, &x, &y);
    CssLens l[UI_MAX_PLAYERS];
    s32 nl = css_lenses(m, c, l);
    css_lens_tile(l, nl, x, y, 0.5F * c->css.R, &x, &y, &k);
    const f32 h = c->css.train ? 0.2F * c->css.pw : 0.35F * c->css.R * k;
    UiRect r = { x - h, y - h, 2.0F * h, 2.0F * h };
    return r;
}
UiRect css_cell_aim_form(const MenuState *m, const SessionContent *c, s32 p, s32 cell, s32 form)
{
    s16 f[SESSION_CELL_FORMS];
    const s32 n = session_cell_forms(c, cell, m->game[p], f);
    UiRect r = css_cell_aim(m, c, p, cell);
    if (!n || form < 0 || form >= n || c->css.train) return r;
    // a point well inside the zone: a quarter of the cell out from its centre (the left / right half; the triangle's corners)
    const f32 cx = r.x + 0.5F * r.w, cy = r.y + 0.5F * r.h, d = 0.5F * r.w;
    static const f32 k2[2][2] = { { -0.6F, 0.0F }, { 0.6F, 0.0F } }, k3[3][2] = { { 0.0F, -0.6F }, { -0.6F, 0.45F }, { 0.6F, 0.45F } };
    const f32 *o = n == 2 ? k2[form] : k3[form];
    const f32 h = 0.2F * r.w;
    UiRect z = { cx + o[0] * d - h, cy + o[1] * d - h, 2.0F * h, 2.0F * h };
    return z;
}
UiRect css_rules_rect(const SessionContent *c) { return rules_rect(c); }
UiRect css_xg_rect(const SessionContent *c, s32 rule) { return xg_rect(c, rule); }
UiRect css_game_tab_rect(const MenuState *m, const SessionContent *c, s32 port, s32 game) { return tab_rect(m, c, port, game); }
