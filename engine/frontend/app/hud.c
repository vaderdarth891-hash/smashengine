// hud.c — match HUD and net panel (see hud.h).
#include "melee_ft_masterhand.h"
#include "hud.h"
#include "magnify.h"

#include <stdio.h>
#include <string.h>

#include "brawl_article.h"
#include "brawl_game.h"
#include "brawl_status.h"
#include "sm4sh_game.h"
#include "ult_game.h"
#include "camera.h"
#include "debug_world.h"
#include "readygo.h"
#include "hudgame.h"
#include "sm_start.h"

static const char *fighter_label(const FSession *s, const Entity *e)
{
    const SessionContent *c = s->content;
    s32 port = e->fighter.port;
    if (port >= 0 && port < SESSION_MAX_PLAYERS) {
        // a hybrid (research/crossgame.md §19): its own name, whichever fighter is active
        if (s->st.desc.hybrid[port].on) return s->st.desc.hybrid[port].name;
        // the body's own character (a transformed Zelda is Sheik now; a to-the-beat or split body of another game
        // its own game's), else the slot's
        const MatchSlot *sl = &s->st.desc.slot[port];
        const CharData *cd = entity_char(&s->sim.world, e);
        s32 r = cd ? session_roster_find(c, (s32)e->game - 1, cd->kind) : -1;
        if (r < 0) r = session_roster_find(c, sl->game, sl->kind);
        // the slot's own fighter in the slot's costume: the costume's own name where it has one (costname.h: Larry)
        if (r >= 0 && r == session_roster_find(c, sl->game, sl->kind)) return session_costume_label(c, r, sl->costume);
        if (r >= 0) return c->roster[r].label;
    }
    const CharData *cd = entity_char(&s->sim.world, e);
    return cd ? cd->name : "?";
}

// Melee's and Brawl's percent colour: white at 0, through yellow and red as damage builds,
// darkening past 150% (both games' HUDs fade toward dark red; the exact curves aren't reproduced).
static u32 damage_percent_color(f32 pct)
{
    f32 t = pct < 0.0F ? 0.0F : pct > 300.0F ? 300.0F : pct;
    u8 r, g, b;
    if (t < 100.0F) r = 255, g = (u8)(255.0F - t * 1.6F), b = (u8)(255.0F - t * 2.55F);
    else if (t < 150.0F) r = 255, g = (u8)(95.0F - (t - 100.0F) * 1.9F), b = 0;
    else r = (u8)(255.0F - (t - 150.0F) * 0.8F), g = 0, b = 0;
    return ui_rgba(r, g, b, 255);
}

// The state's id: Brawl's, Smash 4's and Ultimate's status (their statuses are code, kept in the game's
// extension), else the native state id.
s32 hud_state_id(const Entity *e)
{
    if (e->game == SM_GAME_BRAWL) return (s32)brawl_cext(e)->status;
    if (e->game == SM_GAME_ULTIMATE) return (s32)ult_cext(e)->status;
    if (e->game == SM_GAME_SM4SH) return (s32)sm4sh_cext(e)->status;
    return e->sm.id;
}

// The state's name: the StateDef's, else Brawl's, Ultimate's or Smash 4's status table (their statuses are
// code, with no StateDefs), else the id.
const char *hud_state_name(const World *w, const Entity *e, char *buf, size_t n)
{
    const StateDef *d = entity_state(w, e);
    if (d) return d->name;
    if (e->game == SM_GAME_BRAWL) {
        const char *nm = brawl_status_name(brawl_cext(e)->status);
        if (nm) return nm;
        snprintf(buf, n, "0x%X", (unsigned)brawl_cext(e)->status);
        return buf;
    }
    if (e->game == SM_GAME_ULTIMATE) {
        const char *nm = ult_status_label(ult_cext(e)->status);
        if (nm) return nm;
        snprintf(buf, n, "0x%X", (unsigned)ult_cext(e)->status);
        return buf;
    }
    if (e->game == SM_GAME_SM4SH) {
        const char *nm = sm4sh_status_name(sm4sh_cext(e)->status);
        if (nm) return nm;
        snprintf(buf, n, "0x%X", (unsigned)sm4sh_cext(e)->status);
        return buf;
    }
    return "?";
}

// A match whose fighters come from more than one game, or from another game than its stage's
// (research/crossgame.md §6.3): it gets the shared house HUD (§9 decision 5).
// A boss fight's hit points (research/melee/boss.md): each hand's name, its stamina as a bar and a number, top centre (two bars side by side
// once Crazy Hand is in the fight). The sim's value, read only.
static void draw_boss(const FSession *s, const HudView *v, UiDrawList *dl)
{
    static const struct { s32 kind; const char *name; } kHands[2] = { { MELEE_FT_MASTERHAND, "MASTER HAND" }, { MELEE_FT_CRAZYHAND, "CRAZY HAND" } };
    s32 hp[2], max[2], n = 0;
    for (s32 k = 0; k < 2; k++) {
        max[k] = 0;
        hp[k] = melee_boss_hand_hp(&s->sim.world, kHands[k].kind, &max[k]);
        if (hp[k] >= 0 && max[k] > 0) n++;
    }
    // the Tabuu fight (MatchRules.pve SM_PVE_TABUU): Brawl's boss gauge (hud_sse_boss); without the files the same bar over his hit points (rounded up: a bar at 0 only once they are spent)
    f32 thp, tmax;
    s32 tphase = brawl_boss_phase(&s->sim.world, &thp, &tmax);
    if (!n && tphase != BRAWL_BOSS_NONE && hud_sse_boss(s, v, dl)) return;   // (the game's own gauge, from the user's files)
    if (!n && tphase != BRAWL_BOSS_NONE && tmax > 0.0F) {
        f32 w = 150.0F, h = 9.0F, x = (UI_SPACE_W - w) * 0.5F, y = v->ui_y0 + 5.0F, frac = thp / tmax;
        s32 shown = (s32)thp + ((f32)(s32)thp < thp ? 1 : 0);
        uidl_rect(dl, x - 2.0F, y - 2.0F, w + 4.0F, h + 12.0F, ui_rgba(10, 10, 18, 180));
        uidl_text(dl, x, y, 4.5F, ui_rgba(255, 255, 255, 255), "TABUU");
        char buf[32];
        snprintf(buf, sizeof buf, "%d / %d", (int)shown, (int)tmax);
        uidl_text(dl, x + w - uidl_text_w(buf, 4.5F), y, 4.5F, ui_rgba(230, 230, 240, 255), buf);
        u32 col = frac > 0.5F ? ui_rgba(90, 230, 120, 255) : frac > 0.2F ? ui_rgba(255, 200, 60, 255) : ui_rgba(255, 90, 60, 255);
        uidl_rect(dl, x, y + 7.0F, w, 3.0F, ui_rgba(40, 40, 55, 255));
        uidl_rect(dl, x, y + 7.0F, w * frac, 3.0F, col);
        if (tphase >= BRAWL_BOSS_DEFEATED) uidl_text(dl, (UI_SPACE_W - uidl_text_w("DEFEATED", 6.0F)) * 0.5F, y + 14.0F, 6.0F, ui_rgba(255, 200, 60, 255), "DEFEATED");
        return;
    }
    if (!n) return;
    s32 phase = melee_boss_phase(&s->sim.world);
    f32 w = n > 1 ? 118.0F : 150.0F, h = 9.0F, gap = 8.0F, x0 = (UI_SPACE_W - (w * (f32)n + gap * (f32)(n - 1))) * 0.5F, y = v->ui_y0 + 5.0F;
    for (s32 k = 0, slot = 0; k < 2; k++) {
        if (hp[k] < 0 || max[k] <= 0) continue;
        f32 x = x0 + (w + gap) * (f32)slot++, frac = (f32)hp[k] / (f32)max[k];
        uidl_rect(dl, x - 2.0F, y - 2.0F, w + 4.0F, h + 12.0F, ui_rgba(10, 10, 18, 180));
        uidl_text(dl, x, y, 4.5F, ui_rgba(255, 255, 255, 255), kHands[k].name);
        char buf[32];
        snprintf(buf, sizeof buf, "%d / %d", (int)hp[k], (int)max[k]);
        uidl_text(dl, x + w - uidl_text_w(buf, 4.5F), y, 4.5F, ui_rgba(230, 230, 240, 255), buf);
        u32 col = frac > 0.5F ? ui_rgba(90, 230, 120, 255) : frac > 0.2F ? ui_rgba(255, 200, 60, 255) : ui_rgba(255, 90, 60, 255);
        uidl_rect(dl, x, y + 7.0F, w, 3.0F, ui_rgba(40, 40, 55, 255));
        uidl_rect(dl, x, y + 7.0F, w * frac, 3.0F, col);
        Entity *be = melee_boss_hand((World *)&s->sim.world, kHands[k].kind);
        if (be) {
            snprintf(buf, sizeof buf, "%d %u", (int)be->sm.id, (unsigned)be->sm.frame);
            uidl_text(dl, x, y + 14.0F, 3.0F, ui_rgba(150, 150, 170, 255), buf);
        }
    }
    if (phase >= MELEE_BOSS_DEFEATED) uidl_text(dl, (UI_SPACE_W - uidl_text_w("DEFEATED", 6.0F)) * 0.5F, y + 14.0F, 6.0F, ui_rgba(255, 200, 60, 255), "DEFEATED");
}

// The Subspace Army (MatchRules.pve SM_PVE_WAVES; research/brawl/subspace.md section 30): the wave in play, the waves cleared so far and the enemies on the stage,
// top centre. The sim's values (brawl_pve_wave), read only.
static void draw_pve(const FSession *s, const HudView *v, UiDrawList *dl)
{
    const World *w = &s->sim.world;
    if (w->rules.pve != SM_PVE_WAVES) return;
    s32 cleared = 0, live = 0, wave = brawl_pve_wave(w, &cleared, &live);
    char buf[64];
    if (wave <= 0) snprintf(buf, sizeof buf, "SUBSPACE ARMY");
    else snprintf(buf, sizeof buf, "WAVE %d   CLEARED %d   ENEMIES %d", (int)wave, (int)cleared, (int)live);
    f32 tw = uidl_text_w(buf, 4.5F), x = (UI_SPACE_W - tw) * 0.5F, y = v->ui_y0 + 5.0F;
    uidl_rect(dl, x - 4.0F, y - 2.0F, tw + 8.0F, 9.0F, ui_rgba(10, 10, 18, 180));
    uidl_text(dl, x, y, 4.5F, ui_rgba(255, 255, 255, 255), buf);
}

static bool mixed_match(const MatchDesc *d)
{
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        if (d->slot[p].active && d->slot[p].game != d->stage_game) return true;
        for (s32 j = 1; d->slot[p].active && d->beat.on && j < d->rot[p].n && j < MATCH_ROT_MAX; j++)   // (a rotation's guests)
            if (d->rot[p].game[j] != d->stage_game) return true;
    }
    return false;
}

// A to-the-beat match's pulse (research/crossgame.md §20.6): a marker at the top that flashes on every beat and
// brighter on a swap beat, with the BPM and the beats left to the next swap. Nothing audible.
static void draw_beat(const FSession *s, const HudView *v, UiDrawList *dl)
{
    const World *w = &s->sim.world;
    const BeatState *b = &w->beat;
    if (!b->on || !b->next) return;
    u32 since = w->tick - 1 - b->last_beat;   // (ticks since the last beat's step)
    bool swapped = beat_is_swap(b->every, b->next - 1);
    f32 k = since < 12 ? 1.0F - (f32)since / 12.0F : 0.0F;
    f32 cx = (v->ui_x0 + v->ui_x1) * 0.5F, y = v->ui_y0 + 4.0F, sz = 4.0F + 3.0F * k * (swapped ? 1.0F : 0.5F);
    u8 lo = 60, hi = swapped ? 255 : 200;
    u8 c = (u8)((f32)lo + (f32)(hi - lo) * k);
    u32 col = swapped ? ui_rgba(c, (u8)(c * 3 / 4), 40, 230) : ui_rgba(c, c, c, 200);
    uidl_rect(dl, cx - 56.0F, y - 1.0F, 112.0F, 9.0F, ui_rgba(10, 10, 18, 140));
    uidl_rect(dl, cx - sz * 0.5F, y + (7.0F - sz) * 0.5F, sz, sz, col);
    char buf[48];
    u32 left = beat_beats_to_swap(w);
    snprintf(buf, sizeof buf, "%u.%02u BPM", (unsigned)(b->bpm100 / 100), (unsigned)(b->bpm100 % 100));
    uidl_text(dl, cx - 6.0F - uidl_text_w(buf, 3.0F), y + 2.0F, 3.0F, ui_rgba(150, 150, 170, 220), buf);
    snprintf(buf, sizeof buf, left <= 1 ? "SWAP NEXT BEAT" : "SWAP IN %u", (unsigned)left);
    uidl_text(dl, cx + 6.0F, y + 2.0F, 3.0F, left <= 1 ? ui_rgba(255, 200, 60, 230) : ui_rgba(150, 150, 170, 220), buf);
}

// A fighter's stock icon from its own game's art (uidl.h), 0 where the game has none imported
// (SSB64's): the port-coloured square under it then stays the icon.
static u32 stock_art(s32 game, s32 kind, s32 costume)
{
    if (kind < 0 || costume < 0) return 0;
    switch (game) {
    case MGAME_MELEE: return UI_IMG_MELEE_STOCK((u32)kind, (u32)(costume & 7));
    case MGAME_BRAWL: return UI_IMG_BRAWL_STOCK((u32)kind, (u32)(costume & 15));
    case MGAME_SM4SH: return UI_IMG_SM4SH_STOCK((u32)kind, (u32)(costume & 15));
    case MGAME_ULTIMATE: return UI_IMG_ULT_STOCK((u32)kind, (u32)(costume & 7));
    default: return 0;
    }
}

// The match start's countdown (sm_start.h) where the stage game's own sign isn't drawn (readygo.h: Smash 4's and
// Ultimate's, any game whose files aren't there): the stage game's "3", "2", "1" and "GO!", each popping in large at
// the centre as the narrator calls it, in that game's colours.
// SSB64's traffic light (a stand-in for its sprites): it slides in from above the screen from frame 90 for 60 frames,
// lights a lamp at each call (red 3, 2, 1) and turns green at GO, and slides back out 60 frames from tick 450 (the
// countdown thread's timer 360..420). Without it the stage shows nothing for the first 210 frames, unlike the game, whose
// light is up from frame 90 (and whose fighters make their entrances in that time, which we don't draw).
// ref: ssb64 src/if/ifcommon.c:ifCommonEntryAllThread (sleep 90), ifCommonCountdownThread (0.8833 px a frame in,
// out; the lamp statuses at timer 120/180/240/300)
static void draw_ssb64_light(const World *w, const HudView *v, UiDrawList *dl)
{
    const u32 t = (u32)w->tick;
    if (t < 90 || t >= 510) return;
    f32 slide = t < 150 ? (f32)(t - 90) / 60.0F : t < 450 ? 1.0F : 1.0F - (f32)(t - 450) / 60.0F;
    f32 cx = (v->ui_x0 + v->ui_x1) * 0.5F, bw = 26.0F, bh = 9.0F;
    f32 y = v->ui_y0 - bh + slide * (bh + 12.0F);
    uidl_rect(dl, cx - 0.8F, v->ui_y0, 1.6F, y - v->ui_y0 > 0.0F ? y - v->ui_y0 : 0.0F, ui_rgba(60, 60, 70, 255));   // (the rod)
    uidl_rect(dl, cx - bw * 0.5F - 1.0F, y - 1.0F, bw + 2.0F, bh + 2.0F, ui_rgba(15, 15, 22, 255));
    uidl_rect(dl, cx - bw * 0.5F, y, bw, bh, ui_rgba(45, 45, 58, 255));
    u32 lit = t >= 390 ? 4 : t >= 330 ? 3 : t >= 270 ? 2 : t >= 210 ? 1 : 0;
    for (u32 i = 0; i < 3; i++) {
        u32 c = lit == 4 ? ui_rgba(60, 230, 90, 255) : i < lit ? ui_rgba(240, 40, 40, 255) : ui_rgba(90, 30, 32, 255);
        uidl_rect(dl, cx - bw * 0.5F + 2.0F + (f32)i * 8.0F, y + 1.5F, 6.0F, 6.0F, c);
    }
}

static void draw_countdown(const FSession *s, const HudView *v, UiDrawList *dl)
{
    const World *w = &s->sim.world;
    if (!w->go_tick || !s->sim.assets) return;
    if (readygo_hud(s, v, v->models, dl)) return;   // the game's own sign
    GameId g = s->sim.assets->stage_game;
    if (g == SM_GAME_SSB64) draw_ssb64_light(w, v, dl);
    u32 age = 0;
    SmCall c = sm_countdown_call_at(sm_countdown(g), w->tick, &age);
    if (c == SM_CALL_COUNT) return;
    const char *t = c == SM_CALL_3 ? "3" : c == SM_CALL_2 ? "2" : c == SM_CALL_1 ? "1" : c == SM_CALL_GO ? "GO!" : c == SM_CALL_READY ? "READY" : NULL;
    if (!t) return;
    // fill and outline per game: SSB64's red and yellow, Melee's orange, Brawl's silver, Smash 4's white on orange,
    // Ultimate's white on red
    u32 fill = ui_rgba(250, 250, 250, 255), edge = ui_rgba(200, 30, 40, 255);
    switch (g) {
    case SM_GAME_SSB64: fill = ui_rgba(255, 220, 40, 255), edge = ui_rgba(200, 20, 20, 255); break;
    case SM_GAME_MELEE: fill = ui_rgba(255, 170, 40, 255), edge = ui_rgba(120, 30, 10, 255); break;
    case SM_GAME_BRAWL: fill = ui_rgba(235, 235, 245, 255), edge = ui_rgba(60, 60, 80, 255); break;
    case SM_GAME_SM4SH: fill = ui_rgba(255, 255, 255, 255), edge = ui_rgba(240, 120, 20, 255); break;
    default: break;
    }
    f32 h = c == SM_CALL_GO ? 26.0F : c == SM_CALL_READY ? 18.0F : 34.0F;
    // the pop: 1.5x on the call's tick, settling to 1x over 8 ticks; GO! fades over its last 10
    f32 k = age < 8 ? 1.5F - 0.5F * (f32)age / 8.0F : 1.0F;
    h *= k;
    u32 a = 255;
    if (c == SM_CALL_GO) {
        const SmCountdown *cd = sm_countdown(g);
        u32 left = (u32)cd->go + cd->go_show - w->tick;
        if (left < 10) a = left * 25;
    }
    fill = (fill & 0x00FFFFFFu) | (a << 24);   // (ui_rgba packs alpha highest)
    edge = (edge & 0x00FFFFFFu) | (a << 24);
    f32 cx = (v->ui_x0 + v->ui_x1) * 0.5F, cy = (v->ui_y0 + v->ui_y1) * 0.5F - 6.0F;
    f32 tw = uidl_text_w(t, h), x = cx - tw * 0.5F, y = cy - h * 0.5F, o = h * 0.06F;
    for (s32 dy = -1; dy <= 1; dy++)
        for (s32 dx = -1; dx <= 1; dx++)
            if (dx || dy) uidl_text(dl, x + (f32)dx * o, y + (f32)dy * o, h, edge, t);
    uidl_text(dl, x, y, h, fill, t);
}

// A split body's costume where its pick names none (models.c split_costume): the pick's for the player's own fighter, else one
// apart from another player's same fighter.
static s32 split_body_costume(const MatchDesc *d, s32 port, s32 mgame, s32 kind)
{
    if (d->slot[port].game == mgame && d->slot[port].kind == kind) return d->slot[port].costume;
    for (s32 q = 0; q < SESSION_MAX_PLAYERS; q++)
        if (q != port && d->slot[q].active && d->slot[q].game == mgame && d->slot[q].kind == kind) return d->slot[q].costume == 0 ? 1 : 0;
    return 0;
}

// Each game's HUD in its own style for a match of one game (percent formats and colour, below); a
// mixed match's one house HUD for everyone (§9 decision 5): the whole percent (truncated) on the
// shared damage ramp, the stocks as each fighter's own game's stock icon, and the fighter's game
// named on its panel.
// hudgame.h: the players' panels in port order (a player's active body may be any of its slots: a split's twin, a hybrid's donor),
// the same order and count the placeholder panels below use.
s32 hud_players(const FSession *s, HudPlayer *out, s32 max)
{
    if (!s || s->st.phase != SESSION_MATCH) return 0;
    const World *w = &s->sim.world;
    s32 n = 0;
    for (s32 k = 0; k < SESSION_MAX_PLAYERS * w->nentities && n < max; k++) {
        s32 i = k % w->nentities;
        const Entity *e = &w->entities[i];
        s32 port = e->fighter.port;
        if (port != k / w->nentities || !fsession_player_entity(w, e) || !s->st.desc.slot[port].active) continue;
        const MatchSlot *sl = &s->st.desc.slot[port];
        HudPlayer *p = &out[n++];
        memset(p, 0, sizeof *p);
        p->port = port;
        p->cpu = mslot_cpu(sl);
        p->out = w->rules.out[port] != 0;
        p->game = (s32)e->game;
        p->slot_game = sl->game;
        p->kind = sl->kind;
        p->costume = sl->costume;
        // Half n Half: the panel's art is the body in play's pick (a side B body is the pair's second fighter: its portrait
        // and stock icons, not the first pick's; models.c body_costume's rule for its costume). By its side, not its body
        // index: a player that starts on side B leads with its second pick (fsession_split_pick)
        if (fsession_split_pick(&s->st.desc, w, e) == 1) {
            const MatchRot *rt = &s->st.desc.rot[port];
            p->slot_game = rt->game[1], p->kind = rt->kind[1];
            p->costume = rt->costume[1] >= 0 ? rt->costume[1] : split_body_costume(&s->st.desc, port, rt->game[1], rt->kind[1]);
        }
        p->percent = e->fighter.percent;
        p->stocks = p->out ? 0 : w->rules.stocks[port];
        if (((sm_port_loadout(w, port) & 0xF0) == 0xE0 || (sm_port_loadout(w, port) & 0xF0) == 0xD0 || (sm_port_loadout(w, port) & 0xF0) == 0xA0) && p->stocks > 1) p->stocks = 1;   // (1P teams: the 2nd is its replacement)
        p->color = ui_player_color(port);
        p->e = e;
        p->name = fighter_label(s, e);
        // SSB64's emblem is lit in the stage's own colours: on another game's stage (the panel follows the fighter's game), the first SSB64 stage's
        p->stage_kind = s->content && s->st.desc.stage >= 0 && s->st.desc.stage < SESSION_MAX_STAGES ? s->content->stages[s->st.desc.stage].gkind : -1;
        if (s->sim.assets && s->sim.assets->stage_game != SM_GAME_SSB64) p->stage_kind = 0;
    }
    // a mixed row (the players' games differ): the four-player layout, centred as a group (hudgame.h)
    bool mixed = false;
    for (s32 j = 1; j < n; j++)
        if (out[j].game != out[0].game) mixed = true;
    for (s32 j = 0; j < n; j++) {
        out[j].slot = j, out[j].n = n;
        out[j].mpos = mixed && n <= 4 ? (f32)j + (f32)(4 - n) * 0.5F : -1.0F;
    }
    return n;
}

// A Brawl fighter whose script turned its tag off (0C 25 Tag Display false: the entrances' arrivals by Arwing, pipe or bike; claim brawl.entry.tag-display)
static bool tag_hidden(const Entity *e) { return e->kind == SM_KIND_FIGHTER && e->game == SM_GAME_BRAWL && brawl_cext(e)->tag_off; }

void hud_build(const FSession *s, const HudView *v, UiDrawList *dl)
{
    const u32 text = ui_rgba(230, 230, 240, 255), dim = ui_rgba(150, 150, 170, 255);
    char buf[64];
    if (s->st.phase == SESSION_MATCH) {
        const World *w = &s->sim.world;
        bool house = mixed_match(&s->st.desc);
        magnify_hud(dl);   // the off-screen bubbles first: the panels and the timer draw over them, as in the games
        s32 nf = 0;
        // A panel per player: its active body (a player's partner shows no panel of its own, as the
        // games' HUDs show the player's first fighter: Player_GetDamage reads transformed[0]).
        for (s32 i = 0; i < w->nentities; i++)
            if (fsession_player_entity(w, &w->entities[i]) && s->st.desc.slot[w->entities[i].fighter.port].active) nf++;
        f32 panel_w = 60.0F, gap = 6.0F, x = (UI_SPACE_W - (f32)nf * panel_w - (f32)(nf - 1) * gap) * 0.5F;
        // the stage game's own panels (hudgame.h); the placeholder panels below when it draws none
        HudPlayer hp[HG_MAX_PLAYERS];
        s32 nhp = hud_players(s, hp, HG_MAX_PLAYERS);
        bool drawn[HG_MAX_PLAYERS] = { false };   // per hp[] entry: its fighter's game drew its panel
        if (nhp) hudgame_hud(s, v, hp, nhp, dl, drawn);
        // The player's tag over each of its other bodies in play (Nana, a partner).
        for (s32 i = 0; i < w->nentities; i++) {
            const Entity *e = &w->entities[i];
            s32 port = e->fighter.port;
            if (e->kind != SM_KIND_FIGHTER || !fsession_body_entity(e) || player_is_active(w, e) || !s->st.desc.slot[port].active || sm_entry_pending(w, e) || tag_hidden(e)) continue;
            f32 sc = entity_game(w, e)->unit_scale;
            Vec2 p = debug_entity_pos(w, v->prev, v->alpha, i);
            Vec2 top = { p.x, p.y + e->coll.diamond.top * sc + 2.0F };
            Vec2 head = v->view_proj ? camera_world_to_ui_vp(v->view_proj, v->fb_w, v->fb_h, top)
                                     : camera_world_to_ui(v->cam_center, v->cam_half, v->fb_w, v->fb_h, top);
            if (hudgame_tag(s, v, e, port, mslot_cpu(&s->st.desc.slot[port]), head.x, head.y, dl)) continue;   // (the fighter's game's own tag)
            snprintf(buf, sizeof buf, mslot_cpu(&s->st.desc.slot[port]) ? "CP%d" : "P%d", (int)port + 1);   // (a CPU: "CP", as the games tag theirs)
            uidl_text(dl, head.x - 3.0F, head.y - 6.0F, 3.0F, ui_player_color(port), buf);
        }
        // in port order (a player's active body may be any of its slots: a split's twin, a hybrid's donor)
        for (s32 k = 0; k < SESSION_MAX_PLAYERS * w->nentities; k++) {
            s32 i = k % w->nentities;
            const Entity *e = &w->entities[i];
            s32 port = e->fighter.port;
            if (port != k / w->nentities || !fsession_player_entity(w, e) || !s->st.desc.slot[port].active) continue;
            bool out = w->rules.out[port] != 0;
            u32 pc = ui_player_color(port);
            if (!out && !sm_entry_pending(w, e) && !tag_hidden(e)) {   // (a staggered entrance not begun: nobody there yet)
                // Tag over the head.
                f32 sc = entity_game(w, e)->unit_scale;
                Vec2 p = debug_entity_pos(w, v->prev, v->alpha, i);
                Vec2 top = { p.x, p.y + e->coll.diamond.top * sc + 2.0F };
                Vec2 head = v->view_proj ? camera_world_to_ui_vp(v->view_proj, v->fb_w, v->fb_h, top)
                                         : camera_world_to_ui(v->cam_center, v->cam_half, v->fb_w, v->fb_h, top);
                if (!hudgame_tag(s, v, e, port, mslot_cpu(&s->st.desc.slot[port]), head.x, head.y, dl)) {   // (else the fighter's game's own tag)
                    snprintf(buf, sizeof buf, mslot_cpu(&s->st.desc.slot[port]) ? "CP%d" : "P%d", (int)port + 1);   // (a CPU: "CP", as the games tag theirs)
                    uidl_text(dl, head.x - 3.0F, head.y - 6.0F, 4.0F, pc, buf);
                }
            }
            bool game_hud = false;   // (the fighter's game's own panel is drawn: hudgame.h)
            for (s32 j = 0; j < nhp; j++)
                if (hp[j].port == port) game_hud = drawn[j];
            if (game_hud) continue;
            const s32 pfrom = dl->count;   // (the panel's commands: noted and faded under the fighters, hudgame.h)
            // Panel along the bottom.
            f32 y = v->ui_y1 - 22.0F;
            uidl_rect(dl, x, y, panel_w, 19.0F, ui_rgba(10, 10, 18, 170));
            uidl_border(dl, x, y, panel_w, 19.0F, pc);
            char name[48];
            snprintf(name, sizeof name, mslot_cpu(&s->st.desc.slot[port]) ? "CP%d %s" : "P%d %s", (int)port + 1, fighter_label(s, e));
            // Percent without decimals, truncated, as the games show it (their HUDs cast the float);
            // coloured by damage in Melee, Brawl and Smash 4 (whose HUD also shows the whole percent,
            // shading from white to red as it builds), white in SSB64.
            bool ramp = house || e->game == SM_GAME_MELEE || e->game == SM_GAME_BRAWL || e->game == SM_GAME_SM4SH ||
                        e->game == SM_GAME_ULTIMATE;
            // Ultimate's HUD shows the tenths too (truncated)
            if (e->game == SM_GAME_ULTIMATE && !house) {
                s32 tenths = (s32)(e->fighter.percent * 10.0F);
                snprintf(buf, sizeof buf, "%d.%d%%", (int)(tenths / 10), (int)(tenths % 10));
            } else {
                snprintf(buf, sizeof buf, "%d%%", (int)e->fighter.percent);
            }
            f32 pct_w = uidl_text_w(buf, 6.0F);
            uidl_text(dl, x + panel_w - pct_w - 2.0F, y + 2.0F, 6.0F, ramp ? damage_percent_color(e->fighter.percent) : text, buf);
            // the name left of it, shrunk to fit ("P2 META KNIGHT" beside a three-digit percent)
            f32 nh = 3.5F, room = panel_w - pct_w - 5.0F;
            if (uidl_text_w(name, nh) > room) nh = room / uidl_text_w(name, 1.0F);
            uidl_text(dl, x + 2.0F, y + 2.0F + (3.5F - nh) * 0.5F, nh, pc, name);
            // A Pokemon Trainer's Pokemon: its stamina as a bar under the panel (the game's HUD shows the module's value; the 40 mark is
            // where it tires and its attacks lose power; claim brawl.pokemon.stamina). Render-side read of the sim's value only.
            if (!out && e->game == SM_GAME_BRAWL && brawl_cext(e)->poke_on) {
                f32 st = brawl_cext(e)->poke_stam, k = st < 0.0F ? 0.0F : st > 100.0F ? 1.0F : st / 100.0F;
                f32 by = y + 19.5F;
                uidl_rect(dl, x, by, panel_w, 2.5F, ui_rgba(10, 10, 18, 200));
                uidl_rect(dl, x + 0.5F, by + 0.5F, (panel_w - 1.0F) * k, 1.5F, st < 40.0F ? ui_rgba(255, 90, 60, 255) : ui_rgba(90, 230, 120, 255));
                uidl_rect(dl, x + 0.5F + (panel_w - 1.0F) * 0.4F, by, 0.4F, 2.5F, ui_rgba(255, 255, 255, 200));
            }
            // Stocks: one icon per stock left (a port-coloured square; the house HUD puts the
            // fighter's own game's stock icon over it, which hides it once the art resolves).
            const MatchSlot *sl = &s->st.desc.slot[port];
            // (a hybrid, a to-the-beat rotation: its first fighter's icon)
            const CharData *cd = s->st.desc.hybrid[port].on || (w->beat.on && w->beat.p[port].n >= 2) ? NULL : entity_char(w, e);
            u32 art = 0;
            if (house) {
                s32 kk = cd ? cd->kind : sl->kind;
                art = stock_art(sl->game, kk, sl->costume);
            }
            for (s32 k = 0; k < w->rules.stocks[port] && k < 8; k++) {
                if (art) {
                    f32 ix = x + panel_w - 5.0F - 4.5F * (f32)k;
                    uidl_rect(dl, ix + 0.5F, y - 4.5F, 3.0F, 3.0F, pc);
                    uidl_image(dl, ix, y - 5.0F, 4.0F, 4.0F, art, 0xFFFFFFFFu, 0);
                } else {
                    uidl_rect(dl, x + panel_w - 4.0F - 3.5F * (f32)k, y - 4.0F, 2.5F, 2.5F, pc);
                }
            }
            if (w->rules.stocks[port] > 8) {   // (eight icons at most: the count beside them)
                snprintf(buf, sizeof buf, "x%d", (int)w->rules.stocks[port]);
                uidl_text(dl, x + panel_w - 5.0F - 4.5F * 8.0F - uidl_text_w(buf, 3.0F), y - 5.0F, 3.0F, pc, buf);
            }
            if (out) {
                uidl_text(dl, x + 2.0F, y + 10.0F, 3.0F, dim, "OUT");
            } else {
                char id[16];
                snprintf(buf, sizeof buf, "%s %u", hud_state_name(w, e, id, sizeof id), (unsigned)e->sm.frame);
                uidl_text(dl, x + 2.0F, y + 10.0F, 3.0F, dim, buf);
            }
            snprintf(buf, sizeof buf, "%s J%d  %s", e->situation == SM_GROUND ? "GROUND" : e->situation == SM_AIR ? "AIR" : "LEDGE",
                     (int)e->fighter.jumps_used, session_game_label((s32)e->game - 1));   // (the body's: a split's player has two games')
            uidl_text(dl, x + 2.0F, y + 14.5F, 3.0F, dim, buf);
            // a to-the-beat rotation: the fighter the next swap wakes, and WAIT while a late swap is pending (§20.6)
            s32 nb = out ? -1 : beat_next_body(w, port);
            const Entity *ne = nb >= 0 ? player_body_c(w, port, nb) : NULL;
            if (ne) {
                snprintf(buf, sizeof buf, "%s %s", w->beat.p[port].pending ? "WAIT>" : "NEXT", fighter_label(s, ne));
                f32 nw = uidl_text_w(buf, 3.0F), room = panel_w - 4.5F * (f32)(w->rules.stocks[port] < 8 ? w->rules.stocks[port] : 8) - 4.0F;
                f32 nh = nw > room ? 3.0F * room / nw : 3.0F;
                uidl_rect(dl, x, y - 6.0F, (nw > room ? room : nw) + 3.0F, 5.0F, ui_rgba(10, 10, 18, 170));
                uidl_text(dl, x + 1.5F, y - 5.0F + (3.0F - nh) * 0.5F, nh, w->beat.p[port].pending ? ui_rgba(255, 200, 60, 255) : pc, buf);
            }
            hudgame_note_dl(port, dl, pfrom);
            x += panel_w + gap;
        }
        draw_countdown(s, v, dl);
        draw_beat(s, v, dl);
        draw_boss(s, v, dl);
        draw_pve(s, v, dl);
        hud_sse(s, v, dl);
    }
    snprintf(buf, sizeof buf, "TICK %llu  %u TPS", (unsigned long long)s->st.tick, (unsigned)v->ticks_per_second);
    // top-left in a match (the games' own panels fill the bottom: hudgame.h), bottom-left elsewhere (clear of the menus' titles)
    if (s->st.phase == SESSION_MATCH) uidl_text(dl, v->ui_x0 + 3.0F, v->ui_y0 + 3.0F, 3.0F, dim, buf);
    else if (s->st.phase == SESSION_CSS && s->content && s->content->css.wings && !s->content->css.profile) {   // (the wings: right of the stock count's box, FRONTEND §3.13 "The stock count")
        const UiRect rr = css_rules_rect(s->content);
        const f32 x = rr.x + rr.w + 2.0F > v->ui_x0 + 3.0F ? rr.x + rr.w + 2.0F : v->ui_x0 + 3.0F;
        uidl_text(dl, x, v->ui_y1 - 5.0F, 3.0F, dim, buf);
    } else uidl_text(dl, v->ui_x0 + 3.0F, v->ui_y1 - 5.0F, 3.0F, dim, buf);
    if (v->debug_paused) uidl_text(dl, v->ui_x0 + 3.0F, v->ui_y0 + 8.0F, 4.0F, ui_rgba(255, 200, 80, 255), "DEBUG PAUSE  F5 RESUME  F6 STEP");
    if (v->rewinding) uidl_text(dl, v->ui_x0 + 3.0F, v->ui_y0 + 8.0F, 4.0F, ui_rgba(120, 200, 255, 255), "REWIND (F2)");
    // (not over the character select's slice labels, FRONTEND §3.13)
    if (!(s->st.phase == SESSION_CSS && s->content && s->content->css.slices))
        uidl_text(dl, v->ui_x1 - uidl_text_w("F1 SETTINGS  F3 INSPECTOR", 3.0F) - 3.0F, v->ui_y0 + 3.0F, 3.0F, dim,
                  "F1 SETTINGS  F3 INSPECTOR");
}

void hud_net(const Netplay *np, const HudView *v, UiDrawList *dl)
{
    if (!np) return;
    const u32 text = ui_rgba(230, 230, 240, 255), dim = ui_rgba(150, 150, 170, 255), bad = ui_rgba(255, 90, 90, 255),
              good = ui_rgba(120, 230, 140, 255);
    char buf[96];
    if (np->phase != NP_PLAYING) {
        // Before play: the lobby's progress, centred, over an empty screen.
        uidl_rect(dl, 0.0F, 0.0F, UI_SPACE_W, UI_SPACE_H, ui_rgba(14, 14, 24, 255));
        const char *t = "LAN";
        uidl_text(dl, (UI_SPACE_W - uidl_text_w(t, 10.0F)) * 0.5F, 50.0F, 10.0F, text, t);
        if (np->room_code[0]) {
            snprintf(buf, sizeof buf, "ROOM %s", np->room_code);
            uidl_text(dl, (UI_SPACE_W - uidl_text_w(buf, 8.0F)) * 0.5F, 70.0F, 8.0F, ui_rgba(240, 220, 90, 255), buf);
        }
        uidl_text(dl, (UI_SPACE_W - uidl_text_w(np->status, 4.0F)) * 0.5F, 92.0F, 4.0F, np->phase == NP_FAILED ? bad : dim,
                  np->status);
        return;
    }
    const NetplayStats *st = &np->st;
    f32 x = v->ui_x1 - 78.0F, y = v->ui_y0 + 8.0F, lh = 4.5F, h = 3.2F;
    uidl_rect(dl, x - 2.0F, y - 2.0F, 78.0F, lh * 7.0F + 3.0F, ui_rgba(8, 8, 14, 180));
    if (np->watching) // a spectator (FRONTEND §3.11): no stream, confirmed ticks only
        snprintf(buf, sizeof buf, "NET  SPECTATING (%d STREAMS)", (int)np->streams);
    else
        snprintf(buf, sizeof buf, "NET  STREAM %d/%d  DELAY %d%s", (int)np->me + 1, (int)np->streams, (int)np->delay,
                 np->delay_auto ? " AUTO" : "");
    uidl_text(dl, x, y, h, text, buf);
    y += lh;
    f32 ping = 0.0F;
    for (s32 d = 0; d < np->streams; d++)
        if (d != np->me && st->ping_ms[d] > ping) ping = st->ping_ms[d];
    snprintf(buf, sizeof buf, "PING %d MS  AHEAD %+.1f", (int)(ping + 0.5F), (double)st->frames_ahead);
    uidl_text(dl, x, y, h, text, buf);
    y += lh;
    snprintf(buf, sizeof buf, "ROLLBACK DEPTH %llu  MAX %llu", (unsigned long long)st->last_depth, (unsigned long long)st->max_depth);
    uidl_text(dl, x, y, h, text, buf);
    y += lh;
    snprintf(buf, sizeof buf, "RESIM %.0f F/S  %llu TOTAL", (double)st->resim_per_sec, (unsigned long long)st->resim_ticks);
    uidl_text(dl, x, y, h, dim, buf);
    y += lh;
    snprintf(buf, sizeof buf, "ROLLBACKS %.1f/S  %llu TOTAL", (double)st->rollbacks_per_sec, (unsigned long long)st->rollbacks);
    uidl_text(dl, x, y, h, dim, buf);
    y += lh;
    u64 tick = np->s ? np->s->tick : 0;
    snprintf(buf, sizeof buf, "CONFIRMED %llu  (-%llu)", (unsigned long long)st->confirmed,
             (unsigned long long)(tick > st->confirmed ? tick - st->confirmed : 0));
    uidl_text(dl, x, y, h, dim, buf);
    y += lh;
    if (st->desynced) snprintf(buf, sizeof buf, "DESYNC AT TICK %llu (STREAM %d)", (unsigned long long)st->desync_tick, (int)st->desync_stream + 1);
    else if (np->watching) snprintf(buf, sizeof buf, "SYNC OK  %llu CHECKED", (unsigned long long)np->w.checked);
    else snprintf(buf, sizeof buf, "SYNC OK");
    uidl_text(dl, x, y, h, st->desynced ? bad : good, buf);
    // (a held session says why on the loading screen, main.c's loading_draw)
}

const char *hud_gap_reason(u8 why)
{
    switch (why) {
    case NP_GAP_LOST: return "CONNECTION LOST: NOTHING ARRIVES";
    case NP_GAP_BUSY: return "STILL CONNECTED, ITS GAME IS BUSY";
    case NP_GAP_LOADING: return "STILL CONNECTED, LOADING";
    case NP_GAP_DEAF: return "CONNECTED, BUT NOT HEARING THIS COMPUTER";
    case NP_GAP_RESUMING: return "BACK: RESUMING";
    default: return "WAITING";
    }
}

void hud_resume_countdown(u32 left_ms, u32 total_ms, UiDrawList *dl)
{
    const u32 text = ui_rgba(236, 236, 244, 255), dim = ui_rgba(160, 160, 182, 255);
    const u32 third = total_ms / 3u ? total_ms / 3u : 1u;
    const s32 n = (s32)((left_ms + third - 1u) / third);
    char buf[8];
    uidl_rect(dl, 0.0F, 0.0F, UI_SPACE_W, UI_SPACE_H, ui_rgba(0, 0, 0, 90));
    uidl_rect(dl, (UI_SPACE_W - 64.0F) * 0.5F, 52.0F, 64.0F, 64.0F, ui_rgba(12, 12, 22, 190));   // (behind the words, over a busy stage)
    const char *t = "GET READY";
    uidl_text(dl, (UI_SPACE_W - uidl_text_w(t, 6.0F)) * 0.5F, 58.0F, 6.0F, dim, t);
    snprintf(buf, sizeof buf, "%d", n < 1 ? 1 : n > 3 ? 3 : (int)n);
    const f32 frac = (f32)(left_ms % third) / (f32)third;   // (each digit shrinks a little)
    const f32 h = 30.0F + 8.0F * frac;
    uidl_text(dl, (UI_SPACE_W - uidl_text_w(buf, h)) * 0.5F, 92.0F - h * 0.5F, h, text, buf);
}

void hud_net_gap(const Netplay *np, f32 drop_hold, UiDrawList *dl)
{
    NetplayGap g;
    if (!netplay_gap(np, &g)) return;
    const u32 text = ui_rgba(236, 236, 244, 255), dim = ui_rgba(160, 160, 182, 255), warn = ui_rgba(255, 196, 90, 255);
    char buf[64];
    if (!g.waiting) {   // the countdown: 3, 2, 1, then play (frames advance only after it)
        hud_resume_countdown(g.resume_ms, NETPLAY_RESUME_MS, dl);
        return;
    }
    uidl_rect(dl, 0.0F, 0.0F, UI_SPACE_W, UI_SPACE_H, ui_rgba(0, 0, 0, 160));
    const f32 pw = 236.0F, px = (UI_SPACE_W - pw) * 0.5F;
    s32 nwho = 0;
    for (s32 k = 0; k < NET_MAX_STREAMS; k++) nwho += (g.who >> k) & 1u;
    const f32 ph = 52.0F + 6.0F * (f32)(nwho > 1 ? nwho : 1) + (g.spectating ? -6.0F : 0.0F);
    const f32 py = (UI_SPACE_H - ph) * 0.5F - 6.0F;
    uidl_rect(dl, px, py, pw, ph, ui_rgba(12, 12, 22, 235));
    uidl_border_w(dl, px, py, pw, ph, ui_rgba(90, 90, 120, 255), 0.6F);
    f32 y = py + 6.0F;
    // the title: WAITING FOR P2 (and P3)
    if (g.spectating) snprintf(buf, sizeof buf, "WAITING FOR THE PLAYERS");
    else {
        size_t at = (size_t)snprintf(buf, sizeof buf, "WAITING FOR");
        s32 k2 = 0;
        for (s32 k = 0; k < NET_MAX_STREAMS && at < sizeof buf; k++)
            if ((g.who >> k) & 1u) at += (size_t)snprintf(buf + at, sizeof buf - at, "%s P%d", k2++ ? (k2 == nwho ? " AND" : ",") : "", (int)k + 1);
    }
    uidl_text(dl, (UI_SPACE_W - uidl_text_w(buf, 8.0F)) * 0.5F, y, 8.0F, text, buf);
    y += 13.0F;
    // why, a line per player in its colour
    for (s32 k = 0; k < NET_MAX_STREAMS && !g.spectating; k++) {
        if (!((g.who >> k) & 1u)) continue;
        snprintf(buf, sizeof buf, "P%d  %s", (int)k + 1, hud_gap_reason(g.why[k]));
        const f32 w = uidl_text_w(buf, 3.6F);
        uidl_rect(dl, (UI_SPACE_W - w) * 0.5F - 4.0F, y + 0.9F, 2.0F, 2.0F, ui_player_color(k));
        uidl_text(dl, (UI_SPACE_W - w) * 0.5F, y, 3.6F, g.why[k] == NP_GAP_LOST ? warn : text, buf);
        y += 6.0F;
    }
    // the seconds so far
    snprintf(buf, sizeof buf, "%u.%u S", (unsigned)(g.waited_ms / 1000u), (unsigned)(g.waited_ms % 1000u / 100u));
    uidl_text(dl, (UI_SPACE_W - uidl_text_w(buf, 7.0F)) * 0.5F, y + 2.0F, 7.0F, text, buf);
    y += 13.0F;
    if (g.spectating) return;
    // when the room drops them, and the host's button
    snprintf(buf, sizeof buf, "DROPPED AFTER %u S WITHOUT INPUT: %u S LEFT", (unsigned)(g.drop_ms / 1000u),
             (unsigned)((g.drop_in_ms + 999u) / 1000u));
    uidl_text(dl, (UI_SPACE_W - uidl_text_w(buf, 3.0F)) * 0.5F, y, 3.0F, dim, buf);
    y += 6.0F;
    const char *act = g.can_drop ? "HOLD Y TO DROP THEM NOW" : "THE HOST CAN DROP THEM SOONER";
    if (g.can_drop && nwho == 1) {
        for (s32 k = 0; k < NET_MAX_STREAMS; k++)
            if ((g.who >> k) & 1u) snprintf(buf, sizeof buf, "HOLD Y TO DROP P%d NOW", (int)k + 1);
        act = buf;
    }
    const f32 aw = uidl_text_w(act, 3.6F), ax = (UI_SPACE_W - aw) * 0.5F;
    uidl_text(dl, ax, y, 3.6F, g.can_drop ? warn : dim, act);
    if (g.can_drop && drop_hold > 0.0F) {   // the hold's progress under the words
        const f32 f = drop_hold > 1.0F ? 1.0F : drop_hold;
        uidl_rect(dl, ax, y + 4.6F, aw, 0.8F, ui_rgba(60, 60, 80, 255));
        uidl_rect(dl, ax, y + 4.6F, aw * f, 0.8F, warn);
    }
}
