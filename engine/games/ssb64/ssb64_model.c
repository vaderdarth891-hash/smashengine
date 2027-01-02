// ssb64_model.c — SSB64 fighter/stage models and UI sprites -> render model (ssb64_model.h).
// Render-side import only.
#include "ssb64_model.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gen/ssb64_demo_events.h"
#include "gen/ssb64_motion_names.h"
#include "gen/ssb64_render_data.h"
#include "ssb64_anim.h"
#include "ssb64_gbi.h"
#include "ssb64_stage.h"

#define DOBJ_ARRAY_MAX 18   // DObjDesc list terminator id (ref: src/sys/objtypes.h)

static double now_ms(void)
{
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec * 1e-6;
}

static u32 rd32(const GbiMem *m, u32 v)
{
    const u8 *p = gbi_ptr(m, v, 4);
    return p ? be_u32(p) : 0;
}

// An arena copy of what the loader has loaded so far (ssb64_rom_take_arena), for bounds-checked
// reads. The loader's arena is left empty.
static bool take_mem(GbiMem *gm)
{
    u32 used = 0;
    u8 *mem = ssb64_rom_take_arena(&used);
    gm->mem = mem;
    gm->base = SSB64_VADDR_BASE;
    gm->size = used;
    return mem != NULL;
}
static void free_mem(GbiMem *gm)
{
    free((void *)gm->mem);
    memset(gm, 0, sizeof *gm);
}

// --- fighters -------------------------------------------------------------------------------------

// ref: src/sc/scsubsys/scsubsysdata.c:dSCSubsysFighterScales (nFTKind order)
static const f32 kDemoScale[12] = { 1.25F, 1.15F, 1.00F, 1.03F, 1.21F, 1.33F, 1.05F, 1.07F, 1.22F, 1.20F, 1.26F, 1.30F };
f32 ssb64_demo_scale(s32 kind) { return kind >= 0 && kind < 12 ? kDemoScale[kind] : 1.0F; }

s32 ssb64_css_selected_demo(s32 kind)
{
    // ref: src/mn/mnplayers/mnplayersvs.c:mnPlayersVSGetStatusSelected
    switch (kind) {
    case 1: case 3: return SSB64_DEMO_WIN4;                       // Fox, Samus
    case 2: case 4: case 5: case 7: return SSB64_DEMO_WIN1;       // Donkey, Luigi, Link, Captain
    case 6: case 10: case 11: return SSB64_DEMO_WIN2;             // Yoshi, Purin, Ness
    case 0: case 8: return SSB64_DEMO_WIN3;                       // Mario, Kirby
    default: return SSB64_DEMO_WIN1;
    }
}

static void clip_free(Clip *c)
{
    if (!c) return;
    for (u16 i = 0; i < c->ntracks; i++) free((void *)c->tracks[i].seg);
    free((void *)c->tracks);
    free(c);
}

// Motion-script words per opcode (as ssb64_script.c; ref: src/ft/ftmain.c:ftMainParseMotionEvent).
static const u8 kWords[52] = {
    1, 1, 1, 5, 5, 1, 1, 2, 1, 1, 1, 1, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 4, 1, 1, 2, 1, 2, 1, 4, 4, 1, 1, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1,
};
enum { EV_END = 0, EV_SYNCWAIT = 1, EV_ASYNCWAIT = 2, EV_LOOPBEGIN = 32, EV_LOOPEND = 33, EV_SUBROUTINE = 34,
       EV_RETURN = 35, EV_GOTO = 36, EV_PAUSE = 37, EV_SETMODELPART = 40, EV_RESETMODELPART = 41,
       EV_HIDEMODELPART = 42, EV_SETTEXTUREPART = 43 };
#define TIMELINE_FRAMES 900
#define TIMELINE_EVENTS 96

// A part command's word as a part event (ftMainParseMotionEvent: SetModelPartID, ResetModelPartAll, HideModelPartAll,
// SetTexturePartID). False: another command.
static bool part_event(u32 w, f32 frame, SSB64PartEvent *out)
{
    switch (w >> 26) {
    case EV_SETMODELPART: {
        s32 j = (s32)((w >> 19) & 0x7F), id = (s32)(w & 0x7FFFF);
        if (j & 0x40) j -= 0x80;          // s32 joint_id : 7
        if (id & 0x40000) id -= 0x80000;  // s32 modelpart_id : 19
        *out = (SSB64PartEvent){ (u16)frame, SSB64_PEV_MODELPART, (s8)j, (s8)(id < -1 ? -1 : id > 127 ? 127 : id) };
        return true;
    }
    case EV_RESETMODELPART: *out = (SSB64PartEvent){ (u16)frame, SSB64_PEV_RESET, 0, 0 }; return true;
    case EV_HIDEMODELPART: *out = (SSB64PartEvent){ (u16)frame, SSB64_PEV_HIDE, 0, 0 }; return true;
    case EV_SETTEXTUREPART: *out = (SSB64PartEvent){ (u16)frame, SSB64_PEV_TEXPART, (s8)((w >> 20) & 0x3F), (s8)(w & 0x7F) }; return true;
    default: return false;
    }
}

// The cosmetic part events of one motion script, by frame (the main thread only; a parallel thread
// is not followed). ref: src/ft/ftmain.c:ftMainParseMotionEvent.
static SSB64PartTimeline scan_script(const GbiMem *gm, u32 entry)
{
    SSB64PartTimeline tl = { NULL, 0, 0, NULL };
    SSB64FxEvent fx[TIMELINE_EVENTS];
    u32 nfx = 0;
    SSB64PartEvent ev[TIMELINE_EVENTS];
    u32 n = 0, stack[8], loop_pc[4];
    s32 sp = 0, lp = 0, loop_n[4];
    f32 frame = 0.0F;
    u32 pc = entry;
    for (int guard = 0; guard < 20000 && pc && n < TIMELINE_EVENTS && frame <= TIMELINE_FRAMES; guard++) {
        u32 w = rd32(gm, pc), op = w >> 26, value = w & 0x3FFFFFF;
        if (op >= 52) break;
        u32 next = pc + 4 * kWords[op];
        switch (op) {
        case EV_END: pc = 0; continue;
        case EV_PAUSE: pc = 0; continue;
        case EV_SYNCWAIT: frame += (f32)value; break;
        case EV_ASYNCWAIT: if ((f32)value > frame) frame = (f32)value; break;
        case EV_LOOPBEGIN:
            if (lp < 4) { loop_pc[lp] = next; loop_n[lp] = (s32)value; lp++; }
            break;
        case EV_LOOPEND:
            if (lp > 0 && --loop_n[lp - 1] > 0) { pc = loop_pc[lp - 1]; continue; }
            if (lp > 0) lp--;
            break;
        case EV_SUBROUTINE:
            if (sp < 8) stack[sp++] = next;
            pc = rd32(gm, pc + 4);
            continue;
        case EV_RETURN:
            pc = sp > 0 ? stack[--sp] : 0;
            continue;
        case EV_GOTO: pc = rd32(gm, pc + 4); continue;
        case EV_SETMODELPART: case EV_RESETMODELPART: case EV_HIDEMODELPART: case EV_SETTEXTUREPART:
            part_event(w, frame, &ev[n++]);
            break;
        case 38: case 39:
            if (nfx < TIMELINE_EVENTS) {
                fx[nfx].frame = (u16)frame;
                for (u32 k = 0; k < 4; k++) fx[nfx].w[k] = rd32(gm, pc + 4 * k);
                nfx++;
            }
            break;
        default: break;
        }
        pc = next;
    }
    if (n) {
        SSB64PartEvent *e = malloc(sizeof *e * n);
        memcpy(e, ev, sizeof *e * n);
        tl.ev = e;
        tl.n = (u16)n;
    }
    if (nfx) {
        SSB64FxEvent *e = malloc(sizeof *e * nfx);
        if (e) memcpy(e, fx, sizeof *e * nfx), tl.fx = e, tl.nfx = (u16)nfx;
    }
    return tl;
}

// The initial render state the fighter drawer sets (ref: src/ft/ftdisplaymain.c:ftDisplayMainProcDisplay:
// 2-cycle, G_ZBUFFER | G_SHADE | G_CULL_BACK | G_LIGHTING | G_SHADING_SMOOTH, G_RM_FOG_PRIM_A +
// G_RM_AA_ZB_OPA_SURF2).
#define FT_GEOM (0x1u | 0x4u | 0x400u | 0x20000u | 0x200000u)
#define FT_OM_H ((1u << 20) | (2u << 12))
#define FT_OM_L (0x8u | 0x10u | 0x20u | 0x40u | 0x2000u | (1u << 20) | (1u << 16) | (3u << 30) | (3u << 26) | (1u << 18))

// A joint's lists for one model part. two_list: the FTParts.flags form the drawer uses for it
// (ref: ftDisplayMainDrawDefault). The DObjDesc's lists use FTCommonPart.flags; a model part brings its
// own FTModelPart.flags (ref: src/ft/ftparam.c:ftParamSetModelPartID, parts->flags = modelpart->flags),
// so a two-list fighter can have one-list model parts (Yoshi's, Bowser's and Mewtwo's heads).
typedef struct PartSrc { u32 dl, mobjsubs, costume; bool two_list; u32 acc; } PartSrc;   // acc: the costume accessory drawn with this joint, 0 none

// Build the joint's material objects: its MObjSubs with the costume animation at frame = costume,
// and texture part `tex_mobj` (the MObj index, -1 none) showing texture `tex_id`.
static s32 build_mobjs(const GbiMem *gm, const PartSrc *ps, s32 costume, s32 tex_mobj, s32 tex_id, s32 tex_mobj2, s32 tex_id2,
                       GbiMObj *out)
{
    s32 n = 0;
    if (!ps->mobjsubs) return 0;
    for (u32 k = 0; n < GBI_MOBJ_MAX; k++) {
        u32 sub = rd32(gm, ps->mobjsubs + 4 * k);
        if (!sub) break;
        GbiMObj *mo = &out[n];
        if (!gbi_mobj_init(gm, sub, mo)) break;
        if (ps->costume) gbi_mobj_matanim(gm, rd32(gm, ps->costume + 4 * k), (f32)costume, mo);
        if ((s32)k == tex_mobj) mo->texture_id_curr = (f32)tex_id;
        if ((s32)k == tex_mobj2) mo->texture_id_curr = (f32)tex_id2;
        n++;
    }
    return n;
}

static s32 decode_part(Gbi *g, const GbiMem *gm, const PartSrc *ps, s32 j, s32 costume, s32 tex_mobj, s32 tex_id, s32 tex_mobj2,
                       s32 tex_id2)
{
    if (!ps->dl) return -1;
    GbiMObj mobjs[GBI_MOBJ_MAX];
    s32 nm = build_mobjs(gm, ps, costume, tex_mobj, tex_id, tex_mobj2, tex_id2, mobjs);
    u32 part = rm_part_begin(g->out);
    g->dirty = true;
    memset(g->s.lcol, 0, 4);   // a part's light colours are its own MObjs' (white unless it sets them)
    memset(g->s.lamb, 0, 4);
    if (ps->two_list) {
        // ref: ftDisplayMainDrawDefault case 1: dls[0] in the parent's space before the joint's
        // matrix and before its MObjs, then the matrix, the MObjs and dls[1].
        u32 d0 = rd32(gm, ps->dl), d1 = rd32(gm, ps->dl + 4);
        if (d0) gbi_run(g, d0, (u8)RM_PARENT_SLOT(j));
        gbi_set_mobjs(g, mobjs, nm);
        g->dirty = true;
        if (d1) gbi_run(g, d1, (u8)j);
    } else {
        gbi_set_mobjs(g, mobjs, nm);
        gbi_run(g, ps->dl, (u8)j);
    }
    if (ps->acc) {   // FTAccessPart { joint_id, dl, mobjsubs, costume_matanim_joints }: Jigglypuff's bow and the like
        const PartSrc a = { rd32(gm, ps->acc + 4), rd32(gm, ps->acc + 8), rd32(gm, ps->acc + 12), false, 0 };
        if (a.dl) {
            const GbiState keep = g->s;
            GbiVtx keep_v[GBI_VTX_MAX];
            memcpy(keep_v, g->v, sizeof keep_v);
            GbiMObj am[GBI_MOBJ_MAX];
            const s32 na = build_mobjs(gm, &a, costume, -1, 0, -1, 0, am);
            gbi_set_mobjs(g, am, na);
            g->dirty = true;
            gbi_run(g, a.dl, (u8)j);
            g->s = keep;
            memcpy(g->v, keep_v, sizeof g->v);
        }
    }
    rm_part_end(g->out, part);
    return g->out->p[part].ndraws ? (s32)part : -1;
}

// A fighter's files and tables: the FTData fields the loader reads (main and main-motion file ids,
// FTAttributes' offset in the main file, the main motion descs) and the first six submotion descs
// (the demo motions; file 0 none).
typedef struct SSB64FighterSrc {
    const char *name;
    s32 kind;
    u32 main_file, motion_file, attr_off;
    const SSB64MotionDesc *motions;
    s32 nmotions;
    u32 demo_file[SSB64_DEMO_MOTIONS], demo_flags[SSB64_DEMO_MOTIONS];
} SSB64FighterSrc;
static bool ssb64_fighter_model_load_src(SSB64FighterModel *m, const SSB64FighterSrc *s, s32 costume, char *err, size_t errlen);

// The order the colours are picked in -> the game files' costume frame (Link and Captain Falcon are rearranged).
static s32 costume_frame(s32 kind, s32 costume)
{
    if (costume == SSB64_COSTUME_METAL || costume == SSB64_COSTUME_POLY) return 0;
    static const u8 kLink[4] = { 0, 2, 3, 1 };              // green, red, blue, purple
    static const u8 kCaptain[6] = { 0, 4, 1, 3, 2, 5 };     // purple, grey, red, white, green, blue
    if (kind == 5 && costume >= 0 && costume < 4) return kLink[costume];
    if (kind == 7 && costume >= 0 && costume < 6) return kCaptain[costume];
    return costume;
}

bool ssb64_fighter_model_load(SSB64FighterModel *m, s32 kind, s32 costume, char *err, size_t errlen)
{
    if (kind < 0 || kind >= SM_ARRAY_COUNT(kSSB64Chars) || !kSSB64Chars[kind].motions) {
        memset(m, 0, sizeof *m);
        rm_init(&m->rm);
        snprintf(err, errlen, "fighter kind %d has no tables", (int)kind);
        return false;
    }
    const SSB64CharDesc *d = &kSSB64Chars[kind];
    SSB64FighterSrc s = { d->name, kind, d->main_file, d->motion_file, d->attr_off, d->motions, d->nmotions, { 0 }, { 0 } };
    for (int i = 0; i < SSB64_DEMO_MOTIONS; i++) {
        s.demo_file[i] = kSSB64DemoMotions[kind][i].anim_file;
        s.demo_flags[i] = kSSB64DemoMotions[kind][i].flags;
    }
    if (kind == 0 && costume == SSB64_COSTUME_METAL) {   // Metal Mario's main data (it points at his model); Mario's motions
        s.main_file = llMMarioMainFileID;
        s.attr_off = 0x2A8;                               // (ref: decomp ftdata.c dFTMMarioData o_attributes)
    }
    if (costume == SSB64_COSTUME_POLY && kind >= 0 && kind < 12) {
        u32 file, off;
        ssb64_poly_main(kind, &file, &off);
        s.main_file = file, s.attr_off = off;
    }
    return ssb64_fighter_model_load_src(m, &s, costume, err, errlen);
}

static bool ssb64_fighter_model_load_src(SSB64FighterModel *m, const SSB64FighterSrc *d, s32 costume, char *err, size_t errlen)
{
    double t0 = now_ms();
    memset(m, 0, sizeof *m);
    rm_init(&m->rm);
    m->kind = d->kind;
    m->costume = costume;
    costume = costume_frame(d->kind, costume);   // (from here: the files' frame)
    for (int j = 0; j < SSB64_JOINTS; j++)
        for (int a = 0; a < SSB64_MODELPART_IDS; a++)
            for (int b = 0; b < SSB64_TEXPART_IDS; b++) m->part[j][a][b] = -1;
    m->texpart_joint[0] = m->texpart_joint[1] = -1;
    m->pair_joint = -1;
    m->skel_joint = -1;
    for (int a = 0; a < 4; a++)
        for (int j = 0; j < SSB64_JOINTS; j++) m->skel_part[a][j] = -1;
    for (int a = 0; a < SSB64_TEXPART_IDS; a++)
        for (int b = 0; b < SSB64_TEXPART_IDS; b++) m->pair_part[a][b] = -1;
    if (!d->motions || d->nmotions <= 0) {
        snprintf(err, errlen, "%s has no motion table", d->name);
        return false;
    }
    ssb64_rom_reset_arena();
    vaddr32 attr_v = ssb64_file_load(d->main_file);
    vaddr32 mainmotion = ssb64_file_load(d->motion_file);
    if (!attr_v || !mainmotion) {
        ssb64_rom_reset_arena();
        snprintf(err, errlen, "could not load %s's files", d->name);
        return false;
    }
    attr_v += d->attr_off;
    ssb64_skel_build(&m->skel, NULL, attr_v, d->motions, d->nmotions);
    for (int i = 0; i < SSB64_DEMO_MOTIONS; i++) {
        m->demo_flags[i] = d->demo_flags[i];
        if (d->demo_file[i])
            m->demo[i] = (Clip *)ssb64_clip_load(d->demo_file[i], ssb64_skel_stream_count(&m->skel, d->demo_flags[i]));
    }
    GbiMem gm;
    take_mem(&gm);

    // Cosmetic part events of every motion.
    m->nmotions = d->nmotions;
    m->motion = malloc(sizeof *m->motion * (size_t)d->nmotions);
    memcpy(m->motion, d->motions, sizeof *m->motion * (size_t)d->nmotions);
    m->mclip = calloc((size_t)d->nmotions, sizeof *m->mclip);
    m->timeline = calloc((size_t)d->nmotions, sizeof *m->timeline);
    s32 max_mp[SSB64_JOINTS];
    u32 tex_used[SSB64_TEXPARTS] = { 0 };   // texture ids each texture part is set to by some motion script
    bool pair_used[SSB64_TEXPART_IDS][SSB64_TEXPART_IDS] = { { true } };   // (texture of part 0, of part 1) a script reaches
    for (int j = 0; j < SSB64_JOINTS; j++) max_mp[j] = 0;
    for (s32 i = 0; i < d->nmotions; i++) {
        if (d->motions[i].script < 0) continue;
        bool dup = false;
        for (s32 k = 0; k < i && !dup; k++)
            if (d->motions[k].script == d->motions[i].script) { m->timeline[i] = m->timeline[k]; dup = true; }
        if (dup) continue;
        m->timeline[i] = scan_script(&gm, mainmotion + (u32)d->motions[i].script);
        s32 cur[SSB64_TEXPARTS] = { 0, 0 };
        for (u16 e = 0; e < m->timeline[i].n; e++) {
            const SSB64PartEvent *ev = &m->timeline[i].ev[e];
            if (ev->kind == SSB64_PEV_TEXPART && ev->a >= 0 && ev->a < SSB64_TEXPARTS && ev->b >= 0 && ev->b < SSB64_TEXPART_IDS) {
                cur[(int)ev->a] = ev->b;
                pair_used[cur[0]][cur[1]] = true;
            }
            if (ev->kind == SSB64_PEV_MODELPART && ev->a >= 0 && ev->a < SSB64_JOINTS && ev->b > max_mp[(int)ev->a])
                max_mp[(int)ev->a] = ev->b;
            if (ev->kind == SSB64_PEV_TEXPART && ev->a >= 0 && ev->a < SSB64_TEXPARTS && ev->b >= 0 && ev->b < SSB64_TEXPART_IDS)
                tex_used[(int)ev->a] |= 1u << ev->b;
        }
    }
    // ... and of the demo motions (the select and results screens' scripts, gen/ssb64_demo_events.h)
    for (s32 demo = 0; demo < SSB64_DEMO_MOTIONS; demo++) {
        s32 cur[SSB64_TEXPARTS] = { 0, 0 };
        for (u32 i = 0; i < SSB64_DEMO_NEV; i++) {
            SSB64PartEvent pe;
            if (kSSB64DemoEv[i].kind != d->kind || kSSB64DemoEv[i].demo != demo || !part_event(kSSB64DemoEv[i].w[0], 0.0F, &pe)) continue;
            if (pe.kind == SSB64_PEV_TEXPART && pe.a >= 0 && pe.a < SSB64_TEXPARTS && pe.b >= 0 && pe.b < SSB64_TEXPART_IDS) {
                cur[(int)pe.a] = pe.b;
                pair_used[cur[0]][cur[1]] = true;
                tex_used[(int)pe.a] |= 1u << pe.b;
            }
            if (pe.kind == SSB64_PEV_MODELPART && pe.a >= 0 && pe.a < SSB64_JOINTS && pe.b > max_mp[(int)pe.a]) max_mp[(int)pe.a] = pe.b;
        }
    }

    if (d->kind == 8) max_mp[SSB64_KIRBY_HAT_JOINT] = SSB64_MODELPART_IDS - 1;   // nFTKindKirby: every hat (no script sets them)
    const u8 *attr = gbi_ptr(&gm, attr_v, FTAttributes_SIZE);
    const u8 *cont = attr ? gbi_ptr(&gm, FTAttributes_commonparts_container_v(attr), FTCommonPartContainer_SIZE) : NULL;
    if (!cont) {
        free_mem(&gm);
        snprintf(err, errlen, "%s: no common parts", d->name);
        return false;
    }
    const u8 *cp = cont + FTCommonPartContainer_commonparts_OFF;   // commonparts[0]: high detail
    u32 dobjdesc = FTCommonPart_dobjdesc_v(cp), p_mobjsubs = FTCommonPart_p_mobjsubs_v(cp);
    u32 p_costume = FTCommonPart_p_costume_matanim_joints_v(cp);
    m->two_list = (FTCommonPart_flags(cp) & 0xF) == 1;
    u32 mpc = FTAttributes_modelparts_container_v(attr);
    u32 tpc = FTAttributes_textureparts_container_v(attr);
    u32 skel_v = FTAttributes_skeleton_v(attr);   // FTSkeleton **: [0] is a joint id, [1..3] the shock's skeleton lists
    if (skel_v) m->skel_joint = (s8)(rd32(&gm, skel_v) < SSB64_JOINTS ? (s32)rd32(&gm, skel_v) : -1);
    s32 tex_mobj[SSB64_JOINTS], tex_mobj2[SSB64_JOINTS];   // the MObj of the joint's first / second texture part (-1 none)
    for (int j = 0; j < SSB64_JOINTS; j++) tex_mobj[j] = tex_mobj2[j] = -1;
    u32 joint_tex[SSB64_JOINTS] = { 0 };   // the texture ids to import for each texture-part joint
    for (int k = 0; k < SSB64_TEXPARTS && tpc; k++) {
        const u8 *tp = gbi_ptr(&gm, tpc + (u32)k * FTTexturePart_SIZE, FTTexturePart_SIZE);
        if (!tp) break;
        s32 j = FTTexturePart_joint_id(tp);
        if (j <= 0 || j >= SSB64_JOINTS) continue;   // an unused slot is joint 0
        m->texpart_joint[k] = (s8)j;
        // (Fox's, Link's, Yoshi's, Pikachu's and Jigglypuff's two eyes are both on the head joint, each an MObj of it)
        if (tex_mobj[j] >= 0) tex_mobj2[j] = FTTexturePart_detail(tp, 0), m->pair_joint = (s8)j;
        else tex_mobj[j] = FTTexturePart_detail(tp, 0);
        joint_tex[j] |= tex_used[k] | 1u;
    }

    Gbi g;
    gbi_init(&g, &gm, &m->rm);
    gbi_reset_state(&g, FT_GEOM, FT_OM_H, FT_OM_L);
    // Env = the stage's light colour (ref: mpCollisionSetLightColorGetAlpha; white unless a stage or
    // colour animation tints it); the fighters' second combiner cycle multiplies by it.
    memset(g.s.env, 0xFF, 4);
    GbiVtx skel_vtx[4][GBI_VTX_MAX] = { 0 };
    for (int i = 0; SSB64_JOINT_COMMON + i < SSB64_JOINTS; i++) {
        const u8 *desc = gbi_ptr(&gm, dobjdesc + (u32)i * DObjDesc_SIZE, DObjDesc_SIZE);
        if (!desc || DObjDesc_id(desc) == DOBJ_ARRAY_MAX) break;
        int j = SSB64_JOINT_COMMON + i;
        PartSrc base = { DObjDesc_dl_v(desc), p_mobjsubs ? rd32(&gm, p_mobjsubs + 4u * (u32)i) : 0,
                         p_costume ? rd32(&gm, p_costume + 4u * (u32)i) : 0, m->two_list };
        u32 mpd = mpc ? rd32(&gm, mpc + 4u * (u32)i) : 0;   // FTModelPartDesc*, or none
        const u32 accp = FTAttributes_accesspart_v(attr);
        if (accp && m->costume != 0 && m->costume != SSB64_COSTUME_METAL && (s32)rd32(&gm, accp) == j) base.acc = accp;   // alts only
        // The joint's default model part is 0 only when its DObjDesc has a list: a joint whose only
        // lists are model parts (Ness's bat and yo-yo, Link's and Samus's swapped items, Fox's blaster)
        // starts hidden and shows when a motion script sets its part.
        // ref: src/ft/ftmanager.c:ftManagerMakeFighter (modelpart_id_base = joint->dl != NULL ? 0 : -1)
        m->default_mp[j] = (s8)(base.dl ? 0 : -1);
        GbiState st0 = g.s;
        // Donkey Kong's waist (joint 5, the fur trunks between his belly and his thighs) is wound against the back-face cull it is drawn with:
        // the select pose shows a hole where it is, and with the cull removed it fills with no stray faces. Drawn two-sided (the cull comes back
        // for the next joint). Why the original shows it is not known.
        const bool two_sided = d->kind == 2 && j == 5;   // nFTKindDonkey
        if (two_sided) st0.geom &= ~0x400u;              // (G_CULL_BACK)
        GbiMObj mo0[GBI_MOBJ_MAX];
        s32 nmo0 = g.nmobj;
        memcpy(mo0, g.mobj, sizeof mo0);
        s32 ntex = tex_mobj[j] >= 0 ? SSB64_TEXPART_IDS : 1;   // (ids no script sets stay unimported: part -1, drawn as 0)
        s32 nmp = mpd ? max_mp[j] + 1 : 1;
        if (nmp > SSB64_MODELPART_IDS) nmp = SSB64_MODELPART_IDS;
        GbiState after = g.s;
        bool have_after = false;
        // A joint's lists borrow vertices their parent's left in the buffer (the stitched elbows, waists and hands), so
        // every version starts from the same buffer, and the next joint gets the one the default part leaves.
        GbiVtx v0[GBI_VTX_MAX], vafter[GBI_VTX_MAX];
        memcpy(v0, g.v, sizeof v0);
        memcpy(vafter, g.v, sizeof vafter);
        for (s32 mp = 0; mp < nmp; mp++) {
            PartSrc ps = base;
            if (mpd) {
                const u8 *fp = gbi_ptr(&gm, mpd + (u32)(mp * 2) * FTModelPart_SIZE, FTModelPart_SIZE);
                if (!fp) break;
                ps.dl = FTModelPart_dl_v(fp);
                ps.mobjsubs = FTModelPart_mobjsubs_v(fp);
                ps.costume = FTModelPart_costume_matanim_joints_v(fp);
                ps.two_list = (FTModelPart_flags(fp) & 0xF) == 1;
                if (mp == 0 && !ps.dl) ps = base;
            }
            if (tex_mobj2[j] >= 0 && mp == 0) {
                // two texture parts on this joint: a part per (texture, texture) a script reaches
                for (s32 a = 0; a < SSB64_TEXPART_IDS; a++)
                    for (s32 b = 0; b < SSB64_TEXPART_IDS; b++) {
                        if (!pair_used[a][b]) continue;
                        g.s = st0;
                        memcpy(g.v, v0, sizeof g.v);
                        g.nmobj = nmo0;
                        memcpy(g.mobj, mo0, sizeof g.mobj);
                        s32 part = decode_part(&g, &gm, &ps, j, costume, tex_mobj[j], a, tex_mobj2[j], b);
                        m->pair_part[a][b] = (s16)part;
                        if (a == 0 && b == 0) { m->part[j][0][0] = (s16)part; after = g.s; have_after = true; memcpy(vafter, g.v, sizeof vafter); }
                    }
                continue;
            }
            for (s32 tx = 0; tx < ntex; tx++) {
                if (tex_mobj[j] >= 0 && !(joint_tex[j] >> tx & 1u)) continue;
                g.s = st0;
                memcpy(g.v, v0, sizeof g.v);
                g.nmobj = nmo0;
                memcpy(g.mobj, mo0, sizeof g.mobj);
                m->part[j][mp][tx] = (s16)decode_part(&g, &gm, &ps, j, costume, tex_mobj[j], tx, tex_mobj2[j], 0);
                if (mp == 0 && tx == 0) { after = g.s; have_after = true; memcpy(vafter, g.v, sizeof vafter); }
            }
        }
        if (skel_v) {
            // the shock's skeleton lists of this joint: ids 1..3, each FTSkeleton { dl | dls, flags }, drawn with the joint's MObjs
            for (s32 id = 1; id < 4; id++) {
                u32 arr = rd32(&gm, skel_v + 4u * (u32)id);
                const u8 *fs = arr ? gbi_ptr(&gm, arr + 8u * (u32)i, 8) : NULL;
                if (!fs) continue;
                PartSrc sp = base;
                sp.two_list = (fs[4] & 0xF) == 1;
                sp.dl = be_u32(fs);   // the list, or (kind 1) the pointer to the two lists
                if (!sp.dl) continue;
                g.s = st0;
                g.nmobj = nmo0;
                memcpy(g.mobj, mo0, sizeof g.mobj);
                memcpy(g.v, skel_vtx[id], sizeof g.v);   // each skeleton stitches to itself
                m->skel_part[id][j] = (s16)decode_part(&g, &gm, &sp, j, costume, -1, 0, -1, 0);
                memcpy(skel_vtx[id], g.v, sizeof g.v);
            }
        }
        if (have_after) g.s = after; // continue with the state the default part leaves
        memcpy(g.v, vafter, sizeof g.v);
        if (two_sided) g.s.geom |= 0x400u;
    }
    free_mem(&gm);
    m->load_ms = (f32)(now_ms() - t0);
    if (g.unknown_ops) fprintf(stderr, "ssb64 model %s: %u unknown GBI ops\n", d->name, g.unknown_ops);
    return true;
}

void ssb64_fighter_model_free(SSB64FighterModel *m)
{
    rm_free(&m->rm);
    for (int i = 0; i < SSB64_DEMO_MOTIONS; i++) clip_free(m->demo[i]);
    for (s32 i = 0; i < m->nmotions; i++) {
        bool dup = false;
        for (s32 k = 0; k < i && !dup; k++) dup = m->timeline[k].ev == m->timeline[i].ev && m->timeline[k].fx == m->timeline[i].fx;
        if (!dup) free((void *)m->timeline[i].ev), free((void *)m->timeline[i].fx);
    }
    free(m->timeline);
    for (s32 i = 0; m->mclip && i < m->nmotions; i++) clip_free((Clip *)m->mclip[i]);
    free(m->mclip);
    free(m->motion);
    memset(m, 0, sizeof *m);
}

const char *ssb64_motion_name(s32 kind, s32 motion, char *buf, size_t n)
{
    const char *s = NULL;
    if (motion >= 0 && motion < SSB64_COMMON_MOTIONS) s = kSSB64CommonMotionNames[motion];
    else if (kind >= 0 && kind < 12 && motion - SSB64_COMMON_MOTIONS < kSSB64SpecialMotionNames[kind].n)
        s = kSSB64SpecialMotionNames[kind].names[motion - SSB64_COMMON_MOTIONS];
    if (s) snprintf(buf, n, "%s", s);
    else snprintf(buf, n, "Motion%d", (int)motion);
    return buf;
}

void ssb64_parts_default(const SSB64FighterModel *m, SSB64PartState *st)
{
    for (int j = 0; j < SSB64_JOINTS; j++) st->mp[j] = (s8)(m->part[j][0][0] >= 0 ? m->default_mp[j] : -1);
    for (int k = 0; k < SSB64_TEXPARTS; k++) st->tex[k] = 0;
}

void ssb64_parts_at(const SSB64FighterModel *m, s32 motion, f32 frame, SSB64PartState *st)
{
    ssb64_parts_at_base(m, motion, frame, st, -1, 0);
}

static void part_apply(const SSB64FighterModel *m, const SSB64PartEvent *e, SSB64PartState *st, s32 joint, s32 base_mp);

void ssb64_parts_at_base(const SSB64FighterModel *m, s32 motion, f32 frame, SSB64PartState *st, s32 joint, s32 base_mp)
{
    ssb64_parts_default(m, st);
    if (joint >= 0 && joint < SSB64_JOINTS && m->part[joint][0][0] >= 0) st->mp[joint] = (s8)base_mp;
    if (motion < 0 || motion >= m->nmotions) return;
    const SSB64PartTimeline *tl = &m->timeline[motion];
    for (u16 i = 0; i < tl->n && (f32)tl->ev[i].frame <= frame; i++) part_apply(m, &tl->ev[i], st, joint, base_mp);
}

void ssb64_parts_layered(const SSB64FighterModel *m, s32 carry_motion, f32 carry_frame, bool hide_all, s32 motion, f32 frame,
                         SSB64PartState *st, s32 joint, s32 base_mp)
{
    ssb64_parts_at_base(m, carry_motion, carry_frame, st, joint, base_mp);
    if (hide_all) {   // ftParamHideModelPartAll
        SSB64PartEvent hide = { 0, SSB64_PEV_HIDE, 0, 0 };
        part_apply(m, &hide, st, joint, base_mp);
    }
    if (motion < 0 || motion >= m->nmotions) return;
    const SSB64PartTimeline *tl = &m->timeline[motion];
    for (u16 i = 0; i < tl->n && (f32)tl->ev[i].frame <= frame; i++) part_apply(m, &tl->ev[i], st, joint, base_mp);
}

// The demo motions' (ref: ftMainPlayAnimEventsAll on the select / results screen's fighter: the same commands).
void ssb64_parts_demo_at(const SSB64FighterModel *m, s32 demo, f32 frame, SSB64PartState *st)
{
    ssb64_parts_default(m, st);
    for (u32 i = 0; i < SSB64_DEMO_NEV; i++) {
        const SSB64DemoEv *d = &kSSB64DemoEv[i];
        SSB64PartEvent pe;
        if (d->kind != m->kind || d->demo != demo || (f32)d->frame > frame || !part_event(d->w[0], (f32)d->frame, &pe)) continue;
        part_apply(m, &pe, st, -1, 0);
    }
}

static void part_apply(const SSB64FighterModel *m, const SSB64PartEvent *e, SSB64PartState *st, s32 joint, s32 base_mp)
{
    switch (e->kind) {
    case SSB64_PEV_MODELPART:
        if (e->a >= 0 && e->a < SSB64_JOINTS) st->mp[(int)e->a] = e->b;
        break;
    case SSB64_PEV_RESET: {
        SSB64PartState d;
        ssb64_parts_default(m, &d);
        if (joint >= 0 && joint < SSB64_JOINTS && m->part[joint][0][0] >= 0) d.mp[joint] = (s8)base_mp;
        memcpy(st->mp, d.mp, sizeof st->mp);
        break;
    }
    case SSB64_PEV_HIDE:
        for (int j = 0; j < SSB64_JOINTS; j++) st->mp[j] = -1;
        break;
    case SSB64_PEV_TEXPART:
        if (e->a >= 0 && e->a < SSB64_TEXPARTS) st->tex[(int)e->a] = e->b;
        break;
    }
}

s32 ssb64_model_part(const SSB64FighterModel *m, s32 j, const SSB64PartState *st)
{
    if (j < 0 || j >= SSB64_JOINTS) return -1;
    s32 mp = st->mp[j];
    if (mp < 0) return -1;
    if (mp >= SSB64_MODELPART_IDS || m->part[j][mp][0] < 0) mp = 0;
    if (j == m->pair_joint && mp == 0) {   // the two eyes: the part for this pair of textures
        s32 a = st->tex[0], b = st->tex[1];
        if (a >= 0 && a < SSB64_TEXPART_IDS && b >= 0 && b < SSB64_TEXPART_IDS && m->pair_part[a][b] >= 0) return m->pair_part[a][b];
        return m->pair_part[0][0] >= 0 ? m->pair_part[0][0] : m->part[j][0][0];
    }
    s32 tx = 0;
    for (int k = 0; k < SSB64_TEXPARTS; k++)
        if (m->texpart_joint[k] == j) tx = st->tex[k];
    if (tx < 0 || tx >= SSB64_TEXPART_IDS || m->part[j][mp][tx] < 0) tx = 0;
    return m->part[j][mp][tx];
}

bool ssb64_skeleton_shown(const SSB64FighterModel *m, s32 id)
{
    if (id < 1 || id > 3 || m->skel_joint < 0) return false;
    for (int j = 0; j < SSB64_JOINTS; j++)
        if (m->skel_part[id][j] >= 0) return m->part[m->skel_joint][0][0] >= 0;   // ftDisplayMainDrawAll's check of skeleton[0]'s joint
    return false;
}

s32 ssb64_skeleton_part(const SSB64FighterModel *m, s32 id, s32 j)
{
    return id >= 1 && id <= 3 && j >= 0 && j < SSB64_JOINTS ? m->skel_part[id][j] : -1;
}

f32 ssb64_demo_length(const SSB64FighterModel *m, s32 demo)
{
    return demo >= 0 && demo < SSB64_DEMO_MOTIONS && m->demo[demo] ? m->demo[demo]->length : 0.0F;
}

void ssb64_demo_pose(const SSB64FighterModel *m, s32 demo, f32 time, Vec3 pos, Vec3 rot, f32 scale, Mat43 *world,
                     SSB64Tree *tree)
{
    bool ok = demo >= 0 && demo < SSB64_DEMO_MOTIONS;
    ssb64_clip_pose(m, ok ? m->demo[demo] : NULL, ok ? m->demo_flags[demo] : 0, time, pos, rot, scale, world, tree);
}

static f32 s_wide_k = 1.0F;
void ssb64_model_set_wide(f32 k) { s_wide_k = k; }
// (this thread's poses unstretched whatever the menus' rule: the decal tee's build, suitdraw.c, fits its picture on the unstretched model)
static _Thread_local bool s_wide_off;
void ssb64_model_wide_off_this_thread(bool off) { s_wide_off = off; }
#define WIDE_K (s_wide_off ? 1.0F : s_wide_k)

void ssb64_clip_pose(const SSB64FighterModel *m, const Clip *c, u32 flags, f32 time, Vec3 pos, Vec3 rot, f32 scale, Mat43 *world,
                     SSB64Tree *tree)
{
    static _Thread_local SSB64Skel sk;   // a scratch copy with the demo scale (each thread its own: the select screen measures on a worker)
    sk = m->skel;
    sk.size = scale;
    BonePose pose[SSB64_JOINTS];
    ssb64_skel_init(&sk, tree, pose);
    ssb64_skel_set_motion(&sk, tree, pose, flags);
    if (c && c->length > 0.0F) {
        f32 t = time < 0.0F ? 0.0F : time;
        if (c->loops && t >= c->length && c->length > c->loop_start) {
            f32 span = c->length - c->loop_start;
            t = c->loop_start + fmodf(t - c->loop_start, span);
        } else if (t > c->length) {
            t = c->length;
        }
        ssb64_skel_animate(&sk, tree, pose, c, t);
    }
    ssb64_skel_world(&sk, tree, pose, pos, rot, world);
    ssb64_skel_wide(&sk, tree, world, WIDE_K, pos.x, pos.z);   // (the wide rule's menu poses)
}

// --- stages ---------------------------------------------------------------------------------------

// ref: src/mp/mpcollision.c:dMPCollisionGroundFileInfos (the VS stages)
static const struct { u32 file_id, offset; } kGroundFiles[] = {
    [SSB64_GR_CASTLE] = { llGRCastleMapFileID, llGRCastleMapMapHeader },
    [SSB64_GR_SECTOR] = { llGRSectorMapFileID, llGRSectorMapMapHeader },
    [SSB64_GR_JUNGLE] = { llGRJungleMapFileID, llGRJungleMapMapHeader },
    [SSB64_GR_ZEBES] = { llGRZebesMapFileID, llGRZebesMapMapHeader },
    [SSB64_GR_HYRULE] = { llGRHyruleMapFileID, llGRHyruleMapMapHeader },
    [SSB64_GR_YOSTER] = { llGRYosterMapFileID, llGRYosterMapMapHeader },
    [SSB64_GR_PUPUPU] = { llGRPupupuMapFileID, llGRPupupuMapMapHeader },
    [SSB64_GR_YAMABUKI] = { llGRYamabukiMapFileID, llGRYamabukiMapMapHeader },
    [SSB64_GR_INISHIE] = { llGRInishieMapFileID, llGRInishieMapMapHeader },
    [SSB64_GR_METAL] = { llGRMetalMapFileID, llGRMetalMapMapHeader },   // Meta Crystal (no stage objects)
    [SSB64_GR_ZAKO] = { llGRZakoMapFileID, llGRZakoMapMapHeader },       // Duel Zone
};

static bool sprite_decode_lut(const GbiMem *gm, u32 v, u32 lut_v, RmImage *out);
static bool sprite_decode(const GbiMem *gm, u32 v, RmImage *out) { return sprite_decode_lut(gm, v, 0, out); }

// A stage is its four MPGroundDesc layers, each a DObj tree (ref: src/gr/grdisplay.c:
// grDisplayMakeGeometryLayer). Each DObj is its own part with its vertices in the DObj's space and a
// palette slot of its own, so the layers can animate render-side: ssb64_stage_eval replays the layers'
// AObjEvent32 streams on the stage clock the way gcPlayAnimAll does every frame (joint tracks, and
// material streams that swap a texture or palette), a pure function of the frame. Layer 1 is the collision
// layer: its joint streams are mpCollisionPlayYakumonoAnim's, which move the moving platforms' collision with
// them; the sim plays the same streams on the same clock (ssb64_stage_step), so the picture stays on its
// collision. What's left out:
//   - the material tracks that move continuously (texture scroll, scale, LOD fraction, colours): the
//     texture and palette swaps are imported as one variant part per state the stream reaches.

#include "ssb64_aobj.h"  // the AObjEvent32 machine (ssb64_aobj.h)

#define STAGE_VARIANTS 16
#define MAT_DISCRETE ((1u << 0) | (1u << 5) | (1u << 9))   // texture id current / next, palette id

typedef struct StageDObj {
    u8 layer, slot;
    u8 pre;                         // a map object drawn before the layer's own DObjs (a lower DL link: StageExtra)
    u8 zb, linked;                  // drawn with the Z-buffer; its dl is a DObjDLLink list
    u8 tra_only;                    // its matrix is the translation alone (nGCMatrixKindTra: the stream's rotation and scale unseen)
    s16 parent;                     // index of the parent DObj in the same layer, -1 a root
    Vec3 t, r, s;                   // rest SRT (DObjDesc)
    u32 dl;
    u32 anim;                       // joint stream (layers 0, 2, 3), 0 none
    s32 nmobj;
    GbiMObj mobj[GBI_MOBJ_MAX];     // rest state
    u32 mat_anim[GBI_MOBJ_MAX];     // material streams, 0 none
    bool mat_live;                  // a material stream swaps textures or palettes
    s32 part[4];                    // the rest parts per DL head (STAGE_HEADS), -1 none
    u8 nvar;
    s32 var_part[STAGE_VARIANTS][4];
    u32 var_key[STAGE_VARIANTS];
} StageDObj;

struct SSB64StageAnim {
    GbiMem gm;                      // the ground file's arena copy (the streams)
    u32 nd;
    StageDObj *d;
    AMach *jm;                      // [nd]
    AMach *mm;                      // [nd * GBI_MOBJ_MAX]
    u32 played;                     // gcPlayAnimAll calls replayed (frame + 1)
    Mat43 pal[256];
    u32 parts[SSB64_STAGE_GROUPS][256];
    SSB64StageFrame fr;
};

// A material state's key: the discrete tracks of every MObj of a DObj.
static u32 mat_key(const GbiMObj *mo, s32 n)
{
    u32 h = 2166136261u;
    for (s32 i = 0; i < n; i++) {
        s32 v[3] = { (s32)mo[i].texture_id_curr, (s32)mo[i].texture_id_next, (s32)mo[i].palette_id };
        h = rm_hash(h, v, sizeof v);
    }
    return h;
}

// The DObj's MObjs at the machines' current state (discrete tracks only; the rest stays at rest).
static void mat_state(const StageDObj *d, const AMach *mm, GbiMObj *out)
{
    for (s32 k = 0; k < d->nmobj; k++) {
        out[k] = d->mobj[k];
        f32 v;
        if (ssb64_am_value(&mm[k], 0, &v)) out[k].texture_id_curr = v;
        if (ssb64_am_value(&mm[k], 5, &v)) out[k].texture_id_next = v;
        if (ssb64_am_value(&mm[k], 9, &v)) out[k].palette_id = v;
    }
}

// Run one DObj's display list into its parts, one per DL head, bound to its palette slot. A DObjDLLink list's lists go to
// the DL heads their list ids name (ref: src/sys/objdisplay.c gcDrawDObjDLLinks: gSYTaskmanDLHeads[list_id]); the heads
// are display lists of their own that run one after another (syTaskmanUpdateDLBuffers chains them), so a list inherits
// the render state of its head's previous list, not of the DObj's other lists (Planet Zebes' rock faces draw their
// triangles in the state the head's last texture left), and in a layer drawn without the Z-buffer every head-0 list is
// under every head-1 list (Yoshi's Island's fruit over its orange cloud). `h` holds the four heads' states; a plain dl
// is head 0's. out[h]: the part, -1 none.
#define STAGE_HEADS 4
static void dobj_part(Gbi *h, RmModel *rm, const StageDObj *d, const GbiMObj *mobjs, bool zb, bool linked, s32 *out)
{
    for (u32 k = 0; k < STAGE_HEADS; k++) out[k] = -1;   // unused slots must not mean part 0
    for (u32 hd = 0; hd < STAGE_HEADS; hd++) {
        out[hd] = -1;
        if (!linked && hd) break;
        u32 part = rm_part_begin(rm);
        for (u32 k = 0; k < (linked ? 8u : 1u); k++) {
            u32 list = 0, dl = d->dl;
            if (linked) {   // { list_id, dl } until list_id 4
                list = rd32(h[0].mem, d->dl + 8 * k), dl = rd32(h[0].mem, d->dl + 8 * k + 4);
                if (list >= STAGE_HEADS) break;
                if (!dl || list != hd) continue;
            }
            Gbi *g = &h[hd];
            gbi_set_mobjs(g, mobjs, d->nmobj);
            for (int r = 0; r < 4; r++)
                for (int c = 0; c < 4; c++) g->mtx[0][r][c] = r == c ? 1.0F : 0.0F;
            g->mtx_top = 0;
            g->mtx_active = true;
            g->layer = (u8)(hd & 1);
            g->dirty = true;
            gbi_run(g, dl, d->slot);
            g->layer = 0;
        }
        rm_part_end(rm, part);
        if (!zb)
            for (u32 k = 0; k < rm->p[part].ndraws; k++) rm->d[rm->p[part].first_draw + k].flags &= ~(u32)(RM_ZTEST | RM_ZWRITE);
        out[hd] = rm->p[part].ndraws ? (s32)part : -1;
    }
}

// A stage's own map objects: DObj trees in the stage's map file that its code makes besides the four layers
// (gr<stage>.c MakeMapGObj and the like), drawn in one of the layers' places by their DL link (the main camera draws
// links 4 (layer 0), 6 (layer 1, the shadows at 7, the fighters at 9), 12, 13 (layer 2), 16, 17 (layer 3); ref:
// src/gm/gmcamera.c gmCameraDefaultProcDisplay). Offsets are from map_head, the ground data's map_nodes less the
// stage's MapHead offset (the start of the file map_nodes points into). Shown in their starting state: the stage code
// that moves them later (Whispy's face and wind, the acid's rises) isn't simulated (divergence ssb64.stage.map-objects).
typedef struct StageExtra {
    s32 gkind;
    u32 map_head;                                 // the stage's MapHead offset: map_nodes points there
    u32 dobjdesc, mobjsub, anim_joint, matanim;   // DObjDesc[], MObjSub**[], AObjEvent32*[], AObjEvent32**[] (0: none)
    u8 layer, pre, zb, linked;
    bool tra;                                     // nGCMatrixKindTra: the translation alone
    bool set_y;                                   // the root's height set by the code (f32 y)
    f32 y;
    s8 at_l1;                                     // >= 0: the root at that layer-1 DObj's place (a yakumono)
    u32 child_dl, child_mobjsub;                  // a DObj with this dl added under each of the root's children (0: none)
    u32 child_matanim;                            // its material streams (AObjEvent32***), played to their end: the state shown
} StageExtra;
static const StageExtra kStageExtras[] = {
    // ref: src/gr/grcommon/grpupupu.c grPupupuInitAll: Whispy's eyes and mouth and the flowers behind the path (link 4,
    // grDisplayLayer0PriProcDisplay: after layer 0, no Z), the flowers in front of it (link 16, layer 3's display, before it)
    { SSB64_GR_PUPUPU, 0x10F0, 0x10F0, 0x0F00, 0, 0, 0, 0, 0, 0, false, false, 0.0F, -1, 0, 0, 0 },   // llGRPupupuMapWhispyEyesTransformKinds
    { SSB64_GR_PUPUPU, 0x10F0, 0x1770, 0x13B0, 0, 0, 0, 0, 0, 0, false, false, 0.0F, -1, 0, 0, 0 },   // llGRPupupuMapWhispyMouthTransformKinds
    { SSB64_GR_PUPUPU, 0x10F0, 0x2A80, 0, 0, 0, 0, 0, 0, 0, false, false, 0.0F, -1, 0, 0, 0 },        // llGRPupupuMapFlowersBackTransformKindsDObjDesc
    { SSB64_GR_PUPUPU, 0x10F0, 0x31F8, 0, 0, 0, 3, 1, 0, 0, false, false, 0.0F, -1, 0, 0, 0 },        // llGRPupupuMapFlowersFrontTransformKindsDObjDesc
    // ref: src/gr/grcommon/grzebes.c grZebesMakeAcid: link 12 (after the fighters, before layer 2), DLLinks, at the last
    // dGRZebesAcidAttributes level (-3600) until its first rise
    { SSB64_GR_ZEBES, 0x0B08, 0x0B08, 0x08C0, 0x0B90, 0x0BD0, SSB64_STAGE_LINK12, 0, 1, 1, true, true, -3600.0F, -1, 0, 0, 0 },
    // ref: src/gr/grcommon/gryoster.c grYosterInitAll: the three clouds (link 6, with layer 1), each the MapHead tree at its
    // yakumono's place (dGRYosterCloudLineIDs 1..3) with a llGRYosterMapCloudDisplayList DObj under each of the root's
    // children, solid (llGRYosterMapCloudSolidMatAnimJoint, which grYosterUpdateCloudAnim plays from the first frame, brings
    // their primitive alpha up from 0; their evaporating isn't simulated). The cloud DObjs' second matrix (nGCMatrixKind48) turns them
    // to face the camera; ours face +z, which the battle camera nearly looks along.
    { SSB64_GR_YOSTER, 0x0100, 0x0100, 0, 0x01E0, 0, 1, 0, 1, 0, true, false, 0.0F, 1, 0x0580, 0x04B8, 0x0670 },
    { SSB64_GR_YOSTER, 0x0100, 0x0100, 0, 0x01E0, 0, 1, 0, 1, 0, true, false, 0.0F, 2, 0x0580, 0x04B8, 0x0670 },
    { SSB64_GR_YOSTER, 0x0100, 0x0100, 0, 0x01E0, 0, 1, 0, 1, 0, true, false, 0.0F, 3, 0x0580, 0x04B8, 0x0670 },
};

// Append the DObjs of one tree (a layer's MPGroundDesc or a map object) in tree order.
static void stage_add_tree(struct SSB64StageAnim *an, GbiMem *gm, u32 *cap, u8 layer, u8 pre, u8 zb, u8 linked, u32 dobjdesc,
                           u32 p_mobjsubs, u32 anim_joints, u32 p_matanim)
{
    s16 at_depth[DOBJ_ARRAY_MAX];
    for (u32 i = 0; i < 256; i++) {
        const u8 *dd = gbi_ptr(gm, dobjdesc + i * DObjDesc_SIZE, DObjDesc_SIZE);
        if (!dd) break;
        s32 id = DObjDesc_id(dd);
        if (id == DOBJ_ARRAY_MAX) break;
        s32 depth = id & 0xFFF;
        if (depth < 0 || depth >= DOBJ_ARRAY_MAX || an->nd >= 255) break;
        if (an->nd >= *cap) {
            *cap = *cap ? *cap * 2 : 32;
            an->d = realloc(an->d, sizeof *an->d * *cap);
        }
        StageDObj *d = &an->d[an->nd];
        memset(d, 0, sizeof *d);
        d->layer = layer, d->pre = pre, d->zb = zb, d->linked = linked;
        d->slot = (u8)an->nd;
        d->parent = depth ? at_depth[depth - 1] : -1;
        at_depth[depth] = (s16)an->nd;
        d->t = v3(DObjDesc_translate_x(dd), DObjDesc_translate_y(dd), DObjDesc_translate_z(dd));
        d->r = v3(DObjDesc_rotate_x(dd), DObjDesc_rotate_y(dd), DObjDesc_rotate_z(dd));
        d->s = v3(DObjDesc_scale_x(dd), DObjDesc_scale_y(dd), DObjDesc_scale_z(dd));
        d->dl = DObjDesc_dl_v(dd);
        d->anim = anim_joints ? rd32(gm, anim_joints + 4 * i) : 0;
        for (int h = 0; h < 4; h++) d->part[h] = -1;
        // The node's material objects (ref: gcAddMObjAll: p_mobjsubs indexed in tree order) and their
        // streams (gcAddAnimAll: p_matanim_joints[i][k] for MObj k)
        u32 subs = p_mobjsubs ? rd32(gm, p_mobjsubs + 4 * i) : 0;
        u32 mats = p_matanim ? rd32(gm, p_matanim + 4 * i) : 0;
        for (u32 k = 0; subs && d->nmobj < GBI_MOBJ_MAX; k++) {
            u32 sub = rd32(gm, subs + 4 * k);
            if (!sub || !gbi_mobj_init(gm, sub, &d->mobj[d->nmobj])) break;
            d->mat_anim[d->nmobj] = mats ? rd32(gm, mats + 4 * k) : 0;
            d->nmobj++;
        }
        an->nd++;
    }
}

bool ssb64_stage_model_load(SSB64StageModel *m, s32 gkind, char *err, size_t errlen)
{
    double t0 = now_ms();
    memset(m, 0, sizeof *m);
    rm_init(&m->rm);
    m->gkind = gkind;
    for (int i = 0; i < SSB64_STAGE_LAYERS; i++) m->layer_part[i] = -1;
    if (gkind < 0 || gkind >= SM_ARRAY_COUNT(kGroundFiles) || !kGroundFiles[gkind].file_id) {
        snprintf(err, errlen, "ground kind %d has no model importer", (int)gkind);
        return false;
    }
    ssb64_rom_reset_arena();
    vaddr32 file = ssb64_file_load(kGroundFiles[gkind].file_id);
    if (!file) {
        ssb64_rom_reset_arena();
        snprintf(err, errlen, "could not load ground file %u", (unsigned)kGroundFiles[gkind].file_id);
        return false;
    }
    u32 gd_v = file + kGroundFiles[gkind].offset;
    struct SSB64StageAnim *an = calloc(1, sizeof *an);
    m->anim = an;
    GbiMem *gm = &an->gm;
    take_mem(gm);
    const u8 *gd = gbi_ptr(gm, gd_v, MPGroundData_SIZE);
    if (!gd) {
        ssb64_stage_model_free(m);
        snprintf(err, errlen, "bad ground data");
        return false;
    }
    m->fog[0] = MPGroundData_fog_color_r(gd);
    m->fog[1] = MPGroundData_fog_color_g(gd);
    m->fog[2] = MPGroundData_fog_color_b(gd);
    // ref: src/mp/mpcollision.c: gMPCollisionLightAngleX/Y = light_angle.x/y (ftDisplayLightsDrawReflect)
    m->light_angle[0] = be_f32(gd + 0x60);
    m->light_angle[1] = be_f32(gd + 0x64);
    u32 layer_mask = MPGroundData_layer_mask(gd);
    if (MPGroundData_wallpaper_v(gd)) sprite_decode(gm, MPGroundData_wallpaper_v(gd), &m->wallpaper);

    // the DObjs of every layer, in tree order, then the stage's own map objects
    u32 cap = 0;
    for (int L = 0; L < SSB64_STAGE_LAYERS; L++) {
        const u8 *desc = gd + MPGroundData_gr_desc_OFF + (u32)L * MPGroundDesc_SIZE;
        u32 dobjdesc = MPGroundDesc_dobjdesc_v(desc);
        if (!dobjdesc) continue;
        stage_add_tree(an, gm, &cap, (u8)L, 0, L == 1, (layer_mask & (1u << L)) != 0, dobjdesc, MPGroundDesc_p_mobjsubs_v(desc),
                       MPGroundDesc_anim_joints_v(desc), MPGroundDesc_p_matanim_joints_v(desc));
    }
    for (u32 x = 0; x < SM_ARRAY_COUNT(kStageExtras); x++) {
        const StageExtra *e = &kStageExtras[x];
        if (e->gkind != gkind) continue;
        const u32 head = MPGroundData_map_nodes_v(gd) - e->map_head, first = an->nd;
        stage_add_tree(an, gm, &cap, e->layer, e->pre, e->zb, e->linked, head + e->dobjdesc, e->mobjsub ? head + e->mobjsub : 0,
                       e->anim_joint ? head + e->anim_joint : 0, e->matanim ? head + e->matanim : 0);
        if (an->nd <= first) continue;
        for (u32 i = first; i < an->nd; i++) an->d[i].tra_only = e->tra;
        if (e->set_y) an->d[first].t.y = e->y;
        if (e->at_l1 >= 0)   // the layer-1 DObj at that index (the layer's tree order: the yakumono ids)
            for (u32 i = 0, n = 0; i < first; i++)
                if (an->d[i].layer == 1 && n++ == (u32)e->at_l1) an->d[first].t = an->d[i].t;
        const u32 last = an->nd;
        for (u32 c = first + 1; e->child_dl && c < last && an->nd < 255; c++) {
            if (an->d[c].parent != (s16)first) continue;
            if (an->nd >= cap) {
                cap *= 2;
                an->d = realloc(an->d, sizeof *an->d * cap);
            }
            StageDObj *d = &an->d[an->nd];
            memset(d, 0, sizeof *d);
            d->layer = e->layer, d->pre = e->pre, d->zb = e->zb, d->linked = 0, d->tra_only = e->tra;
            d->slot = (u8)an->nd;
            d->parent = (s16)c;
            d->s = v3(1.0F, 1.0F, 1.0F);
            d->dl = head + e->child_dl;
            for (int h = 0; h < 4; h++) d->part[h] = -1;
            u32 subs = e->child_mobjsub ? rd32(gm, head + e->child_mobjsub) : 0;   // (MObjSub***: the one DObj's list)
            for (u32 k = 0; subs && d->nmobj < GBI_MOBJ_MAX; k++) {
                u32 sub = rd32(gm, subs + 4 * k);
                if (!sub || !gbi_mobj_init(gm, sub, &d->mobj[d->nmobj])) break;
                d->nmobj++;
            }
            const u32 mats = e->child_matanim ? rd32(gm, head + e->child_matanim) : 0;   // (the one DObj's AObjEvent32**)
            for (s32 k = 0; mats && k < d->nmobj; k++) {
                const u32 stream = rd32(gm, mats + 4u * (u32)k);
                if (!stream) continue;
                AMach am;
                ssb64_am_init(&am, stream, true);
                for (u32 f = 0; f < 600 && am.frame > ANIM_NULL; f++) ssb64_am_step(gm, &am);
                u8 c[4];
                if (am.t[AM_PRIM].used) ssb64_am_color(&am, AM_PRIM, c), memcpy(d->mobj[k].prim, c, 4);
                if (am.t[AM_ENV].used) ssb64_am_color(&am, AM_ENV, c), memcpy(d->mobj[k].env, c, 4);
            }
            an->nd++;
        }
    }
    an->jm = calloc(an->nd ? an->nd : 1, sizeof *an->jm);
    an->mm = calloc((an->nd ? an->nd : 1) * GBI_MOBJ_MAX, sizeof *an->mm);

    // the material states each DObj's streams reach (the first 2 minutes, at most STAGE_VARIANTS)
    GbiMObj(*vstate)[STAGE_VARIANTS][GBI_MOBJ_MAX] = calloc(an->nd ? an->nd : 1, sizeof *vstate);
    for (u32 i = 0; i < an->nd; i++) {
        StageDObj *d = &an->d[i];
        AMach *mm = &an->mm[i * GBI_MOBJ_MAX];
        bool any = false;
        for (s32 k = 0; k < d->nmobj; k++) {
            ssb64_am_init(&mm[k], d->mat_anim[k], true);
            any |= d->mat_anim[k] != 0;
        }
        if (!any) continue;
        GbiMObj cur[GBI_MOBJ_MAX];
        for (u32 f = 0; f < 7200 && d->nvar < STAGE_VARIANTS; f++) {
            for (s32 k = 0; k < d->nmobj; k++) ssb64_am_step(gm, &mm[k]);
            mat_state(d, mm, cur);
            u32 key = mat_key(cur, d->nmobj);
            bool seen = key == mat_key(d->mobj, d->nmobj);
            for (u32 v = 0; v < d->nvar && !seen; v++) seen = d->var_key[v] == key;
            if (seen) continue;
            d->var_key[d->nvar] = key;
            memcpy(vstate[i][d->nvar], cur, sizeof cur[0] * (size_t)d->nmobj);
            d->nvar++;
        }
        d->mat_live = d->nvar > 0;
    }

    // the parts: every DObj at rest, then its material variants from the same RDP state
    Gbi g[STAGE_HEADS];
    gbi_init(&g[0], gm, &m->rm);
    u32 unknown = 0;
    for (int L = 0; L < SSB64_STAGE_GROUPS; L++) {
        // ref: src/gr/grdisplay.c:dGRDisplayDescs: layer 1 draws with the Z-buffer, the others without (a map object: as
        // its display proc does)
        s32 state = -1;
        for (u32 i = 0; i < an->nd; i++) {
            StageDObj *d = &an->d[i];
            if (d->layer != L || !d->dl) continue;
            const bool zb = d->zb, linked = d->linked;
            if (state != zb) {
                gbi_reset_state(&g[0], (zb ? 0x1u : 0u) | 0x4u | 0x400u | 0x200000u, (2u << 12), zb ? (0x8u | 0x10u | 0x20u | 0x40u) : 0x8u);
                for (int k = 1; k < STAGE_HEADS; k++) g[k] = g[0];
                state = zb;
            }
            Gbi before[STAGE_HEADS];
            memcpy(before, g, sizeof before);
            dobj_part(g, &m->rm, d, d->mobj, zb, linked, d->part);
            for (u32 v = 0; v < d->nvar; v++) {
                Gbi gv[STAGE_HEADS];
                memcpy(gv, before, sizeof gv);
                dobj_part(gv, &m->rm, d, vstate[i][v], zb, linked, d->var_part[v]);
                for (int k = 0; k < STAGE_HEADS; k++) unknown += gv[k].unknown_ops - before[k].unknown_ops;
            }
            if (((gkind == SSB64_GR_YOSTER || gkind == SSB64_GR_YOSTER_SMALL) && L >= 2) || (gkind == SSB64_GR_PUPUPU && L == 2) || (gkind == SSB64_GR_HYRULE && (L == 0 || L == 3)) || ((gkind == SSB64_GR_METAL || gkind == SSB64_GR_JUNGLE || gkind == SSB64_GR_YAMABUKI) && L != 1))   // depth tested and written
                for (int hd = 0; hd < STAGE_HEADS; hd++)
                    for (u32 v = 0; v <= d->nvar; v++) {
                        const s32 p = v ? d->var_part[v - 1][hd] : d->part[hd];
                        for (u32 k = 0; p >= 0 && k < m->rm.p[p].ndraws; k++) m->rm.d[m->rm.p[p].first_draw + k].flags |= RM_ZTEST | RM_ZWRITE;
                    }
            for (int hd = 0; hd < STAGE_HEADS; hd++)
                if (L < SSB64_STAGE_LAYERS && m->layer_part[L] < 0) m->layer_part[L] = d->part[hd];
        }
    }
    for (int k = 0; k < STAGE_HEADS; k++) unknown += g[k].unknown_ops;
    free(vstate);
    m->npal = an->nd;
    // the rest pose's world bounds (framing)
    ssb64_stage_eval(m, 0);
    m->load_ms = (f32)(now_ms() - t0);
    if (unknown) fprintf(stderr, "ssb64 stage %d: %u unknown GBI ops\n", (int)gkind, unknown);
    return true;
}

// Replay the layers from the start (the stage was set up) to `played` gcPlayAnimAll calls.
static void stage_reset(struct SSB64StageAnim *an)
{
    for (u32 i = 0; i < an->nd; i++) {
        ssb64_am_init(&an->jm[i], an->d[i].anim, false);
        for (s32 k = 0; k < an->d[i].nmobj; k++) ssb64_am_init(&an->mm[i * GBI_MOBJ_MAX + k], an->d[i].mat_anim[k], true);
    }
    an->played = 0;
}

const SSB64StageFrame *ssb64_stage_eval(SSB64StageModel *m, u32 frame)
{
    struct SSB64StageAnim *an = m ? m->anim : NULL;
    if (!an) return NULL;
    // the ground's first gcPlayAnimAll is at its setup, then one a frame (grDisplayMakeGeometryLayer)
    u32 target = frame + 1;
    if (target < an->played || !an->played) stage_reset(an);
    bool stepped = false;
    while (an->played < target) {
        for (u32 i = 0; i < an->nd; i++) {
            StageDObj *d = &an->d[i];
            if (d->anim) ssb64_am_step(&an->gm, &an->jm[i]);
            if (d->mat_live)
                for (s32 k = 0; k < d->nmobj; k++) ssb64_am_step(&an->gm, &an->mm[i * GBI_MOBJ_MAX + k]);
        }
        an->played++;
        stepped = true;
    }
    if (!stepped && an->fr.pal) return &an->fr;
    // the joints: rest SRT with the animated tracks' values (a stopped stream holds its last ones),
    // parents first (ref: gcPlayDObjAnimJoint, the TraRotRpyRSca matrix)
    for (u32 i = 0; i < an->nd; i++) {
        StageDObj *d = &an->d[i];
        Vec3 t = d->t, r = d->r, s = d->s;
        if (d->anim) {
            const AMach *a = &an->jm[i];
            ssb64_am_value(a, 0, &r.x), ssb64_am_value(a, 1, &r.y), ssb64_am_value(a, 2, &r.z);
            ssb64_am_value(a, 4, &t.x), ssb64_am_value(a, 5, &t.y), ssb64_am_value(a, 6, &t.z);
            ssb64_am_value(a, 7, &s.x), ssb64_am_value(a, 8, &s.y), ssb64_am_value(a, 9, &s.z);
        }
        if (d->tra_only) r = v3(0.0F, 0.0F, 0.0F), s = v3(1.0F, 1.0F, 1.0F);
        Mat43 local;
        ssb64_joint_matrix(&local, t, r, s);
        if (d->parent >= 0) mat43_mul(&an->pal[d->slot], &an->pal[an->d[d->parent].slot], &local);
        else an->pal[d->slot] = local;
    }
    for (int L = 0; L < SSB64_STAGE_GROUPS; L++) an->fr.nparts[L] = 0;
    // per layer: each DL head's lists in turn (dobj_part), the map objects of a lower DL link before the layer's own
    for (u32 hd = 0; hd < STAGE_HEADS; hd++)
        for (u32 pass = 0; pass < 2; pass++)
            for (u32 i = 0; i < an->nd; i++) {
                StageDObj *d = &an->d[i];
                if (d->pre != (pass == 0)) continue;
                s32 part = d->part[hd];
                if (d->mat_live) {
                    GbiMObj cur[GBI_MOBJ_MAX];
                    mat_state(d, &an->mm[i * GBI_MOBJ_MAX], cur);
                    u32 key = mat_key(cur, d->nmobj);
                    for (u32 v = 0; v < d->nvar; v++)
                        if (d->var_key[v] == key && d->var_part[v][hd] >= 0) part = d->var_part[v][hd];
                }
                if (part >= 0 && an->fr.nparts[d->layer] < SM_ARRAY_COUNT(an->parts[0])) an->parts[d->layer][an->fr.nparts[d->layer]++] = (u32)part;
            }
    an->fr.pal = an->pal;
    an->fr.npal = an->nd ? an->nd : 1;
    for (int L = 0; L < SSB64_STAGE_GROUPS; L++) an->fr.parts[L] = an->parts[L];
    return &an->fr;
}

void ssb64_stage_model_drop_rm(SSB64StageModel *m) { rm_free(&m->rm); }

void ssb64_stage_model_free(SSB64StageModel *m)
{
    rm_free(&m->rm);
    rm_image_free(&m->wallpaper);
    struct SSB64StageAnim *an = m->anim;
    if (an) {
        free_mem(&an->gm);
        free(an->d);
        free(an->jm);
        free(an->mm);
        free(an);
    }
    memset(m, 0, sizeof *m);
}

// --- sprites --------------------------------------------------------------------------------------

// A libultra Sprite's bitmaps, laid left to right and wrapped at the sprite's width (SSB64's
// sprites are horizontal strips of the full width). ref: include/PR/sp.h, src/lb/lbcommon.c:
// lbCommonDrawSObjBitmap. `lut_v` non-zero: that palette instead of the sprite's own (a stock icon's costume,
// ifCommonPlayerStockMultiProcDisplay's sprite.LUT = stock_luts[costume]).
static bool sprite_decode_lut(const GbiMem *gm, u32 v, u32 lut_v, RmImage *out)
{
    memset(out, 0, sizeof *out);
    const u8 *sp = gbi_ptr(gm, v, sprite_SIZE);
    if (!sp) return false;
    s32 w = sprite_width(sp), h = sprite_height(sp), nb = sprite_nbitmaps(sp);
    u32 fmt = sprite_bmfmt(sp), siz = sprite_bmsiz(sp), lut = lut_v ? lut_v : sprite_LUT_v(sp), bm = sprite_bitmap_v(sp);
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024 || nb <= 0 || nb > 512) return false;
    out->w = (u16)w;
    out->h = (u16)h;
    out->rgba = calloc((size_t)w * (size_t)h, 4);
    s32 x = 0, y = 0;
    u32 bits = 4u << siz;
    for (s32 i = 0; i < nb; i++) {
        const u8 *b = gbi_ptr(gm, bm + (u32)i * bitmap_SIZE, bitmap_SIZE);
        if (!b) break;
        s32 bw = bitmap_width(b), bwi = bitmap_width_img(b), bs = bitmap_s(b), bt = bitmap_t(b), bh = bitmap_actualHeight(b);
        u32 buf = bitmap_buf_v(b);
        if (bw <= 0 || bh <= 0 || !buf) continue;
        u32 stride = ((u32)bwi * bits + 7) / 8;
        u8 *img;
        if (siz == 4) {   // G_IM_SIZ_4c: 2 bits a texel, expanded to 4 before the load (ref: src/lb/lbcommon.c:lbCommonDecodeBitmapSiz4b)
            const u8 *c = gbi_ptr(gm, buf, ((u32)bwi * (u32)(bt + bh) + 3) / 4);
            if (!c) continue;
            img = calloc((size_t)bw * (size_t)bh, 4);
            for (s32 yy = 0; yy < bh; yy++)
                for (s32 xx = 0; xx < bw; xx++) {
                    u32 col = (u32)(bs + xx), at = ((col >> 1) ^ ((yy & 1) ? 4u : 0u)) * 2u + (col & 1u);   // (odd rows swizzled, as 4b)
                    u32 n = (u32)(bt + yy) * (u32)bwi + at;
                    u32 t = ((c[n >> 2] >> (6 - 2 * (n & 3))) & 3u) * 85u;
                    memset(&img[((size_t)yy * (size_t)bw + (size_t)xx) * 4], (int)t, 4);
                }
        } else
            img = gbi_decode_image(gm, buf + (u32)bt * stride + (((u32)bs * bits) >> 3), fmt, siz, (u32)bw, (u32)bh, stride,
                                   lut, false, true);
        for (s32 yy = 0; yy < bh && y + yy < h; yy++)
            for (s32 xx = 0; xx < bw && x + xx < w; xx++)
                memcpy(&out->rgba[((size_t)(y + yy) * (size_t)w + (size_t)(x + xx)) * 4], &img[((size_t)yy * (size_t)bw + (size_t)xx) * 4], 4);
        free(img);
        x += bw;
        if (x >= w) {
            x = 0;
            y += bh;
        }
    }
    return true;
}

bool ssb64_sprite_load(u32 file_id, u32 offset, RmImage *out)
{
    ssb64_rom_reset_arena();
    vaddr32 f = ssb64_file_load(file_id);
    GbiMem gm;
    take_mem(&gm);
    bool ok = f && sprite_decode(&gm, f + offset, out);
    free_mem(&gm);
    return ok;
}

// The sprite at `v` lit as lbCommonPrepSObjAttr draws it (ssb64_sprite_load_lit); `flat`: under the combiner
// (0, 0, 0, PRIMITIVE, 0, 0, 0, TEXEL0) instead, the primitive colour with the texel's coverage (the damage digits'
// flash, ifCommonPlayerDamageProcDisplay).
static bool sprite_decode_lit(const GbiMem *gm, u32 v, u32 lut_v, const u8 *prim, const u8 *env, bool flat, RmImage *out)
{
    const u8 *sp = gbi_ptr(gm, v, sprite_SIZE);
    bool ok = sp && sprite_decode_lut(gm, v, lut_v, out);
    if (!ok) return false;
    const u8 own[4] = { sprite_red(sp), sprite_green(sp), sprite_blue(sp), sprite_alpha(sp) }, black[3] = { 0, 0, 0 };
    const u8 *pc = prim ? prim : own, *ec = env ? env : black;
    const u32 fmt = sprite_bmfmt(sp);
    for (size_t i = 0, n = (size_t)out->w * out->h; i < n; i++) {
        u8 *px = &out->rgba[i * 4];
        if (flat) {
            for (int c = 0; c < 3; c++) px[c] = pc[c];
        } else if (fmt == 4) {   // G_IM_FMT_I: (0, 0, 0, PRIMITIVE, 0, 0, 0, TEXEL0) twice
            for (int c = 0; c < 3; c++) px[c] = pc[c];
            px[3] = (u8)((u32)px[3] * pc[3] / 255u);
        } else if (fmt == 3) {   // G_IM_FMT_IA: (PRIMITIVE, ENVIRONMENT, TEXEL0, ENVIRONMENT, TEXEL0, 0, PRIMITIVE, 0)
            const u32 t = px[0];
            for (int c = 0; c < 3; c++) px[c] = (u8)(((s32)ec[c] * 255 + ((s32)pc[c] - (s32)ec[c]) * (s32)t) / 255);
            px[3] = (u8)((u32)px[3] * pc[3] / 255u);
        }
    }
    return true;
}

bool ssb64_sprite_load_lit(u32 file_id, u32 offset, const u8 *prim, const u8 *env, RmImage *out)
{
    ssb64_rom_reset_arena();
    vaddr32 f = ssb64_file_load(file_id);
    GbiMem gm;
    take_mem(&gm);
    bool ok = f && sprite_decode_lit(&gm, f + offset, 0, prim, env, false, out);
    free_mem(&gm);
    return ok;
}

bool ssb64_countdown_piece_load(s32 piece, RmImage *out)
{
    memset(out, 0, sizeof *out);
    // ref: src/if/ifcommon.c dIFCommonTrafficSpriteOffsets, dIFCommonTrafficSpriteColors[RGB] (by colour id),
    // dIFCommonTrafficGoBacklight[RGB] / dIFCommonTrafficGoShadow[RGB] ([0] made, [1] at GO: the rod shadow's colours)
    static const u32 kLamp[9] = {
        llIFCommonGameStatusLampRedDimSprite,     llIFCommonGameStatusLampYellowDimSprite,     llIFCommonGameStatusLampBlueDimSprite,
        llIFCommonGameStatusLampRedContourSprite, llIFCommonGameStatusLampYellowContourSprite, llIFCommonGameStatusLampBlueContourSprite,
        llIFCommonGameStatusLampRedLightSprite,   llIFCommonGameStatusLampYellowLightSprite,   llIFCommonGameStatusLampBlueLightSprite,
    };
    static const u8 kLampRgb[9][3] = {
        { 0xFE, 0x0C, 0x0C }, { 0xFF, 0xA2, 0x00 }, { 0x4B, 0x64, 0xFF }, { 0xFF, 0x38, 0x38 }, { 0xFF, 0xA2, 0x00 },
        { 0x22, 0x66, 0xFE }, { 0xFF, 0xFF, 0xFF }, { 0xFF, 0xFF, 0xFF }, { 0xFF, 0xFF, 0xFF },
    };
    const u32 file = llIFCommonGameStatusFileID;
    if (piece >= SSB64_CD_LAMP && piece < SSB64_CD_LAMP + 9) {
        const u8 *c = kLampRgb[piece - SSB64_CD_LAMP];
        const u8 prim[4] = { c[0], c[1], c[2], 0xFF };
        return ssb64_sprite_load_lit(file, kLamp[piece - SSB64_CD_LAMP], prim, NULL, out);
    }
    switch (piece) {
    case SSB64_CD_ROD: return ssb64_sprite_load_lit(file, llIFCommonGameStatusRodSprite, NULL, NULL, out);
    case SSB64_CD_FRAME: return ssb64_sprite_load_lit(file, llIFCommonGameStatusFrameSprite, NULL, NULL, out);
    case SSB64_CD_SHADOW: {
        const u8 prim[4] = { 0x00, 0x00, 0x00, 0xFF }, env[3] = { 0x00, 0x00, 0x00 };
        return ssb64_sprite_load_lit(file, llIFCommonGameStatusRodShadowSprite, prim, env, out);
    }
    case SSB64_CD_SHADOW_GO: {
        const u8 prim[4] = { 0x6A, 0x6A, 0x95, 0xFF }, env[3] = { 0x12, 0x12, 0x2E };
        return ssb64_sprite_load_lit(file, llIFCommonGameStatusRodShadowSprite, prim, env, out);
    }
    case SSB64_CD_G: return ssb64_sprite_load_lit(file, llIFCommonGameStatusOrangeLetterGSprite, NULL, NULL, out);
    case SSB64_CD_O: return ssb64_sprite_load_lit(file, llIFCommonGameStatusOrangeLetterOSprite, NULL, NULL, out);
    case SSB64_CD_EXCLAIM: return ssb64_sprite_load_lit(file, llIFCommonGameStatusOrangeExclamationMarkSprite, NULL, NULL, out);
    case SSB64_CD_BLUE_G: return ssb64_sprite_load_lit(file, llIFCommonGameStatusBlueLetterGSprite, NULL, NULL, out);
    case SSB64_CD_BLUE_A: return ssb64_sprite_load_lit(file, llIFCommonGameStatusBlueLetterASprite, NULL, NULL, out);
    case SSB64_CD_BLUE_M: return ssb64_sprite_load_lit(file, llIFCommonGameStatusBlueLetterMSprite, NULL, NULL, out);
    case SSB64_CD_BLUE_E: return ssb64_sprite_load_lit(file, llIFCommonGameStatusBlueLetterESprite, NULL, NULL, out);
    case SSB64_CD_BLUE_S: return ssb64_sprite_load_lit(file, llIFCommonGameStatusBlueLetterSSprite, NULL, NULL, out);
    case SSB64_CD_BLUE_T: return ssb64_sprite_load_lit(file, llIFCommonGameStatusBlueLetterTSprite, NULL, NULL, out);
    case SSB64_CD_BLUE_I: return ssb64_sprite_load_lit(file, llIFCommonGameStatusBlueLetterISprite, NULL, NULL, out);
    case SSB64_CD_BLUE_U: return ssb64_sprite_load_lit(file, llIFCommonGameStatusBlueLetterUSprite, NULL, NULL, out);
    case SSB64_CD_BLUE_P: return ssb64_sprite_load_lit(file, llIFCommonGameStatusBlueLetterPSprite, NULL, NULL, out);
    default: return false;
    }
}

bool ssb64_hud_piece_load(s32 piece, RmImage *out)
{
    memset(out, 0, sizeof *out);
    static const u32 kDamage[SSB64_HUD_DAMAGE_CHARS] = {   // dIFCommonPlayerDamageDigitSpriteOffsets
        llIFCommonPlayerDamageDigit0Sprite, llIFCommonPlayerDamageDigit1Sprite, llIFCommonPlayerDamageDigit2Sprite,
        llIFCommonPlayerDamageDigit3Sprite, llIFCommonPlayerDamageDigit4Sprite, llIFCommonPlayerDamageDigit5Sprite,
        llIFCommonPlayerDamageDigit6Sprite, llIFCommonPlayerDamageDigit7Sprite, llIFCommonPlayerDamageDigit8Sprite,
        llIFCommonPlayerDamageDigit9Sprite, llIFCommonPlayerDamageSymbolPercentSprite, llIFCommonPlayerDamageSymbolHPSprite,
    };
    static const u32 kStockDigit[SSB64_HUD_STOCK_CHARS] = {   // dIFCommonPlayerStockDigitSpriteOffsets
        llIFCommonDigits0Sprite, llIFCommonDigits1Sprite, llIFCommonDigits2Sprite, llIFCommonDigits3Sprite,
        llIFCommonDigits4Sprite, llIFCommonDigits5Sprite, llIFCommonDigits6Sprite, llIFCommonDigits7Sprite,
        llIFCommonDigits8Sprite, llIFCommonDigits9Sprite, llIFCommonDigitsCrossSprite,
    };
    static const u8 kWhite[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
    if (piece < 0 || piece >= SSB64_HUD_PIECES) return false;
    if (piece < SSB64_HUD_DAMAGE + SSB64_HUD_DAMAGE_CHARS || (piece >= SSB64_HUD_DAMAGE_FLASH && piece < SSB64_HUD_DAMAGE_FLASH + SSB64_HUD_DAMAGE_CHARS)) {
        const bool flash = piece >= SSB64_HUD_DAMAGE_FLASH;
        ssb64_rom_reset_arena();
        vaddr32 f = ssb64_file_load(llIFCommonPlayerDamageFileID);
        GbiMem gm;
        take_mem(&gm);
        bool ok = f && sprite_decode_lit(&gm, f + kDamage[piece & 0xF], 0, kWhite, NULL, flash, out);
        free_mem(&gm);
        return ok;
    }
    if (piece >= SSB64_HUD_STOCK_DIGIT && piece < SSB64_HUD_STOCK_DIGIT + SSB64_HUD_STOCK_CHARS)
        return ssb64_sprite_load_lit(llIFCommonDigitsFileID, kStockDigit[piece - SSB64_HUD_STOCK_DIGIT], NULL, NULL, out);
    if (piece >= SSB64_HUD_TAG && piece < SSB64_HUD_STOCK) {
        // ref: src/if/ifcommon.c ifCommonPlayerTagMakeInterface: sprite.red .. blue = dIFCommonPlayerTagPrimColors[color_id] (its
        // alpha the sprite's own), envcolor = dIFCommonPlayerTagEnvColors[color_id] (black for every colour)
        static const u32 kTag[SSB64_HUD_TAGS] = {   // dIFCommonPlayerTagSpriteOffsets
            llIFCommonPlayerTags1PSprite, llIFCommonPlayerTags2PSprite, llIFCommonPlayerTags3PSprite,
            llIFCommonPlayerTags4PSprite, llIFCommonPlayerTagsCPSprite, llIFCommonPlayerTagsAllySprite,
        };
        static const u8 kPrim[SSB64_HUD_TAG_COLOURS][3] = {   // dIFCommonPlayerTagPrimColorsR / G / B
            { 0xED, 0x36, 0x36 }, { 0x4E, 0x4E, 0xE9 }, { 0xFF, 0xDF, 0x1A }, { 0x4E, 0xB9, 0x4E }, { 0xAC, 0xAC, 0xAC },
        };
        const s32 tag = (piece - SSB64_HUD_TAG) >> 3, colour = (piece - SSB64_HUD_TAG) & 7;
        if (tag >= SSB64_HUD_TAGS || colour >= SSB64_HUD_TAG_COLOURS) return false;
        ssb64_rom_reset_arena();
        vaddr32 f = ssb64_file_load(llIFCommonPlayerTagsFileID);
        GbiMem gm;
        take_mem(&gm);
        const u8 *sp = f ? gbi_ptr(&gm, f + kTag[tag], sprite_SIZE) : NULL;
        const u8 prim[4] = { kPrim[colour][0], kPrim[colour][1], kPrim[colour][2], sp ? sprite_alpha(sp) : 0xFF }, env[3] = { 0, 0, 0 };
        bool ok = sp && sprite_decode_lit(&gm, f + kTag[tag], 0, prim, env, false, out);
        free_mem(&gm);
        return ok;
    }
    s32 kind, costume = 0, gkind = -1, colour = 0;
    bool metal = false;
    u32 poly_file = 0, poly_off = 0;   // a polygon's stock icon
    if (piece >= SSB64_HUD_EMBLEM) {
        const s32 k = piece - SSB64_HUD_EMBLEM;
        colour = k & 7, kind = (k >> 3) & 15, gkind = k >> 7;
        if (kind == 15) kind = 0, metal = true;   // Metal Mario's emblem
        if (kind == 14) kind = 0, ssb64_poly_main(0, &poly_file, &poly_off);   // the Fighting Polygons': the Smash logo
        if (colour > 4 || gkind >= SM_ARRAY_COUNT(kGroundFiles) || !kGroundFiles[gkind].file_id) return false;
    } else if (piece >= SSB64_HUD_STOCK) {
        kind = (piece - SSB64_HUD_STOCK) >> 4, costume = (piece - SSB64_HUD_STOCK) & 15;
        metal = kind == 0 && costume == SSB64_COSTUME_METAL;
        if (kind < 12 && costume == SSB64_COSTUME_POLY) ssb64_poly_main(kind, &poly_file, &poly_off);
        costume = costume_frame(kind, costume);
    } else {
        return false;
    }
    if (kind >= SM_ARRAY_COUNT(kSSB64Chars) || !kSSB64Chars[kind].main_file) return false;
    // ref: src/ft/fttypes.h FTSprites { stock_sprite, stock_luts, emblem }, FTAttributes.sprites
    ssb64_rom_reset_arena();
    if (poly_file && gkind < 0) {   // a polygon has no stock icon of its own: the one the 1P game draws (file FTStocksZako)
        const vaddr32 f = ssb64_file_load(llFTStocksZakoFileID);
        const u32 size = ssb64_file_size(llFTStocksZakoFileID);
        GbiMem zm;
        take_mem(&zm);
        bool drawn = false;
        for (u32 o = 0; f && o + sprite_SIZE <= size && !drawn; o += 4) {   // (the file's one whole Sprite)
            const u8 *sp = gbi_ptr(&zm, f + o, sprite_SIZE);
            if (!sp) break;
            const s32 w = sprite_width(sp), h = sprite_height(sp), nb = sprite_nbitmaps(sp);
            const u32 bm = sprite_bitmap_v(sp);
            if (w <= 0 || w > 64 || h <= 0 || h > 64 || nb <= 0 || nb > 64 || sprite_bmfmt(sp) > 4 || sprite_bmsiz(sp) > 3 || bm < f ||
                bm >= f + size || sprite_scalex(sp) != 1.0F || sprite_scaley(sp) != 1.0F)
                continue;
            drawn = sprite_decode_lit(&zm, f + o, 0, NULL, NULL, false, out);
        }
        free_mem(&zm);
        return drawn;
    }
    vaddr32 attr_v = ssb64_file_load(poly_file ? poly_file : metal ? llMMarioMainFileID : kSSB64Chars[kind].main_file);
    vaddr32 gd_v = gkind >= 0 ? ssb64_file_load(kGroundFiles[gkind].file_id) : 0;
    GbiMem gm;
    take_mem(&gm);
    bool ok = false;
    const u8 *attr = attr_v ? gbi_ptr(&gm, attr_v + (poly_file ? poly_off : metal ? 0x2A8 : kSSB64Chars[kind].attr_off), FTAttributes_SIZE) : NULL;
    const u8 *spr = attr && FTAttributes_sprites_v(attr) ? gbi_ptr(&gm, FTAttributes_sprites_v(attr), 12) : NULL;
    if (spr && gkind < 0) {
        const u32 sprite_v = be_u32(spr), luts_v = be_u32(spr + 4);
        const u8 *lut = luts_v ? gbi_ptr(&gm, luts_v + 4u * (u32)costume, 4) : NULL;
        ok = sprite_v && lut && be_u32(lut) && sprite_decode_lit(&gm, sprite_v, be_u32(lut), NULL, NULL, false, out);
    } else if (spr && gd_v) {
        // ifCommonPlayerDamageInitInterface: sprite.red .. blue = gMPCollisionGroundData->emblem_colors[players.color], alpha the sprite's
        const u8 *gd = gbi_ptr(&gm, gd_v + kGroundFiles[gkind].offset, MPGroundData_SIZE);
        const u32 emblem_v = be_u32(spr + 8);
        const u8 *es = emblem_v ? gbi_ptr(&gm, emblem_v, sprite_SIZE) : NULL;
        if (gd && es) {
            const u8 *c = gd + MPGroundData_emblem_colors_OFF + 3 * colour;
            const u8 prim[4] = { c[0], c[1], c[2], sprite_alpha(es) };
            ok = sprite_decode_lit(&gm, emblem_v, 0, prim, NULL, false, out);
        }
    }
    free_mem(&gm);
    return ok;
}

bool ssb64_emblem_load(s32 kind, RmImage *out)
{
    memset(out, 0, sizeof *out);
    if (kind < 0 || kind >= SM_ARRAY_COUNT(kSSB64Chars) || !kSSB64Chars[kind].main_file) return false;
    ssb64_rom_reset_arena();
    GbiMem gm;
    bool ok = false;
    // ref: src/mn/mnplayers/mnplayersvs.c:mnPlayersVSMakeNameAndEmblem: the select screen's panel shows llFTEmblemSprites*Sprite by
    // nFTKind (file 20, src/relocData/20_FTEmblemSprites.spritelist: Mario Donkey Metroid Fox Kirby Zelda Yoshi FZero PMonsters Mother,
    // 64 x 48), drawn in a grey. The sprite structs follow their bitmaps, so file order is the list's: the kind's is the n-th whole
    // Sprite in the file (scale 1, bitmaps inside it).
    static const s8 kEmblem[12] = { 0, 3, 1, 2, 0, 5, 6, 7, 4, 8, 8, 9 };
    if (kind < 12) {
        const vaddr32 f = ssb64_file_load(llFTEmblemSpritesFileID);
        const u32 size = ssb64_file_size(llFTEmblemSpritesFileID);
        take_mem(&gm);
        s32 n = 0;
        for (u32 o = 0; f && o + sprite_SIZE <= size && !ok; o += 4) {
            const u8 *sp = gbi_ptr(&gm, f + o, sprite_SIZE);
            if (!sp) break;
            const s32 w = sprite_width(sp), h = sprite_height(sp), nb = sprite_nbitmaps(sp);
            const u32 bm = sprite_bitmap_v(sp);
            if (w <= 0 || w > 512 || h <= 0 || h > 512 || nb <= 0 || nb > 256 || sprite_bmfmt(sp) > 4 || sprite_bmsiz(sp) > 3 || bm < f ||
                bm >= f + size || sprite_scalex(sp) != 1.0F || sprite_scaley(sp) != 1.0F)
                continue;
            if (n++ == kEmblem[kind]) {
                const u8 prim[4] = { 255, 255, 255, sprite_alpha(sp) };   // (white: the caller tints it)
                ok = sprite_decode_lit(&gm, f + o, 0, prim, NULL, false, out);
            }
        }
        free_mem(&gm);
        if (ok) return true;
        ssb64_rom_reset_arena();
    }
    // the others (the bosses, the polygons): the fighter's own HUD emblem (src/ft/fttypes.h FTSprites.emblem), when it has one
    vaddr32 attr_v = ssb64_file_load(kSSB64Chars[kind].main_file);
    take_mem(&gm);
    const u8 *attr = attr_v ? gbi_ptr(&gm, attr_v + kSSB64Chars[kind].attr_off, FTAttributes_SIZE) : NULL;
    const u8 *spr = attr && FTAttributes_sprites_v(attr) ? gbi_ptr(&gm, FTAttributes_sprites_v(attr), 12) : NULL;
    const u32 emblem_v = spr ? be_u32(spr + 8) : 0;
    const u8 *es = emblem_v ? gbi_ptr(&gm, emblem_v, sprite_SIZE) : NULL;
    if (es) {
        const u8 prim[4] = { 255, 255, 255, sprite_alpha(es) };
        ok = sprite_decode_lit(&gm, emblem_v, 0, prim, NULL, false, out);
    }
    free_mem(&gm);
    return ok;
}

bool ssb64_portrait_load(s32 kind, RmImage *out)
{
    // ref: src/mn/mnplayers/mnplayersvs.c:mnPlayersVSMakePortrait (sprites by nFTKind)
    static const u32 kOff[12] = {
        llMNPlayersPortraitsMarioSprite,  llMNPlayersPortraitsFoxSprite,    llMNPlayersPortraitsDonkeySprite,
        llMNPlayersPortraitsSamusSprite,  llMNPlayersPortraitsLuigiSprite,  llMNPlayersPortraitsLinkSprite,
        llMNPlayersPortraitsYoshiSprite,  llMNPlayersPortraitsCaptainSprite, llMNPlayersPortraitsKirbySprite,
        llMNPlayersPortraitsPikachuSprite, llMNPlayersPortraitsPurinSprite, llMNPlayersPortraitsNessSprite,
    };
    if (kind < 0 || kind >= 12) return false;
    return ssb64_sprite_load(llMNPlayersPortraitsFileID, kOff[kind], out);
}

bool ssb64_stage_select_art(s32 gkind, s32 which, RmImage *out)
{
    memset(out, 0, sizeof *out);
    // ref: src/mn/mnmaps/mnmaps.c:mnMapsMakeStageIcons (the icons by ground kind; Random's small sprite)
    static const u32 kIcon[] = {
        [SSB64_GR_CASTLE] = llMNMapsPeachsCastleSprite,   [SSB64_GR_SECTOR] = llMNMapsSectorZSprite,
        [SSB64_GR_JUNGLE] = llMNMapsCongoJungleSprite,    [SSB64_GR_ZEBES] = llMNMapsPlanetZebesSprite,
        [SSB64_GR_HYRULE] = llMNMapsHyruleCastleSprite,   [SSB64_GR_YOSTER] = llMNMapsYoshisIslandSprite,
        [SSB64_GR_PUPUPU] = llMNMapsDreamLandSprite,      [SSB64_GR_YAMABUKI] = llMNMapsSaffronCitySprite,
        [SSB64_GR_INISHIE] = llMNMapsMushroomKingdomSprite,
    };
    if (gkind < 0) // the Random tile: its big sprite for the close-up, the small one for the list
        return ssb64_sprite_load(llMNMapsFileID, which == STAGE_ART_PREVIEW ? llMNMapsRandomBigSprite : llMNMapsRandomSmallSprite, out);
    u32 icon = gkind < SM_ARRAY_COUNT(kIcon) ? kIcon[gkind] : 0;
    if (which == STAGE_ART_ICON && icon && ssb64_sprite_load(llMNMapsFileID, icon, out)) return true;
    // the preview: the stage's wallpaper (MPGroundData.wallpaper; mnMapsMakeWallpaper shows it behind the
    // 3D preview), also the icon of a stage the stage select doesn't list (Meta Crystal)
    if (gkind < SM_ARRAY_COUNT(kGroundFiles) && kGroundFiles[gkind].file_id) {
        ssb64_rom_reset_arena();
        vaddr32 f = ssb64_file_load(kGroundFiles[gkind].file_id);
        GbiMem gm;
        take_mem(&gm);
        const u8 *gd = f ? gbi_ptr(&gm, f + kGroundFiles[gkind].offset, MPGroundData_SIZE) : NULL;
        bool ok = gd && MPGroundData_wallpaper_v(gd) && sprite_decode(&gm, MPGroundData_wallpaper_v(gd), out);
        free_mem(&gm);
        if (ok) return true;
        rm_image_free(out);
        memset(out, 0, sizeof *out);
    }
    return icon && ssb64_sprite_load(llMNMapsFileID, icon, out);
}
