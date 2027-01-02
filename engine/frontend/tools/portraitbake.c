// portraitbake — bake the select screen's portraits from the fighters' own 3D models (bakeport.h,
// research/ui/baked_portraits.md). Opens a small window for the GL context.
//
//   portraitbake --out DIR [--all | --fighters mario,kirby|all] [--games ssb64,melee,brawl,sm4sh,ultimate]
//                [--costumes 0,1] [--library LIST] [--spec data/css/portrait_bake.toml]
//                [--res 1152|768] [--ss 2] [--rebuild] [--theme DIR] [--dump] [--look FILE]... [--sheets] [--measure TSV] [--summary TSV]
//                [--limit N] [--relative] [--theme-props DIR] [--threads N] [--jobs N] [--import-threads N] GAMEDATA_USAGE SM_CACHE_USAGE
//
// The content is the app's: the library's games (a copy of its list in DIR: the library rewrites its list, never the
// user's). --all: every fighter of those games, every costume; else the listed fighters, their spec's costumes.
// Per (game, fighter, costume): the fighter posed as the spec says (models.h ModelsBakePose), framed square on its
// posed silhouette (an orthographic search for its extent, then a long lens), rendered supersampled (--ss) into
// layers (mesh.h mesh_set_capture: albedo, normal, position, region, highlight), downsampled to --res, its ambient
// occlusion computed from BAKE_AO_DIRS orthographic depth maps of the model itself, its head found from the regions'
// body zones (skinlabel.h: the head's bones, or the top fifth at rest for Melee's and SSB64's nameless rigs), and the
// whole written to the import cache (bakeport_key). A bake already in the cache is left alone unless --rebuild. A
// fighter without the spec's pose is baked in the one the select screen's live panel plays instead
// (models_seq_resolve: another win, a taunt, the wait); one out of sight in its wait from the front. Progress per bake,
// then a summary and the failures; --summary TSV: a row per bake (status, time, bytes, head, pose).
// --dump: per bake, DIR/<game>_<id>_c<N>_*.png for the comparison sheets (tools/bakeport/sheets.py, beforeafter.py):
//   the official render and cell art, the composite under each light preset, its cell crop, the model as the game
//   lights it (the same camera), the layers, and with --theme the theme's [[costume]] rules applied to the portrait;
//   and DIR/bakes.tsv (time, cache bytes, the head's method, the pose). --look FILE (repeatable): also the portrait and
//   its cell under that look file's [bake] and [grade] keys as the app composites them (<what>: look_<file's name>).
// Effects: the still's own effects (vicfx.h, docs/ui/victory_fx.md) are baked in only for a fighter whose spec opts in (`fx = true`;
// default off: they washed portraits out, Melee Zelda's flames); the objects its motion shows (props) are baked either way.
// --no-fx: neither (the body alone), whatever the spec says.
// --dump-lean: --dump's official render and --look pictures alone (tools/portraitlight.sh's comparison sheets).
// --look-crops: with --look, each look's cell at 3x (480 x 456, look_<name>_big) and its head (320 square, look_<name>_face)
//   too (tools/bakeport/lightgrid.py's arrangement grids).
// --sheets: DIR/cells/<game>_<id>_c<N>_{baked,official}.png for the contact sheets (tools/bakeport/contact.py).
// --measure TSV: costume 0's composite against its official render (tools/bakeport/calibrate.py: the games' grade).
// --motions: no bake; per fighter and costume, the motions the pose studio lists (models_bake_motions), on one line.
// --popout-seed TSV: per fighter with an edge expansion, from costume 0's bake (its bone layer): the bones whose pop-out stands for
//   the expansion (popout_seed: the head by name and the best by the expanded area; data/css/portrait_bake.toml's seeds).
// --popout-png: per bake, DIR/<game>_<id>_c<N>_popout.png: its cell's surroundings with the spec's pop-out tinted, the hexagon and
//   the edge expansion drawn (the seeds' review).
// --relative: the relative-scale bakes instead (bakeport.h; the train_rel theme): costume 0 of every listed fighter in its
//   wait through the roster's one camera, into "bakeport_rel" (the select screen's bakes untouched); --dump: DIR/*_rel.png.
// --yaw DEG (with --relative): the rel bakes' yaw instead of the spec's (180: seen from behind); their own cache keys.
// --rel-png DIR: with --relative, also each fighter's rel bake composited to DIR/<id>.png (transparent, 512 square, the
//   roster's one camera) and DIR/manifest.toml (per fighter: pixel height, foot point, canonical height, pixels per unit);
//   the light is --rel-light FILE (lines "key_dir x y z", key_col, fill_dir, fill_col, sky, ground, rim_dir (2), rim_col,
//   and the scalars rim_power, wrap, ao, spec, exposure, sat, knee; others stay the PORTRAIT preset's) when given.
// --theme-props DIR: the themed variant of every bake (bakeport.h bakeport_variant_key): the theme's [[props]] (suit, sunglasses: suitdraw.h) on
//   the fighter, into the cache's "bakeport_v" namespace under the theme's name (the plain bakes untouched). The framing is the plain bake's
//   (the props are drawn after it), so a variant's cell is the plain cell with the costume on. A fighter whose props can't be built (no regions
//   bake: `--suit-sheet GAME`) bakes plain and says so. A hand bake: the app's grid shows the plain portraits only (the themed grid
//   and its background bake were removed on 2026-12-23).
// Speed (research/perf/portrait_bake.md): the per-pixel loops (the layers' reductions, the occlusion's tests) run on
//   --threads N workers (default: the logical cores), each pixel's sums in the serial order, so the bakes are the same bytes
//   whatever N; a new bake's encoding and cache write run beside the next bake; Brawl's, Smash 4's and Ultimate's models
//   import on --import-threads N (default 2; 0: on the spot), the next costume's while this one is drawn. --jobs N: the batch
//   over N processes (every Nth fighter each; --summary joined), for the plain batch only; default 4 for a whole roster.
// DIR is outside the repo (the bakes are derived from the user's game data).
#ifdef _WIN32   // (kernel32's two calls --nice needs, without windows.h's names)
__declspec(dllimport) int __stdcall SetPriorityClass(void *process, unsigned long cls);
__declspec(dllimport) void *__stdcall GetCurrentProcess(void);
#else
#include <sys/resource.h>
#endif
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "assetcache.h"
#include "progset.h"
#include "bakeport.h"
#include "csslattice.h"
#include "skinlabel.h"
#include "brawl_fighters.h"
#include "brawl_game.h"
#include "gamedata.h"
#include "gfx.h"
#include "importer.h"
#include "look.h"
#include "library.h"
#include "mesh.h"
#include "models.h"
#include "rm_fit.h"
#include "rm_png.h"
#include "sm_cache.h"
#include "sm_path.h"
#include "theme.h"
#include "ui_art.h"
#include "ui_render.h"
#include "uidl.h"
#include "sm4sh_fighters.h"
#include "sm4sh_game.h"
#include "ult_fighters.h"
#include "ult_game.h"
#include "ult_hash.h"
#include "vicfx.h"
#include "suitdraw.h"
// stb_image's declarations for the suits' detail pictures (suit.c); the implementation is models.c's
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "css/stb_image.h"
#pragma clang diagnostic pop

static GfxDevice *s_gfx;
static const char *s_out;
static SessionContent s_content;
static Manifest s_manifest;
static FSession s_view;
static BakeSpecs s_specs;
static u32 s_res = BAKE_RES, s_ss = BAKE_SS;
static u32 s_res_force;   // a bake redone at the side its crop needs (bake_res_for)
static bool s_rebuild, s_dump, s_motions;
static bool s_dump_lean;   // --dump-lean: the official render and the --look pictures alone
static bool s_look_crops;  // --look-crops: each --look picture's cell at 3x (look_<name>_big) and its head (look_<name>_face) too
// --relative (bakeport.h "the relative-scale bakes"): the shared camera's half height at the fighters' plane (canonical
// units), this fighter's canonical units per posed unit; the first pass's bounds; the last bake's load time
static bool s_rel, s_rel_measure;
static f32 s_rel_hv, s_rel_k, s_rel_posed;
static f32 s_rel_mn[3], s_rel_mx[3];
static f32 s_load_ms;
static bool s_rel_main;
static bool s_yaw_set;
static f32 s_yaw;
static const char *s_rel_png, *s_rel_light;
static SkRule s_rules[THEME_MAX_COSTUME];
static s32 s_nrules;
static FILE *s_tsv;
// The still's own effects and objects (vicfx.h): what its motion's script has spawned by the still's frame, baked into the
// layers (--no-fx: the body alone); per bake the effects' pixels (s_fx_px) for the summary
static VicFx *s_vicfx;
static u32 s_fx_px;
// --look FILE (repeatable): the dump's composite under a look file's [bake] and [grade] (the app's, app/bakedart.c)
#define MAX_LOOKS 12
static CssLook s_looks[MAX_LOOKS];
static char s_look_name[MAX_LOOKS][64];
static s32 s_nlooks;

// --theme-props: the variant's name (the theme's), whether its props are on, the props drawn since the bake began
static char s_variant[64];
static bool s_wear;
static const char *const kGameNames[] = { "ssb64", "melee", "brawl", "sm4sh", "ultimate" };
// Why a bake has no key (bakeport_key false): the game's files gave no identity for the import cache, so a bake couldn't be kept.
static const char *const kNoKey = "no import-cache key: the game's files gave no source identity (the cache is off, or the game "
                                  "didn't open); nothing could be kept. Check the game in the library, then bake again";

// --- cameras ---------------------------------------------------------------------------------------------------------

static void mat_ortho(f32 *m, f32 l, f32 r, f32 b, f32 t, f32 n, f32 f)
{
    memset(m, 0, sizeof(f32) * 16);
    m[0] = 2.0F / (r - l), m[5] = 2.0F / (t - b), m[10] = -2.0F / (f - n);
    m[12] = -(r + l) / (r - l), m[13] = -(t + b) / (t - b), m[14] = -(f + n) / (f - n), m[15] = 1.0F;
}

// The highlight layer scaled per fighter on the regions of one label group: Melee's Peach's face carries her material's
// specular channel, which the game's menu light barely shows on her clamped light skin, but the portrait's key adds it over
// that skin as a sheen (research/ui/portrait_css_todo.md). Melee's Donkey Kong's fur likewise: its material's specular
// channel is a broad sheen over the whole coat that the game's light keeps faint, but the key lit it as a glossy grey
// shine on his shoulders, arms and head (the 2026-12-22 portrait review). 1: as captured.
// gloss, power: a highlight added where the material has none (a Blinn lobe of the highlight layer's own key, view_set):
// Brawl's Jigglypuff's body program never reads channel 1 (no specular: her bright side in the game is the lit channel
// clamping to white), so her highlight layer was empty and the portrait a flat pink ball. A change here changes those
// bakes: bump the game's posing version (bakeport.c bakeport_key) with it.
typedef struct HlScale { s32 game; const char *id; const char *group; f32 k, gloss, power; } HlScale;   // group: skin (BAKE_RF_SKIN) or a label
static const HlScale kHlScale[] = {
    { MGAME_MELEE, "peach", "skin", 0.25F, 0.0F, 0.0F },
    { MGAME_MELEE, "donkey_kong", "body.fur", 0.2F, 0.0F, 0.0F },
    { MGAME_BRAWL, "jigglypuff", "body.fur", 1.0F, 0.8F, 14.0F },
};

static void view_set(MeshView *v, const f32 *view, const f32 *proj)
{
    memset(v, 0, sizeof *v);
    mesh_mat_mul(v->view_proj, proj, view);
    memcpy(v->view, view, sizeof(f32) * 16);
    // the highlight layer's light: the studio key (upper left, in front), as a world direction (the cameras are
    // translations of the identity or turned about y: the key is given in eye space, so turned back)
    const f32 k[3] = { -0.45F, 0.55F, 0.70F };
    f32 l = sqrtf(k[0] * k[0] + k[1] * k[1] + k[2] * k[2]);
    f32 w[3];
    for (int j = 0; j < 3; j++) w[j] = (view[j * 4 + 0] * k[0] + view[j * 4 + 1] * k[1] + view[j * 4 + 2] * k[2]) / l;
    v->light_dir = (Vec3){ w[0], w[1], w[2] };
    v->light_col[0] = v->light_col[1] = v->light_col[2] = 1.0F;
    v->ambient[0] = v->ambient[1] = v->ambient[2] = 0.4F;
    v->tint[0] = v->tint[1] = v->tint[2] = v->tint[3] = 1.0F;
    // the floor the fighter stands on (y 0): what the game sinks into its stage stays out of sight (Brawl's Ike's sword, Ultimate's
    // Olimar's Pikmin and Piranha Plant's pipe), for the framing, the layers and the occlusion alike
    v->clip_below[0] = 1.0F, v->clip_below[1] = 0.0F;
}

// eye -> world for a rigid view matrix (column-major)
static void eye_to_world(const f32 *V, const f32 *e, f32 *p)
{
    for (int j = 0; j < 3; j++) p[j] = V[j * 4 + 0] * (e[0] - V[12]) + V[j * 4 + 1] * (e[1] - V[13]) + V[j * 4 + 2] * (e[2] - V[14]);
}
static void dir_to_world(const f32 *V, const f32 *e, f32 *p)
{
    for (int j = 0; j < 3; j++) p[j] = V[j * 4 + 0] * e[0] + V[j * 4 + 1] * e[1] + V[j * 4 + 2] * e[2];
}
static void world_to_eye(const f32 *V, const f32 *p, f32 *e)
{
    for (int i = 0; i < 3; i++) e[i] = V[i] * p[0] + V[4 + i] * p[1] + V[8 + i] * p[2] + V[12 + i];
}

// --- capture -------------------------------------------------------------------------------------------------------------

typedef struct Cap {
    Models *m;
    ModelsBake *b;
    MeshTarget *t;
    u32 w, h;
    f32 *px;      // w * h * 4, rows bottom-up as read
} Cap;

static bool cap_size(Cap *c, u32 w, u32 h)
{
    if (c->t && c->w == w && c->h == h) return true;
    mesh_target_destroy(c->t);
    free(c->px);
    c->t = mesh_target_create_float(w, h);
    c->px = malloc((size_t)w * h * 4 * sizeof(f32));
    c->w = w, c->h = h;
    return c->t && c->px;
}

static bool capture(Cap *c, const MeshView *v, int mode, const f32 bg[3])
{
    mesh_target_begin(c->t, bg ? bg[0] : 0.0F, bg ? bg[1] : 0.0F, bg ? bg[2] : 0.0F);
    mesh_set_capture(mode);
    models_bake_draw(c->m, c->b, v);
    mesh_set_capture(MESH_CAPTURE_OFF);
    mesh_target_end(c->t);
    return mesh_target_read(c->t, c->px);
}

// The posed fighter's extent in the world: orthographic views from the front, coarse to fine.
static bool fit_bounds(Cap *c, f32 mn[3], f32 mx[3])
{
    if (!cap_size(c, 256, 256)) return false;
    f32 half = 1.0e5F, ctr[3] = { 0, 0, 0 };
    bool found = false, checking = false;
    f32 keep[2][3];
    for (int it = 0; it < 40; it++) {
        f32 view[16], proj[16];
        mesh_mat_lookat(view, (Vec3){ ctr[0], ctr[1], ctr[2] + half * 4.0F }, (Vec3){ ctr[0], ctr[1], ctr[2] }, (Vec3){ 0, 1, 0 });
        mat_ortho(proj, -half, half, -half, half, half * 0.01F, half * 8.0F);
        MeshView v;
        view_set(&v, view, proj);
        if (!capture(c, &v, MESH_CAPTURE_POSITION, NULL)) return false;
        f32 lo[3] = { 1e30F, 1e30F, 1e30F }, hi[3] = { -1e30F, -1e30F, -1e30F };
        u32 cov = 0;
        bool edge = false;
        for (u32 y = 0; y < c->h; y++)
            for (u32 x = 0; x < c->w; x++) {
                const f32 *q = c->px + ((size_t)y * c->w + x) * 4;
                if (q[3] < 0.5F) continue;
                f32 p[3];
                eye_to_world(view, q, p);
                for (int k = 0; k < 3; k++) lo[k] = fminf(lo[k], p[k]), hi[k] = fmaxf(hi[k], p[k]);
                cov++;
                if (x == 0 || y == 0 || x + 1 == c->w || y + 1 == c->h) edge = true;
            }
        if (checking) {   // the wide look: anything apart from what was framed (2 pixels' slack)?
            checking = false;
            f32 tol = 4.0F * half / (f32)c->w;
            bool more = false;
            for (int k = 0; k < 2; k++) more = more || lo[k] < keep[0][k] - tol || hi[k] > keep[1][k] + tol;
            if (!more) {
                for (int k = 0; k < 3; k++) mn[k] = keep[0][k], mx[k] = keep[1][k];
                return true;
            }
        }
        if (!cov) {   // too small to see (or nothing): closer; lost after a zoom: wider
            half = found ? half * 2.0F : half / 8.0F;
            continue;
        }
        found = true;
        f32 ext = fmaxf(fmaxf(hi[0] - lo[0], hi[1] - lo[1]), hi[2] - lo[2]);   // (depth too: the near plane mustn't cut a sword held at the camera)
        for (int k = 0; k < 3; k++) mn[k] = lo[k], mx[k] = hi[k], ctr[k] = (lo[k] + hi[k]) * 0.5F;
        if (edge) {   // cut off: wider, about what was seen
            half *= 2.0F;
            continue;
        }
        if (ext > half * 0.9F && cov >= 400) {   // all of it, filling the view: precise enough, once a view 8x
            // as wide shows nothing apart from it. A coarse view may have seen one pixel of the fighter, and a fighter of
            // separate parts (REX's Sukapon: head, body, hands and feet apart) can hide the others between the pixels:
            // zoomed onto that one, they stay out of view without ever touching its edge.
            for (int q = 0; q < 3; q++) keep[0][q] = mn[q], keep[1][q] = mx[q];
            checking = true;
            half *= 8.0F;
            continue;
        }
        half = ext * 0.6F + 1e-3F;
    }
    return found;
}

// --- the bone layer (the pop-out: bakeport.h BakePortrait.bone_px) ------------------------------------------------------

// The posed bodies' joints into bp->bone (each body's after the last), their base in it per body (base[body], -1: no such body).
static void bone_table(const ModelsBake *b, BakePortrait *bp, s32 base[4])
{
    u32 tot = 0;
    s32 nb[4];
    for (s32 k = 0; k < 4; k++) nb[k] = models_bake_bones(b, k, NULL, NULL, 0), tot += nb[k] > 0 ? (u32)nb[k] : 0u;
    bp->bone = calloc(tot ? tot : 1, sizeof *bp->bone), bp->nbone = 0;
    char (*nm)[32] = malloc(sizeof *nm * (tot ? tot : 1));
    s16 *par = malloc(sizeof *par * (tot ? tot : 1));
    for (s32 k = 0; k < 4; k++) {
        base[k] = -1;
        if (nb[k] <= 0) continue;
        base[k] = (s32)bp->nbone;
        const s32 n = models_bake_bones(b, k, nm, par, nb[k]);
        for (s32 j = 0; j < n; j++) {
            BakeBone *o = &bp->bone[bp->nbone + (u32)j];
            snprintf(o->name, sizeof o->name, "%s", nm[j]);
            o->parent = par[j] >= 0 && par[j] < n ? (s16)(base[k] + par[j]) : -1;
            o->body = (u8)k;
        }
        bp->nbone += (u32)n;
    }
    free(nm), free(par);
}

// The bone layer: the model drawn with MESH_CAPTURE_SLOT (each pixel's front surface: its palette slot and the body's tag), each
// (tag, slot) met given a code and its joints (models_bake_slot), per output pixel the commonest code of its covered samples.
#define BONE_HASH 65536u
static void bone_layer(Cap *c, const MeshView *v, u32 res, u32 ss, BakePortrait *bp)
{
    s32 base[4];
    bone_table(c->b, bp, base);
    if (!bp->nbone || !capture(c, v, MESH_CAPTURE_SLOT, NULL)) {
        free(bp->bone), bp->bone = NULL, bp->nbone = 0;
        return;
    }
    u32 *hk = calloc(BONE_HASH, sizeof *hk);   // key + 1 (0 empty) -> code
    u16 *hv = calloc(BONE_HASH, sizeof *hv);
    u32 cap = 256;
    bp->slot = calloc(cap, sizeof *bp->slot), bp->nslot = 1;   // (code 0: none)
    bp->bone_px = calloc((size_t)res * res, sizeof *bp->bone_px);
    for (u32 y = 0; y < res; y++)
        for (u32 x = 0; x < res; x++) {
            u16 ids[64];
            u32 nid = 0;
            for (u32 j = 0; j < ss; j++)
                for (u32 i = 0; i < ss; i++) {
                    const u32 sy = c->h - 1 - (y * ss + j), sx = x * ss + i;
                    const f32 *q = c->px + ((size_t)sy * c->w + sx) * 4;
                    if (q[3] < 0.5F || nid >= 64) continue;
                    const u32 slot = (u32)(q[0] + 0.5F), tag = (u32)(q[1] + 0.5F);
                    u16 code = 0;
                    if (tag && slot < 65536u && tag < 65536u) {
                        const u32 key = tag << 16 | slot;
                        u32 h = (key * 2654435761u) & (BONE_HASH - 1);
                        while (hk[h] && hk[h] != key + 1) h = (h + 1) & (BONE_HASH - 1);
                        if (!hk[h]) {   // a new (tag, slot): its joints
                            hk[h] = key + 1;
                            s32 body;
                            u16 jt[BAKE_SLOT_INFL];
                            f32 wt[BAKE_SLOT_INFL];
                            const s32 n = models_bake_slot(c->b, tag, slot, &body, jt, wt, BAKE_SLOT_INFL);
                            if (n > 0 && body >= 0 && body < 4 && base[body] >= 0 && bp->nslot < 65535u) {
                                if (bp->nslot == cap) cap *= 2, bp->slot = realloc(bp->slot, cap * sizeof *bp->slot);
                                BakeSlot *o = &bp->slot[bp->nslot];
                                memset(o, 0, sizeof *o);
                                f32 tot = 0.0F;
                                for (s32 k = 0; k < n; k++) tot += wt[k];
                                for (s32 k = 0; k < n; k++) {
                                    const u32 jj = (u32)base[body] + jt[k];
                                    o->joint[k] = (u16)(jj < bp->nbone ? jj : 0);
                                    o->weight[k] = (u8)(tot > 0.0F ? wt[k] / tot * 255.0F + 0.5F : 0.0F);
                                }
                                hv[h] = (u16)bp->nslot++;
                            }
                        }
                        code = hv[h];
                    }
                    ids[nid++] = code;
                }
            u16 best = 0;
            u32 bestn = 0;
            for (u32 a = 0; a < nid; a++) {
                u32 n = 0;
                for (u32 q = 0; q < nid; q++) n += ids[q] == ids[a];
                if (n > bestn || (n == bestn && ids[a] && !best)) bestn = n, best = ids[a];
            }
            bp->bone_px[(size_t)y * res + x] = best;
        }
    free(hk), free(hv);
    if (bp->nslot < 2) {   // (nothing a body's: no layer)
        free(bp->bone_px), free(bp->slot), free(bp->bone);
        bp->bone_px = NULL, bp->slot = NULL, bp->bone = NULL, bp->nslot = bp->nbone = 0;
    }
}

// --- --popout-seed: the pop-out a fighter's edge expansion stands for ----------------------------------------------------

static FILE *s_seed;

// Whether (x, y) is inside the convex polygon v (n vertices, either winding).
static bool in_poly(const f32 *v, s32 n, f32 x, f32 y)
{
    s32 pos = 0, neg = 0;
    for (s32 k = 0; k < n; k++) {
        const s32 j = (k + 1) % n;
        const f32 c = (v[2 * j] - v[2 * k]) * (y - v[2 * k + 1]) - (v[2 * j + 1] - v[2 * k + 1]) * (x - v[2 * k]);
        pos += c > 0.0F, neg += c < 0.0F;
    }
    return !pos || !neg;
}

// Costume 0's bake against its spec's expand (the select screen's default lattice): the figure's pixels the expansion shows past
// the hexagon (T), and per candidate bone (an ancestor of a joint T shows) the pop-out it alone would make (its subtree's pixels):
// the score is what of T it misses plus twice what it adds past the hexagon outside T (feet below it, an arm beside). One line:
// game, id, |T|, the head bone by name (sk_zone_of_bone; "-" none) and its score, the best bone and its score, the best pair.
static void popout_seed(const BakePortrait *bp, const BakeSpec *spec)
{
    if (!s_seed || !bp->bone_px || bp->costume != 0) return;
    bool any = false;
    for (s32 r = 0; r < 6; r++) any |= spec->expand[r] > 0.0F;
    if (!any) return;
    f32 cr[4], hex[12], vtx[6][2];
    bakeport_cell_rect(bp, spec, cr);
    bake_cell_hex(cr, CSS_LAT_SX, CSS_LAT_SY, CSS_LATTICE_DEG, hex);
    // the expanded hexagon the same way (bake_cell_window's lattice units, then bake_cell_hex's map into the bake)
    const f32 rot = CSS_LATTICE_DEG * 3.14159265F / 180.0F, co = cosf(rot), si = sinf(rot);
    for (s32 k = 0; k < 6; k++) {
        const f32 a = 3.14159265F / 6.0F + (f32)k * 3.14159265F / 3.0F, lx = 0.9F * CSS_LAT_SX * cosf(a), ly = 0.9F * CSS_LAT_SY * sinf(a);
        vtx[k][0] = lx * co - ly * si, vtx[k][1] = lx * si + ly * co;
    }
    BakeExpand ex;
    bake_expand_geom(vtx, spec->expand, 1.8F * 0.9F, &ex);
    const f32 cw = cr[2] - cr[0], ch = cr[3] - cr[1], cx = 0.5F * (cr[0] + cr[2]), cy = 0.5F * (cr[1] + cr[3]);
    f32 hq = 1.9F * CSS_LAT_SY, wq = hq * cw / ch;
    if (wq < 1.75F * CSS_LAT_SX) hq *= 1.75F * CSS_LAT_SX / wq, wq = 1.75F * CSS_LAT_SX;
    f32 xh[12];
    for (s32 k = 0; k < 6; k++) xh[2 * k] = cx + ex.hex[2 * k] / wq * cw, xh[2 * k + 1] = cy + ex.hex[2 * k + 1] / hq * ch;
    // on a coarse grid (every 2nd pixel): the figure's pixels outside the hexagon, in T or not, and their dominant joints
    const u32 W = bp->w, st = 2;
    u32 nT = 0, nout = 0;
    u8 *cls = calloc((size_t)W * W, 1);   // 1: in T, 2: outside the hexagon and the expansion
    u8 *cand = calloc(bp->nbone, 1);
    for (u32 y = 0; y < W; y += st)
        for (u32 x = 0; x < W; x += st) {
            const size_t i = (size_t)y * W + x;
            if (bp->albedo[i * 4 + 3] < 128) continue;
            const f32 u = ((f32)x + 0.5F) / (f32)W, v = ((f32)y + 0.5F) / (f32)W;
            if (in_poly(hex, 6, u, v)) continue;
            cls[i] = in_poly(xh, 6, u, v) ? 1 : 2;
            if (cls[i] == 1) {
                nT++;
                const BakeSlot *sl = &bp->slot[bp->bone_px[i]];
                if (bp->bone_px[i] && sl->weight[0])
                    for (s32 j = sl->joint[0]; j >= 0; j = bp->bone[j].parent) cand[j] = 1;   // (the joint and its ancestors)
            } else {
                nout++;
            }
        }
    char head[BAKE_BONE_NAME] = "-";
    s32 hj = -1;
    for (u32 j = 0; j < bp->nbone; j++)   // the head by name: the first head-zone joint whose parent isn't one, on the primary
        if (bp->bone[j].body == 0 && sk_zone_of_bone(bp->bone[j].name) == SK_ZONE_HEAD &&
            (bp->bone[j].parent < 0 || sk_zone_of_bone(bp->bone[bp->bone[j].parent].name) != SK_ZONE_HEAD)) {
            hj = (s32)j;
            snprintf(head, sizeof head, "%s", bp->bone[j].name);
            break;
        }
    if (hj >= 0) cand[hj] = 1;
    // a candidate's score (and a pair's): the pop-out of its name (every body's joints of that name, their subtrees)
    BakeSpec t = *spec;
    t.npop_add = t.npop_rem = 0;
    u8 *sel = malloc(bp->nbone);
    f32 *sw = malloc(sizeof *sw * bp->nslot);
    f32 best = 1e30F, best2 = 1e30F, hscore = -1.0F;
    char bn[BAKE_BONE_NAME] = "-", bn2[2][BAKE_BONE_NAME] = { "-", "-" };
#define SCORE(out)                                                                                                       \
    do {                                                                                                                 \
        bakeport_popout_joints(bp, &t, sel);                                                                             \
        for (u32 q = 0; q < bp->nslot; q++) {                                                                            \
            f32 tot = 0.0F, in = 0.0F;                                                                                   \
            for (int k = 0; k < BAKE_SLOT_INFL; k++) tot += bp->slot[q].weight[k], in += sel[bp->slot[q].joint[k]] ? bp->slot[q].weight[k] : 0; \
            sw[q] = q && tot > 0.0F && in / tot >= 0.5F ? 1.0F : 0.0F;                                                    \
        }                                                                                                                \
        f32 miss = 0.0F, add = 0.0F;                                                                                     \
        for (u32 y = 0; y < W; y += st)                                                                                  \
            for (u32 x = 0; x < W; x += st) {                                                                            \
                const size_t i = (size_t)y * W + x;                                                                      \
                if (cls[i] == 1) miss += 1.0F - sw[bp->bone_px[i]];                                                       \
                else if (cls[i] == 2) add += sw[bp->bone_px[i]];                                                          \
            }                                                                                                            \
        out = miss + 2.0F * add;                                                                                         \
    } while (0)
    for (u32 j = 0; j < bp->nbone && nT; j++) {
        if (!cand[j] || bp->bone[j].body != 0) continue;
        t.npop = 1;
        snprintf(t.pop[0], sizeof t.pop[0], "%s", bp->bone[j].name);
        f32 sc;
        SCORE(sc);
        if ((s32)j == hj) hscore = sc;
        if (sc < best) best = sc, snprintf(bn, sizeof bn, "%s", bp->bone[j].name);
    }
    // a pair: the best with one more (a raised arm beside the head)
    for (u32 j = 0; j < bp->nbone && nT && bn[0] != '-'; j++) {
        if (!cand[j] || bp->bone[j].body != 0 || !strcmp(bp->bone[j].name, bn)) continue;
        t.npop = 2;
        snprintf(t.pop[0], sizeof t.pop[0], "%s", bn);
        snprintf(t.pop[1], sizeof t.pop[1], "%s", bp->bone[j].name);
        f32 sc;
        SCORE(sc);
        if (sc < best2) best2 = sc, snprintf(bn2[0], sizeof bn2[0], "%s", bn), snprintf(bn2[1], sizeof bn2[1], "%s", bp->bone[j].name);
    }
#undef SCORE
    fprintf(s_seed, "%s\t%s\t%u\t%u\t%s\t%.0f\t%s\t%.0f\t%s+%s\t%.0f\n", kGameNames[bp->game], bp->fighter, (unsigned)nT, (unsigned)nout, head,
            (double)hscore, bn, (double)(best < 1e29F ? best : -1.0F), bn2[0], bn2[1], (double)(best2 < 1e29F ? best2 : -1.0F));
    fflush(s_seed);
    free(cls), free(cand), free(sel), free(sw);
}

// --- the bake ----------------------------------------------------------------------------------------------------------

static f32 now_ms(void) { return (f32)((f64)SDL_GetTicksNS() * 1e-6); }

// The importer (importer.h): Brawl's, Smash 4's and Ultimate's models import on its threads, the next job's while this one
// is drawn (models_bake_prefetch). --import-threads N (default 2; 0: every import on the spot, as before).
static Importer *s_imp;
static void pump(Models *m)
{
    if (s_imp) importer_pump(s_imp, 1u << 30, 0.0);
    models_pump(m, 50.0);
}

// --- the loops over pixels, across the cores ----------------------------------------------------------------------------
// A loop over [0, n) cut into one contiguous range per worker. Only loops whose iterations write their own outputs and
// read nothing another iteration writes go here, so the results are the serial loop's, bit for bit, however many workers
// (the occlusion's sums run over the directions in order within each pixel). par_start returns at once (the caller may draw
// meanwhile); par_join waits. --threads N: the workers (default: the logical cores, at most PAR_MAX).
#define PAR_MAX 32
typedef void (*ParFn)(void *user, u32 lo, u32 hi);
typedef struct ParJob { ParFn fn; void *user; u32 lo, hi; } ParJob;
typedef struct Par { SDL_Thread *t[PAR_MAX]; ParJob job[PAR_MAX]; s32 n; } Par;
static s32 s_threads;
static int par_entry(void *u)
{
    ParJob *j = u;
    j->fn(j->user, j->lo, j->hi);
    return 0;
}
static s32 par_workers(void)
{
    if (s_threads <= 0) s_threads = SDL_GetNumLogicalCPUCores();
    return s_threads < 1 ? 1 : s_threads > PAR_MAX ? PAR_MAX : s_threads;
}
static void par_start(Par *p, ParFn fn, void *user, u32 n)
{
    s32 nw = par_workers();
    if ((u32)nw > n) nw = n ? (s32)n : 1;
    p->n = nw;
    for (s32 k = 0; k < nw; k++) {
        p->job[k] = (ParJob){ fn, user, (u32)((u64)n * (u64)k / (u64)nw), (u32)((u64)n * (u64)(k + 1) / (u64)nw) };
        p->t[k] = nw > 1 ? SDL_CreateThread(par_entry, "bakepar", &p->job[k]) : NULL;
        if (!p->t[k]) par_entry(&p->job[k]);   // (one worker, or no thread to be had: here)
    }
}
static void par_join(Par *p)
{
    for (s32 k = 0; k < p->n; k++)
        if (p->t[k]) SDL_WaitThread(p->t[k], NULL), p->t[k] = NULL;
    p->n = 0;
}
static void par_for(ParFn fn, void *user, u32 n)
{
    Par p;
    par_start(&p, fn, user, n);
    par_join(&p);
}

typedef struct Ds {   // a downsampled layer's accumulation
    f32 *alb;         // premultiplied rgba
    f32 *nrm;         // xyz sum, count
    f32 *eye;         // the representative sample's eye position (nearest the block's centre), its distance^2
    u8 *rid;
    f32 *spec;
} Ds;

typedef struct RedAlb { const Cap *c; u32 res, ss; f32 *out; } RedAlb;
static void block_reduce_albedo_rows(void *u, u32 y0, u32 y1)
{
    const RedAlb *r = u;
    const Cap *c = r->c;
    const u32 res = r->res, ss = r->ss;
    f32 *out = r->out;
    for (u32 y = y0; y < y1; y++)
        for (u32 x = 0; x < res; x++) {
            f32 a[4] = { 0, 0, 0, 0 };
            for (u32 j = 0; j < ss; j++)
                for (u32 i = 0; i < ss; i++) {
                    u32 sy = c->h - 1 - (y * ss + j), sx = x * ss + i;   // (rows bottom-up)
                    const f32 *q = c->px + ((size_t)sy * c->w + sx) * 4;
                    for (int k = 0; k < 4; k++) a[k] += q[k];
                }
            for (int k = 0; k < 4; k++) out[((size_t)y * res + x) * 4 + k] = a[k] / (f32)(ss * ss);
        }
}
static void block_reduce_albedo(const Cap *c, u32 res, u32 ss, f32 *out)
{
    RedAlb r = { c, res, ss, out };
    par_for(block_reduce_albedo_rows, &r, res);
}

static f32 fx_lin(f32 c) { return c <= 0.04045F ? c / 12.92F : powf((c + 0.055F) / 1.055F, 2.4F); }
static f32 fx_srgb(f32 c) { return c <= 0.0031308F ? c * 12.92F : 1.055F * powf(c, 1.0F / 2.4F) - 0.055F; }

// The still's effects into the layers (vicfx_bake_draw): drawn over the body drawn black, once over a black background and
// once over a white one (the two give the effects' premultiplied colour and, off the body, their coverage), then each
// pixel they reach becomes an unlit region's (the composite shows it as drawn, under the look's exposure): off the body the
// effect alone, on it the body as the game lights it with the effect added. Partial coverage at the body's edge blends.
// Effects are presentation: their pixels have the body's normal where they lie on it, else the camera's, and no depth of
// their own (the body's, or the background's). The bake's framing stays the body's (bake_one fits it before).
// Whether a bake has the still's effects baked in: bake_fx's region, after the model's, unlit and without a label (a model's own
// unlit regions, its glows, have theirs). Before 2026-12-02 every bake had them; now only a spec's `fx = true` does, under its
// own key, so the default's key kept its bakes: one of those found this way is made again (portraitbake without --rebuild).
static bool bake_has_fx(const BakePortrait *b)
{
    static const SkRegion kZero;
    return b->nreg >= 1 && b->reg && b->rflags && b->count && b->rflags[b->nreg] == BAKE_RF_UNLIT && b->count[b->nreg] > 0 &&
           !memcmp(&b->reg[b->nreg], &kZero, sizeof kZero);
}

static void bake_fx(Cap *c, Models *m, ModelsBake *b, s32 game, s32 kind, s32 costume, const BakeSpec *spec, const MeshView *v,
                    const f32 view[16], const f32 proj[16], u32 res, u32 ss, const f32 *alb, BakePortrait *bp)
{
    s_fx_px = 0;
    ModelsBakeSkel sk;
    if (!s_vicfx || !models_bake_skel(b, &sk) || !cap_size(c, res * ss, res * ss)) return;   // (the occlusion's maps resized it)
    const size_t npx = (size_t)res * res;
    f32 *e[3] = { malloc(npx * 16), malloc(npx * 16), NULL };
    MeshView bv = *v;
    bv.tint[0] = bv.tint[1] = bv.tint[2] = 0.0F, bv.tint[3] = 1.0F;
    bool drew = e[0] && e[1];
    for (int k = 0; k < 2 && drew; k++) {
        const f32 bg = (f32)k;
        mesh_target_begin(c->t, bg, bg, bg);
        mesh_set_capture(MESH_CAPTURE_OFF);
        models_bake_draw(m, b, &bv);
        drew = vicfx_bake_draw(s_vicfx, m, game, kind, costume, spec->motion, sk.t, spec->yaw, b, view, proj);
        mesh_target_end(c->t);
        if (drew) drew = mesh_target_read(c->t, c->px);
        if (drew) block_reduce_albedo(c, res, ss, e[k]);
    }
    u32 n = 0;
    for (size_t i = 0; drew && i < npx; i++) n += fmaxf(e[0][i * 4], fmaxf(e[0][i * 4 + 1], e[0][i * 4 + 2])) > 2.0F / 255.0F;
    if (s_dump && n) {   // (the sheets: the effects alone over black, the body black)
        u8 *px = malloc(npx * 4);
        for (size_t i = 0; px && i < npx; i++) {
            for (int k = 0; k < 3; k++) px[i * 4 + k] = (u8)(fminf(fmaxf(e[0][i * 4 + k], 0.0F), 1.0F) * 255.0F + 0.5F);
            px[i * 4 + 3] = 255;
        }
        char path[1024];
        snprintf(path, sizeof path, "%s/%s_%s_c%d_fx.png", s_out, kGameNames[game], bp->fighter, (int)costume);
        if (px) rm_write_png(path, px, res, res);
        free(px);
    }
    if (n) {   // the body as the game lights it, under the effects over it
        e[2] = malloc(npx * 16);
        MeshView gv = *v;
        models_game_light_view(game, &gv);
        static const f32 black[3] = { 0, 0, 0 };
        if (!e[2] || !capture(c, &gv, MESH_CAPTURE_OFF, black)) n = 0;
        else block_reduce_albedo(c, res, ss, e[2]);
    }
    if (n) {
        // the effects' region: unlit, no recolour (label 0), after the model's own
        u32 fxr = bp->reg ? bp->nreg + 1 : 1;
        if (fxr <= SK_MAX_REGIONS) {
            u32 nr = fxr + 1;
            bp->reg = realloc(bp->reg, sizeof *bp->reg * nr), bp->mean = realloc(bp->mean, sizeof *bp->mean * nr);
            bp->count = realloc(bp->count, sizeof *bp->count * nr), bp->rflags = realloc(bp->rflags, nr);
            if (fxr == 1) memset(&bp->reg[0], 0, sizeof bp->reg[0]), memset(bp->mean[0], 0, sizeof bp->mean[0]), bp->count[0] = 0, bp->rflags[0] = 0;
            memset(&bp->reg[fxr], 0, sizeof bp->reg[fxr]);
            memset(bp->mean[fxr], 0, sizeof bp->mean[fxr]);
            bp->count[fxr] = n, bp->rflags[fxr] = BAKE_RF_UNLIT;
            bp->nreg = fxr;
        } else {
            fxr = 0;   // (no region id left: the effects lit as the body is)
        }
        const f32 g = bp->gain > 0.0F ? powf(bp->gain, 2.2F) : 1.0F;
        for (size_t i = 0; i < npx; i++) {
            const f32 *B = e[0] + i * 4, *W = e[1] + i * 4, *L = e[2] + i * 4;
            const f32 em = fmaxf(B[0], fmaxf(B[1], B[2]));
            if (em <= 2.0F / 255.0F) continue;
            const f32 ba = fminf(fmaxf(alb[i * 4 + 3], 0.0F), 1.0F);
            // off the body: W - B = (1 - coverage) * (1 - body); on it the effect is taken as added light
            const f32 wb = ((W[0] - B[0]) + (W[1] - B[1]) + (W[2] - B[2])) / 3.0F;
            f32 cov = ba < 0.98F ? 1.0F - wb / (1.0F - ba) : 0.0F;
            cov = cov < 0.0F ? 0.0F : cov > 1.0F ? 1.0F : cov;
            const f32 off = (1.0F - ba) * fmaxf(cov, fminf(em, 1.0F));   // (an additive glow: its brightness as its coverage)
            const f32 A = fminf(ba + off, 1.0F);
            if (A <= 1e-3F) continue;
            u8 *Al = bp->albedo + i * 4, *Nn = bp->normal + i * 4, *X = bp->aux + i * 4;
            for (int k = 0; k < 3; k++) {
                f32 pm = B[k] + L[k] * (1.0F - (ba < 0.98F ? cov : 0.0F));   // premultiplied: the effect over the lit body
                f32 st = pm / A;
                st = st < 0.0F ? 0.0F : st > 1.0F ? 1.0F : st;
                f32 sv = fx_srgb(fminf(fx_lin(st) / g, 1.0F));   // (the composite multiplies the gain back)
                Al[k] = (u8)(sv * 255.0F + 0.5F);
            }
            Al[3] = (u8)(A * 255.0F + 0.5F);
            if (fxr) X[0] = (u8)fxr;
            X[1] = 0;
            if (ba < 0.5F) Nn[0] = 128, Nn[1] = 128, Nn[2] = 255, Nn[3] = 255;   // (off the body: facing the camera, no occlusion)
            s_fx_px++;
        }
    }
    free(e[0]), free(e[1]), free(e[2]);
}

// The data layers: per output pixel the covered samples' mean normal, the region most of them show, the position of
// the one nearest the block's centre, the mean highlight.
typedef struct RedData { const Cap *c; u32 res, ss; int mode; Ds *d; } RedData;
static void block_reduce_data_rows(void *u, u32 y0, u32 y1)
{
    const RedData *r = u;
    const Cap *c = r->c;
    const u32 res = r->res, ss = r->ss;
    const int mode = r->mode;
    Ds *d = r->d;
    for (u32 y = y0; y < y1; y++)
        for (u32 x = 0; x < res; x++) {
            size_t o = (size_t)y * res + x;
            f32 acc[4] = { 0, 0, 0, 0 }, best = 1e30F;
            u8 ids[64];
            u32 nid = 0;
            for (u32 j = 0; j < ss; j++)
                for (u32 i = 0; i < ss; i++) {
                    u32 sy = c->h - 1 - (y * ss + j), sx = x * ss + i;
                    const f32 *q = c->px + ((size_t)sy * c->w + sx) * 4;
                    if (q[3] < 0.5F) continue;
                    if (mode == MESH_CAPTURE_NORMAL) {
                        for (int k = 0; k < 3; k++) acc[k] += q[k];
                        acc[3] += 1.0F;
                    } else if (mode == MESH_CAPTURE_POSITION) {
                        f32 dx = (f32)i - (f32)(ss - 1) * 0.5F, dy = (f32)j - (f32)(ss - 1) * 0.5F, dd = dx * dx + dy * dy;
                        if (dd < best) best = dd, acc[0] = q[0], acc[1] = q[1], acc[2] = q[2], acc[3] = 1.0F;
                    } else if (mode == MESH_CAPTURE_REGION) {
                        if (nid < 64) ids[nid++] = (u8)(q[0] + 0.5F);
                    } else {
                        acc[0] += 0.2126F * q[0] + 0.7152F * q[1] + 0.0722F * q[2];
                        acc[3] += 1.0F;
                    }
                }
            if (mode == MESH_CAPTURE_NORMAL) memcpy(d->nrm + o * 4, acc, sizeof acc);
            else if (mode == MESH_CAPTURE_POSITION) memcpy(d->eye + o * 4, acc, sizeof acc);
            else if (mode == MESH_CAPTURE_REGION) {
                u8 bestid = 0;
                u32 bestn = 0;
                for (u32 a = 0; a < nid; a++) {
                    u32 n = 0;
                    for (u32 b = 0; b < nid; b++) n += ids[b] == ids[a];
                    if (n > bestn || (n == bestn && ids[a] && !bestid)) bestn = n, bestid = ids[a];
                }
                d->rid[o] = bestid;
            } else {
                d->spec[o] = acc[3] > 0.0F ? acc[0] / acc[3] : 0.0F;
            }
        }
}
static void block_reduce_data(const Cap *c, u32 res, u32 ss, int mode, Ds *d)
{
    RedData r = { c, res, ss, mode, d };
    par_for(block_reduce_data_rows, &r, res);
}

// SSB64's flat-shaded pieces: many of its fighters' small parts (Pikachu's arms and feet, the limbs' flaps) carry a normal
// per face, which the game's soft menu and match light barely shows but the portrait's key and occlusion turn into hard
// facets and dark slivers. Smoothed in the picture: each pixel's normal averaged with its neighbours' on the same surface
// (the eye positions continuous: within a few pixels' footprint of each other, so a limb in front of the body keeps its
// edge; normals within 75 degrees, so a real fold stays). Radius about 1% of the picture; the normal layer is the sum
// (xyz, count) block_reduce_data leaves.
typedef struct SmoothN { u32 res; s32 R, step; f32 px_per_z, sig2; const f32 *eye; f32 *nrm; const f32 *src; } SmoothN;
static void smooth_rows(void *u, u32 ylo, u32 yhi)
{
    const SmoothN *sn = u;
    const u32 res = sn->res;
    const s32 R = sn->R, step = sn->step;
    const f32 px_per_z = sn->px_per_z, sig2 = sn->sig2, cos_max = 0.26F;
    const f32 *eye = sn->eye, *src = sn->src;
    f32 *nrm = sn->nrm;
    for (s32 y = (s32)ylo; y < (s32)yhi; y++)
        for (s32 x = 0; x < (s32)res; x++) {
            const size_t i = (size_t)y * res + x;
            if (nrm[i * 4 + 3] <= 0.0F || eye[i * 4 + 3] <= 0.0F) continue;
            const f32 *p = eye + i * 4, *n0 = src + i * 3;
            const f32 fp = -p[2] * px_per_z;   // this pixel's footprint
            f32 acc[3] = { 0, 0, 0 };
            for (s32 dy = -R; dy <= R; dy += step)
                for (s32 dx = -R; dx <= R; dx += step) {
                    s32 xx = x + dx, yy = y + dy;
                    if (xx < 0 || yy < 0 || xx >= (s32)res || yy >= (s32)res) continue;
                    const size_t j = (size_t)yy * res + xx;
                    if (nrm[j * 4 + 3] <= 0.0F || eye[j * 4 + 3] <= 0.0F) continue;
                    const f32 *q = eye + j * 4, *n1 = src + j * 3;
                    const f32 c = n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2];
                    if (c < cos_max) continue;
                    const f32 r2 = (f32)(dx * dx + dy * dy);
                    const f32 ex = q[0] - p[0], ey = q[1] - p[1], ez = q[2] - p[2];
                    const f32 lim = fp * (3.0F * sqrtf(r2) + 1.5F);   // (slopes up to about 70 degrees stay one surface)
                    if (ex * ex + ey * ey + ez * ez > lim * lim) continue;
                    const f32 w = expf(-r2 / sig2);
                    for (int k = 0; k < 3; k++) acc[k] += n1[k] * w;
                }
            f32 l = sqrtf(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
            if (l > 1e-6F)
                for (int k = 0; k < 3; k++) nrm[i * 4 + k] = acc[k] / l * nrm[i * 4 + 3];
        }
}
static void smooth_flat_normals(u32 res, const f32 *proj, const f32 *eye, f32 *nrm)
{
    const size_t npx = (size_t)res * res;
    f32 *src = malloc(npx * 3 * sizeof(f32));
    for (size_t i = 0; i < npx; i++) {
        const f32 *n = nrm + i * 4;
        f32 l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (int k = 0; k < 3; k++) src[i * 3 + k] = n[3] > 0.0F && l > 1e-6F ? n[k] / l : 0.0F;
    }
    const s32 R = (s32)(res / 96u) < 3 ? 3 : (s32)(res / 96u), step = R > 6 ? 2 : 1;
    const f32 px_per_z = 2.0F / (proj[5] * (f32)res);   // world units per pixel at unit distance
    SmoothN sn = { res, R, step, px_per_z, (f32)(R * R) * 0.5F, eye, nrm, src };
    par_for(smooth_rows, &sn, res);
    free(src);
}

// Ambient occlusion: the share of the hemisphere round each pixel's normal (cosine weighted) from which the model
// itself doesn't hide it, over BAKE_AO_DIRS directions, each an orthographic depth map of the model.
#define AO_RES 512
#define AO_BATCH 8   // directions per batch: one batch's depth maps drawn while the workers test the last batch's
typedef struct AoPre { const f32 *view, *eye, *nrm; f32 *P, *N; } AoPre;
static void ao_pre_rows(void *u, u32 lo, u32 hi)
{
    const AoPre *a = u;
    for (size_t i = lo; i < hi; i++) {
        if (a->eye[i * 4 + 3] <= 0.0F || a->nrm[i * 4 + 3] <= 0.0F) continue;
        eye_to_world(a->view, a->eye + i * 4, a->P + i * 3);
        f32 n[3] = { a->nrm[i * 4], a->nrm[i * 4 + 1], a->nrm[i * 4 + 2] }, l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (l > 0.0F) n[0] /= l, n[1] /= l, n[2] /= l;
        dir_to_world(a->view, n, a->N + i * 3);
    }
}
typedef struct AoBatch {
    const f32 *eye, *nrm, *P, *N;
    f32 *vis, *wsum;
    f32 R, bias;
    s32 n;                      // directions in the batch
    bool ok[AO_BATCH];          // (its map drawn)
    f32 d[AO_BATCH][3], V[AO_BATCH][16];
    f32 *dm;                    // n maps, AO_RES square each
} AoBatch;
static void ao_batch_rows(void *u, u32 lo, u32 hi)
{
    const AoBatch *a = u;
    const f32 R = a->R, bias = a->bias;
    for (size_t i = lo; i < hi; i++) {
        if (a->eye[i * 4 + 3] <= 0.0F || a->nrm[i * 4 + 3] <= 0.0F) continue;
        const f32 *n = a->N + i * 3;
        for (s32 b = 0; b < a->n; b++) {   // (the directions in order: the sums are the serial loop's)
            if (!a->ok[b]) continue;
            const f32 *d = a->d[b], *dm = a->dm + (size_t)b * AO_RES * AO_RES;
            f32 cw = n[0] * d[0] + n[1] * d[1] + n[2] * d[2];
            if (cw <= 0.02F) continue;
            f32 e[3];
            world_to_eye(a->V[b], a->P + i * 3, e);
            f32 uu = (e[0] / R * 0.5F + 0.5F) * (f32)AO_RES - 0.5F, w = (e[1] / R * 0.5F + 0.5F) * (f32)AO_RES - 0.5F, z = -e[2];
            s32 x0 = (s32)floorf(uu), y0 = (s32)floorf(w);
            f32 fx = uu - (f32)x0, fy = w - (f32)y0, lit = 0.0F;
            f32 bz = bias + bias * 2.0F * (1.0F - cw);   // more at grazing angles
            for (int q = 0; q < 4; q++) {
                s32 xs = x0 + (q & 1), ys = y0 + (q >> 1);
                f32 wq = ((q & 1) ? fx : 1.0F - fx) * ((q >> 1) ? fy : 1.0F - fy);
                bool open = xs < 0 || ys < 0 || xs >= AO_RES || ys >= AO_RES || z <= dm[(size_t)ys * AO_RES + xs] + bz;
                lit += open ? wq : 0.0F;
            }
            a->vis[i] += lit * cw;
            a->wsum[i] += cw;
        }
    }
}

static void ambient_occlusion(Cap *c, const f32 *view, u32 res, const f32 *eye, const f32 *nrm, const f32 mn[3], const f32 mx[3], u8 *ao_out)
{
    size_t npx = (size_t)res * res;
    f32 *P = malloc(npx * 3 * sizeof(f32)), *N = malloc(npx * 3 * sizeof(f32)), *vis = calloc(npx, sizeof(f32)), *wsum = calloc(npx, sizeof(f32));
    AoPre pre = { view, eye, nrm, P, N };
    par_for(ao_pre_rows, &pre, (u32)npx);
    f32 ctr[3] = { (mn[0] + mx[0]) * 0.5F, (mn[1] + mx[1]) * 0.5F, (mn[2] + mx[2]) * 0.5F };
    f32 R = 0.5F * sqrtf((mx[0] - mn[0]) * (mx[0] - mn[0]) + (mx[1] - mn[1]) * (mx[1] - mn[1]) + (mx[2] - mn[2]) * (mx[2] - mn[2])) * 1.02F;
    static MeshTarget *s_ao_t[AO_BATCH];   // (a batch's maps drawn one after another, then read: the GPU never waits on a read between)
    static f32 *s_ao_z, *s_ao_px;
    static const char *s_ao_check;
    if (!s_ao_z) {
        s_ao_z = malloc((size_t)AO_RES * AO_RES * sizeof(f32));
        s_ao_check = getenv("BAKE_AO_CHECK");   // (the depth read alone checked against the full read's coverage)
        if (s_ao_check) s_ao_px = malloc((size_t)AO_RES * AO_RES * 4 * sizeof(f32));
    }
    for (int b = 0; b < AO_BATCH; b++)
        if (!s_ao_t[b]) s_ao_t[b] = mesh_target_create_float(AO_RES, AO_RES);
    const f32 bias = R * 0.012F;
    // per batch of directions: their depth maps drawn and read (here: the GL context's thread), then every pixel tested
    // against them on the workers while the next batch is drawn into the other buffer
    static AoBatch bt[2];
    for (int h = 0; h < 2; h++) {
        bt[h] = (AoBatch){ eye, nrm, P, N, vis, wsum, R, bias, 0, { false }, { { 0 } }, { { 0 } }, NULL };
        bt[h].dm = malloc((size_t)AO_BATCH * AO_RES * AO_RES * sizeof(f32));
    }
    Par par = { .n = 0 };
    for (int k0 = 0, h = 0; k0 < BAKE_AO_DIRS; k0 += AO_BATCH, h ^= 1) {
        AoBatch *a = &bt[h];
        a->n = 0;
        for (int k = k0; k < k0 + AO_BATCH && k < BAKE_AO_DIRS; k++) {
            const s32 b = a->n++;
            f32 yy = 1.0F - 2.0F * ((f32)k + 0.5F) / (f32)BAKE_AO_DIRS, rr = sqrtf(fmaxf(0.0F, 1.0F - yy * yy)), ph = (f32)k * 2.3999632F;
            f32 *d = a->d[b];
            d[0] = cosf(ph) * rr, d[1] = yy, d[2] = sinf(ph) * rr;
            Vec3 up = fabsf(d[1]) > 0.95F ? (Vec3){ 0, 0, 1 } : (Vec3){ 0, 1, 0 };
            f32 Pj[16];
            mesh_mat_lookat(a->V[b], (Vec3){ ctr[0] + d[0] * R * 3.0F, ctr[1] + d[1] * R * 3.0F, ctr[2] + d[2] * R * 3.0F }, (Vec3){ ctr[0], ctr[1], ctr[2] }, up);
            mat_ortho(Pj, -R, R, -R, R, R * 0.5F, R * 5.5F);
            MeshView v;
            view_set(&v, a->V[b], Pj);
            a->ok[b] = s_ao_t[b] != NULL;
            if (!a->ok[b]) continue;
            mesh_target_begin(s_ao_t[b], 0.0F, 0.0F, 0.0F);
            mesh_set_capture(MESH_CAPTURE_POSITION);
            models_bake_draw(c->m, c->b, &v);
            mesh_set_capture(MESH_CAPTURE_OFF);
            mesh_target_end(s_ao_t[b]);
        }
        // the eye depth alone: the background is cleared to 0 and every covered sample lies in front of the near plane
        // (eye z below 0), so z < 0 is the coverage the full read's alpha gave
        for (s32 b = 0; b < a->n; b++) {
            if (!a->ok[b] || !(a->ok[b] = mesh_target_read_channel(s_ao_t[b], 2, s_ao_z))) continue;
            f32 *dm = a->dm + (size_t)b * AO_RES * AO_RES;
            for (size_t i = 0; i < (size_t)AO_RES * AO_RES; i++) dm[i] = s_ao_z[i] < 0.0F ? -s_ao_z[i] : 1e30F;
            if (s_ao_check && mesh_target_read(s_ao_t[b], s_ao_px)) {
                u32 bad = 0;
                for (size_t i = 0; i < (size_t)AO_RES * AO_RES; i++) {
                    const f32 ref = s_ao_px[i * 4 + 3] >= 0.5F ? -s_ao_px[i * 4 + 2] : 1e30F;
                    bad += memcmp(&ref, &dm[i], sizeof ref) != 0;
                }
                if (bad) printf("    BAKE_AO_CHECK: direction %d: %u pixels differ\n", k0 + (int)b, (unsigned)bad);
            }
        }
        par_join(&par);   // (the last batch's tests: done before this one's add to the same sums)
        par_start(&par, ao_batch_rows, a, (u32)npx);
    }
    par_join(&par);
    for (size_t i = 0; i < npx; i++) {
        f32 a = wsum[i] > 0.0F ? vis[i] / wsum[i] : 1.0F;
        a = a < 0.0F ? 0.0F : a > 1.0F ? 1.0F : a;
        ao_out[i] = (u8)(a * 255.0F + 0.5F);
    }
    free(bt[0].dm), free(bt[1].dm);
    free(P), free(N), free(vis), free(wsum);
}

// The head's rect from the regions' body zones (robust: the 1st..99th percentiles of the head's pixels).
static bool head_from_zones(const BakePortrait *bp, const SkLabels *lab, f32 out[4])
{
    if (!lab) return false;
    const SkTaxonomy *t = sk_taxonomy();
    u32 res = bp->w, n = 0, cov = 0, ne = 0;
    f64 ex = 0.0, ey = 0.0;
    u32 *hx = calloc(res, sizeof *hx), *hy = calloc(res, sizeof *hy);
    for (u32 y = 0; y < res; y++)
        for (u32 x = 0; x < res; x++) {
            size_t i = (size_t)y * res + x;
            if (bp->albedo[i * 4 + 3] < 128) continue;
            cov++;
            u8 r = bp->aux[i * 4];
            if (!r || r > lab->nreg) continue;
            u8 lb = lab->reg[r].label;   // the head's bones, or what only a head has (hair on its own bones: Cloud's)
            bool head = lab->reg[r].zone == SK_ZONE_HEAD || (t && lb && (sk_label_in(t, lb, "hair") || sk_label_in(t, lb, "eye") || sk_label_in(t, lb, "mouth")));
            if (!head) continue;
            hx[x]++, hy[y]++, n++;
            if (t && lb && sk_label_in(t, lb, "eye")) ex += (f64)x, ey += (f64)y, ne++;
        }
    bool ok = n > cov / 200 && n > 50;
    if (ok && ne >= 30 && bp->game >= 2) {   // (named bones: Brawl on; Melee's and SSB64's zones by position hold)
        // The eyes: a region's zone is its commonest (a shirt drawn on the head's bones takes the torso in), the eyes
        // are only ever on the face. Centred on them, from the top of what is head above them (hair, hat) to as far
        // below the eyes as they are below it, again (a human's eyes sit about mid-head).
        ex /= ne, ey /= ne;
        // the top: the silhouette's first row above the eyes in a narrow band round them (hair or a hat, whatever its label)
        s32 top = (s32)ey, span = (s32)(0.05F * (f32)res);
        for (u32 y = 0; y < (u32)ey && top == (s32)ey; y++)
            for (s32 x = (s32)ex - span; x <= (s32)ex + span; x++)
                if (x >= 0 && x < (s32)res && bp->albedo[((size_t)y * res + (size_t)x) * 4 + 3] >= 128) {
                    top = (s32)y;
                    break;
                }
        // and as wide as the head is at the eyes (a snout: Bowser's), the head's pixels along that row, small gaps bridged
        s32 xl = (s32)ex, xr = (s32)ex, gap = (s32)(0.01F * (f32)res) + 1;
        for (int side = -1; side <= 1; side += 2) {
            s32 miss = 0;
            for (s32 x = (s32)ex; x >= 0 && x < (s32)res && miss <= gap; x += side) {
                size_t i = (size_t)ey * res + (size_t)x;
                u8 r = bp->aux[i * 4];
                bool h = bp->albedo[i * 4 + 3] >= 128 && r && r <= lab->nreg && lab->reg[r].zone == SK_ZONE_HEAD;
                if (h) {
                    miss = 0;
                    if (side < 0) xl = x;
                    else xr = x;
                } else {
                    miss++;
                }
            }
        }
        f32 hh = fmaxf(fmaxf(1.9F * (f32)(ey - (f64)top), 0.9F * (f32)(xr - xl)), 0.06F * (f32)res);
        if ((f32)(xr - xl) * 0.9F > 1.9F * (f32)(ey - (f64)top)) ex = (f64)(xl + xr) * 0.5;
        out[0] = ((f32)ex - 0.5F * hh) / (f32)res, out[1] = (f32)top / (f32)res, out[2] = ((f32)ex + 0.5F * hh) / (f32)res,
        out[3] = ((f32)top + hh) / (f32)res;
        free(hx), free(hy);
        return true;
    }
    if (ok) {
        u32 cut = n / 100, s = 0;
        u32 x0 = 0, x1 = res - 1, y0 = 0, y1 = res - 1;
        for (s = 0, x0 = 0; x0 < res && (s += hx[x0]) <= cut; x0++) {}
        for (s = 0, x1 = res - 1; x1 > 0 && (s += hx[x1]) <= cut; x1--) {}
        for (s = 0, y0 = 0; y0 < res && (s += hy[y0]) <= cut; y0++) {}
        for (s = 0, y1 = res - 1; y1 > 0 && (s += hy[y1]) <= cut; y1--) {}
        out[0] = (f32)x0 / (f32)res, out[1] = (f32)y0 / (f32)res, out[2] = (f32)(x1 + 1) / (f32)res, out[3] = (f32)(y1 + 1) / (f32)res;
        ok = x1 > x0 && y1 > y0;
    }
    free(hx), free(hy);
    return ok;
}

static bool bake_one_in(Models *m, s32 game, const char *id, s32 kind, s32 costume, const BakeSpec *spec, BakePortrait *bp, char *why, size_t whyn);
static struct { bool on; s32 game, kind, costume; } s_next;   // the next job's costume to bake: its model asked for once this one's is in
static u32 s_wear_before;
static bool s_wear_drawn;   // the last bake: the props were drawn
static bool bake_one(Models *m, s32 game, const char *id, s32 kind, s32 costume, const BakeSpec *spec, BakePortrait *bp, char *why, size_t whyn)
{
    s_wear_before = suitdraw_drawn_count();
    const bool ok = bake_one_in(m, game, id, kind, costume, spec, bp, why, whyn);
    s_wear_drawn = suitdraw_drawn_count() > s_wear_before;
    models_bake_wear(false);
    // SSB64's Pikachu (9) and Jigglypuff (10) alts: the player's box is sized from the feet to the head's top, so take
    // the plain body's top and head (the same camera), or a hat or bow shrinks the fighter
    if (ok && game == MGAME_SSB64 && costume != 0 && (kind == 9 || kind == 10)) {
        BakePortrait pl;
        memset(&pl, 0, sizeof pl);
        char w[256];
        if (bake_one_in(m, game, id, kind, 0, spec, &pl, w, sizeof w)) {
            bp->body[1] = pl.body[1], bp->head_method = pl.head_method;
            memcpy(bp->head, pl.head, sizeof bp->head);
        }
        bakeport_free(&pl);
        models_bake_wear(false);
    }
    return ok;
}

static bool bake_one_in(Models *m, s32 game, const char *id, s32 kind, s32 costume, const BakeSpec *spec, BakePortrait *bp, char *why, size_t whyn)
{
    f32 t0 = now_ms();
    models_frame(m, &s_view);   // (a bake is a frame: the earlier bakes' models (a still's props among them) may make room for this one's)
    ModelsBakePose pose;
    memset(&pose, 0, sizeof pose);
    snprintf(pose.motion, sizeof pose.motion, "%s", spec->motion);
    pose.frame = spec->frame;
    pose.yaw = spec->yaw;
    snprintf(pose.expr, sizeof pose.expr, "%s", spec->face);
    pose.expr_frame = spec->face_frame;
    char err[256] = "";
    ModelsBake *b = NULL;
    // SSB64's Pikachu (9) and Jigglypuff (10) alts wear a hat or bow: frame them by the plain body, so it doesn't shrink them
    f32 bmn[3], bmx[3];
    bool plain = false;
    if (game == MGAME_SSB64 && costume != 0 && (kind == 9 || kind == 10)) {
        ModelsBake *pb = NULL;
        for (f32 tw = now_ms(); !pb && now_ms() - tw < 1500.0F;) {
            pb = models_bake_begin(m, game, kind, 0, &pose, err, sizeof err);
            if (!pb) SDL_Delay(2), pump(m);
        }
        if (pb) {
            mesh_programs_pump(1e6);
            Cap pc = { m, pb, NULL, 0, 0, NULL };
            plain = fit_bounds(&pc, bmn, bmx);
            if (pc.t) mesh_target_destroy(pc.t);
            free(pc.px);
            models_bake_end(pb);
        }
        err[0] = 0;
    }
    // an asynchronous game's model imports first (Brawl, Smash 4, Ultimate: on the importer); SSB64's and Melee's load at once
    const f32 patience = game == MGAME_SSB64 || game == MGAME_MELEE ? 1500.0F : 30000.0F;
    for (f32 tw = now_ms(); !b && now_ms() - tw < patience;) {
        b = models_bake_begin(m, game, kind, costume, &pose, err, sizeof err);
        if (b || strstr(err, "no pose") || strstr(err, "no motion") || strstr(err, "failed to load")) break;
        SDL_Delay(2);
        pump(m);
    }
    if (!b) {
        snprintf(why, whyn, "%s", err[0] ? err : "the model didn't load");
        return false;
    }
    if (s_next.on) models_bake_prefetch(m, s_next.game, s_next.kind, s_next.costume), s_next.on = false;   // (this one's in: the next's)
    const BakeGroup *grp = bake_group(game, id);
    if (grp && spec->nbody) {   // a group's other bodies beside it (every body waited for like the first)
        for (f32 tw = now_ms(); now_ms() - tw < patience;) {
            if (models_bake_group(m, b, grp, spec->body, &pose)) break;
            pump(m);
            SDL_Delay(2);
        }
    }
    // the objects its motion shows first (their models: on the importer, they're drawn in the body's measure below once in)
    for (f32 tw = now_ms(); s_imp && !models_bake_props_ready(m, b) && now_ms() - tw < patience;) {
        pump(m);
        SDL_Delay(2);
    }
    if (spec->nprop) models_bake_props_set(m, b, spec->prop, spec->nprop);   // (the spec's props beside it: Wario's bike, Olimar's Pikmin; waited for below)
    for (f32 tw = now_ms(); !models_bake_props_ready(m, b) && now_ms() - tw < patience;) {   // (the objects its motion shows: their models)
        pump(m);
        SDL_Delay(2);
    }
    mesh_programs_pump(1e6);
    if (s_wear) {   // the theme's props for this fighter and costume: built (in the background of a real app; here waited for) before the layers are drawn
        models_bake_wear_prefetch(game, kind, costume);
        for (f32 tw = now_ms(); (suitdraw_pump(), suitdraw_pending()) && now_ms() - tw < 60000.0F;) SDL_Delay(2);
        suitdraw_pump();
        mesh_programs_pump(1e6);
    }
    const f32 t_posed = now_ms();   // (the model loaded and posed: the rest is the render)
    Cap c = { m, b, NULL, 0, 0, NULL };
    f32 mn[3], mx[3];
    if (s_vicfx) models_set_fx(m, NULL);   // (the framing is the body's: the objects its motion shows are drawn after, ModelsFxHooks.props)
    const bool fitted = fit_bounds(&c, mn, mx);
    if (s_vicfx) vicfx_install(s_vicfx, m);
    if (!fitted) {
        snprintf(why, whyn, "nothing drawn");
        models_bake_end(b);
        return false;
    }
    // the depth range holds the objects too (the framing stays the body's): Zelda's Phantom stands 28 behind her, past a far
    // plane that hugs her alone (only its sword reached the picture)
    f32 dmn[3], dmx[3];
    memcpy(dmn, mn, sizeof dmn), memcpy(dmx, mx, sizeof dmx);   // (the depth range still holds the hat)
    if (plain) memcpy(mn, bmn, sizeof mn), memcpy(mx, bmx, sizeof mx);
    if (s_vicfx && models_bake_props_count(m, b) > 0) {
        f32 pmn[3], pmx[3];
        if (fit_bounds(&c, pmn, pmx))
            for (int k = 0; k < 3; k++) dmn[k] = fminf(dmn[k], pmn[k]), dmx[k] = fmaxf(dmx[k], pmx[k]);
    }
    if (s_rel_measure) {   // --relative's first pass: the posed extent alone (and the match scale where the model knows it)
        memcpy(s_rel_mn, mn, sizeof s_rel_mn), memcpy(s_rel_mx, mx, sizeof s_rel_mx);
        s_rel_posed = models_bake_match_scale(b);
        mesh_target_destroy(c.t);
        free(c.px);
        models_bake_end(b);
        return true;
    }
    // the camera: a long lens, level with the silhouette's middle, the square holding it with a margin
    f32 ctr[3] = { (mn[0] + mx[0]) * 0.5F, (mn[1] + mx[1]) * 0.5F, (mn[2] + mx[2]) * 0.5F };
    f32 H = fmaxf(mx[1] - mn[1], mx[0] - mn[0]) * 0.5F * 1.06F, tn = tanf(spec->fov * 0.5F * 3.14159265F / 180.0F);
    f32 dist = H / tn + (mx[2] - ctr[2]);
    f32 view[16], proj[16];
    mesh_mat_lookat(view, (Vec3){ ctr[0], ctr[1], ctr[2] + dist }, (Vec3){ ctr[0], ctr[1], ctr[2] }, (Vec3){ 0, 1, 0 });
    mesh_mat_perspective(proj, spec->fov, 1.0F, fmaxf((dist - (dmx[2] - ctr[2])) * 0.5F, dist * 0.01F), dist + (ctr[2] - dmn[2]) * 2.0F + H);
    if (s_rel) {   // --relative: the roster's one camera (bakeport.h BAKE_REL_*), in this fighter's posed units, moved onto it along x
        const f32 hv = s_rel_hv / s_rel_k, d = hv / tanf(BAKE_REL_FOV * 0.5F * 3.14159265F / 180.0F), yc = (2.0F * BAKE_REL_GROUND - 1.0F) * hv;
        const f32 cx = (mn[0] + mx[0]) * 0.5F;
        mesh_mat_lookat(view, (Vec3){ cx, yc, d }, (Vec3){ cx, yc, 0.0F }, (Vec3){ 0, 1, 0 });
        const f32 zn = fmaxf((d - mx[2]) * 0.5F, d * 0.01F), zf = d - mn[2] + (mx[2] - mn[2]) + hv;
        mesh_mat_perspective(proj, BAKE_REL_FOV, 1.0F, zn, zf);
    } else {
        if (spec->has_cam) bake_camera_matrices(spec->cam, spec->fov, dmn, dmx, view, proj);   // the spec's (the pose studio's) camera
        bake_frame_projection(view, proj, mn, mx);   // the hexagon's frame round what that camera shows (bakeport.h)
    }
    s_load_ms = t_posed - t0;
    if (s_wear) models_bake_wear(true);   // (the framing above is the body's alone: the variant's camera is the plain bake's)
    MeshView v;
    view_set(&v, view, proj);
    u32 res = s_rel ? BAKE_REL_RES : s_res_force ? s_res_force : s_res, ss = s_rel ? BAKE_REL_SS : s_ss, big = res * ss;
    if (!cap_size(&c, big, big)) {
        models_bake_end(b);
        return false;
    }
    size_t npx = (size_t)res * res;
    f32 *alb = malloc(npx * 4 * sizeof(f32));
    Ds d = { NULL, calloc(npx * 4, sizeof(f32)), calloc(npx * 4, sizeof(f32)), calloc(npx, 1), calloc(npx, sizeof(f32)) };
    MeshView av = v;   // the albedo: lit channels as the game's menu light leaves a surface facing it
    models_game_light_view(game, &av);
    capture(&c, &av, MESH_CAPTURE_ALBEDO, NULL);
    block_reduce_albedo(&c, res, ss, alb);
    static const int kData[] = { MESH_CAPTURE_NORMAL, MESH_CAPTURE_POSITION, MESH_CAPTURE_REGION, MESH_CAPTURE_SPECULAR };
    for (u32 k = 0; k < SM_ARRAY_COUNT(kData); k++) {
        capture(&c, &v, kData[k], NULL);
        block_reduce_data(&c, res, ss, kData[k], &d);
    }
    // (the model as the game lights it, the same camera: the sheets' reference)
    u8 *gamelit = NULL;
    if (s_dump) {
        MeshView gv = v;
        models_game_light_view(game, &gv);
        static const f32 bg[3] = { 0.5F, 0.5F, 0.5F };
        if (capture(&c, &gv, MESH_CAPTURE_OFF, bg)) {
            gamelit = malloc(npx * 4);
            f32 *tmp = malloc(npx * 4 * sizeof(f32));
            block_reduce_albedo(&c, res, ss, tmp);
            for (size_t i = 0; i < npx; i++) {
                f32 a = alb[i * 4 + 3];
                for (int k = 0; k < 3; k++) {
                    f32 s = a > 1e-4F ? (tmp[i * 4 + k] - bg[k] * (1.0F - a)) / a : 0.0F;   // un-composite from the grey
                    s = s < 0.0F ? 0.0F : s > 1.0F ? 1.0F : s;
                    gamelit[i * 4 + k] = (u8)(s * 255.0F + 0.5F);
                }
                gamelit[i * 4 + 3] = (u8)(fminf(a, 1.0F) * 255.0F + 0.5F);
            }
            free(tmp);
        }
    }
    // the layers
    memset(bp, 0, sizeof *bp);
    if (!s_rel) bone_layer(&c, &v, res, ss, bp);   // (the pop-out's: the model's skin per pixel, bakeport.h)
    bp->game = game, bp->kind = kind, bp->costume = costume;
    snprintf(bp->fighter, sizeof bp->fighter, "%s", id);
    snprintf(bp->pose, sizeof bp->pose, "%s@%g yaw %g%s%s", spec->motion, (double)spec->frame, (double)spec->yaw, spec->face[0] ? " face " : "",
             spec->face[0] ? spec->face : "");
    bp->w = bp->h = res;
    bp->albedo = calloc(npx, 4), bp->normal = calloc(npx, 4), bp->aux = calloc(npx, 4);
    memcpy(bp->view, view, sizeof view), memcpy(bp->proj, proj, sizeof proj);
    f32 dlo = 1e30F, dhi = -1e30F;
    for (size_t i = 0; i < npx; i++)
        if (d.eye[i * 4 + 3] > 0.0F) dlo = fminf(dlo, -d.eye[i * 4 + 2]), dhi = fmaxf(dhi, -d.eye[i * 4 + 2]);
    if (dhi <= dlo) dhi = dlo + 1.0F;
    bp->dnear = dlo, bp->dfar = dhi;
    if (game == MGAME_SSB64) smooth_flat_normals(res, proj, d.eye, d.nrm);
    f32 bx0 = 1e30F, by0 = 1e30F, bx1 = -1e30F, by1 = -1e30F;
    for (size_t i = 0; i < npx; i++) {
        f32 a = alb[i * 4 + 3];
        u8 *A = bp->albedo + i * 4, *Nn = bp->normal + i * 4, *X = bp->aux + i * 4;
        if (a > 1e-3F) {
            for (int k = 0; k < 3; k++) {
                f32 s = alb[i * 4 + k] / a;
                A[k] = (u8)((s < 0.0F ? 0.0F : s > 1.0F ? 1.0F : s) * 255.0F + 0.5F);
            }
            A[3] = (u8)(fminf(a, 1.0F) * 255.0F + 0.5F);
        }
        const f32 *n = d.nrm + i * 4;
        f32 nn[3] = { 0, 0, 1 };
        if (n[3] > 0.0F) {
            f32 l = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (l > 1e-6F) nn[0] = n[0] / l, nn[1] = n[1] / l, nn[2] = n[2] / l;
        }
        for (int k = 0; k < 3; k++) Nn[k] = (u8)((nn[k] * 0.5F + 0.5F) * 255.0F + 0.5F);
        Nn[3] = 255;   // (the occlusion's, below where the body has a normal)
        X[0] = d.rid[i];
        f32 sp = sqrtf(fminf(d.spec[i], 1.0F));
        X[1] = (u8)(sp * 255.0F + 0.5F);
        u32 dz = BAKE_DEPTH_BG;
        if (d.eye[i * 4 + 3] > 0.0F) {
            f32 t = (-d.eye[i * 4 + 2] - dlo) / (dhi - dlo);
            dz = (u32)(t * 65534.0F + 0.5F);
            if (dz > 65534u) dz = 65534u;
        }
        X[2] = (u8)(dz >> 8), X[3] = (u8)dz;
        if (A[3] >= 128) {
            f32 x = (f32)(i % res), y = (f32)(i / res);
            bx0 = fminf(bx0, x), by0 = fminf(by0, y), bx1 = fmaxf(bx1, x + 1.0F), by1 = fmaxf(by1, y + 1.0F);
        }
    }
    bp->body[0] = bx0 / (f32)res, bp->body[1] = by0 / (f32)res, bp->body[2] = bx1 / (f32)res, bp->body[3] = by1 / (f32)res;
    // the recolour regions
    const f32(*mean)[3] = NULL;
    const u32 *count = NULL;
    const SkLabels *lab = models_bake_labels(b, &mean, &count);
    if (lab) {
        u32 nr = lab->nreg + 1;
        bp->species = lab->species;
        bp->nreg = lab->nreg;
        bp->reg = malloc(sizeof *bp->reg * nr), bp->mean = malloc(sizeof *bp->mean * nr), bp->count = malloc(sizeof *bp->count * nr), bp->rflags = calloc(nr, 1);
        memcpy(bp->reg, lab->reg, sizeof *bp->reg * nr);
        memcpy(bp->mean, mean, sizeof *bp->mean * nr);
        memcpy(bp->count, count, sizeof *bp->count * nr);
        for (u32 r = 1; r < nr; r++) bp->rflags[r] = bakeport_label_flags(sk_taxonomy(), lab->reg[r].label);
        for (u32 r = 0; spec->unlit && r < nr; r++) bp->rflags[r] |= BAKE_RF_UNLIT;   // (Mr. Game & Watch: flat, BakeSpec.unlit)
        for (u32 h = 0; h < SM_ARRAY_COUNT(kHlScale); h++) {   // (the highlight per fighter and label)
            const HlScale *hs = &kHlScale[h];
            if (hs->game != game || strcmp(hs->id, id)) continue;
            const bool skin = !strcmp(hs->group, "skin");
            const u8 lid = skin ? 0 : sk_label_id(sk_taxonomy(), hs->group);
            for (size_t i = 0; i < npx; i++) {
                u8 *X = bp->aux + i * 4;
                if (!X[0] || X[0] >= nr) continue;
                if (!(skin ? (bp->rflags[X[0]] & BAKE_RF_SKIN) != 0 : (lid && lab->reg[X[0]].label == lid))) continue;
                f32 sp = (f32)X[1] / 255.0F;
                sp = sp * sp * hs->k;
                if (hs->gloss > 0.0F) {   // (the key and the half vector in eye space, as view_set's)
                    const u8 *Nn = bp->normal + i * 4;
                    const f32 nx = (f32)Nn[0] / 127.5F - 1.0F, ny = (f32)Nn[1] / 127.5F - 1.0F, nz = (f32)Nn[2] / 127.5F - 1.0F;
                    static const f32 hv[3] = { -0.2445F, 0.2989F, 0.9224F };   // normalize(normalize(-0.45, 0.55, 0.70) + (0, 0, 1))
                    const f32 nh = fmaxf(nx * hv[0] + ny * hv[1] + nz * hv[2], 0.0F);
                    const u8 *Al = bp->albedo + i * 4;   // (by the surface's own lightness: a black ear lining stays matte)
                    const f32 lum = (0.2126F * (f32)Al[0] + 0.7152F * (f32)Al[1] + 0.0722F * (f32)Al[2]) / 255.0F;
                    sp += hs->gloss * lum * powf(nh, hs->power);
                }
                X[1] = (u8)(sqrtf(fminf(sp, 1.0F)) * 255.0F + 0.5F);
            }
        }
    } else if (spec->unlit) {   // (no labels: one region, the whole figure, unlit)
        bp->nreg = 0;
        bp->reg = calloc(1, sizeof *bp->reg), bp->mean = calloc(1, sizeof *bp->mean), bp->count = calloc(1, sizeof *bp->count), bp->rflags = calloc(1, 1);
        bp->rflags[0] = BAKE_RF_UNLIT;
    }
    // the head: the head zone's pixels, else the head rule over the silhouette
    if (head_from_zones(bp, lab, bp->head)) {
        bp->head_method = BAKE_HEAD_ZONE;
    } else {
        RmImage im = { (u16)res, (u16)res, bp->albedo };
        RmFitRect hr;
        if (rm_fit_head_rect(&im, 45.0F / 43.0F, 0.30F, -0.04F, &hr)) {
            bp->head[0] = hr.x0 / (f32)res, bp->head[1] = hr.y0 / (f32)res, bp->head[2] = hr.x1 / (f32)res, bp->head[3] = hr.y1 / (f32)res;
            bp->head_method = BAKE_HEAD_RULE;
        } else {
            bp->head_method = BAKE_HEAD_NONE;
        }
    }
    // GameCube/Wii lit channels were captured at an average light (mesh.h): a white material's level there, undone
    bp->gain = 1.0F;
    if (game == MGAME_MELEE || game == MGAME_BRAWL) {
        f32 ref = av.ambient[0] + 0.5F * av.light_col[0];
        bp->gain = 1.0F / (ref < 0.2F ? 0.2F : ref > 1.0F ? 1.0F : ref);
    }
    // the side its cell crop needs, known now (the crop is the head's and the body's): a bake to be made again at more
    // pixels stops here, before its occlusion (the costly part). Not with the effects: they may move the head and body
    const bool resize = !s_rel && !s_res_force && bake_size_index(s_res) >= 0;   // (an offered size: an experiment's --res bakes as asked)
    if (resize && !spec->fx) {
        f32 cr[4];
        bakeport_cell_rect(bp, spec, cr);
        const u32 need = bake_res_for(cr[3] - cr[1], s_res);
        if (need > res) {
            free(gamelit), free(alb);
            free(d.nrm), free(d.eye), free(d.rid), free(d.spec);
            mesh_target_destroy(c.t);
            free(c.px);
            models_bake_end(b);
            bakeport_free(bp);
            s_res_force = need;
            const bool ok = bake_one(m, game, id, kind, costume, spec, bp, why, whyn);
            s_res_force = 0;
            return ok;
        }
    }
    u8 *ao = calloc(npx, 1);
    ambient_occlusion(&c, view, res, d.eye, d.nrm, mn, mx, ao);
    for (size_t i = 0; i < npx; i++)
        if (d.nrm[i * 4 + 3] > 0.0F) bp->normal[i * 4 + 3] = ao[i];
    s_fx_px = 0;
    if (!s_rel && spec->fx) bake_fx(&c, m, b, game, kind, costume, spec, &v, view, proj, res, ss, alb, bp);   // (the spec's opt-in)
    bp->bake_ms = now_ms() - t0;
    if (s_dump && gamelit) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s_%s_c%d_gamelit.png", s_out, kGameNames[game], id, (int)costume);
        rm_write_png(path, gamelit, res, res);
    }
    free(gamelit), free(alb), free(ao);
    free(d.nrm), free(d.eye), free(d.rid), free(d.spec);
    mesh_target_destroy(c.t);
    free(c.px);
    models_bake_end(b);
    if (resize && spec->fx) {   // the side its cell crop needs (with the effects: the crop after them): a tall fighter's small face wants more pixels (then again at that)
        f32 cr[4];
        bakeport_cell_rect(bp, spec, cr);
        const u32 need = bake_res_for(cr[3] - cr[1], s_res);
        if (need > res) {
            bakeport_free(bp);
            s_res_force = need;
            const bool ok = bake_one(m, game, id, kind, costume, spec, bp, why, whyn);
            s_res_force = 0;
            return ok;
        }
    }
    return true;
}

// --- outputs for the sheets ---------------------------------------------------------------------------------------------

static const char *s_png_tag = "";   // "cell": a cell job's dumps beside the still's (<id>_c<N>cell_*)
static void write_png(const char *game, const char *id, s32 costume, const char *what, const u8 *px, u32 w, u32 h)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s_%s_c%d%s_%s.png", s_out, game, id, (int)costume, s_png_tag, what);
    rm_write_png(path, px, w, h);
}

// A normalized rect of a straight-alpha image resampled (bilinear) to ow x oh.
// --popout-png: per bake, DIR/<game>_<id>_c<N>_popout.png: the composite round its cell (the crop grown 40% each way) over grey,
// the spec's pop-out tinted magenta, the cell's hexagon (red) and its edge expansion (yellow): the seeds' review picture.
static bool s_pop_png;
static void line_px(u8 *px, u32 w, u32 h, f32 x0, f32 y0, f32 x1, f32 y1, const u8 c[3])
{
    const f32 len = fmaxf(fabsf(x1 - x0), fabsf(y1 - y0)) + 1.0F;
    for (f32 t = 0.0F; t <= len; t += 0.5F) {
        const s32 x = (s32)(x0 + (x1 - x0) * t / len), y = (s32)(y0 + (y1 - y0) * t / len);
        for (s32 dy = -1; dy <= 1; dy++)
            for (s32 dx = -1; dx <= 1; dx++)
                if (x + dx >= 0 && y + dy >= 0 && x + dx < (s32)w && y + dy < (s32)h) memcpy(px + ((size_t)(y + dy) * w + (u32)(x + dx)) * 4, c, 3);
    }
}

static void popout_png(const BakePortrait *bp, const BakeSpec *spec)
{
    if (!s_pop_png) return;
    const u32 W = bp->w;
    const size_t npx = (size_t)W * W;
    u8 *comp = malloc(npx * 4), *mask = calloc(npx, 1);
    BakeLight l;
    bakeport_light_preset(&l, BAKE_LIGHT_DEFAULT);
    bakeport_light_game(&l, bp->game);
    bakeport_composite(bp, &l, NULL, comp);
    f32 rect[4];
    const bool pop = bakeport_popout(bp, spec, NULL, mask, rect);
    f32 cr[4], hex[12], vtx[6][2];
    bakeport_cell_rect(bp, spec, cr);
    bake_cell_hex(cr, CSS_LAT_SX, CSS_LAT_SY, CSS_LATTICE_DEG, hex);
    const f32 rot = CSS_LATTICE_DEG * 3.14159265F / 180.0F, co = cosf(rot), si = sinf(rot);
    for (s32 k = 0; k < 6; k++) {
        const f32 a = 3.14159265F / 6.0F + (f32)k * 3.14159265F / 3.0F, lx = 0.9F * CSS_LAT_SX * cosf(a), ly = 0.9F * CSS_LAT_SY * sinf(a);
        vtx[k][0] = lx * co - ly * si, vtx[k][1] = lx * si + ly * co;
    }
    BakeExpand ex;
    const bool exp = bake_expand_geom(vtx, spec->expand, 1.8F * 0.9F, &ex);
    const f32 cw = cr[2] - cr[0], ch = cr[3] - cr[1], cx = 0.5F * (cr[0] + cr[2]), cy = 0.5F * (cr[1] + cr[3]);
    f32 hq = 1.9F * CSS_LAT_SY, wq = hq * cw / ch;
    if (wq < 1.75F * CSS_LAT_SX) hq *= 1.75F * CSS_LAT_SX / wq, wq = 1.75F * CSS_LAT_SX;
    f32 xh[12];
    for (s32 k = 0; k < 6; k++) xh[2 * k] = cx + ex.hex[2 * k] / wq * cw, xh[2 * k + 1] = cy + ex.hex[2 * k + 1] / hq * ch;
    const f32 win[4] = { cr[0] - 0.4F * cw, cr[1] - 0.4F * ch, cr[2] + 0.4F * cw, cr[3] + 0.4F * ch };
    const u32 oh = 400, ow = (u32)(400.0F * (win[2] - win[0]) / (win[3] - win[1]) + 0.5F);
    u8 *out = malloc((size_t)ow * oh * 4);
    for (u32 y = 0; y < oh; y++)
        for (u32 x = 0; x < ow; x++) {
            const f32 u = win[0] + (win[2] - win[0]) * ((f32)x + 0.5F) / (f32)ow, v = win[1] + (win[3] - win[1]) * ((f32)y + 0.5F) / (f32)oh;
            u8 *o = out + ((size_t)y * ow + x) * 4;
            o[0] = o[1] = o[2] = 60, o[3] = 255;
            if (u < 0.0F || v < 0.0F || u >= 1.0F || v >= 1.0F) continue;
            const size_t i = (size_t)(v * (f32)W) * W + (size_t)(u * (f32)W);
            const f32 a = (f32)comp[i * 4 + 3] / 255.0F, m = (f32)mask[i] / 255.0F;
            for (int k = 0; k < 3; k++) {
                f32 c = (f32)comp[i * 4 + k] * a + 60.0F * (1.0F - a);
                const f32 tint = k == 1 ? 40.0F : 255.0F;
                c = c * (1.0F - 0.45F * m) + tint * 0.45F * m;
                o[k] = (u8)fminf(c, 255.0F);
            }
        }
    static const u8 red[3] = { 255, 60, 60 }, yel[3] = { 255, 230, 40 };
    const f32 sx = (f32)ow / (win[2] - win[0]), sy = (f32)oh / (win[3] - win[1]);
    for (s32 k = 0; k < 6; k++) {
        const s32 j = (k + 1) % 6;
        if (exp) line_px(out, ow, oh, (xh[2 * k] - win[0]) * sx, (xh[2 * k + 1] - win[1]) * sy, (xh[2 * j] - win[0]) * sx, (xh[2 * j + 1] - win[1]) * sy, yel);
        line_px(out, ow, oh, (hex[2 * k] - win[0]) * sx, (hex[2 * k + 1] - win[1]) * sy, (hex[2 * j] - win[0]) * sx, (hex[2 * j + 1] - win[1]) * sy, red);
    }
    (void)pop;
    write_png(kGameNames[bp->game], bp->fighter, bp->costume, "popout", out, ow, oh);
    free(out), free(comp), free(mask);
}

static void crop_resample(const u8 *src, u32 w, u32 h, const f32 r[4], u8 *out, u32 ow, u32 oh)
{
    for (u32 y = 0; y < oh; y++)
        for (u32 x = 0; x < ow; x++) {
            f32 u = (r[0] + (r[2] - r[0]) * ((f32)x + 0.5F) / (f32)ow) * (f32)w - 0.5F;
            f32 v = (r[1] + (r[3] - r[1]) * ((f32)y + 0.5F) / (f32)oh) * (f32)h - 0.5F;
            s32 x0 = (s32)floorf(u), y0 = (s32)floorf(v);
            f32 fx = u - (f32)x0, fy = v - (f32)y0, acc[4] = { 0, 0, 0, 0 };
            for (int q = 0; q < 4; q++) {
                s32 xs = x0 + (q & 1), ys = y0 + (q >> 1);
                f32 wq = ((q & 1) ? fx : 1.0F - fx) * ((q >> 1) ? fy : 1.0F - fy);
                if (xs < 0 || ys < 0 || xs >= (s32)w || ys >= (s32)h) continue;
                const u8 *p = src + ((size_t)ys * w + (size_t)xs) * 4;
                f32 a = p[3] / 255.0F;
                for (int k = 0; k < 3; k++) acc[k] += p[k] * a * wq;
                acc[3] += a * wq;
            }
            u8 *o = out + ((size_t)y * ow + x) * 4;
            for (int k = 0; k < 3; k++) o[k] = acc[3] > 1e-4F ? (u8)fminf(255.0F, acc[k] / acc[3] + 0.5F) : 0;
            o[3] = (u8)fminf(255.0F, acc[3] * 255.0F + 0.5F);
        }
}

static void dump(const BakePortrait *bp, const BakeSpec *spec, size_t bytes)
{
    const char *g = kGameNames[bp->game], *id = bp->fighter;
    s32 cos = bp->costume;
    u32 w = bp->w, h = bp->h;
    size_t npx = (size_t)w * h;
    u8 *out = malloc(npx * 4), *cell = malloc(160 * 152 * 4);
    f32 cr[4];
    bakeport_cell_rect(bp, spec, cr);
    if (!s_dump_lean) {   // the base render without the grading (research/sm4sh/graphics.md's sheets): the default light, no game grade,
        // the tone linear to 0.99, no outline
        BakeLight l;
        bakeport_light_preset(&l, BAKE_LIGHT_DEFAULT);
        l.sat = 1.0F, l.exposure = 1.0F, l.knee = 0.99F, l.outline = 0.0F;
        bakeport_composite(bp, &l, NULL, out);
        write_png(g, id, cos, "baked_neutral", out, w, h);
    }
    for (s32 p = 0; p < (s_dump_lean ? 0 : BAKE_LIGHT_GAME); p++) {   // (GAME is the app's GPU composite: no CPU picture of its own)
        BakeLight l;
        bakeport_light_preset(&l, p);
        bakeport_light_game(&l, bp->game);
        bakeport_composite(bp, &l, NULL, out);
        char what[32];
        snprintf(what, sizeof what, "baked_%s", kBakeLightNames[p]);
        write_png(g, id, cos, what, out, w, h);
        if (p == BAKE_LIGHT_DEFAULT) {
            crop_resample(out, w, h, cr, cell, 160, 152);
            write_png(g, id, cos, "baked_cell", cell, 160, 152);
            // the framing: the head (yellow), the silhouette (cyan), the cell (magenta)
            u8 *fr = malloc(npx * 4);
            memcpy(fr, out, npx * 4);
            const f32 *rs[3] = { bp->head, bp->body, cr };
            static const u8 kc[3][3] = { { 255, 220, 0 }, { 0, 220, 255 }, { 255, 0, 220 } };
            for (int r = 0; r < 3; r++) {
                s32 x0 = (s32)(rs[r][0] * (f32)w), y0 = (s32)(rs[r][1] * (f32)h), x1 = (s32)(rs[r][2] * (f32)w), y1 = (s32)(rs[r][3] * (f32)h);
                for (s32 y = y0; y <= y1; y++)
                    for (s32 x = x0; x <= x1; x++) {
                        bool e = (x - x0 < 3 || x1 - x < 3 || y - y0 < 3 || y1 - y < 3);
                        if (!e || x < 0 || y < 0 || x >= (s32)w || y >= (s32)h) continue;
                        u8 *q = fr + ((size_t)y * w + (size_t)x) * 4;
                        q[0] = kc[r][0], q[1] = kc[r][1], q[2] = kc[r][2], q[3] = 255;
                    }
            }
            write_png(g, id, cos, "frame", fr, w, h);
            free(fr);
        }
    }
    for (s32 k = 0; k < s_nlooks; k++) {   // --look: the default light under each look file, as the app composites it
        BakeLight l;
        bakeport_light_preset(&l, BAKE_LIGHT_DEFAULT);
        css_look_bake_light(&s_looks[k], &l, bp->game);
        bakeport_composite(bp, &l, NULL, out);
        char what[96];
        snprintf(what, sizeof what, "look_%s", s_look_name[k]);
        write_png(g, id, cos, what, out, w, h);
        crop_resample(out, w, h, cr, cell, 160, 152);
        snprintf(what, sizeof what, "look_%s_cell", s_look_name[k]);
        write_png(g, id, cos, what, cell, 160, 152);
        if (s_look_crops) {   // --look-crops: the cell at 3x and the head, for the light's comparison grids
            u8 *big = malloc((size_t)480 * 456 * 4);
            crop_resample(out, w, h, cr, big, 480, 456);
            snprintf(what, sizeof what, "look_%s_big", s_look_name[k]);
            write_png(g, id, cos, what, big, 480, 456);
            const f32 cx = 0.5F * (bp->head[0] + bp->head[2]), cy = 0.5F * (bp->head[1] + bp->head[3]);
            const f32 hs = 0.75F * fmaxf(fmaxf(bp->head[2] - bp->head[0], bp->head[3] - bp->head[1]), 0.02F);
            const f32 fr[4] = { cx - hs, cy - hs, cx + hs, cy + hs };
            crop_resample(out, w, h, fr, big, 320, 320);
            snprintf(what, sizeof what, "look_%s_face", s_look_name[k]);
            write_png(g, id, cos, what, big, 320, 320);
            free(big);
        }
    }
    if (s_nrules && bp->nreg && cos == 0 && !s_dump_lean) {   // the theme costume: costume 0 recoloured by the rules
        f32 *xf = malloc(sizeof(f32) * SK_XF * (bp->nreg + 1));
        u32 nch = bakeport_transforms(bp, s_rules, s_nrules, xf);
        BakeLight l;
        bakeport_light_preset(&l, BAKE_LIGHT_DEFAULT);
        bakeport_light_game(&l, bp->game);
        bakeport_composite(bp, &l, xf, out);
        write_png(g, id, cos, "theme", out, w, h);
        crop_resample(out, w, h, cr, cell, 160, 152);
        write_png(g, id, cos, "theme_cell", cell, 160, 152);
        bakeport_light_preset(&l, BAKE_LIGHT_WARM);
        bakeport_light_game(&l, bp->game);
        bakeport_composite(bp, &l, xf, out);
        write_png(g, id, cos, "theme_warm", out, w, h);
        printf("    theme: %u of %u regions recoloured\n", nch, bp->nreg);
        free(xf);
    }
    // the layers, side by side: albedo, normal, occlusion, regions (their labels' colours), depth, highlight
    u32 lw = s_dump_lean ? 0 : w / 2, lh = h / 2;
    u8 *strip = calloc((size_t)lw * 6 * lh, 4);
    const SkTaxonomy *t = sk_taxonomy();
    for (u32 y = 0; y < lh; y++)
        for (u32 x = 0; x < lw; x++) {
            size_t i = ((size_t)(y * 2) * w + x * 2) * 4;
            const u8 *A = bp->albedo + i, *N = bp->normal + i, *X = bp->aux + i;
            u8 px[6][4];
            memset(px, 0, sizeof px);
            memcpy(px[0], A, 4);
            for (int k = 0; k < 3; k++) px[1][k] = N[k];
            px[2][0] = px[2][1] = px[2][2] = N[3];
            u8 lab = X[0] && X[0] <= bp->nreg && bp->reg ? bp->reg[X[0]].label : 0;
            if (lab && t) sk_label_rgb(t, lab, px[3]);
            else px[3][0] = px[3][1] = px[3][2] = X[0] ? 255 : 40;
            u32 dz = (u32)X[2] << 8 | X[3];
            px[4][0] = px[4][1] = px[4][2] = dz == BAKE_DEPTH_BG ? 0 : (u8)(255 - (dz >> 8));
            px[5][0] = px[5][1] = px[5][2] = X[1];
            for (int k = 1; k < 6; k++) px[k][3] = A[3];
            for (int k = 0; k < 6; k++) memcpy(strip + ((size_t)y * lw * 6 + (size_t)k * lw + x) * 4, px[k], 4);
        }
    if (lw) write_png(g, id, cos, "layers", strip, lw * 6, lh);
    free(strip);
    // the official art: the render (SSB64 has none) and the select screen's cell
    u32 rid = bp->game == 1 ? UI_IMG_MELEE_RENDER((u32)bp->kind, (u32)cos) : bp->game == 2 ? UI_IMG_BRAWL_RENDER((u32)bp->kind, (u32)cos)
              : bp->game == 3 ? UI_IMG_SM4SH_RENDER((u32)bp->kind, (u32)cos) : bp->game == 4 ? UI_IMG_ULT_RENDER((u32)bp->kind, (u32)cos) : 0;
    u32 cid = bp->game == 0 ? UI_IMG_PORTRAIT((u32)bp->kind) : bp->game == 1 ? UI_IMG_MELEE_PORTRAIT((u32)bp->kind)
              : bp->game == 2 ? UI_IMG_BRAWL_PORTRAIT((u32)bp->kind) : bp->game == 3 ? UI_IMG_SM4SH_ICON((u32)bp->kind, (u32)cos)
                                                                     : UI_IMG_ULT_ICON((u32)bp->kind, (u32)cos);
    RmImage im;
    if (rid && ui_art_load(rid, true, &im, NULL)) {
        write_png(g, id, cos, "official", im.rgba, im.w, im.h);
        rm_image_free(&im);
    }
    if (!s_dump_lean && ui_art_load(cid, true, &im, NULL)) {
        write_png(g, id, cos, "official_cell", im.rgba, im.w, im.h);
        rm_image_free(&im);
    }
    if (s_tsv)
        fprintf(s_tsv, "%s\t%s\t%d\t%.0f\t%zu\t%s\t%s\t%u\n", g, id, (int)cos, (double)bp->bake_ms, bytes,
                bp->head_method == BAKE_HEAD_ZONE ? "zone" : bp->head_method == BAKE_HEAD_RULE ? "rule" : "none", bp->pose, bp->nreg);
    free(out), free(cell);
}

// --- the roster-wide modes: the sheets' cells and the measurements against the official art ------------------------------

// The cell (the default light, the game's grade) and the official cell, for the contact sheets (tools/bakeport/
// contact.py): DIR/cells/<game>_<id>_c<N>_{baked,official}.png.
static void sheet(const BakePortrait *bp, const BakeSpec *spec)
{
    char dir[1024], path[1200];
    snprintf(dir, sizeof dir, "%s/cells", s_out);
    rm_mkdirs(dir);
    size_t npx = (size_t)bp->w * bp->h;
    u8 *out = malloc(npx * 4), *cell = malloc(160 * 152 * 4);
    BakeLight l;
    bakeport_light_preset(&l, BAKE_LIGHT_DEFAULT);
    bakeport_light_game(&l, bp->game);
    bakeport_composite(bp, &l, NULL, out);
    f32 cr[4];
    bakeport_cell_rect(bp, spec, cr);
    crop_resample(out, bp->w, bp->h, cr, cell, 160, 152);
    snprintf(path, sizeof path, "%s/%s_%s_c%d_baked.png", dir, kGameNames[bp->game], bp->fighter, (int)bp->costume);
    rm_write_png(path, cell, 160, 152);
    u32 cid = bp->game == 0 ? UI_IMG_PORTRAIT((u32)bp->kind) : bp->game == 1 ? UI_IMG_MELEE_PORTRAIT((u32)bp->kind)
              : bp->game == 2 ? UI_IMG_BRAWL_PORTRAIT((u32)bp->kind) : bp->game == 3 ? UI_IMG_SM4SH_ICON((u32)bp->kind, (u32)bp->costume)
                                                                     : UI_IMG_ULT_ICON((u32)bp->kind, (u32)bp->costume);
    RmImage im;
    if (bp->costume == 0 && bp->kind < 256 && ui_art_load(cid, true, &im, NULL)) {
        snprintf(path, sizeof path, "%s/%s_%s_c%d_official.png", dir, kGameNames[bp->game], bp->fighter, (int)bp->costume);
        rm_write_png(path, im.rgba, im.w, im.h);
        rm_image_free(&im);
    }
    free(out), free(cell);
}

// OKLab statistics of an image's opaque pixels: mean lightness, mean chroma, the 10th and 90th lightness percentiles.
static bool lab_stats(const u8 *px, u32 w, u32 h, f32 out[4])
{
    u32 hist[101] = { 0 }, n = 0;
    f64 sl = 0.0, sc = 0.0;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        const u8 *p = px + i * 4;
        if (p[3] < 230) continue;
        f32 lab[3];
        sk_srgb8_to_oklab(p, lab);
        f32 L = lab[0] < 0.0F ? 0.0F : lab[0] > 1.0F ? 1.0F : lab[0];
        sl += L, sc += sk_chroma(lab[1], lab[2]), n++;
        hist[(int)(L * 100.0F + 0.5F)]++;
    }
    if (n < 500) return false;
    out[0] = (f32)(sl / n), out[1] = (f32)(sc / n);
    u32 acc = 0;
    out[2] = out[3] = -1.0F;
    for (int k = 0; k <= 100; k++) {
        acc += hist[k];
        if (out[2] < 0.0F && acc >= n / 10) out[2] = (f32)k / 100.0F;
        if (out[3] < 0.0F && acc >= n - n / 10) out[3] = (f32)k / 100.0F;
    }
    return true;
}

// The composite under the default light and the game's grade against the official render (Melee to Ultimate): a TSV
// row per costume 0 (tools/bakeport/calibrate.py: the residual factors over bakeport_light_game's table).
static FILE *s_measure;
static void measure(const BakePortrait *bp)
{
    if (bp->costume != 0 || bp->game < 1 || bp->kind > 255) return;
    u32 rid = bp->game == 1 ? UI_IMG_MELEE_RENDER((u32)bp->kind, 0u) : bp->game == 2 ? UI_IMG_BRAWL_RENDER((u32)bp->kind, 0u)
              : bp->game == 3 ? UI_IMG_SM4SH_RENDER((u32)bp->kind, 0u) : UI_IMG_ULT_RENDER((u32)bp->kind, 0u);
    RmImage im;
    if (!ui_art_load(rid, true, &im, NULL)) return;
    size_t npx = (size_t)bp->w * bp->h;
    u8 *out = malloc(npx * 4);
    BakeLight l;
    bakeport_light_preset(&l, BAKE_LIGHT_DEFAULT);
    bakeport_light_game(&l, bp->game);
    bakeport_composite(bp, &l, NULL, out);
    f32 a[4], b[4];
    if (lab_stats(out, bp->w, bp->h, a) && lab_stats(im.rgba, im.w, im.h, b))
        fprintf(s_measure, "%s\t%s\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\t%.4f\n", kGameNames[bp->game], bp->fighter, (double)a[0], (double)a[1],
                (double)a[2], (double)a[3], (double)b[0], (double)b[1], (double)b[2], (double)b[3]);
    rm_image_free(&im);
    free(out);
}

// --- main -------------------------------------------------------------------------------------------------------------

typedef struct Job { s32 game, entry, costume; bool cell; } Job;   // cell: the grid cell's own bake (bakeport.h bake_spec_cell)

static bool listed(const char *list, const char *id)
{
    if (!list || !strcmp(list, "all")) return true;
    size_t n = strlen(id);
    for (const char *p = list; (p = strstr(p, id)); p += n)
        if ((p == list || p[-1] == ',') && (p[n] == 0 || p[n] == ',')) return true;
    return false;
}

static const char *entry_id(s32 r)
{
    const SessionFighter *f = &s_content.roster[r];
    if (f->fighter >= 0 && f->fighter < s_manifest.count) return s_manifest.f[f->fighter].id;
    return NULL;
}

// The user's library list copied (the library rewrites its list as jobs finish: never the user's own).
static s32 s_shard_k, s_shard_n = 1;   // --shard K/N: this process bakes every Nth fighter from the Kth (--jobs' children)
static bool library_copy(const char *src, char *dst, size_t n)
{
    if (s_shard_n > 1) snprintf(dst, n, "%s/portraitbake_library_%d.txt", s_out ? s_out : ".", (int)s_shard_k);   // (one each: the library rewrites it)
    else snprintf(dst, n, "%s/portraitbake_library.txt", s_out ? s_out : ".");
    size_t len = 0;
    void *b = SDL_LoadFile(src, &len);
    if (!b) return false;
    bool ok = SDL_SaveFile(dst, b, len);
    SDL_free(b);
    return ok;
}

// --- --relative (bakeport.h "the relative-scale bakes") ----------------------------------------------------------------

// A fighter's model scale in its game's matches, from the sim's own character data (its game's loader, as a match loads
// it): Brawl attribute 0xB4, Smash 4's and Ultimate's fighter_param "scale" (the root's scale: sm4sh_skel.c, ult_skel.c).
// 0: not loaded (the caller says so and takes 1).
static f32 sim_model_scale(s32 game, s32 kind)
{
    MatchKey key;
    memset(&key, 0, sizeof key);
    for (s32 i = 0; i < MATCH_KEY_CHARS; i++) key.kinds[i] = -1;
    key.nchars = 1, key.games[0] = game + 1, key.kinds[0] = kind;
    MatchAssets *a = calloc(1, sizeof *a);
    match_assets_init(a);
    char err[256] = "";
    f32 s = 0.0F;
    s32 id = -1;
    asset_key_lock(&key);   // (the game's loader state, as assetcache builds a match)
    switch (game) {
    case MGAME_BRAWL:
        if (!brawl_match_begin(a, err, sizeof err)) {
            for (s32 f = 0; f < BRAWL_NFIGHTERS && id < 0; f++)
                if (kBrawlFighters[f].kind == kind) id = brawl_match_add_char(a, kBrawlFighters[f].name);
            brawl_match_end(a);
            if (id >= 0) s = ((const BrawlChar *)a->chars[id])->model_scale;
        }
        break;
    case MGAME_SM4SH:
        if (!sm4sh_match_begin(a, err, sizeof err)) {
            id = sm4sh_kind_name(kind) ? sm4sh_match_add_char(a, sm4sh_kind_name(kind)) : -1;
            sm4sh_match_end(a);
            const Sm4shChar *c = id >= 0 ? (const Sm4shChar *)a->chars[id] : NULL;
            if (c && SM4SH_FP_SIZE < c->nfp) s = c->fp[SM4SH_FP_SIZE];
        }
        break;
    case MGAME_ULTIMATE:
        if (!ult_match_begin(a, err, sizeof err)) {
            id = ult_kind_name(kind) ? ult_match_add_char(a, ult_kind_name(kind)) : -1;
            ult_match_end(a);
            const UltChar *c = id >= 0 ? (const UltChar *)a->chars[id] : NULL;
            const u64 h = ult_hash40("scale");
            for (u32 i = 0; c && i < c->nfp; i++)
                if (c->fp[i].hash == h) s = c->fp[i].value;
        }
        break;
    default: break;
    }
    asset_key_unlock(&key);
    if (s <= 0.0F) fprintf(stderr, "portraitbake: %s kind %d: no match scale from the sim (%s); 1 taken\n", kGameNames[game], (int)kind, err[0] ? err : "not loaded");
    match_assets_free(a);
    free(a);
    return s;
}

// The rel pose (bake_spec_rel: the wait at 0) or, where the fighter has none, the first of these it has (each its frame 0).
// Melee's in-game idle is its action Wait1 ("wait" names its select screen's wait there): first.
static const char *const kRelFallback[] = { "wait1", "wait", "win1_wait", "selected" };

// bake_one in the rel pose, falling back down kRelFallback (*used: the motion that was posed).
static bool rel_bake(Models *m, s32 g, const char *id, s32 kind, s32 cos, const BakeSpec *spec, BakePortrait *bp, char *why, size_t whyn,
                     const char **used)
{
    BakeSpec r = bake_spec_rel(spec);
    for (s32 i = g == MGAME_MELEE ? 0 : 1; i < SM_ARRAY_COUNT(kRelFallback); i++) {
        snprintf(r.motion, sizeof r.motion, "%s", kRelFallback[i]);
        char w2[256] = "";
        if (bake_one(m, g, id, kind, cos, &r, bp, w2, sizeof w2)) {
            *used = kRelFallback[i];
            return true;
        }
        snprintf(why, whyn, "%s: %s", kRelFallback[i], w2);
        if (!strstr(w2, "no pose") && !strstr(w2, "no motion") && !strstr(w2, "nothing drawn")) return false;
    }
    return false;
}

struct RelFighter {
    s32 game, entry;
    f32 mn[3], mx[3];   // the posed extent, posed units
    f32 k;              // canonical match units per posed unit
    bool ok;
};
typedef struct RelFighter RelFighter;
typedef struct RelBounds { f32 mn[3], mx[3], k; char motion[16]; } RelBounds;   // the first pass's cache record

static SmCacheKey rel_side_key(const SmCacheKey *k, const char *kind) { SmCacheKey r = *k; r.kind = kind; return r; }

// --rel-png: the rel bake lit by --rel-light, as a transparent PNG, and its manifest entry.
static FILE *s_rel_man;
static bool rel_light_load(BakeLight *l, const char *path)
{
    FILE *fp = fopen(path, "r");
    if (!fp) return false;
    char line[256], key[64];
    while (fgets(line, sizeof line, fp)) {
        f32 v[3] = { 0, 0, 0 };
        s32 n = sscanf(line, "%63s %f %f %f", key, &v[0], &v[1], &v[2]);
        if (n < 2 || key[0] == '#') continue;
        f32 *dst3 = !strcmp(key, "key_dir") ? l->key_dir : !strcmp(key, "key_col") ? l->key_col : !strcmp(key, "fill_dir") ? l->fill_dir
                  : !strcmp(key, "fill_col") ? l->fill_col : !strcmp(key, "sky") ? l->sky : !strcmp(key, "ground") ? l->ground
                  : !strcmp(key, "rim_col") ? l->rim_col : !strcmp(key, "rim_dir") ? l->rim_dir : NULL;
        if (dst3) {
            for (s32 i = 0; i < (n - 1 < 3 ? n - 1 : 3); i++) dst3[i] = v[i];
        } else {
            f32 *sc = !strcmp(key, "rim_power") ? &l->rim_power : !strcmp(key, "wrap") ? &l->wrap : !strcmp(key, "ao") ? &l->ao
                    : !strcmp(key, "spec") ? &l->spec : !strcmp(key, "exposure") ? &l->exposure : !strcmp(key, "sat") ? &l->sat
                    : !strcmp(key, "knee") ? &l->knee : !strcmp(key, "outline") ? &l->outline : NULL;
            if (sc) *sc = v[0];
        }
    }
    fclose(fp);
    f32 kl = sqrtf(l->key_dir[0] * l->key_dir[0] + l->key_dir[1] * l->key_dir[1] + l->key_dir[2] * l->key_dir[2]);
    f32 fl = sqrtf(l->fill_dir[0] * l->fill_dir[0] + l->fill_dir[1] * l->fill_dir[1] + l->fill_dir[2] * l->fill_dir[2]);
    f32 rl = sqrtf(l->rim_dir[0] * l->rim_dir[0] + l->rim_dir[1] * l->rim_dir[1]);
    for (int i = 0; i < 3; i++) l->key_dir[i] /= kl > 0.0F ? kl : 1.0F, l->fill_dir[i] /= fl > 0.0F ? fl : 1.0F;
    for (int i = 0; i < 2; i++) l->rim_dir[i] /= rl > 0.0F ? rl : 1.0F;
    return true;
}

static void rel_emit(const BakePortrait *bp, const char *id, const RelFighter *rf)
{
    BakeLight l;
    bakeport_light_preset(&l, BAKE_LIGHT_DEFAULT);
    if (s_rel_light) rel_light_load(&l, s_rel_light);
    bakeport_light_game(&l, bp->game);
    u8 *out = malloc((size_t)bp->w * bp->h * 4);
    bakeport_composite(bp, &l, NULL, out);
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.png", s_rel_png, id);
    rm_write_png(path, out, bp->w, bp->h);
    s32 y0 = -1, y1 = -1, x0 = (s32)bp->w, x1 = -1;
    for (u32 y = 0; y < bp->h; y++)
        for (u32 x = 0; x < bp->w; x++)
            if (out[((size_t)y * bp->w + x) * 4 + 3] > 8) {
                if (y0 < 0) y0 = (s32)y;
                y1 = (s32)y;
                x0 = (s32)x < x0 ? (s32)x : x0, x1 = (s32)x > x1 ? (s32)x : x1;
            }
    free(out);
    // the model's origin (its feet) through the bake's own camera: column-major view and projection
    f32 e[4] = { bp->view[12], bp->view[13], bp->view[14], 1.0F }, c[4];
    for (int r = 0; r < 4; r++) c[r] = bp->proj[r] * e[0] + bp->proj[4 + r] * e[1] + bp->proj[8 + r] * e[2] + bp->proj[12 + r] * e[3];
    f32 fx = (c[0] / c[3] * 0.5F + 0.5F) * (f32)bp->w, fy = (1.0F - (c[1] / c[3] * 0.5F + 0.5F)) * (f32)bp->h;
    if (s_rel_man)
        fprintf(s_rel_man, "[%s]\nfile = \"%s.png\"\nwidth = %u\nheight = %u\nbbox_px = [%d, %d, %d, %d]\nheight_px = %d\nfoot_px = [%.1f, %.1f]\n"
                           "canonical_height = %.4f\ncanonical_width = %.4f\npx_per_unit = %.4f\n\n",
                id, id, bp->w, bp->h, x0, y0, x1, y1, y1 - y0 + 1, (double)fx, (double)fy, (double)(rf->mx[1] * rf->k), (double)((rf->mx[0] - rf->mn[0]) * rf->k),
                (double)BAKE_REL_RES / (2.0 * (double)s_rel_hv));
    if (s_rel_man) fflush(s_rel_man);
}

// portraitbake --relative: every listed fighter measured in the rel pose (its extent in canonical match units: the
// match scale x its game's unit_scale), the roster's biggest framing the one camera, then each fighter's costumes baked
// through it into "bakeport_rel". Returns the failures.
static s32 relative_main(Models *m, const Job *jobs, s32 njobs)
{
    RelFighter *rf = calloc((size_t)njobs, sizeof *rf);
    s32 nf = 0, nfail = 0;
    const f64 t0 = now_ms();
    f64 measure_load_ms = 0.0;
    s32 nmeasured = 0;
    // pass 1: the extents (kept in the cache beside the bakes: a run after the first loads no fighter twice)
    for (s32 j = 0; j < njobs; j++) {
        if (nf && rf[nf - 1].game == jobs[j].game && rf[nf - 1].entry == jobs[j].entry) continue;
        RelFighter *r = &rf[nf++];
        r->game = jobs[j].game, r->entry = jobs[j].entry;
        const SessionFighter *f = &s_content.roster[r->entry];
        const char *id = entry_id(r->entry);
        BakeSpec spec = bake_spec_resolve(&s_specs, r->game, id, 0);
        if (s_yaw_set) spec.yaw = s_yaw;
        char item[96];
        SmCacheKey key = { 0 };
        if (!bakeport_rel_key(r->game, f->kind, 0, &spec, item, sizeof item, &key)) {
            printf("measure %s %s: skipped: %s\n", kGameNames[r->game], id, kNoKey);
            continue;
        }
        const SmCacheKey bk = rel_side_key(&key, "bakeport_rel_bounds");
        u8 *bytes = NULL;
        size_t len = 0;
        if (!s_rebuild && sm_cache_get(&bk, &bytes, &len) && len == sizeof(RelBounds)) {
            RelBounds rb;
            memcpy(&rb, bytes, sizeof rb);
            memcpy(r->mn, rb.mn, sizeof r->mn), memcpy(r->mx, rb.mx, sizeof r->mx), r->k = rb.k, r->ok = true;
            free(bytes);
            continue;
        }
        free(bytes);
        BakePortrait bp;
        char why[256] = "";
        const char *used = "";
        s_rel_measure = true, s_rel_posed = 0.0F;
        const f64 tm = now_ms();
        const bool ok = rel_bake(m, r->game, id, f->kind, 0, &spec, &bp, why, sizeof why, &used);
        s_rel_measure = false;
        if (!ok) {
            printf("measure %s %s: FAILED: %s\n", kGameNames[r->game], id, why);
            models_bake_forget(m, r->game, f->kind);
            continue;
        }
        f32 ms = s_rel_posed > 0.0F ? s_rel_posed : sim_model_scale(r->game, f->kind);
        if (ms <= 0.0F) ms = 1.0F;
        r->k = ms * (r->game == MGAME_SSB64 ? 1.0F / 30.0F : 1.0F);   // (GameModule.unit_scale: SSB64 1/30, the rest 1)
        memcpy(r->mn, s_rel_mn, sizeof r->mn), memcpy(r->mx, s_rel_mx, sizeof r->mx);
        r->ok = true;
        measure_load_ms += now_ms() - tm, nmeasured++;
        RelBounds rb;
        memset(&rb, 0, sizeof rb);
        memcpy(rb.mn, r->mn, sizeof rb.mn), memcpy(rb.mx, r->mx, sizeof rb.mx), rb.k = r->k;
        snprintf(rb.motion, sizeof rb.motion, "%s", used);
        sm_cache_put(&bk, &rb, sizeof rb);
        printf("measure %s %s (%s@0): height %.2f, width %.2f, feet %.2f (canonical units; x%.4f), %.0f ms\n", kGameNames[r->game], id, used,
               (double)(r->mx[1] * r->k), (double)((r->mx[0] - r->mn[0]) * r->k), (double)(r->mn[1] * r->k), (double)r->k, now_ms() - tm);
        fflush(stdout);
        models_bake_forget(m, r->game, f->kind);
    }
    // the camera: the biggest fighter (its top above the ground) fills BAKE_REL_FILL of the frame
    f32 hmax = 0.0F;
    s32 big = -1;
    for (s32 i = 0; i < nf; i++)
        if (rf[i].ok && rf[i].mx[1] * rf[i].k > hmax) hmax = rf[i].mx[1] * rf[i].k, big = i;
    if (big < 0) {
        free(rf);
        fprintf(stderr, "portraitbake --relative: nothing measured\n");
        return 1;
    }
    s_rel_hv = hmax / (2.0F * BAKE_REL_FILL);
    printf("relative: the biggest is %s %s, %.2f units tall: the frame is %.2f units at the fighters' plane (%.1f px per unit at %u), fov %.0f, "
           "the camera %.2f units away; %d measured in %.1f s (%.0f ms each)\n",
           kGameNames[rf[big].game], entry_id(rf[big].entry), (double)hmax, (double)(2.0F * s_rel_hv), (double)BAKE_REL_RES / (2.0 * s_rel_hv),
           BAKE_REL_RES, (double)BAKE_REL_FOV, (double)(s_rel_hv / tanf(BAKE_REL_FOV * 0.5F * 3.14159265F / 180.0F)), (int)nmeasured,
           (now_ms() - t0) / 1000.0, nmeasured ? measure_load_ms / nmeasured : 0.0);
    for (s32 i = 0; i < nf; i++)   // (the frame is square: a fighter wider than it is cut at its sides)
        if (rf[i].ok && 0.5F * (rf[i].mx[0] - rf[i].mn[0]) * rf[i].k > 0.97F * s_rel_hv)
            printf("relative: %s %s is %.2f units wide: cut at the frame's sides\n", kGameNames[rf[i].game], entry_id(rf[i].entry),
                   (double)((rf[i].mx[0] - rf[i].mn[0]) * rf[i].k));
    // the camera the cached bakes were made with: another (the roster's biggest changed) bakes them all again
    {
        SmCacheKey ck = { "ui", "bakeport_rel_camera", s_yaw_set ? "roster_yaw" : "roster", 0x52454C43414Dull + (s_yaw_set ? (u64)(s32)s_yaw : 0u), 1u };
        u8 *bytes = NULL;
        size_t len = 0;
        f32 had = 0.0F;
        if (sm_cache_get(&ck, &bytes, &len) && len == sizeof had) memcpy(&had, bytes, sizeof had);
        free(bytes);
        if (fabsf(had - s_rel_hv) > 1e-4F * s_rel_hv) {
            if (had > 0.0F) printf("relative: the camera changed (%.3f -> %.3f): every rel bake again\n", (double)had, (double)s_rel_hv);
            s_rebuild = true;
            sm_cache_put(&ck, &s_rel_hv, sizeof s_rel_hv);
        }
    }
    // pass 2: the bakes
    s32 nbaked = 0, ncached = 0;
    f64 load_ms = 0.0, render_ms = 0.0;
    const f64 t1 = now_ms();
    for (s32 j = 0, fi = -1; j < njobs; j++) {
        const Job *jb = &jobs[j];
        if (fi < 0 || rf[fi].game != jb->game || rf[fi].entry != jb->entry) {
            if (fi >= 0) models_bake_forget(m, rf[fi].game, s_content.roster[rf[fi].entry].kind);
            fi++;
            while (fi < nf && (rf[fi].game != jb->game || rf[fi].entry != jb->entry)) fi++;
        }
        if (fi >= nf || !rf[fi].ok) continue;
        const SessionFighter *f = &s_content.roster[jb->entry];
        const char *id = entry_id(jb->entry);
        BakeSpec spec = bake_spec_resolve(&s_specs, jb->game, id, jb->costume);
        if (s_yaw_set) spec.yaw = s_yaw;
        char item[96];
        SmCacheKey key = { 0 };
        if (!bakeport_rel_key(jb->game, f->kind, jb->costume, &spec, item, sizeof item, &key)) {
            printf("%s %s c%d: skipped: %s\n", kGameNames[jb->game], id, (int)jb->costume, kNoKey);
            continue;
        }
        size_t len = 0;
        if (!s_rebuild && sm_cache_has(&key, &len)) {
            ncached++;
            if (s_rel_png) {
                u8 *bytes = NULL;
                BakePortrait cb;
                if (sm_cache_get(&key, &bytes, &len) && bakeport_read(&cb, bytes, len)) {
                    rel_emit(&cb, id, &rf[fi]);
                    bakeport_free(&cb);
                }
                free(bytes);
            }
            continue;
        }
        s_rel = true, s_rel_k = rf[fi].k;
        BakePortrait bp;
        char why[256] = "";
        const char *used = "";
        const bool ok = rel_bake(m, jb->game, id, f->kind, jb->costume, &spec, &bp, why, sizeof why, &used);
        s_rel = false;
        if (!ok) {
            nfail++;
            printf("[%d/%d] %s %s c%d: FAILED: %s\n", (int)j + 1, (int)njobs, kGameNames[jb->game], id, (int)jb->costume, why);
            continue;
        }
        SmWriter w = { 0 };
        bakeport_write(&bp, &w);
        sm_cache_put_sole(&key, w.buf, w.len, NULL);
        nbaked++;
        load_ms += s_load_ms, render_ms += bp.bake_ms - s_load_ms;
        printf("[%d/%d] %s %s c%d (%s@0): load %.0f ms, render %.0f ms, %.0f KB, body %.3f..%.3f x %.3f..%.3f\n", (int)j + 1, (int)njobs, kGameNames[jb->game], id,
               (int)jb->costume, used, (double)s_load_ms, (double)(bp.bake_ms - s_load_ms), (double)w.len / 1024.0, (double)bp.body[0], (double)bp.body[2],
               (double)bp.body[1], (double)bp.body[3]);
        fflush(stdout);
        free(w.buf);
        if (s_rel_png) rel_emit(&bp, id, &rf[fi]);
        if (s_dump) {
            BakeLight l;
            bakeport_light_preset(&l, BAKE_LIGHT_DEFAULT);
            bakeport_light_game(&l, bp.game);
            u8 *out = malloc((size_t)bp.w * bp.h * 4);
            bakeport_composite(&bp, &l, NULL, out);
            write_png(kGameNames[bp.game], bp.fighter, bp.costume, "rel", out, bp.w, bp.h);
            free(out);
        }
        bakeport_free(&bp);
    }
    printf("portraitbake --relative: %d fighters, %d baked, %d up to date, %d failed in %.1f s; per bake %.0f ms loading the model, %.0f ms rendering\n",
           (int)nf, (int)nbaked, (int)ncached, (int)nfail, (now_ms() - t1) / 1000.0, nbaked ? load_ms / nbaked : 0.0, nbaked ? render_ms / nbaked : 0.0);
    free(rf);
    return nfail;
}

// --- the batch's bookkeeping, and its writes beside the next bake ------------------------------------------------------
// A new bake's encoding (bakeport_write: the layers deflated) and its cache write run on a thread while the next job is
// drawn; its progress line and summary row wait for it (in job order, as before). Only a bake nothing else reads
// afterwards (no --dump, --sheets, --measure, --popout-*) goes that way.
static s32 s_nbaked;
static f64 s_total_ms, s_t_start;
static size_t s_total_bytes, s_all_bytes;
static FILE *s_sum;
static void report(s32 j, s32 njobs, bool all, bool have, s32 g, const char *id, s32 cos, const BakePortrait *bp, size_t len,
                   const char *status, const char *note)
{
    s_all_bytes += len;
    f64 el = (now_ms() - s_t_start) / 1000.0, eta = j + 1 < njobs ? el / (j + 1) * (njobs - j - 1) : 0.0;
    if (!have)
        printf("[%d/%d] %s %s c%d: baked in %.0f ms, %.0f KB, head %s, %u regions (%s)%s%s  [%.0f s, eta %.0f s]\n", (int)j + 1, (int)njobs,
               kGameNames[g], id, (int)cos, (double)bp->bake_ms, (double)len / 1024.0,
               bp->head_method == BAKE_HEAD_ZONE ? "zone" : bp->head_method == BAKE_HEAD_RULE ? "rule" : "none", bp->nreg, bp->pose, note[0] ? ", " : "",
               note, el, eta);
    else if (!all || (j + 1) % 100 == 0 || j + 1 == njobs)
        printf("[%d/%d] %s %s c%d: up to date (%.0f KB)  [%.0f s, eta %.0f s]\n", (int)j + 1, (int)njobs, kGameNames[g], id, (int)cos, (double)len / 1024.0,
               el, eta);
    fflush(stdout);
    if (s_sum)
        fprintf(s_sum, "%s\t%s\t%d\t%s\t%.0f\t%zu\t%s\t%s\t%u\t%s\n", kGameNames[g], id, (int)cos, status, have ? 0.0 : (double)bp->bake_ms, len,
                !bp->w ? "" : bp->head_method == BAKE_HEAD_ZONE ? "zone" : bp->head_method == BAKE_HEAD_RULE ? "rule" : "none", bp->pose, bp->nreg, note);
}

typedef struct Pend {
    bool on;
    SDL_Thread *t;
    BakePortrait bp;
    SmCacheKey key;
    char item[96], note[192];
    bool keyed;
    size_t len;
    s32 j, njobs, g, cos;
    bool all;
    const char *id;
} Pend;
#define PEND_MAX 4
static Pend s_pend[PEND_MAX];
static s32 s_pend_head, s_pend_n;
static void bake_store(BakePortrait *bp, bool keyed, const SmCacheKey *key, size_t *len)
{
    SmWriter w = { 0 };
    bakeport_write(bp, &w);
    *len = w.len;
    if (keyed) sm_cache_put_sole(key, w.buf, w.len, NULL);   // (the copy it replaces, made under older inputs or format, goes)
    free(w.buf);
}
static int pend_entry(void *u)
{
    Pend *p = u;
    bake_store(&p->bp, p->keyed, &p->key, &p->len);
    return 0;
}
static void pend_finish_one(void)   // the oldest: waited for, counted, reported
{
    Pend *p = &s_pend[s_pend_head];
    if (p->t) SDL_WaitThread(p->t, NULL);
    else pend_entry(p);
    s_nbaked++;
    s_total_ms += p->bp.bake_ms;
    s_total_bytes += p->len;
    report(p->j, p->njobs, p->all, false, p->g, p->id, p->cos, &p->bp, p->len, "baked", p->note);
    bakeport_free(&p->bp);
    memset(p, 0, sizeof *p);
    s_pend_head = (s_pend_head + 1) % PEND_MAX, s_pend_n--;
}
static void pend_flush(void)
{
    while (s_pend_n) pend_finish_one();
}
static void pend_push(BakePortrait *bp, bool keyed, const SmCacheKey *key, s32 j, s32 njobs, bool all, s32 g, const char *id, s32 cos, const char *note)
{
    if (s_pend_n == PEND_MAX) pend_finish_one();
    Pend *p = &s_pend[(s_pend_head + s_pend_n) % PEND_MAX];
    s_pend_n++;
    memset(p, 0, sizeof *p);
    p->on = true, p->bp = *bp, p->keyed = keyed, p->key = *key;
    snprintf(p->item, sizeof p->item, "%s", key->item ? key->item : "");
    p->key.item = p->item;
    snprintf(p->note, sizeof p->note, "%s", note);
    p->j = j, p->njobs = njobs, p->all = all, p->g = g, p->id = id, p->cos = cos;
    memset(bp, 0, sizeof *bp);
    p->t = SDL_CreateThread(pend_entry, "bakewrite", p);   // (none to be had: written when it's reported)
}

// --nice: the whole process at a low priority (the app's background bakes, gameprep.h): the player's match and menus first.
static void lower_priority(void)
{
#ifdef _WIN32
    SetPriorityClass(GetCurrentProcess(), 0x4000u);   // BELOW_NORMAL_PRIORITY_CLASS
#else
    if (setpriority(PRIO_PROCESS, 0, 10) != 0) perror("portraitbake: --nice");
#endif
}

// --progset: the shader job's scan (progset.h). No bake: every job's fighter and costume, then every content stage of each game, is
// loaded as a match loads it (models_request_*) and its uploads' records (mesh_programs_observe) kept as the game's "scan" entry in
// the import cache, which the app's shader job builds ahead. One game's entry is written when its last model is in.
static Progset s_ps[5];
static bool s_progset, s_progset_stages = true;
static void ps_observe(void *user, u32 tag, const MeshProgRec *r)
{
    s32 *cur = user, g = ps_tag_game(tag);
    if (g < 0 || g > 4) g = *cur;   // (untagged: the game being scanned's own, shared by its matches)
    if (g < 0 || g > 4) return;
    progset_add(&s_ps[g], r, ps_tag_cls(tag), tag ? ps_tag_kind(tag) : -1, tag ? ps_tag_costume(tag) : -1);
}

static bool ps_wait(Models *m, s32 (*ask)(Models *, const void *), const void *what)
{
    models_frame(m, &s_view);   // (each model is a frame: the earlier ones make room)
    for (f32 t0 = now_ms(); now_ms() - t0 < 30000.0F;) {   // (a model still loading after 30 s is counted as failed)
        s32 r = ask(m, what);
        if (r) return r > 0;
        SDL_Delay(1);
        pump(m);
    }
    return false;
}
typedef struct PsAsk { s32 game, kind, costume, si; } PsAsk;
static s32 ps_ask_fighter(Models *m, const void *u) { const PsAsk *a = u; return models_request_fighter(m, a->game, a->kind, a->costume); }
static s32 ps_ask_stage(Models *m, const void *u) { const PsAsk *a = u; return models_request_stage(m, &s_content, a->si); }

static s32 progset_main(Models *m, const Job *jobs, s32 njobs, u32 games, bool stages)
{
    s32 cur = -1, nfail = 0;
    mesh_programs_observe(ps_observe, &cur);
    models_set_budget(m, (size_t)1536 << 20, false);   // (the scan's models go as it moves on)
    for (s32 g = 0; g < 5; g++) {
        if (!(games & (1u << g))) continue;
        cur = g;
        progset_init(&s_ps[g], g);
        const f64 t0 = now_ms();
        s32 nf = 0, ns = 0, bad = 0;
        for (s32 j = 0; j < njobs; j++) {
            const Job *jb = &jobs[j];
            if (jb->game != g || jb->cell) continue;
            const s32 kind = s_content.roster[jb->entry].kind;
            const u32 ot = mesh_programs_tag(PS_TAG(g, ps_fighter_cls(jb->costume), kind, jb->costume));
            PsAsk a = { g, kind, jb->costume, -1 };
            if (!ps_wait(m, ps_ask_fighter, &a)) bad++, printf("progset: %s %s c%d: no model\n", kGameNames[g], entry_id(jb->entry), (int)jb->costume);
            mesh_programs_tag(ot);
            nf++;
            if (nf % 50 == 0) printf("progset: %s: %d costumes, %u records, %u programs  [%.0f s]\n", kGameNames[g], (int)nf, s_ps[g].n,
                                     progset_programs(&s_ps[g]), (now_ms() - t0) / 1000.0), fflush(stdout);
            if (j + 1 == njobs || jobs[j + 1].entry != jb->entry) models_bake_forget(m, g, kind);
        }
        for (s32 si = 0; stages && si < s_content.nstages; si++) {
            const SessionStage *st = &s_content.stages[si];
            if (st->game != g || !st->ok) continue;
            const u32 ot = mesh_programs_tag(PS_TAG(g, progset_stage_class(g, st->label), si, -1));
            PsAsk a = { g, -1, -1, si };
            if (ns) models_bake_forget_stages(m);
            if (!ps_wait(m, ps_ask_stage, &a)) bad++, printf("progset: %s stage %s: no model\n", kGameNames[g], st->label);
            mesh_programs_tag(ot);
            ns++;
        }
        u32 bycls[PS_CLASSES] = { 0 };
        for (u32 i = 0; i < s_ps[g].n; i++) bycls[s_ps[g].e[i].cls]++;
        const bool saved = progset_save(&s_ps[g], "scan");
        printf("progset: %s: %d costumes, %d stages (%d failed): %u records, %u programs (shared %u, default costumes %u, competitive stages "
               "%u, other costumes %u, other stages %u records) in %.0f s%s\n",
               kGameNames[g], (int)nf, (int)ns, (int)bad, s_ps[g].n, progset_programs(&s_ps[g]), bycls[PS_SHARED], bycls[PS_FIGHTER0],
               bycls[PS_STAGE1], bycls[PS_FIGHTER], bycls[PS_STAGE], (now_ms() - t0) / 1000.0, saved ? "" : " (NOT SAVED)");
        fflush(stdout);
        nfail += bad;
        progset_free(&s_ps[g]);
        cur = -1;
    }
    mesh_programs_observe(NULL, NULL);
    return nfail;
}

// --jobs N (default 4 for a whole roster, --all or --fighters all; else 1): the batch split over N processes of this tool (each its own GL context and models: the drawing and the reads
// back are one thread's in a process), every Nth fighter to each (a fighter's costumes in one process, its model loaded
// once), with --shard K/N. The bakes are each process's alone, so they're the ones one process makes. --summary: each
// child's rows (FILE.K) joined into FILE afterwards. Not with --relative, --motions, --theme-props or the sheets' outputs.
static int jobs_main(int argc, char **argv, s32 jobs, const char *summary)
{
    const f64 t0 = now_ms();
    SDL_Process *proc[64];
    char shard[64][32], sum[64][1100], thr[16];
    const char **av = malloc(sizeof *av * (size_t)(argc + 8));
    s32 started = 0;
    for (s32 k = 0; k < jobs; k++) {
        s32 n = 0;
        for (int i = 0; i < argc; i++) {
            if (!strcmp(argv[i], "--jobs") && i + 1 < argc) { i++; continue; }
            if (!strcmp(argv[i], "--summary") && i + 1 < argc) { i++; continue; }
            av[n++] = argv[i];
        }
        snprintf(shard[k], sizeof shard[k], "%d/%d", (int)k, (int)jobs);
        av[n++] = "--shard", av[n++] = shard[k];
        if (s_threads <= 0) {   // (the cores shared out: each process's loops on its share)
            const s32 nt = (SDL_GetNumLogicalCPUCores() + jobs - 1) / jobs;
            snprintf(thr, sizeof thr, "%d", (int)(nt < 2 ? 2 : nt));
            av[n++] = "--threads", av[n++] = thr;
        }
        if (summary) {
            snprintf(sum[k], sizeof sum[k], "%s.%d", summary, (int)k);
            av[n++] = "--summary", av[n++] = sum[k];
        }
        av[n] = NULL;
        proc[k] = SDL_CreateProcess(av, false);   // (its output this one's)
        if (!proc[k]) {
            fprintf(stderr, "portraitbake: --jobs: %s\n", SDL_GetError());
            break;
        }
        started++;
    }
    free(av);
    int rc = started == jobs ? 0 : 1;
    for (s32 k = 0; k < started; k++) {
        int st = 0;
        SDL_WaitProcess(proc[k], true, &st);
        SDL_DestroyProcess(proc[k]);
        if (st) rc = 1;
    }
    if (summary) {   // the children's rows in one file, the header once
        FILE *o = fopen(summary, "w");
        for (s32 k = 0; o && k < started; k++) {
            FILE *f = fopen(sum[k], "r");
            char line[4096];
            for (s32 ln = 0; f && fgets(line, sizeof line, f); ln++)
                if (ln > 0 || k == 0) fputs(line, o);
            if (f) fclose(f), remove(sum[k]);
        }
        if (o) fclose(o);
    }
    printf("portraitbake: %d processes done in %.0f s%s\n", (int)started, (now_ms() - t0) / 1000.0, rc ? " (some bakes failed: see above)" : "");
    return rc;
}

int main(int argc, char **argv)
{
    GameDataPaths paths;
    memset(&paths, 0, sizeof paths);
    const char *games_arg = "ssb64,melee,brawl,sm4sh,ultimate", *fighters_arg = "mario,kirby,bowser,cloud", *costumes_arg = NULL;
    const char *library_arg = NULL, *measure_arg = NULL, *summary_arg = NULL;
    bool all = false, sheets = false, no_fx = false;
    s32 limit = -1;
    char spec_path[1024];
    // (data/ as the app finds it, sm_path.h: beside the exe in a package, else the source tree's; a package's build-time source
    // path is another machine's, the Windows tests' copy)
    snprintf(spec_path, sizeof spec_path, "%s/css/portrait_bake.toml", sm_data_dir());
    const char *theme_dir = NULL, *props_dir = NULL;
    s32 njobs_proc = 0, import_threads = 2;   // (--jobs: 0 the default, below)
    for (int i = 1; i < argc; i++) {
        if (gamedata_arg(&paths, argc, argv, &i) || sm_cache_arg(argc, argv, &i)) continue;
        if (!strcmp(argv[i], "--out") && i + 1 < argc) s_out = argv[++i];
        else if (!strcmp(argv[i], "--games") && i + 1 < argc) games_arg = argv[++i];
        else if (!strcmp(argv[i], "--fighters") && i + 1 < argc) fighters_arg = argv[++i];
        else if (!strcmp(argv[i], "--costumes") && i + 1 < argc) costumes_arg = argv[++i];
        else if (!strcmp(argv[i], "--all")) all = true, fighters_arg = "all";
        else if (!strcmp(argv[i], "--library") && i + 1 < argc) library_arg = argv[++i];
        else if (!strcmp(argv[i], "--sheets")) sheets = true;
        else if (!strcmp(argv[i], "--measure") && i + 1 < argc) measure_arg = argv[++i];
        else if (!strcmp(argv[i], "--dump-lean")) s_dump = s_dump_lean = true;
        else if (!strcmp(argv[i], "--look-crops")) s_look_crops = true;
        else if (!strcmp(argv[i], "--summary") && i + 1 < argc) summary_arg = argv[++i];
        else if (!strcmp(argv[i], "--limit") && i + 1 < argc) limit = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--spec") && i + 1 < argc) snprintf(spec_path, sizeof spec_path, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--res") && i + 1 < argc) s_res = (u32)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ss") && i + 1 < argc) s_ss = (u32)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--rebuild")) s_rebuild = true;
        else if (!strcmp(argv[i], "--threads") && i + 1 < argc) s_threads = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--import-threads") && i + 1 < argc) import_threads = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--jobs") && i + 1 < argc) njobs_proc = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shard") && i + 1 < argc) {
            int k = 0, n = 1;
            if (sscanf(argv[++i], "%d/%d", &k, &n) == 2 && n >= 1 && k >= 0 && k < n) s_shard_k = k, s_shard_n = n;
        }
        else if (!strcmp(argv[i], "--popout-png")) s_pop_png = true;
        else if (!strcmp(argv[i], "--popout-seed") && i + 1 < argc) {
            s_seed = fopen(argv[++i], "w");
            if (s_seed) fprintf(s_seed, "game\tfighter\tT\tout\thead\thead_score\tbest\tbest_score\tpair\tpair_score\n");
        }
        else if (!strcmp(argv[i], "--dump")) s_dump = true;
        else if (!strcmp(argv[i], "--progset")) s_progset = true;
        else if (!strcmp(argv[i], "--nice")) lower_priority();
        else if (!strcmp(argv[i], "--no-stages")) s_progset_stages = false;
        else if (!strcmp(argv[i], "--no-fx")) no_fx = true;
        else if (!strcmp(argv[i], "--motions")) s_motions = true;
        else if (!strcmp(argv[i], "--yaw") && i + 1 < argc) s_yaw_set = true, s_yaw = (f32)atof(argv[++i]);
        else if (!strcmp(argv[i], "--rel-png") && i + 1 < argc) s_rel_png = argv[++i];
        else if (!strcmp(argv[i], "--rel-light") && i + 1 < argc) s_rel_light = argv[++i];
        else if (!strcmp(argv[i], "--relative")) s_rel_main = true;   // the relative-scale bakes (bakeport.h), costume 0 unless --costumes
        else if (!strcmp(argv[i], "--theme") && i + 1 < argc) theme_dir = argv[++i];
        else if (!strcmp(argv[i], "--theme-props") && i + 1 < argc) props_dir = argv[++i];
        else if (!strcmp(argv[i], "--look") && i + 1 < argc && s_nlooks < MAX_LOOKS) {
            const char *lp = argv[++i], *bn = strrchr(lp, '/');
            char lerr[256] = "";
            css_look_default(&s_looks[s_nlooks]);
            if (!css_look_load(&s_looks[s_nlooks], lp, lerr, sizeof lerr)) fprintf(stderr, "portraitbake: %s: %s\n", lp, lerr);
            snprintf(s_look_name[s_nlooks], sizeof s_look_name[0], "%s", bn ? bn + 1 : lp);
            char *dot = strrchr(s_look_name[s_nlooks], '.');
            if (dot) *dot = 0;
            s_nlooks++;
        }
        else s_out = NULL, i = argc;
    }
    if (!s_out || s_res < 64 || s_res > 2048 || s_ss < 1 || s_ss > 6) {
        fprintf(stderr, "usage: portraitbake --out DIR [--all | --fighters a,b|all] [--games G,..] [--costumes 0,1]\n"
                        "                    [--library LIST] [--spec FILE] [--res N] [--ss K] [--rebuild] [--dump] [--look FILE] [--sheets] [--theme DIR] [--theme-props DIR]\n"
                        "                    [--motions] [--relative [--yaw DEG] [--rel-png DIR] [--rel-light FILE]] [--measure TSV] [--summary TSV] [--limit N]\n"
                        "                    [--progset [--no-stages]] [--threads N] [--jobs N] [--import-threads N] " GAMEDATA_USAGE " " SM_CACHE_USAGE "\n");
        return 2;
    }
    bakeport_set_res(s_res, false);   // (the size this run bakes at: bakeport.h, the app's PORTRAIT SIZE through gameprep's --res)
    rm_mkdirs(s_out);
    const bool plain = !s_rel_main && !s_motions && !props_dir && !s_dump && !sheets && !measure_arg && !s_seed && !s_pop_png && !s_progset;
    if (njobs_proc <= 0) njobs_proc = plain && !strcmp(fighters_arg, "all") ? 4 : 1;   // (a whole roster: four processes, about 4 GB each at most)
    if (s_progset) njobs_proc = 1;   // (one process: the game's set is one cache entry)
    if (njobs_proc > 1 && s_shard_n == 1) {
        if (!plain) printf("portraitbake: --jobs is for the plain batch: one process\n");
        else return jobs_main(argc, argv, njobs_proc > 64 ? 64 : njobs_proc, summary_arg);
    }
    char err[256];
    if (bake_specs_load(&s_specs, spec_path, err, sizeof err)) {
        fprintf(stderr, "portraitbake: %s: %s\n", spec_path, err);
        return 1;
    }
    char mpath[1024], data[1024];
    snprintf(data, sizeof data, "%s", sm_data_dir());
    snprintf(mpath, sizeof mpath, "%s/fighters.toml", data);
    if (manifest_load(&s_manifest, mpath, err, sizeof err)) fprintf(stderr, "manifest: %s\n", err);
    // the content as the app assembles it: the library's games
    char lib[1200], src[1100];
    if (library_arg) {
        snprintf(src, sizeof src, "%s", library_arg);
    } else {
        char *dir = SDL_GetPrefPath("smashengine", "frontend");
        snprintf(src, sizeof src, "%slibrary.txt", dir ? dir : "");
        SDL_free(dir);
    }
    if (!library_copy(src, lib, sizeof lib)) snprintf(lib, sizeof lib, "%s/portraitbake_library.txt", s_out);
    library_init(lib, &s_manifest);
    // Ultimate's Miis wear Smash 4's guest heads when Smash 4 is open (models.c mii_head_from_sm4sh; without it, the blank head of
    // render/miihead.h), and their keys fold in Smash 4's source for that reason (bakeport_key_source). So baking them, Smash 4 is
    // opened beside Ultimate when the player has it, as the app opens it: the bake then looks like, and is keyed as, the picture the
    // app's select screen asks for (gameprep bakes one game at a time). Its own fighters aren't baked unless --games names it.
    const u32 want = gamedata_parse_games(games_arg);
    u32 open_want = want;
    if ((want & (1u << MGAME_ULTIMATE)) && !(want & (1u << MGAME_SM4SH)) && (listed(fighters_arg, "mii_brawler") || listed(fighters_arg, "mii_swordfighter") ||
                                                                             listed(fighters_arg, "mii_gunner")) && gamedata_path(&paths, MGAME_SM4SH)) {
        open_want |= 1u << MGAME_SM4SH;
        printf("portraitbake: Smash 4 opened too (Ultimate's Miis wear its guest heads)\n");
    }
    const u32 opened = gamedata_open(&paths, open_want) & 0x1Fu;
    u32 games = opened & want;
    gamedata_build_parts(&s_manifest, opened);
    library_pump();
    if (!games || gamedata_content(&s_content, &s_manifest, 0, err, sizeof err)) {
        fprintf(stderr, "portraitbake: no game data (%s)\n", err);
        return 1;
    }
    printf("portraitbake: games %x, %d fighters\n", games, (int)s_content.nroster);
    s_view.content = &s_content;
    static Theme theme;
    if (theme_dir) {
        if (theme_load(&theme, theme_dir, err, sizeof err)) {
            fprintf(stderr, "portraitbake: %s: %s\n", theme_dir, err);
            return 1;
        }
        const SkTaxonomy *t = sk_taxonomy();
        for (s32 i = 0; t && i < theme.def.ncostume; i++) {
            const ThemeCostume *c = &theme.def.costume[i];
            const char *tg[THEME_COSTUME_TAGS], *ex[THEME_COSTUME_TAGS];
            for (s32 k = 0; k < c->ntargets; k++) tg[k] = c->targets[k];
            for (s32 k = 0; k < c->nexclude; k++) ex[k] = c->exclude[k];
            char e2[160];
            if (sk_rule_make(t, tg, c->ntargets, ex, c->nexclude, c->color, c->mode, c->keep_shading, &s_rules[s_nrules], e2, sizeof e2)) s_nrules++;
        }
        printf("theme %s: %d costume rules\n", theme.def.name, (int)s_nrules);
    }
    static Theme props_theme;
    u64 vhash[5] = { 0 };
    if (props_dir) {   // the themed variant: the theme's props on every bake (suitdraw.h)
        if (theme_load(&props_theme, props_dir, err, sizeof err)) {
            fprintf(stderr, "portraitbake: %s: %s\n", props_dir, err);
            return 1;
        }
        if (!props_theme.def.nprops) {
            fprintf(stderr, "portraitbake: %s has no [[props]]: nothing to bake\n", props_dir);
            return 1;
        }
        snprintf(s_variant, sizeof s_variant, "%s", props_theme.folder[0] ? props_theme.folder : props_theme.def.name);
        char sd[1024], ad[1024];
        snprintf(sd, sizeof sd, "%s/suits", data), snprintf(ad, sizeof ad, "%s/anchors", data);
        suitdraw_set_dirs(sd, ad);
        suitdraw_set_wide(props_theme.def.wide);
        suitdraw_set_props(props_theme.def.props, props_theme.def.nprops, props_theme.dir);
        for (int g = 0; g < 5; g++) vhash[g] = suitdraw_variant_hash(g);
        s_wear = true;
        printf("portraitbake: variant \"%s\": %d props\n", s_variant, (int)props_theme.def.nprops);
    }
    // the jobs: per game, its roster's fighters in order, their costumes
    s32 njobs = 0, cap = 4096, shard_seq = 0;
    Job *jobs = malloc(sizeof *jobs * (size_t)cap);
    for (s32 g = 0; g < 5; g++) {
        if (!(games & (1u << g))) continue;
        for (s32 r = 0; r < s_content.nroster; r++) {
            const SessionFighter *f = &s_content.roster[r];
            const char *id = entry_id(r);
            if (f->game != g || !f->avail || !id || !listed(fighters_arg, id)) continue;
            if (s_shard_n > 1 && (shard_seq++ % s_shard_n) != s_shard_k) continue;   // (another process's fighter)
            BakeSpec fs = bake_spec_resolve(&s_specs, g, id, -1);
            s32 cl[256], ncl = 0;
            if (costumes_arg) {
                char cb[256];
                snprintf(cb, sizeof cb, "%s", costumes_arg);
                for (char *tk = strtok(cb, ","); tk && ncl < 256; tk = strtok(NULL, ",")) cl[ncl++] = atoi(tk);
            } else if (s_rel_main) {
                cl[ncl++] = 0;
            } else if (all) {
                for (s32 c = 0; c < f->ncostumes && ncl < 256; c++) cl[ncl++] = c;
            } else if (fs.ncostumes) {
                for (s32 i = 0; i < fs.ncostumes; i++) cl[ncl++] = fs.costumes[i];
            } else {
                cl[ncl++] = 0, cl[ncl++] = 1;
            }
            for (s32 ci = 0; ci < ncl; ci++) {
                if (cl[ci] < 0 || cl[ci] >= f->ncostumes) continue;
                if (njobs == cap) jobs = realloc(jobs, sizeof *jobs * (size_t)(cap *= 2));
                jobs[njobs++] = (Job){ g, r, cl[ci], false };
                const BakeSpec cs = bake_spec_resolve(&s_specs, g, id, cl[ci]);
                if (!s_rel_main && bake_spec_has_cell(&cs)) {   // (its cell's own render beside the still's)
                    if (njobs == cap) jobs = realloc(jobs, sizeof *jobs * (size_t)(cap *= 2));
                    jobs[njobs++] = (Job){ g, r, cl[ci], true };
                }
            }
        }
    }
    if (limit >= 0 && njobs > limit) njobs = limit;
    printf("portraitbake: %d bakes to check\n", (int)njobs);
    gfx_headless_hints();   // never shown, never activated (it draws into targets only)
    if (!SDL_Init(SDL_INIT_VIDEO)) return 1;
    gfx_pre_window_setup();
    SDL_Window *win = SDL_CreateWindow("portraitbake", 640, 360, gfx_window_flags() | SDL_WINDOW_HIDDEN);
    if (!win) return 1;
    s_gfx = gfx_device_create(win, false);
    if (!s_gfx || !ui_render_init()) return 1;
    for (int i = 0; i < 3; i++) SDL_PumpEvents();
    Models *m = models_create((games & (1u << MGAME_SSB64)) != 0);
    if (import_threads > 0 && !s_motions && !s_rel_main) {
        s_imp = importer_create((u32)(import_threads > 8 ? 8 : import_threads));
        models_set_importer(m, s_imp);
    }
    models_want_skins(m);
    models_frame(m, &s_view);
    if (s_wear) suitdraw_models_hooks(m);
    if (!no_fx) s_vicfx = vicfx_create();   // (the indexes read, or extracted, when a game's first bake asks)
    if (s_vicfx) {   // (the objects the stills' motions show, drawn with the body: ModelsFxHooks.props over the indexes, extracted now)
        vicfx_install(s_vicfx, m);
        for (s32 g = 0; g < MGAME_COUNT; g++)
            if ((games & (1u << g)) && kVicFxBackends[g]) vicfx_load_index(s_vicfx, g, true);
    }
    if (s_dump) {
        char tp[1024];
        snprintf(tp, sizeof tp, "%s/bakes.tsv", s_out);
        s_tsv = fopen(tp, "a");
    }
    if (measure_arg) s_measure = fopen(measure_arg, "w");
    FILE *sum = s_sum = summary_arg ? fopen(summary_arg, "w") : NULL;
    if (sum) fprintf(sum, "game\tfighter\tcostume\tstatus\tms\tbytes\thead\tpose\tregions\tnote\n");
    s32 nnoprops = 0, ncached = 0, nfail = 0, nskip = 0, nfallback = 0, nfx_stale = 0, nnokey = 0;
    const f64 t_start = s_t_start = now_ms();
    char fails[512][160];
    s32 nfails_listed = 0;
    for (s32 j = 0; s_motions && j < njobs; j++) {   // --motions: each job's motion list (the pose studio's), no bake
        const Job *jb = &jobs[j];
        static char names[4096][48];
        s32 n = -1;
        for (f32 tw = now_ms(); n < 0 && now_ms() - tw < 30000.0F;) {
            n = models_bake_motions(m, jb->game, s_content.roster[jb->entry].kind, jb->costume, names, 4096);
            if (n < 0) SDL_Delay(2), pump(m);
        }
        printf("%s %s c%d: %d motions:", kGameNames[jb->game], entry_id(jb->entry), (int)jb->costume, (int)n);
        for (s32 i = 0; i < n; i++) printf(" %s", names[i]);
        printf("\n");
        fflush(stdout);
        if (j + 1 == njobs || jb->entry != jobs[j + 1].entry) models_bake_forget(m, jb->game, s_content.roster[jb->entry].kind);
    }
    if (s_motions) njobs = 0;
    if (s_progset) nfail = progset_main(m, jobs, njobs, games, s_progset_stages), njobs = 0;
    if (s_rel_png) {
        rm_mkdirs(s_rel_png);
        char mp[1100];
        snprintf(mp, sizeof mp, "%s/manifest.toml", s_rel_png);
        s_rel_man = fopen(mp, "w");
        if (s_rel_man) fprintf(s_rel_man, "# portraitbake --relative --yaw %g: costume 0 in its wait, one camera (BAKE_REL_*), %u px square\n\n", (double)s_yaw, BAKE_REL_RES);
    }
    if (s_rel_main) nfail = relative_main(m, jobs, njobs), njobs = 0;
    for (s32 j = 0; j < njobs; j++) {
        const Job *jb = &jobs[j];
        if (j > 0 && (jb->game != jobs[j - 1].game || jb->entry != jobs[j - 1].entry))   // the last fighter's models out
            models_bake_forget(m, jobs[j - 1].game, s_content.roster[jobs[j - 1].entry].kind);
        s32 g = jb->game, cos = jb->costume;
        const SessionFighter *f = &s_content.roster[jb->entry];
        const char *id = entry_id(jb->entry);
        BakeSpec spec = bake_spec_resolve(&s_specs, g, id, cos);
        if (jb->cell) spec = bake_spec_cell(&spec);
        s_png_tag = jb->cell ? "cell" : "";
        // the next costume that will be baked (not this one's, not up to date): its model imported while this one is drawn
        s_next.on = false;
        for (s32 j2 = j + 1; s_imp && j2 < njobs && j2 <= j + 8; j2++) {
            const Job *nb = &jobs[j2];
            if (nb->game == jb->game && nb->entry == jb->entry && nb->costume == jb->costume) continue;
            const SessionFighter *nf = &s_content.roster[nb->entry];
            BakeSpec ns = bake_spec_resolve(&s_specs, nb->game, entry_id(nb->entry), nb->costume);
            if (nb->cell) ns = bake_spec_cell(&ns);
            if (ns.skip) continue;
            char nitem[96];
            SmCacheKey nk;
            size_t nlen = 0;
            if (!s_rebuild && bakeport_variant_key(nb->game, nf->kind, nb->costume, &ns, s_res, s_ss, s_variant, vhash[nb->game], nitem, sizeof nitem, &nk) &&
                sm_cache_has(&nk, &nlen))
                continue;
            s_next.on = true, s_next.game = nb->game, s_next.kind = nf->kind, s_next.costume = nb->costume;
            break;
        }
        if (spec.skip) {
            nskip++;
            continue;
        }
        char item[96];
        SmCacheKey key = { 0 };
        bool keyed = bakeport_variant_key(g, f->kind, cos, &spec, s_res, s_ss, s_variant, vhash[g], item, sizeof item, &key);
        BakePortrait bp;
        bool have = false, need_bp = s_dump || sheets || s_measure || s_seed || s_pop_png;
        if (!keyed && !need_bp) {   // (nothing would keep the bake: not made)
            pend_flush();
            nnokey++;
            printf("[%d/%d] %s %s c%d: skipped: %s\n", (int)j + 1, (int)njobs, kGameNames[g], id, (int)cos, kNoKey);
            fflush(stdout);
            if (sum) fprintf(sum, "%s\t%s\t%d\tskipped\t\t\t\t\t\t%s\n", kGameNames[g], id, (int)cos, kNoKey);
            continue;
        }
        size_t len = 0;
        if (keyed && !s_rebuild && sm_cache_has(&key, &len)) {
            if (need_bp || !spec.fx) {   // (without the spec's fx: read, to find a bake from before effects were opt-in)
                u8 *bytes = NULL;
                have = sm_cache_get(&key, &bytes, &len) && (need_bp ? bakeport_read(&bp, bytes, len) : bakeport_read_head(&bp, bytes, len));
                free(bytes);
                if (have && !spec.fx && bake_has_fx(&bp)) {   // its effects baked in (the default's key is unchanged): again without
                    bakeport_free(&bp);
                    have = false;
                    nfx_stale++;
                } else if (have && !need_bp) {
                    bakeport_free(&bp);
                    memset(&bp, 0, sizeof bp);
                }
            } else {
                have = true;
                memset(&bp, 0, sizeof bp);
            }
            if (have) ncached++;
        }
        const char *status = "cached", *note = "";
        if (!have) {
            char why[256] = "";
            bool ok = bake_one(m, g, id, f->kind, cos, &spec, &bp, why, sizeof why);
            // no such pose: the spec's
            // motions the fighter lacks replaced as the select screen's live panel replaces them (models_seq_resolve:
            // another win, a taunt, the wait), so its still is this bake's
            static char fbnote[192];
            if (!ok && (strstr(why, "no pose") || strstr(why, "no motion"))) {
                BakeSpec rs = spec;
                char rn[160] = "";
                s32 r = 0;
                for (f32 tw = now_ms(); (r = models_seq_resolve(m, g, f->kind, cos, &rs, rn, sizeof rn)) == 0 && now_ms() - tw < 30000.0F;)
                    SDL_Delay(2), pump(m);
                if (r > 0 && (strcmp(rs.motion, spec.motion) || strcmp(rs.face, spec.face))) {
                    char why2[256] = "";
                    ok = bake_one(m, g, id, f->kind, cos, &rs, &bp, why2, sizeof why2);
                    if (ok) {
                        nfallback++;
                        snprintf(fbnote, sizeof fbnote, "fallback: %s@%g (%s)", rs.motion, (double)rs.frame, rn);
                        note = fbnote;
                    } else {
                        snprintf(why + strlen(why), sizeof why - strlen(why), "; %s: %s", rs.motion, why2);
                    }
                }
            }
            // one out of sight (Brawl's Meta Knight in his cape), or none of those: the wait from the front, else the end
            // of the first victory, else the select screen's motion
            static const char *const kFallback[3][2] = { { "wait", "fallback: wait@0" }, { "win1", "fallback: win1@-1" }, { "selected", "fallback: selected@0" } };
            for (int fbk = 0; fbk < 3 && !ok && (strstr(why, "no pose") || strstr(why, "no motion") || strstr(why, "nothing drawn")); fbk++) {
                if (!strcmp(spec.motion, kFallback[fbk][0])) continue;
                BakeSpec fb = spec;
                snprintf(fb.motion, sizeof fb.motion, "%s", kFallback[fbk][0]), fb.frame = fbk == 1 ? -1.0F : 0.0F, fb.face[0] = 0, fb.face_frame = 0.0F;
                char why2[256] = "";
                ok = bake_one(m, g, id, f->kind, cos, &fb, &bp, why2, sizeof why2);
                if (ok) nfallback++, note = kFallback[fbk][1];
                else snprintf(why + strlen(why), sizeof why - strlen(why), "; %s: %s", kFallback[fbk][0], why2);
            }
            if (!ok) {
                pend_flush();   // (the jobs before this one reported first)
                nfail++;
                if (nfails_listed < 512) snprintf(fails[nfails_listed++], sizeof fails[0], "%s %s c%d: %s", kGameNames[g], id, (int)cos, why);
                printf("[%d/%d] %s %s c%d: FAILED: %s\n", (int)j + 1, (int)njobs, kGameNames[g], id, (int)cos, why);
                fflush(stdout);
                if (sum) fprintf(sum, "%s\t%s\t%d\tfailed\t\t\t\t\t\t%s\n", kGameNames[g], id, (int)cos, why);
                continue;
            }
            if (s_wear && !s_wear_drawn && !suitdraw_wide()) {   // its props weren't built or drawn (no regions bake): the plain bake is the variant, nothing is stored
                pend_flush();
                nnoprops++;
                printf("[%d/%d] %s %s c%d: no props drawn (no regions bake?), left to the plain bake\n", (int)j + 1, (int)njobs, kGameNames[g], id, (int)cos);
                fflush(stdout);
                bakeport_free(&bp);
                continue;
            }
            if (!need_bp) {   // (nothing reads it after: encoded and stored beside the next job's bake, reported then)
                pend_push(&bp, keyed, &key, j, njobs, all, g, id, cos, note);
                continue;
            }
            bake_store(&bp, keyed, &key, &len);
            s_nbaked++;
            s_total_ms += bp.bake_ms;
            s_total_bytes += len;
            status = "baked";
        }
        pend_flush();
        report(j, njobs, all, have, g, id, cos, &bp, len, status, note);
        if (bp.w) {
            popout_seed(&bp, &spec);
            popout_png(&bp, &spec);
            if (s_dump) dump(&bp, &spec, len);
            if (sheets) sheet(&bp, &spec);
            if (s_measure) measure(&bp);
        }
        bakeport_free(&bp);
    }
    pend_flush();
    printf("portraitbake: %d checked in %.0f s: %d baked (%.0f ms each, %.0f KB each), %d up to date, %d skipped, %d on the fallback pose, "
           "%d failed; %.1f MB in the cache for these\n",
           (int)njobs, (now_ms() - t_start) / 1000.0, (int)s_nbaked, s_nbaked ? s_total_ms / s_nbaked : 0.0, s_nbaked ? (double)s_total_bytes / 1024.0 / s_nbaked : 0.0,
           (int)ncached, (int)nskip, (int)nfallback, (int)nfail, (double)s_all_bytes / (1024.0 * 1024.0));
    if (s_wear) {
        printf("portraitbake: variant \"%s\": %d without props (left to the plain bakes)\n", s_variant, (int)nnoprops);
    }
    if (nnokey) printf("portraitbake: %d skipped: %s\n", (int)nnokey, kNoKey);
    if (nfx_stale) printf("portraitbake: %d of those baked again: their effects were baked in and their specs don't opt in (fx)\n", (int)nfx_stale);
    for (s32 i = 0; i < nfails_listed; i++) printf("  failed: %s\n", fails[i]);
    if (s_tsv) fclose(s_tsv);
    if (s_measure) fclose(s_measure);
    if (sum) fclose(sum);
    free(jobs);
    importer_destroy(s_imp);   // (first: its last deliveries land in the models)
    vicfx_destroy(s_vicfx);   // (before the models: its model effects are meshes)
    models_destroy(m);
    gfx_device_destroy(s_gfx);
    SDL_DestroyWindow(win);
    session_content_free(&s_content);
    library_shutdown();
    gamedata_close();
    SDL_Quit();
    return nfail || nnokey ? 1 : 0;
}
