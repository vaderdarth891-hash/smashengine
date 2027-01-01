// ssb64_damage.c — SSB64's damage, knockdown and match-flow states: the launch every hit and
// throw goes through, the damage reactions (Damage*, DamageFly*, DamageE*, WallDamage), knockdowns
// (DownBounce, DownWait, DownStand, DownForward/Back, DownAttack), techs (Passive, PassiveStand),
// clank rebounds (ReboundWait, Rebound), and KO and respawn (Dead*, Rebirth*).
// Each follows the decomp's status of the same name (`// ref:`).
#include <string.h>

#include "sm_kopredict.h"
#include "sm_param.h"
#include "sm_split.h"
#include "ssb64_effect.h"
#include "ssb64_env.h"
#include "ssb64_item.h"
#include "ssb64_math.h"
#include "ssb64_sound.h"
#include "ssb64_states.h"

#define DAMAGE_SMASH_DI_BUFFER_TICS_MAX 4       // FTCOMMON_DAMAGE_SMASH_DI_*
#define DAMAGE_SMASH_DI_RANGE_MIN 53
#define DAMAGE_SMASH_DI_RANGE_MUL 2.1F          // US (JP 1.5)
#define DAMAGE_SAKURAI_KNOCKBACK_LOW 32.0F
#define DAMAGE_SAKURAI_ANGLE_HIGH_GD 42.5F
#define DAMAGE_LEVEL_HITSTUN_LOW 12.0F
#define DAMAGE_LEVEL_HITSTUN_MID 24.0F
#define DAMAGE_LEVEL_HITSTUN_HIGH 32.0F
#define DAMAGE_FLYROLL_DAMAGE_MIN 100
#define DAMAGE_CATCH_RELEASE_THRESHOLD 6
#define CLIFF_CATCH_WAIT 30
#define DOWNWAIT_STAND_WAIT 180
#define DOWNWAIT_STAND_STICK_RANGE_MIN 20
#define DOWNBOUNCE_ATTACK_BUFFER 60
#define DOWN_FORWARD_BACK_RANGE_MIN 20
#define PASSIVE_BUFFER_TICS_MAX 20
#define PASSIVE_F_OR_B_RANGE 20
#define STICKBUFFER_TICS_MAX 254
#define ZTRIGLAST_TICS_MAX 65536
#define DEAD_WAIT 45
#define DEADUP_WAIT 180                           // FTCOMMON_DEADUP_WAIT
#define DEADUPSTAR_VEL_Z -83.333336F              // FTCOMMON_DEADUPSTAR_VEL_Z
#define WALLDAMAGE_INTANGIBLE_TIMER 15            // FTCOMMON_WALLDAMAGE_INTANGIBLE_TIMER
#define REBIRTH_HALO_LOWER_WAIT 90
#define REBIRTH_HALO_DESPAWN_WAIT 390
#define REBIRTH_HALO_STAND_WAIT 75
#define REBIRTH_INVINCIBLE_FRAMES 120            // FTCOMMON_REBIRTH_INVINCIBLE_FRAMES (2 seconds)

// ref: ftcommondamage.c dFTCommonDamageStatusGroundIDs / AirIDs [level][hurtbox placement]
static const s32 kGroundIDs[4][3] = {
    { SSB64_ST_DAMAGELW1, SSB64_ST_DAMAGEN1, SSB64_ST_DAMAGEHI1 },
    { SSB64_ST_DAMAGELW2, SSB64_ST_DAMAGEN2, SSB64_ST_DAMAGEHI2 },
    { SSB64_ST_DAMAGELW3, SSB64_ST_DAMAGEN3, SSB64_ST_DAMAGEHI3 },
    { SSB64_ST_DAMAGEFLYLW, SSB64_ST_DAMAGEFLYN, SSB64_ST_DAMAGEFLYHI },
};
static const s32 kAirIDs[4][3] = {
    { SSB64_ST_DAMAGEAIR1, SSB64_ST_DAMAGEAIR1, SSB64_ST_DAMAGEAIR1 },
    { SSB64_ST_DAMAGEAIR2, SSB64_ST_DAMAGEAIR2, SSB64_ST_DAMAGEAIR2 },
    { SSB64_ST_DAMAGEAIR3, SSB64_ST_DAMAGEAIR3, SSB64_ST_DAMAGEAIR3 },
    { SSB64_ST_DAMAGEFLYLW, SSB64_ST_DAMAGEFLYN, SSB64_ST_DAMAGEFLYHI },
};

static f32 mag3(Vec3 v) { return sm_sqrtf((v.x * v.x) + (v.y * v.y) + (v.z * v.z)); }

// ref: sys/vector.c syVectorAngleDiff3D
static f32 angle_diff(Vec3 a, Vec3 b)
{
    f32 m = mag3(a) * mag3(b);
    if (m == 0.0F) return 0.0F;
    f32 c = ((a.x * b.x) + (a.y * b.y) + (a.z * b.z)) / m;
    if (c > 1.0F) c = 1.0F;
    if (c < -1.0F) c = -1.0F;
    return syUtilsArcCos(c);
}

// ref: ftCommonDamageGetKnockbackAngle
static f32 knockback_angle(s32 angle, bool air, f32 kb)
{
    if (angle != 361) return F_CLC_DTOR32(angle);
    if (air) return F_CLC_DTOR32(43.0F);
    if (kb < DAMAGE_SAKURAI_KNOCKBACK_LOW) return 0.0F;
    f32 a = F_CLC_DTOR32((((kb - DAMAGE_SAKURAI_KNOCKBACK_LOW) / 0.099998474F) * DAMAGE_SAKURAI_ANGLE_HIGH_GD) + 1.0F);
    if (a > F_CLC_DTOR32(DAMAGE_SAKURAI_ANGLE_HIGH_GD)) a = F_CLC_DTOR32(DAMAGE_SAKURAI_ANGLE_HIGH_GD);
    return a;
}

// ref: ftCommonDamageGetDamageLevel
static s32 damage_level(f32 hitstun)
{
    if (hitstun < DAMAGE_LEVEL_HITSTUN_LOW) return 0;
    if (hitstun < DAMAGE_LEVEL_HITSTUN_MID) return 1;
    if (hitstun < DAMAGE_LEVEL_HITSTUN_HIGH) return 2;
    return 3;
}

// ref: ftCommonDamageFlyRollUpdateModelPitch: joint 4 pitches along the flight
void ssb64_damage_flyroll_pitch(Entity *e)
{
    Vec3 va = S64_VEL_AIR(e), vd = S64_VEL_DAMAGE(e);
    e->pose.bone[SSB64_JOINT_COMMON].r[0] = syUtilsArcTan2(va.x + vd.x, va.y + vd.y) * (f32)S64_LR(e);
}

// ref: ftcommondamage.c ftCommonDamageInitDamageVars
void ssb64_damage_launch(World *w, Entity *e, s32 status_replace, s32 damage, f32 kb, s32 angle_start, s32 lr, s32 index,
                         s32 element, s32 attacker, bool from_throw)
{
    SSB64Ext *x = ssb64_ext(e);
    bool air = e->situation != SM_GROUND;
    f32 angle = knockback_angle(angle_start, air, kb);
    f32 vel_x = __cosf(angle) * kb;
    f32 vel_y = __sinf(angle) * kb;
    f32 hitstun = kb / sm_param_f(SM_P_SSB64_HITSTUN_DIV, SM_PARAM_COMMON, w->tick);   // ref: ftParamGetHitStun
    s32 hitstun_tics = (s32)hitstun;
    if (hitstun_tics == 0) hitstun_tics = 1;
    s32 level = damage_level(hitstun);
    if (status_replace != -1) level = 3;
    if (index < 0 || index > 2) index = 1;
    S64_LR(e) = lr;
    s32 st;
    Vec3 *vd = &S64_VEL_DAMAGE(e);
    if (air) {
        st = kAirIDs[level][index];
        vd->x = -vel_x * (f32)lr;
        vd->y = vel_y;
        S64_VEL_DAMAGE_GROUND(e) = 0.0F;
    } else {
        Vec3 v = v3(-vel_x * (f32)lr, vel_y, 0.0F);
        f32 diff = angle_diff(v3(e->coll.floor_normal.x, e->coll.floor_normal.y, 0.0F), v);
        st = kGroundIDs[level][index];
        if (diff < F_CST_DTOR32(90.0F)) {
            ssb64s_set_air(e);
            vd->x = v.x;
            vd->y = v.y;
            S64_VEL_DAMAGE_GROUND(e) = 0.0F;
        } else if (level == 3) {
            ssb64s_set_air(e);
            vd->x = v.x;
            vd->y = (diff > F_CST_DTOR32(100.0F)) ? (-v.y * 0.8F) : v.y;   // bounces off the floor
            if (diff > F_CST_DTOR32(100.0F)) {   // the bounce's wave and shake (cosmetic)
                ssb64_fx_param(w, e, SSB64_EFK_IMPACT_WAVE, SSB64_JOINT_TOPN, v3(0.0F, 0.0F, 0.0F));
                ssb64_fx_param(w, e, SSB64_EFK_QUAKE_MAG0, SSB64_JOINT_TOPN, v3(0.0F, 0.0F, 0.0F));
            }
            S64_VEL_DAMAGE_GROUND(e) = 0.0F;
        } else {
            S64_VEL_DAMAGE_GROUND(e) = -vel_x * (f32)lr;
            vd->x = e->coll.floor_normal.y * (-vel_x * (f32)lr);
            vd->y = -e->coll.floor_normal.x * (-vel_x * (f32)lr);
        }
    }
    S64_VEL_AIR(e) = v3(0.0F, 0.0F, 0.0F);
    S64_VEL_GROUND(e).x = 0.0F;
    s32 st_var = st;
    if (level == 3 && e->situation != SM_GROUND) {
        if ((angle > F_CLC_DTOR32(70.0F)) && (angle < F_CLC_DTOR32(110.0F))) {
            st = st_var = SSB64_ST_DAMAGEFLYTOP;
        } else if ((e->fighter.percent >= DAMAGE_FLYROLL_DAMAGE_MIN)) {
            // ref: syUtilsRandFloat() < 0.5 (a gameplay draw; fed from the game in trace tests)
            u32 r = rng_gameplay(w, entity_index(w, e), "damage_fly_roll", 65536);
            if (((f32)(r & 0xFFFF) / 65536.0F) < 0.5F) st = st_var = SSB64_ST_DAMAGEFLYROLL;
        }
    }
    if (status_replace != -1) st = status_replace;
    if (element == SSB64_ELEMENT_ELECTRIC && st >= SSB64_ST_DAMAGEHI1 && st <= SSB64_ST_DAMAGEFALL) {
        st_var = st;
        st = (level == 3) ? SSB64_ST_DAMAGEE2 : SSB64_ST_DAMAGEE1;
    }
    if (damage != 0) ssb64_fx_damage_colanim(w, e, element, level);   // ref: ftCommonDamageCheckElementSetColAnim
    // ref: is_allow_losecopy (every hit and throw that does damage; not the releases of a hold)
    if (level == 3 && (!from_throw || damage != 0) && ssb64_char(w, e)->base.kind == 8) ssb64_kirby_lose_copy_check(w, e);
    ssb64_set_status(w, e, st, 0.0F, 1.0F, SSB64_PRESERVE_DAMAGEPLAYER);
    ssb64_play_anim_events(w, e);
    ssb64_sfx_damage(w, e, hitstun_tics, false);   // the damage voice (forced by the full throws' caller)
    SSB64DamageVars *v = S64_VARS(e, SSB64DamageVars);
    v->hitstun_tics = hitstun_tics;
    v->is_knockback_over = kb >= 65000.0F;
    if (e->sm.id == SSB64_ST_DAMAGEE1 || e->sm.id == SSB64_ST_DAMAGEE2) {
        x->proc_passive = SSB64_PROC_DAMAGE_SETSTATUS;
        v->status_id = st_var;
    } else {
        x->proc_passive = SSB64_PROC_DAMAGE_INVINCIBLE;
    }
    x->proc_lagupdate = SSB64_PROC_DAMAGE_SDI;
    x->tap_stick_x = x->tap_stick_y = STICKBUFFER_TICS_MAX;
    x->damage_knockback_stack = kb;
    if (e->sm.id == SSB64_ST_DAMAGEFLYROLL) ssb64_damage_flyroll_pitch(e);
    x->is_hitstun = 1;
    e->fighter.hitstun = hitstun_tics;
    x->tics_since_last_z = ZTRIGLAST_TICS_MAX;
    v->coll_mask_curr = 0;

    // The outcome, for traces: the pending hit event, or a standalone launch (a throw).
    HitEvent *ev = x->damage_event >= 0 ? &w->hitlog.ev[x->damage_event] : NULL;
    if (!ev) {
        ev = hitlog_add(w, SM_HEV_DAMAGE, (s8)attacker, (s8)entity_index(w, e));
        if (ev) {
            ev->source = from_throw ? SM_HSRC_THROW : SM_HSRC_HIT;
            ev->damage = (f32)damage;
            ev->game[SSB64_EV_PERCENT] = (s32)e->fighter.percent;
            ev->game[SSB64_EV_STATUS_AFTER] = e->sm.id;
        }
    }
    if (ev) {
        ev->knockback = kb;
        ev->angle = (s16)angle_start;
        ev->launch_angle = angle;
        ev->hitstun = hitstun_tics;
        ev->launch = (Vec2){ vd->x, vd->y };
        ev->game[SSB64_EV_ELEMENT] = element;
        ev->game[SSB64_EV_LR] = lr;
        f32 g = S64_VEL_DAMAGE_GROUND(e);
        u32 gb;
        memcpy(&gb, &g, 4);
        ev->game[SSB64_EV_GROUND] = (s32)gb;
        ev->game[SSB64_EV_INDEX] = (s32)((u32)(index & 0xFF) | ((u32)(status_replace & 0xFFFF) << 16));
        if (!(x->damage_event >= 0)) ev->game[SSB64_EV_STATUS_AFTER] = e->sm.id;
    }
}

// A split's twin taking over another body's hitstun (research/crossgame.md §18.3): its own flinch (by the frames
// left, as ssb64_damage_launch's levels; N) or tumble (DamageFlyN, DamageFall once none are left), the frames left
// as its hitstun, the knockback and its own velocity as they were (no rng, no sound, no hit event: no hit).
void ssb64_damage_split(World *w, Entity *e, bool tumble, s32 frames, Vec2 kb, Vec2 self)
{
    SSB64Ext *x = ssb64_ext(e);
    if (tumble && e->situation == SM_GROUND) ssb64s_set_air(e);
    bool air = e->situation != SM_GROUND;
    if (tumble && frames <= 0) {
        ssb64_damagefall_set(w, e);
        x->is_hitstun = 0;
        e->fighter.hitstun = 0;
    } else {
        s32 level = (f32)frames < DAMAGE_LEVEL_HITSTUN_LOW ? 0 : (f32)frames < DAMAGE_LEVEL_HITSTUN_MID ? 1 : 2;
        s32 st = tumble ? SSB64_ST_DAMAGEFLYN : air ? kAirIDs[level][1] : kGroundIDs[level][1];
        ssb64_set_status(w, e, st, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
        ssb64_play_anim_events(w, e);
        SSB64DamageVars *v = S64_VARS(e, SSB64DamageVars);
        v->hitstun_tics = frames;
        v->is_knockback_over = 0;
        v->coll_mask_curr = v->coll_mask_prev = 0;
        x->proc_passive = SSB64_PROC_DAMAGE_INVINCIBLE;
        x->proc_lagupdate = SSB64_PROC_DAMAGE_SDI;
        x->tap_stick_x = x->tap_stick_y = STICKBUFFER_TICS_MAX;
        x->damage_knockback_stack = sm_sqrtf(kb.x * kb.x + kb.y * kb.y);
        x->is_hitstun = 1;
        e->fighter.hitstun = frames;
        x->tics_since_last_z = ZTRIGLAST_TICS_MAX;
    }
    x->is_knockback_paused = 0;
    if (air) {
        S64_VEL_DAMAGE(e) = v3(kb.x, kb.y, 0.0F);
        S64_VEL_DAMAGE_GROUND(e) = 0.0F;
        S64_VEL_AIR(e) = v3(self.x, self.y, 0.0F);
    } else {   // along the floor (ssb64_damage_launch's grounded flinch)
        S64_VEL_DAMAGE_GROUND(e) = kb.x;
        S64_VEL_DAMAGE(e) = v3(e->coll.floor_normal.y * kb.x, -e->coll.floor_normal.x * kb.x, 0.0F);
        S64_VEL_AIR(e) = v3(0.0F, 0.0F, 0.0F);
    }
    S64_VEL_GROUND(e).x = 0.0F;
}

// ref: ftCommonDamageGotoDamageStatus (the sleep element: FuraSleep, ssb64_guard.c). Every
// caller runs the status's proc_damage just before it (ftParamStopVoiceRunProcDamage in
// ftCommonDamageUpdateMain and ftMainProcParams), so it runs here.
void ssb64_damage_goto(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    ssb64_run_proc_damage(w, e);
    if (x->is_cliff_hold) x->cliffcatch_wait = ssb64_cliff_regrab_wait(w);
    if (x->damage_element == SSB64_ELEMENT_SLEEP) {   // the sleep element puts the victim to sleep (FuraSleep)
        ssb64_furasleep_set(w, e);
        return;
    }
    ssb64_damage_launch(w, e, -1, x->damage_queue, x->damage_knockback, x->damage_angle, x->damage_lr, x->damage_index,
                        x->damage_element, x->damage_player, false);
}

// A hit during hitlag that doesn't beat the stacked knockback by 30 only flashes
// (ref: ftCommonDamageUpdateMain's last branch).
static bool knockback_absorbed(const Entity *e)
{
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    return (x->damage_knockback == 0.0F) ||
           ((e->fighter.hitlag > 0) && x->is_knockback_paused && (x->damage_knockback < (x->damage_knockback_stack + 30.0F)));
}

s32 ssb64_damage_level_kb(f32 knockback) { return damage_level(knockback / 1.875F); }   // ftParamGetHitStun

// ref: ftCommonDamageCheckCatchResist: the hold survives a hit that only flashes the holder, and Donkey Kong's
// cargo hold also survives any hit under the heavy damage level (ThrowFDamage flinches instead)
static bool catch_resist(const World *w, const Entity *e)
{
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    if (x->damage_element == SSB64_ELEMENT_SLEEP) return false;
    if (knockback_absorbed(e)) return true;
    if (ssb64_char(w, e)->base.kind == 2 && ssb64_donkey_carrying(e) && ssb64_damage_level_kb(x->damage_knockback) < 3)   // nFTKindDonkey
        return true;
    return false;
}

// ref: ftCommonDamageUpdateCatchResist: a flash, or Donkey Kong's cargo flinch (the flash needs no sim)
static void update_catch_resist(World *w, Entity *e)
{
    if (knockback_absorbed(e)) return;
    ssb64_run_proc_damage(w, e);   // ftParamStopVoiceRunProcDamage
    ssb64_donkey_throwf_damage_set(w, e);
}
// ref: ftCommonDamageCheckCaptureKeepHold
static bool keep_hold(const Entity *e) { return ((const SSB64Ext *)e->game_ext)->damage_queue < DAMAGE_CATCH_RELEASE_THRESHOLD; }

// ref: ftCommonDamageUpdateMain: the grab pairs' rules, then the reaction or just a flash
void ssb64_damage_update_main(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *xv = ssb64_xg_held(w, e, x->catch_partner);
    if (xv) {   // holding another game's fighter (sm_xhit.h): a hit on the holder drops it
        x->catch_partner = -1;
        xg_let_go(w, e, xv, XREL_DROP);
    }
    Entity *grab = ssb64_partner(w, x->catch_partner);
    if (grab) {   // I'm holding someone
        SSB64Ext *gx = ssb64_ext(grab);
        if (catch_resist(w, e)) {
            if (gx->damage_knockback != 0.0F) {
                if (keep_hold(grab)) {
                    gx->damage_lag = x->damage_lag;
                    gx->hitlag_mul = x->hitlag_mul;
                    update_catch_resist(w, e);
                    gx->damage_kind = 2;   // nFTDamageKindColAnim
                } else {
                    ssb64_thrown_decide_lose_grip(w, e, grab);
                    ssb64_damage_goto(w, e);
                    gx->damage_kind = 1;   // nFTDamageKindStatus
                }
            } else update_catch_resist(w, e);
        } else if (gx->damage_knockback != 0.0F) {
            if (keep_hold(grab)) ssb64_thrown_update_damage(w, grab);
            ssb64_thrown_decide_lose_grip(w, e, grab);
            ssb64_damage_goto(w, e);
            gx->damage_kind = 1;
        } else {
            ssb64_thrown_release_damage(w, grab);
            if (x->is_catch_or_capture) ssb64_thrown_lose_grip(w, e);
            x->catch_partner = -1;
            ssb64_damage_goto(w, e);
        }
        return;
    }
    grab = ssb64_partner(w, x->capture_partner);
    if (grab) {   // I'm held
        SSB64Ext *gx = ssb64_ext(grab);
        if (keep_hold(e)) {
            if (gx->damage_knockback != 0.0F) {
                if (catch_resist(w, grab)) {
                    x->damage_lag = gx->damage_lag;
                    x->hitlag_mul = gx->hitlag_mul;
                    gx->damage_kind = 3;   // nFTDamageKindCatch
                } else {
                    ssb64_thrown_update_damage(w, e);
                    ssb64_thrown_decide_lose_grip(w, grab, e);
                    ssb64_damage_goto(w, e);
                    gx->damage_kind = 1;
                }
            } else {
                grab->fighter.hitlag = ssb64_hitlag(w, x->damage_lag, grab->sm.id, gx->hitlag_mul);
                e->input.tap = e->input.release = 0;
            }
        } else if (gx->damage_knockback != 0.0F) {
            ssb64_thrown_decide_lose_grip(w, grab, e);
            ssb64_damage_goto(w, e);
            gx->damage_kind = 1;
        } else {
            ssb64_thrown_decide_lose_grip(w, grab, e);
            ssb64_damage_goto(w, e);
            ssb64_thrown_release_nodamage(w, grab);
        }
        return;
    }
    if (!knockback_absorbed(e)) ssb64_damage_goto(w, e);
}

// --- the damage statuses ----------------------------------------------------------------------

// ref: ftCommonDamageDecHitStunSetPublic
static void dec_hitstun(Entity *e)
{
    SSB64DamageVars *v = S64_VARS(e, SSB64DamageVars);
    if (v->hitstun_tics != 0) v->hitstun_tics--;
    if (ssb64_ext(e)->is_hitstun) e->fighter.hitstun = v->hitstun_tics;
}

// ref: ftCommonDamageCommonProcUpdate
static void damage_update(World *w, Entity *e)
{
    dec_hitstun(e);
    if ((S64_ANIM_FRAME(e) <= 0.0F) && (S64_VARS(e, SSB64DamageVars)->hitstun_tics == 0)) ssb64s_wait_or_fall(w, e);
}

// ref: ftCommonDamageSetDustEffectInterval / ftCommonDamageUpdateDustEffect: the dust a launched fighter trails,
// every 8/5/3/2/1 frames by its speed (none under 120), the first on the frame after the launch. The game keeps
// the countdown in its status variables; to add no state we take the interval from the current speed and the
// state's frame (an approximation of when each puff comes: research/ssb64/divergences.toml ssb64.vfx.dust-interval).
static void damage_dust(World *w, Entity *e)
{
    if (!ssb64_fx_live(w)) return;
    Vec3 vd = S64_VEL_DAMAGE(e);
    f32 v2 = e->situation == SM_AIR ? vd.x * vd.x + vd.y * vd.y + vd.z * vd.z : S64_VEL_DAMAGE_GROUND(e) * S64_VEL_DAMAGE_GROUND(e);
    u32 n = v2 < 120.0F * 120.0F ? 0 : v2 < 150.0F * 150.0F ? 8 : v2 < 200.0F * 200.0F ? 5 : v2 < 300.0F * 300.0F ? 3
          : v2 < 600.0F * 600.0F ? 2 : 1;
    u32 f = e->sm.frame;
    if (n && f >= 1 && (f - 1) % n == 0) ssb64_fx_param(w, e, SSB64_EFK_DUST_EXPAND_LARGE, 4, v3(0.0F, 0.0F, 0.0F));
}

// ref: ftCommonDamageAirCommonProcUpdate
static void damage_air_update(World *w, Entity *e)
{
    damage_dust(w, e);   // ref: ftCommonDamageUpdateDustEffect
    dec_hitstun(e);
    if ((S64_ANIM_FRAME(e) <= 0.0F) && (S64_VARS(e, SSB64DamageVars)->hitstun_tics == 0)) ssb64_damagefall_set(w, e);
}

// ref: ftCommonDamageCommonProcInterrupt
static void damage_interrupt(World *w, Entity *e)
{
    if (S64_VARS(e, SSB64DamageVars)->hitstun_tics != 0) return;
    ssb64_ext(e)->is_hitstun = 0;
    e->fighter.hitstun = 0;
    bool hammer = ssb64_hammer_held(w, e);
    if (e->situation == SM_AIR) {
        if (hammer) ssb64_hammer_fall_interrupt(w, e);
        else ssb64s_fall_interrupt(w, e);
    } else if (hammer) ssb64_hammer_interrupt(w, e);
    else ssb64s_wait_interrupt(w, e);
}

// ref: ftCommonDamageAirCommonProcInterrupt -> ftCommonDamageFallProcInterrupt
static void damage_air_interrupt(World *w, Entity *e)
{
    if (S64_VARS(e, SSB64DamageVars)->hitstun_tics != 0) return;
    ssb64_ext(e)->is_hitstun = 0;
    e->fighter.hitstun = 0;
    ssb64s_damagefall_interrupt(w, e);
}

// ref: ftCommonDamageCommonProcPhysics
void ssb64_damage_physics(World *w, Entity *e);
static void damage_physics(World *w, Entity *e) { ssb64_damage_physics(w, e); }
void ssb64_damage_physics(World *w, Entity *e)
{
    if (e->situation == SM_AIR) {
        if (S64_VARS(e, SSB64DamageVars)->hitstun_tics == 0) ssb64s_phys_air_drift_fastfall(w, e);
        else ssb64s_phys_air_friction(w, e);
    } else {
        ssb64s_phys_ground_friction(w, e);
    }
    if (e->sm.id == SSB64_ST_DAMAGEFLYROLL) ssb64_damage_flyroll_pitch(e);
    if (ssb64_ext(e)->throw_partner >= 0 && mag3(S64_VEL_DAMAGE(e)) < 70.0F) hitbox_clear_all(&e->hit);
}

// ref: ftCommonPassiveStandCheckInterruptDamage / ftCommonPassiveCheckInterruptDamage: a tech
// buffered within 20 frames of the landing
bool ssb64_passive_check(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    if (x->tics_since_last_z >= PASSIVE_BUFFER_TICS_MAX) return false;
    s32 st = SSB64_ST_PASSIVE;
    if (s64_iabs(S64_STICK_X(e)) >= PASSIVE_F_OR_B_RANGE)
        st = ((S64_STICK_X(e) * S64_LR(e)) >= 0) ? SSB64_ST_PASSIVESTANDF : SSB64_ST_PASSIVESTANDB;
    if (e->situation == SM_AIR) ssb64s_set_ground(e);
    ssb64s_set(w, e, st);
    // ref: ftParamVelDamageTransferGround
    if (e->situation == SM_GROUND && S64_VEL_DAMAGE_GROUND(e) == 0.0F) {
        f32 g = S64_VEL_DAMAGE(e).x;
        if (g > 250.0F) g = 250.0F;
        if (g < -250.0F) g = -250.0F;
        S64_VEL_DAMAGE_GROUND(e) = g;
        S64_VEL_DAMAGE(e).x = e->coll.floor_normal.y * g;
        S64_VEL_DAMAGE(e).y = -e->coll.floor_normal.x * g;
    }
    return true;
}

// ref: ftCommonWallDamageSetStatus: off the wall or ceiling with the flight's speed reflected about its normal and
// scaled by 0.8, all of it now knockback (the fighter's own speed zeroed), a fresh hitstun from it, facing away from
// the new flight, 15 frames intangible. `pos` is the contact point the impact wave is made at.
static void walldamage_set(World *w, Entity *e, Vec2 n, Vec3 pos)
{
    SSB64Ext *x = ssb64_ext(e);
    if (ssb64_fx_live(w)) {
        ssb64_fx_at(w, e, SSB64_EFX_IMPACT_WAVE, pos, 0, syUtilsArcTan2(-n.x, n.y), 0);        // efManagerImpactWaveMakeEffect
        ssb64_fx_param(w, e, SSB64_EFK_QUAKE_MAG2, SSB64_JOINT_TOPN, v3(0.0F, 0.0F, 0.0F));   // efManagerQuakeMakeEffect(2)
    }
    Vec3 va = S64_VEL_AIR(e), vd = S64_VEL_DAMAGE(e);
    f32 vx = va.x + vd.x, vy = va.y + vd.y;                              // lbCommonAdd2D
    f32 k = ((n.x * vx) + (n.y * vy)) * -2.0F;                          // lbCommonReflect2D
    vx = (vx + (n.x * k)) * 0.8F;                                        // lbCommonScale2D
    vy = (vy + (n.y * k)) * 0.8F;
    S64_VEL_DAMAGE(e).x = vx;
    S64_VEL_DAMAGE(e).y = vy;
    S64_VEL_AIR(e) = v3(0.0F, 0.0F, 0.0F);
    S64_LR(e) = (vx < 0.0F) ? +1 : -1;
    f32 kb = sm_sqrtf((vx * vx) + (vy * vy));                            // lbCommonMag2D
    // ftParamGetHitStun (unlike the launch, no minimum of one frame)
    S64_VARS(e, SSB64DamageVars)->hitstun_tics = (s32)(kb / sm_param_f(SM_P_SSB64_HITSTUN_DIV, SM_PARAM_COMMON, w->tick));
    ssb64_set_status(w, e, SSB64_ST_WALLDAMAGE, 0.0F, 2.0F, SSB64_PRESERVE_DAMAGEPLAYER);
    x->damage_knockback_stack = kb;
    ssb64_set_timed_intangible(e, WALLDAMAGE_INTANGIBLE_TIMER);   // ftParamSetTimedHitStatusIntangible
    x->is_hitstun = 0;
    e->fighter.hitstun = 0;
}

// ref: mpcommon.c mpCommonProcFighterDamage + ftCommonWallDamageCheckGoto: a wall (then the ceiling) the sweep ran
// into bounces the fighter when this frame's move is longer than 30, more than 110 degrees against the surface's
// normal, and the damage status didn't record that surface on the frame before. The game ends the sweep at the
// bouncing sub-step; ours finishes the frame's sub-steps first (they differ only for moves over 250 a frame:
// divergence ssb64.damage.wall-ceiling).
static bool walldamage_check(World *w, Entity *e, SSB64DamageVars *v)
{
    const CollState *c = &e->coll;
    Vec3 d = c->pos_diff;
    if (sm_sqrtf((d.x * d.x) + (d.y * d.y)) <= 30.0F) return false;
    static const u32 kBits[3] = { SM_COLL_LWALL, SM_COLL_RWALL, SM_COLL_CEIL };
    const Vec2 *norms[3] = { &c->lwall_normal, &c->rwall_normal, &c->ceil_normal };
    for (s32 i = 0; i < 3; i++) {
        if (!(c->mask_curr & kBits[i]) || (v->coll_mask_prev & kBits[i])) continue;
        Vec2 n = *norms[i];
        if (angle_diff(d, v3(n.x, n.y, 0.0F)) > F_CLC_DTOR32(110.0F)) v->coll_mask_curr |= kBits[i];
    }
    const Diamond *dm = &c->diamond;
    Vec3 pos = v3(e->posture.pos.x, e->posture.pos.y, 0.0F);
    if (v->coll_mask_curr & SM_COLL_LWALL) {
        walldamage_set(w, e, c->lwall_normal, v3(pos.x + dm->right, pos.y + dm->side_y, 0.0F));
    } else if (v->coll_mask_curr & SM_COLL_RWALL) {
        walldamage_set(w, e, c->rwall_normal, v3(pos.x + dm->left, pos.y + dm->side_y, 0.0F));
    } else if (v->coll_mask_curr & SM_COLL_CEIL) {
        walldamage_set(w, e, c->ceil_normal, v3(pos.x, pos.y + dm->top, 0.0F));
    } else {
        return false;
    }
    return true;
}

// ref: ftCommonDamageAirCommonProcMap: a wall or ceiling hit hard enough bounces (WallDamage); else a landing steep
// enough (more than 110 degrees from the floor normal) bounces or techs.
static void damage_air_map(World *w, Entity *e)
{
    SSB64DamageVars *v = S64_VARS(e, SSB64DamageVars);
    v->coll_mask_prev = v->coll_mask_curr;
    v->coll_mask_curr = 0;
    Vec3 d = e->coll.pos_diff;
    Vec3 n = v3(0.0F, 1.0F, 0.0F);
    // The game decides per floor contact; our resolver lands on any floor crossed, so decide first
    // from the floor under the body (flat floors: the same test).
    if (e->coll.floor_line >= 0) n = v3(e->coll.floor_normal.x, e->coll.floor_normal.y, 0.0F);
    bool steep = (e->fighter.hitlag == 0) && (angle_diff(v3(d.x, d.y, d.z), n) > F_CLC_DTOR32(110.0F));
    u32 ev = ssb64_env_air(w, e, steep ? 0 : SM_AIR_PROJECT);
    if (walldamage_check(w, e, v)) return;
    if (ev & SM_ENV_LANDED) {
        v->coll_mask_curr |= SM_COLL_FLOOR;
        if (!ssb64_passive_check(w, e)) ssb64_downbounce_set(w, e);
    }
}

// ref: ftCommonWallDamageProcUpdate: falls (DamageFall) when the bounce's hitstun runs out
static void walldamage_update(World *w, Entity *e)
{
    damage_dust(w, e);   // ref: ftCommonDamageUpdateDustEffect
    dec_hitstun(e);
    if (S64_VARS(e, SSB64DamageVars)->hitstun_tics == 0) ssb64_damagefall_set(w, e);
}

// ref: ftCommonDamageSetStatus (proc_passive of DamageE1/E2): the real reaction when hitlag ends
static void damage_e_passive(World *w, Entity *e)
{
    if (e->fighter.hitlag > 0) return;
    SSB64DamageVars keep = *S64_VARS(e, SSB64DamageVars);
    ssb64_set_status(w, e, keep.status_id, 0.0F, 1.0F, SSB64_PRESERVE_DAMAGEPLAYER | SSB64_PRESERVE_SHUFFLETIME);
    ssb64_play_anim_events(w, e);
    *S64_VARS(e, SSB64DamageVars) = keep;
    if (e->sm.id == SSB64_ST_DAMAGEFLYROLL) ssb64_damage_flyroll_pitch(e);
    ssb64_ext(e)->is_hitstun = 1;
    if (S64_VARS(e, SSB64DamageVars)->is_knockback_over) {
        S64_VARS(e, SSB64DamageVars)->is_knockback_over = 0;
        ssb64_set_timed_invincible(e, 1);
    }
}

void ssb64_proc_passive(World *w, Entity *e)
{
    switch (ssb64_ext(e)->proc_passive) {
    case SSB64_PROC_DAMAGE_INVINCIBLE:   // ref: ftCommonDamageCheckSetInvincible
        if (e->fighter.hitlag <= 0 && S64_VARS(e, SSB64DamageVars)->is_knockback_over) {
            S64_VARS(e, SSB64DamageVars)->is_knockback_over = 0;
            ssb64_set_timed_invincible(e, 1);
        }
        break;
    case SSB64_PROC_DAMAGE_SETSTATUS:
        damage_e_passive(w, e);
        break;
    case SSB64_PROC_PASSIVE_LINK_HI:
        ssb64_link_hi_proc_passive(w, e);
        break;
    default:
        break;
    }
}

// ref: ftCommonDamageCommonProcLagUpdate: Smash DI, a nudge of 2.1 units per stick unit for a
// fresh flick of the stick during hitlag
void ssb64_proc_lagupdate(World *w, Entity *e)
{
    (void)w;
    SSB64Ext *x = ssb64_ext(e);
    if (x->proc_lagupdate != SSB64_PROC_DAMAGE_SDI || e->fighter.hitlag == 0) return;
    s32 sx = S64_STICK_X(e), sy = S64_STICK_Y(e);
    if (((sx * sx) + (sy * sy)) >= (DAMAGE_SMASH_DI_RANGE_MIN * DAMAGE_SMASH_DI_RANGE_MIN) &&
        ((x->tap_stick_x < DAMAGE_SMASH_DI_BUFFER_TICS_MAX) || (x->tap_stick_y < DAMAGE_SMASH_DI_BUFFER_TICS_MAX))) {
        e->posture.pos.x += sx * DAMAGE_SMASH_DI_RANGE_MUL;
        e->posture.pos.y += sy * DAMAGE_SMASH_DI_RANGE_MUL;
        x->tap_stick_x = x->tap_stick_y = STICKBUFFER_TICS_MAX;
    }
}

// --- knockdown ----------------------------------------------------------------------------------

// ref: ftParamVelDamageTransferGround
static void vel_damage_transfer_ground(Entity *e)
{
    if (e->situation != SM_GROUND || S64_VEL_DAMAGE_GROUND(e) != 0.0F) return;
    f32 g = S64_VEL_DAMAGE(e).x;
    if (g > 250.0F) g = 250.0F;
    if (g < -250.0F) g = -250.0F;
    S64_VEL_DAMAGE_GROUND(e) = g;
    S64_VEL_DAMAGE(e).x = e->coll.floor_normal.y * g;
    S64_VEL_DAMAGE(e).y = -e->coll.floor_normal.x * g;
}

// ref: ftCommonDownBounceCheckUpOrDown: which way up the body lands, from joint 4's pitch
static bool down_is_face_down(const Entity *e)
{
    f32 rx = e->pose.bone[SSB64_JOINT_COMMON].r[0];
    rx /= F_CST_DTOR32(360.0F);
    rx -= (f32)(s32)rx;
    return (rx < -0.5F) || ((rx > 0.0F) && (rx < 0.5F));
}

// ref: ftCommonDownBounceSetStatus
void ssb64_downbounce_set(World *w, Entity *e)
{
    if (e->situation == SM_AIR) ssb64s_set_ground(e);
    s32 st = down_is_face_down(e) ? SSB64_ST_DOWNBOUNCED : SSB64_ST_DOWNBOUNCEU;
    ssb64s_set(w, e, st);
    S64_VARS(e, SSB64DownVars)->attack_buffer = 0;
    ssb64_ext(e)->damage_mul = 0.5F;
    vel_damage_transfer_ground(e);
    ssb64_sfx_downbounce(w, e);   // ref: ftCommonDownBounceUpdateEffects
    ssb64_fx_param(w, e, SSB64_EFK_IMPACT_WAVE, SSB64_JOINT_TOPN, v3(0.0F, 0.0F, 0.0F));   // (its wave)
}

static void downwait_set(World *w, Entity *e)
{
    s32 st = (e->sm.id == SSB64_ST_DOWNBOUNCED) ? SSB64_ST_DOWNWAITD : SSB64_ST_DOWNWAITU;
    ssb64s_set(w, e, st);
    S64_VARS(e, SSB64DownVars)->stand_wait = DOWNWAIT_STAND_WAIT;
    ssb64_ext(e)->capture_immune_mask = SSB64_CATCH_MASK_ALL & ~0u;   // the common grab kinds can't take it
    ssb64_ext(e)->damage_mul = 0.5F;
}

static void downstand_set(World *w, Entity *e)
{
    bool d = (e->sm.id == SSB64_ST_DOWNBOUNCED) || (e->sm.id == SSB64_ST_DOWNWAITD);
    ssb64s_set(w, e, d ? SSB64_ST_DOWNSTANDD : SSB64_ST_DOWNSTANDU);
    S64_FLAG(e, 1) = 0;
}

// ref: ftCommonDownForwardOrBackCheckInterruptCommon
static bool down_roll_check(World *w, Entity *e)
{
    if (s64_iabs(S64_STICK_X(e)) < DOWN_FORWARD_BACK_RANGE_MIN || ssb64s_stick_angle(e) >= F_CST_DTOR32(50.0F)) return false;
    bool d = (e->sm.id == SSB64_ST_DOWNBOUNCED) || (e->sm.id == SSB64_ST_DOWNWAITD);
    s32 st;
    if ((S64_STICK_X(e) * S64_LR(e)) >= 0) st = d ? SSB64_ST_DOWNFORWARDD : SSB64_ST_DOWNFORWARDU;
    else st = d ? SSB64_ST_DOWNBACKD : SSB64_ST_DOWNBACKU;
    ssb64s_set(w, e, st);
    ssb64_play_anim_events(w, e);
    ssb64_ext(e)->is_jostle_ignore = 1;
    return true;
}

// ref: ftCommonDownAttackCheckInterruptDownBounce / DownWait
static bool down_attack_check(World *w, Entity *e, bool buffered)
{
    bool go = buffered ? (S64_VARS(e, SSB64DownVars)->attack_buffer != 0) : ((e->input.tap & (SM_BTN_A | SM_BTN_B)) != 0);
    if (!go) return false;
    bool d = (e->sm.id == SSB64_ST_DOWNBOUNCED) || (e->sm.id == SSB64_ST_DOWNWAITD);
    ssb64s_set(w, e, d ? SSB64_ST_DOWNATTACKD : SSB64_ST_DOWNATTACKU);
    ssb64_play_anim_events(w, e);
    return true;
}

// ref: ftCommonDownBounceProcUpdate
static void downbounce_update(World *w, Entity *e)
{
    SSB64DownVars *v = S64_VARS(e, SSB64DownVars);
    if (v->attack_buffer != 0) v->attack_buffer--;
    if (e->input.tap & (SM_BTN_A | SM_BTN_B)) v->attack_buffer = DOWNBOUNCE_ATTACK_BUFFER;
    if ((S64_ANIM_FRAME(e) <= 0.0F) && !down_attack_check(w, e, true) && !down_roll_check(w, e)) downwait_set(w, e);
}

// ref: ftCommonDownWaitProcUpdate / ProcInterrupt
static void downwait_update(World *w, Entity *e)
{
    if (--S64_VARS(e, SSB64DownVars)->stand_wait == 0) downstand_set(w, e);
}

static void downwait_interrupt(World *w, Entity *e)
{
    if (down_attack_check(w, e, false) || down_roll_check(w, e)) return;
    // ref: ftCommonDownStandCheckInterruptCommon
    if (((S64_STICK_Y(e) >= DOWNWAIT_STAND_STICK_RANGE_MIN) && (ssb64s_stick_angle(e) >= F_CST_DTOR32(50.0F))) ||
        (e->input.tap & SM_BTN_Z))
        downstand_set(w, e);
}

// ref: ftCommonDownStandProcInterrupt
static void downstand_interrupt(World *w, Entity *e)
{
    if (S64_FLAG(e, 1) != 0 && !ssb64s_gate_kneebend(w, e)) ssb64s_gate_pass(w, e);
}

// --- rebound (ref: ftcommonrebound.c) -------------------------------------------------------------

void ssb64_rebound_wait_set(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    ssb64s_set(w, e, SSB64_ST_REBOUNDWAIT);
    SSB64ReboundVars *v = S64_VARS(e, SSB64ReboundVars);
    v->anim_speed = ATTR(w, e, rebound_anim_length) / x->attack_rebound;
    v->rebound_timer = x->attack_rebound;
    s32 lr = (S64_LR(e) == x->hit_lr) ? -1 : +1;
    S64_VEL_GROUND(e).x = (f32)lr * (2.0F * v->rebound_timer);
}

static void rebound_wait_update(World *w, Entity *e)
{
    SSB64ReboundVars keep = *S64_VARS(e, SSB64ReboundVars);
    ssb64_set_status(w, e, SSB64_ST_REBOUND, 0.0F, keep.anim_speed, SSB64_PRESERVE_NONE);
    *S64_VARS(e, SSB64ReboundVars) = keep;
}

static void rebound_update(World *w, Entity *e)
{
    SSB64ReboundVars *v = S64_VARS(e, SSB64ReboundVars);
    v->rebound_timer -= 1.0F;
    if (v->rebound_timer <= 0.0F) ssb64s_wait_set(w, e);
}

// --- KO and respawn (ref: ftcommondead.c, ftcommonrebirth.c) ----------------------------------------

static void rebirth_down_set(World *w, Entity *e);

// ref: ftCommonDeadInitStatusVars (efManagerQuakeMakeEffect(2)) and ftCommonDeadDownSetStatus / RightSetStatus /
// LeftSetStatus: the blast at the fighter, held inside the camera's bounds across the side it left by (type
// 0 bottom, 1 right, 3 left), in the player's colour. Cosmetic: only emits.
static void dead_effects(World *w, Entity *e, s32 st)
{
    if (!ssb64_fx_live(w)) return;
    ssb64_fx_at(w, e, SSB64_EFX_QUAKE, e->posture.pos, 0, 0.0F, 2);
    const Stage *sg = world_stage(w);
    Vec3 pos = e->posture.pos;
    s32 type = 0;
    if (st == SSB64_ST_DEADLEFTRIGHT) {
        type = (sg ? pos.x > sg->blast.right : pos.x > 0.0F) ? 1 : 3;
        if (sg && pos.y > sg->camera.top) pos.y = sg->camera.top;
        if (sg && pos.y < sg->camera.bottom) pos.y = sg->camera.bottom;
    } else if (sg) {
        if (pos.x > sg->camera.right) pos.x = sg->camera.right;
        if (pos.x < sg->camera.left) pos.x = sg->camera.left;
    }
    ssb64_fx_at(w, e, SSB64_EFX_DEAD_EXPLODE, pos, 0, 0.0F, (s32)((u32)(e->fighter.port & 0xFF) | (u32)type << 8));
}

// ref: ftCommonDeadResetCommonVars (every Dead status): the fighter lets go of what it holds and is in the air
static void dead_reset_common(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    ssb64_run_proc_damage(w, e);
    ssb64_link_on_dead(w, e);   // ftManagerDestroyFighterWeapons (Link's boomerang) and the item in hand
    Entity *xv = ssb64_xg_held(w, e, x->catch_partner);
    if (xv) {   // holding another game's fighter (sm_xhit.h): its own game lets it go
        x->catch_partner = -1;
        xg_let_go(w, e, xv, XREL_DROP);
    }
    Entity *p = ssb64_partner(w, x->catch_partner);
    if (p) { ssb64_thrown_decide_lose_grip(w, e, p); ssb64s_wait_or_fall(w, e); ssb64s_wait_or_fall(w, p); }
    else if ((p = ssb64_partner(w, x->capture_partner)) != NULL) {
        ssb64_thrown_decide_lose_grip(w, p, e);
        ssb64s_wait_or_fall(w, e);
        ssb64s_wait_or_fall(w, p);
    }
    e->situation = SM_AIR;
    e->coll.floor_line = -1;
    x->star_tics = 0;              // ftCommonDeadResetSpecialStats (star_hitstatus stays until the rebirth's init)
    ssb64_item_music_update(w);    // ... ftParamTryUpdateItemMusic (the hammer gone with the fighter's item, the Star's time)
}

static void dead_set(World *w, Entity *e, s32 st)
{
    dead_reset_common(w, e);
    ssb64s_set(w, e, st);
    ssb64_ext(e)->is_ghost = 1;                      // ref: ftCommonDeadResetSpecialStats
    ssb64_ext(e)->ko_counted = 0;                    // a new KO, for the stock rules to count
    S64_VARS(e, SSB64DeadVars)->wait = DEAD_WAIT;   // ref: ftCommonDeadInitStatusVars
    ssb64s_stop_vel_all(e);
    ssb64_ext(e)->is_invisible = 1;                  // (ftCommonDeadInitStatusVars: not drawn)
    ssb64_sfx_dead(w, e);   // the KO voices and the blast
    dead_effects(w, e, st);
}

// ref: ftCommonDeadCheckRebirth (stock rules: the match flow's own; see the GameModule hooks in ssb64_game.c)
static void dead_rebirth(World *w, Entity *e) { rebirth_down_set(w, e); }

// ref: ftCommonDeadUpStarSetStatus / ftCommonDeadUpFallSetStatus: the top KOs. The fighter plays DamageFall
// (their status's motion) where it crossed the line; the KO point is the camera's target (camera_mode
// DeadUp: gmCameraSetDeadUpStarPosition). Their update starts a tick later (wait 1), then 180 ticks of
// flight (FTCOMMON_DEADUP_WAIT), then DeadDown's 45 (FTCOMMON_DEAD_WAIT) before the revival: 226 ticks
// from the KO to RebirthDown, against the side and bottom KOs' 45 (claim ssb64.dead.top-ko).
static void dead_up_set(World *w, Entity *e, s32 st)
{
    dead_reset_common(w, e);
    ssb64s_set(w, e, st);
    ssb64s_stop_vel_all(e);
    SSB64DeadVars *v = S64_VARS(e, SSB64DeadVars);
    v->pos = e->posture.pos;
    v->wait = 1;
    v->phase = 0;
    ssb64_ext(e)->is_ghost = 1;     // ref: ftCommonDeadResetSpecialStats
    ssb64_ext(e)->ko_counted = 0;
    ssb64_sfx_deadup(w, e);         // attr->deadup_sfx
}

bool ssb64_dead_up_view(const Entity *e, s32 *phase, s32 *wait, Vec3 *ko_pos)
{
    if (!e || e->kind != SM_KIND_FIGHTER || e->game != SM_GAME_SSB64) return false;
    if (e->sm.id != SSB64_ST_DEADUPSTAR && e->sm.id != SSB64_ST_DEADUPFALL) return false;
    const SSB64DeadVars *v = (const SSB64DeadVars *)e->sm.vars;
    if (phase) *phase = v->phase;
    if (wait) *wait = v->wait;
    if (ko_pos) *ko_pos = v->pos;
    return true;
}

// The star KO's phases (ref: ftCommonDeadUpStarProcUpdate): 0, the flight toward 0.6 of the camera's top
// and into the background (FTCOMMON_DEADUPSTAR_VEL_Z); 1, the twinkle (efManagerSparkleWhiteDeadMakeEffect,
// nSYAudioFGMDeadUpStar) as the fighter disappears and its KO counts (ftCommonDeadUpdateScore); 2, the
// revival. The fade toward the stage's fog colour over the flight (colanim.color1) is drawn by the renderer.
static void dead_up_star_update(World *w, Entity *e)
{
    SSB64DeadVars *v = S64_VARS(e, SSB64DeadVars);
    if (v->wait != 0) v->wait--;
    if (v->wait != 0) return;
    const Stage *st = world_stage(w);
    switch (v->phase) {
    case 0:
        S64_VEL_AIR(e).y = (((st ? st->camera.top : 0.0F) * 0.6F) - e->posture.pos.y) / (f32)DEADUP_WAIT;
        S64_VEL_AIR(e).z = DEADUPSTAR_VEL_Z;
        v->wait = DEADUP_WAIT;
        v->phase++;
        break;
    case 1:
        ssb64s_stop_vel_all(e);
        if (ssb64_fx_live(w)) ssb64_fx_at(w, e, SSB64_EFX_SPARKLE_WHITE_DEAD, e->posture.pos, 0, 5.0F, 0);
        ssb64_ext(e)->is_invisible = 1;
        ssb64_sfx_play(w, e, SSB64_FGM_DEAD_UP_STAR);
        v->wait = DEAD_WAIT;
        v->phase++;
        break;
    case 2:
        dead_rebirth(w, e);
        break;
    default:
        break;
    }
}

// The screen KO's phases (ref: ftCommonDeadUpFallProcUpdate): 0, the fall toward the camera's bottom (in
// the game from 3000 above and 3000 in front of the camera's eye, where the fighter is moved: the renderer
// draws it there, divergence ssb64.dead.screen-ko-place); 1, the hit on the screen (the quake, the blast's
// sound and the KO voices) as the fighter disappears and its KO counts; 2, the revival.
static void dead_up_fall_update(World *w, Entity *e)
{
    SSB64DeadVars *v = S64_VARS(e, SSB64DeadVars);
    const Stage *st = world_stage(w);
    if (v->phase == 1 && st && e->posture.pos.y < st->blast.bottom) S64_VEL_AIR(e).y = 0.0F;
    if (v->wait != 0) v->wait--;
    if (v->wait != 0) return;
    switch (v->phase) {
    case 0:
        S64_VEL_AIR(e).y = ((st ? st->camera.bottom : 0.0F) - e->posture.pos.y) / (f32)DEADUP_WAIT;
        v->wait = DEADUP_WAIT;
        v->phase++;
        break;
    case 1:
        ssb64s_stop_vel_all(e);
        if (ssb64_fx_live(w)) ssb64_fx_at(w, e, SSB64_EFX_QUAKE, e->posture.pos, 0, 0.0F, 2);
        ssb64_ext(e)->is_invisible = 1;
        ssb64_sfx_dead(w, e);   // nSYAudioFGMDeadExplodeL and the KO voices
        v->wait = DEAD_WAIT;
        v->phase++;
        break;
    case 2:
        dead_rebirth(w, e);
        break;
    default:
        break;
    }
}

// ref: ftCommonDeadCheckInterruptCommon (VS rules: the four blast lines). Dead and respawning
// fighters are ghosts, which the check (and hit detection) skips.
bool ssb64_dead_check(World *w, Entity *e)
{
    if (ssb64_ext(e)->is_ghost || w->rules.lap) return false;   // (the victory lap: nobody is KO'd, sm_world.h MatchRules.lap)
    const Stage *st = world_stage(w);
    if (!st) return false;
    Vec3 p = e->posture.pos;
    if (p.y < st->blast.bottom) { dead_set(w, e, SSB64_ST_DEADDOWN); return true; }
    if (p.x > st->blast.right || p.x < st->blast.left) { dead_set(w, e, SSB64_ST_DEADLEFTRIGHT); return true; }
    if (p.y > st->blast.top) {
        // ref: syUtilsRandFloat() < 1/6 picks the screen KO (DeadUpFall) over the star KO (DeadUpStar)
        u32 r = rng_gameplay(w, entity_index(w, e), "dead_up", 65536);
        dead_up_set(w, e, (((f32)(r & 0xFFFF) / 65536.0F) < (1.0F / 6.0F)) ? SSB64_ST_DEADUPFALL : SSB64_ST_DEADUPSTAR);
        return true;
    }
    return false;
}

// A KO the stock rules report on a fighter the game's own check hasn't taken out (respawn_hook):
// the Dead status that check picks from the position, DeadDown when it's within the lines.
void ssb64_dead_enter(World *w, Entity *e)
{
    if (!ssb64_dead_check(w, e)) dead_set(w, e, SSB64_ST_DEADDOWN);
}

// ref: ftCommonDeadCommonProcUpdate -> ftCommonDeadCheckRebirth (stock rules: the match flow's own)
static void dead_update(World *w, Entity *e)
{
    if (--S64_VARS(e, SSB64DeadVars)->wait == 0) dead_rebirth(w, e);
}

// ref: ftCommonRebirthDownSetStatus: back at the top of the stage above the respawn point, then
// lowered onto it. ftManagerInitFighter resets the fighter.
static void rebirth_down_set(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    const Stage *st = world_stage(w);
    static const f32 kOffsetsX[4] = { 0.0F, -1000.0F, 1000.0F, -2000.0F };
    Vec3 halo = v3(0.0F, 0.0F, 0.0F);
    for (s32 i = 0; st && i < st->npoints; i++)
        if (st->points[i].kind == SM_POINT_RESPAWN) { halo = st->points[i].pos; break; }
    s32 number = 0;
    for (bool again = true; again;) {
        again = false;
        for (s32 i = 0; i < w->nentities; i++) {
            Entity *o = &w->entities[i];
            if (o == e || o->kind != SM_KIND_FIGHTER) continue;
            if (o->sm.id >= SSB64_ST_REBIRTHDOWN && o->sm.id <= SSB64_ST_REBIRTHWAIT &&
                S64_VARS(o, SSB64RebirthVars)->halo_number == number) {
                number++;
                again = true;
            }
        }
    }
    // ref: ftManagerInitFighter
    e->fighter.percent = 0.0F;
    e->hit.shield.health = 55.0F;
    e->fighter.hitlag = 0;
    x->is_knockback_paused = 0;
    ssb64s_stop_vel_all(e);
    e->fighter.jumps_used = 0;
    x->cliffcatch_wait = 0;
    x->tics_since_last_z = 0;
    x->attack_damage = x->attack_shield_push = x->shield_damage = x->damage_lag = x->damage_queue = 0;
    x->damage_player = -1;
    x->xg_attack = 0;
    x->xg_hitlag = -1;
    x->xg_victim_lag = 0;
    e->hit.body.invincible = e->hit.body.intangible = 0;
    e->hit.body.state = e->hit.body.timed = SM_HURT_NORMAL;
    x->star_tics = 0;              // ftManagerInitFighter: star_invincible_tics, star_hitstatus Normal
    x->star_invincible = 0;
    x->hammer_tics = 0;
    x->throw_partner = x->catch_partner = x->capture_partner = -1;
    x->is_catch_or_capture = 0;
    x->attack1_followup_frames = 0.0F;
    x->attack_rebound = x->damage_knockback_stack = x->knockback_resist_status = x->knockback_resist_passive = 0.0F;
    if (ssb64_char(w, e)->attr_metal && sm_entity_loadout(w, e) == 0xFF) x->knockback_resist_passive = ssb64_char(w, e)->base.kind == 2 ? 48.0F : 30.0F;   // Metal Mario, Giant DK: kept on respawn
    x->damage_knockback = 0.0F;
    x->hitlag_mul = 1.0F;
    x->shield_heal_wait = 10.0F;
    e->fighter.fastfall = false;
    x->is_hitstun = 0;
    e->fighter.hitstun = 0;
    x->motion_attack_id = 0;
    x->motion_count = 0;
    ssb64_passive_init(w, e);   // (Kirby's copy is lost, the stored charges emptied)
    // 1P's Yoshi and Kirby Teams: no revival platform. The next one appears high up over one of the stage's spawn
    // points and drops in (ref: decomp sc1PGameSpawnEnemyTeamNext).
    if (ssb64_1p_team(w, e) && st) {
        s32 n = 0;
        for (s32 i = 0; i < st->npoints; i++) n += st->points[i].kind == SM_POINT_SPAWN;
        f32 px = 0.0F;
        if (n) {
            s32 pick = (s32)(rng_gameplay(w, entity_index(w, e), "team_drop", 65536) % (u32)n);
            for (s32 i = 0; i < st->npoints; i++)
                if (st->points[i].kind == SM_POINT_SPAWN && pick-- == 0) { px = st->points[i].pos.x; break; }
        }
        e->posture.pos = v3(px, (st->camera.top + st->blast.top) * 0.5F, 0.0F);
        ssb64s_set_ground(e);
        e->coll.floor_line = -2;
        x->is_ghost = 0;
        x->ko_counted = 0;
        ssb64s_fall_set(w, e);
        return;
    }
    // (a split match: the halo inside the body's own half, research/crossgame.md §18.14)
    const Vec2 hq = split_revival_point(w, e, (Vec2){ kOffsetsX[number & 3] + halo.x, halo.y });
    e->posture.pos = v3(hq.x, st ? st->blast.top : 0.0F, 0.0F);
    ssb64s_set_ground(e);
    e->coll.floor_line = -2;
    e->coll.floor_flags = SM_SURF_PASS;
    e->coll.floor_normal = (Vec2){ 0.0F, 1.0F };
    ssb64_set_status(w, e, SSB64_ST_REBIRTHDOWN, 100.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    ssb64s_stop_vel_all(e);
    SSB64RebirthVars *v = S64_VARS(e, SSB64RebirthVars);
    v->halo_lower_wait = REBIRTH_HALO_LOWER_WAIT;
    v->halo_despawn_wait = REBIRTH_HALO_DESPAWN_WAIT;
    v->pos = e->posture.pos;
    v->halo_offset = v3(hq.x, hq.y, 0.0F);
    v->halo_number = number;
    x->is_ghost = 1;
    // ref: ftCommonRebirthDownSetStatus: the halo (efManagerRebirthHaloMakeEffect, the attributes' size) and
    // the rebirth colour animation
    if (ssb64_fx_live(w)) {
        ssb64_fx_attach(w, e, SSB64_EFX_REBIRTH_HALO, v3(0.0F, 0.0F, 0.0F), 0, ATTR(w, e, halo_size));
        ssb64_fx_colanim(w, e, SSB64_COLANIM_REBIRTH, 0);
    }
}

static void rebirth_halo_wait(Entity *e)
{
    SSB64RebirthVars *v = S64_VARS(e, SSB64RebirthVars);
    if (v->halo_despawn_wait != 0) v->halo_despawn_wait--;
    if (v->halo_lower_wait != 0) v->halo_lower_wait--;
}

static void rebirth_stand_set(World *w, Entity *e)
{
    SSB64RebirthVars keep = *S64_VARS(e, SSB64RebirthVars);
    // (the halo and colour animation stay: FTSTATUS_PRESERVE_EFFECT | _COLANIM)
    ssb64_set_status(w, e, SSB64_ST_REBIRTHSTAND, 0.0F, 1.0F, SSB64_PRESERVE_EFFECT | SSB64_PRESERVE_COLANIM);
    ssb64_play_anim_events(w, e);
    *S64_VARS(e, SSB64RebirthVars) = keep;
    ssb64_ext(e)->is_ghost = 1;
}

static void rebirth_wait_set(World *w, Entity *e)
{
    SSB64RebirthVars keep = *S64_VARS(e, SSB64RebirthVars);
    ssb64_set_status(w, e, SSB64_ST_REBIRTHWAIT, 0.0F, 1.0F, SSB64_PRESERVE_EFFECT | SSB64_PRESERVE_COLANIM);
    *S64_VARS(e, SSB64RebirthVars) = keep;
    ssb64_ext(e)->is_ghost = 1;
}

static void rebirth_down_update(World *w, Entity *e)
{
    rebirth_halo_wait(e);
    if (S64_VARS(e, SSB64RebirthVars)->halo_despawn_wait == (REBIRTH_HALO_DESPAWN_WAIT - REBIRTH_HALO_STAND_WAIT))
        rebirth_stand_set(w, e);
}

static void rebirth_stand_update(World *w, Entity *e)
{
    rebirth_halo_wait(e);
    if (S64_ANIM_FRAME(e) <= 0.0F) rebirth_wait_set(w, e);
}

static void rebirth_leave(World *w, Entity *e)
{
    ssb64_ext(e)->is_ghost = 0;
    ssb64_ext(e)->ko_counted = 0;
    ssb64_set_timed_invincible(e, REBIRTH_INVINCIBLE_FRAMES);
    (void)w;
}

static void rebirth_wait_update(World *w, Entity *e)
{
    rebirth_halo_wait(e);
    if (S64_VARS(e, SSB64RebirthVars)->halo_despawn_wait == 0) {
        rebirth_leave(w, e);
        ssb64s_fall_set(w, e);
    }
}

static void rebirth_wait_interrupt(World *w, Entity *e)
{
    if (ssb64s_ground_gates(w, e)) rebirth_leave(w, e);
}

// ref: ftCommonRebirthCommonProcMap: lowered on a parabola from the top to the halo's height
static void rebirth_map(World *w, Entity *e)
{
    (void)w;
    SSB64RebirthVars *v = S64_VARS(e, SSB64RebirthVars);
    f32 k = (f32)(v->halo_lower_wait * v->halo_lower_wait);
    e->posture.pos.y = (((v->pos.y - v->halo_offset.y) / 8100.0F) * k) + v->halo_offset.y;
}

// --- the table ----------------------------------------------------------------------------------
#define S(id, name, upd, intr, phys, map) [id] = { name, id, -1, upd, intr, phys, map }
const StateDef kSSB64DamageStates[SSB64_ST_COUNT] = {
    S(SSB64_ST_DEADDOWN, "DeadDown", dead_update, NULL, NULL, NULL),
    S(SSB64_ST_DEADLEFTRIGHT, "DeadLeftRight", dead_update, NULL, NULL, NULL),
    S(SSB64_ST_DEADUPSTAR, "DeadUpStar", dead_up_star_update, NULL, NULL, NULL),
    S(SSB64_ST_DEADUPFALL, "DeadUpFall", dead_up_fall_update, NULL, NULL, NULL),
    S(SSB64_ST_REBIRTHDOWN, "RebirthDown", rebirth_down_update, NULL, NULL, rebirth_map),
    S(SSB64_ST_REBIRTHSTAND, "RebirthStand", rebirth_stand_update, NULL, NULL, rebirth_map),
    S(SSB64_ST_REBIRTHWAIT, "RebirthWait", rebirth_wait_update, rebirth_wait_interrupt, NULL, rebirth_map),
    S(SSB64_ST_DAMAGEHI1, "DamageHi1", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEHI2, "DamageHi2", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEHI3, "DamageHi3", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEN1, "DamageN1", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEN2, "DamageN2", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEN3, "DamageN3", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGELW1, "DamageLw1", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGELW2, "DamageLw2", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGELW3, "DamageLw3", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEAIR1, "DamageAir1", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEAIR2, "DamageAir2", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEAIR3, "DamageAir3", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEE1, "DamageE1", damage_update, damage_interrupt, damage_physics, ssb64s_map_update_kinetics),
    S(SSB64_ST_DAMAGEE2, "DamageE2", damage_air_update, damage_air_interrupt, damage_physics, damage_air_map),
    S(SSB64_ST_DAMAGEFLYHI, "DamageFlyHi", damage_air_update, damage_air_interrupt, damage_physics, damage_air_map),
    S(SSB64_ST_DAMAGEFLYN, "DamageFlyN", damage_air_update, damage_air_interrupt, damage_physics, damage_air_map),
    S(SSB64_ST_DAMAGEFLYLW, "DamageFlyLw", damage_air_update, damage_air_interrupt, damage_physics, damage_air_map),
    S(SSB64_ST_DAMAGEFLYTOP, "DamageFlyTop", damage_air_update, damage_air_interrupt, damage_physics, damage_air_map),
    S(SSB64_ST_DAMAGEFLYROLL, "DamageFlyRoll", damage_air_update, damage_air_interrupt, damage_physics, damage_air_map),
    S(SSB64_ST_WALLDAMAGE, "WallDamage", walldamage_update, damage_air_interrupt, damage_physics, damage_air_map),
    S(SSB64_ST_DOWNBOUNCED, "DownBounceD", downbounce_update, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_ground_break),
    S(SSB64_ST_DOWNBOUNCEU, "DownBounceU", downbounce_update, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_ground_break),
    S(SSB64_ST_DOWNWAITD, "DownWaitD", downwait_update, downwait_interrupt, ssb64s_phys_ground_friction, ssb64s_map_fall_on_ground_break),
    S(SSB64_ST_DOWNWAITU, "DownWaitU", downwait_update, downwait_interrupt, ssb64s_phys_ground_friction, ssb64s_map_fall_on_ground_break),
    S(SSB64_ST_DOWNSTANDD, "DownStandD", ssb64s_anim_end_wait, downstand_interrupt, ssb64s_phys_ground_friction, ssb64s_map_fall_on_ground_break),
    S(SSB64_ST_DOWNSTANDU, "DownStandU", ssb64s_anim_end_wait, downstand_interrupt, ssb64s_phys_ground_friction, ssb64s_map_fall_on_ground_break),
    S(SSB64_ST_PASSIVESTANDF, "PassiveStandF", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_PASSIVESTANDB, "PassiveStandB", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_DOWNFORWARDD, "DownForwardD", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_DOWNFORWARDU, "DownForwardU", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_DOWNBACKD, "DownBackD", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_DOWNBACKU, "DownBackU", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_DOWNATTACKD, "DownAttackD", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_DOWNATTACKU, "DownAttackU", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_PASSIVE, "Passive", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_ground_break),
    S(SSB64_ST_REBOUNDWAIT, "ReboundWait", rebound_wait_update, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_ground_break),
    S(SSB64_ST_REBOUND, "Rebound", rebound_update, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_ground_break),
};

// GameModule.ko_predict (sm_kopredict.h): the victim's hit, flown forward on the scratch sim with every pad neutral. The hitstun is the
// game's own (ftCommonDamageCommonProcUpdate counts SSB64DamageVars.hitstun_tics down; nothing but the tech at a floor ends it early, and
// that is the stage contact the flight already refuses); a launch into the ceiling is the star KO (ssb64_dead_check: DeadUpStar or
// DeadUpFall, both a KO, at the same tick) and counts as one. A throw's hit is predicted when its launch has happened (the hit's step:
// ssb64_damage_launch sets the hitstun). A flight the stage touches (a floor, wall or ceiling bounce) is no sure KO (sm_kopredict.h).
static s32 ko_stun_left(const World *w, const Entity *e)
{
    (void)w;
    return ((const SSB64Ext *)e->game_ext)->is_hitstun ? e->fighter.hitstun : 0;
}

s32 ssb64_ko_predict(const World *w, const Entity *e)
{
    static const SimKoRules rules = { ko_stun_left, 200 };
    if (e->kind != SM_KIND_FIGHTER) return -1;
    return sim_ko_flight(w, e, sim_ko_stop(w, e), &rules);
}
