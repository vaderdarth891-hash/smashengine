// ssb64_weapon.c — SSB64's weapons on the core's projectile interface (ssb64_weapon.h).
// Behaviour follows the decomp as a specification (`// ref:`): src/wp/wpmanager.c, wpmain.c,
// wpprocess.c, wpmap.c, and the fighter side of src/ft/ftmain.c (ftMainSearchHitWeapon and the
// ftMainUpdate*StatWeapon handlers) and src/gm/gmcollision.c (the shape tests).
#include "ssb64_weapon.h"

#include <stdio.h>
#include <string.h>

#include "ssb64_effect.h"
#include "ssb64_item.h"
#include "ssb64_math.h"
#include "ssb64_sound.h"
#include "ssb64_states.h"
#include "ssb64_tmpl.h"

#define WEAPON_STALE_DEFAULT 1.0F
#define WEAPON_REHIT_TIME_DEFAULT 16      // ref: wpdef.h
#define WEAPON_REFLECT_TIME_DEFAULT 100   // the reflected damage's cap
#define WEAPON_REFLECT_MUL_DEFAULT 1.8F   // US (JP 1.5)
#define WEAPON_REFLECT_ADD_DEFAULT 0.99F
#define WEAPON_HOP_ANGLE_DEFAULT F_CLC_DTOR32(135.0F)
#define WEAPON_PORT_DEFAULT 4             // GMCOMMON_PLAYERS_MAX: no owner
#define WEAPON_ATTACK_RECORDS 4           // GMATTACKREC_NUM_MAX
#define INTERACT_FIGHTER 1                // GMHITCOLLISION_FLAG_FIGHTER
#define INTERACT_WEAPON 2                 // GMHITCOLLISION_FLAG_WEAPON
#define INTERACT_ALL 7                    // GMHITCOLLISION_FLAG_ALL
enum { ATK_OFF, ATK_NEW, ATK_TRANSFER, ATK_INTERPOLATE };   // nGMAttackState*
// nGMHitType* (ref: src/gm/gmdef.h), as wpProcessSetHitInteractStats takes them
enum { HIT_DAMAGE, HIT_SHIELD, HIT_SHIELD_REHIT, HIT_REFLECT, HIT_ABSORB, HIT_ATTACK, HIT_DAMAGE_REHIT };

static const DataArena *arena(const World *w) { return world_data(w, SM_GAME_SSB64); }
static s32 sext(u32 v, int bits) { return (s32)(v << (32 - bits)) >> (32 - bits); }

// --- the kinds ------------------------------------------------------------------------------------

const SSB64WeaponDesc *ssb64_weapon_desc(s32 kind)
{
    switch (kind) {
    case SSB64_WP_FIREBALL: return &kSSB64WeaponFireball;
    case SSB64_WP_BLASTER: return &kSSB64WeaponBlaster;
    case SSB64_WP_CHARGESHOT: return &kSSB64WeaponChargeShot;
    case SSB64_WP_SAMUSBOMB: return &kSSB64WeaponSamusBomb;
    case SSB64_WP_THUNDERJOLTAIR: return &kSSB64WeaponThunderJoltAir;
    case SSB64_WP_THUNDERJOLTGROUND: return &kSSB64WeaponThunderJoltGround;
    case SSB64_WP_THUNDERHEAD: return &kSSB64WeaponThunderHead;
    case SSB64_WP_THUNDERTRAIL: return &kSSB64WeaponThunderTrail;
    case SSB64_WP_EGGTHROW: return &kSSB64WeaponEggThrow;
    case SSB64_WP_PKTHUNDERHEAD: return &kSSB64WeaponPKThunderHead;
    case SSB64_WP_PKFIRE: return &kSSB64WeaponPKFire;
    case SSB64_WP_ITEM_PKFIRE: return &kSSB64WeaponPKFirePillar;
    case SSB64_WP_ITEM_LINKBOMB: return ssb64_link_bomb_desc(0);
    case SSB64_WP_PKTHUNDERTRAIL: return &kSSB64WeaponPKThunderTrail;
    case SSB64_WP_YOSHISTAR: return &kSSB64WeaponYoshiStar;
    case SSB64_WP_BOOMERANG: return &kSSB64WeaponBoomerang;
    case SSB64_WP_SPINATTACK: return &kSSB64WeaponSpinAttack;
    case SSB64_WP_CUTTER: return &kSSB64WeaponCutter;
    default:
        if (ssb64_item_is_common(kind)) return ssb64_item_kind_desc(kind);   // the common items (ssb64_item.c)
        if (ssb64_item_weapon_desc(kind)) return ssb64_item_weapon_desc(kind);   // the items' weapons (the Star Rod's star)
        return ssb64_tmpl_weapon_desc(kind);   // the approximate specials' weapons
    }
}

const SSB64WeaponDesc *ssb64_weapon_desc_of(const Entity *wp)
{
    if (ssb64_cweapon(wp)->phase && wp->art.kind == SSB64_WP_SAMUSBOMB) return &kSSB64WeaponSamusBombExplode;
    if (ssb64_cweapon(wp)->phase && wp->art.kind == SSB64_WP_EGGTHROW) return &kSSB64WeaponEggBurst;
    if (wp->art.kind == SSB64_WP_ITEM_LINKBOMB) return ssb64_link_bomb_desc(ssb64_cweapon(wp)->phase);
    if (ssb64_item_is_common(wp->art.kind)) return ssb64_item_desc(wp);
    return ssb64_weapon_desc(wp->art.kind);
}

void ssb64_char_load_weapons(SSB64Char *c, s32 fkind)
{
    switch (fkind) {
    case 1:   // nFTKindFox: the blaster (gFTDataFoxSpecial1) and the reflector (gFTDataFoxMainMotion)
        c->wp_attr = ssb64_file_load(llFoxSpecial1FileID) + llFoxSpecial1BlasterWeaponAttributes;
        c->special_coll = ssb64_file_load(llFoxMainMotionFileID) + llFoxMainMotionLwReflectorFTSpecialColl;
        break;
    case 11:  // nFTKindNess: the PSI Magnet's absorber (gFTNessFileMainMotion)
        c->absorb_coll = ssb64_file_load(llNessMainMotionFileID) + llNessMainMotionLwAbsorbFTSpecialColl;
        c->wp_attr3 = ssb64_file_load(llNessMainFileID) + llNessMainPKThunderWeaponAttributes;   // PK Thunder's head and trail
        c->wp_attr4 = ssb64_file_load(llNessMainFileID) + llNessMainPKThunderTrailWeaponAttributes;
        ssb64_tmpl_load_weapons(c, fkind);
        break;
    case 9:   // nFTKindPikachu: Thunder Jolt's air and ground (gFTDataPikachuSpecial1), Thunder's head and trail
              // (gFTDataPikachuMain)
        c->wp_attr = ssb64_file_load(llPikachuSpecial1FileID) + llPikachuSpecial1ThunderJoltAirWeaponAttributes;
        c->wp_attr2 = ssb64_file_load(llPikachuSpecial1FileID) + llPikachuSpecial1ThunderJoltGroundWeaponAttributes;
        c->wp_attr3 = ssb64_file_load(llPikachuMainFileID) + llPikachuMainThunderHeadWeaponAttributes;
        c->wp_attr4 = ssb64_file_load(llPikachuMainFileID) + llPikachuMainThunderTrailWeaponAttributes;
        break;
    case 8:   // nFTKindKirby: the Final Cutter's shockwave (gFTDataKirbyMain)
        ssb64_kirby_load_weapons(c);
        break;
    case 7:   // nFTKindCaptain: Falcon Dive's hold offsets per victim kind (gFTDataCaptainMainMotion)
        c->capture_offsets = ssb64_file_load(llCaptainMainMotionFileID) + llCaptainMainMotionSpecialHiVec2h;
        ssb64_tmpl_load_weapons(c, fkind);
        break;
    default:
        ssb64_tmpl_load_weapons(c, fkind);
        break;
    }
}

// --- records (ref: wpprocess.c wpProcessSetHitInteractStats; the weapon's GMAttackRecords are
// hb[0].rec) -----------------------------------------------------------------------------------------

static HitRecord *records(Entity *wp) { return wp->hit.hb[0].rec; }

static void record_set(HitRecord *r, s32 type, u8 group)
{
    switch (type) {
    case HIT_DAMAGE: r->flags |= SM_REC_HURT; break;
    case HIT_SHIELD: r->flags |= SM_REC_SHIELD; break;
    case HIT_SHIELD_REHIT: r->flags |= SM_REC_SHIELD; r->rehit = WEAPON_REHIT_TIME_DEFAULT; break;
    case HIT_REFLECT: r->flags |= SM_REC_REFLECT; r->rehit = WEAPON_REHIT_TIME_DEFAULT; break;
    case HIT_ABSORB: r->flags |= SM_REC_ABSORB; break;
    case HIT_ATTACK:   // group_id = the other hitbox's group (7 = none)
        if (group == 7) r->flags &= (u8)~SM_REC_CLANK;
        else { r->flags |= SM_REC_CLANK; r->clank_group = group; }
        break;
    case HIT_DAMAGE_REHIT: r->flags |= SM_REC_HURT; r->rehit = WEAPON_REHIT_TIME_DEFAULT; break;
    default: break;
    }
}

// ref: wpProcessSetHitInteractStats (a full list overwrites slot 0)
static void record_one(Entity *wp, s8 victim, s32 type, u8 group)
{
    HitRecord *rec = records(wp);
    for (int i = 0; i < WEAPON_ATTACK_RECORDS; i++)
        if (rec[i].victim == victim) { record_set(&rec[i], type, group); return; }
    int i = 0;
    while (i < WEAPON_ATTACK_RECORDS && rec[i].victim >= 0) i++;
    if (i == WEAPON_ATTACK_RECORDS) i = 0;
    rec[i].victim = victim;
    record_set(&rec[i], type, group);
}

// ref: wpProcessUpdateHitInteractStats: a weapon in a group (group_id not 0: Pikachu's Thunder) records on every
// SSB64 weapon of the group
static void record_w(World *w, Entity *wp, s8 victim, s32 type, u8 group)
{
    u32 g = ssb64_cweapon(wp)->group_id;
    if (g == 0) {
        record_one(wp, victim, type, group);
        return;
    }
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *o = &w->entities[i];
        if (o->kind == SM_KIND_ARTICLE && o->game == SM_GAME_SSB64 && ssb64_cweapon(o)->group_id == g)
            record_one(o, victim, type, group);
    }
}
#define record(wp, victim, type, group) record_w(w, wp, victim, type, group)

u32 ssb64_weapon_group_id(World *w)
{
    SSB64World *sw = ssb64_world(w);
    u32 g = ++sw->weapon_group;   // sWPManagerGroupID starts at 1
    if (g == 0) g = ++sw->weapon_group;   // (0 is skipped)
    return g;
}

static const HitRecord *record_of(const Entity *wp, s8 victim)
{
    const HitRecord *rec = wp->hit.hb[0].rec;
    for (int i = 0; i < WEAPON_ATTACK_RECORDS; i++)
        if (rec[i].victim == victim) return &rec[i];
    return NULL;
}

// ref: wpmain.c wpMainClearAttackRecord
static void records_clear(Entity *wp)
{
    for (int i = 0; i < SM_HITBOXES; i++) hitbox_clear_records(&wp->hit.hb[i]);
}

// --- the weapon's hitboxes as core Hitboxes -------------------------------------------------------

s32 ssb64_weapon_damage(const Entity *wp)
{
    const SSB64Weapon *x = ssb64_cweapon(wp);
    if (wp->art.kind == SSB64_WP_ITEM_LINKBOMB) return ssb64_link_bomb_damage(wp);   // ref: itMainGetDamageOutput
    if (ssb64_item_is_common(wp->art.kind)) return ssb64_item_damage(wp);
    return (s32)((x->damage * x->stale) + 0.999F);   // ref: wpMainGetStaledDamage
}

static const u8 kHbState[] = { SM_HB_OFF, SM_HB_NEW, SM_HB_FIRST, SM_HB_SWEPT };

// The core Hitboxes mirror WPAttackColl (one per attack_pos), for detection, traces and drawing.
static void sync_hitboxes(Entity *wp)
{
    const SSB64Weapon *x = ssb64_cweapon(wp);
    u32 flags = SM_HBF_GROUND | SM_HBF_AIR | (x->can_reflect ? SM_HBF_REFLECTABLE : 0) |
                (x->can_absorb ? SM_HBF_ABSORBABLE : 0) | (x->can_setoff ? SM_HBF_CLANK : 0);
    for (s32 i = 0; i < 2; i++) {
        Hitbox *hb = &wp->hit.hb[i];
        hb->state = (i < x->attack_count && x->attack_state >= 0 && x->attack_state <= 3) ? kHbState[x->attack_state] : SM_HB_OFF;
        hb->shape = SM_SHAPE_SPHERE;
        hb->bone = -1;
        hb->offset = x->offsets[i];
        hb->radius = x->size;
        hb->damage = (f32)ssb64_weapon_damage(wp);
        hb->angle = (s16)x->angle;
        hb->element = (u8)x->element;
        hb->kbg = (f32)x->kbs;
        hb->bkb = (f32)x->kbb;
        hb->wkb = (f32)x->kbw;
        hb->shield_damage = (f32)x->shield_damage;
        hb->hitlag_mul = hb->sdi_mul = 1.0F;
        hb->flags = flags;
        hb->move = x->motion_attack_id;
        hb->instance = x->motion_count;
    }
}

// The shared flags (ssb64_weapon.h has the mapping).
static u32 art_flags(const SSB64Weapon *x, const SSB64WeaponDesc *d)
{
    u32 f = SM_ARTF_PROJECTILE;
    if (x->can_reflect) f |= SM_ARTF_REFLECTABLE;
    if (x->can_absorb) f |= SM_ARTF_ABSORBABLE;
    if (x->can_shield) f |= SM_ARTF_SHIELDABLE;
    if (x->can_hop) f |= SM_ARTF_SHIELD_BOUNCE;
    if (x->can_setoff && (x->interact_mask & INTERACT_FIGHTER)) f |= SM_ARTF_CLANK_FIGHTER;
    if (x->can_setoff && (x->interact_mask & INTERACT_WEAPON)) f |= SM_ARTF_CLANK_ARTICLE;
    if (d && d->pierce) f |= SM_ARTF_PIERCE;
    if (d && d->stage_end) f |= SM_ARTF_STAGE_END;
    return f;
}

// ref: wpprocess.c wpProcessUpdateHitOffsets: the offset scaled, turned about z, moved
static Vec3 hit_offset(const Entity *wp, Vec3 off)
{
    const SSB64Weapon *x = ssb64_cweapon(wp);
    off.x *= x->scale.x;
    off.y *= x->scale.y;
    f32 s = __sinf(x->rotate.z), c = __cosf(x->rotate.z);   // ref: syVectorRotate3D (SYVECTOR_AXIS_Z)
    Vec3 r = v3((off.x * c) - (off.y * s), (off.x * s) + (off.y * c), off.z);
    return v3_add(r, wp->posture.pos);
}

static Vec3 hit_pos(const Entity *wp, s32 i)
{
    Vec3 off = ssb64_cweapon(wp)->offsets[i];
    if ((off.x == 0.0F) && (off.y == 0.0F) && (off.z == 0.0F)) return v3_add(off, wp->posture.pos);
    return hit_offset(wp, off);
}

// ref: wpprocess.c wpProcessUpdateHitPositions. The state is the collection's: a second hitbox
// sees the first one's step (a New collection's second hitbox takes the Transfer branch).
static void update_hit_positions(Entity *wp);
void ssb64_weapon_update_hit_positions(Entity *wp) { update_hit_positions(wp); }
static void update_hit_positions(Entity *wp)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    for (s32 i = 0; i < x->attack_count && i < 2; i++) {
        Hitbox *hb = &wp->hit.hb[i];
        switch (x->attack_state) {
        case ATK_NEW:
            hb->pos = hit_pos(wp, i);
            x->attack_state = ATK_TRANSFER;
            break;
        case ATK_TRANSFER:
            x->attack_state = ATK_INTERPOLATE;
            // fallthrough
        case ATK_INTERPOLATE:
            hb->pos_prev = hb->pos;
            hb->pos = hit_pos(wp, i);
            break;
        default:
            break;
        }
    }
    sync_hitboxes(wp);
}

// ref: itmain.c itMainRefreshAttackColl: a fresh attack (the records cleared, the sweep restarted)
void ssb64_weapon_refresh_attack(Entity *wp)
{
    records_clear(wp);
    ssb64_weapon(wp)->attack_state = ATK_NEW;
    update_hit_positions(wp);
}

// The shared flags and hitboxes again after a change to its attack's properties.
static u32 art_flags(const SSB64Weapon *x, const SSB64WeaponDesc *d);
static void item_attack_init(SSB64Weapon *x, DataPtr a);
// ref: itManagerMakeItem (a common item: no owner, ITEM_FLAG_PARENT_DEFAULT or, with `parent`, ITEM_FLAG_PARENT_ITEM and
// ITEM_FLAG_COLLPROJECT): the item's serial, its attack (off) and damage collisions, its diamond, at `pos` in the air. The
// kind's own fields are the caller's (ssb64_item.c).
Entity *ssb64_weapon_make_item(World *w, s32 kind, vaddr32 attr, Vec3 pos, const Entity *parent)
{
    SSB64World *sw = ssb64_world(w);
    u32 id = sw->weapon_serial++;   // the probe numbers the common items with the weapons
    if (!attr || !ssb64_weapon_desc(kind)) return NULL;
    Entity *e = article_spawn(w, &kSSB64Game, NULL, kind, id, SM_ARTF_PROJECTILE);
    if (!e) return NULL;
    SSB64Weapon *x = ssb64_weapon(e);
    DataPtr a = data_ptr(arena(w), attr);
    x->attr = attr;
    x->player = WEAPON_PORT_DEFAULT;   // itMainResetPlayerVars
    x->owner_none = 1;
    x->stale = 1.0F;
    x->motion_attack_id = 0;   // nFTMotionAttackIDNone
    x->motion_count = sw->motion_count;   // ftParamGetMotionCount: the count it returns is used up
    sw->motion_count = (sw->motion_count + 1u) & 0xFFFFu;
    if (sw->motion_count == 0) sw->motion_count = 1;
    x->attack_state = ATK_OFF;
    e->kin.ch[KIN_SELF] = v3(0.0F, 0.0F, 0.0F);
    x->vel_ground = 0.0F;
    x->damage_by = -1;
    item_attack_init(x, a);
    x->interact_mask = INTERACT_ALL;
    records_clear(e);
    x->absorb_by = -1;
    x->scale = v3(1.0F, 1.0F, 1.0F);
    Diamond dm = { (f32)ITAttributes_map_coll_top(a), (f32)ITAttributes_map_coll_bottom(a), (f32)ITAttributes_map_coll_center(a),
                   -(f32)ITAttributes_map_coll_width(a), (f32)ITAttributes_map_coll_width(a) };
    e->art.flags = art_flags(x, ssb64_weapon_desc(kind));
    e->posture.facing = +1;
    e->posture.pos = e->posture.pos_prev = pos;
    e->coll.diamond = e->coll.diamond_prev = dm;
    e->coll.floor_line = -1;
    if (parent) ssb64_weapon_coll_project(w, e, parent);   // mpCommonRunItemCollisionDefault from the parent item
    e->posture.pos_prev = e->posture.pos;
    e->situation = SM_AIR;
    update_hit_positions(e);
    if (parent) e->posture.pos_prev = parent->posture.pos;
    return e;
}

void ssb64_weapon_sync(Entity *wp)
{
    wp->art.flags = art_flags(ssb64_cweapon(wp), ssb64_weapon_desc_of(wp));
    sync_hitboxes(wp);
}

// --- spawning and ending ---------------------------------------------------------------------------

Entity *ssb64_weapon_make(World *w, Entity *owner, s32 kind, Vec3 pos) { return ssb64_weapon_make_ex(w, owner, kind, pos, true); }

void ssb64_weapon_coll_project(World *w, Entity *wp, const Entity *owner)
{
    Diamond dm = wp->coll.diamond;
    Vec3 pos = wp->posture.pos;
    wp->coll.diamond = wp->coll.diamond_prev = owner->coll.diamond;   // mpCommonCopyCollDataStats
    wp->posture.pos_prev = owner->posture.pos;
    env_air(w, wp, SM_AIR_PROJECT);                                    // mpCommonRunDefaultCollision
    // The floor test sweeps from the parent's position by the parent's bottom (p_map_coll, the diamond it was given) to the
    // weapon's by its own (map_coll), and mpProcessSetCollideFloor lifts it by its own bottom: a weapon made on the floor with
    // a deeper diamond comes up to rest on it (ref: mpprocess.c mpProcessCheckTestFloorCollisionAdjNew, mpProcessSetCollideFloor)
    {
        Vec2 a = { wp->posture.pos_prev.x, wp->posture.pos_prev.y + owner->coll.diamond.bottom };
        Vec2 b = { pos.x, pos.y + dm.bottom };
        Vec2 at;
        s32 line;
        f32 dist;
        if (env_line_sweep(w, SM_LINE_FLOOR, a, b, &at, &line) && env_line_project(w, line, b, &dist, NULL))
            wp->posture.pos.y += dist;
    }
    wp->coll.mask_curr = 0;                                            // mpCommonResetCollDataStats
    wp->coll.diamond = wp->coll.diamond_prev = dm;
}

void ssb64_weapon_vel_set_lr(Entity *wp) { wp->posture.facing = (wp->kin.ch[KIN_SELF].x >= 0.0F) ? +1 : -1; }

// A weapon's attack position `pos` (0, 1), axis (0 x, 1 y, 2 z), as the data holds it.
static s32 x_off(DataPtr a, bool item, int pos, int axis)
{
    if (!item) return be_s16(a + WPAttributes_attack_offsets_OFF + 6u * (u32)pos + 2u * (u32)axis);
    u32 v = pos == 0 ? (axis == 0 ? ITAttributes_attack_offset0_x(a) : axis == 1 ? ITAttributes_attack_offset0_y(a) : ITAttributes_attack_offset0_z(a))
                     : (axis == 0 ? ITAttributes_attack_offset1_x(a) : axis == 1 ? ITAttributes_attack_offset1_y(a) : ITAttributes_attack_offset1_z(a));
    return (s16)v;
}

// Which of the fighter's WPAttributes a weapon kind reads (before Kirby's copied abilities).
static vaddr32 wp_attr_of(const SSB64Char *c, s32 kind)
{
    return (kind == SSB64_WP_THUNDERHEAD || kind == SSB64_WP_PKTHUNDERHEAD) ? c->wp_attr3
         : (kind == SSB64_WP_THUNDERTRAIL || kind == SSB64_WP_PKTHUNDERTRAIL) ? c->wp_attr4
         : kind == SSB64_WP_ITEM_LINKBOMB ? c->wp_attr3
         : (kind == SSB64_WP_THUNDERJOLTGROUND || kind == SSB64_WP_SAMUSBOMB || kind == SSB64_WP_YOSHISTAR || kind == SSB64_WP_ITEM_PKFIRE || kind == SSB64_WP_SPINATTACK || ssb64_tmpl_weapon_slot(kind)) ? c->wp_attr2 : c->wp_attr;
}

// The data's value of a weapon's attack slot (the lab browser's shipped value); false when the fighter has no such weapon.
bool ssb64_wp_shipped(const World *w, const Entity *owner, u32 wkind, u32 slot, s32 *out)
{
    vaddr32 at = wp_attr_of(ssb64_char(w, owner), (s32)wkind);
    if (!at) return false;
    DataPtr a = data_ptr(arena(w), at);
    const bool item = ssb64_wp_is_item((s32)wkind);
    s32 v;
    switch (slot) {
    case SSB64_MV_DAMAGE: v = (s32)(item ? ITAttributes_damage(a) : WPAttributes_damage(a)); break;
    case SSB64_MV_SIZE: v = (s32)(item ? ITAttributes_size(a) : WPAttributes_size(a)); break;
    case SSB64_MV_ANGLE: v = sext(item ? ITAttributes_angle(a) : WPAttributes_angle(a), 10); break;
    case SSB64_MV_KBG: v = (s32)(item ? ITAttributes_knockback_scale(a) : WPAttributes_knockback_scale(a)); break;
    case SSB64_MV_KBW: v = (s32)(item ? ITAttributes_knockback_weight(a) : WPAttributes_knockback_weight(a)); break;
    case SSB64_MV_KBB: v = (s32)(item ? ITAttributes_knockback_base(a) : WPAttributes_knockback_base(a)); break;
    case SSB64_MV_SHIELD: v = sext(item ? ITAttributes_shield_damage(a) : WPAttributes_shield_damage(a), 8); break;
    default:
        if (slot >= SSB64_MV_X && slot <= SSB64_MV_Z) v = (s32)x_off(a, item, 0, (int)(slot - SSB64_MV_X));
        else if (slot >= SSB64_MV_X1 && slot <= SSB64_MV_Z1) v = (s32)x_off(a, item, 1, (int)(slot - SSB64_MV_X1));
        else return false;
    }
    *out = v;
    return true;
}

// ref: itManagerMakeItem: an item's attack and damage collisions from its ITAttributes (the same hitbox as a weapon's, its own
// layout)
static void item_attack_init(SSB64Weapon *x, DataPtr a)
{
    x->damage = (s32)ITAttributes_damage(a);
    x->element = (s32)ITAttributes_element(a);
    x->offsets[0] = v3((f32)(s16)ITAttributes_attack_offset0_x(a), (f32)(s16)ITAttributes_attack_offset0_y(a),
                       (f32)(s16)ITAttributes_attack_offset0_z(a));
    x->offsets[1] = v3((f32)(s16)ITAttributes_attack_offset1_x(a), (f32)(s16)ITAttributes_attack_offset1_y(a),
                       (f32)(s16)ITAttributes_attack_offset1_z(a));
    x->size = (f32)ITAttributes_size(a) * 0.5F;
    x->angle = sext(ITAttributes_angle(a), 10);
    x->kbs = ITAttributes_knockback_scale(a);
    x->kbw = ITAttributes_knockback_weight(a);
    x->kbb = ITAttributes_knockback_base(a);
    x->can_setoff = (u8)ITAttributes_can_setoff(a);
    x->shield_damage = sext(ITAttributes_shield_damage(a), 8);
    x->priority = (s32)ITAttributes_priority(a);
    x->can_rehit_fighter = (u8)ITAttributes_can_rehit_fighter(a);
    x->can_rehit_shield = 0;
    x->can_hop = (u8)ITAttributes_can_hop(a);
    x->can_reflect = (u8)ITAttributes_can_reflect(a);
    x->can_absorb = 0;
    x->can_not_heal = 0;
    x->can_shield = (u8)ITAttributes_can_shield(a);
    x->attack_count = (s32)ITAttributes_attack_count(a);
    x->damage_status = (u8)ITAttributes_hitstatus(a);
    x->damage_offset = v3((f32)ITAttributes_damage_coll_offset_x(a), (f32)ITAttributes_damage_coll_offset_y(a),
                          (f32)ITAttributes_damage_coll_offset_z(a));
    x->damage_size = v3((f32)ITAttributes_damage_coll_size_x(a) * 0.5F, (f32)ITAttributes_damage_coll_size_y(a) * 0.5F,
                        (f32)ITAttributes_damage_coll_size_z(a) * 0.5F);
}

static Entity *make(World *w, Entity *owner, s32 kind, Vec3 pos, const Entity *parent, bool collproject, vaddr32 attr_ov);
Entity *ssb64_weapon_make_ex(World *w, Entity *owner, s32 kind, Vec3 pos, bool collproject)
{
    return make(w, owner, kind, pos, NULL, collproject, 0);
}
Entity *ssb64_weapon_make_attr(World *w, Entity *owner, s32 kind, Vec3 pos, bool collproject, vaddr32 attr)
{
    return make(w, owner, kind, pos, NULL, collproject, attr);
}

// ref: wpManagerMakeWeapon. `parent`: WEAPON_FLAG_PARENT_WEAPON (else PARENT_FIGHTER); `collproject`:
// WEAPON_FLAG_COLLPROJECT, the sweep from the parent's (else the owner's) position with its diamond.
static Entity *make(World *w, Entity *owner, s32 kind, Vec3 pos, const Entity *parent, bool collproject, vaddr32 attr_ov)
{
    const SSB64WeaponDesc *d = ssb64_weapon_desc(kind);
    const SSB64Char *c = ssb64_char(w, owner);
    u32 id = ssb64_world(w)->weapon_serial++;   // the probe counts every weapon the game makes
    vaddr32 at = wp_attr_of(c, kind);
    if (c->base.kind == 8) {   // Kirby's copied abilities: the weapons they make in turn have the copied fighter's attributes
        if (kind == SSB64_WP_THUNDERJOLTGROUND) at = c->kirby_attr[SSB64_KATTR_PIKACHU_JOLT_GROUND];
        else if (kind == SSB64_WP_ITEM_PKFIRE) at = c->kirby_attr[SSB64_KATTR_NESS_PKFIRE_ITEM];
    }
    if (attr_ov) at = attr_ov;   // a copied ability's weapon (Kirby): the attributes of the fighter copied
    if (!d || !at) return NULL;
    Entity *e = article_spawn(w, &kSSB64Game, owner, kind, id, SM_ARTF_PROJECTILE);
    if (!e) return NULL;
    SSB64Weapon *x = ssb64_weapon(e);
    SSB64Ext *ox = ssb64_ext(owner);
    DataPtr a = data_ptr(arena(w), at);
    x->attr = at;
    // WEAPON_FLAG_PARENT_FIGHTER
    x->player = owner->fighter.port;
    e->posture.facing = owner->posture.facing;
    x->stale = ssb64_stale_factor(w, owner, ox->motion_attack_id, ox->motion_count);
    x->motion_attack_id = ox->motion_attack_id;
    x->motion_count = ox->motion_count;
    if (kind == SSB64_WP_ITEM_LINKBOMB) {   // ref: itManagerMakeItem: stale 1, no move, the current instance count
        x->stale = 1.0F;
        x->motion_attack_id = 0;   // nFTMotionAttackIDNone
        SSB64World *sw = ssb64_world(w);
        x->motion_count = sw->motion_count;   // ftParamGetMotionCount: the count it returns is used up
        sw->motion_count = (sw->motion_count + 1u) & 0xFFFFu;
        if (sw->motion_count == 0) sw->motion_count = 1;
    }
    x->attack_state = ATK_NEW;
    e->kin.ch[KIN_SELF] = v3(0.0F, 0.0F, 0.0F);
    x->vel_ground = 0.0F;
    x->damage_by = -1;
    if (ssb64_wp_is_item(kind)) {
        item_attack_init(x, a);
    } else {
        x->damage = (s32)WPAttributes_damage(a);
        x->element = (s32)WPAttributes_element(a);
        for (int i = 0; i < 2; i++) {
            u32 o = WPAttributes_attack_offsets_OFF + 6u * (u32)i;
            x->offsets[i] = v3((f32)be_s16(a + o), (f32)be_s16(a + o + 2), (f32)be_s16(a + o + 4));
        }
        x->size = (f32)WPAttributes_size(a) * 0.5F;
        x->angle = sext(WPAttributes_angle(a), 10);
        x->kbs = WPAttributes_knockback_scale(a);
        x->kbw = WPAttributes_knockback_weight(a);
        x->kbb = WPAttributes_knockback_base(a);
        x->can_setoff = (u8)WPAttributes_can_setoff(a);
        x->shield_damage = sext(WPAttributes_shield_damage(a), 8);
        x->priority = (s32)WPAttributes_priority(a);
        x->can_rehit_fighter = (u8)WPAttributes_can_rehit_fighter(a);
        x->can_rehit_shield = 0;
        x->can_hop = (u8)WPAttributes_can_hop(a);
        x->can_reflect = (u8)WPAttributes_can_reflect(a);
        x->can_absorb = (u8)WPAttributes_can_absorb(a);
        x->can_not_heal = 0;
        x->can_shield = (u8)WPAttributes_can_shield(a);
        x->attack_count = (s32)WPAttributes_attack_count(a);
    }
    if (ssb64_tune_active(w)) {   // lab mode / a pack: the committed values of this weapon (ssb64_tune.h), over the data's
        const u32 k = (u32)kind;
        x->damage = ssb64_wp_arg(w, owner, k, SSB64_MV_DAMAGE, x->damage);
        x->size = (f32)ssb64_wp_arg(w, owner, k, SSB64_MV_SIZE, (s32)(x->size * 2.0F)) * 0.5F;
        for (u32 i = 0; i < 2; i++) {
            const u32 sx = i ? SSB64_MV_X1 : SSB64_MV_X, sy = i ? SSB64_MV_Y1 : SSB64_MV_Y, sz = i ? SSB64_MV_Z1 : SSB64_MV_Z;
            x->offsets[i] = v3((f32)ssb64_wp_arg(w, owner, k, sx, (s32)x->offsets[i].x), (f32)ssb64_wp_arg(w, owner, k, sy, (s32)x->offsets[i].y),
                               (f32)ssb64_wp_arg(w, owner, k, sz, (s32)x->offsets[i].z));
        }
        x->angle = ssb64_wp_arg(w, owner, k, SSB64_MV_ANGLE, x->angle);
        x->kbs = (u32)ssb64_wp_arg(w, owner, k, SSB64_MV_KBG, (s32)x->kbs);
        x->kbw = (u32)ssb64_wp_arg(w, owner, k, SSB64_MV_KBW, (s32)x->kbw);
        x->kbb = (u32)ssb64_wp_arg(w, owner, k, SSB64_MV_KBB, (s32)x->kbb);
        x->shield_damage = ssb64_wp_arg(w, owner, k, SSB64_MV_SHIELD, x->shield_damage);
    }
    x->interact_mask = INTERACT_ALL;
    records_clear(e);
    x->absorb_by = -1;
    x->scale = v3(1.0F, 1.0F, 1.0F);
    // the weapon's map_coll diamond
    Diamond dm = { (f32)WPAttributes_map_coll_top(a), (f32)WPAttributes_map_coll_bottom(a),
                   (f32)WPAttributes_map_coll_center(a), -(f32)WPAttributes_map_coll_width(a),
                   (f32)WPAttributes_map_coll_width(a) };
    if (ssb64_wp_is_item(kind))
        dm = (Diamond){ (f32)ITAttributes_map_coll_top(a), (f32)ITAttributes_map_coll_bottom(a), (f32)ITAttributes_map_coll_center(a),
                        -(f32)ITAttributes_map_coll_width(a), (f32)ITAttributes_map_coll_width(a) };
    e->art.flags = art_flags(x, d);
    e->posture.pos = e->posture.pos_prev = pos;
    e->coll.diamond = e->coll.diamond_prev = dm;
    // WEAPON_FLAG_COLLPROJECT (ref: mpCommonRunWeaponCollisionDefault): a default collision pass with
    // the owner's diamond from the owner's position to the spawn point, so a weapon made inside a
    // wall comes out of it.
    if (parent) {   // WEAPON_FLAG_PARENT_WEAPON: the parent's player, lr and staleness
        const SSB64Weapon *px = ssb64_cweapon(parent);
        x->player = px->player;
        e->posture.facing = parent->posture.facing;
        x->stale = px->stale;
        x->motion_attack_id = px->motion_attack_id;
        x->motion_count = px->motion_count;
    }
    if (collproject) ssb64_weapon_coll_project(w, e, parent ? parent : owner);
    e->posture.pos_prev = e->posture.pos;
    e->situation = SM_AIR;   // ga = nMPKineticsAir
    update_hit_positions(e);
    // mpCommonCopyCollDataStats left coll_data.pos_prev at the parent's position (a map run before the weapon's
    // first frame sweeps from there)
    if (collproject && parent) e->posture.pos_prev = parent->posture.pos;
    return e;
}

Entity *ssb64_weapon_make_from_weapon(World *w, Entity *parent, s32 kind, Vec3 pos)
{
    return ssb64_weapon_make_from_weapon_ex(w, parent, kind, pos, false);
}

Entity *ssb64_weapon_make_from_weapon_ex(World *w, Entity *parent, s32 kind, Vec3 pos, bool collproject)
{
    Entity *owner = article_owner(w, parent);
    return owner ? make(w, owner, kind, pos, parent, collproject, 0) : NULL;
}

void ssb64_weapon_destroy(World *w, Entity *wp) { world_despawn(w, wp); }   // ref: wpMainDestroyWeapon

void ssb64_weapon_reflector_set_lr(World *w, Entity *wp)
{
    Entity *fp = article_owner(w, wp);
    Vec3 *v = &wp->kin.ch[KIN_SELF];
    if (fp && (v->x * (f32)fp->posture.facing) < 0.0F) v->x = -v->x;   // ref: wpMainReflectorSetLR
}

// --- the frame ------------------------------------------------------------------------------------

// ref: wpprocess.c wpProcessProcWeaponMain, to its proc_map (the hit positions and records are Place).
void ssb64_weapon_main(World *w, Entity *wp)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    const SSB64WeaponDesc *d = ssb64_weapon_desc_of(wp);
    if (x->is_hitlag_weapon || !d) return;
    bool item = ssb64_wp_is_item(wp->art.kind);
    if (item && x->hitlag_tics > 0) x->hitlag_tics--;   // ref: itProcessProcItemMain
    if (d->proc_update && !(item && x->hitlag_tics > 0) && d->proc_update(w, wp)) { ssb64_weapon_destroy(w, wp); return; }
    if (ssb64_item_is_common(wp->art.kind) && ssb64_item_pickup_wait(w, wp)) { ssb64_weapon_destroy(w, wp); return; }   // left too long
    if (x->is_hold) {   // carried: it has no movement, map or hitbox of its own (drawn at the hand's joint)
        if (ssb64_item_is_common(wp->art.kind)) ssb64_item_hold_pos(w, wp);
        else ssb64_link_bomb_hold_pos(w, wp);
        return;
    }
    Vec3 *p = &wp->posture.pos, v = wp->kin.ch[KIN_SELF];
    if (item && x->hitlag_tics != 0) v = v3(0.0F, 0.0F, 0.0F);   // (an item in hitlag stays where it is)
    wp->posture.pos_prev = *p;
    p->x += v.x;
    p->y += v.y;
    p->z += v.z;
    wp->coll.pos_diff = v3_sub(*p, wp->posture.pos_prev);
    const Stage *st = world_stage(w);
    s32 line = wp->coll.floor_line;
    if (wp->situation == SM_GROUND && line >= 0 && line < st->nlines) {   // mpCollisionGetSpeedLineID
        Stage v = world_stage_view(w);   // (this game's units; another game's moving floor by its rule: env_floor_carry)
        Vec2 sp;
        if (!env_floor_carry(w, line, (Vec2){ p->x, p->y }, &sp)) sp = v.objects[st->lines[line].object].vel;
        p->x += sp.x;
        p->y += sp.y;
    }
    // the stage's map bounds (the kind's proc_dead, if it has one)
    if ((p->y < st->blast.bottom) || (p->x > st->blast.right) || (p->x < st->blast.left) || (p->y > st->blast.top) ||
        (p->z < -20000.0F) || (p->z > 20000.0F)) {
        if (!d->proc_dead || d->proc_dead(w, wp)) ssb64_weapon_destroy(w, wp);
        return;
    }
    if (d->proc_map) {
        wp->coll.mask_prev = wp->coll.mask_curr;
        wp->coll.mask_curr = 0;
        wp->coll.mask_stat = 0;
        if (d->proc_map(w, wp)) { ssb64_weapon_destroy(w, wp); return; }
    }
}

// ref: wpprocess.c (the end of wpProcessProcWeaponMain): wpProcessUpdateHitPositions and
// wpProcessUpdateAttackRecords (a record with a rehit timer lapses when it runs out).
void ssb64_weapon_place(World *w, Entity *wp)
{
    (void)w;
    SSB64Weapon *x = ssb64_weapon(wp);
    if (x->is_hitlag_weapon || x->is_hold) return;
    update_hit_positions(wp);
    if (x->attack_state == ATK_OFF) return;
    HitRecord *rec = records(wp);
    for (int i = 0; i < WEAPON_ATTACK_RECORDS; i++) {
        if (rec[i].victim < 0 || rec[i].rehit == 0) continue;
        if (--rec[i].rehit == 0) {
            rec[i].victim = -1;
            rec[i].flags = 0;
            rec[i].clank_group = 0;
        }
    }
}

// --- shape tests (ref: src/gm/gmcollision.c) -------------------------------------------------------

// ref: gmCollisionTestSphere: a (swept) sphere of `radius` against an ellipsoid in a joint's space
// (`inv`, the joint's inverse world matrix, and its world scale). kind 1 (shields) also gives the
// angle between the sweep and the contact point and the axis to turn about (the hop); kind 2
// (reflectors) nothing.
static bool test_sphere(Vec3 pos, Vec3 pos_prev, f32 radius, bool transfer, const Mat43 *inv, Vec3 sc, Vec3 offset,
                        Vec3 size, s32 kind, f32 *angle, Vec3 *dir)
{
    Vec3 c = v3(size.x + (radius / sc.x), size.y + (radius / sc.y), size.z + (radius / sc.z));
    Vec3 a = v3_sub(mat43_apply(inv, pos), offset);
    a = v3(a.x / c.x, a.y / c.y, a.z / c.z);
    if (transfer || ((pos.x == pos_prev.x) && (pos.y == pos_prev.y) && (pos.z == pos_prev.z))) {
        if (ssb64_sqrtf((a.x * a.x) + (a.y * a.y) + (a.z * a.z)) > 1.0F) return false;
        if (kind == 1) { *angle = F_CLC_DTOR32(180.0F); *dir = v3(1.0F, 0.0F, 0.0F); }
        return true;
    }
    Vec3 b = v3_sub(mat43_apply(inv, pos_prev), offset);
    b = v3(b.x / c.x, b.y / c.y, b.z / c.z);
    Vec3 s = v3_sub(a, b);
    f32 ss = (s.x * s.x) + (s.y * s.y) + (s.z * s.z);
    if (ss == 0.0F) {
        if (ssb64_sqrtf((a.x * a.x) + (a.y * a.y) + (a.z * a.z)) > 1.0F) return false;
        if (kind == 1) { *angle = F_CLC_DTOR32(180.0F); *dir = v3(1.0F, 0.0F, 0.0F); }
        return true;
    }
    f32 sb = (s.x * b.x) + (s.y * b.y) + (s.z * b.z);
    f32 cc = ss * (((b.x * b.x) + (b.y * b.y) + (b.z * b.z)) - 1.0F);
    f32 disc = (sb * sb) - cc, t0, t1;
    if ((sb * sb) < cc) return false;
    if (disc == 0.0F) {
        t0 = t1 = -sb / ss;
        if (!((t0 >= 0.0F) && (t0 <= 1.0F))) return false;
    } else {
        t0 = (ssb64_sqrtf(disc) + -sb) / ss;
        t1 = (-sb - ssb64_sqrtf(disc)) / ss;
        if (!(((t0 >= 0.0F) && (t0 <= 1.0F)) || ((t1 >= 0.0F) && (t1 <= 1.0F)) || ((t0 * t1) < 0.0F))) return false;
    }
    if (kind == 1) {
        f32 t = (t0 < t1) ? t0 : t1;
        Vec3 cs = v3(0.0F, s.y, s.z);
        Vec3 hit = v3(0.0F, (s.y * t) + b.y, (s.z * t) + b.z);
        if ((hit.y == 0.0F) && (hit.z == 0.0F)) {
            *angle = F_CLC_DTOR32(180.0F);
        } else {   // ref: syVectorAngleDiff3D
            f32 mag = ssb64_sqrtf((cs.x * cs.x) + (cs.y * cs.y) + (cs.z * cs.z)) *
                      ssb64_sqrtf((hit.x * hit.x) + (hit.y * hit.y) + (hit.z * hit.z));
            if (mag != 0.0F) {
                f32 cd = ((cs.x * hit.x) + (cs.y * hit.y) + (cs.z * hit.z)) / mag;
                if (cd > 1.0F) cd = 1.0F;
                if (cd < -1.0F) cd = -1.0F;
                *angle = syUtilsArcCos(cd);
            } else {
                *angle = 0.0F;
            }
        }
        if (*angle != F_CLC_DTOR32(180.0F)) {   // ref: syVectorNormCross3D
            Vec3 n = v3((cs.y * hit.z) - (cs.z * hit.y), (cs.z * hit.x) - (cs.x * hit.z), (cs.x * hit.y) - (cs.y * hit.x));
            f32 m = ssb64_sqrtf((n.x * n.x) + (n.y * n.y) + (n.z * n.z));
            if (m != 0.0F) n = v3(n.x / m, n.y / m, n.z / m);
            *dir = n;
        } else {
            *dir = v3(1.0F, 0.0F, 0.0F);
        }
    }
    return true;
}

// ref: gmCollisionCheckWeaponAttackSpecialCollide (the reflector / absorber sphere on its joint)
static bool test_special(World *w, const Entity *wp, const Hitbox *hb, const Entity *vic)
{
    const SSB64Ext *vx = (const SSB64Ext *)vic->game_ext;
    if (!vx->special_coll) return false;
    DataPtr sc = data_ptr(arena(w), vx->special_coll);
    s32 j = FTSpecialColl_joint_id(sc);
    if (j < 0 || j >= SSB64_JOINTS) return false;
    Mat43 inv;
    Vec3 scale;
    ssb64_joint_space(vic, j, &inv, &scale);
    Vec3 off = v3(FTSpecialColl_offset_x(sc), FTSpecialColl_offset_y(sc), FTSpecialColl_offset_z(sc));
    Vec3 size = v3(FTSpecialColl_size_x(sc), FTSpecialColl_size_y(sc), FTSpecialColl_size_z(sc));
    f32 angle;
    Vec3 dir;
    (void)wp;
    return test_sphere(hb->pos, hb->pos_prev, hb->radius, hb->state == SM_HB_FIRST, &inv, scale, off, size, 2, &angle, &dir);
}

// ref: gmCollisionCheckWeaponAttackShieldCollide (the shield: radius 30 on YRotN)
static bool test_shield(const Entity *vic, const Hitbox *hb, f32 *angle, Vec3 *dir)
{
    const SSB64Ext *vx = (const SSB64Ext *)vic->game_ext;
    if (!vx->tree.present[SSB64_JOINT_YROTN]) return false;
    Mat43 inv;
    Vec3 scale;
    ssb64_joint_space(vic, SSB64_JOINT_YROTN, &inv, &scale);
    return test_sphere(hb->pos, hb->pos_prev, hb->radius, hb->state == SM_HB_FIRST, &inv, scale, v3(0.0F, 0.0F, 0.0F),
                       v3(30.0F, 30.0F, 30.0F), 1, angle, dir);
}

// --- events ---------------------------------------------------------------------------------------

static HitEvent *wp_event(World *w, u8 kind, Entity *wp, u32 hb, Entity *vic)
{
    HitEvent *ev = hitlog_add(w, kind, (s8)entity_index(w, wp), (s8)entity_index(w, vic));
    if (ev) {
        ev->hitbox = (s8)hb;
        const SSB64Weapon *wx = ssb64_cweapon(wp);
        // (the probe logs an item's attack damage as its staled base, not the speed-added output)
        ev->damage = (f32)(ssb64_wp_is_item(wp->art.kind) ? (s32)((wx->damage * wx->stale) + 0.999F) : ssb64_weapon_damage(wp));
        ev->game[SSB64_EV_ITEM] = (s32)wp->art.id + 1;
    }
    return ev;
}

// --- the fighter's side: ftMainSearchHitWeapon's handlers -----------------------------------------

// ref: ftmain.c ftMainUpdateDamageStatWeapon. A contact that damages goes into the victim's hit log
// (HitEvent.game[0] = 1), which the fighter's ProcessHitCollisionStatsMain reads.
void ssb64_weapon_on_hurt(World *w, Entity *wp, u32 i, Entity *vic, u32 hurt)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    s32 staled = ssb64_weapon_damage(wp);
    record(wp, (s8)entity_index(w, vic), x->can_rehit_fighter ? HIT_DAMAGE_REHIT : HIT_DAMAGE, 7);
    if (ssb64_wp_is_item(wp->art.kind) && vic->game == SM_GAME_SSB64 && ssb64_item_touch(w, wp, vic)) {   // the Starman
        HitEvent *ev = wp_event(w, SM_HEV_HIT, wp, i, vic);   // (a contact without damage)
        if (ev) {
            ev->other = (s8)hurt;
            ev->game[1] = vic->hit.body.timed;
            ev->game[2] = vic->hit.body.state;
            ev->game[3] = vic->hit.hurt[hurt].state;
        }
        return;
    }
    if (ssb64_wp_is_item(wp->art.kind)) {   // ref: ftMainUpdateDamageStatItem: the side the hit sends it back to
        f32 vx = wp->kin.ch[KIN_SELF].x;
        if (((vx < 0.0F) ? -vx : vx) < 5.0F) x->hit_lr = (vic->posture.pos.x < wp->posture.pos.x) ? -1 : +1;
        else x->hit_lr = (vx < 0.0F) ? -1 : +1;
    }
    s32 damage = ssb64_captured_damage(vic, staled);
    if (x->can_rehit_fighter) { if (x->hit_refresh_damage < damage) x->hit_refresh_damage = damage; }
    else if (x->hit_normal_damage < damage) x->hit_normal_damage = damage;
    const Hurtbox *hu = &vic->hit.hurt[hurt];
    HitEvent *ev = wp_event(w, SM_HEV_HIT, wp, i, vic);
    if (ev) {
        ev->other = (s8)hurt;
        ev->game[1] = vic->hit.body.timed;
        ev->game[2] = vic->hit.body.state;
        ev->game[3] = hu->state;
    }
    if (vic->hit.body.timed == SM_HURT_NORMAL && vic->hit.body.state == SM_HURT_NORMAL && hu->state == SM_HURT_NORMAL &&
        !ssb64_ext(vic)->star_invincible && ssb64_take_damage(vic, &damage)) {
        if (ev) ev->game[0] = 1;
        // ftParamUpdateStaleQueue(wp->player, fp->player, ...): the credited fighter's queue
        s32 cr = article_credit(w, entity_index(w, wp));
        // (not another game's fighter's, one that reflected it: its queue is its game's)
        if (cr >= 0 && w->entities[cr].game == SM_GAME_SSB64) ssb64_stale_push(&w->entities[cr], vic, x->motion_attack_id, x->motion_count);
    }
    ssb64_sfx_play(w, wp, ssb64_weapon_hit_fgm(w, wp));   // func_800269C0(wp_attack_coll->fgm_id)
}

// ref: ftmain.c ftMainUpdateShieldStatWeapon
void ssb64_weapon_on_shield(World *w, Entity *wp, u32 i, Entity *vic, f32 angle, Vec3 dir)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    SSB64Ext *vx = ssb64_ext(vic);
    s32 damage = ssb64_weapon_damage(wp);
    record(wp, (s8)entity_index(w, vic), x->can_rehit_shield ? HIT_SHIELD_REHIT : HIT_SHIELD, 7);
    if (x->hit_shield_damage < damage) {
        x->hit_shield_damage = damage;
        x->shield_collide_angle = angle;
        Vec3 d = v3(0.0F, 0.0F, (vic->posture.facing == +1) ? -dir.x : dir.x);
        f32 m = ssb64_sqrtf(d.z * d.z);   // ref: syVectorNorm3D
        if (m != 0.0F) d.z /= m;
        x->shield_collide_dir = d;
    }
    vx->shield_damage_total += damage + x->shield_damage;
    if (vx->shield_damage < damage) {
        vx->shield_damage = damage;
        vx->shield_lr = (wp->kin.ch[KIN_SELF].x < 0.0F) ? +1 : -1;
        vx->shield_player = x->player < WEAPON_PORT_DEFAULT ? x->player : -1;
    }
    HitEvent *ev = wp_event(w, SM_HEV_SHIELD, wp, i, vic);
    if (ev) ev->game[0] = x->shield_damage;
    // ref: ftMainUpdateShieldStatWeapon: gmCollisionGetWeaponAttackShieldPosition, SetOff (cosmetic)
    if (ssb64_fx_live(w))
        ssb64_fx_at(w, vic, SSB64_EFX_SET_OFF, ssb64_fx_mid(ssb64_fx_hitbox_pos(&wp->hit.hb[i % SM_HITBOXES]), ssb64_fx_shield_pos(vic)),
                    0, 0.0F, x->shield_damage + damage);
}

// A fed shield contact: the trace doesn't log the contact angle, so the shape test gives it.
void ssb64_weapon_on_shield_fed(World *w, Entity *wp, u32 i, Entity *vic)
{
    f32 angle = F_CLC_DTOR32(180.0F);
    Vec3 dir = v3(1.0F, 0.0F, 0.0F);
    test_shield(vic, &wp->hit.hb[i % SM_HITBOXES], &angle, &dir);
    ssb64_weapon_on_shield(w, wp, i, vic, angle, dir);
}

// ref: ftmain.c ftMainProcParams (reflect_lr): the reflector's own reaction, by its kind.
void ssb64_proc_reflect(World *w, Entity *e)
{
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    if (!x->special_coll) return;
    switch (FTSpecialColl_kind(data_ptr(arena(w), x->special_coll))) {
    case SSB64_SPC_FOX_REFLECTOR: ssb64_fox_speciallw_hit_set(w, e); break;
    default: break;   // Ness's bat only plays a sound
    }
}

void ssb64_proc_absorb(World *w, Entity *e)
{
    if (ssb64_char(w, e)->base.kind == 11) ssb64_ness_proc_absorb(w, e);   // nFTKindNess (the only absorber)
}

// ref: ftmain.c ftMainUpdateReflectorStatWeapon. A weapon stronger than the reflector's
// damage_resist breaks it (the fighter's ShieldBreakFlyReflector) and ends on it; otherwise the
// reflect is recorded (Article.outcome, Article.by) and the weapon's Resolve takes it.
void ssb64_weapon_on_reflect(World *w, Entity *wp, u32 i, Entity *vic)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    SSB64Ext *vx = ssb64_ext(vic);
    s32 damage = ssb64_weapon_damage(wp);
    record(wp, (s8)entity_index(w, vic), HIT_REFLECT, 7);
    HitEvent *ev = wp_event(w, SM_HEV_REFLECT, wp, i, vic);
    s32 resist = vx->special_coll ? FTSpecialColl_damage_resist(data_ptr(arena(w), vx->special_coll)) : 0;
    if (ev) ev->game[0] = resist;
    vx->reflect_lr = (vic->posture.pos.x < wp->posture.pos.x) ? +1 : -1;
    if (resist < damage) {
        if (x->can_rehit_fighter) { if (x->hit_refresh_damage < damage) x->hit_refresh_damage = damage; }
        else if (x->hit_normal_damage < damage) x->hit_normal_damage = damage;
        vx->reflect_damage = damage;
        return;
    }
    wp->art.outcome |= SM_AOUT_REFLECT;
    wp->art.by = entity_handle(w, vic);
    wp->art.dmg_mul = vic->hit.reflect.dmg_mul;
    wp->art.speed_mul = vic->hit.reflect.speed_mul;
}

// ref: ftmain.c ftMainUpdateAbsorbStatWeapon
void ssb64_weapon_on_absorb(World *w, Entity *wp, u32 i, Entity *vic)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    SSB64Ext *vx = ssb64_ext(vic);
    s32 damage = ssb64_weapon_damage(wp);
    record(wp, (s8)entity_index(w, vic), HIT_ABSORB, 7);
    wp_event(w, SM_HEV_ABSORB, wp, i, vic);
    x->absorb_by = (s8)entity_index(w, vic);
    wp->art.outcome |= SM_AOUT_ABSORB;
    wp->art.by = entity_handle(w, vic);
    vx->absorb_lr = (vic->posture.pos.x < wp->posture.pos.x) ? +1 : -1;
    if (!x->can_not_heal) {
        s32 p = (s32)vic->fighter.percent - (s32)(damage * 2.0F);
        vic->fighter.percent = (f32)(p < 0 ? 0 : p);
    }
}

// ref: ftmain.c ftMainUpdateAttackStatWeapon: the 10-damage rule between a weapon's hitbox and a
// fighter's, with no grounded requirement.
void ssb64_weapon_on_clank_fighter(World *w, Entity *wp, u32 i, Entity *ft, u32 fi)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    Hitbox *fh = &ft->hit.hb[fi];
    s32 damage = ssb64_weapon_damage(wp);
    HitEvent *ev = wp_event(w, SM_HEV_CLANK, wp, i, ft);
    if (ev) {
        ev->other = (s8)fi;
        ev->game[0] = damage;
        ev->game[1] = (s32)fh->damage;
    }
    // gmCollisionGetWeaponAttackFighterAttackPosition: a spark per side that loses (cosmetic)
    Vec3 ip = ssb64_fx_live(w) ? ssb64_fx_mid(ssb64_fx_hitbox_pos(&wp->hit.hb[i % SM_HITBOXES]), ssb64_fx_hitbox_pos(fh))
                               : v3(0.0F, 0.0F, 0.0F);
    if ((fh->damage - 10.0F) < (f32)damage) {
        hitbox_record_group(&ft->hit, fh->group, (s8)entity_index(w, wp), SM_REC_CLANK, 0, WEAPON_ATTACK_RECORDS);
        ssb64_set_rebound(ft, fh, wp);
        ssb64_fx_at(w, ft, SSB64_EFX_SET_OFF, ip, 0, 0.0F, (s32)fh->damage);
    }
    if ((f32)(damage - 10) < fh->damage) {
        record(wp, (s8)entity_index(w, ft), HIT_ATTACK, fh->group);
        if (x->hit_attack_damage < damage) x->hit_attack_damage = damage;
        ssb64_fx_at(w, ft, SSB64_EFX_SET_OFF, ip, 0, 0.0F, damage);
    }
}

// The game's items (kinds from 0x20) come after every weapon: their link is searched and dumped after the weapons'.
static u64 order_key(const Entity *e) { return ((u64)(e->art.kind >= 0x20) << 32) | e->art.id; }

// Weapons in the game's list order: spawn order (their serials), which slot reuse doesn't change.
static s32 weapons_in_order(const World *w, s32 *out)
{
    s32 n = 0;
    for (s32 i = 0; i < w->nentities; i++) {
        if (w->entities[i].kind != SM_KIND_ARTICLE || w->entities[i].game != SM_GAME_SSB64) continue;
        s32 k = n++;
        while (k > 0 && order_key(&w->entities[out[k - 1]]) > order_key(&w->entities[i])) { out[k] = out[k - 1]; k--; }
        out[k] = i;
    }
    return n;
}

static bool hitstatus_open(const Entity *vic) { return vic->hit.body.timed != SM_HURT_INTANGIBLE && vic->hit.body.state != SM_HURT_INTANGIBLE; }

// ref: ftmain.c ftMainSearchHitWeapon (fighter `vic` against every weapon, in list order):
// clanks with the fighter's hitboxes (unless its reflector takes the weapon), then within the
// fighter's range the reflector, the absorber, the shield and the hurtboxes, the first contact
// ending the weapon's turn.
void ssb64_weapon_detect_fighter(World *w, Entity *vic)
{
    s32 order[SM_MAX_ENTITIES];
    s32 n = weapons_in_order(w, order);
    SSB64Ext *vx = ssb64_ext(vic);
    s8 vi = (s8)entity_index(w, vic);
    for (s32 k = 0; k < n; k++) {
        Entity *wp = &w->entities[order[k]];
        if (wp->kind != SM_KIND_ARTICLE) continue;
        SSB64Weapon *x = ssb64_weapon(wp);
        if ((!x->owner_none && article_owner(w, wp) == vic) || x->is_hold || x->attack_state == ATK_OFF ||
            !(x->interact_mask & INTERACT_FIGHTER))
            continue;
        const HitRecord *r = record_of(wp, vi);
        if (r && r->flags) continue;   // hurt, shield, reflect, absorb or a clank group already
        s32 count = x->attack_count < 2 ? x->attack_count : 2;
        // clanks (setoff)
        Entity *owner = article_owner(w, wp);
        s32 oi = owner ? entity_index(w, owner) : -1;
        if (x->can_setoff && !vx->is_catchstatus && (vx->throw_partner < 0 || vx->throw_partner != oi) &&
            !(vx->is_reflect && x->can_reflect)) {
            bool detect[SM_HITBOXES] = { false };
            s32 nd = 0;
            for (s32 j = 0; j < 4; j++) {
                const Hitbox *fh = &vic->hit.hb[j];
                if (fh->state == SM_HB_OFF) continue;
                bool air = wp->situation != SM_GROUND;
                if (!((air && (fh->flags & SM_HBF_AIR)) || (!air && (fh->flags & SM_HBF_GROUND)))) continue;
                const HitRecord *fr = hitbox_record(fh, (s8)order[k]);
                if (fr && (fr->flags & SM_REC_CLANK)) continue;
                detect[j] = true;
                nd++;
            }
            bool clanked = false;
            for (s32 i = 0; nd && i < count && !clanked; i++)
                for (s32 j = 0; j < 4 && !clanked; j++) {
                    if (!detect[j] || !ssb64_hit_test_clank(&wp->hit.hb[i], &vic->hit.hb[j])) continue;
                    ssb64_weapon_on_clank_fighter(w, wp, (u32)i, vic, (u32)j);
                    if (x->hit_attack_damage != 0) clanked = true;
                }
            if (clanked) continue;
        }
        bool range[2] = { false, false };
        s32 nr = 0;
        for (s32 i = 0; i < count; i++) nr += (range[i] = ssb64_hit_in_range(w, &wp->hit.hb[i], vic));
        if (!nr) continue;
        bool done = false;
        if (vx->is_reflect && x->can_reflect)
            for (s32 i = 0; i < count && !done; i++)
                if (range[i] && test_special(w, wp, &wp->hit.hb[i], vic)) { ssb64_weapon_on_reflect(w, wp, (u32)i, vic); done = true; }
        if (!done && vx->is_absorb && x->can_absorb)
            for (s32 i = 0; i < count && !done; i++)
                if (range[i] && test_special(w, wp, &wp->hit.hb[i], vic)) { ssb64_weapon_on_absorb(w, wp, (u32)i, vic); done = true; }
        if (!done && vic->hit.shield.active && x->can_shield)
            for (s32 i = 0; i < count && !done; i++) {
                f32 angle = 0.0F;
                Vec3 dir = v3(0.0F, 0.0F, 0.0F);
                if (range[i] && test_shield(vic, &wp->hit.hb[i], &angle, &dir)) {
                    ssb64_weapon_on_shield(w, wp, (u32)i, vic, angle, dir);
                    done = true;
                }
            }
        if (!done && hitstatus_open(vic))
            for (s32 i = 0; i < count && !done; i++) {
                if (!range[i]) continue;
                for (s32 j = 0; j < SM_HURTBOXES && !done; j++) {
                    const Hurtbox *hu = &vic->hit.hurt[j];
                    if (hu->state == SM_HURT_NONE) break;
                    if (hu->state == SM_HURT_INTANGIBLE || !ssb64_hit_test_hurt(w, &wp->hit.hb[i], vic, hu)) continue;
                    ssb64_weapon_on_hurt(w, wp, (u32)i, vic, (u32)j);
                    done = true;
                }
            }
    }
}

// --- the boundary (sm_xhit.h): a weapon on another game's fighter -------------------------------------------
// ftMainSearchHitWeapon's rules as XHits: an active weapon that hits fighters, not on its owner, not on one it
// has a record for; its staled whole damage, its WPAttackColl knockback; sent the way it flies (damage_lr).
// Clanks with the fighter's hitboxes (setoff) don't cross.
static const u16 kWpElOut[7] = { SM_EL_NORMAL, SM_EL_FIRE, SM_EL_ELECTRIC, SM_EL_SLASH, SM_EL_COIN, SM_EL_ICE, SM_EL_SLEEP };

u32 ssb64_weapon_xg_out(World *w, const Entity *wp, const Entity *t, XHit *out)
{
    const SSB64Weapon *x = ssb64_cweapon(wp);
    s8 ti = (s8)entity_index(w, t);
    if (t->game == SM_GAME_SSB64 || x->attack_state == ATK_OFF || !(x->interact_mask & INTERACT_FIGHTER)) return 0;
    if (article_credit(w, entity_index(w, wp)) == ti) return 0;
    const HitRecord *r = record_of(wp, ti);
    if (r && r->flags) return 0;
    s32 count = x->attack_count < 2 ? x->attack_count : 2;
    s32 dmg = ssb64_weapon_damage(wp);
    u32 m = 0;
    for (s32 i = 0; i < count; i++) {
        const Hitbox *hb = &wp->hit.hb[i];
        if (hb->state == SM_HB_OFF || hb->state == SM_HB_NEW) continue;
        XHit *h = &out[i];
        memset(h, 0, sizeof *h);
        h->credit = (s8)article_credit(w, entity_index(w, wp));
        h->group = hb->group;
        h->element = x->element >= 0 && x->element < 7 ? kWpElOut[x->element] : SM_EL_NORMAL;
        h->angle = (s16)x->angle;
        h->flags = XHF_ARTICLE | XHF_GROUND | XHF_AIR | (x->can_shield ? XHF_SHIELDABLE : 0) | (x->can_reflect ? XHF_REFLECTABLE : 0) |
                   (x->can_absorb ? XHF_ABSORBABLE : 0);
        h->damage = h->kb_damage = h->priority = (f32)dmg;
        h->kbg = (f32)x->kbs;
        h->wkb = (f32)x->kbw;
        h->bkb = (f32)x->kbb;
        h->kb_mul = h->hitlag_mul = h->sdi_mul = 1.0F;
        h->shield_damage = (f32)x->shield_damage;
        h->dir = wp->kin.ch[KIN_SELF].x < 0.0F ? 1.0F : -1.0F;   // flying left, it came from the right
        h->pos = hb->pos;
        h->pos_prev = hb->state == SM_HB_SWEPT ? hb->pos_prev : hb->pos;
        h->radius = hb->radius;
        h->hitlag = ssb64_hitlag(w, dmg, 0, x->element == SSB64_ELEMENT_ELECTRIC ? 1.5F : 1.0F);
        m |= 1u << i;
    }
    return m;
}

u32 ssb64_weapon_hit_fgm(const World *w, const Entity *wp)
{
    const SSB64Weapon *x = ssb64_cweapon(wp);
    if (x && ssb64_item_is_common(wp->art.kind)) return ssb64_item_hit_fgm(wp);
    return x && x->attr ? WPAttributes_sfx(data_ptr(arena(w), x->attr)) : SSB64_FGM_NONE;
}

void ssb64_weapon_xg_back(World *w, Entity *wp, const XHit *h, const XHitResult *r)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    s32 dmg = ssb64_weapon_damage(wp);
    if (h->target < 0) return;
    if (r->contact == SM_XC_HIT) {
        record(wp, h->target, x->can_rehit_fighter ? HIT_DAMAGE_REHIT : HIT_DAMAGE, 7);
        if (x->can_rehit_fighter) { if (x->hit_refresh_damage < dmg) x->hit_refresh_damage = dmg; }
        else if (x->hit_normal_damage < dmg) x->hit_normal_damage = dmg;
        s32 cr = article_credit(w, entity_index(w, wp));
        if (cr >= 0 && r->counted && w->entities[cr].game == SM_GAME_SSB64) ssb64_stale_push(&w->entities[cr], &w->entities[h->target], x->motion_attack_id, x->motion_count);
    } else if (r->contact == SM_XC_SHIELD) {
        record(wp, h->target, x->can_rehit_shield ? HIT_SHIELD_REHIT : HIT_SHIELD, 7);
        if (x->hit_shield_damage < dmg) {
            x->hit_shield_damage = dmg;
            x->shield_collide_angle = F_CLC_DTOR32(180.0F);   // (no hop off another game's shield)
            x->shield_collide_dir = v3(0.0F, 0.0F, 1.0F);
        }
    }
}

// --- weapon against weapon (ref: wpprocess.c wpProcessProcSearchHitWeapon) -------------------------

// ref: wpprocess.c wpProcessUpdateAttackStatWeapon (the higher priority wins; equal both stop)
static void weapons_meet(World *w, Entity *a, u32 ia, Entity *b, u32 ib)
{
    SSB64Weapon *xa = ssb64_weapon(a), *xb = ssb64_weapon(b);
    s32 da = ssb64_weapon_damage(a), db = ssb64_weapon_damage(b);
    HitEvent *ev = wp_event(w, SM_HEV_CLANK, a, ia, b);
    if (ev) {
        ev->other = (s8)ib;
        ev->game[0] = da;
        ev->game[1] = db;
        ev->game[6] = (s32)b->art.id + 1;
    }
    // gmCollisionGetWeaponAttacksPosition: a spark per side that stops (cosmetic)
    Vec3 ip = ssb64_fx_live(w) ? ssb64_fx_mid(ssb64_fx_hitbox_pos(&b->hit.hb[ib % SM_HITBOXES]), ssb64_fx_hitbox_pos(&a->hit.hb[ia % SM_HITBOXES]))
                               : v3(0.0F, 0.0F, 0.0F);
    if (xb->priority <= xa->priority) {
        record(b, (s8)entity_index(w, a), HIT_ATTACK, 0);
        if (xb->hit_attack_damage < db) xb->hit_attack_damage = db;
        ssb64_fx_at(w, b, SSB64_EFX_SET_OFF, ip, 0, 0.0F, db);
    }
    if (xa->priority <= xb->priority) {
        record(a, (s8)entity_index(w, b), HIT_ATTACK, 0);
        if (xa->hit_attack_damage < da) xa->hit_attack_damage = da;
        ssb64_fx_at(w, a, SSB64_EFX_SET_OFF, ip, 0, 0.0F, da);
    }
}

static bool setoff_ready(const Entity *wp)
{
    const SSB64Weapon *x = ssb64_cweapon(wp);
    return x->can_setoff && x->attack_state != ATK_OFF && (x->interact_mask & INTERACT_WEAPON);
}

// ref: itprocess.c itProcessUpdateDamageStatFighter. The hit goes into the item's queue (the biggest damage names the side
// and the maker of the hit) and the fighter's attack_damage (its hitlag), as an item's hurtbox is hit.
static void item_damaged_by(World *w, Entity *it, u32 i, Entity *ft)
{
    SSB64Weapon *x = ssb64_weapon(it);
    Hitbox *hb = &ft->hit.hb[i];
    SSB64Ext *fx = ssb64_ext(ft);
    hitbox_record_group(&ft->hit, hb->group, (s8)entity_index(w, it), SM_REC_HURT, 0, SM_HIT_RECORDS);   // ftMainSetHitInteractStats
    s32 damage = (s32)hb->damage;
    if (fx->attack_damage < damage) fx->attack_damage = damage;
    if (x->damage_status == SSB64_HITSTATUS_NORMAL) {
        x->damage_queue += damage;
        if (x->damage_highest < damage) {
            x->damage_highest = damage;
            x->damage_lr = (it->posture.pos.x < ft->posture.pos.x) ? +1 : -1;
            x->damage_by = (s8)entity_index(w, ft);
        }
        if (ssb64_fx_live(w)) {   // the hit's spark, at the middle of the hitbox and the item's collision
            Vec3 c = v3_add(it->posture.pos, x->damage_offset);
            ssb64_fx_at(w, it, SSB64_EFX_SET_OFF, ssb64_fx_mid(ssb64_fx_hitbox_pos(hb), c), 0, 0.0F, damage);
        }
    }
    ssb64_sfx_hit(w, ft, hb->game);   // ref: ftMainPlayHitSFX
}

// ref: itprocess.c itProcessUpdateDamageStatWeapon: a weapon's hit on an item's damage collision
static void item_damaged_by_weapon(World *w, Entity *it, Entity *wp, u32 i)
{
    SSB64Weapon *x = ssb64_weapon(it), *wx = ssb64_weapon(wp);
    s32 damage = ssb64_weapon_damage(wp);
    record(wp, (s8)entity_index(w, it), HIT_DAMAGE, 7);   // wpProcessUpdateHitInteractStats
    if (wx->hit_normal_damage < damage) wx->hit_normal_damage = damage;
    if (x->damage_status == SSB64_HITSTATUS_NORMAL) {
        x->damage_queue += damage;
        if (x->damage_highest < damage) {
            x->damage_highest = damage;
            f32 vel = (wp->kin.ch[KIN_SELF].x < 0.0F) ? -wp->kin.ch[KIN_SELF].x : wp->kin.ch[KIN_SELF].x;
            if (vel < 5.0F) x->damage_lr = (it->posture.pos.x < wp->posture.pos.x) ? +1 : -1;
            else x->damage_lr = (wp->kin.ch[KIN_SELF].x < 0.0F) ? +1 : -1;
            x->damage_by = (s8)article_credit(w, entity_index(w, wp));   // damage_gobj = the weapon's owner
        }
        if (ssb64_fx_live(w) && wx->is_hitlag_victim) {
            Vec3 c = v3_add(it->posture.pos, x->damage_offset);
            ssb64_fx_at(w, it, SSB64_EFX_SET_OFF, ssb64_fx_mid(ssb64_fx_hitbox_pos(&wp->hit.hb[i % SM_HITBOXES]), c), 0, 0.0F, damage);
        }
    }
    ssb64_sfx_play(w, wp, ssb64_weapon_hit_fgm(w, wp));   // func_800269C0(attack_coll->fgm_id)
}

// ref: itprocess.c itProcessUpdateDamageStatItem: another item's hit on an item's damage collision (is_allow_knockback: none of
// the common items)
static void item_damaged_by_item(World *w, Entity *it, Entity *o, u32 i)
{
    SSB64Weapon *x = ssb64_weapon(it), *ox = ssb64_weapon(o);
    s32 damage = ssb64_weapon_damage(o);
    record(o, (s8)entity_index(w, it), HIT_DAMAGE, 7);   // itProcessSetHitInteractStats (no can_rehit_item: never DamageRehit)
    if (ox->hit_normal_damage < damage) ox->hit_normal_damage = damage;
    f32 vx = o->kin.ch[KIN_SELF].x, vel = (vx < 0.0F) ? -vx : vx;
    if (vel < 5.0F) ox->hit_lr = (it->posture.pos.x < o->posture.pos.x) ? -1 : +1;
    else ox->hit_lr = (vx < 0.0F) ? -1 : +1;
    if (x->damage_status == SSB64_HITSTATUS_NORMAL) {
        x->damage_queue += damage;
        if (x->damage_highest < damage) {
            x->damage_highest = damage;
            if (vel < 5.0F) x->damage_lr = (it->posture.pos.x < o->posture.pos.x) ? +1 : -1;
            else x->damage_lr = (vx < 0.0F) ? +1 : -1;
            x->damage_by = ox->owner_none ? -1 : (s8)article_credit(w, entity_index(w, o));   // damage_gobj = its owner
        }
        if (ssb64_fx_live(w) && ox->is_hitlag_victim) {
            Vec3 c = v3_add(it->posture.pos, x->damage_offset);
            ssb64_fx_at(w, it, SSB64_EFX_SET_OFF, ssb64_fx_mid(ssb64_fx_hitbox_pos(&o->hit.hb[i % SM_HITBOXES]), c), 0, 0.0F, damage);
        }
    }
    ssb64_sfx_play(w, o, ssb64_weapon_hit_fgm(w, o));   // func_800269C0(attack_coll->fgm_id)
}

// ref: itprocess.c itProcessSearchHitFighter (gmCollisionCheckFighterAttackItemDamageCollide: gmCollisionTestRectangle on the
// item's damage collision, its size over the DObj's scale), then itProcessSearchHitWeapon's hurtbox check (the item has
// no hitbox that clanks)
static void item_detect_attacks(World *w, Entity *it)
{
    SSB64Weapon *x = ssb64_weapon(it);
    if (x->damage_status == SSB64_HITSTATUS_NONE || x->is_hold) return;
    s8 ii = (s8)entity_index(w, it);
    Entity *owner = x->owner_none ? NULL : article_owner(w, it);
    for (s32 f = 0; f < w->nentities; f++) {
        Entity *ft = &w->entities[f];
        if (ft->kind != SM_KIND_FIGHTER || ft->game != SM_GAME_SSB64) continue;
        SSB64Ext *fx = ssb64_ext(ft);
        if ((ft == owner && !x->is_damage_all) || fx->is_catchstatus || fx->is_ghost) continue;
        if (owner && ssb64_teammates(w, owner, ft)) continue;
        if (owner && fx->throw_partner >= 0 && &w->entities[fx->throw_partner] == owner) continue;
        for (s32 i = 0; i < SM_HITBOXES; i++) {
            const Hitbox *hb = &ft->hit.hb[i];
            if (hb->state == SM_HB_OFF || hb->state == SM_HB_NEW || (hb->flags & SM_HBF_GRAB)) continue;
            if (!((it->situation == SM_AIR) ? (hb->flags & SM_HBF_AIR) : (hb->flags & SM_HBF_GROUND))) continue;
            if (!hitbox_may_hit(hb, ii)) continue;
            if (x->damage_status == SSB64_HITSTATUS_INTANGIBLE) continue;
            Vec3 c = v3_add(it->posture.pos, x->damage_offset);
            if (hit_test_box(NULL, x->scale, hb->pos, hb->pos_prev, hb->state == SM_HB_SWEPT, hb->radius, c, x->damage_size))
                item_damaged_by(w, it, (u32)i, ft);
        }
    }
    // ref: itProcessSearchHitItem's damage check (the items' hitboxes on this one's damage collision; their clanks: not here)
    for (s32 k = 0; k < w->nentities && x->damage_status != SSB64_HITSTATUS_INTANGIBLE; k++) {
        Entity *o = &w->entities[k];
        if (o == it || o->kind != SM_KIND_ARTICLE || o->game != SM_GAME_SSB64 || !ssb64_wp_is_item(o->art.kind)) continue;
        SSB64Weapon *ox = ssb64_weapon(o);
        Entity *oowner = ox->owner_none ? NULL : article_owner(w, o);
        if ((oowner == owner && !x->is_damage_all) || ox->attack_state == ATK_OFF || ox->is_hold || !(ox->interact_mask & 4)) continue;
        const HitRecord *r = record_of(o, ii);
        if (r && r->flags) continue;
        s32 count = ox->attack_count < 2 ? ox->attack_count : 2;
        for (s32 i = 0; i < count; i++) {
            const Hitbox *hb = &o->hit.hb[i];
            Vec3 c = v3_add(it->posture.pos, x->damage_offset);
            if (hit_test_box(NULL, x->scale, hb->pos, hb->pos_prev, hb->state == SM_HB_SWEPT, hb->radius, c, x->damage_size)) {
                item_damaged_by_item(w, it, o, (u32)i);
                break;
            }
        }
    }
    for (s32 k = 0; k < w->nentities && x->damage_status != SSB64_HITSTATUS_INTANGIBLE; k++) {   // weapons
        Entity *wp = &w->entities[k];
        if (wp->kind != SM_KIND_ARTICLE || wp->game != SM_GAME_SSB64 || ssb64_wp_is_item(wp->art.kind)) continue;
        SSB64Weapon *wx = ssb64_weapon(wp);
        if ((article_owner(w, wp) == owner && !x->is_damage_all) || wx->attack_state == ATK_OFF || wx->is_hold ||
            !(wx->interact_mask & 4) /* GMHITCOLLISION_FLAG_ITEM */)
            continue;
        const HitRecord *r = record_of(wp, ii);
        if (r && r->flags) continue;
        s32 count = wx->attack_count < 2 ? wx->attack_count : 2;
        for (s32 i = 0; i < count; i++) {
            const Hitbox *hb = &wp->hit.hb[i];
            Vec3 c = v3_add(it->posture.pos, x->damage_offset);
            if (hit_test_box(NULL, x->scale, hb->pos, hb->pos_prev, hb->state == SM_HB_SWEPT, hb->radius, c, x->damage_size)) {
                item_damaged_by_weapon(w, it, wp, (u32)i);
                break;
            }
        }
    }
}

// Every pair once a frame, run by the first weapon's Detect (all fighters have detected by then:
// they hold the lower slots): for each weapon in list order, the weapons after it.
void ssb64_weapon_detect(World *w, Entity *wp)
{
    if (ssb64_wp_is_item(wp->art.kind) && ssb64_weapon_desc_of(wp)->proc_damage) item_detect_attacks(w, wp);
    for (s32 i = 0; i < entity_index(w, wp); i++)
        if (w->entities[i].kind == SM_KIND_ARTICLE && w->entities[i].game == SM_GAME_SSB64) return;
    s32 order[SM_MAX_ENTITIES];
    s32 n = weapons_in_order(w, order);
    for (s32 t = 0; t < n; t++) {
        Entity *self = &w->entities[order[t]];
        if (self->kind != SM_KIND_ARTICLE || !setoff_ready(self)) continue;
        for (s32 o = t + 1; o < n; o++) {
            Entity *other = &w->entities[order[o]];
            if (other->kind != SM_KIND_ARTICLE || !setoff_ready(other)) continue;
            if (self->link.owner == other->link.owner) continue;
            const HitRecord *ro = record_of(other, (s8)order[t]), *rs = record_of(self, (s8)order[o]);
            if ((ro && (ro->flags & SM_REC_CLANK)) || (rs && (rs->flags & SM_REC_CLANK))) continue;
            const SSB64Weapon *xs = ssb64_cweapon(self), *xo = ssb64_cweapon(other);
            bool met = false;
            for (s32 i = 0; i < xo->attack_count && i < 2 && !met; i++)
                for (s32 j = 0; j < xs->attack_count && j < 2 && !met; j++)
                    if (ssb64_hit_test_clank(&other->hit.hb[i], &self->hit.hb[j])) {
                        weapons_meet(w, other, (u32)i, self, (u32)j);
                        met = true;
                    }
        }
    }
}

// --- Resolve (ref: wpprocess.c wpProcessProcHitCollisions) ------------------------------------------

void ssb64_weapon_resolve(World *w, Entity *wp)
{
    SSB64Weapon *x = ssb64_weapon(wp);
    const SSB64WeaponDesc *d = ssb64_weapon_desc_of(wp);
    if (!d) return;
    if (x->damage_queue != 0) {   // ref: itProcessProcHitCollisions
        if (ssb64_item_is_common(wp->art.kind)) ssb64_item_take_damage(wp);   // percent_damage
        x->damage_lag = x->damage_queue;
        if (d->proc_damage && d->proc_damage(w, wp)) { ssb64_weapon_destroy(w, wp); return; }
        d = ssb64_weapon_desc_of(wp);   // (it may have changed status: the explosion)
    }
    if ((x->hit_normal_damage != 0) || (x->hit_refresh_damage != 0)) {
        if (d->proc_hit && d->proc_hit(w, wp)) { ssb64_weapon_destroy(w, wp); return; }
    }
    if (x->hit_shield_damage != 0) {
        bool hopped = false;
        if (x->can_hop && wp->situation == SM_AIR && x->shield_collide_angle < WEAPON_HOP_ANGLE_DEFAULT) {
            x->shield_collide_angle -= F_CST_DTOR32(90.0F);
            if (x->shield_collide_angle < 0.0F) x->shield_collide_angle = 0.0F;
            if (d->proc_hop && d->proc_hop(w, wp)) { ssb64_weapon_destroy(w, wp); return; }
            hopped = true;
        }
        if (!hopped && d->proc_shield && d->proc_shield(w, wp)) { ssb64_weapon_destroy(w, wp); return; }
    }
    if (x->hit_attack_damage != 0) {
        if (d->proc_setoff && d->proc_setoff(w, wp)) { ssb64_weapon_destroy(w, wp); return; }
    }
    if (article_take_reflect(w, wp)) {   // owner, team, player and handicap become the reflector's
        Entity *by = article_owner(w, wp);
        x->player = by ? by->fighter.port : WEAPON_PORT_DEFAULT;
        if (d->proc_reflector && d->proc_reflector(w, wp)) { ssb64_weapon_destroy(w, wp); return; }
        if (by && by->game != SM_GAME_SSB64) {
            // another game's reflector (sm_xhit.h): its damage multiplier, SSB64's cap
            if (!x->is_static_damage) x->damage = (s32)((x->damage * wp->art.dmg_mul) + 0.999F);
            if (x->damage > WEAPON_REFLECT_TIME_DEFAULT) x->damage = WEAPON_REFLECT_TIME_DEFAULT;
        } else if (!x->is_static_damage) {
            x->damage = (s32)((x->damage * WEAPON_REFLECT_MUL_DEFAULT) + WEAPON_REFLECT_ADD_DEFAULT);
            if (x->damage > WEAPON_REFLECT_TIME_DEFAULT) x->damage = WEAPON_REFLECT_TIME_DEFAULT;
        }
    }
    if (x->absorb_by >= 0) {   // absorb_gobj is never cleared (the game's own behaviour)
        if (d->proc_absorb && d->proc_absorb(w, wp)) { ssb64_weapon_destroy(w, wp); return; }
    }
    if (x->damage_lag != 0) x->hitlag_tics = ssb64_hitlag(w, x->damage_lag, SSB64_ST_WAIT, 1.0F);   // the item's own hitlag
    x->damage_highest = x->damage_queue = x->damage_lag = 0;
    x->hit_normal_damage = x->hit_refresh_damage = x->hit_attack_damage = x->hit_shield_damage = 0;
    wp->art.outcome = 0;
    wp->art.by = SM_NO_ENTITY;
    sync_hitboxes(wp);
}

// --- the projectile interface's entry points (GameModule.article) ------------------------------------

static void art_reflect(World *w, Entity *a, u32 hb, Entity *by, const ReflectParams *p)
{
    (void)w, (void)hb, (void)by, (void)p;   // article_reflect recorded it; the Resolve takes it
    (void)a;
}

static void art_absorb(World *w, Entity *a, u32 hb, Entity *by)
{
    (void)hb;
    ssb64_weapon(a)->absorb_by = (s8)entity_index(w, by);
}

static void art_clank(World *w, Entity *a, u32 hb, Entity *other, u32 ohb)
{
    (void)w, (void)hb, (void)other, (void)ohb;
    SSB64Weapon *x = ssb64_weapon(a);
    s32 d = ssb64_weapon_damage(a);
    if (x->hit_attack_damage < d) x->hit_attack_damage = d;
}

const ArticleRules kSSB64ArticleRules = {
    .destroy = ssb64_weapon_destroy, .reflect = art_reflect, .absorb = art_absorb, .clank = art_clank,
};

// --- fighters' reflectors ----------------------------------------------------------------------------

void ssb64_reflector_on(World *w, Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    x->special_coll = ssb64_char(w, e)->special_coll;
    if (!x->special_coll) return;
    DataPtr sc = data_ptr(arena(w), x->special_coll);
    x->is_reflect = 1;
    Reflector *r = &e->hit.reflect;
    r->mode = SM_RFL_REFLECT;
    r->keep_owner = 0;
    r->bone = (s16)FTSpecialColl_joint_id(sc);
    r->offset = v3(FTSpecialColl_offset_x(sc), FTSpecialColl_offset_y(sc), FTSpecialColl_offset_z(sc));
    r->dmg_mul = WEAPON_REFLECT_MUL_DEFAULT;
    r->speed_mul = 1.0F;
    r->max_damage = FTSpecialColl_damage_resist(sc);
    ssb64_reflector_place(w, e);
}

// ref: ftNessSpecialLwInitVars (fp->is_absorb = TRUE; fp->special_coll = the absorber's FTSpecialColl): the
// absorber is the same sphere test as a reflector (test_special), so the core's Reflector carries it too,
// in SM_RFL_ABSORB mode (for other games' projectiles, sm_xhit.h)
void ssb64_absorber_on(World *w, Entity *e, vaddr32 coll)
{
    SSB64Ext *x = ssb64_ext(e);
    x->special_coll = coll;
    if (!coll) return;
    DataPtr sc = data_ptr(arena(w), coll);
    x->is_absorb = 1;
    Reflector *r = &e->hit.reflect;
    r->mode = SM_RFL_ABSORB;
    r->keep_owner = 0;
    r->bone = (s16)FTSpecialColl_joint_id(sc);
    r->offset = v3(FTSpecialColl_offset_x(sc), FTSpecialColl_offset_y(sc), FTSpecialColl_offset_z(sc));
    r->dmg_mul = 1.0F;
    r->speed_mul = 1.0F;
    r->max_damage = 0;
    ssb64_reflector_place(w, e);
}

void ssb64_reflector_off(Entity *e)
{
    SSB64Ext *x = ssb64_ext(e);
    x->is_reflect = x->is_absorb = 0;
    e->hit.reflect.mode = 0;
}

void ssb64_reflector_place(World *w, Entity *e)
{
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    Reflector *r = &e->hit.reflect;
    if (!r->mode || r->bone < 0 || r->bone >= SSB64_JOINTS || !x->special_coll) return;
    r->pos = mat43_apply(&x->world[r->bone], r->offset);
    // The world radius (the volume is a sphere of FTSpecialColl.size in the joint's space)
    r->radius = FTSpecialColl_size_x(data_ptr(arena(w), x->special_coll)) * mat43_row_scale(&x->world[r->bone]).x;
}

// --- trace export (probes/TRACE.md §2.2, as probes/n64/ssb64_probe.c dump_items prints it) ---------

static void f3(FILE *o, const char *k, Vec3 v) { fprintf(o, "\"%s\":[%.9g,%.9g,%.9g]", k, v.x, v.y, v.z); }

void ssb64_trace_items(const World *w, FILE *o)
{
    s32 order[SM_MAX_ENTITIES];
    s32 n = weapons_in_order(w, order);
    if (!n) return;
    fputs(",\"items\":[", o);
    for (s32 k = 0; k < n; k++) {
        const Entity *e = &w->entities[order[k]];
        const SSB64Weapon *x = ssb64_cweapon(e);
        const SSB64WeaponDesc *d = ssb64_weapon_desc(e->art.kind);
        s32 owner = ssb64_item_is_common(e->art.kind) ? ssb64_item_trace_owner(e) : article_credit_port(w, order[k]);
        fprintf(o, "%s{\"id\":%u,\"kind\":%d,\"kind_name\":\"%s\",\"owner\":%d,", k ? "," : "", e->art.id, e->art.kind,
                d ? d->name : "", owner);
        f3(o, "pos", e->art.kind == SSB64_WP_ITEM_LINKBOMB ? ssb64_link_bomb_trace_pos(e)
                     : ssb64_item_is_common(e->art.kind) ? ssb64_item_trace_pos(w, e) : e->posture.pos);
        fputc(',', o);
        f3(o, "vel", e->kin.ch[KIN_SELF]);
        fprintf(o, ",\"facing\":%d,\"ground\":%s,\"hitlag\":%d,\"hitboxes\":[", e->posture.facing,
                e->situation == SM_GROUND ? "true" : "false",
                ssb64_wp_is_item(e->art.kind) ? (x->hitlag_tics != 0) : x->is_hitlag_weapon);
        for (s32 i = 0; x->attack_state != ATK_OFF && i < x->attack_count && i < 2; i++) {
            const Hitbox *hb = &e->hit.hb[i];
            fprintf(o, "%s{\"id\":%d,\"group\":0,", i ? "," : "", i);
            f3(o, "pos", hb->pos);
            fputc(',', o);
            f3(o, "pos_prev", hb->pos_prev);
            fprintf(o, ",\"size\":%.9g,\"damage\":%d,\"angle\":%d,\"kbg\":%u,\"bkb\":%u,\"wkb\":%u,\"element\":%d,"
                       "\"shield_damage\":%d,\"hit\":[",
                    x->size, (s32)((x->damage * x->stale) + 0.999F), x->angle, x->kbs, x->kbb, x->kbw, x->element, x->shield_damage);
            int nh = 0;
            const HitRecord *rec = e->hit.hb[0].rec;
            for (int r = 0; r < WEAPON_ATTACK_RECORDS; r++) {
                if (rec[r].victim < 0 || !(rec[r].flags & (SM_REC_HURT | SM_REC_SHIELD))) continue;
                const Entity *v = &w->entities[rec[r].victim];
                if (v->kind != SM_KIND_FIGHTER) continue;
                fprintf(o, "%s%d", nh++ ? "," : "", v->fighter.port);
            }
            fprintf(o, "],\"x\":{\"ssb64\":{\"state\":%d,", x->attack_state);
            f3(o, "offset", x->offsets[i]);
            fputs("}}}", o);
        }
        fprintf(o, "],\"x\":{\"ssb64\":{\"damage\":%d,\"stale\":%.9g,\"priority\":%d,\"interact_mask\":%u,"
                   "\"can\":{\"setoff\":%d,\"rehit_fighter\":%d,\"hop\":%d,\"reflect\":%d,\"absorb\":%d,\"shield\":%d},"
                   "\"motion_attack_id\":%d,\"motion_count\":%u,\"group_id\":%u,\"vel_ground\":%.9g,\"floor_line\":%d,",
                x->damage, x->stale, x->priority, x->interact_mask, x->can_setoff, x->can_rehit_fighter, x->can_hop,
                x->can_reflect, x->can_absorb, x->can_shield, x->motion_attack_id, x->motion_count, x->group_id,
                x->vel_ground, e->coll.floor_line);
        if (ssb64_item_is_common(e->art.kind)) ssb64_item_trace_x(e, o);
        f3(o, "rotate", x->rotate);
        fputc(',', o);
        f3(o, "scale", x->scale);
        fprintf(o, ",\"attack_state\":%d,\"records\":[", x->attack_state);
        int nr = 0;
        const HitRecord *rec = e->hit.hb[0].rec;
        for (int r = 0; r < WEAPON_ATTACK_RECORDS; r++) {
            if (rec[r].victim < 0) continue;
            const Entity *v = &w->entities[rec[r].victim];
            fprintf(o, "%s{", nr++ ? "," : "");
            if (v->kind == SM_KIND_FIGHTER) fprintf(o, "\"victim\":%d", v->fighter.port);
            else fprintf(o, "\"victim_item\":%u", v->art.id);
            fprintf(o, ",\"sm_flags\":%u,\"rehit\":%u}", rec[r].flags, rec[r].rehit);
        }
        fputs("]}}}", o);
    }
    fputc(']', o);
}
