// sm_sim.c — see sm_sim.h.
#include "sm_sim.h"

#include <string.h>

#include "sm_param.h"
#include "sm_player.h"

void sim_set_pack(Sim *s, const struct SmPack *p) { s->pack = p; }

void sim_set_input_opts(Sim *s, s32 port, const SmInputOpts *o)
{
    if (port < 0 || port >= SM_MAX_PORTS) return;
    if (o) {
        s->input_opts[port] = *o;
        sm_inopts_sanitize(&s->input_opts[port]);
    } else {
        memset(&s->input_opts[port], 0, sizeof s->input_opts[port]);
    }
}

void sim_set_loadout(Sim *s, s32 port, u8 packed)
{
    if (port >= 0 && port < SM_MAX_PORTS) s->loadout[port] = packed;
}

void sim_copy_context(Sim *dst, const Sim *src)
{
    dst->pack = src->pack;
    memcpy(dst->input_opts, src->input_opts, sizeof dst->input_opts);
    memcpy(dst->loadout, src->loadout, sizeof dst->loadout);
}

u8 sm_port_loadout(const World *w, s32 port)
{
    return port >= 0 && port < SM_MAX_PORTS ? sim_ofc(w)->loadout[port] : 0;
}

const SmInputOpts *sm_port_input_opts(const World *w, s32 port)
{
    static const SmInputOpts kDefaults;
    return port >= 0 && port < SM_MAX_PORTS ? &sim_ofc(w)->input_opts[port] : &kDefaults;
}

void sim_init(Sim *s, const MatchAssets *a, u32 seed, s32 entity_cap)
{
    sm_param_init();   // (SM_PARAM_CENSUS: the parameter recorder; engine parameters are read by every game)
    s->assets = a;
    s->oracle = NULL;
    s->events.emit = NULL;
    s->events.user = NULL;
    s->entity_cap = (entity_cap > 0 && entity_cap < SM_MAX_ENTITIES) ? entity_cap : SM_MAX_ENTITIES;
    memset(s->event_seq, 0, sizeof s->event_seq);
    s->game_event_seq = 0;
    s->nwarned = 0;
    s->magic = SIM_MAGIC;
    s->view_game = 0;
    s->split_assets[0] = a;
    s->split_assets[1] = a ? a->side_b : NULL;
    s->cycle_base = a;
    s->split_side = 0;
    s->split_pads = 0;
    s->vmask = NULL;
    s->pack = NULL;
    memset(s->input_opts, 0, sizeof s->input_opts);
    memset(s->loadout, 0, sizeof s->loadout);
    s->phase = NULL;
    s->phase_user = NULL;
    world_init(&s->world, a->stage_game ? &a->stage : NULL);
    s->world.rules.seed = seed;
    if (seed) {
        s->world.rng.gameplay ^= seed;
        s->world.rng.cosmetic ^= seed * 0x9E3779B9u;
        if (!s->world.rng.gameplay) s->world.rng.gameplay = 0x12345678u;   // xorshift needs non-zero
        if (!s->world.rng.cosmetic) s->world.rng.cosmetic = 0x9E3779B9u;
    }
}

size_t sim_state_size(const Sim *s) { return offsetof(World, entities) + (size_t)s->entity_cap * sizeof(Entity); }

size_t sim_save(const Sim *s, void *buf)
{
    size_t n = sim_state_size(s);
    memcpy(buf, &s->world, n);
    return n;
}

void sim_load(Sim *s, const void *buf)
{
    memcpy(&s->world, buf, sim_state_size(s));
    if (s->world.cycle.on) sim_cycle_bind(s, NULL);   // (the stage the snapshot stands on)
    memset(s->xg_clank_mute, 0, sizeof s->xg_clank_mute);   // (cosmetic: a resim's clanks mark them again)
}

static void rules_step(World *w);

// Every game in the match holds (or releases) what it starts at GO (GameModule.match_hold).
static void games_hold(World *w, bool hold)
{
    const MatchAssets *a = world_assets(w);
    if (w->split.on) {
        // each side's own games (its fighters' and its stage's), with that side's stage in place
        Sim *s = sim_of(w);
        for (s32 side = 0; side < 2; side++) {
            split_side_as(w, side);
            const MatchAssets *sa = world_assets(w);
            for (s32 g = 1; g < SM_GAME_COUNT; g++) {
                if (!sa->games[g] || !sa->games[g]->match_hold || (!(w->split.gmask[side] >> g & 1u) && g != sa->stage_game)) continue;
                GameId was = s->view_game;
                s->view_game = (GameId)g;   // (the side stays: a stage's game may be the other side's fighters')
                sa->games[g]->match_hold(w, hold);
                s->view_game = was;
            }
        }
        split_side_as(w, 0);
        return;
    }
    for (s32 g = 1; g < SM_GAME_COUNT; g++)
        if (a->games[g] && a->games[g]->match_hold) {
            GameId was = sim_view_as(w, (GameId)g);
            a->games[g]->match_hold(w, hold);
            sim_view_as(w, was);
        }
}

// The countdown before this tick's step (sm_start.h): the narrator's call made on it, GO. True while the
// fighters' input is locked.
static void entry_step(World *w);

static bool countdown_step(World *w)
{
    if (!w->go_tick) return false;   // (no countdown in this match)
    const MatchAssets *a = world_assets(w);
    const SmCountdown *cd = sm_countdown(a->stage_game);
    // (a call may come after GO: Melee's "GO!" voice)
    for (u32 i = 0; i < cd->ncalls; i++)
        if (cd->call_tick[i] == w->tick) {
            u32 call = cd->call[i];
            sim_emit_game(w, a->stage_game, SM_EV_NARRATE, &call, 1);
        }
    if (w->game_status != SM_GS_COUNTDOWN) return false;
    entry_step(w);
    if (w->tick < w->go_tick) return true;
    w->game_status = SM_GS_PLAY;
    games_hold(w, false);
    return false;
}

// A fighter body begins its game's entrance (GameModule.entry).
static void entry_run(World *w, Entity *e)
{
    const GameModule *g = entity_game(w, e);
    if (!g || !g->entry) return;
    GameId was = sim_view_ent(w, e);
    g->entry(w, e);
    sim_view_as(w, was);
}

// The staggered entrances: the ports whose entrance begins on this tick (World.entry_tick) begin it.
static void entry_step(World *w)
{
    for (s32 p = 0; p < SM_MAX_PORTS; p++) {
        if (!w->entry_tick[p] || w->entry_tick[p] != w->tick) continue;   // (kept: the presentation's entrance camera reads it)
        for (s32 i = 0; i < w->nentities; i++) {
            Entity *e = &w->entities[i];
            if (e->kind == SM_KIND_FIGHTER && e->fighter.port == p) entry_run(w, e);
        }
    }
    split_side_as(w, 0);
}

void sim_countdown_enable(Sim *s)
{
    World *w = &s->world;
    const SmCountdown *cd = sm_countdown(s->assets->stage_game);
    // each port's entrance tick (GameModule.entry_delay of its leader: its place among the match's leaders, by port)
    s32 count = 0;
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        if (e->kind == SM_KIND_FIGHTER && e->fighter.role == SM_BODY_LEADER && e->fighter.port >= 0 && e->fighter.port < SM_MAX_PORTS) count++;
    }
    memset(w->entry_tick, 0, sizeof w->entry_tick);
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 p = e->fighter.port;
        if (e->kind != SM_KIND_FIGHTER || e->fighter.role != SM_BODY_LEADER || p < 0 || p >= SM_MAX_PORTS) continue;
        const GameModule *g = entity_game(w, e);
        if (!g || !g->entry || !g->entry_delay) continue;
        s32 order = 0;
        for (s32 j = 0; j < w->nentities; j++) {
            const Entity *o = &w->entities[j];
            if (o->kind == SM_KIND_FIGHTER && o->fighter.role == SM_BODY_LEADER && o->fighter.port >= 0 && o->fighter.port < p) order++;
        }
        GameId was = sim_view_ent(w, e);
        u32 d = g->entry_delay(w, e, order, count);
        sim_view_as(w, was);
        if (d) w->entry_tick[p] = w->tick + d;
    }
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_FIGHTER) continue;   // (a dormant form waits its turn: it enters when swapped in)
        s32 p = e->fighter.port;
        if (p >= 0 && p < SM_MAX_PORTS && w->entry_tick[p]) continue;   // (its port's turn comes later: entry_step)
        entry_run(w, e);
    }
    split_side_as(w, 0);
    games_hold(w, true);
    w->game_status = SM_GS_COUNTDOWN;
    w->go_tick = w->tick + cd->go;
}

// The Subspace Army mode (MatchRules.pve): Brawl's wave logic after the tick's step, while play is on (not the countdown).
static void pve_step(World *w)
{
    if (!w->rules.pve || sm_counting_down(w)) return;
    const MatchAssets *a = world_assets(w);
    const GameModule *g = a->games[SM_GAME_BRAWL];
    if (!g || !g->pve_step) return;
    GameId was = sim_view_as(w, SM_GAME_BRAWL);
    g->pve_step(w);
    sim_view_as(w, was);
}

void sim_step(Sim *s, const InputRaw *inputs)
{
    World *w = &s->world;
    bool locked = countdown_step(w);
    if (inputs || locked) {
        static const InputRaw neutral;
        for (s32 i = 0; i < w->nentities; i++) {
            Entity *e = &w->entities[i];
            if (e->kind == SM_KIND_FIGHTER && e->fighter.port >= 0 && e->fighter.port < SM_MAX_PORTS &&
                e->fighter.role != SM_BODY_PARTNER)
                e->input.raw = locked || !inputs ? neutral : inputs[e->fighter.port];
        }
    }
    players_follow_step(w);
    world_step(w);
    if (w->rules.enabled) rules_step(w);
    s->split_pads = 0;
    split_step(w);
    hybrid_step(w);
    beat_step(w);
    vmask_step(w);
    pve_step(w);
    cycle_step(w);
}

// Each port's pad as its fighters take it this tick: the lane's (neutral while the countdown holds them, or past n), through the
// port's input delay line when it has one (World.indelay, SmInputOpts.delay). Every game's fighters read their pads through
// here (GameModule.input_from_pad), so the delay is one place for all five, and each game's own buffer works on the
// delayed stream as it would on the hardware's. Menus, cursors and pause never come here.
static void port_pads(Sim *s, const SmPad *pads, s32 n, bool locked, SmPad out[SM_MAX_PORTS])
{
    InputDelayState *d = &s->world.indelay;
    const u32 at = d->n % SM_INOPT_DELAY_MAX;
    for (s32 p = 0; p < SM_MAX_PORTS; p++) {
        SmPad live;
        if (!locked && p < n) live = pads[p];
        else memset(&live, 0, sizeof live);
        const u32 lag = s->input_opts[p].delay;
        if (lag && lag <= SM_INOPT_DELAY_MAX) {
            const u32 from = (d->n + SM_INOPT_DELAY_MAX - lag) % SM_INOPT_DELAY_MAX;   // (lag ticks ago; lag == MAX: this slot, read first)
            out[p] = d->ring[p][from];
            d->ring[p][at] = live;
        } else {
            out[p] = live;
        }
    }
    d->n++;
}

void sim_step_pads(Sim *s, const SmPad *pads, s32 n)
{
    World *w = &s->world;
    bool locked = countdown_step(w);
    SmPad pad[SM_MAX_PORTS];
    port_pads(s, pads, n, locked, pad);
    static const SmPad neutral;
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *e = &w->entities[i];
        const GameModule *g = entity_game(w, e);
        if (e->kind != SM_KIND_FIGHTER || !g->input_from_pad || e->fighter.role == SM_BODY_PARTNER) continue;
        s32 port = e->fighter.port;
        g->input_from_pad(port >= 0 && port < SM_MAX_PORTS ? &pad[port] : &neutral, sm_port_input_opts(w, port), &e->input.raw);
    }
    if (w->split.on || w->beat.on) {   // (a body waking at the tick's end takes its port's pad at once: split_swap_to)
        s->split_pads = 0;
        for (s32 p = 0; p < SM_MAX_PORTS; p++) {
            s->split_pad[p] = pad[p];
            s->split_pads |= (u8)(1u << p);
        }
    }
    players_follow_step(w);
    world_step(w);
    if (w->rules.enabled) rules_step(w);
    split_step(w);
    hybrid_step(w);
    beat_step(w);
    vmask_step(w);
    pve_step(w);
    cycle_step(w);
}

u64 sim_checksum(const Sim *s) { return sm_hash64(&s->world, sim_state_size(s), 0x57524C44ull); }

// --- match flow ------------------------------------------------------------------------------------

static Vec3 stage_point(const Stage *st, s32 kind, s32 index, bool any_index)
{
    for (s32 i = 0; st && i < st->npoints; i++)
        if (st->points[i].kind == kind && (any_index || st->points[i].index == index)) return st->points[i].pos;
    if (!st) return v3(0.0F, 0.0F, 0.0F);
    // No such point: spread along the collision extent, above it.
    f32 wd = st->bounds.right - st->bounds.left;
    return v3(st->bounds.left + wd * (0.2F + 0.2F * (f32)(index & 3)), st->bounds.top, 0.0F);
}

static s32 facing_centre(Vec3 p) { return p.x > 0.0F ? -1 : 1; }

s32 sim_char_for(const MatchAssets *a, GameId game, s32 kind)
{
    for (u32 i = 0; i < a->nchars; i++)
        if (a->chars[i] && a->chars[i]->game == game && a->chars[i]->kind == kind) return (s32)i;
    return -1;
}

// The start point of slot i (GameModule.start_point of the stage's game; by default its port's), in game `view`'s units.
static Vec3 start_at(Sim *s, const SimSlot *slots, s32 n, s32 i, GameId view)
{
    World *w = &s->world;
    const GameModule *sg = s->assets->stage_game < SM_GAME_COUNT ? s->assets->games[s->assets->stage_game] : NULL;
    s32 index = slots[i].port;
    if (sg && sg->start_point) {
        s32 order = 0;
        for (s32 j = 0; j < n; j++) order += slots[j].port < slots[i].port;
        index = sg->start_point(w, order, n, slots[i].port);
    }
    GameId was = sim_view_as(w, view);
    Vec3 p = stage_point(world_stage(w), SM_POINT_SPAWN, index, false);
    // 1P's fights with allies (the player's loadout 0xC0): the starting places in the original's order, left to right.
    // Mario Bros (ports: you, Mario, Luigi, ally): ally, you, Mario, Luigi. Giant DK (you, GDK, two allies): you, the
    // allies, GDK.
    if (n == 4 && (s->loadout[0] & 0xF0) == 0xC0) {
        static const u8 kMario[4] = { 1, 2, 3, 0 }, kKong[4] = { 0, 3, 1, 2 };   // a port's place from the left
        const u8 want = ((s->loadout[1] & 0xF0) == 0xB0 ? kMario : kKong)[slots[i].port & 3];
        f32 x[4];
        for (s32 k = 0; k < 4; k++) x[k] = stage_point(world_stage(w), SM_POINT_SPAWN, k, false).x;
        for (s32 k = 0; k < 4; k++) {
            s32 left = 0;
            for (s32 j = 0; j < 4; j++) left += x[j] < x[k] || (x[j] == x[k] && j < k);
            if (left == want) p = stage_point(world_stage(w), SM_POINT_SPAWN, k, false);
        }
    }
    sim_view_as(w, was);
    return p;
}

bool sim_start_match(Sim *s, const SimSlot *slots, s32 n)
{
    World *w = &s->world;
    const GameModule *sg = s->assets->stage_game < SM_GAME_COUNT ? s->assets->games[s->assets->stage_game] : NULL;
    for (s32 i = 0; i < n; i++) {
        const CharData *c = world_char(w, slots[i].chr);
        const GameModule *g = c ? s->assets->games[c->game] : NULL;
        if (!g || !g->spawn) return false;
        // the start point in the fighter's units (its game's view of the stage), facing by the stage game's rule
        Vec3 p = start_at(s, slots, n, i, c->game);
        s32 lr = facing_centre(p);
        if (sg && sg->start_lr && n >= 2 && n <= SM_MAX_PORTS) {   // (a lone fighter, a test's: toward the centre)
            Vec3 at = start_at(s, slots, n, i, s->assets->stage_game), rivals[SM_MAX_PORTS];
            s32 nr = 0;
            for (s32 j = 0; j < n; j++)
                if (j != i) rivals[nr++] = start_at(s, slots, n, j, s->assets->stage_game);
            GameId was = sim_view_as(w, s->assets->stage_game);
            lr = sg->start_lr(w, at, rivals, nr);
            sim_view_as(w, was);
        }
        GameId was = sim_view_as(w, c->game);
        Entity *e = g->spawn(w, slots[i].chr, slots[i].port, p, lr);
        sim_view_as(w, was);
        if (!e) return false;
        player_add_body(w, e, SM_BODY_LEADER);
        // The player's other bodies, right after its first (the game creates a player's fighters
        // together: Nana after Popo, the sleeping Zelda after Sheik).
        SmBodySpec b[SM_PLAYER_BODIES];
        u32 nb = g->bodies ? g->bodies(c->kind, b, SM_PLAYER_BODIES - 1) : 0;
        for (u32 k = 0; k < nb; k++) {
            s32 chr = sim_char_for(s->assets, c->game, b[k].kind);
            if (chr >= 0 && !sim_add_body(s, slots[i].port, (CharId)chr, (SmBodyRole)b[k].role)) return false;
        }
    }
    return true;
}

Entity *sim_add_body(Sim *s, s32 port, CharId chr, SmBodyRole role)
{
    World *w = &s->world;
    Entity *lead = player_active(w, port);
    const CharData *c = world_char(w, chr);
    const GameModule *g = c ? s->assets->games[c->game] : NULL;
    if (!lead || !g || !g->spawn) return NULL;
    Vec3 p = lead->posture.pos;
    s32 facing = lead->posture.facing;
    // A partner stands match.partner.behind (10) canonical units behind its leader (Melee's Nana: her
    // ftIceClimberAttributes.xC4 as Fighter.x40, fighter.c:Fighter_UnkInitReset_80067C98).
    if (role == SM_BODY_PARTNER && !g->partner_on_lead) p.x -= (f32)facing * sm_param_f(SM_P_PARTNER_BEHIND, SM_PARAM_COMMON, w->tick) / (g->unit_scale > 0.0F ? g->unit_scale : 1.0F);
    GameId was = sim_view_as(w, c->game);
    Entity *e = g->spawn(w, chr, port, p, facing);
    sim_view_as(w, was);
    if (!e) return NULL;
    if (player_add_body(w, e, role) < 0) {
        world_despawn(w, e);
        return NULL;
    }
    if (role == SM_BODY_FORM || role == SM_BODY_DONOR) e->kind = SM_KIND_DORMANT;
    return e;
}

Entity *sim_add_partner(Sim *s, s32 port)
{
    World *w = &s->world;
    if (player_partner(w, port)) return NULL;
    for (s32 i = 0; i < w->players[port].n; i++) {
        const Entity *b = player_body_c(w, port, i);
        if (b && b->fighter.role == SM_BODY_PARTNER) return NULL;   // one asleep counts too
    }
    const Entity *lead = player_active(w, port);
    return lead ? sim_add_body(s, port, lead->fighter.chr, SM_BODY_PARTNER) : NULL;
}

void sim_rules_enable(Sim *s, s32 stocks)
{
    MatchRules *r = &s->world.rules;
    MatchRules keep = *r;   // the rules set before the stock rules: tiebreak, seed, the cross-game rules
    memset(r, 0, sizeof *r);
    r->enabled = 1;
    r->tiebreak = keep.tiebreak;
    r->seed = keep.seed;
    r->xg_hitlag = keep.xg_hitlag;
    r->xg_ledge_trump = keep.xg_ledge_trump;
    r->xg_size = keep.xg_size;
    r->xg_grab_priority = keep.xg_grab_priority;
    r->xg_loopback = keep.xg_loopback;
    r->no_trips = keep.no_trips;
    r->items = keep.items;
    r->wide = keep.wide;
    r->lap = keep.lap;
    for (s32 p = 0; p < SM_MAX_PORTS; p++) r->stocks[p] = (s8)stocks;
}

void sim_set_tiebreak(Sim *s, u8 tiebreak, u32 seed)
{
    s->world.rules.tiebreak = tiebreak;
    s->world.rules.seed = seed;
}

// An out player's dormant body (a split's twin, a partner put away) leaves with its articles: its game's KO, which takes them down
// (Brawl Zero Suit Samus's Paralyzer, held at her hip for the whole stock), happened to the other body, and an article of a body no game
// simulates any more sat where it was for good (FUZZ.md §11: obj_orphan / obj_stuck / obj_long_lived of article kind 98 at (0, 0)).
static void out_with_articles(World *w, Entity *o)
{
    const EntityHandle h = entity_handle(w, o);
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *a = &w->entities[i];
        if (a->kind == SM_KIND_ARTICLE && a->link.owner == h) a->kind = SM_KIND_NONE;
    }
}

static void rules_step(World *w)
{
    MatchRules *r = &w->rules;
    if (!world_stage(w) || r->lap) return;   // (the victory lap: the result is latched, nobody is KO'd)
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *e = &w->entities[i];
        s32 port = e->fighter.port;
        if (e->kind != SM_KIND_FIGHTER || port < 0 || port >= SM_MAX_PORTS) continue;
        if (port == SM_MAX_PORTS - 1 && w->players[port].n == 0) continue;   // a boss (no player owns its port): no stocks, no blast-zone KO
        // the blast zone and the respawn point in the fighter's units (its game's view of the stage),
        // and its game's hooks see that view
        sim_view_ent(w, e);
        const Stage *st = world_stage(w);
        Vec3 p = e->posture.pos;
        const GameModule *gm = entity_game(w, e);
        bool active = player_is_active(w, e);
        if (active && r->out[port]) continue;   // (out, kept in its game's last-stock flow: GameModule.last_stock_ending)
        bool inside = (gm && gm->ko_own) || (p.x >= st->blast.left && p.x <= st->blast.right && p.y >= st->blast.bottom &&
                                              (p.y <= st->blast.top || (gm && gm->ko_top_own)));
        if (!active) {
            // A partner's KO costs no stock (ARCHITECTURE §2.9): it leaves play (the game's own KO check
            // or the blast zone; a game's KO flow, once it has one, is left to the leader's respawn below)
            // until its leader's next stock. A game that runs its partners' KOs itself takes them there
            // (Melee: Nana sleeps until Popo's next stock), and a companion's game brings it back itself.
            if (e->fighter.role == SM_BODY_COMPANION || (gm && gm->own_bodies)) continue;
            // (taken down with its leader, below: it comes back with it through the game's own flow)
            const Entity *lead = player_active_c(w, port);
            const GameModule *lg = lead ? entity_game(w, lead) : NULL;
            if (lead && lead->kind == SM_KIND_FIGHTER && ((lg->reviving && lg->reviving(w, lead)) || (lg->ko && lg->ko(w, lead)))) continue;
            if (inside && !(gm && gm->ko && gm->ko(w, e)) && !(gm && gm->reviving && gm->reviving(w, e))) continue;
            e->kind = SM_KIND_DORMANT;
            sim_rules_body_ko(w, e);
            continue;
        }
        if (gm && gm->reviving && gm->reviving(w, e)) continue;
        if (inside && !(gm && gm->ko && gm->ko(w, e))) continue;
        r->kos[port]++;
        if (--r->stocks[port] <= 0) {
            r->stocks[port] = 0;
            r->out[port] = 1;
            // out: no game hook simulates it any more, nor its other bodies; a game whose last stock has its own
            // flow keeps the body in it (GameModule.last_stock_ending)
            if (!(gm && gm->last_stock_ending)) e->kind = SM_KIND_NONE;
            for (s32 b = 0; b < w->players[port].n; b++) {
                Entity *o = player_body(w, port, b);
                if (!o || o == e) continue;
                if (o->kind == SM_KIND_DORMANT) out_with_articles(w, o);
                o->kind = SM_KIND_NONE;
            }
            continue;
        }
        const GameModule *g = entity_game(w, e);
        if (!g->respawn) continue;
        bool has_respawn = false;
        for (s32 k = 0; k < st->npoints; k++) has_respawn |= st->points[k].kind == SM_POINT_RESPAWN;
        Vec3 at = has_respawn ? stage_point(st, SM_POINT_RESPAWN, 0, true) : stage_point(st, SM_POINT_SPAWN, port, false);
        g->respawn(w, e, at, facing_centre(at));
        // Partners put away by the generic rule above come back with the leader's new stock, and one still
        // in play goes down with its leader (Brawl's and Ultimate's Nana: both come back on the platform).
        // A game that runs its partners' KOs itself has done both in its respawn (Melee).
        for (s32 b = 0; b < w->players[port].n; b++) {
            Entity *o = player_body(w, port, b);
            if (!o || o == e || (o->kind != SM_KIND_DORMANT && o->kind != SM_KIND_FIGHTER) || o->fighter.role != SM_BODY_PARTNER) continue;
            const GameModule *og = entity_game(w, o);
            if (!og->respawn || og->own_bodies || (o->kind == SM_KIND_FIGHTER && og->reviving && og->reviving(w, o))) continue;
            o->kind = SM_KIND_FIGHTER;
            Vec3 oat = at;
            oat.x -= (f32)facing_centre(at) * sm_param_f(SM_P_PARTNER_BEHIND, SM_PARAM_COMMON, w->tick) / (og->unit_scale > 0.0F ? og->unit_scale : 1.0F);
            og->respawn(w, o, oat, facing_centre(at));
        }
    }
    sim_view_as(w, 0);
    split_side_as(w, 0);
}

void sim_rules_body_ko(World *w, const Entity *e)
{
    s32 port = e->fighter.port;
    if (w->rules.enabled && port >= 0 && port < SM_MAX_PORTS) w->rules.body_kos[port]++;
}

static inline Vec2 v2(f32 x, f32 y) { return (Vec2){ x, y }; }

// --- step-context services ------------------------------------------------------------------------

Stage world_stage_view_for(const World *w, GameId game)
{
    const MatchAssets *a = world_assets(w);
    const StageView *sv = world_view_for(w, game);
    Stage v = sv ? sv->stage : a->stage;
    if (!sv || sv->k == 1.0F) {
        v.objects = (StageObject *)w->stage.obj;
        return v;
    }
    // the objects' state in this game's units: translations and speeds scaled (the linear part is unitless)
    Sim *s = (Sim *)sim_ofc(w);
    s32 n = w->stage.nobjects < SM_MAX_STAGE_OBJECTS ? w->stage.nobjects : SM_MAX_STAGE_OBJECTS;
    if (n < v.nobjects) n = v.nobjects < SM_MAX_STAGE_OBJECTS ? v.nobjects : SM_MAX_STAGE_OBJECTS;
    for (s32 i = 0; i < n; i++) {
        StageObject o = w->stage.obj[i];
        o.offset = v2(o.offset.x * sv->k, o.offset.y * sv->k);
        o.vel = v2(o.vel.x * sv->k, o.vel.y * sv->k);
        s->view_obj[i] = o;
    }
    // the runtime pieces' objects likewise (sm_piece.h): only the slots in use move off their stored state
    for (s32 i = SM_PIECE_OBJ0; i < SM_STAGE_OBJ_CAP; i++) {
        StageObject o = w->stage.obj[i];
        if (!(o.flags & SM_OBJ_OFF)) {
            o.offset = v2(o.offset.x * sv->k, o.offset.y * sv->k);
            o.vel = v2(o.vel.x * sv->k, o.vel.y * sv->k);
        }
        s->view_obj[i] = o;
    }
    v.objects = s->view_obj;
    return v;
}

void sim_emit(World *w, const Entity *e, u32 kind, const u32 *args, u32 nargs)
{
    Sim *s = sim_of(w);
    if (!s->events.emit) return;
    SimEvent ev;
    memset(&ev, 0, sizeof ev);
    s32 i = e ? entity_index(w, e) : -1;
    ev.tick = w->tick;
    ev.entity = i;
    ev.seq = (i >= 0 && i < SM_MAX_ENTITIES) ? s->event_seq[i]++ : 0;
    ev.game = e ? e->game : 0;
    if (s->emit_as && (GameId)(s->emit_as - 1) != ev.game) {
        // another game's sound for this entity (a cross-game hit routed to the stage's game): it isn't the entity's own, so
        // no owner (its game's adapter would read the entity as one of its own); the key stays unique per entity and tick
        ev.game = (GameId)(s->emit_as - 1);
        ev.entity = -1;
        ev.seq = 0x40000000u | (u32)(i & 0x3FF) << 20 | (ev.seq & 0xFFFFFu);
    }
    ev.kind = kind;
    ev.nargs = nargs < SM_EVENT_ARGS ? nargs : SM_EVENT_ARGS;
    if (args) memcpy(ev.args, args, sizeof(u32) * ev.nargs);
    s->events.emit(s->events.user, &ev);
}

void sim_emit_game(World *w, GameId game, u32 kind, const u32 *args, u32 nargs)
{
    Sim *s = sim_of(w);
    if (!s->events.emit) return;
    SimEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.tick = w->tick;
    ev.entity = -1;
    ev.seq = 0x20000000u | (s->game_event_seq++ & 0xFFFFFFFu);   // (two of the stage's sounds in one tick are two events)
    ev.game = game;
    ev.kind = kind;
    ev.nargs = nargs < SM_EVENT_ARGS ? nargs : SM_EVENT_ARGS;
    if (args) memcpy(ev.args, args, sizeof(u32) * ev.nargs);
    s->events.emit(s->events.user, &ev);
}

bool sim_warn_once(World *w, u32 key)
{
    Sim *s = sim_of(w);
    for (u32 i = 0; i < s->nwarned; i++)
        if (s->warned[i] == key) return false;
    if (s->nwarned < SIM_WARN_SLOTS) s->warned[s->nwarned++] = key;
    return true;
}
