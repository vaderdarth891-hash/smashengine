// cpu.c — see cpu.h. Sim code: a pure function of the World, the seed, the tick, the port, the level and the brain.
#include "cpu.h"

#include <string.h>

#include "sm_player.h"
#include "sm_sim.h"

enum {
    CPU_PLAN_IDLE, CPU_PLAN_WALK, CPU_PLAN_DASH, CPU_PLAN_RETREAT, CPU_PLAN_JUMP, CPU_PLAN_TURN, CPU_PLAN_DROP,
    CPU_PLAN_JAB, CPU_PLAN_FTILT, CPU_PLAN_UTILT, CPU_PLAN_DTILT, CPU_PLAN_FSMASH, CPU_PLAN_USMASH, CPU_PLAN_DSMASH,
    CPU_PLAN_GRAB, CPU_PLAN_SHIELD, CPU_PLAN_NSPECIAL, CPU_PLAN_SSPECIAL,
    CPU_PLAN_FAIR, CPU_PLAN_NAIR, CPU_PLAN_UAIR, CPU_PLAN_DAIR,
};

// Per level (index level - 1). Draws are bytes (0..255): a draw under the level's value passes.
static const u8 kReact[9] = { 40, 30, 24, 18, 14, 11, 8, 6, 4 };          // ticks between decisions (plus up to half again)
static const u8 kAggro[9] = { 50, 80, 110, 140, 165, 190, 210, 230, 245 }; // a decision engages (else idles or wanders)
static const u8 kAim[9] = { 50, 85, 120, 150, 180, 200, 220, 238, 250 };   // the attack fits the range and height
static const u8 kGuard[9] = { 0, 12, 30, 55, 85, 115, 150, 190, 225 };     // shields a live hitbox nearby
static const u8 kRecover[9] = { 0, 0, 1, 1, 2, 2, 3, 3, 3 };              // 0 drift, 1 jump, 2 + up special, 3 timed

#define CPU_REACH 14.0F   // canonical units: in reach of a grounded attack (bot.c's fight uses the same)

static u32 mix(u32 h)
{
    h ^= h >> 16, h *= 0x85EBCA6Bu, h ^= h >> 13, h *= 0xC2B2AE35u, h ^= h >> 16;
    return h;
}

static f32 absf(f32 v) { return v < 0.0F ? -v : v; }

// A fighter's position in canonical units (a mixed match: each game's own units times its scale).
static void canon(const World *w, const Entity *e, f32 *x, f32 *y)
{
    f32 k = sm_game_scale(world_assets(w), e->game, w->rules.xg_size);
    *x = e->posture.pos.x * k, *y = e->posture.pos.y * k;
}

// A wall line beside the body: one whose height overlaps the body's shape, within reach of either side at the height of
// the shape's nearest point (its own game's view of the stage, as it is this frame)
static bool wall_near(const World *w, const Entity *e)
{
    if (!world_assets(w)->stage_game) return false;
    const Stage st = world_stage_view_for(w, (GameId)e->game);
    const Diamond *d = &e->coll.diamond;
    const f32 b0 = e->posture.pos.y + d->bottom, b1 = e->posture.pos.y + d->top;
    const f32 reach = (absf(d->left) > absf(d->right) ? absf(d->left) : absf(d->right)) + 2.0F;
    for (s32 l = 0; l < st.nlines; l++) {
        if (st.lines[l].kind != SM_LINE_LWALL && st.lines[l].kind != SM_LINE_RWALL) continue;
        for (s32 i = 0; i < stage_line_nsegs(&st, l); i++) {
            const Vec2 a = stage_line_vert(&st, l, i), c = stage_line_vert(&st, l, i + 1);
            const f32 lo = a.y < c.y ? a.y : c.y, hi = a.y < c.y ? c.y : a.y;
            if (hi <= lo || b1 < lo || b0 > hi) continue;
            const f32 y = b0 > lo ? (b0 < hi ? b0 : hi) : lo;   // (the segment's height nearest the body's bottom inside both)
            const f32 x = a.x + (c.x - a.x) * (y - a.y) / (c.y - a.y);
            if (absf(x - e->posture.pos.x) <= reach) return true;
        }
    }
    return false;
}

static bool live_hitbox(const Entity *e)
{
    for (s32 i = 0; i < SM_HITBOXES; i++)
        if (e->hit.hb[i].state != SM_HB_OFF) return true;
    return false;
}

void cpu_reset(CpuBrain *b)
{
    memset(b, 0, sizeof *b);
    b->dir = 1;
}

// A new plan from the situation (b->left ticks long).
static void decide(CpuBrain *b, s32 L, u32 h, const Entity *me, const Entity *them, f32 dx, f32 dy, bool near_edge, s32 outward)
{
    const u8 r0 = (u8)h, r1 = (u8)(h >> 8), r2 = (u8)(h >> 16), r3 = (u8)(h >> 24);
    const f32 adx = absf(dx);
    const s8 toward = dx >= 0.0F ? 1 : -1;
    const bool air = me->situation == SM_AIR, facing = (dx >= 0.0F) == (me->posture.facing > 0);
    b->left = (u8)(kReact[L] + r3 % (kReact[L] / 2u + 1u));
    b->age = 0;
    b->dir = toward;
    b->seq++;
    if (!them) {   // nobody to fight: stand, or wander a little
        b->plan = r0 < 60 ? CPU_PLAN_WALK : CPU_PLAN_IDLE;
        b->dir = (r1 & 1u) ? 1 : -1;
        if (near_edge && b->dir == outward) b->dir = (s8)-b->dir;
        return;
    }
    // a live hitbox close by: shield it (from level 2), for a moment
    if (!air && adx < 30.0F && live_hitbox(them) && r0 < kGuard[L]) {
        b->plan = CPU_PLAN_SHIELD;
        b->left = (u8)(8 + r1 % 12u);
        return;
    }
    // not engaging: stand, or (low levels) wander
    if (r1 >= kAggro[L]) {
        b->plan = r2 < 90 ? CPU_PLAN_WALK : CPU_PLAN_IDLE;
        b->dir = (r2 & 1u) ? 1 : -1;
        if (near_edge && b->dir == outward) b->dir = (s8)-b->dir;
        return;
    }
    const bool aim = r2 < kAim[L];
    if (adx > CPU_REACH || dy > 22.0F || dy < -22.0F) {
        // from a distance (level 3 up): a neutral special now and then (projectiles), else close in
        if (L >= 2 && !air && adx > 35.0F && dy < 12.0F && dy > -12.0F && r0 < 40) {
            b->plan = facing ? CPU_PLAN_NSPECIAL : CPU_PLAN_TURN;
            b->left = facing ? (u8)20 : (u8)3;
            return;
        }
        if (L >= 4 && !air && adx > 22.0F && adx < 45.0F && dy < 10.0F && dy > -10.0F && r0 < 22) {   // a side special in
            b->plan = CPU_PLAN_SSPECIAL;
            b->left = 24;
            return;
        }
        // above on a platform close by: jump to it; below: a tap down drops through
        if (!air && adx < 35.0F && dy > 22.0F) {
            b->plan = CPU_PLAN_JUMP;
            b->left = 14;
            return;
        }
        if (!air && adx < 35.0F && dy < -22.0F && r0 < 128) {
            b->plan = CPU_PLAN_DROP;
            b->left = 10;
            return;
        }
        if (air && adx < CPU_REACH * 1.6F && dy < 30.0F && dy > -30.0F && aim) {   // an aerial on the way
            b->plan = dy > 8.0F ? CPU_PLAN_UAIR : dy < -8.0F ? CPU_PLAN_DAIR : facing ? CPU_PLAN_FAIR : CPU_PLAN_NAIR;
            b->left = 18;
            return;
        }
        b->plan = L >= 4 && adx > 30.0F ? CPU_PLAN_DASH : CPU_PLAN_WALK;
        if (L >= 6 && adx < 22.0F && r0 < 50) b->plan = CPU_PLAN_RETREAT, b->dir = (s8)-toward, b->left = (u8)(b->left / 2u + 4u);
        if (b->plan == CPU_PLAN_RETREAT && near_edge && b->dir == outward) b->plan = CPU_PLAN_IDLE;
        return;
    }
    // in reach
    if (air) {
        b->plan = !aim ? (CPU_PLAN_FAIR + r0 % 4u) : dy > 6.0F ? CPU_PLAN_UAIR : dy < -6.0F ? CPU_PLAN_DAIR : facing ? CPU_PLAN_FAIR : CPU_PLAN_NAIR;
        b->left = 18;
        return;
    }
    if (aim && !facing) {   // turn round first (a slight tilt toward them), then decide again
        b->plan = CPU_PLAN_TURN;
        b->left = 3;
        return;
    }
    static const u8 kAny[] = { CPU_PLAN_JAB, CPU_PLAN_FTILT, CPU_PLAN_UTILT, CPU_PLAN_DTILT, CPU_PLAN_FSMASH, CPU_PLAN_USMASH, CPU_PLAN_DSMASH, CPU_PLAN_GRAB };
    if (!aim) b->plan = kAny[r0 % (u32)sizeof kAny];
    else if (dy > 10.0F) b->plan = r0 < 128 ? CPU_PLAN_USMASH : CPU_PLAN_UTILT;               // above
    else if (adx < 7.0F) b->plan = r0 < 70 ? CPU_PLAN_GRAB : r0 < 150 ? CPU_PLAN_JAB : r0 < 200 ? CPU_PLAN_DTILT : CPU_PLAN_DSMASH;
    else b->plan = r0 < 90 ? CPU_PLAN_FTILT : r0 < 170 ? CPU_PLAN_FSMASH : r0 < 215 ? CPU_PLAN_JAB : CPU_PLAN_GRAB;
    // the move's length: its press, then its end lag (a new press before then is lost or buffered)
    switch (b->plan) {
    case CPU_PLAN_JAB: b->left = (u8)(10 + kReact[L] / 2u); break;
    case CPU_PLAN_GRAB: b->left = 40; break;   // (a grab, then a throw toward the stage's middle)
    case CPU_PLAN_FSMASH: case CPU_PLAN_USMASH: case CPU_PLAN_DSMASH: b->left = (u8)(30 + r1 % 16u); break;
    default: b->left = (u8)(22 + r1 % 10u); break;
    }
}

// The pad a plan plays at its age. Presses are edges: a button goes down on one tick and up a few later.
static void play(const CpuBrain *b, const Entity *me, bool grab_r, s8 to_mid, PadFrame *f)
{
    const u8 a = b->age;
    const s8 d = b->dir;
    switch (b->plan) {
    case CPU_PLAN_IDLE: break;
    case CPU_PLAN_WALK: f->sx = (s8)(d * 70); break;
    case CPU_PLAN_DASH: f->sx = (s8)(d * 127); break;
    case CPU_PLAN_RETREAT: f->sx = (s8)(d * 127); break;
    case CPU_PLAN_TURN: f->sx = (s8)(d * 45); break;
    case CPU_PLAN_DROP: if (a >= 1 && a < 3) f->sy = -127; break;   // (a tap down drops through a platform)
    case CPU_PLAN_JUMP:
        if (a < 3) f->buttons = PAD_X;
        if (a == 8 && me->situation == SM_AIR) f->buttons = PAD_X;   // (a double jump on the way: off a frame before)
        f->sx = (s8)(d * 50);
        break;
    case CPU_PLAN_JAB:
        if (a < 2 || (a >= 6 && a < 8)) f->buttons = PAD_A;
        break;
    case CPU_PLAN_FTILT:
        f->sx = (s8)(d * 60);
        if (a >= 1 && a < 3) f->buttons = PAD_A;
        break;
    case CPU_PLAN_UTILT:
        f->sy = 60;
        if (a >= 1 && a < 3) f->buttons = PAD_A;
        break;
    case CPU_PLAN_DTILT:
        f->sy = -60;
        if (a >= 2 && a < 4) f->buttons = PAD_A;
        break;
    // a smash: the stick snapped (from neutral, the tick before) with A
    case CPU_PLAN_FSMASH: if (a >= 1 && a < 4) f->sx = (s8)(d * 127), f->buttons = PAD_A; break;
    case CPU_PLAN_USMASH: if (a >= 1 && a < 4) f->sy = 127, f->buttons = PAD_A; break;
    case CPU_PLAN_DSMASH: if (a >= 1 && a < 4) f->sy = -127, f->buttons = PAD_A; break;
    case CPU_PLAN_GRAB:
        if (a < 2) f->buttons = grab_r ? PAD_R : PAD_Z;   // (the grab: Z, but R for SSB64 in its classic N64 layout)
        else if (a >= 14 && a < 24) f->sx = (s8)(to_mid * 127);         // the throw (held: toward the middle)
        break;
    case CPU_PLAN_SHIELD: f->buttons = PAD_L, f->l = 255; break;
    case CPU_PLAN_NSPECIAL: if (a < 2) f->buttons = PAD_B; break;
    case CPU_PLAN_SSPECIAL:
        f->sx = (s8)(d * 127);
        if (a < 2) f->buttons = PAD_B;
        break;
    case CPU_PLAN_FAIR: f->sx = (s8)(d * 100); if (a < 2) f->buttons = PAD_A; break;
    case CPU_PLAN_NAIR: if (a < 2) f->buttons = PAD_A; break;
    case CPU_PLAN_UAIR: f->sy = 100; if (a < 2) f->buttons = PAD_A; break;
    case CPU_PLAN_DAIR: f->sy = -100; if (a < 2) f->buttons = PAD_A; break;
    }
}

PadFrame cpu_think(const World *w, u32 seed, s32 port, s32 level, CpuBrain *b)
{
    PadFrame f;
    memset(&f, 0, sizeof f);
    const s32 L = (level < CSS_CPU_LEVEL_MIN ? CSS_CPU_LEVEL_MIN : level > CSS_CPU_LEVEL_MAX ? CSS_CPU_LEVEL_MAX : level) - 1;
    const Entity *me = player_active_c(w, port);
    if (!me || me->kind != SM_KIND_FIGHTER || port >= SM_MAX_PORTS || w->rules.out[port]) {
        u16 seq = b->seq;
        cpu_reset(b);
        b->seq = seq;
        return f;
    }
    const MatchAssets *as = world_assets(w);
    f32 mx, my;
    canon(w, me, &mx, &my);
    // the nearest other player in play
    const Entity *them = NULL;
    f32 best = 1e30F, tx = 0.0F, ty = 0.0F;
    for (s32 q = 0; q < SM_MAX_PORTS && q < SESSION_MAX_PLAYERS; q++) {
        if (q == port || w->rules.out[q]) continue;
        const u8 mine = sm_port_loadout(w, port) & 0xF0, theirs = sm_port_loadout(w, q) & 0xF0;
        if ((mine == 0xE0 || mine == 0xD0) && (theirs == 0xE0 || theirs == 0xD0)) continue;
        if (mine == 0xA0 && theirs == 0xA0) continue;   // (a 1P enemy team: ssb64_1p_team)
        if ((mine == 0xC0 || mine == 0xB0) && theirs == mine) continue;                        // (a 1P side: ssb64_friends)
        const Entity *e = player_active_c(w, q);
        if (!e || e->kind != SM_KIND_FIGHTER) continue;
        f32 ex, ey;
        canon(w, e, &ex, &ey);
        f32 dd = absf(ex - mx) + absf(ey - my) * 0.5F;
        if (dd < best) best = dd, them = e, tx = ex, ty = ey;
    }
    // the stage's extent (its own game's units times its scale: the stage itself, never a view; sm_sim.h world_stage_for)
    const Stage *st = as && as->stage_game ? &as->stage : NULL;
    const f32 ss = st ? sm_game_scale(as, as->stage_game, w->rules.xg_size) : 1.0F;
    const f32 left = st ? st->bounds.left * ss : -60.0F, right = st ? st->bounds.right * ss : 60.0F, mid = (left + right) * 0.5F;
    const s8 to_mid = mx < mid ? 1 : -1;
    const bool off = mx < left || mx > right;
    const bool ground = me->situation == SM_GROUND;
    if (ground) b->ground_y = (s16)(my < -30000.0F ? -30000 : my > 30000.0F ? 30000 : my);
    const s32 game = (s32)me->game - 1;   // (GameId: ManifestGame + 1)
    const u32 t = w->tick;
    const u32 h = mix(seed ^ mix(t * 0x9E3779B9u + (u32)port * 0x632BE5ABu + (u32)b->seq * 0x27D4EB2Fu));

    // On the ledge: hang a moment (shorter the higher the level), then get up: toward the stage, or (level 6 up) a jump
    // or a getup attack now and then.
    if (me->situation == SM_LEDGE) {
        b->offstage = (u8)(b->offstage < 255 ? b->offstage + 1 : 255);
        b->upb = 0;
        b->plan = CPU_PLAN_IDLE, b->left = 0;
        const u32 wait = 8u + (u32)(8 - L) * 7u;
        if (b->offstage == wait) {
            u8 r = (u8)(h >> 8);
            if (L >= 5 && r < 70) f.buttons = PAD_X;
            else if (L >= 5 && r < 120) f.buttons = PAD_A;
            else f.sx = (s8)(to_mid * 127);
        } else if (b->offstage > wait + 30u && (b->offstage - wait) % 30u == 0) {
            f.sx = (s8)(to_mid * 127);   // (still there: try again)
        }
        return f;
    }
    // Held still against a wall in the air: a wall cling (Brawl's, Smash 4's and Ultimate's clinging fighters; the cling
    // holds the body, so its contact masks stay clear and only the stage's walls tell it), which the recovery's stick toward
    // the stage keeps up until its time runs out (Brawl's Attach_Wall_Wait: 180 frames of a still pose). After a moment
    // (shorter the higher the level; longer than a hitlag, which Ultimate keeps out of Fighter.hitlag) it jumps off,
    // and again now and then until it has let go; until then it plays on as below.
    if (me->situation == SM_AIR && me->fighter.hitlag == 0 && me->fighter.hitstun == 0 && me->posture.pos.x == me->posture.pos_prev.x &&
        me->posture.pos.y == me->posture.pos_prev.y && wall_near(w, me)) {
        b->held = (u8)(b->held < 255 ? b->held + 1 : 255);
        const u32 wait = 30u + (u32)(8 - L) * 3u;
        if (b->held == wait || (b->held > wait && (b->held - wait) % 20u == 0)) {
            b->plan = CPU_PLAN_IDLE, b->left = 0;
            f.buttons = PAD_X;
            return f;
        }
    } else {
        b->held = 0;
    }
    // Off the stage: back toward its middle; by the level, a jump when below where it stood, then the up special.
    if (off && me->situation == SM_AIR) {
        b->offstage = (u8)(b->offstage < 255 ? b->offstage + 1 : 255);
        b->plan = CPU_PLAN_IDLE, b->left = 0;
        f.sx = (s8)(to_mid * 127);
        if (me->fighter.hitstun > 0) return f;   // (still flying: drift back only)
        const s32 q = kRecover[L];
        const f32 below = (f32)b->ground_y - my;   // how far under its last floor
        const u32 k = b->offstage;
        if (q == 0) {
            if (L == 1 && k % 45u == 20u) f.buttons = PAD_X;
            return f;
        }
        // a jump: once falling below the floor (timed levels: a little sooner), an edge each time
        const f32 jump_at = q >= 3 ? -4.0F : 6.0F;
        if (below > jump_at && k % 14u == 4u && me->fighter.jumps_used < 2) {
            f.buttons = PAD_X;
            return f;
        }
        // the up special: well below and the jumps spent (or long off the stage); once a time
        const f32 upb_at = q >= 3 ? 14.0F : 22.0F;
        if (q >= 2 && !b->upb && below > upb_at && (me->fighter.jumps_used >= 2 || k > 50u)) {
            f.buttons = PAD_B, f.sy = 127, f.sx = (s8)(to_mid * 60);
            b->upb = 1;
            return f;
        }
        return f;
    }
    if (!off) b->offstage = 0, b->upb = 0;
    // In hitstun: from level 6, hold back toward the stage (survival DI); else nothing.
    if (me->fighter.hitstun > 0 || me->fighter.hitlag > 0) {
        if (L >= 5) f.sx = (s8)(to_mid * 127), f.sy = 60;
        b->left = 0;   // (decide afresh once it can act)
        return f;
    }
    const f32 dx = them ? tx - mx : 0.0F, dy = them ? ty - my : 0.0F;
    const f32 edge = (right - left) * 0.5F - 12.0F;
    const bool near_edge = mx > mid + edge || mx < mid - edge;
    const s32 outward = mx > mid ? 1 : -1;
    if (b->left == 0) decide(b, L, h, me, them, dx, dy, near_edge, outward);
    else b->left--, b->age = (u8)(b->age < 255 ? b->age + 1 : 255);
    // SSB64 grabs with Z in its GameCube layout (the default) and with R in the classic N64 one (ssb64_game.c input_from_pad)
    const bool grab_r = game == MGAME_SSB64 && sm_port_input_opts(w, port)->layout == SM_LAYOUT_N64;
    play(b, me, grab_r, to_mid, &f);
    // From level 4 it doesn't walk off: near an edge, a stick outward on the ground is let go.
    if (L >= 3 && ground && near_edge && f.sx && (f.sx > 0) == (outward > 0) && b->plan <= CPU_PLAN_DROP) f.sx = 0;
    return f;
}
