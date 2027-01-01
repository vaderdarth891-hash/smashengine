// ssb64_game.c — the SSB64 game module: characters, status entry, animation timing, input,
// and the per-frame phases. Behaviour follows the decomp as a specification (`// ref:`).
#include "ssb64_model.h"
#include "ssb64_game.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ssb64_anim.h"
#include "ssb64_effect.h"
#include "ssb64_env.h"
#include "ssb64_math.h"
#include "ssb64_stage.h"
#include "ssb64_states.h"
#include "ssb64_item.h"
#include "ssb64_script.h"
#include "ssb64_sound.h"
#include "ssb64_states.h"
#include "ssb64_weapon.h"

// --- characters and match setup -------------------------------------------------------------------

void ssb64_match_begin(MatchAssets *a)
{
    match_assets_add_game(a, &kSSB64Game);
    ssb64_tune_register();   // lab-mode commits to attributes and hit values (idempotent)
    ssb64_rom_reset_arena();
}

void ssb64_match_end(MatchAssets *a)
{
    DataArena d;
    d.mem = ssb64_rom_take_arena(&d.used);
    d.cap = d.used;
    d.base = SSB64_VADDR_BASE;
    match_assets_set_data(a, SM_GAME_SSB64, d);
}

s32 ssb64_match_add_char(MatchAssets *a, s32 fkind)
{
    if (fkind < 0 || fkind >= SM_ARRAY_COUNT(kSSB64Chars)) return -1;
    const SSB64CharDesc *d = &kSSB64Chars[fkind];
    if (!d->motions) return -1;
    vaddr32 main = ssb64_file_load(d->main_file), mainmotion = ssb64_file_load(d->motion_file);
    SSB64Char *c = calloc(1, sizeof *c);
    c->row = fkind;
    c->base.name = d->name;
    c->base.game = SM_GAME_SSB64;
    c->base.kind = fkind;
    c->attr = main + d->attr_off;
    if (fkind >= 0 && fkind < 12) {
        u32 file, off;
        ssb64_poly_main(fkind, &file, &off);
        const vaddr32 poly = ssb64_file_load(file);
        c->attr_poly = poly ? poly + off : 0;
    }
    if (fkind == 0) {   // Metal Mario's (ref: decomp dFTMMarioData o_attributes)
        const vaddr32 metal = ssb64_file_load(llMMarioMainFileID);
        c->attr_metal = metal ? metal + 0x2A8 : 0;
    } else if (fkind == 2) {   // Giant DK's, in the same field (ref: decomp dFTGDonkeyData o_attributes)
        const vaddr32 giant = ssb64_file_load(llGDonkeyMainFileID);
        c->attr_metal = giant ? giant + 0x3C8 : 0;
    }
    c->motion_base = mainmotion;
    c->motions = d->motions;
    c->nmotions = d->nmotions;
    c->clips = calloc((size_t)c->nmotions, sizeof *c->clips);
    c->scripts = calloc((size_t)c->nmotions, sizeof *c->scripts);
    ssb64_skel_build(&c->skel, NULL, c->attr, c->motions, c->nmotions);
    ssb64_char_load_weapons(c, fkind);   // its weapons' attributes and its reflector
    // Every motion's clip and script, shared where motions share them. A figatree has as many
    // streams as the motion's joint tree has joints (the motion's hidden parts decide), and data
    // can follow them, so the count comes from the tree. Motions flagged ANIMJOINT (every
    // fighter's Appear motions) hold AObjEvent32 streams, played through gcParseDObjAnimJoint
    // (ref: ftparam.c ftParamUpdateAnimKeys): ssb64_clip_load_animjoint.
    s32 *nstreams = calloc((size_t)c->nmotions, sizeof *nstreams);
    for (s32 m = 0; m < c->nmotions; m++) {
        const SSB64MotionDesc *md = &c->motions[m];
        nstreams[m] = ssb64_skel_stream_count(&c->skel, md->flags);
        bool figatree = md->anim_file != 0;
        bool script = md->script >= 0;
        for (s32 k = 0; k < m && figatree; k++)
            if (c->motions[k].anim_file == md->anim_file && nstreams[k] == nstreams[m]) { c->clips[m] = c->clips[k]; break; }
        if (figatree && !c->clips[m])
            c->clips[m] = match_assets_add_clip(a, (md->flags & SSB64_ANIM_ANIMJOINT) ? ssb64_clip_load_animjoint(md->anim_file, nstreams[m])
                                                                                      : ssb64_clip_load(md->anim_file, nstreams[m]));
        for (s32 k = 0; k < m && script; k++)
            if (c->motions[k].script == md->script) { c->scripts[m] = c->scripts[k]; break; }
        if (script && !c->scripts[m])
            c->scripts[m] = match_assets_add_script(a, ssb64_script_translate(mainmotion + (u32)md->script, d->name, mainmotion));
    }
    free(nstreams);
    // The shield's poses by stick octant (attr->shield_anim_joints, played by ftCommonGuardInitJoints / UpdateJoints):
    // per octant a table of AObjEvent32 streams, one per joint of the tree from XRotN (XRotN, YRotN and the parts made
    // with the fighter), in tree order
    c->shield_nstreams = 2;
    for (s32 j = SSB64_JOINT_COMMON; j < SSB64_JOINTS; j++) c->shield_nstreams += c->skel.setup[j];
    for (s32 k = 0; k < 8; k++) {
        vaddr32 t = FTAttributes_shield_anim_joints_v(ssb64_data(c->attr), k);
        const Clip *cl = t ? ssb64_clip_load_table(t, d->main_file, c->shield_nstreams) : NULL;
        c->shield_clips[k] = cl ? match_assets_add_clip(a, cl) : 0;
    }
    return match_assets_add_char(a, &c->base);
}

int ssb64_match_set_stage(MatchAssets *a, int gkind, char *err, size_t errlen)
{
    Stage st;
    if (ssb64_stage_load(&st, gkind, err, errlen)) return 1;
    match_assets_set_stage(a, SM_GAME_SSB64, &st);
    vaddr32 ground = ssb64_stage_ground_data(gkind);
    ssb64_item_match_setup(a, ground);   // the item common file and the stage's item weights
    a->game_words[SM_GAME_SSB64][SSB64_WORD_GR_LAYER1] = ground ? ground + 0x10u : 0;   // gr_desc[1] (ssb64_stage_step)
    return 0;
}

static void char_save(const MatchAssets *a, const CharData *cd, SmWriter *wr)
{
    (void)a;
    const SSB64Char *c = (const SSB64Char *)cd;
    sm_put_u32(wr, (u32)c->base.kind);
    sm_put_u32(wr, c->attr);
    sm_put_u32(wr, (u32)c->nmotions);
    for (s32 m = 0; m < c->nmotions; m++) {
        sm_put_u32(wr, c->clips[m]);
        sm_put_u32(wr, c->scripts[m]);
    }
    sm_put_u32(wr, (u32)c->shield_nstreams);
    for (s32 k = 0; k < 8; k++) sm_put_u32(wr, c->shield_clips[k]);
    sm_put_u32(wr, c->wp_attr);
    sm_put_u32(wr, c->special_coll);
    sm_put_u32(wr, c->wp_attr2);
    sm_put_u32(wr, c->capture_offsets);
    sm_put_u32(wr, c->absorb_coll);
    sm_put_u32(wr, c->wp_attr3);
    sm_put_u32(wr, c->wp_attr4);
    for (s32 k = 0; k < SSB64_KATTR_COUNT; k++) sm_put_u32(wr, c->kirby_attr[k]);
}

static void char_free(CharData *cd)
{
    SSB64Char *c = (SSB64Char *)cd;
    free(c->clips);
    free(c->scripts);
    free(c);
}

static ClipId motion_clip(const SSB64Char *c, s32 motion)
{
    return (motion >= 0 && motion < c->nmotions) ? c->clips[motion] : 0;
}

static ScriptId motion_script(const SSB64Char *c, s32 motion)
{
    return (motion >= 0 && motion < c->nmotions) ? c->scripts[motion] : 0;
}

// --- animation timing ------------------------------------------------------------------------
// ref: ftanim.c ftAnimParseDObjFigatree + objanim.c gcPlayDObjAnimJoint. The reported frame
// advances by the rate each step. When the clip's end marker is reached the frame becomes the
// (non-positive) remainder and the animation stops; a looping clip wraps and the frame restarts
// from the overshoot.
static void anim_eval_transn(const World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    const Clip *c = world_clip(w, e->anim.clip);
    const AnimTrack *tx = anim_find_track(c, 0, SM_CH_TRA_X);
    const AnimTrack *ty = anim_find_track(c, 0, SM_CH_TRA_Y);
    const AnimTrack *tz = anim_find_track(c, 0, SM_CH_TRA_Z);
    Vec3 sc = ssb64_skel_translate_scale(&ssb64_char(w, e)->skel, &x->tree, SSB64_JOINT_TRANSN);   // (identity for Luigi's)
    if (tx) x->transn.x = anim_track_eval(tx, x->clip_time) * sc.x;
    if (ty) x->transn.y = anim_track_eval(ty, x->clip_time) * sc.y;
    if (tz) x->transn.z = anim_track_eval(tz, x->clip_time) * sc.z;
    const AnimTrack *rz = anim_find_track(c, 0, SM_CH_ROT_Z);
    if (rz) x->transn_rot_z = anim_track_eval(rz, x->clip_time);
}

static void anim_step(const World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    const Clip *c = world_clip(w, e->anim.clip);
    e->anim.looped = false;

    // ref: ftmain.c ftMainPlayAnim: remember TransN before the update when the motion uses it.
    if (x->anim_flags & SSB64_ANIM_TRANSN) x->anim_vel = x->transn;

    if (!c) return;
    switch (x->anim_phase) {
    case SSB64_ANIM_CHANGED:
        x->clip_time = x->anim_frame;
        x->anim_phase = SSB64_ANIM_RUNNING;
        // Started at or past the end marker (RebirthDown starts at frame 100): it ends at once.
        if (!c->loops && x->clip_time >= c->length && x->clip_time > 0.0F) {
            x->anim_frame = c->length - x->clip_time;
            x->clip_time = c->length;
            x->anim_phase = SSB64_ANIM_DONE;
            e->anim.ended = true;
        }
        break;
    case SSB64_ANIM_RUNNING:
        x->anim_frame += x->anim_speed;
        x->clip_time += x->anim_speed;
        if (x->clip_time >= c->length) {
            if (c->loops) {
                x->anim_frame = x->clip_time - c->length;
                x->clip_time = c->loop_start + x->anim_frame;
                e->anim.looped = true;
            } else {
                x->anim_frame = c->length - x->clip_time;
                x->clip_time = c->length;
                x->anim_phase = SSB64_ANIM_DONE;
                e->anim.ended = true;
            }
        }
        break;
    case SSB64_ANIM_DONE:
        break;
    }
    anim_eval_transn(w, e);
    if (!x->is_anim_joint) ssb64_skel_animate(&ssb64_char(w, e)->skel, &x->tree, e->pose.bone, c, x->clip_time);
}

// ref: ftmain.c ftMainPlayAnimEventsAll (a status without a motion of its own, -2, holds the pose;
// ref: ftParamUpdateAnimKeys)
void ssb64_play_anim_events(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    if (x->motion_id != -2) anim_step(w, e);
    for (int i = 0; i < SM_SCRIPT_THREADS; i++) script_step(w, e, &e->scripts[i], x->anim_speed, x->anim_frame);
}

// --- status entry ----------------------------------------------------------------------------

// The per-status proc_status the game runs inside ftMainSetStatus, before the motion's scripts.
static void run_proc_status(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    u8 k = x->proc_status;
    x->proc_status = 0;
    switch (k) {
    case 1:   // ftCommonAttack11ProcStatus
        ssb64_set_motion_id(w, e, 1);   // nFTMotionAttackIDAttack11
        break;
    case 2:   // ftCommonAttackLw3InitStatusVars
        e->sm.script_flags[1] = 0;
        *(s32 *)e->sm.vars = 0;
        ssb64_set_motion_id(w, e, 8);   // nFTMotionAttackIDAttackLw3
        break;
    case 3: { // ftCommonThrownProcStatus: the thrower (ref: ftParamSetThrowParams) and its subroutine
        Entity *h = ssb64_partner(w, x->capture_partner);
        x->throw_partner = x->capture_partner;
        if (h) { x->throw_fkind = ssb64_char(w, h)->row; x->throw_port = h->fighter.port; }   // 
        ((SSB64DamageVars *)e->sm.vars)->script_id = x->thrown_script_id;
        break;
    }
    case 4:   // ftCommonEscapeProcStatus
        e->sm.script_flags[1] = 0;
        break;
    case SSB64_PSTATUS_CAPTAIN_HI:
        ssb64_captain_hi_proc_status(w, e);
        break;
    case SSB64_PSTATUS_CAPTAIN_LW:
        ssb64_captain_lw_proc_status(w, e);
        break;
    case SSB64_PSTATUS_LINK_N:
        ssb64_link_n_proc_status(w, e);
        break;
    case SSB64_PSTATUS_LINK_HI:
        ssb64_link_hi_proc_status(w, e);
        break;
    case SSB64_PSTATUS_YOSHI_N:
    case SSB64_PSTATUS_YOSHI_AIR_N:
    case SSB64_PSTATUS_YOSHI_EGG:
        ssb64_yoshi_proc_status(w, e, k);
        break;
    case SSB64_PSTATUS_KIRBY_STAR:
    case SSB64_PSTATUS_KIRBY_COPYSTAR:
        ssb64_kirby_proc_status(w, e, k);
        break;
    default:
        break;
    }
}

// ref: ftmain.c ftMainSetStatus (the parts that affect the sim for the states we implement)
void ssb64_set_status(World *w, Entity *e, s32 status, f32 frame_begin, f32 anim_speed, u32 preserve)
{
    SSB64Ext *x = ssb64_ext(e);
    const SSB64Char *c = ssb64_char(w, e);
    bool special = status >= SSB64_ST_SPECIALSTART;
    const StateDef *def = special ? ssb64_special_state_def(c->base.kind, status) : ssb64_state_def(status);
    if (!def) {
        if (sim_warn_once(w, SSB64_WARN_STATUS | (u32)status))
            fprintf(stderr, "ssb64: status %d not implemented; holding the previous one\n", status);
        return;
    }
    s32 motion = -1, attack_id = 0;
    if (special) {
        s32 k = status - SSB64_ST_SPECIALSTART, kind = c->base.kind;
        if (kind >= 0 && kind < SM_ARRAY_COUNT(kSSB64Specials) && k < kSSB64Specials[kind].n) {
            motion = kSSB64Specials[kind].s[k].motion;
            attack_id = kSSB64Specials[kind].s[k].attack_id;
        }
    } else {
        motion = (status < SM_ARRAY_COUNT(kSSB64StatusMotion)) ? kSSB64StatusMotion[status] : -1;
        // the top KOs play DamageFall (dFTCommonDeadStatusDescs, a table of its own the generator doesn't read)
        if (status == SSB64_ST_DEADUPSTAR || status == SSB64_ST_DEADUPFALL) motion = kSSB64StatusMotion[SSB64_ST_DAMAGEFALL];
        attack_id = (status < SM_ARRAY_COUNT(kSSB64StatusAttackID)) ? kSSB64StatusAttackID[status] : 0;
    }
    if (x->is_events_forward) ssb64_run_proc_accessory(w, e);   // (after ftMainUpdateMotionEventsForwardEffect)
    x->status_prev = e->sm.id;
    // ref: ftMainSetStatus: the model parts reset unless kept (FTSTATUS_PRESERVE_MODELPART); a status whose script changed
    // them is what the next one keeps (the renderer replays it), else the layer it kept itself stays
    if (preserve & SSB64_PRESERVE_MODELPART) {
        if (x->parts_dirty && x->motion_id >= 0) {
            x->parts_carry = (s16)(x->motion_id + 1);
            // (+ 1: the script has run this tick's events, which the part timeline numbers one past sm.frame)
            x->parts_carry_frame = x->parts_frame0 + (f32)e->sm.frame + 1.0F;
        }
    } else {
        x->parts_carry = 0;
        x->parts_hide_all = 0;
    }
    x->parts_dirty = 0;
    x->parts_frame0 = frame_begin;
    ssb64_fx_status(w, e, status, preserve);   // the attached effects and colour animation end unless kept

    if (!(preserve & SSB64_PRESERVE_FASTFALL)) e->fighter.fastfall = false;
    e->posture.rot.y = (f32)e->posture.facing * (3.1415927F * 90.0F / 180.0F);
    e->posture.rot.x = e->posture.rot.z = 0.0F;   // TopN's z, then x = that z (ref: ftMainSetStatus)
    e->kin.ch[KIN_SELF].z = 0.0F;
    e->kin.ch[KIN_SELF_GROUND].z = 0.0F;
    e->coll.ignore_line = -1;
    x->is_special_interrupt = false;
    x->is_jostle_ignore = false;
    x->is_ghost = 0;
    x->is_invisible = 0;
    ssb64_hit_status_change(w, e, status, attack_id, preserve);
    ssb64_sfx_status_change(w, e, preserve);
    // fp->is_cliff_hold = FALSE: a fighter holding a ledge lets go of it (ledge occupancy,
    // EnvRules.ledge_occupancy); the ledge states set SM_LEDGE again after entering.
    if (e->situation == SM_LEDGE) e->situation = SM_AIR;

    sm_enter(e, def);
    if (x->proc_status) run_proc_status(w, e);
    x->motion_id = motion;
    if (motion == -1 || motion == -2) {
        // No motion of its own: the animation carries on (-1) or holds (-2); no scripts
        // (ref: ftMainSetStatus).
        for (int i = 0; i < SM_SCRIPT_THREADS; i++) memset(&e->scripts[i], 0, sizeof e->scripts[i]);
    } else {
        x->anim_flags = (motion >= 0 && motion < c->nmotions) ? c->motions[motion].flags : 0;

        // Animation: restart at frame_begin (ref: lbCommonAddFighterPartsFigatree / gcAddDObjAnimJoint).
        e->anim.clip = motion_clip(c, motion);
        if (e->anim.clip) {
            ssb64_skel_set_motion(&c->skel, &x->tree, e->pose.bone, x->anim_flags);
            x->is_anim_joint = 0;
        }
        e->anim.ended = false;
        x->anim_phase = SSB64_ANIM_CHANGED;
        x->anim_frame = frame_begin;
        x->anim_speed = anim_speed;
        if (x->anim_flags & SSB64_ANIM_TRANSN) {
            x->transn = v3(0.0F, 0.0F, 0.0F);
            x->transn_rot_z = 0.0F;
        }

        // Scripts: thread 0 gets the motion's script, the parallel thread is cleared.
        ScriptId sc = motion_script(c, motion);
        for (int i = 0; i < SM_SCRIPT_THREADS; i++) memset(&e->scripts[i], 0, sizeof e->scripts[i]);
        if (sc) script_start(&e->scripts[0], sc, anim_speed, frame_begin, frame_begin != 0.0F);

        ssb64_play_anim_events(w, e);
        e->scripts[0].fast_forward = false;
    }
    // The status's callbacks start empty (ref: ftMainSetStatus's end); its entry sets its own.
    x->proc_lagupdate = x->proc_lagstart = x->proc_lagend = x->proc_passive = SSB64_PROC_NONE;
    x->proc_hit = x->proc_shield = x->proc_damage = SSB64_PROC_NONE;
    x->proc_accessory = SSB64_PROC_NONE;
}

void ssb64_parts_hide_all(Entity *e)
{
    ssb64_ext(e)->parts_hide_all = 1;
}

void ssb64_parts_reset_all(Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    x->parts_carry = 0;
    x->parts_hide_all = 0;
}

// --- script ops the core hands to us ---------------------------------------------------------

static void script_op(World *w, Entity *e, u32 op, const u32 *args, u32 nargs)
{
    if (op != SSB64_SOP_RAW || nargs == 0) return;
    u32 ev = args[0] >> 26;
    switch (ev) {
    case 25: // SetAirJumpAdd (ref: ftMainParseMotionEvent)
        e->situation = SM_AIR;
        e->kin.ch[KIN_SELF].z = e->posture.pos.z = 0.0F;
        e->fighter.jumps_used++;
        break;
    case 26: // SetAirJumpMax
        e->situation = SM_AIR;
        e->kin.ch[KIN_SELF].z = e->posture.pos.z = 0.0F;
        e->fighter.jumps_used = ATTR(w, e, jumps_max);
        break;
    default:
        ssb64_hit_script_op(w, e, ev, args, ev == 3 || ev == 4 || (ev >= 7 && ev <= 9) || ev == 12 ? args[nargs - 1] : SSB64_MOVE_NO_OFFSET);   // hitboxes, hurtbox states and shapes, throws
        break;
    }
}

// The flow ops (ref: ftMainParseMotionEvent): SetParallelScript starts the second thread if it
// is idle; SetDamageThrown calls the thrower's subroutine for this throw direction.
static u32 script_flow(World *w, Entity *e, ScriptThread *th, u32 op, const u32 *args, u32 nargs)
{
    SSB64Ext *x = ssb64_ext(e);
    switch (op) {
    case SSB64_SOP_RAW:
        // A status entered part-way (frame_begin != 0) skips its hitbox events and the air-jump
        // counters while fast-forwarding (ref: ftMainUpdateMotionEventsForward: MakeAttackColl(Scaled),
        // ClearAttackColl*, SetAttackColl{Offset,Damage,Size,SoundLevel}, RefreshAttackCollID,
        // SetAirJumpAdd/Max are only advanced past).
        if (th->fast_forward && nargs > 0) {
            u32 ev = args[0] >> 26;
            if ((ev >= 3 && ev <= 11) || ev == 25 || ev == 26) return SM_SOP_NEXT;
        }
        script_op(w, e, op, args, nargs);
        return SM_SOP_NEXT;
    case SSB64_SOP_PARALLEL:
        if (nargs >= 1 && !e->scripts[1].script) script_start_at(&e->scripts[1], th->script, args[0], x->anim_speed, x->anim_frame, false);
        return SM_SOP_NEXT;
    case SSB64_SOP_SOUND:   // skipped while fast-forwarding (ref: ftMainUpdateMotionEventsForward)
        if (nargs >= 1 && !th->fast_forward) ssb64_sfx_script_op(w, e, args[0]);
        return SM_SOP_NEXT;
    case SSB64_SOP_EFFECT:  // run in fast-forward too (ref: ftMainUpdateMotionEventsForward)
        if (nargs >= 4) {
            ssb64_fx_script(w, e, args, (args[0] >> 26) == 39);
            // ref: ftParamMakeEffect nEFKindYoshiEggEscape -> efManagerYoshiEggEscapeMakeEffect: Yoshi's roll hides
            // him in the egg (ftParamHideModelPartAll)
            if (((args[0] >> 10) & 0x1FF) == SSB64_EFK_YOSHI_EGG_ESCAPE && ssb64_char(w, e)->base.kind == 6) ssb64_parts_hide_all(e);
        }
        return SM_SOP_NEXT;
    case SSB64_SOP_COLANIM: // skipped while fast-forwarding (ref: ftMainUpdateMotionEventsForward)
        // ref: ftMainParseMotionEvent nFTMotionEventSetColAnim (cid bits 25..18, length 17..0) /
        // nFTMotionEventResetColAnim (ftParamResetStatUpdateColAnim)
        if (nargs >= 1 && !th->fast_forward) {
            if ((args[0] >> 26) == 44) ssb64_fx_colanim(w, e, (args[0] >> 18) & 0xFF, args[0] & 0x3FFFF);
            else ssb64_fx_colanim(w, e, SSB64_COLANIM_RESET, 0);
        }
        return SM_SOP_NEXT;
    case SSB64_SOP_AFTERIMAGE:   // ref: ftMainParseMotionEvent nFTMotionEventSetAfterImage (is_itemswing 25..18,
                                 // drawstatus s18 17..0); run in fast-forward too (it sets state, like the flags)
        if (nargs >= 1) ssb64_fx_afterimage(w, e, (args[0] >> 18) & 0xFF, (s32)(args[0] << 14) >> 14);
        return SM_SOP_NEXT;
    case SSB64_SOP_PARTS:   // run in fast-forward too (the parts a frame_begin skips past are set)
        x->parts_dirty = 1;
        return SM_SOP_NEXT;
    case SSB64_SOP_FLAG:    // the effect code's view of SetFlag (applied only when the flag op was)
        if (nargs >= 3 && !(th->fast_forward && args[2]) &&
            (e->sm.id >= SSB64_ST_SPECIALSTART || (e->sm.id >= SSB64_ST_ATTACKS4HI && e->sm.id <= SSB64_ST_ATTACKS4LW)))
            ssb64_fx_flag(w, e, args[0], args[1], e->sm.id);
        return SM_SOP_NEXT;
    case SSB64_SOP_DAMAGE_THROWN: {
        if (x->throw_partner < 0 || x->throw_fkind < 0 || nargs < 24) return SM_SOP_NEXT;
        s32 sid = ((const SSB64DamageVars *)e->sm.vars)->script_id;
        u32 target = args[(sid & 1) * 12 + (x->throw_fkind % 12)];
        if (target == SSB64_SCRIPT_NONE || th->sp >= SM_SCRIPT_STACK) return SM_SOP_NEXT;
        th->ret[th->sp++] = th->pc + 2 + nargs;   // after this op (header, op id, args)
        return target;
    }
    default:
        return SM_SOP_NEXT;
    }
}

// --- input -----------------------------------------------------------------------------------
// ref: ftmain.c ftMainProcUpdateInterrupt (input latch and stick counters)
#define STICKBUFFER_TICS_MAX 254
#define STICK_TAP_THRESHOLD 20

static void stick_counters(s32 v, s32 prev, u8 *tap, u8 *hold)
{
    if (v >= STICK_TAP_THRESHOLD) {
        if (prev >= STICK_TAP_THRESHOLD) { (*tap)++; (*hold)++; }
        else *tap = *hold = 1;
    } else if (v <= -STICK_TAP_THRESHOLD) {
        if (prev <= -STICK_TAP_THRESHOLD) { (*tap)++; (*hold)++; }
        else *tap = *hold = 1;
    } else *tap = *hold = STICKBUFFER_TICS_MAX;
    if (*tap > STICKBUFFER_TICS_MAX) *tap = STICKBUFFER_TICS_MAX;
    if (*hold > STICKBUFFER_TICS_MAX) *hold = STICKBUFFER_TICS_MAX;
}

// The C-stick's direction (SSB64_CDIR_*): its dominant axis past half (|c| >= 64, x on a tie), as the C-buttons mode reads it.
enum { SSB64_CDIR_NONE, SSB64_CDIR_RIGHT, SSB64_CDIR_LEFT, SSB64_CDIR_UP, SSB64_CDIR_DOWN };
static u8 cstick_dir(s32 cx, s32 cy)
{
    s32 ax = cx < 0 ? -cx : cx, ay = cy < 0 ? -cy : cy;
    if (ax >= 64 && ax >= ay) return cx > 0 ? SSB64_CDIR_RIGHT : SSB64_CDIR_LEFT;
    if (ay >= 64) return cy > 0 ? SSB64_CDIR_UP : SSB64_CDIR_DOWN;
    return SSB64_CDIR_NONE;
}

// The C-stick smash (research/ui/controls_plan.md §4.1; the C-stick mode SMASH, which input_from_pad marks by passing the
// C-stick on in InputRaw.cstick_x / _y). On the tick the C-stick is pushed into a direction (from neutral or from another
// direction), the stick reads 80 that way (the other axis 0) and A is tapped on the same tick: on the ground that is
// SSB64's own smash input, the stick passing 20 with A (claim ssb64.input.smash-tap-window: the axis's tap count 1, which
// this sets even when the main stick was already out, so the C-stick always smashes); in the air the aerial of that
// direction (|stick| >= 20 picks it, ftCommonAttackAirCheckInterruptCommon), the axis's tap count left spent so a C-stick
// down doesn't also fast-fall and a C-stick up doesn't also jump (the hold count is fresh: an item's smash throw). The stick
// is written only with the A, never alone (a stick out without A would start a Dash or a Turn), and only on that tick: the
// main stick is back the next. A held C-stick makes one smash; with the C-stick smash hold on (SM_INF_CSTICK_HOLD, off by
// default) it also keeps A held while it stays out, which in SSB64 only the Fire Flower reads (it keeps firing:
// ftCommonFireFlowerShootProcAccessory; smashes don't charge, and the jab and rapid jab go on by taps or releases).
static void cstick_smash(const World *w, Entity *e, u32 *hold, bool *push)
{
    SSB64Ext *x = ssb64_ext(e);
    InputState *in = &e->input;
    *push = false;
    if (e->fighter.hitlag) return;   // (in hitlag nothing reads the stick: a push waits for its end, as if made then)
    u8 dir = cstick_dir(in->raw.cstick_x, in->raw.cstick_y), prev = x->cstick_dir;
    x->cstick_dir = dir;
    if (dir == SSB64_CDIR_NONE) return;
    if (dir == prev) {
        const SmInputOpts *o = sm_entity_input_opts(w, e);
        if (o && sm_inopts_flag(o, SM_INF_CSTICK_HOLD, false)) *hold |= SM_BTN_A;
        return;
    }
    *push = true;
    *hold |= SM_BTN_A;
    in->stick_x = dir == SSB64_CDIR_RIGHT ? 80 : dir == SSB64_CDIR_LEFT ? -80 : 0;
    in->stick_y = dir == SSB64_CDIR_UP ? 80 : dir == SSB64_CDIR_DOWN ? -80 : 0;
}

static void input_latch(const World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    InputState *in = &e->input;
    in->stick_prev_x = in->stick_x;
    in->stick_prev_y = in->stick_y;

    u32 hold = in->raw.buttons;
    in->stick_x = in->raw.stick_x;
    in->stick_y = in->raw.stick_y;
    bool push;
    cstick_smash(w, e, &hold, &push);
    if (hold & SM_BTN_R) hold |= SM_BTN_A | SM_BTN_Z;
    u32 tap = (hold ^ in->hold) & hold;
    if (push) tap |= SM_BTN_A;   // (a C-stick push taps A even while A is held)
    u32 rel = (hold ^ in->hold) & in->hold;
    in->tap = e->fighter.hitlag ? in->tap | tap : tap;
    in->release = e->fighter.hitlag ? in->release | rel : rel;
    in->hold = hold;

    if (in->stick_x > 80) in->stick_x = 80;
    if (in->stick_x < -80) in->stick_x = -80;
    if (in->stick_y > 80) in->stick_y = 80;
    if (in->stick_y < -80) in->stick_y = -80;
    stick_counters(in->stick_x, in->stick_prev_x, &x->tap_stick_x, &x->hold_stick_x);
    stick_counters(in->stick_y, in->stick_prev_y, &x->tap_stick_y, &x->hold_stick_y);
    if (push) {   // the pushed axis as freshly tapped (on the ground) or freshly held (in the air), from a stick inside 20
        bool side = in->stick_x != 0;
        u8 *tp = side ? &x->tap_stick_x : &x->tap_stick_y, *hp = side ? &x->hold_stick_x : &x->hold_stick_y;
        *hp = 1;
        *tp = e->situation == SM_GROUND ? 1 : STICKBUFFER_TICS_MAX;
    }
}

// The canonical pad as an N64 controller (FRONTEND §3.2), integer math, by the port's layout and C-stick mode
// (SmInputOpts.layout / .cstick; research/ui/controls_plan.md §4.1; ssb64_layout_n64, ssb64_cstick_mode):
// - stick: -127..127 scaled to the N64 range, ±80 at full deflection (the game clamps to ±80;
//   ref: ftmain.c ftMainProcUpdateInterrupt), rounding toward zero;
// - both layouts: A, B, Start and the N64 C-buttons (an N64 pad's) pass through, X / Y jump (C-up), D-pad up taunts;
// - the GameCube layout (the default): L and R shield (the N64 Z), Z grabs as the N64 R (which adds A and Z to the held
//   buttons: tapped a grab, held a grab then the shield; claim ssb64.input.grab-macro);
// - the classic N64 layout: Z and L the N64 Z (the shield), R the N64 R (the grab), as the N64 pad has them;
// - the C-stick: C-BUTTONS (the N64 layout's default) makes its dominant axis past half (|c| >= 64, x on a tie) the
//   matching C-button, a diagonal one direction; SMASH (the GameCube layout's default) passes it on in cstick_x / _y for
//   the input stage's C-stick smash (input_latch, cstick_smash); OFF ignores it. (Until 2026-12 the C-buttons were the
//   app's local remap before the wire, settings' CStickMode; that remap's C-buttons mode is exactly this one.)
// Pure: the pad and the options in, InputRaw out; what needs the last tick (the C-stick's push) is the input stage's.
static void input_from_pad(const SmPad *p, const SmInputOpts *opts, InputRaw *out)
{
    memset(out, 0, sizeof *out);
    bool n64 = ssb64_layout_n64(opts);
    u8 cmode = ssb64_cstick_mode(opts);
    out->stick_x = (s16)(((s32)p->sx * 80) / 127);
    out->stick_y = (s16)(((s32)p->sy * 80) / 127);
    u32 b = 0, in = p->buttons;
    if (in & SM_PAD_A) b |= SM_BTN_A;
    if (in & SM_PAD_B) b |= SM_BTN_B;
    if (n64) {
        if (in & (SM_PAD_Z | SM_PAD_L)) b |= SM_BTN_Z;
        if (in & SM_PAD_R) b |= SM_BTN_R;
    } else {
        if (in & (SM_PAD_L | SM_PAD_R)) b |= SM_BTN_Z;
        if (in & SM_PAD_Z) b |= SM_BTN_R;
    }
    if (in & SM_PAD_START) b |= SM_BTN_START;
    if (in & (SM_PAD_CU | SM_PAD_X | SM_PAD_Y)) b |= SM_BTN_CU;
    if (in & SM_PAD_CD) b |= SM_BTN_CD;
    if (in & SM_PAD_CL) b |= SM_BTN_CL;
    if (in & SM_PAD_CR) b |= SM_BTN_CR;
    if (cmode == SM_CSTICK_CBUTTONS) {
        switch (cstick_dir(p->cx, p->cy)) {
        case SSB64_CDIR_RIGHT: b |= SM_BTN_CR; break;
        case SSB64_CDIR_LEFT: b |= SM_BTN_CL; break;
        case SSB64_CDIR_UP: b |= SM_BTN_CU; break;
        case SSB64_CDIR_DOWN: b |= SM_BTN_CD; break;
        default: break;
        }
    } else if (cmode == SM_CSTICK_SMASH) {
        out->cstick_x = p->cx;
        out->cstick_y = p->cy;
    }
    // D-pad up is the taunt: the N64 pad's L (ftCommonAppealCheckInterruptCommon reads button_mask_l),
    // which our GameCube mapping gives to the shield above
    if (in & SM_PAD_DU) b |= SM_BTN_DU | SM_BTN_L;
    if (in & SM_PAD_DD) b |= SM_BTN_DD;
    out->buttons = b;
}

// --- phases ----------------------------------------------------------------------------------

// ref: ftmain.c ftMainProcUpdateInterrupt: jostling between grounded fighters on one floor line
#define JOSTLE_VEL_X 6.75F
#define JOSTLE_VEL_Z 3.0F
static void jostle(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    Vec3 *j = &e->kin.ch[KIN_JOSTLE];
    j->x = j->z = 0.0F;
    if (e->situation != SM_GROUND || x->is_jostle_ignore) return;
    bool any = false, self_seen = false;
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *o = &w->entities[i];
        if (o->kind != SM_KIND_FIGHTER) continue;
        if (o == e) { self_seen = true; continue; }
        f32 d, reach;
        bool foreign = !entity_peer(o, e);
        if (foreign) {
            // another game's body (research/crossgame.md §1.6): its extent through the boundary, on the
            // same floor line of the stage
            XJostle J;
            if (!xg_jostle_other(w, e, o, &J) || J.floor != xg_line_key(w, e->game, e->coll.floor_line)) continue;
            d = (e->posture.pos.x + (ATTR(w, e, jostle_x) * (f32)e->posture.facing)) - (J.lo + J.hi) * 0.5F;
            reach = ATTR(w, e, jostle_width) + (J.hi - J.lo) * 0.5F;
        } else {
            if (ssb64_ext(o)->capture_partner >= 0) continue;
            if (o->situation != SM_GROUND || o->coll.floor_line != e->coll.floor_line) continue;
            d = (e->posture.pos.x + (ATTR(w, e, jostle_x) * (f32)e->posture.facing)) -
                (o->posture.pos.x + (ATTR(w, o, jostle_x) * (f32)o->posture.facing));
            reach = ATTR(w, e, jostle_width) + ATTR(w, o, jostle_width);
        }
        if (sm_absf(d) >= reach) continue;
        any = true;
        // Exactly on top of each other, list order decides: the earlier (lower port) goes left. The
        // tiebreak rule may swap the pair (both sides draw the same, so they still part).
        bool left = self_seen != (d == 0.0F && sm_tiebreak_swap(w, entity_index(w, e), i, SM_TIE_PUSH));
        if (d == 0.0F) j->x += JOSTLE_VEL_X * (left ? -1.0F : 1.0F);
        else j->x += JOSTLE_VEL_X * ((d < 0.0F) ? -1.0F : 1.0F);
        f32 dz = foreign ? 0.0F : e->posture.pos.z - o->posture.pos.z;   // (another game's depth: its own units)
        if (dz == 0.0F) {
            if (d == 0.0F) j->z += JOSTLE_VEL_Z * (left ? -1.0F : 1.0F);
            else j->z += JOSTLE_VEL_Z * ((d < 0.0F) ? 1.0F : -1.0F);
        } else {
            j->z += JOSTLE_VEL_Z * ((dz < 0.0F) ? -1.0F : 1.0F);
        }
    }
    if (!any && e->posture.pos.z != 0.0F) j->z = ((e->posture.pos.z < 0.0F) ? 1.0F : -1.0F) * JOSTLE_VEL_Z;
}

// ref: ftmain.c ftMainProcUpdateInterrupt
static void act(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    if (e->kind != SM_KIND_FIGHTER) return;
    if (!x->is_control_disable) {
        e->sm.frame++;
        input_latch(w, e);
    }
    if (x->tics_since_last_z < 65536) x->tics_since_last_z++;
    if (e->input.tap & SM_BTN_Z) x->tics_since_last_z = 0;
    if (e->fighter.hitlag != 0 && --e->fighter.hitlag == 0) x->is_knockback_paused = 0;

    x->is_events_forward = true;
    if (e->fighter.hitlag == 0) ssb64_play_anim_events(w, e);
    ssb64_hit_timers(e);
    ssb64_star_tick(w, e);        // fp->star_invincible_tics (ftMainProcUpdateInterrupt)
    ssb64_item_heal_tick(w, e);   // fp->damage_heal
    ssb64_hammer_tick(w, e);      // ftHammerUpdateStats
    ssb64_proc_passive(w, e);

    if (e->fighter.hitlag == 0) {
        const StateDef *d = entity_state(w, e);
        if (d && d->update) d->update(w, e);
        d = entity_state(w, e);    // update may have changed the status
        if (ssb64_act_cancel(w, e)) { /* (rule.act.*: a lag status left on a new input from the rule's frame) */ }
        else if (d && d->interrupt) d->interrupt(w, e);
        jostle(w, e);
    }
}

// ref: ftmain.c ftMainUpdateVelDamageGround
static void vel_damage_ground(Entity *e, f32 f)
{
    f32 *v = &e->kin.ch[KIN_KNOCKBACK_GROUND].x;
    if (*v < 0.0F) { *v += f; if (*v > 0.0F) *v = 0.0F; }
    else { *v -= f; if (*v < 0.0F) *v = 0.0F; }
}

f32 ssb64s_material_friction(const Entity *e);   // ssb64_states.c

// ref: ftmain.c ftMainProcPhysicsMap (integration part)
static void move_fighter(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    e->posture.pos_prev = e->posture.pos;
    if (e->fighter.hitlag == 0) {
        if (x->cliffcatch_wait != 0) x->cliffcatch_wait--;
        const StateDef *d = entity_state(w, e);
        if (d && d->physics) d->physics(w, e);
        // Knockback decays by 1.7 per frame along its direction in the air, and by the floor's
        // friction on the ground.
        Vec3 *vd = &e->kin.ch[KIN_KNOCKBACK];
        if (vd->x != 0.0F || vd->y != 0.0F) {
            if (e->situation != SM_GROUND) {
                f32 a = syUtilsArcTan2(vd->y, vd->x);
                f32 ox = vd->x, oy = vd->y;
                vd->x -= (1.7F * __cosf(a));
                vd->y -= (1.7F * __sinf(a));
                if (((vd->x * ox) < 0.0F) || ((vd->y * oy) < 0.0F)) vd->x = vd->y = 0.0F;
                e->kin.ch[KIN_KNOCKBACK_GROUND].x = 0.0F;
            } else {
                if (e->kin.ch[KIN_KNOCKBACK_GROUND].x == 0.0F) e->kin.ch[KIN_KNOCKBACK_GROUND].x = vd->x;
                vel_damage_ground(e, ssb64s_material_friction(e) * ATTR(w, e, traction) * 0.25F);
                vd->x = e->coll.floor_normal.y * e->kin.ch[KIN_KNOCKBACK_GROUND].x;
                vd->y = -e->coll.floor_normal.x * e->kin.ch[KIN_KNOCKBACK_GROUND].x;
            }
        }
        Vec3 va = e->kin.ch[KIN_SELF], dv = e->kin.ch[KIN_KNOCKBACK];
        e->posture.pos.x += va.x;
        e->posture.pos.y += va.y;
        e->posture.pos.z += va.z;
        e->posture.pos.x += dv.x;
        e->posture.pos.y += dv.y;
    }
    ssb64_proc_lagupdate(w, e);
    e->coll.pos_diff = v3_sub(e->posture.pos, e->posture.pos_prev);
    // a grounded fighter moves with its floor line this frame (mpCollisionGetSpeedLineID): a moving part's, a
    // runtime piece's (sm_piece.h), another game's moving floor by that game's rule (env_floor_carry); a static line
    // moves nothing, and nothing is added
    if (e->situation == SM_GROUND && e->coll.floor_line >= 0 && world_stage(w)) {
        Stage v = world_stage_view(w);
        s32 line = e->coll.floor_line;
        Vec2 sp;
        if (line < v.nlines && env_floor_carry(w, line, (Vec2){ e->posture.pos.x, e->posture.pos.y }, &sp)) {
            if (sp.x != 0.0F || sp.y != 0.0F) {
                e->posture.pos.x += sp.x;
                e->posture.pos.y += sp.y;
            }
        }
    }
    ssb64_dead_check(w, e);
}

// ref: ftparam.c ftParamKirbyTryMakeMapStarEffect: a star where Kirby newly touches a wall, the ceiling or the
// floor (the map collision box's width, centre, top and bottom). Cosmetic: only emits.
static void kirby_map_stars(World *w, Entity *e)
{
    u32 m = (e->coll.mask_prev ^ e->coll.mask_curr) & e->coll.mask_curr;
    const Diamond *d = &e->coll.diamond;
    Vec3 p = e->posture.pos;
    if (m & SM_COLL_LWALL) ssb64_fx_at(w, e, SSB64_EFX_KIRBY_STAR, v3(p.x + d->right, p.y + d->side_y, p.z), 0, 0.0F, 0);
    if (m & SM_COLL_RWALL) ssb64_fx_at(w, e, SSB64_EFX_KIRBY_STAR, v3(p.x - d->right, p.y + d->side_y, p.z), 0, 0.0F, 0);
    if (m & SM_COLL_CEIL) ssb64_fx_at(w, e, SSB64_EFX_KIRBY_STAR, v3(p.x, p.y + d->top, p.z), 0, 0.0F, 0);
    if (m & SM_COLL_FLOOR) ssb64_fx_at(w, e, SSB64_EFX_KIRBY_STAR, v3(p.x, p.y + d->bottom, p.z), 0, 0.0F, 0);
}

// ref: ftmain.c ftMainProcPhysicsMap (proc_map part)
static void collide_fighter(World *w, Entity *e)
{
    e->coll.mask_prev = e->coll.mask_curr;
    e->coll.mask_curr = 0;
    e->coll.mask_stat = 0;
    const StateDef *d = entity_state(w, e);
    if (d && d->map) d->map(w, e);
    if (ssb64_fx_live(w) && ssb64_char(w, e)->base.kind == 8) kirby_map_stars(w, e);   // nFTKindKirby
    if (e->fighter.hitlag == 0) ssb64_run_proc_accessory(w, e);
    ssb64_ext(e)->is_events_forward = false;
}

// The held half of a grab pair moves one pass after its holder (ftMainProcPhysicsMapCapture):
// the hit rules' Place runs it after every Collide.
static void move(World *w, Entity *e)
{
    if (e->kind == SM_KIND_FIGHTER && !ssb64_is_dependent(e)) move_fighter(w, e);
}

static void collide(World *w, Entity *e)
{
    if (e->kind == SM_KIND_FIGHTER && !ssb64_is_dependent(e)) collide_fighter(w, e);
    else if (e->kind == SM_KIND_ARTICLE) ssb64_weapon_main(w, e);   // wpProcessProcWeaponMain (pri 3)
}

void ssb64_physics_map(World *w, Entity *e)
{
    move_fighter(w, e);
    collide_fighter(w, e);
}

// --- trace export (probes/TRACE.md, same fields as probes/n64/ssb64_probe.c) ------------------

static void trace_fighter(const World *w, const Entity *e, FILE *o)
{
    const StateDef *d = entity_state(w, e);
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    const Vec3 *p = &e->posture.pos, *va = &e->kin.ch[KIN_SELF], *vg = &e->kin.ch[KIN_SELF_GROUND],
               *vd = &e->kin.ch[KIN_KNOCKBACK];
    fprintf(o, "{\"port\":%d,\"char\":%d,\"state\":%d,\"state_name\":\"%s\",\"state_frame\":%u,", e->fighter.port,
            ssb64_char(w, e)->base.kind, e->sm.id, d ? d->name : "", e->sm.frame);
    fprintf(o, "\"anim_frame\":%.9g,\"anim_rate\":%.9g,", x->anim_frame, x->anim_speed);
    fprintf(o, "\"pos\":[%.9g,%.9g,%.9g],\"facing\":%d,\"ground\":%s,", p->x, p->y, p->z, e->posture.facing,
            e->situation == SM_GROUND ? "true" : "false");
    fprintf(o, "\"vel\":{\"air\":[%.9g,%.9g,%.9g],\"damage_air\":[%.9g,%.9g,%.9g],\"ground\":[%.9g,%.9g,%.9g],"
               "\"damage_ground\":%.9g,\"jostle\":[%.9g,%.9g]},",
            va->x, va->y, va->z, vd->x, vd->y, vd->z, vg->x, vg->y, vg->z, e->kin.ch[KIN_KNOCKBACK_GROUND].x,
            e->kin.ch[KIN_JOSTLE].x, e->kin.ch[KIN_JOSTLE].z);
    fprintf(o, "\"jumps_used\":%d,\"percent\":%d,\"hitlag\":%d,\"hitstun\":%d,\"stick\":[%d,%d],", e->fighter.jumps_used,
            (int)e->fighter.percent, e->fighter.hitlag, e->fighter.hitstun, e->input.stick_x, e->input.stick_y);
    fprintf(o, "\"x\":{\"floor_line\":%d,\"fastfall\":%s}}", e->coll.floor_line, e->fighter.fastfall ? "true" : "false");
}

// The same record with the hit fields (probes/TRACE.md §2.1) before `x`.
void ssb64_trace_fighter_hits(const World *w, const Entity *e, FILE *o)
{
    const StateDef *d = entity_state(w, e);
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    const Vec3 *p = &e->posture.pos, *va = &e->kin.ch[KIN_SELF], *vg = &e->kin.ch[KIN_SELF_GROUND],
               *vd = &e->kin.ch[KIN_KNOCKBACK];
    fprintf(o, "{\"port\":%d,\"char\":%d,\"state\":%d,\"state_name\":\"%s\",\"state_frame\":%u,", e->fighter.port,
            ssb64_char(w, e)->base.kind, e->sm.id, d ? d->name : "", e->sm.frame);
    fprintf(o, "\"anim_frame\":%.9g,\"anim_rate\":%.9g,", x->anim_frame, x->anim_speed);
    fprintf(o, "\"pos\":[%.9g,%.9g,%.9g],\"facing\":%d,\"ground\":%s,", p->x, p->y, p->z, e->posture.facing,
            e->situation == SM_GROUND ? "true" : "false");
    fprintf(o, "\"vel\":{\"air\":[%.9g,%.9g,%.9g],\"damage_air\":[%.9g,%.9g,%.9g],\"ground\":[%.9g,%.9g,%.9g],"
               "\"damage_ground\":%.9g,\"jostle\":[%.9g,%.9g]},",
            va->x, va->y, va->z, vd->x, vd->y, vd->z, vg->x, vg->y, vg->z, e->kin.ch[KIN_KNOCKBACK_GROUND].x,
            e->kin.ch[KIN_JOSTLE].x, e->kin.ch[KIN_JOSTLE].z);
    // the controller's button bits as the game holds them (include/PR/os_cont.h)
    u32 h = e->input.hold, b = 0;
    if (h & SM_BTN_A) b |= 0x8000;
    if (h & SM_BTN_B) b |= 0x4000;
    if (h & SM_BTN_Z) b |= 0x2000;
    if (h & SM_BTN_START) b |= 0x1000;
    if (h & SM_BTN_L) b |= 0x0020;
    if (h & SM_BTN_R) b |= 0x0010;
    if (h & SM_BTN_CU) b |= 0x0008;
    if (h & SM_BTN_CD) b |= 0x0004;
    if (h & SM_BTN_CL) b |= 0x0002;
    if (h & SM_BTN_CR) b |= 0x0001;
    fprintf(o, "\"jumps_used\":%d,\"percent\":%d,\"hitlag\":%d,\"hitstun\":%d,\"stick\":[%d,%d],\"buttons\":%u,",
            e->fighter.jumps_used, (int)e->fighter.percent, e->fighter.hitlag, x->is_hitstun ? e->fighter.hitstun : 0,
            e->input.stick_x, e->input.stick_y, b);
    const Diamond *dm = &e->coll.diamond;
    fprintf(o, "\"ecb\":{\"top\":%.9g,\"bottom\":%.9g,\"left\":%.9g,\"right\":%.9g},", dm->top, dm->bottom, dm->left, dm->right);
    ssb64_trace_hits(w, e, o);
    fprintf(o, "\"x\":{\"floor_line\":%d,\"fastfall\":%s}}", e->coll.floor_line, e->fighter.fastfall ? "true" : "false");
}

static Entity *spawn_hook(World *w, CharId chr, s32 port, Vec3 pos, s32 facing);
static void respawn_hook(World *w, Entity *e, Vec3 pos, s32 facing);
static bool reviving_hook(const World *w, const Entity *e);
static bool ko_hook(const World *w, const Entity *e);

extern const SplitRules kSSB64SplitRules;   // (its split file)
// GameModule.results_cancel: the taunt (Appeal) left for Wait through ftCommonWaitSetStatus, its voice, loops and effects cut.
static void results_cancel(World *w, Entity *e)
{
    if (e->kind != SM_KIND_FIGHTER || e->sm.id != SSB64_ST_APPEAL) return;
    ssb64_sfx_stop_all(w, e);
    if (ssb64_fx_live(w)) ssb64_fx_stop(w, e, SSB64_EFX_NONE);   // ftParamProcStopEffect
    ssb64s_wait_set(w, e);
}

// GameModule.results_silence: every sound the entity holds and its effects cut (the results handoff puts it away).
static void results_silence(World *w, Entity *e)
{
    ssb64_sfx_stop_all(w, e);
    if (ssb64_fx_live(w)) ssb64_fx_stop(w, e, SSB64_EFX_NONE);
}

// GameModule.start_lr: toward the nearest other player's start point (|dx|, the first of equals), right when it is level or
// there is none (ref: ssb64 src/sc/sccommon/scvsbattle.c:scVSBattleGetStartPlayerLR; no teams here).
static s32 start_lr(const World *w, Vec3 at, const Vec3 *rivals, s32 n)
{
    (void)w;
    f32 best = 65536.0F, dx = 0.0F;
    for (s32 i = 0; i < n; i++) {
        f32 d = rivals[i].x - at.x, a = d < 0.0F ? -d : d;
        if (best > a) best = a, dx = d;
    }
    return dx >= 0.0F ? 1 : -1;
}

const GameModule kSSB64Game = {
    .name = "ssb64",
    .id = SM_GAME_SSB64,
    .state_def = ssb64_state_def,
    .unit_scale = 1.0F / 30.0F,
    .env = SSB64_ENV_RULES,
    .act = act,
    .stage_step = ssb64_stage_step,   // the moving collision, then the item appear actor
    .move = move,
    .collide = collide,
    .script_op = script_op,
    .script_flow = script_flow,
    .entity_state_def = ssb64_entity_state_def,
    .hit = &kSSB64HitRules,
    .article = &kSSB64ArticleRules,
    .xg = &kSSB64XgRules,
    .split = &kSSB64SplitRules,   // split matches (sm_split.h)
    .trace_fighter = trace_fighter,
    .input_from_pad = input_from_pad,
    .spawn = spawn_hook,
    .entry = ssb64_entry_begin,   // the match-start entrance (ssb64_entry.c)
    .respawn = respawn_hook,
    .start_lr = start_lr,
    .reviving = reviving_hook,
    .ko = ko_hook,
    .ko_predict = ssb64_ko_predict,
    .char_save = char_save,
    .char_free = char_free,
    .results_cancel = results_cancel,
    .results_silence = results_silence,
};

// --- spawning --------------------------------------------------------------------------------

// A cleared fighter entity set up as `chr` for `port` at pos, grounded, in Wait.
static void fighter_init(World *w, Entity *e, CharId chr, s32 port, Vec3 pos, s32 facing)
{
    e->fighter.chr = chr;
    e->fighter.port = port;
    e->posture.pos = e->posture.pos_prev = pos;
    e->posture.facing = facing;
    SSB64Ext *x = ssb64_ext(e);
    x->tap_stick_x = x->tap_stick_y = x->hold_stick_x = x->hold_stick_y = STICKBUFFER_TICS_MAX;
    x->tics_since_last_z = 65536;
    x->item = SM_NO_ENTITY;
    if (ssb64_char(w, e)->attr_metal && sm_entity_loadout(w, e) == 0xFF)   // Metal Mario 30, Giant DK 48 (ref: decomp ftmanager.c)
        x->knockback_resist_passive = ssb64_char(w, e)->base.kind == 2 ? 48.0F : 30.0F;
    DataPtr a = ssb64_attr(w, e);
    e->posture.scale = FTAttributes_size(a);   // the root joint's scale (ref: ftmanager.c ftManagerInitFighter)
    e->coll.diamond.top = FTAttributes_map_coll_top(a);
    e->coll.diamond.bottom = FTAttributes_map_coll_bottom(a);
    e->coll.diamond.side_y = FTAttributes_map_coll_center(a);
    e->coll.diamond.right = FTAttributes_map_coll_width(a);
    e->coll.diamond.left = -FTAttributes_map_coll_width(a);
    e->coll.diamond_prev = e->coll.diamond;
    e->coll.cliffcatch.x = FTAttributes_cliffcatch_coll_x(a);
    e->coll.cliffcatch.y = FTAttributes_cliffcatch_coll_y(a);
    e->situation = SM_GROUND;
    ssb64_skel_init(&ssb64_char(w, e)->skel, &x->tree, e->pose.bone);
    ssb64_hit_init(w, e);
    ssb64_set_status(w, e, SSB64_ST_WAIT, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
}

Entity *ssb64_spawn_fighter(World *w, CharId chr, s32 port, Vec3 pos, s32 facing)
{
    const CharData *cd = world_char(w, chr);
    if (!cd || cd->game != SM_GAME_SSB64) return NULL;
    Entity *e = world_spawn(w, SM_KIND_FIGHTER, &kSSB64Game);
    if (!e) return NULL;
    fighter_init(w, e, chr, port, pos, facing);
    return e;
}

// Onto the floor below the position, grounded in Wait; with no floor below, airborne in Fall.
static void place_on_floor(World *w, Entity *e)
{
    f32 d;
    Vec2 p = { e->posture.pos.x, e->posture.pos.y };
    s32 line = env_floor_below(w, p, &d);
    if (line >= 0) {
        e->posture.pos.y += d;
        e->posture.pos_prev = e->posture.pos;
        Vec2 n = { 0.0F, 1.0F };
        u32 flags = 0;
        env_floor_project(w, line, (Vec2){ e->posture.pos.x, e->posture.pos.y }, NULL, &n, &flags);
        e->coll.floor_line = line;
        e->coll.floor_normal = n;
        e->coll.floor_flags = flags;
    } else {
        e->situation = SM_AIR;
        ssb64_set_status(w, e, SSB64_ST_FALL, 0.0F, 1.0F, SSB64_PRESERVE_NONE);
    }
}

// GameModule.spawn / respawn: the generic match flow (sim_start_match, the stock rules).
static Entity *spawn_hook(World *w, CharId chr, s32 port, Vec3 pos, s32 facing)
{
    Entity *e = ssb64_spawn_fighter(w, chr, port, pos, facing);
    if (e) place_on_floor(w, e);
    return e;
}

// The stock rules and SSB64's own KO flow (ref: ftcommondead.c, ftcommonrebirth.c). The game's
// blast-zone check (ssb64_dead_check, in the move phase) takes the fighter into Dead*; after 45
// ticks it comes back on the revival platform (RebirthDown, RebirthStand, RebirthWait) and leaves
// it by input or when the platform's time runs out. The stock rules count the KO once: ko_hook
// hands them a Dead* fighter they haven't counted, wherever it is; respawn_hook marks it counted
// instead of respawning (and KOs it first if the game's check hasn't); reviving_hook keeps them
// off it until it leaves the platform. The stock count and the last stock are the rules' own
// (divergence ssb64.rules.stock-flow).
static bool is_dead(const Entity *e) { return e->sm.id >= SSB64_ST_DEADDOWN && e->sm.id <= SSB64_ST_DEADUPFALL; }
static bool is_revival(const Entity *e)
{
    return is_dead(e) || (e->sm.id >= SSB64_ST_REBIRTHDOWN && e->sm.id <= SSB64_ST_REBIRTHWAIT);
}

static bool ko_hook(const World *w, const Entity *e)
{
    (void)w;
    return is_dead(e) && !((const SSB64Ext *)e->game_ext)->ko_counted;
}

static bool reviving_hook(const World *w, const Entity *e)
{
    (void)w;
    return is_revival(e) && ((const SSB64Ext *)e->game_ext)->ko_counted;
}

// pos and facing are ignored: the revival platform's place is the stage's (rebirth_down_set).
static void respawn_hook(World *w, Entity *e, Vec3 pos, s32 facing)
{
    (void)pos, (void)facing;
    if (!is_revival(e)) ssb64_dead_enter(w, e);   // outside the rules' lines, not KO'd by the game's
    ssb64_ext(e)->ko_counted = 1;
}
