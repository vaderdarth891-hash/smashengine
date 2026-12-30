// ssb64_gbi.c — F3DEX2 display lists -> render model (ssb64_gbi.h). Render-side import only.
//
// GBI word layouts follow the decomp's include/PR/gbi.h with F3DEX_GBI_2 (the build's microcode).
#include "ssb64_gbi.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- F3DEX2 opcodes and mode bits (include/PR/gbi.h, F3DEX_GBI_2) ---------------------------------
enum {
    G_NOOP = 0x00, G_VTX = 0x01, G_MODIFYVTX = 0x02, G_CULLDL = 0x03, G_BRANCH_Z = 0x04, G_TRI1 = 0x05, G_TRI2 = 0x06,
    G_QUAD = 0x07, G_SPECIAL_3 = 0xD3, G_SPECIAL_2 = 0xD4, G_SPECIAL_1 = 0xD5, G_DMA_IO = 0xD6, G_TEXTURE = 0xD7,
    G_POPMTX = 0xD8, G_GEOMETRYMODE = 0xD9, G_MTX = 0xDA, G_MOVEWORD = 0xDB, G_MOVEMEM = 0xDC, G_LOAD_UCODE = 0xDD,
    G_DL = 0xDE, G_ENDDL = 0xDF, G_SPNOOP = 0xE0, G_RDPHALF_1 = 0xE1, G_SETOTHERMODE_L = 0xE2, G_SETOTHERMODE_H = 0xE3,
    G_TEXRECT = 0xE4, G_TEXRECTFLIP = 0xE5, G_RDPLOADSYNC = 0xE6, G_RDPPIPESYNC = 0xE7, G_RDPTILESYNC = 0xE8,
    G_RDPFULLSYNC = 0xE9, G_SETKEYGB = 0xEA, G_SETKEYR = 0xEB, G_SETCONVERT = 0xEC, G_SETSCISSOR = 0xED,
    G_SETPRIMDEPTH = 0xEE, G_RDPSETOTHERMODE = 0xEF, G_LOADTLUT = 0xF0, G_RDPHALF_2 = 0xF1, G_SETTILESIZE = 0xF2,
    G_LOADBLOCK = 0xF3, G_LOADTILE = 0xF4, G_SETTILE = 0xF5, G_FILLRECT = 0xF6, G_SETFILLCOLOR = 0xF7,
    G_SETFOGCOLOR = 0xF8, G_SETBLENDCOLOR = 0xF9, G_SETPRIMCOLOR = 0xFA, G_SETENVCOLOR = 0xFB, G_SETCOMBINE = 0xFC,
    G_SETTIMG = 0xFD, G_SETZIMG = 0xFE, G_SETCIMG = 0xFF,
};
#define G_ZBUFFER 0x00000001u
#define G_SHADE 0x00000004u
#define G_CULL_FRONT 0x00000200u
#define G_CULL_BACK 0x00000400u
#define G_FOG 0x00010000u
#define G_LIGHTING 0x00020000u
#define G_TEXTURE_GEN 0x00040000u
#define G_MW_SEGMENT 0x06
enum { G_IM_FMT_RGBA, G_IM_FMT_YUV, G_IM_FMT_CI, G_IM_FMT_IA, G_IM_FMT_I };
enum { G_IM_SIZ_4b, G_IM_SIZ_8b, G_IM_SIZ_16b, G_IM_SIZ_32b };
#define G_MTX_PUSH 0x01u   // F3DEX2 params are XOR'd with G_MTX_PUSH (gbi.h)
#define G_MTX_LOAD 0x02u
#define G_MTX_PROJECTION 0x04u
// other mode L (render mode) bits
#define RM_Z_CMP 0x10u
#define RM_Z_UPD 0x20u
#define RM_CVG_X_ALPHA 0x1000u
#define RM_ALPHA_CVG_SEL 0x2000u
#define RM_FORCE_BL 0x4000u
#define RM_ZMODE_DEC 0xC00u

// SSB64 MObj flags (ref: src/sys/objtypes.h MOBJ_FLAG_*)
#define MOBJ_FLAG_ALPHA (1u << 0)
#define MOBJ_FLAG_SPLIT (1u << 1)
#define MOBJ_FLAG_PALETTE (1u << 2)
#define MOBJ_FLAG_FRAC (1u << 4)
#define MOBJ_FLAG_TEXTURE (1u << 7)
#define MOBJ_FLAG_PRIMCOLOR (1u << 9)
#define MOBJ_FLAG_ENVCOLOR (1u << 10)
#define MOBJ_FLAG_LIGHT1 (1u << 12)
#define MOBJ_FLAG_LIGHT2 (1u << 13)
#define MOBJ_FLAG_BLENDCOLOR (1u << 11)

#include "gen/ssb64_render_data.h"

static u32 rd32(const GbiMem *m, u32 v)
{
    const u8 *p = gbi_ptr(m, v, 4);
    return p ? be_u32(p) : 0;
}
static u16 rd16(const GbiMem *m, u32 v)
{
    const u8 *p = gbi_ptr(m, v, 2);
    return p ? be_u16(p) : 0;
}
static u8 rd8(const GbiMem *m, u32 v)
{
    const u8 *p = gbi_ptr(m, v, 1);
    return p ? p[0] : 0;
}
static f32 u2f(u32 u)
{
    f32 f;
    memcpy(&f, &u, 4);
    return f;
}

// --- material objects -----------------------------------------------------------------------------

static void unpack_rgba(u32 c, u8 out[4])
{
    out[0] = (u8)(c >> 24);
    out[1] = (u8)(c >> 16);
    out[2] = (u8)(c >> 8);
    out[3] = (u8)c;
}

bool gbi_mobj_init(const GbiMem *m, u32 sub, GbiMObj *mo)
{
    memset(mo, 0, sizeof *mo);
    const u8 *p = gbi_ptr(m, sub, MObjSub_SIZE);
    if (!p) return false;
    mo->sub = sub;
    mo->lfrac = (f32)MObjSub_prim_l(p) / 255.0F;
    mo->trau = MObjSub_trau(p);
    mo->trav = MObjSub_trav(p);
    mo->scau = MObjSub_scau(p);
    mo->scav = MObjSub_scav(p);
    mo->scrollu = MObjSub_scrollu(p);
    mo->scrollv = MObjSub_scrollv(p);
    mo->unk24 = mo->trau;   // gcAddMObjForDObj: unk24 = trau, unk28 = scau
    mo->unk28 = mo->scau;
    mo->unk44 = MObjSub_unk44(p);
    unpack_rgba(MObjSub_primcolor_pack(p), mo->prim);
    unpack_rgba(MObjSub_envcolor_pack(p), mo->env);
    unpack_rgba(MObjSub_blendcolor_pack(p), mo->blend);
    unpack_rgba(be_u32(p + 0x60), mo->light1);   // MObjSub.light1color / light2color
    unpack_rgba(be_u32(p + 0x64), mo->light2);
    return true;
}

// One material track's interpolation state while a matanim stream is walked (ref: gcParseMObjMatAnimJoint).
typedef struct MatTrack { bool used; u8 kind; f32 vb, vt, rb, rt, t0, linv; } MatTrack;
enum { MK_LINEAR = 1, MK_CUBIC, MK_STEP };

static f32 track_eval(const MatTrack *t, f32 f)
{
    f32 len = f - t->t0;
    switch (t->kind) {
    case MK_LINEAR: return t->vb + len * t->rb;
    case MK_STEP: return (t->linv <= len) ? t->vt : t->vb;
    case MK_CUBIC: { // ref: gcPlayMObjMatAnim
        f32 li2 = t->linv * t->linv, l2 = len * len, a = t->linv * l2, b = len * l2 * li2;
        f32 c = 2.0F * b * t->linv, d = 3.0F * l2 * li2, e = b - a;
        return t->vb * ((c - d) + 1.0F) + t->vt * (d - c) + t->rb * ((e - a) + len) + t->rt * e;
    }
    default: return t->vt;
    }
}

static u32 color_eval(const MatTrack *t, f32 f)
{
    u32 b, e;
    memcpy(&b, &t->vb, 4);
    memcpy(&e, &t->vt, 4);
    f32 len = f - t->t0;
    if (t->kind == MK_STEP) return (t->linv <= len) ? e : b;
    f32 k = len * t->linv;
    if (k < 0.0F) k = 0.0F;
    if (k > 1.0F) k = 1.0F;
    u32 out = 0;
    for (int s = 0; s < 32; s += 8) {
        f32 x = (f32)((b >> s) & 0xFF) * (1.0F - k) + (f32)((e >> s) & 0xFF) * k;
        out |= ((u32)(x + 0.5F) & 0xFF) << s;
    }
    return out;
}

void gbi_mobj_matanim(const GbiMem *m, u32 script, f32 frame, GbiMObj *mo)
{
    if (!script) return;
    MatTrack mat[10], ext[5];
    memset(mat, 0, sizeof mat);
    memset(ext, 0, sizeof ext);
    f32 T = 0.0F;
    u32 pc = script;
    for (int guard = 0; guard < 4096; guard++) {
        u32 w = rd32(m, pc);
        u32 op = w >> 25, flags = (w >> 15) & 0x3FF;
        f32 payload = (f32)(w & 0x7FFF);
        if (T > frame) break;
        if (op == 0) break;                               // End
        if (op == 1 || op == 14) {                        // Jump / SetAnim (a loop): stop at its first pass
            u32 to = rd32(m, pc + 4);
            if (!to || to == script) break;
            pc = to;
            continue;
        }
        if (op == 2) { T += payload; pc += 4; continue; } // Wait
        pc += 4;
        bool is_ext = op >= 18 && op <= 21;
        MatTrack *tr = is_ext ? ext : mat;
        int ntr = is_ext ? 5 : 10;
        if ((op >= 3 && op <= 12) || is_ext) {
            for (int i = 0; i < ntr && flags; i++, flags >>= 1) {
                if (!(flags & 1)) continue;
                MatTrack *t = &tr[i];
                t->used = true;
                switch (op) {
                case 3: case 4: case 20: case 21:        // SetVal(Block), SetExtVal(Block): linear
                    t->vb = t->vt;
                    memcpy(&t->vt, &(u32){ rd32(m, pc) }, 4);
                    pc += 4;
                    t->kind = MK_LINEAR;
                    if (is_ext) t->linv = payload != 0.0F ? 1.0F / payload : 1.0F;
                    else if (payload != 0.0F) t->rb = (t->vt - t->vb) / payload;
                    t->rt = 0.0F;
                    t->t0 = T;
                    break;
                case 5: case 6:                          // SetValRate(Block): cubic
                    t->vb = t->vt;
                    t->vt = u2f(rd32(m, pc));
                    t->rb = t->rt;
                    t->rt = u2f(rd32(m, pc + 4));
                    pc += 8;
                    t->kind = MK_CUBIC;
                    if (payload != 0.0F) t->linv = 1.0F / payload;
                    t->t0 = T;
                    break;
                case 7:                                  // SetTargetRate
                    t->rt = u2f(rd32(m, pc));
                    pc += 4;
                    break;
                case 8: case 9:                          // SetVal0Rate(Block): cubic to rest
                    t->vb = t->vt;
                    t->vt = u2f(rd32(m, pc));
                    pc += 4;
                    t->rb = t->rt;
                    t->rt = 0.0F;
                    t->kind = MK_CUBIC;
                    if (payload != 0.0F) t->linv = 1.0F / payload;
                    t->t0 = T;
                    break;
                case 10: case 11: case 18: case 19:      // SetValAfter(Block), SetExtValAfter(Block): step
                    t->vb = t->vt;
                    memcpy(&t->vt, &(u32){ rd32(m, pc) }, 4);
                    pc += 4;
                    t->kind = MK_STEP;
                    t->linv = payload;
                    t->rt = 0.0F;
                    t->t0 = T;
                    break;
                case 12:                                 // length add
                    t->t0 -= payload;
                    break;
                default: break;
                }
            }
            if (op == 3 || op == 5 || op == 8 || op == 10 || op == 18 || op == 20) T += payload;
            continue;
        }
        if (op == 22) { // ANIM_CMD_22: wait + words per flag (unk4C..): skip the words
            for (int i = 0; i < 5; i++)
                if (flags & (1u << i)) pc += 4;
            T += payload;
            continue;
        }
        // 13 SetInterp, 15 SetFlags, 16/17/23: no payload words we use
    }
    for (int i = 0; i < 10; i++) {
        if (!mat[i].used) continue;
        f32 v = track_eval(&mat[i], frame);
        switch (13 + i) { // nGCAnimTrack*
        case 13: mo->texture_id_curr = v; break;
        case 14: mo->trau = v; break;
        case 15: mo->trav = v; break;
        case 16: mo->scau = v; break;
        case 17: mo->scav = v; break;
        case 18: mo->texture_id_next = v; break;
        case 19: mo->scrollu = v; break;
        case 20: mo->scrollv = v; break;
        case 21: mo->lfrac = v; break;
        case 22: mo->palette_id = v; break;
        }
    }
    for (int i = 0; i < 5; i++) {
        if (!ext[i].used) continue;
        u32 c = color_eval(&ext[i], frame);
        if (i == 0) unpack_rgba(c, mo->prim);
        else if (i == 1) unpack_rgba(c, mo->env);
        else if (i == 2) unpack_rgba(c, mo->blend);
        else if (i == 3) unpack_rgba(c, mo->light1);
        else if (i == 4) unpack_rgba(c, mo->light2);
    }
}

// --- the interpreter ------------------------------------------------------------------------------

void gbi_init(Gbi *g, const GbiMem *mem, RmModel *out)
{
    memset(g, 0, sizeof *g);
    g->mem = mem;
    g->out = out;
    g->dirty = true;
    gbi_reset_state(g, G_ZBUFFER | G_SHADE | G_CULL_BACK | G_LIGHTING, 0, 0);
}

void gbi_reset_state(Gbi *g, u32 geom, u32 om_h, u32 om_l)
{
    g->s.geom = geom;
    g->s.om_h = om_h;
    g->s.om_l = om_l;
    g->s.tex_s = g->s.tex_t = 0xFFFF;
    g->mtx_top = 0;
    g->mtx_active = false;
    g->dirty = true;
}

void gbi_set_mobjs(Gbi *g, const GbiMObj *mobjs, s32 n)
{
    if (n > GBI_MOBJ_MAX) n = GBI_MOBJ_MAX;
    if (n > 0) memcpy(g->mobj, mobjs, sizeof *mobjs * (size_t)n);
    g->nmobj = n;
}

static u32 resolve(const Gbi *g, u32 a)
{
    if (a >= SSB64_VADDR_BASE) return a;
    u32 seg = (a >> 24) & 0xF;
    return g->s.seg[seg] ? g->s.seg[seg] + (a & 0xFFFFFF) : 0;
}

// Texel size in bits and bytes per row for a format.
static u32 siz_bits(u32 siz) { return 4u << siz; }

// Where TMEM byte `tb` came from in RAM, 0 if nothing loaded it.
static u32 tmem_src(const GbiState *s, u32 tb)
{
    for (int i = 7; i >= 0; i--) {
        const GbiLoad *l = &s->load[i];
        if (!l->used || tb < (u32)l->tmem * 8 || tb >= (u32)l->tmem_end * 8) continue;
        u32 rel = tb - (u32)l->tmem * 8;
        if (l->block) return l->src + rel;
        u32 lb = (u32)l->line * 8;
        if (!lb) return 0;
        return l->src + ((u32)l->ult + rel / lb) * l->row_bytes + (((u32)l->uls * siz_bits(l->siz)) >> 3) + rel % lb;
    }
    return 0;
}

static bool tmem_swizzled(const GbiState *s, u32 tb)
{
    for (int i = 7; i >= 0; i--) {
        const GbiLoad *l = &s->load[i];
        if (l->used && tb >= (u32)l->tmem * 8 && tb < (u32)l->tmem_end * 8) return l->swz != 0;
    }
    return false;
}

static void rgba16(u16 c, u8 *o)
{
    o[0] = (u8)(((c >> 11) & 31) * 255 / 31);
    o[1] = (u8)(((c >> 6) & 31) * 255 / 31);
    o[2] = (u8)(((c >> 1) & 31) * 255 / 31);
    o[3] = (c & 1) ? 255 : 0;
}

static void texel(u32 fmt, u32 siz, u32 raw, u8 *o)
{
    switch (fmt) {
    case G_IM_FMT_RGBA:
        if (siz == G_IM_SIZ_32b) { o[0] = (u8)(raw >> 24); o[1] = (u8)(raw >> 16); o[2] = (u8)(raw >> 8); o[3] = (u8)raw; }
        else rgba16((u16)raw, o);
        return;
    case G_IM_FMT_IA:
        if (siz == G_IM_SIZ_4b) { u8 i = (u8)(((raw >> 1) & 7) * 255 / 7); o[0] = o[1] = o[2] = i; o[3] = (raw & 1) ? 255 : 0; }
        else if (siz == G_IM_SIZ_8b) { u8 i = (u8)((raw >> 4) * 17); o[0] = o[1] = o[2] = i; o[3] = (u8)((raw & 15) * 17); }
        else { o[0] = o[1] = o[2] = (u8)(raw >> 8); o[3] = (u8)raw; }
        return;
    case G_IM_FMT_I:
    default:
        if (siz == G_IM_SIZ_4b) { u8 i = (u8)(raw * 17); o[0] = o[1] = o[2] = o[3] = i; }
        else { u8 i = (u8)raw; o[0] = o[1] = o[2] = o[3] = i; }
        return;
    }
}

u8 *gbi_decode_image(const GbiMem *m, u32 addr, u32 fmt, u32 siz, u32 w, u32 h, u32 stride, u32 tlut, bool tlut_ia,
                     bool tmem_swizzled)
{
    u8 *out = calloc((size_t)w * h, 4);
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) {
            u32 bit = x * siz_bits(siz), off = bit >> 3, raw;
            if (tmem_swizzled && (y & 1)) off ^= siz == G_IM_SIZ_32b ? 8u : 4u;
            u32 a = addr + y * stride + off;
            if (siz == G_IM_SIZ_4b) raw = (rd8(m, a) >> ((bit & 4) ? 0 : 4)) & 15;
            else if (siz == G_IM_SIZ_8b) raw = rd8(m, a);
            else if (siz == G_IM_SIZ_16b) raw = rd16(m, a);
            else raw = rd32(m, a);
            u8 *o = &out[(y * w + x) * 4];
            if (fmt == G_IM_FMT_CI) {
                u16 c = rd16(m, tlut + raw * 2);
                if (tlut_ia) { o[0] = o[1] = o[2] = (u8)(c >> 8); o[3] = (u8)c; }
                else rgba16(c, o);
            } else texel(fmt, siz, raw, o);
        }
    return out;
}

static u32 fnv(u32 h, u32 v)
{
    for (int i = 0; i < 4; i++) h = (h ^ ((v >> (8 * i)) & 0xFF)) * 16777619u;
    return h;
}

// The texture a tile samples, decoded through the TMEM loads. Returns the model's texture index.
static s32 tile_texture(Gbi *g, u32 t, u16 *tw, u16 *th)
{
    const GbiState *s = &g->s;
    const GbiTile *tl = &s->tile[t & 7];
    // The RDP clamps at the tile's window (sl..sh) first when the clamp bit is set, and then wraps (or mirrors) at the
    // mask. Without clamp the image is the mask's size and the sampler repeats or mirrors it. With clamp and a mask
    // smaller than the window (Mario's cap emblem: the left half of the M, mirror + clamp, mask 16 in a 32 window) the
    // window is the image, each of its texels read through the mask and the mirror, and the sampler only clamps.
    // (ref: the RDP's tile coordinate unit; claim ssb64.gbi.clamp-mask)
    u32 w = ((u32)(tl->lrs - tl->uls) >> 2) + 1, h = ((u32)(tl->lrt - tl->ult) >> 2) + 1;
    bool map_s = false, map_t = false;
    if (tl->masks) {
        if (!(tl->cms & 2)) w = 1u << tl->masks;
        else map_s = (1u << tl->masks) < w;
    }
    if (tl->maskt) {
        if (!(tl->cmt & 2)) h = 1u << tl->maskt;
        else map_t = (1u << tl->maskt) < h;
    }
    if (w > 1024 || h > 1024 || w == 0 || h == 0) return -1;
    u32 line = (u32)tl->line * (tl->siz == G_IM_SIZ_32b ? 16 : 8);   // (32-bit: see the tile load)
    if (!line) line = (w * siz_bits(tl->siz) + 63) / 64 * 8;
    u32 key = 2166136261u;
    u32 src0 = tmem_src(s, (u32)tl->tmem * 8);
    if (!src0) return -1;
    bool ci = tl->fmt == G_IM_FMT_CI, tlut_ia = ((s->om_h >> 14) & 3) == 3;
    u32 pal = 0;
    if (ci) {
        u32 entry = 256 + (tl->siz == G_IM_SIZ_4b ? (u32)tl->pal * 16 : 0);
        if (!s->tlut.used || entry < s->tlut.tmem) return -1;
        pal = s->tlut.src + (entry - s->tlut.tmem) * 2;
    }
    key = fnv(key, src0);
    key = fnv(key, tl->fmt | (u32)tl->siz << 4 | (u32)tl->tmem << 8);
    key = fnv(key, w | h << 16);
    if (map_s || map_t)   // (the same window read through another mask or mirror is another image)
        key = fnv(key, (map_s ? 1u : 0u) | (map_t ? 2u : 0u) | (u32)tl->masks << 4 | (u32)tl->maskt << 8 | (u32)(tl->cms & 1) << 12 |
                           (u32)(tl->cmt & 1) << 13);
    key = fnv(key, line);
    key = fnv(key, pal | (tlut_ia ? 1u : 0u));
    *tw = (u16)w;
    *th = (u16)h;
    s32 have = rm_find_texture(g->out, key);
    if (have >= 0) return have;
    u8 *rgba = calloc((size_t)w * h, 4);
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) {
            u32 sx = x, sy = y;   // the texel the window's (x, y) reads: through the mask and the mirror
            if (map_s) {
                u32 mk = 1u << tl->masks;
                if ((tl->cms & 1) && (sx & mk)) sx = ~sx;
                sx &= mk - 1;
            }
            if (map_t) {
                u32 mk = 1u << tl->maskt;
                if ((tl->cmt & 1) && (sy & mk)) sy = ~sy;
                sy &= mk - 1;
            }
            u32 bit = sx * siz_bits(tl->siz), tb = (u32)tl->tmem * 8 + sy * line + (bit >> 3);
            // A zero-dxt LoadBlock copies RAM verbatim, and the sampler reads odd rows with their
            // words swapped: such data is stored pre-swizzled.
            if ((sy & 1) && tmem_swizzled(s, tb)) tb ^= tl->siz == G_IM_SIZ_32b ? 8u : 4u;
            u32 a = tmem_src(s, tb), raw;
            if (!a) continue;
            if (tl->siz == G_IM_SIZ_4b) raw = (rd8(g->mem, a) >> ((bit & 4) ? 0 : 4)) & 15;
            else if (tl->siz == G_IM_SIZ_8b) raw = rd8(g->mem, a);
            else if (tl->siz == G_IM_SIZ_16b) raw = rd16(g->mem, a);
            else raw = rd32(g->mem, a);
            u8 *o = &rgba[(y * w + x) * 4];
            if (ci) {
                u16 c = rd16(g->mem, pal + raw * 2);
                if (tlut_ia) { o[0] = o[1] = o[2] = (u8)(c >> 8); o[3] = (u8)c; }
                else rgba16(c, o);
            } else texel(tl->fmt, tl->siz, raw, o);
        }
    return rm_add_texture(g->out, key, (u16)w, (u16)h, rgba);
}

// Decode a G_SETCOMBINE into unified input indices (see RmCombine and the mesh shader):
// 0 COMBINED, 1 TEXEL0, 2 TEXEL1, 3 PRIM, 4 SHADE, 5 ENV, 6 ONE, 7 ZERO, 8..13 the alpha of 0..5
// (colour C only), 14 LOD_FRACTION, 15 PRIM_LOD_FRAC, 16 NOISE.
static u8 cc_a(u32 v) { return v <= 5 ? (u8)v : v == 6 ? 6 : v == 7 ? 16 : 7; }
static u8 cc_b(u32 v) { return v <= 5 ? (u8)v : 7; }
static u8 cc_c(u32 v)
{
    if (v <= 5) return (u8)v;
    if (v >= 7 && v <= 12) return (u8)(8 + (v - 7));
    if (v == 13) return 14;
    if (v == 14) return 15;
    return 7;
}
static u8 cc_d(u32 v) { return v <= 5 ? (u8)v : v == 6 ? 6 : 7; }
static u8 ac_abd(u32 v) { return v <= 5 ? (u8)v : v == 6 ? 6 : 7; }
static u8 ac_c(u32 v) { return v == 0 ? 14 : v <= 5 ? (u8)v : v == 6 ? 15 : 7; }

static void decode_combine(u32 w0, u32 w1, RmCombine cc[2])
{
    u32 a0 = (w0 >> 20) & 15, c0 = (w0 >> 15) & 31, Aa0 = (w0 >> 12) & 7, Ac0 = (w0 >> 9) & 7;
    u32 a1 = (w0 >> 5) & 15, c1 = w0 & 31;
    u32 b0 = (w1 >> 28) & 15, b1 = (w1 >> 24) & 15, Aa1 = (w1 >> 21) & 7, Ac1 = (w1 >> 18) & 7;
    u32 d0 = (w1 >> 15) & 7, Ab0 = (w1 >> 12) & 7, Ad0 = (w1 >> 9) & 7, d1 = (w1 >> 6) & 7, Ab1 = (w1 >> 3) & 7, Ad1 = w1 & 7;
    cc[0] = (RmCombine){ { cc_a(a0), cc_b(b0), cc_c(c0), cc_d(d0) }, { ac_abd(Aa0), ac_abd(Ab0), ac_c(Ac0), ac_abd(Ad0) } };
    cc[1] = (RmCombine){ { cc_a(a1), cc_b(b1), cc_c(c1), cc_d(d1) }, { ac_abd(Aa1), ac_abd(Ab1), ac_c(Ac1), ac_abd(Ad1) } };
}

static bool uses_input(const RmCombine *c, int n, u8 in)
{
    for (int k = 0; k < n; k++)
        for (int i = 0; i < 4; i++)
            if (c[k].c[i] == in || c[k].a[i] == in || (in <= 5 && c[k].c[i] == 8 + in)) return true;
    return false;
}

// The sampler's wrap of an axis: a set clamp bit is a clamp (tile_texture has already folded the mask and the mirror into the
// window's image when the mask is the smaller); without it the image is the mask's size and repeats or mirrors.
static u8 wrap_of(u32 cm, u32 mask, u32 lo, u32 hi)
{
    (void)mask, (void)lo, (void)hi;
    if (cm & 2) return RM_WRAP_CLAMP;
    return (cm & 1) ? RM_WRAP_MIRROR : RM_WRAP_REPEAT;
}

typedef struct TileUV { f32 sc_s, sc_t, off_s, off_t, inv_w, inv_h; } TileUV;
static TileUV tile_uv[2];

static f32 shift_scale(u32 sh)
{
    if (!sh) return 1.0F;
    if (sh <= 10) return 1.0F / (f32)(1u << sh);
    return (f32)(1u << (16 - sh));
}

static bool light_chroma(const u8 c[4])
{
    u8 mx = c[0] > c[1] ? c[0] : c[1], mn = c[0] < c[1] ? c[0] : c[1];
    if (c[2] > mx) mx = c[2];
    if (c[2] < mn) mn = c[2];
    return mx - mn > 12;
}

// Open a draw for the current material state.
static void open_draw(Gbi *g)
{
    const GbiState *s = &g->s;
    RmDraw *d = rm_push_draw(g->out);
    d->first = g->out->nv;
    bool two = ((s->om_h >> 20) & 3) == 1;
    decode_combine(s->cc0, s->cc1, d->cc);
    if (two) d->flags |= RM_TWO_CYCLE;
    else d->cc[1] = d->cc[0];
    if (s->geom & G_LIGHTING) d->flags |= RM_LIT;
    if (s->geom & G_SHADE) d->flags |= RM_SHADE;
    if (s->geom & G_CULL_BACK) d->flags |= RM_CULL_BACK;
    if (s->geom & G_CULL_FRONT) d->flags |= RM_CULL_FRONT;
    if (s->geom & G_FOG) d->flags |= RM_FOG;
    if ((s->geom & G_ZBUFFER) && (s->om_l & RM_Z_CMP)) d->flags |= RM_ZTEST;
    if ((s->geom & G_ZBUFFER) && (s->om_l & RM_Z_UPD)) d->flags |= RM_ZWRITE;
    if ((s->om_l & RM_ZMODE_DEC) == RM_ZMODE_DEC) d->flags |= RM_DECAL;
    // Blender: the last cycle's (P,A,M,B). Translucent = IN * IN_ALPHA + MEM * (1 - IN_ALPHA).
    u32 sh = two ? 16 : 18;
    u32 bl_a = (s->om_l >> (sh + 8)) & 3, bl_m = (s->om_l >> (sh + 4)) & 3, bl_b = (s->om_l >> sh) & 3;
    if ((s->om_l & RM_FORCE_BL) && bl_m == 1 && bl_a == 0 && bl_b == 0) d->flags |= RM_BLEND;
    // The second DL-link list is drawn with the translucent surface mode (ref: src/gr/grdisplay.c
    // dGRDisplayDescs: DL head 1 is G_RM_AA_ZB_XLU_SURF / G_RM_AA_XLU_SURF).
    if (g->layer == 1) d->flags |= RM_BLEND;
    if ((s->om_l & 3) == 1 || ((s->om_l & RM_CVG_X_ALPHA) && (s->om_l & RM_ALPHA_CVG_SEL))) {
        d->flags |= RM_ALPHA_TEST;
        d->alpha_ref = ((s->om_l & 3) == 1 && s->blend[3]) ? (f32)s->blend[3] / 255.0F : 0.5F;
    }
    if (((s->om_h >> 12) & 3) == 0) d->flags |= RM_FILTER_POINT;
    if (s->geom & G_TEXTURE_GEN) d->flags |= RM_TEXGEN;
    memcpy(d->prim, s->prim, 4);
    memcpy(d->env, s->env, 4);
    memcpy(d->fog, s->fog, 4);
    // A coloured directional light (Mario's brown shoes, Yoshi's red spikes, DK's mouth: the light colours a material or its list sets)
    // tints the shade; white ones (every fighter's own, with their grey or tinted ambients) keep the view's lighting, tuned for them.
    if (s->lcol[3] && light_chroma(s->lcol)) {
        memcpy(d->lcol, s->lcol, 4);
        memcpy(d->amb, s->lamb, 4);
    }
    if (s->lcol[3]) {   // (a dark one too: the effects' lit draws shade from it, the Falcon car's black hood)
        memcpy(d->mlcol, s->lcol, 4);
        memcpy(d->mlamb, s->lamb, 4);
    }
    d->prim_lod = s->prim_lod;
    d->layer = g->layer;
    int ntiles = (uses_input(d->cc, two ? 2 : 1, 2)) ? 2 : 1;
    bool uses_t0 = uses_input(d->cc, two ? 2 : 1, 1);
    for (int k = 0; k < 2; k++) tile_uv[k] = (TileUV){ 0, 0, 0, 0, 0, 0 };
    if (s->tex_on && (uses_t0 || ntiles == 2)) {
        for (int k = 0; k < ntiles; k++) {
            u32 t = (s->tex_tile + (u32)k) & 7;
            u16 tw = 0, th = 0;
            d->tex[k] = tile_texture(g, t, &tw, &th);
            const GbiTile *tl = &s->tile[t];
            d->wrap[k][0] = wrap_of(tl->cms, tl->masks, tl->uls, tl->lrs);
            d->wrap[k][1] = wrap_of(tl->cmt, tl->maskt, tl->ult, tl->lrt);
            if (d->tex[k] < 0) continue;
            f32 ss = (s->tex_s == 0xFFFF ? 65536.0F : (f32)s->tex_s) / 65536.0F / 32.0F;
            f32 st = (s->tex_t == 0xFFFF ? 65536.0F : (f32)s->tex_t) / 65536.0F / 32.0F;
            tile_uv[k] = (TileUV){ ss * shift_scale(tl->shifts), st * shift_scale(tl->shiftt), (f32)tl->uls / 4.0F,
                                   (f32)tl->ult / 4.0F, 1.0F / (f32)tw, 1.0F / (f32)th };
            if (k == 0) {
                d->texgen_scale[0] = (f32)(s->tex_s >> 6) ;
                d->texgen_scale[1] = (f32)(s->tex_t >> 6);
            }
        }
    }
    g->dirty = false;
}

static void emit_vertex(Gbi *g, int i)
{
    RmVertex *o = rm_push_verts(g->out, 1);
    RmDraw *d = &g->out->d[g->out->nd - 1];
    d->count++;
    o->pos[0] = g->v[i].p[0];
    o->pos[1] = g->v[i].p[1];
    o->pos[2] = g->v[i].p[2];
    for (int k = 0; k < 2; k++) {
        const TileUV *u = &tile_uv[k];
        f32 s = ((f32)g->v[i].s * u->sc_s - u->off_s) * u->inv_w, t = ((f32)g->v[i].t * u->sc_t - u->off_t) * u->inv_h;
        if (k == 0) { o->uv0[0] = s; o->uv0[1] = t; }
        else { o->uv1[0] = s; o->uv1[1] = t; }
    }
    memcpy(o->color, g->v[i].c, 4);
    o->bone = g->v[i].bone;
    RmModel *m = g->out;
    for (int k = 0; k < 3; k++) {
        f32 *mn = &m->bmin.x, *mx = &m->bmax.x;
        if (o->pos[k] < mn[k]) mn[k] = o->pos[k];
        if (o->pos[k] > mx[k]) mx[k] = o->pos[k];
    }
}

static void tri(Gbi *g, u32 a, u32 b, u32 c)
{
    if (a >= GBI_VTX_MAX || b >= GBI_VTX_MAX || c >= GBI_VTX_MAX) return;
    if (g->dirty || g->out->nd == 0) open_draw(g);
    emit_vertex(g, (int)a);
    emit_vertex(g, (int)b);
    emit_vertex(g, (int)c);
    g->ntris++;
}

static void load_mtx(Gbi *g, u32 addr, u32 params)
{
    const u8 *p = gbi_ptr(g->mem, addr, 64);
    if (!p || (params & G_MTX_PROJECTION)) return;
    f32 m[4][4];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            s16 hi = (s16)be_u16(p + (i * 4 + j) * 2);
            u16 lo = be_u16(p + 32 + (i * 4 + j) * 2);
            m[i][j] = (f32)((s32)((u32)(u16)hi << 16 | lo)) / 65536.0F;
        }
    // F3DEX2 stores the push flag inverted (G_MTX_NOPUSH = 0 means push).
    bool push = (params & G_MTX_PUSH) != 0;
    bool load = (params & G_MTX_LOAD) != 0;
    if (push && g->mtx_top + 1 < GBI_MTX_STACK) {
        memcpy(g->mtx[g->mtx_top + 1], g->mtx[g->mtx_top], sizeof m);
        g->mtx_top++;
    }
    if (!g->mtx_active) {
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) g->mtx[g->mtx_top][i][j] = (i == j) ? 1.0F : 0.0F;
        g->mtx_active = true;
    }
    if (load) memcpy(g->mtx[g->mtx_top], m, sizeof m);
    else {
        f32 r[4][4], (*c)[4] = g->mtx[g->mtx_top];
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) r[i][j] = m[i][0] * c[0][j] + m[i][1] * c[1][j] + m[i][2] * c[2][j] + m[i][3] * c[3][j];
        memcpy(c, r, sizeof r);
    }
}

// The GBI words gcDrawMObjForDObj writes for one MObj (ref: src/sys/objdisplay.c:gcDrawMObjForDObj).
static int mobj_words(const Gbi *g, const GbiMObj *mo, u32 *w)
{
    const u8 *sp = gbi_ptr(g->mem, mo->sub, MObjSub_SIZE);
    int n = 0;
    if (!sp) return 0;
    u32 flags = MObjSub_flags(sp);
    if (flags == 0) flags = MOBJ_FLAG_TEXTURE | 0x20 | MOBJ_FLAG_ALPHA;
    f32 scau = mo->scau, scav = mo->scav, trau = mo->trau, trav = mo->trav, scrollu = mo->scrollu, scrollv = mo->scrollv;
    s32 unk10 = MObjSub_unk10(sp);
    if ((flags & (MOBJ_FLAG_TEXTURE | 0x40 | 0x20)) && unk10 == 1) {
        scau *= 0.5F;
        trau = ((trau - mo->unk24) + 1.0F - (mo->unk28 * 0.5F)) * 0.5F;
        scrollu = ((scrollu - mo->unk44) + 1.0F - (mo->unk28 * 0.5F)) * 0.5F;
    }
    u32 fmt = MObjSub_fmt(sp), siz = MObjSub_siz(sp);
    u32 sprites = MObjSub_sprites_v(sp), palettes = MObjSub_palettes_v(sp);
#define PUT(a, b) (w[n++] = (a), w[n++] = (b))
    if (flags & MOBJ_FLAG_PALETTE) {
        u32 pal = palettes ? rd32(g->mem, palettes + 4u * (u32)(s32)mo->palette_id) : 0;
        PUT((u32)G_SETTIMG << 24 | (u32)G_IM_FMT_RGBA << 21 | (u32)G_IM_SIZ_16b << 19, pal);
        if (flags & (MOBJ_FLAG_SPLIT | MOBJ_FLAG_ALPHA)) {
            PUT((u32)G_SETTILE << 24 | (u32)G_IM_SIZ_4b << 19 | 0x100, 5u << 24);
            u32 cnt = (siz == G_IM_SIZ_8b) ? 0xFF : 0xF;
            PUT((u32)G_LOADTLUT << 24, 5u << 24 | (cnt & 0x3FF) << 14);
        }
    }
    // ref: src/sys/objdisplay.c:gcDrawMObjForDObj: gSPLightColor(LIGHT_1 / LIGHT_2) (G_MW_LIGHTCOL words, G_MWO_aLIGHT_1 0x00 / aLIGHT_2 0x18)
    if (flags & MOBJ_FLAG_LIGHT1)
        PUT((u32)G_MOVEWORD << 24 | 0x0Au << 16 | 0x00u, (u32)mo->light1[0] << 24 | (u32)mo->light1[1] << 16 | (u32)mo->light1[2] << 8 | 0xFF);
    if (flags & MOBJ_FLAG_LIGHT2)
        PUT((u32)G_MOVEWORD << 24 | 0x0Au << 16 | 0x18u, (u32)mo->light2[0] << 24 | (u32)mo->light2[1] << 16 | (u32)mo->light2[2] << 8 | 0xFF);
    if (flags & (MOBJ_FLAG_PRIMCOLOR | MOBJ_FLAG_FRAC | 0x8)) {
        u32 lf = (u32)(mo->lfrac * 255.0F) & 0xFF;
        u32 tid = (u32)mo->texture_id_curr, tnext = (u32)mo->texture_id_next;
        if (flags & MOBJ_FLAG_FRAC) {
            s32 trunc = (s32)mo->lfrac;
            lf = (u32)((mo->lfrac - (f32)trunc) * 256.0F) & 0xFF;
            tid = (u32)trunc;
            tnext = (u32)trunc + 1;
        }
        (void)tid;
        (void)tnext;
        PUT((u32)G_SETPRIMCOLOR << 24 | (u32)MObjSub_prim_m(sp) << 8 | lf,
            (u32)mo->prim[0] << 24 | (u32)mo->prim[1] << 16 | (u32)mo->prim[2] << 8 | mo->prim[3]);
    }
    if (flags & MOBJ_FLAG_ENVCOLOR)
        PUT((u32)G_SETENVCOLOR << 24, (u32)mo->env[0] << 24 | (u32)mo->env[1] << 16 | (u32)mo->env[2] << 8 | mo->env[3]);
    if (flags & MOBJ_FLAG_BLENDCOLOR)
        PUT((u32)G_SETBLENDCOLOR << 24, (u32)mo->blend[0] << 24 | (u32)mo->blend[1] << 16 | (u32)mo->blend[2] << 8 | mo->blend[3]);
    u32 tcurr = (u32)mo->texture_id_curr, tnext = (u32)mo->texture_id_next;
    if (flags & MOBJ_FLAG_FRAC) {
        tcurr = (u32)(s32)mo->lfrac;
        tnext = tcurr + 1;
    }
    if (flags & (MOBJ_FLAG_FRAC | MOBJ_FLAG_SPLIT)) {
        u32 bsiz = MObjSub_block_siz(sp) == G_IM_SIZ_32b ? G_IM_SIZ_32b : G_IM_SIZ_16b;
        u32 img = sprites ? rd32(g->mem, sprites + 4u * tnext) : 0;
        PUT((u32)G_SETTIMG << 24 | (u32)MObjSub_block_fmt(sp) << 21 | bsiz << 19, img);
        if (flags & (MOBJ_FLAG_FRAC | MOBJ_FLAG_ALPHA)) {
            u32 dxt = MObjSub_block_dxt(sp), hgt = MObjSub_unk36(sp), texels = 0;
            switch (MObjSub_block_siz(sp)) {
            case G_IM_SIZ_4b: texels = (((dxt * hgt) + 3) >> 2) - 1; break;
            case G_IM_SIZ_8b: texels = (((dxt * hgt) + 1) >> 1) - 1; break;
            default: texels = (dxt * hgt) - 1; break;
            }
            // tmem of tile 6 is whatever the DL's SetTile gave it; the block lands at tile 6's tmem.
            PUT((u32)G_LOADBLOCK << 24, 6u << 24 | (texels & 0xFFF) << 12);
        }
    }
    if (flags & (MOBJ_FLAG_FRAC | MOBJ_FLAG_ALPHA)) {
        u32 img = sprites ? rd32(g->mem, sprites + 4u * tcurr) : 0;
        PUT((u32)G_SETTIMG << 24 | fmt << 21 | siz << 19, img);
    }
    u32 u0C = MObjSub_unk0C(sp), u0E = MObjSub_unk0E(sp), u0A = MObjSub_unk0A(sp);
    if (flags & 0x20) {
        s32 uls, ult;
        f32 as = scau < 0 ? -scau : scau, at = scav < 0 ? -scav : scav;
        if (unk10 == 2) {
            uls = as > (1.0F / 65535.0F) ? (s32)((((f32)u0C * trau) / scau) * 4.0F) : 0;
            ult = at > (1.0F / 65535.0F) ? (s32)((((f32)u0E * trav) / scav) * 4.0F) : 0;
            if (uls < 0) uls = 0;
            if (ult < 0) ult = 0;
        } else {
            uls = as > (1.0F / 65535.0F) ? (s32)(((((f32)u0C * trau) + (f32)u0A) / scau) * 4.0F) : 0;
            ult = at > (1.0F / 65535.0F) ? (s32)((((((1.0F - scav) - trav) * (f32)u0E) + (f32)u0A) / scav) * 4.0F) : 0;
        }
        PUT((u32)G_SETTILESIZE << 24 | ((u32)uls & 0xFFF) << 12 | ((u32)ult & 0xFFF),
            (((u0C - 1) << 2) + (u32)uls & 0xFFF) << 12 | ((((u0E - 1) << 2) + (u32)ult) & 0xFFF));
    }
    if (flags & 0x40) {
        u32 u38 = MObjSub_unk38(sp), u3A = MObjSub_unk3A(sp);
        f32 as = scau < 0 ? -scau : scau, at = scav < 0 ? -scav : scav;
        s32 uls = as > (1.0F / 65535.0F) ? (s32)(((((f32)u38 * scrollu) + (f32)u0A) / scau) * 4.0F) : 0;
        s32 ult = at > (1.0F / 65535.0F) ? (s32)((((((1.0F - scav) - scrollv) * (f32)u3A) + (f32)u0A) / scav) * 4.0F) : 0;
        PUT((u32)G_SETTILESIZE << 24 | ((u32)uls & 0xFFF) << 12 | ((u32)ult & 0xFFF),
            1u << 24 | ((((u38 - 1) << 2) + (u32)uls) & 0xFFF) << 12 | ((((u3A - 1) << 2) + (u32)ult) & 0xFFF));
    }
    if (flags & MOBJ_FLAG_TEXTURE) {
        s32 s, t;
        f32 as = scau < 0 ? -scau : scau, at = scav < 0 ? -scav : scav;
        u32 u08 = MObjSub_unk08(sp);
        if (unk10 == 2) {
            s = as > (1.0F / 65535.0F) ? (s32)(((f32)u0C * 64.0F) / scau) : 0;
            t = at > (1.0F / 65535.0F) ? (s32)(((f32)u0E * 64.0F) / scav) : 0;
        } else {
            s = (as > (1.0F / 65535.0F) && u08) ? (s32)((2097152.0F / (f32)u08) / scau) : 0;
            t = (at > (1.0F / 65535.0F) && u08) ? (s32)((2097152.0F / (f32)u08) / scav) : 0;
        }
        if (s > 0xFFFF) s = 0xFFFF;
        if (t > 0xFFFF) t = 0xFFFF;
        PUT((u32)G_TEXTURE << 24 | 1u << 1, ((u32)s & 0xFFFF) << 16 | ((u32)t & 0xFFFF));
    }
    PUT((u32)G_ENDDL << 24, 0);
#undef PUT
    return n;
}

static void run_words(Gbi *g, const u32 *words, int n);

static void exec(Gbi *g, u32 w0, u32 w1, u32 *pc, bool *stop)
{
    GbiState *s = &g->s;
    u32 op = w0 >> 24;
    switch (op) {
    case G_VTX: {
        u32 nv = (w0 >> 12) & 0xFF, end = (w0 >> 1) & 0x7F;
        u32 v0 = end >= nv ? end - nv : 0;
        u32 a = resolve(g, w1);
        for (u32 i = 0; i < nv && v0 + i < GBI_VTX_MAX; i++) {
            const u8 *p = gbi_ptr(g->mem, a + i * 16, 16);
            if (!p) break;
            __typeof__(g->v[0]) *v = &g->v[v0 + i];
            v->x = (s16)be_u16(p);
            v->y = (s16)be_u16(p + 2);
            v->z = (s16)be_u16(p + 4);
            v->s = (s16)be_u16(p + 8);
            v->t = (s16)be_u16(p + 10);
            memcpy(v->c, p + 12, 4);
            v->bone = g->bone;
            f32 x = v->x, y = v->y, z = v->z;
            if (g->mtx_active) {
                f32(*m)[4] = g->mtx[g->mtx_top];
                v->p[0] = x * m[0][0] + y * m[1][0] + z * m[2][0] + m[3][0];
                v->p[1] = x * m[0][1] + y * m[1][1] + z * m[2][1] + m[3][1];
                v->p[2] = x * m[0][2] + y * m[1][2] + z * m[2][2] + m[3][2];
                if (g->s.geom & G_LIGHTING) { // rotate the normal with the matrix too
                    f32 nx = (s8)v->c[0], ny = (s8)v->c[1], nz = (s8)v->c[2];
                    f32 rx = nx * m[0][0] + ny * m[1][0] + nz * m[2][0], ry = nx * m[0][1] + ny * m[1][1] + nz * m[2][1],
                        rz = nx * m[0][2] + ny * m[1][2] + nz * m[2][2];
                    f32 l = sqrtf(rx * rx + ry * ry + rz * rz);
                    if (l > 1e-6F) {
                        v->c[0] = (u8)(s8)(rx / l * 127.0F);
                        v->c[1] = (u8)(s8)(ry / l * 127.0F);
                        v->c[2] = (u8)(s8)(rz / l * 127.0F);
                    }
                }
            } else {
                v->p[0] = x;
                v->p[1] = y;
                v->p[2] = z;
            }
        }
        break;
    }
    case G_MODIFYVTX: {   // gSPModifyVertex(vtx, where, val): a loaded vertex's texture coordinates or colour (Dream Land's
                          // flowers give their stems' vertices the texture's corners this way)
        u32 where = (w0 >> 16) & 0xFF, i = (w0 & 0xFFFF) / 2;
        if (i >= GBI_VTX_MAX) break;
        if (where == 0x14) g->v[i].s = (s16)(w1 >> 16), g->v[i].t = (s16)(w1 & 0xFFFF);   // G_MWO_POINT_ST
        else if (where == 0x10) g->v[i].c[0] = (u8)(w1 >> 24), g->v[i].c[1] = (u8)(w1 >> 16), g->v[i].c[2] = (u8)(w1 >> 8),
                                 g->v[i].c[3] = (u8)w1;   // G_MWO_POINT_RGBA (the screen x/y and z words aren't used by the data)
        break;
    }
    case G_TRI1: tri(g, ((w0 >> 16) & 0xFF) / 2, ((w0 >> 8) & 0xFF) / 2, (w0 & 0xFF) / 2); break;
    case G_TRI2:
        tri(g, ((w0 >> 16) & 0xFF) / 2, ((w0 >> 8) & 0xFF) / 2, (w0 & 0xFF) / 2);
        tri(g, ((w1 >> 16) & 0xFF) / 2, ((w1 >> 8) & 0xFF) / 2, (w1 & 0xFF) / 2);
        break;
    case G_QUAD:
        tri(g, ((w0 >> 16) & 0xFF) / 2, ((w0 >> 8) & 0xFF) / 2, (w0 & 0xFF) / 2);
        tri(g, ((w1 >> 16) & 0xFF) / 2, ((w1 >> 8) & 0xFF) / 2, (w1 & 0xFF) / 2);
        break;
    case G_TEXTURE:
        s->tex_tile = (u8)((w0 >> 8) & 7);
        s->tex_on = (u8)((w0 >> 1) & 0x7F);
        s->tex_s = (u16)(w1 >> 16);
        s->tex_t = (u16)w1;
        g->dirty = true;
        break;
    case G_POPMTX:
        if (g->mtx_top > 0) g->mtx_top -= (s32)(w1 / 64) < g->mtx_top ? (s32)(w1 / 64) : g->mtx_top;
        break;
    case G_GEOMETRYMODE:
        s->geom = (s->geom & (w0 & 0xFFFFFF)) | w1;
        g->dirty = true;
        break;
    case G_MTX: load_mtx(g, resolve(g, w1), (w0 & 0xFF) ^ G_MTX_PUSH); break;
    case G_MOVEWORD:
        if (((w0 >> 16) & 0xFF) == G_MW_SEGMENT) s->seg[((w0 & 0xFFFF) >> 2) & 0xF] = w1;
        else if (((w0 >> 16) & 0xFF) == 0x0A && ((w0 & 0xFFFF) == 0x00 || (w0 & 0xFFFF) == 0x18)) {   // G_MW_LIGHTCOL: LIGHT_1 the directional light, LIGHT_2 the ambient
            u8 *dst = (w0 & 0xFFFF) == 0x00 ? s->lcol : s->lamb;
            unpack_rgba(w1, dst);
            s->lcol[3] = 0xFF;
            // (a material that sets the lights means to be lit: PK Fire's spark has no geometry-mode word, the scene's state is lit)
            s->geom |= G_LIGHTING;
            g->dirty = true;
        }
        break;
    case G_DL: {
        bool branch = ((w0 >> 16) & 0xFF) != 0;
        u32 a = w1;
        if ((a >> 24) == 0x0E && a < SSB64_VADDR_BASE) { // an MObj's material (segment 0x0E)
            u32 i = (a & 0xFFFFFF) / 8;
            if ((s32)i < g->nmobj) {
                u32 words[64];
                int n = mobj_words(g, &g->mobj[i], words);
                run_words(g, words, n);
            }
            if (branch) *stop = true;
            break;
        }
        a = resolve(g, a);
        if (!a) break;
        if (branch) *pc = a;
        else if (g->depth < 16) {
            g->depth++;
            gbi_run(g, a, g->bone);
            g->depth--;
        }
        break;
    }
    case G_BRANCH_Z: break; // keep the near (current) list
    case G_ENDDL: *stop = true; break;
    case G_SETOTHERMODE_L:
    case G_SETOTHERMODE_H: {
        u32 len = (w0 & 0xFF) + 1, sft = 32 - len - ((w0 >> 8) & 0xFF);
        u32 mask = (len >= 32 ? 0xFFFFFFFFu : ((1u << len) - 1)) << sft;
        u32 *m = op == G_SETOTHERMODE_L ? &s->om_l : &s->om_h;
        *m = (*m & ~mask) | (w1 & mask);
        g->dirty = true;
        break;
    }
    case G_RDPSETOTHERMODE:
        s->om_h = w0 & 0xFFFFFF;
        s->om_l = w1;
        g->dirty = true;
        break;
    case G_LOADTLUT: {
        u32 t = (w1 >> 24) & 7, cnt = ((w1 >> 14) & 0x3FF) + 1;
        s->tlut.used = 1;
        s->tlut.src = s->timg;
        s->tlut.tmem = s->tile[t].tmem;
        s->tlut.tmem_end = (u16)(s->tile[t].tmem + cnt);
        g->dirty = true;
        break;
    }
    case G_SETTILESIZE: {
        GbiTile *t = &s->tile[(w1 >> 24) & 7];
        t->uls = (u16)((w0 >> 12) & 0xFFF);
        t->ult = (u16)(w0 & 0xFFF);
        t->lrs = (u16)((w1 >> 12) & 0xFFF);
        t->lrt = (u16)(w1 & 0xFFF);
        g->dirty = true;
        break;
    }
    case G_LOADBLOCK:
    case G_LOADTILE: {
        u32 ti = (w1 >> 24) & 7;
        const GbiTile *t = &s->tile[ti];
        GbiLoad l;
        memset(&l, 0, sizeof l);
        l.used = 1;
        l.block = op == G_LOADBLOCK;
        l.siz = s->timg_siz;
        l.tmem = t->tmem;
        u32 uls = (w0 >> 12) & 0xFFF, ult = w0 & 0xFFF;
        if (l.block) {
            u32 texels = ((w1 >> 12) & 0xFFF) + 1;
            u32 bytes = (texels * siz_bits(s->timg_siz) + 7) / 8;
            l.src = s->timg + ((uls * siz_bits(s->timg_siz)) >> 3);
            l.swz = (w1 & 0xFFF) == 0;
            l.tmem_end = (u16)(t->tmem + (bytes + 7) / 8);
        } else {
            u32 lrs = (w1 >> 12) & 0xFFF, lrt = w1 & 0xFFF;
            u32 rows = ((lrt - ult) >> 2) + 1;
            l.uls = (u16)(uls >> 2);
            l.ult = (u16)(ult >> 2);
            // a 32-bit texel is split over TMEM's two halves, so SetTile's line counts only half of a row
            l.line = (u16)(t->line * (s->timg_siz == G_IM_SIZ_32b ? 2 : 1));
            l.src = s->timg;
            l.row_bytes = ((u32)s->timg_w * siz_bits(s->timg_siz) + 7) / 8;
            l.tmem_end = (u16)(t->tmem + rows * l.line);
            (void)lrs;
        }
        // Newest last; drop older loads this one fully covers.
        int k = 0;
        GbiLoad keep[8];
        for (int i = 0; i < 8; i++) {
            const GbiLoad *o = &s->load[i];
            if (!o->used || (o->tmem >= l.tmem && o->tmem_end <= l.tmem_end)) continue;
            if (k < 7) keep[k++] = *o;
        }
        keep[k++] = l;
        memset(s->load, 0, sizeof s->load);
        memcpy(s->load, keep, sizeof keep[0] * (size_t)k);
        g->dirty = true;
        break;
    }
    case G_SETTILE: {
        GbiTile *t = &s->tile[(w1 >> 24) & 7];
        t->fmt = (u8)((w0 >> 21) & 7);
        t->siz = (u8)((w0 >> 19) & 3);
        t->line = (u16)((w0 >> 9) & 0x1FF);
        t->tmem = (u16)(w0 & 0x1FF);
        t->pal = (u8)((w1 >> 20) & 15);
        t->cmt = (u8)((w1 >> 18) & 3);
        t->maskt = (u8)((w1 >> 14) & 15);
        t->shiftt = (u8)((w1 >> 10) & 15);
        t->cms = (u8)((w1 >> 8) & 3);
        t->masks = (u8)((w1 >> 4) & 15);
        t->shifts = (u8)(w1 & 15);
        g->dirty = true;
        break;
    }
    case G_SETFOGCOLOR: unpack_rgba(w1, s->fog); break;
    case G_SETBLENDCOLOR: unpack_rgba(w1, s->blend); g->dirty = true; break;
    case G_SETPRIMCOLOR:
        unpack_rgba(w1, s->prim);
        s->prim_lod = (f32)(w0 & 0xFF) / 255.0F;
        g->dirty = true;
        break;
    case G_SETENVCOLOR: unpack_rgba(w1, s->env); g->dirty = true; break;
    case G_SETCOMBINE:
        s->cc0 = w0 & 0xFFFFFF;
        s->cc1 = w1;
        g->dirty = true;
        break;
    case G_SETTIMG:
        s->timg_fmt = (u8)((w0 >> 21) & 7);
        s->timg_siz = (u8)((w0 >> 19) & 3);
        s->timg_w = (u16)((w0 & 0xFFF) + 1);
        s->timg = resolve(g, w1);
        break;
    case G_NOOP: case G_CULLDL: case G_SPNOOP: case G_RDPHALF_1: case G_RDPHALF_2: case G_RDPLOADSYNC:
    case G_RDPPIPESYNC: case G_RDPTILESYNC: case G_RDPFULLSYNC: case G_SETSCISSOR: case G_SETPRIMDEPTH:
    case G_SETKEYGB: case G_SETKEYR: case G_SETCONVERT: case G_MOVEMEM: case G_SETFILLCOLOR: case G_SETZIMG:
    case G_SETCIMG: case G_SPECIAL_1: case G_SPECIAL_2: case G_SPECIAL_3: case G_DMA_IO: case G_FILLRECT:
    case G_TEXRECT: case G_TEXRECTFLIP: case G_LOAD_UCODE:
        break;
    default: g->unknown_ops++; break;
    }
}

static void run_words(Gbi *g, const u32 *words, int n)
{
    u32 pc = 0;
    bool stop = false;
    for (int i = 0; i + 1 < n && !stop; i += 2) exec(g, words[i], words[i + 1], &pc, &stop);
}

void gbi_run(Gbi *g, u32 dl, u8 bone)
{
    if (!dl) return;
    g->bone = bone;
    u32 pc = resolve(g, dl);
    for (int guard = 0; guard < 65536 && pc; guard++) {
        const u8 *p = gbi_ptr(g->mem, pc, 8);
        if (!p) {
            g->nwarn++;
            return;
        }
        u32 w0 = be_u32(p), w1 = be_u32(p + 4);
        u32 next = pc + 8;
        bool stop = false;
        u32 branch = 0;
        exec(g, w0, w1, &branch, &stop);
        g->bone = bone;   // a called list returns with our slot
        if (stop) return;
        pc = branch ? branch : next;
    }
}
