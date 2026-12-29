// ssb64_attack.c — SSB64's ground attacks (jabs, tilts, smashes, dash attack, taunt), their
// gates, and grabs: Catch, CatchPull, CatchWait, ThrowF/B on the grabber's side, CapturePulled,
// CaptureWait and the thrown statuses on the victim's. Each follows the decomp's status of the
// same name (`// ref:`). Items (the item-throw branches of these gates) belong to the items aspect.
#include <string.h>

#include "sm_param.h"
#include "ssb64_effect.h"
#include "ssb64_env.h"
#include "ssb64_item.h"
#include "ssb64_math.h"
#include "ssb64_sound.h"
#include "ssb64_states.h"

#define ATTACK1_FOLLOWUP_FRAMES_DEFAULT 24.0F
#define ATTACKS3_STICK_RANGE_MIN 20
#define ATTACKS4_STICK_RANGE_MIN 56
#define ATTACKS4_BUFFER_TICS_MAX 3
#define ATTACKHI3_STICK_RANGE_MIN 20
#define ATTACKLW3_STICK_RANGE_MIN (-20)
#define ATTACKHI4_STICK_RANGE_MIN 53
#define ATTACKHI4_BUFFER_TICS_MAX 4
#define ATTACKLW4_STICK_RANGE_MIN (-53)
#define ATTACKLW4_BUFFER_TICS_MAX 4
#define CATCH_THROW_WAIT 60
#define CATCH_THROW_STICK_RANGE_MIN 20

enum { KIND_MARIO = 0, KIND_FOX = 1, KIND_DONKEY = 2, KIND_LUIGI = 4, KIND_LINK = 5, KIND_YOSHI = 6, KIND_CAPTAIN = 7,
       KIND_KIRBY = 8, KIND_PIKACHU = 9, KIND_NESS = 11 };
// Motion attack ids set by the jab statuses' proc_status (ref: nFTMotionAttackID*)
enum { ATTACKID_ATTACK11 = 1, ATTACKID_ATTACKLW3 = 8 };

static s32 fkind(const World *w, const Entity *e) { return ssb64_char(w, e)->base.kind; }

// Whether the character has an animation for a status's motion (ref: motion_desc[..].anim_file_id).
static bool has_motion_anim(const World *w, const Entity *e, s32 status)
{
    const SSB64Char *c = ssb64_char(w, e);
    s32 m = (status < SM_ARRAY_COUNT(kSSB64StatusMotion)) ? kSSB64StatusMotion[status] : -1;
    return m >= 0 && m < c->nmotions && c->motions[m].anim_file != 0;
}

// --- jabs (ref: ftcommonattack1.c) ---------------------------------------------------------------
static bool attack13_kind(s32 k) { return k == KIND_MARIO || k == KIND_LUIGI || k == KIND_CAPTAIN || k == KIND_LINK || k == KIND_NESS; }

static void attack11_set(World *w, Entity *e)
{
    if (ssb64_item_get_check(w, e)) return;   // ref: ftCommonGetCheckInterruptCommon
    SSB64Ext *x = ssb64_ext(e);
    x->proc_status = 1;   // ftCommonAttack11ProcStatus: a new move instance even from Attack11
    ssb64_set_status(w, e, SSB64_ST_ATTACK11, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    S64_FLAG(e, 1) = 0;
    S64_VARS(e, SSB64Attack1Vars)->is_goto_followup = 0;
    S64_VARS(e, SSB64Attack1Vars)->interrupt_catch_timer = 0;
    x->attack1_input_count = 0;
    x->attack1_status_id = e->sm.id;
    x->is_goto_attack100 = 0;
    x->attack1_followup_frames = FTAttributes_attack1_followup_frames(ssb64_attr(w, e));
}

static void attack12_set(World *w, Entity *e)
{
    if (ssb64_item_get_check(w, e)) return;
    SSB64Ext *x = ssb64_ext(e);
    ssb64_set_status(w, e, SSB64_ST_ATTACK12, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    S64_FLAG(e, 1) = 0;
    S64_VARS(e, SSB64Attack1Vars)->is_goto_followup = 0;
    x->attack1_status_id = e->sm.id;
    if (attack13_kind(fkind(w, e))) x->attack1_followup_frames = ATTACK1_FOLLOWUP_FRAMES_DEFAULT;
}

// ref: ftCommonAttack13SetStatus. Luigi uses Mario's status id (the game's table does); Captain Falcon, Link and Ness have
// their own, but each is their first special status (nFT*StatusAttack13 = nFTCommonStatusSpecialStart), 220 like Mario's.
static void attack13_set(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    if (!attack13_kind(fkind(w, e))) return;
    if (ssb64_item_get_check(w, e)) return;
    ssb64_set_status(w, e, SSB64_ST_MARIO_ATTACK13, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    S64_FLAG(e, 1) = 0;
    S64_VARS(e, SSB64Attack1Vars)->is_goto_followup = 0;
    x->attack1_status_id = e->sm.id;
}

// ref: ftCommonAttack1CheckInterruptCommon
bool ssb64_gate_attack1(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    DataPtr a = ssb64_attr(w, e);
    if (e->input.tap & SM_BTN_A) {
        Entity *it = ssb64_held_item(w, e);
        if (it) {
            s32 type = ssb64_item_type(it);
            if (type == SSB64_ITTYPE_THROW) { ssb64_item_throw_set(w, e, 106); return true; }   // nFTCommonStatusLightThrowF
            if (e->input.hold & SM_BTN_Z) { ssb64_item_throw_set(w, e, 104); return true; }   // LightThrowDrop
            if (type == SSB64_ITTYPE_SWING) { ssb64_item_swing_set(w, e, SSB64_SWING_ATTACK1); return true; }
            if (type == SSB64_ITTYPE_SHOOT && ssb64_item_shoot_set(w, e)) return true;
        }
        if (x->attack1_followup_frames != 0.0F) {
            if (x->attack1_status_id == SSB64_ST_ATTACK11) {
                if (fkind(w, e) == KIND_PIKACHU) {
                    if (FTAttributes_is_have_attack11(a)) { attack11_set(w, e); x->attack1_input_count++; return true; }
                } else if (FTAttributes_is_have_attack12(a)) {
                    attack12_set(w, e);
                    x->attack1_input_count++;
                    return true;
                }
            } else if (x->attack1_status_id == SSB64_ST_ATTACK12) {
                if (attack13_kind(fkind(w, e))) { attack13_set(w, e); return true; }
            }
        } else if (FTAttributes_is_have_attack11(a)) {
            attack11_set(w, e);
            return true;
        }
    }
    if (x->attack1_followup_frames != 0.0F) x->attack1_followup_frames -= S64_ANIM_SPEED(e);
    return false;
}

// ref: ftCommonAttack11CheckGoto / 12 / 13 (the next jab, buffered until the script allows it)
static bool attack1x_check_goto(World *w, Entity *e, s32 which)
{
    SSB64Ext *x = ssb64_ext(e);
    DataPtr a = ssb64_attr(w, e);
    if (which == 13 && !attack13_kind(fkind(w, e))) return false;
    if (x->attack1_followup_frames == 0.0F) return false;
    x->attack1_followup_frames -= S64_ANIM_SPEED(e);
    bool have = (which == 11) ? FTAttributes_is_have_attack11(a) : (which == 12) ? FTAttributes_is_have_attack12(a) : true;
    if ((e->input.tap & SM_BTN_A) && have) {
        if (S64_FLAG(e, 1) != 0) {
            if (which == 11) attack11_set(w, e);
            else if (which == 12) attack12_set(w, e);
            else attack13_set(w, e);
            return true;
        }
        S64_VARS(e, SSB64Attack1Vars)->is_goto_followup = 1;
    }
    return false;
}

// ref: ftCommonCatchCheckInterruptAttack11: a grab (Z) in a jab's first two interrupt frames
static bool catch_check_attack11(World *w, Entity *e)
{
    if ((e->input.tap & SM_BTN_Z) && FTAttributes_is_have_catch(ssb64_attr(w, e))) {
        ssb64_catch_set(w, e);
        return true;
    }
    return false;
}

// --- the rapid jab (ref: ftcommonattack100.c): Fox, Kirby, Jigglypuff, Link and Captain Falcon. The statuses are the
// fighter's first three special ones (Attack100Start, Loop, End: 220..222), one up for Link and Captain Falcon, whose
// first special status is Attack13.
typedef struct Attack100Vars { s32 is_anim_end, is_goto_loop; } Attack100Vars;
#define A100(e) S64_VARS(e, Attack100Vars)
// Link's and Captain Falcon's first special status is Attack13, so their rapid jab is one id up (ref: ftlink.h
// ftLinkStatus, ftcaptain.h ftCaptainStatus)
static s32 a100_base(s32 k) { return (k == KIND_LINK || k == KIND_CAPTAIN) ? 221 : 220; }
#define ATTACK100_START(w, e) a100_base(fkind(w, e))
#define ATTACK100_LOOP(w, e) (a100_base(fkind(w, e)) + 1)
#define ATTACK100_END(w, e) (a100_base(fkind(w, e)) + 2)
#define ATTACK_ID_ATTACK100 4   // nFTMotionAttackIDAttack100
// ref: ftCommonAttack100CheckFighterKind: nFTKindFox, Link, Kirby, Purin, Captain
static bool attack100_kind(s32 k) { return k == 1 || k == KIND_LINK || k == 8 || k == 10 || k == KIND_CAPTAIN; }

static void attack100_end_set(World *w, Entity *e) { ssb64_set_status(w, e, ATTACK100_END(w, e), 0.0F, 1.0F, SSB64_PRESERVE_NONE); }
static void attack100_loop_set(World *w, Entity *e) { ssb64_set_status(w, e, ATTACK100_LOOP(w, e), 0.0F, 1.0F, SSB64_PRESERVE_NONE); }

// ref: ftCommonAttack100StartSetStatus
static void attack100_start_set(World *w, Entity *e)
{
    if (ssb64_item_get_check(w, e)) return;   // ref: ftCommonGetCheckInterruptCommon
    ssb64_set_status(w, e, ATTACK100_START(w, e), 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    A100(e)->is_anim_end = 0;
    A100(e)->is_goto_loop = 0;
    S64_FLAG(e, 1) = 0;
    S64_FLAG(e, 2) = 0;
}

static void attack100_start_update(World *w, Entity *e) { if (S64_ANIM_FRAME(e) <= 0.0F) attack100_loop_set(w, e); }

// ref: ftCommonAttack100LoopProcUpdate: each time the loop's motion comes round it is a new move instance; at the script's
// flag 1 the loop ends unless the button went on being pressed
static void attack100_loop_update(World *w, Entity *e)
{
    f32 f = S64_ANIM_FRAME(e);
    if ((f >= 0.0F) && (f < S64_ANIM_SPEED(e))) {
        A100(e)->is_anim_end = 1;
        ssb64_set_motion_id(w, e, ATTACK_ID_ATTACK100);
    }
    if (S64_FLAG(e, 1) != 0) {
        S64_FLAG(e, 1) = 0;
        if (A100(e)->is_anim_end && !A100(e)->is_goto_loop) {
            attack100_end_set(w, e);
            return;
        }
        if (ssb64_item_get_check(w, e)) return;   // ref: ftCommonGetCheckInterruptCommon
        A100(e)->is_goto_loop = 0;
    }
}

// ref: ftCommonAttack100LoopProcInterrupt: A pressed or let go keeps the loop going
static void attack100_loop_interrupt(World *w, Entity *e)
{
    (void)w;
    if ((e->input.tap & SM_BTN_A) || (e->input.release & SM_BTN_A)) A100(e)->is_goto_loop = 1;
}

static void attack100_end_update(World *w, Entity *e) { ssb64s_anim_end_wait(w, e); }

static bool attack100_check(World *w, Entity *e);

// ref: ftCommonAttack13ProcUpdate: Captain Falcon's third jab goes on into the rapid jab once it is set up, every other
// third jab waits its motion out
static void attack13_update(World *w, Entity *e)
{
    if ((fkind(w, e) == KIND_CAPTAIN) && (S64_FLAG(e, 1) != 0) && ssb64_ext(e)->is_goto_attack100) attack100_start_set(w, e);
    else ssb64s_anim_end_wait(w, e);
}

// ref: ftCommonAttack13ProcInterrupt
static void attack13_interrupt(World *w, Entity *e) { attack100_check(w, e); }

// Attack13 (status 220) of Mario, Luigi, Captain Falcon, Link and Ness (ref: dFTMarioSpecialStatusDescs and the others' first
// entries: ftCommonAttack13ProcUpdate, ProcInterrupt, ftPhysicsApplyGroundVelFriction, mpCommonSetFighterFallOnEdgeBreak)
static const StateDef kAttack13 = { "Attack13", SSB64_ST_MARIO_ATTACK13, -1, attack13_update, attack13_interrupt,
                                    ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break };
// Captain Falcon's moves him by the motion's TransN (ref: dFTCaptainSpecialStatusDescs[0]: ftPhysicsApplyGroundVelTransN)
static const StateDef kAttack13Captain = { "Attack13", SSB64_ST_MARIO_ATTACK13, -1, attack13_update, attack13_interrupt,
                                           ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break };

const StateDef *ssb64_attack100_state(s32 fkind, s32 status)
{
    if ((status == SSB64_ST_MARIO_ATTACK13) && attack13_kind(fkind)) return (fkind == KIND_CAPTAIN) ? &kAttack13Captain : &kAttack13;
    // rows: base 220 (Fox, Kirby, Jigglypuff), base 221 (Link), Captain Falcon's (base 221, his rapid jab moves him by the
    // motion's TransN: ref dFTCaptainSpecialStatusDescs[1..3], ftPhysicsApplyGroundVelTransN)
    static const StateDef defs[3][3] = {
        { { "Attack100Start", 220, -1, attack100_start_update, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break },
          { "Attack100Loop", 221, -1, attack100_loop_update, attack100_loop_interrupt, ssb64s_phys_ground_friction,
            ssb64s_map_fall_on_edge_break },
          { "Attack100End", 222, -1, attack100_end_update, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break } },
        { { "Attack100Start", 221, -1, attack100_start_update, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break },
          { "Attack100Loop", 222, -1, attack100_loop_update, attack100_loop_interrupt, ssb64s_phys_ground_friction,
            ssb64s_map_fall_on_edge_break },
          { "Attack100End", 223, -1, attack100_end_update, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break } },
        { { "Attack100Start", 221, -1, attack100_start_update, NULL, ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break },
          { "Attack100Loop", 222, -1, attack100_loop_update, attack100_loop_interrupt, ssb64s_phys_ground_transn,
            ssb64s_map_fall_on_edge_break },
          { "Attack100End", 223, -1, attack100_end_update, NULL, ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break } },
    };
    if (!attack100_kind(fkind)) return NULL;
    s32 base = a100_base(fkind);
    if (status < base || status > base + 2) return NULL;
    return &defs[(fkind == KIND_CAPTAIN) ? 2 : (base - 220)][status - base];
}

// ref: ftCommonAttack100StartCheckInterruptCommon: A pressed (or let go) four times through the jab sets the rapid jab up for
// when the script allows it
static bool attack100_check(World *w, Entity *e)
{
    if (!attack100_kind(fkind(w, e))) return false;
    SSB64Ext *x = ssb64_ext(e);
    if ((e->input.tap & SM_BTN_A) || (e->input.release & SM_BTN_A)) {
        x->attack1_input_count++;
        s32 k = fkind(w, e);
        s32 inputs_min = (k == KIND_LINK) ? 5 : (k == KIND_CAPTAIN) ? 6 : 4;   // ref: inputs_min per kind
        s32 from = (k == KIND_CAPTAIN) ? SSB64_ST_MARIO_ATTACK13 : SSB64_ST_ATTACK12;   // nFTCaptainStatusAttack13, else Attack12
        if (x->attack1_input_count >= inputs_min) {
            if ((from == e->sm.id) && (S64_FLAG(e, 1) != 0)) {
                attack100_start_set(w, e);
                return true;
            }
            x->is_goto_attack100 = 1;
        }
    }
    return false;
}

static bool x_goto100(Entity *e) { return ssb64_ext(e)->is_goto_attack100 != 0; }

static void attack11_update(World *w, Entity *e)
{
    if (S64_FLAG(e, 1) != 0 && S64_VARS(e, SSB64Attack1Vars)->is_goto_followup) {
        if (fkind(w, e) == KIND_PIKACHU) attack11_set(w, e);
        else attack12_set(w, e);
    } else {
        ssb64s_anim_end_wait(w, e);
    }
}

static void attack12_update(World *w, Entity *e)
{
    // ref: ftCommonAttack12ProcUpdate: Captain Falcon goes into the rapid jab from his third jab only (attack13_update)
    if (fkind(w, e) != KIND_CAPTAIN && S64_FLAG(e, 1) != 0 && x_goto100(e)) attack100_start_set(w, e);
    else if (S64_FLAG(e, 1) != 0 && S64_VARS(e, SSB64Attack1Vars)->is_goto_followup) attack13_set(w, e);
    else ssb64s_anim_end_wait(w, e);
}

static void attack11_interrupt(World *w, Entity *e)
{
    SSB64Attack1Vars *v = S64_VARS(e, SSB64Attack1Vars);
    if (v->interrupt_catch_timer < 2) {
        v->interrupt_catch_timer++;
        if (catch_check_attack11(w, e)) return;
    }
    if (!attack100_check(w, e)) {
        if (fkind(w, e) == KIND_PIKACHU) attack1x_check_goto(w, e, 11);
        else attack1x_check_goto(w, e, 12);
    }
}

static void attack12_interrupt(World *w, Entity *e)
{
    if (!attack1x_check_goto(w, e, 13)) attack100_check(w, e);
}

// --- tilts and smashes (ref: ftcommonattacks3.c, attackhi3.c, attacklw3.c, attacks4.c, attackhi4.c,
// attacklw4.c, attackdash.c) ------------------------------------------------------------------------

static void attack_set(World *w, Entity *e, s32 st)
{
    ssb64_set_status(w, e, st, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
}

// ref: ftCommonAttackS3SetStatus: five angled variants when the character has them, else three
static void attacks3_set(World *w, Entity *e)
{
    if (ssb64_item_get_check(w, e)) return;   // ref: ftCommonGetCheckInterruptCommon
    s32 st = SSB64_ST_ATTACKS3;
    f32 a = ssb64s_stick_angle(e);
    if (has_motion_anim(w, e, SSB64_ST_ATTACKS3HIS)) {
        st = (a > F_CLC_DTOR32(30.0F)) ? SSB64_ST_ATTACKS3HI : (a > F_CLC_DTOR32(10.0F)) ? SSB64_ST_ATTACKS3HIS
             : (a < F_CLC_DTOR32(-30.0F)) ? SSB64_ST_ATTACKS3LW : (a < F_CLC_DTOR32(-10.0F)) ? SSB64_ST_ATTACKS3LWS
                                                                                            : SSB64_ST_ATTACKS3;
    } else if (has_motion_anim(w, e, SSB64_ST_ATTACKS3HI)) {
        st = (a > F_CLC_DTOR32(17.0F)) ? SSB64_ST_ATTACKS3HI : (a < F_CLC_DTOR32(-17.0F)) ? SSB64_ST_ATTACKS3LW : SSB64_ST_ATTACKS3;
    }
    attack_set(w, e, st);
}

bool ssb64_gate_attack_s3(World *w, Entity *e)
{
    if ((e->input.tap & SM_BTN_A) && ((S64_STICK_X(e) * S64_LR(e)) >= ATTACKS3_STICK_RANGE_MIN)) {
        f32 a = ssb64s_stick_angle(e);
        if (((a < 0.0F) ? -a : a) <= F_CST_DTOR32(50.0F)) {
            Entity *it = ssb64_held_item(w, e);
            if (it) {
                s32 type = ssb64_item_type(it);
                if ((e->input.hold & SM_BTN_Z) || type == SSB64_ITTYPE_THROW) { ssb64_item_throw_set(w, e, 106); return true; }   // LightThrowF
                if (type == SSB64_ITTYPE_SWING) { ssb64_item_swing_set(w, e, SSB64_SWING_ATTACK3); return true; }
                if (type == SSB64_ITTYPE_SHOOT && ssb64_item_shoot_set(w, e)) return true;
            }
            if (FTAttributes_is_have_attacks3(ssb64_attr(w, e))) {
                attacks3_set(w, e);
                return true;
            }
        }
    }
    return false;
}

// ref: ftCommonAttackS4SetStatus
static void attacks4_set(World *w, Entity *e)
{
    s32 st = SSB64_ST_ATTACKS4;
    f32 a = ssb64s_stick_angle(e);
    if (has_motion_anim(w, e, SSB64_ST_ATTACKS4HIS)) {
        st = (a > F_CLC_DTOR32(21.0F)) ? SSB64_ST_ATTACKS4HI : (a > F_CLC_DTOR32(7.0F)) ? SSB64_ST_ATTACKS4HIS
             : (a < F_CLC_DTOR32(-21.0F)) ? SSB64_ST_ATTACKS4LW : (a < F_CLC_DTOR32(-7.0F)) ? SSB64_ST_ATTACKS4LWS
                                                                                           : SSB64_ST_ATTACKS4;
    } else if (has_motion_anim(w, e, SSB64_ST_ATTACKS4HI)) {
        st = (a > F_CLC_DTOR32(17.0F)) ? SSB64_ST_ATTACKS4HI : (a < F_CLC_DTOR32(-17.0F)) ? SSB64_ST_ATTACKS4LW : SSB64_ST_ATTACKS4;
    }
    // (Pikachu's and Ness's own set-up belongs with their characters)
    attack_set(w, e, st);
}

// The held item's branch of the forward smash gates (ref: ftCommonAttackS4CheckInterrupt*): Z, a Throw-type item or an empty
// shooter is thrown (`throw_status`, or the way the stick leans with -1), a swing item swung, a shooter fired; `stick_lr` turns
// the fighter to the stick first
static bool attack_s4_item(World *w, Entity *e, s32 throw_status, bool stick_lr)
{
    Entity *it = ssb64_held_item(w, e);
    if (!it) return false;
    s32 type = ssb64_item_type(it);
    if ((e->input.hold & SM_BTN_Z) || type == SSB64_ITTYPE_THROW || (type == SSB64_ITTYPE_SHOOT && ssb64_item_shoot_no_ammo(it))) {
        ssb64_item_throw_set(w, e, (throw_status >= 0) ? throw_status : ((S64_STICK_X(e) * S64_LR(e)) >= 0) ? 110 : 111);   // LightThrowF4 / B4
        return true;
    }
    if (type == SSB64_ITTYPE_SWING) {
        if (stick_lr) S64_LR(e) = (S64_STICK_X(e) >= 0) ? +1 : -1;   // ftParamSetStickLR
        ssb64_item_swing_set(w, e, SSB64_SWING_ATTACK4);
        return true;
    }
    if (type == SSB64_ITTYPE_SHOOT) {
        if (stick_lr) S64_LR(e) = (S64_STICK_X(e) >= 0) ? +1 : -1;
        return ssb64_item_shoot_set(w, e);
    }
    return false;
}

bool ssb64_gate_attack_s4(World *w, Entity *e)
{
    if ((s64_iabs(S64_STICK_X(e)) >= ATTACKS4_STICK_RANGE_MIN) && (ssb64_ext(e)->tap_stick_x < ATTACKS4_BUFFER_TICS_MAX) &&
        (e->input.tap & SM_BTN_A) && attack_s4_item(w, e, -1, true))
        return true;
    if ((s64_iabs(S64_STICK_X(e)) >= ATTACKS4_STICK_RANGE_MIN) && (ssb64_ext(e)->tap_stick_x < ATTACKS4_BUFFER_TICS_MAX) &&
        (e->input.tap & SM_BTN_A) && FTAttributes_is_have_attacks4(ssb64_attr(w, e))) {
        S64_LR(e) = (S64_STICK_X(e) >= 0) ? +1 : -1;   // ref: ftParamSetStickLR
        attacks4_set(w, e);
        return true;
    }
    return false;
}

bool ssb64_gate_attack_s4_dash(World *w, Entity *e)
{
    if (((S64_STICK_X(e) * S64_LR(e)) >= ATTACKS4_STICK_RANGE_MIN) && (e->input.tap & SM_BTN_A) && attack_s4_item(w, e, 110, false))
        return true;   // LightThrowF4
    if (((S64_STICK_X(e) * S64_LR(e)) >= ATTACKS4_STICK_RANGE_MIN) && (e->input.tap & SM_BTN_A) &&
        FTAttributes_is_have_attacks4(ssb64_attr(w, e))) {
        attacks4_set(w, e);
        return true;
    }
    return false;
}

bool ssb64_gate_attack_s4_turn(World *w, Entity *e, s32 lr)
{
    if (((S64_STICK_X(e) * lr) >= ATTACKS4_STICK_RANGE_MIN) && (e->input.tap & SM_BTN_A) && attack_s4_item(w, e, -1, true))
        return true;
    if (((S64_STICK_X(e) * lr) >= ATTACKS4_STICK_RANGE_MIN) && (e->input.tap & SM_BTN_A) &&
        FTAttributes_is_have_attacks4(ssb64_attr(w, e))) {
        S64_LR(e) = (S64_STICK_X(e) >= 0) ? +1 : -1;
        attacks4_set(w, e);
        return true;
    }
    return false;
}

// ref: ftCommonAttackHi3SetStatus / CheckInterruptCommon
bool ssb64_gate_attack_hi3(World *w, Entity *e)
{
    if (!(e->input.tap & SM_BTN_A) || S64_STICK_Y(e) < ATTACKHI3_STICK_RANGE_MIN) return false;
    if (ssb64s_stick_angle(e) <= F_CST_DTOR32(50.0F)) return false;
    if (ssb64_item_throw_a(w, e)) { ssb64_item_throw_set(w, e, 108); return true; }   // LightThrowHi
    if (!FTAttributes_is_have_attackhi3(ssb64_attr(w, e))) return false;
    s32 st = SSB64_ST_ATTACKHI3;
    if (has_motion_anim(w, e, SSB64_ST_ATTACKHI3F)) {
        f32 a = syUtilsArcTan2((f32)S64_STICK_Y(e), (f32)(S64_STICK_X(e) * S64_LR(e)));
        st = (a < F_CLC_DTOR32(77.0F)) ? SSB64_ST_ATTACKHI3F : (a > F_CLC_DTOR32(103.0F)) ? SSB64_ST_ATTACKHI3B : SSB64_ST_ATTACKHI3;
    }
    attack_set(w, e, st);
    return true;
}

// ref: ftCommonAttackLw3SetStatus (its proc_status: a new instance each repeat)
static void attacklw3_set(World *w, Entity *e)
{
    if (ssb64_item_get_check(w, e)) return;
    ssb64_ext(e)->proc_status = 2;
    ssb64_set_status(w, e, SSB64_ST_ATTACKLW3, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
}

bool ssb64_gate_attack_lw3(World *w, Entity *e)
{
    if (!(e->input.tap & SM_BTN_A) || S64_STICK_Y(e) > ATTACKLW3_STICK_RANGE_MIN) return false;
    if (ssb64s_stick_angle(e) >= F_CST_DTOR32(-50.0F)) return false;
    if (ssb64_item_throw_a(w, e)) { ssb64_item_throw_set(w, e, 109); return true; }   // LightThrowLw
    if (!FTAttributes_is_have_attacklw3(ssb64_attr(w, e))) return false;
    attacklw3_set(w, e);
    return true;
}

typedef struct AttackLw3Vars { s32 is_goto_attacklw3; } AttackLw3Vars;

static void attacklw3_update(World *w, Entity *e)
{
    if (S64_FLAG(e, 1) != 0 && S64_VARS(e, AttackLw3Vars)->is_goto_attacklw3) attacklw3_set(w, e);
    else if (S64_ANIM_FRAME(e) <= 0.0F) ssb64_set_status(w, e, SSB64_ST_SQUATWAIT, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
}

static void attacklw3_interrupt(World *w, Entity *e)
{
    if ((e->input.tap & SM_BTN_A) && FTAttributes_is_have_attacklw3(ssb64_attr(w, e))) {
        if (S64_FLAG(e, 1) != 0) attacklw3_set(w, e);
        else S64_VARS(e, AttackLw3Vars)->is_goto_attacklw3 = 1;
    }
}

bool ssb64_gate_attack_hi4(World *w, Entity *e)
{
    if (S64_STICK_Y(e) >= ATTACKHI4_STICK_RANGE_MIN && (e->input.tap & SM_BTN_A) &&
        ssb64_ext(e)->tap_stick_y < ATTACKHI4_BUFFER_TICS_MAX && ssb64_item_throw_a(w, e)) {
        ssb64_item_throw_set(w, e, 112);   // LightThrowHi4
        return true;
    }
    if (S64_STICK_Y(e) >= ATTACKHI4_STICK_RANGE_MIN && (e->input.tap & SM_BTN_A) &&
        ssb64_ext(e)->tap_stick_y < ATTACKHI4_BUFFER_TICS_MAX && FTAttributes_is_have_attackhi4(ssb64_attr(w, e))) {
        attack_set(w, e, SSB64_ST_ATTACKHI4);
        return true;
    }
    return false;
}

bool ssb64_gate_attack_lw4(World *w, Entity *e)
{
    if (S64_STICK_Y(e) <= ATTACKLW4_STICK_RANGE_MIN && (e->input.tap & SM_BTN_A) &&
        ssb64_ext(e)->tap_stick_y < ATTACKLW4_BUFFER_TICS_MAX && ssb64_item_throw_a(w, e)) {
        ssb64_item_throw_set(w, e, 113);   // LightThrowLw4
        return true;
    }
    if (S64_STICK_Y(e) <= ATTACKLW4_STICK_RANGE_MIN && (e->input.tap & SM_BTN_A) &&
        ssb64_ext(e)->tap_stick_y < ATTACKLW4_BUFFER_TICS_MAX && FTAttributes_is_have_attacklw4(ssb64_attr(w, e))) {
        attack_set(w, e, SSB64_ST_ATTACKLW4);
        return true;
    }
    return false;
}

bool ssb64_gate_attack_dash(World *w, Entity *e)
{
    if ((e->input.tap & SM_BTN_A) && ssb64_item_throw_a(w, e)) {
        ssb64_item_throw_set(w, e, 105);   // LightThrowDash
        return true;
    }
    if ((e->input.tap & SM_BTN_A) && ssb64_held_item(w, e) && ssb64_item_type(ssb64_held_item(w, e)) == SSB64_ITTYPE_SWING) {
        ssb64_item_swing_set(w, e, SSB64_SWING_ATTACKDASH);
        return true;
    }
    if ((e->input.tap & SM_BTN_A) && FTAttributes_is_have_attackdash(ssb64_attr(w, e))) {
        ssb64_set_status(w, e, SSB64_ST_ATTACKDASH, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
        return true;
    }
    return false;
}

// --- aerials (ref: ftcommonattackair.c, ftcommonlandingair.c) ------------------------------------

// ref: ftCommonAttackAirCheckInterruptCommon (the item branches belong to the items aspect)
bool ssb64_gate_attack_air(World *w, Entity *e)
{
    if (!(e->input.tap & SM_BTN_A) || ssb64_hammer_held(w, e)) return false;   // (nothing with the hammer)
    if (ssb64_item_throw_a(w, e)) {
        Entity *it = ssb64_held_item(w, e);
        if (s64_iabs(S64_STICK_X(e)) < 20 && s64_iabs(S64_STICK_Y(e)) < 20 && ssb64_item_type(it) != SSB64_ITTYPE_THROW) {
            ssb64_item_drop(w, e);   // ftSetupDropItem (Z with A and no direction: let go, and no aerial)
            return false;
        }
        return ssb64_item_throw_air(w, e);
    }
    DataPtr a = ssb64_attr(w, e);
    s32 st;
    u32 have;
    if (s64_iabs(S64_STICK_X(e)) < 20 && s64_iabs(S64_STICK_Y(e)) < 20) {
        st = SSB64_ST_ATTACKAIRN;
        have = FTAttributes_is_have_attackairn(a);
    } else {
        f32 angle = ssb64s_stick_angle(e);
        if (angle > F_CST_DTOR32(50.0F)) { st = SSB64_ST_ATTACKAIRHI; have = FTAttributes_is_have_attackairhi(a); }
        else if (angle < F_CST_DTOR32(-50.0F)) { st = SSB64_ST_ATTACKAIRLW; have = FTAttributes_is_have_attackairlw(a); }
        else if ((S64_STICK_X(e) * S64_LR(e)) >= 0) { st = SSB64_ST_ATTACKAIRF; have = FTAttributes_is_have_attackairf(a); }
        else { st = SSB64_ST_ATTACKAIRB; have = FTAttributes_is_have_attackairb(a); }
    }
    // is_goto_shoot (the neutral and forward aerials): a Shoot item fires instead
    if (st == SSB64_ST_ATTACKAIRN || st == SSB64_ST_ATTACKAIRF) {
        Entity *it = ssb64_held_item(w, e);
        if (it && ssb64_item_type(it) == SSB64_ITTYPE_SHOOT && ssb64_item_shoot_air_set(w, e)) return true;
    }
    if (!have) return false;
    S64_FLAG(e, 1) = 0;
    ssb64_set_status(w, e, st, 0.0F, 1.0F, SSB64_PRESERVE_FASTFALL);
    // (Link's down aerial rehit: his character)
    ssb64_play_anim_events(w, e);
    ssb64_ext(e)->tics_since_last_z = 65536;
    return true;
}

void ssb64s_landing_set(World *w, Entity *e);   // ssb64_states.c (ftCommonLandingSetStatus)

// ref: ftCommonAttackAirProcMap: a landing with the script's landing flag (flag1) and no Z press in
// the last 10 frames (a smooth landing) lags in LandingAir*, or LandingAirNull at the flag's rate
static void attackair_map(World *w, Entity *e)
{
    if (!(ssb64_env_air(w, e, 0) & SM_ENV_LANDED)) return;   // ref: mpCommonCheckFighterLanding
    SSB64Ext *x = ssb64_ext(e);
    // the mechanic rules (research/rules/knobs.md): rule.lcancel.window is the Z-cancel's (a press fewer than 11 frames before: the
    // 10 above; 0 no Z-cancel), rule.landing.lag_mul plays the landing that much slower; each sentinel keeps SSB64's own
    const s32 zwin = sm_rule_i(SM_P_RULE_LCANCEL_WINDOW, SM_PARAM_GAME_SSB64, (u32)w->tick, 11);
    if (S64_FLAG(e, 1) != 0 && !(x->tics_since_last_z < zwin)) {
        const SSB64Char *c = ssb64_char(w, e);
        s32 m = x->motion_id + 5;   // nFTCommonMotionLandingAirStart - nFTCommonMotionAttackAirStart
        const f32 lm = sm_rule_f(SM_P_RULE_LANDING_LAG_MUL, SM_PARAM_GAME_SSB64, (u32)w->tick);
        const f32 rk = lm != 1.0F && lm > 0.0F ? 1.0F / lm : 1.0F;
        ssb64s_set_ground(e);
        if (m >= 0 && m < c->nmotions && c->motions[m].anim_file != 0) {
            ssb64_set_status(w, e, e->sm.id + 5, 0.0F, rk, SSB64_PRESERVE_NONE);
        } else {
            ssb64_set_status(w, e, SSB64_ST_LANDINGAIRNULL, 0.0F, (f32)S64_FLAG(e, 1) * 0.01F * rk, SSB64_PRESERVE_NONE);
            *(s32 *)e->sm.vars = 0;   // is_allow_interrupt
        }
    } else if (S64_VEL_AIR(e).y > -20.0F) {
        ssb64s_wait_set(w, e);
    } else {
        ssb64s_landing_set(w, e);
    }
}

// ref: ftCommonAppealCheckInterruptCommon / ftCommonAppealProcInterrupt (L)
bool ssb64_gate_appeal(World *w, Entity *e)
{
    if (e->input.tap & SM_BTN_L) {
        if (ssb64_char(w, e)->base.kind == 8) ssb64_kirby_lose_copy_appeal(w, e);   // nFTKindKirby: a taunt loses the copy
        ssb64_set_status(w, e, SSB64_ST_APPEAL, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
        S64_FLAG(e, 1) = 0;
        return true;
    }
    return false;
}

static void appeal_interrupt(World *w, Entity *e)
{
    if (S64_FLAG(e, 1) != 0 && !ssb64_gate_catch(w, e)) ssb64_gate_guard_on(w, e);
}

// ref: ftCommonAttackS4ProcUpdate (Pikachu's and Ness's parts belong to them)
static void attacks4_update(World *w, Entity *e) { ssb64s_anim_end_wait(w, e); }

// --- grabs (ref: ftcommoncatch1.c, ftcommoncatch2.c) ----------------------------------------------

// ref: ftCommonCatchSetStatus
void ssb64_catch_set(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    ssb64_set_status(w, e, SSB64_ST_CATCH, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    S64_FLAG(e, 1) = 1;
    S64_FLAG(e, 2) = 0;
    SSB64CatchVars *v = S64_VARS(e, SSB64CatchVars);
    v->catch_pull_anim_frames = v->catch_pull_frame_begin = 0.0F;
    // ref: ftParamSetCatchParams (common grab: ftCommonCatchPullProcCatch, ftCommonCapturePulledProcCapture)
    ssb64_set_catch_params(e, SSB64_CATCH_MASK_COMMON, SSB64_PROC_CATCH, SSB64_PROC_CAPTURE);
    x->is_shield_catch = 0;
    for (int i = 0; i < SM_HITBOXES; i++) e->hit.hb[i].flags |= SM_HBF_GRAB;
    if (ssb64_char(w, e)->base.kind == 3)   // nFTKindSamus: efManagerSamusGrappleBeamGlowMakeEffect
        ssb64_fx_attach(w, e, SSB64_EFX_SAMUS_GRAPPLE_BEAM_GLOW, v3(0.0F, 0.0F, 0.0F), 0, 0.0F);
}

// ref: ftCommonCatchCheckInterruptCommon / DashRun (Z + A, or R)
bool ssb64_gate_catch(World *w, Entity *e)
{
    if (ssb64_item_throw_decide(w, e)) return true;   // ref: ftCommonLightThrowCheckItemTypeThrow
    if ((e->input.hold & SM_BTN_Z) && (e->input.tap & SM_BTN_A) && FTAttributes_is_have_catch(ssb64_attr(w, e))) {
        ssb64_catch_set(w, e);
        return true;
    }
    return false;
}
bool ssb64_gate_catch_dashrun(World *w, Entity *e)
{
    if (ssb64_item_throw_dash(w, e)) return true;   // ref: ftCommonCatchCheckInterruptDashRun
    return ssb64_gate_catch(w, e);
}

// ref: ftCommonCatchProcUpdate
static void catch_update(World *w, Entity *e)
{
    SSB64CatchVars *v = S64_VARS(e, SSB64CatchVars);
    if (v->catch_pull_frame_begin > 0.0F) {
        v->catch_pull_frame_begin -= v->catch_pull_anim_frames;
        if (v->catch_pull_frame_begin <= 0.0F) v->catch_pull_frame_begin = 0.0F;
    }
    if (S64_FLAG(e, 2) != 0) {
        v->catch_pull_frame_begin = (f32)S64_FLAG(e, 2);
        v->catch_pull_anim_frames = v->catch_pull_frame_begin / (f32)S64_FLAG(e, 1);
        S64_FLAG(e, 2) = 0;
    }
    ssb64s_anim_end_wait(w, e);
}

// ref: ftCommonCatchCaptureSetStatusRelease
void ssb64_catch_release(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    ssb64s_fall_set(w, e);
    Entity *xv = ssb64_xg_held(w, e, x->catch_partner);
    if (xv) {   // held across games (sm_xhit.h): its own game lets it go
        x->catch_partner = -1;
        xg_let_go(w, e, xv, XREL_DROP);
    }
    Entity *v = ssb64_partner(w, x->catch_partner);
    if (v) {
        ssb64_thrown_lose_grip(w, v);
        ssb64s_wait_or_fall(w, v);
        ssb64_ext(v)->capture_partner = -1;
        x->catch_partner = -1;
    }
}

// ref: ftCommonCatchProcMap
static void catch_map(World *w, Entity *e)
{
    if (!ssb64s_map_on_edge(w, e)) ssb64_catch_release(w, e);
}

// ref: ftCommonCatchPullProcCatch (the grabber's proc_catch)
void ssb64_catchpull_proc_catch(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    f32 begin = S64_VARS(e, SSB64CatchVars)->catch_pull_frame_begin;
    ssb64_set_status(w, e, SSB64_ST_CATCHPULL, begin, 1.0F, SSB64_PRESERVE_EFFECT);
    x->catch_partner = x->search;
    x->is_catch_or_capture = 0;
    x->capture_immune_mask = SSB64_CATCH_MASK_ALL;
    // the swirl at the holding hand (dFTCommonCatchPullEffectOffset is zero)
    if (ssb64_fx_live(w))
        ssb64_fx_at(w, e, SSB64_EFX_CATCH_SWIRL, ssb64_fx_joint(e, FTAttributes_joint_itemheavy_id(ssb64_attr(w, e)), v3(0.0F, 0.0F, 0.0F)),
                    0, 0.0F, 0);
}

// ref: ftCommonCatchPullProcUpdate
static void catchwait_set(World *w, Entity *e)
{
    ssb64s_set(w, e, SSB64_ST_CATCHWAIT);
    S64_VARS(e, SSB64CatchVars)->throw_wait = CATCH_THROW_WAIT;
    ssb64_ext(e)->capture_immune_mask = SSB64_CATCH_MASK_ALL;
}

static void catchpull_update(World *w, Entity *e)
{
    if (S64_ANIM_FRAME(e) > 0.0F) return;
    catchwait_set(w, e);
    Entity *v = ssb64_partner(w, ssb64_ext(e)->catch_partner);
    if (v) S64_VARS(v, SSB64CaptureVars)->is_goto_pulled_wait = 1;
}

// --- throws (ref: ftcommonthrow.c) ---------------------------------------------------------------

static void thrown_set_status(World *w, Entity *e, s32 st, s32 queue);

// ref: ftCommonThrowSetStatus
static void throw_set(World *w, Entity *e, bool forward)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *v = ssb64_partner(w, x->catch_partner);
    Entity *xv = ssb64_xg_held(w, e, x->catch_partner);
    if (!v && !xv) return;
    s32 st;
    s32 which;
    if (forward || (S64_STICK_X(e) * S64_LR(e)) >= 0) {
        st = SSB64_ST_THROWF;
        which = 0;
        if (ssb64_char(w, e)->base.kind == KIND_KIRBY) {   // Kirby's forward throw is his own status, a jump (ssb64_ft_kirby.c)
            st = SSB64_ST_KIRBY_THROWF;
            ssb64s_set_air(e);
        }
    } else { st = SSB64_ST_THROWB; which = 1; }
    ssb64_set_status(w, e, st, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    x->capture_immune_mask = SSB64_CATCH_MASK_ALL;
    S64_FLAG(e, 2) = 0;
    S64_FLAG(e, 1) = 0;
    if (ssb64_char(w, e)->base.kind == 3)   // nFTKindSamus (ref: ftCommonThrowSetStatus)
        ssb64_fx_attach(w, e, SSB64_EFX_SAMUS_GRAPPLE_BEAM_GLOW, v3(0.0F, 0.0F, 0.0F), 0, 0.0F);
    // another game's fighter keeps its captured pose on the heavy-item joint until the release (sm_xhit.h)
    if (!v) return;
    // The victim's thrown status comes from the thrower's table by the victim's kind
    // (ref: attr->thrown_status[victim kind].ft_thrown[which]).
    DataPtr ts = data_ptr(world_data(w, SM_GAME_SSB64), FTAttributes_thrown_status_v(ssb64_attr(w, e)));
    ts += (u32)ssb64_char(w, v)->row * FTThrownStatusArray_SIZE + (u32)which * 8u;
    s32 s1 = be_s32(ts), s2 = be_s32(ts + 4);
    if (s1 != -1) thrown_set_status(w, v, s1, s2);
    else thrown_set_status(w, v, s2, -1);
}

// ref: ftCommonThrowCheckInterruptCatchWait
static void catchwait_interrupt(World *w, Entity *e)
{
    SSB64CatchVars *v = S64_VARS(e, SSB64CatchVars);
    if (v->throw_wait != 0) v->throw_wait--;
    bool forward = false;
    if (v->throw_wait == 0 || (e->input.tap & (SM_BTN_A | SM_BTN_B))) {
        forward = true;
    } else if ((e->input.stick_prev_x >= CATCH_THROW_STICK_RANGE_MIN) || (S64_STICK_X(e) < CATCH_THROW_STICK_RANGE_MIN)) {
        if ((e->input.stick_prev_x <= -CATCH_THROW_STICK_RANGE_MIN) || (S64_STICK_X(e) > -CATCH_THROW_STICK_RANGE_MIN)) return;
    }
    throw_set(w, e, forward);
}

void ssb64_thrown_physics(World *w, Entity *e);

void ssb64_throw_update(World *w, Entity *e);
// ref: ftCommonThrowProcUpdate
static void throw_update(World *w, Entity *e) { ssb64_throw_update(w, e); }
void ssb64_throw_update(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    if (S64_FLAG(e, 1) != 0) {
        S64_FLAG(e, 1) = 0;
        S64_LR(e) = -S64_LR(e);
        S64_VEL_GROUND(e).x = -S64_VEL_GROUND(e).x;
    }
    if (S64_FLAG(e, 2) != 0) {
        Entity *v = ssb64_partner(w, x->catch_partner);
        Entity *xv = ssb64_xg_held(w, e, x->catch_partner);
        if (xv) ssb64_xg_throw(w, e, xv, (S64_FLAG(e, 2) == 1) ? -S64_LR(e) : S64_LR(e));
        if (v) {
            ssb64_thrown_physics(w, v);
            ssb64_thrown_release_update(w, v, (S64_FLAG(e, 2) == 1) ? -S64_LR(e) : S64_LR(e), (e->sm.id == SSB64_ST_THROWB) ? 1 : 0, true);
        }
        S64_FLAG(e, 2) = 0;
        x->catch_partner = -1;
        x->capture_immune_mask = SSB64_CATCH_MASK_NONE;
    }
    if (S64_ANIM_FRAME(e) <= 0.0F) {
        // Donkey Kong's forward throw is the pickup: the victim is shouldered and he carries it (ssb64_ft_donkey.c)
        Entity *v = ssb64_partner(w, x->catch_partner);
        if (v && (ssb64_char(w, e)->base.kind == 2) && e->sm.id == SSB64_ST_THROWF) {   // nFTKindDonkey
            ssb64_shouldered_set(w, v);
            ssb64_donkey_throwf_wait_set(w, e);
            return;
        }
        ssb64s_wait_or_fall(w, e);
    }
}

// --- being grabbed (ref: ftcommoncapturepulled.c, ftcommoncapturewait.c) --------------------------

// ref: ftCommonCapturePulledRotateScale: the victim hangs from the holder's heavy-item joint: its
// model takes that joint's rotation, and its position puts its first child joint there.
static void capture_attach(World *w, Entity *e, Vec3 *pos, Vec3 *rot)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *h = ssb64_partner(w, x->capture_partner);
    if (!h) return;
    SSB64Ext *hx = ssb64_ext(h);
    s32 j = ATTR(w, h, joint_itemheavy_id);
    ssb64_place_joints(w, h);   // the holder's joints as they stand now
    // The joint's world matrix without scale (ref: lbcommon.c func_ovl0_800C9A38: the render
    // matrix, the parent's and the joint's own scale divided out; uniform scales here, so this is
    // the world matrix with its rows normalized).
    Mat43 hm = hx->world[j];
    const Mat43 *m = &hm;
    f32 d[3][3];
    for (int i = 0; i < 3; i++) {
        f32 s = sm_sqrtf((hm.m[i][0] * hm.m[i][0]) + (hm.m[i][1] * hm.m[i][1]) + (hm.m[i][2] * hm.m[i][2]));
        if (s != 0.0F) s = 1.0F / s;
        hm.m[i][0] *= s;
        hm.m[i][1] *= s;
        hm.m[i][2] *= s;
    }
    // ref: gmcollision.c func_ovl2_800EDA0C (rotation from a normalized matrix)
    for (int i = 0; i < 3; i++) {
        f32 s = sm_sqrtf((m->m[i][0] * m->m[i][0]) + (m->m[i][1] * m->m[i][1]) + (m->m[i][2] * m->m[i][2]));
        if (s != 0.0F) s = 1.0F / s;
        d[i][0] = m->m[i][0] * s;
        d[i][1] = m->m[i][1] * s;
        d[i][2] = m->m[i][2] * s;
    }
    if (d[0][2] == -1.0F || d[0][2] == 1.0F) {
        if (d[0][2] == -1.0F) { rot->y = F_CLC_DTOR32(90.0F); rot->x = syUtilsArcTan2(d[1][0], d[1][1]); }
        else { rot->y = F_CLC_DTOR32(-90.0F); rot->x = syUtilsArcTan2(-d[1][0], d[1][1]); }
        rot->z = 0.0F;
    } else {
        rot->y = syUtilsArcSin(-d[0][2]);
        rot->x = syUtilsArcTan2(d[1][2], d[2][2]);
        rot->z = syUtilsArcTan2(d[0][1], d[0][0]);
    }
    s32 child = x->tree.child[SSB64_JOINT_TOPN];
    Vec3 t = child >= 0 ? e->pose.bone[child].t : v3(0.0F, 0.0F, 0.0F);
    f32 sz = ssb64_char(w, e)->skel.size;
    *pos = mat43_apply(m, v3(-t.x * sz, -t.y * sz, -t.z * sz));
}

void ssb64_capture_attach(World *w, Entity *e, Vec3 *pos, Vec3 *rot) { capture_attach(w, e, pos, rot); }   // ssb64_ft_yoshi.c

// ref: ftCommonCapturePulledProcPhysics
void ssb64_capture_pulled_physics(World *w, Entity *e)
{
    Vec3 p, r = e->posture.rot;
    capture_attach(w, e, &p, &r);
    e->posture.rot = r;
    e->posture.pos.x = p.x;
    e->posture.pos.z = p.z;
    if (e->sm.id == SSB64_ST_CAPTUREPULLED && S64_VARS(e, SSB64CaptureVars)->is_goto_pulled_wait) {
        // ref: ftCommonCaptureWaitSetStatus
        ssb64_set_status(w, e, SSB64_ST_CAPTUREWAIT, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
        ssb64_ext(e)->capture_immune_mask = SSB64_CATCH_MASK_ALL;
    }
}

// ref: ftCommonCapturePulledProcMap / ftCommonCaptureWaitProcMap: kept on the holder's floor
static void capture_map_common(World *w, Entity *e, bool pulled)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *h = ssb64_partner(w, x->capture_partner);
    if (!h) return;
    Vec3 *p = &e->posture.pos;
    f32 dy = 0.0F;
    Vec2 n;
    u32 flags;
    if (h->coll.floor_line >= 0 && env_floor_project(w, h->coll.floor_line, (Vec2){ p->x, p->y }, &dy, &n, &flags)) {
        e->coll.floor_line = h->coll.floor_line;
        e->coll.floor_normal = n;
        e->coll.floor_flags = flags;
        if (!pulled || dy >= 0.0F) {
            p->y += dy;
            e->situation = SM_GROUND;
            e->fighter.jumps_used = 0;
        } else {
            p->y += dy * 0.5F;
            e->situation = SM_AIR;
            e->fighter.jumps_used = 1;
        }
    } else {
        Vec2 edge = { p->x, p->y };
        if (h->coll.floor_line >= 0) {
            if (S64_LR(h) == +1) env_floor_edge_r(w, h->coll.floor_line, &edge);
            else env_floor_edge_l(w, h->coll.floor_line, &edge);
        }
        p->y = pulled ? (p->y + ((edge.y - p->y) * 0.5F)) : edge.y;
        e->situation = SM_AIR;
        e->fighter.jumps_used = 1;
    }
}
static void capturepulled_map(World *w, Entity *e) { capture_map_common(w, e, true); }
static void capturewait_map(World *w, Entity *e) { capture_map_common(w, e, false); }

// ref: ftCommonCapturePulledProcCapture (the victim's proc_capture)
void ssb64_capturepulled_proc_capture(World *w, Entity *e, Entity *holder)
{
    SSB64Ext *x = ssb64_ext(e);
    ssb64_capture_begin(w, e, holder, true);
    x->is_catch_or_capture = 0;
    ssb64_set_status(w, e, SSB64_ST_CAPTUREPULLED, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    S64_VARS(e, SSB64CaptureVars)->is_goto_pulled_wait = 0;
    x->capture_immune_mask = SSB64_CATCH_MASK_ALL;
    ssb64s_stop_vel_all(e);
    ssb64_capture_pulled_physics(w, e);
    capturepulled_map(w, e);
}

// --- thrown (ref: ftcommonthrown1.c, ftcommonthrown2.c) --------------------------------------------

// ref: ftCommonThrownSetStatusQueue / ftCommonThrownSetStatusImmediate
static void thrown_set_status(World *w, Entity *e, s32 st, s32 queue)
{
    e->situation = SM_AIR;
    e->fighter.jumps_used = 1;
    ssb64_set_status(w, e, st, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    ssb64_play_anim_events(w, e);
    ssb64_ext(e)->capture_immune_mask = SSB64_CATCH_MASK_ALL;
    if (queue != -1) S64_VARS(e, SSB64ThrownVars)->status_id = queue;
}

// ref: ftCommonCaptureShoulderedProcInterrupt (dFTCommonCaptureKnockbackCatch / Capture: angle, scale, weight, base)
static void shouldered_interrupt(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *h = ssb64_partner(w, x->capture_partner);
    if (!h) return;
    ssb64_breakout_mash(e);   // ftCommonCaptureTrappedUpdateBreakoutVars
    if (x->breakout_wait > 0) return;
    // the holder is thrown back (ftCommonCaptureApplyCatchKnockback: on his own percent and weight)
    f32 kb = ssb64_knockback(w, (s32)h->fighter.percent, 0, 0, 30, 100, 0, ATTR(w, h, weight));
    ssb64_damage_launch(w, h, -1, 0, kb, 361, S64_LR(h), 1, SSB64_ELEMENT_NORMAL, -1, true);
    // and so is the carried one (ftCommonCaptureApplyCaptureKnockback)
    ssb64_thrown_lose_grip(w, e);
    if (e->situation == SM_AIR) {
        e->fighter.jumps_used = 1;
        e->posture.pos.z = 0.0F;
        S64_VEL_AIR(e).z = 0.0F;
    }
    kb = ssb64_knockback(w, (s32)e->fighter.percent, 0, 0, 0, 80, 20, ATTR(w, e, weight));
    s32 lr = (e->posture.pos.x < h->posture.pos.x) ? +1 : -1;
    ssb64_damage_launch(w, e, -1, 0, kb, 361, lr, 1, SSB64_ELEMENT_NORMAL, -1, true);
    ssb64_ext(h)->catch_partner = -1;
    x->capture_partner = -1;
}

// ref: ftCommonCaptureShoulderedSetStatus: the status, the mash it takes to get out, the 8% (staled) of the carry
void ssb64_shouldered_set(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *h = ssb64_partner(w, x->capture_partner);
    if (!h) return;
    SSB64Ext *hx = ssb64_ext(h);
    thrown_set_status(w, e, SSB64_ST_SHOULDERED, -1);
    x->breakout_wait = (s32)((e->fighter.percent * 0.08F) + 14.0F);   // US build
    x->breakout_lr = x->breakout_ud = 0;
    s32 damage = ssb64_staled_damage(w, h, 8, hx->motion_attack_id, hx->motion_count);
    if (ssb64_best_hitstatus(e) != SM_HURT_NORMAL) damage = 0;
    if (damage != 0) {
        f32 kb = ssb64_knockback(w, (s32)e->fighter.percent, damage, damage, 0, 100, 0, ATTR(w, e, weight));
        ssb64_fx_damage_colanim(w, e, SSB64_ELEMENT_NORMAL, ssb64_damage_level_kb(kb));   // ftCommonDamageUpdateDamageColAnim
        ssb64_add_percent(e, damage);
        ssb64_stale_push(h, e, hx->motion_attack_id, hx->motion_count);
    }
}

// ref: ftCommonThrownProcPhysics
void ssb64_thrown_physics(World *w, Entity *e)
{
    Vec3 p = e->posture.pos, r = e->posture.rot;
    capture_attach(w, e, &p, &r);
    e->posture.pos = p;
    e->posture.rot = r;
}

static void thrown_physics(World *w, Entity *e) { ssb64_thrown_physics(w, e); }

// ref: ftCommonThrownProcMap
static void thrown_map(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *h = ssb64_partner(w, x->capture_partner);
    f32 dy;
    Vec2 n;
    u32 flags;
    if (h && h->coll.floor_line >= 0 && env_floor_project(w, h->coll.floor_line, (Vec2){ e->posture.pos.x, e->posture.pos.y }, &dy, &n, &flags)) {
        e->coll.floor_line = h->coll.floor_line;
        e->coll.floor_normal = n;
        e->coll.floor_flags = flags;
        return;
    }
    // ref: mpCommonSetFighterProjectFloor: the floor below
    f32 d;
    e->coll.floor_line = env_floor_below(w, (Vec2){ e->posture.pos.x, e->posture.pos.y }, &d);
}

// ref: ftCommonThrownProcUpdate: a thrown status's first part hands over to the queued one when
// its animation ends (Donkey Kong's forward throw keeps its victim shouldered instead)
static void thrown_update(World *w, Entity *e)
{
    if (S64_ANIM_FRAME(e) > 0.0F) return;
    Entity *h = ssb64_partner(w, ssb64_ext(e)->capture_partner);
    bool dk = h && (ssb64_char(w, h)->base.kind == 2) && h->sm.id == SSB64_ST_THROWF;   // nFTKindDonkey
    if (!dk) thrown_set_status(w, e, S64_VARS(e, SSB64ThrownVars)->status_id, -1);
}

// ref: ftCommonThrownReleaseFighterLoseGrip: a thrown fighter is dropped below its joint 4, then
// the collision sweep from the holder's position puts it clear of the stage
void ssb64_thrown_lose_grip(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *other = ssb64_partner(w, x->is_catch_or_capture ? x->catch_partner : x->capture_partner);
    if (e->sm.id >= 180 && e->sm.id <= 188) {   // nFTCommonStatusThrownStart .. ThrownEnd
        // ref: gmCollisionGetFighterPartsWorldPosition(joints[4], 0)
        Vec3 p = ssb64_skel_point(&ssb64_char(w, e)->skel, &x->tree, e->pose.bone, e->posture.pos, e->posture.rot,
                                  SSB64_JOINT_COMMON, v3(0.0F, 0.0F, 0.0F));
        p.y -= 300.0F;
        e->posture.pos = p;
    }
    if (other) ssb64_env_sweep_from(w, e, other->posture.pos);
    if (e->situation == SM_GROUND && (e->coll.floor_line == -1 || e->coll.floor_dist != 0.0F)) ssb64s_set_air(e);
}

// ref: ftCommonThrownDecideFighterLoseGrip (e holds `other`)
void ssb64_thrown_decide_lose_grip(World *w, Entity *e, Entity *other)
{
    if (ssb64_ext(e)->is_catch_or_capture) ssb64_thrown_lose_grip(w, e);
    else ssb64_thrown_lose_grip(w, other);
    ssb64_ext(other)->capture_partner = -1;
    ssb64_ext(e)->catch_partner = -1;
}

static const vaddr32 kNoThrow = 0;
static void xg_throw_desc(World *w, Entity *e, DataPtr desc, s32 lr, XHit *h);

// The throw's knockback and damage (ref: ftCommonThrownReleaseThrownUpdateStats et al.).
static void thrown_launch(World *w, Entity *e, Entity *h, DataPtr desc, s32 lr, bool full)
{
    SSB64Ext *x = ssb64_ext(e), *hx = ssb64_ext(h);
    f32 resist = (x->knockback_resist_status < x->knockback_resist_passive) ? x->knockback_resist_passive : x->knockback_resist_status;
    s32 td = FTThrowHitDesc_damage(desc);
    f32 kb = ssb64_knockback(w, (s32)e->fighter.percent, td, td, FTThrowHitDesc_knockback_weight(desc),
                             FTThrowHitDesc_knockback_scale(desc), FTThrowHitDesc_knockback_base(desc), ATTR(w, e, weight));
    kb *= ssb64_1p_kb_mul(w, e, h);
    f32 kbf = kb - resist;
    if (kb <= resist) kbf = 0.0F;
    s32 damage = ssb64_staled_damage(w, h, td, hx->motion_attack_id, hx->motion_count);
    if (hx->is_shield_catch) damage = (s32)((damage * 0.5F) + 0.999F);
    if (ssb64_best_hitstatus(e) != SM_HURT_NORMAL) damage = 0;
    ssb64_damage_launch(w, e, FTThrowHitDesc_status_id(desc), damage, kbf, FTThrowHitDesc_angle(desc), lr, 1,
                        full ? FTThrowHitDesc_element(desc) : SSB64_ELEMENT_NORMAL, entity_index(w, h), true);
    if (full) ssb64_sfx_damage(w, e, e->fighter.hitstun, true);   // is_force_damage_sfx (ftcommonthrown2.c)
    if (damage != 0) {
        ssb64_add_percent(e, damage);
        ssb64_stale_push(h, e, hx->motion_attack_id, hx->motion_count);
    }
}

// ref: ftCommonThrownReleaseThrownUpdateStats
void ssb64_thrown_release_update(World *w, Entity *e, s32 lr, s32 script_id, bool is_proc_status)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *h = ssb64_partner(w, x->capture_partner);
    if (!h) return;
    if (e->hit.body.state != SM_HURT_NORMAL) ssb64_set_hitstatus_all(e, SM_HURT_NORMAL);
    if (!x->is_catch_or_capture) ssb64_thrown_lose_grip(w, e);
    ssb64s_set_air(e);
    vaddr32 d = ssb64_ext(h)->throw_desc;
    if (d == kNoThrow) return;
    // ftCommonThrownProcStatus runs inside the status change: the thrower's details and which
    // SetDamageThrown subroutine the thrown motion uses (not for Falcon Dive's release).
    if (is_proc_status) {
        x->proc_status = SSB64_PSTATUS_THROWN;
        x->throw_fkind = ssb64_char(w, h)->row;
        x->throw_port = h->fighter.port;
        x->thrown_script_id = (u8)script_id;
    }
    if (w->rules.xg_loopback) {
        // the loopback rule (sm_xhit.h): the throw's hit through the boundary, as the victim's release takes it
        XHit t;
        xg_throw_desc(w, h, ssb64_throw_desc(w, h, d), lr, &t);
        xg_throw_loopback(w, h, e, &t);
    } else {
        thrown_launch(w, e, h, ssb64_throw_desc(w, h, d), lr, true);
    }
    x->capture_partner = -1;
}

// --- grabs across games (sm_xhit.h; crossgame.md §2.10, §12) ------------------------------------------------
// SSB64's grabber: catch_partner names another game's fighter too (ssb64_partner doesn't hand it out), the
// heavy-item joint is the hold point, and its own throw timer (throw_wait) is the only one: SSB64 has no mash.
// Its victim: CaptureWait, idle while held, released into the throw's launch (ssb64_damage_launch on the
// XHit's knockback by SSB64's formula) or its wait or fall.

// A thrower's FTThrowHitDesc as an XHit (its damage staled as thrown_launch stales it, halved off a shield
// grab; its own words: the status it replaces, the raw damage and element, for its own victims' release).
static void xg_throw_desc(World *w, Entity *e, DataPtr desc, s32 lr, XHit *h)
{
    SSB64Ext *hx = ssb64_ext(e);
    memset(h, 0, sizeof *h);
    h->credit = (s8)entity_index(w, e);
    Vec3 hp = e->posture.pos;
    ssb64_xg_hold_point(w, e, &hp);
    h->pos = h->pos_prev = hp;
    h->kb_mul = h->hitlag_mul = h->sdi_mul = 1.0F;
    h->dir = (f32)lr;
    s32 td = FTThrowHitDesc_damage(desc);
    s32 damage = ssb64_staled_damage(w, e, td, hx->motion_attack_id, hx->motion_count);
    if (hx->is_shield_catch) damage = (s32)((damage * 0.5F) + 0.999F);
    h->damage = h->priority = (f32)damage;
    h->kb_damage = (f32)td;
    h->wkb = (f32)FTThrowHitDesc_knockback_weight(desc);
    h->kbg = (f32)FTThrowHitDesc_knockback_scale(desc);
    h->bkb = (f32)FTThrowHitDesc_knockback_base(desc);
    h->angle = (s16)FTThrowHitDesc_angle(desc);
    u32 el = (u32)FTThrowHitDesc_element(desc);
    static const u16 kEl[7] = { SM_EL_NORMAL, SM_EL_FIRE, SM_EL_ELECTRIC, SM_EL_SLASH, SM_EL_COIN, SM_EL_ICE, SM_EL_SLEEP };
    h->element = el < 7 ? kEl[el] : SM_EL_NORMAL;
    h->native[0] = (u32)FTThrowHitDesc_status_id(desc);
    h->native[1] = (u32)td;
    h->native[2] = el;
}

// The throw's hit (the thrower's FTThrowHitDesc) as an XHit at the heavy-item joint, for another game's
// fighter; lr: the side it is thrown from (damage_lr).
void ssb64_xg_throw(World *w, Entity *e, Entity *v, s32 lr)
{
    SSB64Ext *hx = ssb64_ext(e);
    ssb64_ext(e)->catch_partner = -1;
    XHit h;
    if (hx->throw_desc != kNoThrow) {
        xg_throw_desc(w, e, ssb64_throw_desc(w, e, hx->throw_desc), lr, &h);
        if (h.damage != 0.0F) ssb64_stale_push(e, v, hx->motion_attack_id, hx->motion_count);
    } else {
        memset(&h, 0, sizeof h);
        h.credit = (s8)entity_index(w, e);
        h.kb_mul = h.hitlag_mul = h.sdi_mul = 1.0F;
        h.dir = (f32)lr;
        h.angle = 361;   // no throw data: dFTCommonThrownNoDamageKnockback's plain release
        h.bkb = 20.0F;
    }
    xg_throw(w, e, v, &h);
}

// Egg Lay's lay of another game's fighter (ssb64_ft_yoshi.c n_update_capture_vars): the lay's damage alone as an XHit at the catcher,
// the fighter laid in its own game's egg (xg_egg)
void ssb64_xg_lay(World *w, Entity *e, Entity *v, s32 damage)
{
    SSB64Ext *hx = ssb64_ext(e);
    XHit h;
    memset(&h, 0, sizeof h);
    h.credit = (s8)entity_index(w, e);
    h.damage = h.kb_damage = h.priority = (f32)damage;
    h.kb_mul = h.hitlag_mul = h.sdi_mul = 1.0F;
    h.dir = -(f32)S64_LR(e);
    h.angle = 361;
    h.pos = h.pos_prev = e->posture.pos;
    if (damage != 0) ssb64_stale_push(e, v, hx->motion_attack_id, hx->motion_count);
    xg_egg(w, e, v, &h);
}

bool ssb64_xg_hold_point(const World *w, const Entity *g, Vec3 *out)
{
    World *mw = (World *)w;
    Entity *h = (Entity *)g;
    SSB64Ext *hx = ssb64_ext(h);
    s32 j = ATTR(mw, h, joint_itemheavy_id);
    if (j < 0 || j >= SM_MAX_BONES) return false;
    ssb64_place_joints(mw, h);
    *out = v3(hx->world[j].m[3][0], hx->world[j].m[3][1], hx->world[j].m[3][2]);
    return true;
}

s32 ssb64_xg_holding(const World *w, const Entity *g)
{
    (void)w;
    const SSB64Ext *x = (const SSB64Ext *)g->game_ext;
    s32 s = g->sm.id;
    bool holding = s == SSB64_ST_CATCHPULL || s == SSB64_ST_CATCHWAIT || s == SSB64_ST_THROWF || s == SSB64_ST_THROWB || ssb64_yoshi_n_holding(w, g);
    return holding ? x->catch_partner : -1;
}

void ssb64_xg_let_go(World *w, Entity *g, u8 how)
{
    (void)how;
    SSB64Ext *x = ssb64_ext(g);
    x->catch_partner = -1;
    x->capture_immune_mask = SSB64_CATCH_MASK_NONE;
    if (g->sm.id == SSB64_ST_CATCHPULL || g->sm.id == SSB64_ST_CATCHWAIT) ssb64s_wait_or_fall(w, g);
}

bool ssb64_xg_capturable(const World *w, const Entity *v, const Entity *g)
{
    (void)w, (void)g;
    const SSB64Ext *x = (const SSB64Ext *)v->game_ext;
    if (x->is_ghost || (x->capture_immune_mask & SSB64_CATCH_MASK_COMMON)) return false;
    if (x->catch_partner >= 0 || x->capture_partner >= 0) return false;
    return v->hit.body.timed == SM_HURT_NORMAL && v->hit.body.state == SM_HURT_NORMAL && !x->star_invincible;
}

void ssb64_xg_capture(World *w, Entity *v, const Entity *g)
{
    (void)g;
    SSB64Ext *x = ssb64_ext(v);
    ssb64_run_proc_damage(w, v);
    // CapturePulled, as at home (ftCommonCapturePulledProcCapture): CaptureWait has no motion of its own (-2) and holds
    // the pose it is entered with, so entered straight it left the fighter in its Wait (or whatever it was doing) for the
    // whole hold. It stays in CapturePulled for the hold (the boundary's held_state; the native step to CaptureWait waits
    // on the holder's own CatchPull, which another game's holder doesn't have): the pull's short motion ends on the
    // captured pose and holds it, as CaptureWait would.
    ssb64_set_status(w, v, SSB64_ST_CAPTUREPULLED, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    S64_VARS(v, SSB64CaptureVars)->is_goto_pulled_wait = 0;
    ssb64_play_anim_events(w, v);
    x->capture_immune_mask = SSB64_CATCH_MASK_ALL;
    ssb64s_stop_vel_all(v);
}

// Its first child joint of TopN is what the heavy-item joint holds (capture_attach)
Vec3 ssb64_xg_hold_anchor(const World *w, const Entity *v)
{
    const SSB64Ext *x = (const SSB64Ext *)v->game_ext;
    s32 child = x->tree.child[SSB64_JOINT_TOPN];
    Vec3 t = child >= 0 ? v->pose.bone[child].t : v3(0.0F, 0.0F, 0.0F);
    f32 sz = ssb64_char(w, v)->skel.size;
    return v3(0.0F, t.y * sz, 0.0F);
}

void ssb64_xg_held_hit(World *w, Entity *v, const XHit *h)
{
    (void)w;
    ssb64_add_percent(v, (s32)(h->damage + 0.999F));
}

// ref: ftCommonThrownReleaseThrownUpdateStats on another game's throw: SSB64's knockback on its numbers,
// the victim's own weight and resist, launched as thrown
void ssb64_xg_release(World *w, Entity *v, u8 how, const XHit *h)
{
    SSB64Ext *x = ssb64_ext(v);
    if (how == XREL_THROW && h && h->game == SM_GAME_SSB64) {
        // the loopback's (one of ours thrown by one of ours): thrown_launch's victim half, on the thrower's
        // own words (the replaced status, the raw damage, the element)
        Entity *hd = &w->entities[h->attacker];
        SSB64Ext *hx = ssb64_ext(hd);
        f32 resist = (x->knockback_resist_status < x->knockback_resist_passive) ? x->knockback_resist_passive : x->knockback_resist_status;
        s32 td = (s32)h->native[1];
        f32 kb = ssb64_knockback(w, (s32)v->fighter.percent, td, td, (s32)h->wkb, (s32)h->kbg, (s32)h->bkb, ATTR(w, v, weight));
        kb *= ssb64_1p_kb_mul(w, v, hd);
        f32 kbf = kb <= resist ? 0.0F : kb - resist;
        s32 damage = (s32)h->damage;
        if (ssb64_best_hitstatus(v) != SM_HURT_NORMAL) damage = 0;
        ssb64_damage_launch(w, v, (s32)h->native[0], damage, kbf, h->angle, (s32)h->dir, 1, (s32)h->native[2], h->attacker, true);
        ssb64_sfx_damage(w, v, v->fighter.hitstun, true);
        if (damage != 0) {
            ssb64_add_percent(v, damage);
            ssb64_stale_push(hd, v, hx->motion_attack_id, hx->motion_count);
        }
        return;
    }
    x->capture_immune_mask = SSB64_CATCH_MASK_NONE;
    if (how != XREL_THROW || !h) {
        ssb64s_wait_or_fall(w, v);
        return;
    }
    if (v->hit.body.state != SM_HURT_NORMAL) ssb64_set_hitstatus_all(v, SM_HURT_NORMAL);
    ssb64s_set_air(v);
    f32 resist = (x->knockback_resist_status < x->knockback_resist_passive) ? x->knockback_resist_passive : x->knockback_resist_status;
    s32 damage = (s32)(h->damage + 0.999F);
    f32 kb = ssb64_xg_knockback(w, v, h, v->fighter.percent);
    f32 kbf = kb <= resist ? 0.0F : kb - resist;
    s32 el = h->element == SM_EL_FIRE ? SSB64_ELEMENT_FIRE : h->element == SM_EL_ELECTRIC ? SSB64_ELEMENT_ELECTRIC
             : h->element == SM_EL_SLASH ? SSB64_ELEMENT_SLASH : SSB64_ELEMENT_NORMAL;
    x->damage_player = h->credit;
    ssb64_damage_launch(w, v, -1, damage, kbf, h->angle, h->dir < 0.0F ? -1 : 1, 1, el, h->attacker, true);
    ssb64_sfx_damage(w, v, v->fighter.hitstun, true);
    if (damage != 0) ssb64_add_percent(v, damage);
}

// ref: ftCommonThrownSetStatusDamageRelease: the held fighter is let go by a hit on the holder
void ssb64_thrown_release_damage(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Entity *h = ssb64_partner(w, x->capture_partner);
    if (!h) return;
    if (e->hit.body.state != SM_HURT_NORMAL) ssb64_set_hitstatus_all(e, SM_HURT_NORMAL);
    if (!x->is_catch_or_capture) ssb64_thrown_lose_grip(w, e);
    if (e->situation == SM_AIR) ssb64s_set_air(e);
    vaddr32 d = ssb64_ext(h)->throw_desc;
    if (d != kNoThrow) {
        s32 lr = (e->posture.pos.x < h->posture.pos.x) ? +1 : -1;
        thrown_launch(w, e, h, ssb64_throw_desc(w, h, d + FTThrowHitDesc_SIZE), lr, false);
    }
    x->capture_partner = -1;
}

// ref: ftCommonThrownSetStatusNoDamageRelease (dFTCommonThrownNoDamageKnockback: angle 361, bkb 20)
void ssb64_thrown_release_nodamage(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    f32 resist = (x->knockback_resist_status < x->knockback_resist_passive) ? x->knockback_resist_passive : x->knockback_resist_status;
    e->posture.pos.z = 0.0F;
    f32 kb = ssb64_knockback(w, (s32)e->fighter.percent, 0, 0, 0, 0, 20, ATTR(w, e, weight));
    f32 kbf = kb - resist;
    if (kb <= resist) kbf = 0.0F;
    ssb64_damage_launch(w, e, -1, 0, kbf, 361, S64_LR(e), 1, SSB64_ELEMENT_NORMAL, -1, true);
}

// ref: ftCommonThrownUpdateDamageStats
void ssb64_thrown_update_damage(World *w, Entity *e)
{
    Entity *h = ssb64_partner(w, ssb64_ext(e)->capture_partner);
    if (!h || ssb64_ext(h)->throw_desc == kNoThrow) return;
    SSB64Ext *hx = ssb64_ext(h);
    DataPtr desc = ssb64_throw_desc(w, h, hx->throw_desc + FTThrowHitDesc_SIZE);
    s32 damage = ssb64_staled_damage(w, h, FTThrowHitDesc_damage(desc), hx->motion_attack_id, hx->motion_count);
    ssb64_add_percent(e, damage);
    ssb64_stale_push(h, e, hx->motion_attack_id, hx->motion_count);
}

// --- tables -------------------------------------------------------------------------------------
#define S(id, name, upd, intr, phys, map) [id] = { name, id, -1, upd, intr, phys, map }
const StateDef kSSB64AttackStates[SSB64_ST_COUNT] = {
    S(SSB64_ST_APPEAL, "Appeal", ssb64s_anim_end_wait, appeal_interrupt, ssb64s_phys_ground_friction, ssb64s_map_on_cliff_edge),
    S(SSB64_ST_ATTACK11, "Attack11", attack11_update, attack11_interrupt, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACK12, "Attack12", attack12_update, attack12_interrupt, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKDASH, "AttackDash", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS3HI, "AttackS3Hi", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS3HIS, "AttackS3HiS", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS3, "AttackS3", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS3LWS, "AttackS3LwS", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS3LW, "AttackS3Lw", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKHI3F, "AttackHi3F", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKHI3, "AttackHi3", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKHI3B, "AttackHi3B", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKLW3, "AttackLw3", attacklw3_update, attacklw3_interrupt, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS4HI, "AttackS4Hi", attacks4_update, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS4HIS, "AttackS4HiS", attacks4_update, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS4, "AttackS4", attacks4_update, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS4LWS, "AttackS4LwS", attacks4_update, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKS4LW, "AttackS4Lw", attacks4_update, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKHI4, "AttackHi4", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction_or_transn, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKLW4, "AttackLw4", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_fall_on_edge_break),
    S(SSB64_ST_ATTACKAIRN, "AttackAirN", ssb64s_anim_end_fall, NULL, ssb64s_phys_air_drift, attackair_map),
    S(SSB64_ST_ATTACKAIRF, "AttackAirF", ssb64s_anim_end_fall, NULL, ssb64s_phys_air_drift, attackair_map),
    S(SSB64_ST_ATTACKAIRB, "AttackAirB", ssb64s_anim_end_fall, NULL, ssb64s_phys_air_drift, attackair_map),
    S(SSB64_ST_ATTACKAIRHI, "AttackAirHi", ssb64s_anim_end_fall, NULL, ssb64s_phys_air_drift, attackair_map),
    S(SSB64_ST_ATTACKAIRLW, "AttackAirLw", ssb64s_anim_end_fall, NULL, ssb64s_phys_air_drift, attackair_map),
    S(SSB64_ST_LANDINGAIRN, "LandingAirN", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_on_cliff_edge),
    S(SSB64_ST_LANDINGAIRN + 1, "LandingAirF", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_on_cliff_edge),
    S(SSB64_ST_LANDINGAIRN + 2, "LandingAirB", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_on_cliff_edge),
    S(SSB64_ST_LANDINGAIRN + 3, "LandingAirHi", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_on_cliff_edge),
    S(SSB64_ST_LANDINGAIRN + 4, "LandingAirLw", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_on_cliff_edge),
    S(SSB64_ST_LANDINGAIRNULL, "LandingAirNull", ssb64s_anim_end_wait, NULL, ssb64s_phys_ground_friction, ssb64s_map_on_cliff_edge),
    S(SSB64_ST_CATCH, "Catch", catch_update, NULL, ssb64s_phys_ground_friction, catch_map),
    S(SSB64_ST_CATCHPULL, "CatchPull", catchpull_update, NULL, ssb64s_phys_ground_friction, catch_map),
    S(SSB64_ST_CATCHWAIT, "CatchWait", NULL, catchwait_interrupt, ssb64s_phys_ground_friction, catch_map),
    S(SSB64_ST_THROWF, "ThrowF", throw_update, NULL, ssb64s_phys_ground_friction_or_transn, catch_map),
    S(SSB64_ST_THROWB, "ThrowB", throw_update, NULL, ssb64s_phys_ground_friction_or_transn, catch_map),
    S(SSB64_ST_CAPTUREPULLED, "CapturePulled", NULL, NULL, ssb64_capture_pulled_physics, capturepulled_map),
    S(SSB64_ST_CAPTUREWAIT, "CaptureWait", NULL, NULL, ssb64_capture_pulled_physics, capturewait_map),
    S(181, "ThrownDonkeyF", thrown_update, NULL, thrown_physics, thrown_map),
    S(182, "ThrownMarioBStart", thrown_update, NULL, thrown_physics, thrown_map),
    S(183, "ThrownFoxFStart", thrown_update, NULL, thrown_physics, thrown_map),
    S(SSB64_ST_SHOULDERED, "Shouldered", NULL, shouldered_interrupt, thrown_physics, thrown_map),
    S(185, "ThrownMarioB", NULL, NULL, thrown_physics, thrown_map),
    S(SSB64_ST_THROWNCOMMON, "ThrownCommon", NULL, NULL, thrown_physics, thrown_map),
    S(187, "ThrownFoxF", NULL, NULL, thrown_physics, thrown_map),
    S(188, "ThrownFoxB", NULL, NULL, thrown_physics, thrown_map),
};

// Mario's own statuses (ref: src/ft/ftchar/ftmario/ftmariostatus.h): Attack13, shared above
const StateDef *ssb64_mario_state(s32 status)
{
    if (status == SSB64_ST_MARIO_ATTACK13) return &kAttack13;
    return NULL;
}
