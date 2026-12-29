// ssb64_hit.c — SSB64's hit rules on the core hit layer (sm_hit.h): hitboxes from motion scripts,
// hurtboxes from the fighter data, Place, the grab search, detection with SSB64's order and
// geometry, and the resolution pass (ftMainProcParams) as a pipeline of stages.
//
// The frame (ref: src/ft/ftmanager.c process priorities; research/survey/ssb64.md §A.2):
//   pass 4/3  ftMainProcPhysicsMap        -> Move, Collide, and Place (hitbox positions)
//   pass 2    ftMainProcSearchCatch       -> Grab (search, then proc_catch/proc_capture at once)
//   pass 1    ftMainProcSearchHitAll      -> Detect: each fighter as the victim, in list order;
//             the accumulators (damage_queue, attack_damage, shield totals, ...) fill as SSB64's do
//   pass 0    ftMainProcParams            -> Resolve
// The dependent half of a grab pair is moved one pass after its holder (ftMainProcPhysicsMapCapture):
// here, at the start of its Place, after every Collide.
#include <stdio.h>
#include <string.h>

#include "sm_param.h"
#include "sm_wide.h"
#include "ssb64_effect.h"
#include "ssb64_env.h"
#include "ssb64_math.h"
#include "ssb64_sound.h"
#include "ssb64_item.h"
#include "ssb64_states.h"
#include "ssb64_weapon.h"

#define ATTACK_RECORDS 4                // GMATTACKREC_NUM_MAX
#define HANDICAP_ATK 1.09F              // dFTCommonDataHandicapTable[FTCOMMON_HANDICAP_DEFAULT - 1] (US)
#define HANDICAP_DEF 0.9174312F
#define DAMAGE_RATIO 100                // VS default (gSCManagerBattleState->damage_ratio)
#define STALE_QUEUE 5                   // SCPlayerData.stale_info
#define SHIELD_HEALTH_MAX 55
#define SHIELD_BREAK_HEALTH 30

// dFTParamStaleTable: the parameters ssb64.stale.1..4 (0.75, 0.82, 0.89, 0.96), read per use into a local table
static void stale_table(const World *w, f32 *t)
{
    t[0] = sm_param_f(SM_P_SSB64_STALE_1, SM_PARAM_COMMON, w->tick);
    t[1] = sm_param_f(SM_P_SSB64_STALE_2, SM_PARAM_COMMON, w->tick);
    t[2] = sm_param_f(SM_P_SSB64_STALE_3, SM_PARAM_COMMON, w->tick);
    t[3] = sm_param_f(SM_P_SSB64_STALE_4, SM_PARAM_COMMON, w->tick);
}

static u32 fbits(f32 f) { u32 u; memcpy(&u, &f, 4); return u; }
static f32 bitsf(u32 u) { f32 f; memcpy(&f, &u, 4); return f; }

// --- formulas (ref: src/ft/ftparam.c) ---------------------------------------------------------

// ref: ftParamGetCommonKnockback: the family's shape (sm_hit.h hit_knockback) in SSB64's own
// evaluation order and constants (10 * kbw * 0.05; the default setting's handicap multipliers).
f32 ssb64_knockback(const World *w, s32 percent, s32 recent, s32 damage, s32 kbw, s32 kbs, s32 kbb, f32 weight)
{
    f32 kb;
    f32 wmul = sm_param_f(SM_P_SSB64_KB_WEIGHT_MUL, SM_PARAM_COMMON, w->tick), add = sm_param_f(SM_P_SSB64_KB_ADD, SM_PARAM_COMMON, w->tick);
    if (kbw != 0) {
        kb = ((((((1 + (10.0F * kbw * 0.05F)) * weight * wmul) + add) * (kbs * 0.01F)) + kbb) *
              (DAMAGE_RATIO * 0.01F) * HANDICAP_ATK) * HANDICAP_DEF;
    } else {
        f32 pr = (f32)(percent + recent);
        kb = (((((((pr * 0.1F) + (pr * damage * 0.05F)) * weight * wmul) + add) * (kbs * 0.01F)) + kbb) *
              (DAMAGE_RATIO * 0.01F) * HANDICAP_ATK) * HANDICAP_DEF;
    }
    const f32 km = sm_rule_f(SM_P_RULE_KB_MUL, SM_PARAM_GAME_SSB64, (u32)w->tick);   // (rule.kb.mul: the rhythm fight's mode only; 1 the game's own)
    if (km != 1.0F) kb *= km;
    f32 cap = sm_param_f(SM_P_SSB64_KB_CAP, SM_PARAM_COMMON, w->tick);
    if (kb >= cap) kb = cap;
    return kb;
}

// ref: ftParamGetHitLag (US: +5)
s32 ssb64_hitlag(const World *w, s32 damage, s32 status, f32 mul)
{
    s32 h = (s32)((f32)(s32)((damage * sm_param_f(SM_P_SSB64_HITLAG_PER_DAMAGE, SM_PARAM_COMMON, w->tick)) + sm_param_f(SM_P_SSB64_HITLAG_ADD, SM_PARAM_COMMON, w->tick)) * mul);
    if (status == SSB64_ST_SQUAT || status == SSB64_ST_SQUATWAIT) h = (s32)(h * sm_param_f(SM_P_SSB64_HITLAG_CROUCH, SM_PARAM_COMMON, w->tick));
    return h;
}

// ref: ftParamGetStale / ftParamGetStaledDamage (attack id 0 = nFTMotionAttackIDNone)
s32 ssb64_staled_damage(const World *w, const Entity *e, s32 damage, s32 attack_id, u32 motion_count)
{
    f32 tab[4];
    stale_table(w, tab);
    f32 s = hit_stale_factor(&e->hit.stale, STALE_QUEUE, attack_id, motion_count, tab, 4, 0);
    if (s != 1.0F) damage = (s32)((damage * s) + 0.999F);
    return damage;
}

f32 ssb64_stale_factor(const World *w, const Entity *e, s32 attack_id, u32 motion_count)
{
    f32 tab[4];
    stale_table(w, tab);
    return hit_stale_factor(&e->hit.stale, STALE_QUEUE, attack_id, motion_count, tab, 4, 0);
}

void ssb64_stale_push(Entity *attacker, const Entity *victim, s32 attack_id, u32 motion_count)
{
    // (a weapon that outlives its owner's swap still credits it: a dormant body keeps the state it left, so the hit goes unstaled)
    if (attacker->kind == SM_KIND_DORMANT) return;
    if (attacker->fighter.port != victim->fighter.port) hit_stale_push(&attacker->hit.stale, STALE_QUEUE, attack_id, motion_count);
}

// ref: ftParamGetCapturedDamage
s32 ssb64_captured_damage(Entity *vic, s32 damage)
{
    SSB64Ext *x = ssb64_ext(vic);
    if (x->capture_partner >= 0) damage = (s32)((damage * 0.5F) + 0.999F);
    return (s32)((damage * x->damage_mul) + 0.999F);
}

// ref: ftParamUpdateDamage (percent capped at 999; its held item: ssb64_item_damage_drop, on the hit path)
void ssb64_add_percent(Entity *e, s32 damage)
{
    s32 p = (s32)e->fighter.percent + damage;
    if (p > 999) p = 999;
    e->fighter.percent = (f32)p;
}

// --- hit statuses (ref: ftparam.c ftParamSetHitStatus*, ftParamSetTimedHitStatus*) ------------

void ssb64_set_hitstatus_all(Entity *e, s32 hs) { e->hit.body.state = (u8)hs; }

void ssb64_set_hitstatus_part_all(Entity *e, s32 hs)
{
    for (int i = 0; i < SM_HURTBOXES; i++)
        if (e->hit.hurt[i].state != SM_HURT_NONE) e->hit.hurt[i].state = (u8)hs;
    ssb64_ext(e)->is_hitstatus_nodamage = (hs != SM_HURT_NORMAL);
}

void ssb64_set_hitstatus_part(Entity *e, s32 joint, s32 hs)
{
    for (int i = 0; i < SM_HURTBOXES; i++) {
        Hurtbox *h = &e->hit.hurt[i];
        if (h->state != SM_HURT_NONE && h->bone == joint) {
            h->state = (u8)hs;
            if (hs != SM_HURT_NORMAL) ssb64_ext(e)->is_hitstatus_nodamage = 1;
            return;   // only the first hurtbox on the joint (the game's own behaviour)
        }
    }
}

void ssb64_set_timed_invincible(Entity *e, s32 tics)
{
    HitBody *b = &e->hit.body;
    if (b->invincible < tics) b->invincible = tics;
    b->timed = (b->intangible != 0) ? SM_HURT_INTANGIBLE : SM_HURT_INVINCIBLE;
}

void ssb64_set_timed_intangible(Entity *e, s32 tics)
{
    HitBody *b = &e->hit.body;
    if (b->intangible < tics) b->intangible = tics;
    b->timed = SM_HURT_INTANGIBLE;
}

// The timers tick in pass 5 even during hitlag (ref: ftMainProcUpdateInterrupt).
void ssb64_hit_timers(Entity *e)
{
    HitBody *b = &e->hit.body;
    if (b->intangible != 0 && --b->intangible == 0) b->timed = (b->invincible != 0) ? SM_HURT_INVINCIBLE : SM_HURT_NORMAL;
    if (b->invincible != 0 && --b->invincible == 0 && b->intangible == 0) b->timed = SM_HURT_NORMAL;
}

// The most protective of the whole-body, timed and part layers (ref: ftParamGetBestHitStatusAll;
// the Starman layer belongs to the items aspect).
s32 ssb64_best_hitstatus(const Entity *e)
{
    s32 part = e->hit.hurt[0].state;
    if (part != SM_HURT_NORMAL)
        for (int i = 1; i < SM_HURTBOXES; i++) {
            if (e->hit.hurt[i].state == SM_HURT_NONE) break;
            if (part > e->hit.hurt[i].state) part = e->hit.hurt[i].state;
        }
    s32 best = e->hit.body.state;
    if (best < part) best = part;
    if (best < e->hit.body.timed) best = e->hit.body.timed;
    if (((const SSB64Ext *)e->game_ext)->star_invincible && best < SM_HURT_INVINCIBLE) best = SM_HURT_INVINCIBLE;   // star_hitstatus
    return best;
}

// ref: ftParamResetFighterDamageCollsAll
static void reset_damage_colls(World *w, Entity *e)
{
    const SSB64Skel *sk = &ssb64_char(w, e)->skel;
    for (int i = 0; i < SSB64_DAMAGE_COLLS && i < SM_HURTBOXES; i++) {
        const SSB64HurtDesc *d = &sk->hurt[i];
        if (d->joint == -1) continue;
        Hurtbox *h = &e->hit.hurt[i];
        h->bone = (s16)d->joint;
        h->placement = (u8)d->placement;
        h->flags = d->grabbable ? SM_HURTF_GRABBABLE : 0;
        h->a = d->offset;
        h->b = d->size;
    }
    ssb64_ext(e)->is_damage_coll_modify = 0;
}

// --- setup and status changes -------------------------------------------------------------------

void ssb64_hit_init(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    const SSB64Skel *sk = &ssb64_char(w, e)->skel;
    memset(&e->hit, 0, sizeof e->hit);
    for (int i = 0; i < SM_HITBOXES; i++) hitbox_clear_records(&e->hit.hb[i]);
    // ref: ftManagerMakeFighter: damage colls from the attributes; the list ends at joint -1
    for (int i = 0; i < SSB64_DAMAGE_COLLS && i < SM_HURTBOXES; i++) {
        const SSB64HurtDesc *d = &sk->hurt[i];
        Hurtbox *h = &e->hit.hurt[i];
        if (d->joint == -1) { h->state = SM_HURT_NONE; continue; }
        h->state = SM_HURT_NORMAL;
        h->shape = SM_SHAPE_BOX;
        h->bone = (s16)d->joint;
        h->placement = (u8)d->placement;
        h->flags = d->grabbable ? SM_HURTF_GRABBABLE : 0;
        h->a = d->offset;
        h->b = d->size;
    }
    e->hit.body.nhurt = (u8)(sk->nhurt < SM_HURTBOXES ? sk->nhurt : SM_HURTBOXES);
    e->hit.body.state = e->hit.body.timed = SM_HURT_NORMAL;
    e->hit.shield.health = SHIELD_HEALTH_MAX;
    x->catch_partner = x->capture_partner = x->throw_partner = x->search = -1;
    x->hitlag_mul = 1.0F;
    x->damage_mul = 1.0F;
    x->shield_heal_wait = 10.0F;   // ref: ftManagerInitFighter
    x->throw_fkind = x->throw_port = -1;
    x->status_prev = -1;
    x->damage_event = -1;
    ssb64_passive_init(w, e);
    x->xg_hitlag = -1;
}

// ref: ftManagerInitFighter's per-kind switch, run at spawn and again on every rebirth: Mario's and Luigi's
// tornado, Donkey Kong's and Samus's stored charge, Captain Falcon's and Jigglypuff's air counters, and Kirby's copy
// (dFTManagerDefaultFighterDesc.copy_kind is nFTKindKirby, so a KO loses the ability). Samus's model parts are the
// renderer's.
void ssb64_passive_init(World *w, Entity *e)
{
    SSB64PassiveVars *pv = S64_PASSIVE(e);
    switch (ssb64_char(w, e)->base.kind) {
    case 0: case 4: pv->mario.is_expend_tornado = 0; break;   // nFTKindMario, nFTKindLuigi
    case 2: pv->donkey.charge_level = 0; break;                // nFTKindDonkey
    case 3: pv->samus.charge_level = pv->samus.charge_recoil = 0; break;   // nFTKindSamus
    case 7: pv->captain.falcon_punch_unk = 0; break;           // nFTKindCaptain
    case 8: ssb64_kirby_init(e); break;                        // nFTKindKirby
    case 10: pv->purin.unk_0x0 = 0; break;                     // nFTKindPurin
    default: break;
    }
}

// ref: ftParamGetMotionCount / ftParamSetMotionID
void ssb64_set_motion_id(World *w, Entity *e, s32 attack_id)
{
    SSB64World *g = ssb64_world(w);
    SSB64Ext *x = ssb64_ext(e);
    x->motion_attack_id = attack_id;
    x->motion_count = g->motion_count;
    g->motion_count = (g->motion_count + 1u) & 0xFFFFu;
    if (g->motion_count == 0) g->motion_count = 1;
}

void ssb64_hit_status_change(World *w, Entity *e, s32 status, s32 attack_id, u32 preserve)
{
    SSB64Ext *x = ssb64_ext(e);
    // ref: ftMainSetStatus, in its order
    if (!(preserve & SSB64_PRESERVE_HIT)) hitbox_clear_all(&e->hit);
    if (!(preserve & SSB64_PRESERVE_THROWPOINTER)) x->throw_partner = -1;
    if (!(preserve & SSB64_PRESERVE_HITSTATUS)) {
        if (x->is_hitstatus_nodamage) ssb64_set_hitstatus_part_all(e, SM_HURT_NORMAL);
        if (e->hit.body.state != SM_HURT_NORMAL) ssb64_set_hitstatus_all(e, SM_HURT_NORMAL);
    }
    if (x->is_damage_coll_modify) reset_damage_colls(w, e);
    e->hit.shield.active = 0;       // is_shield
    ssb64_reflector_off(e);         // is_reflect, is_absorb
    x->is_hitstun = 0;
    x->damage_mul = 1.0F;
    x->is_cliff_hold = 0;
    x->capture_immune_mask = SSB64_CATCH_MASK_NONE;
    x->is_damage_resist = 0;
    x->is_catchstatus = 0;
    x->knockback_resist_status = 0.0F;
    x->damage_knockback_stack = 0.0F;
    if (status != SSB64_ST_WAIT && status != SSB64_ST_WALKSLOW && status != SSB64_ST_WALKMIDDLE &&
        status != SSB64_ST_WALKFAST)
        x->attack1_followup_frames = 0.0F;
    if (attack_id == 0 || attack_id != x->motion_attack_id) ssb64_set_motion_id(w, e, attack_id);
}

// --- script ops ---------------------------------------------------------------------------------
// Bitfields are MSB-first in each 32-bit word (IDO); ref: src/ft/fttypes.h FTMotionEvent*.
static s32 sbits(u32 w, int hi, int n) { return (s32)(w << (31 - hi)) >> (32 - n); }
static u32 ubits(u32 w, int hi, int n) { return (w >> (hi - n + 1)) & ((1u << n) - 1u); }

bool ssb64_hit_script_op(World *w, Entity *e, u32 ev, const u32 *a, u32 off)
{
    SSB64Ext *x = ssb64_ext(e);
    switch (ev) {
    case 3:     // MakeAttackColl
    case 4: {   // MakeAttackCollScaled (ref: ftMainParseMotionEvent)
        u32 id = ubits(a[0], 25, 3);
        Hitbox *hb = &e->hit.hb[id];
        hitbox_activate(&e->hit, id, (u8)ubits(a[0], 22, 3));
        hb->shape = SM_SHAPE_SPHERE;
        hb->bone = (s16)sbits(a[0], 19, 7);   // -2 = the held-item joint (ftParamGetJointID)
        if (hb->bone == -2) hb->bone = (s16)ATTR(w, e, joint_itemlight_id);
        // Each tunable value is read through ssb64_move_arg (lab mode's commits and the match's pack; ssb64_tune.h): the data's
        // value unless one names this event.
        s32 damage = ssb64_move_arg(w, e, off, SSB64_MV_DAMAGE, (s32)ubits(a[0], 12, 8));
        u32 rebound = ubits(a[0], 4, 1);
        hb->element = (u8)ubits(a[0], 3, 4);
        hb->radius = (f32)ssb64_move_arg(w, e, off, SSB64_MV_SIZE, (s32)ubits(a[1], 31, 16)) * 0.5F;
        hb->offset = v3((f32)ssb64_move_arg(w, e, off, SSB64_MV_X, sbits(a[1], 15, 16)), (f32)ssb64_move_arg(w, e, off, SSB64_MV_Y, sbits(a[2], 31, 16)),
                        (f32)ssb64_move_arg(w, e, off, SSB64_MV_Z, sbits(a[2], 15, 16)));
        hb->angle = (s16)ssb64_move_arg(w, e, off, SSB64_MV_ANGLE, sbits(a[3], 31, 10));
        hb->kbg = (f32)ssb64_move_arg(w, e, off, SSB64_MV_KBG, (s32)ubits(a[3], 21, 10));
        hb->wkb = (f32)ssb64_move_arg(w, e, off, SSB64_MV_KBW, (s32)ubits(a[3], 11, 10));
        u32 ga = ubits(a[3], 1, 2);
        hb->shield_damage = (f32)ssb64_move_arg(w, e, off, SSB64_MV_SHIELD, sbits(a[4], 31, 8));
        hb->game = (ubits(a[4], 20, 4) << 4) | ubits(a[4], 23, 3);   // sound kind << 4 | level
        hb->bkb = (f32)ssb64_move_arg(w, e, off, SSB64_MV_KBB, (s32)ubits(a[4], 16, 10));
        hb->flags = SM_HBF_CLANK | ((ga & 1) ? SM_HBF_AIR : 0) | ((ga & 2) ? SM_HBF_GROUND : 0) |
                    (rebound ? SM_HBF_REBOUND : 0) | (ev == 4 ? SM_HBF_SCALE_OFFSET : 0);
        hb->hitlag_mul = hb->sdi_mul = 1.0F;
        hb->move = x->motion_attack_id;
        hb->instance = x->motion_count;
        hb->damage = (f32)ssb64_staled_damage(w, e, damage, hb->move, hb->instance);
        if (x->is_catchstatus) hb->flags |= SM_HBF_GRAB;   // a grab box (tested in Grab)
        return true;
    }
    case 5:     // ClearAttackCollID
        e->hit.hb[(a[0] & 0x3FFFFFF) & 7].state = SM_HB_OFF;
        return true;
    case 6:     // ClearAttackCollAll (ref: ftParamClearAttackCollAll)
        hitbox_clear_all(&e->hit);
        return true;
    case 7: {   // SetAttackCollOffset
        Hitbox *hb = &e->hit.hb[ubits(a[0], 25, 3)];
        hb->offset = v3((f32)ssb64_move_arg(w, e, off, SSB64_MV_X, sbits(a[0], 22, 16)), (f32)ssb64_move_arg(w, e, off, SSB64_MV_Y, sbits(a[1], 31, 16)),
                        (f32)ssb64_move_arg(w, e, off, SSB64_MV_Z, sbits(a[1], 15, 16)));
        return true;
    }
    case 8: {   // SetAttackCollDamage
        Hitbox *hb = &e->hit.hb[ubits(a[0], 25, 3)];
        hb->damage = (f32)ssb64_staled_damage(w, e, ssb64_move_arg(w, e, off, SSB64_MV_DAMAGE, (s32)ubits(a[0], 22, 8)), hb->move, hb->instance);
        return true;
    }
    case 9:     // SetAttackCollSize
        e->hit.hb[ubits(a[0], 25, 3)].radius = (f32)ssb64_move_arg(w, e, off, SSB64_MV_SIZE, (s32)ubits(a[0], 22, 16)) * 0.5F;
        return true;
    case 10:    // SetAttackCollSoundLevel (cosmetic)
        return true;
    case 11:    // RefreshAttackCollID (ref: ftParamRefreshAttackCollID)
        hitbox_refresh(&e->hit.hb[(a[0] & 0x3FFFFFF) & 7]);
        return true;
    case 12:    // SetThrow: the FTThrowHitDesc (an arena address after relocation)
        x->throw_desc = a[1];
        return true;
    case 27:    // SetHitStatusPartAll
        ssb64_set_hitstatus_part_all(e, (s32)(a[0] & 0x3FFFFFF));
        return true;
    case 28:    // SetHitStatusPartID
        ssb64_set_hitstatus_part(e, sbits(a[0], 25, 7), (s32)ubits(a[0], 18, 19));
        return true;
    case 29:    // SetHitStatusAll
        ssb64_set_hitstatus_all(e, (s32)(a[0] & 0x3FFFFFF));
        return true;
    case 30:    // ResetDamageCollPartAll
        reset_damage_colls(w, e);
        return true;
    case 31: {  // SetDamageCollPartID (ref: ftParamModifyDamageCollID)
        s32 joint = sbits(a[0], 25, 7);
        for (int i = 0; i < SM_HURTBOXES; i++) {
            Hurtbox *h = &e->hit.hurt[i];
            if (h->bone != joint) continue;
            h->a = v3((f32)sbits(a[1], 31, 16), (f32)sbits(a[1], 15, 16), (f32)sbits(a[2], 31, 16));
            h->b = v3((f32)sbits(a[2], 15, 16) * 0.5F, (f32)sbits(a[3], 31, 16) * 0.5F, (f32)sbits(a[3], 15, 16) * 0.5F);
            x->is_damage_coll_modify = 1;
            break;
        }
        return true;
    }
    default:
        return false;
    }
}

// --- Place ----------------------------------------------------------------------------------------

static Vec3 joint_pos(const SSB64Ext *x, s32 j)
{
    return v3(x->world[j].m[3][0], x->world[j].m[3][1], x->world[j].m[3][2]);
}

// Joint world matrices only (a grab victim reads its holder's hand without advancing its hitboxes).
void ssb64_place_joints(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    const SSB64Skel *sk = &ssb64_char(w, e)->skel;
    ssb64_skel_world_sz(sk, &x->tree, e->pose.bone, e->posture.pos, e->posture.rot, e->posture.scale, x->world);
    // The wide rule (sm_wide.h): the joints' world matrices stretched along x and z about the fighter, the neck and above carried unstretched.
    // Everything below (hurtboxes, hitboxes, the shield) and the drawn model read these matrices.
    if (e->kind == SM_KIND_FIGHTER) ssb64_skel_wide(sk, &x->tree, x->world, sm_wide_k_of(w->rules.wide), e->posture.pos.x, e->posture.pos.z);
}

// Joint world matrices and the hurtbox, hitbox and shield positions (ref: ftMainProcPhysicsMap's
// end: New -> Transfer (tested as a point) -> Interpolate (swept from the last position)).
void ssb64_place(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    const SSB64Skel *sk = &ssb64_char(w, e)->skel;
    ssb64_place_joints(w, e);
    const bool wide = e->kind == SM_KIND_FIGHTER && sm_wide_k_of(w->rules.wide) != 1.0F;   // (the hitboxes follow the stretched joints)
    for (int i = 0; i < SM_HURTBOXES; i++) {
        Hurtbox *h = &e->hit.hurt[i];
        if (h->state == SM_HURT_NONE) continue;
        if (h->bone >= 0 && h->bone < SSB64_JOINTS) h->pos = joint_pos(x, h->bone);
    }
    for (int i = 0; i < SM_HITBOXES; i++) {
        Hitbox *hb = &e->hit.hb[i];
        if (hb->state == SM_HB_OFF) continue;
        if (hb->state != SM_HB_NEW) hb->pos_prev = hb->pos;
        Vec3 off = hb->offset;
        if (hb->flags & SM_HBF_SCALE_OFFSET) {
            f32 k = 1.0F / sk->size;
            off = v3(off.x * k, off.y * k, off.z * k);
        }
        s32 j = (hb->bone >= 0 && hb->bone < SSB64_JOINTS && x->tree.present[hb->bone]) ? hb->bone : 0;
        hb->pos = wide ? mat43_apply(&x->world[j], off)
                       : ssb64_skel_point_sz(sk, &x->tree, e->pose.bone, e->posture.pos, e->posture.rot, e->posture.scale, j, off);
        hb->state = (hb->state == SM_HB_NEW) ? SM_HB_FIRST : SM_HB_SWEPT;
    }
    // The shield: a sphere of radius 30 in YRotN's space (ref: gmCollisionCheckFighterAttackShieldCollide)
    if (x->tree.present[SSB64_JOINT_YROTN]) {
        e->hit.shield.pos = joint_pos(x, SSB64_JOINT_YROTN);
        e->hit.shield.radius = 30.0F * mat43_row_scale(&x->world[SSB64_JOINT_YROTN]).x;
    }
}

// The dependent half of a grab pair (ref: ftMainProcPhysicsMapDefault / ftMainProcPhysicsMapCapture).
bool ssb64_is_dependent(const Entity *e)
{
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    return (x->capture_partner >= 0 && !x->is_catch_or_capture) || (x->catch_partner >= 0 && x->is_catch_or_capture);
}

static void rules_place(World *w, Entity *e)
{
    if (e->kind == SM_KIND_ARTICLE) { ssb64_weapon_place(w, e); return; }   // wpProcessProcWeaponMain's end
    if (e->kind != SM_KIND_FIGHTER) return;
    if (ssb64_is_dependent(e)) ssb64_physics_map(w, e);   // pass 3, after every holder's pass 4
    ssb64_place(w, e);
    ssb64_reflector_place(w, e);
}

// --- geometry -----------------------------------------------------------------------------------

static void joint_space(const Entity *e, s32 j, Mat43 *inv, Vec3 *scale)
{
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    mat43_invert(inv, &x->world[j]);
    *scale = mat43_row_scale(&x->world[j]);
}

void ssb64_joint_space(const Entity *e, s32 joint, Mat43 *inv, Vec3 *scale) { joint_space(e, joint, inv, scale); }

// The radius a hitbox is tested with: its own, or under the wide rule (sm_wide.h) a fighter's grown to the mean axis factor.
static f32 test_radius(const World *w, const Entity *atk, const Hitbox *hb)
{
    const f32 k = sm_wide_k_of(w->rules.wide);
    return k != 1.0F && atk && atk->kind == SM_KIND_FIGHTER ? sm_wide_radius(k, hb->radius) : hb->radius;   // (atk NULL: a weapon's test, ssb64_hit_test_hurt)
}

// ref: gmCollisionCheckFighterAttackDamageCollide -> gmCollisionTestRectangle
static bool test_hurt(World *w, const Entity *atk, const Hitbox *hb, const Entity *vic, const Hurtbox *hu)
{
    (void)w;
    Mat43 inv;
    Vec3 sc;
    joint_space(vic, hu->bone, &inv, &sc);
    return hit_test_box(&inv, sc, hb->pos, hb->pos_prev, hb->state == SM_HB_SWEPT, test_radius(w, atk, hb), hu->a, hu->b);
}

// ref: gmCollisionCheckFighterAttackShieldCollide -> gmCollisionTestSphere
static bool test_shield(World *w, const Entity *atk, const Hitbox *hb, const Entity *vic)
{
    const SSB64Ext *x = (const SSB64Ext *)vic->game_ext;
    if (!x->tree.present[SSB64_JOINT_YROTN]) return false;
    Mat43 inv;
    Vec3 sc;
    joint_space(vic, SSB64_JOINT_YROTN, &inv, &sc);
    return hit_test_ellipsoid(&inv, sc, hb->pos, hb->pos_prev, hb->state == SM_HB_SWEPT, test_radius(w, atk, hb), v3(0.0F, 0.0F, 0.0F),
                              v3(30.0F, 30.0F, 30.0F));
}

// ref: gmcollision.c func_ovl2_800EF5D4: a bounding test of two hitboxes' swept extents in x and y
static bool clank_bounds(Vec3 a0, Vec3 a1, f32 ra, s32 sa, Vec3 b0, Vec3 b1, f32 rb, s32 sb)
{
    f32 t = rb + ra, lo, hi, d;
    if (sb == SM_HB_FIRST) {
        if (sa == SM_HB_FIRST)
            return !((a0.x < (b0.x - t)) || ((b0.x + t) < a0.x) || (a0.y < (b0.y - t)) || ((b0.y + t) < a0.y));
        if (a0.x < a1.x) { lo = a0.x - t; hi = a1.x + t; } else { lo = a1.x - t; hi = a0.x + t; }
        if ((b0.x < lo) || (hi < b0.x)) return false;
        if (a0.y < a1.y) { lo = a0.y - t; hi = a1.y + t; } else { lo = a1.y - t; hi = a0.y + t; }
        return !((b0.y < lo) || (hi < b0.y));
    }
    if (sa == SM_HB_FIRST) {
        if (b0.x < b1.x) { lo = b0.x - t; hi = b1.x + t; } else { lo = b1.x - t; hi = b0.x + t; }
        if ((a0.x < lo) || (hi < a0.x)) return false;
        if (b0.y < b1.y) { lo = b0.y - t; hi = b1.y + t; } else { lo = b1.y - t; hi = b0.y + t; }
        return !((a0.y < lo) || (hi < a0.y));
    }
    d = (a0.x < a1.x) ? -(a0.x - a1.x) : (a0.x - a1.x);
    if (b0.x < b1.x) { lo = b0.x - ((d * 0.5F) + t); hi = b1.x + ((d * 0.5F) + t); }
    else { lo = b1.x - ((d * 0.5F) + t); hi = b0.x + ((d * 0.5F) + t); }
    if ((a0.x < lo) && (a1.x < lo)) return false;
    if ((hi < a0.x) && (hi < a1.x)) return false;
    d = (a0.y < a1.y) ? -(a0.y - a1.y) : (a0.y - a1.y);
    if (b0.y < b1.y) { lo = b0.y - ((d * 0.5F) + t); hi = b1.y + ((d * 0.5F) + t); }
    else { lo = b1.y - ((d * 0.5F) + t); hi = b0.y + ((d * 0.5F) + t); }
    if ((a0.y < lo) && (a1.y < lo)) return false;
    if ((hi < a0.y) && (hi < a1.y)) return false;
    return true;
}

// ref: gmcollision.c func_ovl2_800EE050: a frame whose x axis runs along a hitbox's sweep, centred
// half way along it
static bool sweep_frame(Vec3 cur, Vec3 prev, Mat43 *m, f32 *half)
{
    Vec3 d = v3(prev.x - cur.x, prev.y - cur.y, prev.z - cur.z);
    f32 len = sm_sqrtf((d.x * d.x) + (d.y * d.y) + (d.z * d.z));
    if (len == 0.0F) return false;
    f32 k = 1.0F / len;
    d = v3(d.x * k, d.y * k, d.z * k);
    f32(*a)[3] = m->m;
    memset(m, 0, sizeof *m);
    if ((d.x * d.x) == 1.0F) {
        if (d.x >= 0.0F) a[0][0] = a[1][1] = a[2][2] = 1.0F;
        else { a[0][0] = a[1][1] = -1.0F; a[2][2] = 1.0F; }
    } else {
        f32 t = d.x;
        a[0][0] = t;
        a[1][2] = (d.z * d.y) / (1.0F + d.x);
        a[2][1] = (d.z * d.y) / (1.0F + d.x);
        f32 s = 1.0F / (1.0F - (t * t));
        a[1][1] = ((1.0F - ((d.z * d.z) * s)) * t) + ((d.z * d.z) * s);
        a[2][0] = d.z;
        a[0][2] = -d.z;
        a[2][2] = ((1.0F - ((d.y * d.y) * s)) * t) + ((d.y * d.y) * s);
        a[0][1] = d.y;
        a[1][0] = -d.y;
    }
    *half = len * 0.5F;
    a[3][0] = *half;
    return true;
}

// ref: gmCollisionCheckFighterAttacksCollide (-> func_ovl2_800EEEAC): the bounds, then hitbox a's
// (swept) centre against a box around hitbox b grown by both radii and by b's sweep, in b's sweep
// frame. A box with square corners, as the game tests it.
static bool test_clank(World *w, const Entity *ea, const Hitbox *ha, const Entity *eb, const Hitbox *hb)
{
    (void)w, (void)ea, (void)eb;
    if (!clank_bounds(ha->pos, ha->pos_prev, ha->radius, ha->state, hb->pos, hb->pos_prev, hb->radius, hb->state)) return false;
    Mat43 m;
    f32 half = 0.0F;
    bool framed = (hb->state == SM_HB_SWEPT) && sweep_frame(hb->pos, hb->pos_prev, &m, &half);
    f32 r = hb->radius + ha->radius;
    Vec3 c = v3(half + r, r, r);
    Vec3 p0 = v3_sub(ha->pos, hb->pos), p1 = v3_sub(ha->pos_prev, hb->pos);
    if (framed) { p0 = mat43_apply(&m, p0); p1 = mat43_apply(&m, p1); }
    return hit_test_box(NULL, v3(1.0F, 1.0F, 1.0F), p0, p1, ha->state == SM_HB_SWEPT, 0.0F, v3(0.0F, 0.0F, 0.0F), c);
}

// --- detection hooks (ref: ftMainSearchHitFighter and the ftMainUpdate*StatFighter it calls) ------

// ref: ftMainSetHitRebound (lr: the side the other fighter is on, +1 right)
static void set_rebound_lr(Entity *atk, const Hitbox *hb, s32 lr)
{
    SSB64Ext *x = ssb64_ext(atk);
    if (x->attack_shield_push < (s32)hb->damage) {
        x->attack_shield_push = (s32)hb->damage;
        if ((hb->flags & SM_HBF_REBOUND) && atk->situation == SM_GROUND) {
            x->attack_rebound = (x->attack_shield_push * 1.62F) + 4.0F;   // US (JP 1.75)
            x->hit_lr = lr;
        }
    }
}

void ssb64_set_rebound(Entity *atk, const Hitbox *hb, const Entity *vic)
{
    set_rebound_lr(atk, hb, (atk->posture.pos.x < vic->posture.pos.x) ? +1 : -1);
}

// ref: ftMainUpdateAttackStatFighter (other = the attacker in this victim's scan, self = the victim)
static void on_clank(World *w, Entity *other, u32 ho, Entity *self, u32 hs)
{
    Hitbox *oh = &other->hit.hb[ho], *sh = &self->hit.hb[hs];
    s8 oi = (s8)entity_index(w, other), si = (s8)entity_index(w, self);
    // Logged as the probe logs ftMainUpdateAttackStatFighter: the scanning fighter first.
    HitEvent *ev = hitlog_add(w, SM_HEV_CLANK, si, oi);
    if (ev) {
        ev->hitbox = (s8)hs;
        ev->other = (s8)ho;
        ev->damage = sh->damage;
        ev->game[0] = (s32)sh->damage;
        ev->game[1] = (s32)oh->damage;
    }
    // ref: ftMainUpdateAttackStatFighter: the spark at the middle of the two hitboxes, one per side that loses
    Vec3 ip = ssb64_fx_live(w) ? ssb64_fx_mid(ssb64_fx_hitbox_pos(sh), ssb64_fx_hitbox_pos(oh)) : v3(0.0F, 0.0F, 0.0F);
    if ((sh->damage - 10.0F) < oh->damage) {
        hitbox_record_group(&self->hit, sh->group, oi, SM_REC_CLANK, oh->group, ATTACK_RECORDS);
        ssb64_set_rebound(self, sh, other);
        ssb64_fx_at(w, self, SSB64_EFX_SET_OFF, ip, 0, 0.0F, (s32)sh->damage);
    }
    if ((oh->damage - 10.0F) < sh->damage) {
        hitbox_record_group(&other->hit, oh->group, si, SM_REC_CLANK, sh->group, ATTACK_RECORDS);
        ssb64_set_rebound(other, oh, self);
        ssb64_fx_at(w, self, SSB64_EFX_SET_OFF, ip, 0, 0.0F, (s32)oh->damage);
    }
}

// ref: ftMainUpdateShieldStatFighter
static void on_shield(World *w, Entity *atk, u32 i, Entity *vic)
{
    Hitbox *hb = &atk->hit.hb[i];
    SSB64Ext *ax = ssb64_ext(atk), *vx = ssb64_ext(vic);
    hitbox_record_group(&atk->hit, hb->group, (s8)entity_index(w, vic), SM_REC_SHIELD, 0, ATTACK_RECORDS);
    HitEvent *ev = hitlog_add(w, SM_HEV_SHIELD, (s8)entity_index(w, atk), (s8)entity_index(w, vic));
    if (ev) {
        ev->hitbox = (s8)i;
        ev->damage = hb->damage;
        ev->game[0] = (s32)hb->shield_damage;
    }
    if (ax->attack_shield_push < (s32)hb->damage) ax->attack_shield_push = (s32)hb->damage;
    vx->shield_damage_total += (s32)hb->damage + (s32)hb->shield_damage;
    if (vx->shield_damage < (s32)hb->damage) {
        vx->shield_damage = (s32)hb->damage;
        vx->shield_lr = (vic->posture.pos.x < atk->posture.pos.x) ? +1 : -1;
        vx->shield_player = atk->fighter.port;
    }
    // ref: ftMainUpdateShieldStatFighter: gmCollisionGetFighterAttackShieldPosition, SetOff by the damage
    if (ssb64_fx_live(w))
        ssb64_fx_at(w, vic, SSB64_EFX_SET_OFF, ssb64_fx_mid(ssb64_fx_hitbox_pos(hb), ssb64_fx_shield_pos(vic)), 0, 0.0F,
                    (s32)hb->damage);
}

// ref: ftMainCheckGetUpdateDamage
bool ssb64_take_damage(Entity *vic, s32 *damage)
{
    SSB64Ext *x = ssb64_ext(vic);
    if (x->is_damage_resist) {
        x->damage_resist -= *damage;
        if (x->damage_resist <= 0) { x->is_damage_resist = 0; *damage = -x->damage_resist; }
    }
    if (!x->is_damage_resist) {
        x->damage_queue += *damage;
        if (x->damage_lag < *damage) x->damage_lag = *damage;
        return true;
    }
    return false;
}

// ref: ftMainUpdateDamageStatFighter. A contact that damages goes into the victim's hit log
// (HitEvent.game[0] = 1), which ProcessHitCollisionStatsMain reads.
static void on_hurt(World *w, Entity *atk, u32 i, Entity *vic, u32 hurt)
{
    Hitbox *hb = &atk->hit.hb[i];
    SSB64Ext *ax = ssb64_ext(atk);
    hitbox_record_group(&atk->hit, hb->group, (s8)entity_index(w, vic), SM_REC_HURT, 0, ATTACK_RECORDS);
    s32 damage = ssb64_captured_damage(vic, (s32)hb->damage);
    if (ax->attack_damage < damage) ax->attack_damage = damage;
    HitEvent *ev = hitlog_add(w, SM_HEV_HIT, (s8)entity_index(w, atk), (s8)entity_index(w, vic));
    const Hurtbox *hu = &vic->hit.hurt[hurt];
    if (ev) {
        ev->hitbox = (s8)i;
        ev->other = (s8)hurt;
        ev->damage = hb->damage;
        ev->game[1] = vic->hit.body.timed;
        ev->game[2] = vic->hit.body.state;
        ev->game[3] = hu->state;
    }
    bool hurt_fx = true;
    if (vic->hit.body.timed == SM_HURT_NORMAL && vic->hit.body.state == SM_HURT_NORMAL && hu->state == SM_HURT_NORMAL &&
        !ssb64_ext(vic)->star_invincible) {
        if (ssb64_take_damage(vic, &damage)) {
            if (ev) ev->game[0] = 1;
            // The thrower's queue for a thrown fighter's hitbox (ref: ftMainUpdateDamageStatFighter).
            Entity *owner = ax->throw_partner >= 0 ? &w->entities[ax->throw_partner] : atk;
            ssb64_stale_push(owner, vic, hb->move, hb->instance);
            hurt_fx = false;
        }
    }
    // ref: ftMainUpdateDamageStatFighter: a hit that doesn't hurt (a protected hurtbox, damage resisted)
    // sparks at the middle of the hitbox and the hurtbox (gmCollisionGetFighterAttackDamagePosition)
    if (hurt_fx && ssb64_fx_live(w))
        ssb64_fx_at(w, vic, SSB64_EFX_SET_OFF, ssb64_fx_mid(ssb64_fx_hitbox_pos(hb), ssb64_fx_joint(vic, hu->bone, hu->a)), 0,
                    0.0F, damage);
    ssb64_sfx_hit(w, atk, hb->game);   // ref: ftMainPlayHitSFX
}

static bool can_target(World *w, const Entity *atk, const Entity *vic)
{
    const SSB64Ext *ax = (const SSB64Ext *)atk->game_ext, *vx = (const SSB64Ext *)vic->game_ext;
    if (atk->kind != SM_KIND_FIGHTER) return false;
    if (ssb64_teammates(w, atk, vic)) return false;
    if (vx->capture_partner == entity_index(w, atk)) return false;    // the fighter holding me
    if (ax->is_catchstatus) return false;                              // grab boxes: the Grab phase
    if (ax->throw_partner >= 0 && ax->throw_partner == entity_index(w, vic)) return false;   // my thrower
    return true;
}

// ref: gmCollisionCheckFighterInFighterRange
static bool range_point(Vec3 p, Vec3 o, Vec3 r, f32 size)
{
    f32 dx = p.x - o.x, dy = p.y - o.y;
    return !((dx < (-r.z - size)) || (dx > (r.z + size)) || (dy < (-r.y - size)) || (dy > (r.x + size)));
}

static bool in_range(World *w, const Entity *atk, const Hitbox *hb, const Entity *vic)
{
    (void)atk;
    Vec3 r = ssb64_char(w, vic)->skel.hit_detect_range;
    if (hb->state == SM_HB_FIRST) return range_point(hb->pos, vic->posture.pos, r, hb->radius);
    return range_point(hb->pos, vic->posture.pos, r, hb->radius) || range_point(hb->pos_prev, vic->posture.pos, r, hb->radius);
}

bool ssb64_hit_in_range(World *w, const Hitbox *hb, const Entity *vic) { return in_range(w, NULL, hb, vic); }
bool ssb64_hit_test_hurt(World *w, const Hitbox *hb, const Entity *vic, const Hurtbox *hu) { return test_hurt(w, NULL, hb, vic, hu); }
bool ssb64_hit_test_clank(const Hitbox *a, const Hitbox *b) { return test_clank(NULL, NULL, a, NULL, b); }

static bool hurt_open(World *w, const Entity *vic)
{
    (void)w;
    return vic->hit.body.timed != SM_HURT_INTANGIBLE && vic->hit.body.state != SM_HURT_INTANGIBLE;
}

static bool shield_up(World *w, const Entity *vic) { (void)w; return vic->hit.shield.active != 0; }

static const HitDetect kDetect = {
    .records = ATTACK_RECORDS,
    .clank = 1,
    .clank_grounded_only = 1,
    .clank_later_only = 1,
    .can_target = can_target,
    .in_range = in_range,
    .test_clank = test_clank,
    .test_shield = test_shield,
    .test_hurt = test_hurt,
    .on_clank = on_clank,
    .on_shield = on_shield,
    .on_hurt = on_hurt,
    .hurt_open = hurt_open,
    .shield_up = shield_up,
};

// ref: ftMainProcessHitCollisionStatsMain: the strongest hit (by knockback) this tick decides the
// reaction's angle, element, direction and hurtbox placement.
static void xg_decode(const XHit *x, Hitbox *hb);
static f32 xg_kb(World *w, const Entity *vic, const XHit *x, s32 percent, s32 recent);
static s32 xg_element_in(u32 el);
static s32 xg_whole(const XHit *x);

// ref: ftMainProcessHitCollisionStatsMain's effect for one hit-log entry: at the middle of the hitbox and
// the hurtbox it hit (gmCollisionGetFighterAttackDamagePosition / ...WeaponAttackFighterDamagePosition),
// by the hitbox's element; a normal one light or heavy by this entry's knockback, and (a fighter's, with
// a hit sound above weak) the orbs and the sparks or the metal dust. Cosmetic: only emits.
static void hit_effect(World *w, const Entity *vic, const HitEvent *ev, const XHit *xh, f32 kb)
{
    if (!ssb64_fx_live(w)) return;
    const Hurtbox *hu = &vic->hit.hurt[ev->other];
    Vec3 dpos = ssb64_fx_joint(vic, hu->bone, hu->a);
    const Entity *atk = &w->entities[ev->attacker];
    s32 element, damage, player = atk->kind == SM_KIND_FIGHTER ? atk->fighter.port : 4;
    u32 fgm_level = 0;
    bool fighter = atk->kind == SM_KIND_FIGHTER;
    Vec3 apos;
    f32 sx = 0.0F, sy = 0.0F;
    if (xh) {
        // another game's hitbox (or our own through the boundary): its swept centre in our units
        element = xg_element_in(xh->element);
        damage = xg_whole(xh);
        apos = (xh->pos.x == xh->pos_prev.x && xh->pos.y == xh->pos_prev.y) ? xh->pos : ssb64_fx_mid(xh->pos, xh->pos_prev);
        sx = xh->pos.x - xh->pos_prev.x, sy = xh->pos.y - xh->pos_prev.y;
    } else {
        const Hitbox *hb = &atk->hit.hb[ev->hitbox];
        element = hb->element;
        apos = ssb64_fx_hitbox_pos(hb);
        if (fighter) {
            damage = (s32)hb->damage;
            fgm_level = hb->game & 0xF;
            // gmCollisionGetDamageSlashRotation's vector: the attacker's air velocity on the hitbox's first frame
            if (hb->state != SM_HB_SWEPT) sx = S64_VEL_AIR(atk).x, sy = S64_VEL_AIR(atk).y;
            else sx = hb->pos.x - hb->pos_prev.x, sy = hb->pos.y - hb->pos_prev.y;
        } else {
            const SSB64Weapon *wp = ssb64_cweapon(atk);
            if (!wp->is_hitlag_victim) return;   // (a weapon's sparks only with the victim's hitlag)
            damage = (s32)ev->damage;
            player = wp->player;
        }
    }
    Vec3 pos = ssb64_fx_mid(apos, dpos);
    switch (element) {
    case SSB64_ELEMENT_FIRE: ssb64_fx_at(w, vic, SSB64_EFX_DAMAGE_FIRE, pos, 0, 0.0F, damage); return;
    case SSB64_ELEMENT_ELECTRIC: ssb64_fx_at(w, vic, SSB64_EFX_DAMAGE_ELECTRIC, pos, 0, 0.0F, damage); return;
    case SSB64_ELEMENT_COIN: ssb64_fx_at(w, vic, SSB64_EFX_DAMAGE_COIN, pos, 0, 0.0F, damage); return;
    case SSB64_ELEMENT_SLASH:
        if (fighter || xh) {   // a weapon's slash hit is a normal one (the weapon branch has no slash case)
            ssb64_fx_at2(w, vic, SSB64_EFX_DAMAGE_SLASH, SSB64_EFXF_ROT_VEC, pos, 0, sx, damage, sy);
            return;
        }
        break;
    default: break;
    }
    u32 who = (u32)(player & 0xFF) | ((u32)damage << 8);
    ssb64_fx_at(w, vic, kb < 180.0F ? SSB64_EFX_DAMAGE_NORMAL_LIGHT : SSB64_EFX_DAMAGE_NORMAL_HEAVY, pos, 0, 0.0F, (s32)who);
    if (fighter && !xh && fgm_level > 0) {
        ssb64_fx_at(w, vic, SSB64_EFX_DAMAGE_SPAWN_ORBS_RANDOM, pos, 0, 0.0F, 0);
        bool metal = FTAttributes_is_metallic(ssb64_attr(w, vic)) != 0;
        ssb64_fx_at(w, vic, metal ? SSB64_EFX_DAMAGE_SPAWN_MDUST_RANDOM : SSB64_EFX_DAMAGE_SPAWN_SPARKS_RANDOM, pos,
                    vic->posture.facing, 0.0F, 0);
    }
}

static void process_hit_stats(World *w, Entity *vic, u32 from)
{
    SSB64Ext *vx = ssb64_ext(vic);
    f32 best = -1.0F;
    s32 bi = -1;
    s8 me = (s8)entity_index(w, vic);
    for (u32 i = from; i < w->hitlog.n; i++) {
        const HitEvent *ev = &w->hitlog.ev[i];
        if (ev->kind != SM_HEV_HIT || ev->victim != me || !ev->game[0]) continue;
        // a contact across the boundary (sm_xhit.h) is read from its XHit, never from the attacker
        const XHit *xh = xg_get(w, ev->xg);
        f32 kb;
        if (xh) {
            kb = xg_kb(w, vic, xh, (s32)vic->fighter.percent, vx->damage_queue);
        } else {
            const Hitbox *hb = &w->entities[ev->attacker].hit.hb[ev->hitbox];
            kb = ssb64_knockback(w, (s32)vic->fighter.percent, vx->damage_queue, (s32)hb->damage, (s32)hb->wkb, (s32)hb->kbg,
                                 (s32)hb->bkb, ATTR(w, vic, weight));
        }
        hit_effect(w, vic, ev, xh, kb);
        if (best < kb) { best = kb; bi = (s32)i; }
        // equal knockback: the first in the log (the lower port) wins; the tiebreak rule may draw
        else if (best == kb && sm_tiebreak_prefer(w, w->hitlog.ev[bi].attacker, ev->attacker, SM_TIE_TRAJECTORY)) bi = (s32)i;
    }
    if (bi < 0) return;
    const HitEvent *ev = &w->hitlog.ev[bi];
    Entity *atk = &w->entities[ev->attacker];
    const XHit *xh = xg_get(w, ev->xg);
    if (xh) {
        Hitbox tmp;
        xg_decode(xh, &tmp);
        bool own = xh->game == SM_GAME_SSB64;
        vx->damage_angle = tmp.angle;
        vx->damage_element = tmp.element;
        // the side the attacker is on: its own positions in the loopback, the XHit's across games
        vx->damage_lr = own ? ((vic->posture.pos.x < atk->posture.pos.x) ? +1 : -1) : (xh->dir > 0.0F ? +1 : -1);
        vx->damage_player = ev->attacker;
        vx->damage_joint = vic->hit.hurt[ev->other].bone;
        vx->damage_index = vic->hit.hurt[ev->other].placement;
        vx->damage_knockback = best;
        bool elec = vx->damage_element == SSB64_ELEMENT_ELECTRIC;
        if (own) {
            // the attacker's electric hitlag multiplier goes back through the boundary (its own game's)
            if (elec) {
                XHitResult r;
                memset(&r, 0, sizeof r);
                r.contact = SM_XC_TOUCH;
                r.native[0] = 1.5F;
                xg_back(w, xh, &r);
                vx->hitlag_mul = 1.5F;
            }
        } else {
            // another game's hitbox: its own hitlag multiplier on ours (the attacker's came back with the hit)
            vx->hitlag_mul = (elec ? 1.5F : 1.0F) * (xh->hitlag_mul > 0.0F ? xh->hitlag_mul : 1.0F);
        }
        return;
    }
    const Hitbox *hb = &atk->hit.hb[ev->hitbox];
    if (atk->kind == SM_KIND_ARTICLE) {
        // a weapon: the direction from its velocity (ref: ftMainProcessHitCollisionStatsMain,
        // nFTHitLogObjectWeapon), the damage credited to its owner (none when it is the victim's own)
        vx->damage_angle = hb->angle;
        vx->damage_element = hb->element;
        f32 v = atk->kin.ch[KIN_SELF].x;
        if (ABSF(v) < 5.0F) vx->damage_lr = (vic->posture.pos.x < atk->posture.pos.x) ? +1 : -1;
        else vx->damage_lr = (v < 0.0F) ? +1 : -1;
        s32 owner = ev->owner;
        vx->damage_player = (owner >= 0 && w->entities[owner].fighter.port != vic->fighter.port) ? owner : -1;
        vx->damage_joint = vic->hit.hurt[ev->other].bone;
        vx->damage_index = vic->hit.hurt[ev->other].placement;
        vx->damage_knockback = best;
        if (vx->damage_element == SSB64_ELEMENT_ELECTRIC) vx->hitlag_mul = 1.5F;
        if (vx->damage_angle == 362) {
            // ref: ftMainGetBumperDamageAngle (the bumper's angle): away from it, at the angle from its centre to the victim's
            // map box centre (truncated to whole degrees)
            f32 dx = vic->posture.pos.x - atk->posture.pos.x;
            vx->damage_lr = (dx < 0.0F) ? +1 : -1;
            if (dx < 0.0F) dx = -dx;
            f32 dy = (vic->posture.pos.y + vic->coll.diamond.side_y) - atk->posture.pos.y;
            vx->damage_angle = (dx == 0.0F) ? 0 : (s32)F_CLC_RTOD32(syUtilsArcTan(dy / dx));
        }
        return;
    }
    vx->damage_angle = hb->angle;
    vx->damage_element = hb->element;
    vx->damage_lr = (vic->posture.pos.x < atk->posture.pos.x) ? +1 : -1;
    vx->damage_player = ev->attacker;
    vx->damage_joint = vic->hit.hurt[ev->other].bone;
    vx->damage_index = vic->hit.hurt[ev->other].placement;
    if (vx->damage_element == SSB64_ELEMENT_ELECTRIC) ssb64_ext(atk)->hitlag_mul = 1.5F;
    vx->damage_knockback = best;
    if (vx->damage_element == SSB64_ELEMENT_ELECTRIC) vx->hitlag_mul = 1.5F;
}

// Oracle feeding (ARCHITECTURE §5.1): "hit.contacts" serves the tick's traced contacts on this
// victim instead of detecting them, so resolution is tested apart from detection and geometry.
// A fed contact by a weapon (its own handlers, ssb64_weapon.c).
static void fed_weapon_contact(World *w, Entity *wp, u8 kind, u32 hb, Entity *e, s32 other)
{
    switch (kind) {
    case SM_HEV_HIT: ssb64_weapon_on_hurt(w, wp, hb, e, (u32)other); break;
    case SM_HEV_SHIELD: ssb64_weapon_on_shield_fed(w, wp, hb, e); break;
    case SM_HEV_CLANK: ssb64_weapon_on_clank_fighter(w, wp, hb, e, (u32)other); break;
    case SM_HEV_REFLECT: ssb64_weapon_on_reflect(w, wp, hb, e); break;
    case SM_HEV_ABSORB: ssb64_weapon_on_absorb(w, wp, hb, e); break;
    default: break;
    }
}

static void rules_detect(World *w, Entity *e)
{
    if (e->kind == SM_KIND_ARTICLE) { ssb64_weapon_detect(w, e); return; }   // wpProcessProcSearchHitWeapon
    if (e->kind != SM_KIND_FIGHTER || ssb64_ext(e)->is_ghost) return;   // ref: ftMainProcSearchHitAll
    u32 from = w->hitlog.n;
    SSB64ContactFeed feed;
    if (oracle(w, e, "hit.contacts", &feed, sizeof feed)) {
        for (u32 i = 0; i < feed.n && i < SSB64_FEED_CONTACTS; i++) {
            u32 hb = (u32)feed.c[i].hitbox;
            if (feed.c[i].item) {   // a weapon, by its trace id
                for (s32 k = 0; k < w->nentities; k++)
                    if (w->entities[k].kind == SM_KIND_ARTICLE && (s32)w->entities[k].art.id == feed.c[i].item - 1)
                        fed_weapon_contact(w, &w->entities[k], feed.c[i].kind, hb, e, feed.c[i].other);
                continue;
            }
            Entity *atk = &w->entities[feed.c[i].attacker];
            if (feed.c[i].kind == SM_HEV_HIT) on_hurt(w, atk, hb, e, (u32)feed.c[i].other);
            else if (feed.c[i].kind == SM_HEV_SHIELD) on_shield(w, atk, hb, e);
            else if (feed.c[i].kind == SM_HEV_CLANK) on_clank(w, atk, hb, e, (u32)feed.c[i].other);
        }
    } else {
        hit_detect_victim(w, e, &kDetect);        // ftMainSearchHitFighter
        ssb64_weapon_detect_fighter(w, e);        // ftMainSearchHitWeapon
    }
    process_hit_stats(w, e, from);
}

// --- Grab (ref: ftMainProcSearchCatch, ftMainSearchFighterCatch, ftMainUpdateCatchStatFighter) ---

static void rules_grab(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    if (e->kind != SM_KIND_FIGHTER || !x->is_catchstatus) return;
    x->search = -1;
    x->search_dist = F32_MAX;
    s8 me = (s8)entity_index(w, e);
    for (s32 oi = 0; oi < w->nentities; oi++) {
        Entity *o = &w->entities[oi];
        // (one player's bodies never grab each other: the partner testbed's; ARCHITECTURE §2.9)
        if (oi == me || o->kind != SM_KIND_FIGHTER || o->fighter.port == e->fighter.port) continue;
        if (ssb64_teammates(w, e, o)) continue;
        if (!entity_peer(o, e)) {
            // another game's fighter, or this game's on the other side of a split (sm_xhit.h): its game answers for its body; the nearest in our units
            if (!xg_grab_crossing(w, e, o)) continue;
            for (int i = 0; i < 4; i++) {
                Hitbox *hb = &e->hit.hb[i];
                if (hb->state == SM_HB_OFF) continue;
                Vec3 p0 = hb->state == SM_HB_SWEPT ? hb->pos_prev : hb->pos;
                if (!xg_grab_reach(w, e, o, p0, hb->pos, hb->radius, (hb->flags & SM_HBF_GROUND) != 0, (hb->flags & SM_HBF_AIR) != 0)) continue;
                f32 d = sm_absf(o->posture.pos.x * xg_unit_ratio(w, o, e) - e->posture.pos.x);
                if (d < x->search_dist || (d == x->search_dist && sm_tiebreak_prefer(w, x->search, oi, SM_TIE_GRAB))) {
                    x->search_dist = d;
                    x->search = (s8)oi;
                }
                break;
            }
            continue;
        }
        SSB64Ext *ox = ssb64_ext(o);
        if (ox->is_ghost || (ox->capture_immune_mask & x->catch_mask)) continue;
        if (w->xholds.n && xg_held_by(w, o) >= 0) continue;   // held by another game's fighter
        if (o->hit.body.timed != SM_HURT_NORMAL || o->hit.body.state != SM_HURT_NORMAL || ox->star_invincible) continue;
        bool done = false;
        for (int i = 0; i < 4 && !done; i++) {
            Hitbox *hb = &e->hit.hb[i];
            if (hb->state == SM_HB_OFF) continue;
            if ((o->situation == SM_GROUND) ? !(hb->flags & SM_HBF_GROUND) : !(hb->flags & SM_HBF_AIR)) continue;
            if (!hitbox_may_hit(hb, (s8)oi)) continue;
            for (int j = 0; j < SM_HURTBOXES; j++) {
                const Hurtbox *hu = &o->hit.hurt[j];
                if (hu->state == SM_HURT_NONE) break;
                if (hu->state == SM_HURT_INTANGIBLE || hu->state == SM_HURT_INVINCIBLE) continue;
                if (!(hu->flags & SM_HURTF_GRABBABLE) || !test_hurt(w, e, hb, o, hu)) continue;
                hitbox_record_group(&e->hit, hb->group, (s8)oi, SM_REC_HURT, 0, ATTACK_RECORDS);
                f32 d = sm_absf(o->posture.pos.x - e->posture.pos.x);
                // equally near: the first in the list (the tiebreak rule may draw)
                if (d < x->search_dist || (d == x->search_dist && sm_tiebreak_prefer(w, x->search, oi, SM_TIE_GRAB))) {
                    x->search_dist = d;
                    x->search = (s8)oi;
                }
                HitEvent *ev = hitlog_add(w, SM_HEV_GRAB, me, (s8)oi);
                if (ev) ev->hitbox = (s8)i;
                done = true;
                break;
            }
        }
    }
    if (x->search >= 0) {
        Entity *v = &w->entities[x->search];
        if (!entity_peer(v, e)) {
            // across games (or to our own body on a split's other side, which the boundary holds as it found it): xgame.grab_priority may
            // make it whiff; the victim takes its own captured pose
            const bool tongue = x->proc_catch == SSB64_PROC_CATCH_YOSHI_N || x->proc_catch == SSB64_PROC_CATCH_YOSHI_AIR_N;   // (Egg Lay's: ssb64_ft_yoshi.c)
            if ((x->proc_catch != SSB64_PROC_CATCH && !tongue) || !xg_capture(w, e, v)) {
                x->search = -1;
                return;
            }
            ssb64_proc_catch(w, e);
            if (tongue) xg_hold_carry(w, v, false);   // (held until the lay, the catch's own end or its let-go: no grab timer)
            return;
        }
        ssb64_proc_catch(w, e);
        ssb64_proc_capture(w, v, e);
    }
}

// --- Resolve: ftMainProcParams as stages --------------------------------------------------------
typedef struct ProcCtx {
    s32 damage;               // what hitlag is computed from (0: no hitlag this tick)
    s32 status_before;
    s32 knockback_paused;     // the damage branch ran
    s32 branch;               // which branch of the else-chain ran (0 = none yet)
    s32 shieldbreak;
    s32 shield_before;
    s32 event;                // the outcome event this tick (log index), -1
} ProcCtx;
_Static_assert(sizeof(ProcCtx) <= sizeof(((HitCtx *)0)->game), "ProcCtx");

static ProcCtx *proc(HitCtx *c) { return (ProcCtx *)c->game; }

// 1. Shield regeneration and the tick's shield damage.
static void stage_shield_health(World *w, Entity *e, HitCtx *c)
{
    (void)w;
    SSB64Ext *x = ssb64_ext(e);
    ProcCtx *p = proc(c);
    p->status_before = e->sm.id;
    p->event = -1;
    s32 health = (s32)e->hit.shield.health;
    p->shield_before = health;
    if (!e->hit.shield.active && health < SHIELD_HEALTH_MAX) {
        x->shield_heal_wait -= 1.0F;
        if (x->shield_heal_wait == 0.0F) {
            health++;
            x->shield_heal_wait = 10.0F;
        }
    }
    health -= x->shield_damage_total;
    if (health <= 0) {
        health = SHIELD_BREAK_HEALTH;
        p->shieldbreak = 1;
    }
    e->hit.shield.health = (f32)health;
}

// 2. Knockback modifiers (crouch cancel, armor), damage, and the reaction.
static void stage_damage(World *w, Entity *e, HitCtx *c)
{
    SSB64Ext *x = ssb64_ext(e);
    ProcCtx *p = proc(c);
    if (x->damage_knockback == 0.0F) return;
    p->branch = 1;
    f32 raw = x->damage_knockback;
    if (e->sm.id == SSB64_ST_SQUAT || e->sm.id == SSB64_ST_SQUATWAIT) x->damage_knockback *= (2.0F / 3.0F);
    x->damage_knockback *= ssb64_1p_kb_mul(w, e, x->damage_player >= 0 ? &w->entities[x->damage_player] : NULL);
    f32 resist = (x->knockback_resist_status < x->knockback_resist_passive) ? x->knockback_resist_passive
                                                                            : x->knockback_resist_status;
    x->damage_knockback -= resist;
    if (x->damage_knockback <= 0.0F) x->damage_knockback = 0.0F;
    s32 pct_before = (s32)e->fighter.percent;
    ssb64_add_percent(e, x->damage_queue);
    ssb64_item_damage_drop(w, e, x->damage_queue);   // (ftParamUpdateDamage's held item)
    HitEvent *ev = hitlog_add(w, SM_HEV_DAMAGE, (s8)x->damage_player, (s8)entity_index(w, e));
    if (ev) {
        ev->source = SM_HSRC_HIT;
        ev->angle = (s16)x->damage_angle;
        ev->game[SSB64_EV_KB_RAW] = (s32)fbits(raw);
        ev->game[SSB64_EV_STATUS_BEFORE] = p->status_before;
        ev->game[SSB64_EV_ELEMENT] = x->damage_element;
        ev->game[SSB64_EV_LR] = x->damage_lr;
        p->event = (s32)(ev - w->hitlog.ev);
        x->damage_event = (s16)p->event;
    }
    (void)pct_before;
    if (e->sm.id == SSB64_ST_YOSHIEGG) ssb64_yoshi_egg_trap(w, e);   // ref: proc_trap (damage_kind None: no reaction)
    else ssb64_damage_update_main(w, e);   // ref: ftCommonDamageUpdateMain (the default damage kind)
    x->damage_event = -1;
    p->damage = x->damage_lag;
    p->knockback_paused = 1;
    if (p->event >= 0) {
        HitEvent *d = &w->hitlog.ev[p->event];
        d->damage = (f32)((s32)e->fighter.percent - pct_before);
        d->game[SSB64_EV_STATUS_AFTER] = e->sm.id;
        d->game[SSB64_EV_PERCENT] = (s32)e->fighter.percent;
    }
}

// 3. Otherwise a shield hit: shield stun, or the break.
static void stage_shield(World *w, Entity *e, HitCtx *c)
{
    SSB64Ext *x = ssb64_ext(e);
    ProcCtx *p = proc(c);
    if (p->branch || x->shield_damage == 0) return;
    p->branch = 2;
    if (p->shieldbreak) ssb64_shieldbreak_set(w, e);
    else ssb64_guard_setoff_set(w, e);
    p->damage = x->shield_damage;
    HitEvent *ev = hitlog_add(w, SM_HEV_SHIELD_RESOLVE, -1, (s8)entity_index(w, e));
    if (ev) {
        ev->damage = (f32)x->shield_damage;
        ev->game[0] = x->shield_damage_total;
        ev->game[1] = p->shield_before;
        ev->game[2] = (s32)e->hit.shield.health;
        ev->game[3] = e->sm.id;
        p->event = (s32)(ev - w->hitlog.ev);
    }
}

// 4. Otherwise pushed by a shield or a clank: the rebound, if one was set.
static void stage_push(World *w, Entity *e, HitCtx *c)
{
    SSB64Ext *x = ssb64_ext(e);
    ProcCtx *p = proc(c);
    if (p->branch || x->attack_shield_push == 0) return;
    p->branch = 3;
    if (x->proc_shield == SSB64_PROC_HIT_CAPTAIN_LW) ssb64_captain_lw_proc_hit(w, e);   // fp->proc_shield
    if (x->attack_rebound != 0.0F && x->catch_partner < 0 && x->capture_partner < 0) {
        ssb64_run_proc_damage(w, e);
        ssb64_rebound_wait_set(w, e);
    }
    p->damage = x->attack_shield_push;
    HitEvent *ev = hitlog_add(w, x->attack_rebound != 0.0F ? SM_HEV_REBOUND : SM_HEV_SHIELD_PUSH, (s8)entity_index(w, e), -1);
    if (ev) {
        ev->damage = (f32)x->attack_shield_push;
        ev->game[0] = x->attack_shield_push;
        ev->game[1] = (s32)fbits(x->attack_rebound);
        ev->game[2] = e->sm.id;
        p->event = (s32)(ev - w->hitlog.ev);
    }
}

// 5. Otherwise the attacker's own hitlag for connecting.
static void stage_attack(World *w, Entity *e, HitCtx *c)
{
    (void)w;
    SSB64Ext *x = ssb64_ext(e);
    ProcCtx *p = proc(c);
    // (or only another game's victims or shields: the hitlag they gave comes in stage_hitlag)
    if (p->branch || (x->attack_damage == 0 && !x->xg_attack)) return;
    p->branch = 4;
    if (x->attack_damage != 0 && x->proc_hit == SSB64_PROC_HIT_CAPTAIN_LW) ssb64_captain_lw_proc_hit(w, e);   // fp->proc_hit
    if (x->attack_damage != 0 && x->proc_hit == SSB64_PROC_HIT_KIRBY_STAR) ssb64_kirby_star_proc_hit(w, e);
    if (x->attack_damage != 0 && x->proc_hit == SSB64_PROC_HIT_HARISEN) ssb64_item_harisen_proc_hit(w, e);
    p->damage = x->attack_damage;
}

// 6. Otherwise the reflector: broken by a weapon stronger than it (ShieldBreakFlyReflector), or it
// turned one (the fighter's own reaction, e.g. Fox's SpecialLwHit). No hitlag either way.
static void stage_reflect(World *w, Entity *e, HitCtx *c)
{
    SSB64Ext *x = ssb64_ext(e);
    ProcCtx *p = proc(c);
    if (p->branch) return;
    if (x->reflect_damage != 0) {
        p->branch = 5;
        // ref: ftCommonShieldBreakFlyReflectorSetStatus: the reflector's burst on its joint, then the fly
        // (not the shield's burst of ftCommonShieldBreakFlyCommonSetStatus)
        if (ssb64_fx_live(w) && x->special_coll) {
            DataPtr sc = data_ptr(world_data(w, SM_GAME_SSB64), x->special_coll);
            Vec3 off = v3(FTSpecialColl_offset_x(sc), FTSpecialColl_offset_y(sc), FTSpecialColl_offset_z(sc));
            ssb64_fx_at(w, e, SSB64_EFX_REFLECT_BREAK, ssb64_fx_joint(e, FTSpecialColl_joint_id(sc), off), x->reflect_lr, 0.0F, 0);
        }
        ssb64_shieldbreak_fly_set(w, e);
    } else if (x->reflect_lr != 0) {
        p->branch = 6;
        ssb64_proc_reflect(w, e);
    } else if (x->absorb_lr != 0) {
        p->branch = 7;
        ssb64_proc_absorb(w, e);   // ref: ftNessSpecialLwProcAbsorb
    }
}

// 7. Hitlag, and clearing the tick's accumulators.
static void stage_hitlag(World *w, Entity *e, HitCtx *c)
{
    SSB64Ext *x = ssb64_ext(e);
    ProcCtx *p = proc(c);
    // across games (sm_xhit.h): the attacker's side takes the hitlag the other games' victims gave it (the
    // longest, with its own contacts' own), and under xgame.hitlag LONGER a victim the longer of the two
    bool xg = (p->branch == 3 || p->branch == 4) && x->xg_attack && x->xg_hitlag >= 0;
    bool xgv = p->branch == 1 && x->xg_victim_lag > 0 && w->rules.xg_hitlag == SM_XG_HITLAG_LONGER;
    if (p->damage != 0 || xg) {
        s32 h = p->damage != 0 ? ssb64_hitlag(w, p->damage, p->status_before, x->hitlag_mul) : 0;
        if (xg && x->xg_hitlag > h) h = x->xg_hitlag;
        if (xgv && x->xg_victim_lag > h) h = x->xg_victim_lag;
        e->fighter.hitlag = h;
        if (e->fighter.hitlag != 0 && p->knockback_paused) x->is_knockback_paused = 1;
        e->input.tap = e->input.release = 0;
        c->hitlag = e->fighter.hitlag;
        if (p->event >= 0) w->hitlog.ev[p->event].hitlag = e->fighter.hitlag;
        x->hitlag_set = 1;
    } else if (p->branch == 1 && p->event >= 0 && w->hitlog.ev[p->event].hitlag < 0) {
        w->hitlog.ev[p->event].hitlag = e->fighter.hitlag;   // a hit of no damage (the song): the game's hitlag stays 0
    }
    x->attack_damage = x->attack_shield_push = 0;
    x->shield_damage = x->shield_damage_total = 0;
    x->damage_lag = x->damage_queue = 0;
    x->damage_kind = 0;
    x->attack_rebound = 0.0F;
    x->damage_knockback = 0.0F;
    x->hitlag_mul = 1.0F;
    x->reflect_lr = x->absorb_lr = 0;
    x->reflect_damage = 0;
    x->xg_attack = 0;
    x->xg_hitlag = -1;
    x->xg_victim_lag = 0;
}

static void stage_begin(World *w, Entity *e, HitCtx *c)
{
    if (e->kind != SM_KIND_FIGHTER) {
        proc(c)->branch = -1;
        if (e->kind == SM_KIND_ARTICLE) ssb64_weapon_resolve(w, e);   // wpProcessProcHitCollisions
        return;
    }
    ssb64_ext(e)->hitlag_set = 0;
    stage_shield_health(w, e, c);
}

// Late: each damage event's attacker-side hitlag, once every fighter has resolved (the attacker
// may resolve after its victim; probes/TRACE.md hitlag_attacker).
static void rules_late(World *w, Entity *e)
{
    if (e->kind != SM_KIND_FIGHTER || !ssb64_ext(e)->hitlag_set) return;
    s8 me = (s8)entity_index(w, e);
    for (u32 i = 0; i < w->hitlog.n; i++) {
        HitEvent *ev = &w->hitlog.ev[i];
        // (another game's victim: its game wrote its own event)
        if (ev->victim >= 0 && w->entities[ev->victim].game != e->game) continue;
        if (ev->kind == SM_HEV_DAMAGE && ev->source == SM_HSRC_HIT && ev->attacker == me) ev->hitlag_attacker = e->fighter.hitlag;
    }
}
static void guard_fighter(HitStage s, World *w, Entity *e, HitCtx *c) { if (proc(c)->branch >= 0) s(w, e, c); }
static void s_damage(World *w, Entity *e, HitCtx *c) { guard_fighter(stage_damage, w, e, c); }
static void s_shield(World *w, Entity *e, HitCtx *c) { guard_fighter(stage_shield, w, e, c); }
static void s_push(World *w, Entity *e, HitCtx *c) { guard_fighter(stage_push, w, e, c); }
static void s_attack(World *w, Entity *e, HitCtx *c) { guard_fighter(stage_attack, w, e, c); }
static void s_reflect(World *w, Entity *e, HitCtx *c) { guard_fighter(stage_reflect, w, e, c); }
static void s_hitlag(World *w, Entity *e, HitCtx *c) { guard_fighter(stage_hitlag, w, e, c); }

// ref: ftMainProcParams, in its order: shield health, then the first of damage / shield stun /
// push-or-rebound / attacker hitlag / reflector, then hitlag for whichever ran.
static const HitStage kResolve[] = { stage_begin, s_damage, s_shield, s_push, s_attack, s_reflect, s_hitlag };

// --- the cross-game boundary (sm_xhit.h; research/crossgame.md §2) --------------------------------------
// SSB64's side: its hitboxes described as XHits (the damage as staled at creation, an integer), what another
// game's hitbox (or, in the loopback, an SSB64 one) does to an SSB64 fighter (on_hurt / on_shield / on_clank
// on the XHit, then process_hit_stats and Resolve from it), and what comes back to an SSB64 attacker. A
// foreign hit's damage is rounded up to SSB64's whole percent; its knockback is SSB64's formula on its
// numbers, times its attacker-side multiplier.

// SSB64's elements 0..6 are the shared enum's first seven (ssb64_states.h), freezing as ice.
static const u16 kElOut[7] = { SM_EL_NORMAL, SM_EL_FIRE, SM_EL_ELECTRIC, SM_EL_SLASH, SM_EL_COIN, SM_EL_ICE, SM_EL_SLEEP };
static u32 xg_element_out(u32 el) { return el < 7 ? kElOut[el] : (SM_EL_OPAQUE | el); }
static s32 xg_element_in(u32 el)
{
    switch (el) {
    case SM_EL_FIRE: return SSB64_ELEMENT_FIRE;
    case SM_EL_ELECTRIC: return SSB64_ELEMENT_ELECTRIC;
    case SM_EL_SLASH: return SSB64_ELEMENT_SLASH;
    case SM_EL_COIN: return SSB64_ELEMENT_COIN;
    case SM_EL_ICE: return SSB64_ELEMENT_FREEZING;
    case SM_EL_NAP: case SM_EL_SLEEP: return SSB64_ELEMENT_SLEEP;
    default: return SSB64_ELEMENT_NORMAL;   // anything else, and other games' own ids
    }
}

// A hit's damage as SSB64 counts it: whole percent, another game's rounded up (as SSB64's staling rounds).
static s32 xg_whole(const XHit *x) { return x->game == SM_GAME_SSB64 ? (s32)x->damage : (s32)(x->damage + 0.999F); }

// native[0] = the hitbox's flags, [1] = its sound bits | element << 16 | state << 24, [2] move, [3] instance.
static void xg_decode(const XHit *x, Hitbox *hb)
{
    memset(hb, 0, sizeof *hb);
    bool own = x->game == SM_GAME_SSB64;
    hb->shape = SM_SHAPE_SPHERE;
    hb->group = x->group;
    hb->angle = x->angle;
    hb->radius = x->radius;
    hb->kbg = x->kbg;
    hb->bkb = x->bkb;
    hb->wkb = x->wkb;
    hb->shield_damage = x->shield_damage;
    hb->hitlag_mul = hb->sdi_mul = 1.0F;
    hb->pos = x->pos;
    hb->pos_prev = x->pos_prev;
    if (own) {
        hb->state = (u8)(x->native[1] >> 24);
        hb->element = (u8)(x->native[1] >> 16);
        hb->game = x->native[1] & 0xFFFFu;
        hb->flags = x->native[0];
        hb->damage = x->damage;
        hb->move = (s32)x->native[2];
        hb->instance = x->native[3];
    } else {
        // another game's: swept from pos_prev (a two-ended hitbox is its segment)
        hb->state = (x->pos.x == x->pos_prev.x && x->pos.y == x->pos_prev.y && x->pos.z == x->pos_prev.z) ? SM_HB_FIRST : SM_HB_SWEPT;
        hb->element = (u8)xg_element_in(x->element);
        hb->flags = ((x->flags & XHF_GROUND) ? SM_HBF_GROUND : 0) | ((x->flags & XHF_AIR) ? SM_HBF_AIR : 0) |
                    ((x->flags & XHF_CLANK) ? SM_HBF_CLANK : 0) | ((x->flags & XHF_REBOUND) ? SM_HBF_REBOUND : 0);
        hb->damage = (f32)xg_whole(x);
        hb->move = -1;
    }
}

// The knockback an SSB64 victim takes from x (ftParamGetCommonKnockback): its own hitboxes' bit for bit;
// another game's with the formula's d as that game has it (kb_damage, not rounded), times its kb_mul.
static f32 xg_kb(World *w, const Entity *vic, const XHit *x, s32 percent, s32 recent)
{
    f32 weight = ATTR(w, (Entity *)vic, weight);
    if (x->game == SM_GAME_SSB64)
        return ssb64_knockback(w, percent, recent, (s32)x->damage, (s32)x->wkb, (s32)x->kbg, (s32)x->bkb, weight);
    f32 kb;
    f32 wmul = sm_param_f(SM_P_SSB64_KB_WEIGHT_MUL, SM_PARAM_COMMON, w->tick), kadd = sm_param_f(SM_P_SSB64_KB_ADD, SM_PARAM_COMMON, w->tick);
    if (x->wkb != 0.0F) {
        kb = ((((((1 + (10.0F * x->wkb * 0.05F)) * weight * wmul) + kadd) * (x->kbg * 0.01F)) + x->bkb) *
              (DAMAGE_RATIO * 0.01F) * HANDICAP_ATK) * HANDICAP_DEF;
    } else {
        f32 add = (f32)(percent + recent);
        kb = (((((((add * 0.1F) + (add * x->kb_damage * 0.05F)) * weight * wmul) + kadd) * (x->kbg * 0.01F)) + x->bkb) *
              (DAMAGE_RATIO * 0.01F) * HANDICAP_ATK) * HANDICAP_DEF;
    }
    kb = kb * (x->kb_mul > 0.0F ? x->kb_mul : 1.0F);
    const f32 km = sm_rule_f(SM_P_RULE_KB_MUL, SM_PARAM_GAME_SSB64, (u32)w->tick);   // (rule.kb.mul: the rhythm fight's mode only; 1 the game's own)
    if (km != 1.0F) kb *= km;
    f32 cap = sm_param_f(SM_P_SSB64_KB_CAP, SM_PARAM_COMMON, w->tick);
    if (kb >= cap) kb = cap;
    return kb;
}

f32 ssb64_xg_knockback(World *w, const Entity *vic, const XHit *x, f32 percent_before)
{
    return xg_kb(w, vic, x, (s32)percent_before, xg_whole(x));
}

static u32 xg_out(World *w, const Entity *atk, const Entity *t, XHit *out)
{
    if (atk->kind == SM_KIND_ARTICLE && t->kind == SM_KIND_FIGHTER) return ssb64_weapon_xg_out(w, atk, t, out);
    if (atk->kind != SM_KIND_FIGHTER || t->kind != SM_KIND_FIGHTER) return 0;
    const SSB64Ext *ax = (const SSB64Ext *)atk->game_ext;
    s8 ai = (s8)entity_index(w, atk), ti = (s8)entity_index(w, t);
    // can_target: grab boxes are the Grab phase's; not my thrower; not the fighter holding the target
    if (ax->is_catchstatus || (ax->throw_partner >= 0 && ax->throw_partner == ti)) return 0;
    if (t->game == SM_GAME_SSB64 && ((const SSB64Ext *)t->game_ext)->capture_partner == ai) return 0;
    f32 tx = t->posture.pos.x * xg_unit_ratio(w, t, atk);
    u32 m = 0;
    for (u32 i = 0; i < SM_HITBOXES; i++) {
        const Hitbox *hb = &atk->hit.hb[i];
        if (hb->state == SM_HB_OFF || hb->state == SM_HB_NEW || (hb->flags & SM_HBF_GRAB)) continue;
        if (!((t->situation == SM_GROUND) ? (hb->flags & SM_HBF_GROUND) : (hb->flags & SM_HBF_AIR))) continue;
        if (!hitbox_may_hit(hb, ti)) continue;
        XHit *x = &out[i];
        memset(x, 0, sizeof *x);
        x->credit = ax->throw_partner >= 0 ? ax->throw_partner : ai;   // a thrown fighter's hitbox is its thrower's
        x->group = hb->group;
        x->element = (u16)xg_element_out(hb->element);
        x->angle = hb->angle;
        // SSB64 clanks only between two grounded fighters
        x->flags = ((hb->flags & SM_HBF_GROUND) ? XHF_GROUND : 0) | ((hb->flags & SM_HBF_AIR) ? XHF_AIR : 0) |
                   (((hb->flags & SM_HBF_CLANK) && atk->situation == SM_GROUND) ? XHF_CLANK : 0) |
                   ((hb->flags & SM_HBF_REBOUND) ? XHF_REBOUND : 0);
        x->damage = hb->damage;
        x->kb_damage = hb->damage;
        x->kbg = hb->kbg;
        x->bkb = hb->bkb;
        x->wkb = hb->wkb;
        x->kb_mul = 1.0F;   // the handicap terms are in SSB64's own formula
        x->hitlag_mul = x->sdi_mul = 1.0F;
        x->shield_damage = hb->shield_damage;
        x->dir = (tx < atk->posture.pos.x) ? 1.0F : -1.0F;   // damage_lr: +1 when the attacker is to the right
        x->priority = hb->damage;
        x->pos = hb->pos;
        x->pos_prev = hb->state == SM_HB_SWEPT ? hb->pos_prev : hb->pos;
        x->radius = hb->radius;
        x->hitlag = ssb64_hitlag(w, (s32)hb->damage, atk->sm.id, hb->element == SSB64_ELEMENT_ELECTRIC ? 1.5F : 1.0F);
        x->native[0] = hb->flags;
        x->native[1] = (hb->game & 0xFFFFu) | (u32)hb->element << 16 | (u32)hb->state << 24;
        x->native[2] = (u32)hb->move;
        x->native[3] = hb->instance;
        m |= 1u << i;
    }
    return m;
}

// What the victim's game decided for one of our hitboxes: the record, and in the loopback the accumulators
// on_hurt / on_shield fill; across games the hitlag that game gave (stage_hitlag), no push (SSB64 has none).
static void xg_back_hook(World *w, Entity *atk, const XHit *x, const XHitResult *r)
{
    if (atk->kind == SM_KIND_ARTICLE) {
        ssb64_weapon_xg_back(w, atk, x, r);
        return;
    }
    if (x->hitbox < 0 || x->target < 0) return;
    SSB64Ext *ax = ssb64_ext(atk);
    const Hitbox *hb = &atk->hit.hb[x->hitbox];
    if (r->contact == SM_XC_TOUCH) {
        // process_hit_stats: an electric hit's attacker hitlag multiplier
        if (!r->cross && r->native[0] != 0.0F) ax->hitlag_mul = r->native[0];
        return;
    }
    if (r->contact != SM_XC_HIT && r->contact != SM_XC_SHIELD) return;
    bool hit = r->contact == SM_XC_HIT;
    hitbox_record_group(&atk->hit, hb->group, x->target, hit ? SM_REC_HURT : SM_REC_SHIELD, 0, ATTACK_RECORDS);
    if (!r->cross) {
        if (hit) {
            if (ax->attack_damage < r->dealt) ax->attack_damage = r->dealt;
        } else if (ax->attack_shield_push < r->dealt) {
            ax->attack_shield_push = r->dealt;
        }
    } else {
        ax->xg_attack = 1;
        if (r->hitlag > ax->xg_hitlag) ax->xg_hitlag = r->hitlag;
    }
    if (hit) {
        if (r->counted) {
            // the thrower's queue for a thrown fighter's hitbox (ftMainUpdateDamageStatFighter)
            Entity *owner = ax->throw_partner >= 0 ? &w->entities[ax->throw_partner] : atk;
            ssb64_stale_push(owner, &w->entities[x->target], hb->move, hb->instance);
        }
        // ref: ftMainPlayHitSFX. Another game's fighter hit: the swing stops here, the sound is the boundary's routing's
        // (xg_sound_hit, from the victim's game: crossgame.md §2.13)
        if (r->cross) ssb64_sfx_stop_swing(w, atk);
        else ssb64_sfx_hit(w, atk, hb->game);
    }
}

static bool xg_test_shield(World *w, Entity *vic, const XHit *x)
{
    Hitbox hb;
    xg_decode(x, &hb);
    return in_range(w, NULL, &hb, vic) && test_shield(w, NULL, &hb, vic);
}

static bool xg_test_hurt(World *w, Entity *vic, const XHit *x, u32 hurt)
{
    Hitbox hb;
    xg_decode(x, &hb);
    return in_range(w, NULL, &hb, vic) && test_hurt(w, NULL, &hb, vic, &vic->hit.hurt[hurt]);
}

// (the attacker's hitbox against the tester's, as ftMainSearchHitFighter orders them)
static bool xg_test_clank(World *w, const XHit *mine, const XHit *theirs)
{
    Hitbox a, b;
    xg_decode(theirs, &a);
    xg_decode(mine, &b);
    return test_clank(w, NULL, &a, NULL, &b);
}

// A hit (on_hurt) or a shield contact (on_shield) on an SSB64 fighter; another game's attacker is told the
// hitlag SSB64 gives its own (ftParamGetHitLag on the damage).
static void xg_in(World *w, Entity *vic, const XHit *x, u8 kind, u32 hurt)
{
    Hitbox hb;
    xg_decode(x, &hb);
    SSB64Ext *vx = ssb64_ext(vic);
    const Entity *atk = &w->entities[x->attacker];
    bool own = x->game == SM_GAME_SSB64, cross = xg_cross(atk, vic);
    s8 vi = (s8)entity_index(w, vic);
    s32 dmg = xg_whole(x);
    XHitResult r;
    memset(&r, 0, sizeof r);
    r.hitlag = -1;
    if (kind == SM_XC_SHIELD) {
        HitEvent *ev = hitlog_add(w, SM_HEV_SHIELD, x->attacker, vi);
        if (ev) {
            ev->hitbox = x->hitbox;
            ev->damage = x->damage;
            ev->game[0] = (s32)x->shield_damage;
            ev->xg = x->self;
        }
        vx->shield_damage_total += dmg + (s32)x->shield_damage;
        if (vx->shield_damage < dmg) {
            vx->shield_damage = dmg;
            vx->shield_lr = own ? ((vic->posture.pos.x < atk->posture.pos.x) ? +1 : -1) : (x->dir > 0.0F ? +1 : -1);
            vx->shield_player = atk->fighter.port;
        }
        r.contact = SM_XC_SHIELD;
        r.record = SM_REC_SHIELD;
        r.counted = 1;
        r.dealt = dmg;
        if (cross) r.hitlag = ssb64_hitlag(w, dmg, -1, 1.0F);   // SSB64's attacker on a shield (no push)
        xg_back(w, x, &r);
        return;
    }
    const Hurtbox *hu = &vic->hit.hurt[hurt];
    s32 damage = ssb64_captured_damage(vic, dmg);
    HitEvent *ev = hitlog_add(w, SM_HEV_HIT, x->attacker, vi);
    if (ev) {
        ev->hitbox = x->hitbox;
        ev->other = (s8)hurt;
        ev->damage = x->damage;
        ev->game[1] = vic->hit.body.timed;
        ev->game[2] = vic->hit.body.state;
        ev->game[3] = hu->state;
        ev->xg = x->self;
    }
    r.contact = SM_XC_HIT;
    r.record = SM_REC_HURT;
    r.dealt = damage;
    if (cross) {
        // (times the pair's hitlag multiplier, xg.hit.hitlag_mul, as on this victim's own freeze through XHit.hitlag_mul)
        f32 hm = hb.element == SSB64_ELEMENT_ELECTRIC ? 1.5F : 1.0F, pm = xg_hit_hitlag_mul(w, atk, vic);
        if (pm != 1.0F) hm *= pm;
        r.hitlag = ssb64_hitlag(w, damage, -1, hm);
    }
    if (vic->hit.body.timed == SM_HURT_NORMAL && vic->hit.body.state == SM_HURT_NORMAL && hu->state == SM_HURT_NORMAL &&
        !ssb64_ext(vic)->star_invincible) {
        if (ssb64_take_damage(vic, &damage)) {
            if (ev) ev->game[0] = 1;
            r.counted = 1;
            if (cross && x->hitlag > vx->xg_victim_lag) vx->xg_victim_lag = x->hitlag;
        }
    }
    // another game's hit: its sound is the attacker's game's (crossgame.md §2.13)
    if (cross) xg_sound_hit(w, vic, x);
    xg_back(w, x, &r);
}

// One side of a clank (on_clank): the tester logs it as SSB64 does (the scanning fighter first); each side
// stops and rebounds unless its damage beats the other's by 10.
static void xg_clank(World *w, Entity *self, const XHit *mine, Entity *other, const XHit *theirs, bool tester)
{
    s8 o = (s8)entity_index(w, other), si = (s8)entity_index(w, self);
    bool own = !xg_cross(self, other);
    if (tester) {
        HitEvent *ev = hitlog_add(w, SM_HEV_CLANK, si, o);
        if (ev) {
            ev->hitbox = mine->hitbox;
            ev->other = theirs->hitbox;
            ev->damage = mine->priority;
            ev->game[0] = (s32)mine->priority;
            ev->game[1] = (s32)theirs->priority;
            ev->xg = theirs->self;
        }
    }
    if ((mine->priority - 10.0F) < theirs->priority) {
        hitbox_record_group(&self->hit, mine->group, o, SM_REC_CLANK, theirs->group, ATTACK_RECORDS);
        s32 lr = own ? ((self->posture.pos.x < other->posture.pos.x) ? +1 : -1) : (theirs->dir > 0.0F ? +1 : -1);
        set_rebound_lr(self, &self->hit.hb[mine->hitbox], lr);
    }
}

// fighter.hitlag counts down at the start of a tick (ssb64_game.c act); it moves on the tick it reaches 0
static s32 xg_hitlag_left(const World *w, const Entity *e)
{
    (void)w;
    return e->fighter.hitlag;
}

// Another game's article turned by an SSB64 reflector: reflect_lr, which Resolve's stage_reflect turns into
// the reflector's own reaction (ssb64_proc_reflect: Fox's SpecialLwHit), as ssb64_weapon_on_reflect sets it.
static void xg_reflected(World *w, Entity *e, const XHit *h, bool absorbed)
{
    if (absorbed || h->attacker < 0) return;
    const Entity *a = &w->entities[h->attacker];
    ssb64_ext(e)->reflect_lr = (e->posture.pos.x < a->posture.pos.x * xg_unit_ratio(w, a, e)) ? +1 : -1;
}

// Held by another game's fighter (sm_xhit.h): its captured motion and the motion's events only.
static void xg_held(World *w, Entity *e)
{
    e->sm.frame++;
    ssb64_play_anim_events(w, e);
}

// SSB64's grab has no mash: its throw timer (throw_wait) throws on its own.
static bool xg_hold_timer(const World *w, const Entity *g, const Entity *v, f32 *frames, f32 *dec, f32 *mash)
{
    (void)w, (void)g, (void)v, (void)frames, (void)dec, (void)mash;
    return false;
}

// --- hit sounds across games (crossgame.md §2.13; cosmetic) ---------------------------------------------------------
// SSB64's hit sound kinds (dFTMainHitCollisionFGMs' rows: punch, kick, coin, burn, shock, slash, fan, bat) and the shared ones.
static const u8 kSndOut[8] = { SM_SK_PUNCH, SM_SK_KICK, SM_SK_COIN, SM_SK_FIRE, SM_SK_ELECTRIC, SM_SK_SLASH, SM_SK_FAN, SM_SK_BAT };
static u32 snd_in(u32 shared)
{
    switch (shared) {
    case SM_SK_KICK: return 1;
    case SM_SK_COIN: return 2;
    case SM_SK_FIRE: case SM_SK_BOMB: return 3;
    case SM_SK_ELECTRIC: case SM_SK_MAGIC: return 4;   // (PSI's sparks are shocks in SSB64)
    case SM_SK_SLASH: return 5;
    case SM_SK_FAN: return 6;
    case SM_SK_BAT: case SM_SK_HEAVY: return 7;
    default: return 0;   // punch, and the kinds SSB64 has no sound for (ice, water)
    }
}

// A fighter's hitbox: its sound bits (Hitbox.game: kind << 4 | level) ride in native[1]; a throw's hit (hitbox -1) and a
// weapon have no kind (a weapon plays its own FGM id)
static u32 xg_sound_kind(const World *w, const Entity *atk, const XHit *h)
{
    (void)w;
    if (atk->kind != SM_KIND_FIGHTER || h->hitbox < 0) return 0;
    u32 g = h->native[1] & 0xFFu, kind = (g >> 4) & 0xF, level = g & 0xF;
    return kind < 8 && level < 3 ? xsnd(kSndOut[kind], level) : 0;
}

static bool xg_play_hit(World *w, Entity *emitter, const Entity *atk, const XHit *h, bool native, u32 ks)
{
    if (native) {
        if (atk->kind == SM_KIND_ARTICLE) return ssb64_sfx_hit_id(w, emitter, ssb64_weapon_hit_fgm(w, atk));   // (func_800269C0(fgm_id))
        if (h->hitbox < 0) return false;
        u32 g = h->native[1] & 0xFFu;
        return ssb64_sfx_hit_kind(w, emitter, (g >> 4) & 0xF, g & 0xF);   // ref: ftMainPlayHitSFX
    }
    u32 lv = xsnd_level(ks);
    return ssb64_sfx_hit_kind(w, emitter, snd_in(xsnd_kind(ks)), lv > 2 ? 2 : lv);
}

const XgRules kSSB64XgRules = {
    .sound_kind = xg_sound_kind,
    .play_hit = xg_play_hit,
    .clank_later_only = 1,
    .ledge_trump = 0,
    .grab_priority = SM_XG_GRAB_WINS,   // (the grab search runs first: ftMainProcSearchCatch)
    .articles = 1,
    .capturable = ssb64_xg_capturable,
    .capture = ssb64_xg_capture,
    .held = xg_held,
    .hold_anchor = ssb64_xg_hold_anchor,
    .held_hit = ssb64_xg_held_hit,
    .release = ssb64_xg_release,
    .egg = ssb64_xg_egg,
    .hold_point = ssb64_xg_hold_point,
    .holding = ssb64_xg_holding,
    .let_go = ssb64_xg_let_go,
    .hold_timer = xg_hold_timer,
    .reflected = xg_reflected,
    .out = xg_out,
    .back = xg_back_hook,
    .test_shield = xg_test_shield,
    .test_hurt = xg_test_hurt,
    .test_clank = xg_test_clank,
    .in = xg_in,
    .clank = xg_clank,
    .ledge_held = ssb64_ledge_held,
    .ledge_release = ssb64_ledge_release,
    .hitlag_left = xg_hitlag_left,
};

const HitRules kSSB64HitRules = {
    .place = rules_place,
    .grab = rules_grab,
    .detect = rules_detect,
    .resolve = { kResolve, SM_ARRAY_COUNT(kResolve) },
    .late = rules_late,
};

// --- trace export (probes/TRACE.md §2.1, as probes/n64/ssb64_probe.c prints it) -------------------

static const char *hs_name(s32 h)
{
    switch (h) {
    case SM_HURT_NONE: return "none";
    case SM_HURT_NORMAL: return "normal";
    case SM_HURT_INVINCIBLE: return "invincible";
    case SM_HURT_INTANGIBLE: return "intangible";
    default: return "?";
    }
}

static void f3(FILE *o, const char *k, Vec3 v) { fprintf(o, "\"%s\":[%.9g,%.9g,%.9g]", k, v.x, v.y, v.z); }

void ssb64_trace_hits(const World *w, const Entity *e, FILE *o)
{
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    bool grab = x->is_catchstatus;
    fprintf(o, "\"%s\":[", grab ? "grabboxes" : "hitboxes");
    int first = 1;
    for (int i = 0; i < 4; i++) {
        const Hitbox *hb = &e->hit.hb[i];
        if (hb->state == SM_HB_OFF) continue;
        fprintf(o, "%s{\"id\":%d,\"group\":%u,\"bone\":%d,", first ? "" : ",", i, hb->group, hb->bone);
        f3(o, "pos", hb->pos);
        fputc(',', o);
        f3(o, "pos_prev", hb->pos_prev);
        fprintf(o, ",\"size\":%.9g,\"damage\":%d,\"angle\":%d,\"kbg\":%d,\"bkb\":%d,\"wkb\":%d,\"element\":%u,"
                   "\"shield_damage\":%d,\"flags\":[",
                hb->radius, (int)hb->damage, hb->angle, (int)hb->kbg, (int)hb->bkb, (int)hb->wkb, hb->element,
                (int)hb->shield_damage);
        int nf = 0;
        if (hb->flags & SM_HBF_GROUND) fprintf(o, "%s\"ground\"", nf++ ? "," : "");
        if (hb->flags & SM_HBF_AIR) fprintf(o, "%s\"air\"", nf++ ? "," : "");
        if (hb->flags & SM_HBF_REBOUND) fprintf(o, "%s\"rebound\"", nf++ ? "," : "");
        if (hb->flags & SM_HBF_SCALE_OFFSET) fprintf(o, "%s\"scale_pos\"", nf++ ? "," : "");
        fputs("],\"hit\":[", o);
        int nh = 0;
        for (int r = 0; r < ATTACK_RECORDS; r++) {
            const HitRecord *rec = &hb->rec[r];
            if (rec->victim < 0 || !(rec->flags & (SM_REC_HURT | SM_REC_SHIELD))) continue;
            fprintf(o, "%s%d", nh++ ? "," : "", w->entities[rec->victim].fighter.port);
        }
        fprintf(o, "],\"x\":{\"ssb64\":{\"state\":%u,", hb->state);
        f3(o, "offset", hb->offset);
        fprintf(o, ",\"motion_attack_id\":%d,\"motion_count\":%u}}}", hb->move, hb->instance);
        first = 0;
    }
    if (grab) fputs("],\"hitboxes\":[", o);
    fputs("],\"hurtboxes\":[", o);
    for (int i = 0; i < SM_HURTBOXES; i++) {
        const Hurtbox *h = &e->hit.hurt[i];
        if (h->state == SM_HURT_NONE) break;
        fprintf(o, "%s{\"id\":%d,\"bone\":%d,\"shape\":\"box\",", i ? "," : "", i, h->bone);
        f3(o, "offset", h->a);
        fputc(',', o);
        f3(o, "size", h->b);
        fputc(',', o);
        f3(o, "pos", h->pos);
        fprintf(o, ",\"state\":\"%s\",\"x\":{\"ssb64\":{\"placement\":%u,\"grabbable\":%d}}}", hs_name(h->state),
                h->placement, (h->flags & SM_HURTF_GRABBABLE) ? 1 : 0);
    }
    s32 best = e->hit.body.state;
    if (best < e->hit.body.timed) best = e->hit.body.timed;
    if (x->star_invincible && best < SM_HURT_INVINCIBLE) best = SM_HURT_INVINCIBLE;
    fprintf(o, "],\"body\":{\"state\":\"%s\",\"intangible\":%d,\"invincible\":%d,\"x\":{\"ssb64\":{\"hitstatus\":%u,"
               "\"star_hitstatus\":%u,\"special_hitstatus\":%u,\"star_invincible\":%u,\"ghost\":%u}}},",
            hs_name(best), e->hit.body.intangible, e->hit.body.invincible, e->hit.body.state, x->star_invincible ? 2u : 1u,
            e->hit.body.timed, (unsigned)x->star_tics, x->is_ghost);
    fprintf(o, "\"shield\":{\"active\":%s,\"health\":%d", e->hit.shield.active ? "true" : "false", (int)e->hit.shield.health);
    if (x->tree.present[SSB64_JOINT_YROTN]) fprintf(o, ",\"size\":%.9g", e->pose.bone[SSB64_JOINT_YROTN].s.x);
    fputs("},", o);
    // The reflector (FTStruct.is_reflect and its FTSpecialColl), only while it is up.
    if (x->is_reflect && x->special_coll) {
        DataPtr sc = data_ptr(world_data(w, SM_GAME_SSB64), x->special_coll);
        fprintf(o, "\"reflect\":{\"active\":true,\"size\":%.9g,\"x\":{\"ssb64\":{\"kind\":%d,\"joint\":%d,",
                FTSpecialColl_size_x(sc), FTSpecialColl_kind(sc), FTSpecialColl_joint_id(sc));
        f3(o, "offset", v3(FTSpecialColl_offset_x(sc), FTSpecialColl_offset_y(sc), FTSpecialColl_offset_z(sc)));
        fputc(',', o);
        f3(o, "size", v3(FTSpecialColl_size_x(sc), FTSpecialColl_size_y(sc), FTSpecialColl_size_z(sc)));
        fprintf(o, ",\"damage_resist\":%d}}},", FTSpecialColl_damage_resist(sc));
    }
    fputs("\"stale\":{\"queue\":[", o);
    for (int i = 0; i < STALE_QUEUE; i++)
        fprintf(o, "%s{\"move\":%d,\"instance\":%u}", i ? "," : "", e->hit.stale.e[i].move, e->hit.stale.e[i].instance);
    fprintf(o, "],\"next\":%u},", e->hit.stale.next);
}

void ssb64_trace_events(const World *w, FILE *o)
{
    const HitLog *l = &w->hitlog;
    if (!l->n) return;
    fputs(",\"events\":[", o);
    static const char *kNames[] = { "hit", "shield", "clank", "grab", "reflect", "absorb", "damage", "shield_resolve",
                                    "shield_push", "rebound" };
    for (u32 i = 0; i < l->n; i++) {
        const HitEvent *e = &l->ev[i];
        fprintf(o, "%s{\"type\":\"%s\"", i ? "," : "", kNames[e->kind]);
        // A weapon's contact names its owner as the attacker (the credit at the contact) and its id
        // (probes/TRACE.md §2.2); a weapon-against-weapon clank names the other weapon too.
        s32 item = SM_HEV_IS_CONTACT(e->kind) ? e->game[SSB64_EV_ITEM] : 0;
        s32 vitem = e->kind == SM_HEV_CLANK ? e->game[6] : 0;
        s32 aport = e->attacker >= 0 ? w->entities[e->attacker].fighter.port : -1;
        if (item) aport = e->owner >= 0 ? w->entities[e->owner].fighter.port : -1;
        if (aport >= 0) fprintf(o, ",\"attacker\":%d", aport);
        if (item) fprintf(o, ",\"attacker_item\":%d", item - 1);
        if (vitem) {
            s32 vport = -1;
            for (s32 k = 0; k < w->nentities; k++)
                if (w->entities[k].kind == SM_KIND_ARTICLE && (s32)w->entities[k].art.id == vitem - 1)
                    vport = article_credit_port(w, k);
            if (vport >= 0) fprintf(o, ",\"victim\":%d", vport);
            fprintf(o, ",\"victim_item\":%d", vitem - 1);
        } else if (e->victim >= 0) {
            fprintf(o, ",\"victim\":%d", w->entities[e->victim].fighter.port);
        }
        switch (e->kind) {
        case SM_HEV_REFLECT:
        case SM_HEV_ABSORB:
            fprintf(o, ",\"damage\":%d,\"x\":{\"ssb64\":{\"damage_resist\":%d}}", (int)e->damage, e->game[0]);
            break;
        case SM_HEV_HIT:
            fprintf(o, ",\"hitbox\":%d,\"hurtbox\":%d,\"damage\":%d", e->hitbox, e->other, (int)e->damage);
            break;
        case SM_HEV_SHIELD:
            fprintf(o, ",\"hitbox\":%d,\"damage\":%d,\"x\":{\"ssb64\":{\"shield_damage\":%d}}", e->hitbox, (int)e->damage,
                    e->game[0]);
            break;
        case SM_HEV_CLANK:
            fprintf(o, ",\"hitbox\":%d,\"victim_hitbox\":%d,\"x\":{\"ssb64\":{\"damage\":%d,\"victim_damage\":%d}}",
                    e->hitbox, e->other, e->game[0], e->game[1]);
            break;
        case SM_HEV_GRAB:
            fprintf(o, ",\"hitbox\":%d", e->hitbox);
            break;
        case SM_HEV_DAMAGE:
            fprintf(o, ",\"damage\":%d", (int)e->damage);
            if (e->hitstun >= 0) fprintf(o, ",\"knockback\":%.9g", e->knockback);
            fprintf(o, ",\"angle\":%d", e->angle);
            if (e->hitlag >= 0) fprintf(o, ",\"hitlag\":%d", e->hitlag);
            if (e->hitlag_attacker >= 0) fprintf(o, ",\"hitlag_attacker\":%d", e->hitlag_attacker);
            if (e->hitstun >= 0)
                fprintf(o, ",\"hitstun\":%d,\"launch\":[%.9g,%.9g]", e->hitstun, e->launch.x, e->launch.y);
            fprintf(o, ",\"source\":\"%s\",\"x\":{\"ssb64\":{", e->source == SM_HSRC_THROW ? "throw" : "hit");
            if (e->source != SM_HSRC_THROW)
                fprintf(o, "\"knockback_raw\":%.9g,\"status_before\":%d,", bitsf((u32)e->game[SSB64_EV_KB_RAW]),
                        e->game[SSB64_EV_STATUS_BEFORE]);
            fprintf(o, "\"element\":%d,\"lr\":%d,\"percent\":%d,\"status\":%d", e->game[SSB64_EV_ELEMENT],
                    e->game[SSB64_EV_LR], e->game[SSB64_EV_PERCENT], e->game[SSB64_EV_STATUS_AFTER]);
            if (e->hitstun >= 0)
                fprintf(o, ",\"launch_ground\":%.9g,\"damage_index\":%d,\"status_replace\":%d", bitsf((u32)e->game[SSB64_EV_GROUND]),
                        e->game[SSB64_EV_INDEX] & 0xFF, (s16)(e->game[SSB64_EV_INDEX] >> 16));
            fputs("}}", o);
            break;
        case SM_HEV_SHIELD_RESOLVE:
            fprintf(o, ",\"damage\":%d,\"hitlag\":%d,\"x\":{\"ssb64\":{\"shield_damage_total\":%d,\"shield_before\":%d,"
                       "\"shield_after\":%d,\"status\":%d}}",
                    (int)e->damage, e->hitlag, e->game[0], e->game[1], e->game[2], e->game[3]);
            break;
        case SM_HEV_SHIELD_PUSH:
        case SM_HEV_REBOUND:
            fprintf(o, ",\"hitlag\":%d,\"x\":{\"ssb64\":{\"shield_push\":%d,\"rebound\":%.9g,\"status\":%d}}", e->hitlag,
                    e->game[0], bitsf((u32)e->game[1]), e->game[2]);
            break;
        default:
            break;
        }
        fputc('}', o);
    }
    fputc(']', o);
}
