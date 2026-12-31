// ssb64_ft_kirby.c — Kirby's own special statuses: Final Cutter (special HI, with its shockwave weapon), Stone
// (special LW), and (below) Inhale and the copy abilities (special N).
// ref: src/ft/ftchar/ftkirby/ftkirbyspecialhi.c, ftkirbyspeciallw.c, ftkirbyspecialn.c, ftkirbycopy*specialn.c,
//      ftkirby.h, ftkirbystatus.h; src/wp/wpkirby/wpkirbycutter.c; src/ft/ftcommon/ftcommoncapturekirby.c
#include "ssb64_effect.h"
#include "ssb64_env.h"
#include "ssb64_math.h"
#include "ssb64_states.h"
#include "ssb64_weapon.h"

// ref: ftkirbystatus.h dFTKirbySpecialStatusDescs (nFTKirbyStatus*)
enum {
    KIRBY_SPECIALHI = 256, KIRBY_SPECIALHILANDING, KIRBY_SPECIALAIRHI, KIRBY_SPECIALAIRHIFALL,
    KIRBY_SPECIALLWSTART, KIRBY_SPECIALLWUNK, KIRBY_SPECIALLWHOLD, KIRBY_SPECIALLWEND,
    KIRBY_SPECIALAIRLWSTART, KIRBY_SPECIALAIRLWHOLD, KIRBY_SPECIALAIRLWLANDING, KIRBY_SPECIALAIRLWFALL,
    KIRBY_SPECIALAIRLWEND,
};

#define LR(e) S64_LR(e)
#define FLAG(e, i) S64_FLAG(e, i)
#define AIRDRIFT_CLAMP_RANGE_MIN 8   // FTPHYSICS_AIRDRIFT_CLAMP_RANGE_MIN

// ref: ftkirby.h FTKIRBY_FINALCUTTER_*
#define FINALCUTTER_BEAM_SPAWN_JOINT 0
#define FINALCUTTER_OFF_X 200.0F
#define FINALCUTTER_AIR_ACCEL_MUL 0.5F
#define FINALCUTTER_AIR_SCALE 0.8F      // ftKirbySpecialAirHiProcPhysics: TopN's scale while the rise is read
// ref: wpvars.h WPFINALCUTTER_*
#define WPFINALCUTTER_LIFETIME 20
#define WPFINALCUTTER_VEL 100.0F
// ref: ftkirby.h FTKIRBY_STONE_* (US)
#define STONE_DURATION_MAX 160
#define STONE_DURATION_MIN 18
#define STONE_FALL_VEL (-140.0F)
#define STONE_SLIDE_ANGLE F_CLC_DTOR32(25.0F)
#define STONE_SLIDE_TRACTION_MUL 1.15F
#define STONE_SLIDE_VEL_MUL 36.0F
#define STONE_SLIDE_CLAMP_VEL_X 30.0F
#define STONE_HEALTH_MAX 38
#define STONE_HEALTH_MID 22
#define STONE_HEALTH_LOW 10
#define STONE_COLANIM_HIGH 0x33
#define STONE_COLANIM_MID 0x34
#define STONE_COLANIM_LOW 0x35

// --- the Final Cutter's shockwave (ref: wpkirbycutter.c) ---------------------------------------------------

typedef struct CutterVars { s32 lifetime; } CutterVars;
#define CV(wp) ((CutterVars *)ssb64_weapon(wp)->vars)

static void cutter_fx(World *w, Entity *wp, u32 efx, f32 f1)
{
    if (ssb64_fx_live(w)) ssb64_fx_at(w, wp, efx, wp->posture.pos, 0, f1, 0);
}

// ref: wpMainVelSetModelPitch
static void cutter_pitch(Entity *wp)
{
    ssb64_weapon(wp)->rotate.y = (wp->kin.ch[KIN_SELF].x >= 0.0F) ? F_CST_DTOR32(90.0F) : F_CST_DTOR32(-90.0F);
}

// ref: wpKirbyCutterProcUpdate: the lifetime; along a floor it lies on the floor's slope
static bool cutter_update(World *w, Entity *wp)
{
    if (--CV(wp)->lifetime == 0) {   // wpMainDecLifeCheckExpire
        cutter_fx(w, wp, SSB64_EFX_DUST_EXPAND_SMALL, 1.0F);
        return true;
    }
    if (wp->situation == SM_GROUND)
        ssb64_weapon(wp)->rotate.z = -syUtilsArcTan2(wp->coll.floor_normal.x, wp->coll.floor_normal.y);
    return false;
}

// ref: wpKirbyCutterProcMap: it runs along the floor it was made on (off the floor's end it flies on, along its
// slope); a ceiling or a wall ends it
static bool cutter_map(World *w, Entity *wp)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    if (wp->situation == SM_AIR) {
        if (env_air(w, wp, 0) & SM_ENV_LANDED) {   // wpMapTestAllCheckFloor -> wpMapSetGround
            wp->situation = SM_GROUND;
            x->vel_ground = wp->kin.ch[KIN_SELF].x * (f32)wp->posture.facing;
        }
    } else if (!env_ground(w, wp, SM_EDGE_RUN_OFF)) {   // wpMapTestLRWallCheckFloor
        wp->situation = SM_AIR;                          // wpMapSetAir
        wp->kin.ch[KIN_SELF].x = __cosf(x->rotate.z) * x->vel_ground;
        wp->kin.ch[KIN_SELF].y = __sinf(x->rotate.z) * x->vel_ground;
        if (x->rotate.y < 0.0F) {
            wp->kin.ch[KIN_SELF].x = -wp->kin.ch[KIN_SELF].x;
            wp->kin.ch[KIN_SELF].y = -wp->kin.ch[KIN_SELF].y;
        }
    }
    if (wp->coll.mask_curr & (SM_COLL_CEIL | SM_COLL_RWALL | SM_COLL_LWALL)) {
        cutter_fx(w, wp, SSB64_EFX_DUST_EXPAND_SMALL, 1.0F);
        return true;
    }
    return false;
}

// ref: wpKirbyCutterProcHit: the sparkle; it goes through (returns FALSE)
static bool cutter_hit(World *w, Entity *wp)
{
    cutter_fx(w, wp, SSB64_EFX_SPARKLE_WHITE, 0.0F);
    return false;
}
// ref: wpKirbyCutterProcShield (also its proc_absorb): nothing
static bool cutter_shield(World *w, Entity *wp)
{
    (void)w;
    (void)wp;
    return false;
}
// ref: wpKirbyCutterProcSetOff: the sparkle, and it ends
static bool cutter_setoff(World *w, Entity *wp)
{
    cutter_fx(w, wp, SSB64_EFX_SPARKLE_WHITE, 0.0F);
    return true;
}
// ref: wpKirbyCutterProcReflector: the lifetime starts over; it faces away from the reflector
static bool cutter_reflector(World *w, Entity *wp)
{
    CV(wp)->lifetime = WPFINALCUTTER_LIFETIME;
    ssb64_weapon_reflector_set_lr(w, wp);
    cutter_pitch(wp);
    return false;
}

const SSB64WeaponDesc kSSB64WeaponCutter = {
    .kind = SSB64_WP_CUTTER, .name = "cutter",
    .proc_update = cutter_update, .proc_map = cutter_map, .proc_hit = cutter_hit, .proc_shield = cutter_shield,
    .proc_setoff = cutter_setoff, .proc_reflector = cutter_reflector, .proc_absorb = cutter_shield,
    .pierce = true, .stage_end = true,
};

// ref: wpKirbyCutterMakeWeapon (WEAPON_FLAG_COLLPROJECT | WEAPON_FLAG_PARENT_FIGHTER)
static void cutter_make(World *w, Entity *e, Vec3 pos)
{
    Entity *wp = ssb64_weapon_make(w, e, SSB64_WP_CUTTER, pos);
    if (!wp) return;
    SSB64Weapon *x = ssb64_weapon(wp);
    CV(wp)->lifetime = WPFINALCUTTER_LIFETIME;
    wp->kin.ch[KIN_SELF].x = (f32)wp->posture.facing * WPFINALCUTTER_VEL;
    // mpCollisionGetFCCommonFloor on the floor line the fighter stands on: if the spawn point is over it, the shockwave
    // starts along it
    s32 line = e->coll.floor_line;
    f32 dist;
    Vec2 n;
    if (line >= 0 && env_line_kind(w, line) == SM_LINE_FLOOR &&
        env_line_project(w, line, (Vec2){ pos.x, pos.y }, &dist, &n)) {
        wp->coll.floor_line = line;
        wp->coll.floor_normal = (Vec2){ n.x, n.y };
        wp->situation = SM_GROUND;   // wpMapSetGround
        x->vel_ground = wp->kin.ch[KIN_SELF].x * (f32)wp->posture.facing;
    }
    cutter_pitch(wp);
}

// ref: ftKirby.c / ftmanager.c: the cutter's WPAttributes (gFTDataKirbyMain)
void ssb64_kirby_load_weapons(SSB64Char *c)
{
    c->wp_attr = ssb64_file_load(llKirbyMainFileID) + llKirbyMainCutterWeaponAttributes;
    // the weapons of the abilities he can copy, from their fighters' files (each weapon's desc names its own: wpMarioFireball
    // MakeWeapon takes its table's file and offset by the fighter, the others use their own fighters' globals)
    c->kirby_attr[SSB64_KATTR_MARIO_FIREBALL] = ssb64_file_load(llMarioSpecial1FileID) + llMarioSpecial1FireballWeaponAttributes;
    c->kirby_attr[SSB64_KATTR_LUIGI_FIREBALL] = ssb64_file_load(llLuigiSpecial1FileID) + llLuigiSpecial1FireballWeaponAttributes;
    c->kirby_attr[SSB64_KATTR_FOX_BLASTER] = ssb64_file_load(llFoxSpecial1FileID) + llFoxSpecial1BlasterWeaponAttributes;
    c->kirby_attr[SSB64_KATTR_SAMUS_CHARGESHOT] = ssb64_file_load(llSamusSpecial1FileID) + llSamusSpecial1ChargeShotWeaponAttributes;
    c->kirby_attr[SSB64_KATTR_LINK_BOOMERANG] = ssb64_file_load(llLinkSpecial1FileID) + llLinkSpecial1BoomerangWeaponAttributes;
    c->kirby_attr[SSB64_KATTR_PIKACHU_JOLT_AIR] = ssb64_file_load(llPikachuSpecial1FileID) + llPikachuSpecial1ThunderJoltAirWeaponAttributes;
    c->kirby_attr[SSB64_KATTR_PIKACHU_JOLT_GROUND] = ssb64_file_load(llPikachuSpecial1FileID) + llPikachuSpecial1ThunderJoltGroundWeaponAttributes;
    c->kirby_attr[SSB64_KATTR_NESS_PKFIRE] =ssb64_file_load(llNessSpecial1FileID) + llNessSpecial1PKFireWeaponAttributes;
    c->kirby_attr[SSB64_KATTR_NESS_PKFIRE_ITEM] = ssb64_file_load(llNessSpecial1FileID) + llNessSpecial1PKFireItemAttributes;
}

// --- special HI: Final Cutter (ref: ftkirbyspecialhi.c) ----------------------------------------------------

// ref: ftKirbySpecialHiProcPhysics / ...AirHiFallProcPhysics: the drift at half acceleration
static void hi_drift(World *w, Entity *e)
{
    if (!ssb64s_air_x_dec(e, ATTR(w, e, air_speed_max_x))) {
        ssb64s_air_x_stick(e, AIRDRIFT_CLAMP_RANGE_MIN, ATTR(w, e, air_accel) * FINALCUTTER_AIR_ACCEL_MUL,
                           ATTR(w, e, air_speed_max_x));
        ssb64s_air_x_friction(e, ATTR(w, e, air_friction));
    }
}

// ftPhysicsApplyAirVelTransNYZ
static void transn_yz(Entity *e)
{
    Vec3 t = ssb64s_air_vel_transn(e);
    S64_VEL_AIR(e).y = t.y;
    S64_VEL_AIR(e).z = t.z;
}

// ref: ftKirbySpecialHiProcPhysics (the ground status; the motion's TransN lifts him, the script makes him airborne)
static void hi_physics(World *w, Entity *e)
{
    transn_yz(e);
    hi_drift(w, e);
}

// ref: ftKirbySpecialAirHiProcPhysics: the same with TopN scaled to 0.8 while the TransN is read, then set to 1.0 (not
// back to the 0.91 of Kirby's attributes: the game leaves him that much bigger, hitboxes and TransN included, for the
// rest of the match; the trace's hitboxes after an air Final Cutter confirm it, claim ssb64.kirby.finalcutter-scale)
static void hi_air_physics(World *w, Entity *e)
{
    e->posture.scale = FINALCUTTER_AIR_SCALE;
    transn_yz(e);
    e->posture.scale = 1.0F;
    hi_drift(w, e);
}

// ref: ftKirbySpecialAirHiFallProcPhysics
static void hi_fall_physics(World *w, Entity *e) { hi_drift(w, e); }

// ref: ftKirbySpecialHiLandingProcPhysics
static void hi_landing_physics(World *w, Entity *e)
{
    if (e->situation == SM_GROUND) {
        ssb64s_phys_ground_transn(w, e);
    } else {
        transn_yz(e);
        hi_drift(w, e);
    }
}

// ref: ftKirbySpecialAirHiFallSetStatus: the fall carries the velocity the rise ended with; no more air jumps
static void hi_fall_set(World *w, Entity *e)
{
    f32 vel_y_bak = S64_VEL_AIR(e).y;
    ssb64_set_status(w, e, KIRBY_SPECIALAIRHIFALL, 0.0F, 1.0F, SSB64_PRESERVE_EFFECT);
    ssb64_play_anim_events(w, e);
    e->fighter.jumps_used = ATTR(w, e, jumps_max);
    S64_VEL_AIR(e).y = vel_y_bak;
}

// ref: ftKirbySpecialHiProcUpdate (both statuses)
static void hi_update(World *w, Entity *e)
{
    if (S64_ANIM_FRAME(e) <= 0.0F) hi_fall_set(w, e);
}

// ref: ftKirbySpecialHiLandingSetStatus
static void hi_landing_set(World *w, Entity *e)
{
    ssb64_set_status(w, e, KIRBY_SPECIALHILANDING, 0.0F, 1.0F, SSB64_PRESERVE_EFFECT);
    ssb64_play_anim_events(w, e);
}

// ref: ftKirbySpecialHiLandingProcUpdate: the script's flag 0 sends the shockwave out, 200 in front of TopN
static void hi_landing_update(World *w, Entity *e)
{
    if (FLAG(e, 0) != 0) {
        FLAG(e, 0) = 0;
        SSB64Ext *x = ssb64_ext(e);
        Vec3 pos = ssb64_skel_point(&ssb64_char(w, e)->skel, &x->tree, e->pose.bone, e->posture.pos, e->posture.rot,
                                    FINALCUTTER_BEAM_SPAWN_JOINT, v3(0.0F, 0.0F, 0.0F));
        if (LR(e) == +1) pos.x += FINALCUTTER_OFF_X;
        else pos.x -= FINALCUTTER_OFF_X;
        cutter_make(w, e, pos);
    }
    if (S64_ANIM_FRAME(e) <= 0.0F) ssb64s_wait_set(w, e);
}

// ref: ftKirbySpecialHiProcMap (SpecialHi and SpecialAirHi): on the ground it only leaves the floor when the edge
// is left; in the air the rise touches the stage (ledges can be caught; a floor underneath ends the dive as a landing)
static void hi_map(World *w, Entity *e)
{
    if (e->situation == SM_GROUND) {
        if (!ssb64s_map_on_edge(w, e)) e->situation = SM_AIR;   // (fp->ga alone: the status carries on)
        return;
    }
    u32 ev = ssb64_env_air(w, e, SM_AIR_CEIL_HEAVY | ssb64s_cliff_flag(e));   // mpCommonCheckFighterCeilHeavyCliff
    if (ev & SM_ENV_CLIFF) {
        ssb64s_cliffcatch_set(w, e);
    } else if ((ev & SM_ENV_LANDED) && S64_VEL_AIR(e).y < 0.0F) {
        ssb64s_set_ground(e);
        hi_landing_set(w, e);
    }
}

// ref: ftKirbySpecialAirHiFallProcMap: a floor lands him (the landing status), a ledge is caught
static void hi_fall_map(World *w, Entity *e)
{
    u32 ev = ssb64_env_air(w, e, SM_AIR_CEIL_HEAVY | ssb64s_cliff_flag(e));
    if (ev & SM_ENV_LANDED) {
        ssb64s_set_ground(e);
        ssb64_set_status(w, e, KIRBY_SPECIALHILANDING, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    } else if (ev & SM_ENV_CLIFF) {
        ssb64s_cliffcatch_set(w, e);
    }
}

// ref: ftKirbySpecialHiProcStatus
static void hi_proc_status(Entity *e) { FLAG(e, 0) = FLAG(e, 1) = FLAG(e, 2) = 0; }

// ref: ftKirbySpecialHiSetStatus / ftKirbySpecialAirHiSetStatus
static void hi_set(World *w, Entity *e)
{
    hi_proc_status(e);
    ssb64_set_status(w, e, KIRBY_SPECIALHI, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
}
static void hi_air_set(World *w, Entity *e)
{
    hi_proc_status(e);
    ssb64_set_status(w, e, KIRBY_SPECIALAIRHI, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
}

// --- special LW: Stone (ref: ftkirbyspeciallw.c) -----------------------------------------------------------

typedef struct StoneVars { s16 duration, unk, colanim_id; } StoneVars;
#define SV(e) S64_VARS(e, StoneVars)

// ref: ftKirbySpecialLwUpdateColAnim: the colour overlay follows the Stone's remaining health
static void stone_colanim(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    s32 id = STONE_COLANIM_HIGH;
    if (x->damage_resist < STONE_HEALTH_MID) id = (x->damage_resist < STONE_HEALTH_LOW) ? STONE_COLANIM_LOW : STONE_COLANIM_MID;
    if (SV(e)->colanim_id != id) {
        ssb64_fx_colanim(w, e, (u32)id, 0);
        SV(e)->colanim_id = (s16)id;
    }
}

// ref: ftKirbySpecialLwSetDamageResist: 38% of damage absorbed, up to 160 frames
static void stone_set_resist(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    x->is_damage_resist = 1;
    x->damage_resist = STONE_HEALTH_MAX;
    SV(e)->duration = STONE_DURATION_MAX;
    SV(e)->colanim_id = STONE_COLANIM_HIGH;
    ssb64_fx_colanim(w, e, STONE_COLANIM_HIGH, 0);
}

// ref: ftKirbySpecialLwSetDropFallVel
static void stone_drop_vel(Entity *e) { S64_VEL_AIR(e).y = STONE_FALL_VEL; }

// ref: ftKirbySpecialLwCheckRelease: B (tapped) lets go: at any time once held, after 18 frames while the
// stone is forming; it also ends when its duration runs out
static bool stone_check_release(Entity *e, bool is_allow_release)
{
    bool tap = (e->input.tap & SM_BTN_B) != 0;
    if (is_allow_release) {
        if (tap) return true;
    } else if ((SV(e)->duration < (STONE_DURATION_MAX - STONE_DURATION_MIN)) && tap) {
        return true;
    }
    if (SV(e)->duration > 0) {
        SV(e)->duration--;
        return false;
    }
    return true;
}

// ref: ftKirbySpecialLwEndSetStatus (leaves the floor) / ftKirbySpecialAirLwEndSetStatus
static void stone_end_set(World *w, Entity *e)
{
    ssb64s_set_air(e);
    ssb64_set_status(w, e, KIRBY_SPECIALLWEND, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
}
static void stone_air_end_set(World *w, Entity *e)
{
    ssb64_set_status(w, e, KIRBY_SPECIALAIRLWEND, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
}

// ref: ftKirbySpecialAirLwHoldSetStatus
static void stone_air_hold_set(World *w, Entity *e)
{
    ssb64_set_status(w, e, KIRBY_SPECIALAIRLWHOLD, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    stone_drop_vel(e);
}

#define PF_STONE (SSB64_PRESERVE_HITSTATUS | SSB64_PRESERVE_COLANIM)
// ... and the Stone's model (the formation's HideModelPartAll + SetModelPart(6, 2): the statuses without part events of
// their own keep it)
#define PF_STONE_MP (PF_STONE | SSB64_PRESERVE_MODELPART)

// ref: ftKirbySpecialLwStartProcUpdate: the script's flag 1 (the Stone has formed) starts the hold
static void lw_start_update(World *w, Entity *e)
{
    if (FLAG(e, 1) != 0) {
        ssb64_set_status(w, e, KIRBY_SPECIALLWHOLD, 0.0F, 1.0F, PF_STONE_MP);
        stone_set_resist(w, e);
        FLAG(e, 1) = 0;
    } else if (S64_ANIM_FRAME(e) <= 0.0F) {
        // ftKirbySpecialLwUnkSetStatus (unused in play: the formation flag comes before the motion ends)
        ssb64_set_status(w, e, KIRBY_SPECIALLWUNK, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
        ssb64_play_anim_events(w, e);
    }
}

// ref: ftKirbySpecialAirLwStartProcUpdate
static void lw_air_start_update(World *w, Entity *e)
{
    if (FLAG(e, 1) != 0) {
        stone_set_resist(w, e);
        FLAG(e, 1) = 0;
    }
    if (S64_ANIM_FRAME(e) <= 0.0F) stone_air_hold_set(w, e);
}

// ref: ftKirbySpecialLwUnkDecideNextStatus (LwUnk and AirLwHold)
static void lw_unk_decide(World *w, Entity *e, bool air)
{
    if (!ssb64_ext(e)->is_damage_resist && FLAG(e, 1) != 0) {
        if (!air) ssb64_set_status(w, e, KIRBY_SPECIALLWHOLD, 0.0F, 1.0F, PF_STONE_MP);
        stone_set_resist(w, e);
        FLAG(e, 1) = 0;
        FLAG(e, 2) = 1;
    }
    if (FLAG(e, 2) != 0) {
        if (stone_check_release(e, false)) {
            if (!air) stone_end_set(w, e);
            else stone_air_end_set(w, e);
            FLAG(e, 2) = 0;
        }
        stone_colanim(w, e);
    }
}
static void lw_unk_update(World *w, Entity *e) { lw_unk_decide(w, e, false); }
static void lw_air_hold_update(World *w, Entity *e) { lw_unk_decide(w, e, true); }

// ref: ftKirbySpecialLwHoldDecideNextStatus (LwHold, AirLwLanding: ground; AirLwFall: air)
static void lw_hold_decide(World *w, Entity *e, bool air)
{
    if (stone_check_release(e, true)) {
        if (!air) stone_end_set(w, e);
        else stone_air_end_set(w, e);
    }
    stone_colanim(w, e);
}
static void lw_hold_update(World *w, Entity *e) { lw_hold_decide(w, e, false); }
static void lw_air_fall_update(World *w, Entity *e) { lw_hold_decide(w, e, true); }

// ref: ftKirbySpecialLwHoldProcPhysics: the Stone slides down slopes (up to 25 degrees' worth) and slows by its own
// friction
static void lw_hold_physics(World *w, Entity *e)
{
    f32 rot_z = -syUtilsArcTan2(e->coll.floor_normal.x, e->coll.floor_normal.y);   // ftKirbySpecialLwGetGroundAxisYaw
    e->posture.rot.z = rot_z;
    f32 slide = rot_z;
    if (STONE_SLIDE_ANGLE < rot_z) slide = STONE_SLIDE_ANGLE;
    else if (rot_z < -STONE_SLIDE_ANGLE) slide = -STONE_SLIDE_ANGLE;
    S64_VEL_GROUND(e).x -= (__sinf(slide) * STONE_SLIDE_VEL_MUL * (f32)LR(e));
    f32 vx = S64_VEL_GROUND(e).x;
    if (vx > STONE_SLIDE_CLAMP_VEL_X) S64_VEL_GROUND(e).x = STONE_SLIDE_CLAMP_VEL_X;
    else if (vx < -STONE_SLIDE_CLAMP_VEL_X) S64_VEL_GROUND(e).x = -STONE_SLIDE_CLAMP_VEL_X;
    ssb64s_ground_friction(e, ssb64s_material_friction(e) * ATTR(w, e, traction) * STONE_SLIDE_TRACTION_MUL);
    ssb64s_ground_transfer_air(e);
}

// ref: ftKirbySpecialLwEnd / AirLwEnd: ftPhysicsApplyAirVelTransNAll
static void lw_end_physics(World *w, Entity *e)
{
    (void)w;
    S64_VEL_AIR(e) = ssb64s_air_vel_transn(e);
}

// ref: ftKirbySpecialLwStartProcMap: off the floor, the air Start (falling at 140)
static void lw_start_map(World *w, Entity *e)
{
    if (ssb64_env_ground(w, e, SM_EDGE_RUN_OFF)) return;   // mpCommonCheckFighterOnFloor
    ssb64s_set_air(e);
    ssb64_set_status(w, e, KIRBY_SPECIALAIRLWSTART, S64_ANIM_FRAME(e), 1.0F, PF_STONE);
    stone_drop_vel(e);
}

// ref: ftKirbySpecialLwUnkProcMap
static void lw_unk_map(World *w, Entity *e)
{
    if (ssb64_env_ground(w, e, SM_EDGE_RUN_OFF)) return;
    ssb64s_set_air(e);
    ssb64_set_status(w, e, KIRBY_SPECIALAIRLWHOLD, S64_ANIM_FRAME(e), 1.0F, PF_STONE);
}

// ref: ftKirbySpecialLwHoldProcMap (and AirLwLanding's): off the floor, the falling Stone, still resisting
static void lw_hold_map(World *w, Entity *e)
{
    if (ssb64_env_ground(w, e, SM_EDGE_RUN_OFF)) return;
    ssb64s_set_air(e);
    ssb64_set_status(w, e, KIRBY_SPECIALAIRLWFALL, 0.0F, 1.0F, PF_STONE_MP);
    ssb64_ext(e)->is_damage_resist = 1;
    stone_drop_vel(e);
}

// ref: ftKirbySpecialAirLwStartProcMap: landing, the ground Start from the same frame
static void lw_air_start_map(World *w, Entity *e)
{
    if (!(ssb64_env_air(w, e, 0) & SM_ENV_LANDED)) return;
    ssb64s_set_ground(e);
    ssb64_set_status(w, e, KIRBY_SPECIALLWSTART, S64_ANIM_FRAME(e), 1.0F, SSB64_PRESERVE_NONE);
}

// ref: ftKirbySpecialAirLwHoldProcMap (and AirLwFall's, the same function): landing, the landing Stone, resisting
static void lw_air_hold_map(World *w, Entity *e)
{
    if (!(ssb64_env_air(w, e, 0) & SM_ENV_LANDED)) return;
    ssb64s_set_ground(e);
    ssb64_set_status(w, e, KIRBY_SPECIALAIRLWLANDING, 0.0F, 1.0F, PF_STONE_MP);
    ssb64_ext(e)->is_damage_resist = 1;
}

// ref: mpCommonProcFighterWaitOrLanding
static void lw_end_map(World *w, Entity *e)
{
    if (ssb64_env_air(w, e, 0) & SM_ENV_LANDED) ssb64s_wait_or_landing(w, e);
}

// ref: ftKirbySpecialLwStartSetStatus
static void lw_set(World *w, Entity *e)
{
    ssb64_set_status(w, e, KIRBY_SPECIALLWSTART, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    FLAG(e, 2) = FLAG(e, 1) = 0;
    S64_VEL_AIR(e).x = S64_VEL_AIR(e).y = 0.0F;
}

// ref: ftKirbySpecialAirLwStartSetStatus: a Stone held on entering keeps resisting
static void lw_air_set(World *w, Entity *e)
{
    bool resist = ssb64_ext(e)->is_damage_resist != 0;
    ssb64_set_status(w, e, KIRBY_SPECIALAIRLWSTART, 0.0F, 1.0F, PF_STONE_MP);
    ssb64_play_anim_events(w, e);
    ssb64_ext(e)->is_damage_resist = resist ? 1 : 0;
    if (resist) {
        FLAG(e, 2) = 1;
    } else {
        FLAG(e, 2) = 0;
        FLAG(e, 1) = 0;
    }
    S64_VEL_AIR(e).x = S64_VEL_AIR(e).y = 0.0F;
}

// --- special N: Inhale (ref: ftkirbyspecialn.c; ftcommoncapturekirby.c for the victim) -------------------------

// nFTKirbyStatusSpecialN* (ground; the air statuses follow in the same order, 9 on)
enum {
    KIRBY_NSTART = 269, KIRBY_NLOOP, KIRBY_NEND, KIRBY_NCATCH, KIRBY_NEAT, KIRBY_NTHROW, KIRBY_NWAIT, KIRBY_NTURN, KIRBY_NCOPY,
    KIRBY_AIRN = 9,
};
// the victim's statuses (nFTCommonStatus*)
enum { KIRBY_ST_CAPTURE = 173, KIRBY_ST_CAPTUREWAIT, KIRBY_ST_THROWNSTAR, KIRBY_ST_THROWNCOPYSTAR };

// ref: ftkirby.h FTKIRBY_VACUUM_*
#define VACUUM_RELEASE_LAG 40
#define VACUUM_COPY_STICK_RANGE_MIN (-40)
#define VACUUM_TURN_STICK_RANGE_MIN 28
#define VACUUM_THROW_DAMAGE 10
#define VACUUM_COPY_DAMAGE 6
#define VACUUM_COPY_ANGLE F_CLC_DTOR32(75.0F)
#define VACUUM_COPY_VEL_BASE 100.0F
#define VACUUM_THROW_VEL_BASE 120.0F
#define VACUUM_STOPGFX_DIST_MIN 9216.0F
#define VACUUM_SPECIALNWAIT_DIST_MIN 1024.0F
#define VACUUM_GRAVITY_MUL 2.0F
#define VACUUM_FALL_MAX_MUL 2.0F
#define CAPTURE_OFF_X 160.0F             // ftKirbySpecialNAddCaptureDistance
#define CAPTURE_OFF_Y 100.0F
// ref: ftcommon.h FTCOMMON_CAPTUREKIRBY_*, FTCOMMON_THROWNKIRBYSTAR_*, FTCOMMON_THROWNCOPYSTAR_* (US)
#define CAPTUREKIRBY_WIGGLE_STICK_RANGE_MIN 53
#define CAPTUREKIRBY_WIGGLE_BUFFER_TICS_MAX 4
#define CAPTUREKIRBY_MAGNITUDE_MAX 220.0F
#define CAPTUREKIRBY_MAGNITUDE_MUL 0.45F
#define CAPTUREKIRBY_MAGNITUDE_ADD 0.55F
#define CAPTUREKIRBY_DIST_X_MIN 28.0F
#define CAPTUREKIRBY_DIST_Y_MIN 36.0F
#define CAPTUREKIRBY_WIGGLE_VEL 20.0F
#define CAPTUREKIRBY_BREAKOUT_WAIT 500
#define THROWNKIRBYSTAR_BREAKOUT_INPUTS_MIN 3
#define THROWNKIRBYSTAR_DECELERATE 4.0F
#define THROWNKIRBYSTAR_RELEASE_VEL_X 22.0F
#define THROWNKIRBYSTAR_RELEASE_VEL_Y 70.0F
#define THROWNCOPYSTAR_DECELERATE 5.2F
#define STICKBUFFER_TICS_MAX 254           // FTINPUT_STICKBUFFER_TICS_MAX

// the status flags the game passes (FTSTATUS_PRESERVE_*; model and texture parts and the slope contour are presentation)
#define PF_NSTART (SSB64_PRESERVE_LOOPSFX | SSB64_PRESERVE_EFFECT)
#define PF_NLOOP (SSB64_PRESERVE_LOOPSFX | SSB64_PRESERVE_EFFECT | SSB64_PRESERVE_HIT)
#define PF_NEFFECT SSB64_PRESERVE_EFFECT
#define PF_NSTAR SSB64_PRESERVE_THROWPOINTER

// ref: dKirbyMainMotion_0x0000 (FTKirbyCopy[]): per victim kind, the ability copied, its hat (model part), the effect
// scale and the damage of the star the victim is shot out as
typedef struct KirbyCopy { s16 copy_id, modelpart; f32 effect_scale; s32 star_damage; } KirbyCopy;
static const KirbyCopy kCopy[12] = {
    { 0, 12, 1.5F, 17 }, { 1, 7, 1.5F, 17 }, { 2, 4, 2.0F, 30 }, { 3, 8, 1.6F, 17 }, { 4, 11, 1.6F, 17 }, { 5, 10, 1.5F, 17 },
    { 6, 5, 1.7F, 25 }, { 7, 9, 1.7F, 17 }, { 8, 0, 1.6F, 17 }, { 9, 6, 1.5F, 17 }, { 10, 3, 1.6F, 17 }, { 11, 13, 1.6F, 17 },
};

// ref: ftkirby.h ftKirbySpecialNStatusVars (the victim reads it too: the distance it still has to travel)
typedef struct KirbyNVars { s16 copy_id, release_lag; Vec3 dist; } KirbyNVars;
#define NV(e) S64_VARS(e, KirbyNVars)
_Static_assert(sizeof(KirbyNVars) <= sizeof(((StateMachine *)0)->vars), "status vars");
// ref: ftcommon.h ftCommonCaptureKirbyStatusVars (also read by the star statuses)
typedef struct CaptureKirbyVars { s32 is_goto_capturewait, lr, is_kirby; } CaptureKirbyVars;
#define CKV(e) S64_VARS(e, CaptureKirbyVars)
#define PVK(e) (&S64_PASSIVE(e)->kirby)

s32 ssb64_kirby_hat_part(const Entity *e)
{
    s32 id = S64_PASSIVE((Entity *)e)->kirby.copy_id;
    return (id >= 0 && id < 12) ? kCopy[id].modelpart : 0;
}

static bool is_kirby_kind(const World *w, const Entity *e) { return ssb64_char(w, e)->base.kind == 8; }

// ref: ftManagerMakeFighter: no ability copied, and the ability can be lost
void ssb64_kirby_init(Entity *e)
{
    PVK(e)->copy_id = 8;   // nFTKindKirby
    PVK(e)->copysamus_charge_level = PVK(e)->copysamus_charge_recoil = PVK(e)->copydonkey_charge_level = 0;
    PVK(e)->copycaptain_falcon_punch_unk = PVK(e)->copypurin_unk = 0;
    PVK(e)->is_ignore_losecopy = 0;
    PVK(e)->copylink_boomerang = -1;
}

void ssb64_kirby_give_copy(Entity *e, s32 kind) { PVK(e)->copy_id = kind; PVK(e)->is_ignore_losecopy = kind != 8; }   // (1P Kirby Team: kept for good)

// ref: ftKirbySpecialNInitPassiveVars: the charges of the ability just left
static void init_passive_vars(Entity *e)
{
    switch (PVK(e)->copy_id) {
    case 3: PVK(e)->copysamus_charge_level = PVK(e)->copysamus_charge_recoil = 0; break;   // nFTKindSamus
    case 2: PVK(e)->copydonkey_charge_level = 0; break;                                   // nFTKindDonkey
    case 7: PVK(e)->copycaptain_falcon_punch_unk = 0; break;                              // nFTKindCaptain
    case 10: PVK(e)->copypurin_unk = 0; break;                                            // nFTKindPurin
    default: break;
    }
}

// ref: ftKirbySpecialNLoseCopy (the star and the sound are presentation)
static void lose_copy(World *w, Entity *e)
{
    init_passive_vars(e);
    if (ssb64_fx_live(w)) ssb64_fx_at(w, e, SSB64_EFX_KIRBY_LOSE_STAR, e->posture.pos, 0, 0.0F, 0);   // efManagerLoseKirbyStarMakeEffect
    PVK(e)->copy_id = 8;
    ssb64_fx_colanim(w, e, SSB64_COLANIM_RESET, 0);   // ftParamResetStatUpdateColAnim
}

// ref: ftKirbySpecialNDamageCheckLoseCopy: a heavy hit (damage level 3) loses the copy with 1 in 12
void ssb64_kirby_lose_copy_check(World *w, Entity *e)
{
    if (PVK(e)->copy_id != 8 && !PVK(e)->is_ignore_losecopy) {
        u32 r = rng_gameplay(w, entity_index(w, e), "kirby_lose_copy", 65536);   // syUtilsRandFloat() < 1/12
        if (((f32)(r & 0xFFFF) / 65536.0F) < (1.0F / 12.0F)) lose_copy(w, e);
    }
}
// the taunt (ftCommonAppealSetStatus)
void ssb64_kirby_lose_copy_appeal(World *w, Entity *e)
{
    if (PVK(e)->copy_id != 8 && !PVK(e)->is_ignore_losecopy) lose_copy(w, e);
}

// ref: ftKirbySpecialNAddCaptureDistance: where the inhale pulls to, in front of him
static Vec3 capture_point(const Entity *kirby)
{
    return v3(kirby->posture.pos.x + (CAPTURE_OFF_X * (f32)LR(kirby)), kirby->posture.pos.y + CAPTURE_OFF_Y, kirby->posture.pos.z);
}

static void n_stop_effect(World *w, Entity *e)
{
    if (ssb64_fx_live(w)) ssb64_fx_stop(w, e, SSB64_EFX_KIRBY_INHALE_WIND);   // ftKirbySpecialNStopEffect
}

static void set_immune_all(Entity *e) { ssb64_ext(e)->capture_immune_mask = SSB64_CATCH_MASK_ALL; }

// ref: ftKirbySpecialNSetCatchParams / ...GotoSetCatchParams: the inhale's catch box, by where he stands
static void n_set_catch_params(Entity *e)
{
    bool air = e->situation != SM_GROUND;
    ssb64_set_catch_params(e, SSB64_CATCH_MASK_KIRBYSPECIALN, air ? SSB64_PROC_CATCH_KIRBY_AIR_N : SSB64_PROC_CATCH_KIRBY_N,
                           SSB64_PROC_CAPTURE_KIRBY);
}

// ref: ftKirbySpecialNInitStatusVars
static void n_init_vars(Entity *e)
{
    FLAG(e, 0) = FLAG(e, 2) = FLAG(e, 1) = 0;
    NV(e)->copy_id = 8;
    NV(e)->release_lag = VACUUM_RELEASE_LAG;
    NV(e)->dist.x = 0.0F;
    NV(e)->dist.y = 0.0F;
}

// ref: ftKirbySpecialNApplyCaptureDamage: the damage the held fighter takes (staled by the inhale), its colour flash
// and the stale queue
static void apply_capture_damage(World *w, Entity *kirby, Entity *vic, s32 damage)
{
    SSB64Ext *kx = ssb64_ext(kirby);
    s32 d = ssb64_staled_damage(w, kirby, damage, kx->motion_attack_id, kx->motion_count);
    f32 kb = ssb64_knockback(w, (s32)vic->fighter.percent, d, d, 0, 100, 0, ATTR(w, vic, weight));
    ssb64_fx_damage_colanim(w, vic, SSB64_ELEMENT_NORMAL, ssb64_damage_level_kb(kb));   // ftCommonDamageUpdateDamageColAnim
    ssb64_add_percent(vic, d);
    ssb64_stale_push(kirby, vic, kx->motion_attack_id, kx->motion_count);
}

// --- the statuses' entries ---

static void n_status(World *w, Entity *e, s32 base, bool air, f32 frame, u32 preserve)
{
    ssb64_set_status(w, e, base + (air ? KIRBY_AIRN : 0), frame, 1.0F, preserve);
}

// ref: ftKirbySpecialNStartSetStatus / ftKirbySpecialAirNStartSetStatus
static void n_start_set(World *w, Entity *e, bool air)
{
    n_status(w, e, KIRBY_NSTART, air, 0.0F, SSB64_PRESERVE_NONE);
    n_init_vars(e);
    n_set_catch_params(e);
    ssb64_play_anim_events(w, e);
}
static void n_loop_set(World *w, Entity *e, bool air)
{
    n_status(w, e, KIRBY_NLOOP, air, 0.0F, PF_NSTART | SSB64_PRESERVE_NONE);
    n_set_catch_params(e);
    ssb64_play_anim_events(w, e);
}
static void n_end_set(World *w, Entity *e, bool air)
{
    n_status(w, e, KIRBY_NEND, air, 0.0F, PF_NEFFECT);
    ssb64_play_anim_events(w, e);
}
// ref: ftKirbySpecialNEatSetStatusParam
static void n_eat_set(World *w, Entity *e, bool air)
{
    n_status(w, e, KIRBY_NEAT, air, 0.0F, SSB64_PRESERVE_NONE);   // (FTSTATUS_PRESERVE_SLOPECONTOUR)
    set_immune_all(e);
    ssb64_play_anim_events(w, e);
}
// ref: ftKirbySpecialNThrowSetStatus / ...AirNThrowSetStatus
static void n_throw_set(World *w, Entity *e, bool air)
{
    n_status(w, e, KIRBY_NTHROW, air, 0.0F, PF_NEFFECT);
    set_immune_all(e);
    ssb64_play_anim_events(w, e);
}
static void n_wait_set_from_eat(World *w, Entity *e, bool air)
{
    n_status(w, e, KIRBY_NWAIT, air, 0.0F, SSB64_PRESERVE_NONE);
    set_immune_all(e);
    ssb64_play_anim_events(w, e);
}
static void n_turn_set(World *w, Entity *e, bool air)
{
    n_status(w, e, KIRBY_NTURN, air, 0.0F, PF_NEFFECT);
    set_immune_all(e);
    ssb64_play_anim_events(w, e);
}
static void n_copy_set(World *w, Entity *e, bool air)
{
    n_status(w, e, KIRBY_NCOPY, air, 0.0F, PF_NEFFECT);
    set_immune_all(e);
    ssb64_play_anim_events(w, e);
}
// ref: ftKirbySpecialNWaitSetStatusFromTurn: the held fighter faces the way Kirby did, and Kirby turns round
static void n_wait_set_from_turn(World *w, Entity *e, bool air)
{
    Entity *v = ssb64_partner(w, ssb64_ext(e)->catch_partner);
    if (v) LR(v) = LR(e);
    LR(e) = -LR(e);
    n_status(w, e, KIRBY_NWAIT, air, 0.0F, SSB64_PRESERVE_NONE);
}

// ref: ftKirbySpecialNCatchProcCatch / ftKirbySpecialAirNCatchProcCatch (+ ftKirbySpecialNCatchEatSetStatusParam): he
// has someone in the wind; the distance it still has to come is kept (the victim shortens it)
static void catch_set(World *w, Entity *e, bool air)
{
    SSB64Ext *x = ssb64_ext(e);
    n_status(w, e, KIRBY_NCATCH, air, 0.0F, PF_NSTART);
    set_immune_all(e);
    x->catch_partner = x->search;
    x->is_catch_or_capture = 0;
    ssb64_play_anim_events(w, e);
    Entity *v = ssb64_partner(w, x->catch_partner);
    if (v) {
        Vec3 pos = capture_point(e);
        NV(e)->dist.x = v->posture.pos.x - pos.x;
        NV(e)->dist.y = v->posture.pos.y - pos.y;
    }
}

// --- Start, Loop, End ---

void ssb64_kirby_thrown_star_set(World *w, Entity *e, bool copy);   // below
static void n_start_update(World *w, Entity *e) { if (S64_ANIM_FRAME(e) <= 0.0F) n_loop_set(w, e, e->situation != SM_GROUND); }

// ref: ftKirbySpecialNLoopProcUpdate: the wind blows from the script's flag 0 (presentation)
static void n_loop_update(World *w, Entity *e)
{
    if (FLAG(e, 0) == 1) {
        if (ssb64_fx_live(w)) ssb64_fx_attach(w, e, SSB64_EFX_KIRBY_INHALE_WIND, v3(0.0F, 0.0F, 0.0F), 0, 0.0F);   // efManagerKirbyInhaleWindMakeEffect
        FLAG(e, 0) = 0;
    }
}

// ref: ftKirbySpecialNLoopCheckContinueLoop: at least 40 frames, then as long as B is held
static bool n_loop_continue(Entity *e)
{
    if (NV(e)->release_lag != 0) {
        NV(e)->release_lag--;
        return true;
    }
    return (e->input.hold & SM_BTN_B) != 0;
}
static void n_loop_interrupt(World *w, Entity *e)
{
    if (!n_loop_continue(e)) n_end_set(w, e, e->situation != SM_GROUND);
}

// ref: ftKirbySpecialNCatchProcUpdate: the victim is eaten when it reaches him (32 units); beyond 96 the wind stops
static void n_catch_update(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *v = ssb64_partner(w, x->catch_partner);
    if (!v) return;
    Vec3 pos = capture_point(e);
    f32 dx = v->posture.pos.x - pos.x, dy = v->posture.pos.y - pos.y, dz = v->posture.pos.z - pos.z;
    f32 dist = (dx * dx) + (dy * dy) + (dz * dz);   // ftKirbySpecialNGetCaptureDistance
    if (dist < VACUUM_SPECIALNWAIT_DIST_MIN) {
        CKV(v)->is_goto_capturewait = 1;
        if (is_kirby_kind(w, v)) {
            NV(e)->copy_id = (s16)PVK(v)->copy_id;
            CKV(v)->is_kirby = 1;
        } else {
            NV(e)->copy_id = kCopy[ssb64_char(w, v)->base.kind].copy_id;
        }
        n_eat_set(w, e, e->situation != SM_GROUND);
    } else if (dist < VACUUM_STOPGFX_DIST_MIN) {
        n_stop_effect(w, e);
    }
}

static void n_eat_update(World *w, Entity *e)
{
    if (S64_ANIM_FRAME(e) <= 0.0F) n_wait_set_from_eat(w, e, e->situation != SM_GROUND);
}

// ref: ftKirbySpecialNThrowUpdateCheckThrowStar: the script's flag 2 spits the star out: the victim leaves as a star
static void n_throw_update_star(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    if (FLAG(e, 2) == 0) return;
    Entity *v = ssb64_partner(w, x->catch_partner);
    if (!v) return;
    ssb64_kirby_thrown_star_set(w, v, false);   // ftCommonThrownKirbyStarSetStatus (releases the hold)
    SSB64Ext *vx = ssb64_ext(v);
    vx->throw_partner = (s8)entity_index(w, e);    // ftParamSetThrowParams
    vx->throw_fkind = ssb64_char(w, e)->row;
    vx->throw_port = e->fighter.port;
    S64_VEL_AIR(v).z = 0.0F;
    S64_VEL_AIR(v).y = 0.0F;
    S64_VEL_AIR(v).x = (-(f32)LR(v) * VACUUM_THROW_VEL_BASE);
}
static void n_throw_update(World *w, Entity *e)
{
    n_throw_update_star(w, e);
    ssb64s_anim_end_wait(w, e);
}
static void n_air_throw_update(World *w, Entity *e)
{
    n_throw_update_star(w, e);
    ssb64s_anim_end_fall(w, e);
}

// ref: ftKirbySpecialNCopyInitCopyVars: the script's flag 1 takes the ability (or, already having it, only the sound)
static void n_copy_init(World *w, Entity *e)
{
    if (FLAG(e, 1) == 0) return;
    if (PVK(e)->copy_id != NV(e)->copy_id) {
        PVK(e)->copy_id = NV(e)->copy_id;   // (the hat: ParamSetModelPartDefaultID(6, copy[copy_id].copy_modelpart_id))
        init_passive_vars(e);
    }
    (void)w;
    FLAG(e, 1) = 0;
}
// ref: ftKirbySpecialNCopyUpdateCheckCopyStar: the script's flag 2 spits the victim out as a copy star, at 75 degrees
static void n_copy_update_star(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    if (FLAG(e, 2) == 0) return;
    Entity *v = ssb64_partner(w, x->catch_partner);
    if (!v) return;
    ssb64_kirby_thrown_star_set(w, v, true);   // ftCommonThrownCopyStarSetStatus
    S64_VEL_AIR(v).y = (__sinf(VACUUM_COPY_ANGLE) * VACUUM_COPY_VEL_BASE);
    S64_VEL_AIR(v).x = (__cosf(VACUUM_COPY_ANGLE) * (f32)LR(v) * VACUUM_COPY_VEL_BASE);
    S64_VEL_AIR(v).z = 0.0F;
}
static void n_copy_update(World *w, Entity *e)
{
    n_copy_init(w, e);
    n_copy_update_star(w, e);
    ssb64s_anim_end_wait(w, e);
}
static void n_air_copy_update(World *w, Entity *e)
{
    n_copy_init(w, e);
    n_copy_update_star(w, e);
    ssb64s_anim_end_fall(w, e);
}

// ref: ftKirbySpecialNThrowCheckGotoThrow / ...CopyCheckGotoCopy / ...TurnCheckGotoTurn
static bool n_check_throw(World *w, Entity *e, bool air)
{
    SSB64Ext *x = ssb64_ext(e);
    if ((e->input.tap & SM_BTN_A) && x->catch_partner >= 0) {
        Entity *v = ssb64_partner(w, x->catch_partner);
        if (v) apply_capture_damage(w, e, v, VACUUM_THROW_DAMAGE);
        n_throw_set(w, e, air);
        return true;
    }
    return false;
}
static bool n_check_copy(World *w, Entity *e, bool air)
{
    SSB64Ext *x = ssb64_ext(e);
    if (((e->input.tap & SM_BTN_B) || (S64_STICK_Y(e) < VACUUM_COPY_STICK_RANGE_MIN)) && x->catch_partner >= 0) {
        Entity *v = ssb64_partner(w, x->catch_partner);
        if (v) apply_capture_damage(w, e, v, VACUUM_COPY_DAMAGE);
        n_copy_set(w, e, air);
        return true;
    }
    return false;
}
static bool n_check_turn(World *w, Entity *e, bool air)
{
    s32 stick_x = S64_STICK_X(e);
    if (s64_iabs(stick_x) < VACUUM_TURN_STICK_RANGE_MIN) stick_x = 0;
    if (((stick_x < 0) && (LR(e) == +1)) || ((stick_x > 0) && (LR(e) == -1))) {
        n_turn_set(w, e, air);
        return true;
    }
    return false;
}
// ref: ftKirbySpecialNWaitProcInterrupt: A spits him out, B (or down) copies him, away turns Kirby round
static void n_wait_interrupt(World *w, Entity *e)
{
    if (!n_check_throw(w, e, false) && !n_check_copy(w, e, false)) n_check_turn(w, e, false);
}
// ref: ftKirbySpecialAirNWaitProcInterrupt (no turn in the air)
static void n_air_wait_interrupt(World *w, Entity *e)
{
    if (!n_check_throw(w, e, true)) n_check_copy(w, e, true);
}
static void n_turn_update(World *w, Entity *e) { if (S64_ANIM_FRAME(e) <= 0.0F) n_wait_set_from_turn(w, e, false); }
static void n_air_turn_update(World *w, Entity *e) { if (S64_ANIM_FRAME(e) <= 0.0F) n_wait_set_from_turn(w, e, true); }

// ref: ftKirbySpecialAirNWaitProcPhysics: he falls twice as fast and twice as far while he holds someone
static void n_air_wait_physics(World *w, Entity *e)
{
    if (e->fighter.fastfall) {
        S64_VEL_AIR(e).y = -ATTR(w, e, tvel_fast);   // ftPhysicsApplyFastFall
    } else {
        ssb64s_gravity(e, VACUUM_GRAVITY_MUL * ATTR(w, e, gravity), VACUUM_FALL_MAX_MUL * ATTR(w, e, tvel_base));
    }
    if (!ssb64s_air_x_dec(e, ATTR(w, e, air_speed_max_x))) ssb64s_air_x_friction(e, ATTR(w, e, air_friction));
}

// ref: ftPhysicsApplyAirVelTransNAll (the throw and the star's spit move him by the motion)
static void n_throw_physics(World *w, Entity *e)
{
    (void)w;
    S64_VEL_AIR(e) = ssb64s_air_vel_transn(e);
}

// The maps: running off a floor takes him to the air status of the same moment (mpCommonProcFighterOnFloor), landing
// back to the ground one (mpCommonProcFighterLanding). `preserve` per status as the game passes it.
static void n_map_ground(World *w, Entity *e, s32 base, u32 preserve, bool catch_params, bool immune)
{
    if (ssb64_env_ground(w, e, SM_EDGE_RUN_OFF)) return;
    ssb64s_set_air(e);
    ssb64_set_status(w, e, base + KIRBY_AIRN, S64_ANIM_FRAME(e), 1.0F, preserve);
    if (catch_params) n_set_catch_params(e);
    if (immune) set_immune_all(e);
}
static void n_map_air(World *w, Entity *e, s32 base, u32 preserve, bool catch_params, bool immune)
{
    if (!(ssb64_env_air(w, e, 0) & SM_ENV_LANDED)) return;
    ssb64s_set_ground(e);
    ssb64_set_status(w, e, base, S64_ANIM_FRAME(e), 1.0F, preserve);
    if (catch_params) n_set_catch_params(e);
    if (immune) set_immune_all(e);
}
static void n_start_map(World *w, Entity *e) { n_map_ground(w, e, KIRBY_NSTART, PF_NSTART, true, false); }
static void n_loop_map(World *w, Entity *e) { n_map_ground(w, e, KIRBY_NLOOP, PF_NLOOP, true, false); }
static void n_end_map(World *w, Entity *e) { n_map_ground(w, e, KIRBY_NEND, PF_NEFFECT, false, true); }
static void n_catch_map(World *w, Entity *e) { n_map_ground(w, e, KIRBY_NCATCH, PF_NEFFECT, false, true); }
static void n_eat_map(World *w, Entity *e) { n_map_ground(w, e, KIRBY_NEAT, PF_NEFFECT, false, true); }
static void n_wait_map(World *w, Entity *e) { n_map_ground(w, e, KIRBY_NWAIT, PF_NEFFECT, false, true); }
static void n_turn_map(World *w, Entity *e) { n_map_ground(w, e, KIRBY_NTURN, PF_NEFFECT, false, true); }
static void n_copy_map(World *w, Entity *e) { n_map_ground(w, e, KIRBY_NCOPY, PF_NEFFECT, false, true); }
// the throw stops at an edge instead (mpCommonProcFighterOnEdge)
static void n_throw_map(World *w, Entity *e)
{
    if (ssb64s_map_on_edge(w, e)) return;
    ssb64s_set_air(e);
    ssb64_set_status(w, e, KIRBY_NTHROW + KIRBY_AIRN, S64_ANIM_FRAME(e), 1.0F, PF_NEFFECT);
    set_immune_all(e);
}
static void n_air_start_map(World *w, Entity *e) { n_map_air(w, e, KIRBY_NSTART, PF_NSTART, true, false); }
static void n_air_loop_map(World *w, Entity *e) { n_map_air(w, e, KIRBY_NLOOP, PF_NLOOP, true, false); }
static void n_air_end_map(World *w, Entity *e) { n_map_air(w, e, KIRBY_NEND, PF_NEFFECT, false, true); }
static void n_air_catch_map(World *w, Entity *e) { n_map_air(w, e, KIRBY_NCATCH, PF_NEFFECT, false, true); }
static void n_air_eat_map(World *w, Entity *e) { n_map_air(w, e, KIRBY_NEAT, PF_NEFFECT, false, true); }
static void n_air_throw_map(World *w, Entity *e) { n_map_air(w, e, KIRBY_NTHROW, PF_NEFFECT, false, true); }
static void n_air_wait_map(World *w, Entity *e) { n_map_air(w, e, KIRBY_NWAIT, PF_NEFFECT, false, true); }
static void n_air_turn_map(World *w, Entity *e) { n_map_air(w, e, KIRBY_NTURN, PF_NEFFECT, false, true); }
static void n_air_copy_map(World *w, Entity *e) { n_map_air(w, e, KIRBY_NCOPY, PF_NEFFECT, false, true); }

// the ground and air updates (the table's)
static void n_end_update(World *w, Entity *e) { ssb64s_anim_end_wait(w, e); }
static void n_air_end_update(World *w, Entity *e) { ssb64s_anim_end_fall(w, e); }

static void yoshi_catch_set(World *w, Entity *e, bool air);
// ref: ftKirbySpecialNCatchProcCatch, ...AirNCatchProcCatch (the proc_catch ids)
void ssb64_kirby_proc_catch(World *w, Entity *e, u8 which)
{
    if (which >= 2) yoshi_catch_set(w, e, which == 3);   // the copied Egg Lay's tongue
    else catch_set(w, e, which == 1);
}

// --- the victim (ref: ftcommoncapturekirby.c) ---

// ref: ftCommonCaptureKirbyUpdatePositionsAll: pulled into the mouth by at most (28, 36) a frame, shrinking as it
// comes; the distance left is kept in Kirby's status vars
static void capture_update_positions(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *k = ssb64_partner(w, x->capture_partner);
    if (!k) return;
    Vec3 dist = v3(NV(k)->dist.x, NV(k)->dist.y, 0.0F);
    f32 mag = ssb64_sqrtf((dist.x * dist.x) + (dist.y * dist.y) + (dist.z * dist.z));   // syVectorMag3D
    if (mag < CAPTUREKIRBY_MAGNITUDE_MAX) {
        mag /= CAPTUREKIRBY_MAGNITUDE_MAX;
        mag *= CAPTUREKIRBY_MAGNITUDE_MUL;
        f32 s = CAPTUREKIRBY_MAGNITUDE_ADD + mag;
        e->pose.bone[SSB64_JOINT_TRANSN].s = v3(s, s, s);   // TopN's child joint
    }
    if (sm_absf(dist.x) > CAPTUREKIRBY_DIST_X_MIN) dist.x = ((dist.x < 0.0F) ? -1 : +1) * CAPTUREKIRBY_DIST_X_MIN;
    if (sm_absf(dist.y) > CAPTUREKIRBY_DIST_Y_MIN) dist.y = ((dist.y < 0.0F) ? -1 : +1) * CAPTUREKIRBY_DIST_Y_MIN;
    NV(k)->dist.x -= dist.x;
    NV(k)->dist.y -= dist.y;
    dist = capture_point(k);
    e->posture.pos.x = NV(k)->dist.x + dist.x;
    e->posture.pos.y = NV(k)->dist.y + dist.y;
    e->posture.pos.z = k->posture.pos.z;
}

// ref: ftCommonCaptureWaitKirbySetStatus: hidden, untouchable, mashing for 500
static void capturewait_set(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    ssb64_set_status(w, e, KIRBY_ST_CAPTUREWAIT, 0.0F, 1.0F, SSB64_PRESERVE_NONE);   // (TEXTUREPART | MODELPART)
    set_immune_all(e);
    x->is_invisible = 1;
    ssb64_set_hitstatus_all(e, SSB64_HITSTATUS_INTANGIBLE);
    x->breakout_wait = CAPTUREKIRBY_BREAKOUT_WAIT;   // ftCommonCaptureTrappedInitBreakoutVars
    x->breakout_lr = x->breakout_ud = 0;
}

// ref: ftCommonCaptureKirbyProcPhysics
static void capture_physics(World *w, Entity *e)
{
    capture_update_positions(w, e);
    if (e->sm.id == KIRBY_ST_CAPTURE && CKV(e)->is_goto_capturewait) capturewait_set(w, e);
}

// ref: ftCommonCaptureKirbyProcCapture (the victim's proc_capture)
void ssb64_kirby_proc_capture(World *w, Entity *vic, Entity *holder)
{
    SSB64Ext *x = ssb64_ext(vic);
    ssb64_capture_begin(w, vic, holder, true);
    x->is_catch_or_capture = 0;
    ssb64s_set_air(vic);
    ssb64_set_status(w, vic, KIRBY_ST_CAPTURE, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, vic);
    CKV(vic)->is_goto_capturewait = 0;
    CKV(vic)->lr = 0;
    CKV(vic)->is_kirby = 0;
    set_immune_all(vic);
    ssb64s_stop_vel_all(vic);
    capture_physics(w, vic);
    ssb64_map_project_floor(w, vic);
}

// ref: ftCommonCaptureWaitKirbyProcMap: inside Kirby (10 units behind his facing)
static void capturewait_map(World *w, Entity *e)
{
    Entity *k = ssb64_partner(w, ssb64_ext(e)->capture_partner);
    if (!k) return;
    e->posture.pos = k->posture.pos;
    if (LR(k) == +1) e->posture.pos.x += 10.0F;
    else e->posture.pos.x -= 10.0F;
}

// ref: ftKirbySpecialNWaitSwitchStatusAir
static void wait_to_air(World *w, Entity *k)
{
    ssb64s_set_air(k);
    ssb64_set_status(w, k, KIRBY_NWAIT + KIRBY_AIRN, S64_ANIM_FRAME(k), 1.0F, PF_NEFFECT);
    set_immune_all(k);
}

// ref: ftCommonCaptureWaitKirbyUpdateBreakoutVars: the stick's flicks make Kirby hop and shuffle (a tap up lifts him off
// the floor, a flick down drops him through a platform)
static void capturewait_wiggle(World *w, Entity *e, Entity *k)
{
    SSB64Ext *x = ssb64_ext(e);
    if (k->sm.id != KIRBY_NWAIT && k->sm.id != KIRBY_NWAIT + KIRBY_AIRN) return;
    bool wiggle = false;
    if ((S64_STICK_Y(e) >= CAPTUREKIRBY_WIGGLE_STICK_RANGE_MIN) && (x->tap_stick_y < CAPTUREKIRBY_WIGGLE_BUFFER_TICS_MAX)) {
        x->tap_stick_y = STICKBUFFER_TICS_MAX;
        wiggle = true;
        if (k->situation == SM_GROUND) {
            wait_to_air(w, k);
            S64_VEL_AIR(k).y = CAPTUREKIRBY_WIGGLE_VEL;
        }
    } else if ((S64_STICK_Y(e) <= -CAPTUREKIRBY_WIGGLE_STICK_RANGE_MIN) && (x->tap_stick_y < CAPTUREKIRBY_WIGGLE_BUFFER_TICS_MAX) &&
               (k->coll.floor_flags & 0x4000)) {
        x->tap_stick_y = STICKBUFFER_TICS_MAX;
        wiggle = true;
        if (k->situation == SM_GROUND) {
            wait_to_air(w, k);
            k->coll.ignore_line = k->coll.floor_line;
            S64_VEL_AIR(k).y = -CAPTUREKIRBY_WIGGLE_VEL;
        }
    }
    if ((s64_iabs(S64_STICK_X(e)) >= (CAPTUREKIRBY_WIGGLE_STICK_RANGE_MIN + 3)) && (x->tap_stick_x < (CAPTUREKIRBY_WIGGLE_BUFFER_TICS_MAX * 2))) {
        x->tap_stick_x = STICKBUFFER_TICS_MAX;
        wiggle = true;
        s32 dir = (S64_STICK_X(e) < 0) ? -1 : 1;
        if (k->situation == SM_GROUND) S64_VEL_GROUND(k).x = ((f32)dir * (f32)LR(k)) * CAPTUREKIRBY_WIGGLE_VEL;
        else S64_VEL_AIR(k).x = (f32)dir * CAPTUREKIRBY_WIGGLE_VEL;
    }
    if (wiggle) {   // lbCommonAddFighterPartsFigatree(.., figatree, 0.0F): Kirby's animation starts over
        SSB64Ext *kx = ssb64_ext(k);
        kx->anim_phase = SSB64_ANIM_CHANGED;
        kx->anim_frame = 0.0F;
        k->anim.ended = false;
    }
}

// ref: ftCommonCaptureWaitKirbyProcInterrupt: mashing breaks out (each press and flick counts five); Kirby and the
// victim are both thrown clear
static void capturewait_interrupt(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *k = ssb64_partner(w, x->capture_partner);
    if (!k) return;
    capturewait_wiggle(w, e, k);
    s32 breakout_wait = x->breakout_wait;
    ssb64_breakout_mash(e);   // ftCommonCaptureTrappedUpdateBreakoutVars
    x->breakout_wait -= ((breakout_wait - x->breakout_wait) * 5);
    x->breakout_wait--;
    if (x->breakout_wait > 0) return;
    // the one who caught it (ftCommonCaptureApplyCatchKnockback: dFTCommonCaptureKirbyKnockbackCatch { 361, 100, 90, 0 })
    f32 kb = ssb64_knockback(w, (s32)k->fighter.percent, 0, 0, 90, 100, 0, ATTR(w, k, weight));
    ssb64_damage_launch(w, k, -1, 0, kb, 361, LR(k), 1, SSB64_ELEMENT_NORMAL, -1, true);
    // and the victim ({ 80, 100, 60, 0 })
    ssb64_thrown_lose_grip(w, e);
    if (e->situation == SM_AIR) {
        e->fighter.jumps_used = 1;
        e->posture.pos.z = 0.0F;
        S64_VEL_AIR(e).z = 0.0F;
    }
    kb = ssb64_knockback(w, (s32)e->fighter.percent, 0, 0, 60, 100, 0, ATTR(w, e, weight));
    s32 lr = (e->posture.pos.x < k->posture.pos.x) ? +1 : -1;
    ssb64_damage_launch(w, e, -1, 0, kb, 80, lr, 1, SSB64_ELEMENT_NORMAL, -1, true);
    ssb64_ext(k)->catch_partner = -1;
    x->capture_partner = -1;
}

// --- the star the victim leaves as (ref: ftCommonThrownKirbyStar*, ftCommonThrownCopyStar*) ---

// ref: ftCommonThrownKirbyEscape
static void star_escape(World *w, Entity *e)
{
    ssb64_set_status(w, e, SSB64_ST_FALL, 0.0F, 1.0F, SSB64_PRESERVE_DAMAGEPLAYER);
}

// ref: ftCommonThrownCommonStarProcHit: it hit someone, and falls
static void star_proc_hit(World *w, Entity *e)
{
    ssb64_set_status(w, e, SSB64_ST_FALL, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64s_clamp_air_x_max(w, e);
}
void ssb64_kirby_star_proc_hit(World *w, Entity *e) { star_proc_hit(w, e); }

// ref: ftCommonThrownCommonStarUpdatePhysics: slowing along its flight for flag1 frames (mashing shortens it), then
// the escape: the fighter reappears (copy star: at once; Kirby star: flung off with a bounce)
static void star_physics_common(World *w, Entity *e, f32 decelerate)
{
    SSB64Ext *x = ssb64_ext(e);
    Vec3 *va = &S64_VEL_AIR(e);
    if (FLAG(e, 1) != 0 && FLAG(e, 2) != 3) {
        f32 sqrt_vel = ssb64_sqrtf((va->x * va->x) + (va->y * va->y));
        if (decelerate < sqrt_vel) {
            va->x = (va->x * (sqrt_vel - decelerate)) / sqrt_vel;
            va->y = (va->y * (sqrt_vel - decelerate)) / sqrt_vel;
            LR(e) = (va->y < 0.0F) ? -1 : +1;
        } else {
            va->x = va->y = 0.0F;
        }
        FLAG(e, 1)--;
        ssb64_breakout_mash(e);   // ftCommonCaptureTrappedUpdateBreakoutVars
        if (x->breakout_wait <= 0) FLAG(e, 1) = 0;
    } else {
        if (FLAG(e, 2) == 1) {
            if (is_kirby_kind(w, e) && CKV(e)->is_kirby != 0) {
                init_passive_vars(e);
                PVK(e)->copy_id = 8;
            }
            x->is_invisible = 0;
            ssb64_set_hitstatus_all(e, SSB64_HITSTATUS_NORMAL);
            if (ssb64_fx_live(w)) ssb64_fx_stop(w, e, SSB64_EFX_NONE);   // ftParamProcStopEffect
            star_escape(w, e);
            if (ssb64_fx_live(w)) ssb64_fx_at(w, e, SSB64_EFX_KIRBY_STAR_SPLASH, e->posture.pos, (-va->x < 0.0F) ? -1 : +1, 0.0F, 0);
        } else {
            if (FLAG(e, 2) == 2) {
                FLAG(e, 1) = 4;
                FLAG(e, 2) = 3;
                va->y = THROWNKIRBYSTAR_RELEASE_VEL_Y;
                if (CKV(e)->lr != 0) va->x = (f32)CKV(e)->lr * THROWNKIRBYSTAR_RELEASE_VEL_X;
                else va->x = ((va->x < 0.0F) ? -1 : +1) * THROWNKIRBYSTAR_RELEASE_VEL_X;
                if (ssb64_fx_live(w)) {
                    ssb64_fx_stop(w, e, SSB64_EFX_NONE);
                    ssb64_fx_at(w, e, SSB64_EFX_KIRBY_STAR_SPLASH, e->posture.pos, (-va->x < 0.0F) ? -1 : +1, 0.0F, 0);
                }
                x->is_invisible = 0;
                ssb64_set_hitstatus_all(e, SSB64_HITSTATUS_NORMAL);
            }
            if (FLAG(e, 2) == 3) {
                f32 scale = (4.0F - (f32)FLAG(e, 1)) * 0.25F;
                scale *= CAPTUREKIRBY_MAGNITUDE_MUL;
                f32 s = CAPTUREKIRBY_MAGNITUDE_ADD + scale;
                e->pose.bone[SSB64_JOINT_TRANSN].s = v3(s, s, s);
                if (FLAG(e, 1)-- <= 0) star_escape(w, e);
            }
        }
    }
}
static void star_physics(World *w, Entity *e) { star_physics_common(w, e, THROWNKIRBYSTAR_DECELERATE); }
static void copystar_physics(World *w, Entity *e) { star_physics_common(w, e, THROWNCOPYSTAR_DECELERATE); }

// ref: ftCommonThrownKirbyStarProcUpdate / ...CopyStarProcUpdate: the star trails sparks (presentation)
static void star_update(World *w, Entity *e)
{
    (void)w;
    (void)e;
}

// ref: ftCommonThrownCommonStarProcMap: bounces off the floor, the ceiling and the walls (reflecting the velocity
// about the surface; a turn back on itself shortens the flight to nothing and sets the direction it is flung)
static void star_reflect2d(Vec3 *a, Vec3 b)
{
    f32 d = ((b.x * a->x) + (b.y * a->y)) * -2.0F;   // lbCommonReflect2D
    a->x = a->x + (b.x * d);
    a->y = a->y + (b.y * d);
}
static void star_map(World *w, Entity *e)
{
    const CollState *c = &e->coll;
    u32 ev = ssb64_env_air(w, e, 0);   // mpCommonCheckFighterLanding
    Vec2 n = { 0.0F, 0.0F };
    bool hit = false;
    Vec3 pos = e->posture.pos;
    const Diamond *d = &c->diamond;
    if (ev & SM_ENV_LANDED) {
        n = c->floor_normal;
        hit = true;
    } else if (c->mask_curr & SM_COLL_CEIL) {
        n = c->ceil_normal;
        pos.y += d->top;
        hit = true;
    } else if (c->mask_curr & SM_COLL_LWALL) {
        n = c->lwall_normal;
        pos.x += d->right;
        pos.y += d->side_y;
        hit = true;
    } else if (c->mask_curr & SM_COLL_RWALL) {
        n = c->rwall_normal;
        pos.x -= d->right;
        pos.y += d->side_y;
        hit = true;
    }
    if (!hit) return;
    Vec3 vel_bak = S64_VEL_AIR(e);
    star_reflect2d(&S64_VEL_AIR(e), v3(n.x, n.y, 0.0F));
    if (((S64_VEL_AIR(e).x * vel_bak.x) + (vel_bak.y * S64_VEL_AIR(e).y)) < 0.0F) {
        CKV(e)->lr = (n.x < 0.0F) ? -1 : +1;
        FLAG(e, 1) = 0;
    }
    if (ssb64_fx_live(w)) {
        ssb64_fx_param(w, e, SSB64_EFK_QUAKE_MAG2, SSB64_JOINT_TOPN, v3(0.0F, 0.0F, 0.0F));   // efManagerQuakeMakeEffect(2)
        ssb64_fx_at(w, e, SSB64_EFX_IMPACT_WAVE, pos, 0, syUtilsArcTan2(-n.x, n.y), 0);        // efManagerImpactWaveMakeEffect
    }
}

// ref: ftCommonThrownKirbyStarInitStatusVars: the hold is let go and nobody holds anyone; which way it was thrown
static void star_init_vars(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *k = ssb64_partner(w, x->capture_partner);
    if (!k) return;
    ssb64_thrown_lose_grip(w, e);           // ftCommonThrownReleaseFighterLoseGrip
    x->capture_immune_mask = SSB64_CATCH_MASK_NONE;
    ssb64_ext(k)->capture_immune_mask = SSB64_CATCH_MASK_NONE;
    x->capture_partner = -1;
    x->catch_partner = -1;
    ssb64_ext(k)->catch_partner = -1;
    ssb64_ext(k)->capture_partner = -1;
    CKV(e)->lr = (S64_VEL_AIR(e).x < 0.0F) ? -1 : +1;
}

// ref: ftCommonThrownKirbyStarProcStatus / ftCommonThrownCopyStarProcStatus
void ssb64_kirby_proc_status(World *w, Entity *e, u8 which)
{
    switch (which) {
    case SSB64_PSTATUS_KIRBY_STAR: FLAG(e, 1) = 30; FLAG(e, 2) = 2; star_init_vars(w, e); break;
    case SSB64_PSTATUS_KIRBY_COPYSTAR: FLAG(e, 1) = 10; FLAG(e, 2) = 1; star_init_vars(w, e); break;
    default: break;
    }
}

// ref: ftCommonThrownKirbyStarSetStatus / ftCommonThrownCopyStarSetStatus
void ssb64_kirby_thrown_star_set(World *w, Entity *e, bool copy)
{
    SSB64Ext *x = ssb64_ext(e);
    if (e->situation == SM_GROUND) ssb64s_set_air(e);
    x->proc_status = copy ? SSB64_PSTATUS_KIRBY_COPYSTAR : SSB64_PSTATUS_KIRBY_STAR;
    ssb64_set_status(w, e, copy ? KIRBY_ST_THROWNCOPYSTAR : KIRBY_ST_THROWNSTAR, 0.0F, 1.0F, PF_NSTAR);
    set_immune_all(e);
    x->proc_hit = SSB64_PROC_HIT_KIRBY_STAR;
    if (!copy) {
        s32 fkind = ssb64_char(w, e)->base.kind;
        for (int i = 0; i < SM_HITBOXES; i++) {
            Hitbox *hb = &e->hit.hb[i];
            if (hb->state == SM_HB_NEW) hb->damage = (f32)ssb64_staled_damage(w, e, kCopy[fkind].star_damage, hb->move, hb->instance);
        }
    }
    x->is_invisible = 1;
    ssb64_set_hitstatus_all(e, SSB64_HITSTATUS_INTANGIBLE);
    // ftParamSetPlayerTagWait(1) and ftCommonCaptureTrappedInitBreakoutVars(.., 3): the flight is shortened by mashing
    if (!copy) {
        x->breakout_wait = THROWNKIRBYSTAR_BREAKOUT_INPUTS_MIN;
        x->breakout_lr = x->breakout_ud = 0;
    }
}

static const StateDef kKirbyCommonStates[] = {
    { "CaptureKirby", KIRBY_ST_CAPTURE, -1, NULL, NULL, capture_physics, ssb64_map_project_floor },
    { "CaptureWaitKirby", KIRBY_ST_CAPTUREWAIT, -1, NULL, capturewait_interrupt, NULL, capturewait_map },
    { "ThrownKirbyStar", KIRBY_ST_THROWNSTAR, -1, star_update, NULL, star_physics, star_map },
    { "ThrownCopyStar", KIRBY_ST_THROWNCOPYSTAR, -1, star_update, NULL, copystar_physics, star_map },
};
const StateDef *ssb64_kirby_common_state(s32 status)
{
    for (u32 i = 0; i < SM_ARRAY_COUNT(kKirbyCommonStates); i++)
        if (kKirbyCommonStates[i].native_id == status) return &kKirbyCommonStates[i];
    return NULL;
}

// --- the copied abilities (ref: ftkirbycopy<fighter>specialn.c) -----------------------------------------------
// Kirby's own statuses for each copied special N, on the fighter copied's weapons and moves. nFTKirbyStatusCopy*.
enum {
    KIRBY_COPYMARIO = 231, KIRBY_COPYMARIO_AIR, KIRBY_COPYLUIGI, KIRBY_COPYLUIGI_AIR, KIRBY_COPYFOX, KIRBY_COPYFOX_AIR,
    KIRBY_COPYSAMUS_START, KIRBY_COPYSAMUS_LOOP, KIRBY_COPYSAMUS_END, KIRBY_COPYSAMUS_AIRSTART, KIRBY_COPYSAMUS_AIREND,
    KIRBY_COPYDONKEY_START, KIRBY_COPYDONKEY_AIRSTART, KIRBY_COPYDONKEY_LOOP, KIRBY_COPYDONKEY_AIRLOOP,
    KIRBY_COPYDONKEY_END, KIRBY_COPYDONKEY_AIREND, KIRBY_COPYDONKEY_FULL, KIRBY_COPYDONKEY_AIRFULL,
    KIRBY_APPEAR_R, KIRBY_APPEAR_L,
    KIRBY_COPYPIKACHU = 252, KIRBY_COPYPIKACHU_AIR, KIRBY_COPYNESS, KIRBY_COPYNESS_AIR,
    KIRBY_COPYLINK = 287, KIRBY_COPYLINK_GET, KIRBY_COPYLINK_EMPTY, KIRBY_COPYLINK_AIR, KIRBY_COPYLINK_AIRRETURN,
    KIRBY_COPYLINK_AIREMPTY,
    KIRBY_COPYPURIN = 293, KIRBY_COPYPURIN_AIR, KIRBY_COPYCAPTAIN, KIRBY_COPYCAPTAIN_AIR,
    KIRBY_COPYYOSHI = 297, KIRBY_COPYYOSHI_CATCH, KIRBY_COPYYOSHI_RELEASE, KIRBY_COPYYOSHI_AIR, KIRBY_COPYYOSHI_AIRCATCH,
    KIRBY_COPYYOSHI_AIRRELEASE,
};

// ref: ftkirby.h FTKIRBY_COPY*
#define COPYMARIO_FIREBALL_SPAWN_JOINT 17
#define COPYFOX_BLASTER_SPAWN_JOINT 17
#define COPYFOX_BLASTER_SPAWN_OFF_X 70.0F
#define COPYPIKACHU_THUNDERJOLT_SPAWN_JOINT 0
#define COPYPIKACHU_THUNDERJOLT_SPAWN_ANGLE F_CLC_DTOR32(-45.0F)
#define COPYPIKACHU_THUNDERJOLT_SPAWN_OFF_X 200.0F
#define COPYPIKACHU_THUNDERJOLT_SPAWN_OFF_Y 200.0F
#define COPYPIKACHU_THUNDERJOLTVEL 40.0F
#define COPYPIKACHU_THUNDERJOLT_COLANIM 0x3B
#define COPYNESS_PKFIRE_SPAWN_JOINT 0
#define COPYNESS_PKFIRE_SPAWN_OFF_X 240.0F
#define COPYNESS_PKFIRE_SPAWN_OFF_Y 190.0F
#define COPYNESS_PKFIRE_SPARK_ANGLE_AIR F_CLC_DTOR32(-38.0F)
#define COPYNESS_PKFIRE_SPARK_ANGLE_GROUND F_CLC_DTOR32(-3.6F)
#define COPYNESS_PKFIRE_SPARK_VEL_AIR 95.0F
#define COPYNESS_PKFIRE_SPARK_VEL_GROUND 73.0F
#define COPYPURIN_POUND_VEL_BASE 65.0F
#define COPYPURIN_POUND_VEL_MUL 0.92F
#define COPYCAPTAIN_FALCONPUNCH_VEL_BASE 65.0F
#define COPYCAPTAIN_FALCONPUNCH_VEL_MUL 0.92F

static Vec3 joint_pos(World *w, Entity *e, s32 joint, Vec3 off)
{
    SSB64Ext *x = ssb64_ext(e);
    return ssb64_skel_point_sz(&ssb64_char(w, e)->skel, &x->tree, e->pose.bone, e->posture.pos, e->posture.rot, e->posture.scale, joint,
                               off);
}

// The copies of the plain kind (a script flag throws the weapon from an accessory proc; a ground status and an air one that
// switch into each other at the same animation frame): Mario, Luigi, Pikachu and Ness.
typedef struct SimpleCopy {
    s16 st, air;          // the ground and the air status
    u32 pf;               // what a ground/air switch keeps
    u8 edge_stop;         // the ground status stops at an edge (mpCommonProcFighterOnEdge), else it runs off (OnFloor)
    u8 air_drift;         // the air status drifts (ApplyAirVelDrift), else air friction
    u8 air_fastfall;      // the air status set keeps the fast fall
    u8 wait_or_fall;      // the end is wait-or-fall for both (Mario), else wait on the ground and fall in the air
} SimpleCopy;
#define PF_HC (SSB64_PRESERVE_HITSTATUS | SSB64_PRESERVE_EFFECT | SSB64_PRESERVE_COLANIM)
static const SimpleCopy kSimple[] = {
    { KIRBY_COPYMARIO, KIRBY_COPYMARIO_AIR, SSB64_PRESERVE_COLANIM, 1, 1, 1, 1 },
    { KIRBY_COPYLUIGI, KIRBY_COPYLUIGI_AIR, SSB64_PRESERVE_COLANIM, 1, 1, 1, 1 },
    { KIRBY_COPYPIKACHU, KIRBY_COPYPIKACHU_AIR, PF_HC, 0, 0, 0, 0 },
    { KIRBY_COPYNESS, KIRBY_COPYNESS_AIR, PF_HC, 0, 0, 0, 0 },
};
static const SimpleCopy *simple_of(s32 status)
{
    for (u32 i = 0; i < SM_ARRAY_COUNT(kSimple); i++)
        if (kSimple[i].st == status || kSimple[i].air == status) return &kSimple[i];
    return NULL;
}

// the accessory procs: ftKirbyCopyMarioSpecialNProcAccessory, ...PikachuSpecialNProcAccessory, ...NessSpecialNProcAccessory
void ssb64_kirby_accessory(World *w, Entity *e)
{
    if (FLAG(e, 0) == 0) return;
    switch (e->sm.id) {
    case KIRBY_COPYMARIO: case KIRBY_COPYMARIO_AIR: case KIRBY_COPYLUIGI: case KIRBY_COPYLUIGI_AIR: {
        FLAG(e, 0) = 0;
        Vec3 pos = joint_pos(w, e, COPYMARIO_FIREBALL_SPAWN_JOINT, v3(0.0F, 0.0F, 0.0F));
        // the fireball by the ability: Mario's (also the Metal Mario that is never copied), else Luigi's
        ssb64_mario_fireball_make(w, e, pos, PVK(e)->copy_id == 0 ? 0 : 1);
        break;
    }
    case KIRBY_COPYPIKACHU: case KIRBY_COPYPIKACHU_AIR: {
        FLAG(e, 0) = 0;
        Vec3 pos = joint_pos(w, e, COPYPIKACHU_THUNDERJOLT_SPAWN_JOINT, v3(0.0F, 0.0F, 0.0F));
        pos.x += COPYPIKACHU_THUNDERJOLT_SPAWN_OFF_X * (f32)LR(e);
        pos.y += COPYPIKACHU_THUNDERJOLT_SPAWN_OFF_Y;
        Vec3 vel = v3(__cosf(COPYPIKACHU_THUNDERJOLT_SPAWN_ANGLE) * COPYPIKACHU_THUNDERJOLTVEL * (f32)LR(e),
                      __sinf(COPYPIKACHU_THUNDERJOLT_SPAWN_ANGLE) * COPYPIKACHU_THUNDERJOLTVEL, 0.0F);
        ssb64_pikachu_jolt_make(w, e, pos, vel);
        ssb64_fx_colanim(w, e, COPYPIKACHU_THUNDERJOLT_COLANIM, 0);
        break;
    }
    case KIRBY_COPYNESS: case KIRBY_COPYNESS_AIR: {
        FLAG(e, 0) = 0;
        Vec3 pos = joint_pos(w, e, COPYNESS_PKFIRE_SPAWN_JOINT, v3(0.0F, 0.0F, 0.0F));
        pos.x += COPYNESS_PKFIRE_SPAWN_OFF_X * (f32)LR(e);
        pos.y += COPYNESS_PKFIRE_SPAWN_OFF_Y;
        f32 angle, vel;
        if (e->situation == SM_AIR) {
            angle = COPYNESS_PKFIRE_SPARK_ANGLE_AIR;
            vel = COPYNESS_PKFIRE_SPARK_VEL_AIR;
        } else {
            angle = COPYNESS_PKFIRE_SPARK_ANGLE_GROUND;
            vel = COPYNESS_PKFIRE_SPARK_VEL_GROUND;
        }
        ssb64_ness_pkfire_make(w, e, pos, v3(__cosf(angle) * vel * (f32)LR(e), __sinf(angle) * vel, 0.0F), angle);
        break;
    }
    default: break;
    }
}

static void simple_update(World *w, Entity *e)
{
    const SimpleCopy *s = simple_of(e->sm.id);
    if (!s) return;
    if (s->wait_or_fall) {
        if (S64_ANIM_FRAME(e) <= 0.0F) ssb64s_wait_or_fall(w, e);
    } else if (e->sm.id == s->st) {
        ssb64s_anim_end_wait(w, e);
    } else {
        ssb64s_anim_end_fall(w, e);
    }
}
static void simple_map(World *w, Entity *e)
{
    const SimpleCopy *s = simple_of(e->sm.id);
    if (!s) return;
    if (e->sm.id == s->st) {   // on the ground: off the edge, the air status of the same frame
        bool on = s->edge_stop ? ssb64s_map_on_edge(w, e) : ssb64_env_ground(w, e, SM_EDGE_RUN_OFF);
        if (on) return;
        ssb64s_set_air(e);
        ssb64_set_status(w, e, s->air, S64_ANIM_FRAME(e), 1.0F, s->pf);
        ssb64s_clamp_air_x_max(w, e);
    } else {                   // in the air: landing, the ground status
        if (!(ssb64_env_air(w, e, 0) & SM_ENV_LANDED)) return;
        ssb64s_set_ground(e);
        ssb64_set_status(w, e, s->st, S64_ANIM_FRAME(e), 1.0F, s->pf);
    }
    ssb64_ext(e)->proc_accessory = SSB64_PROC_ACCESSORY_KIRBY;
}
static void simple_air_drift_physics(World *w, Entity *e) { ssb64s_phys_air_drift(w, e); }
static void simple_air_friction_physics(World *w, Entity *e) { ssb64s_phys_air_friction(w, e); }

// ref: ftKirbyCopy{Mario,Pikachu,Ness}SpecialN[Air]SetStatus (+ InitStatusVars)
static void simple_set(World *w, Entity *e, const SimpleCopy *s, bool air)
{
    ssb64_set_status(w, e, air ? s->air : s->st, 0.0F, 1.0F, (air && s->air_fastfall) ? SSB64_PRESERVE_FASTFALL : SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    FLAG(e, 0) = 0;
    ssb64_ext(e)->proc_accessory = SSB64_PROC_ACCESSORY_KIRBY;
}

// --- Fox's blaster (ref: ftkirbycopyfoxspecialn.c) ---

static void fox_set(World *w, Entity *e, bool air);
// ref: ftKirbyCopyFoxSpecialNProcUpdate: the shot leaves at flag 0 (joint 17, 70 ahead); the end is wait-or-fall
static void fox_update(World *w, Entity *e)
{
    if (FLAG(e, 0) != 0) {
        FLAG(e, 0) = 0;
        Vec3 pos = joint_pos(w, e, COPYFOX_BLASTER_SPAWN_JOINT, v3(COPYFOX_BLASTER_SPAWN_OFF_X, 0.0F, 0.0F));
        ssb64_fox_blaster_make(w, e, pos);
    }
    if (S64_ANIM_FRAME(e) <= 0.0F) ssb64s_wait_or_fall(w, e);
}
// ref: ftKirbyCopyFoxSpecialNProcInterrupt: B again once the script allows it (flag 1) fires again, a new move instance
static void fox_interrupt(World *w, Entity *e)
{
    if ((FLAG(e, 1) != 0) && (e->input.tap & SM_BTN_B)) {
        fox_set(w, e, e->situation == SM_AIR);
        ssb64_set_motion_id(w, e, 21);   // nFTMotionAttackIDSpecialNCopyFox
    }
}
static void fox_set(World *w, Entity *e, bool air)
{
    ssb64_set_status(w, e, air ? KIRBY_COPYFOX_AIR : KIRBY_COPYFOX, 0.0F, 1.0F, air ? SSB64_PRESERVE_FASTFALL : SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    FLAG(e, 0) = 0;
    FLAG(e, 1) = 0;
}
// ref: mpCommonSetFighterFallOnEdgeBreak / mpCommonProcFighterWaitOrLanding
static void fox_map(World *w, Entity *e)
{
    if (e->situation == SM_GROUND) ssb64s_map_fall_on_edge_break(w, e);
    else if (ssb64_env_air(w, e, 0) & SM_ENV_LANDED) ssb64s_wait_or_landing(w, e);
}

// --- Jigglypuff's Pound (ref: ftkirbycopypurinspecialn.c) and Captain Falcon's Falcon Punch (ftkirbycopycaptainspecialn.c) ---

// ref: ftKirbyCopy{Purin,Captain}SpecialNGetAngle: the stick's height (a dead zone of 10, at most 50) as up to 20 / 30 degrees
static f32 pound_angle(s32 stick_y, f32 max_deg)
{
    s32 t = s64_iabs(stick_y);
    if (t > 50) t = 50;
    t -= 10;
    if (t < 0) t = 0;
    if (stick_y < 0) t = -t;
    return F_CLC_DTOR32((f32)((f32)t * max_deg) / 40.0F);
}
// the air physics both share (a launch along the stick at flag 1, then slowing by flag 2)
static void punch_air_physics(World *w, Entity *e, f32 max_deg, f32 vel_base, f32 vel_mul, s32 *counter)
{
    Vec3 *va = &S64_VEL_AIR(e);
    if (FLAG(e, 1) != 0) {
        FLAG(e, 1) = 0;
        (*counter)++;
        f32 boost = pound_angle(S64_STICK_Y(e), max_deg);
        va->y = __sinf(boost) * vel_base;
        va->x = __cosf(boost) * (f32)LR(e) * vel_base;
    }
    switch (FLAG(e, 2)) {
    case 0: ssb64s_phys_air_friction(w, e); break;
    case 1: va->y *= vel_mul; va->x *= vel_mul; break;
    case 2: ssb64s_phys_air_drift_fastfall(w, e); break;
    default: break;
    }
}
static void purin_air_physics(World *w, Entity *e)
{
    punch_air_physics(w, e, 20.0F, COPYPURIN_POUND_VEL_BASE, COPYPURIN_POUND_VEL_MUL, &PVK(e)->copypurin_unk);
}
static void captain_air_physics(World *w, Entity *e)
{
    punch_air_physics(w, e, 30.0F, COPYCAPTAIN_FALCONPUNCH_VEL_BASE, COPYCAPTAIN_FALCONPUNCH_VEL_MUL, &PVK(e)->copycaptain_falcon_punch_unk);
}
static void punch_ground_update(World *w, Entity *e) { ssb64s_anim_end_wait(w, e); }
static void punch_air_update(World *w, Entity *e) { ssb64s_anim_end_fall(w, e); }
// ref: ftKirbyCopyPurinSpecialNProcMap (OnFloor) / ftKirbyCopyCaptainSpecialNProcMap (OnEdge) and the air ones (Landing)
static void punch_map_common(World *w, Entity *e, s32 st, s32 air, u32 pf, bool edge_stop)
{
    if (e->sm.id == st) {
        bool on = edge_stop ? ssb64s_map_on_edge(w, e) : ssb64_env_ground(w, e, SM_EDGE_RUN_OFF);
        if (on) return;
        ssb64s_set_air(e);
        ssb64_set_status(w, e, air, S64_ANIM_FRAME(e), 1.0F, pf);
        ssb64s_clamp_air_x_max(w, e);
    } else {
        if (!(ssb64_env_air(w, e, 0) & SM_ENV_LANDED)) return;
        ssb64s_set_ground(e);
        ssb64_set_status(w, e, st, S64_ANIM_FRAME(e), 1.0F, pf);
    }
}
static void purin_map(World *w, Entity *e)
{
    punch_map_common(w, e, KIRBY_COPYPURIN, KIRBY_COPYPURIN_AIR, SSB64_PRESERVE_HITSTATUS | SSB64_PRESERVE_COLANIM, false);
}
static void captain_map(World *w, Entity *e)
{
    punch_map_common(w, e, KIRBY_COPYCAPTAIN, KIRBY_COPYCAPTAIN_AIR, SSB64_PRESERVE_EFFECT | SSB64_PRESERVE_COLANIM, true);
}
// ref: ftKirbyCopyPurinSpecialNSetStatus (the flags are cleared before the first events) / ...CaptainSpecialNSetStatus (after)
static void purin_set(World *w, Entity *e, bool air)
{
    ssb64_set_status(w, e, air ? KIRBY_COPYPURIN_AIR : KIRBY_COPYPURIN, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    FLAG(e, 0) = FLAG(e, 1) = FLAG(e, 2) = 0;
    ssb64_play_anim_events(w, e);
}
static void captain_set(World *w, Entity *e, bool air)
{
    ssb64_set_status(w, e, air ? KIRBY_COPYCAPTAIN_AIR : KIRBY_COPYCAPTAIN, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    FLAG(e, 0) = FLAG(e, 1) = FLAG(e, 2) = 0;
}
static void purin_ground_physics(World *w, Entity *e) { ssb64s_phys_ground_transn(w, e); }

// --- Yoshi's Egg Lay (ref: ftkirbycopyyoshispecialn.c; the victim's side is Yoshi's: ssb64_yoshi_capture, CaptureYoshi, the egg) ---

#define PF_Y_EFFECT SSB64_PRESERVE_EFFECT                       // (MODELPART | EFFECT)
#define PF_Y_HIT (SSB64_PRESERVE_EFFECT | SSB64_PRESERVE_HIT)   // (MODELPART | EFFECT | HIT)

// ref: ftKirbyCopyYoshiSpecialNSetCatchParams: the tongue's catch box, by where he stands (the proc_catch of each)
static void yoshi_catch_params(Entity *e, bool air)
{
    ssb64_set_catch_params(e, SSB64_CATCH_MASK_YOSHISPECIALN, air ? SSB64_PROC_CATCH_KIRBY_YOSHI_AIR_N : SSB64_PROC_CATCH_KIRBY_YOSHI_N,
                           SSB64_PROC_CAPTURE_YOSHI);
}

// ref: ftKirbyCopyYoshiSpecialNSetStatus / ...AirNSetStatus (ProcStatus: the flags the tongue's catch reads)
static void yoshi_set(World *w, Entity *e, bool air)
{
    ssb64_ext(e)->proc_status = air ? SSB64_PSTATUS_YOSHI_AIR_N : SSB64_PSTATUS_YOSHI_N;
    ssb64_set_status(w, e, air ? KIRBY_COPYYOSHI_AIR : KIRBY_COPYYOSHI, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    yoshi_catch_params(e, air);
    ssb64_play_anim_events(w, e);
}

// ref: ftKirbyCopyYoshiSpecialNCatchProcCatch / ...AirNCatchProcCatch (+ ...NCatchInitStatusVars)
static void yoshi_catch_set(World *w, Entity *e, bool air)
{
    SSB64Ext *x = ssb64_ext(e);
    ssb64_set_status(w, e, air ? KIRBY_COPYYOSHI_AIRCATCH : KIRBY_COPYYOSHI_CATCH, S64_ANIM_FRAME(e), 1.0F, PF_Y_EFFECT);
    ssb64_play_anim_events(w, e);
    set_immune_all(e);
    ssb64s_stop_vel_all(e);
    x->catch_partner = x->search;
}

// ref: ftKirbyCopyYoshiSpecialNReleaseSetStatus / ...AirNReleaseSetStatus
static void yoshi_release_set(World *w, Entity *e, bool air)
{
    ssb64_set_status(w, e, air ? KIRBY_COPYYOSHI_AIRRELEASE : KIRBY_COPYYOSHI_RELEASE, 0.0F, 1.0F, PF_Y_EFFECT);
    ssb64_play_anim_events(w, e);
    set_immune_all(e);
    FLAG(e, 2) = 0;
    FLAG(e, 1) = 0;
}

// ref: ftKirbyCopyYoshiSpecialNCatchUpdateProcStatus: the catch ends when the tongue's flag says the victim is in (flag 1) or
// its motion is over
static void yoshi_catch_update(World *w, Entity *e)
{
    bool air = e->sm.id == KIRBY_COPYYOSHI_AIRCATCH;
    if (((FLAG(e, 1) != 0) && (ssb64_ext(e)->catch_partner >= 0)) || (S64_ANIM_FRAME(e) <= 0.0F)) {
        FLAG(e, 1) = 0;
        yoshi_release_set(w, e, air);
    }
}

// ref: ftKirbyCopyYoshiSpecialAirNCatchUpdateCaptureVars: the Release status's flags tell the caught fighter to hide (flag 2)
// and to be laid as an egg (flag 1): CaptureYoshi's `stage` (the first word of its status vars, as Yoshi's own code sets it)
static void yoshi_capture_vars(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *v = ssb64_partner(w, x->catch_partner);
    if (FLAG(e, 2) != 0 && v) {
        *(s32 *)v->sm.vars = 1;
        FLAG(e, 2) = 0;
    }
    if (FLAG(e, 1) != 0 && v) {
        *(s32 *)v->sm.vars = 3;
        x->catch_partner = -1;
        FLAG(e, 1) = 0;
        x->capture_immune_mask = SSB64_CATCH_MASK_NONE;
    }
}
static void yoshi_release_update(World *w, Entity *e)
{
    yoshi_capture_vars(w, e);
    if (e->sm.id == KIRBY_COPYYOSHI_RELEASE) ssb64s_anim_end_wait(w, e);
    else ssb64s_anim_end_fall(w, e);
}
static void yoshi_update(World *w, Entity *e)
{
    if (e->sm.id == KIRBY_COPYYOSHI) ssb64s_anim_end_wait(w, e);
    else ssb64s_anim_end_fall(w, e);
}

// the maps (mpCommonProcFighterOnFloor to the air status; ...Landing back)
static void yoshi_map_pair(World *w, Entity *e, s32 st, s32 air, u32 pf, bool catch_params)
{
    if (e->sm.id == st) {
        if (ssb64_env_ground(w, e, SM_EDGE_RUN_OFF)) return;
        ssb64s_set_air(e);
        ssb64_set_status(w, e, air, S64_ANIM_FRAME(e), 1.0F, pf);
        if (catch_params) yoshi_catch_params(e, true);
    } else {
        if (!(ssb64_env_air(w, e, 0) & SM_ENV_LANDED)) return;
        ssb64s_set_ground(e);
        ssb64_set_status(w, e, st, S64_ANIM_FRAME(e), 1.0F, pf);
        if (catch_params) yoshi_catch_params(e, false);
    }
}
static void yoshi_map(World *w, Entity *e)
{
    yoshi_map_pair(w, e, KIRBY_COPYYOSHI, KIRBY_COPYYOSHI_AIR, PF_Y_HIT, true);
}
static void yoshi_catch_map(World *w, Entity *e)
{
    yoshi_map_pair(w, e, KIRBY_COPYYOSHI_CATCH, KIRBY_COPYYOSHI_AIRCATCH, PF_Y_EFFECT, false);
}
static void yoshi_release_map(World *w, Entity *e)
{
    yoshi_map_pair(w, e, KIRBY_COPYYOSHI_RELEASE, KIRBY_COPYYOSHI_AIRRELEASE, PF_Y_EFFECT, false);
}

// --- the forward throw (ref: ftkirbythrowf.c): the throw is a jump; the hold is let go when he lands (ThrowFLanding runs the
// common throw's update: the script's flag 2) ---

enum { KIRBY_THROWF = 228, KIRBY_THROWFFALL, KIRBY_THROWFLANDING };

// ref: ftKirbyThrowFProcUpdate: at the end of the jump he falls with the victim (ftKirbyThrowFFallSetStatus)
static void throwf_update(World *w, Entity *e)
{
    if (S64_ANIM_FRAME(e) <= 0.0F) {
        ssb64_set_status(w, e, KIRBY_THROWFFALL, 0.0F, 1.0F, SSB64_PRESERVE_NONE);   // (the victim may die again: is_ignore_dead)
    }
}
// ref: ftKirbyThrowFProcMap: landing on the way down is the landing
static void throwf_map(World *w, Entity *e)
{
    if ((ssb64_env_air(w, e, 0) & SM_ENV_LANDED) && (S64_VEL_AIR(e).y < 0.0F)) {
        ssb64s_set_ground(e);
        ssb64_set_status(w, e, KIRBY_THROWFLANDING, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    }
}
// ref: ftKirbyThrowFLandingProcPhysics / ProcMap
static void throwf_landing_physics(World *w, Entity *e)
{
    if (e->situation == SM_GROUND) ssb64s_phys_ground_friction(w, e);
    else S64_VEL_AIR(e) = ssb64s_air_vel_transn(e);
}
static void throwf_landing_map(World *w, Entity *e)
{
    if (e->situation == SM_GROUND) {
        if (!ssb64s_map_on_edge(w, e)) ssb64_catch_release(w, e);   // ftCommonCatchProcMap
    } else if (ssb64_env_air(w, e, 0) & SM_ENV_LANDED) {
        ssb64s_wait_or_landing(w, e);
    }
}

// --- the table (ref: ftkirbystatus.h dFTKirbySpecialStatusDescs) -------------------------------------------
#define S(id, name, upd, intr, phys_, map) [id - SSB64_ST_SPECIALSTART] = { name, id, -1, upd, intr, phys_, map }
static const StateDef kKirbyStates[] = {
    S(KIRBY_THROWF, "ThrowF", throwf_update, NULL, lw_end_physics, throwf_map),
    S(KIRBY_THROWFFALL, "ThrowFFall", NULL, NULL, NULL, throwf_map),
    S(KIRBY_THROWFLANDING, "ThrowFLanding", ssb64_throw_update, NULL, throwf_landing_physics, throwf_landing_map),
    S(KIRBY_SPECIALHI, "SpecialHi", hi_update, NULL, hi_physics, hi_map),
    S(KIRBY_SPECIALHILANDING, "SpecialHiLanding", hi_landing_update, NULL, hi_landing_physics, ssb64s_map_fall_on_ground_break),
    S(KIRBY_SPECIALAIRHI, "SpecialAirHi", hi_update, NULL, hi_air_physics, hi_map),
    S(KIRBY_SPECIALAIRHIFALL, "SpecialAirHiFall", NULL, NULL, hi_fall_physics, hi_fall_map),
    S(KIRBY_SPECIALLWSTART, "SpecialLwStart", lw_start_update, NULL, NULL, lw_start_map),
    S(KIRBY_SPECIALLWUNK, "SpecialLwUnk", lw_unk_update, NULL, ssb64s_phys_ground_friction, lw_unk_map),
    S(KIRBY_SPECIALLWHOLD, "SpecialLwHold", lw_hold_update, NULL, lw_hold_physics, lw_hold_map),
    S(KIRBY_SPECIALLWEND, "SpecialLwEnd", ssb64s_anim_end_fall, NULL, lw_end_physics, lw_end_map),
    S(KIRBY_SPECIALAIRLWSTART, "SpecialAirLwStart", lw_air_start_update, NULL, NULL, lw_air_start_map),
    S(KIRBY_SPECIALAIRLWHOLD, "SpecialAirLwHold", lw_air_hold_update, NULL, NULL, lw_air_hold_map),
    S(KIRBY_SPECIALAIRLWLANDING, "SpecialAirLwLanding", lw_hold_update, NULL, lw_hold_physics, lw_hold_map),
    S(KIRBY_SPECIALAIRLWFALL, "SpecialAirLwFall", lw_air_fall_update, NULL, NULL, lw_air_hold_map),
    S(KIRBY_SPECIALAIRLWEND, "SpecialAirLwEnd", ssb64s_anim_end_fall, NULL, lw_end_physics, lw_end_map),
    S(KIRBY_NSTART, "SpecialNStart", n_start_update, NULL, ssb64s_phys_ground_friction, n_start_map),
    S(KIRBY_NLOOP, "SpecialNLoop", n_loop_update, n_loop_interrupt, ssb64s_phys_ground_friction, n_loop_map),
    S(KIRBY_NEND, "SpecialNEnd", n_end_update, NULL, ssb64s_phys_ground_friction, n_end_map),
    S(KIRBY_NCATCH, "SpecialNCatch", n_catch_update, NULL, ssb64s_phys_ground_friction, n_catch_map),
    S(KIRBY_NEAT, "SpecialNEat", n_eat_update, NULL, ssb64s_phys_ground_friction, n_eat_map),
    S(KIRBY_NTHROW, "SpecialNThrow", n_throw_update, NULL, ssb64s_phys_ground_transn, n_throw_map),
    S(KIRBY_NWAIT, "SpecialNWait", NULL, n_wait_interrupt, ssb64s_phys_ground_friction, n_wait_map),
    S(KIRBY_NTURN, "SpecialNTurn", n_turn_update, NULL, ssb64s_phys_ground_friction, n_turn_map),
    S(KIRBY_NCOPY, "SpecialNCopy", n_copy_update, NULL, ssb64s_phys_ground_friction, n_copy_map),
    S(KIRBY_NSTART + KIRBY_AIRN, "SpecialAirNStart", n_start_update, NULL, ssb64s_phys_air_friction, n_air_start_map),
    S(KIRBY_NLOOP + KIRBY_AIRN, "SpecialAirNLoop", n_loop_update, n_loop_interrupt, ssb64s_phys_air_friction, n_air_loop_map),
    S(KIRBY_NEND + KIRBY_AIRN, "SpecialAirNEnd", n_air_end_update, NULL, ssb64s_phys_air_friction, n_air_end_map),
    S(KIRBY_NCATCH + KIRBY_AIRN, "SpecialAirNCatch", n_catch_update, NULL, ssb64s_phys_air_friction, n_air_catch_map),
    S(KIRBY_NEAT + KIRBY_AIRN, "SpecialAirNEat", n_eat_update, NULL, ssb64s_phys_air_friction, n_air_eat_map),
    S(KIRBY_NTHROW + KIRBY_AIRN, "SpecialAirNThrow", n_air_throw_update, NULL, n_throw_physics, n_air_throw_map),
    S(KIRBY_NWAIT + KIRBY_AIRN, "SpecialAirNWait", NULL, n_air_wait_interrupt, n_air_wait_physics, n_air_wait_map),
    S(KIRBY_NTURN + KIRBY_AIRN, "SpecialAirNTurn", n_air_turn_update, NULL, n_air_wait_physics, n_air_turn_map),
    S(KIRBY_NCOPY + KIRBY_AIRN, "SpecialAirNCopy", n_air_copy_update, NULL, ssb64s_phys_air_friction, n_air_copy_map),
    S(KIRBY_COPYMARIO, "CopyMarioSpecialN", simple_update, NULL, ssb64s_phys_ground_friction, simple_map),
    S(KIRBY_COPYMARIO_AIR, "CopyMarioSpecialAirN", simple_update, NULL, simple_air_drift_physics, simple_map),
    S(KIRBY_COPYLUIGI, "CopyLuigiSpecialN", simple_update, NULL, ssb64s_phys_ground_friction, simple_map),
    S(KIRBY_COPYLUIGI_AIR, "CopyLuigiSpecialAirN", simple_update, NULL, simple_air_drift_physics, simple_map),
    S(KIRBY_COPYFOX, "CopyFoxSpecialN", fox_update, fox_interrupt, ssb64s_phys_ground_friction, fox_map),
    S(KIRBY_COPYFOX_AIR, "CopyFoxSpecialAirN", fox_update, fox_interrupt, simple_air_drift_physics, fox_map),
    S(KIRBY_COPYPIKACHU, "CopyPikachuSpecialN", simple_update, NULL, ssb64s_phys_ground_friction, simple_map),
    S(KIRBY_COPYPIKACHU_AIR, "CopyPikachuSpecialAirN", simple_update, NULL, simple_air_friction_physics, simple_map),
    S(KIRBY_COPYNESS, "CopyNessSpecialN", simple_update, NULL, ssb64s_phys_ground_friction, simple_map),
    S(KIRBY_COPYNESS_AIR, "CopyNessSpecialAirN", simple_update, NULL, simple_air_friction_physics, simple_map),
    S(KIRBY_COPYPURIN, "CopyPurinSpecialN", punch_ground_update, NULL, purin_ground_physics, purin_map),
    S(KIRBY_COPYPURIN_AIR, "CopyPurinSpecialAirN", punch_air_update, NULL, purin_air_physics, purin_map),
    S(KIRBY_COPYCAPTAIN, "CopyCaptainSpecialN", punch_ground_update, NULL, purin_ground_physics, captain_map),
    S(KIRBY_COPYCAPTAIN_AIR, "CopyCaptainSpecialAirN", punch_air_update, NULL, captain_air_physics, captain_map),
    S(KIRBY_COPYYOSHI, "CopyYoshiSpecialN", yoshi_update, NULL, ssb64s_phys_ground_friction, yoshi_map),
    S(KIRBY_COPYYOSHI_CATCH, "CopyYoshiSpecialNCatch", yoshi_catch_update, NULL, ssb64s_phys_ground_friction, yoshi_catch_map),
    S(KIRBY_COPYYOSHI_RELEASE, "CopyYoshiSpecialNRelease", yoshi_release_update, NULL, ssb64s_phys_ground_friction, yoshi_release_map),
    S(KIRBY_COPYYOSHI_AIR, "CopyYoshiSpecialAirN", yoshi_update, NULL, ssb64s_phys_air_friction, yoshi_map),
    S(KIRBY_COPYYOSHI_AIRCATCH, "CopyYoshiSpecialAirNCatch", yoshi_catch_update, NULL, ssb64s_phys_air_friction, yoshi_catch_map),
    S(KIRBY_COPYYOSHI_AIRRELEASE, "CopyYoshiSpecialAirNRelease", yoshi_release_update, NULL, ssb64s_phys_air_friction, yoshi_release_map),
};

const StateDef *ssb64_kirby_state(s32 status)
{
    if (status >= KIRBY_COPYSAMUS_START && status <= KIRBY_COPYSAMUS_AIREND) return ssb64_kirby_copysamus_state(status);
    if (status >= KIRBY_COPYDONKEY_START && status <= KIRBY_COPYDONKEY_AIRFULL) return ssb64_kirby_copydonkey_state(status);
    if (status >= KIRBY_COPYLINK && status <= KIRBY_COPYLINK_AIREMPTY) return ssb64_kirby_copylink_state(status);
    s32 k = status - SSB64_ST_SPECIALSTART;
    if (k < 0 || k >= SM_ARRAY_COUNT(kKirbyStates) || !kKirbyStates[k].name) return NULL;
    return &kKirbyStates[k];
}

// ref: dFTKirbySpecialNStatusList / dFTKirbySpecialAirNStatusList (indexed by the ability): Kirby's special N
static bool copy_special(World *w, Entity *e, bool air, bool enter)
{
    s32 id = PVK(e)->copy_id;
    switch (id) {
    case 8: if (enter) n_start_set(w, e, air); return true;   // none copied: the inhale
    case 0: case 4: if (enter) simple_set(w, e, simple_of(id == 0 ? KIRBY_COPYMARIO : KIRBY_COPYLUIGI), air); return true;
    case 9: if (enter) simple_set(w, e, simple_of(KIRBY_COPYPIKACHU), air); return true;
    case 11: if (enter) simple_set(w, e, simple_of(KIRBY_COPYNESS), air); return true;
    case 1: if (enter) fox_set(w, e, air); return true;
    case 10: if (enter) purin_set(w, e, air); return true;
    case 7: if (enter) captain_set(w, e, air); return true;
    case 6: if (enter) yoshi_set(w, e, air); return true;
    case 2: if (enter) ssb64_kirby_copydonkey_set(w, e, air); return true;
    case 3: if (enter) ssb64_kirby_copysamus_set(w, e, air); return true;
    case 5: if (enter) ssb64_kirby_copylink_set(w, e, air); return true;
    default: return false;   // (the abilities not built yet)
    }
}

// The common special gates' per-fighter entries (ref: dFTCommonSpecial*StatusList[nFTKindKirby]).
bool ssb64_kirby_special(World *w, Entity *e, s32 which, bool enter)
{
    switch (which) {
    case SSB64_SPECIAL_N:
    case SSB64_SPECIAL_AIR_N:
        return copy_special(w, e, which == SSB64_SPECIAL_AIR_N, enter);
    case SSB64_SPECIAL_HI: if (enter) hi_set(w, e); return true;
    case SSB64_SPECIAL_AIR_HI: if (enter) hi_air_set(w, e); return true;
    case SSB64_SPECIAL_LW: if (enter) lw_set(w, e); return true;
    case SSB64_SPECIAL_AIR_LW: if (enter) lw_air_set(w, e); return true;
    default: return false;
    }
}
