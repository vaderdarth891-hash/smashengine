// ssb64_game.h — the SSB64 game module: rules, common states and character data (ARCHITECTURE §1, §4).
//
// Behaviour is reimplemented from the decomp as a specification; functions cite the decomp
// function they follow with `// ref:`. State and field names follow SSB64 where that helps
// comparing traces, but the structure is the core's.
#pragma once
#include "sm_pack.h"
#include "sm_sim.h"
#include "ssb64_common.h"
#include "gen/ssb64_tables.h"
#include "ssb64_skel.h"
#include "ssb64_script.h"
#include "ssb64_tune.h"

extern const GameModule kSSB64Game;

// --- the player's input options (SmInputOpts, research/ui/controls_plan.md §4.1) ----------------
// The layout a port's SSB64 fighter reads its canonical pad with: true for the classic N64 one (the canonical L and Z the
// N64 Z, the shield; R the N64 R, the grab macro; the C-stick the C-buttons), false for the GameCube one, the default
// (L and R the shield, Z the N64 R; the C-stick directional smash). NULL options are the defaults.
static inline bool ssb64_layout_n64(const SmInputOpts *o) { return o && o->layout == SM_LAYOUT_N64; }
// What the C-stick does, resolved: SM_CSTICK_SMASH (directional smash attacks), SM_CSTICK_CBUTTONS or SM_CSTICK_OFF. The
// game's own (0) and the modes SSB64 doesn't have follow the layout: smash on the GameCube one, C-buttons on the N64 one.
static inline u8 ssb64_cstick_mode(const SmInputOpts *o)
{
    u8 c = o ? o->cstick : (u8)SM_CSTICK_DEFAULT;
    if (c == SM_CSTICK_SMASH || c == SM_CSTICK_CBUTTONS || c == SM_CSTICK_OFF) return c;
    return ssb64_layout_n64(o) ? (u8)SM_CSTICK_CBUTTONS : (u8)SM_CSTICK_SMASH;
}

// --- characters ------------------------------------------------------------------------------
// One fighter's read-only data in a match (MatchAssets.chars). Everything is loaded at match
// setup (ssb64_match_add_char): attributes, and every motion's clip and script.
// Kirby's copied abilities' weapons (SSB64Char.kirby_attr): the WPAttributes of each, from the files of the fighter copied
enum { SSB64_KATTR_MARIO_FIREBALL, SSB64_KATTR_LUIGI_FIREBALL, SSB64_KATTR_FOX_BLASTER, SSB64_KATTR_SAMUS_CHARGESHOT,
       SSB64_KATTR_LINK_BOOMERANG, SSB64_KATTR_PIKACHU_JOLT_AIR, SSB64_KATTR_PIKACHU_JOLT_GROUND, SSB64_KATTR_NESS_PKFIRE,
       SSB64_KATTR_NESS_PKFIRE_ITEM,
       SSB64_KATTR_COUNT };
typedef struct SSB64Char {
    CharData base;                  // base.kind = nFTKind
    vaddr32 attr_metal;             // Mario: Metal Mario's FTAttributes; DK: Giant DK's (the loadout picks it)
    vaddr32 attr_poly;              // its Fighting Polygon's FTAttributes (loadout 0xA0 + difficulty)
    vaddr32 attr;                   // FTAttributes in the match's SSB64 arena (read via ssb64_attr)
    vaddr32 motion_base;            // the fighter's MainMotion file in the arena: a script event's / throw desc's tunable offset is from it
    const SSB64MotionDesc *motions; // generated table (static)
    s32 nmotions;
    ClipId *clips;                  // per motion, 0 = none
    ScriptId *scripts;              // per motion, 0 = none
    ClipId shield_clips[8];         // the shield's pose per stick octant (attr->shield_anim_joints), 0 = none
    s32 shield_nstreams;            // their streams: the joints from XRotN made with the fighter
    SSB64Skel skel;                 // skeleton and hurtbox descriptions (built from the arena)
    vaddr32 wp_attr;                // the kind's weapon's WPAttributes (ssb64_weapon.c), 0 = none
    vaddr32 special_coll;           // its reflector / absorber FTSpecialColl, 0 = none
    vaddr32 wp_attr2;               // a second weapon's WPAttributes (ssb64_ft_tmpl.c), 0 = none
    vaddr32 absorb_coll;            // its absorber's FTSpecialColl (Ness's PSI Magnet), 0 = none
    vaddr32 capture_offsets;        // its command grab's per-victim-kind hold offsets (Vec2h[nFTKind]), 0 = none:
                                    // Captain Falcon's llCaptainMainMotionSpecialHiVec2h
    vaddr32 wp_attr3, wp_attr4;     // more weapons' WPAttributes (Pikachu's Thunder head and trail), 0 = none
    vaddr32 kirby_attr[SSB64_KATTR_COUNT];   // Kirby: the weapons of the abilities he can copy (SSB64_KATTR_*), 0 = none
    s32 row;                        // the nFTKind whose rows of the per-kind tables it takes (the thrown statuses
                                    // by victim, the thrown scripts by thrower): its kind; 
} SSB64Char;

static inline const SSB64Char *ssb64_char(const World *w, const Entity *e) { return (const SSB64Char *)entity_char(w, e); }
// 1P GAME's enemy teams (ladder.h): the slot's loadout byte is 0xE0 + d (Yoshi Team) or 0xD0 + d (Kirby Team), d the
// original's difficulty 0..4. Team attack is on, as the original.
static inline bool ssb64_1p_team(const World *w, const Entity *e)
{
    const u8 l = sm_entity_loadout(w, e) & 0xF0;
    return l == 0xE0 || l == 0xD0 || l == 0xA0;
}
// 1P GAME's sides with team attack off (loadout 0xC0: you and your allies; 0xB0: the Mario Bros.)
static inline bool ssb64_friends(const World *w, const Entity *a, const Entity *b)
{
    if (a == b || a->kind != SM_KIND_FIGHTER || b->kind != SM_KIND_FIGHTER) return false;
    const u8 l = sm_entity_loadout(w, a) & 0xF0;
    return (l == 0xC0 || l == 0xB0) && (sm_entity_loadout(w, b) & 0xF0) == l;
}
// The knockback multiplier of the original's 1P handicaps (ref: decomp sc1pgame.c stage table, dFTCommonDataHandicapTable),
// relative to the normal handicap 9 (attack 1.09, defence 0.9174312).
static inline f32 ssb64_1p_kb_mul(const World *w, const Entity *vic, const Entity *atk)
{
    static const f32 kAtk[3][5] = { { 0.5F, 0.55F, 0.6F, 0.65F, 0.7F }, { 0.75F, 0.8F, 0.85F, 0.9F, 0.95F }, { 0.65F, 0.7F, 0.74F, 0.77F, 0.8F } };
    static const f32 kDef[3][5] = { { 5.0F, 4.0F, 3.3333333F, 2.8571429F, 2.5F }, { 1.8181818F, 1.6949153F, 1.5873016F, 1.4925373F, 1.4084507F },
                                    { 3.3333333F, 2.8571429F, 2.5F, 2.2222222F, 2.0F } };
    f32 m = 1.0F;
    if (ssb64_1p_team(w, vic)) {
        const u8 l = sm_entity_loadout(w, vic);
        m *= kDef[(l & 0xF0) == 0xD0 ? 1 : (l & 0xF0) == 0xA0 ? 2 : 0][(l & 15) % 5] / 0.9174312F;
    }
    if (atk && atk->kind == SM_KIND_FIGHTER && ssb64_1p_team(w, atk)) {
        const u8 l = sm_entity_loadout(w, atk);
        m *= kAtk[(l & 0xF0) == 0xD0 ? 1 : (l & 0xF0) == 0xA0 ? 2 : 0][(l & 15) % 5] / 1.09F;
    }
    return m;
}
// The fighter's FTAttributes (read through the generated accessors).
static inline DataPtr ssb64_attr(const World *w, const Entity *e)
{
    const SSB64Char *c = ssb64_char(w, e);
    const bool metal = c->attr_metal && sm_entity_loadout(w, e) == 0xFF;   // SSB64_LOADOUT_METAL
    DataPtr base = data_ptr(world_data(w, SM_GAME_SSB64), metal ? c->attr_metal : c->attr_poly && (sm_entity_loadout(w, e) & 0xF0) == 0xA0 ? c->attr_poly : c->attr);
    const SmPack *pk = sim_ofc(w)->pack;
    // lab mode: a patched copy while a commit or the match's pack names attributes (ssb64_tune.h), else the data itself
    return (w->params.n || (pk && pk->n)) ? ssb64_attr_patched(w, e, base) : base;
}

// --- match setup (sm_assets.h) ------------------------------------------------------------------
// The ROM must be open (ssb64_rom_open). begin registers the module and starts a fresh data
// arena; add_char/set_stage load into it; end hands the arena to the assets. Loading happens
// here only: nothing in the sim loads.
void ssb64_match_begin(MatchAssets *a);
// Returns the CharId, or -1 for kinds whose tables aren't generated.
s32 ssb64_match_add_char(MatchAssets *a, s32 fkind);
int ssb64_match_set_stage(MatchAssets *a, int gkind, char *err, size_t errlen);
void ssb64_match_end(MatchAssets *a);

// --- per-fighter runtime state (in Entity.game_ext) ------------------------------------------
enum { SSB64_ANIM_CHANGED, SSB64_ANIM_RUNNING, SSB64_ANIM_DONE };

typedef struct SSB64Ext {
    // animation (ref: ftanim.c ftAnimParseDObjFigatree timing, see ssb64_game.c anim_step)
    u8 anim_phase;
    u8 cstick_dir;                  // the C-stick's direction on the last latched tick (the C-stick smash: ssb64_game.c
                                    // input_latch; SSB64_CDIR_*)
    u8 _pad0[2];                    // explicit padding: always zero (sm_entity.h)
    f32 anim_frame;                 // what the game reports as the fighter's animation frame
    f32 anim_speed;
    f32 clip_time;                  // time used to evaluate tracks (loops wrap it)
    Vec3 transn;                    // TransN joint translation this frame (root motion source)
    f32 transn_rot_z;               // TransN joint z rotation (ref: ftPhysicsGetAirVelTransN)
    Vec3 anim_vel;                  // TransN translation before this frame's update (fp->anim_vel)
    u32 anim_flags;                 // motion's FTAnimDesc word
    s32 motion_id;
    // input (ref: ftmain.c ftMainProcUpdateInterrupt)
    u8 tap_stick_x, tap_stick_y, hold_stick_x, hold_stick_y;
    s32 tics_since_last_z;
    // misc fighter flags
    bool is_special_interrupt;
    bool is_control_disable;
    bool is_events_forward;
    bool is_jostle_ignore;          // (ref: ftCommonCliffCommon2InitStatusVars) read by jostling, with the hit aspect
    s32 cliffcatch_wait;            // ledge regrab lockout (ref: fp->cliffcatch_wait)
    // skeleton (ssb64_skel.h): the joint tree and each joint's world matrix (Place)
    SSB64Tree tree;
    Mat43 world[SSB64_JOINTS];
    // Hits, grabs and throws: SSB64's own fields around the core's Entity.hit (which holds the
    // attack colls as hitboxes, the damage colls as hurtboxes, the fighter-wide hit status as
    // body.state, the timed one as body.timed, shield health and the stale queue).
    // ref: src/ft/fttypes.h FTStruct
    s32 motion_attack_id;           // staleness identity of the current motion ...
    u32 motion_count;               // ... and its instance (the match-wide counter, SSB64World)
    u8 is_hitstun, is_knockback_paused, is_catchstatus, is_catch_or_capture;
    u8 is_hitstatus_nodamage, is_damage_coll_modify, catch_mask, capture_immune_mask;
    u8 is_shield_catch, is_damage_resist, is_goto_attack100, is_cliff_hold;
    s8 catch_partner, capture_partner, throw_partner, search;   // entity indices, -1 = none
    // Per-status callbacks the game keeps as function pointers (SSB64_PROC_*), reset by every
    // status change (ref: ftMainSetStatus).
    u8 proc_lagupdate, proc_lagstart, proc_lagend, proc_passive;
    u8 proc_catch, proc_capture, proc_hit, proc_shield;
    u8 proc_damage, proc_status, damage_kind;
    u8 ko_counted;                  // the stock rules have counted this KO (GameModule.respawn/reviving)
    u8 proc_accessory;              // SSB64_PROC_ACCESSORY_* (fp->proc_accessory: after proc_map, and before a status
    u8 _pad_accessory[3];           // change between the update and the map: ssb64_run_proc_accessory)
    f32 shield_heal_wait;
    s32 shield_decay_wait;          // Guard's shield decay counter (status var in the game, kept here)
    // Accumulators: Detect (pass 1) fills them, Resolve (pass 0) consumes and clears them.
    // ref: ftMainProcParams
    s32 attack_damage, attack_shield_push, hit_lr;
    f32 attack_rebound, hitlag_mul;
    s32 shield_damage, shield_damage_total, shield_lr, shield_player;
    s32 damage_lag, damage_queue;
    f32 damage_knockback;
    s32 damage_angle, damage_element, damage_lr, damage_index, damage_joint, damage_player;
    // persistent damage state
    f32 damage_knockback_stack, knockback_resist_passive, knockback_resist_status, damage_mul;
    s32 damage_resist;
    s32 invincible_tics, intangible_tics;   // (mirror Entity.hit.body timers; the game's order)
    // grabs and throws
    f32 search_dist;
    vaddr32 throw_desc;             // FTThrowHitDesc in the arena (SetThrow)
    s32 throw_fkind, throw_port;
    // jabs (ref: ftcommonattack1.c)
    s32 attack1_status_id, attack1_input_count;
    f32 attack1_followup_frames;
    // shield: YRotN scale factor, from health (ref: ftCommonGuardUpdateShieldCollision)
    f32 shield_scale;
    s32 status_prev;                // the status before the last change
    u8 is_anim_joint;               // the shield animation drives the joints (FTAnimDesc.is_anim_joint)
    u8 is_ghost;                    // dead or respawning: skipped by hits and the KO check
    u8 thrown_script_id;            // sFTCommonThrownScriptID for the thrown status's proc_status
    u8 hitlag_set;                  // Resolve set this fighter's hitlag this tick
    s16 damage_event;               // Resolve: the hit log entry the reaction reports into, -1
    s8 breakout_lr, breakout_ud;    // mash direction (ref: ftCommonCaptureTrappedUpdateBreakoutVars)
    s32 breakout_wait;              // frames left of a stun (FuraFura) the fighter mashes out of
    // Reflect / absorb (ref: FTStruct is_reflect, is_absorb, reflect_lr, absorb_lr, reflect_damage,
    // special_coll): the volume is also the core's Hits.reflect (ssb64_weapon.c ssb64_reflector_on).
    u8 is_reflect, is_absorb;
    s8 reflect_lr, absorb_lr;       // Detect sets them, Resolve reads and clears them
    s32 reflect_damage;             // a weapon stronger than the reflector's damage_resist
    vaddr32 special_coll;           // the FTSpecialColl in use, 0 = none
    // Sound handles held (1 << SSB64_SLOT_*, ssb64_sound.h): p_voice, p_loop_sfx, p_sfx non-NULL.
    // Cosmetic: only which stop events the sim emits reads it.
    u8 sfx_slots;
    // The cross-game boundary (sm_xhit.h): what other games' victims decided for this fighter's hitboxes
    // this tick (Detect fills them, Resolve consumes and clears them).
    u8 xg_attack;                   // a hitbox of ours met another game's fighter (hit or shield)
    u8 _pad_item;
    u16 damage_heal;                // fp->damage_heal: points still to heal, one a frame (the Maxim Tomato, the Heart)
    EntityHandle item;              // fp->item_gobj: the item held (Link's bomb), SM_NO_ENTITY none
    u8 is_invisible;                // fp->is_invisible: the model isn't drawn (a fighter in Yoshi's egg; ftMainSetStatus clears it)
    u8 _pad_xg;
    s32 xg_hitlag;                  // the largest hitlag they gave us, as H (-1 none)
    s32 xg_victim_lag;              // xgame.hitlag LONGER: the longest attacker-game hitlag of the foreign
                                    // hits we took (0 none)
    // The match start's entrance (ssb64_entry.c; ref: ftcommonentry.c ftCommonEntryStatusVars and FTStruct.entry_pos)
    Vec3 entry_pos;                 // fp->entry_pos: the spawn point the Appear motion's TransN is added to
    s32 entry_start;                // the tick the fighter's Appear status begins (ifCommonEntryFocusThread's schedule)
    s32 entry_lr, entry_floor;      // status_vars.common.entry.lr / floor_line_id: the facing and floor line it returns to
    u8 entry_active, entry_rotate, entry_focus, _pad_entry;   // in the entrance / is_rotate / the schedule drawn for the match
    // The model parts (FTModelPartStatus; cosmetic, the renderer's ssb64_parts_layered). The renderer replays the current
    // motion's part events from its motion script; what a status kept from before (FTSTATUS_PRESERVE_MODELPART) is the
    // part state parts_carry_frame frames into motion parts_carry - 1 (0: none), then code's ftParamHideModelPartAll
    // (parts_hide_all). parts_dirty: the current status's script has run a part event (SSB64_SOP_PARTS).
    s16 parts_carry;
    u8 parts_dirty, parts_hide_all;
    f32 parts_carry_frame;
    f32 parts_frame0;               // the frame the current motion began at (frame_begin: its part events up to it have run)
    u16 hammer_tics;                // fp->hammer_tics: frames left on the held hammer (ftHammerUpdateStats)
    u16 star_tics;                  // fp->star_invincible_tics: the Starman's frames left (ftMainProcUpdateInterrupt)
    u8 star_invincible;             // fp->star_hitstatus == nGMHitStatusInvincible (the Starman's layer of ftParamGetBestHitStatusAll)
    u8 _pad_star[3];
} SSB64Ext;

// ref: ftParamHideModelPartAll / ftParamResetModelPartAll called from code (Yoshi's shield and roll)
void ssb64_parts_hide_all(Entity *e);
void ssb64_parts_reset_all(Entity *e);

// Per-status callbacks (the game's proc_* pointers). SSB64_PROC_NONE = NULL.
enum {
    SSB64_PROC_NONE,
    SSB64_PROC_DAMAGE_SDI,          // proc_lagupdate: ftCommonDamageCommonProcLagUpdate
    SSB64_PROC_DAMAGE_INVINCIBLE,   // proc_passive: ftCommonDamageCheckSetInvincible
    SSB64_PROC_DAMAGE_SETSTATUS,    // proc_passive: ftCommonDamageSetStatus (electric)
    SSB64_PROC_CATCH,               // proc_catch: ftCommonCatchProcCatch
    SSB64_PROC_CAPTURE,             // proc_capture: ftCommonCaptureProcCapture (common grab)
    SSB64_PROC_GUARD_SHIELD,        // proc_shield / lag hooks of the guard statuses
    SSB64_PROC_CATCH_PULL,
    SSB64_PROC_CLIFF_DAMAGE,        // proc_damage: ftCommonCliffCommonProcDamage (the ledge statuses)
    SSB64_PROC_CATCH_CAPTAIN,       // proc_catch: ftCaptainSpecialHiProcCatch (Falcon Dive)
    SSB64_PROC_CAPTURE_CAPTAIN,     // proc_capture: ftCommonCaptureCaptainProcCapture
    SSB64_PROC_DAMAGE_DONKEY_N,     // proc_damage: ftDonkeySpecialNProcDamage (the charge is lost)
    SSB64_PROC_DAMAGE_SAMUS_N,      // proc_damage: ftSamusSpecialNProcDamage
    SSB64_PROC_ACCESSORY_PIKACHU_N, // proc_accessory: ftPikachuSpecialNProcAccessory (Thunder Jolt)
    SSB64_PROC_ACCESSORY_MARIO_N,   // proc_accessory: ftMarioSpecialNProcAccessory (the Fireball; Luigi's too)
    SSB64_PROC_HIT_CAPTAIN_LW,      // proc_hit / proc_shield: ftCaptainSpecialLwProcHit (Falcon Kick slows)
    SSB64_PROC_DAMAGE_YOSHI_HI,     // proc_damage: ftYoshiSpecialHiProcDamage (the held egg is lost)
    SSB64_PROC_ACCESSORY_NESS_N,    // proc_accessory: ftNessSpecialNProcAccessory (PK Fire)
    SSB64_PROC_CATCH_YOSHI_N,       // proc_catch: ftYoshiSpecialNCatchProcCatch (Egg Lay's tongue, ground)
    SSB64_PROC_CATCH_YOSHI_AIR_N,   // proc_catch: ftYoshiSpecialAirNCatchProcCatch
    SSB64_PROC_CAPTURE_YOSHI,       // proc_capture: ftCommonCaptureYoshiProcCapture
    SSB64_PROC_DAMAGE_LINK_HI,      // proc_damage: ftLinkSpecialHiProcDamage (the spin attack's weapon goes)
    SSB64_PROC_PASSIVE_LINK_HI,     // proc_passive: ftLinkSpecialHiProcEffect (the weapon waits out hitlag)
    SSB64_PROC_CATCH_KIRBY_N,       // proc_catch: ftKirbySpecialNCatchProcCatch (Inhale, ground)
    SSB64_PROC_CATCH_KIRBY_AIR_N,   // proc_catch: ftKirbySpecialAirNCatchProcCatch
    SSB64_PROC_CAPTURE_KIRBY,       // proc_capture: ftCommonCaptureKirbyProcCapture
    SSB64_PROC_CATCH_KIRBY_YOSHI_N, // proc_catch: ftKirbyCopyYoshiSpecialNCatchProcCatch (Kirby's copied Egg Lay)
    SSB64_PROC_CATCH_KIRBY_YOSHI_AIR_N,
    SSB64_PROC_ACCESSORY_KIRBY,     // proc_accessory: a copied ability's weapon (ssb64_kirby_accessory)
    SSB64_PROC_HIT_KIRBY_STAR,      // proc_hit: ftCommonThrownCommonStarProcHit (the star falls once it has hit)
    SSB64_PROC_HIT_HARISEN,         // proc_hit: ftCommonHarisenSwingProcHit (every item swing: the fan swells on a hit)
    SSB64_PROC_ACCESSORY_LGUN,      // proc_accessory: ftCommonLGunShootProcAccessory (the Ray Gun's shot)
    SSB64_PROC_ACCESSORY_FFLOWER,   // proc_accessory: ftCommonFireFlowerShootProcAccessory (the Fire Flower's flames)
    SSB64_PROC_DAMAGE_HEAVYGET,     // proc_damage: ftCommonHeavyGetProcDamage (the heavy item drops)
};
// proc_status ids (the game's fp->proc_status, run inside ftMainSetStatus; ssb64_game.c run_proc_status)
enum { SSB64_PSTATUS_ATTACK11 = 1, SSB64_PSTATUS_ATTACKLW3, SSB64_PSTATUS_THROWN, SSB64_PSTATUS_ESCAPE,
       SSB64_PSTATUS_CAPTAIN_HI, SSB64_PSTATUS_CAPTAIN_LW,
       SSB64_PSTATUS_YOSHI_N, SSB64_PSTATUS_YOSHI_AIR_N, SSB64_PSTATUS_YOSHI_EGG,
       SSB64_PSTATUS_LINK_N, SSB64_PSTATUS_LINK_HI,
       SSB64_PSTATUS_KIRBY_STAR, SSB64_PSTATUS_KIRBY_COPYSTAR };         // ftCommonThrownKirbyStarProcStatus / ...CopyStar...

// ref: ftparam.c ftParamStopVoiceRunProcDamage: the status's proc_damage, run as a hit, a grab or
// a KO takes the fighter out of it (the ledge statuses let go of the ledge).
void ssb64_run_proc_damage(World *w, Entity *e);
// ref: ftmain.c: fp->proc_accessory, run after proc_map (no hitlag) and, by ftMainSetStatus, before a status change
// made while the frame's events are forward (between the update and the map)
void ssb64_run_proc_accessory(World *w, Entity *e);

// SSB64's fields in a damage HitEvent's game[] (trace export, probes/TRACE.md §2.1).
enum { SSB64_EV_KB_RAW, SSB64_EV_STATUS_BEFORE, SSB64_EV_STATUS_AFTER, SSB64_EV_PERCENT, SSB64_EV_ELEMENT,
       SSB64_EV_LR, SSB64_EV_GROUND, SSB64_EV_INDEX };   // a launch sets HitEvent.hitstun (>= 0)

// Oracle point "hit.contacts" (a harness serves the traced contacts on one victim for a tick).
#define SSB64_FEED_CONTACTS 16
typedef struct SSB64ContactFeed {
    u32 n;
    // SM_HEV_HIT/SHIELD/CLANK, and REFLECT/ABSORB by a weapon. A weapon's contact names it by its
    // trace id + 1 in `item` (attacker unused): the game looks it up in the World it steps.
    struct { u8 kind; s8 attacker, hitbox, other; s32 item; } c[SSB64_FEED_CONTACTS];
} SSB64ContactFeed;

// Match-wide SSB64 state (World.game_ext[SM_GAME_SSB64]).
typedef struct SSB64World {
    u32 motion_count;               // gFTManagerMotionCount (ref: ftParamGetMotionCount)
    u32 weapon_serial;              // weapons made this match (their trace ids, ssb64_weapon.h)
    u32 weapon_group;               // sWPManagerGroupID - 1 (wpManagerGetGroupID; the match starts it at 1)
    // the item appear actor (gITManagerAppearActor, ssb64_item.c)
    u32 item_wait;                  // spawn_wait
    u32 item_toggles;               // SCBattleState.item_toggles (bit k = nITKind k)
    u32 item_go;                    // the first tick it counts (a trace's Go; 0: after the countdown)
    u8 item_rate;                   // item_appearance_rate 1..5, 0 = no spawner
    u8 item_init;                   // set up (the first stage step)
    u8 item_bgm;                    // gMPCollisionBGMCurrent as the items set it: 0 the stage's, else SSB64_BGM_HAMMER / _STAR
} SSB64World;
_Static_assert(sizeof(SSB64World) <= sizeof(((World *)0)->game_ext[0]), "SSB64World too big");
static inline SSB64World *ssb64_world(World *w) { return (SSB64World *)w->game_ext[SM_GAME_SSB64]; }

// nGMHitStatus* (ref: src/gm/gmdef.h)
enum { SSB64_HITSTATUS_NONE, SSB64_HITSTATUS_NORMAL, SSB64_HITSTATUS_INVINCIBLE, SSB64_HITSTATUS_INTANGIBLE };

_Static_assert(sizeof(SSB64Ext) <= sizeof(((Entity *)0)->game_ext), "SSB64Ext too big for Entity.game_ext");
static inline SSB64Ext *ssb64_ext(Entity *e) { return (SSB64Ext *)e->game_ext; }

// SSB64 status ids (nFTCommonStatus*), as named in the decomp.
enum {
    SSB64_ST_DEADDOWN = 0, SSB64_ST_DEADLEFTRIGHT = 1, SSB64_ST_DEADUPSTAR = 2, SSB64_ST_DEADUPFALL = 3,
    SSB64_ST_ENTRY = 5,             // nFTCommonStatusEntry: the fighter waits unseen for its Appear status (ssb64_entry.c)
    SSB64_ST_REBIRTHDOWN = 7, SSB64_ST_REBIRTHSTAND = 8, SSB64_ST_REBIRTHWAIT = 9,
    SSB64_ST_WAIT = 10, SSB64_ST_WALKSLOW = 11, SSB64_ST_WALKMIDDLE = 12, SSB64_ST_WALKFAST = 13,
    SSB64_ST_DASH = 15, SSB64_ST_RUN = 16, SSB64_ST_RUNBRAKE = 17, SSB64_ST_TURN = 18, SSB64_ST_TURNRUN = 19,
    SSB64_ST_KNEEBEND = 20, SSB64_ST_GUARDKNEEBEND = 21, SSB64_ST_JUMPF = 22, SSB64_ST_JUMPB = 23,
    SSB64_ST_JUMPAERIALF = 24, SSB64_ST_JUMPAERIALB = 25, SSB64_ST_FALL = 26, SSB64_ST_FALLAERIAL = 27,
    SSB64_ST_SQUAT = 28, SSB64_ST_SQUATWAIT = 29, SSB64_ST_SQUATRV = 30, SSB64_ST_LANDINGLIGHT = 31,
    SSB64_ST_LANDINGHEAVY = 32, SSB64_ST_PASS = 33, SSB64_ST_GUARDPASS = 34, SSB64_ST_OTTOTTOWAIT = 35,
    SSB64_ST_OTTOTTO = 36,
    SSB64_ST_DAMAGEHI1 = 37, SSB64_ST_DAMAGEHI2 = 38, SSB64_ST_DAMAGEHI3 = 39, SSB64_ST_DAMAGEN1 = 40,
    SSB64_ST_DAMAGEN2 = 41, SSB64_ST_DAMAGEN3 = 42, SSB64_ST_DAMAGELW1 = 43, SSB64_ST_DAMAGELW2 = 44,
    SSB64_ST_DAMAGELW3 = 45, SSB64_ST_DAMAGEAIR1 = 46, SSB64_ST_DAMAGEAIR2 = 47, SSB64_ST_DAMAGEAIR3 = 48,
    SSB64_ST_DAMAGEE1 = 49, SSB64_ST_DAMAGEE2 = 50, SSB64_ST_DAMAGEFLYHI = 51, SSB64_ST_DAMAGEFLYN = 52,
    SSB64_ST_DAMAGEFLYLW = 53, SSB64_ST_DAMAGEFLYTOP = 54, SSB64_ST_DAMAGEFLYROLL = 55, SSB64_ST_WALLDAMAGE = 56,
    SSB64_ST_DAMAGEFALL = 57, SSB64_ST_FALLSPECIAL = 58, SSB64_ST_LANDINGFALLSPECIAL = 59,
    SSB64_ST_STOPCEIL = 66, SSB64_ST_DOWNBOUNCED = 67, SSB64_ST_DOWNBOUNCEU = 68, SSB64_ST_DOWNWAITD = 69,
    SSB64_ST_DOWNWAITU = 70, SSB64_ST_DOWNSTANDD = 71, SSB64_ST_DOWNSTANDU = 72, SSB64_ST_PASSIVESTANDF = 73,
    SSB64_ST_PASSIVESTANDB = 74, SSB64_ST_DOWNFORWARDD = 75, SSB64_ST_DOWNFORWARDU = 76, SSB64_ST_DOWNBACKD = 77,
    SSB64_ST_DOWNBACKU = 78, SSB64_ST_DOWNATTACKD = 79, SSB64_ST_DOWNATTACKU = 80, SSB64_ST_PASSIVE = 81,
    SSB64_ST_REBOUNDWAIT = 82, SSB64_ST_REBOUND = 83,
    SSB64_ST_CLIFFCATCH = 84, SSB64_ST_CLIFFWAIT = 85, SSB64_ST_CLIFFQUICK = 86, SSB64_ST_CLIFFCLIMBQUICK1 = 87,
    SSB64_ST_CLIFFCLIMBQUICK2 = 88, SSB64_ST_CLIFFSLOW = 89, SSB64_ST_CLIFFCLIMBSLOW1 = 90, SSB64_ST_CLIFFCLIMBSLOW2 = 91,
    SSB64_ST_CLIFFATTACKQUICK1 = 92, SSB64_ST_CLIFFATTACKQUICK2 = 93, SSB64_ST_CLIFFATTACKSLOW1 = 94,
    SSB64_ST_CLIFFATTACKSLOW2 = 95, SSB64_ST_CLIFFESCAPEQUICK1 = 96, SSB64_ST_CLIFFESCAPEQUICK2 = 97,
    SSB64_ST_CLIFFESCAPESLOW1 = 98, SSB64_ST_CLIFFESCAPESLOW2 = 99,
    SSB64_ST_GUARDON = 152, SSB64_ST_GUARD = 153, SSB64_ST_GUARDOFF = 154, SSB64_ST_GUARDSETOFF = 155,
    SSB64_ST_ESCAPEF = 156, SSB64_ST_ESCAPEB = 157, SSB64_ST_SHIELDBREAKFLY = 158, SSB64_ST_SHIELDBREAKFALL = 159,
    SSB64_ST_SHIELDBREAKDOWND = 160, SSB64_ST_SHIELDBREAKDOWNU = 161, SSB64_ST_SHIELDBREAKSTANDD = 162,
    SSB64_ST_SHIELDBREAKSTANDU = 163, SSB64_ST_FURAFURA = 164, SSB64_ST_FURASLEEP = 165,
    SSB64_ST_ATTACKAIRN = 209, SSB64_ST_ATTACKAIRF = 210, SSB64_ST_ATTACKAIRB = 211, SSB64_ST_ATTACKAIRHI = 212,
    SSB64_ST_ATTACKAIRLW = 213, SSB64_ST_LANDINGAIRN = 214, SSB64_ST_LANDINGAIRNULL = 219,
    SSB64_ST_CATCH = 166, SSB64_ST_CATCHPULL = 167, SSB64_ST_CATCHWAIT = 168, SSB64_ST_THROWF = 169,
    SSB64_ST_THROWB = 170, SSB64_ST_CAPTUREPULLED = 171, SSB64_ST_CAPTUREWAIT = 172, SSB64_ST_CAPTUREYOSHI = 177, SSB64_ST_YOSHIEGG = 178, SSB64_ST_CAPTURECAPTAIN = 179,
    SSB64_ST_SHOULDERED = 184, SSB64_ST_THROWNCOMMON = 186,
    SSB64_ST_APPEAL = 189, SSB64_ST_ATTACK11 = 190, SSB64_ST_ATTACK12 = 191, SSB64_ST_ATTACKDASH = 192,
    SSB64_ST_ATTACKS3HI = 193, SSB64_ST_ATTACKS3HIS = 194, SSB64_ST_ATTACKS3 = 195, SSB64_ST_ATTACKS3LWS = 196,
    SSB64_ST_ATTACKS3LW = 197, SSB64_ST_ATTACKHI3F = 198, SSB64_ST_ATTACKHI3 = 199, SSB64_ST_ATTACKHI3B = 200,
    SSB64_ST_ATTACKLW3 = 201, SSB64_ST_ATTACKS4HI = 202, SSB64_ST_ATTACKS4HIS = 203, SSB64_ST_ATTACKS4 = 204,
    SSB64_ST_ATTACKS4LWS = 205, SSB64_ST_ATTACKS4LW = 206, SSB64_ST_ATTACKHI4 = 207, SSB64_ST_ATTACKLW4 = 208,
    SSB64_ST_SPECIALSTART = 220,    // each fighter's own statuses start here (nFTCommonStatusSpecialStart)
    SSB64_ST_MARIO_ATTACK13 = 220,
    SSB64_ST_KIRBY_THROWF = 228,    // nFTKirbyStatusThrowF (Kirby's forward throw; his own statuses are above SPECIALSTART)
    SSB64_ST_COUNT = 221,
};

// sim_warn_once keys (sm_sim.h).
#define SSB64_WARN_STATUS (1u << 24)   // | status id

// ftMainSetStatus preserve flags (FTSTATUS_PRESERVE_*) we honour.
enum {
    SSB64_PRESERVE_NONE = 0, SSB64_PRESERVE_FASTFALL = 1 << 0, SSB64_PRESERVE_HIT = 1 << 1,
    SSB64_PRESERVE_HITSTATUS = 1 << 2, SSB64_PRESERVE_THROWPOINTER = 1 << 3, SSB64_PRESERVE_DAMAGEPLAYER = 1 << 4,
    SSB64_PRESERVE_SHUFFLETIME = 1 << 5,
    SSB64_PRESERVE_LOOPSFX = 1 << 6,   // (Kirby's and Ness's specials; none of ours pass it yet)
    // Cosmetic only (ssb64_effect.h SSB64_EV_STATUS): the status keeps the fighter's attached effects
    // (FTSTATUS_PRESERVE_EFFECT) / its colour animation (FTSTATUS_PRESERVE_COLANIM). Nothing in the sim reads them.
    SSB64_PRESERVE_EFFECT = 1 << 7,
    SSB64_PRESERVE_COLANIM = 1 << 8,
    // FTSTATUS_PRESERVE_MODELPART: the model and texture parts stay as the last status left them (cosmetic: the
    // SSB64Ext parts_* fields the renderer reads)
    SSB64_PRESERVE_MODELPART = 1 << 9,
};

// Enter a status: the core parts of ref: ftmain.c ftMainSetStatus (reset per-status state,
// load the motion's clip and scripts, play frame 0). Unknown statuses print once and hold.
void ssb64_set_status(World *w, Entity *e, s32 status, f32 frame_begin, f32 anim_speed, u32 preserve);
// ref: ftmain.c ftMainPlayAnimEventsAll: one animation step plus the gameplay script step.
void ssb64_play_anim_events(World *w, Entity *e);
// The common-state table (ssb64_states.c).
const StateDef *ssb64_state_def(s32 status);
// The state for a fighter: its own statuses (>= SSB64_ST_SPECIALSTART) by its kind.
const StateDef *ssb64_entity_state_def(const World *w, const Entity *e);
const StateDef *ssb64_special_state_def(s32 fkind, s32 status);
// The match start's entrance (ssb64_entry.c; sm_start.h): GameModule.entry, the Entry status (common, id 5) and a
// fighter's Appear statuses (its own table's AppearR / AppearL, Ness's and Captain Falcon's sequences).
void ssb64_entry_begin(World *w, Entity *e);
const StateDef *ssb64_entry_common_state(s32 status);
const StateDef *ssb64_entry_state(s32 fkind, s32 status);
// Kirby's hat: the model part joint 6 shows by default, for the ability he has copied (FTKirbyCopy.copy_modelpart_id; 0 none).
s32 ssb64_kirby_hat_part(const Entity *kirby);
void ssb64_kirby_give_copy(Entity *e, s32 kind);

// --- hits (ssb64_hit.c) ------------------------------------------------------------------------
extern const HitRules kSSB64HitRules;
// The cross-game boundary (sm_xhit.h; ssb64_hit.c).
extern const XgRules kSSB64XgRules;
// The knockback SSB64's victim code gives XHit x on `vic` at `percent_before` (its resolution's value: the
// damage event's game[SSB64_EV_KB_RAW] before crouch and armor), for one hit taken this tick.
f32 ssb64_xg_knockback(World *w, const Entity *vic, const XHit *x, f32 percent_before);
// A new fighter's hurtboxes, body and shield state (ref: ftManagerMakeFighter).
void ssb64_hit_init(World *w, Entity *e);
void ssb64_passive_init(World *w, Entity *e);   // ftManagerInitFighter's per-kind passive vars (spawn, rebirth)
// Status-change bookkeeping (ref: ftMainSetStatus): hitboxes, hit statuses, hurtbox changes,
// per-status callbacks, the staleness identity (move and instance) of the new motion.
void ssb64_hit_status_change(World *w, Entity *e, s32 status, s32 attack_id, u32 preserve);
// Hit-related script ops (hitboxes, hurtbox states and shapes, throws). True if handled.
bool ssb64_hit_script_op(World *w, Entity *e, u32 ev, const u32 *words, u32 off);   // off: the event's MainMotion offset (ssb64_tune.h)
// Trace export of the hit fields (probes/TRACE.md §2.1) and the tick's events.
void ssb64_trace_hits(const World *w, const Entity *e, FILE *o);
void ssb64_trace_events(const World *w, FILE *o);
void ssb64_trace_fighter_hits(const World *w, const Entity *e, FILE *o);
// The launch every hit and throw goes through (ref: ftcommondamage.c ftCommonDamageInitDamageVars).
void ssb64_damage_launch(World *w, Entity *e, s32 status_replace, s32 damage, f32 knockback, s32 angle, s32 lr,
                         s32 index, s32 element, s32 attacker, bool from_throw);
// Formulas (ref: ftparam.c).
f32 ssb64_knockback(const World *w, s32 percent, s32 recent, s32 damage, s32 kbw, s32 kbs, s32 kbb, f32 weight);
s32 ssb64_hitlag(const World *w, s32 damage, s32 status, f32 mul);
s32 ssb64_ko_predict(const World *w, const Entity *e);   // GameModule.ko_predict (ssb64_damage.c)
s32 ssb64_staled_damage(const World *w, const Entity *e, s32 damage, s32 attack_id, u32 motion_count);
// Timed hit statuses (ref: ftParamSetTimedHitStatusInvincible / Intangible).
// A fighter in a top KO (DeadUpStar, DeadUpFall: ssb64_damage.c), for drawing: its phase (0 the tick after the KO,
// 1 the flight, 2 gone), the phase's remaining wait and the KO point. false: not in one.
bool ssb64_dead_up_view(const Entity *e, s32 *phase, s32 *wait, Vec3 *ko_pos);
void ssb64_set_timed_invincible(Entity *e, s32 tics);
void ssb64_set_timed_intangible(Entity *e, s32 tics);
void ssb64_set_hitstatus_all(Entity *e, s32 hs);
void ssb64_set_hitstatus_part_all(Entity *e, s32 hs);
void ssb64_set_hitstatus_part(Entity *e, s32 joint, s32 hs);
void ssb64_place_joints(World *w, Entity *e);            // joint world matrices only
void ssb64_place(World *w, Entity *e);                   // joint matrices, hitbox/hurtbox/shield positions
void ssb64_physics_map(World *w, Entity *e);             // pass 4/3 of one fighter (ssb64_game.c)
// The act-out rules (rule.act.*, the rhythm fight's mode; ssb64_states.c): a lag status left on a new input from its rule's frame, through
// Wait's gates on the ground or Fall's in the air; with World.rules.turbo & 4 (Turbo-always) a common normal at any frame too. ssb64_act_window: would a new input leave e's status now; ssb64_act_cancel (the status
// pass, before the status's own interrupt): one did; ssb64_act_cancels: how many since the process began (statistics only).
bool ssb64_act_window(const World *w, const Entity *e);
bool ssb64_act_cancel(World *w, Entity *e);
u32 ssb64_act_cancels(void);
bool ssb64_is_dependent(const Entity *e);                // the held half of a grab pair
void ssb64_proc_catch(World *w, Entity *e);              // the grabber's proc_catch (ssb64_capture.c)
void ssb64_proc_capture(World *w, Entity *vic, Entity *holder);   // the holder's proc_capture on the victim
void ssb64_stale_push(Entity *attacker, const Entity *victim, s32 attack_id, u32 motion_count);
void ssb64_add_percent(Entity *e, s32 damage);          // ref: ftParamUpdateDamage
s32 ssb64_best_hitstatus(const Entity *e);
void ssb64_set_motion_id(World *w, Entity *e, s32 attack_id);
void ssb64_hit_timers(Entity *e);                        // timed hit statuses, pass 5
// Shared with the weapons (ssb64_weapon.c): the fighter side of detection.
f32 ssb64_stale_factor(const World *w, const Entity *e, s32 attack_id, u32 motion_count);   // ref: ftParamGetStale
s32 ssb64_captured_damage(Entity *vic, s32 damage);                        // ref: ftParamGetCapturedDamage
bool ssb64_take_damage(Entity *vic, s32 *damage);                          // ref: ftMainCheckGetUpdateDamage
void ssb64_set_rebound(Entity *atk, const Hitbox *hb, const Entity *vic);  // ref: ftMainSetHitRebound
void ssb64_joint_space(const Entity *e, s32 joint, Mat43 *inv, Vec3 *scale);
bool ssb64_hit_in_range(World *w, const Hitbox *hb, const Entity *vic);    // ref: gmCollisionCheck*InFighterRange
bool ssb64_hit_test_hurt(World *w, const Hitbox *hb, const Entity *vic, const Hurtbox *hu);
bool ssb64_hit_test_clank(const Hitbox *a, const Hitbox *b);               // ref: gmCollisionCheck*AttacksCollide
// The fighter's port as an entity index, -1 = none (a grab partner etc.).
// (another game's fighter held across games is the boundary's, not a partner: sm_xhit.h; and so is one of ours in a hold of the
// boundary's, the body on a split's other side, research/crossgame.md §18.12: its thrown statuses waited for a throw that never came,
// FUZZ-HNH's Donkey Kong carrying a Samus of the other half for ever)
static inline bool ssb64_in_xhold(const World *w, s8 idx)
{
    for (u32 k = 0; k < w->xholds.n && k < SM_XHOLDS; k++)
        if (w->xholds.h[k].held == idx || w->xholds.h[k].holder == idx) return true;
    return false;
}
static inline Entity *ssb64_partner(World *w, s8 idx)
{
    return idx >= 0 && w->entities[idx].game == SM_GAME_SSB64 && !(w->xholds.n && ssb64_in_xhold(w, idx)) ? &w->entities[idx] : NULL;
}
// The fighter held across games by grabber e (its catch_partner naming another game's fighter, or one of ours on a split's other side), else NULL.
static inline Entity *ssb64_xg_held(World *w, const Entity *e, s8 catch_partner)
{
    return catch_partner >= 0 && !entity_peer(&w->entities[catch_partner], e) ? &w->entities[catch_partner] : NULL;
}

// Attribute readers used by states.
#define ATTR(w, e, field) FTAttributes_##field(sm_param_on ? ssb64_attr_noted((w), (e), #field) : ssb64_attr((w), (e)))

// Spawn a fighter (a character of this match) at pos for `port`, in Wait.
Entity *ssb64_spawn_fighter(World *w, CharId chr, s32 port, Vec3 pos, s32 facing);
