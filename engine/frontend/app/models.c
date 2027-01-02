// models.c — see models.h. Render-side: libm allowed, reads sim state, never writes it.
#include "sm_xhit.h"
#include "sm_wide.h"
#include "models.h"
#include "sm_gamefile.h"
#include "miihead.h"
#include "resactor.h"
#include "reslive.h"
#include "artfaces.h"
#include "loadtrace.h"
#include "bakeport.h"   // bakeport_game_source
#include "postfx.h"   // g_stage_bloom_thresh / g_stage_bloom_k
#include "sm_cache.h"
#include "sm_start.h"

#include <SDL3/SDL.h>
#include <dirent.h>
#include <ctype.h>
#include <stdio.h>
#include <strings.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "brawl_kirby_copy.h"
#include "brawl_game.h"
#include "brawl_model.h"
#include "brawl_gimmick.h"
#include "brawl_ground.h"
#include "brawl_hair.h"
#include "brawl_article.h"
#include "brawl_entry.h"
#include "brawl_damage.h"
#include "brawl_files.h"
#include "brawl_skel.h"
#ifdef SM_HAVE_SM4SH
#include "sm4sh_artmodel.h"
#include "sm4sh_fighter.h"
#include "sm4sh_fighters.h"
#include "sm4sh_game.h"
#include "sm4sh_hit.h"
#include "sm4sh_status.h"
#include "sm4sh_model.h"
#include "sm4sh_miiverse.h"
#include "sm4sh_weapon.h"
#include "sm4sh_item.h"
#include "sm_path.h"
#endif
#include "gen/ssb64_render_data.h"
#include "melee_game.h"
#include "melee_hair.h"
#include "melee_itco.h"
#include "melee_ground.h"
#include "melee_kirby.h"
#include "melee_specials.h"
#include "melee_camera.h"
#include "melee_model.h"
#include "melee_stage.h"
#undef ATTR   // melee_game.h's and ssb64_game.h's attribute macros share a name; models.c uses neither
#include "bakeseq.h"
#include "camera.h"
#include "imgarray.h"
#include "mesh.h"
#include "progset.h"

f32 g_stage_bloom_thresh, g_stage_bloom_rate, g_stage_bloom_k = -1.0F;   // a stage's own glare threshold and gain (0 = the default 0.925 / 3) and strength (< 0 = the default 1); read by postfx.c

static bool s_ult_hdr;   // (models_set_hdr)
static bool s_ult_hdr_fighters;   // $SM_HDR_FIGHTERS=1: the fighters keep colour above 1 as well (default: clamped)
#include "gpuprof.h"
#include "portrait.h"
#include "recolor2d.h"
#include "rm_cache.h"
#include "rm_png.h"
#include "ssb64_anim.h"
#include "ssb64_game.h"
#include "vicfx.h"
#include "ssb64_model.h"
#include "ssb64_item.h"
#include "ssb64_weapon.h"
#include "ssb64_wpmodel.h"
#include "ssb64_stage.h"
#include "importer.h"
#include "picks.h"   // stage_render_path
// The one stb_image implementation of the app and of the tools that build this file (the stage renders' PNGs, UI_IMG_STAGE_RENDER;
// cssview.c's PNGs and JPEGs, suit.c's detail pictures, portraitbake's)
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "css/stb_image.h"
#pragma clang diagnostic pop
#include "ui_art.h"
#include "ui_render.h"
#include "ult_bodyfx.h"
#include "ult_fighter.h"
#include "ult_fighters.h"
#include "ult_game.h"
#include "ult_work.h"
#include "ult_lua.h"
#include "ult_ft_jack_art_fire.h"
#include "ult_ft_pikmin_art.h"
#include "ult_ft_tantan_art.h"
#include "ult_ft_krool_art.h"
#include "ult_ft_gamewatch_art.h"
#include "ult_hash.h"
#include "ult_stage.h"
#include "ult_model.h"
#include "ult_swing.h"
#include "ult_draw_rules.h"
#include "ult_stage.h"
#include "ult_status.h"
#include "ult_skin.h"
#include "ult_article.h"
#include "ult_article_throwaway.h"
#include "ult_vfx.h"
#include "ult_vfx_models.h"
#include "ult_vfx_calib.h"
#include "ult_vfx_pbn2.h"
#include "skinlabel.h"
#include "skinbuild.h"
#include "brawl_fighters.h"
#include "brawl_skin.h"
#include "melee_skin.h"
#include "ssb64_skin.h"
#ifdef SM_HAVE_SM4SH
#include "sm4sh_skin.h"
#endif
#include "theme.h"

// A trailer shot's shaded fighter (trailer.h `shade`, set by models_set_fighter_shade): its view's tint darkened to a silhouette. v
// itself when it has none.
static f32 (*s_shade_fn)(const World *w, s32 port, f32 alpha);
void models_set_fighter_shade(f32 (*fn)(const World *w, s32 port, f32 alpha)) { s_shade_fn = fn; }
static bool s_hide_table;
void models_set_hide_table(bool on) { s_hide_table = on; }
static const MeshView *trailer_shade_view(const World *w, const Entity *e, f32 alpha, const MeshView *v, MeshView *tmp)
{
    const f32 sh = s_shade_fn ? s_shade_fn(w, e->fighter.port, alpha) : 0.0F;
    if (sh <= 0.0F) return v;
    *tmp = *v;
    for (int c = 0; c < 3; c++) tmp->tint[c] *= 1.0F - 0.97F * sh;
    return tmp;
}

#define MAX_FIGHTER_MODELS 128   // 12 fighters x their costumes
#define MAX_STAGE_MODELS 9
#define MAX_MELEE_FIGHTERS 128
#define MAX_MELEE_STAGES 8
#define MAX_MELEE_ITEMS 32
#define MAX_MELEE_HAIR 16   // (per fighter entity of the live World)
#define MAX_BRAWL_HAIR 32   // (the same)
static f32 units_k(const World *w, GameId g);   // (below: a fighter game's units -> the stage's)
#define MAX_BRAWL_FIGHTERS 64
#define MAX_BRAWL_STAGES 8
#define MAX_SM4SH_FIGHTERS 64
#define MAX_SM4SH_STAGES 4
#define MAX_ULT_FIGHTERS 64
#define MAX_ULT_STAGES 4
#define MAX_IMAGES 1536       // UI art: every cell of the slices layout with its packs has its own (FRONTEND §3.13)
#define MAX_PORTRAITS 256        // fighter portrait arrays (a game's roster each; Ultimate's is 89)
#define PORTRAIT_BUDGET_MS 3.0   // per frame for cached layers read back and uploaded
#define SSB64_PALETTE 80         // SSB64 palette slots: joints and RM_PARENT_SLOT(joint)
#define DEG (3.14159265F / 180.0F)
#define CSS_COSTUMES 4           // costumes prefetched without a session content (tools)
#define CSS_PREFETCH_COSTUMES 16 // at most this many of a hovered fighter's costumes are prefetched
#define STALE_FRAMES 10          // a queued import nobody asked for in this many frames is dropped
#define LRU_KEEP_FRAMES 120      // a model shown in the last two seconds is never evicted
#define UPLOAD_CHUNK (1u << 20)  // texture bytes per upload step (a strip of rows)
#define MAX_UPLOADS 16

// A fighter's recolour under the room theme's costume rules (FRONTEND §3.18) for the games labelled through
// skinbuild.h (Brawl, Smash 4, Melee, SSB64): its labels and colours per region, the transforms for the rules.
typedef struct FighterSkin {
    SkSkin *skin;
    bool tried;                  // imported with the labels asked for (skin may still be NULL: none)
    u64 xf_gen;                  // Models.rules_gen the transforms were made for
    f32 *xf;                     // (skin->lab.nreg + 1) x SK_XF
} FighterSkin;
struct Models;
static void fskin_upload(MeshGpu *g, FighterSkin *fs);
static void fskin_free(FighterSkin *fs);
static void fskin_recolor(struct Models *m, FighterSkin *fs);

typedef struct FighterEntry {
    bool used, failed;
    bool pending;                // importing on a worker (the select screen's: ssbm_async), `key` its job; then uploading
    bool uploading;              //   (models_pump, in the frame's upload budget: `cur` where it is, `up_ms` its time so far)
    MeshUploadCursor cur;
    f32 up_ms, job_ms;
    u64 key;
    s32 kind, costume;
    SSB64FighterModel m;         // CPU side (skeleton, part table, demo clips); its RmModel is freed after upload
    MeshGpu *gpu;
    FighterSkin sk;
    struct { f32 ybot, ytop, radius; bool ok; } fr;   // the wait pose's extent from its vertices, measured at import (profile_framing; Framing's layout)
} FighterEntry;

typedef struct StageEntry {
    bool used, failed;
    s32 gkind;
    SSB64StageModel sm;          // the layers' DObjs and streams (ssb64_stage_eval); its RmModel is freed after upload
    MeshGpu *gpu;
    MeshImage *wallpaper;
} StageEntry;

typedef struct MeleeFighterEntry {
    bool used, failed;
    bool pending;                // importing on a worker (the select screen's: ssbm_async), `key` its job; then uploading
    bool uploading;              //   (models_pump, in the frame's upload budget: `cur` where it is, `up_ms` its time so far)
    MeshUploadCursor cur;
    f32 up_ms, job_ms;
    u64 key;
    s32 kind, costume;
    MeleeFighterModel m;         // CPU side (joint tree, palette slots, visibility, demo clips)
    MeshGpu *gpu;
    FighterSkin sk;
    struct { f32 ybot, ytop, radius; bool ok; } fr;   // the wait pose's extent from its vertices, measured at import (profile_framing)
} MeleeFighterEntry;

typedef struct MeleeStageEntry {
    bool used, failed;
    s32 index;
    MeshGpu *gpu;
    MeleeStageModel m;           // CPU side (map GObjs, animations, lights, fog); its RmModel is freed after upload
    MeleeStageRt *rt;            // the stage's presentation logic (a cache of the World's tick)
    MeshTarget *refl;            // Fountain of Dreams' reflection (MeleeStageModel.refl_tex), the viewport's size
    u32 refl_frames;             // its ripple's clock without a World (a preview)
} MeleeStageEntry;

// A Melee article's model: keyed by its fighter kind and article index (ftData.x48_items[i]), whose
// bytes are the same in every match; imported from the match's own arena on first sight.
typedef struct MeleeItemEntry {
    bool used, failed;
    s32 kind, article;
    u32 tint;                    // Mr. Game & Watch's articles: his costume colour (RGBA, 0: untinted; MeleeItemTint)
    MeshGpu *gpu;
    u32 *parts, nparts;
    MeleeItemModel *am;          // an animated item (MeleeItemDef.draw_anim): its joint tree and compiled states
} MeleeItemEntry;

// --- asynchronous entries (Brawl, Smash 4, Ultimate: FRONTEND §3.5 "Async import") -------------------
// An entry is imported on an importer thread (importer.h: CPU-side model, skin, decoded textures,
// its menu motions warmed, its framing measured), then uploaded here a strip of texture rows at a
// time within models_pump's budget, then READY. Until then every draw of it returns false and the
// caller's placeholder shows. READY entries are evicted least recently used past the byte budget.
enum { SLOT_FREE, SLOT_PENDING, SLOT_UPLOAD, SLOT_READY, SLOT_FAILED };

typedef struct AsyncSlot {       // first member of every asynchronous entry
    u8 state;
    u8 kind;                     // SlotKind
    u64 key;                     // the import job's key
    u64 last_use;                // render frame
    size_t bytes;                // GPU bytes once READY
    f64 t_request, t_delivered;  // ms (importer_now_ms)
    f64 import_ms, upload_ms;
    u32 upload_frames;
    // SLOT_UPLOAD: the models still going up (up_rm[kup..nup)), and where the current one stopped
    RmModel *up_rm[MAX_UPLOADS];
    MeshGpu **up_gpu[MAX_UPLOADS];
    u32 nup, kup;
    bool begun;
    MeshUploadCursor cur;
} AsyncSlot;

// How to frame a fighter in a panel whatever its size: the extent of its wait pose (a few frames of
// it) as the height span and the radius about the vertical axis it turns on, measured on the importer
// thread from the skinned vertices (FRONTEND §3.6 "Character select").
typedef struct Framing { f32 ybot, ytop, radius; bool ok; } Framing;

typedef struct BrawlFighterEntry {
    AsyncSlot a;
    FighterSkin sk;
    s32 kind, costume;           // roster kind, costume index
    BrawlFighterModel m;         // CPU side (bones, palette slots, visibility, demo clips)
    MeshGpu *gpu;
    MeshGpu *morph_gpu[3];       // the shape-key morph's steps (Wario's belly), brawl_morph_gpu
    s16 *sim_bone;               // model bone per sim bone (by name), built on first use; NULL = same order
    u32 nsim;
    Framing fr;
    s8 taunt;                    // the selected pose: 0 up taunt, 1 side, 2 down, -1 none (taunt_pick)
} BrawlFighterEntry;

// A Brawl article's model on the GPU (Mario's fireball, Cape, F.L.U.D.D., water; brawl_article_model_load), loaded on first
// sight on the render thread (the models are small); a failed load is remembered.
#define MAX_BRAWL_ART_MODELS 24
typedef struct BrawlArtGpu {
    bool used, ok;
    s32 kind, group;
    bool costume;
    BrawlArticleModel m;
    MeshGpu *gpu;
} BrawlArtGpu;

// The Subspace Emissary enemy's model (brawl_enemy.h; the debug `--pve-enemy`): loaded on first sight, a failed load remembered.
typedef struct BrawlEnemyGpu {
    bool tried, ok;
    s32 kind;
    MeshGpu *held_gpu;   // what it holds (BrawlEnemyModel.held), NULL none
    MeshGpu *wpn_gpu[BEN_WPNS];   // its weapons' models (BrawlEnemyModel.wpn), NULL none
    BrawlEnemyModel m;
    MeshGpu *gpu;
} BrawlEnemyGpu;

typedef struct BrawlStageEntry {
    AsyncSlot a;
    char name[32];
    MeshGpu *gpu;
    u32 *parts, nparts;
    u32 *bg, nbg;                // far background parts
    BrawlStageModel *pend;       // while uploading
    BrawlStageModel *sm;         // once drawable: the animation and scene (its CPU model dropped)
} BrawlStageEntry;

#ifdef SM_HAVE_SM4SH
typedef struct Sm4shFighterEntry {
    AsyncSlot a;
    FighterSkin sk;
    char name[32];
    s32 costume;                 // the costume slot in the files (c<NN>)
    Sm4shFighterModel m;         // CPU side (bones, skin slots, palette groups, visibility)
    MeshGpu *gpu;
    s16 *sim_joint;              // [m.nbones] the sim joint of each model bone (by name), -1 none
    RmMtx34 *rel;                // [m.nbones] inverse(bind[parent]) x bind[b]: a bone the sim lacks follows its parent
    const void *sim_skel;        // the skeleton sim_joint was built for
    Mat43 *pal;                  // [m.skin.nslots]
    Sm4shDemoClips demo;         // the results screen's and the character select's motions
    Framing fr;
    s8 taunt;
    bool article;                // a weapon's model ("<fighter>/<article>": sm4sh_draw_articles), not a fighter's
    Sm4shArticleMotions am;      // ... and its animations
    s32 lr_twins;                // rm_lr_table's twins (under 4: a mirror draws mirrored); the table is built on first use
    s16 *lr_swap;                // [m.nbones] each bone's twin, and the rest frames' correction (rm_lr_unmirror)
    RmMtx34 *lr_corr;
} Sm4shFighterEntry;

typedef struct Sm4shStageEntry {
    AsyncSlot a;
    char folder[48];
    MeshGpu *gpu;
    MeshGpu *flare_gpu;          // the lens flare's sprites (Sm4shStageFlare), NULL when the stage has none
    MeshGpu *glare_gpu;          // the sun glare's quad (Sm4shStageModel.glare), NULL when the stage has none
    u32 *parts, nparts;
    u32 *bg, nbg;                // far background parts
    u32 *shown_parts, *shown_bg; // the parts a frame's visibility tracks leave (sm4sh_stage_mta_eval), as many as the lists above
    Sm4shStageModel *pend;       // while uploading
    Sm4shStageModel *sm;         // once drawable: the animated folders (its CPU model dropped)
} Sm4shStageEntry;
#endif

// An Ultimate fighter (ult_model.h): keyed by its fighter folder name and costume slot.
typedef struct UltFighterEntry {
    AsyncSlot a;
    char name[32];
    s32 costume;                 // the costume slot in the files (c<NN>)
    UltFighterModel m;           // CPU side (bones, palette slots, meshes, visibility, motion list); RmModel freed
    MeshGpu *gpu;
    s16 *sim_bone;               // model bone -> sim bone (by name hash), built on first use
    u32 nsim;
    Framing fr;
    s8 taunt;
    // the themes' recolour (FRONTEND §3.18): its labels and colours per region, the transforms for the rules
    UltSkin *skin;
    bool skin_tried;             // imported with the labels asked for (skin may still be NULL: none)
    u64 xf_gen;                  // Models.rules_gen the transforms were made for
    f32 *xf;                     // (skin->lab.nreg + 1) x SK_XF
    bool article;                // a weapon's model ("<fighter>/<article>": ult_draw_articles), not a fighter's
    s32 lr_twins;                // rm_lr_table's twins (under 4: a mirror draws mirrored); the table is built on first use
    s16 *lr_swap;                // [nbones] each bone's twin, and the rest frames' correction (rm_lr_unmirror)
    RmMtx34 *lr_corr;
    struct UltSwingDesc *swing;  // the swing chains (ult_swing.h), read on first draw
    bool swing_tried;
    struct UltFilesAhead *ahead; // its motions' files (and the swing's) being fetched on a thread (ult_entry_ahead), NULL none
    u8 ahead_again;              // fetches started again for a motion the last one didn't have
} UltFighterEntry;
static void ult_ahead_release(struct UltFilesAhead *f);

typedef struct UltStageEntry {
    AsyncSlot a;
    char name[32];
    u32 nsets;
    MeshGpu *gpu[16];
    u32 *parts[16], nparts[16];
    Mat43 *pal[16];              // each set's palette at its rest pose (sets place parts on their bones)
    u32 npal[16];
    u8 far[16];
    f32 amb_add[16][3];
    UltStageModel *pend;         // while uploading
    UltStageLight light;         // the stage's lighting for its fighters (ult_model.h), read with its models
    MeshLut *lut;                // its colour grading LUT on the GPU (NULL none)
    MeshLut *ibl;                // its reflection cube atlas on the GPU (NULL none)
    MeshLut *wibl[8];            // the worlds' reflection cubes (anim.wpre's cube[], claim ult.stage.fd-stage-probes; NULL none)
    UltStageAnim anim;           // the material animation (animated emission colours), applied by ult_stage_draw
    MeshTarget *screen;          // the big screen's live picture (anim.screen; Pokemon Stadium 2), made on first use
} UltStageEntry;

// UI art: SSB64's and Melee's load on the main thread (under their game's lock, tried), the other
// games' on an importer thread (`pending` until delivered).
typedef struct ImageEntry { bool used, failed, pending; u32 id; u64 key; MeshImage *img; MeshImage *grad; } ImageEntry;   // grad: UI_IMGF_GRADIENT's fill, made on arrival

// The character select's per-port presentation (ref: src/mn/mnplayers/mnplayersvs.c
// mnPlayersVSFighterProcUpdate): the turntable, the spin to the front and the selected pose, shared by
// every game's panel (css_turntable). SSB64's runs on the session's ticks (as it always has), the
// others on the render clock.
// The bone layer's tags (mesh_set_capture_tag: the baked portraits' pop-out, models_bake_slot): which body of a bake drew a pixel, and
// for Smash 4 which palette group (its draws' slots are the group's own). 0: not a body's (an object, an effect).
#define BAKE_TAG(body, sub) (1u + (u32)(body) * 8192u + (u32)(sub))
static u32 s_bake_body;   // bake_draw's body (0 the primary, 1.. a group's others)

// A fighter posed for a baked portrait (models_bake_begin; below).
struct ModelsBake {
    s32 game, kind, costume;
    void *ent;                   // the game's entry
    RmMtx34 *world;              // the pose (Brawl, Smash 4, Ultimate, Melee)
    u32 nworld;
    s32 demo;                    // SSB64, Melee: the demo motion (-1: a motion of the fighter's own, `motion`)
    f32 t;                       // its frame
    f32 yaw;                     // radians
    s32 sub;                     // Brawl: the parts' and eyes' subaction, anim and frame
    const char *anim;
    f32 frame;
    s32 motion;                  // Ultimate: the face's motion; Smash 4: its visibility row; SSB64: the motion id, Melee:
                                 // the action (their parts' script events; -1 a demo motion's: the default parts)
    f32 mframe;
    s32 bmotion;                 // Ultimate: the body's motion (its objects: ult_bake_props)
    char pose[48];               // the pose name it was begun with (models_bake_begin's motion)
    f32 len;                     // the pose's motion's last frame (models_bake_length)
    Mat43 *w64;                  // SSB64: the joints' world matrices and tree (the live panel blends them)
    SSB64Tree tree;
    // a group's other bodies (models_bake_group): posed alike, drawn beside this one at `place` (x, y in this one's heights, scale)
    ModelsBake *extra[3];
    f32 place[3][BAKE_BODY_F];
    s32 nextra;
    // the spec's props (models_bake_props_set): objects beside the body at x, y, z in its size; mid: the body's centre in x and z and its lowest point in y, unit: the larger of its height and width
    BakeProp prop[BAKE_PROPS];
    s32 nprop;
    f32 prop_mid[3], prop_unit;
    f32 prop_turn;               // radians the props' places turn about the body's origin (the live panel's spin: seq_props)
};

// A group body's model matrix (column-major) from its place {x, y, scale, z, yaw} (BakeSpec.body) and the group's unit: scaled, turned by
// yaw degrees about its own feet (the same way as the pose's yaw), moved to x, y, z in the primary's heights. One place for the bake, the
// live sequence and the fit, so the still and the model at the hand-over agree.
static void body_matrix(const f32 pl[BAKE_BODY_F], f32 u, f32 mm[16])
{
    const f32 sc = pl[2] > 0.0F ? pl[2] : 1.0F, r = pl[4] * 3.14159265F / 180.0F, c = cosf(r) * sc, sn = sinf(r) * sc;
    const f32 m[16] = { c, 0, -sn, 0, 0, sc, 0, 0, sn, 0, c, 0, pl[0] * u, pl[1] * u, pl[3] * u, 1 };
    memcpy(mm, m, sizeof m);
}

typedef struct CssSlot {
    bool live;
    s32 game, kind, costume;
    bool selected, posed;
    f32 rot;                     // TopN rotate.y, degrees
    s32 demo;                    // SSB64: the demo motion playing
    f32 time;                    // frames into the current motion (the wait loop, or the pose since posing)
    u64 last_tick;               // SSB64: the session tick last drawn
    f64 last_ms;                 // the others: the render clock last drawn
    u64 costume_frame;           // render frame the costume last changed (a cycled costume imports first)
    s32 req_game, req_kind;      // the fighter the panel asks for (ready or not), since render frame req_since
    u64 req_since;
    f32 shown;                   // frames the model has been visible (the art fades out under it)
    // the take-over from a baked still (models_css_handoff): its fighter, camera (square) and pose; the pose's bones
    // (made on first use), the face's motion and frame; frames since it began; a fixed blend (< 0: by time)
    bool ho_on;
    s32 ho_game, ho_kind, ho_costume;
    f32 ho_view[16], ho_proj[16];
    ModelsBakePose ho_pose;
    RmMtx34 *ho_world;
    u32 ho_nworld;
    s32 ho_motion;
    f32 ho_mframe, ho_t, ho_fixed;
} CssSlot;

// The select screen's live fighter after a baked still, any game (models_css_sequence; bakeseq.h): the fighter, the
// bake's camera, its spec and the state machine stepped by the render clock (or a fixed one: screenshots).
typedef struct SeqSlot {
    bool on, themed;
    s32 game, kind, costume;
    u64 set_frame, drawn;        // the render frame it was last asked for, and last drawn
    f32 view[16], proj[16];
    BakeSpec asked;              // the spec as asked for (models_css_sequence compares it)
    BakeStill still;             // what the bake shows (its still: the spec's, or an older bake's fallback)
    BakeSpec spec;               // the one played: asked, its missing motions resolved (models_seq_resolve), on the still
    s8 resolved;                 // 0 not yet, 1 done, -1 nothing to play (the still stays)
    BakeSeq q;
    BakeSeqLens lens;
    bool have_lens;              // the model is drawable (the motions' lengths known)
    u32 tries;                   // frames spent resolving or loading (models_css_sequence_pending gives up)
    f64 last_ms;
    f32 fixed_t, fixed_press;    // seconds (< 0: the render clock; no press)
    bool sel_on;                 // the fighter is locked in (the command's flag) since sel_ms ...
    f64 sel_ms;                  // ... and its select motion starts sel_delay (Models) later
    f32 margin;                  // the draw area (models_css_sequence_area): the viewport grown by this of its side each way
    bool clip_on;                // ... cut to clip (framebuffer pixels x0, y0, x1, y1, y down)
    f32 clip[4];
    s32 nprops;                  // models_css_sequence_props_clip: the polygon the motion's objects and effects are cut to (framebuffer pixels, y up)
    f32 props[12];
    bool team_clip_on, team_frame_on;   // models_css_sequence_team: the box the group's others are cut to, the player's frame square
    f32 team_clip[4], team_frame[3];    // (framebuffer pixels, y down)
    s8 solo_fit;                 // the front fighter's own box at its still (team_solo_fit; Ultimate): 0 not yet, 1 have, -1 none
    f32 solo_mn[3], solo_mx[3];
    f32 solo_c[3];               // ... and where its body stands (its posed joints' middle; y 0): the team's places are about it
    bool carried;                // a costume change mid-select: no still at all (models_css_sequence_carried); the last costume's model plays on in
                                 // Models.seq_prev until this one's is drawable, then this one cuts in where the select motion is by now
} SeqSlot;
// What a sequence plays for (BakeSeq.key): the fighter, its costume and theme.
static u64 seq_key(s32 game, s32 kind, s32 costume, bool themed)
{
    return (u64)(u32)game << 40 | (u64)(u32)kind << 16 | (u64)(u32)costume << 1 | (themed ? 1u : 0u);
}
// The live sequence being drawn: the polygon its objects (the scene's articles a motion lays out: Steve's house) and effects are cut to and drawn
// behind the fighter (0: none). Set by seq_scene around models_seq_draw; the fighter's own body, hair and held weapon are never cut by it.
static s32 s_props_n;
static f32 s_props_poly[12];
enum { PROPS_ALL, PROPS_SCENE, PROPS_HELD };   // ult_bake_props: every object / only the scene's (laid out by the owner's motion) / only the held
static s32 s_props_mode;
static bool s_bake_still;   // models_bake_draw (the baked portraits): the scene's objects left out (they are the live model's, cut to the box)

// A fighter's select-screen portraits (portrait.h): one texture array, a layer per costume, filled
// layer by layer by the pump (models_frame) as the select screen asks for them.
typedef struct PortraitEntry {
    bool used;
    s32 game, kind, nlayers;
    ImgArray *arr;
    u16 loaded, failed, missing;  // per layer: on the GPU; can't be built; not in the cache (a job builds it)
    u16 want;                     // layers asked for by a hover or a lock (first in line)
    u64 frame;                    // the render frame it was last drawn
} PortraitEntry;

// One worker thread builds one missing layer at a time (registration and crop: portrait_job_run,
// pure image work); the main thread reads the source art before and stores the result after, under
// the game's importer lock (PORTRAIT_DOMAIN), since the games' loaders are shared with the importer.
typedef struct PortraitWorker {
    SDL_Thread *thread;
    SDL_Mutex *mu;
    SDL_Condition *cv;
    PortraitJob job;
    int state;                    // 0 idle, 1 queued (the worker owns the job), 2 done
    bool quit;
} PortraitWorker;

// The theme costume's 2D art (models_theme_art): one per (fighter, art, colour).
#define MAX_THEMEART 768
typedef struct ThemeArtEntry { bool used, pending, failed; u64 key, frame, retry; MeshImage *img; } ThemeArtEntry;

typedef enum SlotKind { SK_BRAWL_F, SK_BRAWL_S, SK_SM4SH_F, SK_SM4SH_S, SK_ULT_F, SK_ULT_S, SK_COUNT } SlotKind;

#define MAX_WP_MODELS 24   // SSB64 weapon kinds x their owners' variants
typedef struct WpEntry { bool used, failed; s32 kind, owner; SSB64WpModel m; MeshGpu *gpu; } WpEntry;

struct Models {
    ModelsPicFn pic_fn;          // the app's own pictures (UI_IMG_APP_PIC)
    void *pic_user;
    const ArtMasks *art_masks;   // the painted masks (the overflow images)
    const ArtFaces *art_faces;   // where the face is in the Ultimate renders (the poster select; NULL: none)
    bool have_rom;
    WpEntry wp[MAX_WP_MODELS]; // SSB64's weapons' models (ssb64_draw_weapons)
    u8 ssb64_fog[3];           // the SSB64 stage being drawn: its fog colour (MPGroundData.fog_color, the star KO's fade)
    FighterEntry f[MAX_FIGHTER_MODELS];
    StageEntry st[MAX_STAGE_MODELS];
    MeleeFighterEntry mf[MAX_MELEE_FIGHTERS];
    MeleeStageEntry ms[MAX_MELEE_STAGES];
    MeleeItemEntry mi[MAX_MELEE_ITEMS];
    struct BrawlHair *fhair[MAX_BRAWL_HAIR];   // per fighter entity: its flower's stalk chain as drawn (brawl_draw_flowers)
    struct BrawlHair *bhair[MAX_BRAWL_HAIR];   // per fighter entity: its cape, hair and tail chains as drawn (brawl_hair.h)
    struct UltSwing *uswing[MAX_BRAWL_HAIR];   // per Ultimate fighter entity: its swing chains as drawn (ult_swing.h)
    u8 *mvis[MAX_MELEE_HAIR];                  // per fighter entity: its joints' JOBJ_HIDDEN as the animations left them
    const void *mvis_model[MAX_MELEE_HAIR];    //   (melee_vis_apply) and the model they are for
    struct MeleeHair *mhair[MAX_MELEE_HAIR];   // per fighter entity: its hair and cape chains as drawn (melee_hair.h)
    BrawlFighterEntry bf[MAX_BRAWL_FIGHTERS];
    BrawlStageEntry bs[MAX_BRAWL_STAGES];
    BrawlArtGpu ba[MAX_BRAWL_ART_MODELS];
    BrawlEnemyGpu en[BEN_KINDS];   // the Subspace Emissary's enemies (--pve-enemy), one per kind the match holds
#ifdef SM_HAVE_SM4SH
    Sm4shFighterEntry sf[MAX_SM4SH_FIGHTERS];
    Sm4shStageEntry ss[MAX_SM4SH_STAGES];
#endif
    UltFighterEntry uf[MAX_ULT_FIGHTERS];
    UltStageEntry us[MAX_ULT_STAGES];
    ImageEntry img[MAX_IMAGES];
    u16 img_hint[4096];           // an id's entry + 1 by a hash of the id (image(): checked, a miss scans)
    MeshImage *white;            // 1x1, for backdrops
    CssSlot css[MODELS_CSS_SLOTS];   // (a port's, then Half n Half's second fighter's: port + SESSION_MAX_PLAYERS)
    SeqSlot seq[MODELS_CSS_SLOTS];
    SeqSlot seq_prev[MODELS_CSS_SLOTS];   // the costume a lock-in's costume change left, still playing while the new one loads (SeqSlot.carried)
    const FSession *s;
    u64 tick;
    ModelsStats stats;
    PortraitEntry pe[MAX_PORTRAITS];
    PortraitWorker pw;
    s32 portrait_effect;          // MODELS_PORTRAIT_*
    bool portrait_game_art;       // the games' own cell art instead of the derived crops
    f64 portrait_clock;           // < 0: the render clock
    // the fighters' colour overlays (models_set_overlay_source)
    ModelsOverlayFn overlay_fn;
    MeshOverlay s4_ovl;          // the Smash 4 fighter being drawn's overlay, set before each of its groups' mesh_draw (one call each)
    bool s4_ovl_on;
    ModelsShakeFn shake_fn;
    void *shake_user;
    ModelsSkeletonFn skeleton_fn;   // SSB64's colour-animation skeleton (models_set_skeleton_source)
    void *skeleton_user;
    ModelsEffectsFn effects_fn;     // the results' live winner box's effects (models_set_effects_source)
    void *effects_user;
    void *overlay_user;
    ModelsFxHooks fx;            // the posed fighters' own effects (models_set_fx: app/vicfx.h)
    // the background importer (NULL: every import runs on the spot, as the tools want)
    Importer *imp;
    s32 prio;                    // the priority lookups request at (IQ_PRIO_*), set around each use
    bool sticky;
    u64 frame;                   // render frames (models_frame): the LRU clock
    size_t budget;               // LRU byte budget
    f64 clock_ms;                // the render clock (models_frame, or models_set_clock)
    f32 sel_delay[MODELS_CSS_SLOTS];   // each port's select motion's wait after a lock-in (models_css_select_delay)
    bool sel_grace;                       // wait 50 ms at least (the shift may come a frame late)
    bool fixed_clock;
    bool prefetch;
    MeshGpu *shadow;             // the blob shadow (shadows_draw), made on first use
    bool shadow_tried;
    // the camera the last match scene drew its fighters with (models_scene_camera): the effects draw
    // with exactly it, so their depth agrees with the models'
    f32 scene_view[16], scene_proj[16];
    bool scene_cam;
    // the lights each game's fighters drew with this frame (models_fighter_lights): the effects light the models
    // the game draws in its fighter's pass (Melee's entrance stand, the revival platform) with them
    MeshView fighter_light[SM_GAME_COUNT];
    bool fighter_lit[SM_GAME_COUNT];
    // the room theme's costume rules (models_set_costume_theme), as written and as label rules
    s32 ncostume;
    ThemeCostume costume[THEME_MAX_COSTUME];
    SkRule rules[THEME_MAX_COSTUME];
    s32 nrules;
    u64 rules_gen;
    bool skins_wanted;           // once rules were on: Ultimate fighters import with their labels
    // the fighter being drawn wears the theme costume (MSLOT_THEME, UI_MODELF_THEME): only then do the rules
    // recolour it (FRONTEND §3.18). True outside the session's draws (the tools, the skin studio); the match,
    // the select screen's and the results' scenes set it per fighter (theme_gate) and put it back.
    bool theme_draw;
    bool kf_any_phase;   // the bumper studio: kf_scene draws in any phase (a match's poses, models_kf_sample)
    // Ultimate's template shots (ult_draw_articles): which special fired each one, learned on first sight
    struct { u32 serial, born; s8 slot; } shot_slot[64];
    struct { u32 serial, born, tick; f32 tip[3]; } hook_tip[8];   // the Links' hookshot: the hook's last tip of each hookshot (ult_draw_hookshot)
    struct { s32 ent; u32 start; f32 pos[3]; f32 facing; } gw_rescue[8];   // Mr. Game & Watch's Fire: where each use's Rescue stands (ult_draw_gw_fire)
    u32 shot_next;
    // the theme costume's 2D art (models_theme_art), least recently drawn out first
    ThemeArtEntry ta[MAX_THEMEART];
    u16 ta_hint[4096];
};

static void portraits_destroy(Models *m);
static void portraits_pump(Models *m);

// The stage select's art (ui_art.h ui_art_set_stage_builder): each game's loader by the session's stage id.
// On an importer thread, the game's domain lock held.
static bool stage_art_build(s32 game, s32 gkind, s32 which, RmImage *out)
{
    memset(out, 0, sizeof *out);
    const char *name = NULL;
    switch (game) {
    case MGAME_SSB64: return ssb64_stage_select_art(gkind, which, out);
    case MGAME_MELEE: name = match_melee_stage(gkind); break;
    case MGAME_BRAWL: name = match_brawl_stage(gkind); break;
    case MGAME_SM4SH: name = match_sm4sh_stage(gkind); break;
    case MGAME_ULTIMATE: name = match_ult_stage(gkind); break;
    default: return false;
    }
    if (gkind >= 0 && !name) return false;   // (NULL with gkind -1: the game's Random art)
    switch (game) {
    case MGAME_MELEE: return melee_stage_select_art(name, which, out);
    // (Brawl's icons carry their frame's edges baked in: the tiles crop the preview instead)
    case MGAME_BRAWL: return brawl_stage_select_art(name, STAGE_ART_PREVIEW, out);
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        Sm4shFs *fs = sm4sh_loader_fs();
        return fs && sm4sh_stage_select_art(fs, name, which, out);
    }
#endif
    case MGAME_ULTIMATE: return ult_stage_select_art(name, which, out);
    default: return false;
    }
}

static void enemy_vfx_attach(Models *m);

#ifdef SM_HAVE_SM4SH
// The Mii heads Ultimate borrows (miihead.h MiiHeadProvider): Smash 4's trophy heads (sm4sh_mii_head_model), when Smash 4 is open.
static bool mii_head_from_sm4sh(s32 cls, bool other, bool hair, RmModel *out)
{
    return sm4sh_mii_head_model(sm4sh_loader_fs(), cls, other, hair, out);
}
#endif

Models *models_create(bool have_rom)
{
    if (!mesh_init()) {
        SDL_Log("models: mesh pass failed to initialize; models disabled");
        return NULL;
    }
    Models *m = calloc(1, sizeof *m);
    if (m) m->theme_draw = true;
    m->have_rom = have_rom;
    m->portrait_clock = -1.0;
    m->prio = IQ_PRIO_HOVER;
    m->budget = (size_t)384 << 20;
    m->prefetch = true;
    u8 px[4] = { 255, 255, 255, 255 };
    RmImage w = { 1, 1, px };
    m->white = mesh_image_upload(&w, false, false);
    ui_art_set_stage_builder(stage_art_build);
#ifdef SM_HAVE_SM4SH
    mii_head_set_provider(mii_head_from_sm4sh);   // (Ultimate's Miis wear Smash 4's guest heads when Smash 4 is present)
#endif
    enemy_vfx_attach(m);   // (the Subspace enemies' effects on bones read their pose through it, drawn or not: a headless run steps effects without draws)
    // Ultimate's hash table is filled on first use: fill it here, before any importer thread hashes.
    (void)ult_hash40("wait");
    return m;
}

static void slot_release(Models *m, AsyncSlot *a);
static bool lock_try(Models *m, s32 dom);
static void lock_release(Models *m, s32 dom);
static u64 job_key(u32 type, const char *name, s32 kind, s32 costume);

#ifdef SM_HAVE_SM4SH
static void miiverse_free(void);   // (the Miiverse stage's posts: below, by models_draw_world_sm4sh)
#endif

static void enemy_vfx_detach(const Models *m);
static void enemy_vfx_attach(Models *m);

void models_destroy(Models *m)
{
    enemy_vfx_detach(m);
#ifdef SM_HAVE_SM4SH
    miiverse_free();
#endif
    if (m && m->shadow) mesh_destroy(m->shadow);
    if (!m) return;
    ui_render_set_hooks(NULL);
    for (int i = 0; i < MAX_BRAWL_ART_MODELS; i++)
        if (m->ba[i].used) {
            if (m->ba[i].gpu) mesh_destroy(m->ba[i].gpu);
            brawl_article_model_free(&m->ba[i].m);
        }
    for (u32 k = 0; k < BEN_KINDS; k++)
        if (m->en[k].tried) {
            if (m->en[k].gpu) mesh_destroy(m->en[k].gpu);
            if (m->en[k].held_gpu) mesh_destroy(m->en[k].held_gpu);
            for (u32 q = 0; q < BEN_WPNS; q++)
                if (m->en[k].wpn_gpu[q]) mesh_destroy(m->en[k].wpn_gpu[q]);
            if (m->en[k].ok) brawl_enemy_model_free(&m->en[k].m);
        }
    for (int i = 0; i < MAX_FIGHTER_MODELS; i++)
        if (m->f[i].used) {
            mesh_destroy(m->f[i].gpu);
            ssb64_fighter_model_free(&m->f[i].m);
            fskin_free(&m->f[i].sk);
        }
    for (int i = 0; i < MAX_WP_MODELS; i++)
        if (m->wp[i].used) mesh_destroy(m->wp[i].gpu);
    for (int i = 0; i < MAX_STAGE_MODELS; i++) {
        mesh_destroy(m->st[i].gpu);
        mesh_image_destroy(m->st[i].wallpaper);
        if (m->st[i].used && !m->st[i].failed) ssb64_stage_model_free(&m->st[i].sm);
    }
    for (int i = 0; i < MAX_THEMEART; i++)
        if (m->ta[i].img) mesh_image_destroy(m->ta[i].img);
    for (int i = 0; i < MAX_MELEE_HAIR; i++) melee_hair_free(m->mhair[i]), free(m->mvis[i]);
    for (int i = 0; i < MAX_BRAWL_HAIR; i++) brawl_hair_free(m->bhair[i]), brawl_hair_free(m->fhair[i]), ult_swing_free(m->uswing[i]);
    for (int i = 0; i < MAX_MELEE_FIGHTERS; i++)
        if (m->mf[i].used) {
            mesh_destroy(m->mf[i].gpu);
            melee_fighter_model_free(&m->mf[i].m);
            fskin_free(&m->mf[i].sk);
        }
    for (int i = 0; i < MAX_MELEE_STAGES; i++) {
        mesh_destroy(m->ms[i].gpu);
        melee_stage_rt_free(m->ms[i].rt);
        mesh_target_destroy(m->ms[i].refl);
        if (m->ms[i].used && !m->ms[i].failed) melee_stage_model_free(&m->ms[i].m);
    }
    for (int i = 0; i < MAX_MELEE_ITEMS; i++) {
        mesh_destroy(m->mi[i].gpu);
        free(m->mi[i].parts);
        if (m->mi[i].am) melee_item_model_free(m->mi[i].am), free(m->mi[i].am);
    }
    // The app destroys its importer first (its last deliveries land in these entries), then this.
    for (int i = 0; i < MAX_BRAWL_FIGHTERS; i++) slot_release(m, &m->bf[i].a);
    for (int i = 0; i < MAX_BRAWL_STAGES; i++) slot_release(m, &m->bs[i].a);
#ifdef SM_HAVE_SM4SH
    for (int i = 0; i < MAX_SM4SH_FIGHTERS; i++) slot_release(m, &m->sf[i].a);
    for (int i = 0; i < MAX_SM4SH_STAGES; i++) slot_release(m, &m->ss[i].a);
#endif
    for (int i = 0; i < MAX_ULT_FIGHTERS; i++) slot_release(m, &m->uf[i].a);
    for (int i = 0; i < MAX_ULT_STAGES; i++) slot_release(m, &m->us[i].a);
    for (int i = 0; i < MAX_IMAGES; i++) mesh_image_destroy(m->img[i].img), mesh_image_destroy(m->img[i].grad);
    mesh_image_destroy(m->white);
    portraits_destroy(m);
    free(m);
    mesh_shutdown();
}

void models_set_importer(Models *m, Importer *imp)
{
    if (m) m->imp = imp;
}

void models_set_budget(Models *m, size_t bytes, bool prefetch)
{
    if (!m) return;
    m->budget = bytes;
    m->prefetch = prefetch;
}

void models_set_clock(Models *m, f64 ms)
{
    if (!m) return;
    m->fixed_clock = true;
    m->clock_ms = ms;
}

void models_set_shake_source(Models *m, ModelsShakeFn fn, void *user)
{
    if (!m) return;
    m->shake_fn = fn;
    m->shake_user = user;
}

void models_set_overlay_source(Models *m, ModelsOverlayFn fn, void *user)
{
    if (!m) return;
    m->overlay_fn = fn;
    m->overlay_user = user;
}

void models_set_effects_source(Models *m, ModelsEffectsFn fn, void *user)
{
    if (!m) return;
    m->effects_fn = fn;
    m->effects_user = user;
}

void models_set_skeleton_source(Models *m, ModelsSkeletonFn fn, void *user)
{
    if (!m) return;
    m->skeleton_fn = fn;
    m->skeleton_user = user;
}

// The colour overlay of fighter entity `i` (models_set_overlay_source), set for the next mesh_draw.
static void fighter_overlay(Models *m, const World *w, s32 i)
{
    MeshOverlay o;
    memset(&o, 0, sizeof o);   // (the sources fill the colour fields; the ink is Ultimate's own: ult_fighter_overlay)
    if (m->overlay_fn && m->overlay_fn(m->overlay_user, w, i, &o)) mesh_set_overlay(&o);
    else mesh_set_overlay(NULL);
}

ModelsStats models_stats(const Models *m) { return m ? m->stats : (ModelsStats){ 0 }; }

// --- the cache ------------------------------------------------------------------------------------

typedef struct CostumeRef CostumeRef;
static bool costume_ref(const Models *m, s32 game, s32 kind, s32 costume, CostumeRef *r);

static void ssb64_measure(FighterEntry *e);
static void melee_measure(MeleeFighterEntry *e);
// The select screen's SSB64 and Melee fighters import on a worker, as the other games' do (FRONTEND §3.13 "Load latency"): the
// cursor's path never loads a model on the render thread. Elsewhere (a match's prewarm, the results, the tools) they load on the
// spot as before. A lookup of an entry still importing returns NULL (and keeps its job wanted), synchronous callers included.
static bool ssbm_async(const Models *m) { return m->imp && m->s && m->s->st.phase == SESSION_CSS; }
static bool ssbm_submit(Models *m, bool melee, s32 kind, s32 costume, u64 *key);
static u32 tag_push(u32 t);
static void tag_pop(u32 o);
static FighterEntry *fighter(Models *m, s32 kind, s32 costume)
{
    FighterEntry *free_e = NULL;
    for (int i = 0; i < MAX_FIGHTER_MODELS; i++) {
        FighterEntry *e = &m->f[i];
        if (e->used && e->kind == kind && e->costume == costume) {
            if (e->pending) {   // (on a worker: ssbm_async)
                importer_touch(m->imp, e->key, m->prio, m->sticky);
                return NULL;
            }
            // costume rules came on after it was loaded without its labels: loaded again (below) with them
            if (m->skins_wanted && !e->failed && !e->sk.tried) {
                m->stats.gpu_bytes -= mesh_gpu_bytes(e->gpu) < m->stats.gpu_bytes ? mesh_gpu_bytes(e->gpu) : m->stats.gpu_bytes;
                mesh_destroy(e->gpu);
                ssb64_fighter_model_free(&e->m);
                fskin_free(&e->sk);
                memset(e, 0, sizeof *e);
                if (!free_e) free_e = e;
                break;
            }
            return e->failed ? NULL : e;
        }
        if (!e->used && !free_e) free_e = e;
    }
    // (SSB64's imports run here, a few ms, unless an importer thread holds the ROM's loader: then next frame)
    if (!m->have_rom || !free_e) return NULL;
    if (ssbm_async(m)) {
        u64 key;
        if (ssbm_submit(m, false, kind, costume, &key)) {
            memset(free_e, 0, sizeof *free_e);
            free_e->used = free_e->pending = true, free_e->key = key, free_e->kind = kind, free_e->costume = costume;
        }
        return NULL;
    }
    if (!lock_try(m, SM_GAME_SSB64)) return NULL;
    FighterEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->kind = kind;
    e->costume = costume;
    char err[256];
    const u64 lt0 = SDL_GetTicksNS();
    bool ok = ssb64_fighter_model_load(&e->m, kind, costume, err, sizeof err);
    lock_release(m, SM_GAME_SSB64);
    if (!ok) {
        SDL_Log("models: fighter %d costume %d: %s", (int)kind, (int)costume, err);
        e->failed = true;
        return NULL;
    }
    if (m->skins_wanted && lock_try(m, SM_GAME_SSB64)) {   // the texture labels (built into the import cache the first time)
        char e2[256] = "";
        e->sk.skin = ssb64_skin_attach(&e->m, kind, 0, costume, true, e2, sizeof e2);
        lock_release(m, SM_GAME_SSB64);
        if (!e->sk.skin) SDL_Log("models: SSB64 fighter %d costume %d: no texture labels (%s)", (int)kind, (int)costume, e2);
    }
    e->sk.tried = m->skins_wanted;
    const u32 ot = tag_push(PS_TAG(MGAME_SSB64, ps_fighter_cls(costume), kind, costume));
    e->gpu = mesh_upload(&e->m.rm);
    tag_pop(ot);
    fskin_upload(e->gpu, &e->sk);
    m->stats.fighters++;
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    m->stats.last_load_ms = e->m.load_ms;
    m->stats.total_load_ms += e->m.load_ms;
    ssb64_measure(e);
    rm_free(&e->m.rm);   // the GPU has it; keep the skeleton, part table and clips
    if (getenv("SM_CSS_LOADLOG")) SDL_Log("cssload: SSB64 fighter %d c%d loaded on the render thread: %.1f ms", (int)kind, (int)costume, (double)(SDL_GetTicksNS() - lt0) * 1e-6);
    return e;
}

// models_set_lazy_stage: a stage's models uploaded without queueing their programs (the SIMPLE graphics never draw them: simplegfx.h)
static bool s_lazy_stage;
void models_set_lazy_stage(bool on) { s_lazy_stage = on; }

static StageEntry *stage(Models *m, s32 gkind)
{
    StageEntry *free_e = NULL;
    for (int i = 0; i < MAX_STAGE_MODELS; i++) {
        StageEntry *e = &m->st[i];
        if (e->used && e->gkind == gkind) return e->failed ? NULL : e;
        if (!e->used && !free_e) free_e = e;
    }
    if (!m->have_rom || !free_e || !lock_try(m, SM_GAME_SSB64)) return NULL;
    StageEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->gkind = gkind;
    SSB64StageModel sm;
    char err[256];
    bool ok = ssb64_stage_model_load(&sm, gkind, err, sizeof err);
    if (!ok) {
        SDL_Log("models: stage %d: %s", (int)gkind, err);
        e->failed = true;
        lock_release(m, SM_GAME_SSB64);
        return NULL;
    }
    mesh_wire_retain(true);   // (a stage keeps its vertices for the match-end wireframe: mesh.h)
    const u32 ot = tag_push(PS_TAG(MGAME_SSB64, PS_STAGE, -1, -1));
    mesh_set_lazy_programs(s_lazy_stage);
    e->gpu = mesh_upload(&sm.rm);
    mesh_set_lazy_programs(false);
    tag_pop(ot);
    mesh_wire_retain(false);
    e->wallpaper = mesh_image_upload(&sm.wallpaper, true, false);
    m->stats.stages++;
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    m->stats.last_load_ms = sm.load_ms;
    m->stats.total_load_ms += sm.load_ms;
    // the GPU has the model and the sprite; the layers' DObjs and streams stay (ssb64_stage_eval)
    e->sm = sm;
    ssb64_stage_model_drop_rm(&e->sm);
    rm_image_free(&e->sm.wallpaper);
    lock_release(m, SM_GAME_SSB64);   // (it was never released: the domain stayed locked by the main thread, and every SSB64 importer job, the match's assets build included, waited on it forever)
    return e;
}

// Melee models load from the disc when it is open (melee_open); a failure is remembered.
static MeleeFighterEntry *melee_fighter(Models *m, s32 kind, s32 costume)
{
    MeleeFighterEntry *free_e = NULL;
    for (int i = 0; i < MAX_MELEE_FIGHTERS; i++) {
        MeleeFighterEntry *e = &m->mf[i];
        if (e->used && e->kind == kind && e->costume == costume) {
            if (e->pending) {   // (on a worker: ssbm_async)
                importer_touch(m->imp, e->key, m->prio, m->sticky);
                return NULL;
            }
            // costume rules came on after it was loaded without its labels: loaded again (below) with them
            if (m->skins_wanted && !e->failed && !e->sk.tried) {
                m->stats.gpu_bytes -= mesh_gpu_bytes(e->gpu) < m->stats.gpu_bytes ? mesh_gpu_bytes(e->gpu) : m->stats.gpu_bytes;
                mesh_destroy(e->gpu);
                melee_fighter_model_free(&e->m);
                fskin_free(&e->sk);
                memset(e, 0, sizeof *e);
                if (!free_e) free_e = e;
                break;
            }
            return e->failed ? NULL : e;
        }
        if (!e->used && !free_e) free_e = e;
    }
    if (!free_e) return NULL;
    if (ssbm_async(m)) {
        u64 key;
        if (ssbm_submit(m, true, kind, costume, &key)) {
            memset(free_e, 0, sizeof *free_e);
            free_e->used = free_e->pending = true, free_e->key = key, free_e->kind = kind, free_e->costume = costume;
        }
        return NULL;
    }
    if (!lock_try(m, SM_GAME_MELEE)) return NULL;
    MeleeFighterEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->kind = kind;
    e->costume = costume;
    char err[256];
    const u64 lt0 = SDL_GetTicksNS();
    bool ok = melee_fighter_model_load(&e->m, kind, costume, err, sizeof err);
    lock_release(m, SM_GAME_MELEE);
    if (!ok) {
        SDL_Log("models: Melee fighter %d costume %d: %s", (int)kind, (int)costume, err);
        e->failed = true;
        return NULL;
    }
    if (m->skins_wanted && lock_try(m, SM_GAME_MELEE)) {   // the texture labels (built into the import cache the first time)
        char e2[256] = "";
        e->sk.skin = melee_skin_attach(&e->m, kind, 0, costume, true, e2, sizeof e2);
        lock_release(m, SM_GAME_MELEE);
        if (!e->sk.skin) SDL_Log("models: Melee fighter %d costume %d: no texture labels (%s)", (int)kind, (int)costume, e2);
    }
    e->sk.tried = m->skins_wanted;
    const u32 ot = tag_push(PS_TAG(MGAME_MELEE, ps_fighter_cls(costume), kind, costume));
    e->gpu = mesh_upload(&e->m.rm);
    tag_pop(ot);
    fskin_upload(e->gpu, &e->sk);
    m->stats.fighters++;
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    m->stats.last_load_ms = e->m.load_ms;
    m->stats.total_load_ms += e->m.load_ms;
    melee_measure(e);
    rm_free(&e->m.rm);
    if (getenv("SM_CSS_LOADLOG")) SDL_Log("cssload: Melee fighter %d c%d loaded on the render thread: %.1f ms", (int)kind, (int)costume, (double)(SDL_GetTicksNS() - lt0) * 1e-6);
    return e;
}

// Kirby's parts hat for copy `hat` in `costume` (melee_kb_copy_model_load), cached with the fighters under Kirby's kind and the
// costume key 1000 + hat * 8 + costume.
static MeleeFighterEntry *melee_kb_copy_fighter(Models *m, s32 hat, s32 costume)
{
    s32 key = 1000 + hat * 8 + costume;
    MeleeFighterEntry *free_e = NULL;
    for (int i = 0; i < MAX_MELEE_FIGHTERS; i++) {
        MeleeFighterEntry *e = &m->mf[i];
        if (e->used && e->kind == MELEE_FT_KIRBY && e->costume == key) return e->failed ? NULL : e;
        if (!e->used && !free_e) free_e = e;
    }
    if (!free_e || !lock_try(m, SM_GAME_MELEE)) return NULL;
    MeleeFighterEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->kind = MELEE_FT_KIRBY;
    e->costume = key;
    e->sk.tried = true;   // (no texture labels: the hat's meshes)
    char err[256];
    bool ok = melee_kb_copy_model_load(&e->m, hat, costume, err, sizeof err);
    lock_release(m, SM_GAME_MELEE);
    if (!ok) {
        SDL_Log("models: Kirby's %d hat, costume %d: %s", (int)hat, (int)costume, err);
        e->failed = true;
        return NULL;
    }
    e->gpu = mesh_upload(&e->m.rm);
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    rm_free(&e->m.rm);
    return e;
}

// Mr. Game & Watch's tint for an article of character `cd` worn by an owner in `costume` (MeleeItemTint): his articles and the
// sausages of Kirby's copy of him.
static bool melee_article_tint(const World *w, const CharData *cd, const MeleeArticle *ar, s32 costume, MeleeItemTint *t)
{
    if (cd && ar && cd->kind == MELEE_FT_KIRBY && (ar->kind == IT_KIRBY_GAMEWATCHCHEF || ar->kind == IT_KIRBY_GAMEWATCHCHEFPAN)) {   // his copy's sausages and pan
        melee_kb_gw_item_tint(world_data(w, SM_GAME_MELEE), ar->special, t);
        return true;
    }
    if (!cd || !ar || cd->kind != MELEE_FT_GAMEWATCH) return false;
    melee_gw_item_tint(world_data(w, SM_GAME_MELEE), ((const MeleeChar *)cd)->ext_attr, ar->special, costume, t);
    return true;
}
static u32 tint_key(const MeleeItemTint *t)
{
    return t ? ((u32)t->dif[0] << 24 | (u32)t->dif[1] << 16 | (u32)t->dif[2] << 8 | t->dif[3]) | 1u : 0;
}

// The model of a Melee article (a fighter's item), from the World's match arena. It needs no disc. tint: Mr. Game & Watch's
// colours (NULL: none); his articles always load animated (their shell's visibility follows the pose).
static MeleeItemEntry *melee_article_entry(Models *m, const World *w, const MeleeArticle *ar, const CharData *cd, s32 article,
                                           const MeleeItemDef *def, const MeleeItemTint *tint)
{
    // a common item (melee_itco.h) is no character's: its key is kind -1 and its own article number
    if (!ar || !ar->article || (!cd && article < MELEE_ART_COMMON)) return NULL;
    s32 kind = cd && article < MELEE_ART_COMMON ? cd->kind : -1;
    u32 tk = tint_key(tint);
    MeleeItemEntry *free_e = NULL;
    for (int i = 0; i < MAX_MELEE_ITEMS; i++) {
        MeleeItemEntry *e = &m->mi[i];
        if (e->used && e->kind == kind && e->article == article && e->tint == tk) return e->failed ? NULL : e;
        if (!e->used && !free_e) free_e = e;
    }
    if (!free_e) return NULL;
    MeleeItemEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->kind = kind;
    e->article = article;
    e->tint = tk;
    MeleeItemModel im;
    char err[256];
    bool anim = (def && def->draw_anim) || tint;
    u32 nst = def && def->load_states ? def->load_states : MELEE_ITEM_STATES;
    bool ok = anim ? melee_item_model_load_anim(&im, world_data(w, SM_GAME_MELEE), ar->article, nst, tint, err, sizeof err)
                   : melee_item_model_load(&im, world_data(w, SM_GAME_MELEE), ar->article, err, sizeof err);
    if (!ok) {
        if (!strstr(err, "no model")) SDL_Log("models: Melee %s article %d: %s", cd && article < MELEE_ART_COMMON ? cd->name : "common", (int)article, err);   // (an effect-only item has none)
        melee_item_model_free(&im);
        e->failed = true;
        return NULL;
    }
    e->gpu = mesh_upload(&im.rm);
    e->nparts = im.nparts;
    e->parts = malloc(sizeof *e->parts * (im.nparts ? im.nparts : 1));
    memcpy(e->parts, im.parts, sizeof *e->parts * im.nparts);
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    m->stats.last_load_ms = im.load_ms;
    m->stats.total_load_ms += im.load_ms;
    if (anim) {   // kept: the tree and the compiled tracks (the mesh is on the GPU now)
        rm_free(&im.rm);
        e->am = malloc(sizeof *e->am);
        *e->am = im;
    } else {
        melee_item_model_free(&im);
    }
    return e;
}

// owner_costume: the costume of the item's owner (Mr. Game & Watch's articles take its colour)
static MeleeItemEntry *melee_item_entry(Models *m, const World *w, const Entity *it, s32 owner_costume)
{
    const CharData *cd = melee_citem(it)->article >= MELEE_ART_COMMON ? NULL : world_char(w, melee_citem(it)->article_chr);
    const MeleeArticle *ar = melee_item_article(w, it);
    MeleeItemTint t;
    bool tinted = melee_article_tint(w, cd, ar, owner_costume, &t);
    return melee_article_entry(m, w, ar, cd, melee_citem(it)->article, melee_item_def(w, it), tinted ? &t : NULL);
}

// Peach's parasol (the article at x48_items[2], It_Kind_Peach_Parasol): not an entity, drawn from her state. Its three
// item motions are the model's state animations 0..2, its attach bone on her part 109 (itpeachparasol.c,
// Item_AttachToParent); motion 1 opens it (its own animation, from her script's command: it stays open through ItemParasolFall), motion 2 folds it.
static const MeleeItemDef kParasolDraw = { .kind = 103, .name = "peach_parasol", .nstates = 3, .load_states = 3, .draw_anim = true };
static void melee_draw_parasol(Models *m, const World *w, const Entity *f, const MeshView *v)
{
    s32 motion;
    f32 item_frame;
    if (!melee_peach_parasol(f, w->tick, &motion, &item_frame)) return;
    const MeleeChar *c = (const MeleeChar *)world_char(w, f->fighter.chr);
    if (!c || c->narticles <= 2) return;
    MeleeItemEntry *ie = melee_article_entry(m, w, &c->articles[2], (const CharData *)c, 2, &kParasolDraw, NULL);
    if (!ie || !ie->am) return;
    MeleeItemModel *am = ie->am;
    Mat43 pals[64];
    if (am->hsd.skin.nslots > 64) return;
    MeleeMtx hm;
    melee_joint_mtx(w, f, 109, &hm);
    f32 att[3][4];
    for (int r = 0; r < 3; r++)
        for (int k = 0; k < 4; k++) att[r][k] = hm.m[r][k];
    // ItemStateTable.anim_id (it_803F74F8): item motion 0 plays none, 1 the model's first animation (opening), 2 its second
    s32 desc = motion == 2 ? 1 : 0;
    f32 frame = motion < 1 ? 0.0F : item_frame;   // its own animation (melee_peach_parasol), holding its last frame
    u32 n = melee_item_model_pose(am, desc, frame, -1.0F, (const f32(*)[4])att, pals, ie->parts);
    for (u32 k = 0; k < am->nmat; k++) mesh_set_part_material(ie->gpu, am->mat_part[k], &am->mat[k]);
    mesh_draw(ie->gpu, ie->parts, n, pals, am->hsd.skin.nslots, v);
    m->stats.draws++;
}

// Samus's Grapple Beam: its link models are joint trees the article's special attributes name (itSamusGrappleAttributes x64 / x68 / x6C
// the three links, x70 the tip) with the animations x74.. / x80.. / x8C.. / x98.. (an animation joint, a material animation joint and a
// shape one, each behind a pointer); cached with the other item models under article keys 2000 + type.
static MeleeItemEntry *melee_gbeam_entry(Models *m, const World *w, const Entity *it, s32 type)
{
    const MeleeArticle *ar = melee_item_article(w, it);
    const CharData *cd = world_char(w, melee_citem(it)->article_chr);
    if (!ar || !ar->special || !cd) return NULL;
    s32 kind = cd->kind, article = 2000 + type;
    MeleeItemEntry *free_e = NULL;
    for (int i = 0; i < MAX_MELEE_ITEMS; i++) {
        MeleeItemEntry *e = &m->mi[i];
        if (e->used && e->kind == kind && e->article == article) return e->failed ? NULL : e;
        if (!e->used && !free_e) free_e = e;
    }
    if (!free_e) return NULL;
    MeleeItemEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->kind = kind;
    e->article = article;
    const DataArena *a = world_data(w, SM_GAME_MELEE);
    const u8 *sp = data_ptr(a, ar->special);
    DataAddr joint = be_u32(sp + 0x64u + 4u * (u32)type);
    DataAddr ap = be_u32(sp + 0x74u + 0xCu * (u32)type), mp = be_u32(sp + 0x78u + 0xCu * (u32)type);
#define ARENA_OK(x) ((x) >= a->base && (x) + 4u <= a->base + a->used)
    DataAddr aj = ARENA_OK(ap) ? be_u32(data_ptr(a, ap)) : 0, mj = ARENA_OK(mp) ? be_u32(data_ptr(a, mp)) : 0;
    if (!ARENA_OK(aj)) aj = 0;
    if (!ARENA_OK(mj)) mj = 0;
#undef ARENA_OK
    MeleeItemModel im;
    char err[256];
    if (!joint || !melee_item_model_load_joint_anim(&im, a, joint, aj, mj, err, sizeof err)) {
        SDL_Log("models: Melee %s grapple link model: %s", cd->name, joint ? err : "no joint");
        melee_item_model_free(&im);
        e->failed = true;
        return NULL;
    }
    e->gpu = mesh_upload(&im.rm);
    e->nparts = im.nparts;
    e->parts = malloc(sizeof *e->parts * (im.nparts ? im.nparts : 1));
    memcpy(e->parts, im.parts, sizeof *e->parts * im.nparts);
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    rm_free(&im.rm);
    e->am = malloc(sizeof *e->am);
    *e->am = im;
    return e;
}

// Sheik's Chain: its link models are joint trees the article's special attributes name (itSeakChain_Attrs.x64_joint for the
// links, x68_joint for the tip); cached with the other item models under article keys 1000 (link) and 1001 (tip).
static MeleeItemEntry *melee_chain_entry_at(Models *m, const World *w, const Entity *it, s32 article, u32 attr_off)
{
    const MeleeArticle *ar = melee_item_article(w, it);
    const CharData *cd = world_char(w, melee_citem(it)->article_chr);
    if (!ar || !ar->special || !cd) return NULL;
    s32 kind = cd->kind;
    MeleeItemEntry *free_e = NULL;
    for (int i = 0; i < MAX_MELEE_ITEMS; i++) {
        MeleeItemEntry *e = &m->mi[i];
        if (e->used && e->kind == kind && e->article == article) return e->failed ? NULL : e;
        if (!e->used && !free_e) free_e = e;
    }
    if (!free_e) return NULL;
    MeleeItemEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->kind = kind;
    e->article = article;
    const DataArena *a = world_data(w, SM_GAME_MELEE);
    DataAddr joint = be_u32(data_ptr(a, ar->special) + attr_off);
    MeleeItemModel im;
    char err[256];
    if (!joint || !melee_item_model_load_joint(&im, a, joint, err, sizeof err)) {
        SDL_Log("models: Melee %s chain link model: %s", cd->name, joint ? err : "no joint");
        melee_item_model_free(&im);
        e->failed = true;
        return NULL;
    }
    e->gpu = mesh_upload(&im.rm);
    e->nparts = im.nparts;
    e->parts = malloc(sizeof *e->parts * (im.nparts ? im.nparts : 1));
    memcpy(e->parts, im.parts, sizeof *e->parts * im.nparts);
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    melee_item_model_free(&im);
    return e;
}

static MeleeItemEntry *melee_chain_entry(Models *m, const World *w, const Entity *it, bool tip)
{
    return melee_chain_entry_at(m, w, it, tip ? 1001 : 1000, tip ? 0x68u : 0x64u);
}

// Link's Hookshot links (itLinkHookshotAttributes.x54 / x58 / x5C: the odd links', the even links' and the tip's joint trees)
static MeleeItemEntry *melee_hook_entry(Models *m, const World *w, const Entity *it, u8 which)
{
    return melee_chain_entry_at(m, w, it, 1010 + which, 0x54u + 4u * (which == 2 ? 2u : (which == 0 ? 0u : 1u)));
}

// Link's / Young Link's arrow trail models (itLinkArrowAttributes x24 / x28: static joint trees, HSD_JObjLoadJoint with no
// animation; Young Link's are the fire arrow's flames)
static MeleeItemEntry *melee_arrow_trail_entry(Models *m, const World *w, const Entity *it, s32 k)
{
    return melee_chain_entry_at(m, w, it, 1020 + k, 0x24u + 4u * (u32)k);
}

static MeleeStageEntry *melee_stage(Models *m, s32 index)
{
    MeleeStageEntry *free_e = NULL;
    for (int i = 0; i < MAX_MELEE_STAGES; i++) {
        MeleeStageEntry *e = &m->ms[i];
        if (e->used && e->index == index) return e->failed ? NULL : e;
        if (!e->used && !free_e) free_e = e;
    }
    if (!free_e || !lock_try(m, SM_GAME_MELEE)) return NULL;
    MeleeStageEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->index = index;
    MeleeStageModel *sm = &e->m;
    char err[256];
    bool ok = melee_stage_model_load(sm, index, err, sizeof err);
    if (!ok) {
        SDL_Log("models: Melee stage %d: %s", (int)index, err);
        melee_stage_model_free(sm);
        e->failed = true;
        lock_release(m, SM_GAME_MELEE);
        return NULL;
    }
    mesh_wire_retain(true);   // (a stage keeps its vertices for the match-end wireframe: mesh.h)
    const u32 ot = tag_push(PS_TAG(MGAME_MELEE, PS_STAGE, -1, -1));
    mesh_set_lazy_programs(s_lazy_stage);
    e->gpu = mesh_upload(&sm->rm);
    mesh_set_lazy_programs(false);
    tag_pop(ot);
    mesh_wire_retain(false);
    if (sm->refl_tex >= 0 && !s_lazy_stage) mesh_programs_want_target(&sm->rm);   // (its parts are also drawn into the reflection's target)
    e->rt = melee_stage_rt_create(sm);
    rm_free(&sm->rm);   // the parts' counts stay for the draw lists
    m->stats.stages++;
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    m->stats.last_load_ms = sm->load_ms;
    m->stats.total_load_ms += sm->load_ms;
    lock_release(m, SM_GAME_MELEE);   // (never released before: see stage())
    return e;
}

// --- matrices ---------------------------------------------------------------------------------------

static RmMtx34 mtx34_mul(const RmMtx34 *a, const RmMtx34 *b)
{
    RmMtx34 r;
    for (int i = 0; i < 3; i++)
        for (int c = 0; c < 4; c++)
            r.m[i][c] = a->m[i][0] * b->m[0][c] + a->m[i][1] * b->m[1][c] + a->m[i][2] * b->m[2][c] + (c == 3 ? a->m[i][3] : 0.0F);
    return r;
}

static RmMtx34 mtx34_inverse(const RmMtx34 *a)
{
    const f32(*m)[4] = a->m;
    RmMtx34 r;
    memset(&r, 0, sizeof r);
    f32 c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1], c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2], c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    f32 det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    if (fabsf(det) < 1e-12F) {
        r.m[0][0] = r.m[1][1] = r.m[2][2] = 1.0F;
        return r;
    }
    f32 id = 1.0F / det;
    r.m[0][0] = c00 * id, r.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * id, r.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * id;
    r.m[1][0] = c01 * id, r.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * id, r.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * id;
    r.m[2][0] = c02 * id, r.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * id, r.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * id;
    for (int i = 0; i < 3; i++) r.m[i][3] = -(r.m[i][0] * m[0][3] + r.m[i][1] * m[1][3] + r.m[i][2] * m[2][3]);
    return r;
}

// --- Smash 4's and Ultimate's articles: what they share ---------------------------------------------

// The port of the fighter an article belongs to (its costume and theme): the owner when it is that character's
// fighter (a reflect hands the article over: then the first fighter of its character), -1 none.
static s32 article_port(const World *w, const Entity *e, CharId chr)
{
    s32 own = e->link.owner >= 0 ? (s32)(e->link.owner & 0xFF) : -1, port = -1;
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *f = &w->entities[i];
        if (f->kind != SM_KIND_FIGHTER || f->fighter.chr != chr) continue;
        if (i == own) return f->fighter.port;
        if (port < 0) port = f->fighter.port;
    }
    return port;
}

// An article's root: its position (blended from the previous tick's when the slot holds the same article:
// Link.serial), turned the way its hitboxes are placed (ult_article_place, sm4sh_weapon_place: the top node's
// local z runs back along the facing and its x out of the screen, a turn about y by -90 degrees times the
// facing). *lerp: the previous tick's state is the same article's.
static RmMtx34 article_root(const World *w, const World *prev, f32 alpha, s32 i, s32 lr, bool *lerp)
{
    const Entity *e = &w->entities[i];
    Vec3 p = e->posture.pos;
    *lerp = false;
    if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind && prev->entities[i].game == e->game &&
        prev->entities[i].link.serial == e->link.serial) {
        Vec3 q = prev->entities[i].posture.pos;
        p = (Vec3){ q.x + (p.x - q.x) * alpha, q.y + (p.y - q.y) * alpha, q.z + (p.z - q.z) * alpha };
        *lerp = true;
    }
    f32 s = lr < 0 ? -1.0F : 1.0F;
    RmMtx34 r = { { { 0.0F, 0.0F, -s, p.x }, { 0.0F, 1.0F, 0.0F, p.y }, { s, 0.0F, 0.0F, p.z } } };
    return r;
}

// --- framing (measured on the importer thread) ------------------------------------------------------

static void framing_init(Framing *fr) { *fr = (Framing){ 1e30F, -1e30F, 0.0F, false }; }

// Grow a framing by the vertices of `parts` skinned by `pal` (npal slots; Mat43 m[column][row]).
static void framing_add(Framing *fr, const RmModel *rm, const u32 *parts, u32 np, const Mat43 *pal, u32 npal)
{
    for (u32 i = 0; i < np; i++) {
        if (parts[i] >= rm->np) continue;
        const RmPart *p = &rm->p[parts[i]];
        for (u32 d = p->first_draw; d < p->first_draw + p->ndraws && d < rm->nd; d++) {
            const RmDraw *dr = &rm->d[d];
            for (u32 v = dr->first; v < dr->first + dr->count && v < rm->nv; v++) {
                const RmVertex *vx = &rm->v[v];
                if (vx->bone >= npal) continue;
                const Mat43 *mm = &pal[vx->bone];
                f32 x = vx->pos[0] * mm->m[0][0] + vx->pos[1] * mm->m[1][0] + vx->pos[2] * mm->m[2][0] + mm->m[3][0];
                f32 y = vx->pos[0] * mm->m[0][1] + vx->pos[1] * mm->m[1][1] + vx->pos[2] * mm->m[2][1] + mm->m[3][1];
                f32 z = vx->pos[0] * mm->m[0][2] + vx->pos[1] * mm->m[1][2] + vx->pos[2] * mm->m[2][2] + mm->m[3][2];
                if (y < fr->ybot) fr->ybot = y;
                if (y > fr->ytop) fr->ytop = y;
                f32 r2 = x * x + z * z;
                if (r2 > fr->radius * fr->radius) fr->radius = sqrtf(r2);
                fr->ok = true;
            }
        }
    }
}

#define FRAMING_SAMPLES 4   // frames of the wait loop measured (its start, then evenly through it)
#define TAUNT_SAMPLES 8     // frames of a taunt measured (does it stay in the panel?)

// The extent of a Brawl demo motion over `samples` frames spread through it.
static void brawl_framing(BrawlFighterModel *fm, s32 demo, s32 samples, Framing *fr)
{
    framing_init(fr);
    u32 nb = fm->mdl.nbones, ns = fm->mdl.skin.nslots;
    if (nb > SM_MAX_BONES || ns > RM_MAX_BONES) return;
    RmMtx34 *world = malloc(sizeof *world * (nb ? nb : 1));
    Mat43 *pal = malloc(sizeof *pal * (ns ? ns : 1));
    u32 *parts = malloc(sizeof *parts * (fm->mdl.ndraws ? fm->mdl.ndraws : 1));
    f32 len = brawl_demo_length(fm, demo);
    for (s32 s = 0; s < samples; s++) {
        s32 sub = -1;
        const char *anim = NULL;
        f32 frame = 0.0F;
        brawl_demo_pose(fm, demo, len * (f32)s / (f32)samples, (Vec3){ 0, 0, 0 }, 0.0F, 1.0F, world, &sub, &anim, &frame);
        brawl_model_palette(fm, world, pal);
        u32 n = brawl_model_parts(fm, sub, anim, frame, parts);
        framing_add(fr, &fm->rm, parts, n, pal, ns);
    }
    free(world), free(pal), free(parts);
}

#ifdef SM_HAVE_SM4SH
static void sm4sh_framing(Sm4shFighterModel *fm, const Sm4shDemoClips *demo, s32 d, s32 samples, Framing *fr)
{
    framing_init(fr);
    u32 nb = fm->nbones, ns = fm->skin.nslots;
    if (nb > 1024 || fm->ngroups > 4096) return;
    RmMtx34 *world = malloc(sizeof *world * (nb ? nb : 1));
    Mat43 *pal = malloc(sizeof *pal * (ns ? ns : 1)), *local = malloc(sizeof *local * RM_MAX_BONES);
    u32 *groups = malloc(sizeof *groups * (fm->ngroups ? fm->ngroups : 1));
    for (s32 s = 0; s < samples; s++) {
        if (!sm4sh_demo_pose(fm, demo, d, demo->len[d] * (f32)s / (f32)samples, world))
            for (u32 b = 0; b < nb; b++) world[b] = fm->bind[b];
        sm4sh_model_palette(fm, world, pal);
        u32 n = sm4sh_model_groups(fm, groups);
        for (u32 i = 0; i < n; i++) {
            const Sm4shPaletteGroup *g = &fm->group[groups[i]];
            if (g->n > RM_MAX_BONES) continue;
            sm4sh_model_group_palette(fm, groups[i], pal, local);
            framing_add(fr, &fm->rm, &g->part, 1, local, g->n);
        }
    }
    free(world), free(pal), free(local), free(groups);
}
#endif

static void ult_framing(UltFighterModel *fm, s32 mi, s32 samples, Framing *fr)
{
    framing_init(fr);
    u32 nb = fm->m.nbones, ns = fm->m.skin.nslots;
    if (!nb || nb > 1024 || ns > RM_MAX_BONES) return;
    RmMtx34 *world = malloc(sizeof *world * nb);
    Mat43 *pal = malloc(sizeof *pal * (ns ? ns : 1));
    u32 *parts = malloc(sizeof *parts * (fm->m.nmesh ? fm->m.nmesh : 1));
    f32 len = mi >= 0 ? ult_fighter_motion_length(fm, mi) : 0.0F;
    for (s32 s = 0; s < samples; s++) {
        f32 t = len * (f32)s / (f32)samples;
        ult_fighter_demo_pose(fm, mi, t, 0.0F, world);
        ult_model_palette(&fm->m, world, pal);
        u32 n = ult_fighter_model_parts(fm, mi, t, 0.0F, parts);
        framing_add(fr, &fm->m.rm, parts, n, pal, ns);
    }
    free(world), free(pal), free(parts);
}

// The panel's framing (css_scene): the wait pose's height span or turning radius (whichever needs
// more at the panel's aspect) times FRAME_MARGIN fills it. PANEL_ASPECT is the select screen's
// panel's (ui/css.c: 74 wide, ~48 tall), for judging taunts before any panel is drawn.
#define FRAME_MARGIN 1.12F
#define PANEL_ASPECT 1.5F

static f32 framing_half(const Framing *fr, f32 aspect)
{
    f32 half = (fr->ytop - fr->ybot) * 0.5F;
    if (fr->radius / aspect > half) half = fr->radius / aspect;
    return half * FRAME_MARGIN;
}

// How far a taunt leaves the panel framed on the wait pose: <= 1 stays inside. The up taunt is the
// selected pose unless it leaves by more than TAUNT_SLACK (Mario's Super Mushroom in Brawl and Smash
// 4 makes him three times his size); then the side taunt, then the down one, else the least bad.
#define TAUNT_SLACK 1.2F
static f32 taunt_overflow(const Framing *wait, const Framing *t)
{
    if (!wait->ok || !t->ok) return t->ok ? 1.0F : 1e9F;
    f32 hh = framing_half(wait, PANEL_ASPECT), cy = (wait->ytop + wait->ybot) * 0.5F;
    if (hh < 1e-3F) return 1.0F;
    f32 up = (t->ytop - cy) / hh, down = (cy - t->ybot) / hh, side = t->radius / (hh * PANEL_ASPECT);
    f32 o = up > down ? up : down;
    return o > side ? o : side;
}

// The taunt to pose with (0 up, 1 side, 2 down; -1 none), from each one's extent (NULL: missing).
static s8 taunt_pick(const Framing *wait, const Framing *t[3])
{
    s32 best = -1;
    f32 best_o = 1e30F;
    for (s32 k = 0; k < 3; k++) {
        if (!t[k]) continue;
        f32 o = taunt_overflow(wait, t[k]);
        if (o <= TAUNT_SLACK) return (s8)k;
        if (o < best_o) best_o = o, best = k;
    }
    return (s8)best;
}

// The Ultimate motions the menus play, warmed on the importer thread so drawing them reads nothing.
static const char *const kUltMenuMotions[] = { "wait", "appeal_hi_r", "appeal_s_r", "appeal_lw_r", "win_1", "win_1_wait", "lose" };

// --- the themes' recolour of the games labelled through skinbuild.h (FRONTEND §3.18) ---------------------

// A vanilla Brawl fighter's cache name ("mario"), the key of its labels; NULL for another kind.
static const char *brawl_kind_name(s32 kind)
{
    for (int i = 0; i < BRAWL_NFIGHTERS; i++)
        if (kBrawlFighters[i].kind == kind) return kBrawlFighters[i].name;
    return NULL;
}

// The skin's region maps and flat draws onto the uploaded model (the CPU copies of the maps go).
static void fskin_upload(MeshGpu *g, FighterSkin *fs)
{
    SkSkin *s = fs->skin;
    if (!s || !g) return;
    for (u32 i = 0; i < s->nmaps; i++) {
        mesh_set_regions(g, s->map[i].tex, s->map[i].map.ids, s->map[i].map.w, s->map[i].map.h);
        free(s->map[i].map.ids);
        s->map[i].map.ids = NULL;
    }
    mesh_set_draw_regions(g, s->draw_region, s->ndraws);
}

static void fskin_free(FighterSkin *fs)
{
    skb_skin_free(fs->skin);
    free(fs->xf);
    memset(fs, 0, sizeof *fs);
}

// Whether a match's fighter of `port` wears the theme costume (MSLOT_THEME): the rules recolour only it. A scene
// without a descriptor (the tools') keeps the rules on.
static void theme_gate(Models *m, const MatchDesc *d, s32 port)
{
    m->theme_draw = !d || (port >= 0 && port < SESSION_MAX_PLAYERS && (d->slot[port].flags & MSLOT_THEME));
}

// The room theme's costume rules as this fighter's region transforms, for the next mesh_draw.
static void fskin_recolor(Models *m, FighterSkin *fs)
{
    if (!m->nrules || !fs->skin || !m->theme_draw) return;
    const SkLabels *l = &fs->skin->lab;
    if (fs->xf_gen != m->rules_gen || !fs->xf) {
        free(fs->xf);
        fs->xf = malloc(sizeof *fs->xf * SK_XF * (l->nreg + 1));
        sk_transforms(sk_taxonomy(), l, (const f32(*)[3])fs->skin->mean, fs->skin->count, m->rules, m->nrules, fs->xf);
        fs->xf_gen = m->rules_gen;
    }
    mesh_set_recolor(fs->xf, l->nreg + 1);
}

// --- the suits and the sunglasses (suitdraw.h): the room theme's props on every fighter of a match ------------------------
// A match's fighter draw sets the context around its body's draw (suit_ctx_begin / suit_ctx_end); the game's draw_posed asks for
// the fighter costume's suit (suit_of), hides its cloth around the body's mesh_draw and draws the rest after it (suit_after).
// Presentation only.
static struct { bool on; s32 ent; u32 tick; } s_suit_ctx;
typedef struct SuitDrawn SuitDrawn;
static ModelsSuitHooks s_suit_hooks;
void models_set_suit_hooks(const ModelsSuitHooks *h)
{
    if (h) s_suit_hooks = *h;
    else memset(&s_suit_hooks, 0, sizeof s_suit_hooks);
}
static bool suit_on(void) { return s_suit_hooks.on && s_suit_hooks.get && s_suit_hooks.on(); }
static void suit_ctx_begin(const World *w, s32 i)
{
    s_suit_ctx.on = suit_on(), s_suit_ctx.ent = i, s_suit_ctx.tick = w ? (u32)w->tick : 0;
}
static void suit_ctx_end(void) { s_suit_ctx.on = false; }
// The select screen's panel and the portrait bakes: the props with the glasses following the head joint (their poses move the head; a match's draw is the same
// but for that), set around the draw.
static void suit_ctx_posed(bool on, s32 ent, u32 tick)
{
    s_suit_ctx.on = on && suit_on(), s_suit_ctx.ent = ent, s_suit_ctx.tick = tick;
    if (s_suit_hooks.carry) s_suit_hooks.carry(s_suit_ctx.on);
}

// The fighter costume's suit (a game's kind, or the model's name; slot: the costume's files'), NULL outside a match fighter's
// draw or while it builds.
static SuitDrawn *suit_lookup(s32 game, s32 kind, const char *name, s32 slot) { return suit_on() ? s_suit_hooks.get(game, kind, name, slot) : NULL; }
static SuitDrawn *suit_of(s32 game, s32 kind, const char *name, s32 slot) { return s_suit_ctx.on ? suit_lookup(game, kind, name, slot) : NULL; }
static const Mat43 *suit_body_palette(const SuitDrawn *sd, const Mat43 *pal, u32 n) { return sd ? s_suit_hooks.body_palette(sd, pal, n) : pal; }
static void suit_body_end(void)
{
    if (s_suit_hooks.body_end) s_suit_hooks.body_end();
}

// While the match loads: each player's suit asked for (built in the background; the match doesn't wait for it).
static void suit_prefetch(s32 game, s32 kind, s32 costume)
{
    if (!suit_on()) return;
    const char *name = NULL;
#ifdef SM_HAVE_SM4SH
    if (game == MGAME_SM4SH) name = kind >= 0 && kind < SM4SH_NKINDS_V117 ? kSm4shKindNamesV117[kind] : NULL;
#endif
    if (game == MGAME_ULTIMATE) name = kind >= 0 && kind < ULT_NKINDS ? kUltKindNames[kind] : NULL;
    if ((game == MGAME_SM4SH || game == MGAME_ULTIMATE) && !name) return;
    (void)suit_lookup(game, kind, name, costume);
}

// Before the body's draw (gpu: the model the players share): its hidden cloth left out.
static void suit_before(const SuitDrawn *sd, const MeshGpu *gpu)
{
    if (sd) s_suit_hooks.body_begin(sd, gpu);
}

// After it: the shell with the body's parts and palette, the skirt from the joints the palette came from, the glasses.
static void suit_after(SuitDrawn *sd, const u32 *parts, u32 n, const Mat43 *pal, u32 npal, const RmMtx34 *world, u32 nworld, const MeshView *v)
{
    suit_body_end();
    if (sd) s_suit_hooks.after(sd, s_suit_ctx.ent + 16 * (s32)s_bake_body, s_suit_ctx.tick, parts, n, pal, npal, world, nworld, -1e30F, v);
}

// --- the background importer's jobs -------------------------------------------------------------------

#define JOB_IMAGE SK_COUNT
#define JOB_CELLART (SK_COUNT + 1)
#define JOB_THEMEART (SK_COUNT + 2)   // (its own job type: themeart_run)
#define JOB_SSB64_F (SK_COUNT + 3)    // an SSB64 fighter on a worker (ssbm_async: the select screen's)
#define JOB_MELEE_F (SK_COUNT + 4)    // a Melee fighter, likewise

// --- cell art (FRONTEND §3.13): synthetic UI image ids for SSB64's portraits with their frame and name cut away ---
#define CELLART_ID0 0xF0000000u
#define MAX_CELLART 64
typedef struct CellArt { u64 key; s32 game, art, kind; } CellArt;
static CellArt s_cellart[MAX_CELLART];
static u32 s_ncellart;

static bool render_hint(u32 id, bool have_rom, f32 hint[3]);

typedef struct ModelJob {
    ImportTask t;                // first: the importer's view
    Models *m;
    u8 type;                     // SlotKind, or JOB_IMAGE
    s32 kind, costume;
    char name[48];
    u32 img_id;
    f32 hint[3];                 // an Ultimate render's gradient hint (render_hint), on the worker
    bool has_hint;
    bool have_rom, ok;
    char err[256];
    Framing fr;
    s8 taunt;
    union {
        BrawlFighterModel bf;
        BrawlStageModel bs;
#ifdef SM_HAVE_SM4SH
        struct { Sm4shFighterModel m; Sm4shDemoClips demo; RmMtx34 *rel; Sm4shArticleMotions am; } sf;
        Sm4shStageModel ss;
#endif
        UltFighterModel uf;
        UltStageModel us;
        RmImage img;
        FighterEntry f64;        // JOB_SSB64_F: the entry as the worker made it (loaded, labelled, measured; its RmModel for the upload)
        MeleeFighterEntry mf;    // JOB_MELEE_F
    } r;
    u32 cellart;                 // JOB_CELLART: its s_cellart index
    char path[1024];             // JOB_IMAGE of a stage render (UI_IMG_STAGE_RENDER): its file
    bool want_skin;              // SK_ULT_F: attach the texture labels (ult_skin.h); SK_BRAWL_F, SK_SM4SH_F: skinbuild.h's
    bool article;                // SK_SM4SH_F, SK_ULT_F: a weapon's model "<fighter>/<article>" (its own c<NN>, else c00)
    UltSkin *uskin;
    SkSkin *gskin;
} ModelJob;

static u64 job_key(u32 type, const char *name, s32 kind, s32 costume)
{
    struct { u32 type; s32 kind, costume; u32 pad; u64 pack; char name[48]; } k;
    memset(&k, 0, sizeof k);
    k.type = type, k.kind = kind, k.costume = costume;
    if (name) snprintf(k.name, sizeof k.name, "%s", name);
    return sm_hash64(&k, sizeof k, 0x4D4F444C4A4F42ull);
}

// A roster entry's costume `costume` as the files it is: the fighter folder, the costume slot in it, its UI art number
// and name.
struct CostumeRef { const char *name; s32 slot, ui; const char *ui_name; };
static bool costume_ref(const Models *m, s32 game, s32 kind, s32 costume, CostumeRef *r)
{
    memset(r, 0, sizeof *r);
    r->slot = r->ui = costume;
    if (game == MGAME_ULTIMATE && kind >= 0 && kind < ULT_NKINDS) r->name = kUltKindNames[kind];
#ifdef SM_HAVE_SM4SH
    if (game == MGAME_SM4SH && kind >= 0 && kind < SM4SH_NKINDS_V117) r->name = kSm4shKindNamesV117[kind];
#endif
    const SessionContent *c = m && m->s ? m->s->content : NULL;
    s32 e = c ? session_roster_find(c, game, kind) : -1;
    if (e >= 0) {
        SessionCostume cs = session_costume(c, e, costume);
        r->slot = cs.slot;
        r->ui = cs.ui >= 0 ? cs.ui : cs.slot;
    }
    if (!r->ui_name && r->name && game == MGAME_ULTIMATE) r->ui_name = ult_ui_name(r->name);
#ifdef SM_HAVE_SM4SH
    if (!r->ui_name && r->name && game == MGAME_SM4SH) r->ui_name = r->name;
#endif
    return r->name != NULL;
}

// The kind of a game's fighter folder name (the results screens and the match name fighters by folder).
static s32 kind_by_name(s32 game, const char *name)
{
    if (!name) return -1;
    if (game == MGAME_ULTIMATE)
        for (s32 k = 0; k < ULT_NKINDS; k++)
            if (!strcmp(kUltKindNames[k], name)) return k;
#ifdef SM_HAVE_SM4SH
    if (game == MGAME_SM4SH)
        for (s32 k = 0; k < SM4SH_NKINDS_V117; k++)
            if (!strcmp(kSm4shKindNamesV117[k], name)) return k;
#endif
    return -1;
}

static s32 kind_domain(u8 k)
{
    return k == SK_BRAWL_F || k == SK_BRAWL_S ? SM_GAME_BRAWL : k == SK_SM4SH_F || k == SK_SM4SH_S ? SM_GAME_SM4SH : SM_GAME_ULTIMATE;
}

static bool is_stage_art(u32 id) { return id >= UI_IMG_STAGE(0, 0) && id < UI_IMG_STAGE_THUMB(MGAME_COUNT, 0); }

// The game whose data a UI image comes from (uidl.h's id ranges).
static s32 image_domain(u32 id)
{
    if (is_stage_art(id)) return (s32)(((id - UI_IMG_STAGE(0, 0)) & 0x7FFu) >> 8) + 1;   // (ManifestGame + 1)
    if (id >= UI_IMG_EVENT(0, 0) && id <= UI_IMG_EVENT(0xF, 0xF)) return SM_GAME_BRAWL;   // (the special events' silhouettes: sevent.h)
    if (id >= UI_IMG_SERIES(0, 0) && id < UI_IMG_SERIES(5, 0)) return (s32)((id - UI_IMG_SERIES(0, 0)) / 0x200u) + 1;   // (ManifestGame + 1)
    if (id >= UI_IMG_COUNTDOWN(0, 0) && id < UI_IMG_COUNTDOWN(5, 0)) return (s32)((id - UI_IMG_COUNTDOWN(0, 0)) >> 8) + 1;
    if ((id >= UI_IMG_BRAWL_PORTRAIT(0) && id < UI_IMG_BRAWL_PORTRAIT(64)) || (id >= UI_IMG_BRAWL_RENDER(0, 0) && id < UI_IMG_BRAWL_FACE(64, 0)) ||
        (id >= UI_IMG_BRAWL_ZAKO_BAR && id <= UI_IMG_BRAWL_ZAKO_LIT(0xFF)) ||   // (the Subspace enemy panel's: hud_sse.c)
        (id >= UI_IMG_BRAWL_BOSS_PANEL(0, 0) && id <= UI_IMG_BRAWL_BOSS_PANEL(0x3F, 0xF)))   // (the bosses' gauge's; its bar's pieces are in the range above)
        return SM_GAME_BRAWL;
    if (id >= UI_IMG_ULT_ICON(0, 0) && id < UI_IMG_ULT_RENDER(0, 0) + 0x800u) return SM_GAME_ULTIMATE;
    if (id >= UI_IMG_SM4SH_ICON(0, 0) && id < UI_IMG_SM4SH_STOCK(128, 0)) return SM_GAME_SM4SH;
    if ((id >= UI_IMG_MELEE_PORTRAIT(0) && id < UI_IMG_MELEE_PORTRAIT(64)) || (id >= UI_IMG_MELEE_RENDER(0, 0) && id < UI_IMG_MELEE_STOCK(64, 0)) ||
        (id >= UI_IMG_MELEE_TAG(0, 0) && id <= UI_IMG_MELEE_TAG(31, 1)))
        return SM_GAME_MELEE;
    return SM_GAME_SSB64;
}

// The main thread's hold on a game's importer state (SSB64's and Melee's synchronous imports): false
// while an importer thread has it, and the caller shows its placeholder this frame.
static bool lock_try(Models *m, s32 dom) { return importer_try_lock(m->imp, dom); }
static void lock_release(Models *m, s32 dom) { importer_unlock(m->imp, dom); }

// --- cell art (FRONTEND §3.13): SSB64's portraits for the theme costume's 2D art -------------------------
//
// Built on the importer (the game's lock held) and kept in the import cache as "ssb64/cellart/..." keyed by the
// game's ROM and CELLART_VERSION (bump it when what is built changes): the game's own portrait (45x43, the
// fighter's name baked in along the top and a frame: both cut away, claim ssb64.art.portrait-name), enlarged 4x
// by pixel replication so the cells show crisp pixels rather than a blur.
#define CELLART_VERSION 11u

static bool cellart_crop(RmImage *im, u32 x0, u32 y0, u32 x1, u32 y1)
{
    if (x1 > im->w || y1 > im->h || x1 <= x0 || y1 <= y0) return false;
    u32 w = x1 - x0, h = y1 - y0;
    u8 *px = malloc((size_t)w * h * 4);
    if (!px) return false;
    for (u32 y = 0; y < h; y++) memcpy(px + (size_t)y * w * 4, im->rgba + ((size_t)(y0 + y) * im->w + x0) * 4, (size_t)w * 4);
    free(im->rgba);
    im->rgba = px, im->w = w, im->h = h;
    return true;
}

static bool cellart_enlarge(RmImage *im, u32 k)
{
    u32 w = im->w * k, h = im->h * k;
    u8 *px = malloc((size_t)w * h * 4);
    if (!px) return false;
    for (u32 y = 0; y < h; y++)
        for (u32 x = 0; x < w; x++) memcpy(px + ((size_t)y * w + x) * 4, im->rgba + ((size_t)(y / k) * im->w + x / k) * 4, 4);
    free(im->rgba);
    im->rgba = px, im->w = w, im->h = h;
    return true;
}

static bool cellart_build(void *user, RmImage *out)
{
    const CellArt *a = user;
    memset(out, 0, sizeof *out);
    if (a->game != MGAME_SSB64) return false;
    bool ok = ssb64_portrait_load(a->kind, out);
    // the frame (column 0, row 0, column 44) and the name along the top (rows 1..9)
    if (ok && out->w == 45 && out->h == 43) ok = cellart_crop(out, 1, 10, 44, 43);
    return ok && cellart_enlarge(out, 4);
}

static bool cellart_load(const CellArt *a, RmImage *out)
{
    const u64 src = a->game == MGAME_SSB64 ? ssb64_rom_source() : 0;
    if (!src) return cellart_build((void *)a, out);
    char item[160];
    snprintf(item, sizeof item, "%d/%s/%s/%d/%d/%d", (int)a->art, "", "", (int)a->kind, 0, 0);
    SmCacheKey k = { "ssb64", "cellart", item, sm_cache_mix(src, CELLART_VERSION), CELLART_VERSION };
    bool ok = rm_cache_image(&k, cellart_build, (void *)a, out, NULL);
    const char *dump = getenv("SM_CELLART_DUMP");   // a folder to write each one into, for looking at them
    if (ok && dump && *dump) {
        char p[1400];
        snprintf(p, sizeof p, "%s/ssb64_%d_%d.png", dump, (int)a->art, (int)a->kind);
        rm_write_png(p, out->rgba, out->w, out->h);
    }
    return ok;
}

static void job_run(ImportTask *t)
{
    ModelJob *j = (ModelJob *)t;
    switch (j->type) {
    case SK_BRAWL_F:
        j->ok = brawl_fighter_model_load(&j->r.bf, j->kind, j->costume, j->err, sizeof j->err);
        if (j->ok) {
            brawl_framing(&j->r.bf, BRAWL_DEMO_WAIT, FRAMING_SAMPLES, &j->fr);
            Framing tf[3];
            const Framing *tp[3] = { NULL, NULL, NULL };
            for (s32 k = 0; k < 3; k++)
                if (brawl_demo_length(&j->r.bf, BRAWL_DEMO_APPEAL_HI + k) > 0.0F) {
                    brawl_framing(&j->r.bf, BRAWL_DEMO_APPEAL_HI + k, TAUNT_SAMPLES, &tf[k]);
                    tp[k] = &tf[k];
                }
            j->taunt = taunt_pick(&j->fr, tp);
            if (j->want_skin) {   // the texture labels (built into the import cache the first time)
                char e[256] = "";
                const char *nm = brawl_kind_name(j->kind);
                j->gskin = brawl_skin_attach(&j->r.bf, nm, j->costume, true, e, sizeof e);
                if (!j->gskin) SDL_Log("models: Brawl %s c%02d: no texture labels (%s)", nm ? nm : j->name, (int)j->costume, e);
            }
        }
        break;
    case SK_BRAWL_S:
        j->ok = brawl_stage_model_load(&j->r.bs, j->name, j->err, sizeof j->err);
        if (!j->ok) brawl_stage_model_free(&j->r.bs);
        break;
#ifdef SM_HAVE_SM4SH
    case SK_SM4SH_F: {
        Sm4shFs *fs = sm4sh_loader_fs();
        Sm4shFighterModel *fm = &j->r.sf.m;
        if (j->article) {   // a weapon: its costume's own model (most have only c00), its animations; no menus, no labels
            j->ok = fs && sm4sh_fighter_model_import(fs, j->name, j->costume, fm, j->err, sizeof j->err);
            if (!j->ok && fs && j->costume) {
                sm4sh_fighter_model_free(fm);
                j->ok = sm4sh_fighter_model_import(fs, j->name, 0, fm, j->err, sizeof j->err);
            }
            if (!j->ok) break;
            j->err[0] = 0;
            char owner[48];
            snprintf(owner, sizeof owner, "%s", j->name);
            char *art = strchr(owner, '/');
            if (art) {
                *art++ = 0;
                sm4sh_article_motions_load(fs, owner, art, fm->costume, &j->r.sf.am);
            }
            break;
        }
        j->ok = fs && sm4sh_fighter_model_import(fs, j->name, j->costume, fm, j->err, sizeof j->err);
        if (!j->ok) break;
        if (!sm4sh_demo_load(fs, j->name, j->costume, &j->r.sf.demo))
            snprintf(j->err, sizeof j->err, "no results or select-screen motions");
        j->r.sf.rel = malloc(sizeof *j->r.sf.rel * (fm->nbones ? fm->nbones : 1));
        for (u32 b = 0; b < fm->nbones; b++) {
            s16 p = fm->parent[b];
            if (p >= 0 && (u32)p < fm->nbones) {
                RmMtx34 ip = mtx34_inverse(&fm->bind[p]);
                j->r.sf.rel[b] = mtx34_mul(&ip, &fm->bind[b]);
            } else {
                j->r.sf.rel[b] = fm->bind[b];
            }
        }
        sm4sh_framing(fm, &j->r.sf.demo, SM4SH_DEMO_WAIT, FRAMING_SAMPLES, &j->fr);
        Framing tf[3];
        const Framing *tp[3] = { NULL, NULL, NULL };
        for (s32 k = 0; k < 3; k++)
            if (j->r.sf.demo.clip[SM4SH_DEMO_APPEAL_HI + k]) {
                sm4sh_framing(fm, &j->r.sf.demo, SM4SH_DEMO_APPEAL_HI + k, TAUNT_SAMPLES, &tf[k]);
                tp[k] = &tf[k];
            }
        j->taunt = taunt_pick(&j->fr, tp);
        if (j->want_skin) {   // the texture labels (built into the import cache the first time)
            char e[256] = "";
            j->gskin = sm4sh_skin_attach(fm, j->name, 0, j->costume, true, e, sizeof e);
            if (!j->gskin) SDL_Log("models: Smash 4 %s c%02d: no texture labels (%s)", j->name, (int)j->costume, e);
        }
        break;
    }
    case SK_SM4SH_S: {
        Sm4shFs *fs = sm4sh_loader_fs();
        j->ok = fs && sm4sh_stage_model_import(fs, j->name, &j->r.ss, j->err, sizeof j->err);
        if (!j->ok) sm4sh_stage_model_free(&j->r.ss);
        break;
    }
#endif
    case SK_ULT_F:
        if (j->article) {   // a weapon: its costume's own model (c00 when it has none), its motion list; no menus, no labels
            j->ok = ult_fighter_model_load(&j->r.uf, j->name, j->costume, j->err, sizeof j->err);
            if (!j->ok && j->costume) {
                ult_fighter_model_free(&j->r.uf);
                j->ok = ult_fighter_model_load(&j->r.uf, j->name, 0, j->err, sizeof j->err);
            }
            break;
        }
        {   // ($SM_CSS_LOADLOG: where the job's time goes)
        const u64 q0 = SDL_GetTicksNS();
        u64 q1 = q0, q2 = q0, q3 = q0;
        j->ok = ult_fighter_model_load(&j->r.uf, j->name, j->costume, j->err, sizeof j->err);
        if (!j->ok) break;
        q1 = SDL_GetTicksNS();
        for (u32 i = 0; i < SM_ARRAY_COUNT(kUltMenuMotions); i++) {
            s32 mi = ult_fighter_model_motion(&j->r.uf, kUltMenuMotions[i]);
            if (mi >= 0) ult_fighter_motion_warm(&j->r.uf, mi);
        }
        ult_framing(&j->r.uf, j->r.uf.wait_motion, FRAMING_SAMPLES, &j->fr);
        {
            Framing tf[3];
            const Framing *tp[3] = { NULL, NULL, NULL };
            for (s32 k = 0; k < 3; k++) {
                s32 mi = ult_fighter_model_motion(&j->r.uf, kUltMenuMotions[1 + k]);
                if (mi < 0 || ult_fighter_motion_length(&j->r.uf, mi) <= 0.0F) continue;
                ult_framing(&j->r.uf, mi, TAUNT_SAMPLES, &tf[k]);
                tp[k] = &tf[k];
            }
            j->taunt = taunt_pick(&j->fr, tp);
        }
        q2 = SDL_GetTicksNS();
        if (j->want_skin) {   // the texture labels (built into the import cache the first time: seconds)
            char e[256] = "";
            j->uskin = ult_skin_attach(&j->r.uf.m, j->name, j->costume, 0, true, e, sizeof e);
            if (!j->uskin) SDL_Log("models: Ultimate %s c%02d: no texture labels (%s)", j->name, (int)j->costume, e);
        }
        q3 = SDL_GetTicksNS();
        if (getenv("SM_CSS_LOADLOG"))
            SDL_Log("cssload: Ultimate %s c%02d import: model %.1f ms (its meshes %.1f, their textures %.1f), motions and framing %.1f ms, texture labels %.1f ms",
                    j->name, (int)j->costume, (double)(q1 - q0) * 1e-6, (double)j->r.uf.m.st.ms, (double)j->r.uf.m.st.tex_ms, (double)(q2 - q1) * 1e-6,
                    (double)(q3 - q2) * 1e-6);
        }
        break;
    case SK_ULT_S:
        j->ok = ult_stage_model_load(&j->r.us, j->name, j->err, sizeof j->err);
        break;
    case JOB_IMAGE:
        if (j->img_id >= UI_IMG_STAGE_RENDER(0, 0) && j->img_id < UI_IMG_STAGE_RENDER(MGAME_COUNT, 0)) {   // a stage render: its baked file
            int w = 0, h = 0, nc = 0;
            u8 *px = stbi_load(j->path, &w, &h, &nc, 4);
            j->ok = px && w > 0 && h > 0 && w <= 65535 && h <= 65535;
            if (j->ok) {
                j->r.img.rgba = px, j->r.img.w = (u16)w, j->r.img.h = (u16)h;
                ui_art_fit(&j->r.img, 960, 540);
            } else {
                free(px);
            }
            break;
        }
        j->ok = ui_art_load(j->img_id, j->have_rom, &j->r.img, NULL);
        if (j->ok) j->has_hint = render_hint(j->img_id, j->have_rom, j->hint);
        break;
    case JOB_CELLART: j->ok = cellart_load(&s_cellart[j->cellart], &j->r.img); break;
    case JOB_SSB64_F: {   // (fighter()'s import, off the render thread: the GPU upload is job_done's)
        FighterEntry *e = &j->r.f64;
        e->kind = j->kind, e->costume = j->costume;
        j->ok = ssb64_fighter_model_load(&e->m, j->kind, j->costume, j->err, sizeof j->err);
        if (!j->ok) break;
        if (j->want_skin) {   // the texture labels (built into the import cache the first time)
            char e2[256] = "";
            e->sk.skin = ssb64_skin_attach(&e->m, j->kind, 0, j->costume, true, e2, sizeof e2);
            if (!e->sk.skin) SDL_Log("models: SSB64 fighter %d costume %d: no texture labels (%s)", (int)j->kind, (int)j->costume, e2);
        }
        e->sk.tried = j->want_skin;
        ssb64_measure(e);
        break;
    }
    case JOB_MELEE_F: {   // (melee_fighter()'s, likewise)
        MeleeFighterEntry *e = &j->r.mf;
        e->kind = j->kind, e->costume = j->costume;
        j->ok = melee_fighter_model_load(&e->m, j->kind, j->costume, j->err, sizeof j->err);
        if (!j->ok) break;
        if (j->want_skin) {
            char e2[256] = "";
            e->sk.skin = melee_skin_attach(&e->m, j->kind, 0, j->costume, true, e2, sizeof e2);
            if (!e->sk.skin) SDL_Log("models: Melee fighter %d costume %d: no texture labels (%s)", (int)j->kind, (int)j->costume, e2);
        }
        e->sk.tried = j->want_skin;
        melee_measure(e);
        break;
    }
    default: break;
    }
}

static AsyncSlot *slot_at(Models *m, u32 k, u32 i)
{
    switch (k) {
    case SK_BRAWL_F: return i < MAX_BRAWL_FIGHTERS ? &m->bf[i].a : NULL;
    case SK_BRAWL_S: return i < MAX_BRAWL_STAGES ? &m->bs[i].a : NULL;
#ifdef SM_HAVE_SM4SH
    case SK_SM4SH_F: return i < MAX_SM4SH_FIGHTERS ? &m->sf[i].a : NULL;
    case SK_SM4SH_S: return i < MAX_SM4SH_STAGES ? &m->ss[i].a : NULL;
#endif
    case SK_ULT_F: return i < MAX_ULT_FIGHTERS ? &m->uf[i].a : NULL;
    case SK_ULT_S: return i < MAX_ULT_STAGES ? &m->us[i].a : NULL;
    default: return NULL;
    }
}

static AsyncSlot *slot_by_key(Models *m, u32 k, u64 key, u8 state)
{
    AsyncSlot *a;
    for (u32 i = 0; (a = slot_at(m, k, i)); i++)
        if (a->state == state && a->key == key) return a;
    return NULL;
}

// Free what an undelivered job's result holds.
static void job_discard(ModelJob *j)
{
    if (!j->ok) return;
    switch (j->type) {
    case SK_BRAWL_F: brawl_fighter_model_free(&j->r.bf), skb_skin_free(j->gskin), j->gskin = NULL; break;
    case SK_BRAWL_S: brawl_stage_model_free(&j->r.bs); break;
#ifdef SM_HAVE_SM4SH
    case SK_SM4SH_F:
        sm4sh_fighter_model_free(&j->r.sf.m), sm4sh_demo_free(&j->r.sf.demo), free(j->r.sf.rel), sm4sh_article_motions_free(&j->r.sf.am);
        skb_skin_free(j->gskin), j->gskin = NULL;
        break;
    case SK_SM4SH_S: sm4sh_stage_model_free(&j->r.ss); break;
#endif
    case SK_ULT_F: ult_fighter_model_free(&j->r.uf), ult_skin_free(j->uskin), j->uskin = NULL; break;
    case SK_ULT_S: ult_stage_model_free(&j->r.us); break;
    case JOB_IMAGE:
    case JOB_CELLART: rm_image_free(&j->r.img); break;
    default: break;
    }
}

static const char *kind_label(u32 k)
{
    static const char *const kLabel[] = { "Brawl fighter", "Brawl stage", "Smash 4 fighter", "Smash 4 stage", "Ultimate fighter",
                                          "Ultimate stage" };
    return k < SK_COUNT ? kLabel[k] : "image";
}

// The poster layout's fill (UI_IMGF_GRADIENT): a 1 x 64 texture from the render's average colour (over what it draws, weighted by its alpha),
// lighter at the top, to a bottom that is more saturated and brighter and turned toward the colour the fighter's other costumes have
// instead (render_hint: how the average of the other costumes' renders differs from this one's), so a costume's gradient points at the
// colours the fighter can wear rather than going dull toward black. Straight alpha, as every UI image quad is.
#define GRAD_TOP_LIFT 0.20F    // the top: this far towards white
#define GRAD_SAT 1.30F         // the bottom's saturation x this
#define GRAD_VAL 1.05F         // its value x this (brighter, never darker)
#define GRAD_HUE_PULL 0.55F    // how far its colour moves along the costume difference (0: only more saturated)

static bool image_average(const RmImage *im, f32 avg[3])
{
    if (!im || !im->rgba || !im->w || !im->h) return false;
    f64 acc[3] = { 0, 0, 0 }, wsum = 0;
    const u32 step_x = im->w > 64 ? im->w / 64 : 1, step_y = im->h > 64 ? im->h / 64 : 1;   // (a sample is enough)
    for (u32 y = 0; y < im->h; y += step_y)
        for (u32 x = 0; x < im->w; x += step_x) {
            const u8 *p = im->rgba + 4 * ((size_t)y * im->w + x);
            f64 a = (f64)p[3] / 255.0;
            acc[0] += (f64)p[0] * a, acc[1] += (f64)p[1] * a, acc[2] += (f64)p[2] * a, wsum += a;
        }
    if (wsum < 1e-6) return false;
    for (s32 k = 0; k < 3; k++) avg[k] = (f32)(acc[k] / wsum / 255.0);
    return true;
}

// An Ultimate render's (UI_IMG_ULT_RENDER) average colours of all eight costumes, once per fighter (the importer's threads and the main
// one may ask: a race only repeats the work). hint = mean of the other costumes' averages minus this one's; false: not a render, or none.
static bool render_hint(u32 id, bool have_rom, f32 hint[3])
{
    static f32 s_avg[256][8][3];
    static u8 s_have[256];   // 0 not asked, 1 done (8 averages in), 2 failed
    if (id < 0x4800u || id >= 0x4800u + 256u * 8u) return false;
    const u32 kind = (id - 0x4800u) / 8u, cost = (id - 0x4800u) % 8u;
    if (!__atomic_load_n(&s_have[kind], __ATOMIC_ACQUIRE)) {
        f32 loc[8][3];
        s32 n = 0;
        bool ok[8] = { 0 };
        for (u32 c = 0; c < 8; c++) {
            RmImage im;
            memset(&im, 0, sizeof im);
            if (ui_art_load(UI_IMG_ULT_RENDER(kind, c), have_rom, &im, NULL)) {
                ok[c] = image_average(&im, loc[c]);
                n += ok[c];
            }
            rm_image_free(&im);
        }
        for (u32 c = 0; c < 8; c++)
            for (s32 k = 0; k < 3; k++) s_avg[kind][c][k] = ok[c] ? loc[c][k] : -1.0F;
        __atomic_store_n(&s_have[kind], n > 1 ? 1 : 2, __ATOMIC_RELEASE);
    }
    if (s_have[kind] != 1 || s_avg[kind][cost][0] < 0.0F) return false;
    f32 sum[3] = { 0, 0, 0 };
    s32 n = 0;
    for (u32 c = 0; c < 8; c++) {
        if (c == cost || s_avg[kind][c][0] < 0.0F) continue;
        for (s32 k = 0; k < 3; k++) sum[k] += s_avg[kind][c][k];
        n++;
    }
    if (!n) return false;
    for (s32 k = 0; k < 3; k++) hint[k] = sum[k] / (f32)n - s_avg[kind][cost][k];
    return true;
}

static void rgb_to_hsv(const f32 c[3], f32 hsv[3])
{
    const f32 mx = fmaxf(c[0], fmaxf(c[1], c[2])), mn = fminf(c[0], fminf(c[1], c[2])), d = mx - mn;
    f32 h = 0.0F;
    if (d > 1e-5F) {
        if (mx == c[0]) h = fmodf((c[1] - c[2]) / d + 6.0F, 6.0F);
        else if (mx == c[1]) h = (c[2] - c[0]) / d + 2.0F;
        else h = (c[0] - c[1]) / d + 4.0F;
    }
    hsv[0] = h / 6.0F, hsv[1] = mx > 1e-5F ? d / mx : 0.0F, hsv[2] = mx;
}

static void hsv_to_rgb(const f32 hsv[3], f32 c[3])
{
    const f32 h = (hsv[0] - floorf(hsv[0])) * 6.0F, s = hsv[1], v = hsv[2];
    const f32 f = h - floorf(h);
    const f32 p = v * (1.0F - s), q = v * (1.0F - s * f), t = v * (1.0F - s * (1.0F - f));
    switch ((s32)floorf(h) % 6) {
    case 0: c[0] = v, c[1] = t, c[2] = p; break;
    case 1: c[0] = q, c[1] = v, c[2] = p; break;
    case 2: c[0] = p, c[1] = v, c[2] = t; break;
    case 3: c[0] = p, c[1] = q, c[2] = v; break;
    case 4: c[0] = t, c[1] = p, c[2] = v; break;
    default: c[0] = v, c[1] = p, c[2] = q; break;
    }
}

// hint: the costume difference (render_hint), or NULL (no other costumes: only the saturation and brightness).
static MeshImage *image_gradient(const RmImage *im, const f32 *hint)
{
    f32 avg[3];
    if (!image_average(im, avg)) return NULL;
    // the bottom: the average moved along the costume difference, then more saturated and brighter
    f32 tgt[3];
    for (s32 k = 0; k < 3; k++) {
        tgt[k] = avg[k] + (hint ? hint[k] * GRAD_HUE_PULL : 0.0F);
        tgt[k] = tgt[k] < 0.0F ? 0.0F : tgt[k] > 1.0F ? 1.0F : tgt[k];
    }
    f32 hsv[3];
    rgb_to_hsv(tgt, hsv);
    hsv[1] = fminf(hsv[1] * GRAD_SAT, 1.0F), hsv[2] = fminf(fmaxf(hsv[2], fmaxf(avg[0], fmaxf(avg[1], avg[2]))) * GRAD_VAL, 1.0F);
    f32 bot[3];
    hsv_to_rgb(hsv, bot);
    u8 px[64 * 4];
    for (s32 i = 0; i < 64; i++) {
        f32 t = (f32)i / 63.0F;
        for (s32 k = 0; k < 3; k++) {
            f32 top = avg[k] + (1.0F - avg[k]) * GRAD_TOP_LIFT, v = top + (bot[k] - top) * t;
            px[4 * i + k] = (u8)(v < 0.0F ? 0.0F : v > 1.0F ? 255.0F : v * 255.0F + 0.5F);
        }
        px[4 * i + 3] = 255;
    }
    RmImage g = { 0 };
    g.rgba = px, g.w = 1, g.h = 64;
    MeshImage *r = mesh_image_upload(&g, true, false);
    return r;
}

// An overflow image (UI_IMG_OVERFLOW | an Ultimate render's id): the render's alpha kept only where its fighter's painted mask covers it
// (bilinear: the mask's grid is coarser); none without a mask. Straight alpha, in place.
static void overflow_mask_apply(Models *m, u32 id, RmImage *im)
{
    const ArtMask *mk = m->art_masks ? artmask_for_kind(m->art_masks, (s32)(((id & ~UI_IMG_OVERFLOW) - 0x4800u) / 8u)) : NULL;
    for (u32 y = 0; y < im->h; y++)
        for (u32 x = 0; x < im->w; x++) {
            u8 *px = im->rgba + 4 * ((size_t)y * im->w + x);
            if (!mk) {
                px[3] = 0;
                continue;
            }
            const f32 fx = ((f32)x + 0.5F) / (f32)im->w * (f32)mk->w - 0.5F, fy = ((f32)y + 0.5F) / (f32)im->h * (f32)mk->h - 0.5F;
            s32 x0 = (s32)floorf(fx), y0 = (s32)floorf(fy);
            const f32 tx = fx - (f32)x0, ty = fy - (f32)y0;
            f32 v = 0.0F;
            for (s32 q = 0; q < 4; q++) {
                s32 xs = x0 + (q & 1), ys = y0 + (q >> 1);
                xs = xs < 0 ? 0 : xs >= (s32)mk->w ? (s32)mk->w - 1 : xs, ys = ys < 0 ? 0 : ys >= (s32)mk->h ? (s32)mk->h - 1 : ys;
                v += (f32)mk->a[(size_t)ys * mk->w + (size_t)xs] * ((q & 1) ? tx : 1.0F - tx) * ((q >> 1) ? ty : 1.0F - ty);
            }
            px[3] = (u8)((f32)px[3] * v / 255.0F + 0.5F);
        }
}

static void image_deliver(Models *m, ModelJob *j)
{
    for (int i = 0; i < MAX_IMAGES; i++) {
        ImageEntry *e = &m->img[i];
        if (!e->used || !e->pending || e->key != j->t.key) continue;
        e->pending = false;
        if (j->ok && j->r.img.rgba && (e->id & UI_IMG_OVERFLOW)) {   // the painted part of the render alone (its alpha), for the overflow draw
            overflow_mask_apply(m, e->id, &j->r.img);
            e->img = mesh_image_upload(&j->r.img, true, false);
            m->stats.images++;
        } else if (j->ok && j->r.img.rgba) {
            e->img = mesh_image_upload(&j->r.img, true, false);
            e->grad = image_gradient(&j->r.img, j->has_hint ? j->hint : NULL);
            m->stats.images++;
        } else {
            e->failed = true;
        }
        break;
    }
    rm_image_free(&j->r.img);
}

// Main thread: a job finished. Its result moves into the entry waiting for it, which then uploads.
static void ssbm_deliver(Models *m, ModelJob *j);
static void job_done(ImportTask *t)
{
    ModelJob *j = (ModelJob *)t;
    Models *m = j->m;
    if (j->type == JOB_IMAGE || j->type == JOB_CELLART) {
        image_deliver(m, j);
        free(j);
        return;
    }
    if (j->type == JOB_SSB64_F || j->type == JOB_MELEE_F) {
        ssbm_deliver(m, j);
        free(j);
        return;
    }
    AsyncSlot *a = slot_by_key(m, j->type, t->key, SLOT_PENDING);
    if (!a) { // released meanwhile (shutdown)
        job_discard(j);
        free(j);
        return;
    }
    a->t_delivered = importer_now_ms();
    a->import_ms = t->end_ms - t->start_ms;
    if (!j->ok) {
        SDL_Log("models: %s %s (kind %d) costume %d: %s", kind_label(j->type), j->name, (int)j->kind, (int)j->costume, j->err);
        a->state = SLOT_FAILED;
        free(j);
        return;
    }
    a->nup = a->kup = 0;
    a->begun = false;
    switch (j->type) {
    case SK_BRAWL_F: {
        BrawlFighterEntry *e = (BrawlFighterEntry *)a;
        e->m = j->r.bf;
        e->fr = j->fr;
        e->taunt = j->taunt;
        e->sk.skin = j->gskin, e->sk.tried = j->want_skin, e->sk.xf_gen = 0;
        j->gskin = NULL;
        a->up_rm[0] = &e->m.rm, a->up_gpu[0] = &e->gpu, a->nup = 1;
        for (u32 k = 0; k < e->m.nmorph; k++) a->up_rm[a->nup] = &e->m.morph[k], a->up_gpu[a->nup++] = &e->morph_gpu[k];
        break;
    }
    case SK_BRAWL_S: {
        BrawlStageEntry *e = (BrawlStageEntry *)a;
        e->pend = malloc(sizeof *e->pend);
        *e->pend = j->r.bs;
        a->up_rm[0] = &e->pend->rm, a->up_gpu[0] = &e->gpu, a->nup = 1;
        break;
    }
#ifdef SM_HAVE_SM4SH
    case SK_SM4SH_F: {
        Sm4shFighterEntry *e = (Sm4shFighterEntry *)a;
        e->m = j->r.sf.m;
        e->demo = j->r.sf.demo;
        e->rel = j->r.sf.rel;
        e->am = j->r.sf.am;
        e->article = j->article;
        e->pal = malloc(sizeof *e->pal * (e->m.skin.nslots ? e->m.skin.nslots : 1));
        e->fr = j->fr;
        e->taunt = j->taunt;
        if (j->err[0]) SDL_Log("models: Smash 4 %s c%02d: %s", j->name, (int)j->costume, j->err);
        e->sk.skin = j->gskin, e->sk.tried = j->want_skin || j->article, e->sk.xf_gen = 0;
        j->gskin = NULL;
        a->up_rm[0] = &e->m.rm, a->up_gpu[0] = &e->gpu, a->nup = 1;
        break;
    }
    case SK_SM4SH_S: {
        Sm4shStageEntry *e = (Sm4shStageEntry *)a;
        e->pend = malloc(sizeof *e->pend);
        *e->pend = j->r.ss;
        a->up_rm[0] = &e->pend->rm, a->up_gpu[0] = &e->gpu, a->nup = 1;
        if (e->pend->flare) a->up_rm[a->nup] = &e->pend->flare->rm, a->up_gpu[a->nup++] = &e->flare_gpu;
        if (e->pend->glare) a->up_rm[a->nup] = e->pend->glare, a->up_gpu[a->nup++] = &e->glare_gpu;
        break;
    }
#endif
    case SK_ULT_F: {
        UltFighterEntry *e = (UltFighterEntry *)a;
        e->m = j->r.uf;
        e->fr = j->fr;
        e->taunt = j->taunt;
        e->skin = j->uskin, e->skin_tried = j->want_skin || j->article, e->xf_gen = 0;
        e->article = j->article;
        j->uskin = NULL;
        a->up_rm[0] = &e->m.m.rm, a->up_gpu[0] = &e->gpu, a->nup = 1;
        break;
    }
    case SK_ULT_S: {
        UltStageEntry *e = (UltStageEntry *)a;
        e->pend = malloc(sizeof *e->pend);
        *e->pend = j->r.us;
        e->nsets = e->pend->nsets < 16 ? e->pend->nsets : 16;
        for (u32 k = 0; k < e->nsets && k < MAX_UPLOADS; k++) a->up_rm[k] = &e->pend->set[k].rm, a->up_gpu[k] = &e->gpu[k];
        a->nup = e->nsets;
        break;
    }
    default: break;
    }
    a->state = SLOT_UPLOAD;
    free(j);
}

// Main thread: a queued job went stale before it started; its entry is free again.
static void job_drop(ImportTask *t)
{
    ModelJob *j = (ModelJob *)t;
    Models *m = j->m;
    if (j->type == JOB_IMAGE || j->type == JOB_CELLART) {
        for (int i = 0; i < MAX_IMAGES; i++)
            if (m->img[i].used && m->img[i].pending && m->img[i].key == t->key) memset(&m->img[i], 0, sizeof m->img[i]);
    } else if (j->type == JOB_SSB64_F) {
        for (int i = 0; i < MAX_FIGHTER_MODELS; i++)
            if (m->f[i].used && m->f[i].pending && m->f[i].key == t->key) memset(&m->f[i], 0, sizeof m->f[i]);
    } else if (j->type == JOB_MELEE_F) {
        for (int i = 0; i < MAX_MELEE_FIGHTERS; i++)
            if (m->mf[i].used && m->mf[i].pending && m->mf[i].key == t->key) memset(&m->mf[i], 0, sizeof m->mf[i]);
    } else {
        AsyncSlot *a = slot_by_key(m, j->type, t->key, SLOT_PENDING);
        if (a) {
            u8 k = a->kind;
            memset(a, 0, sizeof *a);
            a->kind = k;
        }
    }
    free(j);
}

// An SSB64 or Melee fighter for the select screen (ssbm_async): its import on a worker, at the lookup's priority.
static bool ssbm_submit(Models *m, bool melee, s32 kind, s32 costume, u64 *key)
{
    const u32 type = melee ? JOB_MELEE_F : JOB_SSB64_F;
    ModelJob *j = calloc(1, sizeof *j);
    j->kind = kind, j->costume = costume;
    j->m = m;
    j->type = (u8)type;
    j->want_skin = m->skins_wanted;
    j->t.key = *key = job_key(type, NULL, kind, costume);
    j->t.domain = type == JOB_SSB64_F ? SM_GAME_SSB64 : SM_GAME_MELEE;
    j->t.run = job_run, j->t.done = job_done, j->t.drop = job_drop;
    if (importer_submit(m->imp, &j->t, m->prio, m->sticky)) return true;
    free(j);
    return importer_touch(m->imp, *key, m->prio, m->sticky);   // (the key has a job already; or the table is full: next frame)
}

// The shader job's tag for the uploads that follow (progset.h, mesh_programs_tag): who they are for. A tag already set (portraitbake
// --progset names what it asked for) is kept. Returns the old one, for tag_pop.
static u32 tag_push(u32 t)
{
    const u32 o = mesh_programs_tag(0);
    mesh_programs_tag(o ? o : t);
    return o;
}
static void tag_pop(u32 o) { mesh_programs_tag(o); }
static s32 name_kind(const char *const *names, s32 n, const char *name)
{
    size_t l = strcspn(name, "/");   // (an article's "<fighter>/<article>")
    for (s32 i = 0; names && i < n; i++)
        if (names[i] && strlen(names[i]) == l && !strncmp(names[i], name, l)) return i;
    return -1;
}
static u32 slot_tag(const AsyncSlot *a)
{
    switch (a->kind) {
    case SK_BRAWL_F: {
        const BrawlFighterEntry *e = (const BrawlFighterEntry *)a;
        return PS_TAG(MGAME_BRAWL, ps_fighter_cls(e->costume), e->kind, e->costume);
    }
#ifdef SM_HAVE_SM4SH
    case SK_SM4SH_F: {
        const Sm4shFighterEntry *e = (const Sm4shFighterEntry *)a;
        return PS_TAG(MGAME_SM4SH, ps_fighter_cls(e->costume), name_kind(kSm4shKindNamesV117, SM4SH_NKINDS_V117, e->name), e->costume);
    }
    case SK_SM4SH_S: return PS_TAG(MGAME_SM4SH, PS_STAGE, -1, -1);
#endif
    case SK_ULT_F: {
        const UltFighterEntry *e = (const UltFighterEntry *)a;
        return PS_TAG(MGAME_ULTIMATE, ps_fighter_cls(e->costume), name_kind(kUltKindNames, ULT_NKINDS, e->name), e->costume);
    }
    case SK_BRAWL_S: return PS_TAG(MGAME_BRAWL, PS_STAGE, -1, -1);
    case SK_ULT_S: return PS_TAG(MGAME_ULTIMATE, PS_STAGE, -1, -1);
    default: return 0;
    }
}

// Main thread: a worker's SSB64 or Melee fighter into its entry, and onto the GPU (a few hundred KB; the import was the cost).
static void ssbm_deliver(Models *m, ModelJob *j)
{
    const u64 lt0 = SDL_GetTicksNS();
    const bool s64 = j->type == JOB_SSB64_F;
    FighterEntry *fe = NULL;
    MeleeFighterEntry *me = NULL;
    for (int i = 0; s64 && i < MAX_FIGHTER_MODELS && !fe; i++)
        if (m->f[i].used && m->f[i].pending && m->f[i].key == j->t.key) fe = &m->f[i];
    for (int i = 0; !s64 && i < MAX_MELEE_FIGHTERS && !me; i++)
        if (m->mf[i].used && m->mf[i].pending && m->mf[i].key == j->t.key) me = &m->mf[i];
    if (!fe && !me) {   // forgotten meanwhile (models_skin_forget): nobody wants it
        if (j->ok && s64) ssb64_fighter_model_free(&j->r.f64.m), fskin_free(&j->r.f64.sk);
        if (j->ok && !s64) melee_fighter_model_free(&j->r.mf.m), fskin_free(&j->r.mf.sk);
        return;
    }
    if (!j->ok) {
        SDL_Log("models: %s fighter %d costume %d: %s", s64 ? "SSB64" : "Melee", (int)j->kind, (int)j->costume, j->err);
        if (fe) fe->pending = false, fe->failed = true;
        if (me) me->pending = false, me->failed = true;
        return;
    }
    // its textures go up in models_pump's budget (ssbm_upload), the vertices and draws now
    if (fe) {
        *fe = j->r.f64;
        fe->used = fe->pending = fe->uploading = true, fe->key = j->t.key, fe->cur = (MeshUploadCursor){ 0, 0 };
        const u32 ot = tag_push(PS_TAG(MGAME_SSB64, ps_fighter_cls(j->costume), j->kind, j->costume));
        fe->gpu = mesh_upload_begin(&fe->m.rm);
        tag_pop(ot);
        fe->up_ms = (f32)((SDL_GetTicksNS() - lt0) * 1e-6), fe->job_ms = (f32)(j->t.end_ms - j->t.start_ms);
    } else {
        *me = j->r.mf;
        me->used = me->pending = me->uploading = true, me->key = j->t.key, me->cur = (MeshUploadCursor){ 0, 0 };
        const u32 ot = tag_push(PS_TAG(MGAME_MELEE, ps_fighter_cls(j->costume), j->kind, j->costume));
        me->gpu = mesh_upload_begin(&me->m.rm);
        tag_pop(ot);
        me->up_ms = (f32)((SDL_GetTicksNS() - lt0) * 1e-6), me->job_ms = (f32)(j->t.end_ms - j->t.start_ms);
    }
}

// models_pump: the delivered SSB64 and Melee fighters' textures, a strip at a time until the deadline; a finished one is drawable.
static bool ssbm_upload_one(Models *m, MeshGpu *gpu, RmModel *rm, MeshUploadCursor *cur, FighterSkin *sk, f32 *up_ms, f64 deadline)
{
    const u64 t0 = SDL_GetTicksNS();
    bool up;
    while (!(up = mesh_upload_step(gpu, rm, cur, UPLOAD_CHUNK)))
        if (importer_now_ms() >= deadline) break;
    *up_ms += (f32)((SDL_GetTicksNS() - t0) * 1e-6);
    if (!up) return false;
    fskin_upload(gpu, sk);
    m->stats.gpu_bytes += mesh_gpu_bytes(gpu);
    m->stats.fighters++;
    return true;
}

static bool ssbm_upload(Models *m, f64 deadline)
{
    for (int i = 0; i < MAX_FIGHTER_MODELS; i++) {
        FighterEntry *e = &m->f[i];
        if (!e->used || !e->uploading) continue;
        if (!ssbm_upload_one(m, e->gpu, &e->m.rm, &e->cur, &e->sk, &e->up_ms, deadline)) return false;
        rm_free(&e->m.rm);   // the GPU has it; keep the skeleton, part table and clips
        e->uploading = e->pending = false;
        m->stats.last_load_ms = e->m.load_ms, m->stats.total_load_ms += e->m.load_ms;
        if (getenv("SM_CSS_LOADLOG"))
            SDL_Log("cssload: SSB64 fighter %d c%d imported on a worker in %.1f ms, uploaded in %.1f ms", (int)e->kind, (int)e->costume, (double)e->job_ms, (double)e->up_ms);
        if (importer_now_ms() >= deadline) return false;
    }
    for (int i = 0; i < MAX_MELEE_FIGHTERS; i++) {
        MeleeFighterEntry *e = &m->mf[i];
        if (!e->used || !e->uploading) continue;
        if (!ssbm_upload_one(m, e->gpu, &e->m.rm, &e->cur, &e->sk, &e->up_ms, deadline)) return false;
        rm_free(&e->m.rm);
        e->uploading = e->pending = false;
        m->stats.last_load_ms = e->m.load_ms, m->stats.total_load_ms += e->m.load_ms;
        if (getenv("SM_CSS_LOADLOG"))
            SDL_Log("cssload: Melee fighter %d c%d imported on a worker in %.1f ms, uploaded in %.1f ms", (int)e->kind, (int)e->costume, (double)e->job_ms, (double)e->up_ms);
        if (importer_now_ms() >= deadline) return false;
    }
    return true;
}

// An uploaded entry becomes drawable: the CPU copies the GPU now holds go, stage tables are built.
static void slot_finish(Models *m, AsyncSlot *a)
{
    size_t bytes = 0;
    switch (a->kind) {
    case SK_BRAWL_F: {
        BrawlFighterEntry *e = (BrawlFighterEntry *)a;
        fskin_upload(e->gpu, &e->sk);
        rm_free(&e->m.rm);   // the GPU has it; keep the bones, visibility and clips
        for (u32 k = 0; k < e->m.nmorph; k++) rm_free(&e->m.morph[k]);
        bytes = mesh_gpu_bytes(e->gpu);
        m->stats.fighters++;
        break;
    }
    case SK_BRAWL_S: {
        BrawlStageEntry *e = (BrawlStageEntry *)a;
        BrawlStageModel *sm = e->pend;
        e->nparts = sm->nparts;
        e->parts = malloc(sizeof *e->parts * (sm->nparts ? sm->nparts : 1));
        memcpy(e->parts, sm->parts, sizeof *e->parts * sm->nparts);
        e->nbg = sm->nbg;
        e->bg = malloc(sizeof *e->bg * (sm->nbg ? sm->nbg : 1));
        memcpy(e->bg, sm->bg, sizeof *e->bg * sm->nbg);
        brawl_stage_model_drop_rm(sm);   // the GPU has it; keep the animation
        e->sm = sm;
        e->pend = NULL;
        bytes = mesh_gpu_bytes(e->gpu);
        m->stats.stages++;
        break;
    }
#ifdef SM_HAVE_SM4SH
    case SK_SM4SH_F: {
        Sm4shFighterEntry *e = (Sm4shFighterEntry *)a;
        fskin_upload(e->gpu, &e->sk);
        rm_free(&e->m.rm);
        bytes = mesh_gpu_bytes(e->gpu);
        m->stats.fighters++;
        break;
    }
    case SK_SM4SH_S: {
        Sm4shStageEntry *e = (Sm4shStageEntry *)a;
        Sm4shStageModel *sm = e->pend;
        e->nparts = sm->nparts;
        e->parts = malloc(sizeof *e->parts * (sm->nparts ? sm->nparts : 1));
        memcpy(e->parts, sm->parts, sizeof *e->parts * sm->nparts);
        e->nbg = sm->nbg;
        e->bg = malloc(sizeof *e->bg * (sm->nbg ? sm->nbg : 1));
        memcpy(e->bg, sm->bg, sizeof *e->bg * sm->nbg);
        rm_free(&sm->rm);   // the GPU has it; keep the animation
        if (sm->flare) rm_free(&sm->flare->rm);
        e->shown_parts = malloc(sizeof *e->shown_parts * (sm->nparts ? sm->nparts : 1));
        e->shown_bg = malloc(sizeof *e->shown_bg * (sm->nbg ? sm->nbg : 1));
        e->sm = sm;
        e->pend = NULL;
        bytes = mesh_gpu_bytes(e->gpu);
        m->stats.stages++;
        break;
    }
#endif
    case SK_ULT_F: {
        UltFighterEntry *e = (UltFighterEntry *)a;
        // the region maps go up beside the textures (the CPU copies go)
        for (u32 i = 0; e->skin && i < e->skin->nmaps; i++) {
            UltSkinMap *sm = &e->skin->map[i];
            mesh_set_regions(e->gpu, sm->tex, sm->map.ids, sm->map.w, sm->map.h);
            free(sm->map.ids);
            sm->map.ids = NULL;
        }
        rm_free(&e->m.m.rm);
        bytes = mesh_gpu_bytes(e->gpu);
        m->stats.fighters++;
        break;
    }
    case SK_ULT_S: {
        UltStageEntry *e = (UltStageEntry *)a;
        UltStageModel *sm = e->pend;
        for (u32 k = 0; k < e->nsets; k++) {
            const UltModel *um = &sm->set[k];
            e->parts[k] = malloc(sizeof *e->parts[k] * (um->nmesh ? um->nmesh : 1));
            e->nparts[k] = ult_model_all_parts(um, e->parts[k]);
            if (getenv("SM_ULT_PARTLOG"))   // research: the parts' names (PARTLOG lines name the parts drawn per tick)
                for (u32 i = 0; i < um->nmesh; i++) fprintf(stderr, "PARTDEF set %u part %d mesh %s mat %s\n", k, um->mesh[i].part, um->mesh[i].name, um->mesh[i].mat);
            e->far[k] = sm->far[k];
            memcpy(e->amb_add[k], sm->amb_add[k], sizeof e->amb_add[k]);
            RmMtx34 *rest = malloc(sizeof *rest * (um->nbones ? um->nbones : 1));
            ult_model_rest_world(um, rest);
            e->npal[k] = um->skin.nslots;
            e->pal[k] = malloc(sizeof *e->pal[k] * (um->skin.nslots ? um->skin.nslots : 1));
            ult_model_palette(um, rest, e->pal[k]);
            free(rest);
            bytes += mesh_gpu_bytes(e->gpu[k]);
        }
        e->light = sm->light;
        e->anim = sm->anim;
        memset(&sm->anim, 0, sizeof sm->anim);
        if (sm->light.lut_ok) e->lut = mesh_lut_create(sm->light.lut, 16);
        if (sm->light.ibl_ok) e->ibl = mesh_ibl_create(sm->light.ibl, 384, 128);
        for (u32 k = 0; k < 8 && e->anim.wpre; k++)
            if (e->anim.wpre->cube[k]) e->wibl[k] = mesh_ibl_create(e->anim.wpre->cube[k], 384, 128);
        ult_stage_model_free(sm);
        free(sm);
        e->pend = NULL;
        m->stats.stages++;
        break;
    }
    default: break;
    }
    a->bytes = bytes;
    a->state = SLOT_READY;
    a->last_use = m->frame;
    m->stats.gpu_bytes += bytes;
    m->stats.last_load_ms = (f32)a->import_ms;
    m->stats.total_load_ms += (f32)a->import_ms;
    f64 now = importer_now_ms();
    m->stats.last_ready_ms = (f32)(now - a->t_request);
    // which one, and for a fighter the taunt its select-screen panel poses with (taunt_pick)
    static const char *const kTaunt[] = { "no taunt", "up taunt", "side taunt", "down taunt" };
    char what[96] = "";
    if (a->kind == SK_BRAWL_F)
        snprintf(what, sizeof what, " kind %d c%d, %s", (int)((BrawlFighterEntry *)a)->kind, (int)((BrawlFighterEntry *)a)->costume,
                 kTaunt[((BrawlFighterEntry *)a)->taunt + 1]);
#ifdef SM_HAVE_SM4SH
    if (a->kind == SK_SM4SH_F)
        snprintf(what, sizeof what, " %s c%02d, %s", ((Sm4shFighterEntry *)a)->name, (int)((Sm4shFighterEntry *)a)->costume,
                 kTaunt[((Sm4shFighterEntry *)a)->taunt + 1]);
#endif
    if (a->kind == SK_ULT_F)
        snprintf(what, sizeof what, " %s c%02d, %s", ((UltFighterEntry *)a)->name, (int)((UltFighterEntry *)a)->costume,
                 kTaunt[((UltFighterEntry *)a)->taunt + 1]);
    if (m->imp)
        SDL_Log("models: %s%s ready %.1f ms after the request (queued %.1f, import %.1f on a worker, upload %.1f over %u frames), %.1f MB",
                kind_label(a->kind), what, now - a->t_request, a->t_delivered - a->t_request - a->import_ms, a->import_ms, a->upload_ms,
                a->upload_frames, (double)bytes / 1048576.0);
    char lt[48];
    snprintf(lt, sizeof lt, "model %s", kind_label(a->kind));
    loadtrace_mark(lt);
}

// Upload an entry's models until done or past `deadline` (importer_now_ms; 0: no limit). True when READY.
static bool slot_upload(Models *m, AsyncSlot *a, f64 deadline)
{
    f64 t0 = importer_now_ms();
    bool done = true;
    while (a->kup < a->nup) {
        RmModel *rm = a->up_rm[a->kup];
        if (!a->begun) {
            // a stage's models keep their vertices for the match-end wireframe (mesh.h mesh_wire_retain)
            const bool stage_kind = a->kind == SK_BRAWL_S || a->kind == SK_SM4SH_S || a->kind == SK_ULT_S;
            mesh_wire_retain(stage_kind);
            mesh_set_lazy_programs(stage_kind && s_lazy_stage);
            const u32 ot = tag_push(slot_tag(a));
            *a->up_gpu[a->kup] = mesh_upload_begin(rm);
            tag_pop(ot);
            mesh_set_lazy_programs(false);
            mesh_wire_retain(false);
            a->cur = (MeshUploadCursor){ 0, 0 };
            a->begun = true;
        }
        bool up = false;
        while (!(up = mesh_upload_step(*a->up_gpu[a->kup], rm, &a->cur, UPLOAD_CHUNK)))
            if (deadline > 0.0 && importer_now_ms() >= deadline) break;
        if (!up) {
            done = false;
            break;
        }
        a->kup++;
        a->begun = false;
        if (deadline > 0.0 && importer_now_ms() >= deadline && a->kup < a->nup) {
            done = false;
            break;
        }
    }
    a->upload_ms += importer_now_ms() - t0;
    a->upload_frames++;
    if (done) slot_finish(m, a);
    return done;
}

// Free an entry and everything it holds (GPU and CPU), in any state but a job in flight's result.
static void slot_release(Models *m, AsyncSlot *a)
{
    if (a->state == SLOT_FREE) return;
    u8 kind = a->kind;
    if (a->state == SLOT_READY) m->stats.gpu_bytes -= a->bytes < m->stats.gpu_bytes ? a->bytes : m->stats.gpu_bytes;
    bool has_model = a->state == SLOT_UPLOAD || a->state == SLOT_READY;
    switch (kind) {
    case SK_BRAWL_F: {
        BrawlFighterEntry *e = (BrawlFighterEntry *)a;
        mesh_destroy(e->gpu);
        for (int k = 0; k < 3; k++) mesh_destroy(e->morph_gpu[k]);
        if (has_model) brawl_fighter_model_free(&e->m);
        free(e->sim_bone);
        fskin_free(&e->sk);
        memset(e, 0, sizeof *e);
        break;
    }
    case SK_BRAWL_S: {
        BrawlStageEntry *e = (BrawlStageEntry *)a;
        mesh_destroy(e->gpu);
        free(e->parts), free(e->bg);
        if (e->pend) brawl_stage_model_free(e->pend), free(e->pend);
        if (e->sm) brawl_stage_model_free(e->sm), free(e->sm);
        memset(e, 0, sizeof *e);
        break;
    }
#ifdef SM_HAVE_SM4SH
    case SK_SM4SH_F: {
        Sm4shFighterEntry *e = (Sm4shFighterEntry *)a;
        mesh_destroy(e->gpu);
        if (has_model) sm4sh_fighter_model_free(&e->m), sm4sh_demo_free(&e->demo), sm4sh_article_motions_free(&e->am);
        free(e->sim_joint), free(e->rel), free(e->pal), free(e->lr_swap), free(e->lr_corr);
        fskin_free(&e->sk);
        memset(e, 0, sizeof *e);
        break;
    }
    case SK_SM4SH_S: {
        Sm4shStageEntry *e = (Sm4shStageEntry *)a;
        mesh_destroy(e->gpu);
        if (e->flare_gpu) mesh_destroy(e->flare_gpu);
        if (e->glare_gpu) mesh_destroy(e->glare_gpu);
        free(e->parts), free(e->bg), free(e->shown_parts), free(e->shown_bg);
        if (e->pend) sm4sh_stage_model_free(e->pend), free(e->pend);
        if (e->sm) sm4sh_stage_model_free(e->sm), free(e->sm);
        memset(e, 0, sizeof *e);
        break;
    }
#endif
    case SK_ULT_F: {
        UltFighterEntry *e = (UltFighterEntry *)a;
        mesh_destroy(e->gpu);
        if (has_model) ult_fighter_model_free(&e->m);
        free(e->sim_bone), free(e->lr_swap), free(e->lr_corr);
        ult_swing_desc_free(e->swing);
        ult_ahead_release(e->ahead);
        ult_skin_free(e->skin);
        free(e->xf);
        memset(e, 0, sizeof *e);
        break;
    }
    case SK_ULT_S: {
        UltStageEntry *e = (UltStageEntry *)a;
        for (u32 k = 0; k < 16; k++) {
            mesh_destroy(e->gpu[k]);
            free(e->parts[k]), free(e->pal[k]);
        }
        if (e->pend) ult_stage_model_free(e->pend), free(e->pend);
        ult_stage_anim_free(&e->anim);
        mesh_lut_destroy(e->lut);
        mesh_lut_destroy(e->ibl);
        for (u32 k = 0; k < 8; k++) mesh_lut_destroy(e->wibl[k]);
        if (e->screen) mesh_target_destroy(e->screen);
        memset(e, 0, sizeof *e);
        break;
    }
    default: break;
    }
    a->kind = kind;
}

// A lookup's verdict on an existing entry: true when drawable (and marked used this frame). A pending
// one is kept wanted at the current priority.
static bool slot_ready(Models *m, AsyncSlot *a)
{
    if (a->state == SLOT_READY) {
        a->last_use = m->frame;
        return true;
    }
    if (a->state == SLOT_PENDING && m->imp) importer_touch(m->imp, a->key, m->prio, m->sticky);
    return false;
}

// A free entry of kind k for a new import, evicting the least recently used READY one not drawn this
// frame when all are taken. NULL if none can be had.
static AsyncSlot *slot_new(Models *m, u32 k)
{
    AsyncSlot *a, *lru = NULL;
    for (u32 i = 0; (a = slot_at(m, k, i)); i++) {
        if (a->state == SLOT_FREE) {
            a->kind = (u8)k;
            return a;
        }
        if (a->state == SLOT_READY && a->last_use < m->frame && (!lru || a->last_use < lru->last_use)) lru = a;
    }
    if (!lru) return NULL;
    slot_release(m, lru);
    lru->kind = (u8)k;
    return lru;
}

static void slot_start(Models *m, AsyncSlot *a, struct ModelJob *j);

// Start importing into a fresh entry: on an importer thread, or right here without one (tools).
static void slot_submit(Models *m, AsyncSlot *a, ModelJob *j)
{
    a->state = SLOT_PENDING;
    a->t_request = importer_now_ms();
    a->upload_ms = 0.0, a->upload_frames = 0;
    j->m = m;
    j->type = a->kind;
    j->t.key = a->key;
    j->t.domain = kind_domain(a->kind);
    j->t.run = job_run, j->t.done = job_done, j->t.drop = job_drop;
    slot_start(m, a, j);
}

// Hand an entry's job to the importer (or run it here without one: tools).
static void slot_start(Models *m, AsyncSlot *a, struct ModelJob *j)
{
    a->state = SLOT_PENDING;
    if (m->imp) {
        if (importer_submit(m->imp, &j->t, m->prio, m->sticky)) return;
        free(j);
        // The key already has a job (it will deliver here), or the table is full (try again later).
        if (!importer_touch(m->imp, a->key, m->prio, m->sticky)) {
            u8 k = a->kind;
            memset(a, 0, sizeof *a);
            a->kind = k;
        }
        return;
    }
    j->t.start_ms = importer_now_ms();
    job_run(&j->t);
    j->t.end_ms = importer_now_ms();
    job_done(&j->t);
    if (a->state == SLOT_UPLOAD) slot_upload(m, a, 0.0);
}

static ModelJob *job_new(s32 kind, s32 costume, const char *name)
{
    ModelJob *j = calloc(1, sizeof *j);
    j->kind = kind, j->costume = costume;
    if (name) snprintf(j->name, sizeof j->name, "%s", name);
    return j;
}

// Brawl models load from the disc when it is open (brawl_open); a failure is remembered.
static BrawlFighterEntry *brawl_fighter(Models *m, s32 kind, s32 costume)
{
    for (int i = 0; i < MAX_BRAWL_FIGHTERS; i++) {
        BrawlFighterEntry *e = &m->bf[i];
        if (e->a.state != SLOT_FREE && e->kind == kind && e->costume == costume) {
            // costume rules came on after it was imported without its labels: imported again (below)
            if (m->skins_wanted && e->a.state == SLOT_READY && !e->sk.tried) {
                slot_release(m, &e->a);
                break;
            }
            return slot_ready(m, &e->a) ? e : NULL;
        }
    }
    AsyncSlot *a = slot_new(m, SK_BRAWL_F);
    if (!a) return NULL;
    BrawlFighterEntry *e = (BrawlFighterEntry *)a;
    e->kind = kind, e->costume = costume;
    a->key = job_key(SK_BRAWL_F, NULL, kind, costume);
    ModelJob *j = job_new(kind, costume, NULL);
    j->want_skin = m->skins_wanted && kind < BRAWL_KIND_COPY;   // (Kirby's whole-model copies: no labels of their own)
    slot_submit(m, a, j);
    return a->state == SLOT_READY ? e : NULL;
}

static BrawlStageEntry *brawl_stage(Models *m, const char *name)
{
    for (int i = 0; i < MAX_BRAWL_STAGES; i++) {
        BrawlStageEntry *e = &m->bs[i];
        if (e->a.state != SLOT_FREE && !strcmp(e->name, name)) return slot_ready(m, &e->a) ? e : NULL;
    }
    AsyncSlot *a = slot_new(m, SK_BRAWL_S);
    if (!a) return NULL;
    BrawlStageEntry *e = (BrawlStageEntry *)a;
    snprintf(e->name, sizeof e->name, "%s", name);
    a->key = job_key(SK_BRAWL_S, name, 0, 0);
    slot_submit(m, a, job_new(0, 0, name));
    return a->state == SLOT_READY ? e : NULL;
}

// Ultimate models import from data.arc through the module's loader (ult_open); a failure is remembered.
static UltFighterEntry *ult_entry_at(Models *m, const char *name, s32 slot, bool article)
{
    for (int i = 0; i < MAX_ULT_FIGHTERS; i++) {
        UltFighterEntry *e = &m->uf[i];
        if (e->a.state != SLOT_FREE && e->costume == slot && !strcmp(e->name, name)) {
            // costume rules came on after it was imported without its labels: imported again (below) with them
            if (m->skins_wanted && e->a.state == SLOT_READY && !e->skin_tried) {
                slot_release(m, &e->a);
                break;
            }
            return slot_ready(m, &e->a) ? e : NULL;
        }
    }
    AsyncSlot *a = slot_new(m, SK_ULT_F);
    if (!a) return NULL;
    UltFighterEntry *e = (UltFighterEntry *)a;
    snprintf(e->name, sizeof e->name, "%s", name);
    e->costume = slot;
    a->key = job_key(SK_ULT_F, name, article, slot);
    ModelJob *j = job_new(0, slot, name);
    j->article = article;
    j->want_skin = m->skins_wanted && !article;
    slot_submit(m, a, j);
    return a->state == SLOT_READY ? e : NULL;
}

static UltFighterEntry *ult_fighter_at(Models *m, const char *name, s32 slot) { return ult_entry_at(m, name, slot, false); }

// ---- an Ultimate fighter's (or article's) files fetched ahead, on a thread of its own ----
// In a match a motion's animation is read the first time it is drawn (ult_motion_usable), and the swing chains' parameters at the
// first draw: each a file the archive has and the cache may not (an ultx run: 350-500 ms frames in a PC's match). For a match's
// entries every motion's file and the swing's are fetched at once by a thread (ult_fs_fetch_aside: the game's lock held only to move
// the files in), the fighters' while LOADING waits (models_match_ready), an article's from its first draw; until its fetch is back an
// entry's unread motions are drawn without (as when an importer holds the lock) and the swing chains wait.
typedef struct UltFilesAhead {
    SDL_AtomicInt done, refs;    // refs: the entry's and the thread's
    u32 n;
    char (*path)[192];
    u64 t0;
    char who[40];
} UltFilesAhead;

static void ult_ahead_release(struct UltFilesAhead *f)
{
    if (f && SDL_AddAtomicInt(&f->refs, -1) == 1) free(f->path), free(f);
}

static int ult_ahead_main(void *user)
{
    UltFilesAhead *f = user;
    const UltGame *g = ult_loader();
    const char **list = malloc(sizeof *list * (f->n ? f->n : 1));
    u32 have = 0;
    if (g && g->fs && list) {
        for (u32 i = 0; i < f->n; i++) list[i] = f->path[i];
        have = ult_fs_fetch_aside(g->fs, list, f->n, SM_GAME_ULTIMATE);
    }
    free(list);
    SDL_Log("models: Ultimate %s: %u of its %u motion files fetched ahead (%.0f ms on a thread)", f->who, (unsigned)have, (unsigned)f->n,
            (double)(SDL_GetTicksNS() - f->t0) * 1e-6);
    SDL_SetAtomicInt(&f->done, 1);
    ult_ahead_release(f);
    return 0;
}

static bool ult_ahead_pending(const UltFighterEntry *fe) { return fe->ahead && !SDL_GetAtomicInt(&fe->ahead->done); }

// Start the entry's fetch (once). SM_ULT_NOAHEAD=1: off, the files read where they're first drawn as before.
static void ult_entry_ahead(UltFighterEntry *fe)
{
    if (fe->ahead || !ult_loader() || getenv("SM_ULT_NOAHEAD")) return;
    enum { CAP = 2048 };
    UltFilesAhead *f = calloc(1, sizeof *f);
    if (f) f->path = malloc(sizeof *f->path * CAP);
    if (!f || !f->path) {
        if (f) free(f);
        return;
    }
    f->n = ult_fighter_motion_files(&fe->m, f->path, CAP - 2);
    if (!fe->article) {   // (ult_swing_desc_load's two)
        snprintf(f->path[f->n++], sizeof f->path[0], "fighter/%s/motion/body/c00/swing.prc", fe->name);
        snprintf(f->path[f->n++], sizeof f->path[0], "fighter/%s/motion/body/c00/swingblend.prc", fe->name);
    }
    snprintf(f->who, sizeof f->who, "%s c%02d", fe->name, (int)fe->costume);
    f->t0 = SDL_GetTicksNS();
    SDL_SetAtomicInt(&f->refs, 2);
    SDL_Thread *t = SDL_CreateThread(ult_ahead_main, "ult files ahead", f);
    if (!t) {
        free(f->path), free(f);
        return;
    }
    SDL_DetachThread(t);
    fe->ahead = f;
}

// Whether the session is in a match (its LOADING, the match, its results): where the entries' files are fetched ahead.
static bool models_in_match(const Models *m)
{
    const FSession *s = m ? m->s : NULL;
    return s && (s->st.phase == SESSION_LOADING || s->st.phase == SESSION_MATCH || s->st.phase == SESSION_RESULTS);
}

// A fighter by folder name in costume `costume` of the session's content; the game's own costume slot without a content.
static UltFighterEntry *ult_fighter(Models *m, const char *name, s32 costume)
{
    CostumeRef r;
    if (!costume_ref(m, MGAME_ULTIMATE, kind_by_name(MGAME_ULTIMATE, name), costume, &r) || !r.name) return ult_fighter_at(m, name, costume);
    return ult_fighter_at(m, name, r.slot);
}

static UltStageEntry *ult_stage(Models *m, const char *name)
{
    for (int i = 0; i < MAX_ULT_STAGES; i++) {
        UltStageEntry *e = &m->us[i];
        if (e->a.state != SLOT_FREE && !strcmp(e->name, name)) return slot_ready(m, &e->a) ? e : NULL;
    }
    AsyncSlot *a = slot_new(m, SK_ULT_S);
    if (!a) return NULL;
    UltStageEntry *e = (UltStageEntry *)a;
    snprintf(e->name, sizeof e->name, "%s", name);
    a->key = job_key(SK_ULT_S, name, 0, 0);
    slot_submit(m, a, job_new(0, 0, name));
    return a->state == SLOT_READY ? e : NULL;
}

#ifdef SM_HAVE_SM4SH
// Smash 4 models load from the image when it is open (sm4sh_open); a failure is remembered.
static Sm4shFighterEntry *sm4sh_entry_at(Models *m, const char *name, s32 slot, bool article)
{
    if (!sm4sh_loader_fs() || !name) return NULL;
    for (int i = 0; i < MAX_SM4SH_FIGHTERS; i++) {
        Sm4shFighterEntry *e = &m->sf[i];
        if (e->a.state != SLOT_FREE && e->costume == slot && !strcmp(e->name, name)) {
            // costume rules came on after it was imported without its labels: imported again (below)
            if (m->skins_wanted && e->a.state == SLOT_READY && !e->sk.tried) {
                slot_release(m, &e->a);
                break;
            }
            return slot_ready(m, &e->a) ? e : NULL;
        }
    }
    AsyncSlot *a = slot_new(m, SK_SM4SH_F);
    if (!a) return NULL;
    Sm4shFighterEntry *e = (Sm4shFighterEntry *)a;
    snprintf(e->name, sizeof e->name, "%s", name);
    e->costume = slot;
    a->key = job_key(SK_SM4SH_F, name, article, slot);
    ModelJob *j = job_new(0, slot, name);
    j->article = article;
    j->want_skin = m->skins_wanted && !article;
    slot_submit(m, a, j);
    return a->state == SLOT_READY ? e : NULL;
}

static Sm4shFighterEntry *sm4sh_fighter_at(Models *m, const char *name, s32 slot) { return sm4sh_entry_at(m, name, slot, false); }

static Sm4shFighterEntry *sm4sh_fighter(Models *m, const char *name, s32 costume)
{
    CostumeRef r;
    if (!costume_ref(m, MGAME_SM4SH, kind_by_name(MGAME_SM4SH, name), costume, &r) || !r.name) return sm4sh_fighter_at(m, name, costume);
    return sm4sh_fighter_at(m, name, r.slot);
}

static Sm4shStageEntry *sm4sh_stage(Models *m, const char *folder)
{
    if (!sm4sh_loader_fs() || !folder) return NULL;
    for (int i = 0; i < MAX_SM4SH_STAGES; i++) {
        Sm4shStageEntry *e = &m->ss[i];
        if (e->a.state != SLOT_FREE && !strcmp(e->folder, folder)) return slot_ready(m, &e->a) ? e : NULL;
    }
    AsyncSlot *a = slot_new(m, SK_SM4SH_S);
    if (!a) return NULL;
    Sm4shStageEntry *e = (Sm4shStageEntry *)a;
    snprintf(e->folder, sizeof e->folder, "%s", folder);
    a->key = job_key(SK_SM4SH_S, folder, 0, 0);
    slot_submit(m, a, job_new(0, 0, folder));
    return a->state == SLOT_READY ? e : NULL;
}
#endif

static MeshImage *image(Models *m, u32 id)
{
    // every cell asks each frame: its entry by the hint first (a stale or colliding hint falls back to the scan)
    u16 *hint = &m->img_hint[(id * 2654435761u) >> 20];
    if (*hint) {
        ImageEntry *e = &m->img[*hint - 1];
        if (e->used && e->id == id) {
            if (e->pending && m->imp) importer_touch(m->imp, e->key, m->prio, false);
            return e->img;
        }
    }
    ImageEntry *free_e = NULL;
    for (int i = 0; i < MAX_IMAGES; i++) {
        ImageEntry *e = &m->img[i];
        if (e->used && e->id == id) {
            *hint = (u16)(i + 1);
            if (e->pending && m->imp) importer_touch(m->imp, e->key, m->prio, false);
            return e->img;
        }
        if (!e->used && !free_e) free_e = e;
    }
    if (!free_e) return NULL;
    *hint = (u16)(free_e - m->img + 1);
    if (id >= CELLART_ID0) {   // SSB64's cell art: on the importer
        u32 k = id - CELLART_ID0;
        if (k >= s_ncellart) return NULL;
        ImageEntry *e = free_e;
        memset(e, 0, sizeof *e);
        e->used = e->pending = true;
        e->id = id;
        e->key = job_key(JOB_CELLART, "", (s32)k, s_cellart[k].art);
        ModelJob *j = calloc(1, sizeof *j);
        j->m = m;
        j->type = JOB_CELLART;
        j->cellart = k;
        j->t.key = e->key;
        j->t.domain = s_cellart[k].game + 1;
        j->t.run = job_run, j->t.done = job_done, j->t.drop = job_drop;
        if (!m->imp) {   // the tools: on the spot
            j->t.start_ms = 0;
            job_run(&j->t);
            image_deliver(m, j);
            free(j);
            return e->img;
        }
        if (!importer_submit(m->imp, &j->t, m->prio, false)) {
            free(j);
            if (!importer_touch(m->imp, e->key, m->prio, false)) memset(e, 0, sizeof *e);
        }
        return NULL;
    }
    if (id >= UI_IMG_WALLPAPER(0) && id < UI_IMG_WALLPAPER(64)) {
        StageEntry *se = stage(m, (s32)(id - UI_IMG_WALLPAPER(0)));
        return se ? se->wallpaper : NULL;
    }
    const u32 bid = id & ~UI_IMG_OVERFLOW;   // (an overflow image is the same art with its mask applied: image_deliver)
    if (id >= UI_IMG_STAGE_RENDER(0, 0) && id < UI_IMG_STAGE_RENDER(MGAME_COUNT, 0)) {   // a stage render (the import cache's file): read on the importer
        const s32 g = (s32)((id - UI_IMG_STAGE_RENDER(0, 0)) >> 8), gk = (s32)(id & 0xFFu);
        ImageEntry *e = free_e;
        memset(e, 0, sizeof *e);
        e->used = true;
        e->id = id;
        char path[1024];
        FILE *f = stage_render_path(g, gk, path, sizeof path) ? fopen(path, "rb") : NULL;
        if (!f) {   // (none baked: remembered, the tile keeps its thumbnail)
            e->failed = true;
            return NULL;
        }
        fclose(f);
        e->pending = true;
        e->key = job_key(JOB_IMAGE, NULL, (s32)id, 0);
        ModelJob *j = calloc(1, sizeof *j);
        j->m = m;
        j->type = JOB_IMAGE;
        j->img_id = id;
        snprintf(j->path, sizeof j->path, "%s", path);
        j->t.key = e->key;
        j->t.domain = g + 1;
        j->t.run = job_run, j->t.done = job_done, j->t.drop = job_drop;
        if (!m->imp) {   // (the tools: on the spot)
            job_run(&j->t);
            image_deliver(m, j);
            free(j);
            return e->img;
        }
        if (!importer_submit(m->imp, &j->t, m->prio, false)) {
            free(j);
            if (!importer_touch(m->imp, e->key, m->prio, false)) memset(e, 0, sizeof *e);
        }
        return NULL;
    }
    s32 dom = image_domain(bid);
    if (!ui_art_known(bid, m->have_rom)) return NULL;
    ImageEntry *e = free_e;
    if (m->imp && (dom == SM_GAME_BRAWL || dom == SM_GAME_SM4SH || dom == SM_GAME_ULTIMATE || is_stage_art(id))) {
        // On an importer thread (these games' art reads the disc or archive their models do; every game's
        // stage-select art, so the stage select never imports on the main thread: its placeholder shows).
        memset(e, 0, sizeof *e);
        e->used = e->pending = true;
        e->id = id;
        e->key = job_key(JOB_IMAGE, NULL, (s32)id, 0);
        ModelJob *j = calloc(1, sizeof *j);
        j->m = m;
        j->type = JOB_IMAGE;
        j->img_id = bid;
        j->have_rom = m->have_rom;
        j->t.key = e->key;
        j->t.domain = dom;
        j->t.run = job_run, j->t.done = job_done, j->t.drop = job_drop;
        if (!importer_submit(m->imp, &j->t, m->prio, false)) {
            free(j);
            if (!importer_touch(m->imp, e->key, m->prio, false)) memset(e, 0, sizeof *e);
        }
        return NULL;
    }
    // SSB64's and Melee's here (a fraction of a millisecond from the cache), unless an importer
    // thread holds their game (a match being built): the placeholder shows for a frame.
    if (!lock_try(m, dom)) return NULL;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->id = id;
    RmImage im;
    memset(&im, 0, sizeof im);
    bool filter = true;
    // Art loads from the disc or ROM on first use, through the import cache (ui_art.h); a failure
    // is remembered like the others.
    bool ok = ui_art_load(bid, m->have_rom, &im, NULL);
    lock_release(m, dom);
    if (ok && (id & UI_IMG_OVERFLOW)) overflow_mask_apply(m, id, &im);
    if (ok) {
        e->img = mesh_image_upload(&im, filter, id == UI_IMG_CSS_BG);
        f32 hint[3];
        e->grad = image_gradient(&im, render_hint(id, m->have_rom, hint) ? hint : NULL);   // (on the spot: the tools, a screenshot run, SSB64 and Melee)
        m->stats.images++;
    } else {
        e->failed = true;
    }
    rm_image_free(&im);
    return e->img;
}

// --- the theme costume's 2D art (FRONTEND §3.18 "The theme costume in 2D"; recolor2d.h) ---------------------------
//
// A fighter's cell art and render recoloured toward the room theme's main colour, for the select screen's grid and
// hexagons while the theme has [[costume]] rules. One importer job per (fighter, art, colour), under the fighter's
// game's domain: the costumes' art (the game's renders) fitted to THEMEART_FIT,
// the recolourable mask learned from them (rc2_learn; cached as "<game>/theme2d-model/<item>"), then costume 0's
// art recoloured (rc2_apply): the render itself, and for a game's own fighter the cell (its derived portrait layer,
// portrait.h, recoloured through the crop it was cut from). The result is cached as "<game>/theme2d/<item>/<rgb>"
// (straight sRGB, at most THEMEART_FIT): presentation only, the import cache only, never the repo. Until it is
// delivered the caller shows costume 0's own art.
#define THEMEART_FIT 512
#define THEMEART_COSTUMES 32

typedef struct ThemeArtJob {
    ImportTask t;                // first: the importer's view
    Models *m;
    s32 game, kind, art, n;
    u8 rgb[3];
    bool have_rom, crop, ok, keep;
    u32 ids[THEMEART_COSTUMES];  // the costumes' art: UI_IMG_* or a cell art id (CELLART_ID0 + s_cellart index)
    u64 source;                  // the inputs' identity (0: not cached)
    char item[96];
    RmImage img;
} ThemeArtJob;

static const char *theme_game_dir(s32 game)
{
    static const char *const kDir[MGAME_COUNT] = { "ssb64", "melee", "brawl", "sm4sh", "ultimate" };
    return game >= 0 && game < MGAME_COUNT ? kDir[game] : "ssb64";
}

static bool themeart_load(const ThemeArtJob *j, u32 id, RmImage *out)
{
    memset(out, 0, sizeof *out);
    bool ok = id >= CELLART_ID0 ? id - CELLART_ID0 < s_ncellart && cellart_load(&s_cellart[id - CELLART_ID0], out)
                               : ui_art_load(id, j->have_rom, out, NULL);
    if (ok && out->rgba) ui_art_fit(out, THEMEART_FIT, THEMEART_FIT);
    return ok && out->rgba;
}

// Worker, the game's domain lock held.
static void themeart_run(ImportTask *t)
{
    ThemeArtJob *j = (ThemeArtJob *)t;
    char item[160];
    snprintf(item, sizeof item, "%s/%02x%02x%02x", j->item, j->rgb[0], j->rgb[1], j->rgb[2]);
    SmCacheKey ko = { theme_game_dir(j->game), "theme2d", item, j->source, RC2_VERSION };
    u8 *bytes = NULL;
    size_t len = 0;
    if (j->source && sm_cache_get(&ko, &bytes, &len)) {
        SmReader r = { bytes, len, 0, false };
        j->ok = rm_image_load(&r, &j->img) && j->img.rgba;
        free(bytes);
        if (j->ok) return;
        rm_image_free(&j->img);
    }
    // the model: from the cache, else learned from every costume's art
    SmCacheKey km = { theme_game_dir(j->game), "theme2d-model", j->item, j->source, RC2_VERSION };
    Rc2Model mod;
    memset(&mod, 0, sizeof mod);
    bool have = false;
    if (j->source && sm_cache_get(&km, &bytes, &len)) {
        have = rc2_model_decode(bytes, len, &mod);
        free(bytes);
    }
    RmImage im[THEMEART_COSTUMES];
    memset(im, 0, sizeof im);
    // costume 0's art, then the others that load (a costume without art of its own is left out)
    s32 n = 0, want = have ? 1 : j->n;
    char missing[96] = "";
    for (s32 k = 0; k < want; k++) {
        if (themeart_load(j, j->ids[k], &im[n])) n++;
        else if (k == 0) break;
        else if (strlen(missing) < sizeof missing - 8) snprintf(missing + strlen(missing), sizeof missing - strlen(missing), " %d", (int)k);
    }
    if (!n) {
        rc2_model_free(&mod);
        return;
    }
    if (!have) {
        if (!rc2_learn(im, n, &mod)) {
            for (s32 k = 0; k < n; k++) rm_image_free(&im[k]);
            return;
        }
        if (j->source) {
            SmWriter w = { 0 };
            rc2_model_encode(&w, &mod);
            sm_cache_put(&km, w.buf, w.len);
            free(w.buf);
        }
    }
    Rc2Plan plan;
    rc2_plan(&mod, j->rgb, &plan);
    bool store = j->source != 0;
    if (mod.method == RC2_NONE) {
        j->ok = false;   // nothing to recolour: costume 0's own art stays
    } else if (j->crop) {
        // the cell: costume 0's portrait layer, recoloured through the crop it was cut from (portrait.h)
        RmImage layer;
        PortraitInfo pi;
        PortraitCached pc = portrait_cached(j->game, j->kind, 0, &layer, &pi);
        if (pc == PORTRAIT_HIT && pi.method != PORTRAIT_FROM_ICON && im[0].w == mod.w && im[0].h == mod.h)
            j->ok = rc2_apply_crop(&mod, &plan, &layer, true, pi.crop.x0, pi.crop.y0, pi.crop.x1, pi.crop.y1, pi.flip, &j->img);
        else if (pc != PORTRAIT_HIT && pc != PORTRAIT_ABSENT)
            store = false, j->keep = true;   // (the layer isn't built yet: asked again later)
        rm_image_free(&layer);
    } else {
        j->ok = rc2_apply(&mod, &plan, &im[0], &j->img);
    }
    const char *dump = getenv("SM_THEMEART_DUMP");   // DIR: costume 0, its mask (groups tinted) and the result, side by side
    if (dump && mod.group && im[0].w == mod.w && im[0].h == mod.h) {
        u32 W = mod.w, H = mod.h, OW = W * 3;
        u8 *sheet = calloc((size_t)OW * H, 4);
        static const u8 tint[4][3] = { { 255, 60, 60 }, { 60, 255, 60 }, { 60, 120, 255 }, { 255, 255, 60 } };
        RmImage res = { 0 };
        if (!j->crop) rc2_apply(&mod, &plan, &im[0], &res);
        for (u32 y = 0; sheet && y < H; y++)
            for (u32 x = 0; x < W; x++) {
                const u8 *p = im[0].rgba + ((size_t)y * W + x) * 4;
                u8 g = mod.group[(size_t)y * W + x];
                for (int c = 0; c < 4; c++) {
                    sheet[((size_t)y * OW + x) * 4 + c] = p[c];
                    sheet[((size_t)y * OW + W + x) * 4 + c] = c < 3 && g < 4 ? (u8)((p[c] * 2 + tint[g][c] * 3) / 5) : c < 3 ? p[c] / 3 : p[3];
                    if (res.rgba) sheet[((size_t)y * OW + 2 * W + x) * 4 + c] = res.rgba[((size_t)y * W + x) * 4 + c];
                }
            }
        char path[512], name[128];
        snprintf(name, sizeof name, "%s_%s", theme_game_dir(j->game), j->item);
        for (char *q = name; *q; q++) if (*q == '/') *q = '_';
        snprintf(path, sizeof path, "%s/%s.png", dump, name);
        if (sheet) rm_write_png(path, sheet, OW, H);
        free(sheet);
        rm_image_free(&res);
    }
    if (getenv("SM_THEMEART_LOG"))
        SDL_Log("themeart: %s %s: %d costumes (no art:%s), %s, %d swaps, mask %.3f, groups %d%s%s", theme_game_dir(j->game), j->item, (int)j->n,
                missing[0] ? missing : " none",
                rc2_method_name(mod.method), (int)mod.nswaps, (double)mod.mask_share, (int)mod.ngroups, j->ok ? "" : " (not made)",
                j->keep ? " (no portrait yet)" : "");
    if (j->ok && store) {
        SmWriter w = { 0 };
        rm_image_save(&w, &j->img);
        sm_cache_put(&ko, w.buf, w.len);
        free(w.buf);
    }
    for (s32 k = 0; k < n; k++) rm_image_free(&im[k]);
    rc2_model_free(&mod);
}

static ThemeArtEntry *themeart_find(Models *m, u64 key, bool make)
{
    u16 *h = &m->ta_hint[key & 4095u];
    if (*h && m->ta[*h - 1].used && m->ta[*h - 1].key == key) return &m->ta[*h - 1];
    ThemeArtEntry *free_e = NULL, *old = NULL;
    for (int i = 0; i < MAX_THEMEART; i++) {
        ThemeArtEntry *e = &m->ta[i];
        if (e->used && e->key == key) {
            *h = (u16)(i + 1);
            return e;
        }
        if (!e->used && !free_e) free_e = e;
        if (e->used && !e->pending && (!old || e->frame < old->frame)) old = e;
    }
    if (!make) return NULL;
    if (!free_e && old) {   // the least recently drawn goes
        if (old->img) mesh_image_destroy(old->img);
        memset(old, 0, sizeof *old);
        free_e = old;
    }
    if (free_e) *h = (u16)(free_e - m->ta + 1);
    return free_e;
}

static void themeart_deliver(ThemeArtJob *j)
{
    ThemeArtEntry *e = themeart_find(j->m, j->t.key, false);
    if (e && e->pending) {
        e->pending = false;
        if (j->ok && j->img.rgba) e->img = mesh_image_upload(&j->img, true, false);
        else e->failed = true, e->retry = j->keep ? j->m->frame + 120 : 0;   // (keep: the portrait layer isn't built yet)
    }
    rm_image_free(&j->img);
}
static void themeart_done(ImportTask *t)
{
    themeart_deliver((ThemeArtJob *)t);
    free(t);
}
static void themeart_drop(ImportTask *t)
{
    ThemeArtEntry *e = themeart_find(((ThemeArtJob *)t)->m, t->key, false);
    if (e && e->pending) memset(e, 0, sizeof *e);
    free(t);
}

bool models_theme_color(const Models *m, u8 rgb[3])
{
    if (!m || !m->nrules) return false;
    // the rule that names clothing, else the first
    s32 pick = -1;
    for (s32 i = 0; i < m->ncostume && pick < 0; i++)
        for (s32 k = 0; k < m->costume[i].ntargets && pick < 0; k++)
            if (!strncmp(m->costume[i].targets[k], "clothing", 8)) pick = i;
    if (pick < 0 && m->ncostume) pick = 0;
    return pick >= 0 && rc2_parse_hex(m->costume[pick].color, rgb);
}

// SSB64's cell art of a fighter (a synthetic UI image id this run gives it, read through cellart_load), 0 for any other.
static u32 cellart_id(s32 game, s32 kind, s32 art)
{
    if (game != MGAME_SSB64 || art != MODELS_ART_CELL) return 0;   // (the other games' cells are their own images)
    CellArt a = { 0, game, art, kind };
    a.key = job_key(JOB_CELLART, "", game * 4096, art) ^ ((u64)(u32)kind << 40) ^ sm_hash64("", 0, 0);
    static u16 hints[8192];   // an entry + 1 by its key's low bits (checked; a miss scans)
    u16 *h = &hints[a.key & 8191u];
    if (*h && s_cellart[*h - 1].key == a.key) return CELLART_ID0 + *h - 1u;
    for (u32 i = 0; i < s_ncellart; i++)
        if (s_cellart[i].key == a.key) {
            *h = (u16)(i + 1);
            return CELLART_ID0 + i;
        }
    if (s_ncellart >= MAX_CELLART) return 0;
    s_cellart[s_ncellart] = a;
    *h = (u16)(s_ncellart + 1);
    return CELLART_ID0 + s_ncellart++;
}

static MeshImage *themeart_image(Models *m, const SessionContent *c, s32 game, s32 kind, s32 art)
{
    u8 rgb[3];
    if (!m || !c || (art != MODELS_ART_CELL && art != MODELS_ART_RENDER) || !models_theme_color(m, rgb)) return NULL;
    if (game < 0 || game >= MGAME_COUNT) return NULL;
    s32 e = session_roster_find(c, game, kind);
    if (e < 0) return NULL;
    u64 key = job_key(JOB_THEMEART, NULL, kind, art) ^ ((u64)game * 0x9E3779B97F4A7C15ull) ^ ((u64)rgb[0] << 40 | (u64)rgb[1] << 48 | (u64)rgb[2] << 56);
    ThemeArtEntry *te = themeart_find(m, key, false);
    if (te && te->failed && te->retry && m->frame >= te->retry) te = NULL;   // (made again below)
    if (te) {
        te->frame = m->frame;
        if (te->pending && m->imp) importer_touch(m->imp, te->key, IQ_PRIO_COSTUMES, false);
        return te->img;
    }
    // which art: SSB64's cell, else the game's renders
    ThemeArtJob *j = calloc(1, sizeof *j);
    if (!j) return NULL;
    j->m = m, j->game = game, j->kind = kind, j->art = art, j->have_rom = m->have_rom;
    memcpy(j->rgb, rgb, 3);
    const SessionFighter *f = &c->roster[e];
    if (cellart_id(game, kind, art)) {
        u64 src = 0x54484D41ull;
        for (s32 k = 0; k < f->ncostumes && j->n < THEMEART_COSTUMES; k++) {
            u32 id = cellart_id(game, kind, art);
            bool dup = !id;
            for (s32 q = 0; q < j->n && !dup; q++) dup = j->ids[q] == id;
            if (dup) continue;
            j->ids[j->n++] = id;
            src = sm_cache_mix(src, s_cellart[id - CELLART_ID0].key);
        }
        snprintf(j->item, sizeof j->item, "m%016llx/%d", (unsigned long long)src, (int)art);
        j->source = src;
    } else if (portrait_game(game)) {
        for (s32 k = 0; k < f->ncostumes && j->n < THEMEART_COSTUMES; k++) {
            j->ids[j->n++] = game == MGAME_ULTIMATE ? UI_IMG_ULT_RENDER(kind, k)
                             : game == MGAME_SM4SH  ? UI_IMG_SM4SH_RENDER(kind, k)
                             : game == MGAME_BRAWL  ? UI_IMG_BRAWL_RENDER(kind, k)
                                                    : UI_IMG_MELEE_RENDER(kind, k);
        }
        j->crop = art == MODELS_ART_CELL;
        char pitem[32];
        SmCacheKey pk;
        j->source = portrait_key(game, kind, 0, pitem, sizeof pitem, &pk) ? sm_cache_mix(pk.source, 0x7468656D6532ull) : 0;
        snprintf(j->item, sizeof j->item, "%d/%s", (int)kind, art == MODELS_ART_CELL ? "cell" : "render");
    }
    te = j->n ? themeart_find(m, key, true) : NULL;   // (the same entry when it is retried)
    if (!te) {
        free(j);
        return NULL;
    }
    memset(te, 0, sizeof *te);
    te->used = te->pending = true, te->key = key, te->frame = m->frame;
    j->t.key = key;
    j->t.domain = game + 1;
    j->t.run = themeart_run, j->t.done = themeart_done, j->t.drop = themeart_drop;
    if (!m->imp) {   // the tools: on the spot
        themeart_run(&j->t);
        themeart_deliver(j);
        free(j);
        te = themeart_find(m, key, false);
        return te ? te->img : NULL;
    }
    // below the hovered fighter's models: the grid asks for every cell at once
    if (!importer_submit(m->imp, &j->t, IQ_PRIO_COSTUMES, false)) {
        free(j);
        if (!importer_touch(m->imp, key, IQ_PRIO_COSTUMES, false)) memset(te, 0, sizeof *te);
    }
    return NULL;
}

bool models_theme_art(Models *m, const SessionContent *c, s32 game, s32 kind, s32 art, ModelsTex *out)
{
    MeshImage *img = themeart_image(m, c, game, kind, art);
    if (!img) return false;
    memset(out, 0, sizeof *out);
    out->tex = mesh_image_gl(img);
    mesh_image_size(img, &out->w, &out->h);
    return out->tex != 0;
}

// --- posing ---------------------------------------------------------------------------------------

static const Mat43 kIdentity = { { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 0, 0, 0 } } };

// The bone palette for an SSB64 fighter: slot j = joint j, RM_PARENT_SLOT(j) = its parent's matrix.
static void palette(const Mat43 *world, const SSB64Tree *t, Mat43 *pal)
{
    for (int i = 0; i < SSB64_PALETTE; i++) pal[i] = kIdentity;
    for (int j = 0; j < SSB64_JOINTS; j++) {
        if (!t->present[j]) continue;
        pal[j] = world[j];
        if (t->parent[j] >= 0) pal[RM_PARENT_SLOT(j)] = world[(int)t->parent[j]];
    }
}

static u32 fighter_parts(const FighterEntry *fe, const SSB64Tree *t, const SSB64PartState *ps, u32 *parts)
{
    u32 n = 0;
    for (int j = SSB64_JOINT_COMMON; j < SSB64_JOINTS; j++) {
        if (!t->present[j]) continue;
        s32 p = ssb64_model_part(&fe->m, j, ps);
        if (p >= 0) parts[n++] = (u32)p;
    }
    return n;
}

// The select screen's live fighters (the players' boxes, the hexagon's handoff) lit brighter than their game's stand-in light
// (a studio's: the key stronger, the shadow side lifted by more ambient), so a fighter on the dark box isn't lost in it. Per game:
// x the directional light, + the ambient.
static void preview_lift(s32 game, MeshView *v)
{
    // (Brawl's stand-in already sums to 1 on a lit face, 0.55 + 0.45, and its colour channel clamps there: a stronger key only flattened the lit
    // side, and with the ambient's lift the pale and bright bodies washed out, Pikachu a flat yellow and Kirby white. Its lift is the shadow
    // side's alone, kept small)
    static const f32 kKey[MGAME_ULTIMATE + 1] = { [MGAME_SSB64] = 1.20F, [MGAME_MELEE] = 1.15F, [MGAME_BRAWL] = 1.00F, [MGAME_SM4SH] = 1.20F, [MGAME_ULTIMATE] = 1.10F };
    static const f32 kAmb[MGAME_ULTIMATE + 1] = { [MGAME_SSB64] = 0.22F, [MGAME_MELEE] = 0.18F, [MGAME_BRAWL] = 0.12F, [MGAME_SM4SH] = 0.30F, [MGAME_ULTIMATE] = 0.28F };
    const f32 k = 1.0F;
    if (game < MGAME_SSB64 || game > MGAME_ULTIMATE) return;
    for (int c = 0; c < 3; c++) {
        v->light_col[c] *= 1.0F + (kKey[game] - 1.0F) * k;
        v->ambient[c] += kAmb[game] * k;
    }
}

// The opacity of every fighter view built from here on (models_set_view_alpha): 1 unless a shot fades a body (the MLG trickshot's winner).
static f32 s_view_alpha = 1.0F;
void models_set_view_alpha(f32 a) { s_view_alpha = a < 0.0F ? 0.0F : a > 1.0F ? 1.0F : a; }

static void light_view(MeshView *v, f32 ax_deg, f32 ay_deg)
{
    v->nlights = 0;
    v->fog_type = MESH_FOG_NONE;
    // Roughly ftDisplayLightsDrawReflect's light: from the front, turned by the two angles.
    f32 ax = ax_deg * DEG, ay = ay_deg * DEG;
    Vec3 d = { sinf(ax) * cosf(ay), sinf(ay), cosf(ax) * cosf(ay) };
    f32 l = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    v->light_dir = (Vec3){ d.x / l, d.y / l, d.z / l };
    v->light_col[0] = v->light_col[1] = v->light_col[2] = 0.72F;
    v->ambient[0] = v->ambient[1] = v->ambient[2] = 0.42F;
    v->tint[0] = v->tint[1] = v->tint[2] = 1.0F, v->tint[3] = s_view_alpha;
}

// Melee's lighting stand-in (tier 2): one white directional light from the front-left above and
// a white ambient that the materials' ambient colours scale (HSD_SetupChannelMode: the channel's
// ambient is material ambient x the ambient light). The stages' own light sets are not imported.
static void melee_light_view(MeshView *v)
{
    v->nlights = 0;
    v->fog_type = MESH_FOG_NONE;
    Vec3 d = { -0.35F, 0.55F, 0.76F };
    f32 l = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    v->light_dir = (Vec3){ d.x / l, d.y / l, d.z / l };
    v->light_col[0] = v->light_col[1] = v->light_col[2] = 0.78F;
    v->ambient[0] = v->ambient[1] = v->ambient[2] = 1.0F;
    v->tint[0] = v->tint[1] = v->tint[2] = 1.0F, v->tint[3] = s_view_alpha;
}

static Mat43 lerp43(const Mat43 *a, const Mat43 *b, f32 t)
{
    Mat43 r;
    for (int i = 0; i < 4; i++)
        for (int k = 0; k < 3; k++) r.m[i][k] = a->m[i][k] + (b->m[i][k] - a->m[i][k]) * t;
    return r;
}

// models_joint_capture: the first fighter body posed while it is on gives its joints' places (world: the draw's units) and parents.
static struct {
    bool on, have;
    s32 n;
    f32 pos[MODELS_JOINTS_MAX][3];
    s16 parent[MODELS_JOINTS_MAX];
} s_jcap;
void models_joint_capture(bool on) { s_jcap.on = on, s_jcap.have = false, s_jcap.n = 0; }
s32 models_joints_captured(f32 (*pos)[3], s16 *parent, s32 max)
{
    if (!s_jcap.have) return 0;
    const s32 n = s_jcap.n < max ? s_jcap.n : max;
    memcpy(pos, s_jcap.pos, sizeof s_jcap.pos[0] * (size_t)n), memcpy(parent, s_jcap.parent, sizeof s_jcap.parent[0] * (size_t)n);
    return n;
}
static void jcap_rm(const RmMtx34 *world, u32 n, s32 (*par)(const void *u, u32 j), const void *u)
{
    if (!s_jcap.on || s_jcap.have) return;
    s_jcap.have = true, s_jcap.n = (s32)(n < MODELS_JOINTS_MAX ? n : MODELS_JOINTS_MAX);
    for (s32 j = 0; j < s_jcap.n; j++) {
        for (int r = 0; r < 3; r++) s_jcap.pos[j][r] = world[j].m[r][3];
        const s32 p = par(u, (u32)j);
        s_jcap.parent[j] = (s16)(p >= 0 && p < s_jcap.n ? p : -1);
    }
}
static s32 jpar_melee(const void *u, u32 j) { return ((const HsdTree *)u)->parent[j]; }
static s32 jpar_brawl(const void *u, u32 j) { return ((const BrawlMdl *)u)->bone[j].parent; }
#ifdef SM_HAVE_SM4SH
static s32 jpar_sm4sh(const void *u, u32 j) { const Sm4shFighterModel *f = u; return f->parent ? f->parent[j] : -1; }
#endif
static s32 jpar_ult(const void *u, u32 j) { return ((const UltModel *)u)->bone[j].parent; }
static s32 jpar_ssb64(const void *u, u32 j) { const SSB64Tree *t = u; return t->present[j] ? t->parent[j] : -1; }

// Draw a Melee fighter from its joints' world matrices (world[tree.n]) with a part state.
static void melee_draw_posed(Models *m, MeleeFighterEntry *fe, const RmMtx34 *world, const MeleePartState *ps, const MeshView *v)
{
    static Mat43 pal[RM_MAX_BONES];
    u32 ns = fe->m.hsd.skin.nslots;
    if (ns > RM_MAX_BONES) return;   // never for Melee's fighters (at most ~200 slots)
    melee_model_palette(&fe->m, world, pal);
    jcap_rm(world, fe->m.hsd.tree.n, jpar_melee, &fe->m.hsd.tree);
    static u32 parts[1024];
    if (fe->m.hsd.ndobj > 1024) return;
    u32 n = melee_model_parts(&fe->m, ps, parts);
    fskin_recolor(m, &fe->sk);
    SuitDrawn *sd = suit_of(MGAME_MELEE, fe->kind, NULL, fe->costume);
    suit_before(sd, fe->gpu);
    mesh_draw(fe->gpu, parts, n, suit_body_palette(sd, pal, ns), ns, v);
    suit_after(sd, parts, n, pal, ns, world, fe->m.hsd.tree.n, v);
    m->stats.draws++;
}

// The Melee select's wait pose's extent from its vertices (before the CPU copy of the model goes): what the profile select frames.
static void melee_measure(MeleeFighterEntry *e)
{
    static _Thread_local RmMtx34 world[SM_MAX_BONES];   // (a worker's too: JOB_MELEE_F)
    static _Thread_local Mat43 pal[RM_MAX_BONES];
    static _Thread_local u32 parts[1024];
    const u32 ns = e->m.hsd.skin.nslots;
    if (ns > RM_MAX_BONES || e->m.hsd.ndobj > 1024 || melee_demo_length(&e->m, MELEE_DEMO_SELECTED_WAIT) <= 0.0F) return;
    melee_demo_pose(&e->m, MELEE_DEMO_SELECTED_WAIT, 0.0F, (Vec3){ 0, 0, 0 }, 0.0F, 1.0F, world);
    MeleePartState ps;
    melee_parts_default(&e->m, &ps);
    melee_model_palette(&e->m, world, pal);
    const u32 n = melee_model_parts(&e->m, &ps, parts);
    Framing fr;
    framing_init(&fr);
    framing_add(&fr, &e->m.rm, parts, n, pal, ns);
    e->fr.ybot = fr.ybot, e->fr.ytop = fr.ytop, e->fr.radius = fr.radius, e->fr.ok = fr.ok;
}

// A Melee fighter entity: the sim's joint matrices (melee_world_all), blended toward the previous
// tick's pose for interpolation, and the part state of its current action and frame.
// --- split matches (sm_split.h, research/crossgame.md §18) ------------------------------------------------------
// The scene is drawn twice, each side's stage with its own bodies cut to its side of the line (the scissor), then the
// bodies past the band on the other side and every article whole. s_split says which part draws now: the per-game
// loops ask split_draws for each entity.
static struct {
    bool on;
    s32 pass;          // 0: a side's scene, cut to its half; 1: the whole bodies and the articles
    s32 side;          // the side whose stage is in place
    MeshView fsv[2];   // each side's fighter scene (its camera and lights: FighterScene), kept by its cut part for
    GameId fsh[2];     // the whole one
    bool fsl[2], fsok[2];
} s_split;

// A body past the band on the other side of the line from its own (a locked one): drawn whole, not cut.
static bool split_whole(const World *w, const Entity *e)
{
    s32 side = split_side_of(w, e);
    f32 x = split_anchor(w, e), l = w->split.line, b = w->split.band;
    return side == 0 ? x > l + b : x < l - b;
}

static s32 hair_slot(s32 i)   // where entity i's render-side chains and kept visibility live; past the tables (MAX_*_HAIR): none
{
    return i < 16 ? i : MAX_MELEE_HAIR;
}

// models_set_port_filter: the fighters of these ports alone (bit p: port p; 0 every one), no articles.
static u32 s_port_mask;
void models_set_port_filter(u32 mask) { s_port_mask = mask; }
// models_set_enemy_filter: the Subspace enemies a fighters-alone draw (which 3) adds (-1 none, -2 every one, else that entity)
static s32 s_enemy_filter = -1;
static bool s_no_articles;   // (declared again below, where models_draw_scene_world_sc sets it)
void models_set_enemy_filter(s32 which) { s_enemy_filter = which; }

static bool split_draws(const World *w, const Entity *e)
{
    if (e->kind == SM_KIND_FIGHTER && sm_entry_pending(w, e)) return false;
    if (e->kind == SM_KIND_FIGHTER && xg_hold_hidden(w, e)) return false;   // (another game's Inhale holds it in its mouth: sm_xhit.h)
    if (e->kind == SM_KIND_FIGHTER && s_shade_fn && s_shade_fn(w, e->fighter.port, 1.0F) > 1.5F) return false;   // (a trailer shot's `hide`)
    if (s_port_mask && (e->kind != SM_KIND_FIGHTER || e->fighter.port < 0 || e->fighter.port >= 32 || !(s_port_mask >> e->fighter.port & 1u))) return false;   // (a staggered entrance not begun: not in the game yet, sm_start.h)
    if (!s_split.on) return true;
    if (split_side_of(w, e) != s_split.side) return false;
    if (e->kind == SM_KIND_FIGHTER) return s_split.pass == 1 ? split_whole(w, e) : !split_whole(w, e);
    return s_split.pass == 1;   // (articles whole: a shot flying across the line stays in sight)
}

// The costume of a split match's body: its own pick's for the fighter the player picked, else one apart from the other
// player's (two players as the same fighter look different).
static s32 split_costume(const MatchDesc *d, s32 port, s32 mgame, s32 kind)
{
    if (d->slot[port].game == mgame && d->slot[port].kind == kind) return d->slot[port].costume;
    for (s32 q = 0; q < SESSION_MAX_PLAYERS; q++)
        if (q != port && d->slot[q].active && d->slot[q].game == mgame && d->slot[q].kind == kind) return d->slot[q].costume == 0 ? 1 : 0;
    return 0;
}

// The costume of a to-the-beat rotation's fighter j (research/crossgame.md §20.6): the pick's for the slot's own, else
// the one the rotation names, else one apart from another player's same fighter (split_costume).
static s32 rot_costume(const MatchDesc *d, s32 port, s32 j)
{
    const MatchRot *rt = &d->rot[port];
    if (j == 0) return d->slot[port].costume;
    if (rt->costume[j] >= 0) return rt->costume[j];
    return split_costume(d, port, rt->game[j], rt->kind[j]);
}

static s32 body_costume(const MatchDesc *d, const World *w, const Entity *e)
{
    s32 port = e->fighter.port;
    if (!d || port < 0 || port >= SESSION_MAX_PLAYERS) return 0;
    if (d->beat.on && d->rot[port].n >= 2 && w->beat.on) {
        const CharData *c = world_char(w, e->fighter.chr);
        for (s32 j = 0; c && j < d->rot[port].n && j < MATCH_ROT_MAX; j++)
            if (d->rot[port].game[j] == (s32)e->game - 1 && d->rot[port].kind[j] == c->kind) return rot_costume(d, port, j);
        return 0;
    }
    if (d->hybrid[port].on) {   // a hybrid's donors wear costume 0, its base the pick's (research/crossgame.md §19)
        const CharData *c = world_char(w, e->fighter.chr);
        return c && c->kind == d->slot[port].kind ? d->slot[port].costume : 0;
    }
    if (!w->split.on || !d->split) return d->slot[port].costume;
    const CharData *c = world_char(w, e->fighter.chr);
    const s32 j = fsession_split_pick(d, w, e);
    if (j >= 0) return rot_costume(d, port, j);   // Half n Half: the player's own pair, each body in its own pick's costume (side A's body
                                                  // the first pick, side B's the second: a pair of one game or one fighter wears both)
    return split_costume(d, port, (s32)e->game - 1, c ? c->kind : -1);
}

static void melee_draw_entity(Models *m, const World *w, const World *prev, f32 alpha, s32 i, s32 costume, const MeshView *v)
{
    const Entity *e = &w->entities[i];
    const MeleeChar *c = melee_char(w, e);
    MeleeFighterEntry *fe = melee_fighter(m, c->base.kind, costume);
    if (!fe) return;
    MeleeMtx cur[SM_MAX_BONES];
    melee_world_all(w, e, cur);
    u32 nj = c->skel.njoints < SM_MAX_BONES ? c->skel.njoints : SM_MAX_BONES;
    // Hair, capes and tails the sim leaves rigid (melee_hair.h): their joints from the render's own chains
    MeleeHair *hair = NULL;
    const s32 hs = hair_slot(i);
    static int no_hair = -1;   // SM_NO_HAIR=1: the sim's rigid pose, for comparisons
    if (no_hair < 0) no_hair = getenv("SM_NO_HAIR") != NULL;
    if (fe->m.hair && !no_hair && hs < MAX_MELEE_HAIR && !melee_cext(e)->h.xrotn_cns) {
        if (!m->mhair[hs]) m->mhair[hs] = melee_hair_new();
        if (melee_hair_update(m->mhair[hs], fe->m.hair, w, e)) {
            hair = m->mhair[hs];
            melee_hair_apply(hair, &c->skel, cur, NULL);
        }
    }
    RmMtx34 world[SM_MAX_BONES];
    for (u32 j = 0; j < SM_MAX_BONES; j++) memcpy(world[j].m, cur[j < nj ? j : 0].m, sizeof world[j].m);
    const MeleeExt *x = melee_cext(e);
    if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind &&
        prev->entities[i].fighter.port == e->fighter.port && prev->entities[i].fighter.chr == e->fighter.chr &&
        !x->h.xrotn_cns) {
        // The previous pose through the same skeleton (the thrown constraint is skipped above:
        // that pose reads the thrower, whose previous state the constraint would need too).
        MeleeMtx old[SM_MAX_BONES];
        mskel_world_all(&c->skel, prev->entities[i].pose.bone, old);
        if (e->kind == SM_KIND_FIGHTER)   // (the wide rule: as the sim's, about the previous place)
            mskel_wide_all(c->skel.parent, c->neck, old, c->skel.njoints, sm_wide_k_of(w->rules.wide), prev->entities[i].posture.pos.x, prev->entities[i].posture.pos.z);
        if (hair) melee_hair_apply(hair, &c->skel, NULL, old);
        f32 dx = old[0].m[0][3] - cur[0].m[0][3], dy = old[0].m[1][3] - cur[0].m[1][3];
        if (dx * dx + dy * dy < 40.0F * 40.0F && melee_cext(&prev->entities[i])->anim_id == x->anim_id)
            for (u32 j = 0; j < nj; j++)
                for (int r = 0; r < 3; r++)
                    for (int k = 0; k < 4; k++) world[j].m[r][k] = old[j].m[r][k] + (cur[j].m[r][k] - old[j].m[r][k]) * alpha;
    }
    // The match start's entrance (melee_entry.c): unseen at first, then growing out of the floor (the root's Y
    // scale, about the fighter's position)
    if (melee_entry_hidden(e)) return;
    f32 sy = melee_entry_scale_y(w, e);
    if (sy != 1.0F) {
        f32 y0 = e->posture.pos.y;
        for (u32 j = 0; j < nj; j++) {
            for (int k = 0; k < 3; k++) world[j].m[1][k] *= sy;
            world[j].m[1][3] = y0 + (world[j].m[1][3] - y0) * sy;
        }
    }
    // The screen KO (ref: ft_0D31.c:ftCo_800D4580, ftDrawCommon_80080E18): the fighter is drawn at the inverse view times its
    // place in the camera's space (mv x50), its back to the camera (its root's rotation set to lbl_803B7500, a half turn about y,
    // but for a flat Mr. Game & Watch), where the sim keeps the KO point (divergence melee.dead.screen-ko-place)
    Vec3 cp;
    if (melee_dead_up_fall_view(e, &cp)) {
        const f32 *vw = v->view;   // (column-major world -> eye: world = R^T (eye - t))
        Vec3 q = { cp.x - vw[12], cp.y - vw[13], cp.z - vw[14] };
        Vec3 wp = { vw[0] * q.x + vw[1] * q.y + vw[2] * q.z, vw[4] * q.x + vw[5] * q.y + vw[6] * q.z,
                    vw[8] * q.x + vw[9] * q.y + vw[10] * q.z };
        Vec3 p0 = e->posture.pos;
        f32 f = (f32)e->posture.facing;
        bool turn = fe->kind != MELEE_FT_GAMEWATCH;
        for (u32 j = 0; j < nj; j++) {
            world[j].m[0][3] -= p0.x, world[j].m[1][3] -= p0.y, world[j].m[2][3] -= p0.z;
            if (turn)   // about y by 180 - facing x 90 degrees (the facing's quarter turn undone, the half turn made): x' = f z, z' = -f x
                for (int k = 0; k < 4; k++) {
                    f32 rx = world[j].m[0][k], rz = world[j].m[2][k];
                    world[j].m[0][k] = f * rz, world[j].m[2][k] = -f * rx;
                }
            world[j].m[0][3] += wp.x, world[j].m[1][3] += wp.y, world[j].m[2][3] += wp.z;
        }
    }
    // The sim's joints are parts, with an index for each optional part (Kirby's copy hats, one of
    // Link's) that the model has no joint for: the model's own joints take the others in order
    static RmMtx34 model_world[SM_MAX_BONES];
    if (fe->m.hsd.tree.n > SM_MAX_BONES) return;
    melee_model_world_from_parts(&fe->m, world, nj ? nj : 1, model_world);
    MeleePartState ps;
    // Link's and Young Link's held item: the shield (and, for a heavy item, model 1) stay on variant 1 through every motion
    // (ref: ftLk_Init_OnItemPickupExt / ftCl_Init_OnItemPickupExt: ftParts_80074A4C), not only while a script says so
    s8 over[MELEE_MODELS_MAX];
    memset(over, -2, sizeof over);
    if (fe->kind == MELEE_FT_LINK || fe->kind == MELEE_FT_CLINK) melee_link_parts(w, e, over);
    melee_parts_at_over(&fe->m, x->anim_id, x->anim_frame, over, &ps);
    // The model variants are the sim's (MeleeExt.model_set / model_idx: the scripts' commands as they ran, carried through
    // Ft_MF_SkipModel motion chains such as Kirby's inhale); the replay above keeps the textures and the hidden flag
    for (int k = 0; k < MELEE_MODELS_MAX; k++)
        ps.model[k] = (x->model_set >> k & 1u) ? x->model_idx[k] : over[k] >= -1 ? over[k] : fe->m.model_default[k];
    // Joint visibility (the animations' NODE / BRANCH tracks), kept per fighter: it persists across motions
    if (hs < MAX_MELEE_HAIR && fe->m.act_vis) {
        if (x->anim_id >= 0 && x->anim_id < fe->m.nactions && !fe->m.act_clip[x->anim_id] &&
            lock_try(m, SM_GAME_MELEE)) {
            melee_action_clip(&fe->m, x->anim_id);
            lock_release(m, SM_GAME_MELEE);
        }
        if (m->mvis_model[hs] != &fe->m || !m->mvis[hs]) {
            free(m->mvis[hs]);
            m->mvis[hs] = malloc(fe->m.hsd.tree.n + 1);
            m->mvis_model[hs] = &fe->m;
            melee_vis_reset(&fe->m, m->mvis[hs]);
        }
        melee_vis_apply(&fe->m, x->anim_id, x->anim_frame, m->mvis[hs]);
        ps.jhidden = m->mvis[hs];
    }
    // Whirling Fortress: ftKp_SpecialN_80135780 shows the shell-only variant of Bowser's model (ftParts_80074B0C(0, 1)) while
    // the shell's hurtboxes are intangible (melee_ft_koopa.c shell_hurtboxes), his whole body again after (variant 0)
    if (fe->kind == MELEE_FT_KOOPA) {
        bool shell = false;
        for (u32 q = 0; q < e->hit.body.nhurt && q < SM_HURTBOXES; q++) shell |= e->hit.hurt[q].state == SM_HURT_INTANGIBLE;
        if (shell) ps.model[0] = 1;
    }
    // Yoshi's egg shell (the Egg Roll, the shield): ftParts_80074B0C(gobj, 0, 1) shows model 0's variant 1
    if (fe->kind == MELEE_FT_YOSHI && melee_yoshi_egg_shell(e)) ps.model[0] = 1;
    // Mr. Game & Watch's Oil Panic bucket and its oil (ftGw_SpecialLw_UpdateBucketModel: models 5 .. 8)
    if (fe->kind == MELEE_FT_GAMEWATCH) melee_gw_bucket(e, ps.model);
    // Kirby's Stone: model 0's variant is the stone's body, his feet and hands (model 1) hidden (ftKb_SpecialHi_800F331C)
    if (fe->kind == MELEE_FT_KIRBY) melee_kb_stone_model(e, ps.model);
    // The damage face while in hitstun (Fighter_OnKnockbackEnter / ftCo_8008F744: MeleeHit.hitstun,
    // x221C_b6); a motion change without Ft_MF_SkipMatAnim also resets it, which the script replay
    // above already does for the motion it shows
    if (x->h.hitstun && fe->m.dmg_tobj >= 0 && fe->m.dmg_tobj < MELEE_COSTUME_TOBJS) ps.tex[0] = ps.tex[fe->m.dmg_tobj] = 3;
    fighter_overlay(m, w, i);   // its colour animation (melee_colanim.h): flashes and glows over its materials
    // Kirby's parts hats (ftKb_LoadHatParts: Falco's beak and crest, Donkey Kong's, Jigglypuff's, Mewtwo's, Mr. Game & Watch's
    // looks): the costume file's meshes ride his own bones, so they draw with his pose; the Stone's bodies (model 0 variants 2 .. 6)
    // hide them (ftKb_UnkIntBoolFunc0). While one is drawn his own meshes are hidden: ftKb_UnkIntBoolFunc0 hides the DObjs of his
    // own parts lists (ftParts_80074D7C on x5AC) as it shows the hat's, the costume file being his whole body in the ability's
    // look (Mr. Game & Watch's copy is flat black; his own pink body drawn under it showed through as a grey, reflective surface).
    s32 hat = fe->kind == MELEE_FT_KIRBY ? melee_kb_hat_kind(e) : MELEE_FT_KIRBY;
    MeleeFighterEntry *he = NULL;
    if (hat != MELEE_FT_KIRBY && melee_kb_parts_hat(hat) && !(ps.model[0] >= 2 && ps.model[0] <= 6)) {
        he = melee_kb_copy_fighter(m, hat, costume);
        if (he && he->m.hsd.tree.n > SM_MAX_BONES) he = NULL;
    }
    if (!he) {
        suit_ctx_begin(w, i);   // (the suits: suitdraw.h)
        melee_draw_posed(m, fe, model_world, &ps, v);
        suit_ctx_end();
    }
    if (he) {
        melee_model_world_from_parts(&he->m, world, nj ? nj : 1, model_world);
        // the optional parts the hat adds (ftKb_SpecialN_800EF040 -> ftParts_800753D4: joints under their parents) are empty
        // roots in the sim's skeleton: they hang from their parent here at the costume tree's rest transform (a divergence:
        // his animations' tracks for them, if any, are not applied)
        const HsdTree *ht = &he->m.hsd.tree;
        for (u32 j = 1; j < ht->n; j++) {
            u32 p = he->m.joint_part ? he->m.joint_part[j] : j;
            if (p >= nj || c->skel.parent[p] >= 0 || ht->parent[j] < 0) continue;
            MeleeMtx l;
            mskel_srt_mtx(&l, ht->s[j], ht->r[j], ht->t[j]);
            RmMtx34 lr;
            memcpy(lr.m, l.m, sizeof lr.m);
            model_world[j] = mtx34_mul(&model_world[ht->parent[j]], &lr);
        }
        MeleePartState hs;
        melee_parts_at_over(&he->m, x->anim_id, x->anim_frame, NULL, &hs);
        // his scripts' model variants are his own model's (ftParts_80074B0C on fp->x5AC): the hat keeps its list 0, only his
        // texture animations (ftKb_Init_UnkCallbackPairs0_1 -> ftAnim_80070458 on u.kb.x44) reach it
        memset(hs.model, 0, sizeof hs.model);
        if (x->h.hitstun && he->m.dmg_tobj >= 0 && he->m.dmg_tobj < MELEE_COSTUME_TOBJS) hs.tex[0] = hs.tex[he->m.dmg_tobj] = 3;
        melee_draw_posed(m, he, model_world, &hs, v);
    }
}

// Brawl's lighting stand-in (tier 2), for stages without a scene of theirs (other games' stages, menus):
// about a Brawl stage's fighter light set (Battlefield's by day: an ambient near 0.4, a key light from
// the front above near 0.5). The fighters' materials take it through a 0.5 vertex colour and double it
// in their TEV programs (tex * ras * 2), as the game's do. On a Brawl stage its scene lights instead
// (brawl_stage_draw).
static void brawl_light_view(MeshView *v)
{
    v->nlights = 0;
    v->fog_type = MESH_FOG_NONE;
    Vec3 d = { -0.35F, 0.55F, 0.76F };
    f32 l = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    v->light_dir = (Vec3){ d.x / l, d.y / l, d.z / l };
    v->light_col[0] = v->light_col[1] = v->light_col[2] = 0.55F;
    v->ambient[0] = v->ambient[1] = v->ambient[2] = 0.45F;
    v->tint[0] = v->tint[1] = v->tint[2] = 1.0F, v->tint[3] = s_view_alpha;
}

// Draw a Brawl fighter from its bones' world matrices (world[mdl.nbones]) with the visibility of
// motion `anim` at `frame`.
static f32 s_brawl_egg_frame;   // Yoshi's shield egg colour-animation frame for the next brawl_draw_posed (set by brawl_draw_entity; 0 the plain egg)
static void brawl_draw_posed(Models *m, BrawlFighterEntry *fe, const RmMtx34 *world, s32 sub, const char *anim, f32 frame,
                             const MeshView *v, u32 sw1, const u8 *vis_ev, s32 morph)
{
    MeshGpu *gpu = morph > 0 && morph <= (s32)fe->m.nmorph && fe->morph_gpu[morph - 1] ? fe->morph_gpu[morph - 1] : fe->gpu;   // (the shape-key morph's step, 0 the rest)
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    u32 ns = fe->m.mdl.skin.nslots;
    if (ns > RM_MAX_BONES || fe->m.mdl.ndraws > 1024) return;
    brawl_model_palette(&fe->m, world, pal);
    jcap_rm(world, fe->m.mdl.nbones, jpar_brawl, &fe->m.mdl);
    u32 n = brawl_model_parts_vis(&fe->m, sub, anim, frame, sw1, vis_ev, parts);
    // the motion's texture animations (the eyes): set before every draw, since players share the model
    const BrawlFighterMats *mats = brawl_model_materials(&fe->m, anim, frame);
    for (u32 i = 0; mats && i < mats->n; i++) mesh_set_part_material(gpu, mats->part[i], &mats->mat[i]);
    const BrawlFighterMats *egg = brawl_model_egg_materials(&fe->m, s_brawl_egg_frame);   // (Yoshi's shield egg darkens with the shield's wear)
    for (u32 i = 0; egg && i < egg->n; i++) mesh_set_part_material(gpu, egg->part[i], &egg->mat[i]);
    s_brawl_egg_frame = 0.0F;
    fskin_recolor(m, &fe->sk);
    SuitDrawn *sd = suit_of(MGAME_BRAWL, fe->kind, NULL, fe->costume);
    suit_before(sd, gpu);
    mesh_draw(gpu, parts, n, suit_body_palette(sd, pal, ns), ns, v);
    suit_after(sd, parts, n, pal, ns, world, fe->m.mdl.nbones, v);
    m->stats.draws++;
}

// The model bone of each sim bone: the same index when the names agree (costume 00 is the sim's
// skeleton), else by name.
static const s16 *brawl_bone_map(BrawlFighterEntry *fe, const BrawlChar *c)
{
    u32 n = c->skel.njoints;
    if (fe->sim_bone && fe->nsim == n) return fe->sim_bone;
    bool same = n == fe->m.mdl.nbones;
    for (u32 j = 0; same && c->joint_name && j < n; j++) same = !strcmp(c->joint_name[j], fe->m.mdl.bone[j].name);
    if (same) return NULL;
    free(fe->sim_bone);
    fe->sim_bone = malloc(sizeof *fe->sim_bone * (fe->m.mdl.nbones ? fe->m.mdl.nbones : 1));
    fe->nsim = n;
    for (u32 b = 0; b < fe->m.mdl.nbones; b++) {
        fe->sim_bone[b] = -1;
        for (u32 j = 0; c->joint_name && j < n; j++)
            if (!strcmp(c->joint_name[j], fe->m.mdl.bone[b].name)) {
                fe->sim_bone[b] = (s16)j;
                break;
            }
    }
    return fe->sim_bone;
}

// Kirby's hat (the head gear of the fighter he swallowed, brawl_kcopy.h): the copy resource's group 100 model (FitKirby<Name>00.pac, "WpnKirby<Name>Cap"...),
// article 10 (wnSimple, activated by m96:bec0 with the weapon record of Kirby's data [[getData(5)+0x64]]: group 100, node 410), so its root (TopN) hangs on
// Kirby's BodyBN (bone 10); its other bones hang on their parent's from the rest; drawn with the body's matrices (`body` is Kirby's world bones as drawn).
// Claim brawl.kirby.copy-hat.
static BrawlArtGpu *brawl_art_gpu(Models *m, s32 kind, s32 group, bool costume);
static void brawl_draw_kirby_hat(Models *m, const World *w, const Entity *e, const RmMtx34 *body, const MeshView *v)
{
    const BrawlKcopy *k = brawl_kirby_copy(e);
    if (!k || !k->ported) return;
    const BrawlChar *c = brawl_char(w, e);
    if (c->base.kind != 0x05 || brawl_cext(e)->status == 0x12C) return;   // (the Stone is a body of its own)
    BrawlArtGpu *g = brawl_art_gpu(m, BRAWL_KIND_COPY | k->kind, 100, true);
    if (!g || g->m.mdl.nbones > SM_MAX_BONES || g->m.mdl.ndraws > 1024 || g->m.mdl.skin.nslots > RM_MAX_BONES) return;
    static RmMtx34 world[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    for (u32 b = 0; b < g->m.mdl.nbones; b++) {
        const BrawlMdlBone *hb = &g->m.mdl.bone[b];
        s32 j = -1;
        const char *want = b == 0 ? "BodyBN" : hb->name;   // (the hat's root hangs on node 410, BodyBN)
        for (u32 q = 0; c->joint_name && q < c->skel.njoints; q++)
            if (!strcmp(c->joint_name[q], want)) {
                j = (s32)q;
                break;
            }
        if (j >= 0) {
            world[b] = body[j];
        } else if (hb->parent >= 0 && (u32)hb->parent < b) {
            RmMtx34 rel = mtx34_mul(&g->m.mdl.bone[hb->parent].inv, &hb->bind);
            world[b] = mtx34_mul(&world[hb->parent], &rel);
        } else {
            world[b] = body[0];
        }
    }
    // Ivysaur's hat plays its own motions: his Bullet Seed's subactions (the ability's sub0 + 0..5) start hat motion 0..5 on their first frame (Set Anchored Article
    // SubAction 10 k): the bulb opens and closes. Claim brawl.kirby.copy-ivysaur-hat
    const BrawlExt *kx = brawl_cext(e);
    if (k->kind == 0x1F && kx->motion >= k->sub0 && kx->motion < k->sub0 + k->nsub) {
        Mat43 root;
        for (int r = 0; r < 3; r++)
            for (int q = 0; q < 4; q++) root.m[q][r] = world[0].m[r][q];
        brawl_article_model_pose_motion(&g->m, (u32)(kx->motion - k->sub0), kx->frame, &root, world);
    }
    brawl_article_model_palette(&g->m, world, pal);
    u32 np = brawl_article_model_parts(&g->m, parts);
    mesh_draw(g->gpu, parts, np, pal, g->m.mdl.skin.nslots, v);
    m->stats.draws++;
}

// The frying pan of Kirby's Mr. Game & Watch copy (render-side, never read by the sim). The copied Chef's subaction (788 / 789) makes Kirby's article 14 on
// its frame 1 when there is none, and the status's exit removes it when the next status is another; ftGameWatchTransactor::activeArticle (0x80A58E1C) makes
// it a wnSimple (no id: the probe lists no Weapon for it) from Kirby's weapon record 3 ([[getData(5)+0x64]] + 168): group 2 of FitKirbyGameWatch00.pac,
// node 433 (LHaveN, the node the food leaves from). Claim brawl.kirby.copy-gnw-pan
static void brawl_draw_kirby_pan(Models *m, const World *w, const Entity *e, const BrawlMdl *body_mdl, const RmMtx34 *body, const MeshView *v)
{
    const BrawlChar *c = brawl_char(w, e);
    const BrawlExt *x = brawl_cext(e);
    const BrawlKcopy *k = c->base.kind == 0x05 ? brawl_kirby_copy(e) : NULL;
    if (!k || !k->ported || k->kind != 18 || x->status != k->first || x->frame < 1.0F) return;   // (the repeat restarts at IC 4288, past frame 1)
    s32 hand = brawl_mdl_find_bone(body_mdl, "LHaveN");   // (the drawn model's bone: the copy's whole model is drawn here)
    if (hand < 0) return;
    BrawlArtGpu *g = brawl_art_gpu(m, BRAWL_KIND_COPY | 18, 2, true);
    if (!g || !g->m.mdl.nbones || g->m.mdl.nbones > SM_MAX_BONES || g->m.mdl.ndraws > 1024 || g->m.mdl.skin.nslots > RM_MAX_BONES) return;
    static RmMtx34 world[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    RmMtx34 to_hand = mtx34_mul(&body[hand], &g->m.mdl.bone[0].inv);   // (the model's root on the node)
    for (u32 b = 0; b < g->m.mdl.nbones; b++) world[b] = mtx34_mul(&to_hand, &g->m.mdl.bone[b].bind);
    brawl_article_model_palette(&g->m, world, pal);
    u32 np = brawl_article_model_parts(&g->m, parts);
    // The pan has Mr. Game & Watch's three materials: AGameWatch (the black body), BrdZOffDSGameWatch (the grey shell behind it, no z write: the rim) and
    // BrdDSGameWatch (a double-sided, blended shell with z write and alpha 255, the copy file having no CLR0 to set it). Ours drew that last one over the
    // body: a grey pan where the game's frames show a black one with a grey rim. It is left out (divergence brawl.kirby.copy-looks-2)
    u32 kept = 0;
    for (u32 i = 0; i < np; i++) {
        bool shell = false;
        for (u32 d = 0; d < g->m.mdl.ndraws && !shell; d++)
            shell = g->m.mdl.draw[d].part == (s32)parts[i] && g->m.mdl.draw[d].mat_name && !strcmp(g->m.mdl.draw[d].mat_name, "BrdDSGameWatch");
        if (!shell) parts[kept++] = parts[i];
    }
    mesh_draw(g->gpu, parts, kept, pal, g->m.mdl.skin.nslots, v);
    m->stats.draws++;
}

// Ganondorf's sword in his down taunt (render-side, never read by the sim). AppealLw's other thread makes article 1 ('Generate Article 1 true',
// its motion 0) on frame 0 and removes it on frame 115; Ganondorf's data has no article list, so the sim has no such article and the game's probe
// lists no Weapon for it, but the game draws the model (FitGanonMotionEtc's Etc group 2) by its HaveN on his RHaveN (node 65), the hold the
// script's shine effects (ef_common 17 / 82 on node 65, up its blade) ride. claim brawl.ganon.taunt-sword
static void brawl_draw_ganon_sword(Models *m, const World *w, const Entity *e, const RmMtx34 *body, u32 nbody, const char *anim, const MeshView *v)
{
    const BrawlChar *c = brawl_char(w, e);
    const BrawlExt *x = brawl_cext(e);
    if (c->base.kind != 0x14 || !anim || strncmp(anim, "AppealLw", 8) || x->frame >= 115.0F || nbody <= 65) return;
    BrawlArtGpu *g = brawl_art_gpu(m, 0x14, 2, false);
    if (!g || !g->m.mdl.nbones || g->m.mdl.nbones > SM_MAX_BONES || g->m.mdl.ndraws > 1024 || g->m.mdl.skin.nslots > RM_MAX_BONES) return;
    static RmMtx34 world[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    s32 hv = brawl_mdl_find_bone(&g->m.mdl, "HaveN");
    if (hv < 0) hv = 0;
    RmMtx34 to_hand = mtx34_mul(&body[65], &g->m.mdl.bone[hv].inv);
    for (u32 b = 0; b < g->m.mdl.nbones; b++) world[b] = mtx34_mul(&to_hand, &g->m.mdl.bone[b].bind);
    brawl_article_model_palette(&g->m, world, pal);
    if (g->m.af) {   // (its motion 0's material animation, from the taunt's first frame)
        static u32 mpart[8];
        static RmDraw mmat[8];
        u32 nm = brawl_article_model_materials(&g->m, x->frame, mpart, mmat, 8);
        for (u32 k = 0; k < nm; k++) mesh_set_part_material(g->gpu, mpart[k], &mmat[k]);
    }
    u32 np = brawl_article_model_parts(&g->m, parts);
    mesh_draw(g->gpu, parts, np, pal, g->m.mdl.skin.nslots, v);
    m->stats.draws++;
}

// A Brawl fighter entity: the sim's bone matrices (brawl_skel_pose: the hurtboxes' arithmetic, leg IK
// included), blended toward the previous tick's for interpolation, with its motion's visibility.
// The screen KO of Smash 4 and Ultimate (msc script_225 / lua2cpp_common sub_dead_uniq_process_fix_camera): the game draws the fighter at a place in the
// camera's space (the sim keeps it, the KO point stays the position), turned with the camera's inverse rotation, its face to the camera (Eden's frames
// of ko_up_screen 425: Fox faces the screen; Brawl's is its back, brawl_draw_entity). The pose (row-major 3x4, translation in column 3) is moved from its
// posture position `p0` there: each column turned about y by -facing x 90 degrees, then by the view's inverse rotation, the translation to the camera
// point's world place.
static void dead_fall_place(RmMtx34 *mt, u32 n, Vec3 p0, f32 facing, Vec3 cam, const MeshView *v)
{
    const f32 *vw = v->view;   // (column-major world -> eye: world = R^T (eye - t))
    Vec3 q = { cam.x - vw[12], cam.y - vw[13], cam.z - vw[14] };
    Vec3 wp = { vw[0] * q.x + vw[1] * q.y + vw[2] * q.z, vw[4] * q.x + vw[5] * q.y + vw[6] * q.z, vw[8] * q.x + vw[9] * q.y + vw[10] * q.z };
    f32 f = facing < 0.0F ? -1.0F : 1.0F;
    for (u32 j = 0; j < n; j++)
        for (int k = 0; k < 4; k++) {
            Vec3 a = { mt[j].m[0][k], mt[j].m[1][k], mt[j].m[2][k] };
            if (k == 3) a = v3_sub(a, p0);
            Vec3 t = { -f * a.z, a.y, f * a.x };
            Vec3 b = { vw[0] * t.x + vw[1] * t.y + vw[2] * t.z, vw[4] * t.x + vw[5] * t.y + vw[6] * t.z, vw[8] * t.x + vw[9] * t.y + vw[10] * t.z };
            if (k == 3) b = v3_add(b, wp);
            mt[j].m[0][k] = b.x, mt[j].m[1][k] = b.y, mt[j].m[2][k] = b.z;
        }
}

static void brawl_draw_entity(Models *m, const World *w, const World *prev, f32 alpha, s32 i, s32 costume, const MeshView *v)
{
    const Entity *e = &w->entities[i];
    const BrawlChar *c = brawl_char(w, e);
    BrawlFighterEntry *fe = NULL;
    // Kirby wearing Donkey Kong's, Falco's (...) ability: the copy file's whole model in place of his own (Kirby's skeleton, moveset and motions;
    // plain Kirby while it loads and in the Stone). claim brawl.kirby.copy-model
    const BrawlKcopy *kc = c->base.kind == 0x05 && brawl_cext(e)->status != 0x12C ? brawl_kirby_copy(e) : NULL;
    if (kc && kc->ported && brawl_kcopy_whole_model(kc) >= 0) fe = brawl_fighter(m, BRAWL_KIND_COPY | kc->kind, costume);
    if (!fe) fe = brawl_fighter(m, c->base.kind, costume);
    if (!fe || fe->m.mdl.nbones > SM_MAX_BONES) return;
    static Mat43 cur[SM_MAX_BONES], old[SM_MAX_BONES];
    u32 n = brawl_skel_pose_draw(w, e, cur);
    const BrawlExt *x = brawl_cext(e);
    if (x->hidden) return;   // a script turned the model off (0B 02: Meta Knight's Dimensional Cape)
    bool lerp = false;
    if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind && prev->entities[i].game == e->game &&
        prev->entities[i].fighter.port == e->fighter.port && prev->entities[i].fighter.chr == e->fighter.chr) {
        const Entity *pe = &prev->entities[i];
        f32 dx = pe->posture.pos.x - e->posture.pos.x, dy = pe->posture.pos.y - e->posture.pos.y;
        lerp = dx * dx + dy * dy < 40.0F * 40.0F && brawl_cext(pe)->motion == x->motion && brawl_skel_pose_draw(prev, pe, old) == n;
    }
    // The screen KO (ref: ftStatusUniqProcessDead::execFixCamera): the fighter is put at the inverse camera matrix times its place in the
    // camera's space (RA-Float 8..10) and turned as the camera is, where the sim keeps the KO point (divergence brawl.ko.screen-place): the
    // pose is moved there from this view, its back to the camera as the game shows it (about y by 180 - facing x 90 degrees) and turned by the
    // view's inverse rotation
    Vec3 bcp;
    if (brawl_dead_up_fall_view(e, &bcp)) {
        lerp = false;
        const f32 *vw = v->view;   // (column-major world -> eye: world = R^T (eye - t))
        Vec3 q = { bcp.x - vw[12], bcp.y - vw[13], bcp.z - vw[14] };
        Vec3 wp = { vw[0] * q.x + vw[1] * q.y + vw[2] * q.z, vw[4] * q.x + vw[5] * q.y + vw[6] * q.z, vw[8] * q.x + vw[9] * q.y + vw[10] * q.z };
        Vec3 p0 = e->posture.pos;
        f32 f = e->posture.facing < 0 ? -1.0F : 1.0F;
        for (u32 j = 0; j < n; j++)
            for (int k = 0; k < 4; k++) {
                Vec3 a = { cur[j].m[k][0], cur[j].m[k][1], cur[j].m[k][2] };
                if (k == 3) a = v3_sub(a, p0);
                Vec3 t = { f * a.z, a.y, -f * a.x };
                Vec3 b = { vw[0] * t.x + vw[1] * t.y + vw[2] * t.z, vw[4] * t.x + vw[5] * t.y + vw[6] * t.z, vw[8] * t.x + vw[9] * t.y + vw[10] * t.z };
                if (k == 3) b = v3_add(b, wp);
                cur[j].m[k][0] = b.x, cur[j].m[k][1] = b.y, cur[j].m[k][2] = b.z;
            }
    }
    const s16 *map = brawl_bone_map(fe, c);
    static RmMtx34 world[SM_MAX_BONES];
    for (u32 b = 0; b < fe->m.mdl.nbones; b++) {
        s32 j = map ? map[b] : (s32)b;
        if (j < 0 || (u32)j >= n) {
            // no sim bone: it follows its parent at its bind offset (Kirby's whole-model copies have bones of their own: Olimar's antennae and their
            // lights, which stood at the world origin stretched out to him; the playtest's note "untested", PB-B-KIRBY-COPY2), else rest in model space
            s32 p = fe->m.mdl.bone[b].parent;
            if (p >= 0 && (u32)p < b) {
                RmMtx34 ip = mtx34_inverse(&fe->m.mdl.bone[p].bind), rel = mtx34_mul(&ip, &fe->m.mdl.bone[b].bind);
                world[b] = mtx34_mul(&world[p], &rel);
            } else world[b] = fe->m.mdl.bone[b].bind;
            continue;
        }
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 4; k++) {
                f32 a = cur[j].m[k][r];
                world[b].m[r][k] = lerp ? old[j].m[k][r] + (a - old[j].m[k][r]) * alpha : a;
            }
    }
    // Capes, hair and tails (brawl_hair.h): the chains' bones from the render's own simulation over this tick's pose
    static int no_hair = -1;   // SM_NO_HAIR=1: the animated pose, for comparisons
    if (no_hair < 0) no_hair = getenv("SM_NO_HAIR") != NULL;
    const s32 hs = hair_slot(i);
    if (fe->m.hair && !no_hair && hs < MAX_BRAWL_HAIR) {
        if (!m->bhair[hs]) m->bhair[hs] = brawl_hair_new();
        static RmMtx34 cw[SM_MAX_BONES];
        for (u32 b = 0; b < fe->m.mdl.nbones; b++) {
            s32 j = map ? map[b] : (s32)b;
            if (j < 0 || (u32)j >= n) {
                cw[b] = fe->m.mdl.bone[b].bind;
                continue;
            }
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 4; k++) cw[b].m[r][k] = cur[j].m[k][r];
        }
        // (the stage's lines as this tick has them, as the blob shadows read them: the cloth lies on the floor, claim brawl.hair.ground)
        Stage gst;
        bool have_st = sim_ofc(w)->magic == SIM_MAGIC && world_stage(w);
        if (have_st) gst = world_stage_view(w);
        // (the fighters' wind areas open this tick, PSA 14 07: brawl_wind.h, claim brawl.hair.wind)
        BrawlWindArea wind[BRAWL_WIND_MAX];
        u32 nwind = brawl_wind_areas(w, wind, BRAWL_WIND_MAX);
        brawl_hair_update(m->bhair[hs], fe->m.hair, &fe->m.mdl, w->tick, x->frozen != 0, cw, have_st ? &gst : NULL, units_k(w, e->game), wind, nwind);
        brawl_hair_apply(m->bhair[hs], fe->m.hair, lerp ? alpha : 1.0F, world);
    }
    // A hit's shake (the victim's model jitters through the hit's frames; presentation only, claim brawl.fx.hit-shake)
    f32 sh[3];
    if (m->shake_fn && m->shake_fn(m->shake_user, w, i, sh))
        for (u32 b = 0; b < fe->m.mdl.nbones; b++)
            for (int r = 0; r < 3; r++) world[b].m[r][3] += sh[r];
    const char *anim = NULL;
    if (x->motion >= 0 && (u32)x->motion < c->nsubs && c->subs[x->motion].clip) {
        const Clip *cl = world_clip(w, c->subs[x->motion].clip);
        anim = cl ? cl->name : NULL;
    }
    fighter_overlay(m, w, i);   // the flash overlay (PSA module 0x21, the helpless start; brawl_vfx.c v_overlay)
    // ref: ftYoshiStatusUniqProcessGuard (m95:aecc): the egg's CLR0 frame is 100 x (1 - shield health / IC 3233) while he guards
    if (c->base.kind == 0x04 && e->hit.shield.active) {
        f32 mx = brawl_ic_basic_f(w, (Entity *)e, 3233), hf = mx > 0.0F ? x->la_float[3] / mx : 1.0F;   // (Float_Guard_Shield, LA-Float 3)
        s_brawl_egg_frame = 100.0F * (1.0F - (hf < 0.0F ? 0.0F : hf > 1.0F ? 1.0F : hf));
    }
    // ref: ftWarioCommon::processUpdate (0x80A6282C): the Waft's charge sets an SHP0 (AnmShp, FitWarioStomach) to frame charge / full * 100, the belly's shape key
    // from 0 to 1 over the whole charge; drawn in the nearest of the model's four steps (claim brawl.wario.belly-morph)
    s32 morph = 0;
    if (fe->m.nmorph && c->base.kind == 0x15) {
        f32 top = (f32)brawl_ic_basic_i(w, (Entity *)e, 24004) * 60.0F, wgt = top > 0.0F ? (f32)x->la_int[65] / top : 0.0F;
        morph = (s32)(wgt * 3.0F + 0.5F);
    }
    suit_ctx_begin(w, i);   // (the suits: suitdraw.h)
    brawl_draw_posed(m, fe, world, x->motion, anim, x->frame, v, brawl_koopa_shell(w, e) ? 2u : x->vis_sw1, x->vis_ev, morph);   // (Whirling Fortress: the shell alone)
    suit_ctx_end();
    brawl_draw_kirby_hat(m, w, e, world, v);
    brawl_draw_kirby_pan(m, w, e, &fe->m.mdl, world, v);
    brawl_draw_ganon_sword(m, w, e, world, fe->m.mdl.nbones, anim, v);
}

#ifdef SM_HAVE_SM4SH
// --- Smash 4 ---------------------------------------------------------------------------------------



// Smash 4's lighting stand-in (tier 2): one white light from the front-left above and an ambient
// that leaves the shadowed side about half lit (the stages' light sets, light.bin, aren't imported).
static void sm4sh_light_view(MeshView *v)
{
    v->nlights = 0;
    v->fog_type = MESH_FOG_NONE;
    Vec3 d = { -0.35F, 0.55F, 0.76F };
    f32 l = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    v->light_dir = (Vec3){ d.x / l, d.y / l, d.z / l };
    v->light_col[0] = v->light_col[1] = v->light_col[2] = 0.75F;
    v->ambient[0] = v->ambient[1] = v->ambient[2] = 0.52F;
    v->tint[0] = v->tint[1] = v->tint[2] = 1.0F, v->tint[3] = s_view_alpha;
}

// Draw a Smash 4 fighter from its bones' world matrices (world[m.nbones]): each visible palette group
// with its own palette, the opaque draws of every group before the translucent ones. The meshes shown:
// visibility row `row` (sm4sh_model_vis_motion / _anim, -1 none) at `frame`, the blink loop at `clock`.
// The meshes each state of a Model_Changer changer shows (the ACMD command of the game and expression scripts: Sm4shExt.mchg; the game's
// tables are native code; claim sm4sh.model.changer). Tier 3: the order of Ultimate's visibility sets (its param_visibility_data_body, whose
// sets name the same meshes) where the Smash 4 scripts' calls agree with it (Bowser Jr.'s down tilt (2, 1) the tongue, forward tilt (2, 3) the
// forks, jab (2, 4) the gloves, down smash (2, 5) the iron balls), else from the meshes' names, the bones they ride and the motions that set
// each state; checked against the game's frames (tests/sm4sh/gfx_props_*). A state names meshes by their stem (the name before "_VIS" or
// "_O_OBJ", lowercase, spaces between); "*" leaves the changer's meshes as the material animations have them. `own`, when set, is every mesh
// the changer decides (else the union of its states'): those not in the current state are hidden. `rest` is the state before any call.
typedef struct { const char *fighter; u8 changer, rest; const char *own; const char *state[10]; } Sm4shChanger;
static const Sm4shChanger kSm4shChangers[] = {
    // Peach: changer 0 her forward smash's weapon (instance int 0x83: 0 the frying pan, 1 the golf club, 2 the tennis racket, by the game script's boxes:
    // 18 at 80 degrees, 13 at 28, 15 at 361), none at rest; changer 1 the crown, on her head or in her hand (her forward air, frames 3 .. 43)
    { "peach", 0, 0, NULL, { "", "panm", "clubm", "racketm" } },
    { "peach", 1, 0, NULL, { "crownm", "crownbm" } },
    // Mr. Game & Watch: one past Ultimate's set order (head, helmet, lhand, oil, rhand, zzz, hand: his sleep's changer 6 counts the Zzz, as
    // Ultimate's sixth set). Changer 1 his head: 1 the plain head (HeadM, NoseM; every stand, walk and fall), 2 the blowing head (HeadBM, NoseM2;
    // up air): both are on in the model, so without it he wore two noses; its 0 (dash attack, down tilt) and 3 (up smash) are left as the model
    // has them. Changer 2 the helmet (dash attack). Changer 3 the left hand's prop, the meshes in name order (as every call agrees: 1 the alarm
    // in his pummel and taunts, 4 the chair in forward tilt, 5 the flag in up tilt, 6 the key in down air, 7 the pan in Chef, 8 the hammer in
    // down smash and Judge); changer 5 the right hand's hammer (down smash).
    { "gamewatch", 1, 1, NULL, { "*", "headm nosem", "headbm nosem2", "*" } },
    { "gamewatch", 2, 0, NULL, { "", "helmetm" } },
    { "gamewatch", 3, 0, NULL, { "", "alarmm", "blockm", "bucketm", "chairm", "flagm", "keym", "panm", "lhammerm" } },
    { "gamewatch", 5, 0, NULL, { "", "rhammerm" } },
    // Bowser Jr.: the Clown Car (off in his down taunt and Win2), its face (2 the mouth open: dash attack, down tilt), its weapon, its shoulders
    { "koopajr", 0, 1, NULL, { "", "koopajr_clown_body" } },
    { "koopajr", 1, 1,
      "koopajr_clown_closemouth koopajr_clown_openmouth koopajr_clown_eyen koopajr_clown_eye_talk koopajr_clown_eye_ouch koopajr_clown_escape "
      "koopajr_clown_mouth_talk koopajr_clown_mouth_ouch koopajr_clown_eye_heavyouch",
      { "", "*", "koopajr_clown_openmouth koopajr_clown_eyen", "*" } },
    { "koopajr", 2, 0, NULL,
      { "", "koopajr_tongue", "koopajr_drill_l koopajr_drill_r", "koopajr_fork_l koopajr_fork_r", "koopajr_glove_l koopajr_glove_r",
        "koopajr_ironball_l koopajr_ironball_r", "koopajr_saw", "koopajr_cannon" } },
    { "koopajr", 3, 0, NULL, { "", "koopajr_sholder_l" } },
    { "koopajr", 4, 0, NULL, { "", "koopajr_sholder_r" } },
    // Diddy Kong: the Rocketbarrels (shown by his up special's charge, hidden when it ends), the Final Smash's popguns (his neutral special's: below),
    // his head's shadow cards (off in two taunts)
    { "diddy", 0, 1, NULL, { "barreljet", "" } },
    { "diddy", 1, 1, NULL, { "diddy_gun", "" } },
    { "diddy", 2, 0, NULL, { "head_normallf_shadow head_normalrf_shadow head_normalb_shadow", "head_normallf_shadow head_normalrf_shadow head_normalb_shadow", "", "" } },
    // Meta Knight: the cape, the wings (his rolls' frames 4 .. 13, his up taunt), none, the cape of his Lose
    { "metaknight", 0, 0, NULL, { "mantle", "wing", "", "metamantlem" } },
    // the holstered blaster on Fox's and Falco's leg, gone while the blaster is out (their neutral special, throws, side taunt)
    { "fox", 0, 0, NULL, { "fox_blaster", "" } },
    { "falco", 0, 0, NULL, { "falco_blaster", "" } },
    // the ball forms: Samus's Morph Ball (her rolls, down special), Sonic's spin, Yoshi's egg (rolls, shield, Egg Roll), Giga Bowser's shell
    { "samus", 0, 0, NULL,
      { "samus_body arm_cannon4 shourder_pad_l shourder_pad_r arm_l1 arm_l2 arm_l3 arm_r1 arm_r2 bust2 helmet3 knee_l knee_r leg_l leg_r pad_inner1 pad_inner4",
        "samus_ball", "*" } },
    { "sonic", 0, 0, NULL, { "sonic_m sonic_ringm", "sonic_spherem" } },
    { "yoshi", 0, 0, NULL, { "yoshi_body fullhand", "tamagom" } },
    { "koopag", 0, 0, NULL, { "mainbody", "shellmodel" } },
    // Toon Link: his sword (changer 0) and shield (1) in hand or on his back (KenMb, TateMb): his victories, losses and up taunt set (0, 1)
    // and (1, 1), the taunt (0, 0) and (1, 0) again at 104 (the victory index's Model_Changer rows; tier 3 from the meshes' names, claim
    // sm4sh.toonlink.model-changer). In the victories he holds the pig or the Wind Waker instead (kSm4shPoseArticles)
    { "toonlink", 0, 0, NULL, { "kenm kenedgem", "kenmb" } },
    { "toonlink", 1, 0, NULL, { "tatem", "tatemb" } },
    // Little Mac's training sweatsuit: his entrance sets (0, 1) from frame 0 and (0, 0) at 70, when he throws it off (the towel article flies
    // from there); the pink hoodie he jogs in wearing in Cemu's frames (S4-ENTRY1, entry_littlemac k0 .. k60)
    { "littlemac", 0, 0, NULL, { "littlemac_body", "littlemac_swet" } },
    // Bayonetta: changer 2 the butterfly wings (butterflywing_NSC), 0 out, 1 (the rest) away: her double jumps' expressions set (2, 0) at frame 0 and
    // (2, 1) at 29, her wall jump's (2, 0) at 7 and (2, 1) at 33; the game's frames show the wings over those frames (movement_bayonetta 561 .. 590,
    // BAYO-FX; claim sm4sh.bayonetta.wings)
    { "bayonetta", 2, 1, NULL, { "butterflywing_nsc", "" } },
    // Pac-Man: changer 0 his form, 0 the 3D Pac-Man (as the material animations have his face), 1 the arcade Pac-Man (PizaM, the round disc with
    // its wedge, 4.5 across at his middle: the form his rolls, dodges, down throw and the side and up specials' expression scripts switch to,
    // Model_Changer(0, 1)): his body, face, eyes, mouths and the gloves and shoes (colorparts) hidden. Playtest 2026-12-23: the Power Pellet's
    // travel showed his face. Tier 3 from the meshes' names, sizes and the scripts that set it (claim sm4sh.pacman.model-changer); his win
    // pose's state 2 is left as the model has it
    { "pacman", 0, 0,
      "colorparts pacman pacman_facen pacman_hanamayu pacman_openblink_eye pacman_halfblink_eye pacman_blink_eye pacman_ouch_eye pacman_furafura_eye "
      "pacman_pattrn_eye pacman_mouth pacman_talk_mouth pacman_ouch_mouth pacman_heavyouch_mouth pacman_sorori_mouth pacman_down_mouth "
      "pacman_capture_mayu_eye pacman_bound_mouth pacman_down_eye pacman_capture_mayu_eyeflip pacman_pattrn_eyeflip pizam",
      { "*", "pizam", "*" } },
};

// A mesh's stem: its name before "_VIS" (or "_O_OBJ"), lowercase, trailing underscores dropped ("LhandMove__VIS_O_OBJ" -> "lhandmove").
static void sm4sh_mesh_stem(const char *name, char *out, size_t n)
{
    const char *v = strstr(name, "_VIS");
    const char *o = strstr(name, "_O_OBJ");
    size_t l = v ? (size_t)(v - name) : o ? (size_t)(o - name) : strlen(name);
    if (o && (!v || o < v)) l = (size_t)(o - name);
    if (l >= n) l = n - 1;
    for (size_t i = 0; i < l; i++) out[i] = (char)(name[i] >= 'A' && name[i] <= 'Z' ? name[i] + 32 : name[i]);
    while (l > 0 && out[l - 1] == '_') l--;
    out[l] = 0;
}

// Whether the space-separated list names stem `st`.
static bool sm4sh_stem_listed(const char *list, const char *st)
{
    const size_t n = strlen(st);
    for (const char *p = list; p && *p;) {
        while (*p == ' ') p++;
        const char *q = p;
        while (*q && *q != ' ') q++;
        if ((size_t)(q - p) == n && n && !strncmp(p, st, n)) return true;
        p = q;
    }
    return false;
}

// The states the game's native status code picks, which no script shows (tier 3: Ultimate's status code picks the same sets: Bowser Jr.'s
// SPECIAL_N item_cannon, claim ult.model.visibility-keep; Diddy Kong's popgun is his body's gun mesh as in Ultimate's SPECIAL_N): while the fighter
// is in [lo, hi], changer `changer` is in state `state` (claim sm4sh.model.changer)
static const struct { const char *fighter; u16 lo, hi; u8 changer, state; } kSm4shStatusChangers[] = {
    { "koopajr", 0x152, 0x152, 2, 7 }, { "koopajr", 0x157, 0x158, 2, 7 },   // (Clown Kart Cannon: SpecialN, its hold and its shot)
    { "diddy", 0x152, 0x152, 1, 0 }, { "diddy", 0x157, 0x159, 1, 0 },       // (Peanut Popgun: SpecialN, its charge, its shot and its blow-up)
};

// force[] for a fighter's changers in their states (mchg: Sm4shExt.mchg, state + 1, 0 the rest; false: the fighter has none)
static bool sm4sh_part_meshes(const Sm4shFighterModel *fm, const char *fighter, const u8 *mchg, s32 status, u8 *force)
{
    bool any = false;
    char st[64];
    for (u32 k = 0; k < SM_ARRAY_COUNT(kSm4shChangers); k++) {
        const Sm4shChanger *c = &kSm4shChangers[k];
        if (strcmp(c->fighter, fighter) || c->changer >= S4_MCHG) continue;
        s32 s = mchg[c->changer] ? mchg[c->changer] - 1 : c->rest;
        for (u32 q = 0; q < SM_ARRAY_COUNT(kSm4shStatusChangers); q++)
            if (!strcmp(kSm4shStatusChangers[q].fighter, fighter) && kSm4shStatusChangers[q].changer == c->changer && status >= kSm4shStatusChangers[q].lo &&
                status <= kSm4shStatusChangers[q].hi)
                s = kSm4shStatusChangers[q].state;
        const char *show = s >= 0 && s < (s32)SM_ARRAY_COUNT(c->state) ? c->state[s] : "";
        if (!show) show = "";
        if (!strcmp(show, "*")) continue;
        for (u32 i = 0; i < fm->nmeshes && i < 256; i++) {
            sm4sh_mesh_stem(fm->mesh[i].name, st, sizeof st);
            bool owned = c->own && sm4sh_stem_listed(c->own, st);
            for (u32 j = 0; !c->own && !owned && j < SM_ARRAY_COUNT(c->state); j++) owned = c->state[j] && strcmp(c->state[j], "*") && sm4sh_stem_listed(c->state[j], st);
            if (!owned || force[i] == 1) continue;
            force[i] = sm4sh_stem_listed(show, st) ? 1 : 2;
            any = true;
        }
    }
    return any;
}

// Bowser Jr. out of his Clown Car (Abandon Ship: instance flag 0x2000007A, set by his MSC's script_2313 as he jumps out, 0x15D, and cleared as
// the car comes back at the landing, 0x162; sp_koopajr_hi_ground 395 / 496): the car falls on as its own article (remainclown), so his model
// shows him alone, the car's meshes (its body, face, arms and tools) hidden (presentation only; the game's mesh switch is native code, tier 3
// from the meshes' names: claim sm4sh.koopajr.abandon-hide).
static bool sm4sh_koopajr_out(const World *w, const Entity *e, const Sm4shChar *c, const Sm4shFighterModel *fm, u8 *force)
{
    static const char *const kCar[] = { "Koopajr_clown_", "Koopajr_sholder_", "Koopajr_hand_", "Koopajr_index_", "Koopajr_unfold_", "Koopajr_hold_",
                                        "Koopajr_cannon_", "Koopajr_tongue_", "Koopajr_drill_", "Koopajr_fork_", "Koopajr_glove_", "Koopajr_ironball_",
                                        "Koopajr_saw_" };
    if (strcmp(c->base.name, "koopajr") || !sm4sh_work_flag((World *)w, (Entity *)e, 0x2000007Au)) return false;
    bool any = false;
    for (u32 i = 0; i < fm->nmeshes && i < 256; i++)
        for (u32 k = 0; k < SM_ARRAY_COUNT(kCar); k++)
            if (!strncmp(fm->mesh[i].name, kCar[k], strlen(kCar[k]))) force[i] = 2, any = true;
    return any;
}

static const u8 *s_sm4sh_force;
// The hold joints of each fighter as its body was last drawn this frame (by entity index): an entrance weapon with a kSm4shPropHold row rides them
#define S4_HAND_CACHE 64
static struct { u32 frame; RmMtx34 rhave, lhave, body, head, throwj; u8 ok, body_ok, head_ok, throw_ok; } s_sm4sh_hands[S4_HAND_CACHE];   // (body: Kirby's BodyBN, his copy hat's joint;
                                                                                                                                     // head, throwj: Villager's HeadN and ThrowN, his Balloon Trip's helmet and balloons)
static u32 s_sm4sh_hands_frame;   // (the next sm4sh_draw_posed's mesh choices: set by sm4sh_draw_entity for its body)

// The suit over a Smash 4 fighter (suitdraw.h): the shell and its details were built on the studio's copy of the model, every
// vertex on its global skin slot, so they draw in one call with the global palette (fe->pal) over the groups' parts.
static void sm4sh_suit_after(Sm4shFighterEntry *fe, SuitDrawn *sd, const u32 *groups, u32 n, const RmMtx34 *world, bool mirror, const MeshView *base)
{
    static u32 gparts[4096];
    for (u32 i = 0; i < n && i < 4096; i++) gparts[i] = fe->m.group[groups[i]].part;
    MeshView v = *base;
    v.mirror = mirror;
    suit_after(sd, gparts, n < 4096 ? n : 4096, fe->pal, fe->m.skin.nslots, world, fe->m.nbones, &v);
}

// A Smash 4 fighter in its mirrored stance drawn as the game draws it (as Ultimate's, ult_lr_unmirrored): the left and right
// bones' motions traded, not the mesh mirrored. SM_ULT_LR_MIRROR=1 draws the plain mirror (both games). The traded pose, NULL
// for the plain mirror (an article, a model without twins).
static const RmMtx34 *sm4sh_lr_unmirrored(Sm4shFighterEntry *fe, const RmMtx34 *world)
{
    static s32 plain = -1;
    if (plain < 0) plain = getenv("SM_ULT_LR_MIRROR") && atoi(getenv("SM_ULT_LR_MIRROR")) != 0;
    const u32 nb = fe->m.nbones;
    if (plain || fe->article || nb > 1024 || !fe->m.bind || !fe->m.bone_name) return NULL;
    if (!fe->lr_swap && fe->lr_twins == 0) {
        fe->lr_swap = malloc(sizeof *fe->lr_swap * nb), fe->lr_corr = malloc(sizeof *fe->lr_corr * nb);
        fe->lr_twins = fe->lr_swap && fe->lr_corr ? (s32)rm_lr_table(fe->m.bone_name[0], sizeof fe->m.bone_name[0], nb, fe->m.bind, fe->lr_swap, fe->lr_corr) : 0;
    }
    if (fe->lr_twins < 4) return NULL;
    static RmMtx34 traded[1024];
    rm_lr_unmirror(nb, fe->lr_swap, fe->lr_corr, world, traded);
    return traded;
}

static void sm4sh_draw_posed(Models *m, Sm4shFighterEntry *fe, const RmMtx34 *world, s32 row, f32 frame, f32 clock,
                             const MeshView *base)
{
    static u32 groups[4096];
    static Mat43 local[RM_MAX_BONES];
    if (fe->m.ngroups > 4096) return;
    jcap_rm(world, fe->m.nbones, jpar_sm4sh, &fe->m);
    // A mirroring placement (the stance flip) turns the faces over, unless it is drawn as the game draws it: the twins' motions
    // traded (rm_lr_unmirror; claim sm4sh.anim.flip), the textures the right way round.
    const RmMtx34 *r = &world[0];
    f32 det = r->m[0][0] * (r->m[1][1] * r->m[2][2] - r->m[1][2] * r->m[2][1]) -
              r->m[0][1] * (r->m[1][0] * r->m[2][2] - r->m[1][2] * r->m[2][0]) +
              r->m[0][2] * (r->m[1][0] * r->m[2][1] - r->m[1][1] * r->m[2][0]);
    if (det < 0.0F) {
        const RmMtx34 *traded = sm4sh_lr_unmirrored(fe, world);
        if (traded) world = traded, det = 1.0F;
    }
    sm4sh_model_palette(&fe->m, world, fe->pal);
    u32 n = sm4sh_model_groups_force(&fe->m, row, frame, clock, s_sm4sh_force, groups);
    s_sm4sh_force = NULL;
    // the eyes' gaze: the material animations' colour UVs (set each draw: the entry's draws are shared)
    if (fe->m.nuvdraw) {
        f32 uv[64][6];
        u32 nu = sm4sh_model_uv_at(&fe->m, row, frame, clock, uv);
        for (u32 i = 0; i < nu; i++) mesh_set_draw_texmtx(fe->gpu, fe->m.uvdraw[i].draw, 0, uv[i]);
    }
    SuitDrawn *sd = suit_of(MGAME_SM4SH, 0, fe->name, fe->costume);
    suit_before(sd, fe->gpu);
    const Mat43 *bpal = suit_body_palette(sd, fe->pal, fe->m.skin.nslots);   // (the cloth slots collapsed while suited)
    for (int pass = 0; pass < 2; pass++) {
        MeshView v = *base;
        v.mirror = det < 0.0F;
        v.opa_only = pass == 0;
        v.xlu_only = pass == 1;
        for (u32 i = 0; i < n; i++) {
            const Sm4shPaletteGroup *g = &fe->m.group[groups[i]];
            sm4sh_model_group_palette(&fe->m, groups[i], bpal, local);
            if (mesh_capture() == MESH_CAPTURE_SLOT) mesh_set_capture_tag(BAKE_TAG(s_bake_body, groups[i] + 1));   // (the bone layer: the group's slots)
            fskin_recolor(m, &fe->sk);   // (the table holds for one mesh_draw)
            if (m->s4_ovl_on) mesh_set_overlay(&m->s4_ovl);   // (the overlay holds for one mesh_draw too)
            mesh_draw(fe->gpu, &g->part, 1, local, g->n, &v);
        }
    }
    if (sd) sm4sh_suit_after(fe, sd, groups, n, world, det < 0.0F, base);
    else suit_body_end();
    m->stats.draws++;
}

// The model bones' world matrices from the sim's joints (by name: the sim's skeleton is costume 0's
// VBN), a bone the sim lacks following its parent at its bind offset.
static void sm4sh_world_from_sim(Sm4shFighterEntry *fe, const Sm4shChar *c, const Mat43 *cur, const Mat43 *old, f32 alpha, u32 n,
                                 RmMtx34 *world)
{
    const void *key = c->skel4;
    if (fe->sim_skel != key || !fe->sim_joint) {
        free(fe->sim_joint);
        fe->sim_joint = malloc(sizeof *fe->sim_joint * (fe->m.nbones ? fe->m.nbones : 1));
        for (u32 b = 0; b < fe->m.nbones; b++) {
            fe->sim_joint[b] = -1;
            if (!c->skel4) {
                if (b < c->skel.njoints) fe->sim_joint[b] = (s16)b;
                continue;
            }
            for (u32 j = 0; j < c->skel4->nbones; j++)
                if (!strcmp(c->skel4->bone[j].name, fe->m.bone_name[b])) {
                    fe->sim_joint[b] = (s16)j;
                    break;
                }
        }
        fe->sim_skel = key;
    }
    for (u32 b = 0; b < fe->m.nbones; b++) {
        s32 j = fe->sim_joint[b];
        if (j >= 0 && (u32)j < n) {
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 4; k++) {
                    f32 a = cur[j].m[k][r];
                    world[b].m[r][k] = old ? old[j].m[k][r] + (a - old[j].m[k][r]) * alpha : a;
                }
        } else {
            s16 p = fe->m.parent[b];
            world[b] = p >= 0 && (u32)p < b ? mtx34_mul(&world[p], &fe->rel[b]) : fe->m.bind[b];
        }
    }
}

static s32 sm4sh_bone_named(const Sm4shFighterModel *m, const char *name)
{
    for (u32 b = 0; name && b < m->nbones; b++)
        if (!strcmp(m->bone_name[b], name)) return (s32)b;
    return -1;
}

// A fighter's prop articles (sm4sh_match.c kPropArticles: Mario's Cape and F.L.U.D.D., the bows, Kirby's hammer ..): the sim only knows
// that one exists (Sm4shExt.mw.articles, between its generate and its removal), it makes no entity. They are drawn here with their owner,
// each its own model (fighter/<f>/model/<article>) playing the animation its pack has for the owner's motion at the owner's frame
// (sm4sh_article_owner_motion; none: not shown). Placement (claim sm4sh.props.draw): the prop's animations are laid out in the owner's
// model space (the cape's HaveN keys follow Mario's LHaveN through SpecialS), so the model goes on the owner's TransN; a prop with a row
// below instead puts its own joint `attach` (as its animation poses it, its scale kept) on the owner's joint `hand`, which follows the
// owner's real pose (IK, blends) where the prop's animation only follows his clip. The hands are Ultimate's (the same models; tier 3 from
// its frames: claim ult.mario.cape-model, ult.mario.fludd-model) and Smash 4's frames (PB-W-S4-MARIO).
static const struct { const char *fighter, *article, *hand, *attach; } kSm4shPropHold[] = {
    { "mario", "mantle", "RHaveN", "HaveN" },   // (RHaveN, not Ultimate's HaveL: sp_mario_s_hit 406 .. 418 against the game's frames)
    { "mariod", "drmantle", "RHaveN", "HaveN" },   // (Mario's cape's model and motions: the same hand, unchecked)
    { "mario", "pump", "HipN", "HaveN" },
    { "dedede", "jethammer", "RHaveN", "HaveN" },   // (the Jet Hammer: Cemu frames of sp_dedede_lw_walk, PB-W-S4-DEDEDE)
    // Peach's Parasol: its SpecialHiStart animation carries the rise the sim takes out of her as root motion, so it rides her hand (PB-W-S4-PEACH,
    // against the game's frames of sp_peach_hi_hold 420 / 480)
    { "peach", "kassar", "RHaveN", "HaveN" },
};

// The owner's own meshes a shown prop replaces (the ACMD Model_Changer the prop's motions set, whose tables are native code): the
// joint whose subtree is folded away while the prop shows. Dedede's Jet Hammer motions set Model_Changer(2, 1) and his HammerM1..3
// (on HammerJ) go (claim sm4sh.props.draw).
static const struct { const char *fighter, *article, *joint; } kSm4shPropHide[] = {
    { "dedede", "jethammer", "HammerJ" },
};

// A live prop article `d` of the fighter (its article bit) and the animation its pack has for the owner's motion; -1: not shown.
static s32 sm4sh_prop_clip(Models *m, const Sm4shChar *c, const Sm4shExt *x, const Sm4shWeaponDef *d, s32 costume, Sm4shFighterEntry **out)
{
    *out = NULL;
    if (d->prop != 1 || d->article < 0 || d->article >= 32 || !((x->mw.articles >> d->article) & 1) || d->name[0] == '-') return -1;
    if (x->motion < 0 || (u32)x->motion >= c->nmotions) return -1;
    CostumeRef cr;
    const s32 slot = costume_ref(m, MGAME_SM4SH, c->base.kind, costume, &cr) ? cr.slot : 0;
    char name[64];
    snprintf(name, sizeof name, "%s/%s", c->base.name, d->name);
    Sm4shFighterEntry *pe = sm4sh_entry_at(m, name, slot, true);
    if (!pe || !pe->m.nbones || pe->m.nbones > 1024) return -1;
    *out = pe;
    return sm4sh_article_owner_motion(&pe->am, c->motions[x->motion].hash);
}

// The owner's pose with the joints its shown props replace folded to a point (kSm4shPropHide); false: nothing to hide.
static bool sm4sh_prop_hide(Models *m, const Entity *e, const Sm4shChar *c, const Sm4shFighterEntry *fe, const RmMtx34 *world, s32 costume,
                            RmMtx34 *out)
{
    const Sm4shExt *x = sm4sh_cext(e);
    bool any = false;
    if (!x->mw.articles || !c->weapons) return false;
    for (u32 i = 0; i < SM_ARRAY_COUNT(kSm4shPropHide); i++) {
        if (strcmp(kSm4shPropHide[i].fighter, c->base.name)) continue;
        for (u32 k = 0; k < c->nweapons; k++) {
            Sm4shFighterEntry *pe;
            if (strcmp(c->weapons[k].name, kSm4shPropHide[i].article) || sm4sh_prop_clip(m, c, x, &c->weapons[k], costume, &pe) < 0) continue;
            const s32 jb = sm4sh_bone_named(&fe->m, kSm4shPropHide[i].joint);
            if (jb < 0) continue;
            if (!any) memcpy(out, world, sizeof *out * fe->m.nbones);
            any = true;
            for (u32 b = (u32)jb; b < fe->m.nbones; b++) {   // (the subtree: a joint's children come after it in the VBN)
                bool under = b == (u32)jb;
                for (s16 p = fe->m.parent[b]; !under && p >= 0; p = fe->m.parent[p]) under = p == jb;
                if (!under) continue;
                for (int r = 0; r < 3; r++)
                    for (int col = 0; col < 3; col++) out[b].m[r][col] = 0.0F;
            }
        }
    }
    return any;
}

// Props with no motion pack (fighter/<f>/motion/<article> is empty): the game's code holds the model's rest pose on one of the owner's joints.
// Charizard's Rock Smash rock (article 1, model fighter/lizardon/model/rock): it rides his ThrowN exactly, place and turn (sp_lizardon_n_flame
// 300 .. 325: the rock item's place is ThrowN's to 0.000 over 20 ticks), from the GENERATE_ARTICLE on frame 0 until the smash breaks it (its
// status 1 on his frame 26; its shards: divergence sm4sh.lizardon.rock-stones). Shown in his SpecialLw and SpecialAirLw (and their custom
// forms, unchecked) below frame `until` (claim sm4sh.lizardon.rock-hold).
static const struct { const char *fighter, *article, *joint; u32 hash[6]; f32 until; } kSm4shPropRest[] = {
    { "lizardon", "rock", "ThrowN", { 0x85C513B2u, 0x529D842Du, 0x259AB4BBu, 0xAB701C53u, 0xC62E6558u, 0xB12955CEu }, 26.0F },
};

static bool sm4sh_draw_prop_rest(Models *m, const Sm4shChar *c, const Sm4shExt *x, const Sm4shWeaponDef *d, Sm4shFighterEntry *fe, const RmMtx34 *owner,
                                 f32 frame, s32 costume, const MeshView *v, RmMtx34 *aw, u32 cap)
{
    if (d->prop != 1 || d->article < 0 || d->article >= 32 || !((x->mw.articles >> d->article) & 1) || x->motion < 0 || (u32)x->motion >= c->nmotions)
        return false;
    for (u32 i = 0; i < SM_ARRAY_COUNT(kSm4shPropRest); i++) {
        if (strcmp(kSm4shPropRest[i].fighter, c->base.name) || strcmp(kSm4shPropRest[i].article, d->name) || frame >= kSm4shPropRest[i].until) continue;
        bool in = false;
        for (u32 k = 0; k < SM_ARRAY_COUNT(kSm4shPropRest[i].hash); k++) in = in || c->motions[x->motion].hash == kSm4shPropRest[i].hash[k];
        if (!in) continue;
        CostumeRef cr;
        const s32 slot = costume_ref(m, MGAME_SM4SH, c->base.kind, costume, &cr) ? cr.slot : 0;
        char name[64];
        snprintf(name, sizeof name, "%s/%s", c->base.name, d->name);
        Sm4shFighterEntry *pe = sm4sh_entry_at(m, name, slot, true);
        const s32 hb = sm4sh_bone_named(&fe->m, kSm4shPropRest[i].joint);
        if (!pe || !pe->m.nbones || pe->m.nbones > cap || hb < 0) return false;
        for (u32 b = 0; b < pe->m.nbones; b++) aw[b] = mtx34_mul(&owner[hb], &pe->m.bind[b]);
        sm4sh_draw_posed(m, pe, aw, -1, 0.0F, 0.0F, v);
        return true;
    }
    return false;
}

static void sm4sh_draw_props(Models *m, const World *w, const Entity *e, const Sm4shChar *c, Sm4shFighterEntry *fe, const RmMtx34 *owner,
                             f32 frame, s32 costume, const MeshView *v)
{
    static RmMtx34 aw[1024];
    const Sm4shExt *x = sm4sh_cext(e);
    if (!x->mw.articles || !c->weapons) return;
    for (u32 k = 0; k < c->nweapons; k++) {
        const Sm4shWeaponDef *d = &c->weapons[k];
        if (d->article >= 0 && d->article < 32 && ((x->art_hide >> d->article) & 1)) continue;   // (Article_Visibility(a, 0): Meta Knight's cape in his rolls)
        Sm4shFighterEntry *pe;
        if (sm4sh_draw_prop_rest(m, c, x, d, fe, owner, frame, costume, v, aw, SM_ARRAY_COUNT(aw))) continue;
        const s32 clip = sm4sh_prop_clip(m, c, x, d, costume, &pe);
        if (clip < 0 || !sm4sh_article_pose(&pe->m, &pe->am, clip, frame, aw)) continue;
        const char *hand = NULL, *attach = NULL;
        for (u32 i = 0; i < SM_ARRAY_COUNT(kSm4shPropHold); i++)
            if (!strcmp(kSm4shPropHold[i].fighter, c->base.name) && !strcmp(kSm4shPropHold[i].article, d->name))
                hand = kSm4shPropHold[i].hand, attach = kSm4shPropHold[i].attach;
        const s32 hb = sm4sh_bone_named(&fe->m, hand ? hand : "TransN"), ab = sm4sh_bone_named(&pe->m, attach);
        if (hb < 0) continue;
        RmMtx34 root = owner[hb];
        if (hand && ab >= 0) {   // the attach joint's place and turn on the hand, its scale kept (a prop's stow scale: Ultimate's cape)
            RmMtx34 at = aw[ab];
            for (int col = 0; col < 3; col++) {
                const f32 l = sqrtf(at.m[0][col] * at.m[0][col] + at.m[1][col] * at.m[1][col] + at.m[2][col] * at.m[2][col]);
                if (l > 1e-6F)
                    for (int i = 0; i < 3; i++) at.m[i][col] /= l;
            }
            const RmMtx34 ig = mtx34_inverse(&at);
            root = mtx34_mul(&root, &ig);
        }
        for (u32 b = 0; b < pe->m.nbones; b++) aw[b] = mtx34_mul(&root, &aw[b]);
        sm4sh_draw_posed(m, pe, aw, -1, 0.0F, 0.0F, v);
    }
}

// The props drawn by the owner's motion alone (claim sm4sh.props.motion): an article model whose motion pack has an animation named for the
// owner's current motion, the sim keeping no article for it (Mr. Game & Watch's "normal_weapon", article 6, is a different model per move: the
// pack of each names the motions it plays in: the turtle his back air, the fishbowl his neutral air, the breath his up air, the spray his jab and
// down taunt, the torch his forward smash; the parachute his up special; the oil his Oil Panic's shot). Placed as the props are (sm4sh_draw_props:
// the animation in the owner's model space, on his TransN).
static const struct { const char *fighter, *model; } kSm4shMotionProps[] = {
    { "gamewatch", "kame" }, { "gamewatch", "tropicalfish" }, { "gamewatch", "breath" }, { "gamewatch", "spray" }, { "gamewatch", "fire" },
    { "gamewatch", "parachute" }, { "gamewatch", "oil" },
};

static void sm4sh_draw_motion_props(Models *m, const Entity *e, const Sm4shChar *c, Sm4shFighterEntry *fe, const RmMtx34 *owner, f32 frame, s32 costume,
                                    const MeshView *v)
{
    static RmMtx34 aw[1024];
    const Sm4shExt *x = sm4sh_cext(e);
    if (x->motion < 0 || (u32)x->motion >= c->nmotions) return;
    const s32 hb = sm4sh_bone_named(&fe->m, "TransN");
    if (hb < 0) return;
    for (u32 i = 0; i < SM_ARRAY_COUNT(kSm4shMotionProps); i++) {
        if (strcmp(kSm4shMotionProps[i].fighter, c->base.name)) continue;
        CostumeRef cr;
        const s32 slot = costume_ref(m, MGAME_SM4SH, c->base.kind, costume, &cr) ? cr.slot : 0;
        char name[64];
        snprintf(name, sizeof name, "%s/%s", c->base.name, kSm4shMotionProps[i].model);
        Sm4shFighterEntry *pe = sm4sh_entry_at(m, name, slot, true);   // (asked for at the owner's first draw: an import takes a moment)
        if (!pe || !pe->m.nbones || pe->m.nbones > 1024) continue;
        const s32 clip = sm4sh_article_owner_motion(&pe->am, c->motions[x->motion].hash);
        if (clip < 0 || !sm4sh_article_pose(&pe->m, &pe->am, clip, frame, aw)) continue;
        for (u32 b = 0; b < pe->m.nbones; b++) aw[b] = mtx34_mul(&owner[hb], &aw[b]);
        sm4sh_draw_posed(m, pe, aw, -1, 0.0F, 0.0F, v);
    }
}

// The tether's rope (PB-W-S4-TETHERS; presentation only, claim sm4sh.tether.draw): the game's chain article (Link's clawshotall, Toon Link's
// hookshotall: joints HookShot01N .. HookShotNN and HookShotTipN) is a rope its native code lays from the hand to the head. The sim keeps only the
// head (sm4sh_tether_head; in the air tether's hang and reel, the held ledge's corner), so the chain's joints are laid on the straight line from the
// owner's hand to it, each keeping the hand's turn; the hook's own model is the chain's tip.
static const struct { const char *fighter, *article, *hand; } kSm4shTetherRope[] = {
    { "link", "clawshotall", "LHaveN" },
    { "toonlink", "hookshotall", "LHaveN" },
};

static void sm4sh_draw_tether(Models *m, const World *w, const Entity *e, const Sm4shChar *c, Sm4shFighterEntry *fe, const RmMtx34 *owner,
                              s32 costume, const MeshView *v)
{
    static RmMtx34 aw[256];
    const Sm4shExt *x = sm4sh_cext(e);
    Vec3 head;
    const bool air = x->status == S4ST_AIR_LASSO_HANG || x->status == S4ST_AIR_LASSO_REWIND;
    if (air) head = v3(x->cliff_pos.x, x->cliff_pos.y, 0.0F);
    else if (!sm4sh_tether_head_shown(w, e, &head)) return;
    for (u32 i = 0; i < SM_ARRAY_COUNT(kSm4shTetherRope); i++) {
        if (strcmp(kSm4shTetherRope[i].fighter, c->base.name)) continue;
        CostumeRef cr;
        const s32 slot = costume_ref(m, MGAME_SM4SH, c->base.kind, costume, &cr) ? cr.slot : 0;
        char name[64];
        snprintf(name, sizeof name, "%s/%s", c->base.name, kSm4shTetherRope[i].article);
        Sm4shFighterEntry *pe = sm4sh_entry_at(m, name, slot, true);
        const s32 hb = sm4sh_bone_named(&fe->m, kSm4shTetherRope[i].hand);
        if (!pe || !pe->m.nbones || pe->m.nbones > 256 || hb < 0 || !sm4sh_article_pose(&pe->m, &pe->am, 0, 0.0F, aw)) return;
        const RmMtx34 hand = owner[hb];
        for (u32 b = 0; b < pe->m.nbones; b++) aw[b] = mtx34_mul(&hand, &aw[b]);
        // the chain: HookShot01N .. the last numbered joint, then the tip, spread evenly from the hand to the head
        s32 chain[32], n = 0;
        for (s32 k = 1; k < 31; k++) {
            char jn[24];
            snprintf(jn, sizeof jn, "HookShot%02dN", k);
            const s32 b = sm4sh_bone_named(&pe->m, jn);
            if (b < 0) break;
            chain[n++] = b;
        }
        const s32 tip = sm4sh_bone_named(&pe->m, "HookShotTipN");
        if (tip >= 0) chain[n++] = tip;
        const f32 hx = hand.m[0][3], hy = hand.m[1][3], hz = hand.m[2][3];
        for (s32 k = 0; k < n; k++) {
            const f32 t = (f32)(k + 1) / (f32)n;
            aw[chain[k]] = hand;
            aw[chain[k]].m[0][3] = hx + (head.x - hx) * t;
            aw[chain[k]].m[1][3] = hy + (head.y - hy) * t;
            aw[chain[k]].m[2][3] = hz + (head.z - hz) * t;
        }
        sm4sh_draw_posed(m, pe, aw, -1, 0.0F, 0.0F, v);
        return;
    }
}

// Kirby's Stone (claim sm4sh.kirby.stone-model): in the Stone's status (0x175: its motions have no animation) his body is not drawn and the stone's
// model is, fighter/kirby/model/stone (one model holding every form's body: BodyStoneKirbyM / PPonM / DosunM / 100tM / HammerM, as Ultimate's
// stone model, ult_draw_kirby_stone), the form's mesh alone on his TransN. The game picks the form at random in native code; the sim keeps no
// pick, so the first form is drawn (divergence sm4sh.kirby.stone-form).
static bool sm4sh_draw_kirby_stone(Models *m, const Entity *e, const Sm4shChar *c, const RmMtx34 *owner, Sm4shFighterEntry *fe, s32 costume,
                                   const MeshView *v)
{
    static RmMtx34 aw[64];
    static u8 force[64];
    const Sm4shExt *x = sm4sh_cext(e);
    if (strcmp(c->base.name, "kirby")) return false;
    CostumeRef cr;
    const s32 slot = costume_ref(m, MGAME_SM4SH, c->base.kind, costume, &cr) ? cr.slot : 0;
    Sm4shFighterEntry *pe = sm4sh_entry_at(m, "kirby/stone", slot, true);   // (asked for at his first draw: an import takes a moment)
    if (x->status != 0x175) return false;
    const s32 hb = sm4sh_bone_named(&fe->m, "TransN");
    if (!pe || hb < 0 || pe->m.nbones > 64 || pe->m.nmeshes > 64) return false;
    for (u32 b = 0; b < pe->m.nbones; b++) aw[b] = mtx34_mul(&owner[hb], &pe->m.bind[b]);   // (its rest pose on TransN)
    memset(force, 0, sizeof force);
    char st[64];
    for (u32 i = 0; i < pe->m.nmeshes; i++) {
        sm4sh_mesh_stem(pe->m.mesh[i].name, st, sizeof st);
        force[i] = !strcmp(st, "bodystonekirbym") ? 1 : 2;
    }
    s_sm4sh_force = force;
    sm4sh_draw_posed(m, pe, pe->m.nbones ? aw : &owner[hb], -1, 0.0F, 0.0F, v);
    return true;
}

// A Smash 4 fighter entity: the sim's bone matrices (sm4sh_pose_world: the hurtboxes' arithmetic, leg
// IK included), blended toward the previous tick's for interpolation.
static void sm4sh_draw_entity(Models *m, const World *w, const World *prev, f32 alpha, s32 i, s32 costume, const MeshView *v)
{
    const Entity *e = &w->entities[i];
    const Sm4shChar *c = sm4sh_char(w, e);
    if (!c || !c->base.name) return;
    Sm4shFighterEntry *fe = sm4sh_fighter(m, c->base.name, costume);
    if (!fe || fe->m.nbones > 1024) return;
    // Kirby's copies that change his whole look wear a body of their own (fitkirbydonkey/cNN; sm4sh_kirby_copy_model), posed below from his
    // own model's joints by name (its skeleton is ordered otherwise)
    bool whole = false;
    Sm4shFighterEntry *we = NULL;
    const char *cm = e->kind == SM_KIND_FIGHTER ? sm4sh_kirby_copy_model(w, e, &whole) : NULL;
    if (cm && whole) {
        CostumeRef cr;
        char nm[64];
        snprintf(nm, sizeof nm, "%s/%s", c->base.name, cm);
        we = sm4sh_entry_at(m, nm, costume_ref(m, MGAME_SM4SH, c->base.kind, costume, &cr) ? cr.slot : 0, true);
        if (we && (!we->m.nbones || we->m.nbones > 1024)) we = NULL;
    }
    static Mat43 cur[SM_MAX_BONES], old[SM_MAX_BONES];
    static RmMtx34 world[1024];
    u32 n = sm4sh_pose_world(w, e, cur);
    bool lerp = false;
    if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind && prev->entities[i].game == e->game &&
        prev->entities[i].fighter.port == e->fighter.port && prev->entities[i].fighter.chr == e->fighter.chr) {
        const Entity *pe = &prev->entities[i];
        f32 dx = pe->posture.pos.x - e->posture.pos.x, dy = pe->posture.pos.y - e->posture.pos.y;
        lerp = dx * dx + dy * dy < 40.0F * 40.0F && sm4sh_cext(pe)->motion == sm4sh_cext(e)->motion &&
               sm4sh_cext(pe)->model_lr == sm4sh_cext(e)->model_lr && sm4sh_pose_world(prev, pe, old) == n;
    }
    sm4sh_world_from_sim(fe, c, cur, lerp ? old : NULL, alpha, n, world);
    // (the entrance shows its root motion: Kirby rides the Warp Star down from 150 above; sm4sh_entry_lift)
    const Vec3 lift = sm4sh_entry_lift(w, e);
    if (lift.x != 0.0F || lift.y != 0.0F || lift.z != 0.0F)
        for (u32 b = 0; b < fe->m.nbones; b++) world[b].m[0][3] += lift.x, world[b].m[1][3] += lift.y, world[b].m[2][3] += lift.z;
    if (we) {
        static RmMtx34 kw[1024];
        memcpy(kw, world, sizeof *kw * fe->m.nbones);
        if (we->sim_skel != (const void *)fe || !we->sim_joint) {   // (the copy body's joint -> Kirby's model's joint of that name, -1 none)
            free(we->sim_joint);
            we->sim_joint = malloc(sizeof *we->sim_joint * we->m.nbones);
            for (u32 b = 0; b < we->m.nbones; b++) we->sim_joint[b] = (s16)sm4sh_bone_named(&fe->m, we->m.bone_name[b]);
            we->sim_skel = fe;
        }
        for (u32 b = 0; b < we->m.nbones; b++) {
            const s32 k = we->sim_joint[b];
            const s16 p = we->m.parent[b];
            world[b] = k >= 0 ? kw[k] : p >= 0 && (u32)p < b ? mtx34_mul(&world[p], &we->rel[b]) : we->m.bind[b];
        }
        fe = we;
    }
    Vec3 s4cam;   // the screen KO: in front of the camera (msc script_225; claim sm4sh.dead.up-modes)
    if (e->kind == SM_KIND_FIGHTER && sm4sh_dead_fall_view(w, e, &s4cam)) dead_fall_place(world, fe->m.nbones, e->posture.pos, (f32)e->posture.facing, s4cam, v);
    const Sm4shExt *x = sm4sh_cext(e);
    if (i >= 0 && i < S4_HAND_CACHE) {
        const s32 rb = sm4sh_bone_named(&fe->m, "RHaveN"), lb = sm4sh_bone_named(&fe->m, "LHaveN");
        s_sm4sh_hands[i].ok = rb >= 0 && lb >= 0;
        if (rb >= 0) s_sm4sh_hands[i].rhave = world[rb];
        if (lb >= 0) s_sm4sh_hands[i].lhave = world[lb];
        const s32 bb = sm4sh_bone_named(&fe->m, "BodyBN");
        s_sm4sh_hands[i].body_ok = bb >= 0;
        if (bb >= 0) s_sm4sh_hands[i].body = world[bb];
        const s32 hb = sm4sh_bone_named(&fe->m, "HeadN"), tb = sm4sh_bone_named(&fe->m, "ThrowN");
        s_sm4sh_hands[i].head_ok = hb >= 0, s_sm4sh_hands[i].throw_ok = tb >= 0;
        if (hb >= 0) s_sm4sh_hands[i].head = world[hb];
        if (tb >= 0) s_sm4sh_hands[i].throwj = world[tb];
        s_sm4sh_hands[i].frame = s_sm4sh_hands_frame;
    }
    if (e->kind == SM_KIND_FIGHTER && sm4sh_draw_kirby_stone(m, e, c, world, fe, costume, v)) return;   // (the Stone in his place)
    // the effect scripts' Color_Overlay / Flash_Light_Effect (sm4sh_vfx.c s4_overlay)
    m->s4_ovl_on = e->kind == SM_KIND_FIGHTER && m->overlay_fn && m->overlay_fn(m->overlay_user, w, i, &m->s4_ovl);
    static RmMtx34 shown[1024];   // (the pose with what a shown prop replaces folded away)
    const bool hid = e->kind == SM_KIND_FIGHTER && sm4sh_prop_hide(m, e, c, fe, world, costume, shown);
    static u8 force[256];
    memset(force, 0, sizeof force);
    if (e->kind == SM_KIND_FIGHTER && fe->m.nmeshes <= 256 && sm4sh_part_meshes(&fe->m, c->base.name, x->mchg, x->status, force)) s_sm4sh_force = force;
    if (e->kind == SM_KIND_FIGHTER && fe->m.nmeshes <= 256 && sm4sh_koopajr_out(w, e, c, &fe->m, force)) s_sm4sh_force = force;
    suit_ctx_begin(w, i);   // (the suits: suitdraw.h)
    sm4sh_draw_posed(m, fe, hid ? shown : world, sm4sh_model_vis_motion(&fe->m, x->motion), x->frame, (f32)w->tick, v);
    suit_ctx_end();
    m->s4_ovl_on = false;
    mesh_set_overlay(NULL);
    // its props at the frame the blended pose shows (the body's matrices are the previous tick's eased toward this one's)
    if (e->kind == SM_KIND_FIGHTER) sm4sh_draw_props(m, w, e, c, fe, world, lerp ? x->frame - (1.0F - alpha) * x->rate : x->frame, costume, v);
    if (e->kind == SM_KIND_FIGHTER) sm4sh_draw_motion_props(m, e, c, fe, world, lerp ? x->frame - (1.0F - alpha) * x->rate : x->frame, costume, v);
    if (e->kind == SM_KIND_FIGHTER) sm4sh_draw_tether(m, w, e, c, fe, world, costume, v);
}

// Smash 4 fighters of a World (any entity of the Smash 4 module), costumes from the descriptor.
static void sm4sh_draw_fighters(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *base)
{
    s_sm4sh_hands_frame++;   // (the hold joints cached below belong to this frame's draw)
    MeshView v = *base;
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 port = e->fighter.port;
        if (e->kind != SM_KIND_FIGHTER || e->game != SM_GAME_SM4SH || !split_draws(w, e)) continue;
        if (sm4sh_inhale_hidden(w, e)) continue;   // (swallowed by the inhale: not drawn, sm4sh_inhale.c)
        s32 costume = body_costume(d, w, e);
        theme_gate(m, d, port);
        // the entrance's Visibility(0): the body not drawn (Mega Man until his beam lands, flickering in at frames 46 .. 54; claim
        // sm4sh.entry.body-visibility). The entrance only: elsewhere the command's other users are unchecked against the game's frames
        // the entrance weapon's model is asked for before the entrance (an import takes a moment: it would pop in late)
        const Sm4shChar *ec = sm4sh_char(w, e);
        const CharData *ecd = world_char(w, e->fighter.chr);
        if (w->tick < 600 && ec && ecd && ecd->name)
            for (u32 k = 0; k < ec->nweapons; k++) {
                if (ec->weapons[k].prop != 2) continue;
                CostumeRef cr;
                char wn[64];
                snprintf(wn, sizeof wn, "%s/%s", ecd->name, ec->weapons[k].name);
                (void)sm4sh_entry_at(m, wn, costume_ref(m, MGAME_SM4SH, ecd->kind, costume, &cr) ? cr.slot : 0, true);
            }
        // the stage's light area the fighter stands in (MeshView.s4_area: area_light.xmb), its ambient colours
        v = *base;
        for (u32 a = 0; a < base->s4_nareas; a++) {
            const f32 *o = base->s4_area[a], p[3] = { e->posture.pos.x, e->posture.pos.y, e->posture.pos.z };
            if (fabsf(p[0] - o[0]) > o[3] || fabsf(p[1] - o[1]) > o[4] || fabsf(p[2] - o[2]) > o[5]) continue;
            for (int c = 0; c < 3; c++) v.amb_sky[c] *= o[6 + c], v.amb_ground[c] *= o[9 + c];
            break;
        }
        if (sm4sh_cext(e)->item_hide & S4_HIDE_BODY) continue;   // (Visibility(0) of its scripts: Fox inside his Arwing; claim sm4sh.model.visibility-cmd)
        MeshView shv;
        sm4sh_draw_entity(m, w, prev, alpha, i, costume, trailer_shade_view(w, e, alpha, &v, &shv));
    }
    m->theme_draw = true;
}

// Smash 4's weapons (sm4sh_weapon.h) of a World: each one's own model (fighter/<owner>/model/<weapon>/c<NN>,
// the owner's costume where the weapon has that one, else c00) at the weapon's root (article_root), playing the
// animation of its motion (sm4sh_artmodel.h) at its motion frame. A weapon without a model (an energy shot: the
// game draws it as an effect) stays in the debug shapes only.
// A match item (sm4sh_item.h: a weapon entity with mitem set, no owner's weapon definition): its own model,
// item/<category>/<name>/model/body/c00, at rest (most items have no animation pack). On the floor or in the air it stands at
// the item's place facing its side; in a hand (state have) it takes the holder's RHaveN joint as the body was drawn, placed at
// the hand's point of the item's fitted grip offset (Sm4shItemDef.hold, the sim's own place for it: the hand joint's frame).
static void sm4sh_draw_item(Models *m, const World *w, const World *prev, f32 alpha, s32 i, const MeshView *v)
{
    static RmMtx34 world[1024];
    const Entity *e = &w->entities[i];
    const Sm4shWeaponExt *x = sm4sh_cwext(e);
    const Sm4shItemDef *def = sm4sh_item_def(w, e);
    if (!def || !def->name[0] || x->status == S4IT_ST_LOST || x->status == S4IT_ST_BLAST) return;
    char name[64];
    snprintf(name, sizeof name, "item:%s/%s", sm4sh_item_model_cat(def->name), def->name);
    Sm4shFighterEntry *fe = sm4sh_entry_at(m, name, 0, true);
    if (!fe || fe->m.nbones > 1024) return;
    bool lerp;
    RmMtx34 root = article_root(w, prev, alpha, i, x->lr == 0 ? 1 : x->lr, &lerp);
    // (Mechakoopa walks face first, its model laid out as a fighter's, +z forward: turned half round from the root's turn, claim
    // sm4sh.item.mechakoopa-facing; it walked backwards, sidebyside gfx_s4fx_koopajr_sp_lw 430 .. 460)
    if (!strcmp(def->name, "mechakoopa"))
        for (int r = 0; r < 3; r++) root.m[r][0] = -root.m[r][0], root.m[r][2] = -root.m[r][2];
    // (a heavy one, carried overhead in both hands, stands upright at the sim's place for it, ThrowN's fitted point: the game's crate, sidebyside item_carrier_fox 1200)
    if (x->status == S4IT_ST_HAVE && !def->heavy) {
        const Entity *o = article_owner((World *)w, e);
        const s32 oi = o ? (s32)(o - w->entities) : -1;
        if (oi >= 0 && oi < S4_HAND_CACHE && s_sm4sh_hands[oi].ok && s_sm4sh_hands[oi].frame == s_sm4sh_hands_frame) {
            RmMtx34 h = s_sm4sh_hands[oi].rhave;
            for (int r = 0; r < 3; r++) {   // (the hand's axes unscaled)
                const f32 l = sqrtf(h.m[0][r] * h.m[0][r] + h.m[1][r] * h.m[1][r] + h.m[2][r] * h.m[2][r]);
                if (l > 1e-6F)
                    for (int k = 0; k < 3; k++) h.m[k][r] /= l;
            }
            // the item's grip joint HaveN on the hand (every item model has one: the bat's 3.04 below its top, the sword's 4.49);
            // without one, its place at the fitted grip offset (Sm4shItemDef.hold) in the hand's frame
            const s32 hv = sm4sh_bone_named(&fe->m, "HaveN");
            if (hv >= 0) {
                RmMtx34 at = fe->m.bind[hv];
                for (int col = 0; col < 3; col++) {
                    const f32 l = sqrtf(at.m[0][col] * at.m[0][col] + at.m[1][col] * at.m[1][col] + at.m[2][col] * at.m[2][col]);
                    if (l > 1e-6F)
                        for (int r = 0; r < 3; r++) at.m[r][col] /= l;
                }
                const RmMtx34 ig = mtx34_inverse(&at);
                root = mtx34_mul(&h, &ig);
            } else {
                Vec3 p = { h.m[0][3], h.m[1][3], h.m[2][3] };
                for (int r = 0; r < 3; r++) p.x += h.m[0][r] * def->hold[r], p.y += h.m[1][r] * def->hold[r], p.z += h.m[2][r] * def->hold[r];
                h.m[0][3] = p.x, h.m[1][3] = p.y, h.m[2][3] = p.z;
                root = h;
            }
        }
    }
    for (u32 b = 0; b < fe->m.nbones; b++) world[b] = mtx34_mul(&root, &fe->m.bind[b]);
    sm4sh_draw_posed(m, fe, world, -1, 0.0F, 0.0F, v);
}

static void sm4sh_draw_articles(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    static RmMtx34 world[1024];
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        if (!sm4sh_is_weapon(e) || sm4sh_cwext(e)->removed || !split_draws(w, e)) continue;
        if (sm4sh_is_item(e)) {
            sm4sh_draw_item(m, w, prev, alpha, i, v);
            continue;
        }
        const Sm4shWeaponExt *x = sm4sh_cwext(e);
        const Sm4shWeaponDef *def = sm4sh_weapon_def(w, e);
        const CharData *cd = world_char(w, x->chr);
        if (!def || !cd || !cd->name || !def->name[0]) continue;
        if (def->prop == 2 && def->article >= 0 && def->article < 32) {   // (an entrance weapon its owner's scripts hide: Article_Visibility(a, 0), DK's barrel at 44)
            const Entity *o = article_owner(w, e);
            if (o && o->kind == SM_KIND_FIGHTER && o->game == SM_GAME_SM4SH && ((sm4sh_cext(o)->art_hide >> def->article) & 1)) continue;
        }
        // the spat star is drawn (its starmissile model, the fighter in it hidden: sm4sh_inhale_hidden)
        // Kirby's copy hat: the copy's hat model (sm4sh_kirby_copy_model; none for a copy that changes his whole body) worn with its one joint on
        // his BodyBN as his body was drawn (the hat article's place, the probe's to 0.0005: sm4sh_art_inhale.c)
        if (def->art == S4ART_HAT) {
            const Entity *o = article_owner(w, e);
            const s32 oi = o ? (s32)(o - w->entities) : -1;
            bool whole = false;
            const char *cm = o ? sm4sh_kirby_copy_model(w, o, &whole) : NULL;
            if (!cm || whole || oi < 0 || oi >= S4_HAND_CACHE || !s_sm4sh_hands[oi].body_ok || s_sm4sh_hands[oi].frame != s_sm4sh_hands_frame) continue;
            char hn[64];
            snprintf(hn, sizeof hn, "%s/%s", cd->name, cm);
            Sm4shFighterEntry *he = sm4sh_entry_at(m, hn, 0, true);
            if (!he || !he->m.nbones || he->m.nbones > 1024) continue;
            if (!sm4sh_article_pose(&he->m, &he->am, -1, 0.0F, world))
                for (u32 b = 0; b < he->m.nbones; b++) world[b] = he->m.bind[b];
            const RmMtx34 ig = mtx34_inverse(&he->m.bind[0]);
            const RmMtx34 root = mtx34_mul(&s_sm4sh_hands[oi].body, &ig);
            for (u32 b = 0; b < he->m.nbones; b++) world[b] = mtx34_mul(&root, &world[b]);
            const s32 port = article_port(w, e, x->chr);
            theme_gate(m, d, port);
            sm4sh_draw_posed(m, he, world, -1, 0.0F, 0.0F, v);
            continue;
        }
        // an entrance weapon its owner's entrance scripts hide (Article_Visibility(article, 0): Wario's bike as it blows up, Wii Fit Trainer's board
        // as she kicks it away; claim sm4sh.entry.article-visibility)
        if (def->prop == 2 && def->article >= 0 && def->article < 32) {
            const Entity *o = article_owner(w, e);
            if (o && o->kind == SM_KIND_FIGHTER && o->game == SM_GAME_SM4SH && ((sm4sh_cext(o)->art_hide >> def->article) & 1)) continue;
        }
        // an item in the hand the owner's expression script hides (Item_Visibility(0): Peach's turnip through her specials and smash)
        if ((def->art == S4ART_TURNIP || def->art == S4ART_LBOMB) && x->status == 2) {
            const Entity *o = article_owner(w, e);
            if (o && o->kind == SM_KIND_FIGHTER && o->game == SM_GAME_SM4SH && (sm4sh_cext(o)->item_hide & S4_HIDE_ITEM)) continue;
        }
        // (Mega Man's buster arm, kind 124: the sim makes it so the article ids equal the game's, with the Final Smash's rockmanx as its
        // stand-in definition; drawn, that model stood whole on his head through each normal's first six ticks: claim sm4sh.rockman.buster-arm)
        if (!strcmp(cd->name, "rockman") && !strcmp(def->name, "rockmanx")) continue;
        s32 port = article_port(w, e, x->chr);
        s32 costume = d && port >= 0 && port < SESSION_MAX_PLAYERS ? d->slot[port].costume : 0;
        CostumeRef r;
        s32 slot = costume_ref(m, MGAME_SM4SH, cd->kind, costume, &r) ? r.slot : 0;
        char name[64];
        snprintf(name, sizeof name, "%s/%s", cd->name, def->model[0] ? def->model : def->name);   // (a Pikmin of the colour folder "red" has the model "r")
        if (def->art == S4ART_BLADE) snprintf(name, sizeof name, "item:etc/metalblade");   // (Mega Man's Metal Blade is an item: item/etc/metalblade/model/body)
        if (def->art == S4ART_LBOMB) snprintf(name, sizeof name, "item:etc/%s", def->name);   // (and Link's bomb: item/etc/linkbomb/model/body; Toon Link's toonlinkbomb)
        if (def->art == S4ART_TURNIP) snprintf(name, sizeof name, "item:etc/peachdaikon");   // (and Peach's turnip: item/etc/peachdaikon/model/body)
        if (def->art == S4ART_DISCARD) snprintf(name, sizeof name, "item:etc/%s", def->name);   // (Robin's thrown tome / sword: item/etc/book, thundersword)
        Sm4shFighterEntry *fe = sm4sh_entry_at(m, name, slot, true);
        if (!fe || fe->m.nbones > 1024) continue;
        // its motion (a simple weapon runs motion 0 with its flight motion's script: that motion's animation)
        s32 mo = x->motion;
        if (!def->msc)
            for (u32 k = 1; k < def->nmotions && mo == 0; k++)
                if (def->game[k] && def->game[k] == def->game[0]) mo = (s32)k;
        u32 hash = mo >= 0 && (u32)mo < def->nmotions ? def->motion_hash[mo] : 0;
        bool lerp;
        RmMtx34 root = article_root(w, prev, alpha, i, x->lr, &lerp);
        // (an entrance weapon's animation is laid out in its owner's model space, +z his forward: its root is the fighter's own turn, x' = s z,
        // z' = -s x, half a turn from a weapon's. The Blue Falcon parked its tail to the camera and Captain Falcon stood off its cockpit; with
        // the fighter's turn he rides in it as Cemu's frames show, entry_captain; claim sm4sh.entry.weapon-root, S4-ENTRY1)
        // Pac-Man's big self (no travel in its animation: its scale only) is a pair of back-to-back cards that look the same from either side,
        // its mouth drawn to its +z: a turn can't face it, so it's mirrored along z instead, its mouth opening to his facing (Cemu frames of
        // gfx_entry_ness_pacman 111 .. 115; ours chomped away from the stage; tier 3, claim sm4sh.entry.bigpacman-facing, S4-ENTRY2)
        const bool mirror_z = def->prop == 2 && !strcmp(def->name, "bigpacman");
        // (Wario's bike, a weapon of his side special whose one "Entry" is in the weapon's own frame, keeps the root's turn: turned, he rode in
        // beside it; claim sm4sh.entry.weapon-facing, S4-ENTRY3)
        if (def->prop == 2 && !mirror_z && strcmp(def->name, "wariobike"))
            for (int r = 0; r < 3; r++) root.m[r][0] = -root.m[r][0], root.m[r][2] = -root.m[r][2];
        if (mirror_z)
            for (int r = 0; r < 3; r++) root.m[r][2] = -root.m[r][2];
        // Villager's house stands 10 behind him, away from the camera: his Entry's SET_OFFSET_ARTICLE(16, 0, 0, -10) (the house's article
        // 16), so he walks out in front of its door (Cemu frames of gfx_entry_miiswordsman_murabito 150 .. 174; ours stood him in the
        // doorway, the door closing over him; tier 3, claim sm4sh.entry.house-offset, S4-ENTRY2)
        if (def->prop == 2 && !strcmp(def->name, "house")) root.m[2][3] -= 10.0F;
        // (Olimar's Pikmin face their side as he does, their models laid out as a fighter's, +z forward: turned half round from the
        // root's turn, claim sm4sh.pikmin.model-facing; they showed their backs, sidebyside gfx_s4fx_pikmin_sp_s 405)
        // (Mega Man's Rush Coil the same: drawn with its motions' animations, it faced away from its side, the game's Rush beside him facing his
        // way, sidebyside sp_rockman_hi 393 .. 441)
        // (Bayonetta's Wicked Weave arm and leg, the still limbs, the same: their animations are laid out in her model space, +z her forward.
        // On the root's turn the arm reached back away from Fox, its fist off behind her, where the game's comes out of the portal behind her and
        // lands on him: sidebyside gfx_s4fx_bayonetta_fsmash 400 .. 420, the 2026-12-22 playtest's "the fist still wrong"; claim
        // sm4sh.bayonetta.weave-draw)
        if (def->art == S4ART_PIKMIN || def->art == S4ART_RUSH || def->limb == 2)
            for (int r = 0; r < 3; r++) root.m[r][0] = -root.m[r][0], root.m[r][2] = -root.m[r][2];
        // (an anchored limb, Corrin's dragon parts: its skeleton hangs from its owner's model frame, as the sim's boxes do (sm4sh_weapon.c
        // limb_place, sm4sh_pose_root): +z along the facing, mirrored facing left for a mirrored fighter. On the weapon root's turn her jab's spear
        // arm stood behind her pointing back, the playtest's "drill rotating wrong"; gfx_s4fx_kamui_jab3 404 .. 408; claim sm4sh.kamui.limb-draw)
        if (def->limb == 1) {
            const Entity *o = article_owner(w, e);
            if (o && o->kind == SM_KIND_FIGHTER && o->game == SM_GAME_SM4SH) {
                Mat43 b;
                sm4sh_pose_root(w, o, sm4sh_model_lr(w, o), &b);
                for (int c = 0; c < 3; c++) {
                    const f32 l = sqrtf(b.m[c][0] * b.m[c][0] + b.m[c][1] * b.m[c][1] + b.m[c][2] * b.m[c][2]);
                    if (l > 1e-6F)
                        for (int r = 0; r < 3; r++) root.m[r][c] = b.m[c][r] / l;
                }
            }
        }
        // (Mega Man's Metal Blade, a disc in its model's x-z plane, faces the camera as it flies: the game's saw shows its face, ours stood
        // edge-on, a line (sidebyside sp_rockman_n_fwd 396 .. 420; the 2026-12-20 playtest's "the Metal Blade rotates wrong"). Its y toward
        // the camera, its z back along the facing as the root's)
        // (Mega Man's Crash Bomb: its drill along its model's -y, which points along its flight in the game; ours pointed down, sp_rockman_s_far
        // 402 .. 422, the 2026-12-20 playtest's "Crash Bomber: its thing rotates wrong". Its x away from the camera, its z up: the effects' frame
        // on it, sm4sh_vfx.c joint_frame)
        if (def->art == S4ART_CRASH) {
            const f32 sl = x->lr < 0 ? -1.0F : 1.0F;
            for (int r = 0; r < 3; r++) root.m[r][0] = root.m[r][1] = root.m[r][2] = 0.0F;
            root.m[0][1] = -sl, root.m[1][2] = 1.0F, root.m[2][0] = -sl;
        }
        if (def->art == S4ART_BLADE) {
            const f32 sl = x->lr < 0 ? -1.0F : 1.0F;
            for (int r = 0; r < 3; r++) root.m[r][0] = root.m[r][1] = root.m[r][2] = 0.0F;
            root.m[0][2] = -sl, root.m[1][0] = -sl, root.m[2][1] = 1.0F;
        }
        // (Mega Man's Leaf Shield is laid out in the stage's plane: its leaves circle him in x and y, its x along the facing, at its row's
        // column 0 (0.88) times his size, as its boxes are (sm4sh_weapon.c, claim sm4sh.rockman.leaf-boxes); turned as a fighter's model
        // the circle stood edge-on, the leaves passing through his body: the 2026-12-20 playtest's "the leaves rotate wrong")
        if (def->art == S4ART_LEAF) {
            const Entity *lo = article_owner(w, e);
            const f32 k = (lo ? sm4sh_fp(w, lo, SM4SH_FP_SIZE) : 1.0F) * sm4sh_art_param(w, e, 0), sl = x->lr < 0 ? -1.0F : 1.0F;
            for (int r = 0; r < 3; r++) root.m[r][0] = root.m[r][1] = root.m[r][2] = 0.0F;
            root.m[0][0] = sl * k, root.m[1][1] = k, root.m[2][2] = sl * k;
        }
        if (!strcmp(cd->name, "mariod") && !strcmp(def->name, "drcapsule")) {
            // Dr. Mario's Megavitamin tumbles in the screen's plane as it travels, about 22.5 degrees a tick at its 1.37 units a tick (Cemu frames
            // gfx_left_mariod_n_pill 414 .. 428, counter-clockwise going left), the game's code's turn (its MSC sets none): a roll of -x / 3.48
            // radians about its place, less 30 degrees (its long side upright at 420 and level at 424 as the game's), as Gordo's (tier 3, claim
            // sm4sh.mariod.capsule-roll-draw)
            const f32 ang = -root.m[0][3] / 3.48F - 0.5235988F, cs = cosf(ang), sn = sinf(ang);
            for (int c = 0; c < 3; c++) {
                const f32 a0 = root.m[0][c], a1 = root.m[1][c];
                root.m[0][c] = cs * a0 - sn * a1, root.m[1][c] = sn * a0 + cs * a1;
            }
        }
        if (!strcmp(cd->name, "diddy") && !strcmp(def->name, "peanuts") && def->prop == 0) {
            // Diddy Kong's peanut tips its top toward its flight in the screen's plane until it lies along it: upright as it leaves the gun
            // (424, 425), about 60 degrees two ticks on, 75 by 429 (Cemu frames of gfx_left_diddy_n_peanut, every tick), the game's code's turn
            // (it has no animation and its MSC sets none): a quarter turn approached by 0.6 of the rest a tick, counter-clockwise going
            // left (tier 4, fitted on one capture of six ticks; claim sm4sh.diddy.peanut-lean)
            const f32 ang = (x->lr < 0 ? 1.0F : -1.0F) * 1.5707963F * (1.0F - powf(0.6F, x->frame > 0.0F ? x->frame : 0.0F)), cs = cosf(ang), sn = sinf(ang);
            for (int c = 0; c < 3; c++) {
                const f32 a0 = root.m[0][c], a1 = root.m[1][c];
                root.m[0][c] = cs * a0 - sn * a1, root.m[1][c] = sn * a0 + cs * a1;
            }
        }
        if (def->art == S4ART_CHAKRAM) {
            // The Mii Swordfighter's Chakram lies nearly flat, a frisbee, not a ring standing to the camera: held, its ring is about 17 degrees
            // off level over his hand (an edge-on line as he winds up); thrown, it flies tilted about 35 degrees off level, an ellipse twice as
            // wide as tall (Cemu frames of mii_sw_s3 404 .. 424, headless). Ours stood face-on throughout. Turned about the world's x through its
            // place, from the face-on pose the root gives it (its ring's normal along z) toward up (tier 4, fitted from the frames' ellipses;
            // claim sm4sh.mii.chakram-draw)
            const f32 ang = x->status == def->shoot_status ? -0.95993F : -1.27409F, cs = cosf(ang), sn = sinf(ang);
            for (int c = 0; c < 3; c++) {
                const f32 a1 = root.m[1][c], a2 = root.m[2][c];
                root.m[1][c] = cs * a1 - sn * a2, root.m[2][c] = sn * a1 + cs * a2;
            }
        }
        if (def->art == S4ART_GORDO) {
            // Dedede's Gordo has no animation and no yaw: its face stays to the camera and it rolls in the screen's plane with its travel
            // (the game's code turns it: Cemu frames of sp_dedede_gordo_far 414 .. 421, about 9 degrees a tick at 2 units a tick, so a roll
            // of -x / 12 radians from its place; tier 3, claim sm4sh.gordo.roll-draw)
            // about its centre, 7 above its place (its box's offset: sm4sh_match.c's Gordo row)
            const f32 ang = -root.m[0][3] / 12.0F, cs = cosf(ang), sn = sinf(ang), cy = 7.0F;
            root = (RmMtx34){ { { cs, -sn, 0.0F, root.m[0][3] + sn * cy }, { sn, cs, 0.0F, root.m[1][3] + cy - cs * cy },
                                { 0.0F, 0.0F, 1.0F, root.m[2][3] } } };
        }
        if (def->art == S4ART_LAYEGG && x->ifloat[1] > 0.0F) {
            // Egg Lay's egg (sm4sh_art_inhale.c): no animation of its own; it leans by its rock (instance float 0, radians: its place is the
            // fighter's turned by it about the egg's foot) and grows to full size as it is laid (float 1), about its centre (its place)
            const f32 ang = -x->ifloat[0], cs = cosf(ang), sn = sinf(ang), sc = x->ifloat[1];
            for (int c = 0; c < 3; c++) {
                const f32 a0 = root.m[0][c], a1 = root.m[1][c];
                root.m[0][c] = (cs * a0 - sn * a1) * sc;
                root.m[1][c] = (sn * a0 + cs * a1) * sc;
                root.m[2][c] *= sc;
            }
        }
        // Villager's Balloon Trip helmet and the balloons still on him: on his HeadN and ThrowN as his body was drawn (the sim's places are those
        // joints' to 0.0002, claim sm4sh.murabito.balloon-ride); let go, a balloon floats upright at its place
        if (def->art == S4ART_HELMET || (def->art == S4ART_BALLOON && x->status == 0)) {
            const Entity *oe = article_owner(w, e);
            const s32 oi = oe ? (s32)(oe - w->entities) : -1;
            if (oi < 0 || oi >= S4_HAND_CACHE || s_sm4sh_hands[oi].frame != s_sm4sh_hands_frame) continue;
            const bool head = def->art == S4ART_HELMET;
            if (!(head ? s_sm4sh_hands[oi].head_ok : s_sm4sh_hands[oi].throw_ok)) continue;
            // (its top joint on his: the helmet's TopN stands turned a quarter twice in its rest pose, as his HipN; put as the root it lay in front of
            // his face)
            const RmMtx34 ig = fe->m.nbones ? mtx34_inverse(&fe->m.bind[0]) : (RmMtx34){ { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 } } };
            root = mtx34_mul(head ? &s_sm4sh_hands[oi].head : &s_sm4sh_hands[oi].throwj, &ig);
            if (!head) {
                // the two stand apart in a V from where their strings meet, each turned about 28 degrees in the screen's plane: the first one made (its
                // instance int 7) to the left, the other to the right (Cemu frames of sp_murabito_hi_ground 392 .. 469; both sim places are ThrowN's,
                // the spread is the game's drawing; tier 3, claim sm4sh.murabito.balloon-draw)
                const f32 ang = (x->iint[7] ? 1.0F : -1.0F) * 0.4887F, cs = cosf(ang), sn = sinf(ang);
                for (int c = 0; c < 3; c++) {
                    const f32 a0 = root.m[0][c], a1 = root.m[1][c];
                    root.m[0][c] = cs * a0 - sn * a1, root.m[1][c] = sn * a0 + cs * a1;
                }
            }
        }
        f32 frame = x->frame + (lerp ? alpha * x->rate : 0.0F);
        if (def->art == S4ART_BALLOON && frame > 6.0F) frame = 6.0F;   // (the inflation holds its last frame: the sim's frame stops there)
        // an entrance weapon plays its EntryL / EntryR (the single "Entry" of a pipe or a ball) at the fighter's entrance frame (claim sm4sh.entry.weapons)
        s32 clip = def->prop == 2 ? sm4sh_article_entry_motion(&fe->am, x->lr < 0) : sm4sh_article_motion(&fe->am, hash);
        // (an entrance weapon's clip holds its last frame past its end, where a weapon's loops: the entrance runs on after it; S4-ENTRY1)
        if (def->prop == 2 && clip >= 0 && (u32)clip < fe->am.n && frame > fe->am.clip[clip]->length) frame = fe->am.clip[clip]->length;
        if (!(def->prop == 2 ? sm4sh_article_pose_root : sm4sh_article_pose)(&fe->m, &fe->am, clip, frame, world))
            for (u32 b = 0; b < fe->m.nbones; b++) world[b] = fe->m.bind[b];
        // an entrance weapon its owner holds (Peach's parasol: her entrance's animation carries her descent, which the sim's entrance does not
        // move her by): its attach joint on the owner's hand as the body was drawn (kSm4shPropHold; PB-W-S4-PEACH)
        if (def->prop == 2) {
            const Entity *oe = world_entity((World *)w, e->art.spawner);
            const s32 oi = oe ? (s32)(oe - w->entities) : -1;
            for (u32 k = 0; k < SM_ARRAY_COUNT(kSm4shPropHold) && oi >= 0 && oi < S4_HAND_CACHE && s_sm4sh_hands[oi].ok &&
                            s_sm4sh_hands[oi].frame == s_sm4sh_hands_frame; k++) {
                if (strcmp(kSm4shPropHold[k].fighter, cd->name) || strcmp(kSm4shPropHold[k].article, def->name)) continue;
                const s32 ab = sm4sh_bone_named(&fe->m, kSm4shPropHold[k].attach);
                if (ab < 0) break;
                RmMtx34 at = world[ab];
                for (int col = 0; col < 3; col++) {
                    const f32 l = sqrtf(at.m[0][col] * at.m[0][col] + at.m[1][col] * at.m[1][col] + at.m[2][col] * at.m[2][col]);
                    if (l > 1e-6F)
                        for (int r = 0; r < 3; r++) at.m[r][col] /= l;
                }
                const RmMtx34 ig = mtx34_inverse(&at);
                const RmMtx34 *hand = !strcmp(kSm4shPropHold[k].hand, "LHaveN") ? &s_sm4sh_hands[oi].lhave : &s_sm4sh_hands[oi].rhave;
                root = mtx34_mul(hand, &ig);
                break;
            }
        }
        for (u32 b = 0; b < fe->m.nbones; b++) world[b] = mtx34_mul(&root, &world[b]);
        // an item's texture pattern (set each draw: the entry's draws are shared): Peach's turnip's face, its variant (instance int 5)
        // as the pattern's frame (claim sm4sh.peach.turnip-face)
        if (fe->m.npatdraw) {
            const s32 t = sm4sh_model_pattern_tex(&fe->m, def->art == S4ART_TURNIP ? x->iint[5] : 0);
            for (u32 k = 0; t >= 0 && k < fe->m.npatdraw; k++) mesh_set_draw_tex(fe->gpu, fe->m.patdraw[k].draw, fe->m.patdraw[k].slot, t);
        }
        theme_gate(m, d, port);
        // (an entrance weapon's own material animation of its Entry, its meshes shown and hidden: Dr. Mario's capsule rows clearing; claim
        // sm4sh.entry.weapon-visibility)
        const s32 vrow = def->prop == 2 && clip >= 0 && (u32)clip < fe->am.n ? sm4sh_model_vis_crc(&fe->m, fe->am.hash[clip]) : -1;
        sm4sh_draw_posed(m, fe, world, vrow, vrow >= 0 ? frame : 0.0F, 0.0F, v);
    }
    m->theme_draw = true;
}
#else
static void sm4sh_draw_fighters(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *base)
{
    (void)m, (void)w, (void)prev, (void)alpha, (void)d, (void)base;
}
static void sm4sh_draw_articles(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    (void)m, (void)w, (void)prev, (void)alpha, (void)d, (void)v;
}
#endif

// --- Ultimate ----------------------------------------------------------------------------------------

// Ultimate's lighting stand-in (tier 2; ult_model.h "Materials"): the materials are lit per pixel
// (RM_PIXEL: a key light, a sky/ground ambient, GGX speculars) by one white light plus ambient; the
// game's image-based lighting and the stages' light sets are not imported.
static void ult_light_view(MeshView *v)
{
    v->nlights = 0;
    v->fog_type = MESH_FOG_NONE;
    Vec3 d = { -0.35F, 0.55F, 0.76F };
    f32 l = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    v->light_dir = (Vec3){ d.x / l, d.y / l, d.z / l };
    v->light_col[0] = v->light_col[1] = v->light_col[2] = 0.95F;
    v->ambient[0] = v->ambient[1] = v->ambient[2] = 0.58F;
    v->tint[0] = v->tint[1] = v->tint[2] = 1.0F, v->tint[3] = s_view_alpha;
}

// Draw an Ultimate fighter from its bones' world matrices (world[m.nbones]) with the visibility of
// its motion at `frame` (and the expressions' blink loop at `blink`). A mirrored placement (a
// negative determinant: the stance mirrored to face left, claim ult.anim.flip) turns the faces over.
// A motion's animation and visibility load on first use, from the archive (ult_model.h): the import
// warmed the menus' (kUltMenuMotions); any other (a match's) loads here under Ultimate's lock, unless
// an importer thread holds it, and then the caller makes do without it this frame.
static bool ult_motion_usable(Models *m, UltFighterEntry *fe, s32 mi)
{
    if (ult_fighter_motion_ready(&fe->m, mi)) return true;
    if (!fe->ahead && models_in_match(m)) ult_entry_ahead(fe);
    if (ult_ahead_pending(fe)) return false;   // (its file is being fetched: without it this frame)
    if (fe->ahead && fe->ahead_again < 4 && !ult_fighter_motion_settled(&fe->m, mi)) {
        // a file the fetch didn't have (the entry's motion list read after it began): fetched again, on a thread again
        fe->ahead_again++;
        ult_ahead_release(fe->ahead), fe->ahead = NULL;
        ult_entry_ahead(fe);
        if (fe->ahead) return false;
    }
    if (!lock_try(m, SM_GAME_ULTIMATE)) return false;
    ult_fighter_motion_warm(&fe->m, mi);
    lock_release(m, SM_GAME_ULTIMATE);
    return true;
}

void models_ult_light_view(MeshView *v) { ult_light_view(v); }

void models_game_light_view(s32 game, MeshView *v)
{
    switch (game) {
    case MGAME_BRAWL: brawl_light_view(v); break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: sm4sh_light_view(v); break;
#endif
    case MGAME_MELEE: melee_light_view(v); break;
    case MGAME_ULTIMATE: ult_light_view(v); break;
    default: melee_light_view(v); break;
    }
}

void models_skin_forget(Models *m, s32 game, s32 kind)
{
    for (int i = 0; m && game == MGAME_SSB64 && i < MAX_FIGHTER_MODELS; i++) {
        FighterEntry *e = &m->f[i];
        if (!e->used || e->kind != kind) continue;
        m->stats.gpu_bytes -= mesh_gpu_bytes(e->gpu) < m->stats.gpu_bytes ? mesh_gpu_bytes(e->gpu) : m->stats.gpu_bytes;
        mesh_destroy(e->gpu);
        if (!e->failed) ssb64_fighter_model_free(&e->m);
        fskin_free(&e->sk);
        memset(e, 0, sizeof *e);
    }
    for (int i = 0; m && game == MGAME_MELEE && i < MAX_MELEE_FIGHTERS; i++) {
        MeleeFighterEntry *e = &m->mf[i];
        if (!e->used || e->kind != kind) continue;
        m->stats.gpu_bytes -= mesh_gpu_bytes(e->gpu) < m->stats.gpu_bytes ? mesh_gpu_bytes(e->gpu) : m->stats.gpu_bytes;
        mesh_destroy(e->gpu);
        if (!e->failed) melee_fighter_model_free(&e->m);
        fskin_free(&e->sk);
        memset(e, 0, sizeof *e);
    }
    for (int i = 0; m && game == MGAME_BRAWL && i < MAX_BRAWL_FIGHTERS; i++) {
        BrawlFighterEntry *e = &m->bf[i];
        if (e->a.state == SLOT_READY && e->kind == kind) slot_release(m, &e->a);
    }
#ifdef SM_HAVE_SM4SH
    for (int i = 0; m && game == MGAME_SM4SH && i < MAX_SM4SH_FIGHTERS; i++) {
        Sm4shFighterEntry *e = &m->sf[i];
        if (e->a.state == SLOT_READY && kind >= 0 && kind < SM4SH_NKINDS_V117 && !strcmp(e->name, kSm4shKindNamesV117[kind])) slot_release(m, &e->a);
    }
#endif
}

void models_bake_forget(Models *m, s32 game, s32 kind)
{
    if (!m) return;
    CostumeRef cr;
    switch (game) {
    case MGAME_SSB64:
    case MGAME_MELEE:
    case MGAME_BRAWL: models_skin_forget(m, game, kind); break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH:
        if (!costume_ref(m, game, kind, 0, &cr) || !cr.name) break;
        for (int i = 0; i < MAX_SM4SH_FIGHTERS; i++) {
            Sm4shFighterEntry *e = &m->sf[i];
            if (e->a.state == SLOT_READY && !strcmp(e->name, cr.name)) slot_release(m, &e->a);
        }
        break;
#endif
    case MGAME_ULTIMATE:
        if (costume_ref(m, game, kind, 0, &cr) && cr.name) models_ult_forget(m, cr.name);
        break;
    default: break;
    }
}

// The stages loaded so far let go (SSB64's and Melee's slots never empty by themselves: a match holds one or two; the others' wait for
// the budget). Only for a tool
// walking every stage (portraitbake --progset), between stages: nothing may be drawing them.
void models_bake_forget_stages(Models *m)
{
    for (int i = 0; m && i < MAX_STAGE_MODELS; i++) {
        if (!m->st[i].used) continue;
        mesh_destroy(m->st[i].gpu);
        mesh_image_destroy(m->st[i].wallpaper);
        if (!m->st[i].failed) ssb64_stage_model_free(&m->st[i].sm);
        memset(&m->st[i], 0, sizeof m->st[i]);
    }
    for (int i = 0; m && i < MAX_MELEE_STAGES; i++) {
        if (!m->ms[i].used) continue;
        mesh_destroy(m->ms[i].gpu);
        melee_stage_rt_free(m->ms[i].rt);
        mesh_target_destroy(m->ms[i].refl);
        if (!m->ms[i].failed) melee_stage_model_free(&m->ms[i].m);
        memset(&m->ms[i], 0, sizeof m->ms[i]);
    }
    for (int i = 0; m && i < MAX_BRAWL_STAGES; i++)
        if (m->bs[i].a.state == SLOT_READY) slot_release(m, &m->bs[i].a);
#ifdef SM_HAVE_SM4SH
    for (int i = 0; m && i < MAX_SM4SH_STAGES; i++)
        if (m->ss[i].a.state == SLOT_READY) slot_release(m, &m->ss[i].a);
#endif
    for (int i = 0; m && i < MAX_ULT_STAGES; i++)
        if (m->us[i].a.state == SLOT_READY) slot_release(m, &m->us[i].a);
}

void models_ult_forget(Models *m, const char *name)
{
    for (int i = 0; m && i < MAX_ULT_FIGHTERS; i++) {
        UltFighterEntry *e = &m->uf[i];
        if (e->a.state == SLOT_READY && !strcmp(e->name, name)) slot_release(m, &e->a);
    }
}

// The room theme's costume rules as this fighter's region transforms, for the next mesh_draw (FRONTEND §3.18).
static void ult_recolor(Models *m, UltFighterEntry *fe)
{
    if (!m->nrules || !fe->skin || !m->theme_draw) return;
    const SkLabels *l = &fe->skin->lab;
    if (fe->xf_gen != m->rules_gen || !fe->xf) {
        free(fe->xf);
        fe->xf = malloc(sizeof *fe->xf * SK_XF * (l->nreg + 1));
        sk_transforms(sk_taxonomy(), l, (const f32(*)[3])fe->skin->mean, fe->skin->count, m->rules, m->nrules, fe->xf);
        fe->xf_gen = m->rules_gen;
    }
    mesh_set_recolor(fe->xf, l->nreg + 1);
}

void models_set_costume_theme(Models *m, const ThemeCostume *rules, s32 n)
{
    if (!m) return;
    if (n > THEME_MAX_COSTUME) n = THEME_MAX_COSTUME;
    if (n == m->ncostume && (!n || !memcmp(rules, m->costume, sizeof *rules * (size_t)n))) return;
    m->ncostume = n;
    if (n) memcpy(m->costume, rules, sizeof *rules * (size_t)n);
    const SkTaxonomy *t = sk_taxonomy();   // (loaded here, on the main thread, before any importer uses it)
    sk_species("ultimate", "mario");
    m->nrules = 0;
    for (s32 i = 0; t && i < n; i++) {
        const ThemeCostume *c = &rules[i];
        const char *tg[THEME_COSTUME_TAGS], *ex[THEME_COSTUME_TAGS];
        for (s32 k = 0; k < c->ntargets; k++) tg[k] = c->targets[k];
        for (s32 k = 0; k < c->nexclude; k++) ex[k] = c->exclude[k];
        char err[160];
        if (!sk_rule_make(t, tg, c->ntargets, ex, c->nexclude, c->color, c->mode, c->keep_shading, &m->rules[m->nrules], err, sizeof err)) {
            SDL_Log("models: costume rule %d skipped: %s", (int)i + 1, err);
            continue;
        }
        if (err[0]) SDL_Log("models: costume rule %d: %s", (int)i + 1, err);
        m->nrules++;
    }
    m->rules_gen++;
    if (m->nrules && !m->skins_wanted) {
        m->skins_wanted = true;
        SDL_Log("models: costume rules on (%d): fighters import with their texture labels", (int)m->nrules);
    }
}

// The model's billboard bones turned toward the camera of `v` (ult_model_billboard; claim ult.model.billboard): a copy of the pose when there are any.
static const RmMtx34 *ult_billboarded(const UltModel *um, const RmMtx34 *world, const MeshView *v)
{
    static RmMtx34 bbw[1024];
    if (!um->nbb || um->nbones > 1024) return world;
    const f32 *vw = v->view;   // column-major world -> eye: the camera's world rotation R[r][c] = vw[r * 4 + c], its place -R t
    f32 cam[3][3], eye[3];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) cam[r][c] = vw[r * 4 + c];
    for (int r = 0; r < 3; r++) eye[r] = -(cam[r][0] * vw[12] + cam[r][1] * vw[13] + cam[r][2] * vw[14]);
    memcpy(bbw, world, sizeof *bbw * um->nbones);
    ult_model_billboard(um, bbw, cam, eye);
    return bbw;
}

// A fighter in its mirrored stance (a placement with a negative determinant; claims ult.anim.flip, ult.anim.flip-draw) drawn as the
// game draws it: each left bone posed by its right twin's motion and the other way round (rmodel.h rm_lr_unmirror), not the mesh
// mirrored, so lettering reads the right way round (Luigi's cap "L" read backwards facing left before 2026-12-21). The same
// surface (the models are symmetric at rest). Fighters only (an article's model has no twins). SM_ULT_LR_MIRROR=1: the plain
// mirror, for comparing. The traded pose (its palette in pal, its faces not turned over), NULL to draw the plain mirror.
static const RmMtx34 *ult_lr_unmirrored(UltFighterEntry *fe, const RmMtx34 *world, const MeshView *v, Mat43 *pal)
{
    static s32 plain = -1;
    if (plain < 0) plain = getenv("SM_ULT_LR_MIRROR") && atoi(getenv("SM_ULT_LR_MIRROR")) != 0;
    const u32 nb = fe->m.m.nbones;
    if (plain || fe->article || nb > 1024) return NULL;
    if (!fe->lr_swap && fe->lr_twins == 0) {   // (built once: 0 from the memset means "not yet" until lr_swap exists)
        fe->lr_swap = malloc(sizeof *fe->lr_swap * nb), fe->lr_corr = malloc(sizeof *fe->lr_corr * nb);
        static RmMtx34 bind[1024];
        for (u32 b = 0; b < nb; b++) bind[b] = fe->m.m.bone[b].bind;
        fe->lr_twins = fe->lr_swap && fe->lr_corr ? (s32)rm_lr_table(fe->m.m.bone[0].name, sizeof fe->m.m.bone[0], nb, bind, fe->lr_swap, fe->lr_corr) : 0;
    }
    if (fe->lr_twins < 4) return NULL;
    static RmMtx34 traded[1024];
    rm_lr_unmirror(nb, fe->lr_swap, fe->lr_corr, ult_billboarded(&fe->m.m, world, v), traded);
    ult_model_palette(&fe->m.m, traded, pal);
    return traded;
}

static u64 s_ult_face;   // ult_draw_posed: the face motion laid over the body's (ult_wmodel_face), 0 none
static const char *s_ult_vis_prefix;   // ult_draw_posed: only the meshes whose visibility key starts with it (NULL: all the motion shows)
static void ult_draw_posed(Models *m, UltFighterEntry *fe, const RmMtx34 *world, s32 motion, f32 frame, f32 blink, const MeshView *v)
{
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    u32 ns = fe->m.m.skin.nslots;
    if (ns > RM_MAX_BONES || fe->m.m.nmesh > 1024 || !fe->m.m.nbones) return;
    ult_model_palette(&fe->m.m, ult_billboarded(&fe->m.m, world, v), pal);
    jcap_rm(world, fe->m.m.nbones, jpar_ult, &fe->m.m);
    u32 n = ult_fighter_model_parts_face(&fe->m, ult_motion_usable(m, fe, motion) ? motion : -1, frame, blink, s_ult_face, parts);
    if (s_ult_vis_prefix) {   // (one figure of several: the Wild Gunman's, ult_wmodel_vis_prefix)
        const size_t kl = strlen(s_ult_vis_prefix);
        u32 k = 0;
        for (u32 i = 0; i < n; i++)
            for (u32 q = 0; q < fe->m.m.nmesh; q++)
                if (fe->m.m.mesh[q].part == (s32)parts[i]) {
                    if (!strncmp(fe->m.m.mesh[q].vis, s_ult_vis_prefix, kl)) parts[k++] = parts[i];
                    break;
                }
        n = k;
    }
    const RmMtx34 *r = &world[0];
    f32 det = r->m[0][0] * (r->m[1][1] * r->m[2][2] - r->m[1][2] * r->m[2][1]) -
              r->m[0][1] * (r->m[1][0] * r->m[2][2] - r->m[1][2] * r->m[2][0]) +
              r->m[0][2] * (r->m[1][0] * r->m[2][1] - r->m[1][1] * r->m[2][0]);
    MeshView mv = *v;
    mv.mirror = det < 0.0F;
    const RmMtx34 *traded = mv.mirror ? ult_lr_unmirrored(fe, world, v, pal) : NULL;   // (the mirrored stance as the game draws it)
    if (traded) mv.mirror = false, world = traded;
    ult_recolor(m, fe);
    SuitDrawn *sd = suit_of(MGAME_ULTIMATE, 0, fe->name, fe->costume);
    suit_before(sd, fe->gpu);
    mesh_draw(fe->gpu, parts, n, suit_body_palette(sd, pal, ns), ns, &mv);
    suit_after(sd, parts, n, pal, ns, world, fe->m.m.nbones, &mv);
    m->stats.draws++;
}
// The model bone of each sim bone, by name hash (the c00 skeleton is the sim's: the same order).
static const s16 *ult_bone_map(UltFighterEntry *fe, const UltChar *c)
{
    u32 n = c->skel.njoints;
    if (fe->sim_bone && fe->nsim == n) return fe->sim_bone;
    free(fe->sim_bone);
    fe->sim_bone = malloc(sizeof *fe->sim_bone * (fe->m.m.nbones ? fe->m.m.nbones : 1));
    fe->nsim = n;
    ult_model_map_bones(&fe->m.m, c->bone_hash, n, fe->sim_bone);
    return fe->sim_bone;
}

// Fox's Illusion and Falco's Phantasm afterimages (PB-W-UFX-MODELS2, claim ult.fox.illusion-afterimage): each illusion weapon the fighter made (WEAPON_KIND_FOX_ILLUSION /
// FALCO_ILLUSION, at the place it was made) shows the fighter's body there in his pose of now, a bright cyan see-through copy (the game's sp_fox_illusion_edge
// 387 .. 390: a saturated cyan Fox just behind him). The sets FOX_ILLUSION_M / FALCO_VISION_M, which the weapons ask, draw nothing of their own (an emitter whose
// shape is the owner's mesh, not read). The copy's shading and fade are fitted by eye. SM_ULT_NOILLUSION=1: not drawn.
static void ult_draw_illusion(Models *m, const World *w, s32 fi, UltFighterEntry *fe, const RmMtx34 *world, const MeshView *v)
{
    static int off = -1;
    if (off < 0) off = getenv("SM_ULT_NOILLUSION") != NULL;
    if (off || !fe || fe->m.m.nbones > SM_MAX_BONES) return;
    const Entity *f = &w->entities[fi];
    static RmMtx34 shifted[SM_MAX_BONES];
    for (s32 k = 0; k < w->nentities; k++) {
        const Entity *a = &w->entities[k];
        if (a->kind != SM_KIND_ARTICLE || a->game != SM_GAME_ULTIMATE || (a->art.kind != ULT_WK_FOX_ILLUSION && a->art.kind != ULT_WK_FALCO_ILLUSION)) continue;
        if (world_entity((World *)w, a->art.spawner) != f || ult_cart(a)->ended) continue;
        const f32 dx = a->posture.pos.x - f->posture.pos.x, dy = a->posture.pos.y - f->posture.pos.y;
        if (dx * dx + dy * dy < 1.0F) continue;   // (on him: hidden by his own body)
        for (u32 b = 0; b < fe->m.m.nbones; b++) {
            shifted[b] = world[b];
            shifted[b].m[0][3] += dx, shifted[b].m[1][3] += dy;
        }
        MeshView gv = *v;
        gv.tint[3] *= 0.7F;
        MeshOverlay ov;
        memset(&ov, 0, sizeof ov);
        ov.col[0] = 0.25F, ov.col[1] = 1.0F, ov.col[2] = 1.0F, ov.col[3] = 0.8F;
        mesh_set_overlay(&ov);
        ult_draw_posed(m, fe, shifted, ult_cext(f)->motion, ult_cext(f)->frame, (f32)w->tick, &gv);
    }
}

// An Ultimate fighter entity: the sim's bone matrices (ult_pose_world: the hurtboxes' arithmetic, leg
// IK and the facing's placement included), blended toward the previous tick's for interpolation
// while the motion and the placement's handedness stay, with its motion's visibility.
static f32 envf_fence_z(void)
{
    const char *s = getenv("SM_ULT_PKFENCE_Z");   // (4 in front of him: the game's fence hides his legs, sp_pickel_steve_grab_f 420; fitted by eye)
    return s ? (f32)atof(s) : 4.0F;
}

static void ult_draw_pickel_held(Models *m, const World *w, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 costume,
                                 const MeshView *v);
static void ult_draw_kirby_hat(Models *m, const World *w, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static bool ult_draw_kirby_hat_ex(Models *m, const World *w, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v, bool draw);
static void ult_draw_kirby_stone(Models *m, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 kind, s32 costume, const MeshView *v);
static void ult_draw_meshes(Models *m, UltFighterEntry *fe, const RmMtx34 *world, const char *key, bool prefix, const MeshView *v);
static void ult_draw_held_wmodel(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static void ult_draw_script_wmodel(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static void ult_draw_worn_wmodel(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static void ult_draw_gbeam(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static bool ult_draw_squid(Models *m, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static void ult_draw_follow_wmodel(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume,
                                 const MeshView *v);
static void ult_draw_hookshot(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static void ult_draw_tether_whip(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static void ult_draw_plunger(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static void ult_draw_gw_fire(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
static void ult_draw_murabito_helmet(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v);
// The Ice Climbers' Belay rope (WEAPON_KIND_POPO_RUBBER, fighter/popo/model/rubber: Root, Have and a chain Rubber01 .. Rubber12 one unit apart along the
// joints' x, 11 long at rest). The game's article exists from SPECIAL_HI_JUMP_PRE's main (Article.generate) through SPECIAL_HI_JUMP or SPECIAL_HI_CLIFF_COMP (their
// end removes it); its own C++ (a spring between the climbers, claims ult.popo.rope, ult.popo.rope-fit) is not read and the sim does not make it. Drawn here
// as presentation only: the chain laid along a curve from the thrower's hand to the partner's, the segments stretched to fit (the rubber's own stretch), sagging
// when the two are near. The ends and the sag are read off the Switch's frames (claim ult.vfx.popo-rope).
#define ULT_ROPE_NOTES 3   // (HaveL, HaveR, Hip)
static struct { u32 stamp; bool ok; Vec3 p[ULT_ROPE_NOTES]; } s_rope_note[SM_MAX_ENTITIES];
static void ult_rope_note(UltFighterEntry *fe, s32 i, const RmMtx34 *world, u32 tick)
{
    static const char *const kJ[ULT_ROPE_NOTES] = { "havel", "haver", "hip" };
    if (i < 0 || i >= SM_MAX_ENTITIES) return;
    s_rope_note[i].ok = false;
    for (int k = 0; k < ULT_ROPE_NOTES; k++) {
        u64 h = ult_h40(kJ[k]);
        s32 b = -1;
        for (u32 q = 0; q < fe->m.m.nbones && b < 0; q++)
            if (fe->m.m.bone[q].hash == h) b = (s32)q;
        if (b < 0) return;
        s_rope_note[i].p[k] = (Vec3){ world[b].m[0][3], world[b].m[1][3], world[b].m[2][3] };
    }
    s_rope_note[i].ok = true;
    s_rope_note[i].stamp = tick + 1;
}

// Little Mac's entrance in the sweat suit (claim ult.props.littlemac-sweat-body): the expression script hides his body (VisibilityModule::set_whole(false)) while
// his SWEATLITTLEMAC article exists and shows that article instead; the article has no model folder of its own (fighter/littlemac/model holds body, championbelt,
// doclouis, littlemacg, throwsweat; its motion folder no clip), and the game draws Little Mac in the pink suit: his body model, posed as his, with the body's
// Littlemac_Swet mesh that the same script's set_int64 picks. So the body is drawn while that article shows.
static bool ult_sweat_body(const World *w, s32 ei)
{
    for (s32 k = 0; k < w->nentities; k++) {
        const Entity *a = &w->entities[k];
        if (a->kind == SM_KIND_ARTICLE && a->game == SM_GAME_ULTIMATE && a->art.kind == ULT_WK_LITTLEMAC_SWEAT && world_entity((World *)w, a->art.spawner) == &w->entities[ei] && ult_cart(a)->visible && !ult_cart(a)->ended) return true;
    }
    return false;
}

// The ink on a fighter (claim ult.inkling.ink-look, PB-U-INKLING): the sim keeps the ink an Inkling's hits left on each fighter (UltExt.ink_on_me, ult_meters.c:
// 0 .. 300, held 120 frames, then fading); the game paints it on the body as blobs in the ink's colour that cover more of it as the ink grows (the game's
// frames of sp_inkling_ink_melee: about half of Fox at 100, two thirds at 120, all but a few patches from about 180, the level the damage multiplier stops at).
// Drawn as the overlay's ink (mesh.h MeshOverlay.ink): a noise fixed to the model, the share ink / 180, in the colour of effect.prc's ink_effect_color for the
// costume of the match's Inkling (the first Inkling that is not the fighter itself). The game's own paint shader (common/texture/ink's noise and normal maps)
// is not read: the blob shapes, their shading and the share's curve are by eye. Presentation only; SM_ULT_NOINK=1 turns it off.
static const MatchDesc *s_ult_desc;
static bool ult_ink_cover(const World *w, s32 i, f32 out[4])
{
    static int off = -1;
    if (off < 0) off = getenv("SM_ULT_NOINK") != NULL;
    const f32 ink = ult_cext(&w->entities[i])->ink_on_me;
    if (off || !(ink > 0.0F)) return false;
    s32 slot = 0;
    for (s32 k = 0; k < w->nentities; k++) {
        const Entity *f = &w->entities[k];
        if (k == i || f->kind != SM_KIND_FIGHTER || f->game != SM_GAME_ULTIMATE) continue;
        const UltChar *fc = ult_char(w, f);
        if (!fc || !fc->base.name || strcmp(fc->base.name, "inkling")) continue;
        slot = body_costume(s_ult_desc, w, f);
        break;
    }
    if (!ult_wmodel_ink_colour(slot, out)) out[0] = 0.758F, out[1] = 0.116F, out[2] = 0.04F;   // (no table: costume 0's)
    for (int k = 0; k < 3; k++) out[k] = powf(out[k] > 0.0F ? out[k] : 0.0F, 1.0F / 2.2F);   // (the table is linear; the overlay mixes in the shaded colour's encoded space)
    out[3] = ink >= 180.0F ? 1.0F : ink / 180.0F;
    return true;
}

// fighter_overlay with the ink
static void ult_fighter_overlay(Models *m, const World *w, s32 i)
{
    MeshOverlay o;
    memset(&o, 0, sizeof o);
    bool have = m->overlay_fn && m->overlay_fn(m->overlay_user, w, i, &o);
    if (ult_ink_cover(w, i, o.ink)) have = true;
    mesh_set_overlay(have ? &o : NULL);
}

// The pose an article held by a fighter's joint is placed from: under the wide rule the article keeps its own size (the rule is the fighter's), so it hangs on the stretched
// joint's place with the unstretched joint's frame. The sim's pose when the rule is off.
static u32 ult_pose_world_attach(const World *w, const Entity *e, Mat43 *out)
{
    if (ult_wide_k(w, e) == 1.0F) return ult_pose_world(w, e, out);
    static Mat43 wide[SM_MAX_BONES];
    const u32 n = ult_pose_world(w, e, wide);
    if (ult_pose_world_raw(w, e, out) != n) return 0;
    for (u32 j = 0; j < n; j++) out[j].m[3][0] = wide[j].m[3][0], out[j].m[3][1] = wide[j].m[3][1], out[j].m[3][2] = wide[j].m[3][2];
    return n;
}

static void ult_swing_standin(UltFighterEntry *fe, const UltExt *x, RmMtx34 *world)
{
    // Swing joints ("S_" names: Mewtwo's tail, hair, cloth) a motion does not key (the thrown motions key 26 body joints) stood at their bind pose, Mewtwo's
    // tail a straight rod. The game moves them by its swing physics (not simulated here); the stand-in is the wait motion's first frame for those joints,
    // in their parent's frame (claim ult.model.swing-unkeyed; Eden shots of Mewtwo thrown by Diddy, pb_u_models_b/mewtwo_thrown). SM_ULT_SWINGREST=1: the bind pose.
    if (fe->m.wait_motion >= 0 && x->motion >= 0 && (u32)x->motion < fe->m.nmotions && fe->m.m.nbones <= 1024 && !getenv("SM_ULT_SWINGREST")) {
        static RmMtx34 wt[1024];
        bool have = false;
        for (u32 b = 0; b < fe->m.m.nbones; b++) {
            const s32 p = fe->m.m.bone[b].parent;
            if (p < 0 || strncmp(fe->m.m.bone[b].name, "S_", 2) || ult_fighter_motion_keys_bone(&fe->m, x->motion, b)) continue;
            if (!have && !(have = ult_fighter_demo_pose_flat(&fe->m, fe->m.wait_motion, 0.0F, 0.0F, wt))) break;
            const RmMtx34 ip = mtx34_inverse(&wt[p]), loc = mtx34_mul(&ip, &wt[b]);
            world[b] = mtx34_mul(&world[p], &loc);
        }
    }
}

static void ult_draw_entity(Models *m, const World *w, const World *prev, f32 alpha, s32 i, s32 costume, const MeshView *v)
{
    const Entity *e = &w->entities[i];
    const UltChar *c = ult_char(w, e);
    UltFighterEntry *fe = NULL;
    if (c && c->base.name) fe = ult_fighter(m, c->base.name, costume);
    if (!fe) return;
    // Egg Lay's victim inside the egg (FIGHTER_STATUS_KIND_YOSHI_EGG 0xF4): lua2cpp_common's YoshiEgg init hides the whole body (Visibility.set_whole(0)) and its end
    // shows it again; the egg is the tamago article (ult_draw_articles). Claim ult.yoshi.egg-model. The form that takes over at a Pyra / Mythra or Pokemon change
    // during its limbo and an Inhale's victim are not shown either (ult_players.c ult_body_unseen; drawn, they were the model's rest pose: the fuzzer's bind_pose rows).
    if (ult_body_unseen(e)) return;
    const bool kirby = c && c->base.name && !strcmp(c->base.name, "kirby");
    const s32 stone = kirby ? ult_kirby_stone_shown(w, e) : -1;
    // (Kirby's Stone hides his whole body the same way while the stone shows: the stone is drawn in his place, below; claim ult.kirby.stone-model)
    if (ult_cext(e)->vis_off && stone < 0 && !getenv("SM_ULT_NOVISWHOLE") && !ult_sweat_body(w, i)) return;   // (VisibilityModule::set_whole(false): Sheik's Vanish in flight, Zelda's Farore's Wind; claim ult.model.visibility-whole)
    static Mat43 cur[SM_MAX_BONES], old[SM_MAX_BONES];
    u32 n = ult_pose_world(w, e, cur);
    if (!n) return;
    const UltExt *x = ult_cext(e);
    bool lerp = false;
    if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind && prev->entities[i].game == e->game &&
        prev->entities[i].fighter.port == e->fighter.port && prev->entities[i].fighter.chr == e->fighter.chr) {
        const Entity *pe = &prev->entities[i];
        f32 dx = pe->posture.pos.x - e->posture.pos.x, dy = pe->posture.pos.y - e->posture.pos.y;
        lerp = dx * dx + dy * dy < 40.0F * 40.0F && ult_cext(pe)->motion == x->motion && pe->posture.facing == e->posture.facing &&
               ult_pose_world(prev, pe, old) == n;
    }
    const s16 *map = ult_bone_map(fe, c);
    static RmMtx34 world[1024];
    if (fe->m.m.nbones > 1024) return;
    for (u32 b = 0; b < fe->m.m.nbones; b++) {
        s32 j = map[b];
        if (j < 0 || (u32)j >= n) {
            // no sim bone (a helper past the sim's skeleton): its parent's pose at its rest offset
            ult_model_rest_child(&fe->m.m, world, b, &world[b]);
            continue;
        }
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 4; k++) {
                f32 a = cur[j].m[k][r];
                world[b].m[r][k] = lerp ? old[j].m[k][r] + (a - old[j].m[k][r]) * alpha : a;
            }
    }
    ult_swing_standin(fe, x, world);
    // Capes, scarves, hair, tails, coats (ult_swing.h): the swing chains from the render's own simulation over this tick's pose, one step a
    // sim tick from the sim's pose (not interpolated), drawn blended between the last tick's turns and this tick's. SM_ULT_NOSWING=1: the
    // animated pose, for comparisons.
    static int no_swing = -1;
    if (no_swing < 0) no_swing = getenv("SM_ULT_NOSWING") != NULL;
    const s32 hs = hair_slot(i);
    if (!fe->article && !fe->ahead && models_in_match(m)) ult_entry_ahead(fe);
    if (!fe->swing_tried && !no_swing && !ult_ahead_pending(fe)) {   // (its file fetched ahead first: ult_entry_ahead)
        fe->swing_tried = true;
        if (!fe->article && ult_loader()) fe->swing = ult_swing_desc_load(ult_loader()->fs, fe->name, &fe->m.m);
    }
    if (fe->swing && !no_swing && hs < MAX_BRAWL_HAIR && fe->m.m.nbones <= 1024) {
        if (!m->uswing[hs]) m->uswing[hs] = ult_swing_new();
        static RmMtx34 cw[1024];
        for (u32 b = 0; b < fe->m.m.nbones; b++) {
            s32 j = map[b];
            if (j < 0 || (u32)j >= n) {
                ult_model_rest_child(&fe->m.m, cw, b, &cw[b]);
                continue;
            }
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 4; k++) cw[b].m[r][k] = cur[j].m[k][r];
        }
        const u64 t0 = SDL_GetTicksNS();
        ult_swing_standin(fe, x, cw);
        const bool reborn = x->status == UST_REBIRTH || x->status == UST_DEAD || x->status == UST_STANDBY;
        ult_swing_update(m->uswing[hs], fe->swing, w->tick, x->stop_damage > 0 || x->stop_hit > 0, reborn, cw, fe->m.m.nbones,
                         ult_fighter_model_motion_anim(&fe->m, x->motion));
        ult_swing_apply(m->uswing[hs], fe->swing, lerp ? alpha : 1.0F, world, fe->m.m.nbones);
        static int prof = -1;   // SM_ULT_SWING_PROF=N: the chains' cost a draw (the pose copy, the step, the drawing), printed every N draws (1: 600)
        if (prof < 0) prof = getenv("SM_ULT_SWING_PROF") ? atoi(getenv("SM_ULT_SWING_PROF")) : 0, prof = prof == 1 ? 600 : prof;
        if (prof) {
            static f64 sum, worst;
            static u32 cnt;
            const f64 us = (f64)(SDL_GetTicksNS() - t0) * 1e-3;
            sum += us, worst = us > worst ? us : worst;
            if (++cnt == (u32)prof) fprintf(stderr, "ult_swing: %s %u joints: %.1f us a draw (worst %.1f)\n", fe->name, ult_swing_desc_nodes(fe->swing), sum / cnt, worst), sum = worst = 0.0, cnt = 0;
        }
    }
    {   // a held smash shakes the whole model (presentation only; claim ult.vfx.charge-shake)
        const s32 st = x->status;
        if (st == UST_ATTACK_S4_HOLD || st == UST_ATTACK_HI4_HOLD || st == UST_ATTACK_LW4_HOLD) {
            const char *hf = st == UST_ATTACK_S4_HOLD ? "attack_s4_hold_frame" : st == UST_ATTACK_HI4_HOLD ? "attack_hi4_hold_frame" : "attack_lw4_hold_frame";
            f32 sh[2];
            if (ult_charge_shake((u32)x->status_frame, ult_fp(w, e, hf), w->tick, e->fighter.port, sh))
                for (u32 b = 0; b < fe->m.m.nbones; b++) world[b].m[0][3] += sh[0] * (f32)e->posture.facing, world[b].m[1][3] += sh[1];
        }
    }
    {   // the screen KO (IW_INT_DEAD_MODE DEADUP_FALL): at its place in the camera's space, STATUS_DEAD_WORK_FLOAT_OFFSET_X / _Y / _Z (lua2cpp_common
        // sub_dead_uniq_process_fix_camera; claim ult.dead.up-modes), the KO point staying the position
        s32 dm = 0;
        Vec3 uc;
        if (x->status == UST_DEAD && ult_wk_get_int(x, 0x10000034u, &dm) && dm == 2 && ult_wk_get_float(x, 0x100000Bu, &uc.x) && ult_wk_get_float(x, 0x100000Cu, &uc.y) &&
            ult_wk_get_float(x, 0x100000Du, &uc.z))
            dead_fall_place(world, fe->m.m.nbones, e->posture.pos, (f32)e->posture.facing, uc, v);
    }
    ult_rope_note(fe, i, world, w->tick);   // (the climbers' hands for the Belay's rope: ult_draw_ropes)
    MeshView bv = *v;
    f32 burn[3];
    if (ult_bodyfx_tint(i, w->tick, burn)) {   // a fire / electric hit's body colour (claim ult.vfx.body-burn)
        for (int k = 0; k < 3; k++) bv.tint[k] *= burn[k];
        v = &bv;
    }
    if (kirby) (void)ult_entry_at(m, "kirby/stone", costume >= 0 && costume < ULT_COSTUMES ? costume : 0, true);   // (asked for at his first draw: an import takes seconds)
    if (c && c->base.name && w->tick < 600)   // (the entrance's props: their models are asked for before the entrance, an import takes a moment)
        for (u32 k = 0; ult_article_entry_agent(c->base.name, k); k++) {
            const char *ag = ult_article_entry_agent(c->base.name, k), *us = strchr(ag, '_');
            char pn[64];
            if (us) snprintf(pn, sizeof pn, "%.*s/%s", (int)(us - ag), ag, !strcmp(ag, "roy_sword") ? "roysword" : us + 1);   // (Roy's sword folder: ult_wmodel_agent_model)
            if (us) (void)ult_entry_at(m, pn, costume >= 0 && costume < ULT_COSTUMES ? costume : 0, true);
        }
    if (stone >= 0) {   // Kirby's Stone: the stone's body in place of his (claim ult.kirby.stone-model)
        ult_draw_kirby_stone(m, e, fe, world, stone, costume, v);
        return;
    }
    // Donkey Kong's cargo hold (FIGHTER_STATUS_KIND_SHOULDERED_DONKEY, 198): the carried fighter flashes pale yellow, 4 ticks on and 4 off from the status's frame 14
    // (Eden slot frames of sp_donkey_cargo_walk 428 .. 440: on 431 .. 434 and 439 .., off 435 .. 438, the status from 417; native, not read). The colour is the
    // FLASH (1, 1, 0.5) of Donkey Kong's own charge flashes; its strength is by eye. Claim ult.dk.cargo-flash; SM_ULT_NOCARGOFLASH=1 off
    bool cargo_flash = x->status == 198 && ((x->status_frame + 2u) % 8u) < 4u && !getenv("SM_ULT_NOCARGOFLASH");
    MeshOverlay cargo_o;
    memset(&cargo_o, 0, sizeof cargo_o);
    cargo_o.col[0] = 1.0F, cargo_o.col[1] = 1.0F, cargo_o.col[2] = 0.5F, cargo_o.col[3] = 0.4F;
    if (cargo_flash) mesh_set_overlay(&cargo_o);
    s_ult_face = ult_wmodel_face(w, e);   // (Donkey Kong's stored full punch: the angry face)
    {   // the visibility sets (VisibilityModule::set_int64: Samus's Morph Ball; claim ult.model.visibility-sets): the picked option's nodes show, the set's other options' hide
        static u64 on[ULT_VIS_NODES], off[ULT_VIS_NODES];
        u32 non = 0, noff = 0;
        for (u32 k = 0; c && k < c->nvis; k++) {
            const u32 pick = x->vis_sel[k] ? (u32)x->vis_sel[k] - 1 : c->vis_reset[k];
            for (u32 o = 0; o < c->vis_nopt[k]; o++)
                for (u32 q = 0; q < c->vis_n[k][o]; q++) {
                    const u64 h = c->vis_node[c->vis_first[k][o] + q];
                    if (o == pick) { if (non < ULT_VIS_NODES) on[non++] = h; }
                    else if (noff < ULT_VIS_NODES) off[noff++] = h;
                }
        }
        ult_fighter_model_vis_sets(on, non, off, noff);
        // the options a script picked (not the set's default): over the motion's tracks too (claim ult.model.visibility-picks-over)
        static u64 ton[ULT_VIS_NODES], toff[ULT_VIS_NODES];
        u32 tnon = 0, tnoff = 0;
        // PT1221 (claim ult.tantan.arm-swap-vis): Min Min's right arm sets (punch_r, punch3_ring) are the arm's kind and stand over the motion's tracks whichever option they hold,
        // their reset option too: her tracks key the Ram Ram fist (punchR1) on, so the Megawatt (punch_r_2, the set's reset) drew under it, the Ram Ram's green over the game's
        // yellow dome (sp_tantan_w48c_side1 500). SM_ULT_TANTAN_ARMUNDER=1: as before.
        static int tarm = -1;
        static u64 hpr, hring;
        if (tarm < 0) tarm = getenv("SM_ULT_TANTAN_ARMUNDER") ? 0 : 1, hpr = ult_hash40("punch_r"), hring = ult_hash40("punch3_ring");
        const bool tantan = tarm && c && c->base.name && !strcmp(c->base.name, "tantan");
        for (u32 k = 0; c && k < c->nvis; k++) {
            const bool arm_over = tantan && (c->vis_set[k] == hpr || c->vis_set[k] == hring);
            if (!arm_over && (!x->vis_sel[k] || (u32)x->vis_sel[k] - 1 == c->vis_reset[k])) {
                // Duck Hunt's 'body' set: its reset option's node ('wing', the duck's raised wings) shows over the tracks (claim ult.model.visibility-reset-over). The up
                // special's animation keys 'wing' off and 'toji' (the folded wings) on in every frame and its scripts pick nothing, yet the game raises the wings
                // (sp_duckhunt_uphit 350 / 352). Only this set is known: the rule for the other fighters' reset options (Mr. Game & Watch's props stay the tracks') is
                // not read, so it is not applied to them. SM_ULT_NORESETOVER=1 off
                static int ro = -1;
                static u64 hduck;
                if (ro < 0) ro = getenv("SM_ULT_NORESETOVER") ? 0 : 1, hduck = ult_hash40("body");
                const u32 r = c->vis_reset[k];
                if (!ro || c->vis_set[k] != hduck || !c->base.name || strcmp(c->base.name, "duckhunt")) continue;
                for (u32 q = 0; ro && r < c->vis_nopt[k] && q < c->vis_n[k][r]; q++)
                    if (tnon < ULT_VIS_NODES) ton[tnon++] = c->vis_node[c->vis_first[k][r] + q];
                continue;
            }
            const u32 pick = x->vis_sel[k] ? (u32)x->vis_sel[k] - 1 : c->vis_reset[k];
            for (u32 o = 0; o < c->vis_nopt[k]; o++)
                for (u32 q = 0; q < c->vis_n[k][o]; q++) {
                    const u64 h = c->vis_node[c->vis_first[k][o] + q];
                    if (o == pick) { if (tnon < ULT_VIS_NODES) ton[tnon++] = h; }
                    else if (tnoff < ULT_VIS_NODES) toff[tnoff++] = h;
                }
        }
        // Yoshi's shield egg (claim ult.yoshi.guard-egg): the guard motion's track shows TamagoM, but the body stayed drawn round it. The game (Eden shots of a
        // held shield) shows the egg alone from GUARD's first frame (GUARD_ON is his crouch, no egg, no bubble): the body set's body_egg option (the egg alone,
        // param_visibility_data_body) through GUARD and GUARD_DAMAGE (whose motion has no clip). The native events of lua2cpp_yoshi's guard statuses
        // (0x2d9c13b541 at GUARD_ON init, 0x2dd241385f at the exits) are not read. SM_ULT_NOGUARDEGG=1 off.
        static u64 hbody, hegg;
        if (!hbody) hbody = ult_hash40("body"), hegg = ult_hash40("body_egg");
        const bool egg = c && c->base.name && !strcmp(c->base.name, "yoshi") && (x->status == UST_GUARD || x->status == UST_GUARD_DAMAGE) &&
                         !getenv("SM_ULT_NOGUARDEGG");
        for (u32 k = 0; egg && k < c->nvis; k++) {
            if (c->vis_set[k] != hbody) continue;
            for (u32 o = 0; o < c->vis_nopt[k]; o++)
                for (u32 q = 0; q < c->vis_n[k][o]; q++) {
                    const u64 h = c->vis_node[c->vis_first[k][o] + q];
                    if (c->vis_opt[k][o] == hegg) { if (tnon < ULT_VIS_NODES) ton[tnon++] = h; }
                    else if (tnoff < ULT_VIS_NODES) toff[tnoff++] = h;
                }
        }
        ult_fighter_model_vis_picks(ton, tnon, toff, tnoff);
    }
    // Inkling's squid form (ult_wmodel_inkling_squid; claim ult.inkling.squid-form): the squid model in her model space (at her Trans, its motion of her motion's
    // kind at her frame) over its window, her body hidden over its own. SM_ULT_NOSQUID=1 turns it off.
    const bool squid_body_hidden = c && c->base.name && !strcmp(c->base.name, "inkling") && ult_draw_squid(m, e, fe, world, costume, v);
    if (squid_body_hidden) {
    } else if (ult_yoshi_egg_roll(w, e)) ult_draw_meshes(m, fe, world, "TamagoM", false, v);   // (Yoshi's Egg Roll: the shell alone; claim ult.yoshi.egg-roll-model)
    else if (!(kirby && ult_draw_kirby_hat_ex(m, w, e, fe, world, costume, v, false))) {
        ult_fighter_overlay(m, w, i);   // its colour blend and the ink on it (the effect scripts' FLASH / BURN_COLOR: ult_vfx.c uv_overlay, PB-MISS-AUDIT)
        if (cargo_flash) mesh_set_overlay(&cargo_o);   // (the cargo hold's pulse over it)
        suit_ctx_begin(w, i);   // (the suits: suitdraw.h)
        ult_draw_posed(m, fe, world, x->motion, x->frame, (f32)w->tick, v);
        suit_ctx_end();
        ult_draw_illusion(m, w, i, fe, world, v);
    }
    s_ult_face = 0;
    ult_fighter_model_vis_sets(NULL, 0, NULL, 0);
    ult_fighter_model_vis_picks(NULL, 0, NULL, 0);
    if (cargo_flash) mesh_set_overlay(NULL);
    if (c && c->base.name && !strcmp(c->base.name, "pickel")) ult_draw_pickel_held(m, w, e, fe, world, costume, v);
    if (kirby) ult_draw_kirby_hat(m, w, e, fe, world, costume, v);
    if (c && c->base.name) ult_draw_held_wmodel(m, w, e, c->base.name, fe, world, costume, v);
    if (c && c->base.name) ult_draw_worn_wmodel(m, w, e, c->base.name, fe, world, costume, v);
    if (c && c->base.name) ult_draw_gbeam(m, w, e, c->base.name, fe, world, costume, v);
    if (c && c->base.name) ult_draw_hookshot(m, w, e, c->base.name, fe, world, costume, v);
    if (c && c->base.name) ult_draw_plunger(m, w, e, c->base.name, fe, world, costume, v);
    if (c && c->base.name) ult_draw_follow_wmodel(m, w, e, c->base.name, fe, world, costume, v);
    if (c && c->base.name) ult_draw_script_wmodel(m, w, e, c->base.name, fe, world, costume, v);
    if (c && c->base.name) ult_draw_tether_whip(m, w, e, c->base.name, fe, world, costume, v);
    if (c && c->base.name) ult_draw_gw_fire(m, w, e, c->base.name, fe, world, costume, v);
    if (c && c->base.name) ult_draw_murabito_helmet(m, w, e, c->base.name, fe, world, costume, v);
}

// Ultimate fighters of a World (any entity of the Ultimate module), costumes from the descriptor.
// The stage's light whose probes the fighters are lit from (set by models_draw_world_ult; NULL: one ambient for all).
static const UltStageLight *s_ult_probe_light;
static f32 ult_amb_gain(void);

// The probe set the fighters' ambient is read from this frame (the world's in force; NULL: the stage's own, ult_stage_light_view).
static const u8 *s_ult_probe_data;
static u32 s_ult_probe_n;
static bool ult_game_light(void);
static void ult_sh_game(const f32 raw[3][4], f32 out[3][4]);

// A fighter's own ambient (research/ultimate/graphics.md): the probes sampled where it stands, not once per stage. The game's scene
// buffer holds a different set per fighter (Dream Land, tick 400: Pikachu's red constant 0.873, Cloud's 0.738; claim ult.shader.fighter-light),
// so with the game's light units (ult_game_light) it is on. With the old calibrated gains it stays off unless $SM_ULT_PROBES=1 (it made the
// fighters darker: the y term's sign was flipped). $SM_ULT_PROBES=0 turns it off. Presentation only.
// The height the game samples a fighter's probes at (claim ult.shader.fighter-sh-point): its scene buffer's set (c11[76..87]) matches the
// probes, in x and y alone, 4.75 above Pikachu's feet and 11.0 above Cloud's on Dream Land (the same points fit Final Destination and
// Battlefield once the stage's own term below is taken out; the old point, the first hurtbox's bone, was Pikachu's hip at 2.9 and Cloud's bust at
// 12.1): both about 2 above the hip joint (Pikachu's at 2.9, Cloud's at 8.8 in our idle
// pose). The rule behind it is not read, the offset is a fit ($SM_ULT_PROBEHIP). -1e9: no hip joint (the first hurtbox's bone is used).
static f32 ult_probe_height(const World *w, const Entity *e)
{
    static f32 k = -1.0e9F;
    if (k < -1.0e8F) k = getenv("SM_ULT_PROBEHIP") ? (f32)atof(getenv("SM_ULT_PROBEHIP")) : 2.0F;
    const UltChar *c = ult_char(w, e);
    if (!c || !c->bone_hash) return -1.0e9F;
    static Mat43 pose[SM_MAX_BONES];
    const u32 n = ult_pose_world(w, e, pose);
    for (u32 b = 0; b < n && b < c->skel.njoints; b++)
        if (c->bone_hash[b] == 0x35dbfe258ull) return pose[b].m[3][1] + k;   // hash40("hip")
    return -1.0e9F;
}

// The stage's own term in every fighter's ambient set (claim ult.shader.fighter-sh-stage): the game's set is the probes at the fighter plus one
// constant (x, y, z, constant) per channel, the same for both fighters of a stage (the residual after it is under 0.005 on Dream Land and
// Final Destination). It has the shape of one more light (a direction and a colour, the constant about the linear term's length): toward the
// camera and white on Dream Land and Final Destination, red from the upper right on Battlefield. Where it comes from is not read, so these are
// the measured values (Eden's draw log, tick 400; PB-OPEN-G) and stages not listed get none (divergence ult.gfx.fighter-sh-z).
// `world` is the world preset it was measured in (-1: a stage without worlds).
typedef struct FighterShAdd { const char *stage; s32 world; f32 sh[3][4]; } FighterShAdd;
static const FighterShAdd kFighterShAdd[] = {
    { "dreamland", -1, { { 0.0F, 0.0F, 0.098F, 0.102F }, { 0.0F, 0.0F, 0.098F, 0.102F }, { 0.0F, 0.0F, 0.098F, 0.102F } } },
    { "fd", 0, { { 0.0F, -0.049F, 0.188F, 0.200F }, { 0.0F, -0.049F, 0.188F, 0.200F }, { 0.0F, -0.049F, 0.188F, 0.200F } } },
    // (Battlefield's, measured the same way, is red from the upper right: r (0.075, 0.110, 0.077, 0.184), g (0.027, 0.043, 0.029, 0.068), b (0.018,
    // 0.029, 0.019, 0.044). Our Battlefield fighters are already brighter than the game's without it (Pikachu 189 against 176 in red), so with it
    // they drift further (196): another gap of that stage's light comes first, and the term is left out there.)
};
static const f32 (*s_ult_sh_add)[4];   // this frame's (ult_stage_light_view), NULL: none

static bool ult_probe_view(const World *w, const Entity *e, const MeshView *v, MeshView *out)
{
    static int on = -1;
    static f32 dy = -1.0e9F;
    if (on < 0) on = getenv("SM_ULT_PROBES") ? atoi(getenv("SM_ULT_PROBES")) != 0 : ult_game_light();
    if (dy < -1.0e8F) dy = 0.0F;
    const UltStageLight *L = s_ult_probe_light;
    f32 sh[3][4];
    if (!on || !L || v->amb_mode != 2) return false;
    const bool game = v->game_light;
    const f32 jy = game ? ult_probe_height(w, e) : -1.0e9F;
    const f32 hy = jy > -1.0e8F ? jy : e->hit.body.nhurt ? e->hit.hurt[0].pos.y : e->posture.pos.y + e->coll.diamond.side_y;
    const f32 x = e->posture.pos.x, y = game ? hy + dy : e->posture.pos.y + L->probe_dy;
    if (!(s_ult_probe_data ? ult_shpc_sample(s_ult_probe_data, s_ult_probe_n, x, y, sh) : ult_stage_light_sh_at(L, x, y, sh))) return false;
    *out = *v;
    const f32 k = game ? 1.0F : ult_amb_gain();
    if (game) ult_sh_game(sh, sh);
    if (game && s_ult_sh_add)
        for (int c = 0; c < 3; c++)
            for (int j = 0; j < 4; j++) sh[c][j] += s_ult_sh_add[c][j];
    const GameLookG *G = &game_look_current()->g[(s32)SM_GAME_ULTIMATE - 1];
    for (int c = 0; c < 3; c++) {
        const f32 a = G->set ? G->ambient * G->ambient_color[c] : 1.0F;
        for (int j = 0; j < 4; j++) out->sh[c][j] = sh[c][j] * k * a;
    }
    if (getenv("SM_ULT_LIGHTLOG"))   // debugging: compare the game's c11[76..87] per fighter
        fprintf(stderr, "FPROBE x %.2f y %.2f sh r %.3f %.3f %.3f %.3f g %.3f %.3f %.3f %.3f b %.3f %.3f %.3f %.3f\n", x, y, out->sh[0][0], out->sh[0][1],
                out->sh[0][2], out->sh[0][3], out->sh[1][0], out->sh[1][1], out->sh[1][2], out->sh[1][3], out->sh[2][0], out->sh[2][1], out->sh[2][2], out->sh[2][3]);
    return true;
}

// The effects' hook for a motion-follow article's joints (ult_vfx_set_art_joint_fn; claim ult.vfx.follow-article-scripts): the article (Simon's whip) posed by its
// motion of the owner's motion kind at the owner's frame, at the owner's Trans joint, as ult_draw_follow_wmodel draws it. One pose per entity and tick is kept.
static Models *s_artj_models;
static s32 article_motion(UltFighterEntry *ae, u64 kind);
static s32 model_bone(const UltModel *um, const char *name);
static bool ult_art_joint_hook(const World *w, const Entity *e, const char *art, u64 joint, Mat43 *out)
{
    static struct { const World *w; u32 tick; s32 ent, motion; f32 frame; const char *art; u32 nb; RmMtx34 world[64]; u64 hash[64]; } c0;
    Models *m = s_artj_models;
    const UltChar *c = ult_char(w, e);
    if (!m || !c || !c->base.name) return false;
    const UltExt *x = ult_cext(e);
    const s32 ei = (s32)(e - w->entities);
    UltWmodelHeld hh[2], *held = NULL;   // (PB-E6-INK: a held article's joints, posed as ult_draw_held_wmodel draws it: claim ult.vfx.held-article-scripts)
    const u32 nh = ult_wmodel_held(c->base.name, x->status, hh);
    for (u32 q = 0; q < nh && !held; q++)
        if (!strcmp(hh[q].article, art) && (!hh[q].model_space || getenv("SM_ULT_HELDHAND"))) held = &hh[q];   // (a model-space one: the follow rule below)
    if (held && (c0.w != w || c0.tick != w->tick || c0.ent != ei || c0.motion != x->motion || c0.frame != x->frame || c0.art != art)) {
        c0.w = w, c0.tick = w->tick, c0.ent = ei, c0.motion = x->motion, c0.frame = x->frame, c0.art = art, c0.nb = 0;
        if (x->motion < 0 || (u32)x->motion >= c->nmotions) return false;
        char name[64];
        snprintf(name, sizeof name, "%s/%s", c->base.name, art);
        UltFighterEntry *ae = ult_entry_at(m, name, 0, true);
        const s16 hb = ult_bone_find(c, ult_hash40(held->hand));
        const s32 at = ae ? model_bone(&ae->m.m, held->attach) : -1;
        static Mat43 cur[SM_MAX_BONES];
        static RmMtx34 aw[1024], rest[1024];
        const u32 n = hb >= 0 ? ult_pose_world_attach(w, e, cur) : 0;
        if (!ae || at < 0 || !n || (u32)hb >= n || ae->m.m.nbones > 64) return false;
        s32 mi = -1;
        const u64 ok = c->motions[x->motion].kind, gk = ult_wmodel_ground_kind(ok);
        for (u32 k = 0; k < ae->m.nmotions && mi < 0; k++)
            if (ult_fighter_model_motion_kind(&ae->m, (s32)k) == ok) mi = (s32)k;
        for (u32 k = 0; k < ae->m.nmotions && mi < 0 && gk != ok; k++)
            if (ult_fighter_model_motion_kind(&ae->m, (s32)k) == gk) mi = (s32)k;
        if (mi < 0 || !ult_fighter_demo_pose(&ae->m, mi, x->frame, 0.0F, aw)) return false;
        if (held->link_rest) ult_model_rest_world(&ae->m.m, rest);
        const RmMtx34 ig = mtx34_inverse(held->link_rest ? &rest[at] : &aw[at]);
        RmMtx34 t;
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 4; k++) t.m[r][k] = cur[hb].m[k][r];
        const RmMtx34 base = mtx34_mul(&t, &ig);
        for (u32 b = 0; b < ae->m.m.nbones; b++) c0.world[b] = mtx34_mul(&base, &aw[b]), c0.hash[b] = ae->m.m.bone[b].hash;
        c0.nb = ae->m.m.nbones;
    } else if (!held && (c0.w != w || c0.tick != w->tick || c0.ent != ei || c0.motion != x->motion || c0.frame != x->frame || c0.art != art)) {
        c0.w = w, c0.tick = w->tick, c0.ent = ei, c0.motion = x->motion, c0.frame = x->frame, c0.art = art, c0.nb = 0;
        if (x->motion < 0 || (u32)x->motion >= c->nmotions) return false;
        char name[64];
        snprintf(name, sizeof name, "%s/%s", c->base.name, art);
        UltFighterEntry *ae = ult_entry_at(m, name, 0, true);
        const s32 mi = ae ? article_motion(ae, c->motions[x->motion].kind) : -1;
        const s16 tb = ult_bone_find(c, ult_hash40("trans"));
        static Mat43 cur[SM_MAX_BONES];
        static RmMtx34 aw[1024];
        const u32 n = tb >= 0 ? ult_pose_world_attach(w, e, cur) : 0;
        if (mi < 0 || !n || (u32)tb >= n || ae->m.m.nbones > 64 || !ult_fighter_demo_pose(&ae->m, mi, x->frame, 0.0F, aw)) return false;
        RmMtx34 t;
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 4; k++) t.m[r][k] = cur[tb].m[k][r];
        for (u32 b = 0; b < ae->m.m.nbones; b++) c0.world[b] = mtx34_mul(&t, &aw[b]), c0.hash[b] = ae->m.m.bone[b].hash;
        c0.nb = ae->m.m.nbones;
    }
    for (u32 b = 0; b < c0.nb; b++)
        if (c0.hash[b] == joint) {
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 4; k++) out->m[k][r] = c0.world[b].m[r][k];
            return true;
        }
    return false;
}

static void ult_draw_fighters(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    s_artj_models = m;
    s_ult_desc = d;
    ult_vfx_set_art_joint_fn(ult_art_joint_hook);
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 port = e->fighter.port;
        if (e->kind != SM_KIND_FIGHTER || e->game != SM_GAME_ULTIMATE || !split_draws(w, e)) continue;
        s32 costume = body_costume(d, w, e);
        theme_gate(m, d, port);
        MeshView pv, shv;
        ult_draw_entity(m, w, prev, alpha, i, costume, trailer_shade_view(w, e, alpha, ult_probe_view(w, e, v, &pv) ? &pv : v, &shv));
    }
    m->theme_draw = true;
}

// The Belay's rope between the climbers (see ult_rope_note): while a climber is in SPECIAL_HI_JUMP_PRE (483), SPECIAL_HI_JUMP (486) or SPECIAL_HI_CLIFF_COMP (489),
// from that climber's hand to the other's. Presentation only: reads the World and the hands this frame's fighter draws noted.
#define ULT_ROPE_HAND 1       // the thrower's end: HaveR (0 HaveL, 1 HaveR, 2 Hip)
#define ULT_ROPE_PARTNER 2    // the partner's end: her Hip (the frames: the rope ends at Nana's waist)
static void ult_draw_ropes(Models *m, const World *w, const MatchDesc *d, const MeshView *v)
{
    static RmMtx34 world[64];
    for (s32 i = 0; i < w->nentities && i < SM_MAX_ENTITIES; i++) {
        const Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_FIGHTER || e->game != SM_GAME_ULTIMATE || !split_draws(w, e)) continue;
        const UltChar *c = ult_char(w, e);
        if (!c || !c->base.name || (strcmp(c->base.name, "popo") && strcmp(c->base.name, "nana"))) continue;
        const s32 st = ult_cext(e)->status;
        if (st != 483 && st != 486 && st != 489) continue;
        s32 o = -1;
        for (s32 k = 0; k < w->nentities && k < SM_MAX_ENTITIES && o < 0; k++) {
            const Entity *f = &w->entities[k];
            const UltChar *fc = k != i && f->kind == SM_KIND_FIGHTER && f->game == SM_GAME_ULTIMATE && f->fighter.port == e->fighter.port ? ult_char(w, f) : NULL;
            if (fc && fc->base.name && (!strcmp(fc->base.name, "popo") || !strcmp(fc->base.name, "nana"))) o = k;
        }
        if (o < 0 || !s_rope_note[i].ok || !s_rope_note[o].ok || s_rope_note[i].stamp != w->tick + 1 || s_rope_note[o].stamp != w->tick + 1) continue;
        CostumeRef r;
        s32 costume = d && e->fighter.port >= 0 && e->fighter.port < SESSION_MAX_PLAYERS ? d->slot[e->fighter.port].costume : 0;
        s32 slot = costume_ref(m, MGAME_ULTIMATE, c->base.kind, costume, &r) && r.slot < ULT_COSTUMES ? r.slot : 0;
        UltFighterEntry *fe = ult_entry_at(m, "popo/rubber", slot, true);
        if (!fe && slot) fe = ult_entry_at(m, "popo/rubber", 0, true);
        if (!fe || fe->m.m.nbones < 14 || fe->m.m.nbones > 64) continue;
        const Vec3 a = s_rope_note[i].p[ULT_ROPE_HAND];
        Vec3 b = s_rope_note[o].p[ULT_ROPE_PARTNER];
        // the rope is let go once the thrower has risen past the partner (the article's LOOSE state; SPECIAL_HI_CLIFF_COMP changes it to LOOSE too): it hangs
        // straight down from the hand at its rest length (the Switch's frames of sp_popo_art 814 .. 830: a short line under Popo's hand)
        if (st == 489 || a.y > b.y + 4.0F) b = (Vec3){ a.x, a.y - 11.0F, a.z };
        f32 dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z, dist = sqrtf(dx * dx + dy * dy + dz * dz);
        // taut while the ends are farther apart than its rest length (11), else it sags (the frames show a straight line in the throw; the sag is a guess)
        f32 sag = dist < 11.0F ? 0.5F * (11.0F - dist) : 0.0F;
        Vec3 cpt = { 0.5F * (a.x + b.x), 0.5F * (a.y + b.y) - sag, 0.5F * (a.z + b.z) };
        Vec3 p[12];
        for (int k = 0; k < 12; k++) {
            f32 t = (f32)k / 11.0F, u = 1.0F - t;
            p[k] = (Vec3){ u * u * a.x + 2 * u * t * cpt.x + t * t * b.x, u * u * a.y + 2 * u * t * cpt.y + t * t * b.y, u * u * a.z + 2 * u * t * cpt.z + t * t * b.z };
        }
        for (int k = 0; k < 12; k++) {
            const Vec3 q0 = p[k < 11 ? k : 10], q1 = p[k < 11 ? k + 1 : 11];
            Vec3 x = { q1.x - q0.x, q1.y - q0.y, q1.z - q0.z };   // (the joint's x along the chain, its length the segment's: the rest segment is 1)
            f32 l = sqrtf(x.x * x.x + x.y * x.y + x.z * x.z);
            if (l < 1e-4F) x = (Vec3){ 1e-4F, 0.0F, 0.0F }, l = 1e-4F;
            Vec3 n = { x.x / l, x.y / l, x.z / l };
            // (y across the chain in the screen's plane: world z cross the chain; z the rest)
            Vec3 y = { -n.y, n.x, 0.0F };
            f32 yl = sqrtf(y.x * y.x + y.y * y.y);
            if (yl < 1e-4F) y = (Vec3){ 0.0F, 1.0F, 0.0F }, yl = 1.0F;
            y.x /= yl, y.y /= yl;
            Vec3 z = { n.y * y.z - n.z * y.y, n.z * y.x - n.x * y.z, n.x * y.y - n.y * y.x };
            RmMtx34 *mt = &world[2 + k];
            const Vec3 axes[3] = { x, y, z };
            for (int col = 0; col < 3; col++) {
                mt->m[0][col] = axes[col].x;
                mt->m[1][col] = axes[col].y;
                mt->m[2][col] = axes[col].z;
            }
            mt->m[0][3] = p[k].x, mt->m[1][3] = p[k].y, mt->m[2][3] = p[k].z;
        }
        world[0] = world[1] = world[2];   // (Root and Have at the hand)
        theme_gate(m, d, e->fighter.port);
        ult_draw_posed(m, fe, world, -1, 0.0F, 0.0F, v);
    }
    m->theme_draw = true;
}

// --- Steve's things (ult_ft_pickel.c, ult_pickel_obj.c) ----------------------------------------------------------
// The game's own models (tier 4: the archive's folders, their mesh objects' names; claim ult.model.pickel-props):
// fighter/pickel/model/<article>/c0N for the weapons (trolley, forge, melt), the tools in his hand (sword / axe /
// pick / shovel: one mesh per material, "<tool><material>"), the fishing rod ("fishrod") through a grab, the elytra
// (wing) while he glides, the crafting table ("table"), the pressure plate, the redstone ("stone") between the plate
// and its TNT; item/pickelbomb and item/pickelobject for the TNT and the blocks (a block's mesh by its material and
// its wear, "<material>_<00..10>"). The down tilt's fire is an effect only (its weapon has no model folder).
// Where an article sits on him (its joint, offset and turn) isn't read: the hand's joint (HaveR); the elytra's model is
// in his model's space, carried by his chest (Bust).

static const char *const kPkTool[4] = { "sword", "axe", "pick", "shovel" };
static const char *const kPkMat[7] = { NULL, "wood", "stone", "iron", "gold", NULL, "diamond" };
static const char *const kPkBlock[4] = { "cray", "wood", "stone", "iron" };   // (dirt: the soil kind's mesh)

// The mesh objects whose visibility key is `key` (or starts with it) at `world`.
static void ult_draw_meshes(Models *m, UltFighterEntry *fe, const RmMtx34 *world, const char *key, bool prefix, const MeshView *v)
{
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    u32 ns = fe->m.m.skin.nslots, n = 0;
    if (ns > RM_MAX_BONES || fe->m.m.nmesh > 1024 || !fe->m.m.nbones) return;
    size_t kl = strlen(key);
    for (u32 i = 0; i < fe->m.m.nmesh; i++) {
        const UltModelMesh *me = &fe->m.m.mesh[i];
        if (me->part < 0 || (prefix ? strncmp(me->vis, key, kl) != 0 : strcmp(me->vis, key) != 0)) continue;
        parts[n++] = (u32)me->part;
    }
    if (!n) return;
    ult_model_palette(&fe->m.m, ult_billboarded(&fe->m.m, world, v), pal);
    const RmMtx34 *r = &world[0];
    f32 det = r->m[0][0] * (r->m[1][1] * r->m[2][2] - r->m[1][2] * r->m[2][1]) -
              r->m[0][1] * (r->m[1][0] * r->m[2][2] - r->m[1][2] * r->m[2][0]) +
              r->m[0][2] * (r->m[1][0] * r->m[2][1] - r->m[1][1] * r->m[2][0]);
    MeshView mv = *v;
    mv.mirror = det < 0.0F;
    mesh_draw(fe->gpu, parts, n, pal, ns, &mv);
    m->stats.draws++;
}

// A model at rest placed by `root` (scaled by `scale`): its meshes named `key` (prefix: starting with it), or what it
// shows by default (key NULL).
enum { PKD_FLOOR = 1, PKD_CENTER = 2 };   // ult_draw_rest: the model's lowest point on the root / its middle (z) at it
static s32 s_pk_attach = -1;   // ult_draw_rest: the root is where this bone of the model (as the motion poses it) goes (a held weapon's grip on the hand)
static bool s_pk_attach_rest;   // ult_draw_rest: s_pk_attach at its rest place instead (UltWmodelWorn.rest; claim ult.model.link-turn)
static bool s_pk_attach_auto;   // ult_draw_rest: take the joint's rest turn off only when the article's motion turns that joint (ult_attach_turns; claim ult.model.link-static-turn)
static bool s_pk_attach_place;  // ult_draw_rest: with s_pk_attach_rest, only that rest place is taken off, not its rest turn (UltWmodelWorn.place_only)
static s32 s_pk_motion = -1;   // ult_draw_rest: the model posed by its motion list's s_pk_motion at s_pk_frame (-1: at rest)
static f32 s_pk_frame;
static s32 s_pk_grab = -1;   // ult_draw_rest: keep this bone's final world matrix in s_pk_grabbed
static RmMtx34 s_pk_grabbed;
// Isabelle's fishing line (PB-W-U-ROPE, claim ult.shizue.rod-line): with s_rope_on, ult_draw_rest lays the rod model's line joints rod05 .. rod54 and the float rod55
// out from the tip to s_rope_hook (the sim's float place, ult_rod_hook_place) instead of the clip's short hanging line. The game runs them as its secondary physics
// chain (50 links of joint_length 2, the float at the end); its integrator is not read, so the line is a curve that sags by the slack, the float at the end and the
// links at their length from it along the curve (the links not paid out stay at the tip). Each joint keeps the clip's turn. Presentation only.
static bool s_rope_on;
static Vec3 s_rope_hook;
static f32 s_rope_slack, s_rope_lead;

static void ult_rodline_lay(const UltModel *um, RmMtx34 *world)
{
    s32 jb[51];
    for (s32 i = 0; i < 51; i++) {
        char nm[8];
        snprintf(nm, sizeof nm, "rod%02d", i + 5);
        const u64 h = ult_h40(nm);
        jb[i] = -1;
        for (u32 b = 0; b < um->nbones; b++)
            if (um->bone[b].hash == h) jb[i] = (s32)b;
        if (jb[i] < 0) return;
    }
    const Vec3 t = v3(world[jb[0]].m[0][3], world[jb[0]].m[1][3], world[jb[0]].m[2][3]);
    const Vec3 h = s_rope_hook;   // (the float at the sim's depth, 0: the tip is off it by the hand's)
    const f32 dx = h.x - t.x, dy = h.y - t.y, d = sqrtf(dx * dx + dy * dy);
    const f32 sag = d * sqrtf(3.0F * (s_rope_slack > 0.0F ? s_rope_slack : 0.0F) / 8.0F);   // (a parabola's length is d + 8 sag^2 / (3 d))
    enum { NS = 64 };
    Vec3 p[NS + 1];
    f32 arc[NS + 1];
    for (s32 i = 0; i <= NS; i++) {   // (from the float back to the tip)
        const f32 u = 1.0F - (f32)i / NS;
        p[i] = v3(t.x + u * dx, t.y + u * dy - sag * 4.0F * u * (1.0F - u), t.z + u * (h.z - t.z));
        arc[i] = i ? arc[i - 1] + sqrtf((p[i].x - p[i - 1].x) * (p[i].x - p[i - 1].x) + (p[i].y - p[i - 1].y) * (p[i].y - p[i - 1].y)) : 0.0F;
    }
    const f32 link = arc[NS] > 100.0F ? arc[NS] / 50.0F : 2.0F;   // (physics_data_fishingrod: 50 links of 2; a longer span stretches them)
    for (s32 k = 0; k <= 50; k++) {   // k links from the float (k 0 the float, rod55)
        const f32 s = link * (f32)k;
        Vec3 q = t;
        for (s32 i = 1; i <= NS; i++)
            if (arc[i] >= s) {
                const f32 f = arc[i] > arc[i - 1] ? (s - arc[i - 1]) / (arc[i] - arc[i - 1]) : 0.0F;
                q = v3(p[i - 1].x + (p[i].x - p[i - 1].x) * f, p[i - 1].y + (p[i].y - p[i - 1].y) * f, p[i - 1].z + (p[i].z - p[i - 1].z) * f);
                break;
            }
        RmMtx34 *mw = &world[jb[50 - k]];
        if (k == 0) {   // (the float's own joints (float1) hang under rod55: they go with it)
            const f32 ddx = q.x - mw->m[0][3], ddy = q.y - mw->m[1][3], ddz = q.z - mw->m[2][3];
            for (u32 b = 0; b < um->nbones; b++)
                for (s32 p = um->bone[b].parent, n = 0; p >= 0 && n < 64; p = um->bone[p].parent, n++)
                    if (p == jb[50]) {
                        world[b].m[0][3] += ddx, world[b].m[1][3] += ddy, world[b].m[2][3] += ddz;
                        break;
                    }
        }
        mw->m[0][3] = q.x, mw->m[1][3] = q.y, mw->m[2][3] = q.z;
    }
    // the float's turn: the clip hangs it; flying, it lies along the line's last link, the hook ahead and turned shoot_float_angle (-20) under the line (Eden frames of
    // sp_shizue_rod_far 362 .. 372)
    s32 fl = -1;
    for (u32 b = 0; b < um->nbones; b++)
        if (um->bone[b].parent == jb[50]) fl = (s32)b;
    if (fl < 0 || s_rope_lead <= 0.0F) return;
    const RmMtx34 *f0 = &world[jb[50]];
    const f32 ax = world[fl].m[0][3] - f0->m[0][3], ay = world[fl].m[1][3] - f0->m[1][3];
    const f32 lx = f0->m[0][3] - world[jb[49]].m[0][3], ly = f0->m[1][3] - world[jb[49]].m[1][3];
    if (ax * ax + ay * ay < 1e-8F || lx * lx + ly * ly < 1e-8F) return;
    const f32 lean = (lx < 0.0F ? -1.0F : 1.0F) * 20.0F * 3.14159265F / 180.0F;   // (under the line, whichever way it runs)
    const f32 back = 3.14159265F;   // (the clip's rod55 -> float1 runs from the hook end to the float's tail: the tail faces back up the line)
    f32 da = (atan2f(ly, lx) + back + lean) - atan2f(ay, ax);
    while (da > 3.14159265F) da -= 6.2831853F;
    while (da < -3.14159265F) da += 6.2831853F;
    da *= s_rope_lead;
    const f32 c = cosf(da), sn = sinf(da), px = f0->m[0][3], py = f0->m[1][3];
    for (u32 b = 0; b < um->nbones; b++) {
        bool sub = (s32)b == jb[50];
        for (s32 p = um->bone[b].parent, n = 0; !sub && p >= 0 && n < 64; p = um->bone[p].parent, n++) sub = p == jb[50];
        if (!sub) continue;
        RmMtx34 *mw = &world[b];
        for (int col = 0; col < 3; col++) {
            const f32 x = mw->m[0][col], y = mw->m[1][col];
            mw->m[0][col] = c * x - sn * y, mw->m[1][col] = sn * x + c * y;
        }
        const f32 x = mw->m[0][3] - px, y = mw->m[1][3] - py;
        mw->m[0][3] = px + c * x - sn * y, mw->m[1][3] = py + sn * x + c * y;
    }
}

// Whether the article's motion `mi` turns its link joint `at` away from the model's rest: sampled at the first, middle and last frame (the model's
// own rotation of the joint's basis is not a turn). A held weapon whose motion never turns its Have (Fox's, Falco's and Wolf's blaster) hangs on the
// hand with the hand's own orientation, the rest basis of the joint left out; one that does turn it (Link's bow, Inkling's brush) is placed by the
// whole joint, the motion carrying the turn. Claim ult.model.link-static-turn. Remembered per model and motion.
static bool ult_attach_turns(UltFighterEntry *fe, s32 mi, s32 at)
{
    typedef struct { const UltFighterEntry *fe; s32 mi, at; bool turns; } Memo;
    static Memo memo[64];
    static u32 nmemo;
    for (u32 i = 0; i < nmemo; i++)
        if (memo[i].fe == fe && memo[i].mi == mi && memo[i].at == at) return memo[i].turns;
    static RmMtx34 rest[1024], pose[1024];
    bool turns = false;
    ult_model_rest_world(&fe->m.m, rest);
    if (mi >= 0 && (u32)mi < fe->m.nmotions) {
        const f32 len = ult_fighter_motion_length(&fe->m, mi);
        for (int k = 0; k < 3 && !turns; k++)
            if (ult_fighter_demo_pose(&fe->m, mi, k == 0 ? 0.0F : k == 1 ? 0.5F * len : len, 0.0F, pose)) {
                f32 d = 0.0F;
                for (int r = 0; r < 3; r++)
                    for (int c = 0; c < 3; c++) {
                        const f32 e = pose[at].m[r][c] - rest[at].m[r][c];
                        d += e < 0.0F ? -e : e;
                    }
                turns = d > 0.05F;
            }
    }
    if (nmemo < 64) memo[nmemo++] = (Memo){ fe, mi, at, turns };
    return turns;
}

static void ult_draw_rest(Models *m, const char *name, s32 slot, const RmMtx34 *root, f32 scale, const char *key, bool prefix,
                          const MeshView *v, u32 fit)
{
    static RmMtx34 world[1024];
    UltFighterEntry *fe = ult_entry_at(m, name, slot, true);
    if (!fe && slot) fe = ult_entry_at(m, name, 0, true);
    s32 mi = s_pk_motion;
    s_pk_motion = -1;
    if (!fe || !fe->m.m.nbones || fe->m.m.nbones > 1024) return;
    bool posed = false;
    if (mi >= 0 && (u32)mi < fe->m.nmotions && ult_motion_usable(m, fe, mi)) {
        f32 len = ult_fighter_motion_length(&fe->m, mi);
        posed = ult_fighter_demo_pose(&fe->m, mi, s_pk_frame < len ? s_pk_frame : len, 0.0F, world);
    }
    if (!posed) ult_model_rest_world(&fe->m.m, world);
    RmMtx34 r = *root;
    if (s_pk_attach >= 0 && (u32)s_pk_attach < fe->m.m.nbones) {
        static RmMtx34 rest[1024];
        if (s_pk_attach_rest) ult_model_rest_world(&fe->m.m, rest);
        // the joint's place and turn land on the root, its scale stays: Mario's cape's Have joint scales to 0.1 at frame 52 of its motion to put the
        // cape away in his hand (claim ult.mario.cape-stow); the inverse of the whole matrix undid that and threw the cape 14 units off
        RmMtx34 at = s_pk_attach_rest ? rest[s_pk_attach] : world[s_pk_attach];
        if (!getenv("SM_ULT_ATTACH_UNSCALED"))
            for (int c = 0; c < 3; c++) {
                const f32 l = sqrtf(at.m[0][c] * at.m[0][c] + at.m[1][c] * at.m[1][c] + at.m[2][c] * at.m[2][c]);
                if (l > 1e-6F)
                    for (int i = 0; i < 3; i++) at.m[i][c] /= l;
            }
        RmMtx34 ig = mtx34_inverse(&at);
        if (s_pk_attach_auto && !s_pk_attach_place && !ult_attach_turns(fe, mi, s_pk_attach)) s_pk_attach_place = true;   // (the model keeps the owner joint's turn)
        if (s_pk_attach_place) {   // (the root keeps the joint's turn: Diddy's Popgun, claim ult.props.diddy-gun-turn)
            for (int i = 0; i < 3; i++) {
                for (int c = 0; c < 3; c++) ig.m[i][c] = i == c ? 1.0F : 0.0F;
                ig.m[i][3] = -(s_pk_attach_rest ? rest[s_pk_attach] : world[s_pk_attach]).m[i][3];
            }
        }
        r = mtx34_mul(&r, &ig);
    }
    s_pk_attach = -1;
    s_pk_attach_rest = false;
    s_pk_attach_place = false;
    s_pk_attach_auto = false;
    for (int i = 0; i < 3; i++)
        for (int c = 0; c < 3; c++) r.m[i][c] *= scale;
    f32 o[3] = { 0.0F, (fit & PKD_FLOOR) ? -fe->m.m.bmin.y : 0.0F, (fit & PKD_CENTER) ? -0.5F * (fe->m.m.bmin.z + fe->m.m.bmax.z) : 0.0F };
    if (fit & PKD_CENTER) o[0] = -0.5F * (fe->m.m.bmin.x + fe->m.m.bmax.x);
    for (int i = 0; i < 3; i++) r.m[i][3] += r.m[i][0] * o[0] + r.m[i][1] * o[1] + r.m[i][2] * o[2];
    for (u32 b = 0; b < fe->m.m.nbones; b++) world[b] = mtx34_mul(&r, &world[b]);
    if (s_rope_on) {
        if (getenv("SM_ULT_ROPE_DBG"))
            for (u32 b = 0; b < fe->m.m.nbones; b++)
                fprintf(stderr, "rope bone %u %s (%.2f, %.2f, %.2f) sx %.3f\n", b, fe->m.m.bone[b].name, world[b].m[0][3], world[b].m[1][3], world[b].m[2][3], sqrtf(world[b].m[0][0] * world[b].m[0][0] + world[b].m[1][0] * world[b].m[1][0] + world[b].m[2][0] * world[b].m[2][0]));
        ult_rodline_lay(&fe->m.m, world);
    }
    s_rope_on = false;
    if (s_pk_grab >= 0 && (u32)s_pk_grab < fe->m.m.nbones) s_pk_grabbed = world[s_pk_grab];
    s_pk_grab = -1;
    if (key) ult_draw_meshes(m, fe, world, key, prefix, v);
    else if (posed && !getenv("SM_ULT_ARTVIS_REST")) ult_draw_posed(m, fe, world, mi, s_pk_frame, 0.0F, v);   // (the motion's visibility tracks: the whip's second chain)
    else ult_draw_posed(m, fe, world, -1, 0.0F, 0.0F, v);
}

// Zelda's Phantom put together piece by piece (R4-U-FXB, claim ult.zelda.phantom-build-vis). Its build motion has no visibility track: the agent's game_build
// script steps WEAPON_ZELDA_PHANTOM_INSTANCE_WORK_ID_INT_BUILD_NEXT at frames 0, 2, 9, 12, 14, 17, 19, 27, 29, 31, 37, 44, 49 (and 120), and the phantom's status code
// (lua2cpp_zelda zelda_phantom fn_1a3d0, lifted) picks option "build" of the step's visibility set for each (VisibilityModule::set_int64(step, build)); the sets
// (fighter/zelda/param param_visibility_data_phantom, reset "none") show one part each, in this order, and step 07 (the body) also shows the mesh phantom_inner.
// Presentation only: the step is read off the build motion's frame. Before step 07 phantom_inner hides. SM_ULT_PHANTOMWHOLE=1: the whole model as before.
static bool ult_phantom_build_vis(const Entity *e, u64 motion, f32 frame)
{
    static const f32 kAt[13] = { 0, 2, 9, 12, 14, 17, 19, 27, 29, 31, 37, 44, 49 };
    static const char *const kPart[13] = { "phantom_legl", "phantom_legr", "phantom_waist", "phantom_arml", "phantom_armr", "phantom_forearml", "phantom_forearmr",
                                           "phantom_sword", "phantom_shoulderl", "phantom_shoulderr", "phantom_body", "phantom_shield", "phantom_head" };
    static u64 on[14], off[14];
    if (e->art.kind != ULT_WK_ZELDA_PHANTOM || motion != 0x5bda0f2dbULL || getenv("SM_ULT_PHANTOMWHOLE")) return false;   // (hash40 "build")
    u32 non = 0, noff = 0;
    for (u32 k = 0; k < 13; k++) {
        const u64 h = ult_hash40(kPart[k]);
        if (frame >= kAt[k]) on[non++] = h;
        else off[noff++] = h;
    }
    if (frame >= kAt[10]) on[non++] = ult_hash40("phantom_inner");
    else off[noff++] = ult_hash40("phantom_inner");
    ult_fighter_model_vis_picks(on, non, off, noff);
    return true;
}

static RmMtx34 pk_root(f32 x, f32 y, s32 lr)
{
    f32 s = lr < 0 ? -1.0F : 1.0F;
    RmMtx34 r = { { { 0.0F, 0.0F, s, x }, { 0.0F, 1.0F, 0.0F, y }, { -s, 0.0F, 0.0F, 0.0F } } };
    return r;
}

// The model entry name of article folder `art` of fighter `owner` ("link/bow"), or the item's own name when `art` names an item ("item:linkbomb").
static void ult_article_name(char *out, size_t n, const char *owner, const char *art)
{
    if (!strncmp(art, "item:", 5)) snprintf(out, n, "%s", art);
    else snprintf(out, n, "%s/%s", owner, art);
}

static s32 model_bone(const UltModel *um, const char *name)
{
    u64 h = ult_h40(name);
    for (u32 b = 0; b < um->nbones; b++)
        if (um->bone[b].hash == h) return (s32)b;
    return -1;
}

// Kirby's hat (the copy's hat: WEAPON_KIND_KIRBY_HAT, the probe's item 63, a cosmetic the sim does not make; claims ult.kirby.copy-hat, ult.kirby.copy-hat-table): the donor's
// first model of the executable's copy table (ult_kirby_copy_hat: copy_mario_cap, copy_fox_ear, copy_captain_helmet, copy_purin_parts, copy_falco_fitkirby ...). It appears when the
// swallowed fighter has left the star (the trace lists it from that record) and goes with the ability (the down taunt, the hit that knocks it out).
// Placement: each of the hat's joints that names a joint of Kirby's skeleton (Trans, Rot, Hip ... the fitted bodies and the partial skeletons of the ties and capes) is carried by
// that joint's move from its rest (the model is laid out in his model's space); the others hang from their parent at rest, and a root that names none of his (Root, Center, Top,
// Wing) stands at his Body joint, carried by its move from its rest (the hat's own space is that joint's: copy_mario_cap spans y 0.4 .. 7.9 over it; the game's hat item stands
// on that joint, within 0.01 over sp_kirby_copy_samus 470 .. 520; the joint's own frame turns the hats askew). A hat with Kirby's whole skeleton (the
// "_fitkirby" bodies of Falco, Mr. Game & Watch, Wii Fit Trainer, Steve, Kazuya) is a whole body drawn in place of his: the return is true then.
static RmMtx34 s_khat_world[1024];
static bool ult_draw_kirby_hat_ex(Models *m, const World *w, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v, bool draw)
{
    const UltChar *d = ult_kirby_donor(w, e);
    const char *hat = d ? ult_kirby_copy_hat(d->base.name) : NULL;
    if (!hat) return false;
    for (s32 k = 0; k < w->nentities; k++) {   // (the copy star carries the swallowed fighter: no hat yet)
        const Entity *a = &w->entities[k];
        if (a->kind == SM_KIND_ARTICLE && a->game == SM_GAME_ULTIMATE && a->art.kind == ULT_WK_KIRBY_STARMISSILE && world_entity((World *)w, a->art.spawner) == e && ult_cart(a)->pkw[0] == 1 && !ult_cart(a)->ended) return false;
    }
    char name[64];
    snprintf(name, sizeof name, "kirby/%s", hat);
    const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    UltFighterEntry *he = ult_entry_at(m, name, slot, true);
    if (!he && slot) he = ult_entry_at(m, name, 0, true);
    const s32 at_j = model_bone(&fe->m.m, "body");   // (the hat's place: his Body joint, claim ult.kirby.copy-hat-joint)
    if (!he || at_j < 0 || !he->m.m.nbones || he->m.m.nbones > 1024) return false;
    const UltModel *hm = &he->m.m, *km = &fe->m.m;
    u32 named = 0;
    for (u32 b = 0; b < hm->nbones; b++) {
        s32 kb = -1;
        for (u32 j = 0; j < km->nbones && kb < 0; j++)
            if (km->bone[j].hash == hm->bone[b].hash) kb = (s32)j;
        s32 p = hm->bone[b].parent;
        if (kb >= 0) {   // carried by Kirby's joint of that name from its rest
            RmMtx34 inv = mtx34_inverse(&km->bone[kb].bind);
            RmMtx34 mv = mtx34_mul(&world[kb], &inv);
            s_khat_world[b] = mtx34_mul(&mv, &hm->bone[b].bind);
            named++;
        } else if (p >= 0 && (u32)p < b) {   // hangs from its parent at rest
            RmMtx34 pinv = mtx34_inverse(&hm->bone[p].bind);
            RmMtx34 rel = mtx34_mul(&pinv, &hm->bone[b].bind);
            s_khat_world[b] = mtx34_mul(&s_khat_world[p], &rel);
        } else {   // a root of its own: on the Body joint (its move from its rest, at its rest place)
            RmMtx34 inv = mtx34_inverse(&km->bone[at_j].bind);
            RmMtx34 mv = mtx34_mul(&world[at_j], &inv);
            RmMtx34 at = { { { 1.0F, 0.0F, 0.0F, km->bone[at_j].bind.m[0][3] }, { 0.0F, 1.0F, 0.0F, km->bone[at_j].bind.m[1][3] }, { 0.0F, 0.0F, 1.0F, km->bone[at_j].bind.m[2][3] } } };
            RmMtx34 hp = mtx34_mul(&mv, &at);
            s_khat_world[b] = mtx34_mul(&hp, &hm->bone[b].bind);
        }
    }
    const bool body = named >= 40;   // (a whole body: Kirby's own is not drawn)
    if (!draw) return body;
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024], kparts[1024];
    const u32 ns = he->m.m.skin.nslots;
    if (ns > RM_MAX_BONES || hm->nmesh > 1024 || km->nmesh > 1024) return body;
    // the hat's meshes: those whose visibility key none of Kirby's meshes has (the hat's own: falco_hair ...), and those Kirby's motion shows now
    // (a fitted body carries his face meshes, Kirby_Eye1 .. Kirby_Blink, under his keys: shown as his motion shows his own)
    const UltExt *x = ult_cext(e);
    u32 nk = ult_fighter_model_parts_face(&fe->m, ult_motion_usable(m, fe, x->motion) ? x->motion : -1, x->frame, (f32)w->tick, 0, kparts), n = 0;
    for (u32 i = 0; i < hm->nmesh && n < 1024; i++) {
        const UltModelMesh *me = &hm->mesh[i];
        if (me->part < 0) continue;
        bool kirbys = false, shown = false;
        for (u32 j = 0; j < km->nmesh && !shown; j++) {
            if (strcmp(km->mesh[j].vis, me->vis)) continue;
            kirbys = true;
            for (u32 k = 0; k < nk && !shown; k++) shown = km->mesh[j].part == (s32)kparts[k];
        }
        if (!kirbys || shown) parts[n++] = (u32)me->part;    }
    if (!n) return body;
    ult_model_palette(hm, s_khat_world, pal);
    MeshView mv = *v;
    const RmMtx34 *r = &world[0];
    mv.mirror = r->m[0][0] * (r->m[1][1] * r->m[2][2] - r->m[1][2] * r->m[2][1]) - r->m[0][1] * (r->m[1][0] * r->m[2][2] - r->m[1][2] * r->m[2][0]) +
                    r->m[0][2] * (r->m[1][0] * r->m[2][1] - r->m[1][1] * r->m[2][0]) < 0.0F;
    mesh_draw(he->gpu, parts, n, pal, ns, &mv);
    m->stats.draws++;
    return body;
}

static void ult_draw_kirby_hat(Models *m, const World *w, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v)
{
    (void)ult_draw_kirby_hat_ex(m, w, e, fe, world, costume, v, true);
}

// Kirby's Stone (WEAPON_KIND_KIRBY_STONE, an article the sim does not make; claim ult.kirby.stone-model): fighter/kirby/model/stone, one model holding every stone kind's body
// (BodyStoneKirby / PPon / Dosun / 100t / Hammer / TBox: the options of its visibility group group_stone), the kind's meshes at his Trans joint.
static void ult_draw_kirby_stone(Models *m, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 kind, s32 costume, const MeshView *v)
{
    (void)e;
    const char *mesh = ult_kirby_stone_mesh(kind);
    const s32 trans = model_bone(&fe->m.m, "trans");
    if (!mesh || trans < 0) return;
    ult_draw_rest(m, "kirby/stone", costume >= 0 && costume < ULT_COSTUMES ? costume : 0, &world[trans], 1.0F, mesh, true, v, 0);
}

// True when fighter e's body set `set` (VisibilityModule::set_int64's group) shows option `opt` now.
static bool ult_vis_picks(const World *w, const Entity *e, u64 set, u64 opt)
{
    const UltChar *c = ult_char(w, e);
    const UltExt *x = ult_cext(e);
    for (u32 k = 0; c && k < c->nvis; k++)
        if (c->vis_set[k] == set) {
            const u32 pick = x->vis_sel[k] ? (u32)x->vis_sel[k] - 1 : c->vis_reset[k];
            return pick < ULT_VIS_OPTS && c->vis_opt[k][pick] == opt;
        }
    return false;
}

// The weapons a fighter holds while a status runs (ult_vfx_models.h: Link's bow, and the arrow nocked on it): the article's model with its own joint
// on the owner's hand joint, playing the article's motion of the owner's motion's length at the owner's frame (claim ult.model.held-articles).
static void ult_draw_held_wmodel(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume,
                               const MeshView *v)
{
    const UltExt *x = ult_cext(e);
    s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    {   // (the models of the owner's weapons are asked for at its first draw: an import takes seconds)
        const char *pre[16];
        u32 np = ult_wmodel_preload(owner, pre);
        for (u32 i = 0; i < np; i++) {
            char pn[64];
            ult_article_name(pn, sizeof pn, owner, pre[i]);
            (void)ult_entry_at(m, pn, slot, true);
        }
    }
    UltWmodelHeld h[2];
    u32 n = ult_wmodel_held(owner, x->status, h);
    if (!n) n = ult_wmodel_held_kirby(w, e, &owner, h);   // (a copying Kirby holds the donor's: Link's bow, Fox's blaster; PB-U-KIRBY)
    for (u32 i = 0; i < n; i++) {
        char name[64];
        snprintf(name, sizeof name, "%s/%s", owner, h[i].article);
        UltFighterEntry *ae = ult_entry_at(m, name, slot, true);
        if (!ae && slot) ae = ult_entry_at(m, name, 0, true);
        s32 hand = model_bone(&fe->m.m, h[i].hand), at = ae ? model_bone(&ae->m.m, h[i].attach) : -1;
        if (!ae || hand < 0 || at < 0) continue;
        if (ult_wmodel_held_gone(h[i].article, ult_fighter_model_motion_kind(&fe->m, x->motion), x->frame)) continue;
        if (ult_wmodel_held_hidden(owner, h[i].article, ult_fighter_model_motion_kind(&fe->m, x->motion), x->frame)) continue;
        // the article's motion: the one of the owner's motion's length (the bow's list has each draw / release twice, a ground and an air one: the
        // first, tier 2; the air specials are not told apart)
        // K. Rool's pirate hat shows while his crown set is hidden: the expression scripts of his neutral special show it with crown_hide and hide it with
        // crown_normal (set_visibility_whole(PIRATEHAT) beside VisibilityModule::set_int64(crown, ...)); claim ult.krool.blunderbuss-model
        if (!strcmp(h[i].article, "piratehat") && !ult_vis_picks(w, e, 0x055079bde4ull, 0x0a2a6b42e3ull)) continue;
        s32 mi = -1;
        {   // (named: K. Rool's Blunderbuss plays his motion's name less special_n_)
            const u64 hk = ult_wmodel_held_motion(h[i].article, ult_fighter_model_motion_kind(&fe->m, x->motion));
            for (u32 k = 0; hk && k < ae->m.nmotions && mi < 0; k++)
                if (ult_fighter_model_motion_kind(&ae->m, (s32)k) == hk) mi = (s32)k;
        }
        if (h[i].by_kind) {   // (Mario's cape: its motions carry his own motions' names)
            u64 ok = ult_fighter_model_motion_kind(&fe->m, x->motion);
            for (u32 k = 0; k < ae->m.nmotions && mi < 0 && ok; k++)
                if (ult_fighter_model_motion_kind(&ae->m, (s32)k) == ok) mi = (s32)k;
            const u64 gk = ult_wmodel_ground_kind(ok);   // (Kirby's blade: the air motions ask for the ground ones)
            for (u32 k = 0; k < ae->m.nmotions && mi < 0 && gk != ok; k++)
                if (ult_fighter_model_motion_kind(&ae->m, (s32)k) == gk) mi = (s32)k;
            // (Dr. Mario's sheet: its motions are regular / regular_air, the clips d01specials / d01specialairs of his special_s / special_air_s; both 58 frames,
            // so the length rule below would give the air special the ground clip; claim ult.mariod.sheet-model)
            const u64 rk = ult_h40(ok == ult_h40("special_air_s") ? "regular_air" : "regular");
            for (u32 k = 0; k < ae->m.nmotions && mi < 0; k++)
                if (ult_fighter_model_motion_kind(&ae->m, (s32)k) == rk) mi = (s32)k;
        }
        f32 olen = x->motion >= 0 && (u32)x->motion < fe->m.nmotions ? ult_fighter_motion_length(&fe->m, x->motion) : 0.0F;
        for (u32 k = 0; k < ae->m.nmotions && mi < 0; k++) {
            f32 d = ult_fighter_motion_length(&ae->m, (s32)k) - olen;
            if (d < 0.5F && d > -0.5F) mi = (s32)k;
        }
        if (mi < 0 && ae->m.nmotions) mi = 0;
        bool bow = !strcmp(h[i].article, "bow");
        s_pk_attach = at;   // (the article's "have" joint, as the motion poses it, lands on the hand)
        s_pk_attach_rest = h[i].link_rest && !getenv("SM_ULT_HELDPOSED");   // (PB-E6-INK: the link rule, UltWmodelHeld.link_rest)
        s_pk_attach_auto = !h[i].link_rest && !getenv("SM_ULT_LINKFULL");   // (a posed link: the turn rule of ult_attach_turns; SM_ULT_LINKFULL=1: the joint's whole basis as before)
        // (K. Rool's hat: its Rot rests where his Crown1 does, so the joint's whole basis puts it on his head as the game's sp_krool_art2 360 shows it; by the turn
        // rule it stood tipped back with its crown to the camera)
        if (!strcmp(h[i].article, "piratehat")) s_pk_attach_auto = false;
        s_pk_grab = bow ? model_bone(&ae->m.m, "pull") : -1;
        s_pk_motion = mi;
        s_pk_frame = x->frame;
        RmMtx34 root = world[hand];
        const s32 trans = h[i].model_space && !getenv("SM_ULT_HELDHAND") ? model_bone(&fe->m.m, "trans") : -1;
        if (trans >= 0) root = world[trans], s_pk_attach = -1, s_pk_attach_rest = false, s_pk_grab = -1;   // (unlinked: its motion in the owner's model space)
        ult_draw_rest(m, name, slot, &root, 1.0F, NULL, false, v, 0);
        if (!bow) continue;
        // the arrow nocked on it: the owner's arrow article that is still held, its "have" joint on the bow's "pull" joint
        s32 ei = (s32)(e - w->entities);
        bool nocked = false;
        for (s32 k = 0; k < w->nentities && !nocked; k++) {
            const Entity *a = &w->entities[k];
            nocked = a->kind == SM_KIND_ARTICLE && a->game == SM_GAME_ULTIMATE && a->link.owner >= 0 && (s32)(a->link.owner & 0xFF) == ei &&
                     ult_wmodel_arrow_held(a) && !ult_cart(a)->ended;
        }
        if (!nocked) continue;
        snprintf(name, sizeof name, "%s/bowarrow", owner);
        UltFighterEntry *re = ult_entry_at(m, name, slot, true);
        if (!re && slot) re = ult_entry_at(m, name, 0, true);
        s32 rat = re ? model_bone(&re->m.m, "have") : -1;
        if (rat < 0) continue;
        RmMtx34 pull = s_pk_grabbed;
        s_pk_attach = rat;
        s_pk_motion = -1;
        ult_draw_rest(m, name, slot, &pull, 1.0F, NULL, false, v, 0);
    }
}

// Samus's and Dark Samus's grab (PB-U-PRESENT, claim ult.samus.gbeam-model). The expression scripts of her grabs and throws (expression_catch, _catchdash,
// _catchturn, _catchpull, _catchwait, _aircatch, _throwf / b / hi / lw) hide her arm cannon (VisibilityModule::set_int64 0x04dba80bb2 -> 0x0d85841b55) and
// make two articles the sim does not: article 5, the grapple gun ("gun", linked: generate_article(5, true)), and article 7, the beam ("gbeam", not linked:
// generate_article(7, false), placed in her model's space; a rope of 27 joints in additive quads, its meshes shown by set_visibility_whole(7, true)); both
// take the motion of her motion's name. The beam shows from the script's set_visibility_whole(7, true) frame to its remove_exist (catch 7 .. 46, catch_dash
// 15 .. 48, catch_turn 7 .. 46, air_catch 8 .., throw_f all, throw_b .. 45, throw_lw .. 58; none in throw_hi, catch_pull, catch_wait). The air grab's lasso
// physics after frame 23 (change_status_exist(7, 3)) is not drawn: its motion plays on. The gun replaces her forearm: its Attach on her ArmR (HaveR and HandR
// left it floating an arm's length off her shoulder; fitted by eye, no game frame of it).
static bool gbeam_window(u64 motion, f32 frame) { return ult_wmodel_gbeam_window(motion, frame); }   // (ult_vfx_models.c: shared with the effect scripts)

static s32 article_motion(UltFighterEntry *ae, u64 kind)
{
    for (u32 k = 0; k < ae->m.nmotions; k++)
        if (ult_fighter_model_motion_kind(&ae->m, (s32)k) == kind) return (s32)k;
    return -1;
}

static void ult_draw_gbeam(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v)
{
    if ((strcmp(owner, "samus") && strcmp(owner, "samusd")) || getenv("SM_ULT_NOGBEAM")) return;
    const UltExt *x = ult_cext(e);
    const UltChar *c = ult_char(w, e);
    bool gun = false;   // her cannon hidden: the gun shows
    for (u32 k = 0; c && k < c->nvis; k++)
        if (c->vis_set[k] == 0x04dba80bb2ull) {
            const u32 pick = x->vis_sel[k] ? (u32)x->vis_sel[k] - 1 : c->vis_reset[k];
            gun = pick < ULT_VIS_OPTS && c->vis_opt[k][pick] == 0x0d85841b55ull;
        }
    const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    const u64 ok = ult_fighter_model_motion_kind(&fe->m, x->motion);
    char gn[64], bn[64];
    snprintf(gn, sizeof gn, "%s/gun", owner);
    snprintf(bn, sizeof bn, "%s/gbeam", owner);
    UltFighterEntry *ge = ult_entry_at(m, gn, slot, true), *be = ult_entry_at(m, bn, slot, true);   // (asked for at her first draw: an import takes seconds)
    if (!ge && slot) ge = ult_entry_at(m, gn, 0, true);
    if (!be && slot) be = ult_entry_at(m, bn, 0, true);
    const s32 hand = model_bone(&fe->m.m, "armr"), trans = model_bone(&fe->m.m, "trans");
    const bool hang = x->status == UST_AIR_LASSO_HANG || x->status == UST_AIR_LASSO_REWIND;
    f32 muzzle[3] = { 0.0F, 0.0F, 0.0F };   // the beam's start while it hangs: the gun's Grapplingbeam1 joint, else her cannon hand
    const s32 have = model_bone(&fe->m.m, "haver");
    if (have >= 0)
        for (int r = 0; r < 3; r++) muzzle[r] = world[have].m[r][3];
    if (gun && ge && hand >= 0) {
        s_pk_attach = model_bone(&ge->m.m, "attach");
        s_pk_motion = article_motion(ge, ok);
        s_pk_frame = x->frame;
        s_pk_grab = hang ? model_bone(&ge->m.m, "grapplingbeam1") : -1;
        RmMtx34 root = world[hand];
        ult_draw_rest(m, gn, slot, &root, 1.0F, NULL, false, v, 0);
        if (hang && model_bone(&ge->m.m, "grapplingbeam1") >= 0)
            for (int r = 0; r < 3; r++) muzzle[r] = s_pk_grabbed.m[r][3];
    }
    // The hang and the reel-in (claim ult.tether.beam-draw): the game's beam article holds a rope from the gun to the ledge (its own code, unread); drawn here
    // as the beam's rest chain laid straight from the muzzle to the ledge point, its strips turned to the camera (the billboard joints).
    if (hang && be) {
        Vec2 a;
        RmMtx34 root;
        if (!ult_cliff_point(w, e, &a)) return;
        const f32 end[3] = { a.x, a.y, muzzle[2] };   // (at the gun's depth: the game's beam passes in front of the stage's lip, sp_samus_tether 480)
        if (!ult_lay_chain(muzzle, end, 52.0F, root.m)) return;   // (the rest chain: Gbeam1 .. Gbeam27, 2 units apart from the model's origin along +z)
        ult_draw_rest(m, bn, slot, &root, 1.0F, "beam_", true, v, 0);
        return;
    }
    if (!be || trans < 0 || !gbeam_window(ok, x->frame)) return;
    const s32 mi = article_motion(be, ok);
    if (mi < 0) return;
    s_pk_motion = mi;
    s_pk_frame = x->frame;
    RmMtx34 root = world[trans];
    ult_draw_rest(m, bn, slot, &root, 1.0F, "beam_", true, v, 0);   // (every rope mesh: the article's set_visibility_whole(7, true))
}

// Inkling's squid form (ult_wmodel_inkling_squid; claim ult.inkling.squid-form): the squid model in her model space (at her Trans, its motion of her motion's
// kind at her frame) over its window. True while her body is hidden. SM_ULT_NOSQUID=1 turns it off.
static bool ult_draw_squid(Models *m, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v)
{
    if (getenv("SM_ULT_NOSQUID")) return false;
    const UltExt *x = ult_cext(e);
    bool hidden = false;
    u64 sqm = 0;
    const s32 trans = model_bone(&fe->m.m, "trans");
    const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    UltFighterEntry *se = ult_entry_at(m, "inkling/squid", slot, true);   // (asked for at her first draw: an import takes seconds)
    if (!se && slot) se = ult_entry_at(m, "inkling/squid", 0, true);
    if (!ult_wmodel_inkling_squid(ult_fighter_model_motion_kind(&fe->m, x->motion), x->frame, &hidden, &sqm) || !se || trans < 0) return hidden && se;
    const s32 mi = article_motion(se, sqm);
    if (mi < 0) return false;
    s_pk_attach = -1, s_pk_attach_rest = false, s_pk_grab = -1;
    s_pk_motion = mi;
    s_pk_frame = x->frame;
    RmMtx34 root = world[trans];
    ult_draw_rest(m, "inkling/squid", slot, &root, 1.0F, NULL, false, v, 0);
    return hidden;
}

// Mr. Game & Watch's Fire (up special; R5-U-MODELS, claim ult.gamewatch.fire-draw, divergence ult.gamewatch.parachute-rescue): the Rescue (the two firemen and their
// trampoline, fighter/gamewatch/model/rescue) and the Parachute (model/parachute) are articles of the status code (lua2cpp_gamewatch SPECIAL_HI main: generate both,
// the parachute hidden until the scripts' PARACHUTE_OPEN flag on frame 33 of special_hi / special_air_hi; SPECIAL_HI_FALL and _CLOSE change its motion to
// special_hi_open / special_hi_close; the Rescue goes at SPECIAL_HI's end), with no code of their own. The sim makes neither (no box, visual only), so they are drawn
// from his motion: each model's clip of his motion's kind at his frame. The Parachute rides in his model space (at his Trans: its records are his place in
// SPECIAL_HI); the Rescue stays where the status began (its records hold that place for the whole status), in his facing, unturned by the Fire's angle.
// Presentation only.
static void ult_draw_gw_fire(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v)
{
    if (strcmp(owner, "gamewatch")) return;
    static u64 k_hi, k_air, k_open, k_close;
    if (!k_hi) k_hi = ult_hash40("special_hi"), k_air = ult_hash40("special_air_hi"), k_open = ult_hash40("special_hi_open"), k_close = ult_hash40("special_hi_close");
    const UltExt *x = ult_cext(e);
    const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    UltFighterEntry *pe = ult_entry_at(m, "gamewatch/parachute", slot, true), *re = ult_entry_at(m, "gamewatch/rescue", slot, true);   // (asked for at his first draw)
    if (!pe && slot) pe = ult_entry_at(m, "gamewatch/parachute", 0, true);
    if (!re && slot) re = ult_entry_at(m, "gamewatch/rescue", 0, true);
    const u64 mk = ult_fighter_model_motion_kind(&fe->m, x->motion);
    const bool fire = mk == k_hi || mk == k_air;
    if (!fire && mk != k_open && mk != k_close) return;
    const s32 trans = model_bone(&fe->m.m, "trans");
    const s32 ei = (s32)(e - w->entities);
    if (pe && trans >= 0 && (!fire || x->frame >= 33.0F)) {   // (Article.set_visibility_whole(PARACHUTE, false) until the flag: game_specialhi / game_specialairhi frame 33)
        const s32 mi = article_motion(pe, mk);
        if (mi >= 0) {
            s_pk_attach = -1, s_pk_attach_rest = false, s_pk_grab = -1;
            s_pk_motion = mi;
            s_pk_frame = x->frame;
            RmMtx34 root = world[trans];
            ult_draw_rest(m, "gamewatch/parachute", slot, &root, 1.0F, NULL, false, v, 0);
        }
    }
    if (!fire || !re) return;
    // the Rescue's place: his place when this use began (a draw seen first later in the status, a seek, takes the place it sees)
    const u32 start = w->tick - x->status_frame;
    s32 r = -1;
    for (s32 k = 0; k < 8 && r < 0; k++)
        if (m->gw_rescue[k].ent == ei + 1) r = k;
    if (r < 0)
        for (s32 k = 0; k < 8 && r < 0; k++)
            if (!m->gw_rescue[k].ent) r = k;
    if (r < 0) r = ei & 7;
    if (m->gw_rescue[r].ent != ei + 1 || m->gw_rescue[r].start != start) {
        m->gw_rescue[r].ent = ei + 1, m->gw_rescue[r].start = start;
        m->gw_rescue[r].pos[0] = e->posture.pos.x, m->gw_rescue[r].pos[1] = e->posture.pos.y, m->gw_rescue[r].pos[2] = e->posture.pos.z;
        m->gw_rescue[r].facing = e->posture.facing < 0 ? -1.0F : 1.0F;
    }
    const s32 mi = article_motion(re, mk);
    if (mi < 0) return;
    const f32 f = m->gw_rescue[r].facing, *p = m->gw_rescue[r].pos;
    RmMtx34 root = { { { 0.0F, 0.0F, f, p[0] }, { 0.0F, 1.0F, 0.0F, p[1] }, { -f, 0.0F, 0.0F, p[2] } } };   // (+z along the facing, as the fighters' models)
    s_pk_attach = -1, s_pk_attach_rest = false, s_pk_grab = -1;
    s_pk_motion = mi;
    s_pk_frame = x->frame;
    ult_draw_rest(m, "gamewatch/rescue", slot, &root, 1.0F, NULL, false, v, 0);
}

// Villager's Balloon Trip helmet (WEAPON_KIND_MURABITO_HELMET; R5-U-MODELS, claim ult.murabito.helmet-draw): the records put it on his head for its whole life ((1.35 ahead,
// 6.1 .. 6.5 up) of him through the rise and the float, sp_murabito_balloon 330 .. 690), where the sim leaves it at the start place (divergence ult.murabito.helmet-place).
// Drawn with him: its Root on his Head joint, with the joint's turn, while the article lives and shows.
static void ult_draw_murabito_helmet(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v)
{
    if (strcmp(owner, "murabito") && strcmp(owner, "kirby")) return;
    const s32 head = model_bone(&fe->m.m, "head");
    if (head < 0) return;
    for (s32 k = 0; k < w->nentities; k++) {
        const Entity *a = &w->entities[k];
        if (a->kind != SM_KIND_ARTICLE || a->game != SM_GAME_ULTIMATE || a->art.kind != ULT_WK_MURABITO_HELMET || world_entity((World *)w, a->art.spawner) != e || !ult_cart(a)->visible || ult_cart(a)->ended) continue;
        const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
        s_pk_attach = -1, s_pk_attach_rest = false, s_pk_grab = -1;
        s_pk_motion = -1;
        // (the helmet is laid out in his model's axes about its Root: carried by the head's move from its rest, at the joint's place, as the copy hats' own roots are)
        const RmMtx34 *bj = &fe->m.m.bone[head].bind;
        RmMtx34 inv = mtx34_inverse(bj), mv = mtx34_mul(&world[head], &inv);
        RmMtx34 at = { { { 1.0F, 0.0F, 0.0F, bj->m[0][3] }, { 0.0F, 1.0F, 0.0F, bj->m[1][3] }, { 0.0F, 0.0F, 1.0F, bj->m[2][3] } } };
        RmMtx34 root = mtx34_mul(&mv, &at);
        ult_draw_rest(m, "murabito/helmet", slot, &root, 1.0F, NULL, false, v, 0);
        break;
    }
}

// Toon Link's and Young Link's Hookshot (PB-U-MODELS-A, claim ult.toonlink.hookshot-draw): the sim makes the hookshot article (WEAPON_KIND_<OWNER>_HOOKSHOT) with the
// grab's script, at the hand, but its chain is the article's own code (unread), so nothing was drawn (the playtest of 2026-12-05: "no hookshot model").
// The model (fighter/<owner>/model/hookshot) is a chain of 42 links 1.25 apart (Hookshot1 .. 43) from its Have joint, ending in the hook; the launcher is the
// hand article's (model/hookshothand). Drawn here while the article lives: the launcher on the owner's HaveR (the game's frames: the right hand,
// sp_toonlink_grab 409 .. 417) pointing at the hook, the hook at its tip and the links behind it at their rest spacing, paid out of the launcher (the
// model's own wait shows the hook alone: every mesh is drawn). The tip: the catch box while it flies
// (CATCH, the grab box the hook carries: ult_ft_hookshot.c), the air grab's hitbox on `throw` (AIR_LASSO), the held fighter (CATCH_PULL, at the launcher's
// height), the ledge point while he hangs from it (AIR_LASSO_HANG / REWIND); between those the last tip drawn holds (after a hit the hook stays on the
// victim, sp_toonlink_zair 439 .. 447) and comes back in the article's REWIND (3) at the hook's speed (param_hookshot shoot_speed 3.6 a frame; not measured
// on its way back). Presentation only.
// A chain model (its bones from bone 0 along one axis at rest: the Links' hookshot, Luigi's plunger) laid straight from `hp` (bone 0) toward `tip`, the links at
// their rest spacing (each keeps its size: not stretched). CHAIN_FROM_END: the last bone (the hook) at `tip`, the links behind it paid out from bone 0 (the launcher),
// those that would lie behind `hp` folded away into it; CHAIN_FROM_ROOT: bone 0 (the plunger's cup) at `hp`, the links past `tip` folded away there; CHAIN_LAY: laid
// only (the launcher). A zero distance lies along `facing`. Presentation only.
enum { CHAIN_LAY, CHAIN_FROM_END, CHAIN_FROM_ROOT };
static void ult_draw_chain_spread(Models *m, UltFighterEntry *he, const float hp[3], const float tip[3], f32 facing, s32 mode, const MeshView *v)
{
    if (!he->m.m.nbones || he->m.m.nbones > 1024) return;
    static RmMtx34 rest[1024];
    ult_model_rest_world(&he->m.m, rest);
    const u32 nb = he->m.m.nbones;
    // the rest chain: from bone 0 (the launcher's Have, the plunger's Rot) to the last link, its axis u and length L in the model's space
    const float p0[3] = { rest[0].m[0][3], rest[0].m[1][3], rest[0].m[2][3] };
    float u[3] = { rest[nb - 1].m[0][3] - p0[0], rest[nb - 1].m[1][3] - p0[1], rest[nb - 1].m[2][3] - p0[2] };
    const float L = sqrtf(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    if (L < 1.0F) return;
    for (int r = 0; r < 3; r++) u[r] /= L;
    float dir[3] = { tip[0] - hp[0], tip[1] - hp[1], tip[2] - hp[2] };
    float d = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (d < 1e-3F) dir[0] = facing, dir[1] = dir[2] = 0.0F, d = 0.0F;
    else for (int r = 0; r < 3; r++) dir[r] /= d;
    // the lay: a rotation taking the model's u to dir (and the model's up, the axis of u's frame closest to y, to the world's side of up), at the hand
    const float hu[3] = { fabsf(u[1]) < 0.9F ? 0.0F : 1.0F, fabsf(u[1]) < 0.9F ? 1.0F : 0.0F, 0.0F };
    float mx[3] = { hu[1] * u[2] - hu[2] * u[1], hu[2] * u[0] - hu[0] * u[2], hu[0] * u[1] - hu[1] * u[0] };   // model side = up x u
    float ml = sqrtf(mx[0] * mx[0] + mx[1] * mx[1] + mx[2] * mx[2]);
    for (int r = 0; r < 3; r++) mx[r] /= ml;
    const float my[3] = { u[1] * mx[2] - u[2] * mx[1], u[2] * mx[0] - u[0] * mx[2], u[0] * mx[1] - u[1] * mx[0] };   // model up' = u x side
    const float wu[3] = { 0.0F, 0.0F, 1.0F };   // (the world's depth: the chain lies in the screen's plane, its side toward the camera)
    float wx[3] = { wu[1] * dir[2] - wu[2] * dir[1], wu[2] * dir[0] - wu[0] * dir[2], wu[0] * dir[1] - wu[1] * dir[0] };
    float wl = sqrtf(wx[0] * wx[0] + wx[1] * wx[1] + wx[2] * wx[2]);
    if (wl < 1e-4F) wx[0] = 1.0F, wx[1] = wx[2] = 0.0F, wl = 1.0F;
    for (int r = 0; r < 3; r++) wx[r] /= wl;
    const float wy[3] = { dir[1] * wx[2] - dir[2] * wx[1], dir[2] * wx[0] - dir[0] * wx[2], dir[0] * wx[1] - dir[1] * wx[0] };
    RmMtx34 lay;
    for (int r = 0; r < 3; r++) {   // lay = [wx wy dir] * [mx my u]^T, its origin taking p0 to the hand
        for (int c = 0; c < 3; c++) lay.m[r][c] = wx[r] * mx[c] + wy[r] * my[c] + dir[r] * u[c];
        lay.m[r][3] = hp[r] - (lay.m[r][0] * p0[0] + lay.m[r][1] * p0[1] + lay.m[r][2] * p0[2]);
    }
    static RmMtx34 pw[1024];
    for (u32 b = 0; b < nb; b++) {   // each joint slid along u to its place (q -> d - (L - q) or q), a folded one shrunk to a point, then laid
        const float q[3] = { rest[b].m[0][3] - p0[0], rest[b].m[1][3] - p0[1], rest[b].m[2][3] - p0[2] };
        const float qa = q[0] * u[0] + q[1] * u[1] + q[2] * u[2];
        float at = mode == CHAIN_FROM_END ? d - (L - qa) : qa;
        bool fold = false;
        if (mode == CHAIN_FROM_END && at < 0.0F) at = 0.0F, fold = true;
        if (mode == CHAIN_FROM_ROOT && at > d) at = d, fold = true;
        RmMtx34 s = rest[b];
        if (mode != CHAIN_LAY)
            for (int r = 0; r < 3; r++) s.m[r][3] += u[r] * (at - qa);
        if (fold)
            for (int r = 0; r < 3; r++) s.m[r][0] = s.m[r][1] = s.m[r][2] = 0.0F;
        pw[b] = mtx34_mul(&lay, &s);
    }
    // every mesh: the links' visibility is the article's own code (the model's wait shows the hook alone, the plunger's the cup alone)
    ult_draw_meshes(m, he, pw, "", true, v);
}

// Luigi's plunger in his air grab (PB-U-MODELS-A, claim ult.luigi.plunger-draw): game_aircatch shoots WEAPON_LUIGI_PLUNGER at frame 14; the weapon's own lasso code
// (unread) flies it forward on its rope and sticks it to the stage where it touches (STOP_GROUND), the rope hanging from the Poltergust's nozzle (the game's frames,
// sp_luigi_tether_hi 466 .. 480: it sticks to the stage's side under the ledge; AIR_LASSO takes no ledge: status_AirLasso(ARTICLE_ID_NONE, ..)). The sim makes no
// plunger, so the drawing stands in for it: from frame 14 the plunger leaves the hand at param_plunger shoot_speed_air (2.95 a frame) along the facing,
// falling by gravity_air / 60 a frame squared (3.3; read as the per-second units of the other lasso params), from where the hand was then (its place now less
// the owner's present speed times the frames since: the air grab's fall is steady), and stops at the first stage line its path crosses; past life_air (50) it is
// not drawn. The rope (fighter/luigi/model/plunger: Rot, then 26 rope joints 2 apart) is laid straight from the plunger to the hand. Presentation only;
static bool plunger_hit(const Stage *st, const float a[2], const float b[2], float out[2])
{
    f32 best = 2.0F;
    for (s32 l = 0; l < st->nlines; l++) {
        if (stage_line_absent(st, l) || !stage_line_on(st, l)) continue;
        for (s32 i = 0; i < stage_line_nsegs(st, l); i++) {
            const Vec2 p = stage_line_vert(st, l, i), q = stage_line_vert(st, l, i + 1);
            const f32 rx = b[0] - a[0], ry = b[1] - a[1], sx = q.x - p.x, sy = q.y - p.y, den = rx * sy - ry * sx;
            if (fabsf(den) < 1e-6F) continue;
            const f32 t = ((p.x - a[0]) * sy - (p.y - a[1]) * sx) / den, uu = ((p.x - a[0]) * ry - (p.y - a[1]) * rx) / den;
            if (t >= 0.0F && t <= 1.0F && uu >= 0.0F && uu <= 1.0F && t < best) best = t;
        }
    }
    if (best > 1.0F) return false;
    out[0] = a[0] + (b[0] - a[0]) * best, out[1] = a[1] + (b[1] - a[1]) * best;
    return true;
}

static void ult_draw_plunger(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v)
{
    if (strcmp(owner, "luigi")) return;
    const UltExt *x = ult_cext(e);
    if (x->status != UST_AIR_LASSO || x->frame < 14.0F) return;
    const f32 f = x->frame - 14.0F, life = 50.0F, speed = 2.95F, grav = 3.3F / 60.0F, lr = (f32)e->posture.facing;
    if (f > life) return;
    const s32 hand = model_bone(&fe->m.m, "haver"), slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    UltFighterEntry *pe = ult_entry_at(m, "luigi/plunger", slot, true);
    if (!pe && slot) pe = ult_entry_at(m, "luigi/plunger", 0, true);
    if (!pe || hand < 0) return;
    const float hp[3] = { world[hand].m[0][3], world[hand].m[1][3], world[hand].m[2][3] };
    const float vx = e->posture.pos.x - e->posture.pos_prev.x, vy = e->posture.pos.y - e->posture.pos_prev.y;
    const float o[2] = { hp[0] - vx * f, hp[1] - vy * f };   // where the hand was at the shot
    const Stage st = world_stage_view(w);
    float tip[3] = { o[0], o[1], hp[2] }, prev[2] = { o[0], o[1] };
    for (f32 t = 1.0F; t <= f + 0.5F; t += 1.0F) {
        const float nx[2] = { o[0] + lr * speed * t, o[1] - 0.5F * grav * t * t };
        float hit[2];
        if (plunger_hit(&st, prev, nx, hit)) { tip[0] = hit[0], tip[1] = hit[1]; break; }
        tip[0] = nx[0], tip[1] = nx[1], prev[0] = nx[0], prev[1] = nx[1];
    }
    ult_draw_chain_spread(m, pe, tip, hp, -lr, CHAIN_FROM_ROOT, v);
}

static bool hook_tip_now(const World *w, const Entity *e, const float hand[3], float tip[3])
{
    const UltExt *x = ult_cext(e);
    Vec2 a;
    if ((x->status == UST_AIR_LASSO_HANG || x->status == UST_AIR_LASSO_REWIND) && ult_cliff_point(w, e, &a)) {
        tip[0] = a.x, tip[1] = a.y, tip[2] = hand[2];
        return true;
    }
    if (x->grab[0].active) {
        tip[0] = x->grab[0].pos.x, tip[1] = x->grab[0].pos.y, tip[2] = hand[2];
        return true;
    }
    if (x->status == UST_AIR_LASSO) {
        const s16 tb = ult_bone_find(ult_char(w, e), ult_hash40("throw"));
        for (u32 i = 0; i < SM_HITBOXES && tb >= 0; i++) {
            const Hitbox *hb = &e->hit.hb[i];
            if (hb->state != SM_HB_OFF && hb->bone == tb) {
                tip[0] = hb->pos.x, tip[1] = hb->pos.y, tip[2] = hand[2];
                return true;
            }
        }
    }
    if (x->catch_target >= 0 && x->catch_target < w->nentities && (x->status == UST_CATCH_PULL || x->status == UST_CATCH_DASH_PULL)) {
        const Entity *vt = &w->entities[x->catch_target];
        tip[0] = vt->posture.pos.x, tip[1] = hand[1], tip[2] = hand[2];
        return true;
    }
    return false;
}

static void ult_draw_hookshot(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v)
{
    if (strcmp(owner, "toonlink") && strcmp(owner, "younglink")) return;
    const Entity *hk = NULL;
    for (s32 k = 0; k < w->nentities && !hk; k++) {
        const Entity *a = &w->entities[k];
        if (a->kind == SM_KIND_ARTICLE && a->game == SM_GAME_ULTIMATE && (a->art.kind == ULT_WK_TOONLINK_HOOKSHOT || a->art.kind == ULT_WK_YOUNGLINK_HOOKSHOT) &&
            world_entity((World *)w, a->art.spawner) == e && !ult_cart(a)->ended)
            hk = a;
    }
    if (!hk) return;
    const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    char name[64];
    snprintf(name, sizeof name, "%s/hookshot", owner);
    UltFighterEntry *he = ult_entry_at(m, name, slot, true);
    if (!he && slot) he = ult_entry_at(m, name, 0, true);
    const s32 hand = model_bone(&fe->m.m, "haver");
    if (!he || hand < 0 || !he->m.m.nbones || he->m.m.nbones > 1024) return;
    const float hp[3] = { world[hand].m[0][3], world[hand].m[1][3], world[hand].m[2][3] };
    float tip[3];
    bool now = hook_tip_now(w, e, hp, tip);
    // the presentation's memory of the tip (the hook coming back): one slot per hookshot (its serial and birth tick)
    u32 si = SM_ARRAY_COUNT(m->hook_tip);
    for (u32 k = 0; k < SM_ARRAY_COUNT(m->hook_tip); k++)
        if (m->hook_tip[k].serial == hk->link.serial + 1 && m->hook_tip[k].born == ult_cart(hk)->born) si = k;
    if (!now && si < SM_ARRAY_COUNT(m->hook_tip)) {   // the hook where it was (it holds after a hit: EXHAUST), or coming back in REWIND at 3.6 a tick
        const f32 back = ult_cart(hk)->status == 3 ? 3.6F * (f32)(w->tick > m->hook_tip[si].tick ? w->tick - m->hook_tip[si].tick : 0u) : 0.0F;
        float d[3] = { m->hook_tip[si].tip[0] - hp[0], m->hook_tip[si].tip[1] - hp[1], 0.0F };
        const float dl = sqrtf(d[0] * d[0] + d[1] * d[1]);
        const float k = dl > back ? (dl - back) / dl : 0.0F;
        tip[0] = hp[0] + d[0] * k, tip[1] = hp[1] + d[1] * k, tip[2] = hp[2];
    } else if (!now) {
        tip[0] = hp[0], tip[1] = hp[1], tip[2] = hp[2];
    }
    if (now || si < SM_ARRAY_COUNT(m->hook_tip)) {
        if (si >= SM_ARRAY_COUNT(m->hook_tip)) si = (hk->link.serial + 7u * ult_cart(hk)->born) % SM_ARRAY_COUNT(m->hook_tip);
        if (m->hook_tip[si].tick != w->tick || now) {
            m->hook_tip[si].serial = hk->link.serial + 1, m->hook_tip[si].born = ult_cart(hk)->born, m->hook_tip[si].tick = w->tick;
            memcpy(m->hook_tip[si].tip, tip, sizeof tip);
        }
    }
    ult_draw_chain_spread(m, he, hp, tip, (f32)e->posture.facing, CHAIN_FROM_END, v);
    snprintf(name, sizeof name, "%s/hookshothand", owner);   // the launcher (WEAPON_KIND_<OWNER>_HOOKSHOT_HAND: fighter/<owner>/model/hookshothand), its Have on the hand
    UltFighterEntry *le = ult_entry_at(m, name, slot, true);
    if (!le && slot) le = ult_entry_at(m, name, 0, true);
    if (le) ult_draw_chain_spread(m, le, hp, tip, (f32)e->posture.facing, CHAIN_LAY, v);
}

// Motion-follow articles (ult_wmodel_follow: Simon's and Richter's whip; claim ult.model.motion-follow-article): the article's motion of the owner's motion
// kind at the owner's frame, laid out in the owner's model space (at his Trans joint), drawn only while the article's list has that kind. Presentation only;
// SM_ULT_NOFOLLOWART=1 turns it off.
static void ult_draw_follow_wmodel(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume,
                                 const MeshView *v)
{
    (void)w;
    static int off = -1;
    if (off < 0) off = getenv("SM_ULT_NOFOLLOWART") != NULL;
    const char *arts[2];
    const u32 n = off ? 0 : ult_wmodel_follow(owner, arts);
    if (!n) return;
    const UltExt *x = ult_cext(e);
    const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0, trans = model_bone(&fe->m.m, "trans");
    const u64 ok = ult_fighter_model_motion_kind(&fe->m, x->motion);
    for (u32 i = 0; i < n && trans >= 0 && ok; i++) {
        if (ult_wmodel_follow_fx_only(owner, arts[i])) continue;   // (the grapple beam: ult_draw_gbeam)
        char name[64];
        snprintf(name, sizeof name, "%s/%s", owner, arts[i]);
        UltFighterEntry *ae = ult_entry_at(m, name, slot, true);   // (asked for at the owner's first draw: an import takes seconds)
        if (!ae && slot) ae = ult_entry_at(m, name, 0, true);
        const s32 mi = ae ? article_motion(ae, ok) : -1;
        if (mi < 0) continue;
        s_pk_motion = mi;
        s_pk_frame = x->frame;
        RmMtx34 root = world[trans];
        ult_draw_rest(m, name, slot, &root, 1.0F, NULL, false, v, 0);
    }
}

// The owner's script articles (ult_wmodel_script_articles; claim ult.model.script-articles, PB-U-MODELS): articles the owner's motion script makes that the sim has no
// weapon for. A model whose motion list carries the owner's current motion kind is laid out in the owner's model space (Simon's whip rule): drawn at the owner's Trans,
// that motion at the owner's frame (the call is not linked: Samus's beam). A linked one (generate_article(id, true): Samus's gun rides her arm) with an attach joint
// (have / haver / havel / attach) is a held one: that joint on the owner's hand (HaveR; HaveL when the joint is havel), its motion the one of the owner's motion's
// length (as the held rows') from the call's frame. An unlinked one without the owner's motion kind is not drawn: its place is its own status code's.
// SM_ULT_NOSCRIPTART=1 turns it off.
static void ult_draw_script_wmodel(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v)
{
    const UltExt *x = ult_cext(e);
    const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    {   // (asked for at the owner's first draw: an import takes seconds)
        static char seen[48][24];
        static u32 nseen;
        bool have = false;
        for (u32 i = 0; i < nseen && !have; i++) have = !strcmp(seen[i], owner);
        if (!have && nseen < 48 && strlen(owner) < 24 && !getenv("SM_ULT_NOSCRIPTART")) {
            strcpy(seen[nseen++], owner);
            char prefix[64], up[24];
            size_t u = 0;
            for (; owner[u]; u++) up[u] = owner[u] >= 'a' && owner[u] <= 'z' ? (char)(owner[u] - 32) : owner[u];
            up[u] = 0;
            snprintf(prefix, sizeof prefix, "FIGHTER_%s_GENERATE_ARTICLE_", up);
            for (u32 id = 0; id < 48; id++) {
                const char *cn = ult_lua_cname(prefix, id);
                char lo[32];
                size_t j = 0;
                for (const char *p = cn ? cn + strlen(prefix) : ""; *p && j + 1 < sizeof lo; p++) lo[j++] = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : *p;
                lo[j] = 0;
                if (!j || ult_wmodel_script_skip(owner, lo)) continue;
                char pn[64];
                ult_article_name(pn, sizeof pn, owner, lo);
                (void)ult_entry_at(m, pn, slot, true);
            }
        }
    }
    UltWmodelScript sa[4];
    const u32 n = ult_wmodel_script_articles(w, e, owner, sa);
    if (!n) return;
    const u64 ok = ult_fighter_model_motion_kind(&fe->m, x->motion);
    const s32 trans = model_bone(&fe->m.m, "trans");
    const f32 olen = x->motion >= 0 && (u32)x->motion < fe->m.nmotions ? ult_fighter_motion_length(&fe->m, x->motion) : 0.0F;
    for (u32 i = 0; i < n; i++) {
        char name[64];
        snprintf(name, sizeof name, "%s/%s", owner, sa[i].article);
        UltFighterEntry *ae = ult_entry_at(m, name, slot, true);
        if (!ae && slot) ae = ult_entry_at(m, name, 0, true);
        if (!ae || !ae->m.m.nbones) continue;
        s32 mi = ok ? article_motion(ae, ok) : -1;
        f32 mfr = x->frame;
        if (sa[i].motion && !getenv("SM_ULT_NOARTMOT")) {   // (the script's ArticleModule::change_motion names the article's motion: Palutena's wings; claim ult.model.script-article-motion)
            const s32 cm = article_motion(ae, sa[i].motion);
            if (cm >= 0) mi = cm, mfr = x->frame > sa[i].motion_at ? x->frame - sa[i].motion_at : 0.0F;
        }
        if (getenv("SM_ULT_ARTDRAWDBG"))
            fprintf(stderr, "script art t %u %s follow %d bones %u motions %u frame %.1f motion 0x%llx at %.1f art frame %.1f\n", (unsigned)w->tick, name, mi >= 0 && trans >= 0, ae->m.m.nbones,
                    ae->m.nmotions, (double)x->frame, (unsigned long long)sa[i].motion, (double)sa[i].motion_at, (double)mfr);
        UltWmodelScriptPlace sp;
        if (trans >= 0 && ult_wmodel_script_place(owner, sa[i].article, &sp)) {   // (its own placement: Isabelle's, claim ult.shizue.script-article-draw)
            if (mi < 0 && ae->m.nmotions) mi = 0, mfr = x->frame > sa[i].at ? x->frame - sa[i].at : 0.0F;   // (no change_motion: its one clip from the generate)
            if (sp.mode == ULT_SP_FLOOR) {   // on the floor ahead of her, the world's axes at her scale
                const RmMtx34 *t = &world[trans];
                const f32 sc = sqrtf(t->m[0][0] * t->m[0][0] + t->m[1][0] * t->m[1][0] + t->m[2][0] * t->m[2][0]);
                RmMtx34 root = { { { sc, 0.0F, 0.0F, t->m[0][3] + (e->posture.facing < 0 ? -1.0F : 1.0F) * sp.dx * sc }, { 0.0F, sc, 0.0F, t->m[1][3] }, { 0.0F, 0.0F, sc, t->m[2][3] } } };
                s_pk_attach = -1, s_pk_attach_rest = false, s_pk_grab = -1;
                s_pk_motion = mi, s_pk_frame = mfr;
                ult_draw_rest(m, name, slot, &root, 1.0F, NULL, false, v, 0);
                continue;
            }
            for (u32 side = 0; side < (sp.mode == ULT_SP_TWO_HANDS ? 2u : 1u); side++) {
                const char *hj = sp.mode == ULT_SP_TWO_HANDS ? (side ? "haver" : "havel") : sp.hand, *aj = sp.mode == ULT_SP_TWO_HANDS ? hj : sp.attach;
                const s32 hand = model_bone(&fe->m.m, hj), at = model_bone(&ae->m.m, aj);
                if (hand < 0 || at < 0) continue;
                static const char *const kHalf[2][2] = { { "frontL", "backL" }, { "frontR", "backR" } };
                for (u32 k = 0; k < (sp.mode == ULT_SP_TWO_HANDS ? 2u : 1u); k++) {
                    s_pk_attach = at, s_pk_attach_rest = false, s_pk_grab = -1;
                    s_pk_motion = mi, s_pk_frame = mfr;
                    RmMtx34 root = world[hand];
                    ult_draw_rest(m, name, slot, &root, 1.0F, sp.mode == ULT_SP_TWO_HANDS ? kHalf[side][k] : NULL, false, v, 0);
                }
            }
            continue;
        }
        const char *shand = ult_wmodel_script_hand(owner, sa[i].article);   // (unlinked, yet on an owner joint: Ganondorf's sword, Palutena's wings; claim ult.model.script-held-unlinked)
        if (mi >= 0 && trans >= 0) {
            s_pk_attach = -1, s_pk_attach_rest = false, s_pk_grab = -1;
            s_pk_motion = mi;
            s_pk_frame = mfr;
            RmMtx34 root = world[trans];
            // its Attach joint on the owner's joint (the wings on Palutena's Bust: laid at her Trans they spread the wrong way in both smashes,
            // sp_palutena_nrm_fsmash 451 .. 470, sp_palutena_nrm_dsmash 443 .. 465)
            const s32 oj = shand ? model_bone(&fe->m.m, shand) : -1, aj = shand ? model_bone(&ae->m.m, "attach") : -1;
            if (oj >= 0 && aj >= 0) root = world[oj], s_pk_attach = aj;
            ult_draw_rest(m, name, slot, &root, 1.0F, NULL, false, v, 0);
            continue;
        }
        if (!sa[i].linked && !shand) continue;   // (not linked: laid out in the owner's model space, by a motion of the owner's kind or not drawn: its own status code places it)
        static const char *const kAttach[4] = { "have", "haver", "havel", "attach" };
        s32 at = -1;
        const char *an = NULL;
        for (u32 k = 0; k < 4 && at < 0; k++)
            if ((at = model_bone(&ae->m.m, kAttach[k])) >= 0) an = kAttach[k];
        const s32 hand = model_bone(&fe->m.m, shand ? shand : an && !strcmp(an, "havel") ? "havel" : "haver");
        if (at < 0 || hand < 0) continue;
        for (u32 k = 0; k < ae->m.nmotions && mi < 0; k++) {
            const f32 d = ult_fighter_motion_length(&ae->m, (s32)k) - olen;
            if (d < 0.5F && d > -0.5F) mi = (s32)k;
        }
        if (mi < 0 && ae->m.nmotions) mi = 0;
        s_pk_attach = at, s_pk_attach_rest = false, s_pk_grab = -1;
        s_pk_motion = mi;
        s_pk_frame = x->frame > sa[i].at ? x->frame - sa[i].at : 0.0F;
        if (shand && !sa[i].linked) s_pk_motion = -1;   // (its one clip is not the swing's: the game's frames show the sword at rest on the hand through it, sp_ganon_nrm_dashatk_fsmash 548 .. 570)
        RmMtx34 root = world[hand];
        ult_draw_rest(m, name, slot, &root, 1.0F, NULL, false, v, 0);
    }
}

// A worn article's motion (an index into its model's list, -1 none) and frame now: the one ult_wmodel_worn_pose gives (the Aegis, open or shut by its
// owner's script; a looping one wrapped), else the one ult_wmodel_worn_motion names for the owner's motion kind at the owner's frame.
static s32 worn_motion(const World *w, const Entity *e, const Entity *a, UltFighterEntry *ae, u64 owner_kind, f32 *frame)
{
    u64 ak = 0;
    f32 af = ult_cext(e)->frame;
    if (!ult_wmodel_worn_pose(w, e, a, &ak, &af)) ak = ult_wmodel_worn_motion(a->art.kind, owner_kind);
    s32 mi = -1;
    for (u32 j = 0; j < ae->m.nmotions && mi < 0 && ak; j++)
        if (ult_fighter_model_motion_kind(&ae->m, (s32)j) == ak) mi = (s32)j;
    if (getenv("SM_ULT_ARTDRAWDBG")) {
        fprintf(stderr, "worn kind %d want 0x%llx mi %d frame %.1f list", (int)a->art.kind, (unsigned long long)ak, (int)mi, (double)af);
        for (u32 j = 0; j < ae->m.nmotions; j++) fprintf(stderr, " 0x%llx", (unsigned long long)ult_fighter_model_motion_kind(&ae->m, (s32)j));
        fprintf(stderr, "\n");
    }
    if (mi >= 0 && af > 0.0F && ak != ult_hash40("to_open") && ak != ult_hash40("to_close")) {   // (a looping article motion: the open / shut Aegis)
        const f32 len = ult_fighter_motion_length(&ae->m, mi);
        if (len > 0.0F && af > len) af -= len * floorf(af / len);
    }
    *frame = af;
    return mi;
}

// The far end of an air tether's rope for drawing (PB-W-U-TETHERDRAW, claim ult.tether.rope-lay): the ledge point while the owner hangs from it and reels in
// (AIR_LASSO_HANG / REWIND), the lasso's own hitbox (on the `throw` joint) while it flies (AIR_LASSO); false otherwise. Read only.
static bool ult_tether_tip(const World *w, const Entity *e, f32 tip[2])
{
    const UltExt *x = ult_cext(e);
    Vec2 a;
    if (x->status == UST_AIR_LASSO_HANG || x->status == UST_AIR_LASSO_REWIND) {
        if (!ult_cliff_point(w, e, &a)) return false;
        tip[0] = a.x, tip[1] = a.y;
        return true;
    }
    if (x->status != UST_AIR_LASSO) return false;
    const s16 tb = ult_bone_find(ult_char(w, e), ult_hash40("throw"));
    for (u32 i = 0; i < SM_HITBOXES && tb >= 0; i++) {
        const Hitbox *hb = &e->hit.hb[i];
        if (hb->state != SM_HB_OFF && hb->bone == tb) {
            tip[0] = hb->pos.x, tip[1] = hb->pos.y;
            return true;
        }
    }
    return false;
}

// Isabelle's air tether (claim ult.tether.rope-lay): the game's float flies from the rod's tip to the ledge on the lasso and sits on the ledge's corner while she
// hangs, the line sagging at the catch and drawn straight as she hangs on (sp_shizue_tether_s 470, 474, 500). Drawn as her Fishing Rod's own line laid to that
// end (ult_rodline_lay); the line prop (shizue_fishingline, the same joints) is then not drawn (ult_draw_articles). Presentation only.
static bool ult_shizue_tether_hook(const World *w, const Entity *own, Vec3 *hook, f32 *slack, f32 *lead)
{
    f32 tip[2];
    if (getenv("SM_ULT_NOTETHERLAY") || !ult_tether_tip(w, own, tip)) return false;
    const UltExt *x = ult_cext(own);
    Vec3 hp;   // (at her hand's depth: the game's line passes in front of the stage's lip, as Samus's beam does)
    *hook = v3(tip[0], tip[1], ult_joint_world(w, own, ult_hash40("havel"), &hp) ? hp.z : 0.0F);
    *lead = x->status == UST_AIR_LASSO ? 1.0F : 0.0F;
    const f32 f = x->status == UST_AIR_LASSO_HANG ? x->frame : 30.0F;
    *slack = x->status == UST_AIR_LASSO ? 0.04F : f < 20.0F ? 0.10F * (1.0F - f / 20.0F) + 0.005F : 0.005F;
    return true;
}

// The articles the sim makes that ride on their owner (ult_wmodel_worn: F.L.U.D.D. on Mario's back): the article's joint, as the motion its owner's
// motion asks for poses it at the owner's frame, on the owner's joint (claim ult.mario.fludd-model). Presentation only.
static void ult_draw_worn_wmodel(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume,
                               const MeshView *v)
{
    const UltExt *x = ult_cext(e);
    const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    for (s32 k = 0; k < w->nentities; k++) {
        const Entity *a = &w->entities[k];
        UltWmodelWorn wn;
        if (a->kind != SM_KIND_ARTICLE || a->game != SM_GAME_ULTIMATE || world_entity((World *)w, a->art.spawner) != e || !ult_wmodel_worn_now(a, &wn)) continue;
        if (!ult_cart(a)->visible || ult_cart(a)->ended) continue;
        char name[64];
        ult_article_name(name, sizeof name, owner, wn.article);
        UltFighterEntry *ae = ult_entry_at(m, name, slot, true);
        if (!ae && slot) ae = ult_entry_at(m, name, 0, true);
        const s32 joint = model_bone(&fe->m.m, wn.joint), at = ae ? model_bone(&ae->m.m, wn.attach) : -1;
        if (!ae || joint < 0 || at < 0) continue;
        f32 af;
        const s32 mi = worn_motion(w, e, a, ae, ult_fighter_model_motion_kind(&fe->m, x->motion), &af);
        s_pk_attach = at;
        s_pk_attach_rest = wn.rest;
        s_pk_attach_place = wn.place_only;
        s_pk_motion = mi;
        s_pk_frame = af;
        s_rope_on = !getenv("SM_ULT_NOROPE") && ult_rod_hook_place(w, a, &s_rope_hook, &s_rope_slack, &s_rope_lead);   // (Isabelle's line out to the float: ult_rodline_lay)
        if (!s_rope_on && a->art.kind == ULT_WK_SHIZUE_FISHINGROD && !getenv("SM_ULT_NOROPE"))
            s_rope_on = ult_shizue_tether_hook(w, e, &s_rope_hook, &s_rope_slack, &s_rope_lead);   // (her air tether: the same line out to the lasso's end)
        RmMtx34 root = world[joint];
        ult_draw_rest(m, name, slot, &root, ult_wmodel_model_scale(a->art.kind), NULL, false, v, 0);
    }
}

// What he holds or wears (on his posed model's world matrices): the tool his move asked for, the fishing rod through
// a grab, the elytra while he glides.
static void ult_draw_pickel_held(Models *m, const World *w, const Entity *e, UltFighterEntry *fe, const RmMtx34 *world, s32 costume,
                                 const MeshView *v)
{
    const UltExt *x = ult_cext(e);
    s32 hand = model_bone(&fe->m.m, "haver");
    // the tool rides his WeaponR joint, not HaveR: the two rest at one place, but the swings turn, move and scale WeaponR on its own (the smashes
    // grow the tool 1.35x, the forward air slides it along the grip) and the held pose's layer (move_have_weapon) turns it from the hand
    // (claim ult.pickel.tool-joint; SM_ULT_PKTOOL_HAVER: the old joint)
    s32 tool = getenv("SM_ULT_PKTOOL_HAVER") ? hand : model_bone(&fe->m.m, "weaponr");
    s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    if (tool >= 0 && x->pk_held >= 0 && x->pk_held < 4 && x->pk_tool_dur[x->pk_held] > 0.0F) {
        s32 mat = x->pk_tool_mat[x->pk_held];
        if (mat >= 0 && mat < 7 && kPkMat[mat]) {
            char key[32], name[32];
            snprintf(key, sizeof key, "%s%s", kPkTool[x->pk_held], kPkMat[mat]);
            snprintf(name, sizeof name, "pickel/%s", kPkTool[x->pk_held]);
            // its Have joint on the hand's joint (Have rests turned: its x along the model's -y, y along z; drawn unturned the tool lay a
            // quarter turn off, edge-on to the camera)
            UltFighterEntry *te = ult_entry_at(m, name, slot, true);
            if (!te && slot) te = ult_entry_at(m, name, 0, true);
            s_pk_attach = te && !getenv("SM_ULT_PKTOOL_HAVER") ? model_bone(&te->m.m, "have") : -1;
            s_pk_attach_rest = true;
            ult_draw_rest(m, name, slot, &world[tool], 1.0F, key, false, v, 0);
        }
    }
    // the fishing rod through every catch status (the dash and turn grabs and their pulls too), its Have joint on the hand as the tools' (drawn unturned it lay a quarter
    // turn off, along his arm: the playtest of 2026-12-21, steve-fox 7)
    // PT1222 (claim ult.pickel.rod-removed): the pull's game script (game_catchpull, frame 18) removes the rod (ArticleModule::remove_exist FISHINGROD): it is gone from
    // the pull's 17th status frame, and the hold and the pummel have none (the game's frames of sp_pickel_steve_grab_f 420 .. 480; ours held it level across his
    // chest through them, the playtest's "holds the fishing rod wrong"). SM_ULT_PKROD_HOLD=1: kept through the hold as before.
    const bool rod_hold = getenv("SM_ULT_PKROD_HOLD") != NULL;
    const bool pulling = (x->status == UST_CATCH_PULL || x->status == UST_CATCH_DASH_PULL) && (rod_hold || x->status_frame < 17);
    const bool catching = x->status == UST_CATCH || pulling || (rod_hold && (x->status == UST_CATCH_WAIT || x->status == 0x3D)) || (x->status == 0x39 || x->status == 0x3B);
    if (hand >= 0 && catching) {
        UltFighterEntry *re = ult_entry_at(m, "pickel/fishingrod", slot, true);
        if (!re && slot) re = ult_entry_at(m, "pickel/fishingrod", 0, true);
        s_pk_attach = re ? model_bone(&re->m.m, "have") : -1;
        s_pk_attach_rest = true;
        ult_draw_rest(m, "pickel/fishingrod", slot, &world[hand], 1.0F, "fishrod", false, v, 0);
    }
    // PT1222: the fence (pickel/fence) stands around the fighter he holds from the pull's second frame through the hold and the pummel (the game's frames of
    // sp_pickel_steve_grab_f 405 .. 480: in front of Fox, its rails across the screen); the throw breaks it (484: its pieces fly; not drawn, divergence
    // ult.pickel.fence-break). Turned as his pieces are (pk_root: its rails along the model's z, across the screen). Presentation only. SM_ULT_PKFENCE_OFF=1: none.
    const bool fenced = (x->status == UST_CATCH_PULL && x->status_frame >= 2) || x->status == UST_CATCH_DASH_PULL || x->status == UST_CATCH_WAIT || x->status == 0x3D;
    if (fenced && x->catch_target >= 0 && x->catch_target < w->nentities && !getenv("SM_ULT_PKFENCE_OFF")) {
        const Entity *vt = &w->entities[x->catch_target];
        RmMtx34 fr = pk_root(vt->posture.pos.x, vt->posture.pos.y, e->posture.facing);   // (on its own origin, its floor on his)
        fr.m[2][3] = envf_fence_z();
        ult_draw_rest(m, "pickel/fence", slot, &fr, 1.0F, NULL, false, v, PKD_FLOOR);
    }
    // the elytra: its model stands in his model's space (its Attach bone at his chest's rest place), carried by his chest's
    // move from its rest (world x its bind's inverse)
    s32 bust = model_bone(&fe->m.m, "bust");
    if (bust >= 0 && (x->status == UST_PK_HI_WAIT || x->status == UST_PK_HI_GLIDING || x->status == UST_PK_HI_LANDING)) {
        RmMtx34 inv = mtx34_inverse(&fe->m.m.bone[bust].bind);
        RmMtx34 dm = mtx34_mul(&world[bust], &inv);
        s_pk_motion = 0;   // (its motions: special_air_hi_start, the wings opening, and _end)
        s_pk_frame = x->status == UST_PK_HI_WAIT ? (f32)x->status_frame : 1000.0F;
        ult_draw_rest(m, "pickel/wing", slot, &dm, 1.0F, NULL, false, v, 0);
    }
}

// His weapons: the minecart, the anvil, the down smash's lava and the down tilt's fire (the lava's model, smaller: the
// game's is an effect). False when the weapon isn't his.
static bool ult_draw_pickel_article(Models *m, const World *w, const World *prev, f32 alpha, s32 i, s32 costume, const MeshView *v)
{
    const Entity *e = &w->entities[i];
    const char *art = NULL;
    f32 scale = 1.0F;
    switch (e->art.kind) {
    case ULT_WK_PICKEL_TROLLEY: art = "pickel/trolley"; break;
    case ULT_WK_PICKEL_FORGE: art = "pickel/forge"; break;
    case ULT_WK_PICKEL_MELT: art = "pickel/melt", scale = ult_vl(w, e, "param_melt", "melt_scale"); break;
    case ULT_WK_PICKEL_FIRE: return true;   // (an effect in the game: pickel_fire effect_attacklw3 PICKEL_FIRE / _FIRE_SOOT on its top; the lava model stood in for it and read as lava, 2026-12-08 playtest)
    case ULT_WK_PICKEL_BLAST: return true;   // (an effect)
    default: return false;
    }
    bool lerp;
    RmMtx34 ar = article_root(w, prev, alpha, i, e->posture.facing, &lerp);
    RmMtx34 root = pk_root(ar.m[0][3], ar.m[1][3], e->posture.facing);
    if (e->art.kind == ULT_WK_PICKEL_MELT) {   // the lava's own motion (its list's attack_lw4: the flow's meshes shown in turn, scaled); at rest all
        s_pk_motion = 0;                                                       // its meshes showed at once, a 24-unit block in front of him (sp_pickel_steve_moves_fx 845)
        s_pk_frame = (f32)ult_cart(e)->status_frame;
    }
    ult_draw_rest(m, art, costume >= 0 && costume < ULT_COSTUMES ? costume : 0, &root, scale > 0.0F ? scale : 1.0F, NULL, false, v,
                  e->art.kind == ULT_WK_PICKEL_MELT || e->art.kind == ULT_WK_PICKEL_FIRE ? PKD_CENTER | PKD_FLOOR : 0);
    return true;
}

// His pieces (sm_piece.h; ult_pickel_obj.c): blocks, TNT, the crafting table, the pressure plate and the redstone from
// it to its TNT. (The minecart's body and the anvil's top are their weapons' models.)
static void ult_draw_pickel_pieces(Models *m, const World *w, const MatchDesc *d, const MeshView *v)
{
    for (s32 i = 0; i < SM_MAX_PIECES; i++) {
        const Piece *p = piece_atc(w, i);
        if (!p || p->game != SM_GAME_ULTIMATE) continue;
        const Entity *o = p->owner >= 0 && p->owner < w->nentities ? &w->entities[p->owner] : NULL;
        if (o && (o->kind != SM_KIND_FIGHTER || o->game != SM_GAME_ULTIMATE)) o = NULL;
        s32 port = o ? o->fighter.port : -1;
        s32 slot = d && port >= 0 && port < SESSION_MAX_PLAYERS ? d->slot[port].costume : 0;
        if (slot < 0 || slot >= ULT_COSTUMES) slot = 0;
        Vec2 at = piece_pos(w, i, SM_GAME_ULTIMATE);
        RmMtx34 root = pk_root(at.x, at.y, 1);
        theme_gate(m, d, port);
        switch (p->kind) {
        case 0x1AE: {   // ITEM_KIND_PICKELOBJECT: its material's mesh at its wear (hp against its material's)
            u32 mat = p->words[4] < 4 ? p->words[4] : 0;
            static const char *const kHp[4] = { "hp_grade_1", "hp_wood", "hp_stone", "hp_iron" };
            f32 mx = o ? ult_vl(w, o, "param_pickelobject", kHp[mat]) : 0.0F;
            s32 k = mx > 0.0F ? (s32)((1.0F - p->hp / mx) * 10.0F) : 0;
            if (k < 0) k = 0;
            if (k > 10) k = 10;
            char key[32];
            snprintf(key, sizeof key, "%s_%02d", kPkBlock[mat], (int)k);
            ult_draw_rest(m, "item:pickelobject", 0, &root, 1.0F, key, false, v, PKD_FLOOR | PKD_CENTER);
            break;
        }
        case 0x1AF: ult_draw_rest(m, "item:pickelbomb", 0, &root, 1.0F, NULL, false, v, PKD_FLOOR | PKD_CENTER); break;   // ITEM_KIND_PICKELBOMB
        case 0x235: {   // the crafting table, posed by its "wait" (the trace's item motion, sp_pickel_steve_craft_mined: at rest the model is twice the game's size)
            if (s_hide_table) break;   // (a trailer shot's `hide table`)
            UltFighterEntry *te = ult_entry_at(m, "pickel/table", slot, true);
            if (te) s_pk_motion = article_motion(te, 0x47dee83e5ull), s_pk_frame = 0.0F;
            RmMtx34 troot = root;
            troot.m[2][3] = o ? ult_vl(w, o, "param_table", "entry_pos_z") : 0.0F;   // (behind him: param_table entry_pos_z, the trace's item z -10)
            ult_draw_rest(m, "pickel/table", slot, &troot, 1.0F, "table", false, v, PKD_FLOOR);
            break;
        }
        case 0x233: {   // the plate, and the redstone back to its TNT (pkobj PW_TNT: the TNT's slot + 1)
            ult_draw_rest(m, "pickel/plate", slot, &root, 1.0F, NULL, false, v, PKD_FLOOR);
            const Piece *t = p->words[1] > 0 ? piece_atc(w, (s32)p->words[1] - 1) : NULL;
            if (!t || t->kind != 0x1AF) break;
            Vec2 tp = piece_pos(w, (s32)p->words[1] - 1, SM_GAME_ULTIMATE);
            f32 dx = tp.x - at.x, step = 3.0F;
            s32 n = (s32)((dx < 0.0F ? -dx : dx) / step);
            for (s32 k = 1; k < n && k < 64; k++) {
                RmMtx34 r = pk_root(at.x + (dx < 0.0F ? -step : step) * (f32)k, at.y, 1);
                ult_draw_rest(m, "pickel/stone", slot, &r, 1.0F, NULL, false, v, PKD_FLOOR);
            }
            break;
        }
        default: break;
        }
    }
    m->theme_draw = true;
}

// The article folder (fighter/<name>/model/<article>) of each template special's shot (ult_ft_tmpl.c kMoves,
// ULT_WK_TMPL_SHOT), per special: neutral, side, up, down. The names are the game's (WEAPON_KIND_<FIGHTER>_*,
// FIGHTER_<FIGHTER>_GENERATE_ARTICLE_*), listed where the article has a mesh; a shot whose article is an
// effect in the game (Mario's and Luigi's fireballs, the Hero's Frizz, Pikachu's and Pichu's thunder jolt and
// Pit's arrows are a skeleton whose model names no mesh; Samus's charge shot, PK Fire, the hadoken and the
// lasers have no model folder) or an item (Mega Man's metal blade) stays in the debug shapes. Tier 4 (from the
// archive's folders and lua_const.rs's names; claim ult.model.article-models).
static const struct { const char *fighter, *art[4]; } kUltShotArticle[] = {
    { "mariod", { "drcapsule" } },        { "samus", { NULL, "missile" } },
    { "samusd", { NULL, "missile" } },    { "rockman", { NULL, "crashbomb" } },
    { "sheik", { "needle" } },            { "snake", { "grenade", "nikitamissile" } },
    { "link", { "bowarrow", "boomerang" } }, { "younglink", { "bowarrow", "boomerang" } },
    { "toonlink", { "bowarrow", "boomerang" } }, { "inkling", { NULL, NULL, NULL, "splashbomb" } },
    { "yoshi", { NULL, NULL, "tamago" } }, { "diddy", { "peanuts" } },
    { "robot", { NULL, NULL, NULL, "gyro" } }, { "krool", { "ironball", "crown" } },
    { "simon", { "axe", "cross" } },      { "richter", { "axe", "cross" } },
    { "master", { "arrow1" } },           { "popo", { "iceshot" } },
    { "nana", { "iceshot" } },            // (Popo's article)
};

// Which special fired a template shot: the owner's special status when the shot is first seen (it fires during
// that special), kept per shot (Link.serial and its birth tick) for the shot's life; the first special with an
// article when it can't be told.
static s32 ult_shot_slot(Models *m, const World *w, const Entity *e, s32 row)
{
    const UltArticle *a = ult_cart(e);
    for (u32 k = 0; k < SM_ARRAY_COUNT(m->shot_slot); k++)
        if (m->shot_slot[k].serial == e->link.serial + 1 && m->shot_slot[k].born == a->born) return m->shot_slot[k].slot;
    s32 slot = -1, own = e->link.owner >= 0 ? (s32)(e->link.owner & 0xFF) : -1;
    if (own >= 0 && own < w->nentities && w->entities[own].kind == SM_KIND_FIGHTER && w->entities[own].game == SM_GAME_ULTIMATE) {
        s32 st = ult_cext(&w->entities[own])->status;
        if (st >= UST_SPECIAL_N && st <= UST_SPECIAL_LW && kUltShotArticle[row].art[st - UST_SPECIAL_N]) slot = st - UST_SPECIAL_N;
    }
    if (slot < 0) {
        for (s32 k = 0; k < 4 && slot < 0; k++)
            if (kUltShotArticle[row].art[k]) slot = k;
        return slot;   // (not kept: the owner may yet show its special)
    }
    u32 k = m->shot_next++ % SM_ARRAY_COUNT(m->shot_slot);
    m->shot_slot[k].serial = e->link.serial + 1, m->shot_slot[k].born = a->born, m->shot_slot[k].slot = (s8)slot;
    return slot;
}

// Ultimate's weapons of a World (ult_article.h): each one's own model (fighter/<owner>/model/<article>/c0N, the
// owner's costume) at the weapon's root (article_root), playing its motion (the weapon's motion kind, else its
// list's first) at its motion frame, looping. Fox's blaster bullet is an effect in the game (no model); the
// template specials' shots take their special's article (kUltShotArticle).
// The air tethers' ropes (family C props: Joker's wire rope, Lucas's Rope Snake, Ivysaur's vine, Isabelle's fishing line; claim ult.props.tether-rope-draw). Their
// rest chain lies folded at the model's origin and the motion the sim gives them ("wait") keeps it there: the game lays the rope by its own code (unread), and its
// frames show a straight thin line from the hand to the ledge while the owner hangs and reels in (sp_jack_tether 471). Drawn here as the samus beam is
// (ult_lay_chain): the model's longest pose among its own clips (Joker's special_hi_pull frame 0: 98 units along +z) turned so that chain runs from the owner's
// rope joint (the prop row's) to the ledge point and stretched to that distance. Presentation only.
typedef struct RopeStretch { const void *fe; s32 mi; f32 frame, d[3]; } RopeStretch;

static bool ult_rope_stretch(UltFighterEntry *fe, s32 *mi, f32 *frame, f32 d[3])
{
    static RopeStretch cache[16];
    static RmMtx34 tw[1024];
    for (u32 i = 0; i < SM_ARRAY_COUNT(cache); i++)
        if (cache[i].fe == fe) {
            *mi = cache[i].mi, *frame = cache[i].frame;
            memcpy(d, cache[i].d, sizeof cache[i].d);
            return cache[i].mi >= 0;
        }
    RopeStretch best = { fe, -1, 0.0F, { 0.0F, 0.0F, 0.0F } };
    f32 bl = 1.0F;   // (a chain shorter than a unit is not a rope)
    for (u32 k = 0; k < fe->m.nmotions && fe->m.m.nbones <= 1024; k++) {
        const f32 len = ult_fighter_motion_length(&fe->m, (s32)k);
        for (f32 fr = 0.0F; fr <= len; fr += 1.0F) {
            if (!ult_fighter_demo_pose(&fe->m, (s32)k, fr, 0.0F, tw)) break;
            for (u32 b = 0; b < fe->m.m.nbones; b++) {
                const f32 x = tw[b].m[0][3], y = tw[b].m[1][3], z = tw[b].m[2][3], l = x * x + y * y + z * z;
                if (l > bl * bl * 1.001F) bl = sqrtf(l), best.mi = (s32)k, best.frame = fr, best.d[0] = x, best.d[1] = y, best.d[2] = z;   // (the first frame of a held pose: a hair longer later is the same pose)
            }
        }
    }
    for (u32 i = 0; i < SM_ARRAY_COUNT(cache); i++)
        if (!cache[i].fe) { cache[i] = best; break; }
    *mi = best.mi, *frame = best.frame;
    memcpy(d, best.d, sizeof best.d);
    return best.mi >= 0;
}

// The pose a rope is laid from (ult_rope_lay_joints): its rest pose when that is about as long as its longest clip pose (the vine and the whip rest straight along
// +z with each link's mesh along its joint's z; the vine's special_hi lays the joints along -x but turns them so their links point at the camera), else that clip
// pose (the Rope Snake's wait). *mi -1: the rest pose. world gets the pose in the model's space; d the chain's far joint in it.
static bool ult_rope_chain(UltFighterEntry *fe, s32 *mi, f32 *frame, f32 d[3], RmMtx34 *world)
{
    if (fe->m.m.nbones > 1024) return false;
    const bool clip = ult_rope_stretch(fe, mi, frame, d);
    const f32 cl = clip ? sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) : 0.0F;
    ult_model_rest_world(&fe->m.m, world);
    f32 rl = 0.0F, rd[3] = { 0.0F, 0.0F, 0.0F };
    for (u32 b = 0; b < fe->m.m.nbones; b++) {
        const f32 x = world[b].m[0][3], y = world[b].m[1][3], z = world[b].m[2][3], l = sqrtf(x * x + y * y + z * z);
        if (l > rl) rl = l, rd[0] = x, rd[1] = y, rd[2] = z;
    }
    if (rl >= 1.0F && rl >= 0.95F * cl) {
        *mi = -1, *frame = 0.0F;
        memcpy(d, rd, sizeof rd);
        return true;
    }
    return clip && ult_fighter_demo_pose(&fe->m, *mi, *frame, 0.0F, world);
}

// The rope's joints laid from the owner's joint p0 to the far end p1 (PB-W-U-TETHERDRAW, claim ult.tether.rope-lay; it replaces the whole-model stretch, which drew
// the Rope Snake's head and the vine drawn out along the span). The rope's pose (ult_rope_chain), along d, gives the links: each joint's place along d is spread over the
// span, its place beside d kept, while every joint keeps its own turn and size (only the skinned links between joints stretch, as the game's rope does); the last
// `head` units of the chain keep their own length, ending at p1 (the snake's head on the ledge). The span is straight (the game's ropes hang taut from the ledge;
// Ivysaur's vine hooks over the corner, not drawn). world (the model's space, posed) is rewritten in the world's space.
static bool ult_rope_lay_joints(UltFighterEntry *fe, const f32 d[3], const f32 p0[3], const f32 p1[3], f32 head, RmMtx34 *world)
{
    const f32 dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const f32 sx = p1[0] - p0[0], sy = p1[1] - p0[1], sl = sqrtf(sx * sx + sy * sy);
    if (dl < 1.0F || sl < 1e-3F) return false;
    const f32 z[3] = { d[0] / dl, d[1] / dl, d[2] / dl };   // the model's chain direction, then a frame (x, y, z) of the model's space round it
    const f32 hnt[3] = { fabsf(z[1]) < 0.9F ? 0.0F : 1.0F, fabsf(z[1]) < 0.9F ? 1.0F : 0.0F, 0.0F };
    f32 x[3] = { hnt[1] * z[2] - hnt[2] * z[1], hnt[2] * z[0] - hnt[0] * z[2], hnt[0] * z[1] - hnt[1] * z[0] };
    const f32 xl = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    for (int r = 0; r < 3; r++) x[r] /= xl;
    const f32 y[3] = { z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0] };
    // the span's frame: A along it, N beside it in the screen's plane, D the world's depth; the model's (x, y, z) go to (D, -N, A)
    const f32 A[3] = { sx / sl, sy / sl, 0.0F }, N[3] = { -sy / sl, sx / sl, 0.0F }, D[3] = { 0.0F, 0.0F, 1.0F };
    const f32 hd = head < dl * 0.5F ? head : dl * 0.5F, body = dl - hd, reach = sl > hd ? sl - hd : 0.0F;
    for (u32 b = 0; b < fe->m.m.nbones; b++) {
        RmMtx34 *mw = &world[b];
        const f32 q[3] = { mw->m[0][3], mw->m[1][3], mw->m[2][3] };
        const f32 qa = q[0] * z[0] + q[1] * z[1] + q[2] * z[2], qx = q[0] * x[0] + q[1] * x[1] + q[2] * x[2], qy = q[0] * y[0] + q[1] * y[1] + q[2] * y[2];
        const f32 at = qa <= 0.0F ? qa : qa >= body ? reach + (qa - body) : qa * reach / body;   // (its place along the span)
        f32 R[3][3], m3[3][3];   // R = [D -N A] [x y z]^T: the model's chain frame onto the span's (right-handed: D x -N = A)
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) R[r][c] = D[r] * x[c] - N[r] * y[c] + A[r] * z[c];
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) m3[r][c] = R[r][0] * mw->m[0][c] + R[r][1] * mw->m[1][c] + R[r][2] * mw->m[2][c];
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) mw->m[r][c] = m3[r][c];
            mw->m[r][3] = p0[r] + A[r] * at - N[r] * qy + D[r] * qx;
        }
    }
    return true;
}

// Each rope's shape on the span (fitted to the game's frames, claim ult.tether.rope-lay): `head` (the chain's end kept at its own length), `back` (the end short
// of the lasso's end along the span: the Rope Snake's head bites the ledge's corner, its mesh reaching past its last joint; sp_lucas_tether_a 470).
static void ult_rope_shape(s32 kind, f32 *head, f32 *back)
{
    *head = 0.0F, *back = 0.0F;
    if (kind == ULT_WK_LUCAS_HIMOHEBI2) *head = 3.0F, *back = 2.0F;
}

static bool ult_rope_lay(const World *w, const Entity *e, UltFighterEntry *fe, u64 joint, RmMtx34 *world, RmMtx34 *root, s32 *mi, f32 *frame)
{
    const Entity *ow = world_entity((World *)w, e->art.spawner);
    Vec3 hp;
    f32 d[3], tip[2];
    if (!ow || ow->kind != SM_KIND_FIGHTER || ow->game != SM_GAME_ULTIMATE) return false;
    const UltExt *xo = ult_cext(ow);
    const bool old = getenv("SM_ULT_NOTETHERLAY") != NULL;   // (the whole model stretched straight while he hangs, as before PB-W-U-TETHERDRAW)
    if (old && xo->status != UST_AIR_LASSO_HANG && xo->status != UST_AIR_LASSO_REWIND) return false;
    if (!ult_tether_tip(w, ow, tip) || !ult_joint_world(w, ow, joint, &hp)) return false;
    if (old ? !ult_rope_stretch(fe, mi, frame, d) || !ult_fighter_demo_pose(&fe->m, *mi, *frame, 0.0F, world) : !ult_rope_chain(fe, mi, frame, d, world)) return false;
    const float p0[3] = { hp.x, hp.y, hp.z }, p1[3] = { tip[0], tip[1], hp.z };
    if (!old) {
        f32 head, back;
        ult_rope_shape(e->art.kind, &head, &back);
        const f32 sx = p1[0] - p0[0], sy = p1[1] - p0[1], sl = sqrtf(sx * sx + sy * sy), k = sl > back + 1.0F ? (sl - back) / sl : 1.0F;
        const float pe[3] = { p0[0] + sx * k, p0[1] + sy * k, p1[2] };
        if (!ult_rope_lay_joints(fe, d, p0, pe, head, world)) return false;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++) root->m[r][c] = r == c ? 1.0F : 0.0F;
        return true;
    }
    const f32 dl = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const f32 z[3] = { d[0] / dl, d[1] / dl, d[2] / dl };   // the model's chain direction, then a frame (x, y, z) of the model's space round it
    const f32 hnt[3] = { fabsf(z[1]) < 0.9F ? 0.0F : 1.0F, fabsf(z[1]) < 0.9F ? 1.0F : 0.0F, 0.0F };
    f32 x[3] = { hnt[1] * z[2] - hnt[2] * z[1], hnt[2] * z[0] - hnt[0] * z[2], hnt[0] * z[1] - hnt[1] * z[0] };
    const f32 xl = sqrtf(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    for (int r = 0; r < 3; r++) x[r] /= xl;
    const f32 y[3] = { z[1] * x[2] - z[2] * x[1], z[2] * x[0] - z[0] * x[2], z[0] * x[1] - z[1] * x[0] };
    float lay[3][4];
    if (!ult_lay_chain(p0, p1, dl, lay)) return false;
    for (int r = 0; r < 3; r++) {   // root = lay * (the model's frame as rows: chain direction -> +z)
        for (int c = 0; c < 3; c++) root->m[r][c] = lay[r][0] * x[c] + lay[r][1] * y[c] + lay[r][2] * z[c];
        root->m[r][3] = lay[r][3];
    }
    return true;
}

// Zero Suit Samus's Plasma Wire (claim ult.tether.rope-lay): her air grab's script makes the whip (szerosuit_whip, a script article: no entity), but the whip's
// motion list has no air grab or hang clip (its tether is its own native code), so the script-article rule drew nothing from the throw to the reel-in, where the
// game's frames show the whip from her hand to the lasso's end and on to the ledge (sp_szerosuit_tether 466 .. 500). Drawn here from the throw (the script's
// article made) and through the hang and the reel-in: the whip's rest pose laid from her HaveR to that end (ult_rope_lay_joints). Presentation only;
// SM_ULT_NOTETHERLAY=1 turns it off.
static void ult_draw_tether_whip(Models *m, const World *w, const Entity *e, const char *owner, UltFighterEntry *fe, const RmMtx34 *world, s32 costume, const MeshView *v)
{
    if (strcmp(owner, "szerosuit") || getenv("SM_ULT_NOTETHERLAY")) return;
    const UltExt *x = ult_cext(e);
    if (x->status != UST_AIR_LASSO && x->status != UST_AIR_LASSO_HANG && x->status != UST_AIR_LASSO_REWIND) return;
    if (x->status == UST_AIR_LASSO) {   // (from the script's generate_article of the whip)
        UltWmodelScript sa[4];
        const u32 n = ult_wmodel_script_articles(w, e, owner, sa);
        bool made = false;
        for (u32 i = 0; i < n; i++) made |= !strcmp(sa[i].article, "whip");
        if (!made) return;
    }
    f32 tip[2];
    const s32 hand = model_bone(&fe->m.m, "haver");
    if (hand < 0 || !ult_tether_tip(w, e, tip)) return;
    const s32 slot = costume >= 0 && costume < ULT_COSTUMES ? costume : 0;
    UltFighterEntry *we = ult_entry_at(m, "szerosuit/whip", slot, true);
    if (!we && slot) we = ult_entry_at(m, "szerosuit/whip", 0, true);
    if (!we || !we->m.m.nbones || we->m.m.nbones > 1024) return;
    // (its rest pose: the whip straight along +z, Plasmawhip1 .. 9 to 50.2 at full size; its clips fold or scale it)
    static RmMtx34 ww[1024];
    ult_model_rest_world(&we->m.m, ww);
    const RmMtx34 *end = &ww[we->m.m.nbones - 1];
    f32 d[3] = { end->m[0][3], end->m[1][3], end->m[2][3] };
    for (u32 b = 0; b < we->m.m.nbones; b++)
        if (ww[b].m[2][3] > d[2]) d[0] = ww[b].m[0][3], d[1] = ww[b].m[1][3], d[2] = ww[b].m[2][3];
    const f32 p0[3] = { world[hand].m[0][3], world[hand].m[1][3], world[hand].m[2][3] }, p1[3] = { tip[0], tip[1], p0[2] };
    if (!ult_rope_lay_joints(we, d, p0, p1, 0.0F, ww)) return;
    ult_draw_posed(m, we, ww, -1, 0.0F, 0.0F, v);
}

// The Pokemon Trainer behind his Pokemon (claim ult.ptrainer.trainer-body; divergence ult.ptrainer.trainer-place): the game's Trainer is a weapon of the Pokemon
// (fighter/ptrainer/model/ptrainer) standing in the background, which the sim does not make. Drawn here: his model in the Pokemon's costume slot on the stage's
// lowest floor ULT_PT_Z behind the fighters' plane, facing the camera. Where he stands follows his lua (lua2cpp_ptrainer ptrainer_ptrainer WAIT / RUN / TURN,
// param_ptrainer; claim ult.ptrainer.trainer-follow): he starts on his port's Trainer point of the stage (Final Destination's LVD PTrainerRange: -22.5, 7.5, -7.5, 22.5),
// stays while his Pokemon is within run_distance (75), else runs toward it until it is within run_stop_distance (15), and turns toward it by 0 / 16 / 32 degrees
// (turn_angle_near / _max) as it is nearer than turn_dist_near (15), turn_dist_max (35) or further. That place is kept from tick to tick here (as the camera's is),
// stepped once per sim tick and set again after a jump in time (a seek, a rollback past it). His motion list's wait loops on the match clock, run_r / run_l
// while he runs, p_change through the Pokemon Change. Not modelled: his short wander (move_l / move_r every 120 .. 360 frames), the range's ends of other stages
// than the floor's, the reactions, the taunts and his voice. SM_ULT_PTOLD=1 draws him the old way (under the Pokemon).
#define ULT_PT_Z (-22.0F)
static bool floor_below(const Stage *st, f32 x, f32 y, f32 up, f32 *gy, s32 *line);
static s32 ult_pt_motion(UltFighterEntry *fe, const char *const *names)
{
    for (; *names; names++) {
        const s32 mi = ult_fighter_model_motion(&fe->m, *names);
        if (mi >= 0) return mi;
    }
    return -1;
}

typedef struct UltPtFollow {
    u32 tick;   // the sim tick it was stepped to (0: not placed)
    f32 x;      // where he stands
    f32 dir;    // his turn toward the Pokemon, degrees (+: toward +x)
    s8 run;     // running: -1 left, +1 right, 0 not
} UltPtFollow;
static UltPtFollow s_pt_follow[SM_MAX_PORTS];

// One port's Trainer stepped to `tick` (lua2cpp_ptrainer WAIT / RUN / RUN_STOP / TURN; param_ptrainer of fighter/ptrainer/param/vl.prc)
static f32 ult_pt_follow(UltPtFollow *f, s32 port, f32 px, f32 lo, f32 hi, u32 tick)
{
    static const f32 kPoint[4] = { -22.5F, 7.5F, -7.5F, 22.5F };   // (end_common.lvd PTrainerRange trainers, by port)
    const f32 run_distance = 75.0F, run_stop = 15.0F, near = 15.0F, far = 35.0F, a_near = 16.0F, a_max = 32.0F, turn_step = 64.0F / 12.0F, run_speed = 1.6F;
    if (!f->tick || tick < f->tick || tick > f->tick + 120u) {   // (the first draw, or a jump in time: placed afresh)
        f32 x = kPoint[port & 3];
        f->x = x < lo ? lo : x > hi ? hi : x;
        f->dir = 0.0F, f->run = 0, f->tick = tick ? tick : 1u;
    }
    for (; f->tick < tick; f->tick++) {
        const f32 d = px - f->x, ad = sm_absf(d);
        if (!f->run && ad >= run_distance) f->run = d < 0.0F ? -1 : 1;
        if (f->run) {
            f->x += (f32)f->run * run_speed;
            if (sm_absf(px - f->x) < run_stop || (px - f->x) * (f32)f->run < 0.0F || f->x <= lo || f->x >= hi) f->run = 0;
            if (f->x < lo) f->x = lo;
            if (f->x > hi) f->x = hi;
        }
        const f32 want = (ad < near ? 0.0F : ad < far ? a_near : a_max) * (d < 0.0F ? -1.0F : 1.0F);
        f->dir += want > f->dir + turn_step ? turn_step : want < f->dir - turn_step ? -turn_step : want - f->dir;
    }
    return f->x;
}

static void ult_draw_ptrainer(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    if (!world_stage(w)) return;
    const Stage st = world_stage_view(w);
    for (s32 p = 0; p < SM_MAX_PORTS; p++) {
        const Entity *a = player_active_c(w, p);
        if (!a || a->kind != SM_KIND_FIGHTER || a->game != SM_GAME_ULTIMATE || w->rules.out[p] || !split_draws(w, a)) continue;
        const UltChar *c = ult_char(w, a);
        const char *pn = c ? c->base.name : NULL;
        if (!pn || (strcmp(pn, "pzenigame") && strcmp(pn, "pfushigisou") && strcmp(pn, "plizardon"))) continue;
        const s32 costume = body_costume(d, w, a);
        CostumeRef cr;
        const s32 slot = costume_ref(m, MGAME_ULTIMATE, kind_by_name(MGAME_ULTIMATE, pn), costume, &cr) && cr.name ? cr.slot : costume;
        UltFighterEntry *fe = ult_entry_at(m, "ptrainer/ptrainer", slot >= 0 && slot < ULT_COSTUMES ? slot : 0, true);
        if (!fe && slot) fe = ult_entry_at(m, "ptrainer/ptrainer", 0, true);
        if (!fe || !fe->m.m.nbones) continue;
        // where: under the Pokemon's x on the stage's lowest floor (the main stage under the platforms), clamped onto that floor
        f32 px = a->posture.pos.x;
        const s32 ai = (s32)(a - w->entities);
        if (prev && alpha < 1.0F && ai < prev->nentities && prev->entities[ai].kind == a->kind && sm_absf(prev->entities[ai].posture.pos.x - px) < 20.0F)
            px = prev->entities[ai].posture.pos.x + (px - prev->entities[ai].posture.pos.x) * alpha;
        f32 lo = 1e9F, hi = -1e9F, gy = 0.0F, ly = 1e9F;
        for (s32 l = 0; l < st.nlines; l++) {
            if (st.lines[l].kind != SM_LINE_FLOOR || stage_line_absent(&st, l)) continue;
            for (s32 k = 0; k < stage_line_nsegs(&st, l); k++) {
                const Vec2 s0 = stage_line_vert(&st, l, k), s1 = stage_line_vert(&st, l, k + 1);
                const f32 my = s0.y < s1.y ? s0.y : s1.y;
                if (my > ly + 0.5F) continue;
                if (my < ly - 0.5F) ly = my, lo = 1e9F, hi = -1e9F;
                if (s0.x < lo) lo = s0.x;
                if (s1.x < lo) lo = s1.x;
                if (s0.x > hi) hi = s0.x;
                if (s1.x > hi) hi = s1.x;
            }
        }
        if (lo > hi) continue;
        const f32 margin = (hi - lo) > 30.0F ? 10.0F : 0.0F;
        f32 tx = px < lo + margin ? lo + margin : px > hi - margin ? hi - margin : px;
        static int old_pt = -1;
        if (old_pt < 0) old_pt = getenv("SM_ULT_PTOLD") != NULL;
        UltPtFollow *pf = &s_pt_follow[p];
        if (!old_pt) tx = ult_pt_follow(pf, p, a->posture.pos.x, lo + margin, hi - margin, (u32)w->tick);
        if (!floor_below(&st, tx, ly + 1.0F, 1.0F, &gy, NULL)) gy = ly;
        // what: the change, running, else waiting
        static const char *const kWait[] = { "wait", NULL }, *const kRunR[] = { "run_r", NULL }, *const kRunL[] = { "run_l", NULL }, *const kChange[] = { "p_change", NULL };
        const UltExt *x = ult_cext(a);
        s32 mi = -1;
        f32 fr = 0.0F;
        const s32 sts = x->status;
        if (sts == UST_SPECIAL_LW || sts < 0 || (sts == 482 && x->prev_status == 0)) {   // (479 leaving, the limbo, 482 arriving: 11 + 13 records apart, claim ult.ptrainer.change)
            mi = ult_pt_motion(fe, kChange);
            fr = sts == UST_SPECIAL_LW ? (f32)x->status_frame : sts < 0 ? 11.0F + (f32)x->status_frame : 24.0F + (f32)x->status_frame;
            if (mi >= 0 && fr >= ult_fighter_motion_length(&fe->m, mi)) mi = -1;
        }
        const bool run = old_pt ? (sts == UST_DASH || sts == UST_RUN || sts == UST_TURN_DASH || sts == UST_TURN_RUN) : pf->run != 0;
        if (mi < 0 && run) mi = ult_pt_motion(fe, (old_pt ? a->posture.facing < 0 : pf->run < 0) ? kRunL : kRunR);
        if (mi < 0) mi = ult_pt_motion(fe, kWait);
        if (mi >= 0 && fr == 0.0F) {
            const f32 len = ult_fighter_motion_length(&fe->m, mi);
            fr = len > 1.0F ? fmodf((f32)w->tick + alpha, len - 1.0F) : 0.0F;   // (looping on the match clock)
        }
        // turned toward the camera, a quarter of the way toward his Pokemon (running: toward where it runs)
        const f32 dx = run ? (f32)a->posture.facing : px - tx;
        // (the model at no turn faces -x: a quarter turn faces the camera, then the turn toward his Pokemon; the run clips turn him themselves)
        const f32 yaw = old_pt ? (run ? (dx < 0.0F ? -1.2F : 1.2F) : sm_absf(dx) < 2.0F ? 0.0F : dx < 0.0F ? -0.45F : 0.45F) : 1.5707963F + (run ? 0.0F : pf->dir * 0.017453292F);
        const f32 cy = cosf(yaw), sy = sinf(yaw);
        RmMtx34 root = { { { cy, 0.0F, sy, tx }, { 0.0F, 1.0F, 0.0F, gy }, { -sy, 0.0F, cy, ULT_PT_Z } } };
        s_pk_motion = mi;
        s_pk_frame = fr;
        ult_draw_rest(m, fe->name, fe->costume, &root, 1.0F, NULL, false, v, 0);
    }
}

// Inkling's Splat Roller on its rider (claim ult.inkling.roller-draw, PB-U-INKLING): the game's roller weapon keeps a place of its own that does not follow her
// (the trace's item place is the stale spawn place in START and wanders in the walk: divergence ult.inkling.roller-pose), and its model is drawn on her: its
// motions (Have, Neck, Roll) are laid out in her model space. Drawn at that place, ours rolled about the stage on its own. Here the posed model turns to the
// rider's facing and is moved so that its Neck lands where the sim puts the Neck its attacks ride (ult_article_joint_pos: the motion's pose less the body
// motion's root move, fitted to sp_inkling_roller), between the last two ticks as the bodies are. SM_ULT_ROLLERPOS=1: drawn at its own place.
static void ult_roller_on_rider(const World *w, const World *prev, f32 alpha, const Entity *e, UltFighterEntry *fe, RmMtx34 *world)
{
    const Entity *own = world_entity((World *)w, e->art.spawner);
    if (!own || own->kind != SM_KIND_FIGHTER) return;
    const u64 hn = ult_h40("neck");
    s32 nb = -1;
    for (u32 q = 0; q < fe->m.m.nbones && nb < 0; q++)
        if (fe->m.m.bone[q].hash == hn) nb = (s32)q;
    f32 p[3];
    if (nb < 0 || !ult_article_joint_pos(w, own, ULT_INKLING_ARTICLE_ROLLER, hn, p)) return;
    const s32 oi = (s32)(own - w->entities);
    if (prev && alpha < 1.0F && oi < prev->nentities && prev->entities[oi].kind == SM_KIND_FIGHTER && prev->entities[oi].link.serial == own->link.serial) {
        f32 q[3];
        if (ult_article_joint_pos(prev, &prev->entities[oi], ULT_INKLING_ARTICLE_ROLLER, hn, q))
            for (int k = 0; k < 3; k++) p[k] = q[k] + (p[k] - q[k]) * alpha;
    }
    if ((own->posture.facing < 0) != (e->posture.facing < 0)) {   // (the rider's facing: a half turn about the vertical through the model's root)
        const f32 px = world[0].m[0][3], pz = world[0].m[2][3];
        for (u32 b = 0; b < fe->m.m.nbones; b++) {
            for (int k = 0; k < 3; k++) world[b].m[0][k] = -world[b].m[0][k], world[b].m[2][k] = -world[b].m[2][k];
            world[b].m[0][3] = 2.0F * px - world[b].m[0][3], world[b].m[2][3] = 2.0F * pz - world[b].m[2][3];
        }
    }
    const f32 dx = p[0] - world[nb].m[0][3], dy = p[1] - world[nb].m[1][3], dz = p[2] - world[nb].m[2][3];
    for (u32 b = 0; b < fe->m.m.nbones; b++) world[b].m[0][3] += dx, world[b].m[1][3] += dy, world[b].m[2][3] += dz;
}

#define ULT_BALLOON_LEAN 0.54F   // (radians: Balloon Trip's pair, ult_draw_articles)
static void ult_draw_articles(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    static RmMtx34 world[1024];
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_ARTICLE || e->game != SM_GAME_ULTIMATE || !split_draws(w, e)) continue;
        const UltArticle *a = ult_cart(e);
        const CharData *cd = world_char(w, e->fighter.chr);
        if (!a->visible || a->ended || !cd || !cd->name) continue;
        if (e->art.kind == ULT_WK_SAMUS_GBEAM || e->art.kind == ULT_WK_SAMUSD_GBEAM || e->art.kind == ULT_WK_TOONLINK_HOOKSHOT || e->art.kind == ULT_WK_TOONLINK_HOOKSHOT_HAND ||
            e->art.kind == ULT_WK_YOUNGLINK_HOOKSHOT || e->art.kind == ULT_WK_YOUNGLINK_HOOKSHOT_HAND)
            continue;   // (the grab articles: the beam is ult_draw_gbeam's, drawn by the owner's motion window; the hookshot's chain is not drawn, ult_vfx_models.c)
        // PT1221 (divergence ult.tantan.up-rope): Min Min's up special ropes are not drawn. The sim places them where she was when they were made (ult_ft_tantan_art_special_hi.inc: their places
        // are the recordings', the fists' only), so the rope model, laid out along its own axis, lay as a spring across her feet while the game's chain runs from her hand up to the
        // fist (sp_tantan_w50a_usp_air 456 / 470; the 2026-12-21 playtest's minmin-fox 4). SM_ULT_TANTAN_UPROPE=1: drawn as before.
        if ((e->art.kind == ULT_WK_TANTAN_SPIRALLEFT || e->art.kind == ULT_WK_TANTAN_SPIRALRIGHT) && !getenv("SM_ULT_TANTAN_UPROPE")) {
            const Entity *own = world_entity((World *)w, e->art.spawner);
            if (own && own->kind == SM_KIND_FIGHTER && ult_cext(own)->status >= 500 && ult_cext(own)->status <= 505) continue;
        }
        if (!strcmp(cd->name, "pickel")) {   // Steve's (ult_draw_pickel_article)
            s32 pp = article_port(w, e, e->fighter.chr);
            theme_gate(m, d, pp);
            if (ult_draw_pickel_article(m, w, prev, alpha, i, d && pp >= 0 && pp < SESSION_MAX_PLAYERS ? d->slot[pp].costume : 0, v)) continue;
        }
        const char *art = NULL;
        if (e->art.kind == ULT_WK_TMPL_SHOT) {   // (Fox's blaster bullet: an effect, no model)
            for (u32 k = 0; k < SM_ARRAY_COUNT(kUltShotArticle) && !art; k++) {
                if (strcmp(kUltShotArticle[k].fighter, cd->name)) continue;
                s32 slot = ult_shot_slot(m, w, e, (s32)k);
                art = slot >= 0 ? kUltShotArticle[k].art[slot] : NULL;
                if (!art) break;
            }
        }
        if (e->art.kind == ULT_WK_PIKMIN) {   // (a Pikmin: fighter/pikmin/model/<r y b w v> by its colour, param_pikmin_particular's row 0 .. 4; claim ult.model.pikmin-colours)
            static const char *const kCol[5] = { "r", "y", "b", "w", "v" };
            art = kCol[ult_cart(e)->pkw[0] % 5];
        }
        if (e->art.kind == ULT_WK_GW_FOOD) {   // (the Chef's food: one model folder per kind, fighter/gamewatch/model/<fish friedprawns ...>, not .../food; the kind is the MOVE motion's: 3 fish,
            // 4 fried_prawns; 1 and 2, which the sim does not serve, taken as sausage and steak. PT1219, claim ult.gamewatch.food-model)
            static const char *const kFood[5] = { "fish", "sausage", "steak", "fish", "friedprawns" };
            s32 fk = ult_cart(e)->pkw[0];
            art = kFood[fk >= 1 && fk <= 4 ? fk : 0];
        }
        if (e->art.kind == ULT_WK_KIRBY_STARMISSILE) art = "starmissile";   // (Kirby's star: the spit's, the swallow's and the let-go ability's; claim ult.kirby.star-model)
        // K. Rool's crown item (ITEM_KIND_KROOLCROWN): the Crownerang's model, fighter/krool/model/crown, held still in its end motion's first pose (its own item motions, fall /
        // landing / have / throw, are not in that model's list; the item's flashing before it goes is not drawn). Claim ult.krool.crown-item.
        // PT1221-INKKROOL (claim ult.krool.crown-item-model): the item's own model, item/kroolcrown (Root, Trans, Rot at 1.28 up, Have: the crown upright with its
        // rim on the floor; its motions carry no animation). The Crownerang's end pose lay the crown on its side half in the floor ("wedged in the stage", the
        // playtest of 2026-12-21, kingkrool-fox 2). SM_ULT_CROWN_ENDPOSE=1: as before
        const bool kcrown = e->art.kind == ULT_WK_KROOL_ITEMCROWN, kcrown_old = kcrown && getenv("SM_ULT_CROWN_ENDPOSE");
        if (kcrown) art = kcrown_old ? "crown" : "item:kroolcrown";
        if (e->art.kind == ULT_WK_MURABITO_HELMET) continue;   // (drawn with its owner, on his Head joint: ult_draw_murabito_helmet)
        if (e->art.kind == ULT_WK_INKLING_SQUID && !a->pkw[0]) continue;   // (her up special's and her scripts' squid: drawn with her, at her Trans, by its window, ult_draw_squid; the entrance's is drawn here)
        if (ult_wmodel_arrow_held(e)) continue;   // (drawn with its owner, on the bow's string)
        UltWmodelWorn worn;
        if (ult_wmodel_worn_now(e, &worn)) continue;   // (drawn with its owner, on its joint: ult_draw_worn_wmodel; a bomb in the hand)
        // Robin's spent Levin Sword and tome, Villager's Timber wood (R4-U-ITEMS' items 0x84 / 0x83 / 0x93): the items' own models, item/<name>/model/body (R5-U-MODELS)
        if (!art) art = ult_r4_item_model(e->art.kind);
        if (!art) art = ult_wmodel_model(cd->name, e->art.kind);   // (the weapons that are models of their own: arrows, needle, capsule, boomerangs, missiles; ult_vfx_models.c)
        const char *own = strcmp(cd->name, "nana") ? cd->name : "popo";
        char aown[32];
        const bool agent = !art && e->art.kind != ULT_WK_TMPL_SHOT && (art = ult_wmodel_agent_model(e->art.kind, aown, sizeof aown)) != NULL;   // (the agent rule: claim ult.model.agent-folder)
        if (agent) own = aown;
        {   // (a copying Kirby's weapon is the donor's: its folder is the donor's, fighter/link/model/bowarrow, not kirby/bowarrow; PB-U-KIRBY, claim ult.kirby.copy-weapon-scripts)
            const char *mo = art && !agent && !strcmp(cd->name, "kirby") ? ult_wmodel_model_owner(e->art.kind) : NULL;
            if (mo) own = mo;
        }
        s32 port = article_port(w, e, e->fighter.chr), ckind = cd->kind;
        if (e->art.kind == ULT_WK_YOSHI_TAMAGO) {
            // Yoshi's egg (WEAPON_KIND_YOSHI_TAMAGO; claim ult.yoshi.egg-model): fighter/yoshi/model/tamago whoever made it: the thrown egg (THROWED), the one Egg Lay's victim sits in
            // (HAVE, made by the victim: the trace's owner and spawner are the victim's), a copying Kirby's. In the colours of the match's Yoshi.
            art = "tamago", own = "yoshi";
            for (s32 k = 0; k < w->nentities; k++) {
                const Entity *f = &w->entities[k];
                const CharData *fc = f->kind == SM_KIND_FIGHTER && f->game == SM_GAME_ULTIMATE ? world_char(w, f->fighter.chr) : NULL;
                if (fc && fc->name && !strcmp(fc->name, "yoshi")) { port = f->fighter.port, ckind = fc->kind; break; }
            }
        }
        if (!art) continue;
        s32 costume = d && port >= 0 && port < SESSION_MAX_PLAYERS ? d->slot[port].costume : 0;
        CostumeRef r;
        s32 slot = costume_ref(m, MGAME_ULTIMATE, ckind, costume, &r) && r.slot < ULT_COSTUMES ? r.slot : 0;
        if (!strncmp(art, "item:", 5)) slot = 0;   // (an item's model has one colour, item/<name>/model/body/c00)
        char name[64];
        ult_article_name(name, sizeof name, own, art);
        UltFighterEntry *fe = ult_entry_at(m, name, slot, true);
        if (getenv("SM_ULT_ARTDRAWDBG"))
            fprintf(stderr, "artdraw t %u kind %d %s ready %d bones %u motions %u motion 0x%llx frame %.1f pos %.2f %.2f\n", (unsigned)w->tick, (int)e->art.kind, name, fe != NULL,
                    fe ? fe->m.m.nbones : 0u, fe ? fe->m.nmotions : 0u, (unsigned long long)a->motion, (double)a->frame, (double)e->posture.pos.x, (double)e->posture.pos.y);
        if (!fe || !fe->m.m.nbones || fe->m.m.nbones > 1024) continue;
        s32 mi = -1;
        for (u32 k = 0; k < fe->m.nmotions && mi < 0; k++)
            if (ult_fighter_model_motion_kind(&fe->m, (s32)k) == a->motion) mi = (s32)k;
        if (kcrown_old)
            for (u32 k = 0; k < fe->m.nmotions; k++)
                if (ult_fighter_model_motion_kind(&fe->m, (s32)k) == 0x300fc33b1ULL) mi = (s32)k;   // (the crown's end motion)
        if (ult_wmodel_owner_motion(e->art.kind)) {   // (Toad: his motion is his owner's, special_n / special_n_hit / the air ones, at her status frame: claim ult.peach.toad-draw)
            const Entity *ow = world_entity((World *)w, e->art.spawner);
            UltFighterEntry *ofe = ow && ow->kind == SM_KIND_FIGHTER && ow->game == SM_GAME_ULTIMATE ? ult_entry_at(m, cd->name, slot, false) : NULL;
            const u64 ok = ofe ? ult_fighter_model_motion_kind(&ofe->m, ult_cext(ow)->motion) : 0;
            for (u32 k = 0; ok && k < fe->m.nmotions; k++)
                if (ult_fighter_model_motion_kind(&fe->m, (s32)k) == ok) { mi = (s32)k; break; }
        }
        // Pac-Man's trampoline (claim ult.pacman.trampoline-draw): the sim names its states' motions start / wait (ult_article_tier2.inc), the model's list has
        // appear / shake / break / color; its SHAKE status plays "shake" (lua2cpp_pacman pacman_trampoline SHAKE main, 47 frames) and WAIT keeps its last frame.
        // At rest (appear, no frames) the board is a third of its width: sp_pacman_art 790 / 792 against the game's
        if (e->art.kind == ULT_WK_PACMAN_TRAMPOLINE && (a->motion == ult_h40("start") || a->motion == ult_h40("wait")) && !getenv("SM_ULT_TRAMP_REST"))
            for (u32 k = 0; k < fe->m.nmotions; k++)
                if (ult_fighter_model_motion_kind(&fe->m, (s32)k) == ult_h40("shake")) { mi = (s32)k; break; }
        if (mi < 0 && fe->m.nmotions) mi = 0;
        bool lerp;
        s32 rlr = e->posture.facing;
        if (e->art.kind == ULT_WK_ROSETTA_RING && !getenv("SM_ULT_POINTER_ROOT")) {
            // Gravitational Pull's pointer (claim ult.rosetta.pointer-draw): made facing 0, its clip is turned by her facing, as the effects' joints are (ult_vfx.c
            // art_joint). Drawn facing right whatever her facing, it stood 12 on her other side, where the game shows nothing (sp_rosetta_grav_hit 334 .. 346)
            const Entity *oe = world_entity((World *)w, e->art.spawner);
            if (!e->posture.facing) rlr = oe && oe->posture.facing < 0 ? -1 : 1;
        }
        // PT1221 (claim ult.eflame.esword-fly-draw; pyra 1): the thrown Aegis's model has its z along the facing, as its hitboxes and effects take it (claim
        // ult.eflame.esword-scale, ult_vfx.c art_joint); article_root turns z away from the facing, so the flight's clip (the blade carried out along z) was drawn
        // turned half round: the sword lagging behind its place toward Pyra, its spin's rings on the far side (sp_eflame_art 505 / 515). SM_ULT_ESWORD_OLDROOT=1: as before.
        if (e->art.kind == ULT_WK_EFLAME_ESWORD && !getenv("SM_ULT_ESWORD_OLDROOT")) rlr = -rlr;
        RmMtx34 root = article_root(w, prev, alpha, i, rlr, &lerp);
        // K. Rool's cannonball in flight wobbles (claim ult.krool.ironball-round): krool_ironball SHOOT's exec sets Model::set_render_offset_position to
        // round_radius (1) x (cos t, sin t), t = 90 - (360 / round_frame (6)) x count x lr degrees, the count rising each update from 0 at the shot; SHOOT's end
        // puts the offset back. Drawn only: the sim's place is the item's. The playtest of 2026-12-21, kingkrool-fox 3. SM_ULT_IB_NOROUND=1: off
        if (e->art.kind == ULT_WK_KROOL_IRONBALL && a->status == ULT_WS_IB_SHOOT && !getenv("SM_ULT_IB_NOROUND")) {
            const s32 n = a->init_life > a->life ? a->init_life - a->life : 0;
            const f32 th = (90.0F - 60.0F * (f32)n * (e->posture.facing < 0 ? -1.0F : 1.0F)) * 0.017453292F;
            root.m[0][3] += cosf(th), root.m[1][3] += sinf(th);
        }
        f32 frame = kcrown ? 0.0F : a->frame + (lerp ? alpha * a->rate : 0.0F);
        ult_vfx_calib_pin(w->tick, root.m);   // (calibration only: SM_W33B_PIN puts the model at the game's recorded place)
        ult_vfx_calib_turn(e->art.kind, root.m);   // (the fitted turn of each weapon model about its vertical axis)
        if (e->art.kind == ULT_WK_PIKACHU_UPDUMMY) {   // (Quick Attack's dummy is Pikachu's body in the owner's turn: set_joint_rotate on rot, -90 about x stands the flight along the model's z up; claim ult.pikachu.quick-dummy-model)
            const Entity *ow = world_entity((World *)w, e->art.spawner);
            const s16 rj = ow && ow->kind == SM_KIND_FIGHTER && ow->game == SM_GAME_ULTIMATE ? ult_bone_find(ult_char(w, ow), ult_h40("rot")) : (s16)-1;
            if (rj >= 0 && (ow->pose.target[rj].flags & SM_BONE_GAME0)) {
                const f32 ang = ow->pose.target[rj].r[0] * 0.017453292F, cs = cosf(ang), sn = sinf(ang);
                for (int r = 0; r < 3; r++) {
                    const f32 y = root.m[r][1], z = root.m[r][2];
                    root.m[r][1] = y * cs + z * sn, root.m[r][2] = -y * sn + z * cs;
                }
            }
        }
        f32 pitch = ult_wmodel_pitch(e) * (e->posture.facing < 0 ? -1.0F : 1.0F);   // (a weapon that points along its flight)
        // (the agent rule's models face along the facing as the fighters' do: their motions are laid out like the owner's, +z forward; K. Rool's crown
        // flies out along +z, Byleth's weapons follow his motion in his model space: claim ult.model.agent-folder)
        // (Villager's tree: its clips lay the fall along the model's z, the sim's place takes clip z as world x (claim ult.murabito.tree-fall): +z along the facing as the agent models)
        const bool tree = e->art.kind == ULT_WK_MURABITO_TREE;
        if (ult_wmodel_flip(e->art.kind) || agent || tree)
            for (int r = 0; r < 3; r++) root.m[r][0] = -root.m[r][0], root.m[r][2] = -root.m[r][2];
        // (Isabelle's pair too: two of kind 0x1D7 made at one place, facing 0, as Villager's; the game's sp_shizue_moves_fx 2130 shows them side by side over her where
        // ours drew the two as one, upright: the playtest of 2026-12-21, isabelle-fox 3. SM_ULT_SHIZUE_BALLOON_ONE=1: as before)
        const bool shizue_pair = e->art.kind == ULT_WK_SHIZUE_BALLOON && !getenv("SM_ULT_SHIZUE_BALLOON_ONE");
        if (e->art.kind == ULT_WK_MURABITO_BALLOON || shizue_pair) {
            // Balloon Trip's pair (R5-U-MODELS, claim ult.murabito.balloon-pair-draw): one generate makes both at the same place (facing 0 in the records), and the game
            // shows them side by side over him, the strings leaning about 31 degrees each way off the vertical from the helmet's top (sp_murabito_balloon 350 / 352: the
            // two balloons' centres 35 and 28 degrees off it on the frames; the clip, special_hi_balloon, keeps its Balloon joint upright on Have). Not the game's code
            // (native, unread): read off the frames
            bool second = false;
            for (s32 k = 0; k < i && !second; k++) {
                const Entity *o = &w->entities[k];
                second = o->kind == SM_KIND_ARTICLE && o->game == SM_GAME_ULTIMATE && o->art.kind == e->art.kind && o->art.spawner == e->art.spawner && !ult_cart(o)->ended;
            }
            if (a->status == 0) {   // (hanging from him: each leans off the vertical about its place, the strings' foot, the first to the left; set free, upright)
                const f32 ra = (second ? -1.0F : 1.0F) * ULT_BALLOON_LEAN, cs = cosf(ra), sn = sinf(ra);
                for (int c = 0; c < 3; c++) {
                    const f32 x = root.m[0][c], y = root.m[1][c];
                    root.m[0][c] = cs * x - sn * y, root.m[1][c] = sn * x + cs * y;
                }
            }
        }
        if (ult_wmodel_fighter_frame(e->art.kind)) {
            // Toad, the Phantom (claim ult.peach.toad-draw): facing right the fighters' turn (+z along +x); facing left Toad's is that frame mirrored in x, not turned:
            // the game's sp_peach_ground 350 .. 382 (facing left) shows him in front of Peach with his face to the camera; turned, he showed his back
            const f32 s = e->posture.facing < 0 ? -1.0F : 1.0F;
            root.m[0][0] = 0.0F, root.m[0][1] = 0.0F, root.m[0][2] = s;
            root.m[1][0] = 0.0F, root.m[1][1] = 1.0F, root.m[1][2] = 0.0F;
            root.m[2][0] = ult_wmodel_owner_motion(e->art.kind) ? -1.0F : -s, root.m[2][1] = 0.0F, root.m[2][2] = 0.0F;   // (the Phantom: turned both ways, sp_zelda_art 664 .. 688)
        }
        if (ult_wmodel_lay_front(e->art.kind)) {   // (its head (+y) along the facing, its front (+z) to the camera: the Lloid Rocket; ult_wmodel_lay_front)
            const f32 sg = e->posture.facing < 0 ? 1.0F : -1.0F;
            for (int r = 0; r < 3; r++) {
                const f32 x = root.m[r][0], y = root.m[r][1], z = root.m[r][2];
                root.m[r][0] = -sg * y, root.m[r][1] = -z, root.m[r][2] = sg * x;
            }
        }
        if (pitch != 0.0F) {
            f32 cs = cosf(pitch), sn = sinf(pitch);
            for (int c = 0; c < 3; c++) {
                f32 x = root.m[0][c], y = root.m[1][c];
                root.m[0][c] = cs * x - sn * y, root.m[1][c] = sn * x + cs * y;
            }
        }
        {   // the turn its own code gave it (Posture rot z: the screen's plane, about its place; ult_art_turn.h), the shorter way from the last tick's
            f32 rz = e->posture.rot.z;
            if (lerp && prev && i < prev->nentities) {
                f32 d = rz - prev->entities[i].posture.rot.z;
                d -= 6.2831853F * floorf((d + 3.1415927F) / 6.2831853F);
                rz -= d * (1.0F - alpha);
            }
            if (rz != 0.0F && !getenv("SM_ULT_NOARTTURN")) {
                f32 cs = cosf(rz), sn = sinf(rz);
                for (int c = 0; c < 3; c++) {
                    f32 x = root.m[0][c], y = root.m[1][c];
                    root.m[0][c] = cs * x - sn * y, root.m[1][c] = sn * x + cs * y;
                }
            }
        }
        if (e->art.kind == ULT_WK_REFLET_SWORDITEM) {
            // the thrown Levin Sword's turn (R5-U-MODELS): the sim's angle (pkf[0], ult_article_throwaway.inc SI_ANG, degrees from upright with the top toward the back of
            // its facing, the turn its box takes) in the screen's plane about its place, the shorter way from the last tick's
            f32 deg = a->pkf[0];
            if (lerp && prev && i < prev->nentities && prev->entities[i].kind == SM_KIND_ARTICLE && prev->entities[i].art.kind == e->art.kind) {
                f32 d = deg - ult_cart(&prev->entities[i])->pkf[0];
                d -= 360.0F * floorf((d + 180.0F) / 360.0F);
                deg -= d * (1.0F - alpha);
            }
            const f32 ra = deg * 0.017453292F * (e->posture.facing < 0 ? -1.0F : 1.0F), cs = cosf(ra), sn = sinf(ra);
            for (int c = 0; c < 3; c++) {
                f32 x = root.m[0][c], y = root.m[1][c];
                root.m[0][c] = cs * x - sn * y, root.m[1][c] = sn * x + cs * y;
            }
        }
        f32 spin = ult_wmodel_spin(w, e, (f32)w->tick + (lerp ? alpha : 0.0F));   // (a boomerang turning in flight: about the model's x)
        if (agent && ult_wmodel_up_forward(e->art.kind)) spin = -1.5707964F;   // (the model's +y along the facing: the Crash Bomber's drill)
        if (spin != 0.0F) {
            f32 cs = cosf(spin), sn = sinf(spin);
            for (int r = 0; r < 3; r++) {
                f32 y = root.m[r][1], z = root.m[r][2];
                root.m[r][1] = cs * y + sn * z, root.m[r][2] = -sn * y + cs * z;
            }
        }
        const f32 wax = ult_wmodel_world_axes(e);
        if (wax > 0.0F)   // (a model laid out in the world's axes: the Leaf Shield, claim ult.rockman.leafshield-draw)
            for (int r = 0; r < 3; r++)
                for (int c = 0; c < 3; c++) root.m[r][c] = r == c ? wax : 0.0F;
        f32 rdeg, piv[3];
        if (ult_sx_roll(e, &rdeg, piv) && !getenv("SM_ULT_NOSXROLL")) {   // (a thrown axe / cross turning in the screen's plane by the sim's angle, about its pivot: claim ult.simon.axe-roll)
            // face on: the model's x-y plane (the blades, the cross's arms) in the world's, the plane the hitboxes turn in (on the facing's turn the
            // axe showed its edge where the game's sp_richter_air 372 / 374 show both blades); a mirrored throw is the half turn about y
            const f32 s = e->posture.facing < 0 ? -1.0F : 1.0F;
            root.m[0][0] = s, root.m[0][1] = 0.0F, root.m[0][2] = 0.0F;
            root.m[1][0] = 0.0F, root.m[1][1] = 1.0F, root.m[1][2] = 0.0F;
            root.m[2][0] = 0.0F, root.m[2][1] = 0.0F, root.m[2][2] = s;
            const f32 ra = rdeg * 0.017453292F, cs = cosf(ra), sn = sinf(ra);
            const f32 px = root.m[0][3] + piv[0] - e->posture.pos.x, py = root.m[1][3] + piv[1] - e->posture.pos.y;   // (the pivot beside the drawn place)
            for (int c = 0; c < 4; c++) {
                f32 x = root.m[0][c], y = root.m[1][c];
                if (c == 3) x -= px, y -= py;
                root.m[0][c] = cs * x - sn * y, root.m[1][c] = sn * x + cs * y;
                if (c == 3) root.m[0][c] += px, root.m[1][c] += py;
            }
        }
        f32 gdeg, gcy;
        if (ult_gordo_spin(e, &gdeg, &gcy) && !getenv("SM_ULT_NOGORDOSPIN")) {   // (the Gordo turning about its centre in the screen's plane by the sim's angle, as its hitboxes do: claim ult.gordo.spin-draw)
            const f32 ra = gdeg * 0.017453292F, cs = cosf(ra), sn = sinf(ra);
            const f32 px = root.m[0][3], py = root.m[1][3] + gcy;
            if (!getenv("SM_ULT_GORDONODE")) root.m[1][3] += gcy;   // (the model's origin is the ball's centre, the sim's node its bottom)
            for (int c = 0; c < 4; c++) {
                f32 x = root.m[0][c], y = root.m[1][c];
                if (c == 3) x -= px, y -= py;
                root.m[0][c] = cs * x - sn * y, root.m[1][c] = sn * x + cs * y;
                if (c == 3) root.m[0][c] += px, root.m[1][c] += py;
            }
        }
        {
            f32 ms = ult_wmodel_model_scale(e->art.kind);
            // R7-U-LOOKS4 (claim ult.pacman.trampoline-draw): the trampoline is drawn at param_trampoline scale (1.1): at 1 it was 0.91 of the game's width
            // (sidebyside sp_pacman_art 790: 126 px against the game's 138). SM_ULT_TRAMP_NOSCALE=1: as before.
            if (e->art.kind == ULT_WK_PACMAN_TRAMPOLINE && !getenv("SM_ULT_TRAMP_NOSCALE")) {
                const f32 ts = ult_vl(w, e, "param_trampoline", "scale");
                if (ts > 0.0F) ms *= ts;
            }
            if (ms != 1.0F)
                for (int r = 0; r < 3; r++)
                    for (int c = 0; c < 3; c++) root.m[r][c] *= ms;
        }
        bool posed = false;
        if (mi >= 0 && ult_motion_usable(m, fe, mi)) {
            f32 len = ult_fighter_motion_length(&fe->m, mi);
            if (len > 0.0F && frame > len) frame -= len * floorf(frame / len);
            // (an entrance prop, ult_article_entry_defs.inc's kinds | 0x10000 and the Blue Falcon: its clip's Trans is its flight in its owner's frame, the
            // Dolphin hovering 20 beside, 24.5 over and 10 behind Olimar whose own entry_r Trans starts at (18, 20, 10): kept; claim ult.entry.prop-trans)
            // (Piranha Plant's spike ball too: its start and loop clips carry the ball's rise over the plant in Trans, the track the sim's hitbox follows, kPsStart /
            // kPsLoop of ult_ft_packun_art.inc; with Trans taken off it sat in the plant's mouth through the whole hold: the playtest of 2026-12-21, piranhaplant-fox 1.
            // Claim ult.packun.ball-draw-trans. SM_ULT_PBALL_NOTRANS=1: as before)
            // (Steve's piston too: its throw_f / throw_hi clips set the block in Trans, under him for the forward throw and in front of him for the up
            // throw; with Trans taken off it stood sunk half into the floor where he stands (sp_pickel_steve_piston_f 395, _hi 403). Claim ult.pickel.piston)
            const bool keep_trans = e->art.kind >= 0x10000 || e->art.kind == ULT_WK_CAPTAIN_BLUEFALCON ||
                                    (e->art.kind == ULT_WK_PACKUN_SPIKEBALL && !getenv("SM_ULT_PBALL_NOTRANS")) || e->art.kind == ULT_WK_PICKEL_PUSHOBJECT;
            posed = ult_fighter_demo_pose_ex(&fe->m, mi, frame, 0.0F, world, keep_trans);
        }
        if (!posed) ult_model_rest_world(&fe->m.m, world);
        bool lloid_top = false;
        f32 lloid_sink = 0.0F;
        if (ult_wmodel_lloid_trap(w, e, &lloid_top, &lloid_sink))   // (Isabelle's Lloid Trap in the floor: its head alone, sunk by burry_y; claim ult.shizue.lloid-draw)
            for (int r = 0; r < 3; r++) root.m[r][3] -= root.m[r][1] * lloid_sink;
        if (getenv("SM_ULT_ARTDRAWDBG"))
            fprintf(stderr, "artdraw   mi %d posed %d last bone %.2f %.2f %.2f\n", (int)mi, posed, (double)world[fe->m.m.nbones - 1].m[0][3], (double)world[fe->m.m.nbones - 1].m[1][3],
                    (double)world[fe->m.m.nbones - 1].m[2][3]);
        u64 tj;
        if (e->art.kind == ULT_WK_SHIZUE_FISHINGLINE && !getenv("SM_ULT_NOTETHERLAY")) continue;   // (her rod's own line is laid instead: ult_shizue_tether_hook)
        bool laid = false;
        if (ult_prp_tether_joint(e->art.kind, &tj)) {   // (a tether rope: laid from the owner's hand to the lasso's end, else not seen: ult_rope_lay)
            if (!ult_rope_lay(w, e, fe, tj, world, &root, &mi, &frame)) continue;
            posed = laid = true;
        }
        f32 tc, ts;
        if (tree && ult_article_tree_turn(w, e, frame, &tc, &ts) && !getenv("SM_ULT_TREECLIP")) {
            // The felled tree (PT-U-LEFTOVERS2, divergence ult.murabito.tree-fall-r): the sim's place already carries the clip's move of the Tree joint and, after the bound, the turn is
            // the sim's own (bound_rot_speed a tick), which the bound clip does not hold (its trunk stands). So the model is moved rigidly to put its Tree joint on the place, turned in
            // the screen's plane with the trunk along (-s, c): root = D * J^-1, J the joint in the model's pose, D its wanted transform (the flipped root's axes times the turn about x).
            const u64 th = ult_h40("tree");
            s32 tb = -1;
            for (u32 q = 0; q < fe->m.m.nbones && tb < 0; q++)
                if (fe->m.m.bone[q].hash == th) tb = (s32)q;
            if (tb >= 0) {
                const f32 sx = root.m[0][2];   // (the flipped root maps model z to world x by this sign; the tree's facing is +1)
                RmMtx34 dm = { { { 0.0F, -ts * sx, tc * sx, root.m[0][3] }, { 0.0F, tc, ts, root.m[1][3] }, { -sx, 0.0F, 0.0F, root.m[2][3] } } };
                RmMtx34 ij = mtx34_inverse(&world[tb]);
                root = mtx34_mul(&dm, &ij);
            }
        }
        for (u32 b = 0; b < fe->m.m.nbones; b++) world[b] = mtx34_mul(&root, &world[b]);
        if (e->art.kind == ULT_WK_INKLING_ROLLER && !getenv("SM_ULT_ROLLERPOS")) ult_roller_on_rider(w, prev, alpha, e, fe, world);
        theme_gate(m, d, port);
        s_ult_vis_prefix = ult_wmodel_vis_prefix(e);
        MeshView gv = *v;
        gv.tint[3] *= ult_wmodel_ghost_alpha(e);   // (a see-through body: Photon Edge's clones)
        // (Ivysaur's vine laid: every link drawn. Its links Vine01 .. 50 are meshes of their own, each one link long, shown by their own visibility keys,
        // which the game's vine code sets for its length (unread) and the motion's tracks leave hidden; laid, they overlap along the span)
        // PT1219 (claim ult.mariod.capsule-colour): a Megavitamin's colours are one row of its colour sheet. The model's own material animation
        // (fighter/mariod/model/drcapsule model.nuanmb: ShaderfxShader1 CustomVector6, the colour map's uv transform) steps the v offset by 1/9 a frame
        // over 9 rows; the game shows a random pair per capsule (the playtest's drmario-fox 1: "always red" in ours, frame 0). Which code picks the
        // frame is not read: here a pick from the capsule's birth tick and slot (presentation only, not the game's random). SM_ULT_CAPSULE_RED=1: frame 0.
        const bool capcol = e->art.kind == ULT_WK_MARIOD_DRCAPSULE && fe->gpu && !getenv("SM_ULT_CAPSULE_RED");
        if (capcol) {
            const u32 hsh = (ult_cart(e)->born * 2654435761u) ^ ((u32)i * 40503u);
            const f32 tm[6] = { 1.0F, 0.0F, 0.0F, 0.0F, 1.0F, (f32)((hsh >> 7) % 9u) / 9.0F };
            for (u32 pp = 0; pp < mesh_part_count(fe->gpu); pp++) mesh_set_part_texmtx(fe->gpu, pp, 0, tm);
        }
        if (e->art.kind == ULT_WK_PACMAN_TRAMPOLINE && fe->gpu && !getenv("SM_ULT_TRAMP_REST")) {
            // its colour: one frame of its "color" clip (l01color.nuanmb: material 'trampoline' CustomVector6, the colour map's u offset 0.25 a frame, applied negated here; frames
            // PACMAN_TRAMPOLINE_COLOR_GREEN 0, RED 1, YELLOW 2, BLUE 3). SHAKE out of START sets BLUE, BREAK sets RED (lua2cpp_pacman); the bounces' colour is
            // native code (not read): yellow after the first bounce, by the game's known blue, yellow, red order (claim ult.pacman.trampoline-draw)
            const f32 cf = a->status == ULT_WS_TRAMP_BREAK || a->pkw[0] >= 2 ? 1.0F : a->pkw[0] == 1 ? 2.0F : 3.0F;
            const f32 tm[6] = { 1.0F, 0.0F, -0.25F * cf, 0.0F, 1.0F, 0.0F };   // (the clip's offset taken off: +0.25 draws blue, +0.75 red, the constants' BLUE 3 / RED 1 the other way round)
            for (u32 q = 0; q < fe->m.m.nmesh; q++)
                if (fe->m.m.mesh[q].part >= 0 && !strcmp(fe->m.m.mesh[q].mat, "trampoline")) mesh_set_part_texmtx(fe->gpu, (u32)fe->m.m.mesh[q].part, 0, tm);
        }
        if (e->art.kind == ULT_WK_REFLET_BOOKITEM && fe->gpu) {   // (the spent tome's cover: ult_r4_book_cover, on def_reflet_002's parts only)
            f32 cu, cv;
            ult_r4_book_cover(a->pkw[ULT_R4_BOOK_MAGIC_SLOT], &cu, &cv);
            const f32 tm[6] = { 1.0F, 0.0F, cu, 0.0F, 1.0F, cv };
            for (u32 q = 0; q < fe->m.m.nmesh; q++)
                if (fe->m.m.mesh[q].part >= 0 && !strcmp(fe->m.m.mesh[q].mat, "def_reflet_002")) mesh_set_part_texmtx(fe->gpu, (u32)fe->m.m.mesh[q].part, 0, tm);
        }
        const bool phb = ult_phantom_build_vis(e, a->motion, frame);   // (Zelda's Phantom put together piece by piece: claim ult.zelda.phantom-build-vis)
        if (e->art.kind == ULT_WK_PFUSHIGISOU_VINE && laid && !getenv("SM_ULT_NOTETHERLAY")) ult_draw_meshes(m, fe, world, "Vine", true, &gv);
        else if (lloid_top) ult_draw_meshes(m, fe, world, "clayrocket_top", false, &gv);
        else ult_draw_posed(m, fe, world, posed ? mi : -1, frame, 0.0F, &gv);
        if (phb) ult_fighter_model_vis_picks(NULL, 0, NULL, 0);
        s_ult_vis_prefix = NULL;
    }
    m->theme_draw = true;
}

// A weapon kind's model (SSB64's weapons: ssb64_wpmodel.h), imported on first sight, or NULL (not yet, or none).
static WpEntry *wp_model(Models *m, s32 kind, s32 owner)
{
    WpEntry *free_e = NULL;
    for (int i = 0; i < MAX_WP_MODELS; i++) {
        WpEntry *e = &m->wp[i];
        if (e->used && e->kind == kind && e->owner == owner) return e->failed ? NULL : e;
        if (!e->used && !free_e) free_e = e;
    }
    if (!m->have_rom || !free_e || !ssb64_wpmodel_known(kind, owner) || !lock_try(m, SM_GAME_SSB64)) return NULL;
    WpEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->kind = kind;
    e->owner = owner;
    char err[256] = "";
    bool ok = ssb64_wpmodel_load(&e->m, kind, owner, err, sizeof err);
    lock_release(m, SM_GAME_SSB64);
    if (!ok) {
        SDL_Log("models: SSB64 weapon %d (owner %d): %s", (int)kind, (int)owner, err);
        ssb64_wpmodel_free(&e->m);
        e->failed = true;
        return NULL;
    }
    e->gpu = mesh_upload(&e->m.rm);
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    rm_free(&e->m.rm);
    return e;
}

// The Charge Shot's picture size per charge level (ref: wpsamuschargeshot.c dWPSamusChargeShotWeaponAttributes
// .gfx_size; the DObj's scale is gfx_size / WPCHARGESHOT_GFX_SIZE_DIV)
static const f32 kChargeGfx[8] = { 150.0F, 230.0F, 280.0F, 340.0F, 410.0F, 490.0F, 600.0F, 700.0F };

// The Samus bomb's blinking palette: the maker starts the timer at 8, each expiry swaps the MObj's palette and
// restarts it by the life left (ref: wpSamusBombProcUpdate). Replayed from the lifetime, a pure function of it.
static s32 bomb_palette(s32 lifetime)
{
    s32 pal = 0, timer = 8;
    for (s32 l = 100 - 1; l >= lifetime && l > 0; l--) {   // WPSAMUSBOMB_WAIT_LIFETIME, the update's decrement first
        if (--timer == 0) {
            pal = !pal;
            timer = l > 40 ? 8 : l > 20 ? 5 : 3;   // WPSAMUSBOMB_WAIT_BLINK_SLOW / MID
        }
    }
    return pal;
}

// SSB64's weapons, each where the sim has it, as the game's display procs draw them (ssb64_wpmodel.h).
// Presentation only: reads the World.
static void ssb64_draw_weapons(Models *m, const World *w, const World *prev, f32 alpha, const MeshView *v)
{
    static int off = -1;
    if (off < 0) off = getenv("SM_NO_WEAPON_MODELS") != NULL;   // comparisons: the weapons undrawn, as before
    if (off) return;
    MeshView wv = *v, iv = *v;   // (iv: the common items, itDisplayProcDisplay's models, depth-tested)
    wv.no_depth = true;   // wpDisplayDrawNormal: no z-buffer, translucent
    // the camera's axes in the world (the view's rotation rows; its scale taken out)
    Vec3 ax[3];
    for (int r = 0; r < 3; r++) {
        Vec3 a = { v->view[r], v->view[4 + r], v->view[8 + r] };
        f32 l = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
        ax[r] = l > 0.0F ? (Vec3){ a.x / l, a.y / l, a.z / l } : a;
    }
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_ARTICLE || e->game != SM_GAME_SSB64 || !split_draws(w, e)) continue;
        const SSB64Weapon *x = ssb64_cweapon(e);
        const s32 *vars = (const s32 *)x->vars;
        s32 owner = -1;
        if (e->art.kind == SSB64_WP_FIREBALL) owner = vars[1] ? 4 : 0;   // wpMarioWeaponVarsFireball.index: Mario, Luigi
        bool item = ssb64_item_is_common(e->art.kind);
        if (item && ssb64_item_hidden(e)) continue;
        WpEntry *we = wp_model(m, e->art.kind, owner);
        if (!we) continue;
        Vec3 pos = e->posture.pos, rot = x->rotate, scale = x->scale;
        if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind &&
            prev->entities[i].link.serial == e->link.serial) {
            Vec3 q = prev->entities[i].posture.pos;
            if ((q.x - pos.x) * (q.x - pos.x) + (q.y - pos.y) * (q.y - pos.y) < 600.0F * 600.0F)
                pos = (Vec3){ q.x + (pos.x - q.x) * alpha, q.y + (pos.y - q.y) * alpha, q.z + (pos.z - q.z) * alpha };
        }
        s32 var = 0;
        switch (e->art.kind) {
        case SSB64_WP_CHARGESHOT: {   // ChargeShotVars: is_release, charge_size; the scale follows the level, the spin is per frame
            s32 lv = vars[1] < 0 ? 0 : vars[1] > 7 ? 7 : vars[1];
            scale = (Vec3){ kChargeGfx[lv] / 30.0F, kChargeGfx[lv] / 30.0F, 1.0F };   // WPCHARGESHOT_GFX_SIZE_DIV
            rot.z = -0.314159265F * (f32)(e->posture.facing >= 0 ? 1 : -1) * (f32)w->tick;   // WPCHARGESHOT_ROTATE_SPEED: 18 deg
            break;
        }
        case SSB64_WP_SAMUSBOMB:
            if (x->phase) continue;   // exploding: the list is gone (wpSamusBombExplodeInitVars)
            var = bomb_palette(vars[0]);
            break;
        case SSB64_WP_EGGTHROW:   // ref: wpYoshiEggThrowMakeWeapon: the DObj's scale stays 1 (nothing in wpyoshieggthrow.c sets it)
            if (x->phase) continue;   // the burst: its list is gone (wpYoshiEggHitInitVars)
            scale = (Vec3){ 1.0F, 1.0F, 1.0F };
            break;
        case SSB64_WP_PKFIRE: {   // ref: wpNessPKFire: the flame turned along its flight (rotate.z = (angle + 90 deg) * lr)
            const Vec3 *vel = &e->kin.ch[KIN_SELF];
            rot.z = (atan2f(vel->y, fabsf(vel->x)) + 1.5707963F) * (vel->x >= 0.0F ? 1.0F : -1.0F);
            break;
        }
        default:
            if (e->art.kind == 0x20 + SSB64_IT_BOMBHEI) var = ssb64_item_bombhei_left(e) ? 1 : 0;   // its WalkLeft list
            if (e->art.kind == 0x20 + SSB64_IT_MSBOMB) var = ssb64_item_msbomb_armed(e) ? 1 : 0;    // its armed model
            if (e->art.kind == 0x20 + SSB64_IT_NBUMPER) var = ssb64_item_nbumper_look(e);           // set, lit
            break;
        }
        if (var >= we->m.nvar) var = 0;
        // the animation frame: the game's own where the sim keeps it (the ground jolt's, which restarts every 7.5), else
        // the match's tick (the streams that loop)
        f32 aframe = (f32)w->tick;
        if (e->art.kind == SSB64_WP_THUNDERJOLTGROUND) aframe = ssb64_pikachu_jolt_anim_frame(e);
        Mat43 pal[SSB64_WPM_NODES];
        const Entity *holder = (item && x->is_hold) ? world_entity((World *)w, e->link.owner) : NULL;
        if (holder && holder->kind == SM_KIND_FIGHTER && holder->game == SM_GAME_SSB64) {
            // held: under the hand's joint (itMainSetFighterHold; divergence ssb64.item.held-draw)
            const SSB64Ext *hx = (const SSB64Ext *)holder->game_ext;
            s32 j = ssb64_item_heavy(e) ? (s32)FTAttributes_joint_itemheavy_id(ssb64_attr(w, holder))
                                        : (s32)FTAttributes_joint_itemlight_id(ssb64_attr(w, holder));   // (a crate or barrel: the heavy joint)
            if (j < 0 || j >= SSB64_JOINTS) j = 0;
            ssb64_wpmodel_pose_held(&we->m, &hx->world[j], scale, pal);
        } else if (we->m.nnodes > 1) ssb64_wpmodel_pose_tree(&we->m, aframe, pos, rot, scale, ax[0], ax[1], ax[2], pal);
        else pal[0] = ssb64_wpmodel_pose(we->m.mode, pos, rot, scale, ax[0], ax[1], ax[2]);
        s32 sp = ssb64_wpmodel_part(&we->m, var, aframe);
        if (sp < 0) continue;
        u32 part = (u32)sp;
        mesh_draw(we->gpu, &part, 1, pal, we->m.nnodes, item ? &iv : &wv);
        m->stats.draws++;
    }
}

// The suit over an SSB64 fighter (suitdraw.h): its joints' matrices as the studio's (RmMtx34, a joint absent from the tree left at
// identity).
static void ssb64_suit_after(SuitDrawn *sd, const Mat43 *world, const SSB64Tree *tree, const u32 *parts, u32 n, const Mat43 *pal, const MeshView *v)
{
    RmMtx34 jw[SSB64_JOINTS];
    for (int j = 0; j < SSB64_JOINTS; j++)
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 4; c++) jw[j].m[r][c] = tree->present[j] ? world[j].m[c][r] : (f32)(r == c);
    suit_after(sd, parts, n, pal, SSB64_PALETTE, jw, SSB64_JOINTS, v);
}

static void ssb64_draw_entity(Models *m, const World *w, const MatchDesc *d, const World *prev, f32 alpha, s32 i, const MeshView *v)
{
    const Entity *e = &w->entities[i];
    s32 port = e->fighter.port;
    if (!d || port < 0 || port >= SESSION_MAX_PLAYERS) return;
    const CharData *cd = world_char(w, e->fighter.chr);
    theme_gate(m, d, port);
    FighterEntry *fe = fighter(m, cd ? cd->kind : d->slot[port].kind, body_costume(d, w, e));
    if (!fe) return;
    const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
    if (x->is_invisible) return;   // fp->is_invisible: a fighter inside Yoshi's egg or Kirby's mouth, or a star in flight, isn't drawn
    Mat43 world[SSB64_JOINTS];
    memcpy(world, x->world, sizeof world);
    if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind &&
        prev->entities[i].fighter.port == port) {
        const SSB64Ext *px = (const SSB64Ext *)prev->entities[i].game_ext;
        f32 dx = px->world[0].m[3][0] - x->world[0].m[3][0], dy = px->world[0].m[3][1] - x->world[0].m[3][1];
        if (dx * dx + dy * dy < 600.0F * 600.0F && px->motion_id == x->motion_id)
            for (int j = 0; j < SSB64_JOINTS; j++)
                if (x->tree.present[j]) world[j] = lerp43(&px->world[j], &x->world[j], alpha);
    }
    // The top KOs (ref: ftcommondead.c). The screen KO's fall: ftCommonDeadUpFallProcUpdate moves the fighter to the
    // camera's eye x, 3000 above it (at most the blast zone's top) and 3000 in front of it (at least z 2000), where it
    // falls at the sim's speed and stops at the blast zone's bottom; the sim keeps the KO point (divergence
    // ssb64.dead.screen-ko-place), so the fighter is drawn moved by that offset, from this view's eye.
    s32 kph = 0, kwait = 0;
    Vec3 kpos = { 0 };
    bool deadup = ssb64_dead_up_view(e, &kph, &kwait, &kpos);
    if (deadup && e->sm.id == SSB64_ST_DEADUPFALL && kph >= 1) {
        const f32 *vw = v->view;   // (column-major world -> eye: the eye is -R^T t)
        Vec3 eye = { -(vw[0] * vw[12] + vw[1] * vw[13] + vw[2] * vw[14]), -(vw[4] * vw[12] + vw[5] * vw[13] + vw[6] * vw[14]),
                     -(vw[8] * vw[12] + vw[9] * vw[13] + vw[10] * vw[14]) };
        const Stage *sg = world_stage(w);
        f32 top = eye.y + 3000.0F, z = eye.z - 3000.0F;
        if (sg && top > sg->blast.top) top = sg->blast.top;
        if (z < 2000.0F) z = 2000.0F;
        Vec3 dd = { eye.x - kpos.x, top - kpos.y, z - kpos.z };
        f32 y = e->posture.pos.y + dd.y;
        if (sg && y < sg->blast.bottom) dd.y += sg->blast.bottom - y;
        for (int j = 0; j < SSB64_JOINTS; j++) {
            world[j].m[3][0] += dd.x;
            world[j].m[3][1] += dd.y;
            world[j].m[3][2] += dd.z;
        }
    }
    SSB64PartState ps;
    // nFTKindKirby: the hat of the ability he has copied is joint 6's base part. The parts a status kept from the one
    // before (FTSTATUS_PRESERVE_MODELPART: Kirby's Stone, Yoshi hidden in his shield) come first (SSB64Ext.parts_*).
    bool kirby = fe->m.kind == 8;
    ssb64_parts_layered(&fe->m, (s32)x->parts_carry - 1, x->parts_carry_frame, x->parts_hide_all != 0, x->motion_id,
                        x->parts_frame0 + (f32)e->sm.frame, &ps, kirby ? SSB64_KIRBY_HAT_JOINT : -1,
                        kirby ? ssb64_kirby_hat_part(e) : 0);
    u32 parts[SSB64_JOINTS];
    u32 n = fighter_parts(fe, &x->tree, &ps, parts);
    // The electric shock's skeleton (GMColAnim.skeleton_id: ftDisplayMainDrawAll draws ftDisplayMainDrawSkeleton in place of the
    // body): each present joint's skeleton list, none of the body's
    u32 sid = m->skeleton_fn ? m->skeleton_fn(m->skeleton_user, w, i) : 0;
    if (sid && ssb64_skeleton_shown(&fe->m, (s32)sid)) {
        n = 0;
        for (int j = SSB64_JOINT_COMMON; j < SSB64_JOINTS; j++) {
            s32 sp = x->tree.present[j] ? ssb64_skeleton_part(&fe->m, (s32)sid, j) : -1;
            if (sp >= 0) parts[n++] = (u32)sp;
        }
    }
    Mat43 pal[SSB64_PALETTE];
    palette(world, &x->tree, pal);
    if (s_jcap.on && !s_jcap.have) {   // (models_joint_capture: the sim's joints, the absent ones at their parent's place)
        RmMtx34 jw[SSB64_JOINTS];
        for (int j = 0; j < SSB64_JOINTS; j++)
            for (int r = 0; r < 3; r++) jw[j].m[r][3] = world[x->tree.present[j] ? j : 0].m[3][r];
        jcap_rm(jw, SSB64_JOINTS, jpar_ssb64, &x->tree);
    }
    fskin_recolor(m, &fe->sk);
    fighter_overlay(m, w, i);   // its colour animation: the helpless fall's and the damage flashes (ssb64_vfx.c v_overlay)
    // 1P's Yoshi Team: an enemy in the player's own colour is drawn a shade darker (ref: decomp sc1pgame.c `shade`)
    const Entity *p1 = player_active_c(w, 0);
    const CharData *c1 = p1 ? world_char(w, p1->fighter.chr) : NULL;
    if (port > 0 && (sm_port_loadout(w, port) & 0xF0) == 0xE0 && c1 && c1->kind == 6 && d->slot[port].costume == d->slot[0].costume) {
        const MeshOverlay dark = { .col = { 0.0F, 0.0F, 0.0F, 0.35F } };
        mesh_set_overlay(&dark);
    }
    if (deadup && e->sm.id == SSB64_ST_DEADUPSTAR && kph == 1) {
        // the star KO's flight fades it toward the stage's fog colour (ftCommonDeadUpStarProcUpdate: colanim.color1, alpha
        // 128 - wait * 128 / FTCOMMON_DEADUP_WAIT)
        MeshOverlay o;
        memset(&o, 0, sizeof o);
        for (int c = 0; c < 3; c++) o.col[c] = (f32)m->ssb64_fog[c] / 255.0F;
        o.col[3] = (f32)(128 - (kwait * 128) / 180) / 255.0F;
        mesh_set_overlay(&o);
    }
    suit_ctx_begin(w, i);
    SuitDrawn *sd = sid ? NULL : suit_of(MGAME_SSB64, fe->m.kind, NULL, fe->costume);
    suit_before(sd, fe->gpu);
    mesh_draw(fe->gpu, parts, n, suit_body_palette(sd, pal, SSB64_PALETTE), SSB64_PALETTE, v);
    if (sd) ssb64_suit_after(sd, world, &x->tree, parts, n, pal, v);
    else suit_body_end();
    suit_ctx_end();
    m->stats.draws++;
}

void models_bind_portrait_ids(const SessionContent *c)
{
    if (!c || !c->manifest) return;
    for (s32 r = 0; r < c->nroster; r++) {
        const SessionFighter *f = &c->roster[r];
        if (f->kind >= 0 && f->fighter >= 0 && f->fighter < c->manifest->count && portrait_game(f->game))
            portrait_params_bind(f->game, f->kind, c->manifest->f[f->fighter].id);
    }
}

// --- the match ------------------------------------------------------------------------------------

static void team_solo_fit(Models *m, SeqSlot *sl);

void models_frame(Models *m, const FSession *s)
{
    if (!m) return;
    {   // the portrait crop parameters name fighters by canonical id (portraitparams.h): bind the content's
        static const SessionContent *bound;
        static s32 bound_n;
        const SessionContent *c = s ? s->content : NULL;
        if (c && (c != bound || c->nroster != bound_n)) models_bind_portrait_ids(c), bound = c, bound_n = c->nroster;
    }
    m->s = s;
    m->tick = s ? s->st.tick : 0;
    m->stats.draws = 0;
    m->scene_cam = false;
    memset(m->fighter_lit, 0, sizeof m->fighter_lit);
    if (!m->fixed_clock) m->clock_ms = (f64)SDL_GetTicksNS() * 1e-6;
    m->frame++;
    m->prio = IQ_PRIO_HOVER;
    m->sticky = false;
    portraits_pump(m);
    for (s32 p = 0; p < MODELS_CSS_SLOTS; p++) team_solo_fit(m, &m->seq[p]);   // (the team preview's reframe: its measure)
}

// The eye and interest of the last view match_view / match_view_far / game_view built (SSB64's wallpaper follows them).
static Vec3 s_last_eye, s_last_at;

enum { WALLPAPER_COMMON, WALLPAPER_STATIC, WALLPAPER_SECTOR };

// SSB64's wallpaper: a 300x220 sprite drawn behind the stage in the game's 300x220 picture (10..310, 10..230 of the 320x240
// screen), scaled and placed from the camera each frame (ref: src/gr/grwallpaper.c grWallpaperMakeDecideKind: Yoshi's
// Island's is still, grWallpaperMakeStatic; Sector Z's grows about its centre with the eye's distance,
// grWallpaperSectorProcUpdate; the others also slide with the eye's angles, grWallpaperCalcPersp). A window wider or
// taller than the game's picture sees more of the sprite about the same centre, as much as the sprite has (then it is
// cropped to cover the window).
static void wallpaper_draw(MeshImage *wp, s32 kind, u32 fb_w, u32 fb_h)
{
    if (!wp) return;
    u32 w, h;
    mesh_image_size(wp, &w, &h);
    if (!w || !h || !fb_w || !fb_h) return;
    const f32 sw = 300.0F, sh = 220.0F;   // (the decomp's sizes; the sprite is drawn over them whatever its own)
    f32 scale = 1.0F, px = 10.0F, py = 10.0F;   // the sprite's scale and top-left corner on the 320x240 screen
    const Vec3 d = v3(s_last_eye.x - s_last_at.x, s_last_eye.y - s_last_at.y, s_last_eye.z - s_last_at.z);
    const f32 mag = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
    if (kind == WALLPAPER_SECTOR) {
        if (mag > 0.0F) {
            f32 t = 20000.0F / (mag + 10000.0F);
            t = t < 1.004F ? 1.004F : t > 2.0F ? 2.0F : t;
            scale = t, px = 10.0F - sw * (t - 1.0F) * 0.5F, py = 10.0F - sh * (t - 1.0F) * 0.5F;
        }
    } else if (kind == WALLPAPER_COMMON) {
        f32 ay = 0.0F, ax = 0.0F;
        if (d.z >= 0.0F) ay = atan2f(d.x, d.z), ax = atan2f(d.y, d.z);
        scale = 20000.0F / (mag + 8000.0F);
        scale = scale < 1.004F ? 1.004F : scale > 2.0F ? 2.0F : scale;
        const f32 width = sw * scale, height = sh * scale;
        px = ay / (180.0F * DEG) * width - (width - 320.0F) * 0.5F;
        py = -ax / (180.0F * DEG) * height - (height - 240.0F) * 0.5F;
        if (px > 10.0F) px = 10.0F;
        else if (px < 310.0F - width) px = 310.0F - width;
        if (py > 10.0F) py = 10.0F;
        else if (py < 230.0F - height) py = 230.0F - height;
    }
    // the window on the screen: the game's picture (centre 160, 120; 300x220) at the framebuffer's aspect
    f32 hh = 110.0F, hw = 110.0F * (f32)fb_w / (f32)fb_h;
    const f32 spw = sw * scale, sph = sh * scale;
    if (hw * 2.0F > spw) hh *= spw / (hw * 2.0F), hw = spw * 0.5F;
    if (hh * 2.0F > sph) hw *= sph / (hh * 2.0F), hh = sph * 0.5F;
    f32 x0 = 160.0F - hw, y0 = 120.0F - hh;
    if (x0 < px) x0 = px;
    if (x0 + hw * 2.0F > px + spw) x0 = px + spw - hw * 2.0F;
    if (y0 < py) y0 = py;
    if (y0 + hh * 2.0F > py + sph) y0 = py + sph - hh * 2.0F;
    const f32 u0 = (x0 - px) / spw, u1 = (x0 + hw * 2.0F - px) / spw, v0 = (y0 - py) / sph, v1 = (y0 + hh * 2.0F - py) / sph;
    const f32 clip[4] = { -1, 1, 1, -1 }, uv[4] = { u0, v0, u1, v1 }, tint[4] = { 1, 1, 1, 1 };
    mesh_image_draw(wp, clip, uv, tint);
}

// A game's own match camera (models_set_match_camera), when set: it replaces the framing below.
static struct { bool on; CameraPersp cam; f32 aspect, zfar; } s_game_cam;
static f32 s_ortho_half;   // > 0: the game camera is orthographic, this half height (models_set_ortho; the night's flat view)

void models_set_ortho(f32 half_h) { s_ortho_half = half_h > 0.0F ? half_h : 0.0F; }

void models_set_match_camera(Models *m, const CameraPersp *c, f32 aspect)
{
    (void)m;
    s_game_cam.on = c != NULL;
    if (c) s_game_cam.cam = *c, s_game_cam.aspect = aspect;
}

// The projection of the last view match_view / match_view_far / game_view built (scene_camera).
static f32 s_last_proj[16];

static bool game_view(MeshView *v, f32 zfar)
{
    if (!s_game_cam.on) return false;
    f32 view[16], proj[16], vp[16];
    camera_persp_matrices(&s_game_cam.cam, s_game_cam.aspect, 1.0F, view, proj, vp);
    if (zfar > 20000.0F) mesh_mat_perspective(proj, s_game_cam.cam.fovy_deg, s_game_cam.aspect, 1.0F, zfar);
    // an eye as far out as SSB64's debug framing puts it (its stage units are some 10x the others': the pause camera over that
    // framing, a $SM_MATCH_CAMERA taken from it for the stage renders): match_view's planes, so the stage isn't past the far one
    const Vec3 ce = s_game_cam.cam.eye, ca = s_game_cam.cam.at;
    const f32 cdist = sqrtf((ce.x - ca.x) * (ce.x - ca.x) + (ce.y - ca.y) * (ce.y - ca.y) + (ce.z - ca.z) * (ce.z - ca.z));
    if (cdist > 10000.0F) mesh_mat_perspective(proj, s_game_cam.cam.fovy_deg, s_game_cam.aspect, cdist * 0.05F, cdist + (zfar > 40000.0F ? zfar : 40000.0F));
    if (s_ortho_half > 0.0F) {   // (orthographic: GL's glOrtho, as mesh_mat_frustum's convention; depth over the eye's distance + the far reach)
        const f32 t = s_ortho_half, r = t * s_game_cam.aspect, n = 1.0F, f = (zfar > 20000.0F ? zfar : 20000.0F);
        memset(proj, 0, sizeof proj);
        proj[0] = 1.0F / r, proj[5] = 1.0F / t, proj[10] = -2.0F / (f - n), proj[14] = -(f + n) / (f - n), proj[15] = 1.0F;
    }
    memcpy(s_last_proj, proj, sizeof proj);
    s_last_eye = s_game_cam.cam.eye, s_last_at = s_game_cam.cam.at;
    memset(v, 0, sizeof *v);
    mesh_mat_mul(v->view_proj, proj, view);
    memcpy(v->view, view, sizeof view);
    return true;
}

// The 3D camera frames the debug camera's rectangle at z = 0: same centre, the eye back far enough
// for the vertical field of view to cover the half height.
static void match_view(MeshView *v, Vec2 cam_center, Vec2 cam_half, f32 unit_scale)
{
    if (game_view(v, 0.0F)) return;
    const f32 fovy = 30.0F;
    f32 us = unit_scale > 0.0F ? unit_scale : 1.0F;
    Vec2 cg = { cam_center.x / us, cam_center.y / us };
    f32 hy = cam_half.y / us, hx = cam_half.x / us;
    f32 dist = hy / tanf(fovy * 0.5F * DEG);
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, hx / hy, dist * 0.05F, dist + 40000.0F);
    mesh_mat_lookat(view, (Vec3){ cg.x, cg.y, dist }, (Vec3){ cg.x, cg.y, 0.0F }, (Vec3){ 0, 1, 0 });
    memcpy(s_last_proj, proj, sizeof proj);
    s_last_eye = (Vec3){ cg.x, cg.y, dist }, s_last_at = (Vec3){ cg.x, cg.y, 0.0F };
    memset(v, 0, sizeof *v);
    mesh_mat_mul(v->view_proj, proj, view);
    memcpy(v->view, view, sizeof view);
}

// Melee's stage cameras see far: Final Destination's background is some 30000 units out
// (grLast_OnInit: Camera_800311CC(30000)).
#define MELEE_ZFAR 60000.0F

// The same camera with a far plane `zfar` (a stage's far background, drawn without depth).
static void match_view_far(MeshView *v, Vec2 cam_center, Vec2 cam_half, f32 unit_scale, f32 zfar)
{
    if (game_view(v, zfar)) return;
    const f32 fovy = 30.0F;
    f32 us = unit_scale > 0.0F ? unit_scale : 1.0F;
    Vec2 cg = { cam_center.x / us, cam_center.y / us };
    f32 hy = cam_half.y / us, hx = cam_half.x / us;
    f32 dist = hy / tanf(fovy * 0.5F * DEG);
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, hx / hy, dist * 0.05F, zfar);
    mesh_mat_lookat(view, (Vec3){ cg.x, cg.y, dist }, (Vec3){ cg.x, cg.y, 0.0F }, (Vec3){ 0, 1, 0 });
    memcpy(s_last_proj, proj, sizeof proj);
    s_last_eye = (Vec3){ cg.x, cg.y, dist }, s_last_at = (Vec3){ cg.x, cg.y, 0.0F };
    memset(v, 0, sizeof *v);
    mesh_mat_mul(v->view_proj, proj, view);
    memcpy(v->view, view, sizeof view);
}

// Remember the view just built (the fighters' camera) as the scene's.
static void scene_camera(Models *m, const MeshView *v)
{
    memcpy(m->scene_view, v->view, sizeof m->scene_view);
    memcpy(m->scene_proj, s_last_proj, sizeof m->scene_proj);
    m->scene_cam = true;
}

bool models_scene_camera(const Models *m, f32 view[16], f32 proj[16])
{
    if (!m || !m->scene_cam) return false;
    memcpy(view, m->scene_view, sizeof m->scene_view);
    memcpy(proj, m->scene_proj, sizeof m->scene_proj);
    return true;
}

void models_fighter_lights(const Models *m, const struct MeshView **out, u32 n)
{
    for (u32 g = 0; g < n; g++) out[g] = m && g < SM_GAME_COUNT && m->fighter_lit[g] ? &m->fighter_light[g] : NULL;
}

// The lights game g's fighters draw with this frame, kept for the effects (models_fighter_lights). Only the main
// scene's pass: a split screen's second pass or a portrait would overwrite it with another camera's.
static void keep_fighter_light(Models *m, GameId g, const MeshView *v)
{
    if (!m || (u32)g >= SM_GAME_COUNT || (s_split.on && s_split.pass != 0)) return;
    m->fighter_light[g] = *v;
    m->fighter_lit[g] = true;
}

// Melee fighters of a World (any entity of the Melee module), costumes from the descriptor.
static void melee_draw_fighters(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 port = e->fighter.port;
        if (e->kind != SM_KIND_FIGHTER || e->game != SM_GAME_MELEE || !split_draws(w, e)) continue;
        s32 costume = body_costume(d, w, e);
        theme_gate(m, d, port);
        MeshView shv;
        melee_draw_entity(m, w, prev, alpha, i, costume, trailer_shade_view(w, e, alpha, v, &shv));
    }
    m->theme_draw = true;
}

// Mario's Cape and Dr. Mario's Super Sheet: an item the game creates on the side B's first frame, hung from the
// fighter's right thumb (melee_cape_view). Here it is no entity (the sim only takes its item serial), so it is
// drawn from the fighter: its article's model and state animation under the part's matrix, like Peach's Toad.
static MeleeItemEntry *melee_cape_entry(Models *m, const World *w, const Entity *f, s32 article)
{
    const MeleeChar *c = (const MeleeChar *)world_char(w, f->fighter.chr);
    if (!c || article < 0 || (u32)article >= c->narticles || !c->articles[article].article) return NULL;
    s32 kind = c->base.kind;
    MeleeItemEntry *free_e = NULL;
    for (int i = 0; i < MAX_MELEE_ITEMS; i++) {
        MeleeItemEntry *e = &m->mi[i];
        if (e->used && e->kind == kind && e->article == article) return e->failed ? NULL : e;
        if (!e->used && !free_e) free_e = e;
    }
    if (!free_e) return NULL;
    MeleeItemEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->kind = kind;
    e->article = article;
    MeleeItemModel im;
    char err[256];
    if (!melee_item_model_load_anim(&im, world_data(w, SM_GAME_MELEE), c->articles[article].article, 2, NULL, err, sizeof err)) {
        SDL_Log("models: Melee cape (fighter %d article %d): %s", (int)kind, (int)article, err);
        melee_item_model_free(&im);
        e->failed = true;
        return NULL;
    }
    e->gpu = mesh_upload(&im.rm);
    e->nparts = im.nparts;
    e->parts = malloc(sizeof *e->parts * (im.nparts ? im.nparts : 1));
    memcpy(e->parts, im.parts, sizeof *e->parts * im.nparts);
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    rm_free(&im.rm);
    e->am = malloc(sizeof *e->am);
    *e->am = im;
    return e;
}

static void melee_draw_capes(Models *m, const World *w, const MeshView *v)
{
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *f = &w->entities[i];
        s32 article, state, part;
        f32 frame;
        if (!melee_cape_view(w, f, &article, &state, &frame, &part) || !split_draws(w, f)) continue;
        MeleeItemEntry *ie = melee_cape_entry(m, w, f, article);
        if (!ie || !ie->am) continue;
        MeleeItemModel *am = ie->am;
        if (am->hsd.skin.nslots > 160) continue;
        MeleeMtx hm;
        melee_joint_mtx(w, f, part, &hm);
        f32 att[3][4];
        memcpy(att, hm.m, sizeof att);
        Mat43 pals[160];
        u32 n = melee_item_model_pose(am, state, frame, -1.0F, (const f32(*)[4])att, pals, ie->parts);
        RmMtx34 root;
        memset(&root, 0, sizeof root);
        root.m[0][0] = root.m[1][1] = root.m[2][2] = 1.0F;
        for (u32 k = 0; k < am->hsd.skin.nslots; k++) {
            RmMtx34 q, o;
            for (int c = 0; c < 4; c++)
                for (int r = 0; r < 3; r++) q.m[r][c] = pals[k].m[c][r];
            o = mtx34_mul(&root, &q);
            for (int c = 0; c < 4; c++)
                for (int r = 0; r < 3; r++) pals[k].m[c][r] = o.m[r][c];
        }
        for (u32 k = 0; k < am->nmat; k++) mesh_set_part_material(ie->gpu, am->mat_part[k], &am->mat[k]);
        mesh_draw(ie->gpu, ie->parts, n, pals, am->hsd.skin.nslots, v);
        m->stats.draws++;
    }
}

// Mr. Game & Watch's normal attacks' articles (the greenhouse, manhole, torch, parachute, turtle, sparky): items the game
// makes and attaches to a part of his (Item_AttachGameWatchArticle), not entities here; drawn from his state
// (melee_gw_article_view) with his colours and outline shell (MeleeItemTint), like the cape above.
static void melee_draw_gw_articles(Models *m, const World *w, const MatchDesc *d, const MeshView *v)
{
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *f = &w->entities[i];
        s32 article, state, part, nst;
        f32 frame;
        if (!melee_gw_article_view(w, f, &article, &state, &frame, &part, &nst) || !split_draws(w, f)) continue;
        const MeleeChar *c = (const MeleeChar *)world_char(w, f->fighter.chr);
        if (!c || (u32)article >= c->narticles) continue;
        MeleeItemTint t;
        if (!melee_article_tint(w, (const CharData *)c, &c->articles[article], body_costume(d, w, f), &t)) continue;
        MeleeItemDef def = { .load_states = (u8)nst, .draw_anim = true };
        MeleeItemEntry *ie = melee_article_entry(m, w, &c->articles[article], (const CharData *)c, article, &def, &t);
        if (!ie || !ie->am || ie->am->hsd.skin.nslots > 160) continue;
        MeleeItemModel *am = ie->am;
        am->unhide_all = article == 1;   // the manhole, drawn from its script's unhide on (melee_gw_article_view)
        MeleeMtx hm;
        melee_joint_mtx(w, f, part, &hm);   // (a joint index: melee_gw_article_view)
        // lb_8000C2F8's constraints take the part's position and orientation, not its scale (his model is flat along one
        // axis and hides limbs by scaling joints to nothing): the columns normalised, a vanished one his root's
        MeleeMtx rm;
        melee_joint_mtx(w, f, 0, &rm);
        f32 att[3][4];
        for (int c = 0; c < 3; c++) {
            f32 l = sqrtf(hm.m[0][c] * hm.m[0][c] + hm.m[1][c] * hm.m[1][c] + hm.m[2][c] * hm.m[2][c]);
            const MeleeMtx *src = l > 1e-3F ? &hm : &rm;
            if (l <= 1e-3F) l = sqrtf(rm.m[0][c] * rm.m[0][c] + rm.m[1][c] * rm.m[1][c] + rm.m[2][c] * rm.m[2][c]);
            for (int r = 0; r < 3; r++) att[r][c] = l > 1e-6F ? src->m[r][c] / l : (r == c ? 1.0F : 0.0F);
        }
        for (int r = 0; r < 3; r++) att[r][3] = hm.m[r][3];
        Mat43 pals[160];
        u32 n = melee_item_model_pose(am, state, frame, -1.0F, (const f32(*)[4])att, pals, ie->parts);
        for (u32 k = 0; k < am->nmat; k++) mesh_set_part_material(ie->gpu, am->mat_part[k], &am->mat[k]);
        mesh_draw(ie->gpu, ie->parts, n, pals, am->hsd.skin.nslots, v);
        m->stats.draws++;
    }
}

// The egg a fighter is laid in (Yoshi's Egg Lay: the accessory model ftData.x48_items[3], hung from the fighter's TransN and
// scaled by xBC.size and the egg's growth, melee_yoshiegg_view): drawn from the fighter, the fighter itself hidden. Kirby's copy
// lays his own egg (his Yoshi hat file's model: melee_kb_hat_model_load MELEE_KB_HAT_EGG), cached under kind 4, article 3500.
static void melee_draw_eggs(Models *m, const World *w, const MeshView *v)
{
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *f = &w->entities[i];
        DataAddr joint;
        s32 part;
        f32 scale;
        bool kirby = false;
        if (!melee_yoshiegg_view(w, f, &joint, &part, &scale, &kirby) || !split_draws(w, f)) continue;
        s32 ekind = kirby ? 4 : 14, earticle = kirby ? 3500 : 3;
        MeleeItemEntry *free_e = NULL, *e = NULL;
        for (int k = 0; k < MAX_MELEE_ITEMS && !e; k++) {
            MeleeItemEntry *c = &m->mi[k];
            if (c->used && c->kind == ekind && c->article == earticle) e = c;
            else if (!c->used && !free_e) free_e = c;
        }
        if (!e) {
            if (!free_e) continue;
            e = free_e;
            memset(e, 0, sizeof *e);
            e->used = true, e->kind = ekind, e->article = earticle;
            MeleeItemModel im;
            char err[256];
            bool ok = kirby ? melee_kb_hat_model_load(&im, MELEE_FT_YOSHI, MELEE_KB_HAT_EGG, err, sizeof err)
                            : melee_item_model_load_joint(&im, world_data(w, SM_GAME_MELEE), joint, err, sizeof err);
            if (!ok) {
                SDL_Log("models: Melee %s egg: %s", kirby ? "Kirby's" : "Yoshi's", err);
                melee_item_model_free(&im);
                e->failed = true;
                continue;
            }
            e->gpu = mesh_upload(&im.rm);
            e->nparts = im.nparts;
            e->parts = malloc(sizeof *e->parts * (im.nparts ? im.nparts : 1));
            memcpy(e->parts, im.parts, sizeof *e->parts * im.nparts);
            m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
            melee_item_model_free(&im);
        }
        if (e->failed || !e->gpu) continue;
        MeleeMtx hm;
        melee_joint_mtx(w, f, part, &hm);
        Mat43 pal;
        for (int c = 0; c < 3; c++)
            for (int r = 0; r < 3; r++) pal.m[c][r] = hm.m[r][c] * scale;
        // (the egg's centre is the hurtbox's: 7.5 above TransN at full size)
        f32 lift = 7.5F * (scale / 2.4F);
        for (int r = 0; r < 3; r++) pal.m[3][r] = hm.m[r][3] + hm.m[r][1] * lift;
        mesh_draw(e->gpu, e->parts, e->nparts, &pal, 1, v);
        m->stats.draws++;
    }
}

// Held and worn models drawn from a fighter's state (the sim makes none of them an entity). Kirby's: the Hammer of his side B (the
// article ftData.x48_items[1], hung on his right hand's fingers: itkirbyhammer.c), the star of a lost ability, his copy hat (the hat
// file's joint tree on his joint 6: ftKb_UnkMtxFunc0) and the hat file's props (Marth's / Roy's sword, Fox's / Falco's blaster).
// Fox's and Falco's own blaster (ftData.x48_items[1], itfoxblaster.c). Cached with the item models under the fighter's kind and
// article keys 3000 (hammer), 3050 (star), 3100 + the hat's kind (hat), 3200 + kind (sword), 3300 + kind (Kirby's gun), 3400 (gun).
enum { PROP_HAMMER = 3000, PROP_STAR = 3050, PROP_HAT = 3100, PROP_SWORD = 3200, PROP_KB_GUN = 3300, PROP_GUN = 3400 };
static MeleeItemEntry *melee_prop_entry(Models *m, const World *w, const Entity *f, s32 key)
{
    const MeleeChar *c = (const MeleeChar *)world_char(w, f->fighter.chr);
    s32 kind = c ? c->base.kind : -1;
    MeleeItemEntry *free_e = NULL;
    for (int i = 0; i < MAX_MELEE_ITEMS; i++) {
        MeleeItemEntry *e = &m->mi[i];
        if (e->used && e->kind == kind && e->article == key) return e->failed ? NULL : e;
        if (!e->used && !free_e) free_e = e;
    }
    if (!free_e || !c) return NULL;
    MeleeItemEntry *e = free_e;
    memset(e, 0, sizeof *e);
    e->used = true, e->kind = kind, e->article = key;
    MeleeItemModel im;
    char err[256];
    bool ok;
    const DataArena *a = world_data(w, SM_GAME_MELEE);
    if (key == PROP_HAMMER || key == PROP_STAR || key == PROP_GUN) {
        DataAddr art = c->items_tab ? be_u32(data_ptr(a, c->items_tab + (key == PROP_STAR ? 8 : 4))) : 0;
        ok = art && (key == PROP_GUN ? melee_item_model_load_held(&im, a, art, err, sizeof err)
                                     : melee_item_model_load(&im, a, art, err, sizeof err));
        if (!art) snprintf(err, sizeof err, "no article");
    } else {
        s32 what = key >= PROP_KB_GUN ? MELEE_KB_HAT_GUN : key >= PROP_SWORD ? MELEE_KB_HAT_SWORD : MELEE_KB_HAT_MODEL;
        ok = melee_kb_hat_model_load(&im, key % 100, what, err, sizeof err);
    }
    if (!ok) {
        SDL_Log("models: Melee fighter %d prop %d: %s", (int)kind, (int)key, err);
        melee_item_model_free(&im);
        e->failed = true;
        return NULL;
    }
    e->gpu = mesh_upload(&im.rm);
    e->nparts = im.nparts;
    e->parts = malloc(sizeof *e->parts * (im.nparts ? im.nparts : 1));
    memcpy(e->parts, im.parts, sizeof *e->parts * im.nparts);
    m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
    melee_item_model_free(&im);
    return e;
}

// A prop at joint `jt`: `cns` places it by the joint's position and orientation at scale `s` (lb_8000C2F8's constraints: a held
// item's attach bone, Fighter.x20A0_accessory), else by the joint's whole matrix.
static void melee_draw_prop(Models *m, const World *w, const Entity *f, MeleeItemEntry *ie, s32 jt, bool cns, f32 s, const MeshView *v)
{
    if (!ie || !ie->gpu) return;
    MeleeMtx hm;
    melee_joint_mtx(w, f, jt, &hm);
    Mat43 pal;
    for (int c = 0; c < 3; c++) {
        f32 k = 1.0F;
        if (cns) {
            f32 l = sqrtf(hm.m[0][c] * hm.m[0][c] + hm.m[1][c] * hm.m[1][c] + hm.m[2][c] * hm.m[2][c]);
            k = l > 1e-6F ? s / l : 0.0F;
        }
        for (int r = 0; r < 3; r++) pal.m[c][r] = hm.m[r][c] * k;
    }
    for (int r = 0; r < 3; r++) pal.m[3][r] = hm.m[r][3];
    mesh_draw(ie->gpu, ie->parts, ie->nparts, &pal, 1, v);
    m->stats.draws++;
}

// A posed Melee fighter's results-screen prop (melee_demo_prop: Fox's blaster, Ness's bat) on its part's joint of `world` (the pose's joint
// matrices, model scale in them), placed as melee_draw_prop's constrained one. Cached with the item models under key 3500.
static void melee_draw_demo_prop(Models *m, const MeleeFighterEntry *fe, const RmMtx34 *world, s32 demo, f32 frame, const MeshView *v)
{
    s32 part;
    f32 k;
    const s32 kind = fe->m.kind;
    if (!world || !melee_demo_prop(kind, demo, frame, &part, &k)) return;
    const s32 jt = melee_ftpart_joint(&fe->m, part);
    if (jt < 0 || (u32)jt >= fe->m.hsd.tree.n) return;
    MeleeItemEntry *e = NULL, *free_e = NULL;
    for (int i = 0; i < MAX_MELEE_ITEMS && !e; i++) {
        MeleeItemEntry *x = &m->mi[i];
        if (x->used && x->kind == kind && x->article == 3500) e = x;
        else if (!x->used && !free_e) free_e = x;
    }
    if (!e) {
        if (!free_e) return;
        e = free_e;
        memset(e, 0, sizeof *e);
        e->used = true, e->kind = kind, e->article = 3500;
        MeleeItemModel im;
        char err[256];
        if (!melee_demo_prop_model_load(&im, kind, err, sizeof err)) {
            SDL_Log("models: Melee fighter %d results prop: %s", (int)kind, err);
            melee_item_model_free(&im);
            e->failed = true;
            return;
        }
        e->gpu = mesh_upload(&im.rm);
        e->nparts = im.nparts;
        e->parts = malloc(sizeof *e->parts * (im.nparts ? im.nparts : 1));
        memcpy(e->parts, im.parts, sizeof *e->parts * im.nparts);
        m->stats.gpu_bytes += mesh_gpu_bytes(e->gpu);
        melee_item_model_free(&im);
    }
    if (e->failed || !e->gpu) return;
    const RmMtx34 *hm = &world[jt];
    const f32 s = k * fe->m.model_scale;   // (it_8026BAE8: the owner's x34_scale.y * model_scaling, Ness's bat 0.8 of it)
    Mat43 pal;
    for (int c = 0; c < 3; c++) {
        f32 l = sqrtf(hm->m[0][c] * hm->m[0][c] + hm->m[1][c] * hm->m[1][c] + hm->m[2][c] * hm->m[2][c]);
        f32 q = l > 1e-6F ? s / l : 0.0F;
        for (int r = 0; r < 3; r++) pal.m[c][r] = hm->m[r][c] * q;
    }
    for (int r = 0; r < 3; r++) pal.m[3][r] = hm->m[r][3];
    mesh_draw(e->gpu, e->parts, e->nparts, &pal, 1, v);
    m->stats.draws++;
}

static void melee_draw_kirby_props(Models *m, const World *w, const MeshView *v)
{
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *f = &w->entities[i];
        if (f->kind != SM_KIND_FIGHTER || f->game != SM_GAME_MELEE || !split_draws(w, f)) continue;
        const CharData *cd = world_char(w, f->fighter.chr);
        if (!cd) continue;
        const MeleeChar *c = (const MeleeChar *)cd;
        // the blaster (itfoxblaster.c): Item_8026AB54 hangs it on its owner's hand joint (it_802742F4), at the owner's model
        // scale (it_8026BAE8)
        s32 gun_joint = 0, gun = melee_fox_gun_view(w, f, &gun_joint);
        if (gun >= 0)
            melee_draw_prop(m, w, f, melee_prop_entry(m, w, f, cd->kind == MELEE_FT_KIRBY ? PROP_KB_GUN + gun : PROP_GUN), gun_joint,
                            true, c->si.model_scaling, v);
        if (cd->kind != MELEE_FT_KIRBY) continue;
        s32 article, joint;
        if (melee_kb_hammer_view(f, &article, &joint)) melee_draw_prop(m, w, f, melee_prop_entry(m, w, f, PROP_HAMMER), joint, false, 1.0F, v);
        {   // the star of a lost ability (it_802ADA1C: It_Kind_Unk1, ftData.x48_items[2]): falls on the item's gravity for its lifetime
            const DataArena *da = world_data(w, SM_GAME_MELEE);
            DataAddr art = c->items_tab ? be_u32(data_ptr(da, c->items_tab + 8)) : 0;
            DataAddr com = art ? be_u32(data_ptr(da, art)) : 0, spc = art ? be_u32(data_ptr(da, art + 4)) : 0;
            Vec3 sp;
            if (com && spc && melee_kb_star_view(w, f, be_f32(data_ptr(da, com + 0x10)), be_f32(data_ptr(da, com + 0x14)),
                                                 be_f32(data_ptr(da, spc)), &sp)) {
                MeleeItemEntry *ie = melee_prop_entry(m, w, f, PROP_STAR);
                if (ie && ie->gpu) {
                    Mat43 pal;
                    memset(&pal, 0, sizeof pal);
                    pal.m[1][1] = 1.0F;
                    pal.m[0][2] = -1.0F, pal.m[2][0] = 1.0F;   // the model lies in the depth plane: a quarter turn about Y faces the camera
                    pal.m[3][0] = sp.x, pal.m[3][1] = sp.y, pal.m[3][2] = sp.z;
                    mesh_draw(ie->gpu, ie->parts, ie->nparts, &pal, 1, v);
                    m->stats.draws++;
                }
            }
        }
        // the hat: a joint tree on joint 6, except the copies whose hat is meshes on his own bones (melee_draw_entity)
        s32 hat = melee_kb_hat_kind(f);
        if (hat != MELEE_FT_KIRBY && !melee_kb_parts_hat(hat)) melee_draw_prop(m, w, f, melee_prop_entry(m, w, f, PROP_HAT + hat), KB_JOINT_HAT, false, 1.0F, v);
        // Marth's / Roy's sword (setupStartAccessory: on ftParts_GetBoneIndex(FtPart_RThumbNb), his joint 44, scaled by
        // ftCommon_GetModelScale)
        s32 sword = melee_kb_mars_sword_view(w, f);
        if (sword) melee_draw_prop(m, w, f, melee_prop_entry(m, w, f, PROP_SWORD + sword), 44, true, c->si.model_scaling, v);
    }
}

// Melee's articles (projectiles) of a World: each one's model at its root joint's transform, the
// one its hitboxes are placed with (melee_item_point: position, MeleeItem.rot and .scale), so a
// laser stretches with its z scale. Interpolated in position from the slot's same occupant.
static void melee_draw_items(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    melee_draw_capes(m, w, v);
    melee_draw_eggs(m, w, v);
    melee_draw_kirby_props(m, w, v);
    melee_draw_gw_articles(m, w, d, v);
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *f = &w->entities[i];
        if (f->kind == SM_KIND_FIGHTER && f->game == SM_GAME_MELEE && split_draws(w, f)) {
            const CharData *cd = world_char(w, f->fighter.chr);
            if (cd && cd->kind == MELEE_FT_PEACH) melee_draw_parasol(m, w, f, v);
        }
    }
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_ARTICLE || e->game != SM_GAME_MELEE || !split_draws(w, e)) continue;
        if (e->art.kind == 96) {   // Samus's Grapple Beam (It_Kind_Samus_GBeam): its links, no model of its own
            MeleeMtx lk[40];
            s32 type[40];
            f32 frame;
            s32 n = melee_gbeam_view(w, e, lk, type, &frame, 40);
            for (s32 k = 0; k < n; k++) {
                MeleeItemEntry *le = melee_gbeam_entry(m, w, e, type[k]);
                if (!le || !le->am) continue;
                MeleeItemModel *am = le->am;
                Mat43 pals[64];
            if (am->hsd.skin.nslots > 64) continue;
                am->bb_view = v->view;   // the links' billboard joints face the camera
                memcpy(am->bb_root, lk[k].m, sizeof am->bb_root);
                u32 np = melee_item_model_pose(am, 0, frame, -1.0F, NULL, pals, le->parts);
                RmMtx34 root;
                memcpy(root.m, lk[k].m, sizeof root.m);
                if (am->bb_applied) memset(&root, 0, sizeof root), root.m[0][0] = root.m[1][1] = root.m[2][2] = 1.0F;
                for (u32 q = 0; q < am->hsd.skin.nslots; q++) {
                    RmMtx34 qm, o;
                    for (int c = 0; c < 4; c++)
                        for (int r = 0; r < 3; r++) qm.m[r][c] = pals[q].m[c][r];
                    o = mtx34_mul(&root, &qm);
                    for (int c = 0; c < 4; c++)
                        for (int r = 0; r < 3; r++) pals[q].m[c][r] = o.m[r][c];
                }
                for (u32 q = 0; q < am->nmat; q++) mesh_set_part_material(le->gpu, am->mat_part[q], &am->mat[q]);
                mesh_draw(le->gpu, le->parts, np, pals, am->hsd.skin.nslots, v);
                m->stats.draws++;
            }
            continue;
        }
        if (e->art.kind == 97) {   // Sheik's Chain (ItemKind It_Kind_Seak_Chain): its links, no model of its own
            MeleeMtx lk[32];
            s32 n = melee_chain_view(w, e, lk, 32);
            for (s32 k = 0; k < n; k++) {
                bool tip = k == n - 1;
                MeleeItemEntry *le = melee_chain_entry(m, w, e, tip);
                if (!le) break;
                Mat43 pal;
                for (int c = 0; c < 4; c++)
                    for (int r = 0; r < 3; r++) pal.m[c][r] = lk[k].m[r][c];
                mesh_draw(le->gpu, le->parts, le->nparts, &pal, 1, v);
                m->stats.draws++;
            }
            continue;
        }
        if (e->art.kind == 64 || e->art.kind == 65) {   // Link's / Young Link's arrow in flight: its trail models (it_802A7D8C)
            MeleeMtx tm[2];
            s32 n = melee_arrow_trail_view(w, e, tm);
            for (s32 k = 0; k < n; k++) {
                MeleeItemEntry *le = melee_arrow_trail_entry(m, w, e, k);
                if (!le) continue;
                Mat43 pal;
                for (int c = 0; c < 4; c++)
                    for (int r = 0; r < 3; r++) pal.m[c][r] = tm[k].m[r][c];
                mesh_draw(le->gpu, le->parts, le->nparts, &pal, 1, v);
                m->stats.draws++;
            }
        }
        if (e->art.kind == 62 || e->art.kind == 63) {   // Link's / Young Link's Hookshot: the chain's links over the item's own model
            MeleeMtx lk[32];
            u8 which[32];
            s32 n = melee_hook_view(w, e, lk, which, 32);
            for (s32 k = 0; k < n; k++) {
                MeleeItemEntry *le = melee_hook_entry(m, w, e, which[k]);
                if (!le) continue;
                Mat43 pal;
                for (int c = 0; c < 4; c++)
                    for (int r = 0; r < 3; r++) pal.m[c][r] = lk[k].m[r][c];
                mesh_draw(le->gpu, le->parts, le->nparts, &pal, 1, v);
                m->stats.draws++;
            }
        }
        s32 owner_costume = 0;
        if (e->link.owner >= 0) {   // (Mr. Game & Watch's articles wear his costume's colour)
            const Entity *o = world_entity((World *)w, e->link.owner);
            if (o && o->kind == SM_KIND_FIGHTER) owner_costume = body_costume(d, w, o);
        }
        MeleeItemEntry *ie = melee_item_entry(m, w, e, owner_costume);
        if (!ie) continue;
        const MeleeItem *it = melee_citem(e);
        if (it->flags & MIT_HIDDEN) continue;   // JOBJ_HIDDEN (it_8026BB44): an exploded missile or bomb
        if (melee_itco_blink_hidden(w, e)) continue;   // a common item's last frames of life blink (it_802728C8)
        if ((it->flags & MIT_HELD) && it->holder >= 0 && it->holder < w->nentities &&
            !melee_item_shown_by_holder(w, &w->entities[it->holder], e))
            continue;   // ftLib_IsItemVisible: the holder's script hid it (Link's bow puts the bomb away)
        Vec3 pos = e->posture.pos;
        if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind &&
            prev->entities[i].link.serial == e->link.serial) {
            Vec3 q = prev->entities[i].posture.pos;
            pos = (Vec3){ q.x + (pos.x - q.x) * alpha, q.y + (pos.y - q.y) * alpha, q.z + (pos.z - q.z) * alpha };
        }
        MeleeMtx mt;
        // A thrown item's spin (melee_item_spin, it_80274A64): the model's spinning joint turns by MeleeItem.spin,
        // interpolated from the slot's same occupant. Level 0 is the root (the item's own rotation), level 1 its
        // first child, turned about its pivot (the baked model has every joint at rest).
        f32 spin = it->spin;
        if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind &&
            prev->entities[i].link.serial == e->link.serial)
            spin = melee_citem(&prev->entities[i])->spin + (spin - melee_citem(&prev->entities[i])->spin) * alpha;
        const MeleeArticle *sar = melee_item_article(w, e);
        const s32 spin_level = sar ? sar->spin_level : -1;
        Vec3 rot = it->rot;
        // the axis is ItemAttr.x1_1 (xDC8.x17: 0 Z, 1 X, 2 Y): the fighters' spinning items turn about Z, the common ones name theirs
        u32 spin_axis = 0;
        if (sar && sar->common && it->article >= MELEE_ART_COMMON) spin_axis = ItemAttr_x1_1(data_ptr(world_data(w, SM_GAME_MELEE), sar->common));
        if (spin_level == 0) {
            if (spin_axis == 1) rot.x = spin;
            else if (spin_axis == 2) rot.y += spin;
            else rot.z = spin;
        }
        const MeleeItemDef *gdef = ie->am ? melee_item_def(w, e) : NULL;
        bool grand = gdef && (gdef->grand_scale || gdef->child_scale) && it->model_scale > 0.0F;   // the scale is on that joint only
        mskel_srt_mtx(&mt, it->model_scale > 0.0F && !grand ? v3(it->model_scale, it->model_scale, it->model_scale) : it->scale, rot, pos);
        if (spin_level == 1 && !(it->flags & MIT_HELD)) {
            // mt * (T(t) Rz(d) T(-t)), d = the spin past the joint's rest angle
            f32 d = spin - sar->j1_r.z, c = cosf(d), sn = sinf(d), tx = sar->j1_t.x, ty = sar->j1_t.y;
            f32 lx = tx - (c * tx - sn * ty), ly = ty - (sn * tx + c * ty);
            for (int r = 0; r < 3; r++) {
                f32 a0 = mt.m[r][0], a1 = mt.m[r][1];
                mt.m[r][3] += a0 * lx + a1 * ly;
                mt.m[r][0] = a0 * c + a1 * sn;
                mt.m[r][1] = -a0 * sn + a1 * c;
            }
        }
        if ((it->flags & MIT_HELD) && it->holder >= 0 && it->holder < w->nentities) {
            // a held item hangs from its holder's hand (melee_helditem.c): its attach bone takes the hand's
            // transform, its root sits back by the bone's offset; its own Item.pos is where it was pulled
            const Entity *f = &w->entities[it->holder];
            MeleeMtx hm;
            melee_joint_mtx(w, f, it->hold_part, &hm);
            Vec3 b = melee_item_attach_back(w, e);
            Vec3 sc = it->scale;
            for (int r = 0; r < 3; r++) {
                mt.m[r][0] = hm.m[r][0] * sc.x;
                mt.m[r][1] = hm.m[r][1] * sc.y;
                mt.m[r][2] = hm.m[r][2] * sc.z;
                mt.m[r][3] = hm.m[r][3] + hm.m[r][0] * b.x * sc.x + hm.m[r][1] * b.y * sc.y + hm.m[r][2] * b.z * sc.z;
            }
        }
        {
            const MeleeItemDef *rd = melee_item_def(w, e);
            if (rd && rd->draw_root) rd->draw_root(w, e, mt.m);
        }
        if (ie->am) {   // an animated item (Toad): its state's animation at the item's frame, under its root
            if (it->flags & MIT_HIDDEN) continue;
            MeleeItemModel *am = ie->am;
            const MeleeItemDef *def = melee_item_def(w, e);
            s32 desc = def && def->descs && it->msid >= 0 && it->msid < def->nstates ? def->descs[it->msid] : it->msid;
            Mat43 pals[160];   // (the Lip's Stick's flower has 80)
            if (am->hsd.skin.nslots > 160) continue;
            // held by a fighter's part (Toad: Item_AttachToParent): the attach bone takes the part's matrix
            f32 att[3][4];
            bool held = (it->flags & MIT_HELD) && it->holder >= 0 && it->holder < w->nentities;
            if (held) {
                MeleeMtx hm;
                melee_joint_mtx(w, &w->entities[it->holder], it->hold_part, &hm);
                for (int r = 0; r < 3; r++) {
                    att[r][0] = hm.m[r][0] * it->scale.x;
                    att[r][1] = hm.m[r][1] * it->scale.y;
                    att[r][2] = hm.m[r][2] * it->scale.z;
                    att[r][3] = hm.m[r][3];
                }
            }
            f32 face = def && def->draw_face ? (f32)def->draw_face(e) : -1.0F;
            am->scale_joint = grand && def && def->grand_scale ? melee_item_model_grandchild(am) : 0;
            if (def && def->child_scale && it->model_scale > 0.0F)
                for (u32 j = 1; j < am->hsd.tree.n && am->scale_joint == 0; j++)
                    if (am->hsd.tree.parent[j] == 0) am->scale_joint = (s32)j;
            am->scale_value = it->model_scale;
            am->roty_joint = def && def->draw_grand_ry ? melee_item_model_grandchild(am) : 0;
            am->roty_value = def && def->draw_grand_ry ? def->draw_grand_ry(e) : 0.0F;
            am->grand_t_mode = 0;
            if (def && def->draw_grand_t) {
                bool neg = false;
                if (def->draw_grand_t(w, e, &am->grand_t, &neg)) am->grand_t_mode = neg ? 2 : 1;
            }
            am->child_rot_on = am->child_hidden = false;
            if (def && def->draw_child) am->child_rot_on = def->draw_child(e, &am->child_rot, &am->child_hidden);
            am->bb_view = v->view;   // billboard joints (PK Thunder's flares and bolts) face the camera
            memcpy(am->bb_root, mt.m, sizeof am->bb_root);
            u32 n = melee_item_model_pose(am, desc, def && def->draw_frame ? def->draw_frame(e) : it->anim_frame, face, held ? (const f32(*)[4])att : NULL, pals, ie->parts);
            RmMtx34 root;
            memcpy(root.m, mt.m, sizeof root.m);
            // (a held model with no attach joint of its own, the Lip's Stick's flower, stays under the hold's root matrix)
            if ((held && am->attach_joint > 0) || am->bb_applied) memset(&root, 0, sizeof root), root.m[0][0] = root.m[1][1] = root.m[2][2] = 1.0F;
            for (u32 k = 0; k < am->hsd.skin.nslots; k++) {
                RmMtx34 q, o;
                for (int c = 0; c < 4; c++)
                    for (int r = 0; r < 3; r++) q.m[r][c] = pals[k].m[c][r];
                o = mtx34_mul(&root, &q);
                for (int c = 0; c < 4; c++)
                    for (int r = 0; r < 3; r++) pals[k].m[c][r] = o.m[r][c];
            }
            for (u32 k = 0; k < am->nmat; k++) mesh_set_part_material(ie->gpu, am->mat_part[k], &am->mat[k]);
            mesh_draw(ie->gpu, ie->parts, n, pals, am->hsd.skin.nslots, v);
            m->stats.draws++;
            continue;
        }
        Mat43 pal;
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 3; r++) pal.m[c][r] = mt.m[r][c];
        mesh_draw(ie->gpu, ie->parts, ie->nparts, &pal, 1, v);
        m->stats.draws++;
    }
}

// Brawl's articles with a model of their own (Mario's fireball, Cape, F.L.U.D.D. and its water; Luigi's fireball): the
// model of the article's Etc group (brawl_art_draw_info), its bones as the sim poses them (brawl_art_pose), the previous
// tick's pose blended in for interpolation. Claim brawl.art.draw.
static BrawlArtGpu *brawl_art_gpu(Models *m, s32 kind, s32 group, bool costume)
{
    BrawlArtGpu *free_slot = NULL;
    for (int i = 0; i < MAX_BRAWL_ART_MODELS; i++) {
        BrawlArtGpu *g = &m->ba[i];
        if (g->used && g->kind == kind && g->group == group && g->costume == costume) return g->ok ? g : NULL;
        if (!g->used && !free_slot) free_slot = g;
    }
    if (!free_slot) return NULL;
    free_slot->used = true;
    free_slot->kind = kind, free_slot->group = group, free_slot->costume = costume;
    if (!brawl_article_model_load(&free_slot->m, kind, group, costume)) return NULL;
    free_slot->gpu = mesh_upload(&free_slot->m.rm);
    if (!free_slot->m.af) rm_free(&free_slot->m.rm);   // (an animated model keeps its CPU copy for its materials)
    free_slot->ok = free_slot->gpu != NULL;
    return free_slot->ok ? free_slot : NULL;
}

// The view's world -> eye (3 x 4) and its inverse (the view is a rotation and a translation) for brawl_mdl_billboard
static void brawl_view34(const MeshView *v, f32 view[3][4], f32 cam[3][4])
{
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) view[r][c] = v->view[c * 4 + r];
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) cam[r][c] = view[c][r];
        cam[r][3] = -(view[0][r] * view[0][3] + view[1][r] * view[1][3] + view[2][r] * view[2][3]);
    }
}

static void brawl_draw_articles(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    static Mat43 cur[SM_MAX_BONES], old[SM_MAX_BONES];
    static RmMtx34 world[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 kind, group;
        bool costume;
        f32 scale;
        if (e->kind != SM_KIND_ARTICLE || e->game != SM_GAME_BRAWL || !brawl_art_draw_info(w, e, &kind, &group, &costume, &scale)) continue;
        if (kind == 0x12 && costume) {   // Mr. Game & Watch's props in his colour (brawl_gw_colour; claim brawl.gnw.colours)
            const Entity *o = article_owner((World *)w, e);
            const s32 col = o && o->kind == SM_KIND_FIGHTER ? brawl_gw_colour(kind, body_costume(d, w, o)) : 0;
            group |= col << BRAWL_ART_COLOUR_SHIFT;
        }
        BrawlArtGpu *g = brawl_art_gpu(m, kind, group, costume);
        if (!g || g->m.mdl.nbones > SM_MAX_BONES || g->m.mdl.ndraws > 1024 || g->m.mdl.skin.nslots > RM_MAX_BONES) continue;
        u32 n = brawl_art_pose(w, e, cur);
        if (!n) continue;
        Vec3 shift;
        f32 roll, slen;
        const bool shifted = brawl_art_draw_shift(w, e, &shift, &roll, &slen);
        if (shifted && slen > 0.0F) {   // (stretched along its own up axis to its share of the Chain: the extent of its bones above its root, plus the leaf's)
            f32 top = 0.0F;
            for (u32 b = 0; b < n; b++) {
                f32 hgt = cur[b].m[3][1] - e->posture.pos.y;
                if (hgt > top) top = hgt;
            }
            top += 1.5F;
            const f32 k = top > 0.5F ? slen / top : 1.0F;
            for (u32 b = 0; b < n; b++) {
                for (int q = 0; q < 4; q++) cur[b].m[q][1] *= q == 3 ? 1.0F : k;
                cur[b].m[3][1] = e->posture.pos.y + (cur[b].m[3][1] - e->posture.pos.y) * k;
            }
        }
        if (shifted) {
            const f32 cs = cosf(roll), sn = sinf(roll);   // (about z through the new place; a Pikmin on the Chain lies along it)
            const Vec3 c = v3(e->posture.pos.x + shift.x, e->posture.pos.y + shift.y, e->posture.pos.z + shift.z);
            for (u32 b = 0; b < n; b++) {
                for (int k = 0; k < 3; k++) {
                    f32 x = cur[b].m[k][0], y = cur[b].m[k][1];
                    cur[b].m[k][0] = cs * x - sn * y, cur[b].m[k][1] = sn * x + cs * y;
                }
                f32 x = cur[b].m[3][0] + shift.x - c.x, y = cur[b].m[3][1] + shift.y - c.y;
                cur[b].m[3][0] = c.x + cs * x - sn * y, cur[b].m[3][1] = c.y + sn * x + cs * y, cur[b].m[3][2] += shift.z;
            }
        }
        bool lerp = false;
        if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind && prev->entities[i].game == e->game) {
            const Entity *pe = &prev->entities[i];
            f32 dx = pe->posture.pos.x - e->posture.pos.x, dy = pe->posture.pos.y - e->posture.pos.y;
            lerp = dx * dx + dy * dy < 40.0F * 40.0F && brawl_cart(pe)->index == brawl_cart(e)->index && brawl_cart(pe)->motion == brawl_cart(e)->motion &&
                   brawl_art_pose(prev, pe, old) == n && !shifted;
        }
        for (u32 b = 0; b < g->m.mdl.nbones; b++) {
            if (b >= n) {
                world[b] = g->m.mdl.bone[b].bind;
                continue;
            }
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 4; k++) {
                    f32 a = cur[b].m[k][r];
                    world[b].m[r][k] = lerp ? old[b].m[k][r] + (a - old[b].m[k][r]) * alpha : a;
                }
        }
        if (scale != 1.0F) {   // Model.setScale: about the article's own centre
            for (u32 b = 0; b < g->m.mdl.nbones; b++)
                for (int r = 0; r < 3; r++) {
                    f32 c = r == 0 ? e->posture.pos.x : r == 1 ? e->posture.pos.y : e->posture.pos.z;
                    for (int k = 0; k < 4; k++) world[b].m[r][k] *= scale;
                    world[b].m[r][3] += c * (1.0F - scale);
                }
        }
        {   // its billboard nodes face the camera (Mario's and Luigi's fireballs: the flame discs on fireA / freaA / freaB / genzan; claim brawl.art.billboard)
            f32 bv[3][4], bc[3][4];
            brawl_view34(v, bv, bc);
            brawl_mdl_billboard(&g->m.mdl, world, g->m.mdl.nbones, bv, bc);
        }
        brawl_article_model_palette(&g->m, world, pal);
        if (g->m.af) {   // the motion file's material animation at the article's frame (F.L.U.D.D.'s water)
            static u32 mpart[8];
            static RmDraw mmat[8];
            u32 nm = brawl_article_model_materials(&g->m, brawl_art_material_frame(w, e), mpart, mmat, 8);
            for (u32 k = 0; k < nm; k++) mesh_set_part_material(g->gpu, mpart[k], &mmat[k]);
        }
        s32 digit = brawl_art_digit(w, e);
        u32 np = digit >= 0 ? brawl_article_model_parts_set(&g->m, parts, digit) : brawl_article_model_parts(&g->m, parts);
        s32 held = brawl_art_held_needles(w, e);   // (Sheik's hand: only as many needles as she holds)
        if (held >= 0) {
            u32 k = 0;
            for (u32 j = 0; j < np; j++) {
                u32 node = UINT32_MAX;
                for (u32 q = 0; q < g->m.mdl.ndraws; q++)
                    if (g->m.part[q] == parts[j]) node = g->m.node[q];
                if (node == UINT32_MAX || (node >= 2 && (s32)node - 1 <= held)) parts[k++] = parts[j];
            }
            np = k;
        }
        if (brawl_art(e)->code == BRAWL_ARTC_DGUN || brawl_art(e)->code == BRAWL_ARTC_PIKMIN) {   // (the Pikmin's leaf, bud or flower; the Popgun's tube states: only the group its owner's status names)
            u32 k = 0;
            for (u32 j = 0; j < np; j++) {
                u32 node = UINT32_MAX;
                for (u32 q = 0; q < g->m.mdl.ndraws; q++)
                    if (g->m.part[q] == parts[j]) node = g->m.node[q];
                if (node == UINT32_MAX || brawl_art_node_shown(w, e, node)) parts[k++] = parts[j];
            }
            np = k;
        }
        const s32 flash_of = brawl_art_flash_owner(w, e);   // (Meta Knight's mantle takes his flash: claim brawl.metaknight.mantle-flash)
        if (flash_of >= 0) fighter_overlay(m, w, flash_of);
        mesh_draw(g->gpu, parts, np, pal, g->m.mdl.skin.nslots, v);
        m->stats.draws++;
    }
    // Kirby's own props (the Hammer's head in his hand, the Stone's body): not articles of the sim, posed from his state (brawl_kirby_prop)
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 ai;
        if (e->kind != SM_KIND_FIGHTER || e->game != SM_GAME_BRAWL) continue;
        s32 grp;
        u32 n = brawl_kirby_prop(w, e, &ai, &grp, cur);
        if (!n) continue;
        BrawlArtGpu *g = brawl_art_gpu(m, brawl_char(w, e)->base.kind, grp, false);
        if (!g || g->m.mdl.nbones > SM_MAX_BONES || g->m.mdl.ndraws > 1024 || g->m.mdl.skin.nslots > RM_MAX_BONES) continue;
        for (u32 b = 0; b < g->m.mdl.nbones; b++) {
            if (b >= n) {
                world[b] = g->m.mdl.bone[b].bind;
                continue;
            }
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 4; k++) world[b].m[r][k] = cur[b].m[k][r];
        }
        brawl_article_model_palette(&g->m, world, pal);
        if (g->m.af) {
            static u32 mpart[8];
            static RmDraw mmat[8];
            u32 nm = brawl_article_model_materials(&g->m, 0.0F, mpart, mmat, 8);
            for (u32 k = 0; k < nm; k++) mesh_set_part_material(g->gpu, mpart[k], &mmat[k]);
        }
        u32 np = brawl_article_model_parts(&g->m, parts);
        mesh_draw(g->gpu, parts, np, pal, g->m.mdl.skin.nslots, v);
        m->stats.draws++;
    }
}


// An enemy's model of the kind, loaded on first sight (NULL: none free or the load failed).
static BrawlEnemyGpu *enemy_gpu(Models *m, const World *w, s32 kind)
{
    const BrawlEnemyData *d = brawl_enemy_data_of(w, kind);
    BrawlEnemyGpu *g = NULL;
    for (u32 k = 0; k < BEN_KINDS && !g; k++)
        if (m->en[k].tried && m->en[k].kind == kind) g = &m->en[k];
    for (u32 k = 0; k < BEN_KINDS && !g; k++)
        if (!m->en[k].tried) g = &m->en[k];
    if (!d || !g) return NULL;
    if (!g->tried) {
        g->tried = true;
        g->kind = kind;
        const f64 t0 = importer_now_ms();
        if (brawl_enemy_model_load(&g->m, kind, d)) {
            u64 bytes = (u64)g->m.am.rm.nv * sizeof(RmVertex);   // (the upload's vertices and textures, for the log)
            for (u32 t = 0; t < g->m.am.rm.nt; t++) bytes += rm_chain_bytes(g->m.am.rm.t[t].w, g->m.am.rm.t[t].h, rm_texture_levels(&g->m.am.rm.t[t]));
            const f64 t1 = importer_now_ms();
            g->gpu = mesh_upload(&g->m.am.rm);
            if (!g->m.keep_rm) rm_free(&g->m.am.rm);   // (a model with material animations keeps it: its materials are rebuilt each frame)
            g->ok = g->gpu != NULL;
            if (g->m.held_bone >= 0) {
                g->held_gpu = mesh_upload(&g->m.held.rm);
                rm_free(&g->m.held.rm);
            }
            for (u32 q = 0; q < BEN_WPNS; q++)
                if (g->m.wpn_ok[q]) {
                    g->wpn_gpu[q] = mesh_upload(&g->m.wpn[q].rm);
                    rm_free(&g->m.wpn[q].rm);
                }
            SDL_Log("models: Subspace enemy kind %d on first sight: model %.1f ms, upload %.1f ms, %.1f MB", (int)kind, t1 - t0, importer_now_ms() - t1, (double)bytes / 1048576.0);
        }
    }
    return g->ok ? g : NULL;
}

// The enemy's frame: its subaction's motion at the frame the sim keeps (a looping motion wraps), standing at `pos` with its +z toward its facing, at its kind's scale.
static bool enemy_world(const BrawlEnemyGpu *g, const BrawlEnemyData *d, s32 sub, f32 frame, Vec3 pos, bool right, const f32 *orient, const World *w, const Entity *e,
                        RmMtx34 *world)
{
    const BrawlArticleModel *am = &g->m.am;
    if (am->mdl.nbones > SM_MAX_BONES || am->mdl.ndraws > 1024 || am->mdl.skin.nslots > RM_MAX_BONES) return false;
    if (sub >= 0 && (u32)sub < d->nsub && d->sub[sub].nframes > 0 && (d->sub[sub].flags & 2)) {   // (a looping motion wraps; the sim's frame counts on)
        f32 n = (f32)d->sub[sub].nframes;
        while (frame >= n) frame -= n;
    }
    const f32 lr = right ? 1.0F : -1.0F;   // (model +z toward the facing: x -> -lr z, z -> lr x)
    Mat43 root = { { { 0, 0, -lr }, { 0, 1, 0 }, { lr, 0, 0 }, { pos.x, pos.y, pos.z } } };
    if (orient)   // (turned by its rotation energies: the Killer's heading; brawl_enemy_view_orient's columns are where the model's axes point)
        for (int k = 0; k < 3; k++) root.m[k][0] = orient[k], root.m[k][1] = orient[3 + k], root.m[k][2] = orient[6 + k];
    const f32 sc = brawl_enemy_model_scale(d);   // (the kind's model scale: claim brawl.enemy.model-scale)
    for (int k = 0; k < 3; k++) root.m[k][0] *= sc, root.m[k][1] *= sc, root.m[k][2] *= sc;
    BrawlNodeSet set[3 * BEN_PROG];   // (the nodes its code sets: Tabuu's SparkBit bits)
    const u32 nset = brawl_enemy_view_nodes(w, e, set, SM_ARRAY_COUNT(set));
    return brawl_enemy_model_pose(&g->m, sub, frame, &root, set, nset, world);
}

// The effects' hook (brawl_enemy_set_pose_fn): an enemy's bones as drawn, for its 11 xx effects on bones. Render thread.
static Models *s_enemy_models;
static u32 enemy_pose_for_vfx(const World *w, const Entity *e, Mat43 *out, u32 max);
static bool ewpn_world(BrawlEnemyGpu *g, s32 desc, Vec3 pos, f32 scale, bool right, s32 age, RmMtx34 *world);
static void enemy_vfx_attach(Models *m)
{
    if (m && !s_enemy_models) s_enemy_models = m, brawl_enemy_set_pose_fn(enemy_pose_for_vfx);
}

static void enemy_vfx_detach(const Models *m)
{
    if (s_enemy_models == m) s_enemy_models = NULL, brawl_enemy_set_pose_fn(NULL);
}
static u32 enemy_pose_for_vfx(const World *w, const Entity *e, Mat43 *out, u32 max)
{
    static RmMtx34 world[SM_MAX_BONES];
    s32 kind, sub;
    f32 frame;
    Vec3 pos;
    bool right;
    if (!s_enemy_models) return 0;
    u32 nb;
    if (brawl_enemy_view(w, e, &kind, &sub, &frame, &pos, &right)) {
        const BrawlEnemyData *d = brawl_enemy_data_of(w, kind);
        BrawlEnemyGpu *g = d ? enemy_gpu(s_enemy_models, w, kind) : NULL;
        f32 orient[9];
        if (!g || !enemy_world(g, d, sub, frame, pos, right, brawl_enemy_view_orient(w, e, orient) ? orient : NULL, w, e, world)) return 0;
        nb = g->m.am.mdl.nbones;
    } else {   // a weapon: its own model's bones (the boomerang's glow, ef_prim 3 / 4, rides its bone 3 as it spins)
        s32 desc, age;
        f32 rot, scale;
        if (!brawl_ewpn_view(w, e, &kind, &desc, &pos, &rot, &scale, &right, &age)) return 0;
        const BrawlEnemyData *d = brawl_enemy_data_of(w, kind);
        BrawlEnemyGpu *g = d ? enemy_gpu(s_enemy_models, w, kind) : NULL;
        if (!g || desc < 0 || desc >= BEN_WPNS || !g->m.wpn_ok[desc] || g->m.wpn[desc].mdl.nbones > SM_MAX_BONES || !ewpn_world(g, desc, pos, scale, right, age, world)) return 0;
        nb = g->m.wpn[desc].mdl.nbones;
    }
    u32 n = nb < max ? nb : max;
    for (u32 i = 0; i < n; i++)
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 4; k++) out[i].m[k][r] = world[i].m[r][k];
    return n;
}

// The Subspace Emissary's enemies (the debug `--pve-enemy`; BRAWL_ARTC_ENEMY, brawl_art_enemy.c): the model of adventure_common.arc's Enm<Name>Brres posed by the CHR0 of the
// enemy's subaction at its frame, standing at its place with its +z toward its facing. Presentation only. Claim brawl.enemy.draw.
static void brawl_draw_enemies(Models *m, const World *w, const World *prev, f32 alpha, const MeshView *v)
{
    static RmMtx34 world[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    if (!brawl_enemy_data(w)) return;
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 kind, sub;
        f32 frame;
        Vec3 pos;
        bool right;
        if (e->kind != SM_KIND_ARTICLE || e->game != SM_GAME_BRAWL || !brawl_enemy_view(w, e, &kind, &sub, &frame, &pos, &right)) continue;
        if (s_no_articles && s_enemy_filter >= 0 && i != s_enemy_filter) continue;   // (a fighters-alone draw with one enemy: models_set_enemy_filter)
        const BrawlEnemyData *d = brawl_enemy_data_of(w, kind);
        BrawlEnemyGpu *g = d ? enemy_gpu(m, w, kind) : NULL;
        if (!g) continue;
        BrawlArticleModel *am = &g->m.am;
        if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind && prev->entities[i].game == e->game) {
            const Entity *pe = &prev->entities[i];
            f32 dx = pe->posture.pos.x - pos.x, dy = pe->posture.pos.y - pos.y;
            if (dx * dx + dy * dy < 20.0F * 20.0F) pos.x += dx * (1.0F - alpha), pos.y += dy * (1.0F - alpha);
        }
        f32 orient[9];
        if (!enemy_world(g, d, sub, frame, pos, right, brawl_enemy_view_orient(w, e, orient) ? orient : NULL, w, e, world)) continue;
        {   // its billboard nodes face the camera (the Spaak's cloud: seven flat cards on bones 10..26, billboard mode 1; drawn edge-on without it)
            f32 bv[3][4], bc[3][4];
            brawl_view34(v, bv, bc);
            brawl_mdl_billboard(&am->mdl, world, am->mdl.nbones, bv, bc);
        }
        brawl_article_model_palette(am, world, pal);
        f32 vf = frame;   // (the motion's VIS0 at the frame drawn: a looping motion wraps as enemy_world does)
        if (sub >= 0 && (u32)sub < d->nsub && d->sub[sub].nframes > 0 && (d->sub[sub].flags & 2))
            while (vf >= (f32)d->sub[sub].nframes) vf -= (f32)d->sub[sub].nframes;
        if (g->m.nanim) {   // its material animations: the module's loops on the world's clock, the motion's CLR0 at its frame (Tabuu; claim brawl.tabuu.material-anim)
            static u32 mpart[64];
            static RmDraw mmat[64];
            u32 nm = brawl_enemy_model_materials(&g->m, sub, vf, (f32)w->tick, mpart, mmat, 64);
            for (u32 k = 0; k < nm; k++) mesh_set_part_material(g->gpu, mpart[k], &mmat[k]);
        }
        u32 np = brawl_enemy_model_parts(&g->m, sub, vf, parts);
        mesh_draw(g->gpu, parts, np, pal, am->mdl.skin.nslots, v);
        m->stats.draws++;
        // what it holds: its model at rest on the hand bone (the bone's frame from the pose above)
        const BrawlArticleModel *hm = &g->m.held;
        if (g->held_gpu && g->m.held_bone >= 0 && (u32)g->m.held_bone < am->mdl.nbones && hm->mdl.nbones <= SM_MAX_BONES && hm->mdl.skin.nslots <= RM_MAX_BONES) {
            static RmMtx34 hw[SM_MAX_BONES];
            Mat43 hroot;
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 4; k++) hroot.m[k][r] = world[g->m.held_bone].m[r][k];
            if (brawl_article_model_pose(hm, 0.0F, &hroot, hw)) {
                brawl_article_model_palette(hm, hw, pal);
                u32 hn = brawl_article_model_parts(hm, parts);
                mesh_draw(g->held_gpu, parts, hn, pal, hm->mdl.skin.nslots, v);
                m->stats.draws++;
            }
        }
    }
}

// A weapon's model posed as drawn: its group's motion 0 at the weapon's age (the boomerang's spin, WpnPrimBoomerangBoomerangRot), else a tumble of 30 degrees a frame about
// its z axis (inferred: a weapon model with no motion), the model's +x along its travel (inferred), mirrored with the facing, at the descriptor's scale.
static bool ewpn_world(BrawlEnemyGpu *g, s32 desc, Vec3 pos, f32 scale, bool right, s32 age, RmMtx34 *world)
{
    const Clip *cl = g->m.wpn_clip[desc];
    f32 frame = (f32)age;
    if (cl && cl->length > 0.0F)
        while (frame >= cl->length) frame -= cl->length;
    const f32 lr = right ? 1.0F : -1.0F;
    f32 ang = cl ? 0.0F : (f32)age * 30.0F * 0.017453292F, c = cosf(ang), sn = sinf(ang);
    Mat43 root = { { { lr * scale * c, lr * scale * sn, 0 }, { -scale * sn, scale * c, 0 }, { 0, 0, scale }, { pos.x, pos.y, pos.z } } };
    return brawl_enemy_wpn_pose(&g->m, (u32)desc, frame, &root, world);
}

// The enemies' weapons (the Boom Primid's boomerang, the Scope Primid's shots; BRAWL_ARTC_ENEMY with en.wp, brawl_ewpn_view): the Brres's weapon model (group 10 + the
// descriptor's model word) at the weapon's place, turned to its facing and spun by the model's own motion where it has one (else by 30 degrees a frame about its z axis, the
// boomerang's tumble: inferred, claim brawl.enemy.weapon-model), at the descriptor's scale. Presentation only.
static void brawl_draw_enemy_weapons(Models *m, const World *w, const World *prev, f32 alpha, const MeshView *v)
{
    static RmMtx34 world[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    if (!brawl_enemy_data(w)) return;
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 kind, desc, age;
        Vec3 pos;
        f32 rot, scale;
        bool right;
        if (e->kind != SM_KIND_ARTICLE || e->game != SM_GAME_BRAWL || !brawl_ewpn_view(w, e, &kind, &desc, &pos, &rot, &scale, &right, &age)) continue;
        const BrawlEnemyData *d = brawl_enemy_data_of(w, kind);
        BrawlEnemyGpu *g = d ? enemy_gpu(m, w, kind) : NULL;
        if (!g || desc < 0 || desc >= BEN_WPNS || !g->wpn_gpu[desc]) continue;
        const BrawlArticleModel *am = &g->m.wpn[desc];
        if (am->mdl.nbones > SM_MAX_BONES || am->mdl.ndraws > 1024 || am->mdl.skin.nslots > RM_MAX_BONES) continue;
        if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind && prev->entities[i].game == e->game) {
            const Entity *pe = &prev->entities[i];
            f32 dx = pe->posture.pos.x - pos.x, dy = pe->posture.pos.y - pos.y;
            if (dx * dx + dy * dy < 20.0F * 20.0F) pos.x += dx * (1.0F - alpha), pos.y += dy * (1.0F - alpha);
        }
        if (!ewpn_world(g, desc, pos, scale, right, age, world)) continue;
        brawl_article_model_palette(am, world, pal);
        u32 np = brawl_article_model_parts(am, parts);
        mesh_draw(g->wpn_gpu[desc], parts, np, pal, am->mdl.skin.nslots, v);
        m->stats.draws++;
    }
}

// The flower item on a hit fighter's head (Jigglypuff's Rest; brawl_flower_prop): the model of ItmRipStickFlowerBrres placed at the item's
// origin, its size and turn as the sim keeps them. Claim brawl.flower.item.
static void brawl_draw_flowers(Models *m, const World *w, const MeshView *v)
{
    static Mat43 place;
    static RmMtx34 world[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        f32 frame;
        if (e->kind != SM_KIND_FIGHTER || e->game != SM_GAME_BRAWL || !brawl_flower_prop(w, e, &place, &frame)) continue;
        BrawlArtGpu *g = brawl_art_gpu(m, brawl_char(w, e)->base.kind, BRAWL_ART_GROUP_FLOWER, false);
        if (!g || g->m.mdl.nbones > SM_MAX_BONES || g->m.mdl.ndraws > 1024 || g->m.mdl.skin.nslots > RM_MAX_BONES) continue;
        RmMtx34 P;
        for (int c = 0; c < 4; c++)
            for (int r = 0; r < 3; r++) P.m[r][c] = place.m[c][r];
        for (u32 b = 0; b < g->m.mdl.nbones; b++) world[b] = mtx34_mul(&P, &g->m.mdl.bone[b].bind);
        // The stalk and leaves sway behind the head (render-side ph2ndary chain of the item's Havok file, brawl_hair.h; claim brawl.flower.sway)
        static int no_hair = -1;
        if (no_hair < 0) no_hair = getenv("SM_NO_HAIR") != NULL;
        if (g->m.hair && !no_hair && i < 16) {
            if (!m->fhair[i]) m->fhair[i] = brawl_hair_new();
            static RmMtx34 rest[SM_MAX_BONES];
            memcpy(rest, world, sizeof rest[0] * g->m.mdl.nbones);
            brawl_hair_update(m->fhair[i], g->m.hair, &g->m.mdl, w->tick, brawl_cext(e)->frozen != 0, world, NULL, 1.0F, NULL, 0);
            brawl_hair_apply(m->fhair[i], g->m.hair, 1.0F, world);
            // (the solver is the capes' and lets a stiff stalk fall over: a quarter of its swing is the sway, divergence brawl.flower.sway-strength)
            for (u32 b = 0; b < g->m.mdl.nbones; b++)
                for (int r = 0; r < 3; r++)
                    for (int k = 0; k < 4; k++) world[b].m[r][k] = rest[b].m[r][k] + (world[b].m[r][k] - rest[b].m[r][k]) * 0.25F;
        }
        brawl_article_model_palette(&g->m, world, pal);
        u32 np = brawl_article_model_parts(&g->m, parts);
        mesh_draw(g->gpu, parts, np, pal, g->m.mdl.skin.nslots, v);
        m->stats.draws++;
    }
}

// The Pokemon Trainer and his ball (brawl_poke_prop: articles with no model of their own in the sim): the Trainer is FitPokeTrainer<costume> posed by the motion
// the sim keeps (a subaction of his motion file) at its frame, standing on his line behind the stage and turned by the yaw he has toward his Pokemon; the ball
// is group 1 of his Etc file, closed except while it opens (states 2 and 6). Claims brawl.pokemon.trainer-body, brawl.pokemon.ball-model.
static void brawl_draw_poke_props(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    static RmMtx34 world[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        BrawlPokeProp p;
        if (!brawl_poke_prop(w, e, &p)) continue;
        Vec3 pos = p.pos;
        if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind && prev->entities[i].game == e->game) {
            BrawlPokeProp q;
            if (brawl_poke_prop(prev, &prev->entities[i], &q) && q.what == p.what && q.sub == p.sub && sm_absf(q.pos.x - p.pos.x) < 20.0F)
                pos.x = q.pos.x + (p.pos.x - q.pos.x) * alpha, pos.y = q.pos.y + (p.pos.y - q.pos.y) * alpha;
        }
        if (p.what == 0) {
            const Entity *act = player_active_c(w, p.port);
            if (!act) continue;
            BrawlFighterEntry *fe = brawl_fighter(m, 0x1C, body_costume(d, w, act));
            if (!fe || fe->m.mdl.nbones > SM_MAX_BONES || fe->m.mdl.ndraws > 1024 || fe->m.mdl.skin.nslots > RM_MAX_BONES) continue;
            s32 mi = brawl_model_sub_motion(&fe->m, p.sub - 0);
            const Clip *cl = mi >= 0 ? brawl_model_motion_clip(&fe->m, mi) : NULL;
            f32 rot = (90.0F + p.yaw) * (3.14159265F / 180.0F);
            brawl_clip_pose(&fe->m, cl, p.frame, pos, rot, 1.0F, world);
            brawl_draw_posed(m, fe, world, p.sub, mi >= 0 ? brawl_model_motion_name(&fe->m, mi) : NULL, p.frame, v, 0, NULL, 0);
        } else {
            BrawlArtGpu *g = brawl_art_gpu(m, 0x1C, 1, false);
            if (!g || g->m.mdl.nbones > SM_MAX_BONES || g->m.mdl.ndraws > 1024 || g->m.mdl.skin.nslots > RM_MAX_BONES) continue;
            Mat43 root = { { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { pos.x, pos.y, pos.z } } };
            if (!brawl_article_model_pose(&g->m, (p.state == 2 || p.state == 6) ? p.frame : 0.0F, &root, world)) continue;
            brawl_article_model_palette(&g->m, world, pal);
            u32 np = brawl_article_model_parts(&g->m, parts);
            mesh_draw(g->gpu, parts, np, pal, g->m.mdl.skin.nslots, v);
            m->stats.draws++;
        }
    }
}

// The entrance props (brawl_entry_prop: Fox's Arwing, Mario's pipe, ...): the Fit<Pac>Entry.pac's model posed by its EntryL / EntryR clip at the fighter's
// Entry frame, its root at the fighter's place. Presentation only: nothing of it is in the sim. Claim brawl.entry.prop.
static void brawl_draw_entry_props(Models *m, const World *w, const World *prev, f32 alpha, const MeshView *v)
{
    static RmMtx34 world[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        BrawlEntryProp p;
        if (!brawl_entry_prop(w, e, &p)) continue;
        BrawlArtGpu *g = brawl_art_gpu(m, p.kind, BRAWL_ART_GROUP_ENTRY, false);
        if (!g || g->m.mdl.nbones > SM_MAX_BONES || g->m.mdl.ndraws > 1024 || g->m.mdl.skin.nslots > RM_MAX_BONES) continue;
        f32 frame = p.frame;
        if (prev && alpha < 1.0F && i < prev->nentities) {   // (between two ticks of the same entrance: the clip's frame in between)
            BrawlEntryProp q;
            if (brawl_entry_prop(prev, &prev->entities[i], &q) && q.right == p.right && q.frame < p.frame) frame = q.frame + (p.frame - q.frame) * alpha;
        }
        Mat43 root;
        brawl_entry_root(e, &p, &root);
        if (!brawl_article_model_pose_entry(&g->m, p.right, frame, &root, world)) continue;
        brawl_article_model_palette(&g->m, world, pal);
        u32 np = brawl_article_model_parts_entry(&g->m, p.right, p.frame, parts);
        if (!np) continue;   // (mesh_draw takes none as all)
        if (p.camo) {   // (Snake's stealth camouflage: a dark blue body lit cyan from above stands in for the game's refraction; divergence brawl.snake.entry-camo)
            const MeshOverlay ov = { { 0.06F, 0.16F, 0.32F, 0.88F }, { 0.1F, 0.45F, 0.7F }, { 0, 0, 0 }, { 0.0F, 1.0F, 0.3F } };
            mesh_set_overlay(&ov);
        }
        mesh_draw(g->gpu, parts, np, pal, g->m.mdl.skin.nslots, v);
        m->stats.draws++;
    }
}

// Brawl fighters (any entity of the Brawl module), costumes from the descriptor.
static void brawl_draw_fighters(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const MeshView *v)
{
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 port = e->fighter.port;
        if (e->kind != SM_KIND_FIGHTER || e->game != SM_GAME_BRAWL || !split_draws(w, e)) continue;
        s32 costume = body_costume(d, w, e);
        theme_gate(m, d, port);
        MeshView shv;
        brawl_draw_entity(m, w, prev, alpha, i, costume, trailer_shade_view(w, e, alpha, v, &shv));
    }
    m->theme_draw = true;
}

// --- every game's fighters on one stage -------------------------------------------------------------

// The host stage's lighting for its fighters and how each game's fighters take it (mixed matches, M7):
// the stage's own fighter lights where it has them (Melee's map_plit, Brawl's scene light set 20), else
// the host game's stand-in. A guest game's materials answer lights differently (Brawl's double channel 0
// through a 0.5 vertex colour, Smash 4's and Ultimate's shaders expect brighter scenes, SSB64 takes one
// light), so each game gets the host's lights times its gain, or its own stand-in when the host has none.
typedef struct FighterScene {
    MeshView view;               // the camera, and the host's fighter lights and fog when `lit`
    GameId host;                 // SM_GAME_* of the stage's game
    bool lit;                    // view holds the host stage's scene lights
} FighterScene;

// A guest's lights keep the host's directions and tints but take the guest game's own brightness (its
// stand-in's key light and ambient levels): raw light values mean different things to each game's
// materials (Melee's ambient multiplies a material ambient, Brawl's channel is halved by a vertex colour
// and doubled by the TEV, Smash 4's and Ultimate's shaders expect brighter scenes).
typedef struct GuestLevels { f32 key, fill, amb; } GuestLevels;
static const GuestLevels kGuestLevels[SM_GAME_COUNT] = {
    [SM_GAME_SSB64] = { 0.72F, 0.25F, 0.42F },  [SM_GAME_MELEE] = { 0.78F, 0.3F, 0.85F },
    [SM_GAME_BRAWL] = { 0.55F, 0.25F, 0.45F },  [SM_GAME_SM4SH] = { 0.6F, 0.25F, 0.55F },
    [SM_GAME_ULTIMATE] = { 0.7F, 0.3F, 0.6F },
};

static void stand_in(GameId g, MeshView *v)
{
    switch (g) {
    case SM_GAME_SSB64: light_view(v, 20.0F, 30.0F); break;
    case SM_GAME_MELEE: melee_light_view(v); break;
    case SM_GAME_BRAWL: brawl_light_view(v); break;
    case SM_GAME_SM4SH: sm4sh_light_view(v); break;
    case SM_GAME_ULTIMATE: ult_light_view(v); break;
    default: break;
    }
}

// A colour's tint at unit luminance, halfway to white (a stage's tints without its extremes).
static void tint_of(const f32 *c, f32 *o)
{
    f32 l = 0.3F * c[0] + 0.59F * c[1] + 0.11F * c[2];
    for (int k = 0; k < 3; k++) {
        f32 t = l > 1e-4F ? c[k] / l : 1.0F;
        t = t < 0.4F ? 0.4F : t > 1.6F ? 1.6F : t;
        o[k] = 0.5F + 0.5F * t;
    }
}

// A view without a stage's own lighting (MeshView.amb_mode and the rest: the stand-in's).
static void stage_light_clear(MeshView *v)
{
    v->amb_mode = 0, v->linear = false, v->lut = NULL;
}

// SSB64's fighters on another game's stage (2026-12-22, the player: "Smash 64 rendering could also be a bit brighter"). Its
// materials take one directional light and an ambient (no fill, no probes), so the host's key alone, often from behind or the side
// (Ultimate's Battlefield: z -0.32; Smash 4's: from the far left), left the side facing the camera at the ambient (0.42), darker
// than every other game's fighter beside it. The light keeps the host's side and tint but is pulled toward the home stand-in's
// direction (in front, above: two parts home to one part host), and the key and ambient are lifted a little. Presentation only.
#define N64_GUEST_KEY 1.12F
#define N64_GUEST_AMB 1.25F
static void n64_guest(MeshView *out, Vec3 home, const Vec3 *host)
{
    if (host) {
        Vec3 d = { 2.0F * home.x + host->x, 2.0F * home.y + host->y, 2.0F * home.z + host->z };
        f32 n = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
        out->light_dir = n > 1e-6F ? (Vec3){ d.x / n, d.y / n, d.z / n } : home;
    }
    for (int c = 0; c < 3; c++) out->light_col[c] *= N64_GUEST_KEY, out->ambient[c] *= N64_GUEST_AMB;
}

// The view game `g`'s fighters draw with on this stage.
static void guest_view(const FighterScene *fs, GameId g, MeshView *out)
{
    *out = fs->view;
    if (g == fs->host) return;
    stage_light_clear(out);
    stand_in(g, out);
    const Vec3 home = out->light_dir;   // (the stand-in's: SSB64's light in front)
    if (!fs->lit || g >= SM_GAME_COUNT) {
        if (g == SM_GAME_SSB64) n64_guest(out, home, NULL);
        return;
    }
    // the host's two strongest diffuse lights (a key and a fill) as directions and tints, and its ambient's tint
    const MeshView *h = &fs->view;
    s32 best[2] = { -1, -1 };
    f32 lum[2] = { 0, 0 };
    for (u32 i = 0; i < h->nlights; i++) {
        const MeshLight *l = &h->lights[i];
        if (!l->diffuse) continue;
        f32 y = 0.3F * l->col[0] + 0.59F * l->col[1] + 0.11F * l->col[2];
        if (y > lum[0]) best[1] = best[0], lum[1] = lum[0], best[0] = (s32)i, lum[0] = y;
        else if (y > lum[1]) best[1] = (s32)i, lum[1] = y;
    }
    if (best[0] < 0) {
        if (g == SM_GAME_SSB64) n64_guest(out, home, NULL);
        return;
    }
    const GuestLevels *gl = &kGuestLevels[g];
    f32 at[3];
    tint_of(h->ambient, at);
    MeshLight key[2];
    u32 nk = 0;
    for (int k = 0; k < 2; k++) {
        if (best[k] < 0) continue;
        const MeshLight *l = &h->lights[best[k]];
        MeshLight *o = &key[nk++];
        memset(o, 0, sizeof *o);
        o->type = MESH_LIGHT_INFINITE;
        o->diffuse = true;
        // an infinite light's direction; a point or spot light's, from the stage's centre toward it
        Vec3 d = l->pos;
        f32 n = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
        o->pos = n > 1e-6F ? (Vec3){ d.x / n, d.y / n, d.z / n } : (Vec3){ 0, 0, 1 };
        f32 t[3];
        tint_of(l->col, t);
        for (int c = 0; c < 3; c++) o->col[c] = t[c] * (k == 0 ? gl->key : gl->fill), o->a[c] = c == 0, o->k[c] = c == 0;
    }
    for (int c = 0; c < 3; c++) out->ambient[c] = at[c] * gl->amb;
    if (g == SM_GAME_SSB64) {   // the N64 path takes one light
        memcpy(out->light_col, key[0].col, sizeof out->light_col);
        out->nlights = 0;
        n64_guest(out, home, &key[0].pos);
        return;
    }
    out->nlights = nk;
    memcpy(out->lights, key, sizeof key[0] * nk);
    // GX fog on the GameCube/Wii games' materials (theirs have RM_FOG)
    if (g == SM_GAME_MELEE || g == SM_GAME_BRAWL) {
        out->fog_type = h->fog_type, out->fog_range = h->fog_range, out->fog_start = h->fog_start, out->fog_end = h->fog_end;
        memcpy(out->fog_col, h->fog_col, sizeof out->fog_col);
    }
}

// --- the fighters' floor shadows: each stage's game's own kind ------------------------------------
//
// Each game draws its fighters' shadow its own way, and the stage's game decides which one a match gets (a fighter of another game casts
// the same kind, from its own model): presentation only, a pure function of the World on display.
//   SSB64     (ft/ftshadow.c:ftShadowProcDisplay) a flat textured quad lying on the fighter's floor line: shadow_size either side of
//             the fighter (200, Donkey Kong 350, Master Hand 800), z -200..200, bent along the line's vertices and cut at its ends,
//             the 16 x 16 I4 texture (EFCommonEffects2) mirrored to a soft disc, black x alpha 0xA0, no depth test, drawn before the fighters (DL link 7); the same size
//             at any height, none past the floor's edge (ssb64_shadows_draw).
//   Melee     (lb/lbshadow.c, baselib/shadow.c) the fighter's silhouette drawn from the stage's light into a 256 x 256 texture,
//             white with the fighter grey (grGroundParam's intensity, 128 by default) and multiplied into every stage material with
//             RENDER_SHADOW, projected straight through: no fade with height, a platform above takes it as well.
//   Brawl     (stShadow, gfSceneRoot::renderShadow) the fighters' shadow models drawn from a fixed light (60 degrees up, 190 round)
//             into the stage's shadow texture, which the stage's own shadowed material (MShadow1, user data "shadow") projects:
//             its colour C0 at A0 x the texture (dark blue at 31% on Battlefield).
//   Smash 4   a variance shadow map from the key light, taken by the stage programs that read it (material flag 0x40).
//   Ultimate  the sun's variance shadow map (claim ult.shadow.vsm; ult_shadow_pass).
// The Melee, Brawl and Smash 4 maps are drawn by shadow_pass into one float target (the casters' light-eye position, alpha their
// coverage); MeshView.shadow_p[0] < 0 keeps the term on the receiving materials (RM_SHADOW_RECV) only.

// The highest floor at or below (x, y) (within `up` above it), false if none; *line its line.
static bool floor_below(const Stage *st, f32 x, f32 y, f32 up, f32 *gy, s32 *line)
{
    bool found = false;
    for (s32 l = 0; l < st->nlines; l++) {
        if (st->lines[l].kind != SM_LINE_FLOOR || stage_line_absent(st, l)) continue;
        for (s32 k = 0; k < stage_line_nsegs(st, l); k++) {
            Vec2 a = stage_line_vert(st, l, k), b = stage_line_vert(st, l, k + 1);
            f32 lo = a.x < b.x ? a.x : b.x, hi = a.x < b.x ? b.x : a.x;
            if (x < lo || x > hi || hi - lo < 1e-6F) continue;
            f32 fy = a.y + (b.y - a.y) * (x - a.x) / (b.x - a.x);
            if (fy > y + up || (found && fy <= *gy)) continue;
            *gy = fy;
            if (line) *line = l;
            found = true;
        }
    }
    return found;
}

static MeshView unit_view(const MeshView *v, f32 k);
static f32 units_k(const World *w, GameId g);

// SSB64's shadow texture (EFCommonEffects2's, file 0x54 at 0x3A68: 16 x 16 I4, the disc's quarter; ftShadowProcDisplay loads it
// with mirrored wrap, so a 32 x 32 copy mirrored once is the whole), read from the ROM; a radial stand-in of the same peak (9 / 15)
// without one.
#define SSB64_SHADOW_FILE 0x54u
#define SSB64_SHADOW_OFF 0x3A68u
static void ssb64_shadow_texels(Models *m, u8 q[16][16])
{
    bool ok = false;
    if (m->have_rom && ssb64_file_size(SSB64_SHADOW_FILE) >= SSB64_SHADOW_OFF + 128 && lock_try(m, SM_GAME_SSB64)) {
        ssb64_rom_reset_arena();
        const vaddr32 f = ssb64_file_load(SSB64_SHADOW_FILE);
        const u8 *p = f ? ssb64_ptr(f) : NULL;
        if (p) {
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++) {
                    const u8 b = p[SSB64_SHADOW_OFF + (u32)y * 8 + (u32)x / 2];
                    q[y][x] = (u8)((x & 1) ? b & 15 : b >> 4);
                }
            ok = true;
        }
        ssb64_rom_reset_arena();
        lock_release(m, SM_GAME_SSB64);
    }
    if (ok) return;
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            const f32 r = sqrtf((15.5F - (f32)x) * (15.5F - (f32)x) + (15.5F - (f32)y) * (15.5F - (f32)y)) / 15.0F;
            q[y][x] = (u8)(r >= 1.0F ? 0.0F : 9.0F * fminf(1.0F, 1.6F * (1.0F - r)) + 0.5F);
        }
}

// The SSB64 shadow's quad: x and z -1..1 (the caller's palette lays it on a stretch of floor), its texture through the view's
// projection (MeshView.tex_proj: the shadow's own s, t over x and z); colour 0, alpha k.a x the texture's intensity.
#define SSB64_SHADOW_TEX 32
static MeshGpu *shadow_model(Models *m)
{
    if (m->shadow || m->shadow_tried) return m->shadow;
    m->shadow_tried = true;
    u8 q[16][16];
    ssb64_shadow_texels(m, q);
    RmModel rm;
    rm_init(&rm);
    u8 *px = malloc(SSB64_SHADOW_TEX * SSB64_SHADOW_TEX * 4);
    for (int y = 0; y < SSB64_SHADOW_TEX; y++)
        for (int x = 0; x < SSB64_SHADOW_TEX; x++) {
            const int qx = x < 16 ? x : 31 - x, qy = y < 16 ? y : 31 - y;   // (G_TX_MIRROR)
            u8 *p = px + 4 * (y * SSB64_SHADOW_TEX + x);
            p[0] = p[1] = p[2] = p[3] = (u8)(q[qy][qx] * 17);   // (I4: intensity and alpha the same nibble)
        }
    s32 tex = rm_add_texture(&rm, 1, SSB64_SHADOW_TEX, SSB64_SHADOW_TEX, px);   // (the model owns px)
    u32 part = rm_part_begin(&rm);
    RmDraw *d = rm_push_draw(&rm);
    memset(d, 0, sizeof *d);
    for (int k = 0; k < RM_MAPS; k++) d->tex[k] = -1, d->texmtx[k][0] = d->texmtx[k][4] = 1.0F;
    d->tex[0] = tex;
    d->texgen[0] = RM_TG_PROJ;
    d->wrap[0][0] = d->wrap[0][1] = RM_WRAP_CLAMP;
    d->flags = RM_STAGED | RM_BLEND;   // (G_RM_AA_XLU_SURF, no z-buffer)
    d->layer = 1;
    d->chan = RM_CHAN_WHITE;
    d->nstages = 1;
    RmStage *st = &d->stage[0];
    st->map = 0;
    st->cin[0] = st->cin[1] = st->cin[2] = RM_IN_ZERO, st->cin[3] = RM_IN_KC;   // G_CC_MODULATEIA_PRIM: the texel x the prim colour (black)
    st->ain[0] = RM_IN_ZERO, st->ain[1] = RM_IN_KA, st->ain[2] = RM_IN_TEXA, st->ain[3] = RM_IN_ZERO;
    st->cclamp = st->aclamp = 1;
    st->k[3] = 0xA0;   // dFTCommonDataShadowColorDefault
    d->first = rm.nv;
    RmVertex *v = rm_push_verts(&rm, 6);
    static const f32 qv[6][2] = { { -1, -1 }, { -1, 1 }, { 1, 1 }, { -1, -1 }, { 1, 1 }, { 1, -1 } };
    for (int i = 0; i < 6; i++) {
        memset(&v[i], 0, sizeof v[i]);
        v[i].pos[0] = qv[i][0], v[i].pos[2] = qv[i][1];
        v[i].uv0[0] = qv[i][0] * 0.5F + 0.5F, v[i].uv0[1] = qv[i][1] * 0.5F + 0.5F;
        v[i].color[0] = v[i].color[1] = v[i].color[2] = v[i].color[3] = 255;
        v[i].nrm[1] = 127;
    }
    d->count = 6;
    rm_part_end(&rm, part);
    m->shadow = mesh_upload(&rm);
    rm_free(&rm);
    return m->shadow;
}

// A fighter's place as drawn (the World's, toward the previous by alpha) in the stage's units; false: none to draw.
static bool shadow_fighter_at(const World *w, const World *prev, f32 alpha, s32 i, Vec3 *p, f32 *hgt)
{
    const Entity *e = &w->entities[i];
    if (e->kind != SM_KIND_FIGHTER || !split_draws(w, e)) return false;
    Vec3 q = e->posture.pos;
    if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == e->kind) {
        Vec3 o = prev->entities[i].posture.pos;
        if ((o.x - q.x) * (o.x - q.x) + (o.y - q.y) * (o.y - q.y) < 1e4F)
            q = (Vec3){ o.x + (q.x - o.x) * alpha, o.y + (q.y - o.y) * alpha, o.z + (q.z - o.z) * alpha };
    }
    const f32 k = units_k(w, e->game);   // (a mixed match's fighter is in its own game's units: into the stage's)
    *p = (Vec3){ q.x * k, q.y * k, q.z * k };
    *hgt = (e->coll.diamond.top - e->coll.diamond.bottom) * k;
    return true;
}

// SSB64's fighters' shadow_size (ftcommondata / the fighters' attributes: 200, Donkey Kong's three 350, Master Hand's 800); a
// fighter of another game: its height x SSB64_SHADOW_PER_H, the ratio of Mario's size to his height
#define SSB64_SHADOW_PER_H 0.62F
static f32 ssb64_shadow_size(const World *w, const Entity *e, f32 hgt)
{
    if (e->game == SM_GAME_SSB64) {
        const CharData *cd = world_char(w, e->fighter.chr);
        const s32 kind = cd ? cd->kind : -1;
        return kind == 2 || kind == 16 || kind == 26 ? 350.0F : kind == 12 ? 800.0F : 200.0F;
    }
    return hgt > 0.0F ? hgt * SSB64_SHADOW_PER_H : 0.0F;
}

static void ssb64_shadows_draw(Models *m, const World *w, const World *prev, f32 alpha, const MeshView *base)
{
    if (sim_ofc(w)->magic != SIM_MAGIC || !world_stage(w)) return;
    MeshGpu *g = shadow_model(m);
    if (!g) return;
    Stage st = world_stage_view(w);
    u32 part = 0;
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        Vec3 p;
        f32 hgt;
        if (!shadow_fighter_at(w, prev, alpha, i, &p, &hgt)) continue;
        if (e->game == SM_GAME_SSB64) {   // fp->is_invisible, fp->is_shadow_hide (the entrance, the KO, the respawn platform: is_ghost)
            const SSB64Ext *x = (const SSB64Ext *)e->game_ext;
            if (x->is_invisible || x->is_ghost) continue;
        }
        const f32 size = ssb64_shadow_size(w, e, hgt);
        if (!(size > 0.0F)) continue;
        // the floor line below (the grounded fighter's own, else mpCollisionCheckProjectFloor's), its ends (mpCollisionGetFloorEdgeL / R)
        f32 gy;
        s32 l = -1;
        if (!floor_below(&st, p.x, p.y, 1.0F, &gy, &l) || l < 0) continue;
        const s32 nseg = stage_line_nsegs(&st, l);
        Vec2 vx[64];
        s32 nv = 0;
        for (s32 k = 0; k <= nseg && nv < 64; k++) vx[nv++] = stage_line_vert(&st, l, k);
        if (nv < 2) continue;
        if (vx[0].x > vx[nv - 1].x)
            for (s32 a = 0, b = nv - 1; a < b; a++, b--) {
                const Vec2 t = vx[a];
                vx[a] = vx[b], vx[b] = t;
            }
        const f32 left = p.x - size, right = p.x + size;
        const f32 x0 = fmaxf(left, vx[0].x), x1 = fminf(right, vx[nv - 1].x);
        if (!(x1 > x0)) continue;
        // the texture: s across the fighter's depth (z 200 -> 0, -200 -> 1984), t along x (0 at the full width's left, 1984 at its
        // right; a cut end keeps its share), in 2048ths of the 32-texel mirrored period (gsSPTexture's 0.5 scale)
        MeshView v = *base;
        v.no_depth = true;
        v.tint[0] = v.tint[1] = v.tint[2] = v.tint[3] = 1.0F;
        v.fog_type = MESH_FOG_NONE;
        const f32 K = 1984.0F / 2048.0F;
        memset(v.tex_proj, 0, sizeof v.tex_proj);
        v.tex_proj[8] = -K / 400.0F, v.tex_proj[12] = K * 0.5F;                                    // row 0: s from z
        v.tex_proj[1] = K / (2.0F * size), v.tex_proj[13] = -left * K / (2.0F * size);             // row 1: t from x
        v.tex_proj[15] = 1.0F;                                                                    // row 3: q
        // a quad per stretch of the line between x0 and x1 (the game's 4, 6 or 8 vertices: up to two of the line's corners)
        for (s32 k = 0; k + 1 < nv; k++) {
            const f32 a = fmaxf(x0, vx[k].x), b = fminf(x1, vx[k + 1].x);
            if (!(b > a) || vx[k + 1].x - vx[k].x < 1e-6F) continue;
            const f32 dy = (vx[k + 1].y - vx[k].y) / (vx[k + 1].x - vx[k].x);
            const f32 ya = vx[k].y + (a - vx[k].x) * dy, yb = vx[k].y + (b - vx[k].x) * dy;
            const Mat43 pal = { { { (b - a) * 0.5F, (yb - ya) * 0.5F, 0 }, { 0, 1, 0 }, { 0, 0, 200.0F }, { (a + b) * 0.5F, (ya + yb) * 0.5F, 0.0F } } };
            mesh_draw(g, &part, 1, &pal, 1, &v);
            m->stats.draws++;
        }
    }
}

// A game's fighters' view: the host's lighting as that game takes it (guest_view), in the stage's view
// scaled to the game's units (a mixed match's fighters keep their own game's: research/crossgame.md §1.2).
static void fighters_view(const World *w, const FighterScene *fs, GameId g, MeshView *out)
{
    MeshView lit;
    guest_view(fs, g, &lit);
    *out = unit_view(&lit, units_k(w, g));
}

// Every game's fighters and articles in the World, each game under its view of the scene.
// $SM_FIGHTERS_ONLY: the match frame without the stage, its background and the blob shadows (a mask of the
// fighters for comparing a frame against an emulator's; research/sm4sh/graphics.md). Presentation only.
// models_set_stage_hidden: the same for a stage whose picture is someone else's (the video-mask stage: vmaskview.h).
static bool s_stage_hidden;
static bool s_no_articles;   // models_draw_scene_world_sc which 3: the fighters themselves (the MLG rim lights' mask), not their articles, props and effect meshes
static bool fighters_only(void)
{
    static int on = -1;
    if (on < 0) on = getenv("SM_FIGHTERS_ONLY") != NULL;
    return on != 0 || s_stage_hidden;
}

static s32 s_shadow_q = 2;   // models_set_shadow_quality: 0 off, 1 low, 2 high
// $SM_SHADOWS=0 turns every game's fighter shadows off, =ssb64,melee,... keeps those games' only (comparisons).
static bool shadow_on(GameId g)
{
    static int init;
    static u32 mask = ~0u;
    if (!init) {
        init = 1;
        const char *e = getenv("SM_SHADOWS");
        if (e) {
            static const char *const kNames[] = { "", "ssb64", "melee", "brawl", "sm4sh", "ultimate" };
            mask = 0;
            for (u32 k = 1; k < SM_ARRAY_COUNT(kNames); k++)
                if (strstr(e, kNames[k])) mask |= 1u << k;
            if (!strcmp(e, "1")) mask = ~0u;
        }
    }
    // the quality's shadows (perfgov.h): off leaves the shadow maps out (SSB64's are its own quads, a fraction of a millisecond: kept)
    if (s_shadow_q == 0 && g != SM_GAME_SSB64) return false;
    return (mask >> g & 1u) != 0;
}

// The shadow maps (Melee's, Brawl's, Smash 4's and Ultimate's): one float target, the casters' light-eye positions, alpha their coverage.
// Its size is the quality's (perfgov.h): 1024 high, 512 low (the receivers read it from shadow_p[0]).
#define SHADOW_MAP_SIZE 1024
static s32 s_shadow_size = SHADOW_MAP_SIZE;
static MeshTarget *s_shadow_tgt;
static u32 s_shadow_tgt_size;
static MeshTarget *shadow_target(void)
{
    if (s_shadow_tgt && s_shadow_tgt_size != (u32)s_shadow_size) mesh_target_destroy(s_shadow_tgt), s_shadow_tgt = NULL;
    if (!s_shadow_tgt) s_shadow_tgt = mesh_target_create_float((u32)s_shadow_size, (u32)s_shadow_size), s_shadow_tgt_size = (u32)s_shadow_size;
    return s_shadow_tgt;
}

void models_set_shadow_quality(s32 q)
{
    s_shadow_q = q < 0 ? 0 : q > 2 ? 2 : q;
    s_shadow_size = s_shadow_q == 1 ? SHADOW_MAP_SIZE / 2 : SHADOW_MAP_SIZE;
}

// Every game's fighters as casters under the light's view lv (stage units): each game's under its own units (fighters_view), without
// their articles. The caller holds the target and the capture.
static void casters_draw(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, GameId host, const MeshView *lv)
{
    const FighterScene fl = { *lv, host, false };
    MeshView fv;
    u32 games = 0;
    for (s32 i = 0; i < w->nentities; i++)
        if (w->entities[i].kind == SM_KIND_FIGHTER && split_draws(w, &w->entities[i])) games |= 1u << w->entities[i].game;
    if (games & (1u << SM_GAME_SSB64)) {
        fighters_view(w, &fl, SM_GAME_SSB64, &fv);
        for (s32 i = 0; i < w->nentities; i++) {
            const Entity *e = &w->entities[i];
            if (e->kind == SM_KIND_FIGHTER && e->game == SM_GAME_SSB64 && split_draws(w, e)) ssb64_draw_entity(m, w, d, prev, alpha, i, &fv);
        }
    }
    if (games & (1u << SM_GAME_MELEE)) fighters_view(w, &fl, SM_GAME_MELEE, &fv), melee_draw_fighters(m, w, prev, alpha, d, &fv);
    if (games & (1u << SM_GAME_BRAWL)) fighters_view(w, &fl, SM_GAME_BRAWL, &fv), brawl_draw_fighters(m, w, prev, alpha, d, &fv);
    if (games & (1u << SM_GAME_SM4SH)) fighters_view(w, &fl, SM_GAME_SM4SH, &fv), sm4sh_draw_fighters(m, w, prev, alpha, d, &fv);
    if (games & (1u << SM_GAME_ULTIMATE)) fighters_view(w, &fl, SM_GAME_ULTIMATE, &fv), ult_draw_fighters(m, w, prev, alpha, d, &fv);
}

// The fighters' shadow map from a light toward L (unit, stage space): an orthographic box round every fighter (their places and
// heights), the casters drawn into the shadow target. *vp gets world -> the light's clip space, *zn / *zf the light eye's depth range.
// False: no fighter, no light, no target.
static bool shadow_pass(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, GameId host, Vec3 L, f32 vp[16], f32 *zn,
                        f32 *zf)
{
    if (sim_ofc(w)->magic != SIM_MAGIC) return false;
    f32 x0 = 1e30F, x1 = -1e30F, y0 = 1e30F, y1 = -1e30F, hmax = 0.0F;
    int nf = 0;
    for (s32 i = 0; i < w->nentities; i++) {
        Vec3 p;
        f32 h;
        if (!shadow_fighter_at(w, prev, alpha, i, &p, &h)) continue;
        nf++;
        h = h > 0.0F ? h : 0.0F;
        hmax = fmaxf(hmax, h);
        x0 = fminf(x0, p.x), x1 = fmaxf(x1, p.x), y0 = fminf(y0, p.y), y1 = fmaxf(y1, p.y + h);
    }
    const f32 ll = sqrtf(L.x * L.x + L.y * L.y + L.z * L.z);
    if (!nf || !(hmax > 0.0F) || ll < 1e-4F) return false;
    MeshTarget *t = shadow_target();
    if (!t) return false;
    L = (Vec3){ L.x / ll, L.y / ll, L.z / ll };
    const Vec3 c = { (x0 + x1) * 0.5F, (y0 + y1) * 0.5F, 0.0F };
    const f32 R = fmaxf(x1 - x0, y1 - y0) * 0.5F + 1.5F * hmax;   // (room for the limbs and a slanted light)
    const f32 D = 3.0F * R;
    *zn = 0.5F * R, *zf = D + 8.0F * R;
    f32 lview[16], lproj[16] = { 0 };
    mesh_mat_lookat(lview, (Vec3){ c.x + L.x * D, c.y + L.y * D, c.z + L.z * D }, c, fabsf(L.y) > 0.98F ? (Vec3){ 0, 0, 1 } : (Vec3){ 0, 1, 0 });
    lproj[0] = lproj[5] = 1.0F / R, lproj[10] = -2.0F / (*zf - *zn), lproj[14] = -(*zf + *zn) / (*zf - *zn), lproj[15] = 1.0F;
    MeshView lv;
    memset(&lv, 0, sizeof lv);
    mesh_mat_mul(lv.view_proj, lproj, lview);
    memcpy(lv.view, lview, sizeof lview);
    lv.tint[0] = lv.tint[1] = lv.tint[2] = lv.tint[3] = 1.0F;
    gpuprof_section(GP_SHADOWS);
    mesh_set_suppress(false);
    mesh_target_begin(t, 0.0F, 0.0F, 0.0F);
    const int cap_was = mesh_capture();
    mesh_set_capture(MESH_CAPTURE_DEPTH);
    casters_draw(m, w, prev, alpha, d, host, &lv);
    mesh_set_capture(cap_was);
    mesh_target_end(t);
    mesh_set_look(NULL);
    mesh_set_suppress(fighters_only());
    memcpy(vp, lv.view_proj, sizeof lv.view_proj);
    return true;
}

// A view's receivers of the map shadow_pass drew (light clip space vp): projected (a silhouette's coverage: Melee's) or a variance
// shadow (Smash 4), on the RM_SHADOW_RECV materials only (shadow_p[0] < 0), each keeping `floor` (linear light) under the shadow.
static void shadow_view(MeshView *v, const f32 vp[16], f32 zn, f32 zf, bool projected, f32 floor)
{
    const f32 *vm = v->view;   // eye -> world: the view is a rotation and a translation
    f32 inv[16] = { vm[0], vm[4], vm[8], 0, vm[1], vm[5], vm[9], 0, vm[2], vm[6], vm[10], 0, 0, 0, 0, 1 };
    inv[12] = -(vm[0] * vm[12] + vm[1] * vm[13] + vm[2] * vm[14]);
    inv[13] = -(vm[4] * vm[12] + vm[5] * vm[13] + vm[6] * vm[14]);
    inv[14] = -(vm[8] * vm[12] + vm[9] * vm[13] + vm[10] * vm[14]);
    v->shadow = shadow_target();
    mesh_mat_mul(v->shadow_m, vp, inv);
    v->shadow_p[0] = -(f32)s_shadow_size;
    v->shadow_p[1] = zn;
    v->shadow_p[2] = projected ? -1.0F : 1.0F / (zf - zn);
    v->shadow_p[3] = 1.0F + floor;
}

// Melee's shadow light (lbshadow.c:lbShadow_8000F38C): of the lights on GX link 4 (the fighters' light set, map_plit:
// ftCo_8009F4A4), the one flagged 0x400, else the last non-ambient one; the shadow camera looks from position - interest toward
// the fighter. False: none (the game draws none either).
static bool melee_shadow_light(const MeleeStageModel *sm, Vec3 *L)
{
    const MeleeLight *pick = NULL;
    for (u32 i = 0; i < sm->nplights; i++) {
        const MeleeLight *l = &sm->plights[i];
        if (l->flags & 0x400) {
            pick = l;
            break;
        }
        if (l->type != 0) pick = l;
    }
    if (!pick) return false;
    *L = (Vec3){ pick->pos.x - pick->interest.x, pick->pos.y - pick->interest.y, pick->pos.z - pick->interest.z };
    return L->x * L->x + L->y * L->y + L->z * L->z > 1e-6F;
}

void models_set_stage_hidden(Models *m, bool hidden)
{
    (void)m;
    s_stage_hidden = hidden;
}

// The game look (meshlook.h) on a view's lights: x key on the directional lights, x spec on the highlight-only ones, x
// ambient (and its colour) on the ambient terms. Every factor 1 when the look sets none (the view as it was).
static void look_lights(const GameLookG *L, MeshView *v)
{
    for (int c = 0; c < 3; c++) {
        const f32 a = L->ambient * L->ambient_color[c];
        v->light_col[c] *= L->key;
        v->ambient[c] *= a, v->amb_sky[c] *= a, v->amb_ground[c] *= a;
        for (int j = 0; j < 4; j++) v->sh[c][j] *= a;
    }
    for (u32 i = 0; i < v->nlights; i++) {
        MeshLight *l = &v->lights[i];
        const f32 f = l->diffuse ? L->key : l->specular ? L->spec : 1.0F;
        for (int c = 0; c < 3; c++) l->col[c] *= f;
    }
}

// Game g's fighters' view under its game look: the light gains on the view, the shader's part (the grade, the per-pixel
// factors) for the draws that follow (mesh_set_look; draw_fighters_all clears it after the fighters).
static void look_view(GameId g, MeshView *v)
{
    const s32 mg = (s32)g - 1;   // (GameId: SM_GAME_SSB64 = 1; the look's games are ManifestGame's)
    if (mg < 0 || mg >= GAME_LOOK_GAMES) {
        mesh_set_look(NULL);
        return;
    }
    const GameLookG *L = &game_look_current()->g[mg];
    MeshLook ml;
    game_look_mesh(L, &ml);
    mesh_set_look(&ml);
    if (L->set) look_lights(L, v);
}

static void split_puppets(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const FighterScene *fs);

static bool s_probe_hide;   // the bumper studio's stage probe (models_stage_probe_face): the stage alone, no fighters
static bool s_fighters_hidden;   // models_set_fighters_hidden: the stage renders' bake ($SM_STAGE_ONLY, tools/ui/stagebake.py)

void models_set_fighters_hidden(Models *m, bool hidden)
{
    (void)m;
    s_fighters_hidden = hidden;
}

// --- the stage split (the night void, app/nightvoid.c) -------------------------------------------------------------------------------------
// A draw filter over the stage's own meshes (default OFF: every stage draw goes straight through). Each game's stage draws its parts in
// passes the game itself separates (Melee's far background pass, Brawl's and Smash 4's bg lists, Ultimate's far sets, SSB64's layer 0 and
// wallpaper): those are the automatic "background" class. The caller's override lists move parts either way. A part id is (set << 20 | part
// index) (the set: Ultimate's model set, else 0). While on, the draws also fill a catalog of the parts seen (the studio's picker).
static struct {
    ModelsSplit sp;
    bool on;
    u32 *buf;
    u32 cap;
    ModelsSplitPart cat[MODELS_SPLIT_CAT];
    u32 ncat;
    u8 seen[16 * 4096];
    const Mat43 *pal;   // the palette of the last draw that gave one (a later draw with none uses it)
    u32 npal;
} s_ss;

// The geometry class (hw > 0): a part is background when it is huge (a dome or a backdrop plane: its extent more than SPLIT_BIG stage half widths)
// or lies wholly behind the stage's plane (its nearest point more than SPLIT_BEHIND half widths back). The collision bounds give hw.
#define SPLIT_BIG 3.5F
#define SPLIT_BEHIND 0.8F
static bool split_geom_bg(const ModelsSplit *sp, const f32 mn[3], const f32 mx[3])
{
    const f32 ext = fmaxf(mx[0] - mn[0], fmaxf(mx[1] - mn[1], mx[2] - mn[2]));
    return ext > SPLIT_BIG * sp->hw || mx[2] < -SPLIT_BEHIND * sp->hw;
}

void models_set_stage_split(const ModelsSplit *sp)
{
    s_ss.on = sp && sp->mode != MODELS_SPLIT_OFF;
    if (sp) s_ss.sp = *sp;
    if (s_ss.on && !s_ss.ncat) memset(s_ss.seen, 0, sizeof s_ss.seen);
}

u32 models_stage_split_parts(ModelsSplitPart *out, u32 cap)
{
    const u32 n = s_ss.ncat < cap ? s_ss.ncat : cap;
    if (out) memcpy(out, s_ss.cat, n * sizeof *out);
    return n;
}

void models_stage_split_reset(void)
{
    s_ss.ncat = 0;
    memset(s_ss.seen, 0, sizeof s_ss.seen);
}

// The background (the wallpaper, the clear colour) shows: the split is off or asks for the background.
static bool split_bg_visible(void) { return !s_ss.on || s_ss.sp.mode == MODELS_SPLIT_BG; }

static bool split_in(const u32 *l, u32 n, u32 id)
{
    for (u32 i = 0; i < n; i++)
        if (l[i] == id) return true;
    return false;
}

// parts (n of them, in the game's pass `pass`, which is background if bg) as the split keeps them (parts itself when it is off).
static const u32 *stage_split(MeshGpu *g, const u32 *parts, u32 n, const Mat43 *bones, u32 nbones, s32 pass, bool bg, u32 set, u32 *nout)
{
    if (bones) s_ss.pal = bones, s_ss.npal = nbones;
    *nout = n;
    if (!s_ss.on || !parts) return parts;
    if (n > s_ss.cap) {
        u32 *nb = realloc(s_ss.buf, (size_t)n * sizeof *nb);
        if (!nb) return parts;
        s_ss.buf = nb, s_ss.cap = n;
    }
    u32 k = 0;
    for (u32 i = 0; i < n; i++) {
        const u32 id = (set << 20) | parts[i];
        bool cls = bg, geo = false;
        f32 mn[3] = { 0, 0, 0 }, mx[3] = { 0, 0, 0 };
        const bool have = s_ss.sp.hw > 0.0F && s_ss.pal && mesh_part_bounds(g, parts[i], s_ss.pal, s_ss.npal, mn, mx);
        if (have && !cls && (geo = split_geom_bg(&s_ss.sp, mn, mx))) cls = true;
        if (split_in(s_ss.sp.force_stage, s_ss.sp.nstage, id)) cls = false;
        else if (split_in(s_ss.sp.force_bg, s_ss.sp.nbg, id)) cls = true;
        if (set < 16 && parts[i] < 4096 && !s_ss.seen[set * 4096 + parts[i]] && s_ss.ncat < MODELS_SPLIT_CAT) {
            s_ss.seen[set * 4096 + parts[i]] = 1;
            s_ss.cat[s_ss.ncat++] = (ModelsSplitPart){ id, (u8)pass, bg, cls, geo, { mn[0], mn[1], mn[2] }, { mx[0], mx[1], mx[2] } };
        }
        const bool keep = s_ss.sp.mode == MODELS_SPLIT_STAGE ? !cls : s_ss.sp.mode == MODELS_SPLIT_BG ? cls : id == s_ss.sp.solo;
        if (keep) s_ss.buf[k++] = parts[i];
    }
    *nout = k;
    return s_ss.buf;
}

// mesh_draw of a stage's parts through the split (a palette upload still happens with every part filtered out).
// Ultimate's Witch Time darkens the stage and its background, not the fighters or the effects (bayonetta_witchtime_screen1 / 2: the Eden frames of
// sp_bayonetta_wt40_smash 364 .. 460, the background's colour x about (0.125, 0.12, 0.195) in linear light, (0.39, 0.38, 0.48) in the frame's gamma; claim
// ult.bayonetta.witch-time-fx). Set from the World at each world draw (ult_bayo_witch_screen: its fades), any stage game's.
static f32 s_stage_dim[3] = { 1.0F, 1.0F, 1.0F };
static void stage_dim_set(const World *w)
{
    static const f32 kDim[3] = { 0.39F, 0.38F, 0.48F };
    const f32 a = w ? ult_bayo_witch_screen(w) : 0.0F;
    for (int c = 0; c < 3; c++) s_stage_dim[c] = 1.0F - a * (1.0F - kDim[c]);
}

static void stage_mesh_draw(MeshGpu *g, const u32 *parts, u32 n, const Mat43 *bones, u32 nbones, const MeshView *v, s32 pass, bool bg, u32 set)
{
    u32 k;
    const u32 *p = stage_split(g, parts, n, bones, nbones, pass, bg, set, &k);
    MeshView dv;
    if (s_stage_dim[0] < 1.0F || s_stage_dim[1] < 1.0F || s_stage_dim[2] < 1.0F) {
        dv = *v;
        for (int c = 0; c < 3; c++) dv.tint[c] *= s_stage_dim[c];
        v = &dv;
    }
    mesh_draw(g, p, k, bones, nbones, v);
}

// A stage's key for the override table: "<game>:<name>". False: none.
bool models_stage_key(const SessionContent *c, s32 si, char *out, size_t n)
{
    if (!c || si < 0 || si >= c->nstages || !out || n < 2) return false;
    const char *nm = NULL;
    char tmp[48];
    const char *g = "?";
    switch (c->stages[si].game) {
    case MGAME_SSB64: g = "ssb64", snprintf(tmp, sizeof tmp, "%d", (int)c->stages[si].gkind), nm = tmp; break;
    case MGAME_MELEE: g = "melee", nm = match_melee_stage(c->stages[si].gkind); break;
    case MGAME_BRAWL: g = "brawl", nm = models_brawl_stage_name(c, si); break;
    case MGAME_SM4SH: g = "sm4sh", nm = models_sm4sh_stage_folder(c, si); break;
    case MGAME_ULTIMATE: g = "ult", nm = match_ult_stage(c->stages[si].gkind); break;
    default: break;
    }
    if (!nm || !nm[0]) return false;
    snprintf(out, n, "%s:%s", g, nm);
    return true;
}

static void draw_fighters_all(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const FighterScene *fs)
{
    if (s_probe_hide || s_fighters_hidden) return;
    gpuprof_section(GP_SHADOWS);
    if (s_split.on && s_split.side >= 0 && s_split.side < 2 && s_split.pass == 0) {
        s_split.fsv[s_split.side] = fs->view, s_split.fsh[s_split.side] = fs->host, s_split.fsl[s_split.side] = fs->lit;
        s_split.fsok[s_split.side] = true;
    }
    mesh_set_suppress(false);
    MeshView v;
    gpuprof_section(GP_FIGHTERS_SSB64);
    fighters_view(w, fs, SM_GAME_SSB64, &v);
    look_view(SM_GAME_SSB64, &v);
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        MeshView shv;
        if (e->kind == SM_KIND_FIGHTER && e->game == SM_GAME_SSB64 && split_draws(w, e)) ssb64_draw_entity(m, w, d, prev, alpha, i, trailer_shade_view(w, e, alpha, &v, &shv));
    }
    if (!s_no_articles) ssb64_draw_weapons(m, w, prev, alpha, &v);
    m->theme_draw = true;
    gpuprof_section(GP_FIGHTERS_MELEE);
    fighters_view(w, fs, SM_GAME_MELEE, &v);
    keep_fighter_light(m, SM_GAME_MELEE, &v);   // (Melee's effects draw accessories with it)
    look_view(SM_GAME_MELEE, &v);
    melee_draw_fighters(m, w, prev, alpha, d, &v);
    if (!s_no_articles) melee_draw_items(m, w, prev, alpha, d, &v);
    gpuprof_section(GP_FIGHTERS_BRAWL);
    fighters_view(w, fs, SM_GAME_BRAWL, &v);
    keep_fighter_light(m, SM_GAME_BRAWL, &v);   // (Brawl's effect models whose materials take the fighters' light set 20: Nayru's crystal)
    look_view(SM_GAME_BRAWL, &v);
    brawl_draw_fighters(m, w, prev, alpha, d, &v);
    if (!s_no_articles) brawl_draw_poke_props(m, w, prev, alpha, d, &v);
    if (!s_no_articles) brawl_draw_articles(m, w, prev, alpha, d, &v);
    if (!s_no_articles || s_enemy_filter != -1) brawl_draw_enemies(m, w, prev, alpha, &v);   // (a fighters-alone draw: the enemies models_set_enemy_filter asks for)
    if (!s_no_articles) brawl_draw_enemy_weapons(m, w, prev, alpha, &v);
    if (!s_no_articles) brawl_draw_flowers(m, w, &v);
    if (!s_no_articles) brawl_draw_entry_props(m, w, prev, alpha, &v);
    gpuprof_section(GP_FIGHTERS_SM4SH);
    fighters_view(w, fs, SM_GAME_SM4SH, &v);
    look_view(SM_GAME_SM4SH, &v);
    sm4sh_draw_fighters(m, w, prev, alpha, d, &v);
    if (!s_no_articles) sm4sh_draw_articles(m, w, prev, alpha, d, &v);
    gpuprof_section(GP_FIGHTERS_ULT);
    fighters_view(w, fs, SM_GAME_ULTIMATE, &v);
    look_view(SM_GAME_ULTIMATE, &v);
    ult_draw_fighters(m, w, prev, alpha, d, &v);
    if (!s_no_articles) ult_draw_ropes(m, w, d, &v);
    if (!s_no_articles) ult_draw_articles(m, w, prev, alpha, d, &v);
    if (!s_no_articles) ult_draw_ptrainer(m, w, prev, alpha, d, &v);
    if (w->pieces.n && (!s_split.on || (s_split.pass == 1 && s_split.side == 0))) ult_draw_pickel_pieces(m, w, d, &v);
    if (s_split.on && s_split.pass == 0) split_puppets(m, w, prev, alpha, d, fs);
    mesh_set_look(NULL);
    mesh_set_suppress(fighters_only());
}

// A Brawl scene light set (SCN0, brawl_stage_lights) and fog as the mesh pass's lights: the set's
// ambient light is channel 0's ambient (times the material's), each enabled light a GX light in world
// space, a specular one also the highlight's light (its direction and specular colour). `scale`
// brightens them for materials that don't double channel 0 as Brawl's do (other games' fighters).
static void brawl_scene_view(MeshView *v, const BrawlLightSet *ls, const BrawlFog *fog, f32 scale)
{
    v->nlights = 0;
    for (int k = 0; k < 3; k++) v->ambient[k] = ls->amb[k] * scale;
    for (u32 i = 0; i < ls->n && v->nlights < MESH_MAX_LIGHTS; i++) {
        const BrawlLight *l = &ls->l[i];
        MeshLight *o = &v->lights[v->nlights++];
        memset(o, 0, sizeof *o);
        o->type = l->type == BRAWL_LIGHT_INFINITE ? MESH_LIGHT_INFINITE : l->type == BRAWL_LIGHT_SPOT ? MESH_LIGHT_SPOT : MESH_LIGHT_POINT;
        o->diffuse = true;
        o->pos = l->pos;
        o->dir = l->dir;
        for (int k = 0; k < 3; k++) o->col[k] = l->col[k] * scale, o->a[k] = l->a[k], o->k[k] = l->k[k];
        if (l->spec && v->nlights < MESH_MAX_LIGHTS) {
            MeshLight *sp = &v->lights[v->nlights++];
            memset(sp, 0, sizeof *sp);
            sp->type = MESH_LIGHT_INFINITE;
            sp->specular = true;
            Vec3 d = l->type == BRAWL_LIGHT_INFINITE ? l->pos : (Vec3){ -l->dir.x, -l->dir.y, -l->dir.z };
            sp->pos = d;
            for (int k = 0; k < 3; k++) sp->col[k] = l->spec_col[k], sp->a[k] = k == 0, sp->k[k] = k == 0;
        }
    }
    if (!v->nlights) {   // lights, none on: channel 0 is the ambient alone (a black light keeps the stand-in off)
        MeshLight *o = &v->lights[v->nlights++];
        memset(o, 0, sizeof *o);
        o->pos = (Vec3){ 0, 0, 1 };
    }
    v->fog_type = MESH_FOG_NONE;
    if (fog && fog->type) {
        v->fog_type = (u8)(fog->type & 7);
        v->fog_range = false;
        v->fog_start = fog->start;
        v->fog_end = fog->end;
        memcpy(v->fog_col, fog->col, sizeof v->fog_col);
    }
}

// The fighters' light set and fog in a Brawl stage's scene (the fighters' materials use set 20 and fog
// 4; research/brawl claims brawl.model.scene-lights).
#define BRAWL_FIGHTER_LSET 20
#define BRAWL_FIGHTER_FOG 4

// A Brawl stage at `frame` of its clock (brawl_stage_eval: animated bones, visibility and materials)
// under its scene's lights and fog, the far background first (in list order without depth, its own
// far plane), then the rest grouped by light set and fog. *fighters (if not NULL) gets the fighters'
// light set and fog when the stage has a scene (else it is left alone).
static bool brawl_stage_draw(Models *m, const char *name, f32 frame, const BrawlGrPose *pose, const MeshView *base, const MeshView *far,
                             MeshView *fighters, bool *lit)
{
    BrawlStageEntry *se = name ? brawl_stage(m, name) : NULL;
    if (!se) return false;
    const BrawlStageFrame *f = se->sm ? brawl_stage_eval_pose(se->sm, frame, pose) : NULL;
    if (!f) {
        if (se->nbg) {
            MeshView b = *far;
            b.no_depth = true;
            gpuprof_section(GP_STAGE_BG);
            stage_mesh_draw(se->gpu, se->bg, se->nbg, &kIdentity, 1, &b, 2, true, 0);
            m->stats.draws++;
        }
        gpuprof_section(GP_STAGE);
        MeshView v = *base;
        v.no_depth = false;
        stage_mesh_draw(se->gpu, se->parts, se->nparts, &kIdentity, 1, &v, 1, false, 0);
        m->stats.draws++;
        return true;
    }
    for (u32 i = 0; i < f->nmat; i++) mesh_set_part_material(se->gpu, f->mat_part[i], &f->mat[i]);
    // light sets and fogs used this frame, evaluated once
    static BrawlLightSet sets[32];
    static BrawlFog fogs[16];
    u32 have_set = 0, have_fog = 0;
    bool uploaded = false;
    static u32 group[4096];
    // The near parts in two passes, every group's opaque draws before any translucent one (mesh_draw orders them only within
    // one call): grouped by light set and fog, a group's translucent draws went down before a later group's opaque ones, which then
    // covered them where those lie behind (they write no depth). Delfino Plaza's floating platform (all translucent) went under the
    // sea and the town until the town's first part (another light set) was left out (STAGE-BRAWL-A). The translucent pass keeps
    // the list's order (the game's: draw priority) in runs of one light set and fog.
    for (int layer = 0; layer < 3; layer++) {
        const bool xlu_pass = layer == 2;
        if ((layer == 1 && base->xlu_only) || (xlu_pass && base->opa_only)) continue;   // (a caller's view drawing one kind only)
        const u32 *parts = layer ? f->parts : f->bg;
        u32 n = layer ? f->nparts : f->nbg;
        // group by (light set, fog); the background keeps its order (one part a draw)
        u32 done = 0;
        static u8 taken[4096];
        if (n > 4096) n = 4096;
        memset(taken, 0, n);
        while (done < n) {
            u32 first = 0;
            while (taken[first]) first++;
            s8 ls = f->part_lset[parts[first]], fg = f->part_fog[parts[first]];
            u32 ng = 0;
            for (u32 i = first; i < n; i++) {
                if (xlu_pass && (f->part_lset[parts[i]] != ls || f->part_fog[parts[i]] != fg)) break;   // (a run in list order)
                if (taken[i] || f->part_lset[parts[i]] != ls || f->part_fog[parts[i]] != fg) continue;
                group[ng++] = parts[i];
                taken[i] = 1;
                done++;
                if (!layer) break;   // the background: list order
            }
            MeshView v = layer ? *base : *far;
            v.no_depth = !layer;
            if (layer) v.opa_only = !xlu_pass, v.xlu_only = xlu_pass;
            gpuprof_section(layer ? GP_STAGE : GP_STAGE_BG);
            if (f->scene) {
                BrawlLightSet *L = NULL;
                if (ls >= 0 && ls < 32) {
                    if (!(have_set & (1u << ls))) brawl_stage_lights(se->sm, frame, ls, &sets[ls]), have_set |= 1u << ls;
                    L = &sets[ls];
                }
                BrawlFog *F = NULL;
                if (fg >= 0 && fg < 16) {
                    if (!(have_fog & (1u << fg))) brawl_stage_fog(se->sm, frame, fg, &fogs[fg]), have_fog |= 1u << fg;
                    F = &fogs[fg];
                }
                static const BrawlLightSet kUnlit = { { 1.0F, 1.0F, 1.0F }, false, 0, { { 0 } } };
                brawl_scene_view(&v, L ? L : &kUnlit, F, 1.0F);
            }
            stage_mesh_draw(se->gpu, group, ng, uploaded ? NULL : (const Mat43 *)f->pal, f->npal, &v, layer ? 1 : 2, !layer, 0);
            uploaded = true;
            m->stats.draws++;
        }
    }
    if (lit) *lit = f->scene;
    if (fighters && f->scene) {
        BrawlLightSet L;
        BrawlFog F;
        brawl_stage_lights(se->sm, frame, BRAWL_FIGHTER_LSET, &L);
        bool fog = brawl_stage_fog(se->sm, frame, BRAWL_FIGHTER_FOG, &F);
        brawl_scene_view(fighters, &L, fog ? &F : NULL, 1.0F);
    }
    return true;
}

// A Melee stage's lights (MeleeLight, from the stage's data) as the mesh pass's scene lights
// (lobj.c:HSD_LObjSetupInit): the first ambient light is the channels' ambient (when it has
// LOBJ_DIFFUSE, else black), infinite lights shine from their position's direction, point and spot
// lights keep their attenuation; a light neither diffuse nor specular is not used.
static void melee_scene_lights(MeshView *v, const MeleeLight *l, u32 n)
{
    v->nlights = 0;
    v->ambient[0] = v->ambient[1] = v->ambient[2] = 0.0F;
    bool amb = false;
    for (u32 i = 0; i < n; i++) {
        const MeleeLight *s = &l[i];
        if (s->type == 0) {
            if (!amb && (s->flags & 0x4))
                for (int k = 0; k < 3; k++) v->ambient[k] = s->col[k] / 255.0F;
            amb = true;
            continue;
        }
        if (!(s->flags & 0xC) || v->nlights >= MESH_MAX_LIGHTS) continue;
        MeshLight *o = &v->lights[v->nlights++];
        memset(o, 0, sizeof *o);
        o->diffuse = (s->flags & 0x4) != 0;
        o->specular = (s->flags & 0x8) != 0;
        for (int k = 0; k < 3; k++) o->col[k] = s->col[k] / 255.0F, o->a[k] = s->a[k], o->k[k] = s->k[k];
        if (s->type == 1) {
            f32 len = sqrtf(s->pos.x * s->pos.x + s->pos.y * s->pos.y + s->pos.z * s->pos.z);
            o->type = MESH_LIGHT_INFINITE;
            o->pos = len > 1e-9F ? (Vec3){ s->pos.x / len, s->pos.y / len, s->pos.z / len } : (Vec3){ 0, 0, 1 };
        } else {
            o->type = s->type == 2 ? MESH_LIGHT_POINT : MESH_LIGHT_SPOT;
            o->pos = s->pos;
            Vec3 d = { s->interest.x - s->pos.x, s->interest.y - s->pos.y, s->interest.z - s->pos.z };
            f32 len = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
            o->dir = len > 1e-9F ? (Vec3){ d.x / len, d.y / len, d.z / len } : (Vec3){ 0, -1, 0 };
        }
    }
    if (!v->nlights) {
        // lights, none usable: channel 0 is the ambient alone (a black light keeps the stand-in off)
        MeshLight *o = &v->lights[v->nlights++];
        memset(o, 0, sizeof *o);
        o->pos = (Vec3){ 0, 0, 1 };
    }
}

static void melee_scene_fog(MeshView *v, const MeleeStageModel *sm, const MeleeStageFrame *f)
{
    v->fog_type = MESH_FOG_NONE;
    if (!f->fog_on) return;
    v->fog_type = (u8)(sm->fog.type & 7);
    v->fog_range = sm->fog.adj;
    v->fog_start = sm->fog.start;
    v->fog_end = sm->fog.end;
    for (int k = 0; k < 3; k++) v->fog_col[k] = f->fog_col[k] / 255.0F;
}

// Fountain of Dreams' reflection. What the game reflects (grizumi.c:grIzumi_801CCD98 / 801CCEA0): the
// main camera with its eye and interest mirrored in y (about the plane y = 0, the water's), the same fov,
// aspect and clip range, drawing GX link 2 (the stage's GObj 2, the platforms' reflection models:
// parts[3]) and the fighters and items, cleared white; the water's TObj projects it through that camera
// (MTXLightPerspective x its view) and its TEV multiplies it in, so where nothing is reflected the water
// keeps its own colour.
// How we draw it (presentation, not the game's way: DESIGN 2.1). The game copied an 80 x 60 picture of a
// 4:3 camera out of the frame buffer. Here the mirrored camera is derived from the view being drawn (any
// camera: the match's, a preview's, a split's half; any aspect) and renders at the viewport's own size into
// a target kept for it, so the reflection is as sharp as the scene and covers a wide screen. Its near plane
// is the water's plane (an oblique projection, Lengyel 2005), so what is under the water (a fighter
// recovering below the stage) is cut away instead of showing in it, at no cost in the shaders. The
// lookup's (s, t, q) rows are the projection's x, y and w; its third row carries a ripple's phase
// (mesh_gl.c staged(): the lookup shifts sideways by its sine), the swell of the water as bands drifting
// toward the camera, which keeps a full-resolution mirror from reading as glass. Cost: one extra pass of
// only what the game reflects.
#define MELEE_REFL_SWELL_Z 0.55F   // the ripple's phase: radians per unit of depth (z) and of width (x)
#define MELEE_REFL_SWELL_X 0.12F
#define MELEE_REFL_SPEED 0.07F     // radians per tick
static bool melee_reflection(Models *m, MeleeStageEntry *se, const MeleeStageFrame *f, const World *w, const World *prev,
                             f32 alpha, const MatchDesc *d, const MeshView *base, f32 tex_proj[16])
{
    if (se->m.refl_tex < 0) return false;
    // the view's eye and direction (a rotation and a translation, column-major: its rows are the eye's axes)
    const f32 *V = base->view;
    const Vec3 tr = { V[12], V[13], V[14] };
    const Vec3 eye = { -(V[0] * tr.x + V[1] * tr.y + V[2] * tr.z), -(V[4] * tr.x + V[5] * tr.y + V[6] * tr.z),
                       -(V[8] * tr.x + V[9] * tr.y + V[10] * tr.z) };
    const Vec3 fwd = { -V[2], -V[6], -V[10] };
    if (eye.y <= 0.0F || fwd.y > 0.999F || fwd.y < -0.999F) return false;   // under the water, or straight along y (no up to keep)
    // the view's projection: view_proj x view^-1
    const f32 inv[16] = { V[0], V[4], V[8], 0.0F, V[1], V[5], V[9], 0.0F, V[2], V[6], V[10], 0.0F, eye.x, eye.y, eye.z, 1.0F };
    f32 proj[16];
    mesh_mat_mul(proj, base->view_proj, inv);
    // the target: the viewport's size (made again when that changes)
    s32 vp[4];
    mesh_viewport_get(vp);
    const u32 tw = vp[2] > 0 ? (u32)vp[2] : 1u, th = vp[3] > 0 ? (u32)vp[3] : 1u;
    u32 cw = 0, ch = 0;
    if (se->refl) mesh_target_size(se->refl, &cw, &ch);
    if (se->refl && (cw != tw || ch != th)) mesh_target_destroy(se->refl), se->refl = NULL;
    if (!se->refl) se->refl = mesh_target_create(tw, th);
    if (!se->refl) return false;
    // the mirrored camera (the game's: eye and interest mirrored, up still +y, so no face turns over)
    const Vec3 reye = { eye.x, -eye.y, eye.z }, rat = { eye.x + fwd.x, -(eye.y + fwd.y), eye.z + fwd.z };
    f32 view[16], oproj[16];
    mesh_mat_lookat(view, reye, rat, (Vec3){ 0, 1, 0 });
    // the oblique near plane: the world plane y = 0 (+y kept) in that eye's space, (view^-1)^T (0, 1, 0, 0): the eye's
    // y axis in it and the eye's height (below the plane: negative, the side Lengyel's method needs)
    memcpy(oproj, proj, sizeof proj);
    if (proj[11] < -0.5F && proj[14] != 0.0F && proj[0] != 0.0F && proj[5] != 0.0F) {   // (a perspective)
        const f32 c[4] = { view[4], view[5], view[6], reye.y };
        const f32 sx = c[0] > 0.0F ? 1.0F : c[0] < 0.0F ? -1.0F : 0.0F, sy = c[1] > 0.0F ? 1.0F : c[1] < 0.0F ? -1.0F : 0.0F;
        // the clip-space corner opposite the plane, back in eye space
        const f32 q[4] = { (sx + proj[8]) / proj[0], (sy + proj[9]) / proj[5], -1.0F, (1.0F + proj[10]) / proj[14] };
        const f32 dq = c[0] * q[0] + c[1] * q[1] + c[2] * q[2] + c[3] * q[3];
        if (dq != 0.0F) {
            const f32 k = 2.0F / dq;
            oproj[2] = c[0] * k, oproj[6] = c[1] * k, oproj[10] = c[2] * k + 1.0F, oproj[14] = c[3] * k;
        }
    }
    MeshView rv = *base;
    mesh_mat_mul(rv.view_proj, oproj, view);
    memcpy(rv.view, view, sizeof view);
    rv.no_depth = false;
    melee_scene_lights(&rv, se->m.lights, se->m.nlights);
    mesh_target_begin(se->refl, 1.0F, 1.0F, 1.0F);
    if (f->nparts[3]) {
        mesh_draw(se->gpu, f->parts[3], f->nparts[3], f->pal, f->npal, &rv);
        m->stats.draws++;
    }
    MeshView fv = rv;
    melee_scene_lights(&fv, se->m.plights, se->m.nplights);
    if (w) {
        melee_draw_fighters(m, w, prev, alpha, d, &fv);
        melee_draw_items(m, w, prev, alpha, d, &fv);
    }
    mesh_target_end(se->refl);
    mesh_set_texture_target(se->gpu, se->m.refl_tex, se->refl);
    // (s, t, phase, q): s and t the clip's x and y from -w..w to 0..w (a GL target's first row is its bottom), q its w
    f32 pv[16];
    mesh_mat_mul(pv, proj, view);
    for (int c = 0; c < 4; c++) {
        const f32 *p = &pv[c * 4];
        f32 *o = &tex_proj[c * 4];
        o[0] = 0.5F * (p[0] + p[3]);
        o[1] = 0.5F * (p[1] + p[3]);
        o[2] = 0.0F;
        o[3] = p[3];
    }
    // the ripple's phase: world x and z, drifting with the World's ticks (a preview's own frames)
    const f32 t = w ? (f32)w->tick + alpha : (f32)(se->refl_frames++);
    tex_proj[2] = MELEE_REFL_SWELL_X, tex_proj[10] = MELEE_REFL_SWELL_Z;
    tex_proj[14] = -fmodf(t * MELEE_REFL_SPEED, 2.0F * 3.14159265F);
    return true;
}

// A Melee stage as the World has it (melee_stagegfx.c: its map GObjs posed by their animations and
// the sim's moving joints, animated materials, the stages' presentation logic): the background
// colour, then draw passes 2, 1 and 0 (the far background first, grdisplay.c:grDisplay_801C5DB0),
// lit by the stage's lights, with its fog. *fighters gets the view for the fighters: the stage's
// player lights (map_plit) and the same fog. Without a World (previews), the stage at its start.
static bool melee_stage_draw(Models *m, s32 index, const World *w, const World *prev, f32 alpha, const MatchDesc *d,
                             const MeshView *base, MeshView *fighters)
{
    MeleeStageEntry *se = melee_stage(m, index);
    if (!se) return false;
    // the sim's stage only when the World is a match on this Melee stage
    const World *sw = w;
    if (sw && (sim_ofc(sw)->magic != SIM_MAGIC || world_assets(sw)->stage_game != SM_GAME_MELEE)) sw = NULL;
    const MeleeStageFrame *f = melee_stage_rt_eval(se->rt, &se->m, sw);
    for (u32 i = 0; i < f->nmat; i++) mesh_set_part_material(se->gpu, f->mat_part[i], &f->mat[i]);
    for (u32 i = 0; i < f->nrestore; i++) mesh_set_part_material(se->gpu, f->restore[i], NULL);
    MeshView v = *base;
    v.no_depth = false;
    melee_scene_fog(&v, &se->m, f);
    gpuprof_section(GP_OFFSCREEN);
    melee_reflection(m, se, f, w, prev, alpha, d, &v, v.tex_proj);
    gpuprof_section(GP_CLEAR);
    if (split_bg_visible()) mesh_clear_color(f->clear[0] / 255.0F, f->clear[1] / 255.0F, f->clear[2] / 255.0F);
    else mesh_clear_color(0.0F, 0.0F, 0.0F);
    melee_scene_lights(&v, se->m.lights, se->m.nlights);
    bool uploaded = false;
    for (int pass = 2; pass >= 0; pass--) {
        if (!f->nparts[pass]) continue;
        gpuprof_section(pass == 2 ? GP_STAGE_BG : GP_STAGE);
        stage_mesh_draw(se->gpu, f->parts[pass], f->nparts[pass], uploaded ? NULL : f->pal, f->npal, &v, pass, pass == 2, 0);   // one palette upload
        uploaded = true;
        m->stats.draws++;
    }
    if (fighters) {
        *fighters = v;
        melee_scene_lights(fighters, se->m.plights, se->m.nplights);
    }
    return true;
}

void models_observe_melee_stage(Models *m, const World *w, s32 index)
{
    MeleeStageEntry *se = m && index >= 0 ? melee_stage(m, index) : NULL;
    if (se && w && sim_ofc(w)->magic == SIM_MAGIC && world_assets(w)->stage_game == SM_GAME_MELEE)
        melee_stage_rt_observe(se->rt, &se->m, w);
}

s32 models_melee_stage_index(const SessionContent *c, s32 stage)
{
    // A Melee stage strip entry names its stage through match_melee_stage (assetcache.h).
    if (!c || stage < 0 || stage >= c->nstages || c->stages[stage].game != MGAME_MELEE) return -1;
    const char *name = match_melee_stage(c->stages[stage].gkind);
    return name ? melee_stage_index(name) : -1;
}

bool models_draw_world(Models *m, const World *w, const World *prev, f32 alpha, s32 melee_stage_index,
                       const MatchDesc *d, Vec2 cam_center, Vec2 cam_half, f32 unit_scale, u32 fb_w, u32 fb_h)
{
    (void)fb_w, (void)fb_h;
    stage_dim_set(w);
    if (!m || !w) return false;
    MeshView v;
    match_view_far(&v, cam_center, cam_half, unit_scale, MELEE_ZFAR);
    scene_camera(m, &v);
    melee_light_view(&v);
    FighterScene fs = { v, SM_GAME_MELEE, false };
    // the fighters' lbShadow silhouettes (the stage's RENDER_SHADOW materials take them: x the intensity, grey on white, in the TEV's
    // gamma space, so the linear floor is its 2.2th power; claim melee.shadow.lbshadow). Up to five fighters cast one (lbShadow_8000EFEC).
    MeleeStageEntry *mse = melee_stage_index >= 0 && !fighters_only() ? melee_stage(m, melee_stage_index) : NULL;
    Vec3 ml;
    f32 svp[16], szn, szf;
    const bool msh = mse && shadow_on(SM_GAME_MELEE) && melee_shadow_light(&mse->m, &ml) && shadow_pass(m, w, prev, alpha, d, SM_GAME_MELEE, ml, svp, &szn, &szf);
    if (msh) shadow_view(&v, svp, szn, szf, true, powf((f32)mse->m.shadow_int / 255.0F, 2.2F));
    bool drew = melee_stage_index >= 0 && melee_stage_draw(m, melee_stage_index, w, prev, alpha, d, &v, &fs.view);
    fs.view.shadow = NULL;   // (the fighters take none)
    fs.lit = drew;
    draw_fighters_all(m, w, prev, alpha, d, &fs);
    return drew;
}

// Brawl's fighters' shadow (stShadow::renderPre, gfSceneRoot::initShadow / renderShadow): the casters drawn from the fixed shadow light
// (gfSceneRoot's angles from its constructor: 60 degrees up, 190 round y; the same in every match dumped) into the texture the stage's
// shadowed materials (BrawlStageModel.shadow_tex) project from that light's orthographic camera. Their TEV reads the coverage as alpha
// (MShadow1: one stage, colour C1, alpha A1 x the texture's, into REG1: the last stage's output is the pixel; claim
// brawl.model.tev-last-dest). The game copies a 0 border round the picture (DrawNonShadowBorder): the box leaves room.
// The game draws each fighter's shadow model (costume index 10); the casters here are the fighters' own models (claim brawl.shadow.texture).
static void brawl_shadow(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const char *name, MeshView *v)
{
    BrawlStageEntry *se = name && !fighters_only() ? brawl_stage(m, name) : NULL;
    if (!se || !se->sm || !se->sm->nshadow_tex || !shadow_on(SM_GAME_BRAWL)) return;
    // toward the light: (cos 190 cos 60, sin 60, sin 190 cos 60), up and to the left, a little behind (the shadow falls right and a little
    // forward: the game's frames in Dolphin; the lift's paired-single order of the x and z terms is ambiguous, the frames settle it)
    const f32 el = 60.0F * 0.017453292F, az = 190.0F * 0.017453292F;
    const Vec3 L = { cosf(az) * cosf(el), sinf(el), sinf(az) * cosf(el) };
    f32 vp[16], zn, zf;
    MeshTarget *t = shadow_pass(m, w, prev, alpha, d, SM_GAME_BRAWL, L, vp, &zn, &zf) ? shadow_target() : NULL;
    for (u32 k = 0; k < se->sm->nshadow_tex; k++) mesh_set_texture_target(se->gpu, se->sm->shadow_tex[k], t);
    // the lookup: clip x, y (-1..1) to s, t (0..1); q 1 (orthographic), no ripple
    memset(v->tex_proj, 0, sizeof v->tex_proj);
    if (!t) {   // (nothing cast: a lookup outside the texture, its clamped edge transparent)
        v->tex_proj[12] = v->tex_proj[13] = -1.0F, v->tex_proj[15] = 1.0F;
        return;
    }
    for (int c = 0; c < 4; c++) {
        v->tex_proj[c * 4 + 0] = 0.5F * (vp[c * 4 + 0] + vp[c * 4 + 3]);
        v->tex_proj[c * 4 + 1] = 0.5F * (vp[c * 4 + 1] + vp[c * 4 + 3]);
        v->tex_proj[c * 4 + 3] = vp[c * 4 + 3];
    }
}

bool models_draw_world_brawl(Models *m, const World *w, const World *prev, f32 alpha, const char *brawl_stage_name,
                             const MatchDesc *d, Vec2 cam_center, Vec2 cam_half, f32 unit_scale, u32 fb_w, u32 fb_h)
{
    (void)fb_w, (void)fb_h;
    stage_dim_set(w);
    if (!m || !w) return false;
    MeshView v, far;
    match_view(&v, cam_center, cam_half, unit_scale);
    scene_camera(m, &v);
    brawl_light_view(&v);
    match_view_far(&far, cam_center, cam_half, unit_scale, 4.0e6F);
    brawl_light_view(&far);
    FighterScene fs = { v, SM_GAME_BRAWL, false };
    // the models the stage's module drives (brawl_gimmick.h: Green Hill's crumbling pieces, Hanenbow's leaves), as the sim has them
    {
        BrawlStageEntry *bse = brawl_stage_name ? brawl_stage(m, brawl_stage_name) : NULL;
        if (bse && bse->sm) {
            BrawlGimmickModel gm[24];
            BrawlStageOverride ov[24];
            u32 ng = brawl_gimmick_present(w, gm, SM_ARRAY_COUNT(gm));
            for (u32 i = 0; i < ng; i++) {
                ov[i] = (BrawlStageOverride){ gm[i].model, gm[i].hide, gm[i].have_frame, gm[i].have_rot, gm[i].clip, gm[i].frame, gm[i].rot_deg, gm[i].px, gm[i].py, gm[i].tint };
                memcpy(ov[i].tev, gm[i].tev, sizeof ov[i].tev);
                ov[i].tint2 = gm[i].tint2;
                memcpy(ov[i].tev2, gm[i].tev2, sizeof ov[i].tev2);
            }
            brawl_stage_set_overrides(bse->sm, ov, ng);
        }
    }
    // the stage clock of the last step (world_step's stage_step saw w->tick before it counted up): a moving
    // platform's model sits where its collision is
    // the stage logic's pose (brawl_ground.h: Delfino Plaza's town and platforms, ...)
    static BrawlGrPose pose;
    bool posed = brawl_gr_pose(w, &pose);
    brawl_shadow(m, w, prev, alpha, d, brawl_stage_name, &v);
    bool drew = brawl_stage_draw(m, brawl_stage_name, w->tick ? (f32)(w->tick - 1) : 0.0F, posed ? &pose : NULL, &v, &far, &fs.view, &fs.lit);
    draw_fighters_all(m, w, prev, alpha, d, &fs);
    return drew;
}

// A game's Final Destination background alone, as a menu backdrop (backdrop_stagebg.h, the trophy galleries): the stage's own background
// passes (the stage split's BG mode: Melee's far pass, Brawl's bg list) from a fixed camera at the stage's middle, no stage, fighters or
// lights of theirs, on the game's own clock (`frames`, 60 Hz). It clears the target to the stage's clear colour. false while the stage
// imports (or without the game): draw something else.
bool models_draw_stage_bg(Models *m, s32 game, f32 frames, f32 aspect)
{
    if (!m || aspect <= 0.0F) return false;
    const ModelsSplit sp = { .mode = MODELS_SPLIT_BG };
    const bool was_on = s_ss.on;
    const ModelsSplit was = s_ss.sp;
    models_set_stage_split(&sp);
    bool drew = false;
    if (game == MGAME_MELEE) {
        const s32 idx = melee_stage_index("last");
        MeshView v, fighters;
        const f32 hy = 90.0F;
        match_view_far(&v, (Vec2){ 0.0F, 25.0F }, (Vec2){ hy * aspect, hy }, 1.0F, MELEE_ZFAR);
        melee_light_view(&v);
        drew = idx >= 0 && melee_stage_draw(m, idx, NULL, NULL, 0.0F, NULL, &v, &fighters);
    } else if (game == MGAME_BRAWL) {
        MeshView v, far, fighters;
        const f32 hy = 90.0F;
        match_view(&v, (Vec2){ 0.0F, 25.0F }, (Vec2){ hy * aspect, hy }, 1.0F);
        brawl_light_view(&v);
        match_view_far(&far, (Vec2){ 0.0F, 25.0F }, (Vec2){ hy * aspect, hy }, 1.0F, 4.0e6F);
        brawl_light_view(&far);
        bool lit = false;
        drew = brawl_stage_draw(m, "FINAL", frames, NULL, &v, &far, &fighters, &lit);
    }
    models_set_stage_split(was_on ? &was : NULL);
    if (drew) mesh_clear_depth();
    return drew;
}

// The disc name of a Brawl content stage (its SessionStage.gkind indexes match_brawl_stage).
const char *models_sm4sh_stage_folder(const SessionContent *c, s32 stage)
{
    if (!c || stage < 0 || stage >= c->nstages || c->stages[stage].game != MGAME_SM4SH) return NULL;
    return match_sm4sh_stage(c->stages[stage].gkind);
}

const char *models_brawl_stage_name(const SessionContent *c, s32 stage)
{
    if (!c || stage < 0 || stage >= c->nstages || c->stages[stage].game != MGAME_BRAWL) return NULL;
    return match_brawl_stage(c->stages[stage].gkind);
}

// A per-stage light for the Smash 4 and Ultimate stages' own models, whose light sets aren't applied (the fighters take
// the stage's files: ult_stage_light_view, the light.bin block in models_draw_world_sm4sh): a key light, a fill from
// the other side and an ambient, tinted after the stage's look (Final Destination's cold space, Battlefield's
// daylight), at about the games' stand-in brightness. Set as scene lights, so guests on the stage take its directions
// and tints.
typedef struct StagePreset { const char *stage; Vec3 dir; f32 key[3], fill[3], amb[3]; } StagePreset;
static const StagePreset kStagePresets[] = {
    { "sm4sh:End_f", { -0.35F, 0.55F, 0.76F }, { 0.72F, 0.76F, 0.9F }, { 0.18F, 0.2F, 0.32F }, { 0.44F, 0.46F, 0.58F } },
    { "sm4sh:BattleField_f", { -0.45F, 0.6F, 0.66F }, { 0.86F, 0.8F, 0.68F }, { 0.2F, 0.24F, 0.34F }, { 0.5F, 0.52F, 0.58F } },
    // FD's red phase (the match starts in it): the ring floor reads (215,165,142) in the game's frame, ours was blue (96,122,159)
    { "ult:fd", { -0.35F, 0.55F, 0.76F }, { 2.6F, 1.2F, 0.9F }, { 1.0F, 0.4F, 0.4F }, { 1.4F, 0.6F, 0.5F } },
    // Town and City's night village (claim ult.stage.town-models): a moonlit blue; the stage meshes' lit materials read this, not the light set
    { "ult:town", { -0.35F, 0.55F, 0.76F }, { 0.25F, 0.3F, 0.45F }, { 0.0F, 0.0F, 0.0F }, { 0.2F, 0.3F, 0.35F } },
    // Unova Pokemon League's night (claim ult.stage.unova-models)
    { "ult:unova", { -0.35F, 0.55F, 0.76F }, { 0.3F, 0.28F, 0.4F }, { 0.0F, 0.0F, 0.0F }, { 0.22F, 0.27F, 0.32F } },
    // Norfair's lava glow (claim ult.stage.norfair-models): the rock walls are lit orange from below
    { "ult:norfair", { -0.2F, 0.4F, 0.9F }, { 0.9F, 0.45F, 0.2F }, { 0.5F, 0.25F, 0.1F }, { 0.45F, 0.22F, 0.1F } },
    // the village (a far set drawn with the far view; claim ult.stage.town-far-light)
    { "ult:town_far", { -0.35F, 0.55F, 0.76F }, { 0.4F, 0.4F, 0.6F }, { 0.0F, 0.0F, 0.0F }, { 0.25F, 0.35F, 0.45F } },
    // Smashville's town at night (a far set; claim ult.stage.sv-night): the light set's stage colour (light03: 1.57, 0.94, 2.0) turns the game's
    // town purple; the far sets' lit materials read this, as Town and City's village does
    { "ult:smashville_far", { -0.35F, 0.55F, 0.76F }, { 0.55F, 0.45F, 0.7F }, { 0.0F, 0.0F, 0.0F }, { 0.45F, 0.38F, 0.55F } },
};

static bool stage_preset(const char *key, MeshView *v)
{
    for (size_t i = 0; i < sizeof kStagePresets / sizeof kStagePresets[0]; i++) {
        StagePreset pe = kStagePresets[i];
        const StagePreset *p = &pe;
        if (strcmp(p->stage, key)) continue;
        const char *pev = strstr(key, "_far") ? "SM_ULT_PRESET_FAR" : "SM_ULT_PRESET";
        if (getenv(pev) && !strncmp(key, "ult:", 4))   // tuning: key rgb, fill rgb, ambient rgb
            sscanf(getenv(pev),"%f,%f,%f,%f,%f,%f,%f,%f,%f", &pe.key[0], &pe.key[1], &pe.key[2], &pe.fill[0], &pe.fill[1], &pe.fill[2], &pe.amb[0], &pe.amb[1], &pe.amb[2]);
        f32 l = sqrtf(p->dir.x * p->dir.x + p->dir.y * p->dir.y + p->dir.z * p->dir.z);
        Vec3 d = { p->dir.x / l, p->dir.y / l, p->dir.z / l };
        Vec3 f = { -d.x, 0.35F, 0.3F - d.z * 0.3F };   // the fill: from the other side, a little above
        f32 fl = sqrtf(f.x * f.x + f.y * f.y + f.z * f.z);
        f = (Vec3){ f.x / fl, f.y / fl, f.z / fl };
        v->nlights = 2;
        memset(v->lights, 0, sizeof v->lights[0] * 2);
        for (int j = 0; j < 2; j++) {
            v->lights[j].type = MESH_LIGHT_INFINITE;
            v->lights[j].diffuse = true;
            v->lights[j].pos = j ? f : d;
            for (int k = 0; k < 3; k++) v->lights[j].col[k] = j ? p->fill[k] : p->key[k], v->lights[j].a[k] = k == 0, v->lights[j].k[k] = k == 0;
        }
        for (int k = 0; k < 3; k++) v->ambient[k] = p->amb[k];
        v->light_dir = d;   // the vertex path's single light
        memcpy(v->light_col, p->key, sizeof v->light_col);
        return true;
    }
    return false;
}

// The fighters' lighting from a stage's own data (research/sm4sh/graphics.md, research/ultimate/graphics.md): the
// games' light values scaled into ours by a gain per term, calibrated once per game against the emulators' frames on
// Battlefield (tools/gfxref; Final Destination then checks it). $SM_GFX_GAIN="kd,ka,kf/kd,ka,kr" (Smash 4 / Ultimate) overrides
// them for tuning. Presentation only.
typedef struct StageGains { f32 s4_key, s4_amb, s4_fres, ult_key, ult_amb, ult_rim; } StageGains;
static const StageGains *stage_gains(void)
{
    static StageGains g = { 1.0F, 1.0F, 1.0F, 0.11F, 0.22F, 1.0F };   // (Ultimate: 0.14 / 0.27 before round 4; mean dL over 16 rows +0.036 -> 0.000, loss 0.0062 -> 0.0052)   // (Smash 4: the stage's own gains, light_set_param.bin)
    static bool init;
    if (!init) {
        init = true;
        const char *e = getenv("SM_GFX_GAIN");
        if (e) sscanf(e, "%f,%f,%f/%f,%f,%f", &g.s4_key, &g.s4_amb, &g.s4_fres, &g.ult_key, &g.ult_amb, &g.ult_rim);
    }
    return &g;
}

static f32 ult_amb_gain(void)
{
    return stage_gains()->ult_amb;
}

// Ultimate's fighters lit in the game's own units (claim ult.shader.fighter-light; the fighters' vertex and fragment shaders and their scene
// buffer, Eden's draw log on Dream Land): the key light is LightChr's colour x strength / pi (c11[52..54], N.L / pi in the fragment shader),
// the ambient the probe set's L1 harmonics as stored (no sign flips) x 0.325735 (the linear terms) and 0.282095 (the constant), per vertex
// = dot(world normal, (x, y, z)) + constant (c11[76..87]), the occlusion (PRM b) on the ambient only, and the frame graded as the game's
// tone map does (mesh_gl.c). The old calibrated gains (key 0.11, ambient 0.22, AO on the whole diffuse) were fitted on Battlefield, where the
// light is behind the fighters, so the key was never constrained: the fighters came out darker and without visible self-shadow on stages lit
// from the front (Dream Land). $SM_ULT_FLIT=0 restores them. Presentation only.
static bool ult_game_light(void)
{
    static int on = -1;
    if (on < 0) on = !(getenv("SM_ULT_FLIT") && atoi(getenv("SM_ULT_FLIT")) == 0);
    return on != 0;
}

// ult_shpc_sample's (-x, -y, z, constant) in the stored units -> the game's per-channel (x, y, z, constant) of the vertex shader
static void ult_sh_game(const f32 raw[3][4], f32 out[3][4])
{
    for (int c = 0; c < 3; c++) {
        const f32 x = -raw[c][0], y = -raw[c][1], z = raw[c][2], k = raw[c][3];
        out[c][0] = 0.325735F * x, out[c][1] = 0.325735F * y, out[c][2] = 0.325735F * z, out[c][3] = 0.282095F * k;
    }
}

// Ultimate: LightChr as the key light, the fighters' ambient probes as spherical harmonics, the scene's rim colour,
// the diffuse light linear (ssbh_wgpu's model.wgsl), the stage's grading LUT (also over the stage).
// Stages whose probe set (chara.shpcanim) is not the regular grid we read (Unova's is a different SHAN layout, undecoded) give the fighters no SH, and the
// stage's preset (a night's tint for the stage's own materials) was lighting them: dark and grey against the game's warm fighters (claim ult.stage.unova-fighter-light).
// Here the key light's colour is replaced by a multiple of the light set's and the ambient is a flat SH term per channel. $SM_ULT_FLIGHT="kr,kg,kb,ar,ag,ab" overrides (tuning).
typedef struct FighterTint { const char *stage; f32 key[3], amb[3]; } FighterTint;
static const FighterTint kFighterTints[] = {
    { "unova", { 2.8F, 2.4F, 1.5F }, { 0.4F, 0.36F, 0.32F } },
};

static void ult_stage_light_view(MeshView *v, const UltStageEntry *se, f32 tick)
{
    const UltStageLight *L = &se->light;
    s_ult_probe_data = NULL, s_ult_probe_n = 0;
    // a stage with worlds (claim ult.stage.fd-stage-probes): the fighters' probe set and reflection cube of the world or change in force
    f32 wsh[3][4], wf;
    const s32 wp = getenv("SM_ULT_NOWPROBES") ? -1 : ult_stage_world_preset(&se->anim, tick, &wf);
    const UltWorldPresets *P = se->anim.wpre;
    const bool wsh_ok = wp >= 0 && P->chara[wp] && ult_shpc_sample(P->chara[wp], P->chara_n[wp], L->probe_x, L->probe_y, wsh);
    s_ult_sh_add = NULL;
    for (size_t i = 0; i < sizeof kFighterShAdd / sizeof kFighterShAdd[0]; i++)
        if (!strcmp(ult_stage_base(se->name), kFighterShAdd[i].stage) && kFighterShAdd[i].world == (wp >= 0 ? wp : -1)) s_ult_sh_add = kFighterShAdd[i].sh;
    if (wsh_ok && getenv("SM_ULT_CHARA_FLIP"))   // research: the stage probes' sign convention (claim ult.stage.fd-stage-probes: + x, + y) on the fighters' probes
        for (int c = 0; c < 3; c++) wsh[c][0] = -wsh[c][0], wsh[c][1] = -wsh[c][1];
    const StageGains *k = stage_gains();
    const FighterTint *tint = NULL;
    FighterTint tt;
    for (size_t i = 0; i < sizeof kFighterTints / sizeof kFighterTints[0]; i++)
        if (!strcmp(se->name, kFighterTints[i].stage)) tint = &kFighterTints[i];
    if (tint && getenv("SM_ULT_FLIGHT")) {
        tt = *tint, tint = &tt;
        sscanf(getenv("SM_ULT_FLIGHT"), "%f,%f,%f,%f,%f,%f", &tt.key[0], &tt.key[1], &tt.key[2], &tt.amb[0], &tt.amb[1], &tt.amb[2]);
    }
    const bool flat = tint && L->light_ok && !L->sh_ok;
    if (L->light_ok && (L->sh_ok || flat)) {
        v->nlights = 1;
        memset(&v->lights[0], 0, sizeof v->lights[0]);
        MeshLight *l = &v->lights[0];
        l->type = MESH_LIGHT_INFINITE, l->diffuse = true;
        f32 n = sqrtf(L->chr_dir[0] * L->chr_dir[0] + L->chr_dir[1] * L->chr_dir[1] + L->chr_dir[2] * L->chr_dir[2]);
        l->pos = n > 1e-6F ? (Vec3){ L->chr_dir[0] / n, L->chr_dir[1] / n, L->chr_dir[2] / n } : (Vec3){ 0, 1, 0 };
        const bool game = ult_game_light() && !flat;
        for (int c = 0; c < 3; c++)
            l->col[c] = L->chr_col[c] * (game ? 0.318310F : k->ult_key * (flat ? tint->key[c] : 1.0F)), l->a[c] = c == 0, l->k[c] = c == 0;
        v->light_dir = l->pos;
        memcpy(v->light_col, l->col, sizeof v->light_col);
        v->amb_mode = 2;
        v->linear = true;
        v->game_light = game;
        f32 gsh[3][4];
        if (game) ult_sh_game(wsh_ok ? wsh : L->sh, gsh);
        for (int c = 0; c < 3; c++)
            for (int j = 0; j < 4; j++)
                v->sh[c][j] = flat ? (j == 3 ? tint->amb[c] : 0.0F) : game ? gsh[c][j] : (wsh_ok ? wsh[c][j] : L->sh[c][j]) * k->ult_amb;
        s_ult_probe_data = wsh_ok ? P->chara[wp] : NULL, s_ult_probe_n = wsh_ok ? P->chara_n[wp] : 0;
        for (int c = 0; c < 3; c++) v->rim_scene[c] = L->rim[c] * k->ult_rim;
        v->rim_scene[3] = L->rim[3];
        if (getenv("SM_ULT_LIGHTLOG"))   // debugging: the fighters' light as drawn (compare the game's scene buffer c11[52..58], [76..87])
            fprintf(stderr, "FLIGHT %s dir %.3f %.3f %.3f col %.3f %.3f %.3f sh r %.3f %.3f %.3f %.3f g %.3f %.3f %.3f %.3f b %.3f %.3f %.3f %.3f\n", se->name,
                    l->pos.x, l->pos.y, l->pos.z, l->col[0], l->col[1], l->col[2], v->sh[0][0], v->sh[0][1], v->sh[0][2], v->sh[0][3], v->sh[1][0],
                    v->sh[1][1], v->sh[1][2], v->sh[1][3], v->sh[2][0], v->sh[2][1], v->sh[2][2], v->sh[2][3]);
    }
    v->lut = se->lut;
    v->hdr = se->lut && s_ult_hdr && s_ult_hdr_fighters;
    // the stage's reflection cube for the fighters' specular (claim ult.stage.ibl-cube); $SM_ULT_IBLG the gain (0 off)
    static f32 ibl_gain = -1.0F;
    if (ibl_gain < 0.0F) ibl_gain = getenv("SM_ULT_IBLG") ? (f32)atof(getenv("SM_ULT_IBLG")) : 0.5F;
    v->ibl = ibl_gain > 0.0F ? se->ibl : NULL;
    v->ibl_k[0] = L->ibl_range, v->ibl_k[1] = ibl_gain;
    if (v->game_light && !getenv("SM_ULT_IBLG")) v->ibl_k[1] = 1.0F;   // the game's units: the cube as it is (c10[205] x c10[196..198] = 1 on Dream Land)
    if (ibl_gain > 0.0F && wp >= 0 && se->wibl[wp]) v->ibl = se->wibl[wp], v->ibl_k[0] = P->cube_range[wp];
}

// An Ultimate stage's model sets: the background sets first without depth (their own far plane),
// then the rest with it.
// The stage's animated emission colours at the match clock (claim ult.fmt.nuanmb-material): each draw's emission stage constant
// is rewritten from its track. $SM_ULT_STAGE_ANIM=<frame> pins the frame, $SM_ULT_STAGE_ANIM_OFF shifts the clock (the frame
// at match tick 0), $SM_ULT_STAGE_ANIM=-2 turns it off.
// The stage's scrolling maps (claim ult.shader.uv-scroll): the water's and falls' materials translate their uvs by the scene clock c11[28] times
// the CustomVector's .zw (u - t vx, v + t vy): each such part's texture matrices are rewritten from the match tick. $SM_ULT_UVT_OFF the clock at
// tick 0 (in clock units; research).
static void ult_stage_uv_apply(UltStageEntry *se, f32 tick)
{
    const UltStageAnim *a = &se->anim;
    if (!a->nuv) return;
    static f32 off = 0.0F, rate = 1.0F / 60.0F, pin = -1.0e9F;   // (the game's clock reads 0 at match tick 0, 6.7 s at tick 400: claim ult.shader.uv-scroll)
    static bool init;
    if (!init) {
        init = true;
        if (getenv("SM_ULT_UVT_OFF")) off = (f32)atof(getenv("SM_ULT_UVT_OFF"));
    }
    static int uvlog = -1;   // $SM_ULT_UVLOG=1: print every scrolled matrix (to compare with the game's vertex constants)
    if (uvlog < 0) uvlog = getenv("SM_ULT_UVLOG") != NULL;
    for (u32 i = 0; i < a->nuv; i++) {
        const UltStageUvDraw *u = &a->uv[i];
        // the clock is the set's own (vertex c11[28] of its draws): a world's set counts from its clip's frame 0, the other sets from the match's
        // start (claim ult.stage.fd-uv-scroll)
        f32 f = tick;
        if (!ult_stage_world_frame(a, u->set, tick, &f)) continue;
        const f32 clock = pin > -1.0e8F ? pin : off + f * rate;
        for (u32 k = 0; k < u->nscroll; k++) {
            const UltUvScroll *s = &u->scroll[k];
            f32 m[6];
            memcpy(m, u->tmpl.texmtx[s->map], sizeof m);
            if (s->sprite == 2) {   // a sheet whose cell the set's clip animates: the offset from the template's cell to the clip's
                // the clip's frame at match tick 0: 4, fitted on WarioWare's room against the game's frames 300 .. 309 (offsets 4 and 5 match all
                // four, 0 .. 3 and 6 .. 18 at most two; claim ult.stage.warioware-boil). $SM_ULT_SPRITE_OFF another (research)
                static f32 soff = -1.0e9F;
                if (soff < -1.0e8F) soff = getenv("SM_ULT_SPRITE_OFF") ? (f32)atof(getenv("SM_ULT_SPRITE_OFF")) : 4.0F;
                f32 c[4];
                ult_matanim_at(&a->track[s->track - 1], f + soff, c);
                const s32 cols = (s32)s->sp[0] > 0 ? (s32)s->sp[0] : 1;
                const s32 cell = (s32)c[2] - (s->sp[3] > 0.0F && c[2] >= 1.0F ? 1 : 0), c0 = (s32)s->sp[2];
                m[2] += (f32)(cell % cols - c0 % cols) / s->sp[0];
                m[5] += (f32)(cell / cols - c0 / cols) / s->sp[1];
            } else if (s->sprite) {   // a running sprite sheet: the cell of the clock (in frames) over its frames per cell, row-major from the template's cell 0
                const s32 cols = (s32)s->sp[0], n = (s32)s->sp[3];
                const s32 cell = (s32)(f * rate * 60.0F / s->sp[2]) % (n > 0 ? n : 1);
                m[2] += (f32)(cell % (cols > 0 ? cols : 1)) / s->sp[0];
                m[5] += (f32)(cell / (cols > 0 ? cols : 1)) / s->sp[1];
            } else {
                m[2] = -s->s[0] * (clock * s->v[0]);
                m[5] = s->s[1] * (clock * s->v[1]);
            }
            mesh_set_part_texmtx(se->gpu[u->set], (u32)u->part, s->map, m);
            if (uvlog) fprintf(stderr, "UVLOG tick %.0f set %u n %u map %u clock %.5f m %.5f %.5f %.5f %.5f\n", tick, u->set, u->tmpl.count, s->map, clock, m[0], m[2], m[4], m[5]);   // research
        }
    }
}

static void ult_stage_mat_apply(UltStageEntry *se, f32 tick);

// The animated materials first (they replace a part's whole material), then the scrolling maps' matrices on top.
static void ult_stage_anim_apply(UltStageEntry *se, f32 tick)
{
    ult_stage_mat_apply(se, tick);
    ult_stage_uv_apply(se, tick);
}

static void ult_stage_mat_apply(UltStageEntry *se, f32 tick)
{
    const UltStageAnim *a = &se->anim;
    if (!a->ndraw) return;
    // the clip's frame at match tick 0: Final Destination's ring pulse, fitted as 21 against `--screenshot --ticks N` frames, whose match tick is
    // N - 31 (the frames before the match), so -10 in match ticks (PB-GFX-FD3)
    static f32 pin = -1.0F, off = -10.0F;
    static bool init;
    if (!init) {
        init = true;
        if (getenv("SM_ULT_STAGE_ANIM")) pin = (f32)atof(getenv("SM_ULT_STAGE_ANIM"));
        if (getenv("SM_ULT_STAGE_ANIM_OFF")) off = (f32)atof(getenv("SM_ULT_STAGE_ANIM_OFF"));
    }
    if (pin <= -1.5F) return;
    f32 frame = pin >= 0.0F ? pin : tick + off;
    for (u32 i = 0; i < a->ndraw; i++) {
        const UltStageMatDraw *d = &a->draw[i];
        f32 c[4], f = frame;
        if (pin < 0.0F && !ult_stage_world_frame(a, d->set, tick, &f)) continue;   // a world's set: its own clip's frame (claim ult.stage.fd-worlds)
        RmDraw t = d->tmpl;
        if (d->track != ULT_NO_TRACK && d->emi >= 0) {   // the emission colour (CustomVector3)
            ult_matanim_at(&a->track[d->track], f, c);
            RmStage *s = &t.stage[d->emi];
            f32 div = s->cscale == RM_SCALE_2 ? 2.0F : s->cscale == RM_SCALE_4 ? 4.0F : 1.0F;
            // the importer's second gain stage (a constant above 4; material_draw): the animated constant takes the first stage's range alone
            if (d->emi + 1 < (s32)t.nstages) {
                RmStage *g2 = &t.stage[d->emi + 1];
                if (g2->map < 0 && g2->cin[1] == RM_IN_STAGEC + d->emi && g2->cin[2] == RM_IN_KC && g2->cin[3] == RM_IN_ZERO && g2->k[0] == 255 &&
                    g2->k[1] == 255 && g2->k[2] == 255)
                    g2->cscale = RM_SCALE_1;
            }
            static f32 ak = -1.0F;  // $SM_ULT_ANIMK: the importer's emission scale on the animated colour too (linear gain; 1 = none)
            if (ak < 0.0F) ak = getenv("SM_ULT_ANIMK") ? (f32)atof(getenv("SM_ULT_ANIMK")) : 1.0F;
            f32 ee[3];
            f32 emx = 0.0F;
            for (int k = 0; k < 3; k++) {
                ee[k] = (c[k] > 1.0F ? powf(c[k], 1.0F / 2.2F) : c[k]) * powf(ak, 1.0F / 2.2F);   // as the importer's emission constant
                if (ee[k] > emx) emx = ee[k];
            }
            if (ak != 1.0F && emx > div) div = emx > 2.0F ? 4.0F : 2.0F, s->cscale = div == 4.0F ? RM_SCALE_4 : RM_SCALE_2;
            for (int k = 0; k < 3; k++) {
                f32 e = ee[k];
                e /= div;
                s->k[k] = (u8)(e <= 0.0F ? 0 : e >= 1.0F ? 255 : e * 255.0F + 0.5F);
            }
        }
        if (d->track8 != ULT_NO_TRACK && d->cv8 >= 0) {   // the multiplier (CustomVector8; claim ult.stage.fd-cv8-anim): CV8 x the stage's other factors, alpha CV8.w
            ult_matanim_at(&a->track[d->track8], f, c);
            static int cvlog = -1;   // $SM_ULT_CV8LOG=1: print the evaluated CustomVector8 (to compare with the game's vertex constants)
            if (cvlog < 0) cvlog = getenv("SM_ULT_CV8LOG") != NULL;
            if (cvlog) fprintf(stderr, "CV8LOG tick %.0f set %u n %u frame %.1f cv8 %.5f %.5f %.5f %.5f\n", tick, d->set, d->tmpl.count, f, c[0], c[1], c[2], c[3]);
            RmStage *s = &t.stage[d->cv8];
            f32 g[3], mx = 0.0F;
            for (int k = 0; k < 3; k++) {
                const f32 x = d->base8[k] * (c[k] > 0.0F ? c[k] : 0.0F);
                g[k] = d->base8[3] == 2.0F && x <= 1.0F ? x : powf(x, 1.0F / 2.2F);
                mx = g[k] > mx ? g[k] : mx;
            }
            const f32 div = mx > 2.0F ? 4.0F : mx > 1.0F ? 2.0F : 1.0F;
            for (int k = 0; k < 3; k++) {
                const f32 e = g[k] / div;
                s->k[k] = (u8)(e <= 0.0F ? 0 : e >= 1.0F ? 255 : e * 255.0F + 0.5F);
            }
            s->k[3] = (u8)(c[3] <= 0.0F ? 0 : c[3] >= 1.0F ? 255 : c[3] * 255.0F + 0.5F);
            s->cscale = div == 4.0F ? RM_SCALE_4 : div == 2.0F ? RM_SCALE_2 : RM_SCALE_1;
        }
        mesh_set_part_material(se->gpu[d->set], (u32)d->part, &t);
    }
}

// Lylat Cruise's roll (claim ult.stage.lylat-tilt): sine and cosine of the angle the sim has the collision at, set by the caller from the world.
static f32 s_ult_tilt_s, s_ult_tilt_c = 1.0F;
// A tilting set's palette turned about the origin (z axis) by that angle: R p for every matrix's columns.
static const Mat43 *ult_tilt_pal(const UltStageAnim *sa, u32 k, const Mat43 *pal, u32 npal)
{
    static Mat43 *tp;
    static u32 tcap;
    if ((sa->shift_set[k] || sa->mirror[k]) && pal && npal) {   // a set the stage's code raises to its place (StageSets.shift), or a mirrored one
        if (tcap < npal) tp = realloc(tp, sizeof *tp * (tcap = npal));
        for (u32 i = 0; i < npal; i++) {
            tp[i] = pal[i];
            if (sa->shift_set[k]) tp[i].m[3][0] += sa->shift[k][0], tp[i].m[3][1] += sa->shift[k][1], tp[i].m[3][2] += sa->shift[k][2];
            if (sa->mirror[k]) {   // y -> 2h - y after the palette: the reflection under a water plane at h
                for (int col = 0; col < 4; col++) tp[i].m[col][1] = -tp[i].m[col][1];
                tp[i].m[3][1] += 2.0F * sa->mirror_y[k];
            }
        }
        return tp;
    }
    if (!sa->tilt[k] || !pal || !npal || s_ult_tilt_s == 0.0F) return pal;
    if (tcap < npal) tp = realloc(tp, sizeof *tp * (tcap = npal));
    const f32 s = s_ult_tilt_s, c = s_ult_tilt_c;
    for (u32 i = 0; i < npal; i++)
        for (int col = 0; col < 4; col++) {
            const f32 x = pal[i].m[col][0], y = pal[i].m[col][1];
            tp[i].m[col][0] = c * x - s * y, tp[i].m[col][1] = s * x + c * y, tp[i].m[col][2] = pal[i].m[col][2];
        }
    return tp;
}

static void ult_screen_feed(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const char *stage, UltStageEntry *se, const MeshView *base, const MeshView *far);
static bool s_ult_skip_screen;   // ult_screen_feed's pass: the screen's own set is not drawn into its picture
static bool ult_stage_draw(Models *m, const char *name, f32 tick, const MeshView *base, const MeshView *far)
{
    UltStageEntry *se = name ? ult_stage(m, name) : NULL;
    if (!se) return false;
    ult_stage_anim_apply(se, tick);
    // the worlds' colour correction (claim ult.stage.fd-colour-correction): the game's stage vertex shaders scale every stage mesh by it (c11[20..22]);
    // a linear gain, applied as the encoded factor
    f32 wg[3];
    const bool wgain = ult_stage_world_gain(&se->anim, tick, wg);
    static int glog = -1;   // $SM_ULT_CV8LOG=1: the colour correction too (to compare with the game's scene constants c11[20..22])
    if (glog < 0) glog = getenv("SM_ULT_CV8LOG") != NULL;
    if (wgain && glog) fprintf(stderr, "WGAINLOG tick %.0f gain %.5f %.5f %.5f\n", tick, wg[0], wg[1], wg[2]);
    ult_vfx_set_stage_tint(wgain ? wg : NULL);   // (the stage's effect sets are drawn after it, with the same correction as their set colour)
    if (wgain)
        for (int c = 0; c < 3; c++) wg[c] = powf(wg[c] > 0.0F ? wg[c] : 0.0F, 1.0F / 2.2F);
    static int plog = -1;   // $SM_ULT_PARTLOG=1: the parts drawn per set and tick (to compare with the draws of the game's log)
    if (plog < 0) plog = getenv("SM_ULT_PARTLOG") != NULL;
    for (int pass = 0; pass < 2; pass++)
        for (u32 k = 0; k < se->nsets; k++) {
            if ((se->far[k] != 0) != (pass == 0)) continue;
            if (s_ult_skip_screen && se->anim.screen[k]) continue;
            f32 wframe = 0.0F;   // a world of the backdrop's cycle: drawn only while it is on, its clip at its own frame (claim ult.stage.fd-worlds)
            const bool wsel = se->anim.wperiod && se->anim.wset[k];
            const bool won = !wsel || ult_stage_world_frame(&se->anim, k, tick, &wframe);
            if (!won) continue;
            const bool fardepth = (se->far[k] & 2) != 0;   // a landscape set: first, but with the match camera and the depth buffer
            // (the far projection keeps the landscape inside the frustum; its depth values agree with the match camera's to ~1e-4 at these distances)
            MeshView v = pass == 0 ? *far : *base;
            for (int c = 0; c < 3; c++) v.ambient[c] += se->amb_add[k][c];
            if (wgain)
                for (int c = 0; c < 3; c++) v.tint[c] *= wg[c];
            v.no_depth = pass == 0 && !fardepth;
            // a mirrored set (a reflection under a water plane): its faces turn over, and it is drawn without the depth buffer over what the set
            // before it left there (the pool's bed and banks under the surface; the game's surface is opaque, its reflection a target of its own)
            if (se->anim.mirror[k]) v.mirror = !v.mirror, v.no_depth = true;
            if ((se->anim.uv_water || se->anim.refl[k]) && se->ibl) v.ibl = se->ibl, v.ibl_k[0] = se->light.ibl_range, v.ibl_k[1] = 1.0F;   // Battlefield's pool reflects the stage's cube (mesh_gl.c pool_frag, claim ult.shader.water-near)
            gpuprof_section(pass == 0 ? GP_STAGE_BG : GP_STAGE);
            const Mat43 *pal = se->pal[k];
            u32 npal = se->npal[k];
            const UltStageAnim *sa = &se->anim;
            if (sa->bb[k] && pal && npal) {   // a camera billboard (ult_model.h UltStageAnim.bb): R (p - o) + o after the palette, R the camera's world rotation
                static Mat43 *bp;
                static u32 bcap;
                if (bcap < npal) bp = realloc(bp, sizeof *bp * (bcap = npal));
                const f32 *vw = base->view, *o = sa->bb_pivot[k];   // (column-major world -> eye: its rotation's transpose, R[r][c] = vw[r * 4 + c], is the camera's)
                for (u32 i = 0; i < npal; i++) {
                    const f32(*a)[3] = pal[i].m;
                    for (int col = 0; col < 4; col++) {
                        const f32 x = a[col][0] - (col == 3 ? o[0] : 0.0F), y = a[col][1] - (col == 3 ? o[1] : 0.0F), z = a[col][2] - (col == 3 ? o[2] : 0.0F);
                        for (int r = 0; r < 3; r++) bp[i].m[col][r] = vw[r * 4 + 0] * x + vw[r * 4 + 1] * y + vw[r * 4 + 2] * z + (col == 3 ? o[r] : 0.0F);
                    }
                }
                pal = bp;
            }
            if (sa->pal[k] && sa->pframes[k]) {   // the set's own animation (the loop backgrounds' clouds and cards)
                static f32 spin = -1.0F, soff = 0.0F;
                static bool sinit, soff_env;
                if (!sinit) {
                    sinit = true;
                    if (getenv("SM_ULT_SET_ANIM")) spin = (f32)atof(getenv("SM_ULT_SET_ANIM"));
                    if (getenv("SM_ULT_SET_ANIM_OFF")) soff = (f32)atof(getenv("SM_ULT_SET_ANIM_OFF")), soff_env = true;
                }
                // Final Destination's lava loop: the clip's frame at match tick 0 (claim ult.stage.fd-loop-phase: round 18 fit over 4 ticks of one boot (330); the game's own
                // phase differs between boots; $SM_ULT_SET_ANIM_OFF overrides)
                // (330 was fitted against --ticks N frames, match tick N - 31: 299 in match ticks; the worlds' sets keep their own frame, wframe)
                const f32 off = soff_env ? soff : !strcmp(name, "end") || !strcmp(name, "fd") ? 299.0F : soff;
                if (spin > -1.5F) {
                    u32 fr = (u32)(spin >= 0.0F ? spin : tick + off) % sa->pframes[k];
                    if (wsel && spin < 0.0F) fr = (u32)wframe < sa->pframes[k] ? (u32)wframe : sa->pframes[k] - 1;
                    if (sa->held[k] && spin < 0.0F) fr = (u32)sa->hold[k] < sa->pframes[k] ? (u32)sa->hold[k] : sa->pframes[k] - 1;   // (a clip of the stage's events, held at its rest)
                    if (sa->dyn[k] && spin < 0.0F && sa->pframes[k] > 1)   // a set a moving collision follows: the collision's frame (ult_stage_step's)
                        fr = (u32)(((u64)(u32)tick + (u64)(u32)sa->dyn_phase) % (u64)(sa->pframes[k] - 1));
                    pal = sa->pal[k] + (size_t)fr * sa->pslots[k];
                    npal = sa->pslots[k];
                    if (plog && getenv("SM_ULT_PALLOG") && (u32)atoi(getenv("SM_ULT_PALLOG")) == k) {   // research: the set's palette (translation, axes)
                        fprintf(stderr, "PALLOG tick %.0f set %u frame %u", tick, k, fr);
                        for (u32 i = 0; i < npal; i++)
                            fprintf(stderr, " (%.0f %.0f %.0f x %.3f %.3f %.3f y %.3f %.3f %.3f z %.3f %.3f %.3f)", pal[i].m[3][0], pal[i].m[3][1], pal[i].m[3][2], pal[i].m[0][0],
                                    pal[i].m[0][1], pal[i].m[0][2], pal[i].m[1][0], pal[i].m[1][1], pal[i].m[1][2], pal[i].m[2][0], pal[i].m[2][1], pal[i].m[2][2]);
                        fprintf(stderr, "\n");
                    }
                    if (sa->vis[k]) {   // the clip's visibility at that frame (claim ult.stage.set-vis)
                        static u32 *vp;
                        static u32 vcap;
                        if (vcap < se->nparts[k]) vp = realloc(vp, sizeof *vp * (vcap = se->nparts[k]));
                        u32 n = 0;
                        const u8 *vr = sa->vis[k] + (size_t)fr * sa->vparts[k];
                        for (u32 i = 0; i < se->nparts[k]; i++)
                            if (se->parts[k][i] >= sa->vparts[k] || vr[se->parts[k][i]]) vp[n++] = se->parts[k][i];
                        if (plog) {
                            fprintf(stderr, "PARTLOG tick %.0f set %u frame %u parts", tick, k, fr);
                            for (u32 i = 0; i < n; i++) fprintf(stderr, " %u", vp[i]);
                            fprintf(stderr, "\n");
                        }
                        stage_mesh_draw(se->gpu[k], vp, n, ult_tilt_pal(sa, k, pal, npal), npal, &v, pass ? 1 : 2, pass == 0, k);
                        m->stats.draws++;
                        continue;
                    }
                }
            }
            if (plog) fprintf(stderr, "PARTLOG tick %.0f set %u all\n", tick, k);
            stage_mesh_draw(se->gpu[k], se->parts[k], se->nparts[k], ult_tilt_pal(sa, k, pal, npal), npal, &v, pass ? 1 : 2, pass == 0, k);
            m->stats.draws++;
        }
    return true;
}

// Ultimate's sun shadow (claim ult.shadow.vsm). The game's shadow pass draws the fighters only (22 depth-only draws in Eden's log, the
// stage's own shadows are baked into its lightmaps), from the stage's sun, into a depth map it filters to a mean and a mean square
// (a 512 x 512 pass) that the stage's and the fighters' fragment shaders read as a variance shadow. Here: the fighters drawn from the
// sun with MESH_CAPTURE_DEPTH into a float target, the map fitted around the fighters (an orthographic box); the mesh programs take
// the 3x3 mean and the Chebyshev bound (mesh_gl.c shadow_p4). $SM_ULT_SHADOW=0 turns it off. Presentation only.

static bool ult_shadow_pass(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const UltStageEntry *se, MeshView *v,
                            MeshView *far)
{
    static int on = -1;
    if (on < 0) on = getenv("SM_ULT_SHADOW") ? atoi(getenv("SM_ULT_SHADOW")) : 1;
    // with the game's fighter light the map is drawn along LightChr: the fighters' shadow matrix (Dream Land, vertex buffer 10 words 124..139)
    // projects depth along c11[56..58], the fighter light's direction, not the stage's sun
    const bool chr = ult_game_light() && se && se->light.light_ok;
    if (!on || !se || !(se->light.stg_ok || chr) || !shadow_on(SM_GAME_ULTIMATE) || fighters_only()) return false;
    f32 x0 = 1e9F, x1 = -1e9F, y0 = 1e9F, y1 = -1e9F;
    int nf = 0;
    for (s32 i = 0; i < w->nentities; i++) {   // (every game's fighters cast it: a mixed match's in the stage's units)
        Vec3 p;
        f32 h;
        if (!shadow_fighter_at(w, prev, alpha, i, &p, &h)) continue;
        nf++;
        x0 = fminf(x0, p.x), x1 = fmaxf(x1, p.x);
        y0 = fminf(y0, p.y), y1 = fmaxf(y1, p.y);
    }
    if (!nf) return false;
    MeshTarget *tgt = shadow_target();
    if (!tgt) return false;
    gpuprof_section(GP_SHADOWS);
    // the box: around the fighters (their feet are at pos), 22 units of room, the sun's direction down its axis
    const Vec3 c = { (x0 + x1) * 0.5F, (y0 + y1) * 0.5F + 6.0F, 0.0F };
    f32 R = fmaxf((x1 - x0) * 0.5F, (y1 - y0) * 0.5F) + 22.0F;
    R = R < 24.0F ? 24.0F : R > 90.0F ? 90.0F : R;
    Vec3 L = chr ? (Vec3){ se->light.chr_dir[0], se->light.chr_dir[1], se->light.chr_dir[2] } : (Vec3){ se->light.stg_dir[0], se->light.stg_dir[1], se->light.stg_dir[2] };
    const f32 ll = sqrtf(L.x * L.x + L.y * L.y + L.z * L.z);
    if (ll < 1e-4F) return false;
    L = (Vec3){ L.x / ll, L.y / ll, L.z / ll };
    const f32 zn = 5.0F, zf = 320.0F;
    f32 lview[16], lproj[16] = { 0 };
    mesh_mat_lookat(lview, (Vec3){ c.x + L.x * 150.0F, c.y + L.y * 150.0F, c.z + L.z * 150.0F }, c, fabsf(L.y) > 0.98F ? (Vec3){ 0, 0, 1 } : (Vec3){ 0, 1, 0 });
    lproj[0] = lproj[5] = 1.0F / R, lproj[10] = -2.0F / (zf - zn), lproj[14] = -(zf + zn) / (zf - zn), lproj[15] = 1.0F;
    MeshView lv;
    memset(&lv, 0, sizeof lv);
    mesh_mat_mul(lv.view_proj, lproj, lview);
    memcpy(lv.view, lview, sizeof lview);
    lv.tint[0] = lv.tint[1] = lv.tint[2] = lv.tint[3] = 1.0F;
    mesh_set_suppress(false);
    mesh_target_begin(tgt, 0.0F, 0.0F, 0.0F);
    const int cap_was = mesh_capture();   // (a capture in progress, the bumper studio's stage frame: kept across the shadow pass)
    mesh_set_capture(MESH_CAPTURE_DEPTH);
    casters_draw(m, w, prev, alpha, d, SM_GAME_ULTIMATE, &lv);
    mesh_set_capture(cap_was);
    mesh_target_end(tgt);
    mesh_set_look(NULL);
    mesh_set_suppress(fighters_only());
    // the receivers: eye space -> the light's clip space = lightVP x (view)^-1, the view a rotation and a translation
    const f32 *vm = v->view;
    f32 inv[16] = { vm[0], vm[4], vm[8], 0, vm[1], vm[5], vm[9], 0, vm[2], vm[6], vm[10], 0, 0, 0, 0, 1 };
    inv[12] = -(vm[0] * vm[12] + vm[1] * vm[13] + vm[2] * vm[14]);
    inv[13] = -(vm[4] * vm[12] + vm[5] * vm[13] + vm[6] * vm[14]);
    inv[14] = -(vm[8] * vm[12] + vm[9] * vm[13] + vm[10] * vm[14]);
    f32 mw[16];
    mesh_mat_mul(mw, lv.view_proj, inv);
    MeshView *vs[2] = { v, far };
    // the shadow's floor on the unlit stage materials (RM_SHADOW_RECV): the scene buffer's c11[68..70], 0.442 on Dream Land (0.5 on Battlefield's
    // baked materials); not read from the stage's files, so per stage here ($SM_ULT_SHFLOOR overrides)
    static f32 floor_env = -1.0F;
    if (floor_env < 0.0F) floor_env = getenv("SM_ULT_SHFLOOR") ? (f32)atof(getenv("SM_ULT_SHFLOOR")) : 2.0F;
    const f32 sfloor = floor_env <= 1.0F ? floor_env : !strcmp(ult_stage_base(se->name), "dreamland") ? 0.442F : 0.5F;
    for (int k = 0; k < 2; k++) {
        vs[k]->shadow = tgt;
        memcpy(vs[k]->shadow_m, mw, sizeof mw);
        vs[k]->shadow_p[0] = (f32)s_shadow_size, vs[k]->shadow_p[1] = zn, vs[k]->shadow_p[2] = 1.0F / (zf - zn), vs[k]->shadow_p[3] = 1.0F + sfloor;
    }
    return true;
}

// The stage light of a backdrop with worlds (claim ult.stage.fd-stage-probes): the stage probes' ambient gain, LightStg0's gain and the reflection
// cube's, in our linear light. The game's own values come out best: ambient x 1 and LightStg0 x 1 / pi (the shader's N.L / pi); a scan of
// (ka, kd) over three worlds' frames is in research/ultimate/stage_effects.md section 9.
#define SM_ULT_STAGE_KA 1.0F
#define SM_ULT_STAGE_KD 0.3183099F
#define SM_ULT_STAGE_KIBL 0.5F

bool models_draw_world_ult(Models *m, const World *w, const World *prev, f32 alpha, const char *ult_stage_name,
                           const MatchDesc *d, Vec2 cam_center, Vec2 cam_half, f32 unit_scale, u32 fb_w, u32 fb_h)
{
    (void)fb_w, (void)fb_h;
    stage_dim_set(w);
    if (!m || !w) return false;
    MeshView v, far;
    match_view(&v, cam_center, cam_half, unit_scale);
    scene_camera(m, &v);
    ult_light_view(&v);
    match_view_far(&far, cam_center, cam_half, unit_scale, 4.0e5F);
    ult_light_view(&far);
    char key[64];
    snprintf(key, sizeof key, "ult:%s", ult_stage_name ? ult_stage_base(ult_stage_name) : "");   // (a form takes its stage's preset)
    bool lit = stage_preset(key, &v);
    // The bloom is the game's glare with the stage's own render_param.prc glare_param (claims ult.post.bloom-chain, ult.post.glare-param): base_ 0.925
    // and rate_ 3 on almost every stage, Pokemon Stadium 2 0.97 / 2, Unova 0.4 / 2.5. (The earlier per-stage thresholds, 1.3 on the daytime
    // stages and none on Dream Land and Norfair, were fitted against a bloom that added its glow linearly; the game raises it to 2.2.)
    const char *sbase = ult_stage_name ? ult_stage_base(ult_stage_name) : NULL;   // (a form keeps its stage's tuning)
    UltStageEntry *se = ult_stage_name ? ult_stage(m, ult_stage_name) : NULL;
    g_stage_bloom_thresh = se ? se->light.glare[0] : 0.0F, g_stage_bloom_rate = se ? se->light.glare[1] : 0.0F, g_stage_bloom_k = -1.0F;
    // Town and City's village is a far set drawn with the far view: it takes the preset too (claim ult.stage.town-far-light; round 12: 31.4 -> 22.9)
    if (!strcmp(key, "ult:town") && !getenv("SM_ULT_NOFARPRESET")) stage_preset("ult:town_far", &far);
    if (!strcmp(key, "ult:norfair") && !getenv("SM_ULT_NOFARPRESET")) stage_preset(key, &far);   // (its rock backdrop is a far set)
    if (!strcmp(key, "ult:smashville") && !getenv("SM_ULT_NOFARPRESET")) stage_preset("ult:smashville_far", &far);
    if (se) {   // a backdrop with worlds (claims ult.stage.fd-world-light, ult.stage.fd-stage-probes)
        f32 stg[3], chr[3], stg0[3], chr0[3];
        const f32 tk = w->tick ? (f32)(w->tick - 1) : 0.0F;
        const bool wl = ult_stage_world_light(&se->anim, tk, stg, chr) && ult_stage_world_light(&se->anim, (f32)se->anim.wgain_t0, stg0, chr0);
        static int llog = -1;   // $SM_ULT_CV8LOG=1: the worlds' lights too (to compare with the game's scene constants c11[52..54])
        if (llog < 0) llog = getenv("SM_ULT_CV8LOG") != NULL;
        if (wl && llog) fprintf(stderr, "WLIGHTLOG tick %.0f stg %.4f %.4f %.4f chr %.4f %.4f %.4f\n", tk, stg[0], stg[1], stg[2], chr[0], chr[1], chr[2]);
        // The stage meshes' light as the game's stage shaders take it (fragment 89633459, the ring floor): the ambient one L1 term per channel
        // from the stage probe set of the world or change in force (stage_<w>.shpcanim; c11[76..87]), dotted with the normal, plus LightStg0
        // (c11 vec4 13 / 14) x N.L / pi, in linear light, and the specular from the world's reflection cube. Here: amb_mode 2 with that term x ka,
        // LightStg0 x kd as the one light, linear, the cube x the gain $SM_ULT_STAGEIBL; ka 1 and kd 1 / pi, the game's own units, beat every
        // fitted pair over three worlds' frames (research/ultimate/stage_effects.md section 9; $SM_ULT_STAGEGAME="ka,kd").
        // $SM_ULT_NOSTAGESH: the earlier stage preset x (LightStg0 / the first world's) ^ $SM_ULT_WLIGHTE (0.5) instead.
        f32 ssh[3][4];
        const bool sh_on = lit && wl && se->light.stg_ok && !getenv("SM_ULT_NOSTAGESH") && ult_stage_world_sh(&se->anim, tk, ssh, NULL);
        if (sh_on) {
            static f32 gk[3] = { -1.0F, 0.0F, 0.0F };
            if (gk[0] < 0.0F) {
                gk[0] = SM_ULT_STAGE_KA, gk[1] = SM_ULT_STAGE_KD;
                if (getenv("SM_ULT_STAGEGAME")) sscanf(getenv("SM_ULT_STAGEGAME"), "%f,%f", &gk[0], &gk[1]);
                gk[2] = getenv("SM_ULT_STAGEIBL") ? (f32)atof(getenv("SM_ULT_STAGEIBL")) : SM_ULT_STAGE_KIBL;
            }
            v.amb_mode = 2, v.linear = true;
            for (int c = 0; c < 3; c++)
                for (int j = 0; j < 4; j++) v.sh[c][j] = ssh[c][j] * gk[0];
            v.nlights = 1;
            memset(&v.lights[0], 0, sizeof v.lights[0]);
            const f32 *sd = se->light.stg_dir;
            const f32 n = sqrtf(sd[0] * sd[0] + sd[1] * sd[1] + sd[2] * sd[2]);
            v.lights[0].type = MESH_LIGHT_INFINITE, v.lights[0].diffuse = true;
            v.lights[0].pos = n > 1e-6F ? (Vec3){ sd[0] / n, sd[1] / n, sd[2] / n } : (Vec3){ 0, 1, 0 };
            for (int c = 0; c < 3; c++) v.lights[0].col[c] = v.light_col[c] = stg[c] * gk[1], v.lights[0].a[c] = c == 0, v.lights[0].k[c] = c == 0;
            v.light_dir = v.lights[0].pos;
            f32 wf;   // the stone's specular reflects the world's cube (fs_tex2_50), not the ambient: with amb_mode 2 the program's environment is the cube
            const s32 wp = ult_stage_world_preset(&se->anim, tk, &wf);
            if (wp >= 0 && se->wibl[wp]) v.ibl = se->wibl[wp], v.ibl_k[0] = se->anim.wpre->cube_range[wp], v.ibl_k[1] = gk[2];
        }
        static f32 wle = -1.0F;
        if (wle < 0.0F) wle = getenv("SM_ULT_WLIGHTE") ? (f32)atof(getenv("SM_ULT_WLIGHTE")) : 0.5F;
        if (wl)
            for (int c = 0; c < 3; c++) {
                const f32 r = stg0[c] > 1e-4F ? powf(stg[c] / stg0[c], wle) : 1.0F;
                if (lit && !sh_on) {
                    for (u32 j = 0; j < v.nlights && j < 2; j++) v.lights[j].col[c] *= r;
                    v.ambient[c] *= r, v.light_col[c] *= r;
                }
                se->light.stg_col[c] = stg[c], se->light.chr_col[c] = chr[c];
            }
    }
    if (se && se->lut) v.lut = far.lut = se->lut, v.hdr = far.hdr = s_ult_hdr;   // the post's grading over the whole scene
    if (se && se->light.stg_ok) {   // the baked stage materials' sun (claim ult.stage.baked-light): colour / pi in the stage scale; knobs $SM_ULT_BAKEG (all), _BAKED (the sun), _BAKELM (the lightmap's 8)
        static f32 bg0 = -1.0F, bd0 = -1.0F, lm0 = -1.0F;
        if (bg0 < 0.0F) bg0 = getenv("SM_ULT_BAKEG") ? (f32)atof(getenv("SM_ULT_BAKEG")) : 0.4F;
        if (bd0 < 0.0F) bd0 = getenv("SM_ULT_BAKED") ? (f32)atof(getenv("SM_ULT_BAKED")) : 2.0F;
        if (lm0 < 0.0F) lm0 = getenv("SM_ULT_BAKELM") ? (f32)atof(getenv("SM_ULT_BAKELM")) : 2.0F;
        // a stage's own fit (the environment still wins)
        const f32 bd = se->light.bake_d > 0.0F && !getenv("SM_ULT_BAKED") ? se->light.bake_d : bd0;
        const f32 bg = se->light.bake_g > 0.0F && !getenv("SM_ULT_BAKEG") ? se->light.bake_g : bg0;
        const f32 lm = se->light.bake_lm > 0.0F && !getenv("SM_ULT_BAKELM") ? se->light.bake_lm : lm0;
        for (int c = 0; c < 3; c++) {
            v.bake_dir[c] = far.bake_dir[c] = se->light.stg_dir[c];
            v.bake_col[c] = far.bake_col[c] = se->light.stg_col[c] / 3.14159265F * bd;
        }
        v.bake_dir[3] = far.bake_dir[3] = lm;
        v.bake_col[3] = far.bake_col[3] = bg * ult_stage_scale();
    }
    if (se && se->light.sky_ok) {   // the sky dome's sun glow (claim ult.stage.sky-glow); $SM_ULT_SKYGLOW scales it (0 off)
        static f32 gk = -1.0F;
        if (gk < 0.0F) gk = getenv("SM_ULT_SKYGLOW") ? (f32)atof(getenv("SM_ULT_SKYGLOW")) : 1.0F;
        const f32 scale = gk * powf(ult_sky_gain(), 2.2F);   // (the texture's linear scale is gain^2.2: the glow adds in the same units)
        for (int c = 0; c < 3; c++) {
            v.sky_sun[c] = far.sky_sun[c] = se->light.sky_sun[c];
            v.sky_glow[c] = far.sky_glow[c] = se->light.sky_glow[c] * scale;
        }
        v.sky_sun[3] = far.sky_sun[3] = se->light.sky_exp;
        v.sky_glow[3] = far.sky_glow[3] = gk > 0.0F ? 1.0F : 0.0F;
    }
    if (se && se->light.fog_ok && sbase && !strncmp(sbase, "battlefield", 11) && !getenv("SM_ULT_NOFOG")) {
        // the scene's distance fog (claim ult.shader.scene-fog): the haze colour x the scene's gain (c13[0] x c11[20] x the post's 2 = 1.0386), the vertex shader's distance term per pixel
        static f32 fk = -1.0F;
        if (fk < 0.0F) fk = getenv("SM_ULT_FOGK") ? (f32)atof(getenv("SM_ULT_FOGK")) : 1.0386F;
        for (int c = 0; c < 3; c++) v.fog_col[c] = far.fog_col[c] = se->light.fog_col[c] * fk;
        for (int c = 0; c < 4; c++) v.ufog[c] = far.ufog[c] = se->light.fog_p[c];
        if (getenv("SM_ULT_FOGW")) v.ufog[1] = far.ufog[1] = se->light.fog_p[1] / (f32)atof(getenv("SM_ULT_FOGW"));   // (a scale on the depth: far / s)
        if (getenv("SM_ULT_FOGDBG")) v.ufog[3] = far.ufog[3] = -v.ufog[3];
        v.fog_type = far.fog_type = 8;
    }
    ult_shadow_pass(m, w, prev, alpha, d, se, &v, &far);   // (before the stage: its baked materials read the map)
    s_ult_tilt_s = 0.0F, s_ult_tilt_c = 1.0F;   // (Lylat Cruise's roll: the collision's, so the ship and what stands on it agree)
    if (world_assets(w)->game_words[SM_GAME_ULTIMATE][ULT_WORD_STAGE_TILT] && w->stage.nobjects > 3) s_ult_tilt_s = w->stage.obj[3].lin[2], s_ult_tilt_c = w->stage.obj[3].lin[0] + 1.0F;
    if (se) ult_screen_feed(m, w, prev, alpha, d, ult_stage_name, se, &v, &far);
    bool drew = ult_stage_draw(m, ult_stage_name, w->tick ? (f32)(w->tick - 1) : 0.0F, &v, &far);
    if (se) ult_stage_light_view(&v, se, w->tick ? (f32)(w->tick - 1) : 0.0F), lit = true;
    s_ult_probe_light = se && se->light.light_ok && se->light.sh_ok ? &se->light : NULL;
    FighterScene fs = { v, SM_GAME_ULTIMATE, lit };
    draw_fighters_all(m, w, prev, alpha, d, &fs);
    s_ult_probe_light = NULL;
    return drew;
}

#ifdef SM_HAVE_SM4SH
// Off (user, 2026-10-01): our own posts aren't the game's; the stage's code that placed and filled its cards
// isn't in the data we have (perhaps compiled out after Miiverse closed). Kept for if authentic data turns up.
#define MIIVERSE_OWN_POSTS 0
// The Miiverse stage's posts (sm4sh_miiverse.h; presentation only): cards built per match from
// data/miiverse_posts.txt and the players' names, drawn behind the stage on the match clock; they shake after a KO.
static struct { Sm4shMiiverse mv; MeshGpu *gpu; u64 key, ko_tick, last_tick; s32 stocks; bool ko; } s_mii;

static void miiverse_free(void)
{
    if (s_mii.gpu) mesh_destroy(s_mii.gpu);
    sm4sh_miiverse_free(&s_mii.mv);
    memset(&s_mii, 0, sizeof s_mii);
}

static void miiverse_draw(Models *m, const World *w, const MatchDesc *d, const MeshView *v)
{
    char names[4][48];
    const char *np[4] = { NULL, NULL, NULL, NULL };
    u32 col[4];
    u64 key = 0x4D49495645525345ull;
    const SessionContent *c = m->s ? m->s->content : NULL;
    for (s32 p = 0; p < 4; p++) {
        col[p] = ui_player_color(p);
        if (!d || !d->slot[p].active) continue;
        s32 r = c ? session_roster_find(c, d->slot[p].game, d->slot[p].kind) : -1;
        snprintf(names[p], sizeof names[p], "P%d %s", (int)p + 1, r >= 0 ? session_costume_label(c, r, d->slot[p].costume) : "");
        np[p] = names[p];
        key = key * 1099511628211ull ^ rm_hash((u32)p, names[p], strlen(names[p]));
    }
    if (!s_mii.gpu || key != s_mii.key) {
        miiverse_free();
        char posts[1024], font[1024], err[160];
        snprintf(posts, sizeof posts, "%s/miiverse_posts.txt", sm_data_dir());
        snprintf(font, sizeof font, "%s/fonts/Rajdhani-SemiBold.ttf", sm_data_dir());
        if (!sm4sh_miiverse_build(&s_mii.mv, posts, font, np, col, err, sizeof err)) {
            SDL_Log("models: Miiverse posts: %s", err);
            s_mii.key = key;
            return;
        }
        s_mii.gpu = mesh_upload(&s_mii.mv.rm);
        rm_free(&s_mii.mv.rm);   // (the GPU has it; the part count stays in nposts)
        s_mii.key = key;
        SDL_Log("models: Miiverse: %u posts", s_mii.mv.nposts);
    }
    // a KO: the active ports' stocks went down since the last frame drawn (a rewind or a new match resets it)
    s32 stocks = 0;
    for (s32 p = 0; p < SM_MAX_PORTS && p < 4; p++) stocks += w->rules.stocks[p];
    if (w->tick < s_mii.last_tick) s_mii.ko = false;
    else if (stocks < s_mii.stocks) s_mii.ko = true, s_mii.ko_tick = w->tick;
    s_mii.stocks = stocks, s_mii.last_tick = w->tick;
    Sm4shMiiverseCard cards[SM4SH_MIIVERSE_SLOTS];
    u32 n = sm4sh_miiverse_cards(&s_mii.mv, (f32)w->tick, s_mii.ko ? (f32)(w->tick - s_mii.ko_tick) : -1.0F, cards);
    for (u32 i = 0; s_mii.gpu && i < n; i++) {
        mesh_draw(s_mii.gpu, &cards[i].part, 1, &cards[i].xf, 1, v);
        m->stats.draws++;
    }
}
#endif

#ifdef SM_HAVE_SM4SH
// What a Smash 4 stage program keeps under the fighters' shadow (bgShadowColor; its source in the stage's files isn't found): a grey
// in gamma space, as linear light ($SM4SH_SHFLOOR overrides the grey)
#define SM4SH_SHADOW_GREY 0.6F
static f32 sm4sh_shadow_floor(void)
{
    static f32 g = -1.0F;
    if (g < 0.0F) g = getenv("SM4SH_SHFLOOR") ? (f32)atof(getenv("SM4SH_SHFLOOR")) : SM4SH_SHADOW_GREY;
    return powf(g, 2.2F);
}

// Smash 4's fighters' light from a stage's light.bin at a tick (set 0's lights, the ambient and fresnel hemispheres, the
// stage gains in): false when that frame has no light on (the view untouched).
static bool sm4sh_fighter_light(MeshView *v, const Sm4shStageLight *light, f32 tick)
{
    Sm4shLightNow L;
    sm4sh_stage_light_at(light, tick, &L);
    const StageGains *k = stage_gains();
    if (!L.n) return false;
    v->nlights = 0;
    for (u32 i = 0; i < L.n && i < MESH_MAX_LIGHTS; i++) {
        MeshLight *l = &v->lights[v->nlights++];
        memset(l, 0, sizeof *l);
        l->type = MESH_LIGHT_INFINITE, l->diffuse = true;
        l->pos = (Vec3){ L.to_light[i][0], L.to_light[i][1], L.to_light[i][2] };
        for (int c = 0; c < 3; c++) l->col[c] = L.col[i][c] * k->s4_key, l->a[c] = c == 0, l->k[c] = c == 0;
    }
    v->light_dir = v->lights[0].pos;
    memcpy(v->light_col, v->lights[0].col, sizeof v->light_col);
    v->amb_mode = 1;
    // the ambient: light.bin's sky and ground x light_set_param.bin's gains (the game's FB1 ceilingColor + groundColor
    // and groundColor; claim sm4sh.stage.light-set); a fighter in an area takes the area's colours instead
    const f32 sk = light->sky_k > 0.0F ? light->sky_k : 1.0F, gk = light->ground_k > 0.0F ? light->ground_k : 1.0F;
    for (int c = 0; c < 3; c++) {
        v->amb_sky[c] = L.amb_sky[c] * sk * k->s4_amb, v->amb_ground[c] = L.amb_ground[c] * gk * k->s4_amb;
        v->fres_sky[c] = L.fres_sky[c] * k->s4_fres, v->fres_ground[c] = L.fres_ground[c] * k->s4_fres;
        v->ambient[c] = 0.5F * (v->amb_sky[c] + v->amb_ground[c]);   // (the vertex path's and the guests' tint)
        v->char_shadow[c] = light->char_shadow[c];
        v->s4_refl[c] = L.refl[c];
    }
    static int nocube = -1;   // (dev A/B: $SM4SH_NO_REFL_CUBE keeps the ambient hemisphere's stand-in for the reflection map)
    if (nocube < 0) nocube = getenv("SM4SH_NO_REFL_CUBE") != NULL;
    if (nocube) memset(v->s4_cube, 0, sizeof v->s4_cube);
    else memcpy(v->s4_cube, light->refl_cube, sizeof v->s4_cube);
    v->s4_nareas = 0;
    for (u32 i = 0; i < light->nareas && v->s4_nareas < 4; i++) {
        const Sm4shLightArea *a = &light->area[i];
        f32 *o = v->s4_area[v->s4_nareas++];
        for (int c = 0; c < 3; c++) o[c] = a->pos[c], o[3 + c] = a->half[c], o[6 + c] = a->ceiling[c] / sk, o[9 + c] = a->ground[c] / gk;
    }
    return true;
}
#endif

#ifdef SM_HAVE_SM4SH
// A Smash 4 stage's parts under their own light sets (claim sm4sh.stage.light-sets; sm4sh_stage_light_set_at): the list in runs of one
// set, each run with its set's three lights and flat ambient in the view, the opaque draws of every run before the translucent ones.
// False (nothing drawn): the stage has no light.bin sets, or SM4SH_STAGE_NOSETS=1 (the stand-in light: the before frame).
static bool sm4sh_stage_draw_sets(Sm4shStageEntry *se, const u32 *parts, u32 nparts, const Mat43 *pal, u32 npal, const MeshView *base, f32 tick,
                                  s32 pass, bool bg)
{
    static s32 off = -1;
    if (off < 0) off = getenv("SM4SH_STAGE_NOSETS") != NULL;
    const Sm4shStageLight *L = se->sm ? se->sm->light : NULL;
    Sm4shLightSetNow now;
    if (off || !L || !se->sm->part_set || !sm4sh_stage_light_set_at(L, tick, 1, &now)) return false;
    const Mat43 *bones = pal;
    // (the lit draws' programs scale their channel by 1 / lk: the light is not clamped at 1, as in the game)
    const f32 lk = se->sm->set_light_k > 0.0F ? se->sm->set_light_k : 1.0F;
    for (int xlu = 0; xlu < 2; xlu++)
        for (u32 i = 0; i < nparts;) {
            const u32 set = parts[i] < se->sm->npart_bone ? se->sm->part_set[parts[i]] : 1;
            u32 j = i + 1;
            while (j < nparts && (parts[j] < se->sm->npart_bone ? se->sm->part_set[parts[j]] : 1) == set) j++;
            MeshView v = *base;
            sm4sh_stage_light_set_at(L, tick, set, &now);
            v.nlights = 3;
            memset(v.lights, 0, sizeof v.lights[0] * 3);
            for (int k = 0; k < 3; k++) {
                MeshLight *l = &v.lights[k];
                l->type = MESH_LIGHT_INFINITE, l->diffuse = true;
                l->pos = (Vec3){ now.to_light[k][0], now.to_light[k][1], now.to_light[k][2] };
                if (now.col[k][0] + now.col[k][1] + now.col[k][2] <= 0.0F) l->pos = (Vec3){ 0, 1, 0 };   // (an unlit slot: colour 0)
                for (int c = 0; c < 3; c++) l->col[c] = now.col[k][c] * lk, l->a[c] = c == 0, l->k[c] = c == 0;
            }
            v.light_dir = v.lights[0].pos;
            memcpy(v.light_col, v.lights[0].col, sizeof v.light_col);
            v.amb_mode = 1;   // (a hemisphere with the same colour above and below: the set's flat ambient; no fresnel)
            for (int c = 0; c < 3; c++) v.ambient[c] = v.amb_sky[c] = v.amb_ground[c] = now.amb[c] * lk, v.fres_sky[c] = v.fres_ground[c] = 0.0F;
            v.opa_only = !xlu, v.xlu_only = xlu;
            stage_mesh_draw(se->gpu, parts + i, j - i, bones, npal, &v, pass, bg, 0);
            bones = NULL;   // (the palette is up)
            i = j;
        }
    return true;
}
#endif

// The tick Smash 4's light.bin is read at: the match's, or the game look's fixed time (meshlook.h "time").
static f32 look_s4_tick(f32 tick)
{
    const GameLookG *g = &game_look_current()->g[MGAME_SM4SH];
    const s32 k = game_look_find("time");
    return game_look_is_set(g, k) && g->time >= 0.0F ? g->time : tick;
}

#ifdef SM_HAVE_SM4SH
// A stage's material animations at `tick` (sm4sh_stage_mta_eval): the draws' textures, texture matrices, gain constants and
// set on its uploaded model, and the parts' lists cut to those the visibility tracks show.
static void sm4sh_stage_mta_apply(Sm4shStageEntry *se, f32 tick, const u32 **parts, u32 *nparts, const u32 **bg, u32 *nbg)
{
    const u8 *on = NULL;
    u32 nd = 0, np = 0;
    const Sm4shStageDraw *ds = sm4sh_stage_mta_eval(se->sm, tick, &nd, &on, &np);
    if (!ds) return;
    for (u32 i = 0; i < nd; i++) {
        const Sm4shStageDraw *d = &ds[i];
        static const u8 kMap[3] = { 0, 1, 3 };
        for (u32 j = 0; j < 3; j++)
            if (d->mask & (1u << j)) mesh_set_draw_texmtx(se->gpu, d->draw, kMap[j], d->mtx[j]);
        if (d->gain_stage) mesh_set_draw_stage_k(se->gpu, d->draw, d->gain_stage, d->k);
        if (d->tex_slot >= 0) mesh_set_draw_tex(se->gpu, d->draw, (u32)d->tex_slot, d->tex);
    }
    u32 n = 0;
    for (u32 i = 0; i < se->nparts; i++)
        if (se->parts[i] >= np || on[se->parts[i]]) se->shown_parts[n++] = se->parts[i];
    *parts = se->shown_parts, *nparts = n;
    n = 0;
    for (u32 i = 0; i < se->nbg; i++)
        if (se->bg[i] >= np || on[se->bg[i]]) se->shown_bg[n++] = se->bg[i];
    *bg = se->shown_bg, *nbg = n;
}

// The stage's distance fog at the light clock `tick` (sm4sh_stage_fog_eval, claim sm4sh.stage.fog) set on its uploaded model's
// draws; false when the stage has none (SM4SH_STAGE_NOFOG=1: never, the before frame).
static bool sm4sh_stage_fog_apply(Sm4shStageEntry *se, f32 tick)
{
    static s32 off = -1;
    if (off < 0) off = getenv("SM4SH_STAGE_NOFOG") != NULL;
    u32 n = 0;
    const Sm4shStageFogDraw *fd = off ? NULL : sm4sh_stage_fog_eval(se->sm, tick, &n);
    if (!fd) return false;
    for (u32 i = 0; i < n; i++) mesh_set_draw_fog(se->gpu, fd[i].draw, fd[i].on ? fd[i].p : NULL, fd[i].rgb);
    return true;
}

// The stage's lens flare (sm4sh_stage_flare_eval, claim sm4sh.stage.lens-flare) over the scene: its sprites in clip space, additive,
// without depth (SM4SH_STAGE_NOFLARE=1: off, the before frame).
static void sm4sh_stage_flare_draw(Sm4shStageEntry *se, const MeshView *scene, f32 aspect)
{
    static s32 off = -1;
    if (off < 0) off = getenv("SM4SH_STAGE_NOFLARE") != NULL;
    Mat43 pal[16];
    f32 vis = 0.0F;
    u32 n = off ? 0 : sm4sh_stage_flare_eval(se->sm, scene->view_proj, aspect, pal, &vis);
    if (getenv("SM4SH_FLARE_LOG"))   // the elements' places this frame
        SDL_Log("flare: %u elements, strength %.2f, first at (%.3f %.3f)", n, (double)vis, n ? (double)pal[0].m[3][0] : 0.0,
                n ? (double)pal[0].m[3][1] : 0.0);
    if (!n) return;
    static u32 parts[16];
    for (u32 i = 0; i < n; i++) parts[i] = i;
    MeshView v;
    memset(&v, 0, sizeof v);
    for (int i = 0; i < 4; i++) v.view_proj[i * 5] = 1.0F, v.view[i * 5] = 1.0F;
    v.tint[0] = v.tint[1] = v.tint[2] = vis, v.tint[3] = 1.0F;
    v.no_depth = true;
    mesh_draw(se->flare_gpu, parts, n, pal, n, &v);
}
#endif

// The sun glare (sm4sh_stage_glare_eval, claim sm4sh.stage.sun-glare) over the far background: its quad in clip space, added, without
// depth.
// True: drawn (the stage's palette must go up again).
static bool sm4sh_stage_glare_draw(Sm4shStageEntry *se, const MeshView *scene, f32 tick, f32 aspect)
{
    Mat43 pal;
    f32 rgb[3];
    const f32 k = 0.5F;
    if (!se->glare_gpu || !sm4sh_stage_glare_eval(se->sm, tick, scene->view_proj, aspect, &pal, rgb)) return false;
    for (int c = 0; c < 3; c++) rgb[c] *= k;
    static const u32 part = 0;
    MeshView v;
    memset(&v, 0, sizeof v);
    for (int i = 0; i < 4; i++) v.view_proj[i * 5] = 1.0F, v.view[i * 5] = 1.0F;
    v.tint[0] = rgb[0], v.tint[1] = rgb[1], v.tint[2] = rgb[2], v.tint[3] = 1.0F;
    v.no_depth = true;
    mesh_draw(se->glare_gpu, &part, 1, &pal, 1, &v);
    return true;
}

bool models_draw_world_sm4sh(Models *m, const World *w, const World *prev, f32 alpha, const char *sm4sh_stage_folder,
                             const MatchDesc *d, Vec2 cam_center, Vec2 cam_half, f32 unit_scale, u32 fb_w, u32 fb_h)
{
    (void)fb_w, (void)fb_h;
    stage_dim_set(w);
    if (!m || !w) return false;
#ifdef SM_HAVE_SM4SH
    MeshView v, far;
    match_view(&v, cam_center, cam_half, unit_scale);
    scene_camera(m, &v);
    sm4sh_light_view(&v);
    match_view_far(&far, cam_center, cam_half, unit_scale, 1.0e6F);
    sm4sh_light_view(&far);
    char key[64];
    snprintf(key, sizeof key, "sm4sh:%s", sm4sh_stage_folder ? sm4sh_stage_folder : "");
    bool lit = stage_preset(key, &v);
    bool drew = false;
    Sm4shStageEntry *se = sm4sh_stage_folder ? sm4sh_stage(m, sm4sh_stage_folder) : NULL;
    if (se) {
        // the animated folders on the stage clock (a palette slot per part), else at rest
        u32 npal = 1;
        const Mat43 *pal = se->sm ? sm4sh_stage_eval(se->sm, (f32)w->tick, &npal) : NULL;
        if (!pal) pal = &kIdentity, npal = 1;
        // The material animations and visibility tracks (the stage's model.mta files), on the same clock
        const u32 *parts = se->parts, *bgp = se->bg;
        u32 nparts = se->nparts, nbgp = se->nbg;
        if (se->sm && se->shown_parts) sm4sh_stage_mta_apply(se, (f32)w->tick, &parts, &nparts, &bgp, &nbgp);
        // The distance fog (the stage's draws only: the fighters' materials have none), on the light clock
        u8 fog0 = v.fog_type, fogf0 = far.fog_type;
        if (se->sm && sm4sh_stage_fog_apply(se, look_s4_tick((f32)w->tick))) v.fog_type = far.fog_type = MESH_FOG_S4;
        // the fighters' shadow from the key light (light set 0's first light), on the programs that read the map (RM_SHADOW_RECV)
        if (se->sm && se->sm->light && shadow_on(SM_GAME_SM4SH) && !fighters_only()) {
            MeshView lv = v;
            f32 svp[16], szn, szf;
            if (sm4sh_fighter_light(&lv, se->sm->light, look_s4_tick((f32)w->tick)) &&
                shadow_pass(m, w, prev, alpha, d, SM_GAME_SM4SH, lv.lights[0].pos, svp, &szn, &szf))
                shadow_view(&v, svp, szn, szf, false, sm4sh_shadow_floor());
        }
        // The far background first, in list order without depth (its own far plane), then the stage.
        bool glared = false;
        if (nbgp) {
            // with its own depth (its far plane): the scenery in front hides the sky's lower half, then the stage on a fresh depth
            // (PB-S4-BGDRAW); only the parts the stage's visibility tracks show this frame (PB-S4-BGMTA)
            gpuprof_section(GP_STAGE_BG);
            if (!sm4sh_stage_draw_sets(se, bgp, nbgp, pal, npal, &far, look_s4_tick((f32)w->tick), 2, true))
                stage_mesh_draw(se->gpu, bgp, nbgp, pal, npal, &far, 2, true, 0);
            glared = sm4sh_stage_glare_draw(se, &v, look_s4_tick((f32)w->tick), fb_w && fb_h ? (f32)fb_w / (f32)fb_h : 16.0F / 9.0F);
            mesh_clear_depth();
            m->stats.draws++;
        }
        gpuprof_section(GP_STAGE);
        if (!sm4sh_stage_draw_sets(se, parts, nparts, nbgp && !glared ? NULL : pal, npal, &v, look_s4_tick((f32)w->tick), 1, false))
            stage_mesh_draw(se->gpu, parts, nparts, nbgp && !glared ? NULL : pal, npal, &v, 1, false, 0);
        v.fog_type = fog0, far.fog_type = fogf0;
        m->stats.draws++;
        drew = true;
        if (MIIVERSE_OWN_POSTS && (!strcmp(sm4sh_stage_folder, "end/Miiverse") || !strcmp(sm4sh_stage_folder, "Miiverse"))) miiverse_draw(m, w, d, &v);
    }
    // the fighters under the stage's light animation (animation/light.bin; sm4sh_model.h): light set 0's lights, the
    // ambient and fresnel hemispheres (claim sm4sh.stage.light-bin), at the match's tick or the game look's time
    v.shadow = NULL;   // (the fighters take none)
    if (se && se->sm && se->sm->light && sm4sh_fighter_light(&v, se->sm->light, look_s4_tick((f32)w->tick))) lit = true;
    FighterScene fs = { v, SM_GAME_SM4SH, lit };
    draw_fighters_all(m, w, prev, alpha, d, &fs);
    if (se && se->sm && se->flare_gpu) sm4sh_stage_flare_draw(se, &v, fb_w && fb_h ? (f32)fb_w / (f32)fb_h : 16.0F / 9.0F);
    return drew;
#else
    (void)prev, (void)alpha, (void)sm4sh_stage_folder, (void)d, (void)cam_center, (void)cam_half, (void)unit_scale;
    return false;
#endif
}

bool models_draw_sm4sh_fighter_rect(Models *m, const char *fighter, s32 costume, f32 rot_y, f32 fade, s32 px, s32 py, s32 pw,
                                    s32 ph)
{
#ifdef SM_HAVE_SM4SH
    Sm4shFighterEntry *fe = m ? sm4sh_fighter(m, fighter, costume) : NULL;
    if (!fe || pw <= 0 || ph <= 0 || fe->m.nbones > 1024) return false;
    static RmMtx34 world[1024];
    f32 cs = cosf(rot_y), sn = sinf(rot_y);
    RmMtx34 turn;
    memset(&turn, 0, sizeof turn);
    turn.m[0][0] = cs, turn.m[0][2] = sn, turn.m[1][1] = 1.0F, turn.m[2][0] = -sn, turn.m[2][2] = cs;
    for (u32 b = 0; b < fe->m.nbones; b++) world[b] = mtx34_mul(&turn, &fe->m.bind[b]);
    f32 bot = fe->m.rest_min.y, top = fe->m.rest_max.y;
    f32 wide = (fe->m.rest_max.x - fe->m.rest_min.x) * (f32)ph / (f32)pw;
    if (top - bot < 1.0F) top = bot + 1.0F;
    f32 h = (top - bot > wide ? top - bot : wide) * 1.15F, cy = (top + bot) * 0.5F;
    MeshView v;
    memset(&v, 0, sizeof v);
    const f32 fovy = 30.0F;
    f32 dist = h * 0.5F / tanf(fovy * 0.5F * DEG) + h * 0.3F;
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, (f32)pw / (f32)ph, dist * 0.05F, dist * 4.0F);
    mesh_mat_lookat(view, (Vec3){ 0, cy + h * 0.08F, dist }, (Vec3){ 0, cy, 0 }, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    sm4sh_light_view(&v);
    preview_lift(MGAME_SM4SH, &v);
    v.tint[0] = v.tint[1] = v.tint[2] = fade;
    mesh_viewport(px, py, pw, ph, true);
    sm4sh_draw_posed(m, fe, world, -1, 0.0F, 0.0F, &v);
    return true;
#else
    (void)m, (void)fighter, (void)costume, (void)rot_y, (void)fade, (void)px, (void)py, (void)pw, (void)ph;
    return false;
#endif
}

bool models_draw_sm4sh_demo_rect(Models *m, const char *fighter, s32 costume, s32 demo, f32 t, f32 rot_y, f32 fade, s32 px, s32 py,
                                  s32 pw, s32 ph)
{
#ifdef SM_HAVE_SM4SH
    Sm4shFighterEntry *fe = m ? sm4sh_fighter(m, fighter, costume) : NULL;
    if (!fe || pw <= 0 || ph <= 0 || fe->m.nbones > 1024) return false;
    static RmMtx34 world[1024];   // (the motions came with the import: job_run)
    // A victory motion goes on into its wait loop; the losing one holds its last frame.
    s32 d = demo;
    f32 frame = t;
    if (d == SM4SH_DEMO_WIN1 && fe->demo.clip[SM4SH_DEMO_WIN1] && t > fe->demo.len[SM4SH_DEMO_WIN1] && fe->demo.clip[SM4SH_DEMO_WIN1_WAIT]) {
        d = SM4SH_DEMO_WIN1_WAIT;
        f32 len = fe->demo.len[d] > 1.0F ? fe->demo.len[d] : 1.0F;
        frame = t - fe->demo.len[SM4SH_DEMO_WIN1];
        frame -= len * (f32)(s32)(frame / len);
    } else if (d >= 0 && d < SM4SH_DEMO_COUNT && frame > fe->demo.len[d]) {
        frame = fe->demo.len[d];
    }
    if (!sm4sh_demo_pose(&fe->m, &fe->demo, d, frame, world))
        for (u32 b = 0; b < fe->m.nbones; b++) world[b] = fe->m.bind[b];   // no motion: the bind pose
    f32 cs = cosf(rot_y), sn = sinf(rot_y);
    RmMtx34 turn;
    memset(&turn, 0, sizeof turn);
    turn.m[0][0] = cs, turn.m[0][2] = sn, turn.m[1][1] = 1.0F, turn.m[2][0] = -sn, turn.m[2][2] = cs;
    for (u32 b = 0; b < fe->m.nbones; b++) world[b] = mtx34_mul(&turn, &world[b]);
    // Frame the rest bounds (the motion moves within them), as the other games' results scenes do.
    f32 bot = fe->m.rest_min.y, top = fe->m.rest_max.y;
    f32 wide = (fe->m.rest_max.x - fe->m.rest_min.x) * (f32)ph / (f32)pw;
    if (top - bot < 1.0F) top = bot + 1.0F;
    f32 h = (top - bot > wide ? top - bot : wide) * 1.2F, cy = (top + bot) * 0.5F;
    MeshView v;
    memset(&v, 0, sizeof v);
    const f32 fovy = 30.0F;
    f32 dist = h * 0.5F / tanf(fovy * 0.5F * DEG) + h * 0.3F;
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, (f32)pw / (f32)ph, dist * 0.05F, dist * 4.0F);
    mesh_mat_lookat(view, (Vec3){ 0, cy + h * 0.08F, dist }, (Vec3){ 0, cy, 0 }, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    sm4sh_light_view(&v);
    preview_lift(MGAME_SM4SH, &v);
    v.tint[0] = v.tint[1] = v.tint[2] = fade;
    mesh_viewport(px, py, pw, ph, true);
    const Clip *dc = d >= 0 && d < SM4SH_DEMO_COUNT ? fe->demo.clip[d] : NULL;
    sm4sh_draw_posed(m, fe, world, dc ? sm4sh_model_vis_anim(&fe->m, dc->name) : -1, frame, (f32)(m->clock_ms * 0.06), &v);
    return true;
#else
    (void)m, (void)fighter, (void)costume, (void)demo, (void)t, (void)rot_y, (void)fade, (void)px, (void)py, (void)pw, (void)ph;
    return false;
#endif
}

// A match view for fighters of another unit system than the stage's (research/crossgame.md §1.2): their
// world, in their own game's units, times k into the stage's.
static MeshView unit_view(const MeshView *v, f32 k)
{
    MeshView o = *v;
    if (k == 1.0F) return o;
    const f32 S[16] = { k, 0, 0, 0, 0, k, 0, 0, 0, 0, k, 0, 0, 0, 0, 1 };
    mesh_mat_mul(o.view_proj, v->view_proj, S);
    mesh_mat_mul(o.view, v->view, S);
    return o;
}

// The factor from game g's units to the stage's in this match (xgame.size included).
static f32 units_k(const World *w, GameId g)
{
    const MatchAssets *a = world_assets(w);
    if (!a->stage_game || g == a->stage_game) return 1.0F;
    return sm_game_scale(a, g, w->rules.xg_size) / sm_game_scale(a, a->stage_game, w->rules.xg_size);
}

static bool draw_stage_scene(Models *m, const FSession *s, s32 si, const World *prev, f32 alpha, Vec2 cam_center, Vec2 cam_half,
                             f32 unit_scale, u32 fb_w, u32 fb_h);
static bool draw_split(Models *m, const FSession *s, const World *prev, f32 alpha, Vec2 cam_center, Vec2 cam_half, u32 fb_w, u32 fb_h);

static bool draw_match(Models *m, const FSession *s, const World *prev, f32 alpha, Vec2 cam_center, Vec2 cam_half,
                       f32 unit_scale, u32 fb_w, u32 fb_h)
{
    if (!m || !s || s->st.phase != SESSION_MATCH) return false;
    m->s = s;   // (the content a costume resolves against: costume_ref)
    if (s->st.desc.split && s->sim.world.split.on) return draw_split(m, s, prev, alpha, cam_center, cam_half, fb_w, fb_h);
    return draw_stage_scene(m, s, s->st.desc.stage, prev, alpha, cam_center, cam_half, unit_scale, fb_w, fb_h);
}

// The scene of content stage `si` (its game's stage draw, which draws every game's fighters on it).
static const World *s_stage_world;   // models_kf_stage_screen: the stage is drawn from this World (a kept pose's) instead of the session's

static bool draw_stage_scene(Models *m, const FSession *s, s32 si, const World *prev, f32 alpha, Vec2 cam_center, Vec2 cam_half,
                             f32 unit_scale, u32 fb_w, u32 fb_h)
{
    const SessionContent *c = s->content;
    if (si < 0 || si >= c->nstages) return false;
    const World *w = s_stage_world ? s_stage_world : &s->sim.world;
    if (c->stages[si].game == MGAME_ULTIMATE || c->stages[si].game == MGAME_SM4SH || c->stages[si].game == MGAME_BRAWL) {
        bool drew = c->stages[si].game == MGAME_ULTIMATE
                        ? models_draw_world_ult(m, w, prev, alpha, match_ult_stage(c->stages[si].gkind), &s->st.desc, cam_center, cam_half,
                                                unit_scale, fb_w, fb_h)
                    : c->stages[si].game == MGAME_SM4SH
                        ? models_draw_world_sm4sh(m, w, prev, alpha, models_sm4sh_stage_folder(c, si), &s->st.desc, cam_center,
                                                  cam_half, unit_scale, fb_w, fb_h)
                        : models_draw_world_brawl(m, w, prev, alpha, models_brawl_stage_name(c, si), &s->st.desc, cam_center,
                                                  cam_half, unit_scale, fb_w, fb_h);
        return drew;
    }
    if (c->stages[si].game == MGAME_MELEE) {
        s32 mi = models_melee_stage_index(c, si);
        return models_draw_world(m, w, prev, alpha, mi, &s->st.desc, cam_center, cam_half, unit_scale, fb_w, fb_h);
    }
    if (c->stages[si].game != MGAME_SSB64) return false;
    return models_draw_world_ssb64(m, w, prev, alpha, c->stages[si].gkind, &s->st.desc, cam_center, cam_half, unit_scale, fb_w,
                                   fb_h);
}

bool models_draw_world_ssb64(Models *m, const World *w, const World *prev, f32 alpha, s32 gkind, const MatchDesc *d,
                             Vec2 cam_center, Vec2 cam_half, f32 unit_scale, u32 fb_w, u32 fb_h)
{
    if (!m || !w) return false;
    stage_dim_set(w);
    StageEntry *se = stage(m, gkind);
    if (!se) return false;
    // the layers animated on the stage clock (ssb64_stage_eval), the fighters lit from the stage's light angles
    const SSB64StageFrame *sf = ssb64_stage_eval(&se->sm, w->tick);
    if (!sf) return false;
    MeshView v;
    match_view(&v, cam_center, cam_half, unit_scale);
    scene_camera(m, &v);
    light_view(&v, se->sm.light_angle[0], se->sm.light_angle[1]);

    gpuprof_section(GP_STAGE_BG);
    if (split_bg_visible())
        wallpaper_draw(se->wallpaper, gkind == SSB64_GR_YOSTER || gkind == SSB64_GR_YOSTER_SMALL ? WALLPAPER_STATIC
                                      : gkind == SSB64_GR_SECTOR                                  ? WALLPAPER_SECTOR
                                                                                                  : WALLPAPER_COMMON,
                       fb_w, fb_h);
    // ref: src/gr/grdisplay.c dGRDisplayDescs: layer 0 without the Z-buffer, layer 1 with it, then the shadows
    // (DL link 7) and the fighters (DL link 9), then layers 2 and 3 without it.
    // Dream Land's fence (layer 2) goes first and writes depth: layer 0's trunks paint over it, the fighters stay in front
    const bool fence_first = gkind == SSB64_GR_PUPUPU;
    if (fence_first && sf->nparts[2]) {
        v.no_depth = false;
        stage_mesh_draw(se->gpu, sf->parts[2], sf->nparts[2], sf->pal, sf->npal, &v, 2, false, 0);
        m->stats.draws++;
    }
    for (int L = 0; L < 2; L++) {
        if (!sf->nparts[L]) continue;
        gpuprof_section(L == 1 ? GP_STAGE : GP_STAGE_BG);
        v.no_depth = L != 1 && gkind != SSB64_GR_HYRULE && gkind != SSB64_GR_METAL && gkind != SSB64_GR_JUNGLE && gkind != SSB64_GR_YAMABUKI;
        stage_mesh_draw(se->gpu, sf->parts[L], sf->nparts[L], sf->pal, sf->npal, &v, L, L == 0, 0);
        m->stats.draws++;
    }
    v.no_depth = false;
    FighterScene fs = { v, SM_GAME_SSB64, false };
    memcpy(m->ssb64_fog, se->sm.fog, sizeof m->ssb64_fog);
    // the shadows: DL link 7 (ref: src/ft/ftshadow.c ftShadowMakeShadow's gcAddGObjDisplay; 13 is their GObj link, not the
    // DL link), so after layer 1 (link 6) and before the fighters (link 9), which cover them; no depth test or write
    if (!fighters_only() && !(s_split.on && s_split.pass == 1) && shadow_on(SM_GAME_SSB64)) {
        const GpSection gs = gpuprof_section(GP_SHADOWS);
        ssb64_shadows_draw(m, w, prev, alpha, &fs.view);
        gpuprof_section(gs);
    }
    draw_fighters_all(m, w, prev, alpha, d, &fs);
    // the map objects of DL link 12 (Zebes' acid), Z-tested
    if (sf->nparts[SSB64_STAGE_LINK12]) {
        gpuprof_section(GP_STAGE_FG);
        v.no_depth = false;
        stage_mesh_draw(se->gpu, sf->parts[SSB64_STAGE_LINK12], sf->nparts[SSB64_STAGE_LINK12], sf->pal, sf->npal, &v, 1, false, 0);
        m->stats.draws++;
    }
    for (int L = 2; L < SSB64_STAGE_LAYERS; L++) {
        if (!sf->nparts[L] || (L == 2 && fence_first)) continue;
        gpuprof_section(GP_STAGE_FG);
        v.no_depth = (!(gkind == SSB64_GR_HYRULE && L == 3) && gkind != SSB64_GR_METAL && gkind != SSB64_GR_JUNGLE && gkind != SSB64_GR_YAMABUKI) && gkind != SSB64_GR_YOSTER && gkind != SSB64_GR_YOSTER_SMALL;   // Hyrule's front pieces cover only what is behind them
        stage_mesh_draw(se->gpu, sf->parts[L], sf->nparts[L], sf->pal, sf->npal, &v, L, false, 0);
        m->stats.draws++;
    }
    return true;
}

// --- menus: images and model scenes ---------------------------------------------------------------

// A frustum for a window of the game's 320x240 screen, as the menus' cameras see it: the viewport
// (10,10)-(310,230) with fovy 30 and aspect 4/3 (ref: src/sys/objman.c dGCPerspDefault, the menus'
// syRdpSetViewport). px/py are game-screen pixels.
static void game_window_frustum(f32 *proj, f32 px0, f32 px1, f32 py0, f32 py1, f32 znear, f32 zfar)
{
    f32 t = znear * tanf(15.0F * DEG), rr = t * 4.0F / 3.0F;
    mesh_mat_frustum(proj, (px0 - 160.0F) / 150.0F * rr, (px1 - 160.0F) / 150.0F * rr, (120.0F - py1) / 110.0F * t,
                     (120.0F - py0) / 110.0F * t, znear, zfar);
}

// The UI rect of a command in framebuffer pixels (origin bottom-left).
static void cmd_pixels(const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h, s32 *x, s32 *y, s32 *w, s32 *h)
{
    f32 cx0 = c->x * xform[0] + xform[2], cx1 = (c->x + c->w) * xform[0] + xform[2];
    f32 cy0 = (c->y + c->h) * xform[1] + xform[3], cy1 = c->y * xform[1] + xform[3];
    f32 px0 = (cx0 + 1.0F) * 0.5F * (f32)fb_w, px1 = (cx1 + 1.0F) * 0.5F * (f32)fb_w;
    f32 py0 = (cy0 + 1.0F) * 0.5F * (f32)fb_h, py1 = (cy1 + 1.0F) * 0.5F * (f32)fb_h;
    *x = (s32)floorf(px0);
    *y = (s32)floorf(py0);
    *w = (s32)ceilf(px1) - *x;
    *h = (s32)ceilf(py1) - *y;
}

// The character select's turntable, every game's panel (ref: src/mn/mnplayers/mnplayersvs.c):
// `dt` frames since the last draw. cs->time counts frames into the current motion: the wait loop,
// or once posed, the selected pose.
static void css_turntable(CssSlot *cs, s32 game, s32 kind, s32 costume, bool selected, f32 dt)
{
    if (!cs->live || cs->game != game || cs->kind != kind || cs->costume != costume) {
        // A new fighter keeps the old one's rotation (ref: mnPlayersVSMakeFighter), in its wait motion.
        if (!cs->live) cs->rot = 0.0F;
        cs->live = true;
        cs->game = game;
        cs->kind = kind;
        cs->costume = costume;
        cs->posed = false;
        cs->time = 0.0F;
        dt = 0.0F;
    }
    if (selected != cs->selected) {
        // Picked or unpicked: the wait motion again (ref: mnPlayersVSUpdateFighter, which remakes the
        // fighter keeping its rotation, is_status_selected cleared).
        cs->selected = selected;
        cs->posed = false;
        cs->time = 0.0F;
    }
    // SSB64's turntable (bakeseq.h css_spin_step, ref: mnPlayersVSFighterProcUpdate); the selected pose from the
    // moment it faces front
    bool was = cs->posed;
    css_spin_step(&cs->rot, &cs->posed, cs->selected, dt);
    if (cs->posed && !was) cs->time = 0.0F;
    cs->time += dt;
}

// SSB64's panel: on the session's ticks, its selected pose the game's (mnPlayersVSGetStatusSelected).
static void css_update(Models *m, CssSlot *cs, s32 kind, s32 costume, bool selected)
{
    u64 dt64 = m->tick >= cs->last_tick ? m->tick - cs->last_tick : 0;
    f32 dt = (f32)(dt64 > 8 ? 8 : dt64);
    cs->last_tick = m->tick;
    css_turntable(cs, MGAME_SSB64, kind, costume, selected, dt);
    cs->demo = cs->posed ? ssb64_css_selected_demo(kind) : SSB64_DEMO_WAIT;
}

// The SSB64 wait pose's extent from its vertices (before the CPU copy of the model goes): what the profile select frames (profile_framing).
static void ssb64_measure(FighterEntry *e)
{
    Mat43 world[SSB64_JOINTS], pal[SSB64_PALETTE];
    SSB64Tree tree;
    ssb64_demo_pose(&e->m, SSB64_DEMO_WAIT, 0.0F, (Vec3){ 0, 0, 0 }, (Vec3){ 0, 0, 0 }, ssb64_demo_scale(e->kind), world, &tree);
    SSB64PartState ps;
    ssb64_parts_default(&e->m, &ps);
    u32 parts[SSB64_JOINTS];
    const u32 n = fighter_parts(e, &tree, &ps, parts);
    palette(world, &tree, pal);
    Framing fr;
    framing_init(&fr);
    framing_add(&fr, &e->m.rm, parts, n, pal, SSB64_PALETTE);
    e->fr.ybot = fr.ybot, e->fr.ytop = fr.ytop, e->fr.radius = fr.radius, e->fr.ok = fr.ok;
}

static void draw_fighter_at(Models *m, FighterEntry *fe, s32 demo, f32 time, Vec3 pos, f32 rot_y, f32 scale, const MeshView *v)
{
    Mat43 world[SSB64_JOINTS], pal[SSB64_PALETTE];
    SSB64Tree tree;
    ssb64_demo_pose(&fe->m, demo, time, pos, (Vec3){ 0.0F, rot_y, 0.0F }, scale, world, &tree);
    SSB64PartState ps;
    ssb64_parts_demo_at(&fe->m, demo, time, &ps);   // (the demo motion's script: the eyes, the hands)
    u32 parts[SSB64_JOINTS];
    u32 n = fighter_parts(fe, &tree, &ps, parts);
    palette(world, &tree, pal);
    fskin_recolor(m, &fe->sk);
    mesh_draw(fe->gpu, parts, n, pal, SSB64_PALETTE, v);
    m->stats.draws++;
}

// A Melee demo pose at `t` ticks: the victory motion then its wait loop, or the clapping motion.
static void melee_demo_at(const MeleeFighterModel *fm, s32 demo, f32 t, s32 *out_demo, f32 *out_t)
{
    s32 wait = demo == MELEE_DEMO_WIN1 ? MELEE_DEMO_WIN1_WAIT : demo == MELEE_DEMO_WIN2 ? MELEE_DEMO_WIN2_WAIT
               : demo == MELEE_DEMO_WIN3 ? MELEE_DEMO_WIN3_WAIT : demo == MELEE_DEMO_SELECTED ? MELEE_DEMO_SELECTED_WAIT : -1;
    f32 len = melee_demo_length(fm, demo);
    if (wait >= 0 && len > 0.0F && t >= len && melee_demo_length(fm, wait) > 0.0F) {
        *out_demo = wait;
        *out_t = t - len;
    } else {
        *out_demo = demo;
        *out_t = t;
    }
}

bool models_draw_melee_fighter_rect(Models *m, s32 kind, s32 costume, s32 demo, f32 t, f32 rot_y, f32 fade, s32 px, s32 py, s32 pw,
                                    s32 ph)
{
    MeleeFighterEntry *fe = melee_fighter(m, kind, costume);
    if (!fe || pw <= 0 || ph <= 0) return false;
    // Frame the fighter's rest bounds (the demo pose moves within them): centred in the rect with
    // a margin, the eye in front, level with the middle.
    static RmMtx34 world[SM_MAX_BONES];
    f32 s = fe->m.model_scale;
    f32 bot = fe->m.rest_min.y * s, top = fe->m.rest_max.y * s;
    f32 wide = (fe->m.rest_max.x - fe->m.rest_min.x) * s * (f32)ph / (f32)pw;
    if (top - bot < 1.0F) top = bot + 1.0F;
    f32 h = (top - bot > wide ? top - bot : wide) * 1.2F, cy = (top + bot) * 0.5F;
    s32 d;
    f32 dt;
    melee_demo_at(&fe->m, demo, t, &d, &dt);
    melee_demo_pose(&fe->m, d, dt, (Vec3){ 0, 0, 0 }, rot_y, 1.0F, world);
    MeshView v;
    memset(&v, 0, sizeof v);
    const f32 fovy = 30.0F;
    f32 dist = h * 0.5F / tanf(fovy * 0.5F * DEG) + h * 0.3F;
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, (f32)pw / (f32)ph, 1.0F, dist * 4.0F);
    mesh_mat_lookat(view, (Vec3){ 0, cy + h * 0.08F, dist }, (Vec3){ 0, cy, 0 }, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    melee_light_view(&v);
    preview_lift(MGAME_MELEE, &v);
    v.tint[0] = v.tint[1] = v.tint[2] = fade;
    MeleePartState ps;
    melee_parts_default(&fe->m, &ps);
    mesh_viewport(px, py, pw, ph, true);
    melee_draw_posed(m, fe, world, &ps, &v);
    return true;
}

// A Brawl demo pose at `t` ticks: a victory motion then its wait loop.
static void brawl_demo_at(const BrawlFighterModel *fm, s32 demo, f32 t, s32 *out_demo, f32 *out_t)
{
    s32 wait = demo == BRAWL_DEMO_WIN1 ? BRAWL_DEMO_WIN1_WAIT : demo == BRAWL_DEMO_WIN2 ? BRAWL_DEMO_WIN2_WAIT
               : demo == BRAWL_DEMO_WIN3 ? BRAWL_DEMO_WIN3_WAIT : -1;
    f32 len = brawl_demo_length(fm, demo);
    if (wait >= 0 && len > 0.0F && t >= len && brawl_demo_length(fm, wait) > 0.0F) {
        *out_demo = wait;
        *out_t = t - len;
    } else {
        *out_demo = demo;
        *out_t = t;
    }
}

bool models_draw_brawl_fighter_rect(Models *m, s32 kind, s32 costume, s32 demo, f32 t, f32 rot_y, f32 fade, s32 px, s32 py, s32 pw,
                                    s32 ph)
{
    BrawlFighterEntry *fe = brawl_fighter(m, kind, costume);
    if (!fe || pw <= 0 || ph <= 0 || fe->m.mdl.nbones > SM_MAX_BONES) return false;
    // Frame the rest bounds (the demo pose moves within them), as the Melee results do.
    static RmMtx34 world[SM_MAX_BONES];
    f32 bot = fe->m.rest_min.y, top = fe->m.rest_max.y;
    f32 wide = (fe->m.rest_max.x - fe->m.rest_min.x) * (f32)ph / (f32)pw;
    if (top - bot < 1.0F) top = bot + 1.0F;
    f32 h = (top - bot > wide ? top - bot : wide) * 1.2F, cy = (top + bot) * 0.5F;
    s32 d;
    f32 dt;
    brawl_demo_at(&fe->m, demo, t, &d, &dt);
    const char *anim = NULL;
    f32 frame = 0.0F;
    s32 sub = -1;
    brawl_demo_pose(&fe->m, d, dt, (Vec3){ 0, 0, 0 }, rot_y, 1.0F, world, &sub, &anim, &frame);
    MeshView v;
    memset(&v, 0, sizeof v);
    const f32 fovy = 30.0F;
    f32 dist = h * 0.5F / tanf(fovy * 0.5F * DEG) + h * 0.3F;
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, (f32)pw / (f32)ph, dist * 0.05F, dist * 4.0F);
    mesh_mat_lookat(view, (Vec3){ 0, cy + h * 0.08F, dist }, (Vec3){ 0, cy, 0 }, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    brawl_light_view(&v);
    preview_lift(MGAME_BRAWL, &v);
    v.tint[0] = v.tint[1] = v.tint[2] = fade;
    mesh_viewport(px, py, pw, ph, true);
    brawl_draw_posed(m, fe, world, sub, anim, frame, &v, 0, NULL, 0);
    return true;
}

bool models_draw_ult_fighter_rect(Models *m, const char *name, s32 costume, const char *motion, f32 t, f32 rot_y, f32 fade, s32 px,
                                  s32 py, s32 pw, s32 ph)
{
    UltFighterEntry *fe = name ? ult_fighter(m, name, costume) : NULL;
    if (!fe || pw <= 0 || ph <= 0 || fe->m.m.nbones > 1024) return false;
    // Frame the rest bounds (a demo pose moves within them), as the other games' demo scenes do.
    static RmMtx34 world[1024];
    Vec3 bmin, bmax;
    ult_fighter_model_bounds(&fe->m, &bmin, &bmax);
    f32 bot = bmin.y, top = bmax.y;
    f32 wide = (bmax.x - bmin.x) * (f32)ph / (f32)pw;
    if (top - bot < 1.0F) top = bot + 1.0F;
    f32 h = (top - bot > wide ? top - bot : wide) * 1.15F, cy = (top + bot) * 0.5F;
    s32 mi = motion ? ult_fighter_model_motion(&fe->m, motion) : fe->m.wait_motion;
    if (!ult_motion_usable(m, fe, mi)) return false;
    f32 len = mi >= 0 ? ult_fighter_motion_length(&fe->m, mi) : 0.0F;
    f32 frame = len > 0.0F && t > len ? t - len * (f32)(s32)(t / (len + 1.0F)) : t;
    if (frame > len) frame = len;
    ult_fighter_demo_pose(&fe->m, mi, frame, rot_y, world);
    MeshView v;
    memset(&v, 0, sizeof v);
    const f32 fovy = 30.0F;
    f32 dist = h * 0.5F / tanf(fovy * 0.5F * DEG) + h * 0.3F;
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, (f32)pw / (f32)ph, dist * 0.05F, dist * 4.0F);
    mesh_mat_lookat(view, (Vec3){ 0, cy + h * 0.08F, dist }, (Vec3){ 0, cy, 0 }, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    ult_light_view(&v);
    preview_lift(MGAME_ULTIMATE, &v);
    v.tint[0] = v.tint[1] = v.tint[2] = fade;
    mesh_viewport(px, py, pw, ph, true);
    ult_draw_posed(m, fe, world, mi, frame, 0.0F, &v);
    return true;
}

// --- the Brawl, Smash 4 and Ultimate character select panels -----------------------------------------
// FRONTEND §3.6 "Character select": the live model of the panel's costume on SSB64's turntable
// (css_turntable: turning while hovered, the spin to the front once picked), in its wait loop; once
// picked and facing front, its up taunt (the game's own, facing right: Brawl's subaction 0x1BC,
// Smash 4's AppealHiR, Ultimate's appeal_hi_r; the body only, without its effects or articles), then
// back into the wait loop, blended over CSS_BLEND frames. Framed on its wait pose's extent (Framing),
// lit as that game's match renderer lights it. Until the model is ready the panel's art shows (the
// placeholder under the command); then the command's backdrop (arg[1]) fades in over the art in
// CSS_FADE frames, under the model.
#define CSS_BLEND 10.0F
#define CSS_FADE 8.0F
#define CSS_COSTUME_FRAMES 30   // a costume cycled to within this many frames imports first
#define CSS_DWELL_FRAMES 20     // a fighter hovered this long gets its other costumes prefetched
#define CSS_HO_HOLD 6.0F        // a baked still's take-over: frames its pose and camera are held, then blended out over
#define CSS_HO_BLEND 24.0F

static void *css_lookup(Models *m, s32 game, s32 kind, s32 costume, Framing *fr)
{
    switch (game) {
    case MGAME_BRAWL: {
        BrawlFighterEntry *e = brawl_fighter(m, kind, costume);
        if (e && fr) {
            *fr = e->fr;
            if (!fr->ok) *fr = (Framing){ e->m.rest_min.y, e->m.rest_max.y, fabsf(e->m.rest_max.x) > fabsf(e->m.rest_min.x) ? fabsf(e->m.rest_max.x) : fabsf(e->m.rest_min.x), true };
        }
        return e;
    }
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        CostumeRef cr;
        Sm4shFighterEntry *e = costume_ref(m, game, kind, costume, &cr) ? sm4sh_fighter_at(m, cr.name, cr.slot) : NULL;
        if (e && fr) {
            *fr = e->fr;
            if (!fr->ok) *fr = (Framing){ e->m.rest_min.y, e->m.rest_max.y, fabsf(e->m.rest_max.x) > fabsf(e->m.rest_min.x) ? fabsf(e->m.rest_max.x) : fabsf(e->m.rest_min.x), true };
        }
        return e;
    }
#endif
    case MGAME_ULTIMATE: {
        CostumeRef cr;
        UltFighterEntry *e = costume_ref(m, game, kind, costume, &cr) ? ult_fighter_at(m, cr.name, cr.slot) : NULL;
        if (e && fr) {
            *fr = e->fr;
            if (!fr->ok) {
                Vec3 mn, mx;
                ult_fighter_model_bounds(&e->m, &mn, &mx);
                *fr = (Framing){ mn.y, mx.y, fabsf(mx.x) > fabsf(mn.x) ? fabsf(mx.x) : fabsf(mn.x), true };
            }
        }
        return e;
    }
    default: return NULL;
    }
}

// The pose of a panel fighter: motion `taunt` (else the wait loop) `t` frames in, turned by rot_y.
// world[] gets the bones; *vis_* what the visibility of the parts follows.
typedef struct CssPose { s32 sub; const char *anim; f32 frame; s32 motion; } CssPose;

static f32 wrap_frames(f32 t, f32 len) { return len > 1.0F ? t - len * floorf(t / len) : 0.0F; }

static void turn_world(RmMtx34 *world, u32 n, f32 rot_y)
{
    f32 cs = cosf(rot_y), sn = sinf(rot_y);
    RmMtx34 turn;
    memset(&turn, 0, sizeof turn);
    turn.m[0][0] = cs, turn.m[0][2] = sn, turn.m[1][1] = 1.0F, turn.m[2][0] = -sn, turn.m[2][2] = cs;
    for (u32 b = 0; b < n; b++) world[b] = mtx34_mul(&turn, &world[b]);
}

// Pose `which` (0 wait, 1 taunt) at t. Returns the taunt's length when which == 1 (0: it has none).
static f32 css_pose(Models *m, s32 game, void *ent, s32 which, f32 t, f32 rot_y, RmMtx34 *world, CssPose *p)
{
    (void)m;
    memset(p, 0, sizeof *p);
    p->sub = -1, p->motion = -1;
    switch (game) {
    case MGAME_BRAWL: {
        BrawlFighterEntry *e = ent;
        s32 d = BRAWL_DEMO_WAIT;
        f32 len = 0.0F;
        if (which == 1 && e->taunt >= 0 && (len = brawl_demo_length(&e->m, BRAWL_DEMO_APPEAL_HI + e->taunt)) > 0.0F)
            d = BRAWL_DEMO_APPEAL_HI + e->taunt;
        if (d == BRAWL_DEMO_WAIT) t = wrap_frames(t, brawl_demo_length(&e->m, d) + 1.0F);
        brawl_demo_pose(&e->m, d, t, (Vec3){ 0, 0, 0 }, rot_y, 1.0F, world, &p->sub, &p->anim, &p->frame);
        return len;
    }
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        Sm4shFighterEntry *e = ent;
        s32 d = SM4SH_DEMO_WAIT;
        f32 len = 0.0F;
        if (which == 1 && e->taunt >= 0 && e->demo.clip[SM4SH_DEMO_APPEAL_HI + e->taunt] &&
            (len = e->demo.len[SM4SH_DEMO_APPEAL_HI + e->taunt]) > 0.0F)
            d = SM4SH_DEMO_APPEAL_HI + e->taunt;
        if (d == SM4SH_DEMO_WAIT) t = wrap_frames(t, e->demo.len[d] + 1.0F);
        else if (t > len) t = len;
        if (!sm4sh_demo_pose(&e->m, &e->demo, d, t, world))
            for (u32 b = 0; b < e->m.nbones; b++) world[b] = e->m.bind[b];
        turn_world(world, e->m.nbones, rot_y);
        p->motion = e->demo.clip[d] ? sm4sh_model_vis_anim(&e->m, e->demo.clip[d]->name) : -1, p->frame = t;   // its visibility row
        return len;
    }
#endif
    case MGAME_ULTIMATE: {
        UltFighterEntry *e = ent;
        s32 mi = e->m.wait_motion;
        f32 len = 0.0F;
        if (which == 1 && e->taunt >= 0) { // kUltMenuMotions' taunts: up, side, down
            s32 ti = ult_fighter_model_motion(&e->m, kUltMenuMotions[1 + e->taunt]);
            if (ti >= 0 && ult_fighter_motion_ready(&e->m, ti) && (len = ult_fighter_motion_length(&e->m, ti)) > 0.0F) mi = ti;
        }
        if (mi >= 0 && !ult_fighter_motion_ready(&e->m, mi)) mi = -1;   // (never: the import warmed it)
        if (mi == e->m.wait_motion && mi >= 0) t = wrap_frames(t, ult_fighter_motion_length(&e->m, mi) + 1.0F);
        else if (t > len) t = len;
        ult_fighter_demo_pose(&e->m, mi, t, rot_y, world);
        p->motion = mi, p->frame = t;
        return len;
    }
    default: return 0.0F;
    }
}

static u32 css_nbones(s32 game, void *ent)
{
    switch (game) {
    case MGAME_BRAWL: return ((BrawlFighterEntry *)ent)->m.mdl.nbones;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: return ((Sm4shFighterEntry *)ent)->m.nbones;
#endif
    case MGAME_ULTIMATE: return ((UltFighterEntry *)ent)->m.m.nbones;
    default: return 0;
    }
}

// The clip rect (x0, y0, x1, y1) of a UI command.
static void cmd_clip(const UiCmd *c, const f32 xform[4], f32 clip[4])
{
    clip[0] = c->x * xform[0] + xform[2], clip[2] = (c->x + c->w) * xform[0] + xform[2];
    clip[1] = c->y * xform[1] + xform[3], clip[3] = (c->y + c->h) * xform[1] + xform[3];
}

static void css_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    s32 game = c->id == UI_MODEL_BRAWL_CSS_FIGHTER ? MGAME_BRAWL : c->id == UI_MODEL_SM4SH_CSS_FIGHTER ? MGAME_SM4SH : MGAME_ULTIMATE;
    s32 kind = (s32)(c->arg[0] & 0xFFFF), costume = (s32)((c->arg[0] >> 8) & 0xFF), port = (s32)((c->arg[0] >> 16) & 0xFF);
    kind &= 0xFF;
    bool selected = ((c->arg[0] >> 24) & UI_MODELF_SELECTED) != 0;
    if (port >= MODELS_CSS_SLOTS) return;
    CssSlot *cs = &m->css[port];
    // What this panel wants: its costume first (a costume just cycled to above a hover), then, once
    // the cursor has rested on the fighter for CSS_DWELL_FRAMES, its other costumes, which the importer
    // runs when nothing else is waiting (a job can't be interrupted: a cursor sweeping the grid
    // shouldn't leave the importer busy with costumes nobody will see).
    if (cs->req_game != game || cs->req_kind != kind || !cs->req_since) cs->req_game = game, cs->req_kind = kind, cs->req_since = m->frame;
    if (cs->live && cs->game == game && cs->kind == kind && cs->costume != costume) cs->costume_frame = m->frame;
    s32 prio = m->frame - cs->costume_frame < CSS_COSTUME_FRAMES ? IQ_PRIO_COSTUME : IQ_PRIO_HOVER;
    s32 saved = m->prio;
    m->prio = prio;
    Framing fr;
    void *e = css_lookup(m, game, kind, costume, &fr);
    if (m->prefetch && m->frame - cs->req_since >= CSS_DWELL_FRAMES) {
        m->prio = IQ_PRIO_COSTUMES;
        const SessionContent *sc = m->s ? m->s->content : NULL;
        s32 re = sc ? session_roster_find(sc, game, kind) : -1;
        s32 nc = re >= 0 ? sc->roster[re].ncostumes : CSS_COSTUMES;
        for (s32 k = 0; k < nc && k < CSS_PREFETCH_COSTUMES; k++)
            if (k != costume) css_lookup(m, game, kind, k, NULL);
    }
    m->prio = saved;
    if (!e) {
        // The art shows; the turntable remembers which fighter it had, so a costume change keeps turning.
        if (cs->live && (cs->game != game || cs->kind != kind)) cs->shown = 0.0F;
        return;
    }
    s32 px, py, pw, ph;
    cmd_pixels(c, xform, fb_w, fb_h, &px, &py, &pw, &ph);
    if (pw <= 0 || ph <= 0) return;
    u32 nb = css_nbones(game, e);
    if (!nb || nb > 1024) return;
    // The render clock, in 60 Hz frames since this panel last drew (at most 8: a panel that was
    // hidden resumes rather than jumps).
    f32 dt = cs->last_ms > 0.0 ? (f32)((m->clock_ms - cs->last_ms) * 0.06) : 0.0F;
    if (dt < 0.0F) dt = 0.0F;
    if (dt > 8.0F) dt = 8.0F;
    cs->last_ms = m->clock_ms;
    bool fresh = !cs->live || cs->game != game || cs->kind != kind;
    css_turntable(cs, game, kind, costume, selected, dt);
    if (fresh) cs->shown = 0.0F;
    cs->shown += dt > 0.0F ? dt : 1.0F;
    // Taking over from a baked still (models_css_handoff): the still's pose and camera held a moment, then blended
    // into the panel's own over CSS_HO_BLEND frames; the turntable waits until then.
    bool ho = ((c->arg[0] >> 24) & UI_MODELF_HANDOFF) && cs->ho_on && cs->ho_game == game && cs->ho_kind == kind && cs->ho_costume == costume;
    f32 ha = 1.0F;
    if (ho) {
        if (!cs->ho_world) {
            char err[160];
            ModelsBake *bk = models_bake_begin(m, game, kind, costume, &cs->ho_pose, err, sizeof err);
            if (bk && bk->world && bk->nworld) {
                cs->ho_nworld = bk->nworld < nb ? bk->nworld : nb;
                cs->ho_world = malloc(sizeof *cs->ho_world * cs->ho_nworld);
                memcpy(cs->ho_world, bk->world, sizeof *cs->ho_world * cs->ho_nworld);
                cs->ho_motion = bk->motion, cs->ho_mframe = bk->mframe;
            }
            models_bake_end(bk);
            cs->ho_t = 0.0F;
        }
        cs->ho_t += dt;
        f32 u = cs->ho_fixed >= 0.0F ? cs->ho_fixed : (cs->ho_t - CSS_HO_HOLD) / CSS_HO_BLEND;
        u = u < 0.0F ? 0.0F : u > 1.0F ? 1.0F : u;
        ha = u * u * (3.0F - 2.0F * u);
        if (!cs->ho_world) ha = 1.0F;
        if (ha < 1.0F) cs->rot = 0.0F;   // (the still faces front: the turntable starts once it's blended)
    }

    static RmMtx34 world[1024], wait_w[1024];
    CssPose pose;
    f32 rot = cs->rot * DEG;
    if (!cs->posed) {
        css_pose(m, game, e, 0, cs->time, rot, world, &pose);
    } else {
        CssPose tp;
        f32 tl = css_pose(m, game, e, 1, cs->time, rot, world, &tp);
        pose = tp;
        if (tl <= 0.0F || cs->time > tl) {
            // The taunt is over: back into the wait loop, blended from the taunt's last pose.
            f32 w = tl > 0.0F ? cs->time - tl : cs->time;
            css_pose(m, game, e, 0, w, rot, wait_w, &pose);
            f32 a = tl > 0.0F && w < CSS_BLEND ? w / CSS_BLEND : 1.0F;
            for (u32 b = 0; b < nb; b++)
                for (int r = 0; r < 3; r++)
                    for (int k = 0; k < 4; k++) world[b].m[r][k] += (wait_w[b].m[r][k] - world[b].m[r][k]) * a;
        }
    }

    // Framing: the wait pose's height span and turning radius fill the panel (FRAME_MARGIN of it),
    // the eye level with its middle, far enough back that the nearest point of its turning circle fits.
    f32 aspect = (f32)pw / (f32)ph, fovy = 24.0F, tn = tanf(fovy * 0.5F * DEG);
    f32 half = framing_half(&fr, aspect);
    if (half < 1e-3F) half = 1.0F;
    f32 cy = (fr.ytop + fr.ybot) * 0.5F;
    f32 dist = half / tn + fr.radius;
    MeshView v;
    memset(&v, 0, sizeof v);
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, aspect, dist * 0.02F, dist * 4.0F);
    mesh_mat_lookat(view, (Vec3){ 0, cy, dist }, (Vec3){ 0, cy, 0 }, (Vec3){ 0, 1, 0 });
    f32 blink = (f32)(m->clock_ms * 0.06);
    if (ho && ha < 1.0F) {   // the still's bones, camera (its projection fitted to this rect's aspect) and face, blended out
        for (u32 bi = 0; bi < cs->ho_nworld; bi++)
            for (int r = 0; r < 3; r++)
                for (int k = 0; k < 4; k++) world[bi].m[r][k] = cs->ho_world[bi].m[r][k] + (world[bi].m[r][k] - cs->ho_world[bi].m[r][k]) * ha;
        f32 hp[16];
        memcpy(hp, cs->ho_proj, sizeof hp);
        hp[0] = hp[5] / aspect;
        for (int i = 0; i < 16; i++) view[i] = cs->ho_view[i] + (view[i] - cs->ho_view[i]) * ha, proj[i] = hp[i] + (proj[i] - hp[i]) * ha;
        mesh_mat_mul(v.view_proj, proj, view);
        memcpy(v.view, view, sizeof view);
        if (ha < 0.5F && game == MGAME_ULTIMATE) pose.motion = cs->ho_motion, pose.frame = cs->ho_mframe, blink = 0.0F;
        if (ha < 0.5F && game == MGAME_SM4SH) pose.motion = cs->ho_motion, pose.frame = cs->ho_mframe, blink = 0.0F;
    }

    // The backdrop over the art, fading in (not over a still's take-over: the still is the art).
    f32 clip[4], uv[4] = { 0, 0, 1, 1 };
    cmd_clip(c, xform, clip);
    u32 b = c->arg[1] ? c->arg[1] : 0xFF000000u;
    f32 fade = cs->shown / CSS_FADE;
    if (fade > 1.0F) fade = 1.0F;
    const f32 bt[4] = { (f32)(b & 0xFF) / 255.0F, (f32)((b >> 8) & 0xFF) / 255.0F, (f32)((b >> 16) & 0xFF) / 255.0F, fade };
    if (!ho) mesh_image_draw(m->white, clip, uv, bt);

    mesh_viewport(px, py, pw, ph, true);
    switch (game) {
    case MGAME_BRAWL:
        brawl_light_view(&v);
        brawl_draw_posed(m, e, world, pose.sub, pose.anim, pose.frame, &v, 0, NULL, 0);
        break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH:
        sm4sh_light_view(&v);
        sm4sh_draw_posed(m, e, world, pose.motion, pose.frame, blink, &v);
        break;
#endif
    case MGAME_ULTIMATE:
        ult_light_view(&v);
        ult_draw_posed(m, e, world, pose.motion, pose.frame, blink, &v);
        break;
    default: break;
    }
    mesh_viewport_reset(fb_w, fb_h);
}

// --- prefetch, the match's readiness, the per-frame pump -----------------------------------------------

typedef enum { REQ_WAIT, REQ_READY, REQ_FAILED } ReqState;

static ReqState async_state(Models *m, u32 k, u64 key, bool drawable)
{
    if (drawable) return REQ_READY;
    return slot_by_key(m, k, key, SLOT_FAILED) ? REQ_FAILED : REQ_WAIT;
}

// Ask for a fighter's model (a ManifestGame's kind) at the current priority.
static ReqState request_fighter(Models *m, s32 game, s32 kind, s32 costume)
{
    switch (game) {
    case MGAME_SSB64: {
        if (fighter(m, kind, costume)) return REQ_READY;
        for (int i = 0; i < MAX_FIGHTER_MODELS; i++)
            if (m->f[i].used && m->f[i].failed && m->f[i].kind == kind && m->f[i].costume == costume) return REQ_FAILED;
        return m->have_rom ? REQ_WAIT : REQ_FAILED;
    }
    case MGAME_MELEE: {
        if (melee_fighter(m, kind, costume)) return REQ_READY;
        for (int i = 0; i < MAX_MELEE_FIGHTERS; i++)
            if (m->mf[i].used && m->mf[i].failed && m->mf[i].kind == kind && m->mf[i].costume == costume) return REQ_FAILED;
        return REQ_WAIT;
    }
    case MGAME_BRAWL: {
        return async_state(m, SK_BRAWL_F, job_key(SK_BRAWL_F, NULL, kind, costume), brawl_fighter(m, kind, costume) != NULL);
    }
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        const char *name = kind >= 0 && kind < SM4SH_NKINDS_V117 ? kSm4shKindNamesV117[kind] : NULL;
        if (!name || !sm4sh_loader_fs()) return REQ_FAILED;
        return async_state(m, SK_SM4SH_F, job_key(SK_SM4SH_F, name, 0, costume), sm4sh_fighter(m, name, costume) != NULL);
    }
#endif
    case MGAME_ULTIMATE: {
        const char *name = kind >= 0 && kind < ULT_NKINDS ? kUltKindNames[kind] : NULL;
        if (!name) return REQ_FAILED;
        return async_state(m, SK_ULT_F, job_key(SK_ULT_F, name, 0, costume), ult_fighter(m, name, costume) != NULL);
    }
    default: return REQ_FAILED;
    }
}

// Ask for a content stage's model at the current priority.
static ReqState request_stage(Models *m, const SessionContent *c, s32 si)
{
    if (!c || si < 0 || si >= c->nstages) return REQ_FAILED;
    switch (c->stages[si].game) {
    case MGAME_SSB64: {
        s32 g = c->stages[si].gkind;
        if (stage(m, g)) return REQ_READY;
        for (int i = 0; i < MAX_STAGE_MODELS; i++)
            if (m->st[i].used && m->st[i].failed && m->st[i].gkind == g) return REQ_FAILED;
        return m->have_rom ? REQ_WAIT : REQ_FAILED;
    }
    case MGAME_MELEE: {
        s32 mi = models_melee_stage_index(c, si);
        if (mi < 0) return REQ_FAILED;
        if (melee_stage(m, mi)) return REQ_READY;
        for (int i = 0; i < MAX_MELEE_STAGES; i++)
            if (m->ms[i].used && m->ms[i].failed && m->ms[i].index == mi) return REQ_FAILED;
        return REQ_WAIT;
    }
    case MGAME_BRAWL: {
        const char *n = models_brawl_stage_name(c, si);
        return n ? async_state(m, SK_BRAWL_S, job_key(SK_BRAWL_S, n, 0, 0), brawl_stage(m, n) != NULL) : REQ_FAILED;
    }
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        const char *n = models_sm4sh_stage_folder(c, si);
        if (!n || !sm4sh_loader_fs()) return REQ_FAILED;
        return async_state(m, SK_SM4SH_S, job_key(SK_SM4SH_S, n, 0, 0), sm4sh_stage(m, n) != NULL);
    }
#endif
    case MGAME_ULTIMATE: {
        const char *n = match_ult_stage(c->stages[si].gkind);
        return n ? async_state(m, SK_ULT_S, job_key(SK_ULT_S, n, 0, 0), ult_stage(m, n) != NULL) : REQ_FAILED;
    }
    default: return REQ_FAILED;
    }
}

static bool is_async_game(s32 game) { return game == MGAME_BRAWL || game == MGAME_SM4SH || game == MGAME_ULTIMATE; }

s32 models_request_fighter(Models *m, s32 game, s32 kind, s32 costume)
{
    if (!m) return -1;
    ReqState r = request_fighter(m, game, kind, costume);
    return r == REQ_READY ? 1 : r == REQ_WAIT ? 0 : -1;
}

s32 models_request_stage(Models *m, const SessionContent *c, s32 si)
{
    if (!m) return -1;
    ReqState r = request_stage(m, c, si);
    return r == REQ_READY ? 1 : r == REQ_WAIT ? 0 : -1;
}
// What the select screen imports on a worker: those, and SSB64's and Melee's fighters there (ssbm_async).
static bool css_async_fighter(s32 game) { return is_async_game(game) || game == MGAME_SSB64 || game == MGAME_MELEE; }

void models_prefetch(Models *m, const FSession *s)
{
    if (m && s) m->s = s;
    if (!m || !m->imp || !m->prefetch || !s || s->st.phase != SESSION_CSS) return;
    const MenuState *ms = &s->st.menus;
    const SessionContent *c = s->content;
    s32 saved = m->prio;
    bool any = false, all = true;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        if (!ms->active[p]) continue;
        any = true;
        all &= ms->ready[p] != 0;
        s32 g = ms->game[p];
        s32 e = css_pick_entry(ms, c, p);   // (a group's cell: its zone's body)
        if (e < 0 || !c->roster[e].ok || !css_async_fighter(g)) continue;
        // The hovered costume (its panel asks too, higher when just cycled, and for the fighter's
        // other costumes once the cursor rests: css_scene).
        m->prio = IQ_PRIO_HOVER;
        request_fighter(m, g, c->roster[e].kind, css_costume_index(ms, p));
        m->prio = IQ_PRIO_COSTUMES;   // a group's cell: its others for the team preview (models_css_team_prefetch), just under
        models_css_team_prefetch(m, g, c->roster[e].kind, css_costume_index(ms, p));
        // resting on it CSS_DWELL_FRAMES: the costume X goes to next, when the importer has nothing else waiting (the select screen's
        // live panel, models_css_sequence, asks for the hovered costume alone; css_scene's older panel prefetched every costume)
        static struct { s32 e, cs; u64 since; } rest[SESSION_MAX_PLAYERS];
        const s32 cs = css_costume_index(ms, p), nc = c->roster[e].ncostumes;
        if (rest[p].e != e || rest[p].cs != cs) rest[p].e = e, rest[p].cs = cs, rest[p].since = m->frame;
        if (m->frame - rest[p].since >= CSS_DWELL_FRAMES && nc > 1) request_fighter(m, g, c->roster[e].kind, (cs + 1) % nc);
    }
    if (any && all && !css_mixed(ms, c)) {
        // Everyone is locked in: the match's fighters and stage, sticky, so START finds them ready.
        MatchDesc d = fsession_desc_from_menus(s);
        m->prio = IQ_PRIO_MATCH;
        m->sticky = true;
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
            if (d.slot[p].active && css_async_fighter(d.slot[p].game)) request_fighter(m, d.slot[p].game, d.slot[p].kind, d.slot[p].costume);
        if (d.stage >= 0 && d.stage < c->nstages && is_async_game(c->stages[d.stage].game)) request_stage(m, c, d.stage);
        m->sticky = false;
    }
    m->prio = saved;
}

// What a match's readiness is waiting for (the loading watchdog's report: main.c match_ready): the requests not ready, by kind
// and state, into `rep`. Returns 1 when the request is not waiting (ready or failed, as the barrier counts it).
static u32 req_note(char *rep, size_t repn, size_t *rl, const char *what, ReqState st)
{
    if (st == REQ_READY) return 1;
    if (rep && repn && *rl + 24 < repn)
        *rl += (size_t)snprintf(rep + *rl, repn - *rl, "%s%s %s", *rl ? "; " : "", what, st == REQ_WAIT ? "waiting" : "FAILED");
    return st != REQ_WAIT;
}

#define ULT_AHEAD_WAIT_NS 15000000000ull

static bool match_requests(Models *m, const FSession *s, u32 *done, u32 *total, char *rep, size_t repn)
{
    size_t rl = 0;
    if (rep && repn) rep[0] = 0;
    u32 nd = 0, nt = 0;
    if (m && s) m->s = s;
    if (m && s && s->st.phase != SESSION_CSS) {
        const MatchDesc *d = &s->st.desc;
        s32 saved = m->prio;
        m->prio = IQ_PRIO_NOW;
        m->sticky = true;
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
            if (!d->slot[p].active) continue;
            nt++;
            const ReqState fr = request_fighter(m, d->slot[p].game, d->slot[p].kind, d->slot[p].costume);
            nd += req_note(rep, repn, &rl, "fighter", fr);
            suit_prefetch(d->slot[p].game, d->slot[p].kind, d->slot[p].costume);   // (the suits: suitdraw.h)
            CostumeRef cr;
            UltFighterEntry *ue = fr == REQ_READY && d->slot[p].game == MGAME_ULTIMATE && s->st.phase == SESSION_LOADING &&
                                          costume_ref(m, d->slot[p].game, d->slot[p].kind, d->slot[p].costume, &cr) && cr.name
                                      ? ult_fighter_at(m, cr.name, cr.slot)
                                      : NULL;
            if (ue) {   // its motions' files, fetched ahead while LOADING waits (at most ULT_AHEAD_WAIT_NS: past it they come in the match)
                ult_entry_ahead(ue);
                if (ue->ahead) {
                    nt++;
                    nd += req_note(rep, repn, &rl, "motions", ult_ahead_pending(ue) && SDL_GetTicksNS() - ue->ahead->t0 < ULT_AHEAD_WAIT_NS ? REQ_WAIT : REQ_READY);
                }
            }
        }
        nt++;
        nd += req_note(rep, repn, &rl, "stage", request_stage(m, s->content, d->stage));
        for (s32 k = 0; d->cycle.n >= 2 && k < d->cycle.n && k < MATCH_CYCLE_MAX; k++)   // a stage cycle's other stages, ahead (sm_cycle.h): no load at a swap
            if (d->cycle.stage[k] != d->stage) {
                nt++;
                nd += req_note(rep, repn, &rl, "stage", request_stage(m, s->content, d->cycle.stage[k]));
            }
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)   // a hybrid's donors (costume 0: body_costume)
            for (s32 k = 1; d->slot[p].active && d->hybrid[p].on && k < d->hybrid[p].nbodies && k < SM_HYBRID_BODIES; k++) {
                nt++;
                nd += req_note(rep, repn, &rl, "fighter", request_fighter(m, d->slot[p].game, d->hybrid[p].kind[k], 0));
            }
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)   // a to-the-beat rotation's other fighters (rot_costume)
            for (s32 j = 1; d->slot[p].active && d->beat.on && j < d->rot[p].n && j < MATCH_ROT_MAX; j++) {
                nt++;
                nd += req_note(rep, repn, &rl, "fighter", request_fighter(m, d->rot[p].game[j], d->rot[p].kind[j], rot_costume(d, p, j)));
            }
        if (d->split) {   // a split match: side B's stage, and each player's body of the other's pick (split_costume)
            nt++;
            nd += req_note(rep, repn, &rl, "stage", request_stage(m, s->content, d->split_stage));
            for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
                for (s32 q = 0; q < SESSION_MAX_PLAYERS; q++) {
                    if (d->slot[p].active && d->rot[p].n == 2) {   // Half n Half: the pair's second fighter (the first is the slot's)
                        if (q == 0) {
                            nt++;
                            nd += req_note(rep, repn, &rl, "fighter", request_fighter(m, d->rot[p].game[1], d->rot[p].kind[1], rot_costume(d, p, 1)));
                        }
                        continue;
                    }
                    if (p == q || !d->slot[p].active || !d->slot[q].active) continue;
                    nt++;
                    nd += req_note(rep, repn, &rl, "fighter", request_fighter(m, d->slot[q].game, d->slot[q].kind, split_costume(d, p, d->slot[q].game, d->slot[q].kind)));
                }
        }
        m->sticky = false;
        m->prio = saved;
    }
    if (done) *done = nd;
    if (total) *total = nt;
    return nd == nt;
}

bool models_match_ready(Models *m, const FSession *s, u32 *done, u32 *total) { return match_requests(m, s, done, total, NULL, 0); }

// The requests the match still waits for, as text (empty when none): for the loading watchdog.
void models_loading_report(Models *m, const FSession *s, char *rep, size_t repn)
{
    u32 d, t;
    match_requests(m, s, &d, &t, rep, repn);
}

void models_pump(Models *m, f64 budget_ms)
{
    if (!m) return;
    {   // a game's files lost or readable again (sm_gamefile.h): the models that failed meanwhile are asked for again when next drawn
        static u32 s_gf_serial;
        const u32 gs = sm_gamefile_serial();
        if (gs != s_gf_serial) {
            s_gf_serial = gs;
            AsyncSlot *a;
            for (u32 k = 0; k < SK_COUNT; k++)
                for (u32 i = 0; (a = slot_at(m, k, i)); i++)
                    if (a->state == SLOT_FAILED) slot_release(m, a);
        }
    }
    f64 t0 = importer_now_ms(), deadline = t0 + (budget_ms > 0.0 ? budget_ms : 0.001);
    // Uploads, the oldest request first, until the budget is gone (at least one strip a frame); the select screen's SSB64 and Melee
    // fighters first (small: a strip or two each)
    for (; ssbm_upload(m, deadline);) {
        AsyncSlot *best = NULL, *a;
        for (u32 k = 0; k < SK_COUNT; k++)
            for (u32 i = 0; (a = slot_at(m, k, i)); i++)
                if (a->state == SLOT_UPLOAD && (!best || a->t_request < best->t_request)) best = a;
        if (!best || !slot_upload(m, best, deadline) || importer_now_ms() >= deadline) break;
    }
    m->stats.last_upload_ms = (f32)(importer_now_ms() - t0);
    models_seq_props_pump(m);   // (the live panel's props' place: its still measured)
    // The byte budget: evict the least recently drawn models nothing showed for LRU_KEEP_FRAMES.
    IqLruItem items[MAX_BRAWL_FIGHTERS + MAX_BRAWL_STAGES + MAX_SM4SH_FIGHTERS + MAX_SM4SH_STAGES + MAX_ULT_FIGHTERS + MAX_ULT_STAGES];
    AsyncSlot *slots[SM_ARRAY_COUNT(items)];
    u32 n = 0, pending = 0, uploading = 0;
    size_t total = 0;
    for (u32 k = 0; k < SK_COUNT; k++) {
        AsyncSlot *a;
        for (u32 i = 0; (a = slot_at(m, k, i)) && n < SM_ARRAY_COUNT(items); i++) {
            pending += a->state == SLOT_PENDING;
            uploading += a->state == SLOT_UPLOAD;
            bool live = a->state == SLOT_READY;
            items[n] = (IqLruItem){ a->bytes, a->last_use, false, live };
            slots[n++] = a;
            if (live) total += a->bytes;
        }
    }
    for (s32 v; (v = iq_lru_victim(items, n, total, m->budget, m->frame, LRU_KEEP_FRAMES)) >= 0;) {
        total -= items[v].bytes;
        items[v].live = false;
        slot_release(m, slots[v]);
        m->stats.evicted++;
    }
    m->stats.cache_bytes = total;
    m->stats.cache_budget = m->budget;
    m->stats.pending = pending;
    m->stats.uploading = uploading;
}

static void model_hook_draw(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);
static void (*s_shot_draw)(const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);   // UI_MODEL_MATCH_SHOT (the app's matchshot.h; tools: none)
void models_set_shot_draw(void (*fn)(const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)) { s_shot_draw = fn; }
static bool res_framing(Models *m, s32 game, s32 kind, s32 costume, Framing *fr);
static bool profile_framing(Models *m, s32 game, s32 kind, s32 costume, Framing *fr);
static bool res_bake_extent(const ModelsBake *b, Framing *out);
// --- the MLG winner's scene (app/mlg_victor.c) ---------------------------------------------------------------------------------
// The winner's select pose played by the select screen's own sequence (bakeseq.h) in a scene of the caller's: `spec` (the fighter's portrait_bake.toml
// table) with its missing motions resolved, the motions' lengths, and the wait pose's extent in the model's units (its top above the floor the model
// stands on at y 0, and its reach from the vertical axis). false: the model still imports (asked again next frame).
bool models_victor_prepare(Models *m, s32 game, s32 kind, s32 costume, struct BakeSpec *spec, struct BakeSeqLens *lens, f32 *top, f32 *radius, f32 *head)
{
    const s32 saved = m->prio;
    m->prio = IQ_PRIO_HOVER;
    suit_prefetch(game, kind, costume);   // (the sunglasses: built in the background, asked for again so they are there for the pose)
    BakeSpec sp = *spec;
    char note[160];
    Framing fr;
    bool ok = false;
    if (models_seq_resolve(m, game, kind, costume, &sp, note, sizeof note) > 0 && models_seq_lengths(m, game, kind, costume, &sp, lens) &&
        profile_framing(m, game, kind, costume, &fr) && fr.ytop > fr.ybot) {
        // `top`: the highest vertex of the wait pose (a hat's top included: measured from the skinned vertices); `head`: the highest bone (the head's joint, its
        // middle), so the head is about twice top - head tall.
        *spec = sp, *top = fr.ytop, *radius = fr.radius, ok = true;
        f32 hi = fr.ytop - 0.12F * (fr.ytop - fr.ybot);
        ModelsBakePose p;
        memset(&p, 0, sizeof p);
        snprintf(p.motion, sizeof p.motion, "wait");
        ModelsBake *b = models_bake_begin(m, game, kind, costume, &p, note, sizeof note);
        Framing bf;
        if (b && res_bake_extent(b, &bf)) hi = bf.ytop - 0.12F * (bf.ytop - bf.ybot) / 1.16F;   // (res_bake_extent's: lo - 0.04 h .. hi + 0.12 h)
        if (b) models_bake_end(b);
        *head = hi < fr.ytop ? hi : fr.ytop - 0.1F * (fr.ytop - fr.ybot);
    }
    m->prio = saved;
    return ok;
}

static bool bake_fit_one(Models *m, ModelsBake *b, f32 mn[3], f32 mx[3]);
static f32 s_fit_xtop, s_fit_ztop;
static void lerp_bake(ModelsBake *to, const ModelsBake *from, f32 w);
static ModelsBake *seq_track_seam(Models *m, s32 game, s32 kind, s32 costume, const BakeSpec *s, s32 track, f32 t, f32 t2, f32 w, f32 rot);
// The drawn pose's extent at the sequence's state `q` (what models_seq_draw draws, the tracks blended as it blends them), measured from the posed model's
// own vertices as the portrait bake fits its views (bake_fit_one: a position capture from the front): the box's corners, in the model's units, the model
// standing at y 0 and the sequence's turn applied. A group's other bodies are not in it. false: no pose yet or nothing drawn.
bool models_victor_extent(Models *m, s32 game, s32 kind, s32 costume, const BakeSpec *s, const BakeSeq *q, f32 mn[3], f32 mx[3], f32 *xtop, f32 *ztop)
{
    BakeSeqPose p;
    bake_seq_pose(q, &p);
    if (p.track[1] < 0) return false;
    const s32 saved = m->prio;
    m->prio = IQ_PRIO_HOVER;
    ModelsBake *b1 = seq_track_seam(m, game, kind, costume, s, p.track[1], p.t[1], p.t2[1], p.w2[1], p.rot), *b0 = NULL;
    bool ok = false;
    s_suit_ctx.on = suit_on(), s_suit_ctx.ent = -1, s_suit_ctx.tick = 0;   // (the glasses' place measured too: suitdraw_glasses_probe)
    if (b1) {
        if (p.track[0] >= 0 && p.w < 1.0F && (b0 = seq_track_seam(m, game, kind, costume, s, p.track[0], p.t[0], p.t2[0], p.w2[0], p.rot))) lerp_bake(b1, b0, p.w);
        ok = bake_fit_one(m, b1, mn, mx);
        *xtop = s_fit_xtop, *ztop = s_fit_ztop;
    }
    s_suit_ctx.on = false;
    models_bake_end(b0);
    models_bake_end(b1);
    m->prio = saved;
    return ok;
}

// models_seq_draw with the room theme's props on the body (the sunglasses: a match's fighters have them, the select screen's posed ones don't) as fighter
// `ent`'s at results tick `tick`.
bool models_victor_draw(Models *m, s32 game, s32 kind, s32 costume, bool themed, const BakeSpec *spec, const BakeSeq *q, const f32 view[16], const f32 proj[16],
                        f32 blink, s32 fx_slot, s32 ent, u32 tick)
{
    s_suit_ctx.on = suit_on(), s_suit_ctx.ent = ent, s_suit_ctx.tick = tick;
    const bool ok = models_seq_draw(m, game, kind, costume, themed, spec, q, view, proj, blink, fx_slot);
    s_suit_ctx.on = false;
    return ok;
}

static void (*s_night_draw)(const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);   // UI_MODEL_NIGHT_PICTURE (the app's nightpic.h; tools: none)
void models_set_night_draw(void (*fn)(const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)) { s_night_draw = fn; }
static void (*s_magnify_draw)(const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);   // UI_MODEL_MAGNIFY (the app's magnify.h; tools: none)
void models_set_magnify_draw(void (*fn)(const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)) { s_magnify_draw = fn; }
static void seq_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);
static void kf_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);
static void results_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);
static void data_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);
int g_ssb64_data_move;
static void profile_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);
static bool res_actor_scene(Models *m, s32 port, s32 px, s32 py, s32 pw, s32 ph, u32 fb_w, u32 fb_h);
// A model command: its fighter wears the theme costume when its flags say so (UI_MODELF_THEME).
static void model_hook(void *user, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    Models *m = user;
    m->theme_draw = ((c->arg[0] >> 24) & UI_MODELF_THEME) != 0;
    model_hook_draw(m, c, xform, fb_w, fb_h);
    m->theme_draw = true;
}

static void model_hook_draw(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    // Melee's character select shows its render (UI_IMG_MELEE_RENDER), not a model (FRONTEND §3.6).
    if (c->id == UI_MODEL_MELEE_CSS_FIGHTER) return;
    // Brawl's, Smash 4's and Ultimate's show the live model over their art (css_scene).
    if (c->id == UI_MODEL_BRAWL_CSS_FIGHTER || c->id == UI_MODEL_SM4SH_CSS_FIGHTER || c->id == UI_MODEL_ULT_CSS_FIGHTER) {
        css_scene(m, c, xform, fb_w, fb_h);
        return;
    }
    // any game's live fighter after a baked still (models_css_sequence)
    if (c->id == UI_MODEL_SEQ_FIGHTER) {
        const u64 t0 = SDL_GetTicksNS();
        seq_scene(m, c, xform, fb_w, fb_h);
        const u64 dt = SDL_GetTicksNS() - t0;
        static s32 slow = -1;
        if (slow < 0) slow = getenv("SM_CSS_LOADLOG") != NULL;
        if (slow && dt > 4000000ull)   // ($SM_CSS_LOADLOG: the live panel's slow frames, what they spent it on)
            SDL_Log("cssload: slow live panel: game %d kind %d c%d: %.1f ms on the render thread", (int)(c->arg[2] & 0xFF), (int)(c->arg[0] & 0xFF),
                    (int)((c->arg[0] >> 8) & 0xFF), (double)dt * 1e-6);
        return;
    }
    // the profile character select's fighter (ui/cssprofile.c)
    if (c->id == UI_MODEL_PROFILE_FIGHTER) {
        profile_scene(m, c, xform, fb_w, fb_h);
        return;
    }
    if (c->id == UI_MODEL_SSB64_DATA) {
        data_scene(m, c, xform, fb_w, fb_h);
        return;
    }
    // the victory screen's fighter boxes (results_generic.c)
    if (c->id == UI_MODEL_RESULT_FIGHTER) {
        results_scene(m, c, xform, fb_w, fb_h);
        return;
    }
    // the victory screen's picture: the match's screenshot (matchshot.h)
    if (c->id == UI_MODEL_MATCH_SHOT) {
        if (s_shot_draw) s_shot_draw(c, xform, fb_w, fb_h);
        return;
    }
    // the night victory screen's picture (the app's nightpic.h)
    if (c->id == UI_MODEL_NIGHT_PICTURE) {
        if (s_night_draw) s_night_draw(c, xform, fb_w, fb_h);
        return;
    }
    // the off-screen magnifier's bubble (magnify.h)
    if (c->id == UI_MODEL_MAGNIFY) {
        if (s_magnify_draw) s_magnify_draw(c, xform, fb_w, fb_h);
        return;
    }
    // the victory screen's kill frame (killframe.h)
    if (c->id == UI_MODEL_KILL_FRAME) {
        if ((c->arg[2] >> 24) & UI_MODELF_STILL) return;   // the victory screen's paper: the shot is a still's source (no compositor yet), not drawn here
        kf_scene(m, c, xform, fb_w, fb_h);
        return;
    }
    s32 kind = (s32)(c->arg[0] & 0xFF), costume = (s32)((c->arg[0] >> 8) & 0xFF), port = (s32)((c->arg[0] >> 16) & 0xFF);
    u32 flags = c->arg[0] >> 24;
    kind &= 0xFF;
    if (port >= MODELS_CSS_SLOTS) return;
    s32 px, py, pw, ph;
    cmd_pixels(c, xform, fb_w, fb_h, &px, &py, &pw, &ph);
    if (c->id != UI_MODEL_CSS_FIGHTER) return;
    FighterEntry *fe = fighter(m, kind, costume);
    if (!fe || pw <= 0 || ph <= 0) return;
    MeshView v;
    memset(&v, 0, sizeof v);
    f32 proj[16], view[16];
    {
        CssSlot *cs = &m->css[port];
        css_update(m, cs, kind, costume, (flags & UI_MODELF_SELECTED) != 0);
        // The game's camera and placement (ref: mnPlayersVSMakeFighterCamera: eye (0,0,5000) at the
        // origin; mnPlayersVSMakeFighter: x = port*840 - 1250, y = -850, the demo scale). Our panel
        // shows the window of the game's screen around this port's fighter: centred on it, its feet
        // near the bottom, as tall as the game's panel area.
        f32 fx = (f32)port * 840.0F - 1250.0F, fy = -850.0F;
        f32 t15 = tanf(15.0F * DEG);
        f32 sx = 160.0F + (fx / 5000.0F) / (t15 * 4.0F / 3.0F) * 150.0F, sy = 120.0F - (fy / 5000.0F) / t15 * 110.0F;
        f32 wh = 88.0F, ww = wh * (f32)pw / (f32)ph;
        game_window_frustum(proj, sx - ww * 0.5F, sx + ww * 0.5F, sy + 10.0F - wh, sy + 10.0F, 100.0F, 12800.0F);
        mesh_mat_lookat(view, (Vec3){ 0, 0, 5000 }, (Vec3){ 0, 0, 0 }, (Vec3){ 0, 1, 0 });
        mesh_mat_mul(v.view_proj, proj, view);
        memcpy(v.view, view, sizeof view);
        light_view(&v, 45.0F, 45.0F);   // ref: mnPlayersVSFuncStart scSubsysFighterSetLightParams(45, 45, ...)
        preview_lift(MGAME_SSB64, &v);
        mesh_viewport(px, py, pw, ph, true);
        draw_fighter_at(m, fe, cs->demo, cs->time, (Vec3){ fx, fy, 0.0F }, cs->rot * DEG, ssb64_demo_scale(kind), &v);
        mesh_viewport_reset(fb_w, fb_h);
    }
}

// --- the victory screen's fighter boxes (results_generic.c, uidl.h UI_MODEL_RESULT_FIGHTER) ---------------------------------
// One player's fighter, live in its own game, posed by name on the bake's demo motions (models_bake_begin: any game, the same names
// as the pose studio): its wait while it is the winner, the "lose" (the applause) when it isn't, a taunt (appeal_hi / appeal_s /
// appeal_lw) from its start tick when the winner asked for one, then back to what it was doing. (The WINNER's box is normally drawn by res_actor_scene, the real
// fighter code; this pose-by-name path is the losers' applause and the winner's fallback.) The loops run on the results tick the draw
// list carries (60 a second): a pure function of the synced state, as the draw list is. The camera is the select screens' framing
// (the wait pose's height and turning radius fill the box, Framing); the turn the draw list asks for is the fighter's yaw about its
// vertical axis, which is the camera orbiting it (the light stays on the camera's side).
static void bake_draw(Models *m, ModelsBake *b, const MeshView *v, bool themed, f32 blink);
static struct { bool used; s32 game, kind, costume; Framing fr; } s_res_fit[16];   // SSB64 and Melee: the framing from the wait pose's bones

// The posed bake's extent from its bones: the height of the highest and the lowest bone (a head's and a foot's size added) and the farthest
// one's distance from the vertical axis (a joint is a point: the surfaces reach past it).
static bool res_bake_extent(const ModelsBake *b, Framing *out)
{
    f32 lo = 1e30F, hi = -1e30F, rad = 0.0F;
    s32 got = 0;
    if (b->game == MGAME_SSB64 && b->w64) {
        for (int j = 0; j < SSB64_JOINTS; j++) {
            if (!b->tree.present[j]) continue;
            const f32 x = b->w64[j].m[3][0], y = b->w64[j].m[3][1], z = b->w64[j].m[3][2];
            lo = fminf(lo, y), hi = fmaxf(hi, y), rad = fmaxf(rad, sqrtf(x * x + z * z)), got++;
        }
    } else if (b->world) {
        for (u32 j = 0; j < b->nworld; j++) {
            const f32 x = b->world[j].m[0][3], y = b->world[j].m[1][3], z = b->world[j].m[2][3];
            if (!(fabsf(x) < 1e5F && fabsf(y) < 1e5F && fabsf(z) < 1e5F)) continue;
            lo = fminf(lo, y), hi = fmaxf(hi, y), rad = fmaxf(rad, sqrtf(x * x + z * z)), got++;
        }
    }
    if (got < 4 || !(hi > lo)) return false;
    const f32 h = hi - lo;
    *out = (Framing){ lo - 0.04F * h, hi + 0.12F * h, rad * 1.1F + 0.05F * h, true };
    return true;
}

// The wait pose's extent from its bones (the games whose entries don't measure it at import): the height of the highest and the
// lowest bone (a head's and a foot's size added) and the farthest one's distance from the vertical axis.
static bool res_bone_framing(Models *m, s32 game, s32 kind, s32 costume, Framing *fr)
{
    for (u32 i = 0; i < SM_ARRAY_COUNT(s_res_fit); i++)
        if (s_res_fit[i].used && s_res_fit[i].game == game && s_res_fit[i].kind == kind && s_res_fit[i].costume == costume) {
            *fr = s_res_fit[i].fr;
            return true;
        }
    ModelsBakePose p;
    memset(&p, 0, sizeof p);
    snprintf(p.motion, sizeof p.motion, "wait");
    char err[96];
    ModelsBake *b = models_bake_begin(m, game, kind, costume, &p, err, sizeof err);
    if (!b) return false;
    Framing f;
    const bool got = res_bake_extent(b, &f);
    models_bake_end(b);
    if (!got) return false;
    for (u32 i = 0; i < SM_ARRAY_COUNT(s_res_fit); i++)
        if (!s_res_fit[i].used) {
            s_res_fit[i].used = true, s_res_fit[i].game = game, s_res_fit[i].kind = kind, s_res_fit[i].costume = costume, s_res_fit[i].fr = f;
            break;
        }
    *fr = f;
    return true;
}

static bool res_framing(Models *m, s32 game, s32 kind, s32 costume, Framing *fr)
{
    if (game == MGAME_SSB64 || game == MGAME_MELEE) return res_bone_framing(m, game, kind, costume, fr);
    return css_lookup(m, game, kind, costume, fr) != NULL;   // (Brawl, Smash 4, Ultimate: measured at import)
}

// The motion names a taunt kind (RTAUNT_UP / SIDE / DOWN) tries, in order, on the game's own motions.
static const char *const kResTaunt[4][4] = { { NULL, NULL, NULL, NULL }, { "appeal_hi", "appeal_hi_r", "appeal", NULL }, { "appeal_s", "appeal_s_r", "appeal", NULL },
                                             { "appeal_lw", "appeal_lw_r", "appeal", NULL } };

// The bake of `name` at frame t of it, looped over its length (loop) or held on its last frame: NULL when the pose doesn't exist (yet).
static ModelsBake *res_pose(Models *m, s32 game, s32 kind, s32 costume, const char *name, f32 t, bool loop, f32 yaw, f32 *len)
{
    ModelsBakePose p;
    memset(&p, 0, sizeof p);
    snprintf(p.motion, sizeof p.motion, "%s", name);
    p.yaw = yaw, p.frame = t;
    char err[96];
    ModelsBake *b = models_bake_begin(m, game, kind, costume, &p, err, sizeof err);
    if (!b) return NULL;
    *len = b->len;
    if (loop && b->len > 1.0F && t > b->len) {   // (the length is only known once it is posed: posed again, inside it)
        models_bake_end(b);
        p.frame = t - (b->len + 1.0F) * floorf(t / (b->len + 1.0F));
        b = models_bake_begin(m, game, kind, costume, &p, err, sizeof err);
        if (!b) return NULL;
    }
    return b;
}

static void results_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    const s32 kind = (s32)(c->arg[0] & 0xFF), costume = (s32)((c->arg[0] >> 8) & 0xFF), port = (s32)((c->arg[0] >> 16) & 0xFF);
    const bool themed = ((c->arg[0] >> 24) & UI_MODELF_THEME) != 0;
    const s32 game = (s32)(c->arg[1] & 0xFF), role = (s32)((c->arg[1] >> 8) & 0xF), taunt = (s32)((c->arg[1] >> 12) & 0xF);
    const f32 tick = (f32)(c->arg[1] >> 16), age = (f32)(c->arg[2] & 0xFFFF), yaw = (f32)(c->arg[2] >> 16) * 0.1F;
    if (port >= SESSION_MAX_PLAYERS || game < MGAME_SSB64 || game > MGAME_ULTIMATE || taunt > 3) return;
    s32 px, py, pw, ph;
    cmd_pixels(c, xform, fb_w, fb_h, &px, &py, &pw, &ph);
    if (pw <= 0 || ph <= 0) return;
    const s32 saved = m->prio;
    m->prio = IQ_PRIO_HOVER;
    if (role == UI_RESF_WAIT && res_actor_scene(m, port, px, py, pw, ph, fb_w, fb_h)) {   // the winner: its game's real fighter code (resactor.h)
        m->prio = saved;
        return;
    }
    Framing fr;
    bool ok = res_framing(m, game, kind, costume, &fr);
    ModelsBake *b = NULL;
    bool in_taunt = false;
    if (ok) {
        f32 len = 0.0F;
        if (taunt > 0) {   // the taunt, while it plays
            for (s32 k = 0; k < 4 && !b && kResTaunt[taunt][k]; k++) {
                b = res_pose(m, game, kind, costume, kResTaunt[taunt][k], age, false, yaw, &len);
                if (b && age > len) models_bake_end(b), b = NULL;   // (over: back to the loop)
            }
            in_taunt = b != NULL;
        }
        if (!b && role == UI_RESF_LOSE) b = res_pose(m, game, kind, costume, "lose", tick, true, yaw, &len);
        if (!b) b = res_pose(m, game, kind, costume, "wait", tick, true, yaw, &len);
    }
    m->prio = saved;
    if (getenv("SM_RES_DEBUG")) {   // DEVELOPMENT ONLY: which pose a box got, once per fighter, role and taunt
        static u32 seen[64];
        const u32 key = (u32)game << 24 | (u32)kind << 12 | (u32)role << 8 | (u32)taunt | 0x80000000u;
        bool known = false;
        for (u32 i = 0; i < SM_ARRAY_COUNT(seen); i++) known |= seen[i] == key;
        if (!known) {
            for (u32 i = 0; i < SM_ARRAY_COUNT(seen); i++)
                if (!seen[i]) {
                    seen[i] = key;
                    break;
                }
            char names[256][48];
            s32 n = models_bake_motions(m, game, kind, costume, names, 256);
            char list[2000] = "";
            for (s32 i = 0; i < n; i++) {
                char low[48];
                snprintf(low, sizeof low, "%s", names[i]);
                for (char *q = low; *q; q++) *q = (char)tolower((unsigned char)*q);
                if ((getenv("SM_RES_DEBUG")[0] == '2' || strstr(low, "appeal") || strstr(low, "taunt") || strstr(low, "lose") || strstr(low, "win") || strstr(low, "wait")) && strlen(list) + 50 < sizeof list)
                    strcat(list, names[i]), strcat(list, " ");
            }
            SDL_Log("results box: game %d kind %d role %d taunt %d: %s len %g (%d motions) %s", (int)game, (int)kind, (int)role, (int)taunt, b ? "posed" : "NO POSE", (double)models_bake_length(b), (int)n, list);
        }
    }
    if (!b) return;   // (importing, or no pose: the box shows its backdrop)
    if (in_taunt || role == UI_RESF_LOSE) {   // a taunt (or the applause: arms up) that outgrows the wait framing (a fighter that swells, one that leaps) is framed on its own extent: it stays in the box
        Framing tf;
        if (res_bake_extent(b, &tf)) {   // (a joint far off the body, an effect's or an IK target, shouldn't shrink the fighter to a speck: at most a third more room)
            const f32 h = fr.ytop - fr.ybot;
            fr.ybot = fmaxf(fminf(fr.ybot, tf.ybot), fr.ybot - 0.33F * h), fr.ytop = fminf(fmaxf(fr.ytop, tf.ytop), fr.ytop + 0.33F * h);
            fr.radius = fminf(fmaxf(fr.radius, tf.radius), fr.radius * 1.5F);
        }
    }
    const f32 aspect = (f32)pw / (f32)ph, fovy = 24.0F, tn = tanf(fovy * 0.5F * DEG);
    f32 half = framing_half(&fr, aspect) * (role == UI_RESF_LOSE ? 1.12F : role == 2 ? 1.3F : 0.92F);   // (a box is a little tighter than the select screen's panel; the applause's arms go up, its box is small and wide: more room)
    if (half < 1e-3F) half = 1.0F;
    const f32 cy = (fr.ytop + fr.ybot) * 0.5F, dist = half / tn + fr.radius;
    MeshView v;
    memset(&v, 0, sizeof v);
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, aspect, dist * 0.02F, dist * 4.0F);
    mesh_mat_lookat(view, (Vec3){ 0, cy, dist }, (Vec3){ 0, cy, 0 }, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    switch (game) {
    case MGAME_SSB64: light_view(&v, 45.0F, 45.0F), preview_lift(MGAME_SSB64, &v); break;
    case MGAME_MELEE: melee_light_view(&v), preview_lift(MGAME_MELEE, &v); break;
    case MGAME_BRAWL: brawl_light_view(&v); break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: sm4sh_light_view(&v); break;
#endif
    case MGAME_ULTIMATE: ult_light_view(&v); break;
    default: break;
    }
    mesh_viewport(px, py, pw, ph, true);
    bake_draw(m, b, &v, themed, (f32)(m->clock_ms * 0.06));
    mesh_viewport_reset(fb_w, fb_h);
    models_bake_end(b);
}

// A kind's wait-pose height at the select screen's scale (game units; the roster wall's common scale). false while it imports.
bool models_ssb64_roster_height(Models *m, s32 kind, s32 costume, f32 *h)
{
    FighterEntry *fe = fighter(m, kind, costume);
    if (!fe || !fe->fr.ok || fe->fr.ytop <= fe->fr.ybot) return false;
    *h = fe->fr.ytop - fe->fr.ybot;
    return true;
}

// One SSB64 fighter of a roster wall (backdrop_roster_spin.c), drawn at n places: the select screen's wait motion at `t` frames (looped), posed
// ONCE (a skeleton, its skin palette and its parts' script), then drawn once per place, each turned its own yaw_deg about its vertical axis,
// into the current viewport (aspect w / h) under a fixed perspective camera, lit as the select screen's models (ref: ssb64
// src/mn/mnplayers/mnplayersvs.c:mnPlayersVSFuncStart scSubsysFighterSetLightParams(45, 45)). Placement is in fractions of the viewport's
// height: (cx, cy) the centre of the body (x right, y up, 0 at the middle), `height` its standing height, one for all places. The turn is in
// the world (the body is posed facing front, and every copy is the one pose moved by its own transform in one instanced draw: mesh_draw_instanced),
// so each copy is lit as a fighter that had turned.
// false while the model imports (try again next frame).
bool models_draw_ssb64_roster(Models *m, s32 kind, s32 costume, f32 t, f32 aspect, f32 height, const RosterSpinPlace *at, s32 n)
{
    FighterEntry *fe = fighter(m, kind, costume);
    if (!fe) return false;
    // the wait pose's extent from its skinned vertices, measured at import (ssb64_measure; at the select screen's scale, game units)
    if (!fe->fr.ok || fe->fr.ytop <= fe->fr.ybot) return false;
    if (n <= 0) return true;
    const f32 dscale = ssb64_demo_scale(kind), h0 = fe->fr.ytop - fe->fr.ybot, y0 = fe->fr.ybot;
    const f32 len = ssb64_demo_length(&fe->m, SSB64_DEMO_WAIT);
    if (len > 0.0F) t = fmodf(t, len);
    const f32 dist = 5000.0F, fovy = 20.0F;
    const f32 unit = 2.0F * dist * tanf(0.5F * fovy * DEG);   // a viewport's height at the fighter's depth (game units)
    const f32 k = height * unit / h0;
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, aspect, 100.0F, 12800.0F);
    mesh_mat_lookat(view, (Vec3){ 0, 0, dist }, (Vec3){ 0, 0, 0 }, (Vec3){ 0, 1, 0 });
    // the pose, once for all the places
    Mat43 world[SSB64_JOINTS], pal[SSB64_PALETTE];
    SSB64Tree tree;
    ssb64_demo_pose(&fe->m, SSB64_DEMO_WAIT, t, (Vec3){ 0, 0, 0 }, (Vec3){ 0, 0, 0 }, dscale, world, &tree);
    SSB64PartState ps;
    ssb64_parts_demo_at(&fe->m, SSB64_DEMO_WAIT, t, &ps);   // (the demo motion's script: the eyes, the hands)
    u32 parts[SSB64_JOINTS];
    const u32 np = fighter_parts(fe, &tree, &ps, parts);
    palette(world, &tree, pal);
    fskin_recolor(m, &fe->sk);
    // the shared view: the camera and the light (the copies are moved in the world, so the light is the world's for each)
    MeshView v;
    memset(&v, 0, sizeof v);
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    light_view(&v, 45.0F, 45.0F);
    preview_lift(MGAME_SSB64, &v);
    static MeshInst inst[ROSTER_SPIN_MAX_PLACES];
    if (n > ROSTER_SPIN_MAX_PLACES) n = ROSTER_SPIN_MAX_PLACES;
    for (s32 i = 0; i < n; i++) {
        // the body is posed with its feet at the origin, then turned, sized and put in place: the body's centre at (cx, cy), its feet half
        // its height lower (the turn about the vertical as the pose's own rot_y)
        const f32 yaw = at[i].yaw_deg * DEG, cs = cosf(yaw), sn = sinf(yaw);
        const f32 row0[4] = { k * cs, 0, k * sn, at[i].cx * unit }, row1[4] = { 0, k, 0, (at[i].cy - 0.5F * height) * unit - k * y0 }, row2[4] = { -k * sn, 0, k * cs, 0 };
        memcpy(inst[i].r[0], row0, sizeof row0), memcpy(inst[i].r[1], row1, sizeof row1), memcpy(inst[i].r[2], row2, sizeof row2);
    }
    mesh_draw_instanced(fe->gpu, parts, np, pal, SSB64_PALETTE, &v, inst, (u32)n);
    m->stats.draws += n;
    return true;
}

// A fighter's silhouette for the night terminal screens (nightterm.c): the wait pose, framed as the victory boxes frame it, turned `yaw` degrees about
// its vertical axis, drawn in black (the view's tint) into the CURRENT target or viewport (pw x ph; the caller cleared it to white). false while
// the model imports or has no wait pose (try again next frame). Presentation only.
static bool draw_wait_pose(Models *m, s32 game, s32 kind, s32 costume, f32 yaw, f32 pw, f32 ph, bool silhouette)
{
    if (game < MGAME_SSB64 || game > MGAME_ULTIMATE || pw < 1.0F || ph < 1.0F) return false;
    const s32 saved = m->prio;
    m->prio = IQ_PRIO_HOVER;
    Framing fr;
    ModelsBake *b = NULL;
    f32 len = 0.0F;
    if (res_framing(m, game, kind, costume, &fr)) b = res_pose(m, game, kind, costume, "wait", (f32)(m->clock_ms * 0.06), true, yaw, &len);
    m->prio = saved;
    if (!b) return false;
    const f32 aspect = pw / ph, fovy = 24.0F, tn = tanf(fovy * 0.5F * DEG);
    f32 half = framing_half(&fr, aspect) * 0.8F;
    if (half < 1e-3F) half = 1.0F;
    const f32 cy = (fr.ytop + fr.ybot) * 0.5F, dist = half / tn + fr.radius;
    MeshView v;
    memset(&v, 0, sizeof v);
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, aspect, dist * 0.02F, dist * 4.0F);
    mesh_mat_lookat(view, (Vec3){ 0, cy, dist }, (Vec3){ 0, cy, 0 }, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    switch (game) {
    case MGAME_SSB64: light_view(&v, 45.0F, 45.0F), preview_lift(MGAME_SSB64, &v); break;
    case MGAME_MELEE: melee_light_view(&v), preview_lift(MGAME_MELEE, &v); break;
    case MGAME_BRAWL: brawl_light_view(&v); break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: sm4sh_light_view(&v); break;
#endif
    case MGAME_ULTIMATE: ult_light_view(&v); break;
    default: break;
    }
    v.tint[0] = v.tint[1] = v.tint[2] = silhouette ? 0.0F : 1.0F, v.tint[3] = 1.0F;
    bake_draw(m, b, &v, false, 0.0F);
    models_bake_end(b);
    return true;
}

bool models_draw_silhouette(Models *m, s32 game, s32 kind, s32 costume, f32 yaw, f32 pw, f32 ph)
{
    return draw_wait_pose(m, game, kind, costume, yaw, pw, ph, true);
}

bool models_draw_wait_lit(Models *m, s32 game, s32 kind, s32 costume, f32 yaw, f32 pw, f32 ph)
{
    if (game == MGAME_SSB64 && pw >= 1.0F && ph >= 1.0F) {   // (SSB64's bone framing draws it several times too large here: the roster wall's draw, which frames it from the measured extent)
        const RosterSpinPlace at = { yaw, 0.0F, 0.0F };
        return models_draw_ssb64_roster(m, kind, costume, (f32)(m->clock_ms * 0.06), pw / ph, 0.84F, &at, 1);
    }
    return draw_wait_pose(m, game, kind, costume, yaw, pw, ph, false);
}

// --- the profile character select's fighter (ui/cssprofile.h, uidl.h UI_MODEL_PROFILE_FIGHTER) -------------------------------
// One player's fighter, live in its own game, in its regular WAIT loop (the pose studio's choice of pose is ignored: the bake's "wait"
// by name, as the victory screen's boxes pose it, which runs for all five games: SSB64 and Melee have no live model in their stock
// select screens, here they stand in the same bake machinery), seen from the SIDE and framed on the UPPER BODY: from the top of the head down
// to PROFILE_SPAN of the fighter's own measured height (about the hips), so every build gets comparable framing; the box's height holds that span
// and a narrow box backs off a little (to PROFILE_MAXHALF) and crops the rest at the sides. The loop runs on the render clock; the fighter faces the left of the screen (toward the lists).
#define PROFILE_MAXHALF 0.40F    // the most a narrow box zooms out: half the visible height as a share of the fighter's height (head to about the knees)
#define PROFILE_YAW -90.0F       // (the turn about the fighter's vertical axis the bake applies: front is 0; -90 faces screen left, toward the lists; a rotation, never a mirror)
#define PROFILE_SPAN 0.58F       // the upper body's share of the fighter's height, from the top of the head down (the hips)
// The profile select's framing of the wait pose: the vertices' extent (SSB64 and Melee: measured at import; Brawl, Smash 4 and Ultimate: as the
// select screen's panel), else the bones' (res_framing).
static bool profile_framing(Models *m, s32 game, s32 kind, s32 costume, Framing *fr)
{
    if (game == MGAME_SSB64) {
        const FighterEntry *e = fighter(m, kind, costume);
        if (e && e->fr.ok) return *fr = (Framing){ e->fr.ybot, e->fr.ytop, e->fr.radius, true }, true;
    } else if (game == MGAME_MELEE) {
        const MeleeFighterEntry *e = melee_fighter(m, kind, costume);
        if (e && e->fr.ok) return *fr = (Framing){ e->fr.ybot, e->fr.ytop, e->fr.radius, true }, true;
    }
    return res_framing(m, game, kind, costume, fr);
}

static void profile_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    const s32 kind = (s32)(c->arg[0] & 0xFF), costume = (s32)((c->arg[0] >> 8) & 0xFF), port = (s32)((c->arg[0] >> 16) & 0xFF);
    const bool themed = ((c->arg[0] >> 24) & UI_MODELF_THEME) != 0;
    const s32 game = (s32)(c->arg[1] & 0xFF);
    if (port >= SESSION_MAX_PLAYERS || game < MGAME_SSB64 || game > MGAME_ULTIMATE) return;
    s32 px, py, pw, ph;
    cmd_pixels(c, xform, fb_w, fb_h, &px, &py, &pw, &ph);
    if (pw <= 0 || ph <= 0) return;
    const s32 saved = m->prio;
    m->prio = IQ_PRIO_HOVER;
    Framing fr;
    ModelsBake *b = NULL;
    f32 len = 0.0F;
    if (profile_framing(m, game, kind, costume, &fr)) b = res_pose(m, game, kind, costume, "wait", (f32)(m->clock_ms * 0.06), true, PROFILE_YAW, &len);
    m->prio = saved;
    if (!b) return;   // (importing, or no pose: the ground shows)
    const f32 aspect = (f32)pw / (f32)ph, fovy = 24.0F, tn = tanf(fovy * 0.5F * DEG);
    // The upper body: from the top of the head down to PROFILE_SPAN of the fighter's height (hips), whatever its shape: the span is a fraction of
    // each fighter's own measured height, so a big-headed or round one and a tall one get comparable framing. A box too narrow for it
    // crops the sides (the figure stays centred), it never zooms out.
    const f32 h = fr.ytop - fr.ybot, top = fr.ytop + 0.02F * h, bot = fr.ybot + (1.0F - PROFILE_SPAN) * h;
    const f32 cy = 0.5F * (top + bot);
    f32 half = 0.5F * (top - bot);
    const f32 wide = fminf(0.25F * h / aspect, PROFILE_MAXHALF * h);   // (a narrow box: back off enough to see most of a profile's width, never past the knees)
    if (wide > half) half = wide;
    if (half < 1e-3F) half = 1.0F;
    if (getenv("SM_PROFILE_ZOOM")) half *= (f32)atof(getenv("SM_PROFILE_ZOOM"));   // DEVELOPMENT ONLY
    const f32 dist = half / tn + 0.15F * h;
    if (getenv("SM_PROFILE_DEBUG")) SDL_Log("profile: game %d kind %d fr ybot %g ytop %g radius %g aspect %g half %g dist %g", (int)game, (int)kind, (double)fr.ybot, (double)fr.ytop, (double)fr.radius, (double)aspect, (double)half, (double)dist);
    MeshView v;
    memset(&v, 0, sizeof v);
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, fovy, aspect, dist * 0.02F, dist * 4.0F);
    mesh_mat_lookat(view, (Vec3){ 0, cy, dist }, (Vec3){ 0, cy, 0 }, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    switch (game) {
    case MGAME_SSB64: light_view(&v, 45.0F, 45.0F), preview_lift(MGAME_SSB64, &v); break;
    case MGAME_MELEE: melee_light_view(&v), preview_lift(MGAME_MELEE, &v); break;
    case MGAME_BRAWL: brawl_light_view(&v); break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: sm4sh_light_view(&v); break;
#endif
    case MGAME_ULTIMATE: ult_light_view(&v); break;
    default: break;
    }
    mesh_viewport(px, py, pw, ph, true);
    bake_draw(m, b, &v, themed, (f32)(m->clock_ms * 0.06));
    mesh_viewport_reset(fb_w, fb_h);
    models_bake_end(b);
}

// --- the victory screen's kill frame (killframe.h, uidl.h UI_MODEL_KILL_FRAME) ---------------------------------------
// The pose the session's store holds for the shot's World tick, as a World inside a Sim of its own bound to the match's
// assets (sm_sim.h: a World is drawn inside its Sim), drawn by every game's own fighter draw (the match's: the same
// bones, motion frames, visibility and costumes) and nothing else: no stage, shadows, items, articles or effects. The
// fighters shown: the attacker's and the victim's bodies (a DECIDED shot: the winner and the nearest opponent), and
// any other fighter within KF_OTHERS_RADIUS of them. Studio lighting: each game's stand-in light (its materials'
// conventions) turned with the camera, raised as the select screen's live models are (preview_lift) and a little more
// (KF_STUDIO_*), no fog, no stage light. The camera: a slight 3/4 view (KF_CAM_YAW, KF_CAM_PITCH) of the shown
// fighters' bounds (their hurtboxes, in canonical units: any mix of games), fitted with a margin, the match's
// positions and facings as they were; pushed in over the hold (VICTORY_FRAME_PUSH). Without the pose (a spectator who
// joined late, an evicted one): the match's final frame of the winner, else a plain pose of the winner.
#define KF_CAM_FOVY 24.0F        // the scene camera's vertical field of view (degrees)
#define KF_CAM_YAW 18.0F         // its turn about the fighters (degrees): a 3/4 view from the front
#define KF_CAM_PITCH 8.0F        // its look down on them (degrees)
#define KF_CAM_MARGIN 1.15F      // the shown fighters' bounds framed with this much room
#define KF_CAM_MIN_HALF 9.0F     // the least half height framed (canonical units: a lone fighter isn't a close-up)
#define KF_OTHERS_RADIUS 20.0F   // another fighter this near the framed pair's bounds (canonical units) shows too
#define KF_STUDIO_KEY 1.15F      // the studio's key over each game's stand-in light (after preview_lift)
#define KF_STUDIO_AMB 0.10F      // and its ambient's lift
static f32 s_kf_cam_dyaw, s_kf_cam_dpitch;   // models_kf_cam_offset: the night picture's per-image camera (degrees from the shot's own; 0: as ever)
void models_kf_cam_offset(f32 yaw, f32 pitch) { s_kf_cam_dyaw = yaw, s_kf_cam_dpitch = pitch; }
static struct { bool ok; f32 view[16], fovy, aspect, ctr[3]; } s_kf_cam;   // the last kill-frame scene's camera (canonical units)
static struct { bool on; f32 view[16], fovy, znear, zfar; } s_kf_ovr;   // models_kf_camera_override
static Sim *s_kf_sim;            // the pose's World lives in a Sim of its own (bound to the match's assets each draw)

typedef struct KfBox { f32 lo[3], hi[3]; bool any; } KfBox;
static void kfbox_add(KfBox *b, f32 x, f32 y, f32 z, f32 r)
{
    const f32 p[3] = { x, y, z };
    for (int k = 0; k < 3; k++) {
        if (!b->any || p[k] - r < b->lo[k]) b->lo[k] = p[k] - r;
        if (!b->any || p[k] + r > b->hi[k]) b->hi[k] = p[k] + r;
    }
    b->any = true;
}
static f32 v3len(Vec3 v) { return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z); }

// A body's extent in canonical units (k: its game's scale): its hurtboxes' bones with their radius, a capsule's two
// ends where the game keeps them in world space (Brawl's wa/wb; Melee's a/b), its feet; a nominal body over its
// position when it has no hurtboxes. (What a game keeps in a hurtbox's a/b differs: an end farther than
// KF_HURT_REACH canonical units from its bone is taken for a bone-local offset and left out.)
#define KF_HURT_REACH 12.0F
static void kf_body_box(const Entity *e, f32 k, KfBox *b)
{
    const Vec3 at = e->posture.pos;
    bool got = false;
    for (u32 i = 0; i < e->hit.body.nhurt && i < SM_HURTBOXES; i++) {
        const Hurtbox *h = &e->hit.hurt[i];
        const Vec3 p = h->pos;
        if (!(fabsf(p.x - at.x) * k < 60.0F && fabsf(p.y - at.y) * k < 60.0F)) continue;   // (a bone far off: not a body's)
        f32 r = h->radius * k;
        if (!(r >= 0.0F) || r > 6.0F) r = 1.5F;
        kfbox_add(b, p.x * k, p.y * k, p.z * k, r);
        if (h->shape == SM_SHAPE_CAPSULE) {
            const Vec3 ends[4] = { h->wa, h->wb, h->a, h->b };
            for (int q = 0; q < 4; q++) {
                const Vec3 d = { ends[q].x - p.x, ends[q].y - p.y, ends[q].z - p.z };
                if (v3len(ends[q]) > 0.0F && v3len(d) * k < KF_HURT_REACH) kfbox_add(b, ends[q].x * k, ends[q].y * k, ends[q].z * k, r);
            }
        }
        got = true;
    }
    kfbox_add(b, at.x * k, at.y * k, at.z * k, 0.5F);
    if (!got) kfbox_add(b, at.x * k, at.y * k + 7.0F, at.z * k, 7.0F);
}

// A game's fighters' studio view of the scene camera (in canonical units) for a game of scale k.
static void kf_studio_view(GameId g, const MeshView *cam, f32 yaw, f32 fade, f32 k, MeshView *out)
{
    MeshView v;
    memset(&v, 0, sizeof v);
    memcpy(v.view_proj, cam->view_proj, sizeof v.view_proj);
    memcpy(v.view, cam->view, sizeof v.view);
    stand_in(g, &v);
    const f32 cy = cosf(yaw), sy = sinf(yaw);   // the key keeps its place in the picture as the camera turns
    const Vec3 d = v.light_dir;
    v.light_dir = (Vec3){ d.x * cy + d.z * sy, d.y, -d.x * sy + d.z * cy };
    for (u32 i = 0; i < v.nlights; i++)
        if (v.lights[i].type == MESH_LIGHT_INFINITE) {
            const Vec3 q = v.lights[i].pos;
            v.lights[i].pos = (Vec3){ q.x * cy + q.z * sy, q.y, -q.x * sy + q.z * cy };
        }
    preview_lift((s32)g - 1, &v);
    for (int c = 0; c < 3; c++) {
        v.light_col[c] *= KF_STUDIO_KEY;
        v.ambient[c] += KF_STUDIO_AMB;
        v.tint[c] = fade;
    }
    v.tint[3] = 1.0F;
    v.fog_type = MESH_FOG_NONE;
    stage_light_clear(&v);
    *out = unit_view(&v, k);
}

// The winner as the select screen's live models stand (its game's wait), framed in the rect: the last failsafe.
static bool kf_plain(Models *m, const MatchDesc *d, s32 port, f32 t, f32 fade, s32 px, s32 py, s32 pw, s32 ph, u32 fb_w, u32 fb_h)
{
    if (!d || port < 0 || port >= SESSION_MAX_PLAYERS || !d->slot[port].active) return false;
    const s32 game = d->slot[port].game, kind = d->slot[port].kind, costume = d->slot[port].costume;
    const s32 w = ph * 3 / 4 < pw ? ph * 3 / 4 : pw, x = px + (pw - w) / 2;   // (a portrait's rect in the middle of the scene)
    theme_gate(m, d, port);
    bool drew = false;
    switch (game) {
    case MGAME_SSB64: {
        FighterEntry *fe = fighter(m, kind, costume);
        if (!fe) break;
        MeshView v;
        memset(&v, 0, sizeof v);
        f32 proj[16], view[16];
        const f32 wh = 760.0F, ww = wh * (f32)w / (f32)(ph > 0 ? ph : 1), gy1 = 226.0F;
        game_window_frustum(proj, 160.0F - ww * 0.5F, 160.0F + ww * 0.5F, gy1 - wh, gy1, 100.0F, 12800.0F);
        mesh_mat_lookat(view, (Vec3){ 0, 0, 1800 }, (Vec3){ 0, 0, 0 }, (Vec3){ 0, 1, 0 });
        mesh_mat_mul(v.view_proj, proj, view);
        memcpy(v.view, view, sizeof view);
        light_view(&v, 10.0F, 10.0F);
        preview_lift(MGAME_SSB64, &v);
        v.tint[0] = v.tint[1] = v.tint[2] = fade;
        mesh_viewport(x, py, w, ph, true);
        draw_fighter_at(m, fe, SSB64_DEMO_WAIT, t, (Vec3){ 0.0F, -350.0F, 0.0F }, 0.0F, ssb64_demo_scale(kind), &v);
        drew = true;
        break;
    }
    case MGAME_MELEE: drew = models_draw_melee_fighter_rect(m, kind, costume, MELEE_DEMO_SELECTED_WAIT, t, 0.0F, fade, x, py, w, ph); break;
    case MGAME_BRAWL: drew = models_draw_brawl_fighter_rect(m, kind, costume, BRAWL_DEMO_WAIT, t, 0.0F, fade, x, py, w, ph); break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH:
        drew = kind >= 0 && kind < SM4SH_NKINDS_V117 &&
               models_draw_sm4sh_demo_rect(m, kSm4shKindNamesV117[kind], costume, SM4SH_DEMO_WAIT, t, 0.0F, fade, x, py, w, ph);
        break;
#endif
    case MGAME_ULTIMATE:
        drew = kind >= 0 && kind < ULT_NKINDS && models_draw_ult_fighter_rect(m, kUltKindNames[kind], costume, "wait", t, 0.0F, fade, x, py, w, ph);
        break;
    default: break;
    }
    mesh_viewport_reset(fb_w, fb_h);
    m->theme_draw = true;
    return drew;
}

static void kf_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    const FSession *s = m->s;
    if (!s || (!m->kf_any_phase && s->st.phase != SESSION_RESULTS && s->st.phase != SESSION_CSS)) return;   // (the CSS: the results' ghost)
    const MatchDesc *d = &s->st.desc;
    s32 px, py, pw, ph;
    cmd_pixels(c, xform, fb_w, fb_h, &px, &py, &pw, &ph);
    if (pw <= 0 || ph <= 0) return;
    s32 att = (s32)(c->arg[1] & 0xFF), vic = (s32)((c->arg[1] >> 8) & 0xFF);
    const s32 src = (s32)((c->arg[1] >> 16) & 0xFF);
    const u32 t = c->arg[2] & 0xFFFFu;
    const f32 fu = (f32)t / (f32)VICTORY_FRAME_FADE_TICKS, fade = fu > 1.0F ? 1.0F : fu;
    const KfPose *pose = src == KF_SRC_PLAIN ? NULL : kf_store_find(s->kf, s->st.match_count, c->arg[0]);
    if (!pose && (src == KF_SRC_KILL || src == KF_SRC_LAND)) {   // (a moment the store lacks: the hit's earlier ones, AFTER -> IMPACT -> BEFORE)
        const s32 mo = (s32)((c->arg[2] >> 20) & 3u);
        const u32 before = kf_before_of(c->arg[0], mo);
        for (s32 m = mo - 1; m >= 0 && !pose; m--) pose = kf_store_find(s->kf, s->st.match_count, kf_moment_tick(before, m));
    }
    if (!pose && src != KF_SRC_PLAIN) pose = kf_store_find(s->kf, s->st.match_count, KF_TICK_FINAL), vic = 0xFF;   // the failsafes
    const MatchAssets *as = pose ? fsession_match_assets(s) : NULL;
    if (!pose || !as) {
        if (kf_plain(m, d, att, (f32)t, fade, px, py, pw, ph, fb_w, fb_h)) m->stats.draws++;
        return;
    }
    if (!s_kf_sim) s_kf_sim = calloc(1, sizeof *s_kf_sim);
    if (!s_kf_sim) return;
    Sim *ks = s_kf_sim;
    ks->magic = SIM_MAGIC;
    ks->assets = as;
    ks->entity_cap = FSESSION_ENTITY_CAP;
    World *w = &ks->world;
    kf_pose_world(pose, w);
    // which fighters: the attacker's and the victim's (DECIDED, or the final frame's: the nearest opponent), then
    // anyone near them
    f32 scale[SM_MAX_ENTITIES];
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        scale[i] = e->kind == SM_KIND_FIGHTER ? sm_game_scale(as, e->game, w->rules.xg_size) : 1.0F;
    }
    const Entity *ae = att < SESSION_MAX_PLAYERS ? player_active_c(w, att) : NULL;
    if (ae && ae->kind != SM_KIND_FIGHTER) ae = NULL;
    if (vic >= SESSION_MAX_PLAYERS && ae) {
        f32 best = 1e30F;
        const f32 ka = sm_game_scale(as, ae->game, w->rules.xg_size);
        for (s32 i = 0; i < w->nentities; i++) {
            const Entity *e = &w->entities[i];
            if (e->kind != SM_KIND_FIGHTER || e->fighter.port == att || e->fighter.port < 0) continue;
            f32 dx = e->posture.pos.x * scale[i] - ae->posture.pos.x * ka, dy = e->posture.pos.y * scale[i] - ae->posture.pos.y * ka;
            if (dx * dx + dy * dy < best) best = dx * dx + dy * dy, vic = e->fighter.port;
        }
    }
    bool show[SM_MAX_ENTITIES] = { false };
    KfBox pair = { { 0 }, { 0 }, false };
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_FIGHTER) continue;
        if (e->fighter.port == att || e->fighter.port == vic) show[i] = true, kf_body_box(e, scale[i], &pair);
    }
    if (!pair.any) {   // (nobody of theirs in the pose: everyone in it)
        for (s32 i = 0; i < w->nentities; i++)
            if (w->entities[i].kind == SM_KIND_FIGHTER) show[i] = true, kf_body_box(&w->entities[i], scale[i], &pair);
    }
    if (!pair.any) {
        if (kf_plain(m, d, att, (f32)t, fade, px, py, pw, ph, fb_w, fb_h)) m->stats.draws++;
        return;
    }
    KfBox box = pair;
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_FIGHTER || show[i]) continue;
        const f32 x = e->posture.pos.x * scale[i], y = e->posture.pos.y * scale[i], r = KF_OTHERS_RADIUS;
        if (x > pair.lo[0] - r && x < pair.hi[0] + r && y > pair.lo[1] - r && y < pair.hi[1] + r) show[i] = true, kf_body_box(e, scale[i], &box);
    }
    for (s32 i = 0; i < w->nentities; i++)
        if (w->entities[i].kind == SM_KIND_FIGHTER && !show[i]) w->entities[i].kind = SM_KIND_NONE;
    // the camera
    const f32 aspect = (f32)pw / (f32)ph, ty = tanf(KF_CAM_FOVY * 0.5F * DEG) / KF_CAM_MARGIN, tx = ty * aspect;
    const f32 yaw = (KF_CAM_YAW + s_kf_cam_dyaw) * DEG, pitch = (KF_CAM_PITCH + s_kf_cam_dpitch) * DEG;
    const Vec3 ctr = { (box.lo[0] + box.hi[0]) * 0.5F, (box.lo[1] + box.hi[1]) * 0.5F, (box.lo[2] + box.hi[2]) * 0.5F };
    const Vec3 back = { sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch) };   // from the fighters toward the eye
    const Vec3 right = { cosf(yaw), 0.0F, -sinf(yaw) };
    const Vec3 up = { -sinf(pitch) * sinf(yaw), cosf(pitch), -sinf(pitch) * cosf(yaw) };   // (back x right)
    f32 dist = KF_CAM_MIN_HALF / ty;
    for (int k = 0; k < 8; k++) {
        const Vec3 q = { ((k & 1) ? box.hi[0] : box.lo[0]) - ctr.x, ((k & 2) ? box.hi[1] : box.lo[1]) - ctr.y,
                         ((k & 4) ? box.hi[2] : box.lo[2]) - ctr.z };
        const f32 x = q.x * right.x + q.y * right.y + q.z * right.z, y = q.x * up.x + q.y * up.y + q.z * up.z;
        const f32 z = q.x * back.x + q.y * back.y + q.z * back.z;
        const f32 need = z + (fabsf(x) / tx > fabsf(y) / ty ? fabsf(x) / tx : fabsf(y) / ty);
        if (need > dist) dist = need;
    }
    const f32 hold = (f32)(t < VICTORY_FRAME_HOLD_TICKS ? t : VICTORY_FRAME_HOLD_TICKS) / (f32)VICTORY_FRAME_HOLD_TICKS;
    dist *= 1.0F - VICTORY_FRAME_PUSH * hold;
    MeshView cam;
    memset(&cam, 0, sizeof cam);
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, KF_CAM_FOVY, aspect, dist * 0.05F, dist * 4.0F + 400.0F);
    mesh_mat_lookat(view, (Vec3){ ctr.x + back.x * dist, ctr.y + back.y * dist, ctr.z + back.z * dist }, ctr, (Vec3){ 0, 1, 0 });
    if (s_kf_ovr.on) {   // (the light sphere's shadow cube: a camera of its own, the stored one stays the shot's)
        memcpy(view, s_kf_ovr.view, sizeof view);
        mesh_mat_perspective(proj, s_kf_ovr.fovy, aspect, s_kf_ovr.znear, s_kf_ovr.zfar);
    } else {
        s_kf_cam.ok = true, s_kf_cam.fovy = KF_CAM_FOVY, s_kf_cam.aspect = aspect;
        memcpy(s_kf_cam.view, view, sizeof view);
        s_kf_cam.ctr[0] = ctr.x, s_kf_cam.ctr[1] = ctr.y, s_kf_cam.ctr[2] = ctr.z;
    }
    mesh_mat_mul(cam.view_proj, proj, view);
    memcpy(cam.view, view, sizeof view);
    // the fighters, every game's own draw under its studio view; no colour overlays (the match's flashes are effects)
    ModelsOverlayFn ofn = m->overlay_fn;
    ModelsSkeletonFn sfn = m->skeleton_fn;
    m->overlay_fn = NULL, m->skeleton_fn = NULL;
    mesh_set_look(NULL);
    mesh_set_overlay(NULL);
    mesh_viewport(px, py, pw, ph, true);
    MeshView v;
    kf_studio_view(SM_GAME_SSB64, &cam, yaw, fade, sm_game_scale(as, SM_GAME_SSB64, w->rules.xg_size), &v);
    for (s32 i = 0; i < w->nentities; i++)
        if (w->entities[i].kind == SM_KIND_FIGHTER && w->entities[i].game == SM_GAME_SSB64) ssb64_draw_entity(m, w, d, NULL, 1.0F, i, &v);
    kf_studio_view(SM_GAME_MELEE, &cam, yaw, fade, sm_game_scale(as, SM_GAME_MELEE, w->rules.xg_size), &v);
    melee_draw_fighters(m, w, NULL, 1.0F, d, &v);
    kf_studio_view(SM_GAME_BRAWL, &cam, yaw, fade, sm_game_scale(as, SM_GAME_BRAWL, w->rules.xg_size), &v);
    brawl_draw_fighters(m, w, NULL, 1.0F, d, &v);
    kf_studio_view(SM_GAME_SM4SH, &cam, yaw, fade, sm_game_scale(as, SM_GAME_SM4SH, w->rules.xg_size), &v);
    sm4sh_draw_fighters(m, w, NULL, 1.0F, d, &v);
    kf_studio_view(SM_GAME_ULTIMATE, &cam, yaw, fade, sm_game_scale(as, SM_GAME_ULTIMATE, w->rules.xg_size), &v);
    ult_draw_fighters(m, w, NULL, 1.0F, d, &v);
    mesh_set_overlay(NULL);
    m->overlay_fn = ofn, m->skeleton_fn = sfn;
    m->theme_draw = true;
    m->stats.draws++;
    mesh_viewport_reset(fb_w, fb_h);
}

// The bumper studio's samples (killframe.h): the pose the session's store holds for World tick `tick` (src KF_SRC_*:
// LAND, DECIDED, KILL) drawn as the victory screen draws it, over the whole of the bound target (w x h), t results ticks in.
// False when nothing was drawn (the pose isn't kept, or the fighters' models are still loading).
// The next kill-frame samples are seen from this view (world -> eye, canonical units) instead of the pair's framing (the night light sphere's
// shadow cube); NULL: the framing again. The shot's own camera (models_kf_camera) is left as it was.
void models_kf_camera_override(const f32 view[16], f32 fovy, f32 znear, f32 zfar)
{
    s_kf_ovr.on = view != NULL;
    if (view) memcpy(s_kf_ovr.view, view, sizeof s_kf_ovr.view), s_kf_ovr.fovy = fovy, s_kf_ovr.znear = znear, s_kf_ovr.zfar = zfar;
}
bool models_kf_sample(Models *m, s32 src, u32 tick, s32 attacker, s32 victim, u32 t, u32 w, u32 h)
{
    UiCmd c;
    memset(&c, 0, sizeof c);
    c.x = -1.0F, c.y = -1.0F, c.w = 2.0F, c.h = 2.0F;
    c.id = UI_MODEL_KILL_FRAME;
    c.arg[0] = tick;
    c.arg[1] = (u32)(attacker & 0xFF) | (u32)(victim & 0xFF) << 8 | (u32)(src & 0xFF) << 16;
    c.arg[2] = (t & 0xFFFFu) | (t & (3u << 20));   // (the moment rides in t's bits 20-21, as the victory screen's command has it)
    const f32 xform[4] = { 1.0F, -1.0F, 0.0F, 0.0F };
    const u32 before = m->stats.draws;
    kf_scene(m, &c, xform, w, h);
    return m->stats.draws != before;
}

// --- the results screen's winner, run by its game's real fighter code (resactor.h) ---------------------------------------------------
// The actor's World (one fighter on its flat stage, stepped by the session each results tick from the winner's own pad) drawn by its game's own
// fighter draw under the studio view, in the tall box. The camera is CENTRED ON THE FIGHTER: its look-at point is the fighter's body centre every frame
// (the standing body's centre above the feet), at a fixed distance chosen from the standing body's size (the whole body fits the tall box, with a
// margin for what the hurtboxes leave out), so it can't drift and a jump or a walk keeps the fighter in the middle with the floor moving. Its yaw is the
// actor's (rescam.h: the slow orbit, the boost to the profile on input, the linger). Presentation only.
// The camera's two tunables, in standing heights (s_ra.h0): the floor on the half width the distance leaves room for (a run's stretch, a lunge), and how far
// the look-at point may drift toward the body's centre sideways from the fighter's own position.
#define RA_CAM_HALF_W 0.36F
#define RA_CAM_HALF_W_WIDE 0.50F    // (Melee's and SSB64's run is a long dash with the head thrown forward)
#define RA_CAM_LEAN 0.30F
static struct { u32 serial; s32 port; bool any, fx_init; f32 h0, hx, hz, cy_off, fx, fz; } s_ra;

static bool res_actor_scene(Models *m, s32 port, s32 px, s32 py, s32 pw, s32 ph, u32 fb_w, u32 fb_h)
{
    const FSession *s = m->s;
    s32 aport = -1;
    const Sim *as_sim = NULL;
    f32 yaw_deg = 0.0F;
    u32 serial = 0;
    if (s && s->st.phase == SESSION_RESULTS) {
        // the match's own World with the winner live in it (reslive.h), else the sandbox's one-fighter Sim (resactor.h)
        if (reslive_view(s, &as_sim, &aport, &yaw_deg, &serial)) serial |= 0x80000000u;
        else {
            as_sim = resactor_sim(s, &aport);
            if (as_sim && !resactor_camera(s, &yaw_deg, &serial)) as_sim = NULL;
        }
    }
    if (!as_sim || aport != port || pw <= 0 || ph <= 0) return false;
    const World *w = &as_sim->world;
    const MatchAssets *as = as_sim->assets;
    if (!as) return false;
    const MatchDesc *d = &s->st.desc;
    // the body: its extent now, in canonical units (every fighter body of the port: the bodies a player brings stand together)
    KfBox now = { { 0 }, { 0 }, false };
    const Entity *fe = NULL;
    GameId game = 0;
    f32 fk = 1.0F;
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_FIGHTER || e->fighter.port != aport) continue;
        const f32 k = sm_game_scale(as, e->game, w->rules.xg_size);
        kf_body_box(e, k, &now);
        if (!fe) fe = e, game = e->game, fk = k;
    }
    if (!now.any || !game || !fe) return false;
    // (the actor starts standing: the first body seen is the framing's anchor: the standing height, its reach, and where its centre sits above the feet)
    if (!s_ra.any || s_ra.serial != serial || s_ra.port != port) {
        s_ra.serial = serial, s_ra.port = port, s_ra.any = true, s_ra.fx_init = false;
        const f32 h0 = now.hi[1] - now.lo[1];
        // (the hurtboxes are the body, not the model: ears, a hat, a tail reach past them; SSB64's boxes are the tightest)
        const f32 head = (game == SM_GAME_SSB64 ? 1.0F : 0.14F) * h0, foot = 0.05F * h0;
        s_ra.h0 = h0 + head + foot;
        s_ra.hx = (now.hi[0] - now.lo[0]) * 0.5F, s_ra.hz = (now.hi[2] - now.lo[2]) * 0.5F;
        s_ra.cy_off = (now.lo[1] - foot + now.hi[1] + head) * 0.5F - fe->posture.pos.y * fk;
        if (getenv("SM_RES_FRAME")) fprintf(stderr, "res actor: base body y %.2f..%.2f x %.2f..%.2f z %.2f..%.2f (game %d, scale %.4f, pos y %.2f)\n", (double)now.lo[1], (double)now.hi[1], (double)now.lo[0], (double)now.hi[0], (double)now.lo[2], (double)now.hi[2], (int)game, (double)fk, (double)fe->posture.pos.y);
    }
    // the tall box is narrow: the whole standing body fits it with room to spare in height, but a run's stretch or a lunge needs width, so the distance is
    // the larger of the height's and a floor on the half width (RA_CAM_HALF_W standing heights), a little more than the standing body's own reach
    const f32 aspect = (f32)pw / (f32)ph, ty = tanf(KF_CAM_FOVY * 0.5F * DEG) / 1.10F, tx = ty * aspect;
    const f32 hy = s_ra.h0 * 0.5F;
    const f32 rh = fmaxf(sqrtf(s_ra.hx * s_ra.hx + s_ra.hz * s_ra.hz), (game == SM_GAME_MELEE || game == SM_GAME_SSB64 ? RA_CAM_HALF_W_WIDE : RA_CAM_HALF_W) * s_ra.h0);
    f32 dist = fmaxf(hy / ty, rh / tx) + 0.1F * rh;
    if (dist < KF_CAM_MIN_HALF / ty) dist = KF_CAM_MIN_HALF / ty;
    // the look-at point: the fighter's own position, drifting toward the body's centre sideways (a run's lean, a lunge) by at most RA_CAM_LEAN of its height,
    // eased: it can't wander off the fighter, and it moves with the fighter exactly (the clamp is about the fighter, not about the last frame)
    const f32 px_ = fe->posture.pos.x * fk, pz_ = fe->posture.pos.z * fk, lim = RA_CAM_LEAN * s_ra.h0;
    f32 bx = (now.lo[0] + now.hi[0]) * 0.5F, bz = (now.lo[2] + now.hi[2]) * 0.5F;
    bx = fminf(fmaxf(bx, px_ - lim), px_ + lim), bz = fminf(fmaxf(bz, pz_ - lim), pz_ + lim);
    if (!s_ra.fx_init) s_ra.fx = bx, s_ra.fz = bz, s_ra.fx_init = true;
    s_ra.fx += (bx - s_ra.fx) * 0.15F, s_ra.fz += (bz - s_ra.fz) * 0.15F;
    s_ra.fx = fminf(fmaxf(s_ra.fx, px_ - lim), px_ + lim), s_ra.fz = fminf(fmaxf(s_ra.fz, pz_ - lim), pz_ + lim);
    const Vec3 ctr = { s_ra.fx, fe->posture.pos.y * fk + s_ra.cy_off, s_ra.fz };
    if (getenv("SM_RES_FRAME")) fprintf(stderr, "res actor: ctr %.1f %.1f %.1f dist %.1f yaw %.1f h0 %.1f tick %u state %d\n", (double)ctr.x, (double)ctr.y, (double)ctr.z, (double)dist, (double)yaw_deg, (double)s_ra.h0, (unsigned)s->st.timer, (int)fe->sm.id);
    const f32 yaw = yaw_deg * DEG, pitch = 5.0F * DEG;
    const Vec3 back = { sinf(yaw) * cosf(pitch), sinf(pitch), cosf(yaw) * cosf(pitch) };
    MeshView cam;
    memset(&cam, 0, sizeof cam);
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, KF_CAM_FOVY, aspect, dist * 0.05F, dist * 4.0F + 400.0F);
    mesh_mat_lookat(view, (Vec3){ ctr.x + back.x * dist, ctr.y + back.y * dist, ctr.z + back.z * dist }, ctr, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(cam.view_proj, proj, view);
    memcpy(cam.view, view, sizeof view);
    ModelsOverlayFn ofn = m->overlay_fn;
    ModelsSkeletonFn sfn = m->skeleton_fn;
    // the live World's own effects drive the fighters' flashes and glows and SSB64's colour-animation skeletons (the sandbox's World is another's: none)
    const bool live = as_sim == &s->sim;
    if (!live) m->overlay_fn = NULL, m->skeleton_fn = NULL;
    mesh_set_look(NULL);
    mesh_set_overlay(NULL);
    mesh_viewport(px, py, pw, ph, true);
    MeshView v;
    const f32 gk = sm_game_scale(as, game, w->rules.xg_size);
    kf_studio_view(game, &cam, yaw, 1.0F, gk, &v);
    switch (game) {
    case SM_GAME_SSB64:
        for (s32 i = 0; i < w->nentities; i++)
            if (w->entities[i].kind == SM_KIND_FIGHTER && w->entities[i].game == SM_GAME_SSB64) ssb64_draw_entity(m, w, d, NULL, 1.0F, i, &v);
        break;
    case SM_GAME_MELEE: melee_draw_fighters(m, w, NULL, 1.0F, d, &v); break;
    case SM_GAME_BRAWL: brawl_draw_fighters(m, w, NULL, 1.0F, d, &v); break;
    case SM_GAME_SM4SH: sm4sh_draw_fighters(m, w, NULL, 1.0F, d, &v); break;
    case SM_GAME_ULTIMATE: ult_draw_fighters(m, w, NULL, 1.0F, d, &v); break;
    default: break;
    }
    if (live) {   // the winner's articles (the match scene's draws: draw_fighters_all) and the effects over them
        switch (game) {
        case SM_GAME_SSB64: ssb64_draw_weapons(m, w, NULL, 1.0F, &v); break;
        case SM_GAME_MELEE: melee_draw_items(m, w, NULL, 1.0F, d, &v); break;
        case SM_GAME_BRAWL: brawl_draw_articles(m, w, NULL, 1.0F, d, &v); break;
        case SM_GAME_SM4SH: sm4sh_draw_articles(m, w, NULL, 1.0F, d, &v); break;
        case SM_GAME_ULTIMATE:
            ult_draw_articles(m, w, NULL, 1.0F, d, &v);
            if (w->pieces.n) ult_draw_pickel_pieces(m, w, d, &v);
            break;
        default: break;
        }
        if (m->effects_fn) {   // the box camera in the World's own units (the effects' billboards take the view's axes as unit vectors: eye space in game units)
            const f32 ik = gk > 0.0F ? 1.0F / gk : 1.0F;
            const Vec3 eye = { ctr.x + back.x * dist, ctr.y + back.y * dist, ctr.z + back.z * dist };
            f32 vg[16], pg[16];
            mesh_mat_perspective(pg, KF_CAM_FOVY, aspect, dist * 0.05F * ik, (dist * 4.0F + 400.0F) * ik);
            mesh_mat_lookat(vg, (Vec3){ eye.x * ik, eye.y * ik, eye.z * ik }, (Vec3){ ctr.x * ik, ctr.y * ik, ctr.z * ik }, (Vec3){ 0, 1, 0 });
            m->effects_fn(m->effects_user, s, vg, pg, (u32)pw, (u32)ph);
        }
    }
    mesh_set_overlay(NULL);
    m->overlay_fn = ofn, m->skeleton_fn = sfn;
    m->theme_draw = true;
    m->stats.draws++;
    mesh_viewport_reset(fb_w, fb_h);
    return true;
}

// The camera of the last kill-frame scene (canonical units): its view matrix (world -> eye, column-major), vertical field of
// view, aspect and the point it looks at (the shown fighters' centre).
bool models_kf_camera(f32 view[16], f32 *fovy, f32 *aspect, f32 ctr[3])
{
    if (!s_kf_cam.ok) return false;
    memcpy(view, s_kf_cam.view, sizeof s_kf_cam.view);
    *fovy = s_kf_cam.fovy, *aspect = s_kf_cam.aspect;
    memcpy(ctr, s_kf_cam.ctr, sizeof s_kf_cam.ctr);
    return true;
}


// The bumper studio's screen-space material: the stage of the session's match as the kill frame's own camera sees it (the
// fighters hidden), drawn into the bound target (w x h) for the view matrix models_kf_camera gave (world -> eye, canonical
// units). *k_out: the stage game's scale (canonical units per game unit): eye-space positions a capture reads here are in
// game units and want multiplying by it. False: the stage isn't ready or the match has none.
static bool stage_screen_core(Models *m, const FSession *s, const World *wd, const f32 view[16], f32 fovy, f32 aspect, u32 w, u32 h, f32 *k_out)
{
    const MatchAssets *as = fsession_match_assets(s);
    if (!as || !as->stage_game) return false;
    const f32 k = sm_game_scale(as, as->stage_game, wd->rules.xg_size);
    if (!(k > 0.0F)) return false;
    const f32 tx = view[12], ty = view[13], tz = view[14];
    const Vec3 eye = { -(view[0] * tx + view[1] * ty + view[2] * tz) / k, -(view[4] * tx + view[5] * ty + view[6] * tz) / k,
                       -(view[8] * tx + view[9] * ty + view[10] * tz) / k };
    CameraPersp cam = { eye, { eye.x - view[2], eye.y - view[6], eye.z - view[10] }, fovy };
    const bool was_on = s_game_cam.on;
    const CameraPersp was_cam = s_game_cam.cam;
    const f32 was_aspect = s_game_cam.aspect;
    s_game_cam.on = true, s_game_cam.cam = cam, s_game_cam.aspect = aspect;
    m->s = s;
    s_probe_hide = true;
    s_stage_world = wd == &s->sim.world ? NULL : wd;
    const bool drew = draw_stage_scene(m, s, s->st.desc.stage, NULL, 1.0F, (Vec2){ 0, 0 }, (Vec2){ 1, 1 }, 1.0F, w, h);
    s_stage_world = NULL;
    s_probe_hide = false;
    s_game_cam.on = was_on, s_game_cam.cam = was_cam, s_game_cam.aspect = was_aspect;
    mesh_viewport_reset(w, h);
    if (k_out) *k_out = k;
    return drew;
}

// The same in the results (the night victory screen's picture): the stage drawn from the World the last models_kf_sample posed (its tick: the
// stage's own animation clock), the fighters hidden. False without a kill-frame scene before it, or while the stage isn't ready.
bool models_kf_stage_screen(Models *m, const FSession *s, const f32 view[16], f32 fovy, f32 aspect, u32 w, u32 h, f32 *k_out)
{
    if (!m || !s || !s_kf_sim || s_kf_sim->magic != SIM_MAGIC || !s_kf_cam.ok) return false;
    return stage_screen_core(m, s, &s_kf_sim->world, view, fovy, aspect, w, h, k_out);
}

// The night scenes (app/nightscene.h): a World of the session's match (a Sim bound to the match's own assets) drawn on the session's stage
// with its fighters, from a camera of its own (the stage's units), into the bound target (w x h). which: 0 everything, 1 the stage alone,
// 2 the fighters alone. False: nothing drew (the stage still loads).
static bool draw_scene_world_si(Models *m, const FSession *s, s32 si, const World *wd, const World *prev, f32 alpha, const CameraPersp *cam, f32 aspect, u32 w,
                                u32 h, s32 which, f32 unit_scale, Vec2 cam_center, Vec2 cam_half);
bool models_draw_scene_world_sc(Models *m, const FSession *s, const World *wd, const World *prev, f32 alpha, const CameraPersp *cam, f32 aspect, u32 w,
                                u32 h, s32 which, f32 unit_scale, Vec2 cam_center, Vec2 cam_half)
{
    return s ? draw_scene_world_si(m, s, s->st.desc.stage, wd, prev, alpha, cam, aspect, w, h, which, unit_scale, cam_center, cam_half) : false;
}

bool models_draw_stage_world(Models *m, const FSession *s, s32 si, const World *wd, const CameraPersp *cam, f32 aspect, u32 w, u32 h, f32 unit_scale)
{
    return draw_scene_world_si(m, s, si, wd, NULL, 1.0F, cam, aspect, w, h, 1, unit_scale, (Vec2){ 0, 0 }, (Vec2){ 1, 1 });
}

bool models_draw_fighters_over(Models *m, const FSession *s, const World *prev, f32 alpha, const CameraPersp *cam, f32 aspect, u32 w, u32 h, f32 unit_scale,
                               Vec2 cam_center, Vec2 cam_half)
{
    if (!m || !s) return false;
    const bool was = s_stage_hidden;
    s_stage_hidden = true;
    mesh_set_suppress(true);   // (the stage's meshes from the first draw: draw_fighters_all lifts it for the fighters)
    const bool drew = draw_scene_world_si(m, s, s->st.desc.stage, &s->sim.world, prev, alpha, cam, aspect, w, h, 2, unit_scale, cam_center, cam_half);
    s_stage_hidden = was;
    mesh_set_suppress(false);
    return drew;
}

static bool draw_scene_world_si(Models *m, const FSession *s, s32 si, const World *wd, const World *prev, f32 alpha, const CameraPersp *cam, f32 aspect, u32 w,
                                u32 h, s32 which, f32 unit_scale, Vec2 cam_center, Vec2 cam_half)
{
    if (!m || !s || !wd || !cam) return false;
    const bool was_on = s_game_cam.on, was_hidden = s_stage_hidden;
    const CameraPersp was_cam = s_game_cam.cam;
    const f32 was_aspect = s_game_cam.aspect;
    s_game_cam.on = true, s_game_cam.cam = *cam, s_game_cam.aspect = aspect;
    m->s = s;
    s_probe_hide = which == 1;
    s_stage_hidden = which >= 2 || was_hidden;
    s_no_articles = which == 3;
    s_stage_world = wd == &s->sim.world ? NULL : wd;
    const bool drew = draw_stage_scene(m, s, si, prev, alpha, cam_center, cam_half, unit_scale > 0.0F ? unit_scale : 1.0F, w, h);
    s_stage_world = NULL;
    s_probe_hide = false;
    s_stage_hidden = was_hidden;
    s_no_articles = false;
    mesh_set_suppress(fighters_only());   // (the fighters-alone pass leaves the stage suppressed: draw_fighters_all's last word)
    s_game_cam.on = was_on, s_game_cam.cam = was_cam, s_game_cam.aspect = was_aspect;
    mesh_viewport_reset(w, h);
    return drew;
}

bool models_draw_scene_world(Models *m, const FSession *s, const World *wd, const World *prev, f32 alpha, const CameraPersp *cam, f32 aspect, u32 w,
                             u32 h, s32 which)
{
    return models_draw_scene_world_sc(m, s, wd, prev, alpha, cam, aspect, w, h, which, 1.0F, (Vec2){ 0, 0 }, (Vec2){ 1, 1 });
}

static void image_hook(void *user, const UiCmd *c, const f32 xform[4])
{
    Models *m = user;
    const bool pic = c->id >= UI_IMG_APP_PIC(0) && c->id <= UI_IMG_APP_PIC(0x7FF);
    MeshImage *img = pic ? (m->pic_fn ? m->pic_fn(m->pic_user, c->id - UI_IMG_APP_PIC(0)) : NULL) : image(m, c->id);
    if (!img) return;
    if (c->arg[0] & UI_IMGF_OVERFLOW) {   // the painted part of the render, whole, where the window puts it: past the cell's rect
        u32 w, h;
        mesh_image_size(img, &w, &h);
        ArtFaceParams ap;
        memset(&ap, 0, sizeof ap);
        ap.face[0] = ap.face[1] = ap.target[0] = ap.target[1] = 0.5F, ap.zoom = 1.0F;
        const u32 bid = c->id & ~UI_IMG_OVERFLOW;
        if (m->art_faces && bid >= 0x4800u) {
            ArtFaceParams q;
            if (artfaces_for_kind(m->art_faces, (s32)((bid - 0x4800u) / 8u), (s32)((bid - 0x4800u) % 8u), &q)) ap = q;
        }
        f32 uw[4];
        artface_window(&ap, (f32)(w ? w : 1) / (f32)(h ? h : 1), c->h > 0.0F ? c->w / c->h : 0.0F, uw);
        const f32 sw = uw[2] - uw[0], sh = uw[3] - uw[1];
        if (sw <= 0.0F || sh <= 0.0F) return;
        const f32 ux0 = c->x + (0.0F - uw[0]) / sw * c->w, ux1 = c->x + (1.0F - uw[0]) / sw * c->w;
        const f32 uy0 = c->y + (0.0F - uw[1]) / sh * c->h, uy1 = c->y + (1.0F - uw[1]) / sh * c->h;
        const f32 oc[4] = { ux0 * xform[0] + xform[2], uy0 * xform[1] + xform[3], ux1 * xform[0] + xform[2], uy1 * xform[1] + xform[3] };
        const f32 ouv[4] = { 0, 0, 1, 1 };
        const f32 otint[4] = { (f32)(c->rgba & 0xFF) / 255.0F, (f32)((c->rgba >> 8) & 0xFF) / 255.0F, (f32)((c->rgba >> 16) & 0xFF) / 255.0F,
                               (f32)(c->rgba >> 24) / 255.0F };
        mesh_image_draw(img, oc, ouv, otint);
        return;
    }
    f32 x0 = c->x * xform[0] + xform[2], x1 = (c->x + c->w) * xform[0] + xform[2];
    f32 y0 = c->y * xform[1] + xform[3], y1 = (c->y + c->h) * xform[1] + xform[3];
    const f32 clip[4] = { x0, y0, x1, y1 };
    f32 uv[4] = { 0, 0, 1, 1 };
    MeshImage *grad = NULL;
    if (c->arg[0] & UI_IMGF_GRADIENT)
        for (int i = 0; i < MAX_IMAGES && !grad; i++)
            if (m->img[i].used && m->img[i].img == img) grad = m->img[i].grad;
    if (grad) {   // the poster layout's fill: a gradient of the art's average colour
        const f32 white4[4] = { 1, 1, 1, 1 };
        mesh_image_draw(grad, clip, uv, white4);
    } else if (c->arg[0] & UI_IMGF_BACKDROP) {
        u32 b = c->arg[1];
        const f32 bt[4] = { (f32)(b & 0xFF) / 255.0F, (f32)((b >> 8) & 0xFF) / 255.0F, (f32)((b >> 16) & 0xFF) / 255.0F,
                            (f32)(b >> 24) / 255.0F };
        mesh_image_draw(m->white, clip, uv, bt);
    }
    if (c->arg[0] & UI_IMGF_COVER) { // crop (centred) to the rect's aspect (UI units are square on screen)
        u32 w, h;
        mesh_image_size(img, &w, &h);
        f32 ra = c->h > 0.0F ? c->w / c->h : 0.0F, ia = (f32)(w ? w : 1) / (f32)(h ? h : 1);
        if (ra > 0.0F && ia > ra) uv[0] = 0.5F - 0.5F * ra / ia, uv[2] = 0.5F + 0.5F * ra / ia;
        else if (ra > 0.0F && ia < ra) uv[1] = 0.5F - 0.5F * ia / ra, uv[3] = 0.5F + 0.5F * ia / ra;
    }
    f32 dclip[4] = { clip[0], clip[1], clip[2], clip[3] };
    if (c->arg[0] & UI_IMGF_CONTAIN) { // shrink the drawn rect (centred) to the image's aspect
        u32 w, h;
        mesh_image_size(img, &w, &h);
        f32 ra = c->h > 0.0F ? c->w / c->h : 0.0F, ia = (f32)(w ? w : 1) / (f32)(h ? h : 1);
        f32 cx = (clip[0] + clip[2]) * 0.5F, cy = (clip[1] + clip[3]) * 0.5F;
        if (ra > 0.0F && ia < ra) dclip[0] = cx + (clip[0] - cx) * ia / ra, dclip[2] = cx + (clip[2] - cx) * ia / ra;
        else if (ra > 0.0F && ia > ra) dclip[1] = cy + (clip[1] - cy) * ra / ia, dclip[3] = cy + (clip[3] - cy) * ra / ia;
    }
    if ((c->arg[0] & UI_IMGF_FACE) && m->art_faces && c->id >= 0x4800u) {   // the render's window centred on its face (import/artfaces.h)
        ArtFaceParams ap;
        if (artfaces_for_kind(m->art_faces, (s32)((c->id - 0x4800u) / 8u), (s32)((c->id - 0x4800u) % 8u), &ap)) {
            u32 w, h;
            mesh_image_size(img, &w, &h);
            artface_window(&ap, (f32)(w ? w : 1) / (f32)(h ? h : 1), c->h > 0.0F ? c->w / c->h : 0.0F, uv);
            artface_fit(uv, dclip);
        }
    }
    if (c->arg[0] & UI_IMGF_FLIP_X) { f32 t = uv[0]; uv[0] = uv[2], uv[2] = t; }
    if (c->id == UI_IMG_CSS_BG) { // the stone wallpaper tiles (ref: mnPlayersVSMakeWallpaper: wrapped)
        u32 w, h;
        mesh_image_size(img, &w, &h);
        uv[2] = c->w / (f32)(w ? w : 1) * 4.0F;
        uv[3] = c->h / (f32)(h ? h : 1) * 4.0F;
    }
    const f32 tint[4] = { (f32)(c->rgba & 0xFF) / 255.0F, (f32)((c->rgba >> 8) & 0xFF) / 255.0F,
                          (f32)((c->rgba >> 16) & 0xFF) / 255.0F, (f32)(c->rgba >> 24) / 255.0F };
    mesh_image_draw(img, dclip, uv, tint);
}

// --- the select screen's portraits (UI_CMD_PORTRAIT) ------------------------------------------------

const char *const kPortraitEffectNames[MODELS_PORTRAIT_EFFECTS] = { "OFF", "HUE CYCLE", "SKIN CYCLE", "RIM GLOW", "ALL" };

void models_set_portraits(Models *m, s32 effect, bool game_art)
{
    if (!m) return;
    m->portrait_effect = effect >= 0 && effect < MODELS_PORTRAIT_EFFECTS ? effect : MODELS_PORTRAIT_OFF;
    m->portrait_game_art = game_art;
}

void models_set_portrait_clock(Models *m, f64 seconds)
{
    if (m) m->portrait_clock = seconds;
}

static int portrait_worker(void *user)
{
    PortraitWorker *w = user;
    SDL_LockMutex(w->mu);
    for (;;) {
        while (w->state != 1 && !w->quit) SDL_WaitCondition(w->cv, w->mu);
        if (w->quit) break;
        SDL_UnlockMutex(w->mu);
        portrait_job_run(&w->job);
        SDL_LockMutex(w->mu);
        w->state = 2;
    }
    SDL_UnlockMutex(w->mu);
    return 0;
}

static void portraits_destroy(Models *m)
{
    PortraitWorker *w = &m->pw;
    if (w->thread) {
        SDL_LockMutex(w->mu);
        w->quit = true;
        SDL_SignalCondition(w->cv);
        SDL_UnlockMutex(w->mu);
        SDL_WaitThread(w->thread, NULL);
        SDL_DestroyCondition(w->cv);
        SDL_DestroyMutex(w->mu);
    }
    if (w->state) portrait_job_free(&w->job);
    for (int i = 0; i < MAX_PORTRAITS; i++) imgarray_destroy(m->pe[i].arr);
}

// A portrait's game (MGAME_*) as its importer lock domain (SmGame). Every portrait call that reaches
// a game's loaders (the costume count, the cache key's source fingerprint, the source art) holds it,
// and skips to the next frame while an importer thread has the game.
#define PORTRAIT_DOMAIN(game) ((s32)(game) + 1)

static PortraitEntry *portrait_entry(Models *m, s32 game, s32 kind, bool create)
{
    PortraitEntry *free_e = NULL;
    for (int i = 0; i < MAX_PORTRAITS; i++) {
        PortraitEntry *e = &m->pe[i];
        if (e->used && e->game == game && e->kind == kind) return e;
        if (!e->used && !free_e) free_e = e;
    }
    // the costume count reads the game's data: under its importer lock (busy: the cell art this frame)
    if (!create || !free_e || !lock_try(m, PORTRAIT_DOMAIN(game))) return NULL;
    memset(free_e, 0, sizeof *free_e);
    free_e->used = true;
    free_e->game = game, free_e->kind = kind;
    free_e->nlayers = portrait_costumes(game, kind);
    lock_release(m, PORTRAIT_DOMAIN(game));
    if (free_e->nlayers == 0) free_e->failed = 0xFFFF;
    return free_e;
}

static f64 now_ms(void) { return (f64)SDL_GetTicksNS() * 1e-6; }

static void portrait_upload(Models *m, PortraitEntry *e, s32 layer, const RmImage *im)
{
    if (!e->arr) {
        e->arr = imgarray_create(PORTRAIT_W, PORTRAIT_H, (u32)e->nlayers);
        if (!e->arr) {
            e->failed = 0xFFFF;
            return;
        }
        m->stats.gpu_bytes += imgarray_bytes(e->arr);
        m->stats.portrait_bytes += imgarray_bytes(e->arr);
        m->stats.portrait_arrays++;
    }
    imgarray_set_layer(e->arr, (u32)layer, im->rgba);
    e->loaded |= (u16)(1u << layer);
    m->stats.portrait_layers++;
}

// The next layer to fill: asked-for layers first, then costume 0 of every fighter on screen, then
// (for the skin cycle) the rest. -1 if none; *e receives its entry.
static s32 portrait_next(Models *m, PortraitEntry **out, bool skip_missing)
{
    bool all = m->portrait_effect == MODELS_PORTRAIT_SKINS || m->portrait_effect == MODELS_PORTRAIT_ALL;
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < MAX_PORTRAITS; i++) {
            PortraitEntry *e = &m->pe[i];
            if (!e->used || e->frame + 2 < m->frame) continue;
            u16 open = (u16)~(e->loaded | e->failed | (skip_missing ? e->missing : 0));
            u16 cand = pass == 0 ? e->want : pass == 1 ? 1u : all ? 0xFFFFu : 0u;
            // costume 0 first: the others build on its crop
            if (pass == 0 && (cand & open) && !(e->loaded & 1u) && (open & 1u)) cand = 1u;
            cand &= open;
            for (s32 l = 0; l < e->nlayers; l++)
                if (cand >> l & 1u) {
                    *out = e;
                    return l;
                }
        }
    return -1;
}


// Once a frame: a finished job stored and uploaded, cached layers read back and uploaded within the
// frame's budget, and the next missing layer handed to the worker.
static void portraits_pump(Models *m)
{
    PortraitWorker *w = &m->pw;
    if (w->thread) {
        SDL_LockMutex(w->mu);
        int st = w->state;
        SDL_UnlockMutex(w->mu);
        if (st == 2 && lock_try(m, PORTRAIT_DOMAIN(w->job.game))) {
            s32 dom = PORTRAIT_DOMAIN(w->job.game);
            PortraitJob *j = &w->job;
            PortraitEntry *e = portrait_entry(m, j->game, j->kind, false);
            PortraitAdjust now = portrait_adjust_for(j->game, j->kind, j->costume);
            if (j->ok && portrait_adjust_hash(&now) != portrait_adjust_hash(&j->adj)) {   // the parameters changed meanwhile:
                portrait_job_store(j);                                                      // looked up again
            } else if (j->ok) {
                portrait_job_store(j);
                if (e) portrait_upload(m, e, j->costume, &j->layer);
            } else if (e) {
                e->failed |= (u16)(1u << j->costume);
            }
            if (e) e->missing &= (u16)~(1u << j->costume);
            portrait_job_free(j);
            w->state = 0;
            lock_release(m, dom);
        }
    }
    if (m->portrait_game_art) return;
    f64 t0 = now_ms();
    for (int n = 0; n < 64 && now_ms() - t0 < PORTRAIT_BUDGET_MS; n++) {
        PortraitEntry *e;
        s32 l = portrait_next(m, &e, true);
        if (l < 0 || !lock_try(m, PORTRAIT_DOMAIN(e->game))) break;
        RmImage im;
        PortraitCached pc = portrait_cached(e->game, e->kind, l, &im, NULL);
        lock_release(m, PORTRAIT_DOMAIN(e->game));
        if (pc == PORTRAIT_HIT) {
            portrait_upload(m, e, l, &im);
            rm_image_free(&im);
        } else if (pc == PORTRAIT_ABSENT) {
            e->failed |= (u16)(1u << l);
        } else {
            e->missing |= (u16)(1u << l);
        }
    }
    // a missing layer to the worker (its source art is read here: one image pair a frame at most)
    if (w->state != 0) return;
    PortraitEntry *e = NULL;
    s32 l = -1;
    for (int i = 0; i < MAX_PORTRAITS && l < 0; i++) {
        PortraitEntry *c = &m->pe[i];
        if (!c->used || c->frame + 2 < m->frame || !c->missing) continue;
        u16 miss = c->missing & (u16)~(c->loaded | c->failed);
        // costume 0 before the others (they build on its crop)
        if ((miss & (u16)~1u) && !(c->loaded & 1u)) {
            if (!(miss & 1u)) continue;
            miss = 1u;
        }
        for (s32 k = 0; k < c->nlayers; k++)
            if (miss >> k & 1u) {
                e = c, l = k;
                break;
            }
    }
    if (l < 0) return;
    if (!w->thread) {
        w->mu = SDL_CreateMutex();
        w->cv = SDL_CreateCondition();
        w->thread = SDL_CreateThread(portrait_worker, "portraits", w);
        if (!w->thread) {
            SDL_Log("models: portrait worker failed to start: %s", SDL_GetError());
            e->failed |= (u16)(1u << l);
            return;
        }
    }
    if (!lock_try(m, PORTRAIT_DOMAIN(e->game))) return;
    bool ok = portrait_job_prepare(&w->job, e->game, e->kind, l);
    if (!ok) {
        portrait_job_free(&w->job);
        portrait_store_absent(e->game, e->kind, l);
    }
    lock_release(m, PORTRAIT_DOMAIN(e->game));
    if (!ok) {
        e->failed |= (u16)(1u << l);
        e->missing &= (u16)~(1u << l);
        return;
    }
    SDL_LockMutex(w->mu);
    w->state = 1;
    SDL_SignalCondition(w->cv);
    SDL_UnlockMutex(w->mu);
}

void models_portraits_reset(Models *m)
{
    if (!m) return;
    for (int i = 0; i < MAX_PORTRAITS; i++) {   // (the arrays stay: the layers are refilled in place)
        PortraitEntry *e = &m->pe[i];
        e->loaded = e->failed = e->missing = 0;
    }
}

s32 models_portraits_pending(const Models *m)
{
    if (!m || m->portrait_game_art) return 0;
    bool all = m->portrait_effect == MODELS_PORTRAIT_SKINS || m->portrait_effect == MODELS_PORTRAIT_ALL;
    s32 n = 0;
    for (int i = 0; i < MAX_PORTRAITS; i++) {
        const PortraitEntry *e = &m->pe[i];
        if (!e->used || e->frame + 2 < m->frame) continue;
        u16 want = (u16)(e->want | 1u | (all ? 0xFFFFu : 0u));
        for (s32 l = 0; l < e->nlayers; l++) n += (want >> l & 1u) && !((e->loaded | e->failed) >> l & 1u);
    }
    return n;
}

// The game's own cell art for a costume (the portrait setting "game art", and the stand-in until a
// layer is on the GPU).
static u32 portrait_cell_art(s32 game, s32 kind, s32 layer)
{
    switch (game) {
    case MGAME_BRAWL: return UI_IMG_BRAWL_PORTRAIT((u32)kind);
    case MGAME_SM4SH: return UI_IMG_SM4SH_ICON((u32)kind, (u32)layer);
    case MGAME_ULTIMATE: return UI_IMG_ULT_ICON((u32)kind, (u32)layer);
    case MGAME_MELEE: return UI_IMG_MELEE_PORTRAIT((u32)kind);
    case MGAME_SSB64: return UI_IMG_PORTRAIT((u32)kind);
    default: return 0;
    }
}

static void portrait_hook(void *user, const UiCmd *c, const f32 xform[4])
{
    Models *m = user;
    s32 game = (s32)(c->id & 0xFF), kind = (s32)(c->id >> 8), layer = (s32)(c->arg[0] & 0xFF);
    u32 flags = (c->arg[0] >> 8) & 0xFF;
    PortraitEntry *e = portrait_game(game) ? portrait_entry(m, game, kind, true) : NULL;
    if (e) {
        e->frame = m->frame;
        if ((flags & (UI_PORTRAITF_HOVER | UI_PORTRAITF_LOCK)) && layer < e->nlayers) e->want |= (u16)(1u << layer);
    }
    MeshImage *timg = (flags & UI_PORTRAITF_THEME) && m->s ? themeart_image(m, m->s->content, game, kind, MODELS_ART_CELL) : NULL;
    if (timg) {   // the room theme's costume (FRONTEND §3.18): costume 0 recoloured, straight alpha
        f32 clip[4] = { c->x * xform[0] + xform[2], c->y * xform[1] + xform[3], (c->x + c->w) * xform[0] + xform[2], (c->y + c->h) * xform[1] + xform[3] };
        const f32 uv[4] = { 0, 0, 1, 1 };
        u32 b = c->arg[1];
        const f32 bt[4] = { (f32)(b & 0xFF) / 255.0F, (f32)((b >> 8) & 0xFF) / 255.0F, (f32)((b >> 16) & 0xFF) / 255.0F, (f32)(b >> 24) / 255.0F };
        mesh_image_draw(m->white, clip, uv, bt);
        f32 k = (flags & UI_PORTRAITF_DIM) ? 0.55F : 1.0F;
        const f32 tint[4] = { k, k, k, 1.0F };
        mesh_image_draw(timg, clip, uv, tint);
        m->stats.draws++;
        return;
    }
    bool use = e && e->arr && !m->portrait_game_art && (e->loaded & 1u);
    if (!use) {
        // the game's own cell art, as the select screen drew it before (a costume's where the game has one)
        UiCmd ic = *c;
        ic.kind = UI_CMD_IMAGE;
        ic.id = portrait_cell_art(game, kind, e && layer < e->nlayers && !portrait_one_cell(game) ? layer : 0);
        ic.rgba = (flags & UI_PORTRAITF_DIM) ? ui_rgba(90, 90, 90, 255) : ui_rgba(255, 255, 255, 255);
        ic.arg[0] = UI_IMGF_BACKDROP;
        ic.arg[1] = c->arg[1];
        image_hook(m, &ic, xform);
        return;
    }
    ImgArrayDraw d;
    memset(&d, 0, sizeof d);
    d.clip[0] = c->x * xform[0] + xform[2], d.clip[2] = (c->x + c->w) * xform[0] + xform[2];
    d.clip[1] = c->y * xform[1] + xform[3], d.clip[3] = (c->y + c->h) * xform[1] + xform[3];
    d.uv[2] = d.uv[3] = 1.0F;
    s32 shown = layer < e->nlayers && (e->loaded >> layer & 1u) ? layer : 0;
    d.layer_a = d.layer_b = (f32)shown;
    f64 t = m->portrait_clock >= 0.0 ? m->portrait_clock : (f64)SDL_GetTicksNS() * 1e-9;
    s32 fx = m->portrait_effect;
    bool active = (flags & (UI_PORTRAITF_HOVER | UI_PORTRAITF_LOCK)) != 0;
    // a ripple across the grid: the phase runs with the cell's position (UI units)
    f64 phase = (f64)c->x * 0.045 + (f64)c->y * 0.03;
    // a hovered or locked cell shows its costume as it is
    if ((fx == MODELS_PORTRAIT_HUE || fx == MODELS_PORTRAIT_ALL) && !active) d.hue = (f32)fmod(t * 1.6 - phase, 6.283185307);
    if ((fx == MODELS_PORTRAIT_SKINS || fx == MODELS_PORTRAIT_ALL) && !active) {
        s32 have[PORTRAIT_MAX_COSTUMES], n = 0;
        for (s32 l = 0; l < e->nlayers; l++)
            if (e->loaded >> l & 1u) have[n++] = l;
        if (n > 1) {
            f64 u = t / 2.2 + phase * 0.12;
            f64 i = floor(u), f = u - i;
            s32 k = (s32)fmod(i, (f64)n);
            d.layer_a = (f32)have[k];
            d.layer_b = (f32)have[(k + 1) % n];
            f32 x = (f32)((f - 0.65) / 0.35);
            x = x < 0.0F ? 0.0F : x > 1.0F ? 1.0F : x;
            d.mix = x * x * (3.0F - 2.0F * x);
        }
    }
    if ((fx == MODELS_PORTRAIT_GLOW || fx == MODELS_PORTRAIT_ALL) && active) {
        d.glow[0] = (f32)(c->rgba & 0xFF) / 255.0F;
        d.glow[1] = (f32)((c->rgba >> 8) & 0xFF) / 255.0F;
        d.glow[2] = (f32)((c->rgba >> 16) & 0xFF) / 255.0F;
        d.glow[3] = (flags & UI_PORTRAITF_LOCK) ? 1.0F : (f32)(0.7 + 0.3 * sin(t * 5.0));
        d.glow_radius = 0.035F;
    }
    // not runnable: desaturated and dimmed (every mode; the cell art is tinted grey the same way)
    bool dim = (flags & UI_PORTRAITF_DIM) != 0;
    d.desat = dim ? 0.85F : 0.0F;
    d.tint[0] = d.tint[1] = d.tint[2] = dim ? 0.55F : 1.0F;
    d.tint[3] = 1.0F;
    u32 b = c->arg[1];
    d.backdrop[0] = (f32)(b & 0xFF) / 255.0F, d.backdrop[1] = (f32)((b >> 8) & 0xFF) / 255.0F;
    d.backdrop[2] = (f32)((b >> 16) & 0xFF) / 255.0F, d.backdrop[3] = (f32)(b >> 24) / 255.0F;
    imgarray_draw(e->arr, &d);
    m->stats.draws++;
}

bool models_ui_image(Models *m, u32 id, ModelsTex *out)
{
    MeshImage *img = m ? image(m, id) : NULL;
    if (!img) return false;
    memset(out, 0, sizeof *out);
    out->tex = mesh_image_gl(img);
    mesh_image_size(img, &out->w, &out->h);
    return out->tex != 0;
}

bool models_ui_image_size(Models *m, u32 id, u32 *w, u32 *h)
{
    MeshImage *img = m ? image(m, id) : NULL;
    if (!img) return false;
    mesh_image_size(img, w, h);
    return *w && *h;
}

bool models_cell_art(Models *m, s32 game, s32 kind, s32 costume, bool want, ModelsTex *out)
{
    if (!m) return false;
    PortraitEntry *e = portrait_game(game) ? portrait_entry(m, game, kind, true) : NULL;
    if (e) {
        e->frame = m->frame;
        if (want && costume >= 0 && costume < e->nlayers) e->want |= (u16)(1u << costume);
    }
    if (e && e->arr && !m->portrait_game_art && (e->loaded & 1u)) {
        s32 shown = costume >= 0 && costume < e->nlayers && (e->loaded >> costume & 1u) ? costume : 0;
        memset(out, 0, sizeof *out);
        out->tex = imgarray_gl(e->arr), out->array = true, out->premul = true, out->layer = (f32)shown;
        out->w = PORTRAIT_W, out->h = PORTRAIT_H;
        return out->tex != 0;
    }
    return models_ui_image(m, portrait_cell_art(game, kind, e && costume < e->nlayers && !portrait_one_cell(game) ? costume : 0), out);
}

void models_install_ui_hooks(Models *m)
{
    UiRenderHooks h = { image_hook, model_hook, portrait_hook, m };
    ui_render_set_hooks(m ? &h : NULL);
}

void models_set_pic_source(Models *m, ModelsPicFn fn, void *user)
{
    if (m) m->pic_fn = fn, m->pic_user = user;
}

void models_set_art_faces(Models *m, const ArtFaces *a)
{
    if (m) m->art_faces = a;
}

void models_set_art_masks(Models *m, const ArtMasks *k)
{
    if (m) m->art_masks = k;
}

// A mask changed: the overflow images are made again from it (each frees and loads anew when next asked for).
void models_art_masks_changed(Models *m)
{
    for (int i = 0; m && i < MAX_IMAGES; i++) {
        ImageEntry *e = &m->img[i];
        if (!e->used || e->pending || !(e->id & UI_IMG_OVERFLOW)) continue;
        if (e->img) mesh_image_destroy(e->img);
        memset(e, 0, sizeof *e);
    }
    memset(m->img_hint, 0, sizeof m->img_hint);
}

uintptr_t models_image_tex(Models *m, u32 id, u32 *w, u32 *h)
{
    MeshImage *img = m ? image(m, id) : NULL;
    mesh_image_size(img, w, h);
    return img ? mesh_image_native(img) : 0;
}

bool models_image_size(Models *m, u32 id, u32 *w, u32 *h)
{
    MeshImage *img = m ? image(m, id) : NULL;
    mesh_image_size(img, w, h);
    return img != NULL;
}

// --- baked portraits (research/ui/baked_portraits.md, models.h "Baked portraits") ----------------------------------


s32 models_costume_rules(const Models *m, const SkRule **rules, u64 *gen)
{
    *rules = m ? m->rules : NULL;
    *gen = m ? m->rules_gen : 0;
    return m ? m->nrules : 0;
}

void models_want_skins(Models *m)
{
    if (m) m->skins_wanted = true;
}

// A pose name on a game's demo motions (-1 none): "wait", "win1".."win4", "win1_wait".."win3_wait", "lose",
// "selected", "selected_wait", "appeal_hi", "appeal_s", "appeal_lw".
static s32 bake_demo(s32 game, s32 kind, const char *n)
{
    switch (game) {
    case MGAME_SSB64:
        if (!strcmp(n, "wait")) return SSB64_DEMO_WAIT;
        if (!strcmp(n, "win1")) return SSB64_DEMO_WIN1;
        if (!strcmp(n, "win2")) return SSB64_DEMO_WIN2;
        if (!strcmp(n, "win3")) return SSB64_DEMO_WIN3;
        if (!strcmp(n, "win4")) return SSB64_DEMO_WIN4;
        if (!strcmp(n, "lose")) return SSB64_DEMO_LOSE;
        if (!strcmp(n, "selected")) return ssb64_css_selected_demo(kind);
        return -1;
    case MGAME_MELEE:
        if (!strcmp(n, "wait") || !strcmp(n, "selected_wait")) return MELEE_DEMO_SELECTED_WAIT;
        if (!strcmp(n, "selected")) return MELEE_DEMO_SELECTED;
        if (!strcmp(n, "win1")) return MELEE_DEMO_WIN1;
        if (!strcmp(n, "win1_wait")) return MELEE_DEMO_WIN1_WAIT;
        if (!strcmp(n, "win2")) return MELEE_DEMO_WIN2;
        if (!strcmp(n, "win2_wait")) return MELEE_DEMO_WIN2_WAIT;
        if (!strcmp(n, "win3")) return MELEE_DEMO_WIN3;
        if (!strcmp(n, "win3_wait")) return MELEE_DEMO_WIN3_WAIT;
        if (!strcmp(n, "lose")) return MELEE_DEMO_LOSE;
        return -1;
    case MGAME_BRAWL:
        if (!strcmp(n, "wait")) return BRAWL_DEMO_WAIT;
        if (!strcmp(n, "win1")) return BRAWL_DEMO_WIN1;
        if (!strcmp(n, "win1_wait")) return BRAWL_DEMO_WIN1_WAIT;
        if (!strcmp(n, "win2")) return BRAWL_DEMO_WIN2;
        if (!strcmp(n, "win2_wait")) return BRAWL_DEMO_WIN2_WAIT;
        if (!strcmp(n, "win3")) return BRAWL_DEMO_WIN3;
        if (!strcmp(n, "win3_wait")) return BRAWL_DEMO_WIN3_WAIT;
        if (!strcmp(n, "lose")) return BRAWL_DEMO_LOSE;
        if (!strcmp(n, "appeal_hi")) return BRAWL_DEMO_APPEAL_HI;
        if (!strcmp(n, "appeal_s")) return BRAWL_DEMO_APPEAL_S;
        if (!strcmp(n, "appeal_lw")) return BRAWL_DEMO_APPEAL_LW;
        return -1;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH:
        if (!strcmp(n, "wait")) return SM4SH_DEMO_WAIT;
        if (!strcmp(n, "win1")) return SM4SH_DEMO_WIN1;
        if (!strcmp(n, "win1_wait")) return SM4SH_DEMO_WIN1_WAIT;
        if (!strcmp(n, "lose")) return SM4SH_DEMO_LOSE;
        if (!strcmp(n, "appeal_hi")) return SM4SH_DEMO_APPEAL_HI;
        if (!strcmp(n, "appeal_s")) return SM4SH_DEMO_APPEAL_S;
        if (!strcmp(n, "appeal_lw")) return SM4SH_DEMO_APPEAL_LW;
        return -1;
#endif
    default: return -1;
    }
}

// Ultimate's motion for a pose name: the shared names mapped onto its kinds ("win1" is win_1), else the kind itself.
static s32 bake_ult_motion(UltFighterEntry *e, const char *n)
{
    static const char *const kAlias[][2] = { { "win1", "win_1" }, { "win2", "win_2" }, { "win3", "win_3" }, { "win1_wait", "win_1_wait" },
                                             { "win2_wait", "win_2_wait" }, { "win3_wait", "win_3_wait" }, { "appeal_hi", "appeal_hi_r" },
                                             { "appeal_s", "appeal_s_r" }, { "appeal_lw", "appeal_lw_r" } };
    if (!n[0] || !strcmp(n, "wait")) return e->m.wait_motion;
    for (u32 i = 0; i < SM_ARRAY_COUNT(kAlias); i++)
        if (!strcmp(n, kAlias[i][0])) return ult_fighter_model_motion(&e->m, kAlias[i][1]);
    return ult_fighter_model_motion(&e->m, n);
}

// --- every motion of a fighter by its readable name (bake_motion_name of the game's own: the pose studio's list) ----------
// The demo names above (bake_demo) come first and keep their meaning; any other name is looked up in the fighter's
// own motions: SSB64's main motion table (the decomp's names, ssb64_motion_name), Melee's action table (Pl<Xx>AJ.dat),
// Brawl's motion file (its CHR0s), Smash 4's motion/body, bodyresult and bodyentry packs. A motion is decoded the
// first time it is posed and kept with the model (SSB64 and Melee read their files again under the game's lock: when
// an importer holds it, "not drawable (yet)" and the caller tries again).

static f32 bake_frame(f32 t, f32 len);

static bool motion_is(const char *raw, const char *name)
{
    char b[BAKE_NAME];
    bake_motion_name(raw, b, sizeof b);
    return raw[0] && !strcmp(b, name);
}

// A list entry (its readable name) unless a demo name or an earlier entry has it.
static void motion_add(char (*names)[48], s32 *n, s32 max, const char *raw)
{
    char b[BAKE_NAME];
    bake_motion_name(raw, b, sizeof b);
    if (!b[0] || *n >= max) return;
    for (s32 k = 0; k < *n; k++)
        if (!strcmp(names[k], b)) return;
    snprintf(names[(*n)++], 48, "%s", b);
}

static s32 ssb64_own_motion(const FighterEntry *e, const char *name)
{
    char raw[64];
    for (s32 i = 0; e->m.motion && i < e->m.nmotions; i++)
        if (e->m.motion[i].anim_file && motion_is(ssb64_motion_name(e->m.kind, i, raw, sizeof raw), name)) return i;
    return -1;
}

static const Clip *ssb64_own_clip(Models *m, FighterEntry *e, s32 i, char *err, size_t errlen)
{
    SSB64FighterModel *fm = &e->m;
    if (fm->mclip[i]) return fm->mclip[i];
    if (!lock_try(m, SM_GAME_SSB64)) {
        snprintf(err, errlen, "not drawable (yet)");
        return NULL;
    }
    int ns = ssb64_skel_stream_count(&fm->skel, fm->motion[i].flags);
    ssb64_rom_reset_arena();
    const Clip *c = ssb64_clip_load(fm->motion[i].anim_file, ns);
    ssb64_rom_reset_arena();
    lock_release(m, SM_GAME_SSB64);
    if (!c) snprintf(err, errlen, "SSB64 has no pose (motion %d doesn't decode)", (int)i);
    fm->mclip[i] = c;
    return c;
}

// DATA > CHARACTERS: the three specials in turn, each a chain of status motions, the fighter turning half a degree a frame.
// ref: src/mn/mndata/mncharacters.c (the motion tables, mnCharactersFighterProcUpdate, mnCharactersMakeFighterCamera)
typedef struct { const char *status; s32 frames; } DataStep;   // status NULL: wait; frames 666: the motion's length
static const DataStep kDataMoves[12][3][6] = {
    { /* Mario */
      { { "SpecialHi", 666 }, { NULL, 30 } },
      { { "SpecialN", 666 }, { NULL, 30 } },
      { { "SpecialLw", 666 }, { NULL, 30 } } },
    { /* Fox */
      { { "SpecialHiStart", 666 }, { "SpecialHiHold", 35 }, { "SpecialHi", 30 }, { "SpecialHiEnd", 666 }, { NULL, 30 } },
      { { "SpecialN", 666 }, { NULL, 30 } },
      { { "SpecialLwStart", 666 }, { "SpecialLwLoop", 60 }, { "SpecialLwEnd", 666 }, { NULL, 30 } } },
    { /* Donkey */
      { { "SpecialHi", 666 }, { NULL, 30 } },
      { { "SpecialNStart", 666 }, { "SpecialNLoop", 666 }, { "SpecialNEnd", 666 }, { NULL, 30 } },
      { { "SpecialLwStart", 666 }, { "SpecialLwLoop", 666 }, { "SpecialLwEnd", 666 }, { NULL, 30 } } },
    { /* Samus */
      { { "SpecialHi", 666 }, { NULL, 30 } },
      { { "SpecialNStart", 666 }, { "SpecialNLoop", 60 }, { "SpecialNEnd", 666 }, { NULL, 30 } },
      { { "SpecialLw", 666 }, { NULL, 30 } } },
    { /* Luigi */
      { { "SpecialHi", 666 }, { NULL, 30 } },
      { { "SpecialN", 666 }, { NULL, 30 } },
      { { "SpecialLw", 666 }, { NULL, 30 } } },
    { /* Link */
      { { "SpecialHi", 666 }, { "SpecialHiEnd", 666 }, { NULL, 30 } },
      { { "SpecialN", 666 }, { NULL, 30 } },
      { { "SpecialLw", 666 }, { NULL, 30 } } },
    { /* Yoshi */
      { { "SpecialHi", 666 }, { NULL, 30 } },
      { { "SpecialN", 666 }, { NULL, 30 } },
      { { "SpecialLwStart", 666 }, { "SpecialAirLwLoop", 12 }, { "SpecialLwLanding", 666 }, { NULL, 30 } } },
    { /* Captain */
      { { "SpecialHi", 666 }, { NULL, 30 } },
      { { "SpecialN", 666 }, { NULL, 30 } },
      { { "SpecialLw", 666 }, { NULL, 30 } } },
    { /* Kirby */
      { { "SpecialHi", 666 }, { "SpecialAirHiFall", 12 }, { "SpecialHiLanding", 666 }, { NULL, 30 } },
      { { "SpecialNStart", 666 }, { "SpecialNLoop", 40 }, { "SpecialNEnd", 666 }, { NULL, 30 } },
      { { "SpecialLwStart", 666 }, { "SpecialLwHold", 666 }, { "SpecialLwEnd", 666 }, { NULL, 30 } } },
    { /* Pikachu */
      { { "SpecialHiEnd", 666 }, { NULL, 30 } },
      { { "SpecialN", 666 }, { NULL, 30 } },
      { { "SpecialLwStart", 666 }, { "SpecialLwLoop", 60 }, { "SpecialLwHit", 666 }, { "SpecialLwEnd", 666 }, { NULL, 30 } } },
    { /* Purin */
      { { "SpecialHi", 666 }, { NULL, 30 } },
      { { "SpecialN", 666 }, { NULL, 30 } },
      { { "SpecialLw", 666 }, { NULL, 30 } } },
    { /* Ness */
      { { "SpecialHiStart", 666 }, { "SpecialHiHold", 120 }, { "SpecialHiJibaku", 666 }, { "SpecialHiEnd", 28 }, { NULL, 30 } },
      { { "SpecialN", 666 }, { NULL, 30 } },
      { { "SpecialLwStart", 666 }, { "SpecialLwHold", 60 }, { "SpecialLwHit", 666 }, { "SpecialLwEnd", 666 }, { NULL, 30 } } },
};

static const DataStep kDataCommon[39][8] = {   // by MNCharactersMotionKind (an empty one is never shown)
    { { NULL, 0 } },
    { { NULL, 0 } },
    { { NULL, 0 } },
    { { "WalkSlow", 90 }, { NULL, 30 } },
    { { "WalkMiddle", 90 }, { NULL, 30 } },
    { { "WalkFast", 90 }, { NULL, 30 } },
    { { "Dash", 18 }, { "Run", 60 }, { "RunBrake", 666 }, { NULL, 30 } },
    { { "JumpF", 666 }, { "JumpAerialF", 666 }, { "Fall", 666 }, { "LandingLight", 666 }, { NULL, 30 } },
    { { "JumpB", 666 }, { "JumpAerialB", 666 }, { "Fall", 666 }, { "LandingLight", 666 }, { NULL, 30 } },
    { { "JumpAerialF", 666 }, { "LandingLight", 666 }, { NULL, 30 } },
    { { "JumpAerialB", 666 }, { "LandingLight", 666 }, { NULL, 30 } },
    { { "Squat", 666 }, { "SquatWait", 666 }, { "SquatRv", 666 }, { NULL, 30 } },
    { { "Ottotto", 666 }, { "OttottoWait", 666 }, { NULL, 30 } },
    { { "FuraFura", 90 }, { NULL, 30 } },
    { { NULL, 666 } },
    { { "DamageE1", 60 }, { NULL, 30 } },
    { { "EscapeF", 666 }, { NULL, 30 } },
    { { "EscapeF", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { NULL, 30 } },
    { { "AttackDash", 666 }, { NULL, 30 } },
    { { "AttackS3", 666 }, { NULL, 30 } },
    { { "AttackHi3", 666 }, { NULL, 30 } },
    { { "AttackLw3", 666 }, { "SquatRv", 666 }, { NULL, 30 } },
    { { "AttackS4", 666 }, { NULL, 30 } },
    { { "AttackHi4", 666 }, { NULL, 30 } },
    { { "AttackLw4", 666 }, { NULL, 30 } },
    { { "AttackAirN", 666 }, { "FallAerial", 30 }, { "LandingLight", 666 }, { NULL, 30 } },
    { { "AttackAirF", 666 }, { "FallAerial", 30 }, { "LandingLight", 666 }, { NULL, 30 } },
    { { "AttackAirB", 666 }, { "FallAerial", 30 }, { "LandingLight", 666 }, { NULL, 30 } },
    { { "AttackAirHi", 666 }, { "FallAerial", 30 }, { "LandingLight", 666 }, { NULL, 30 } },
    { { "AttackAirLw", 666 }, { "FallAerial", 30 }, { "LandingLight", 666 }, { NULL, 30 } },
    { { "ThrowF", 666 }, { NULL, 30 } },
    { { "ThrowB", 666 }, { NULL, 30 } },
    { { NULL, 0 } },
    { { NULL, 0 } },
    { { NULL, 0 } },
    { { NULL, 0 } },
    { { NULL, 0 } },
    { { "Appeal", 666 }, { NULL, 30 } },
};
static const DataStep kDataJab[12][8] = {
    { { "Attack11", 666 }, { "Attack12", 666 }, { "Attack13", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { "Attack100Start", 666 }, { "Attack100Loop", 666 }, { "Attack100End", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { "Attack13", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { "Attack100Start", 666 }, { "Attack100Loop", 666 }, { "Attack100End", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { "Attack13", 666 }, { "Attack100Start", 666 }, { "Attack100Loop", 666 }, { "Attack100End", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { "Attack100Start", 666 }, { "Attack100Loop", 666 }, { "Attack100End", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { NULL, 30 } },
    { { "Attack11", 666 }, { "Attack12", 666 }, { "Attack13", 666 }, { NULL, 30 } },
};
static const DataStep kDataKirbyHop[8] = { { "JumpAerialF1", 666 }, { NULL, 30 } };
static const DataStep kDataPurinHop[8] = { { "JumpAerialF1", 666 }, { NULL, 30 } };

// That page's effects: the ones the shown motion's own script makes (the original runs nothing else there), played by the
// victory screen's SSB64 effect backend on the posed body. `motion` -1: none starting, what is live plays on.
static void data_effects(s32 kind, s32 motion, const SSB64PartTimeline *tl, f32 frame, const Mat43 *world, u32 nworld, u32 now,
                         bool fresh, const f32 *view, const f32 *proj, u32 w, u32 h)
{
    static struct { void *self; s32 kind, motion; f32 frame; u32 last; } fx = { .kind = -1, .motion = -1 };
    const VicFxBackend *b = &kVicFxSsb64;
    if (fx.kind != kind) {
        if (fx.self) b->destroy(fx.self);
        fx.self = b->create(kind, 0);
        fx.kind = kind, fx.motion = -1, fx.last = now;
    }
    if (!fx.self) return;
    if (fresh || now < fx.last) b->reset(fx.self), fx.motion = -1, fx.last = now;
    if (motion != fx.motion) b->change(fx.self), fx.motion = motion, fx.frame = -1.0F;   // (ftMainSetStatus)
    if (world) {
        VicFxPose p;
        memset(&p, 0, sizeof p);
        p.kind = kind;
        p.skel.w43 = world, p.skel.nworld = nworld;   // (yaw 0: the original spawns in the world, as the body turns)
        b->pose(fx.self, &p);
        for (u16 i = 0; tl && i < tl->nfx; i++) {
            if ((f32)tl->fx[i].frame <= fx.frame || (f32)tl->fx[i].frame > frame) continue;
            VicFxEv ev;
            memset(&ev, 0, sizeof ev);
            ev.kind = VICFX_EFFECT;
            memcpy(ev.raw, tl->fx[i].w, sizeof tl->fx[i].w);
            ev.nraw = 4;
            b->fire(fx.self, &ev);
        }
        fx.frame = frame;
    }
    VicFxCam cam;
    memset(&cam, 0, sizeof cam);
    memcpy(cam.view, view, sizeof cam.view);
    memcpy(cam.proj, proj, sizeof cam.proj);
    cam.w = w, cam.h = h;
    for (u32 k = 0; k < 6 && fx.last < now; k++, fx.last++) b->step(fx.self, &cam);
    fx.last = now;
    b->draw(fx.self, &cam);
}

static void data_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    const s32 kind = (s32)(c->arg[0] & 0xFF);
    if (kind < 0 || kind >= 12) return;
    s32 px, py, pw, ph;
    cmd_pixels(c, xform, fb_w, fb_h, &px, &py, &pw, &ph);
    if (pw <= 0 || ph <= 0) return;
    FighterEntry *e = fighter(m, kind, 0);
    if (!e) return;

    // the action being shown: picked at random as the game does, not one of the last few (ref: mnCharactersRandMotionKind)
    static struct { s32 kind, motion_kind, recent[10], next; u32 start, len, last; } st = { .kind = -1 };
    const u32 now = c->arg[1];
    bool pick = st.kind != kind || now < st.last;
    if (pick) {
        st.kind = kind, st.next = 0;
        for (s32 k = 0; k < 10; k++) st.recent[k] = -1;
    }
    const bool fresh = pick;   // (the page turned: the last fighter's effects go)
    st.last = now;
    pick = pick || now - st.start >= st.len;

    const Clip *clip[8];
    s32 motion[8], n = 0;
    f32 len[8], total = 0.0F;
    for (s32 tries = 0; tries < 64; tries++) {
        if (pick) {
            const s32 r = SDL_rand(39);
            bool seen = false;
            for (s32 k = 0; k < 10; k++) seen |= st.recent[k] == r;
            if (seen) continue;
            st.motion_kind = r, st.recent[st.next] = r, st.next = (st.next + 1) % 10;
        }
        const s32 mk = st.motion_kind;
        const DataStep *chain = mk < 3 ? kDataMoves[kind][mk] : mk == 18 ? kDataJab[kind] : kDataCommon[mk];
        if ((mk == 9 || mk == 10) && (kind == 8 || kind == 10)) chain = kind == 8 ? kDataKirbyHop : kDataPurinHop;
        n = 0, total = 0.0F;
        bool whole = true;
        for (s32 k = 0; k < (mk < 3 ? 6 : 8) && chain[k].frames; k++) {
            DataStep step = chain[k];
            if (k == 1 && mk >= 26 && mk <= 30 && (kind == 8 || kind == 10)) step = (DataStep){ "Fall", 30 };
            const Clip *cl = NULL;
            s32 mi = -1;
            if (step.status) {
                char name[BAKE_NAME], err[128] = "";
                bake_motion_name(step.status, name, sizeof name);
                mi = ssb64_own_motion(e, name);
                cl = mi >= 0 ? ssb64_own_clip(m, e, mi, err, sizeof err) : NULL;
                if (!cl) { whole &= k > 0; continue; }   // (an action without its first motion is passed over)
            }
            clip[n] = cl, motion[n] = mi;
            len[n] = step.frames != 666 ? (f32)step.frames : cl ? cl->length : ssb64_demo_length(&e->m, SSB64_DEMO_WAIT);
            if (len[n] < 1.0F) len[n] = 1.0F;
            total += len[n++];
        }
        if (n && whole) {
            if (pick) st.start = now, st.len = (u32)total + 20u;   // (the game's pause after the last step)
            break;
        }
        pick = true, n = 0;
    }
    if (!n) return;
    f32 t = (f32)(now - st.start);
    s32 i = 0;
    while (i < n - 1 && t >= len[i]) t -= len[i++];
    g_ssb64_data_move = st.motion_kind < 3 ? st.motion_kind : -1;

    MeshView v;
    memset(&v, 0, sizeof v);
    f32 proj[16], view[16];
    // the original clips to its viewport; here the same picture goes on past it, as far as the screen allows on both sides of its centre
    const s32 cx = px + pw / 2, cy = py + ph / 2;
    const s32 hw = cx < (s32)fb_w - cx ? cx : (s32)fb_w - cx, hh = cy < (s32)fb_h - cy ? cy : (s32)fb_h - cy;
    const f32 kx = hw > 0 ? 2.0F * (f32)hw / (f32)pw : 1.0F, ky = hh > 0 ? 2.0F * (f32)hh / (f32)ph : 1.0F;
    mesh_mat_perspective(proj, 2.0F * atanf(tanf(15.0F * DEG) * ky) / DEG, 4.0F / 3.0F * kx / ky, 100.0F, 12800.0F);
    mesh_mat_lookat(view, (Vec3){ 0, 0, 3000 }, (Vec3){ 700, 370, 0 }, (Vec3){ 0, 1, 0 });
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    light_view(&v, 45.0F, 10.0F);
    v.tint[0] = v.tint[1] = v.tint[2] = 1.0F;
    mesh_viewport(cx - hw, cy - hh, 2 * hw, 2 * hh, true);

    const Vec3 pos = { 0.0F, -100.0F, 0.0F };
    const Vec3 rot = { 0.0F, fmodf((f32)c->arg[1] * 0.5F, 360.0F) * DEG, 0.0F };
    if (!clip[i]) {
        draw_fighter_at(m, e, SSB64_DEMO_WAIT, t, pos, rot.y, ssb64_demo_scale(kind), &v);
        data_effects(kind, -1, NULL, 0.0F, NULL, 0, now, fresh, view, proj, (u32)(2 * hw), (u32)(2 * hh));
        return;
    }
    Mat43 world[SSB64_JOINTS], pal[SSB64_PALETTE];
    SSB64Tree tree;
    ssb64_clip_pose(&e->m, clip[i], e->m.motion[motion[i]].flags, fmodf(t, clip[i]->length > 1.0F ? clip[i]->length : 1.0F), pos, rot,
                    ssb64_demo_scale(kind), world, &tree);
    SSB64PartState ps;
    ssb64_parts_layered(&e->m, kind == 8 && st.motion_kind < 3 && i > 0 ? motion[i - 1] : -1, i > 0 ? len[i - 1] : 0.0F, false, motion[i], t, &ps, -1, 0);   // (the motion script's face and hands)
    u32 parts[SSB64_JOINTS];
    const u32 count = fighter_parts(e, &tree, &ps, parts);
    palette(world, &tree, pal);
    fskin_recolor(m, &e->sk);
    mesh_draw(e->gpu, parts, count, pal, SSB64_PALETTE, &v);
    m->stats.draws++;
    data_effects(kind, motion[i], &e->m.timeline[motion[i]], t, world, SSB64_JOINTS, now, fresh, view, proj, (u32)(2 * hw), (u32)(2 * hh));
}

static const Clip *melee_own_motion(Models *m, MeleeFighterEntry *e, const char *name, s32 *action, char *err, size_t errlen)
{
    MeleeFighterModel *fm = &e->m;
    for (s32 i = 0; fm->act_name && i < fm->nactions; i++) {
        if (fm->act_bad[i] || !motion_is(fm->act_name[i], name)) continue;
        if (!fm->act_clip[i]) {
            if (!lock_try(m, SM_GAME_MELEE)) {
                snprintf(err, errlen, "not drawable (yet)");
                return NULL;
            }
            melee_action_clip(fm, i);
            lock_release(m, SM_GAME_MELEE);
        }
        if (fm->act_clip[i]) {
            *action = i;
            return fm->act_clip[i];
        }
    }
    return NULL;
}

static s32 brawl_own_motion(const BrawlFighterEntry *e, const char *name)
{
    s32 n = brawl_model_motion_count(&e->m);
    for (s32 i = 0; i < n; i++) {
        const char *nm = brawl_model_motion_name(&e->m, i);
        if (nm && motion_is(nm, name)) return i;
    }
    return -1;
}

// Brawl: a pose by name (a demo motion's, else a motion of the file's) at frame t (< 0 from its end): the bones, and
// the subaction, animation and frame its parts and materials follow. False: no such motion (len 0).
static bool brawl_pose_name(BrawlFighterEntry *e, s32 game, s32 kind, const char *name, f32 t, f32 yaw, RmMtx34 *world, s32 *sub,
                            const char **anim, f32 *frame, f32 *len)
{
    s32 d = bake_demo(game, kind, name);
    if (d >= 0 && brawl_demo_length(&e->m, d) > 0.0F) {
        *len = brawl_demo_length(&e->m, d);
        brawl_demo_pose(&e->m, d, bake_frame(t, *len), (Vec3){ 0, 0, 0 }, yaw, 1.0F, world, sub, anim, frame);
        return true;
    }
    s32 i = brawl_own_motion(e, name);
    const Clip *c = i >= 0 ? brawl_model_motion_clip(&e->m, i) : NULL;
    if (!c) return false;
    *len = c->length;
    f32 f = bake_frame(t, *len);
    brawl_clip_pose(&e->m, c, f, (Vec3){ 0, 0, 0 }, yaw, 1.0F, world);
    *anim = brawl_model_motion_name(&e->m, i);
    *sub = brawl_model_motion_sub(&e->m, *anim);
    *frame = f;
    return true;
}

#ifdef SM_HAVE_SM4SH
static const Clip *sm4sh_own_motion(Models *m, Sm4shFighterEntry *e, const char *name, char *err, size_t errlen)
{
    Sm4shDemoClips *d = &e->demo;
    for (u32 i = 0; i < d->nmot; i++) {
        if (d->mot_bad[i] || !motion_is(d->mot_name[i], name)) continue;
        if (!d->mot_clip[i]) {
            if (!lock_try(m, SM_GAME_SM4SH)) {
                snprintf(err, errlen, "not drawable (yet)");
                return NULL;
            }
            Sm4shFs *fs = sm4sh_loader_fs();
            if (fs) sm4sh_motion_clip(fs, d, i);
            lock_release(m, SM_GAME_SM4SH);
        }
        if (d->mot_clip[i]) return d->mot_clip[i];
    }
    return NULL;
}
#endif

// A frame within a motion of length `len`: t >= 0 from its start, t < 0 from its end (-1: its last frame).
static f32 bake_frame(f32 t, f32 len)
{
    if (t < 0.0F) t = len + 1.0F + t;
    return t < 0.0F ? 0.0F : t > len ? len : t;
}

ModelsBake *models_bake_begin(Models *m, s32 game, s32 kind, s32 costume, const ModelsBakePose *p, char *err, size_t errlen)
{
    err[0] = 0;
    ModelsBake *b = calloc(1, sizeof *b);
    b->game = game, b->kind = kind, b->costume = costume;
    b->yaw = p->yaw * DEG;
    b->sub = -1, b->motion = -1;
    const char *pose = p->motion[0] ? p->motion : "wait";
    switch (game) {
    case MGAME_SSB64: {
        FighterEntry *e = fighter(m, kind, costume);
        if (!e) break;
        b->demo = bake_demo(game, kind, pose);
        const Clip *c = NULL;
        if (b->demo < 0) {   // a motion of its own
            s32 mi = ssb64_own_motion(e, pose);
            c = mi >= 0 ? ssb64_own_clip(m, e, mi, err, errlen) : NULL;
            if (!c) {
                if (!err[0]) snprintf(err, errlen, "SSB64 has no pose \"%s\"", pose);
                break;
            }
            b->motion = mi;
            b->len = c->length;
        } else {
            b->len = ssb64_demo_length(&e->m, b->demo);
        }
        b->t = bake_frame(p->frame, b->len);
        b->w64 = calloc(SSB64_JOINTS, sizeof *b->w64);
        if (c)
            ssb64_clip_pose(&e->m, c, e->m.motion[b->motion].flags, b->t, (Vec3){ 0, 0, 0 }, (Vec3){ 0.0F, b->yaw, 0.0F }, ssb64_demo_scale(kind),
                            b->w64, &b->tree);
        else ssb64_demo_pose(&e->m, b->demo, b->t, (Vec3){ 0, 0, 0 }, (Vec3){ 0.0F, b->yaw, 0.0F }, ssb64_demo_scale(kind), b->w64, &b->tree);
        b->ent = e;
        break;
    }
    case MGAME_MELEE: {
        MeleeFighterEntry *e = melee_fighter(m, kind, costume);
        if (!e) break;
        b->demo = bake_demo(game, kind, pose);
        const Clip *c = NULL;
        if (b->demo < 0 || melee_demo_length(&e->m, b->demo) <= 0.0F) {   // an action's animation
            b->demo = -1;
            s32 act = -1;
            c = melee_own_motion(m, e, pose, &act, err, errlen);
            if (!c) {
                if (!err[0]) snprintf(err, errlen, "Melee has no pose \"%s\" for this fighter", pose);
                break;
            }
            b->motion = act;
            b->len = c->length;
        } else {
            b->len = melee_demo_length(&e->m, b->demo);
        }
        b->t = bake_frame(p->frame, b->len);
        b->nworld = SM_MAX_BONES;   // (melee_demo_pose writes the joint tree's)
        b->world = calloc(b->nworld, sizeof *b->world);
        if (c) melee_clip_pose(&e->m, c, b->t, (Vec3){ 0, 0, 0 }, b->yaw, 1.0F, b->world);
        else melee_demo_pose(&e->m, b->demo, b->t, (Vec3){ 0, 0, 0 }, b->yaw, 1.0F, b->world);
        b->ent = e;
        break;
    }
    case MGAME_BRAWL: {
        BrawlFighterEntry *e = brawl_fighter(m, kind, costume);
        if (!e) {   // loading, or failed (remembered: no use waiting)
            if (slot_by_key(m, SK_BRAWL_F, job_key(SK_BRAWL_F, NULL, kind, costume), SLOT_FAILED))
                snprintf(err, errlen, "the model failed to load");
        }
        if (!e || e->m.mdl.nbones > SM_MAX_BONES) break;
        b->nworld = e->m.mdl.nbones;
        b->world = malloc(sizeof *b->world * (b->nworld ? b->nworld : 1));
        if (!brawl_pose_name(e, game, kind, pose, p->frame, b->yaw, b->world, &b->sub, &b->anim, &b->frame, &b->len)) {
            snprintf(err, errlen, "Brawl has no pose \"%s\" for this fighter", pose);
            break;
        }
        b->t = b->frame;
        if (p->expr[0]) {   // the face (the parts, the eyes' textures) of another motion
            RmMtx34 *tmp = malloc(sizeof *tmp * (b->nworld ? b->nworld : 1));
            s32 fsub;
            const char *fanim;
            f32 fframe, flen;
            if (brawl_pose_name(e, game, kind, p->expr, p->expr_frame, b->yaw, tmp, &fsub, &fanim, &fframe, &flen))
                b->sub = fsub, b->anim = fanim, b->frame = fframe;
            free(tmp);
        }
        b->ent = e;
        break;
    }
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        CostumeRef cr;
        Sm4shFighterEntry *e = costume_ref(m, game, kind, costume, &cr) && cr.name ? sm4sh_fighter_at(m, cr.name, cr.slot)
                               : kind >= 0 && kind < SM4SH_NKINDS_V117 ? sm4sh_fighter(m, kSm4shKindNamesV117[kind], costume)
                                                                       : NULL;
        if (!e && cr.name && slot_by_key(m, SK_SM4SH_F, job_key(SK_SM4SH_F, cr.name, 0, cr.slot), SLOT_FAILED))
            snprintf(err, errlen, "the model failed to load");
        if (!e || e->m.nbones > 1024) break;
        s32 d = bake_demo(game, kind, pose);
        const Clip *c = d >= 0 ? e->demo.clip[d] : NULL;
        if (!c) c = sm4sh_own_motion(m, e, pose, err, errlen);   // a motion of its own
        if (!c) {
            if (!err[0]) snprintf(err, errlen, "Smash 4 has no pose \"%s\" for this fighter", pose);
            break;
        }
        b->nworld = e->m.nbones;
        b->world = malloc(sizeof *b->world * (b->nworld ? b->nworld : 1));
        b->len = c->length;
        b->t = bake_frame(p->frame, b->len);
        if (!sm4sh_clip_pose(&e->m, &e->demo, c, b->t, b->world))
            for (u32 k = 0; k < e->m.nbones; k++) b->world[k] = e->m.bind[k];
        turn_world(b->world, b->nworld, b->yaw);
        const Clip *fc = c;
        if (p->expr[0]) {
            s32 fd = bake_demo(game, kind, p->expr);
            char ferr[96] = "";
            fc = fd >= 0 && e->demo.clip[fd] ? e->demo.clip[fd] : sm4sh_own_motion(m, e, p->expr, ferr, sizeof ferr);
            if (!fc) fc = c;
        }
        b->motion = sm4sh_model_vis_anim(&e->m, fc->name);
        b->mframe = fc == c ? b->t : bake_frame(p->expr_frame, fc->length);
        snprintf(b->pose, sizeof b->pose, "%s", pose);   // (its articles: sm4sh_bake_articles)
        b->ent = e;
        break;
    }
#endif
    case MGAME_ULTIMATE: {
        CostumeRef cr;
        UltFighterEntry *e = costume_ref(m, game, kind, costume, &cr) && cr.name ? ult_fighter_at(m, cr.name, cr.slot) : NULL;
        if (!e && cr.name && slot_by_key(m, SK_ULT_F, job_key(SK_ULT_F, cr.name, 0, cr.slot), SLOT_FAILED))
            snprintf(err, errlen, "the model failed to load");
        if (!e || e->m.m.nbones > 1024) break;
        s32 mi = bake_ult_motion(e, pose);
        if (mi < 0) {
            snprintf(err, errlen, "Ultimate's %s has no motion \"%s\"", cr.name, pose);
            break;
        }
        ult_fighter_motion_warm(&e->m, mi);
        b->nworld = e->m.m.nbones;
        b->world = malloc(sizeof *b->world * (b->nworld ? b->nworld : 1));
        b->len = ult_fighter_motion_length(&e->m, mi);
        b->t = bake_frame(p->frame, b->len);
        if (!strncmp(pose, "win", 3)) ult_fighter_demo_pose_lift(&e->m, mi, b->t, b->yaw, b->world);   // (the win poses keep Trans's height: ult_model.c)
        else ult_fighter_demo_pose(&e->m, mi, b->t, b->yaw, b->world);
        s32 fi = p->expr[0] ? bake_ult_motion(e, p->expr) : mi;
        if (fi < 0) fi = mi;
        ult_fighter_motion_warm(&e->m, fi);
        b->motion = fi;
        b->mframe = fi == mi ? b->t : bake_frame(p->expr_frame, ult_fighter_motion_length(&e->m, fi));
        b->bmotion = mi;
        snprintf(b->pose, sizeof b->pose, "%s", pose);
        b->ent = e;
        break;
    }
    default: snprintf(err, errlen, "no models for game %d", (int)game); break;
    }
    if (!b->ent) {
        if (!err[0]) snprintf(err, errlen, "not drawable (yet)");
        models_bake_end(b);
        return NULL;
    }
    return b;
}

static f32 bake_unit(Models *m, ModelsBake *b);

// The objects an Ultimate pose's motion shows at its frame (ModelsFxHooks.props: the articles its game_ / expression_ scripts made
// and haven't put away), drawn as a match draws an owner's script articles (ult_draw_script_wmodel; claim ult.model.script-articles):
// an article with a motion of the owner's motion kind (or the one its script set) laid out in the owner's model space at the owner's
// Trans, that motion at the owner's frame; else a linked one held at its attach joint on the owner's hand, its first motion from the
// frame it was made. v NULL: the models only asked for (loading); *ready (may be NULL): false while one still loads.
// A prop's model: its costume's, else c00's. One that fails to load is let go of (its entry freed: the table holds
// MAX_ULT_FIGHTERS, and most articles have only c00) and not asked for again; *loading: one is still on its way.
static UltFighterEntry *prop_entry(Models *m, const char *name, s32 slot, bool *loading)
{
    static u64 s_missing[512];
    static u32 s_nmissing;
    for (s32 s = slot; s >= 0; s = s ? 0 : -1) {
        const u64 key = job_key(SK_ULT_F, name, true, s);
        bool miss = false;
        for (u32 i = 0; i < s_nmissing && !miss; i++) miss = s_missing[i] == key;
        if (miss) continue;
        UltFighterEntry *e = ult_entry_at(m, name, s, true);
        if (e) return e;
        AsyncSlot *f = slot_by_key(m, SK_ULT_F, key, SLOT_FAILED);
        if (!f) {
            *loading = true;
            return NULL;
        }
        slot_release(m, f);
        if (s_nmissing < 512) s_missing[s_nmissing++] = key;
    }
    return NULL;
}

// The articles a fighter's own status code keeps beside it, which no script makes (so the victory index lists none), checked against
// Eden's results screen. Laid out by the article's clip of the pose's motion kind when it has one (Rosalina's Luma: tico's j02win1 ..
// beside her wins), else held at its grip: in `hand` (0 the grip's own, 1 HaveL, 2 HaveR), only in the motion kind `motion` (NULL every pose).
static const struct { const char *owner, *art, *motion; u8 hand; } kUltStatusProps[] = {
    { "rosetta", "tico", NULL, 0 },          // (claim ult.rosetta.tico-win)
    { "eflame", "esword", NULL, 0 },         // (Pyra's and Mythra's swords: held from their first frame, no win clips: on HaveR; claim
    { "elight", "esword", NULL, 0 },         //  ult.element.esword-win: the results screen's win3, both hold theirs)
    { "mariod", "drcapsule", "win_1", 1 },   // (Dr. Mario's win1 and its wait: a Megavitamin on each palm; claim ult.mariod.win1-capsules)
    { "mariod", "drcapsule", "win_1", 2 },
    { "mariod", "drcapsule", "win_1_wait", 1 },
    { "mariod", "drcapsule", "win_1_wait", 2 },
};

static u32 ult_props_of(Models *m, const ModelsBake *b, ModelsFxProp *pr, u32 max)
{
    u32 n = m->fx.props(m->fx.user, MGAME_ULTIMATE, b->kind, b->pose, b->t, pr, max);
    UltFighterEntry *fe = b->ent;
    const u64 ok = b->bmotion >= 0 ? ult_fighter_model_motion_kind(&fe->m, b->bmotion) : 0;
    for (u32 i = 0; i < SM_ARRAY_COUNT(kUltStatusProps) && n < max; i++) {
        if (strcmp(fe->name, kUltStatusProps[i].owner)) continue;
        if (kUltStatusProps[i].motion && ult_hash40(kUltStatusProps[i].motion) != ok) continue;
        memset(&pr[n], 0, sizeof pr[n]);
        snprintf(pr[n].name, sizeof pr[n].name, "%s", kUltStatusProps[i].art);
        pr[n].hand = kUltStatusProps[i].hand;
        n++;
    }
    return n;
}

// An article names the victory clips without the fighter's underscores: Diddy Kong's jetpack has `win2`, the fighter's motion is `win_2` (and
// `win_2_wait`, whose article clip would be `win2wait`); claim ult.model.victory-article-clip. 0 for any other motion.
static u64 ult_win_article_kind(const UltFighterModel *fm, s32 mi)
{
    static const struct { const char *own, *art; } k[] = {
        { "win_1", "win1" }, { "win_2", "win2" }, { "win_3", "win3" },
        { "win_1_wait", "win1wait" }, { "win_2_wait", "win2wait" }, { "win_3_wait", "win3wait" },
    };
    const u64 ok = mi >= 0 ? ult_fighter_model_motion_kind(fm, mi) : 0;
    for (u32 i = 0; i < SM_ARRAY_COUNT(k); i++)
        if (ult_hash40(k[i].own) == ok) return ult_hash40(k[i].art);
    return 0;
}

// A laid-out article the pose rides, so part of the figure: the still keeps it (the still leaves the motion's scene objects out, Zelda's Phantom
// 28 behind her, Doc Louis beside Little Mac) and the live panel draws it with the body, not cut to the box. Wario's win_2 and its wait sit
// him on his bike (its clips win2, win2wait); without it the still showed him astride nothing and the spec's prop bike stood beside him.
static bool ult_prop_ridden(const char *owner, const char *art)
{
    static const struct { const char *owner, *art; } k[] = { { "wario", "wariobike" } };
    for (u32 i = 0; i < SM_ARRAY_COUNT(k); i++)
        if (!strcmp(owner, k[i].owner) && !strcmp(art, k[i].art)) return true;
    return false;
}

static void ult_bake_props(Models *m, const ModelsBake *b, const MeshView *v, bool *ready)
{
    if (ready) *ready = true;
    if (!m->fx.props || !b->pose[0] || b->game != MGAME_ULTIMATE || !b->ent) return;
    ModelsFxProp pr[8];
    const u32 n = ult_props_of(m, b, pr, 8);
    UltFighterEntry *fe = b->ent;
    const s32 slot = fe->costume;
    const u64 ok = b->bmotion >= 0 ? ult_fighter_model_motion_kind(&fe->m, b->bmotion) : 0;
    const s32 trans = model_bone(&fe->m.m, "trans");
    for (u32 i = 0; i < n; i++) {
        char name[96];
        snprintf(name, sizeof name, "%s/%s", fe->name, pr[i].name);
        if (!strcmp(pr[i].name, "windummy")) continue;   // (Kirby's win1 and win2 lay a second, whole Kirby beside him with their clips: a stand-in the scripts' own visibility would hide)
        if (s_bake_body && !strcmp(pr[i].name, "diver")) continue;   // (Rex once: Pyra's and Mythra's group shows both, each of whose poses brings him)
        bool loading = false;
        UltFighterEntry *ae = prop_entry(m, name, slot, &loading);
        if (!ae) {   // (loading, or no such model: a failed one is not waited for)
            if (ready && loading) *ready = false;
            continue;
        }
        s32 mi = ae->m.m.nbones ? article_motion(ae, pr[i].motion ? pr[i].motion : ok) : -1;
        if (mi < 0 && !pr[i].motion && ae->m.m.nbones) mi = article_motion(ae, ult_win_article_kind(&fe->m, b->bmotion));
        if (v && getenv("SM_VICFX_PROPS"))
            fprintf(stderr, "vicfx: prop %s: %u bones, %u motions, motion 0x%010llx -> %d (%s), at %.0f\n", name, ae->m.m.nbones, ae->m.nmotions,
                    (unsigned long long)(pr[i].motion ? pr[i].motion : ok), (int)mi, pr[i].linked ? "linked" : "laid out", (double)pr[i].at);
        if (!ae->m.m.nbones) continue;
        f32 fr = b->t;
        bool held = false;
        s32 at = -1;
        const char *an = NULL;
        if (mi < 0 || trans < 0) {
            // not laid out by the owner's motion: held at its attach joint. Made linked (generate_article's flag), or not but with a
            // grip and no clip of the owner's motion: Fox's blaster, made unlinked by game_win1 and held by its own status code
            // (HAVE) in his right hand from frame 5 (his win1 has no blaster clip); without a grip its status code places it
            static const char *const kAttach[4] = { "have", "haver", "havel", "attach" };
            for (u32 k = 0; k < 4 && at < 0; k++)
                if ((at = model_bone(&ae->m.m, kAttach[k])) >= 0) an = kAttach[k];
            if (at < 0) continue;
            mi = ae->m.nmotions ? 0 : -1, held = true;
            fr = b->t > pr[i].at ? b->t - pr[i].at : 0.0F;        }
        const bool with = held || ult_prop_ridden(fe->name, pr[i].name);   // (drawn with the body: held, or a vehicle the pose rides)
        if (s_props_mode == PROPS_SCENE ? with : s_props_mode == PROPS_HELD ? !with : false) continue;   // (the passes: the scene's objects behind the fighter, the held ones with him)
        if (s_bake_still && !with && s_props_mode != PROPS_HELD) continue;   // (the baked still has no scene objects)
        if (mi >= 0 && !ult_motion_usable(m, ae, mi)) {
            if (ready) *ready = false;
            if (v && getenv("SM_VICFX_PROPS")) fprintf(stderr, "vicfx: prop %s: motion %d loading\n", name, (int)mi);
            continue;
        }
        if (!v) continue;
        const bool left = pr[i].hand ? pr[i].hand == 1 : an && !strcmp(an, "havel");
        const s32 hand = held ? model_bone(&fe->m.m, left ? "havel" : "haver") : trans;
        if (hand < 0 || (u32)hand >= b->nworld) continue;
        s_pk_attach = held ? at : -1, s_pk_attach_rest = false, s_pk_grab = -1;
        s_pk_motion = mi;
        s_pk_frame = fr;
        RmMtx34 root = b->world[hand];   // (Dr. Mario's win1 throws his capsules: its clip flies HaveL / HaveR off and back, the capsules with them)
        f32 rt[3];   // (laid out: the article's own root motion places it in the owner's space, Zelda's Phantom 28 behind her: the demo pose keeps it at the origin)
        // A win pose keeps its Trans's height (models_bake_begin); a laid out article stands on the scene's floor by its own clip, not by the owner's
        // height: Doc Louis beside Little Mac's win_2 (owner's Trans.y 9.3).
        f32 ot[3];
        if (!held && !strncmp(b->pose, "win", 3) && ult_fighter_motion_trans(&fe->m, b->bmotion, b->t, ot)) root.m[1][3] -= ot[1];
        if (!held && mi >= 0 && ult_fighter_motion_trans(&ae->m, mi, fr, rt))
            for (int k = 0; k < 3; k++) root.m[k][3] += root.m[k][0] * rt[0] + root.m[k][1] * rt[1] + root.m[k][2] * rt[2];
        ult_draw_rest(m, name, ae->costume, &root, 1.0F, NULL, false, v, 0);   // (the entry prop_entry found)
    }
}

static void bake_draw_props(Models *m, ModelsBake *b, const MeshView *v, bool *ready);
u32 models_bake_props_count(Models *m, const ModelsBake *b)
{
    if (!m->fx.props || !b || !b->pose[0] || b->game != MGAME_ULTIMATE || !b->ent) return 0;
    ModelsFxProp pr[8];
    return ult_props_of(m, b, pr, 8);
}

#ifdef SM_HAVE_SM4SH
static void sm4sh_bake_articles(Models *m, const ModelsBake *b, const MeshView *v, bool *ready);
#endif
bool models_bake_props_ready(Models *m, const ModelsBake *b)
{
    bool ready = true;
    if (b && b->game == MGAME_ULTIMATE) ult_bake_props(m, b, NULL, &ready);
#ifdef SM_HAVE_SM4SH
    if (b && b->game == MGAME_SM4SH) {
        bool r1 = true;
        sm4sh_bake_articles(m, b, NULL, &r1);
        ready = ready && r1;
    }
#endif
    if (b && b->nprop) {
        bool r2 = true;
        bake_draw_props(m, b, NULL, &r2);
        ready = ready && r2;
    }
    for (s32 i = 0; b && i < b->nextra; i++)   // (a group's other bodies: the objects their motions show too)
        if (b->extra[i] && !models_bake_props_ready(m, b->extra[i])) ready = false;
    return ready;
}

// The results screen's props of a posed Brawl fighter (brawl_model.h BrawlResultProp; claim brawl.art.result-props): those its demo motion `anim`
// shows at `frame`, each posed by its clip under its root (the owner's bone, or TopN), with the body's light. Nana's own motions ("Win2Nana") show none.
// One of those props (`p`, the owner's row i) in the show `at` at `frame`; `place` (NULL: the owner's bone) the root it is laid from instead.
static void brawl_draw_result_prop(Models *m, BrawlFighterEntry *fe, const RmMtx34 *world, u32 nworld, const BrawlResultProp *p, u32 i, s32 at, f32 frame,
                                   const RmMtx34 *place, f32 scale, const MeshView *v)
{
    BrawlArtGpu *g = brawl_art_gpu(m, fe->m.kind, BRAWL_ART_GROUP_RESULT | (s32)(i << 8), false);
    if (!g || g->m.mdl.nbones > SM_MAX_BONES || g->m.mdl.ndraws > 1024 || g->m.mdl.skin.nslots > RM_MAX_BONES) return;
    static RmMtx34 pw[SM_MAX_BONES];
    static Mat43 pal[RM_MAX_BONES];
    static u32 parts[1024];
    for (u32 h = 0; h < 2 && (h == 0 || (p[i].bone[h] && !place)); h++) {
        s32 b = p[i].bone[h] ? brawl_mdl_find_bone(&fe->m.mdl, p[i].bone[h]) : 0;
        if (!place && (b < 0 || (u32)b >= nworld)) continue;
        const RmMtx34 *rw = place ? place : &world[b];
        Mat43 root;
        for (int r = 0; r < 3; r++)
            for (int q = 0; q < 4; q++) root.m[q][r] = rw->m[r][q] * (q < 3 ? scale : 1.0F);
        const s32 clip = p[i].show[at].clip;
        const f32 cf = p[i].show[at].hold ? 1e9F : frame;   // (hold: the clip's last frame; the pose clamps to its length)
        if (clip >= 0 ? !brawl_article_model_pose_motion(&g->m, (u32)clip, cf, &root, pw)   // (the clip is the owner's motion's: J02Win2 beside Win2)
                      : !brawl_article_model_pose(&g->m, 0.0F, &root, pw))
            continue;
        brawl_article_model_palette(&g->m, pw, pal);
        u32 n = brawl_article_model_parts(&g->m, parts);
        mesh_draw(g->gpu, parts, n, pal, g->m.mdl.skin.nslots, v);
        m->stats.draws++;
    }
}

static void brawl_draw_result_props(Models *m, BrawlFighterEntry *fe, const RmMtx34 *world, u32 nworld, const char *anim, f32 frame, const MeshView *v)
{
    u32 np;
    const BrawlResultProp *p = anim ? brawl_result_props(fe->m.kind, &np) : NULL;
    s32 demo = -1;
    for (s32 d = 0; p && d < BRAWL_DEMO_APPEAL_HI && demo < 0; d++)
        if (!strcmp(anim, fe->m.demo_anim[d])) demo = d;
    for (u32 i = 0; demo >= 0 && i < np; i++) {
        s32 at = -1;
        for (u32 k = 0; k < BRAWL_RESULT_SHOWS && at < 0 && p[i].show[k].demo >= 0; k++)
            if (p[i].show[k].demo == demo && frame >= (f32)p[i].show[k].from && (p[i].show[k].to < 0 || frame < (f32)p[i].show[k].to)) at = (s32)k;
        if (at >= 0) brawl_draw_result_prop(m, fe, world, nworld, p, i, at, frame, NULL, 1.0F, v);
    }
}

// --- the spec's props (bakeport.h BakeProp, `props` in data/css/portrait_bake.toml): objects beside the posed body, one drawing per game ------
// ref: where each game keeps them. Smash 4 and Ultimate: a weapon model of the fighter's own folder ("wario/wariobike", "pikmin/r": Olimar's
// Pikmin by colour r y b w v) with the weapon's animations (a motion name picks one, none: the model at rest). Brawl: a results prop of
// the fighter's Result file (BrawlResultProp.name), posed by the clip of the owner's results motion named by `motion` ("win2") at `frame`.
static RmMtx34 bake_prop_root(const ModelsBake *b, const BakeProp *p)
{
    const f32 r = b->yaw + p->yaw * 3.14159265F / 180.0F, c = cosf(r), sn = sinf(r), u = b->prop_unit;   // (body_matrix's turn)
    f32 x = b->prop_mid[0] + p->pos[0] * u, z = b->prop_mid[2] + p->pos[2] * u;
    if (b->prop_turn != 0.0F) {   // (the place turned about the body's origin as turn_world turns the body)
        const f32 tc = cosf(b->prop_turn), ts = sinf(b->prop_turn), x0 = x;
        x = tc * x0 + ts * z, z = -ts * x0 + tc * z;
    }
    return (RmMtx34){ { { c, 0.0F, sn, x }, { 0.0F, 1.0F, 0.0F, b->prop_mid[1] + p->pos[1] * u }, { -sn, 0.0F, c, z } } };
}

static Sm4shFighterEntry *sm4sh_prop_model(Models *m, const char *name, s32 slot, bool *loading)
{
    static u64 s_missing[128];
    static u32 s_nmissing;
    for (s32 s = slot; s >= 0; s = s ? 0 : -1) {
        const u64 key = job_key(SK_SM4SH_F, name, true, s);
        bool miss = false;
        for (u32 i = 0; i < s_nmissing && !miss; i++) miss = s_missing[i] == key;
        if (miss) continue;
        Sm4shFighterEntry *e = sm4sh_entry_at(m, name, s, true);
        if (e) return e;
        AsyncSlot *f = slot_by_key(m, SK_SM4SH_F, key, SLOT_FAILED);
        if (!f) {
            *loading = true;
            return NULL;
        }
        slot_release(m, f);
        if (s_nmissing < 128) s_missing[s_nmissing++] = key;
    }
    return NULL;
}

// Smash 4's articles a pose holds (Sonic's Chaos Emerald in his win2): the motion's game script makes the article anchored to him
// (GENERATE_ARTICLE, Set_Anchored_Article_Action: Sonic's win2 makes article 2 and sets its action 0, his win2_wait its action 1), and
// the article's own clip of the motion's name ("win2", "win2wait": the motion's without the underscore) places it in his space from
// his origin. The scripts name the article by its index, whose folder is not read (the fighter's weapon table), so the pairs are
// listed (claim sm4sh.model.pose-articles). Drawn with the body in the still and the live panel (bake_draw), so the hand-off keeps it.
#ifdef SM_HAVE_SM4SH
static const struct { const char *fighter, *motion, *art; } kSm4shPoseArticles[] = {
    { "sonic", "win2", "chaosemerald" },   // (win2 and win2_wait)
    // Toon Link: win1 makes article 7, win2 and win3 article 8: the Wind Waker (takt: clips win1, win1wait) and the pig (pig: win2, win2wait, win3,
    // win3wait), the folders whose clips those motions name
    { "toonlink", "win1", "takt" }, { "toonlink", "win2", "pig" }, { "toonlink", "win3", "pig" },
    { "koopajr", "win2", "kart" }, { "koopajr", "win3", "magichand" }, { "kamui", "win3", "waterdragon" }, { "mariod", "win2", "stethoscope" },
    { "lucas", "win1", "needle" }, { "pacman", "win2", "bigpacman" }, { "pacman", "win3", "artisticpoint" }, { "ryu", "win2", "sack" },
    { "murabito", "win1", "beetle" }, { "murabito", "win1", "butterflynet" }, { "wario", "win2", "wariobike" },
    { "metaknight", "win1", "mantle" }, { "metaknight", "win2", "mantle" }, { "szerosuit", "win1", "paralyzer" }, { "szerosuit", "win1", "whip" },
};
static void sm4sh_bake_articles(Models *m, const ModelsBake *b, const MeshView *v, bool *ready)
{
    if (ready) *ready = true;
    if (!b || b->game != MGAME_SM4SH || !b->ent || !b->pose[0]) return;
    Sm4shFighterEntry *fe = b->ent;
    for (u32 i = 0; i < SM_ARRAY_COUNT(kSm4shPoseArticles); i++) {
        const size_t lm = strlen(kSm4shPoseArticles[i].motion);
        if (strcmp(fe->name, kSm4shPoseArticles[i].fighter) || strncmp(b->pose, kSm4shPoseArticles[i].motion, lm)) continue;
        if (b->pose[lm] && b->pose[lm] != '_' && b->pose[lm] != '@') continue;   // (win2, win2_wait; not win20)
        char name[96], clipname[48];
        snprintf(name, sizeof name, "%s/%s", fe->name, kSm4shPoseArticles[i].art);
        u32 k = 0;
        for (const char *q = b->pose; *q && *q != '@' && k + 1 < sizeof clipname; q++)
            if (*q != '_') clipname[k++] = *q;
        clipname[k] = 0;
        bool loading = false;
        Sm4shFighterEntry *pe = sm4sh_prop_model(m, name, fe->costume, &loading);
        if (!pe) {
            if (ready && loading) *ready = false;
            continue;
        }
        if (!v || !pe->m.nbones || pe->m.nbones > 1024) continue;
        static RmMtx34 aw[1024];
        const s32 clip = sm4sh_article_motion(&pe->am, sm4sh_crc32_lower(clipname));
        if (clip < 0 || !sm4sh_article_pose(&pe->m, &pe->am, clip, b->t, aw)) continue;   // (no clip of this motion: not shown)
        const f32 c = cosf(b->yaw), sn = sinf(b->yaw);   // (turn_world's: the body's turn about his origin)
        const RmMtx34 root = { { { c, 0.0F, sn, 0.0F }, { 0.0F, 1.0F, 0.0F, 0.0F }, { -sn, 0.0F, c, 0.0F } } };
        for (u32 q = 0; q < pe->m.nbones; q++) aw[q] = mtx34_mul(&root, &aw[q]);
        sm4sh_draw_posed(m, pe, aw, -1, 0.0F, 0.0F, v);
    }
}
#endif

static void bake_draw_props(Models *m, ModelsBake *b, const MeshView *v, bool *ready)
{
    if (ready) *ready = true;
    for (s32 i = 0; i < b->nprop; i++) {
        const BakeProp *p = &b->prop[i];
        const RmMtx34 root = bake_prop_root(b, p);
        char name[96];
        switch (b->game) {
        case MGAME_ULTIMATE: {
            UltFighterEntry *fe = b->ent;
            snprintf(name, sizeof name, "%s/%s", fe->name, p->art);
            bool loading = false;
            UltFighterEntry *ae = prop_entry(m, name, fe->costume, &loading);
            if (!ae) {
                if (ready && loading) *ready = false;
                break;
            }
            s32 mi = p->motion[0] && ae->m.m.nbones ? article_motion(ae, ult_hash40(p->motion)) : -1;
            if (mi >= 0 && !ult_motion_usable(m, ae, mi)) {
                if (ready) *ready = false;
                break;
            }
            if (!v) break;
            s_pk_attach = -1, s_pk_motion = mi, s_pk_frame = p->frame;
            ult_draw_rest(m, name, ae->costume, &root, p->scale, NULL, false, v, 0);
            break;
        }
#ifdef SM_HAVE_SM4SH
        case MGAME_SM4SH: {
            Sm4shFighterEntry *fe = b->ent;
            static RmMtx34 aw[1024];
            snprintf(name, sizeof name, "%s/%s", fe->name, p->art);
            bool loading = false;
            Sm4shFighterEntry *pe = sm4sh_prop_model(m, name, fe->costume, &loading);
            if (!pe) {
                if (ready && loading) *ready = false;
                break;
            }
            if (!v || !pe->m.nbones || pe->m.nbones > 1024) break;
            const s32 clip = p->motion[0] ? sm4sh_article_motion(&pe->am, sm4sh_crc32_lower(p->motion)) : -1;
            if (clip < 0 || !sm4sh_article_pose(&pe->m, &pe->am, clip, p->frame, aw))
                for (u32 k = 0; k < pe->m.nbones; k++) aw[k] = pe->m.bind[k];
            for (u32 k = 0; k < pe->m.nbones; k++) {
                aw[k] = mtx34_mul(&root, &aw[k]);
                if (p->scale != 1.0F)
                    for (int r = 0; r < 3; r++)
                        for (int c = 0; c < 3; c++) aw[k].m[r][c] *= p->scale;   // (about the prop's own origin: its bones' places are not scaled)
            }
            sm4sh_draw_posed(m, pe, aw, -1, 0.0F, 0.0F, v);
            break;
        }
#endif
        case MGAME_BRAWL: {
            BrawlFighterEntry *fe = b->ent;
            u32 np;
            const BrawlResultProp *rp = brawl_result_props(fe->m.kind, &np);
            static const struct { const char *name; s32 demo; } kDemo[] = { { "win1", BRAWL_DEMO_WIN1 }, { "win1_wait", BRAWL_DEMO_WIN1_WAIT },
                { "win2", BRAWL_DEMO_WIN2 }, { "win2_wait", BRAWL_DEMO_WIN2_WAIT }, { "win3", BRAWL_DEMO_WIN3 }, { "win3_wait", BRAWL_DEMO_WIN3_WAIT } };
            s32 demo = -1;
            for (u32 k = 0; k < SM_ARRAY_COUNT(kDemo); k++)
                if (!strcmp(kDemo[k].name, p->motion)) demo = kDemo[k].demo;
            for (u32 k = 0; v && rp && k < np; k++) {
                if (!rp[k].name || strcmp(rp[k].name, p->art)) continue;
                s32 at = -1;
                for (u32 q = 0; q < BRAWL_RESULT_SHOWS && at < 0 && rp[k].show[q].demo >= 0; q++)
                    if (rp[k].show[q].demo == demo) at = (s32)q;
                if (at < 0) at = 0;   // (a motion it isn't shown in: its first show)
                brawl_draw_result_prop(m, fe, b->world, (u32)b->nworld, rp, k, at, p->frame, &root, p->scale, v);
            }
            break;
        }
        default: break;
        }
    }
}

void models_bake_props_set(Models *m, ModelsBake *b, const BakeProp *p, s32 n)
{
    if (!b) return;
    b->nprop = 0;
    if (n > BAKE_PROPS) n = BAKE_PROPS;
    if (n <= 0) return;
    f32 mn[3], mx[3];   // (the body alone: the props' places are in its heights)
    if (!bake_fit_one(m, b, mn, mx)) return;
    const f32 hgt = mx[1] - mn[1], wid = mx[0] - mn[0];   // (the larger side: Olimar's pose lies on the ground)
    b->prop_mid[0] = (mn[0] + mx[0]) * 0.5F, b->prop_mid[1] = mn[1], b->prop_mid[2] = (mn[2] + mx[2]) * 0.5F;
    b->prop_unit = fmaxf(hgt, wid) > 1e-3F ? fmaxf(hgt, wid) : 1.0F;
    memcpy(b->prop, p, sizeof *p * (size_t)n);
    b->nprop = n;
}

// A posed fighter drawn: the theme's colours (themed) or the costume as it is, the eyes' blink clock (Smash 4, Ultimate).
static void bake_draw(Models *m, ModelsBake *b, const MeshView *v, bool themed, f32 blink)
{
    bool td = m->theme_draw;
    m->theme_draw = themed;
    mesh_set_capture_tag(BAKE_TAG(s_bake_body, 0));   // (the bone layer: this body's)
    switch (b->game) {
    case MGAME_SSB64: {   // (draw_fighter_at's, from the bake's own joints)
        FighterEntry *fe = b->ent;
        Mat43 pal[SSB64_PALETTE];
        SSB64PartState ps;
        if (b->motion >= 0) ssb64_parts_at(&fe->m, b->motion, b->t, &ps);   // (a main motion: its script's parts)
        else if (b->demo >= 0) ssb64_parts_demo_at(&fe->m, b->demo, b->t, &ps);   // (a demo motion: its script's eyes and hands)
        else ssb64_parts_default(&fe->m, &ps);
        u32 parts[SSB64_JOINTS];
        u32 n = fighter_parts(fe, &b->tree, &ps, parts);
        palette(b->w64, &b->tree, pal);
        fskin_recolor(m, &fe->sk);
        SuitDrawn *sd = suit_of(MGAME_SSB64, fe->m.kind, NULL, fe->costume);   // (the room theme's props: only while a caller set s_suit_ctx, the MLG winner's scene)
        suit_before(sd, fe->gpu);
        mesh_draw(fe->gpu, parts, n, suit_body_palette(sd, pal, SSB64_PALETTE), SSB64_PALETTE, v);
        if (sd) ssb64_suit_after(sd, b->w64, &b->tree, parts, n, pal, v);
        else suit_body_end();
        m->stats.draws++;
        break;
    }
    case MGAME_MELEE: {
        MeleePartState ps;
        if (b->motion >= 0) melee_parts_at(&((MeleeFighterEntry *)b->ent)->m, b->motion, b->t, &ps);   // (an action: its script's parts)
        else if (b->demo >= 0) melee_parts_demo_at(&((MeleeFighterEntry *)b->ent)->m, b->demo, b->t, &ps);   // (a demo motion: its row's script's)
        else melee_parts_default(&((MeleeFighterEntry *)b->ent)->m, &ps);
        if (!ps.hidden) {   // (hidden: the script's command 25, Falco's leap off the screen)
            melee_draw_posed(m, b->ent, b->world, &ps, v);
            if (b->motion < 0) melee_draw_demo_prop(m, b->ent, b->world, b->demo, b->t, v);   // (the results' props: Fox's blaster, Ness's bat)
        }
        break;
    }
    case MGAME_BRAWL:
        brawl_draw_posed(m, b->ent, b->world, b->sub, b->anim, b->frame, v, 0, NULL, 0);
        brawl_draw_result_props(m, b->ent, b->world, (u32)b->nworld, b->anim, b->frame, v);   // (the victory poses' props)
        break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        // the Model_Changer states the pose's scripts set (ModelsFxHooks.parts, the victory index's rows: Toon Link's sword and shield on his back)
        static u8 force[256];
        u8 mchg[S4_MCHG];
        const Sm4shFighterEntry *fe = b->ent;
        memset(force, 0, sizeof force);
        if (m->fx.parts && b->pose[0] && fe->m.nmeshes <= 256 && m->fx.parts(m->fx.user, MGAME_SM4SH, b->kind, b->pose, b->t, mchg, S4_MCHG) &&
            sm4sh_part_meshes(&fe->m, fe->name, mchg, -1, force))
            s_sm4sh_force = force;
        sm4sh_draw_posed(m, b->ent, b->world, b->motion, b->mframe, blink, v);
        mesh_set_capture_tag(0);
        sm4sh_bake_articles(m, b, v, NULL);   // (the articles its pose holds: Sonic's emerald)
        break;
    }
#endif
    case MGAME_ULTIMATE: {
        if (s_props_mode == PROPS_SCENE) {   // (the objects alone, first and cut to the box: the body is drawn over them afterwards)
            mesh_set_capture_tag(0);
            ult_bake_props(m, b, v, NULL);
            return;
        }
        ult_draw_posed(m, b->ent, b->world, b->motion, b->mframe, blink, v);
        mesh_set_capture_tag(0);
        ult_bake_props(m, b, v, NULL);   // (the articles its scripts show: the victory poses' props)
        break;
    }
    default: break;
    }
    mesh_set_capture_tag(0);
    if (b->nprop) bake_draw_props(m, b, v, NULL);   // (the spec's props: beside the body)
    for (s32 i = 0; i < b->nextra; i++) {   // the group's other bodies, each in the view moved to its place
        f32 mm[16];
        body_matrix(b->place[i], bake_unit(m, b), mm);
        MeshView v2 = *v;
        mesh_mat_mul(v2.view, v->view, mm);
        mesh_mat_mul(v2.view_proj, v->view_proj, mm);
        const u32 sb = s_bake_body;
        s_bake_body = (u32)i + 1;
        bake_draw(m, b->extra[i], &v2, themed, blink);
        s_bake_body = sb;
    }
    m->theme_draw = td;
}

static bool s_bake_wear;   // models_bake_wear: the portrait bake's draws wear the room theme's props
void models_bake_wear(bool on) { s_bake_wear = on; }
void models_bake_wear_prefetch(s32 game, s32 kind, s32 costume) { suit_prefetch(game, kind, costume); }

void models_bake_draw(Models *m, ModelsBake *b, const MeshView *v)
{
    s_bake_still = true;
    if (s_bake_wear) suit_ctx_posed(true, 0, 0);   // (a themed portrait's variant: bakeport.h bakeport_variant_key)
    bake_draw(m, b, v, false, 0.0F);   // the costume as it is: a theme's colours are the composite's
    if (s_bake_wear) suit_ctx_posed(false, 0, 0);
    s_bake_still = false;
}

const SkLabels *models_bake_labels(const ModelsBake *b, const f32 (**mean)[3], const u32 **count)
{
    const SkSkin *s = NULL;
    switch (b->game) {
    case MGAME_SSB64: s = ((FighterEntry *)b->ent)->sk.skin; break;
    case MGAME_MELEE: s = ((MeleeFighterEntry *)b->ent)->sk.skin; break;
    case MGAME_BRAWL: s = ((BrawlFighterEntry *)b->ent)->sk.skin; break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: s = ((Sm4shFighterEntry *)b->ent)->sk.skin; break;
#endif
    case MGAME_ULTIMATE: {
        const UltSkin *u = ((UltFighterEntry *)b->ent)->skin;
        if (!u) return NULL;
        *mean = (const f32(*)[3])u->mean, *count = u->count;
        return &u->lab;
    }
    default: break;
    }
    if (!s) return NULL;
    *mean = (const f32(*)[3])s->mean, *count = s->count;
    return &s->lab;
}

void models_bake_end(ModelsBake *b)
{
    if (!b) return;
    for (s32 i = 0; i < b->nextra; i++) models_bake_end(b->extra[i]);
    free(b->world);
    free(b->w64);
    free(b);
}

f32 models_bake_length(const ModelsBake *b) { return b ? b->len : 0.0F; }

f32 models_bake_match_scale(const ModelsBake *b)
{
    if (!b) return 0.0F;
    switch (b->game) {
    case MGAME_SSB64: {   // posed at the select screen's TopN scale; a match's is FTAttributes.size (ref: ftmanager.c ftManagerMakeFighter)
        const FighterEntry *e = b->ent;
        const f32 d = ssb64_demo_scale(b->kind);
        return e && d > 0.0F && e->m.skel.size > 0.0F ? e->m.skel.size / d : 0.0F;
    }
    case MGAME_MELEE: return 1.0F;   // (melee_clip_pose applies ftCo_DatAttrs.model_scaling, as a match does)
    default: return 0.0F;            // Brawl, Smash 4, Ultimate: posed at 1; the match's scale is the sim's (the caller's)
    }
}

// --- the pose studio and the select screen's live fighter after a baked still (bakeseq.h) ----------------------------

s32 models_bake_motions(Models *m, s32 game, s32 kind, s32 costume, char (*names)[48], s32 max)
{
    static const char *const kDemo[] = { "wait", "selected", "win1", "win1_wait", "win2", "win2_wait", "win3", "win3_wait", "win4", "lose",
                                         "appeal_hi", "appeal_s", "appeal_lw" };
    s32 n = 0;
    if (game == MGAME_ULTIMATE) {   // every motion the fighter has
        CostumeRef cr;
        UltFighterEntry *e = costume_ref(m, game, kind, costume, &cr) && cr.name ? ult_fighter_at(m, cr.name, cr.slot) : NULL;
        if (!e && cr.name && slot_by_key(m, SK_ULT_F, job_key(SK_ULT_F, cr.name, 0, cr.slot), SLOT_FAILED)) return 0;
        if (!e) return -1;
        const UltGame *g = ult_loader();
        for (u32 i = 0; i < e->m.nmotions && n < max; i++) {
            u64 h = ult_fighter_model_motion_kind(&e->m, (s32)i);
            const char *l = g && g->labels ? ult_label(g->labels, h) : NULL;
            if (!l) continue;   // (a motion without a name can't be written down)
            bool dup = false;
            for (s32 k = 0; k < n && !dup; k++) dup = !strcmp(names[k], l);
            if (!dup) snprintf(names[n++], 48, "%s", l);
        }
        return n;
    }
    // the other games: the demo motions this fighter has (their short names, as before), then every motion of its own
    char err[96];
    bool any = false;
    for (u32 i = 0; i < SM_ARRAY_COUNT(kDemo) && n < max; i++) {
        if (bake_demo(game, kind, kDemo[i]) < 0) continue;   // (not a demo name of this game: its own motions may have it)
        ModelsBakePose p;
        memset(&p, 0, sizeof p);
        snprintf(p.motion, sizeof p.motion, "%s", kDemo[i]);
        ModelsBake *b = models_bake_begin(m, game, kind, costume, &p, err, sizeof err);
        if (!b) {
            if (!strstr(err, "no pose") && !strstr(err, "no motion")) return -1;   // (still importing)
            continue;
        }
        any = true;
        snprintf(names[n++], 48, "%s", kDemo[i]);
        models_bake_end(b);
    }
    if (!any) {   // (no demo motion: the model may still be importing)
        ModelsBakePose p;
        memset(&p, 0, sizeof p);
        snprintf(p.motion, sizeof p.motion, "%s", "\x01");   // (a name nothing has: "no pose" once the model is there)
        ModelsBake *b = models_bake_begin(m, game, kind, costume, &p, err, sizeof err);
        models_bake_end(b);
        if (!strstr(err, "no pose")) return -1;
    }
    switch (game) {
    case MGAME_SSB64: {
        FighterEntry *e = fighter(m, kind, costume);
        char raw[64];
        for (s32 i = 0; e && e->m.motion && i < e->m.nmotions; i++)
            if (e->m.motion[i].anim_file) motion_add(names, &n, max, ssb64_motion_name(e->m.kind, i, raw, sizeof raw));
        break;
    }
    case MGAME_MELEE: {
        MeleeFighterEntry *e = melee_fighter(m, kind, costume);
        if (e && e->m.act_name && !e->m.acts_checked && lock_try(m, SM_GAME_MELEE)) {
            melee_actions_check(&e->m);   // (the results' and intros' entries index other files: left out)
            lock_release(m, SM_GAME_MELEE);
        }
        if (e && !e->m.acts_checked) return -1;
        for (s32 i = 0; e && e->m.act_name && i < e->m.nactions; i++)
            if (e->m.act_name[i][0] && !e->m.act_bad[i]) motion_add(names, &n, max, e->m.act_name[i]);
        break;
    }
    case MGAME_BRAWL: {
        BrawlFighterEntry *e = brawl_fighter(m, kind, costume);
        s32 nm = e ? brawl_model_motion_count(&e->m) : 0;
        for (s32 i = 0; i < nm; i++) {
            const char *raw = brawl_model_motion_name(&e->m, i);
            if (raw) motion_add(names, &n, max, raw);
        }
        break;
    }
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        CostumeRef cr;
        Sm4shFighterEntry *e = costume_ref(m, game, kind, costume, &cr) && cr.name ? sm4sh_fighter_at(m, cr.name, cr.slot)
                               : kind >= 0 && kind < SM4SH_NKINDS_V117 ? sm4sh_fighter(m, kSm4shKindNamesV117[kind], costume)
                                                                       : NULL;
        for (u32 i = 0; e && i < e->demo.nmot; i++) motion_add(names, &n, max, e->demo.mot_name[i]);
        break;
    }
#endif
    default: break;
    }
    return n;
}

// The posed fighter's extent: orthographic views from the front, coarse to fine (portraitbake's fit_bounds).
static f32 s_fit_ztop;
static f32 s_fit_xtop;   // bake_fit_one's last: the x of the middle of the pixels in the top quarter of the box's height
static bool bake_fit_one(Models *m, ModelsBake *b, f32 mn[3], f32 mx[3])
{
    static MeshTarget *t;
    static f32 *px;
    const u32 R = 192;
    if (!t) t = mesh_target_create_float(R, R), px = malloc((size_t)R * R * 4 * sizeof(f32));
    if (!t || !px) return false;
    f32 half = 1.0e5F, ctr[3] = { 0, 0, 0 };
    bool found = false, checking = false;
    f32 keep[2][3];
    for (int it = 0; it < 40; it++) {
        f32 view[16], proj[16];
        mesh_mat_lookat(view, (Vec3){ ctr[0], ctr[1], ctr[2] + half * 4.0F }, (Vec3){ ctr[0], ctr[1], ctr[2] }, (Vec3){ 0, 1, 0 });
        f32 l = -half, r = half, bo = -half, tp = half, zn = half * 0.01F, zf = half * 8.0F;
        memset(proj, 0, sizeof proj);
        proj[0] = 2.0F / (r - l), proj[5] = 2.0F / (tp - bo), proj[10] = -2.0F / (zf - zn);
        proj[12] = -(r + l) / (r - l), proj[13] = -(tp + bo) / (tp - bo), proj[14] = -(zf + zn) / (zf - zn), proj[15] = 1.0F;
        MeshView v;
        memset(&v, 0, sizeof v);
        mesh_mat_mul(v.view_proj, proj, view);
        memcpy(v.view, view, sizeof view);
        v.tint[0] = v.tint[1] = v.tint[2] = v.tint[3] = 1.0F;
        mesh_target_begin(t, 0, 0, 0);
        mesh_set_capture(MESH_CAPTURE_POSITION);
        bake_draw(m, b, &v, false, 0.0F);
        mesh_set_capture(MESH_CAPTURE_OFF);
        mesh_target_end(t);
        if (!mesh_target_read(t, px)) return false;
        f32 lo[3] = { 1e30F, 1e30F, 1e30F }, hi[3] = { -1e30F, -1e30F, -1e30F };
        u32 cov = 0;
        bool edge = false;
        for (u32 y = 0; y < R; y++)
            for (u32 x = 0; x < R; x++) {
                const f32 *q = px + ((size_t)y * R + x) * 4;
                if (q[3] < 0.5F) continue;
                f32 p[3];   // eye -> world (the view is a translation)
                for (int j = 0; j < 3; j++) p[j] = view[j * 4 + 0] * (q[0] - view[12]) + view[j * 4 + 1] * (q[1] - view[13]) + view[j * 4 + 2] * (q[2] - view[14]);
                for (int k = 0; k < 3; k++) lo[k] = fminf(lo[k], p[k]), hi[k] = fmaxf(hi[k], p[k]);
                cov++;
                if (x == 0 || y == 0 || x + 1 == R || y + 1 == R) edge = true;
            }
        s_fit_xtop = 0.5F * (lo[0] + hi[0]), s_fit_ztop = 0.5F * (lo[2] + hi[2]);   // (the middle of the top quarter of the box's height: where the head is, for the MLG winner's scene)
        if (cov) {
            f32 sx = 0.0F, sz = 0.0F;
            u32 sn = 0;
            const f32 ycut = hi[1] - 0.25F * (hi[1] - lo[1]);
            for (u32 y = 0; y < R; y++)
                for (u32 x = 0; x < R; x++) {
                    const f32 *q = px + ((size_t)y * R + x) * 4;
                    if (q[3] < 0.5F) continue;
                    const f32 py = view[4] * (q[0] - view[12]) + view[5] * (q[1] - view[13]) + view[6] * (q[2] - view[14]);
                    if (py < ycut) continue;
                    sx += view[0] * (q[0] - view[12]) + view[1] * (q[1] - view[13]) + view[2] * (q[2] - view[14]),
                        sz += view[8] * (q[0] - view[12]) + view[9] * (q[1] - view[13]) + view[10] * (q[2] - view[14]), sn++;
                }
            if (sn) s_fit_xtop = sx / (f32)sn, s_fit_ztop = sz / (f32)sn;
        }
        if (checking) {   // the wide look: anything apart from what was framed (2 pixels' slack)?
            checking = false;
            f32 tol = 4.0F * half / (f32)R;
            bool more = false;
            for (int k = 0; k < 2; k++) more = more || lo[k] < keep[0][k] - tol || hi[k] > keep[1][k] + tol;
            if (!more) {
                for (int k = 0; k < 3; k++) mn[k] = keep[0][k], mx[k] = keep[1][k];
                return true;
            }
        }
        if (!cov) {
            half = found ? half * 2.0F : half / 8.0F;
            continue;
        }
        found = true;
        f32 ext = fmaxf(fmaxf(hi[0] - lo[0], hi[1] - lo[1]), hi[2] - lo[2]);
        for (int k = 0; k < 3; k++) mn[k] = lo[k], mx[k] = hi[k], ctr[k] = (lo[k] + hi[k]) * 0.5F;
        if (edge) {
            half *= 2.0F;
            continue;
        }
        if (ext > half * 0.9F && cov >= 300) {   // all of it, filling the view: precise enough, once a view 8x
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

// A group's unit: its primary's height in the game's model units (bakeport.c kGroups, measured with portraitbake's bounds).
static f32 bake_unit(Models *m, ModelsBake *b)
{
    (void)m;
    const BakeGroup *g = bake_group_of_kind(b->game, b->kind);
    return g && g->unit > 0.0F ? g->unit : 1.0F;
}

// The posed fighter's extent in its model space; a group's: the union of its bodies' boxes at their places.
bool models_bake_fit(Models *m, ModelsBake *b, f32 mn[3], f32 mx[3])
{
    const s32 n = b->nextra;
    b->nextra = 0;
    const bool ok = bake_fit_one(m, b, mn, mx);
    b->nextra = n;
    if (!ok) return false;
    if (n) {
        const f32 u = bake_unit(m, b);
        for (s32 i = 0; i < n; i++) {
            f32 a[3], c[3];
            if (!bake_fit_one(m, b->extra[i], a, c)) continue;
            f32 mm[16];
            body_matrix(b->place[i], u, mm);
            for (s32 q = 0; q < 8; q++) {   // (the box's corners moved to the body's place)
                const f32 px = q & 1 ? c[0] : a[0], py = q & 2 ? c[1] : a[1], pz = q & 4 ? c[2] : a[2];
                for (s32 k = 0; k < 3; k++) {
                    const f32 w = mm[k] * px + mm[4 + k] * py + mm[8 + k] * pz + mm[12 + k];
                    mn[k] = fminf(mn[k], w), mx[k] = fmaxf(mx[k], w);
                }
            }
        }
    }
    return true;
}

// A group's other bodies (bakeport.h bake_group) beside b, posed like it (their own wait when they lack the pose), each at
// body[i] (x, y in the primary's heights, scale). All or none: false while one is still importing (try again next frame; the
// bodies begun are let go). Called again once they are in, it only moves them.
bool models_bake_group(Models *m, ModelsBake *b, const struct BakeGroup *g, const f32 (*body)[5], const ModelsBakePose *p)
{
    _Static_assert(BAKE_BODY_F == 5, "models.h's body places");
    if (!b || !g) return false;
    bool all = true;
    if (!b->nextra) {
        for (s32 i = 1; i < g->n && b->nextra < 3; i++) {
            const s32 kind = bake_group_kind(g, i);
            char err[128];
            ModelsBake *x = kind >= 0 ? models_bake_begin(m, b->game, kind, b->costume, p, err, sizeof err) : NULL;
            if (!x && kind >= 0) {
                ModelsBakePose w;
                memset(&w, 0, sizeof w);
                w.yaw = p->yaw;
                x = models_bake_begin(m, b->game, kind, b->costume, &w, err, sizeof err);
            }
            if (!x) {
                all = false;
                break;
            }
            b->extra[b->nextra] = x;
            memcpy(b->place[b->nextra], body[i - 1], sizeof b->place[0]);
            b->nextra++;
        }
        if (!all) {
            for (s32 i = 0; i < b->nextra; i++) models_bake_end(b->extra[i]);
            b->nextra = 0;
        }
    } else {
        for (s32 i = 0; i < b->nextra && i < g->n - 1; i++) memcpy(b->place[i], body[i], sizeof b->place[0]);
    }
    // Brawl's Nana stands on Popo's place (bakeport.c kGroups: x 0): her own results motions (Win1Nana ..) carry her beside him, as the game makes
    // her on his spot. In a motion she has no own version of (the wait: the relative-scale bakes) she would stand inside him: a step to his left
    for (s32 i = 0; i < b->nextra; i++) {
        const ModelsBake *x = b->extra[i];
        if (x->game == MGAME_BRAWL && x->kind == BRAWL_KIND_NANA && b->place[i][0] == 0.0F && (!x->anim || !strstr(x->anim, "Nana")))
            b->place[i][0] = 0.5F;
    }
    return all;
}

// A track's bake (its motion at t, turned by the spin), NULL when it can't be posed (yet).
static ModelsBake *seq_track(Models *m, s32 game, s32 kind, s32 costume, const BakeSpec *s, s32 track, f32 t, f32 rot)
{
    ModelsBakePose p;
    memset(&p, 0, sizeof p);
    snprintf(p.motion, sizeof p.motion, "%s", bake_seq_motion(s, game, track));
    p.frame = t;
    p.yaw = s->yaw + rot;
    if (track == BSEQ_STILL) snprintf(p.expr, sizeof p.expr, "%s", s->face), p.expr_frame = s->face_frame;
    char err[96];
    ModelsBake *b = models_bake_begin(m, game, kind, costume, &p, err, sizeof err);
    if (!b && track == BSEQ_IDLE && strcmp(p.motion, "wait") && (strstr(err, "no pose") || strstr(err, "no motion"))) {   // a missing idle: the wait loop
        snprintf(p.motion, sizeof p.motion, "wait");
        b = models_bake_begin(m, game, kind, costume, &p, err, sizeof err);
    }
    return b;
}

// Whether the fighter has a motion by that name: 1 yes, 0 no, -1 not known yet (importing) or never (the model failed).
static s32 seq_has_motion(Models *m, s32 game, s32 kind, s32 costume, const char *name)
{
    ModelsBakePose p;
    memset(&p, 0, sizeof p);
    snprintf(p.motion, sizeof p.motion, "%s", name);
    char err[96];
    ModelsBake *b = models_bake_begin(m, game, kind, costume, &p, err, sizeof err);
    if (b) {
        models_bake_end(b);
        return 1;
    }
    return strstr(err, "no pose") || strstr(err, "no motion") ? 0 : -1;
}

s32 models_seq_resolve(Models *m, s32 game, s32 kind, s32 costume, BakeSpec *s, char *note, size_t notelen)
{
    if (note && notelen) note[0] = 0;
    // (the defaults made explicit, so a rename reaches them)
    if (!s->idle[0]) snprintf(s->idle, sizeof s->idle, "%s", bake_seq_motion(s, game, BSEQ_IDLE));
    if (!s->select[0]) snprintf(s->select, sizeof s->select, "%s", bake_seq_motion(s, game, BSEQ_SELECT));
    if (!s->motion[0]) snprintf(s->motion, sizeof s->motion, "%s", bake_seq_motion(s, game, BSEQ_STILL));
    static const s32 kOrder[] = { BSEQ_STILL, BSEQ_SELECT, BSEQ_IDLE, BSEQ_SELECT_IDLE };
    for (u32 i = 0; i < SM_ARRAY_COUNT(kOrder); i++) {
        char name[BAKE_NAME];
        snprintf(name, sizeof name, "%s", bake_seq_motion(s, game, kOrder[i]));
        if (!name[0]) continue;   // (no select idle: back to idle)
        s32 r = seq_has_motion(m, game, kind, costume, name);
        if (r < 0) return 0;
        if (r > 0) continue;
        char cand[24][BAKE_NAME];
        s32 n = bake_motion_fallbacks(game, name, cand, 24), k = 0;
        for (; k < n; k++) {
            r = seq_has_motion(m, game, kind, costume, cand[k]);
            if (r < 0) return 0;
            if (r > 0) break;
        }
        if (k == n) {
            if (kOrder[i] == BSEQ_STILL) return -1;   // (nothing to pose at all)
            continue;                                  // (no select motion: a press plays nothing; models_seq_lengths)
        }
        if (note && notelen) {
            size_t l = strlen(note);
            snprintf(note + l, notelen - l, "%s%s -> %s", l ? ", " : "", name, cand[k]);
        }
        bake_spec_rename_motion(s, name, cand[k]);
    }
    if (s->face[0] && seq_has_motion(m, game, kind, costume, s->face) == 0) s->face[0] = 0, s->face_frame = 0.0F;   // (its own face)
    return 1;
}

bool models_seq_lengths(Models *m, s32 game, s32 kind, s32 costume, const BakeSpec *s, BakeSeqLens *out)
{
    memset(out, 0, sizeof *out);
    for (s32 k = 0; k < BSEQ_TRACKS; k++) {
        if (k == BSEQ_SELECT_IDLE && !bake_seq_motion(s, game, k)[0]) {   // none (SSB64's): back to idle after the select
            out->len[k] = -1.0F;
            continue;
        }
        ModelsBake *b = seq_track(m, game, kind, costume, s, k, 0.0F, 0.0F);
        if (!b) {
            if (k == BSEQ_IDLE || k == BSEQ_STILL) return false;   // (importing, or no such pose: nothing to play)
            out->len[k] = -1.0F;   // no select motion: a press plays nothing; no select_idle: back to idle
            continue;
        }
        out->len[k] = b->len;
        models_bake_end(b);
    }
    return true;
}

// to's bones = from's + (to's - from's) * w
static void lerp_bake(ModelsBake *to, const ModelsBake *from, f32 w)
{
    if (to->w64 && from->w64)
        for (u32 j = 0; j < SSB64_JOINTS; j++) to->w64[j] = lerp43(&from->w64[j], &to->w64[j], w);
    u32 n = to->nworld < from->nworld ? to->nworld : from->nworld;
    for (u32 j = 0; to->world && from->world && j < n; j++)
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 4; k++) to->world[j].m[r][k] = from->world[j].m[r][k] + (to->world[j].m[r][k] - from->world[j].m[r][k]) * w;
}

// A track at frame t, or at a loop's seam its frame t blended toward t2 by w (the bones; the parts the nearer's).
static ModelsBake *seq_track_seam(Models *m, s32 game, s32 kind, s32 costume, const BakeSpec *s, s32 track, f32 t, f32 t2, f32 w, f32 rot)
{
    ModelsBake *b = seq_track(m, game, kind, costume, s, track, w >= 0.5F ? t2 : t, rot);
    if (!b || w <= 0.0F) return b;
    ModelsBake *o = seq_track(m, game, kind, costume, s, track, w >= 0.5F ? t : t2, rot);
    if (o) lerp_bake(b, o, w >= 0.5F ? w : 1.0F - w);
    models_bake_end(o);
    return b;
}

void models_set_fx(Models *m, const ModelsFxHooks *h)
{
    if (!m) return;
    if (h) m->fx = *h;
    else memset(&m->fx, 0, sizeof m->fx);
}

bool models_bake_skel(const ModelsBake *b, ModelsBakeSkel *out)
{
    memset(out, 0, sizeof *out);
    if (b && b->game == MGAME_SSB64 && b->w64 && b->ent) {   // (its joints are Mat43s: w43)
        out->w43 = b->w64, out->nworld = SSB64_JOINTS, out->yaw = b->yaw, out->demo = b->demo, out->t = b->t;
        out->model = &((FighterEntry *)b->ent)->m;
        return true;
    }
    if (!b || !b->world || !b->nworld) return false;
    out->world = b->world, out->nworld = b->nworld, out->yaw = b->yaw, out->demo = b->demo, out->t = b->t;
    if (b->game == MGAME_ULTIMATE && b->ent && b->bmotion >= 0) {   // the root motion the demo pose took out (ult_fighter_demo_pose_lift keeps a win pose's height); claim ult.vfx.puppet-origin
        UltFighterEntry *fe = b->ent;
        f32 t[3];
        if (ult_fighter_motion_trans(&fe->m, b->bmotion, b->t, t)) {
            out->root[0] = t[0], out->root[2] = t[2];
            out->root[1] = strncmp(b->pose, "win", 3) ? t[1] : 0.0F;
        }
    }
    if (b->game == MGAME_MELEE && b->ent) out->model = &((MeleeFighterEntry *)b->ent)->m;
    if (b->game == MGAME_ULTIMATE && b->ent) out->model = &((UltFighterEntry *)b->ent)->m;   // (an UltFighterModel: vicfx_ult.c)
#ifdef SM_HAVE_SM4SH
    if (b->game == MGAME_SM4SH && b->ent) out->model = &((Sm4shFighterEntry *)b->ent)->m;   // (its Sm4shFighterModel)
#endif
    return true;
}

// A bake's body (0: itself, i: its group's extra i - 1).
static const ModelsBake *bake_body(const ModelsBake *b, s32 body)
{
    if (!b || body < 0) return NULL;
    if (body == 0) return b;
    return body - 1 < b->nextra ? b->extra[body - 1] : NULL;
}

s32 models_bake_bones(const ModelsBake *b, s32 body, char (*name)[32], s16 *parent, s32 max)
{
    const ModelsBake *k = bake_body(b, body);
    if (!k || !k->ent) return -1;
    s32 n = 0;
#define BONE(nm, par)                                                                         \
    do {                                                                                      \
        if (n < max) {                                                                        \
            if (name) snprintf(name[n], sizeof name[n], "%s", nm);                            \
            if (parent) parent[n] = (s16)(par);                                              \
        }                                                                                     \
        n++;                                                                                  \
    } while (0)
    char tmp[32];
    switch (k->game) {
    case MGAME_SSB64:   // (nameless: by index; the joint tree of the posed motion, k->tree)
        for (s32 j = 0; j < SSB64_JOINTS; j++) {
            snprintf(tmp, sizeof tmp, "joint%d", (int)j);
            BONE(tmp, k->tree.present[j] ? k->tree.parent[j] : -1);
        }
        break;
    case MGAME_MELEE: {   // (nameless: by the model's joint index)
        const HsdTree *t = &((const MeleeFighterEntry *)k->ent)->m.hsd.tree;
        for (u32 j = 0; j < t->n; j++) {
            snprintf(tmp, sizeof tmp, "joint%u", (unsigned)j);
            BONE(tmp, t->parent[j]);
        }
        break;
    }
    case MGAME_BRAWL: {
        const BrawlMdl *md = &((const BrawlFighterEntry *)k->ent)->m.mdl;
        for (u32 j = 0; j < md->nbones; j++) BONE(md->bone[j].name, md->bone[j].parent);
        break;
    }
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        const Sm4shFighterModel *fm = &((const Sm4shFighterEntry *)k->ent)->m;
        for (u32 j = 0; j < fm->nbones; j++) BONE(fm->bone_name[j], fm->parent ? fm->parent[j] : -1);
        break;
    }
#endif
    case MGAME_ULTIMATE: {
        const UltModel *um = &((const UltFighterEntry *)k->ent)->m.m;
        for (u32 j = 0; j < um->nbones; j++) BONE(um->bone[j].name, um->bone[j].parent);
        break;
    }
    default: return -1;
    }
#undef BONE
    return n;
}

// A skin's slot as its influences, heaviest first (at most max).
static s32 skin_slot_infl(const RmSkin *sk, u32 slot, u16 *joint, f32 *weight, s32 max)
{
    if (!sk || slot >= sk->nslots) return 0;
    const RmSkinSlot *sl = &sk->slot[slot];
    s32 n = 0;
    for (u32 i = 0; i < sl->n; i++) {   // (insertion by weight; past max the lightest drop)
        const RmInfl *in = &sk->infl[sl->first + i];
        if (in->weight <= 0.0F || (n == max && in->weight <= weight[max - 1])) continue;
        s32 at = n < max ? n++ : max - 1;
        while (at > 0 && weight[at - 1] < in->weight) joint[at] = joint[at - 1], weight[at] = weight[at - 1], at--;
        joint[at] = in->joint, weight[at] = in->weight;
    }
    return n;
}

s32 models_bake_slot(const ModelsBake *b, u32 tag, u32 slot, s32 *body, u16 *joint, f32 *weight, s32 max)
{
    *body = -1;
    if (!tag || max <= 0) return 0;
    const u32 bo = (tag - 1u) / 8192u, sub = (tag - 1u) % 8192u;
    const ModelsBake *k = bake_body(b, (s32)bo);
    if (!k || !k->ent) return 0;
    s32 n = 0;
    switch (k->game) {
    case MGAME_SSB64:   // slot j: joint j; RM_PARENT_SLOT(j): joint j's parent (ref: rmodel.h's rigid slots)
        if (slot < SSB64_JOINTS) joint[0] = (u16)slot, weight[0] = 1.0F, n = 1;
        else if (slot >= RM_PARENT_SLOT(0) && slot < RM_PARENT_SLOT(SSB64_JOINTS) && k->tree.parent[slot - RM_PARENT_SLOT(0)] >= 0)
            joint[0] = (u16)k->tree.parent[slot - RM_PARENT_SLOT(0)], weight[0] = 1.0F, n = 1;
        break;
    case MGAME_MELEE: n = skin_slot_infl(&((const MeleeFighterEntry *)k->ent)->m.hsd.skin, slot, joint, weight, max); break;
    case MGAME_BRAWL: n = skin_slot_infl(&((const BrawlFighterEntry *)k->ent)->m.mdl.skin, slot, joint, weight, max); break;
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {   // a group's local slot: the model's own through its group (sm4sh_model_group_palette)
        const Sm4shFighterModel *fm = &((const Sm4shFighterEntry *)k->ent)->m;
        if (sub == 0 || sub > fm->ngroups || slot >= fm->group[sub - 1].n) break;
        n = skin_slot_infl(&fm->skin, fm->group_slot[fm->group[sub - 1].first + slot], joint, weight, max);
        break;
    }
#endif
    case MGAME_ULTIMATE: n = skin_slot_infl(&((const UltFighterEntry *)k->ent)->m.m.skin, slot, joint, weight, max); break;
    default: break;
    }
    (void)sub;
    if (n > 0) *body = (s32)bo;
    return n;
}

// The spec's props (`props`: Wario's bike, Olimar's Pikmin) on the live panel's body `to`, placed as the portrait bake places them: by the
// still's pose (models_bake_props_set on the still track: the body's middle and size there), so the panel taking over from the still keeps
// them where the still has them, and turned with the sequence's spin `rot` about the body's origin. The still's measure (a GPU fit with
// read-backs, which can't run inside the frame's pass) is asked for here and made by models_pump between frames, once per fighter, costume
// and spec (a few kept); until it is made the props wait.
static struct { s32 game, kind, costume; u64 h; f32 mid[3], unit; } s_seqprop[4];
static u32 s_nseqprop, s_seqprop_next;
static struct { bool on; s32 game, kind, costume, tries; u64 h; BakeSpec spec; } s_seqprop_want;
static s32 seqprop_find(s32 game, s32 kind, s32 costume, u64 h)
{
    for (u32 i = 0; i < s_nseqprop; i++)
        if (s_seqprop[i].game == game && s_seqprop[i].kind == kind && s_seqprop[i].costume == costume && s_seqprop[i].h == h) return (s32)i;
    return -1;
}

static void seq_props(Models *m, s32 game, s32 kind, s32 costume, const BakeSpec *s, f32 rot, ModelsBake *to)
{
    (void)m;
    if (!s->nprop || !to) return;
    const u64 h = bake_spec_hash(s);
    const s32 i = seqprop_find(game, kind, costume, h);
    if (i < 0) {
        if (!s_seqprop_want.on || s_seqprop_want.h != h || s_seqprop_want.game != game || s_seqprop_want.kind != kind || s_seqprop_want.costume != costume)
            s_seqprop_want.on = true, s_seqprop_want.game = game, s_seqprop_want.kind = kind, s_seqprop_want.costume = costume, s_seqprop_want.h = h,
            s_seqprop_want.tries = 0, s_seqprop_want.spec = *s;
        return;
    }
    if (s_seqprop[i].unit <= 0.0F) return;   // (its measure failed: no props)
    const s32 n = s->nprop < BAKE_PROPS ? s->nprop : BAKE_PROPS;
    memcpy(to->prop, s->prop, sizeof *s->prop * (size_t)n);
    to->nprop = n;
    memcpy(to->prop_mid, s_seqprop[i].mid, sizeof to->prop_mid);
    to->prop_unit = s_seqprop[i].unit;
    to->prop_turn = rot;
}

// models_pump's half: the asked-for still measured (outside the frame's passes); a pose not loaded yet is tried again, a fit that keeps failing given up.
void models_seq_props_pump(Models *m)
{
    if (!s_seqprop_want.on) return;
    const BakeSpec *s = &s_seqprop_want.spec;
    ModelsBake *st = seq_track(m, s_seqprop_want.game, s_seqprop_want.kind, s_seqprop_want.costume, s, BSEQ_STILL, s->frame, 0.0F);
    if (!st) return;
    models_bake_props_set(m, st, s->prop, s->nprop);
    const bool ok = st->nprop > 0;
    if (ok || ++s_seqprop_want.tries > 30) {   // (a failed fit: its programs still building, a few frames; past that it never will, kept as none)
        const u32 i = s_nseqprop < SM_ARRAY_COUNT(s_seqprop) ? s_nseqprop++ : s_seqprop_next++ % SM_ARRAY_COUNT(s_seqprop);
        s_seqprop[i].game = s_seqprop_want.game, s_seqprop[i].kind = s_seqprop_want.kind, s_seqprop[i].costume = s_seqprop_want.costume;
        s_seqprop[i].h = s_seqprop_want.h, s_seqprop[i].unit = ok ? st->prop_unit : 0.0F;
        memcpy(s_seqprop[i].mid, st->prop_mid, sizeof s_seqprop[i].mid);
        s_seqprop_want.on = false;
    }
    models_bake_end(st);
}

bool models_seq_draw(Models *m, s32 game, s32 kind, s32 costume, bool themed, const BakeSpec *s, const BakeSeq *q, const f32 view[16],
                     const f32 proj[16], f32 blink, s32 fx_slot)
{
    BakeSeqPose p;
    bake_seq_pose(q, &p);
    if (p.track[1] < 0) return false;
    const u64 tp0 = SDL_GetTicksNS();
    ModelsBake *b1 = seq_track_seam(m, game, kind, costume, s, p.track[1], p.t[1], p.t2[1], p.w2[1], p.rot), *b0 = NULL;
    if (!b1) return false;
    ModelsBake *face = b1;
    s32 face_track = p.track[1];
    if (p.track[0] >= 0 && p.w < 1.0F && (b0 = seq_track_seam(m, game, kind, costume, s, p.track[0], p.t[0], p.t2[0], p.w2[0], p.rot))) {
        lerp_bake(b1, b0, p.w);   // the bones blended; the face (the parts shown, the eyes) the nearer track's
        if (p.w < 0.5F) {
            if (b0->w64 && b1->w64) memcpy(b0->w64, b1->w64, sizeof *b0->w64 * SSB64_JOINTS), b0->tree = b1->tree;
            if (b0->world && b1->world) memcpy(b0->world, b1->world, sizeof *b0->world * (b0->nworld < b1->nworld ? b0->nworld : b1->nworld));
            face = b0, face_track = p.track[0];
        }
    }
    MeshView v;
    memset(&v, 0, sizeof v);
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof v.view);
    if (game == MGAME_SSB64) light_view(&v, 45.0F, 45.0F);   // (its select screen's light: mnPlayersVSFuncStart)
    else models_game_light_view(game, &v);
    preview_lift(game, &v);
    v.clip_below[0] = 1.0F, v.clip_below[1] = 0.0F;   // the floor it stands on (y 0), as the bake's (portraitbake view_set)
    const u64 tp1 = SDL_GetTicksNS();
    seq_props(m, game, kind, costume, s, p.rot, face);   // (the spec's props beside the body, as the still has them)
    const u64 tp2 = SDL_GetTicksNS();
    const bool boxed = s_props_n >= 3 && face->game == MGAME_ULTIMATE;   // (the box's own cut: the motion's objects and effects behind the fighter)
    const bool want_fx = m->fx.draw && fx_slot >= 0 && fx_slot < MODELS_FX_SLOTS;
    ModelsFxFrame fr = { fx_slot, game, kind, costume, bake_seq_motion(s, game, p.track[1]), p.track[1], p.t[1], q->live, b1, v.view, proj, m, s->yaw + p.rot };
    if (boxed) {
        // the objects and the effects, cut to the box (the viewport mask is a depth wall outside it), then the depth cleared so the fighter
        // draws over them whatever their distance; his own body, hair and held weapon are not cut
        mesh_viewport_mask(s_props_poly, s_props_n);
        mesh_clear_depth_masked();
        s_props_mode = PROPS_SCENE;
        bake_draw(m, face, &v, themed, 0.0F);
        if (want_fx) m->fx.draw(m->fx.user, &fr);
        mesh_viewport_mask(NULL, 0);
        mesh_clear_depth();
        s_props_mode = PROPS_HELD;
    } else s_props_mode = PROPS_ALL;
    bake_draw(m, face, &v, themed, face_track == BSEQ_STILL ? 0.0F : blink);   // (the still's face as baked: no blink)
    s_props_mode = PROPS_ALL;
    const u64 tpb = SDL_GetTicksNS();
    if (want_fx && !boxed) m->fx.draw(m->fx.user, &fr);   // what the motion's script has spawned (vicfx.h), on the blended bones
    models_bake_end(b0);
    models_bake_end(b1);
    {
        const u64 tp3 = SDL_GetTicksNS();
        static s32 lg = -1;
        if (lg < 0) lg = getenv("SM_CSS_LOADLOG") != NULL;
        if (lg && tp3 - tp0 > 4000000ull)   // ($SM_CSS_LOADLOG: a slow live frame's parts)
            SDL_Log("cssload: live frame game %d kind %d c%d: pose %.1f ms, props %.1f ms, body %.1f ms, effects %.1f ms (tracks %d/%d)", (int)game, (int)kind,
                    (int)costume, (double)(tp1 - tp0) * 1e-6, (double)(tp2 - tp1) * 1e-6, (double)(tpb - tp2) * 1e-6, (double)(tp3 - tpb) * 1e-6, (int)p.track[1],
                    (int)p.track[0]);
    }
    // a group's other bodies (bakeport.h BakeGroup) posed in the same sequence state, each in the view moved to its place
    const BakeGroup *grp = s->nbody ? bake_group_of_kind(game, kind) : NULL;
    for (s32 i = 1; grp && i < grp->n && i <= s->nbody; i++) {
        const s32 k = bake_group_kind(grp, i);
        if (k < 0) continue;
        ModelsBake *x1 = seq_track_seam(m, game, k, costume, s, p.track[1], p.t[1], p.t2[1], p.w2[1], p.rot), *x0 = NULL;
        if (!x1) {   // (a motion this body lacks: its wait)
            ModelsBakePose w;
            char err[96];
            memset(&w, 0, sizeof w);
            w.yaw = s->yaw + p.rot;
            x1 = models_bake_begin(m, game, k, costume, &w, err, sizeof err);
        }
        if (!x1) continue;
        ModelsBake *xf = x1;
        if (p.track[0] >= 0 && p.w < 1.0F && (x0 = seq_track_seam(m, game, k, costume, s, p.track[0], p.t[0], p.t2[0], p.w2[0], p.rot))) {
            lerp_bake(x1, x0, p.w);
            if (p.w < 0.5F) {
                if (x0->w64 && x1->w64) memcpy(x0->w64, x1->w64, sizeof *x0->w64 * SSB64_JOINTS), x0->tree = x1->tree;
                if (x0->world && x1->world) memcpy(x0->world, x1->world, sizeof *x0->world * (x0->nworld < x1->nworld ? x0->nworld : x1->nworld));
                xf = x0;
            }
        }
        f32 mm[16];
        body_matrix(s->body[i - 1], grp->unit, mm);
        MeshView v2 = v;
        mesh_mat_mul(v2.view, v.view, mm);
        mesh_mat_mul(v2.view_proj, v.view_proj, mm);
        const u32 sb = s_bake_body;
        s_bake_body = (u32)i;   // (a group's other body: as bake_draw's own, the bone layer's tag and the objects drawn once)
        bake_draw(m, xf, &v2, themed, face_track == BSEQ_STILL ? 0.0F : blink);
        s_bake_body = sb;
        models_bake_end(x0);
        models_bake_end(x1);
    }
    return true;
}

// --- the team preview (models.h "The team preview"; FRONTEND §3.13 "Zones") -------------------------------------------------
// A group's members (bakeport.h BakeGroup's kind names, so bake_group_kind finds their numbers), the Trainer last when the team
// has him, and the group's unit: a grown-up's height in the game's model units (bakeport.c kGroups' Pokemon Trainer and Pyra).
typedef struct TeamDef {
    BakeGroup g;          // the bodies: the members, then the Trainer (trainer: his index, -1 none)
    s32 nmember, trainer;
    bool pokemon;
} TeamDef;
static const TeamDef kTeams[] = {
    { { MGAME_BRAWL, "pokemon_trainer", 4, 20.0F, { "pokezenigame", "pokefushigisou", "pokelizardon", "poketrainer" }, { { 0 } } }, 3, 3, true },
    { { MGAME_ULTIMATE, "pokemon_trainer", 4, 17.0F, { "pzenigame", "pfushigisou", "plizardon", "ptrainer" }, { { 0 } } }, 3, 3, true },
    { { MGAME_ULTIMATE, "pyra", 2, 17.0F, { "eflame", "elight" }, { { 0 } } }, 2, -1, false },
};
static f32 s_team_place[MGAME_COUNT][MODELS_TEAM_PLACES][4];
static bool s_team_set[MGAME_COUNT];

void models_css_team_default(s32 game, f32 place[MODELS_TEAM_PLACES][4])
{
    // the partner a step behind on the front fighter's left (the viewer's right); the Pokemon not picked behind the front one, the
    // Trainer between and behind them (x, y, z in the unit; yaw degrees)
    static const f32 kDef[MODELS_TEAM_PLACES][4] = {
        [MODELS_TEAM_PARTNER] = { 0.42F, 0.0F, -0.55F, -12.0F },
        [MODELS_TEAM_POKE_A] = { -0.45F, 0.0F, -0.7F, 12.0F },
        [MODELS_TEAM_POKE_B] = { 0.5F, 0.0F, -0.7F, -12.0F },
        [MODELS_TEAM_TRAINER] = { -0.25F, 0.0F, -1.8F, 10.0F },
    };
    (void)game;
    memcpy(place, kDef, sizeof kDef);
}

void models_css_team_set(s32 game, const f32 place[MODELS_TEAM_PLACES][4])
{
    if (game < 0 || game >= MGAME_COUNT) return;
    if (place) memcpy(s_team_place[game], place, sizeof s_team_place[game]), s_team_set[game] = true;
    else s_team_set[game] = false;
}

f32 models_css_team_unit(s32 game, bool pokemon)
{
    for (size_t i = 0; i < SM_ARRAY_COUNT(kTeams); i++)
        if (kTeams[i].g.game == game && kTeams[i].pokemon == pokemon) return kTeams[i].g.unit;
    return 1.0F;
}

// The team (game, kind) is a member of, and which member (*at); NULL none.
static const TeamDef *team_of(s32 game, s32 kind, s32 *at)
{
    for (size_t i = 0; kind >= 0 && i < SM_ARRAY_COUNT(kTeams); i++) {
        if (kTeams[i].g.game != game) continue;
        for (s32 k = 0; k < kTeams[i].nmember; k++)
            if (bake_group_kind(&kTeams[i].g, k) == kind) {
                if (at) *at = k;
                return &kTeams[i];
            }
    }
    return NULL;
}

bool models_bake_prefetch(Models *m, s32 game, s32 kind, s32 costume)
{
    if (!m || !m->imp || !is_async_game(game)) return false;
    request_fighter(m, game, kind, costume);
    return true;
}

void models_css_team_prefetch(Models *m, s32 game, s32 kind, s32 costume)
{
    s32 at;
    const TeamDef *t = m && is_async_game(game) ? team_of(game, kind, &at) : NULL;
    for (s32 k = 0; t && k < t->g.n; k++) {
        const s32 kk = bake_group_kind(&t->g, k);
        if (kk >= 0 && kk != kind) request_fighter(m, game, kk, costume);
    }
}

// The team's others for front fighter `kind` (team t, member `at`) standing in their waits at their places, drawn into the current
// viewport with the front fighter's camera and light (v). Each one's wait loops on the render clock; a body still importing is left out.
static void team_draw(Models *m, const TeamDef *t, s32 at, s32 game, s32 costume, bool themed, const MeshView *v, f32 clock, f32 blink, const f32 *about)
{
    static struct { s32 game, kind; f32 len; } lens[8];   // (the waits' lengths, found once)
    static u32 nlens;
    f32 place[MODELS_TEAM_PLACES][4];
    if (s_team_set[game]) memcpy(place, s_team_place[game], sizeof place);
    else models_css_team_default(game, place);
    if (!t->pokemon) return;   // (Pyra and Mythra: each alone in her own preview, the player's 2026-12-22 note; MODELS_TEAM_PARTNER unused)
    s32 nth = 0;
    for (s32 k = 0; k < t->g.n; k++) {
        if (k == at) continue;
        const s32 kind = bake_group_kind(&t->g, k);
        if (kind < 0) {
            static u32 told;   // (once per team body: Ultimate's Trainer is no fighter kind of its fighter table)
            const u32 bit = 1u << ((u32)(t - kTeams) * 4u + (u32)k);
            if (!(told & bit)) told |= bit, SDL_Log("team preview: %s has no %s: left out", t->g.game == MGAME_BRAWL ? "Brawl" : "Ultimate", t->g.kind[k]);
            continue;
        }
        const s32 pi = k == t->trainer ? MODELS_TEAM_TRAINER : !t->pokemon ? MODELS_TEAM_PARTNER : nth++ ? MODELS_TEAM_POKE_B : MODELS_TEAM_POKE_A;
        f32 len = -1.0F;
        for (u32 i = 0; i < nlens; i++)
            if (lens[i].game == game && lens[i].kind == kind) len = lens[i].len;
        ModelsBakePose w;
        memset(&w, 0, sizeof w);
        snprintf(w.motion, sizeof w.motion, "wait");
        w.yaw = place[pi][3];
        w.frame = len > 0.0F ? fmodf(clock, len) : 0.0F;
        char err[96];
        ModelsBake *b = models_bake_begin(m, game, kind, costume, &w, err, sizeof err);
        if (!b) continue;   // (importing: models_css_team_prefetch asked for it)
        if (len < 0.0F && nlens < SM_ARRAY_COUNT(lens)) lens[nlens].game = game, lens[nlens].kind = kind, lens[nlens++].len = models_bake_length(b);
        const f32 u = t->g.unit;
        const f32 ox = about ? about[0] : 0.0F, oz = about ? about[2] : 0.0F;   // (about the front one's body: team_solo_fit)
        f32 mm[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, place[pi][0] * u + ox, place[pi][1] * u, place[pi][2] * u + oz, 1 };
        MeshView v2 = *v;
        mesh_mat_mul(v2.view, v->view, mm);
        mesh_mat_mul(v2.view_proj, v->view_proj, mm);
        bake_draw(m, b, &v2, themed, blink);
        models_bake_end(b);
    }
}

// The team preview's front fighter, measured (Ultimate): where its body stands at its still and how tall it is, once per fighter and
// costume (models_css_sequence starts the slot over for another), at the frame's start (models_frame). Its height comes from the model's
// rest bounds (ult_fighter_model_bounds: every vertex in its bind pose, as models_draw_ult_fighter_rect frames a fighter; the feet on y 0),
// where it stands from its posed joints' middle (models_bake_skel: a still can carry the body off the origin, Ultimate's Squirtle's a step
// to its left); the box is a third of its height wide and deep about that. The team's places are about the body (team_draw), and a group
// primary is framed again on it (team_reframe). (A position capture, models_bake_fit, finds no pixels in the app's own frame.)
static void team_solo_fit(Models *m, SeqSlot *sl)
{
    if (!sl->on || sl->solo_fit || sl->resolved <= 0 || !sl->have_lens || sl->game != MGAME_ULTIMATE || !team_of(sl->game, sl->kind, NULL)) return;
    ModelsBakePose w;
    memset(&w, 0, sizeof w);
    snprintf(w.motion, sizeof w.motion, "%s", sl->spec.motion);
    w.frame = sl->spec.frame, w.yaw = sl->spec.yaw;
    char err[96];
    const s32 saved = m->prio;
    m->prio = IQ_PRIO_HOVER;
    ModelsBake *b = models_bake_begin(m, sl->game, sl->kind, sl->costume, &w, err, sizeof err);
    m->prio = saved;
    if (!b) return;   // (importing: next frame)
    sl->solo_fit = -1;
    ModelsBakeSkel sk;
    if (b->game == MGAME_ULTIMATE && b->ent && models_bake_skel(b, &sk) && sk.world && sk.nworld) {
        Vec3 lo, hi;
        ult_fighter_model_bounds(&((UltFighterEntry *)b->ent)->m, &lo, &hi);
        f32 c[3] = { 0.0F, 0.0F, 0.0F };
        for (u32 j = 0; j < sk.nworld; j++) c[0] += sk.world[j].m[0][3], c[2] += sk.world[j].m[2][3];
        c[0] /= (f32)sk.nworld, c[2] /= (f32)sk.nworld;
        const f32 h = hi.y - fmaxf(lo.y, 0.0F), r = h / 6.0F;
        const f32 mn[3] = { c[0] - r, fmaxf(lo.y, 0.0F), c[2] - r }, mx[3] = { c[0] + r, hi.y, c[2] + r };
        memcpy(sl->solo_mn, mn, sizeof mn), memcpy(sl->solo_mx, mx, sizeof mx);
        sl->solo_c[0] = c[0], sl->solo_c[1] = 0.0F, sl->solo_c[2] = c[2];
        sl->solo_fit = h > 1e-3F ? 1 : -1;
    }
    models_bake_end(b);
}

// The team preview's front fighter framed again on its own body (models_css_sequence_team): an Ultimate group primary's bake (Squirtle with
// Ivysaur and Charizard, Pyra with Mythra) holds the whole row, so its camera is far from the front one and the player's frame
// (bake_player_frame) centres a head it found in the row (Squirtle's: Ivysaur's), leaving Squirtle small and off to the right. Its measured
// box (team_solo_fit) through the bake's camera gives where it is in the bake's square; the projection is scaled and moved so that box
// stands as bake_player_frame places a fighter in the frame square: its feet on BAKE_PLAYER_FEET, its middle on the frame's,
// BAKE_PLAYER_HEIGHT tall (its spec's player_zoom and player_offset on top). The scale is bounded by BAKE_PLAYER_KMIN and TEAM_REFRAME_KMAX
// (a measured box, not a detected head: past bake_player_frame's KMAX). Presentation only.
#define TEAM_REFRAME_KMAX 4.0F
static void team_reframe(const SeqSlot *sl, const f32 view[16], f32 proj[16], s32 px, s32 py, s32 pw, s32 ph, u32 fb_h)
{
    if (sl->solo_fit <= 0) return;   // (measured at the frame's start: team_solo_fit)
    // the box's corners in the bake square's units (u right, v down: 0..1)
    f32 u0 = 1e30F, u1 = -1e30F, v0 = 1e30F, v1 = -1e30F, vp[16];
    mesh_mat_mul(vp, proj, view);
    for (int k = 0; k < 8; k++) {
        const f32 p[3] = { (k & 1) ? sl->solo_mx[0] : sl->solo_mn[0], (k & 2) ? sl->solo_mx[1] : sl->solo_mn[1], (k & 4) ? sl->solo_mx[2] : sl->solo_mn[2] };
        f32 c[4];
        for (int i = 0; i < 4; i++) c[i] = vp[i] * p[0] + vp[4 + i] * p[1] + vp[8 + i] * p[2] + vp[12 + i];
        if (c[3] <= 1e-6F) return;
        const f32 u = 0.5F * (c[0] / c[3] + 1.0F), v = 0.5F * (1.0F - c[1] / c[3]);
        u0 = fminf(u0, u), u1 = fmaxf(u1, u), v0 = fminf(v0, v), v1 = fmaxf(v1, v);
    }
    if (!(v1 - v0 > 1e-3F) || !(u1 > u0)) return;
    // where the bake's square sits in the frame square: f = out + k * (u, v), in frames (y down)
    const f32 side = sl->team_frame[2];
    if (!(side > 1.0F)) return;
    const f32 k = (f32)pw / side, o0 = ((f32)px - sl->team_frame[0]) / side, o1 = ((f32)fb_h - (f32)(py + ph) - sl->team_frame[1]) / side;
    f32 k2 = BAKE_PLAYER_HEIGHT / (v1 - v0);
    k2 = k2 < BAKE_PLAYER_KMIN ? BAKE_PLAYER_KMIN : k2 > TEAM_REFRAME_KMAX ? TEAM_REFRAME_KMAX : k2;
    if (sl->spec.player_zoom > 0.0F) k2 *= sl->spec.player_zoom;
    // the bake's u that should show at frame position 0.5 + k2 (u - uc): u' = s u + tu (v likewise, the feet on BAKE_PLAYER_FEET)
    const f32 s = k2 / k, uc = 0.5F * (u0 + u1);
    const f32 tu = (0.5F + sl->spec.player_off[0] - o0 - k2 * uc) / k, tv = (BAKE_PLAYER_FEET + sl->spec.player_off[1] - o1 - k2 * v1) / k;
    // in clip space: x' = s x + bx w, y' = s y + by w (x = 2u - 1, y = 1 - 2v)
    const f32 bx = s + 2.0F * tu - 1.0F, by = 1.0F - s - 2.0F * tv;
    for (int j = 0; j < 4; j++) {
        proj[j * 4 + 0] = s * proj[j * 4 + 0] + bx * proj[j * 4 + 3];
        proj[j * 4 + 1] = s * proj[j * 4 + 1] + by * proj[j * 4 + 3];
    }
}

static void seq_slot_draw(Models *m, SeqSlot *sl, s32 port, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h);

// The select screen's panel: a port's sequence (models_css_sequence) stepped by the render clock and drawn in the
// command's rect (the square the bake fills) with the bake's camera, its projection fitted to the rect's aspect.
static void seq_scene(Models *m, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    s32 kind = (s32)(c->arg[0] & 0xFF), costume = (s32)((c->arg[0] >> 8) & 0xFF), port = (s32)((c->arg[0] >> 16) & 0xFF);
    s32 game = (s32)(c->arg[2] & 0xFF);
    bool selected = ((c->arg[0] >> 24) & UI_MODELF_SELECTED) != 0, themed = ((c->arg[0] >> 24) & UI_MODELF_THEME) != 0;
    if (port >= MODELS_CSS_SLOTS) return;
    SeqSlot *sl = &m->seq[port];
    if (!sl->on || sl->game != game || sl->kind != kind || sl->costume != costume || sl->themed != themed) return;
    s32 saved = m->prio;
    m->prio = IQ_PRIO_HOVER;
    const u64 lt0 = SDL_GetTicksNS();
    if (!sl->resolved) {   // the motions it lacks: the nearest it has, as portraitbake chose them
        sl->tries++;
        char note[160];
        sl->spec = sl->asked;
        sl->resolved = (s8)models_seq_resolve(m, game, kind, costume, &sl->spec, note, sizeof note);
        const bool log = getenv("SM_CSS_SEQ") != NULL;
        if (sl->resolved > 0) {   // then on the bake's still, if an older bake fell back to another
            const bool rebased = bake_spec_rebase_still(&sl->spec, &sl->still);
            if (log)
                SDL_Log("css sequence: game %d kind %d c%d:%s%s%s still %s@%g, idle %s, select %s%s%s", (int)game, (int)kind, (int)costume, note[0] ? " " : "",
                        note, rebased ? " (the bake's still)" : "", sl->spec.motion, (double)sl->spec.frame, sl->spec.idle, sl->spec.select,
                        sl->spec.select_idle[0] ? ", select idle " : "", sl->spec.select_idle);
        } else if (sl->resolved < 0 && log) {
            SDL_Log("css sequence: game %d kind %d c%d: nothing to play (no still, no wait): the still stays", (int)game, (int)kind, (int)costume);
        }
    }
    if (sl->resolved > 0 && !sl->have_lens) {
        sl->tries++;
        sl->have_lens = models_seq_lengths(m, game, kind, costume, &sl->spec, &sl->lens);
        if (sl->have_lens && getenv("SM_CSS_SEQ"))
            SDL_Log("css sequence: game %d kind %d c%d: playing (lengths still %g, idle %g, select %g, select idle %g)", (int)game, (int)kind, (int)costume,
                    (double)sl->lens.len[BSEQ_STILL], (double)sl->lens.len[BSEQ_IDLE], (double)sl->lens.len[BSEQ_SELECT], (double)sl->lens.len[BSEQ_SELECT_IDLE]);
    }
    m->prio = saved;
    if (getenv("SM_CSS_LOADLOG") && SDL_GetTicksNS() - lt0 > 4000000ull)
        SDL_Log("cssload: live panel game %d kind %d c%d: %.1f ms resolving its motions (resolved %d, lengths %d)", (int)game, (int)kind, (int)costume,
                (double)(SDL_GetTicksNS() - lt0) * 1e-6, (int)sl->resolved, (int)sl->have_lens);
    const u64 key = seq_key(game, kind, costume, themed);
    if (sl->fixed_t >= 0.0F) {   // a fixed clock (screenshots): from the start, loaded at once, pressed from fixed_press on
        bake_seq_reset(&sl->q, key);
        if (sl->have_lens)
            for (f32 t = 0.0F; t <= sl->fixed_t * 60.0F; t += 1.0F)
                bake_seq_step(&sl->q, &sl->spec, &sl->lens, key, true, sl->fixed_press >= 0.0F && t >= sl->fixed_press * 60.0F, t > 0.0F ? 1.0F : 0.0F);
    } else {
        f32 dt = sl->last_ms > 0.0 ? (f32)((m->clock_ms - sl->last_ms) * 0.06) : 0.0F;
        dt = dt < 0.0F ? 0.0F : dt > 8.0F ? 8.0F : dt;
        // a lock-in's select motion waits for its sounds' shift (victory_start = "after_call": the announcer's call;
        // models_css_select_delay), then a moment at least, so that the shift the lock-in's sound sets this frame or the
        // next is the one it waits for; by default (no grace, no shift) it starts at the lock-in
        if (selected && !sl->sel_on) sl->sel_on = true, sl->sel_ms = m->clock_ms;
        if (!selected) sl->sel_on = false;
        const f64 wait_ms = 1000.0 * (m->sel_grace && m->sel_delay[port] < 0.05F ? 0.05F : m->sel_delay[port]);
        const bool pressed = selected && (sl->q.phase == BSEQ_SELECTING || sl->q.phase == BSEQ_HELD || m->clock_ms - sl->sel_ms >= wait_ms);
        const bool was_loading = sl->q.phase == BSEQ_LOADING;
        const f32 age = sl->q.press_age;
        bake_seq_step(&sl->q, &sl->spec, &sl->lens, key, sl->have_lens, pressed, dt);
        if (was_loading && sl->q.phase != BSEQ_LOADING && getenv("SM_CSS_LOADLOG"))
            SDL_Log("cssload: live panel game %d kind %d c%d: the model in, %s (%s at %g)%s", (int)game, (int)kind, (int)costume, kBakeSeqPhaseNames[sl->q.phase],
                    sl->q.cur == BSEQ_SELECT ? "select" : sl->q.cur == BSEQ_SELECT_IDLE ? "select idle" : sl->q.cur == BSEQ_IDLE ? "idle" : "still",
                    (double)sl->q.cur_t, pressed && age >= 0.0F ? " (pressed while it loaded: caught up)" : "");
    }
    sl->last_ms = m->clock_ms;
    SeqSlot *pv = &m->seq_prev[port];
    if (sl->q.phase != BSEQ_LOADING) pv->on = false;
    if (sl->q.phase == BSEQ_LOADING) {   // (the still shows; after a costume change mid-select, the last costume's model plays on instead)
        if (!pv->on || !sl->carried) return;
        static u64 s_bridge_logged[MODELS_CSS_SLOTS];
        if (getenv("SM_CSS_LOADLOG") && s_bridge_logged[port] != key)
            s_bridge_logged[port] = key, SDL_Log("cssload: live panel game %d kind %d c%d: loading; c%d's model plays on meanwhile (a costume change mid-select)",
                                                 (int)game, (int)kind, (int)costume, (int)pv->costume);
        f32 dt = pv->last_ms > 0.0 ? (f32)((m->clock_ms - pv->last_ms) * 0.06) : 0.0F;
        dt = dt < 0.0F ? 0.0F : dt > 8.0F ? 8.0F : dt;
        pv->last_ms = m->clock_ms;
        bake_seq_step(&pv->q, &pv->spec, &pv->lens, seq_key(pv->game, pv->kind, pv->costume, pv->themed), pv->have_lens, true, dt);
        seq_slot_draw(m, pv, port, c, xform, fb_w, fb_h);
        return;
    }
    seq_slot_draw(m, sl, port, c, xform, fb_w, fb_h);
}

// One sequence slot drawn in the command's rect (seq_scene: the port's own, or the costume it is leaving: Models.seq_prev).
static void seq_slot_draw(Models *m, SeqSlot *sl, s32 port, const UiCmd *c, const f32 xform[4], u32 fb_w, u32 fb_h)
{
    const s32 game = sl->game, kind = sl->kind, costume = sl->costume;
    const bool themed = sl->themed;
    s32 px, py, pw, ph;
    cmd_pixels(c, xform, fb_w, fb_h, &px, &py, &pw, &ph);
    if (pw <= 0 || ph <= 0) return;
    f32 proj[16];
    memcpy(proj, sl->proj, sizeof proj);
    proj[0] = proj[5] / ((f32)pw / (f32)ph);
    s32 at = -1;
    const TeamDef *team = team_of(game, kind, &at);
    f32 view[16];   // (the team preview's: the bake's moved onto a group primary)
    memcpy(view, sl->view, sizeof view);
    if (team) {
        // a group's primary (Pyra, Ultimate's Squirtle) was baked with its group in a row, the camera on the row's middle: the
        // scene moved by that much, so the front fighter stands where the camera looks
        f32 lo = 0.0F, hi = 0.0F;
        const BakeGroup *grp = sl->spec.nbody ? bake_group_of_kind(game, kind) : NULL;
        for (s32 i = 0; grp && i < sl->spec.nbody && i < grp->n - 1; i++) lo = fminf(lo, sl->spec.body[i][0]), hi = fmaxf(hi, sl->spec.body[i][0]);
        const f32 sh[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, grp ? 0.5F * (lo + hi) * grp->unit : 0.0F, 0, 0, 1 };
        mesh_mat_mul(view, sl->view, sh);
            if (grp && game == MGAME_ULTIMATE && sl->team_frame_on && sl->solo_fit > 0) team_reframe(sl, view, proj, px, py, pw, ph, fb_h);
    }
    // the bake's near and far planes hug the still's pose (bake_camera_matrices, portraitbake's automatic camera): the live
    // motions step further, towards the camera or away from it (Ultimate's Snake, Ness, Toon Link went past the far plane
    // and vanished into the panel's dark fill), so the live fighter gets a deep slab round the same planes
    if (proj[11] < 0.0F && proj[10] != 1.0F && proj[10] != -1.0F) {
        const f32 zn = proj[14] / (proj[10] - 1.0F), zf = proj[14] / (proj[10] + 1.0F);
        if (zn > 0.0F && zf > zn) {
            const f32 zn2 = zn * 0.25F, zf2 = zf + 6.0F * (zf - zn);
            proj[10] = (zf2 + zn2) / (zn2 - zf2), proj[14] = 2.0F * zf2 * zn2 / (zn2 - zf2);
        }
    }
    s32 sc[4] = { px, py, pw, ph };   // the scissor the fighter is drawn under (x, y, w, h; y up)
    if (sl->margin > 0.0F || sl->clip_on) {
        // the draw area (models_css_sequence_area): the viewport grown about its middle, the projection's x and y scaled by the
        // square's share of it (the fighter keeps its pixels), then the scissor cut to the clip and the framebuffer
        const s32 gx = (s32)ceilf(sl->margin * (f32)pw), gy = (s32)ceilf(sl->margin * (f32)ph);
        const f32 kx = (f32)pw / (f32)(pw + 2 * gx), ky = (f32)ph / (f32)(ph + 2 * gy);
        for (int j = 0; j < 4; j++) proj[j * 4 + 0] *= kx, proj[j * 4 + 1] *= ky;
        px -= gx, py -= gy, pw += 2 * gx, ph += 2 * gy;
        s32 x0 = px > 0 ? px : 0, y0 = py > 0 ? py : 0, x1 = px + pw < (s32)fb_w ? px + pw : (s32)fb_w, y1 = py + ph < (s32)fb_h ? py + ph : (s32)fb_h;
        if (sl->clip_on) {   // (y down to the viewport's y up)
            const s32 cx0 = (s32)floorf(sl->clip[0]), cx1 = (s32)ceilf(sl->clip[2]);
            const s32 cy0 = (s32)floorf((f32)fb_h - sl->clip[3]), cy1 = (s32)ceilf((f32)fb_h - sl->clip[1]);
            x0 = x0 > cx0 ? x0 : cx0, x1 = x1 < cx1 ? x1 : cx1, y0 = y0 > cy0 ? y0 : cy0, y1 = y1 < cy1 ? y1 : cy1;
        }
        if (x1 <= x0 || y1 <= y0) return;
        mesh_viewport(px, py, pw, ph, false);
        mesh_scissor(true, x0, y0, x1 - x0, y1 - y0);
        mesh_clear_depth();   // (under the scissor)
        sc[0] = x0, sc[1] = y0, sc[2] = x1 - x0, sc[3] = y1 - y0;
    } else {
        mesh_viewport(px, py, pw, ph, true);
    }
    // the room theme's props (suit, sunglasses: a match's fighters wear them): on the panel's fighter too, as the MLG winner's scene (models_victor_draw)
    suit_prefetch(game, kind, costume);
    suit_ctx_posed(true, port, (u32)(m->clock_ms * 0.06));
    if (team) {   // the team preview: the others idle at their places, the front fighter without the bake's group bodies
        // the bake's far plane hugs the front fighter (bake_camera_matrices): pushed back for the ones behind it
        if (proj[11] < 0.0F && proj[10] != 1.0F && proj[10] != -1.0F) {
            const f32 zn = proj[14] / (proj[10] - 1.0F), zf = proj[14] / (proj[10] + 1.0F), zf2 = zf + 4.0F * team->g.unit;
            if (zn > 0.0F && zf > zn) proj[10] = (zf2 + zn) / (zn - zf2), proj[14] = 2.0F * zf2 * zn / (zn - zf2);
        }
        MeshView tv;
        memset(&tv, 0, sizeof tv);
        mesh_mat_mul(tv.view_proj, proj, view);
        memcpy(tv.view, view, sizeof tv.view);
        models_game_light_view(game, &tv);
        preview_lift(game, &tv);
        // the others cut to the player's box (models_css_sequence_team: the player's 2026-12-22 note), the front fighter to its own area
        bool cut = false;
        if (sl->team_clip_on) {
            const s32 bx0 = (s32)floorf(sl->team_clip[0]), bx1 = (s32)ceilf(sl->team_clip[2]);
            const s32 by0 = (s32)floorf((f32)fb_h - sl->team_clip[3]), by1 = (s32)ceilf((f32)fb_h - sl->team_clip[1]);
            const s32 x0 = sc[0] > bx0 ? sc[0] : bx0, x1 = sc[0] + sc[2] < bx1 ? sc[0] + sc[2] : bx1;
            const s32 y0 = sc[1] > by0 ? sc[1] : by0, y1 = sc[1] + sc[3] < by1 ? sc[1] + sc[3] : by1;
            mesh_scissor(true, x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0);
            cut = true;
        }
        team_draw(m, team, at, game, costume, themed, &tv, (f32)(m->clock_ms * 0.06), (f32)(m->clock_ms * 0.06), sl->solo_fit > 0 ? sl->solo_c : NULL);
        if (cut) mesh_scissor(true, sc[0], sc[1], sc[2], sc[3]);
        BakeSpec solo = sl->spec;
        solo.nbody = 0;
        if (models_seq_draw(m, game, kind, costume, themed, &solo, &sl->q, view, proj, (f32)(m->clock_ms * 0.06), port)) sl->drawn = m->frame;
    } else {
        s_props_n = sl->nprops;
        if (s_props_n) memcpy(s_props_poly, sl->props, sizeof(f32) * 2 * (size_t)s_props_n);
        if (models_seq_draw(m, game, kind, costume, themed, &sl->spec, &sl->q, sl->view, proj, (f32)(m->clock_ms * 0.06), port)) sl->drawn = m->frame;
        s_props_n = 0;
    }
    suit_ctx_posed(false, 0, 0);
    mesh_viewport_reset(fb_w, fb_h);
}

void models_css_sequence(Models *m, s32 port, s32 game, s32 kind, s32 costume, bool themed, const f32 view[16], const f32 proj[16],
                         const BakeSpec *spec, const BakeStill *still)
{
    if (!m || port < 0 || port >= MODELS_CSS_SLOTS) return;
    SeqSlot *sl = &m->seq[port];
    if (!spec) {
        sl->on = false;
        return;
    }
    BakeStill st;
    memset(&st, 0, sizeof st);
    if (still) st = *still;
    bool same = sl->on && sl->game == game && sl->kind == kind && sl->costume == costume && sl->themed == themed && sl->set_frame + 1 >= m->frame &&
                !memcmp(sl->view, view, sizeof sl->view) && !memcmp(&sl->asked, spec, sizeof sl->asked) && !memcmp(&sl->still, &st, sizeof st);
    // the same fighter in another costume (or theme, or spec) while locked in: its lock-in carries over, so the new costume's model
    // comes in where the select motion is by now (bakeseq.h "late"), in step with the voice, not from its start
    const bool carry = sl->on && sl->game == game && sl->kind == kind && sl->set_frame + 1 >= m->frame && sl->sel_on;
    const f64 sel_ms = sl->sel_ms;
    sl->set_frame = m->frame;
    if (same) return;
    // another fighter, costume or spec, or the panel came back after a gap: start over (the still first). A costume change while the
    // select motion plays (carry, and the old model on screen) keeps the old model playing (seq_prev) and shows no still: the player's
    // 2026-12-23 note, a cut from the new costume's still back to the motion looked worse than the old costume a moment longer
    const bool bridge = carry && sl->fixed_t < 0.0F && sl->q.phase != BSEQ_LOADING && sl->drawn + 2 >= m->frame;
    if (bridge) m->seq_prev[port] = *sl;
    else if (!carry) m->seq_prev[port].on = false;
    const bool was_carried = carry && sl->carried;
    f32 ft = sl->fixed_t, fp = sl->fixed_press;
    bool had = sl->on;
    memset(sl, 0, sizeof *sl);
    sl->fixed_t = had ? ft : -1.0F, sl->fixed_press = had ? fp : -1.0F;
    sl->on = true, sl->game = game, sl->kind = kind, sl->costume = costume, sl->themed = themed, sl->set_frame = m->frame;
    memcpy(sl->view, view, sizeof sl->view);
    memcpy(sl->proj, proj, sizeof sl->proj);
    sl->asked = *spec, sl->spec = *spec, sl->still = st;
    bake_seq_reset(&sl->q, carry ? seq_key(game, kind, costume, themed) : 0);   // (0: its first step starts it, arriving pressed is no press)
    sl->carried = bridge || was_carried;
    if (carry) {
        sl->sel_on = true, sl->sel_ms = sel_ms;
        const f64 age = (m->clock_ms - sel_ms) * 0.06 - 60.0 * (m->sel_grace && m->sel_delay[port] < 0.05F ? 0.05F : m->sel_delay[port]);
        if (age >= 0.0) sl->q.pressed = true, sl->q.press_age = (f32)age;   // (pressed already: no rise, its age)
    }
}

void models_css_select_delay(Models *m, s32 port, f32 secs, bool grace)
{
    if (!m || port < 0 || port >= MODELS_CSS_SLOTS) return;
    m->sel_delay[port] = secs < 0.0F ? 0.0F : secs > 10.0F ? 10.0F : secs;
    m->sel_grace = grace;
}

const char *models_css_sequence_select(const Models *m, s32 port, s32 game)
{
    if (!m || port < 0 || port >= MODELS_CSS_SLOTS) return NULL;
    const SeqSlot *sl = &m->seq[port];
    return sl->on && sl->game == game && sl->resolved > 0 ? sl->spec.select : NULL;
}

bool models_css_sequence_pending(const Models *m)
{
    for (s32 p = 0; m && p < MODELS_CSS_SLOTS; p++) {
        const SeqSlot *sl = &m->seq[p];
        if (sl->on && sl->set_frame + 2 >= m->frame && sl->resolved >= 0 && !sl->have_lens && sl->tries < 3000) return true;
    }
    return m && s_seqprop_want.on;   // (the spec's props' place: models_seq_props_pump)
}

void models_css_sequence_clock(Models *m, s32 port, f32 t, f32 press_t)
{
    if (!m || port < 0 || port >= MODELS_CSS_SLOTS) return;
    m->seq[port].fixed_t = t, m->seq[port].fixed_press = press_t;
}

void models_css_sequence_props_clip(Models *m, s32 port, const f32 *poly, s32 n)
{
    if (!m || port < 0 || port >= MODELS_CSS_SLOTS) return;
    SeqSlot *sl = &m->seq[port];
    sl->nprops = poly && n >= 3 && n <= 6 ? n : 0;
    if (sl->nprops) memcpy(sl->props, poly, sizeof(f32) * 2 * (size_t)n);
}

void models_css_sequence_area(Models *m, s32 port, f32 margin, const f32 *clip)
{
    if (!m || port < 0 || port >= MODELS_CSS_SLOTS) return;
    SeqSlot *sl = &m->seq[port];
    sl->margin = margin > 0.0F ? fminf(margin, 4.0F) : 0.0F;
    sl->clip_on = clip != NULL;
    if (clip) memcpy(sl->clip, clip, sizeof sl->clip);
}

void models_css_sequence_team(Models *m, s32 port, const f32 *clip, const f32 *frame)
{
    if (!m || port < 0 || port >= MODELS_CSS_SLOTS) return;
    SeqSlot *sl = &m->seq[port];
    sl->team_clip_on = clip != NULL, sl->team_frame_on = frame != NULL;
    if (clip) memcpy(sl->team_clip, clip, sizeof sl->team_clip);
    if (frame) memcpy(sl->team_frame, frame, sizeof sl->team_frame);
}

f32 models_css_sequence_live(const Models *m, s32 port)
{
    if (!m || port < 0 || port >= MODELS_CSS_SLOTS || !m->seq[port].on) return 0.0F;
    const SeqSlot *sl = &m->seq[port];
    return sl->q.phase == BSEQ_LOADING || !sl->drawn ? 0.0F : sl->q.live + 1.0F;
}

bool models_css_sequence_carried(const Models *m, s32 port)
{
    return m && port >= 0 && port < MODELS_CSS_SLOTS && m->seq[port].on && m->seq[port].carried;
}

// --- split matches: the twin's puppet and the two halves (research/crossgame.md §18.5) ---------------------------

// The motions a puppet may play for a broad state class (sm_split.h SmSplitClass), by the readable names every game's
// own lists answer to (bake_motion_name: SSB64's and Melee's "Wait1" -> "wait1", Ultimate's "wait_1"), tried in turn.
static const char *const *split_class_motions(u8 c)
{
    static const char *const kWait[] = { "wait1", "wait_1", "wait", NULL };
    static const char *const kWalk[] = { "walk_middle", "walk_m", "walk_slow", "walk", "wait1", "wait_1", "wait", NULL };
    static const char *const kDash[] = { "dash", "run", "wait1", "wait_1", "wait", NULL };
    static const char *const kRun[] = { "run", "dash", "wait1", "wait_1", "wait", NULL };
    static const char *const kTurn[] = { "turn", "wait1", "wait_1", "wait", NULL };
    static const char *const kSquat[] = { "squat_wait", "squat_wait1", "squat", "wait1", "wait_1", "wait", NULL };
    static const char *const kJumpSq[] = { "jump_squat", "landing", "squat", "wait1", "wait_1", "wait", NULL };
    static const char *const kJump[] = { "jump_f", "jump_front", "jump", "fall", NULL };
    static const char *const kJumpAir[] = { "jump_aerial_f", "jump_aerial_front", "jump_f", "fall", NULL };
    static const char *const kFall[] = { "fall", "fall_aerial", "wait1", "wait_1", "wait", NULL };
    static const char *const kFallSp[] = { "fall_special", "fall", "wait1", "wait_1", "wait", NULL };
    static const char *const kLand[] = { "landing_light", "landing", "landing_heavy", "wait1", "wait_1", "wait", NULL };
    static const char *const kGuard[] = { "guard", "guard_on", "wait1", "wait_1", "wait", NULL };
    static const char *const kDodge[] = { "escape_n", "escape", "escape_air", "fall", NULL };
    static const char *const kAttack[] = { "attack11", "attack_11", "attack_s3_s", "attack_s3", "wait1", "wait_1", "wait", NULL };
    static const char *const kAttackAir[] = { "attack_air_n", "fall", NULL };
    static const char *const kSpecial[] = { "special_n", "special_air_n", "fall", NULL };
    static const char *const kDamage[] = { "damage_n1", "damage_n_1", "damage_hi1", "damage_hi_1", "fall", NULL };
    static const char *const kDamageFly[] = { "damage_fly_n", "damage_fly_roll", "damage_n1", "damage_n_1", "fall", NULL };
    static const char *const kDown[] = { "down_wait_u", "down_wait_d", "down_bound_u", "fall", NULL };
    static const char *const kLedge[] = { "cliff_wait", "cliff_catch", "fall", NULL };
    static const char *const kCatch[] = { "catch_wait", "catch", "wait1", "wait_1", "wait", NULL };
    static const char *const kCapture[] = { "capture_wait_hi", "capture_wait", "capture_pulled_hi", "damage_n1", "damage_n_1", "fall", NULL };
    static const char *const kThrown[] = { "thrown_f", "thrown", "damage_fly_n", "fall", NULL };
    static const char *const kTaunt[] = { "appeal_s", "appeal_s_r", "appeal_hi", "appeal_hi_r", "wait1", "wait_1", "wait", NULL };
    switch (c) {
    case SM_SC_WALK: return kWalk;
    case SM_SC_DASH: return kDash;
    case SM_SC_RUN: return kRun;
    case SM_SC_TURN: return kTurn;
    case SM_SC_SQUAT: return kSquat;
    case SM_SC_JUMPSQUAT: return kJumpSq;
    case SM_SC_JUMP: return kJump;
    case SM_SC_JUMP_AIR: return kJumpAir;
    case SM_SC_FALL: return kFall;
    case SM_SC_FALL_SPECIAL: return kFallSp;
    case SM_SC_LAND: return kLand;
    case SM_SC_SHIELD: case SM_SC_SHIELD_STUN: return kGuard;
    case SM_SC_DODGE: return kDodge;
    case SM_SC_ATTACK: return kAttack;
    case SM_SC_ATTACK_AIR: return kAttackAir;
    case SM_SC_SPECIAL: return kSpecial;
    case SM_SC_DAMAGE: return kDamage;
    case SM_SC_DAMAGE_FLY: return kDamageFly;
    case SM_SC_DOWN: return kDown;
    case SM_SC_LEDGE: return kLedge;
    case SM_SC_CATCH: return kCatch;
    case SM_SC_CAPTURE: return kCapture;
    case SM_SC_THROWN: return kThrown;
    case SM_SC_TAUNT: return kTaunt;
    default: return kWait;
    }
}

static bool split_class_loops(u8 c)
{
    return c == SM_SC_WAIT || c == SM_SC_WALK || c == SM_SC_DASH || c == SM_SC_RUN || c == SM_SC_SQUAT || c == SM_SC_FALL ||
           c == SM_SC_FALL_SPECIAL || c == SM_SC_SHIELD || c == SM_SC_LEDGE || c == SM_SC_CATCH || c == SM_SC_CAPTURE ||
           c == SM_SC_DAMAGE_FLY || c == SM_SC_DOWN || c == SM_SC_OTHER;
}

// Which of a class's motions a fighter has, found once (-1 unknown, -2 none): (game, kind, class) -> candidate.
static struct { s32 game, kind; u8 cls; s8 pick; } s_pup_name[64];
static u32 s_pup_nnames;
// Each port's puppet clock: the active body's class and the tick it began (presentation only).
static struct { u8 cls; u32 since; } s_pup_clock[SM_MAX_PORTS];

static s8 *pup_pick(s32 game, s32 kind, u8 cls)
{
    for (u32 i = 0; i < s_pup_nnames; i++)
        if (s_pup_name[i].game == game && s_pup_name[i].kind == kind && s_pup_name[i].cls == cls) return &s_pup_name[i].pick;
    u32 i = s_pup_nnames < SM_ARRAY_COUNT(s_pup_name) ? s_pup_nnames++ : (s_pup_nnames = 1, 0);
    s_pup_name[i].game = game, s_pup_name[i].kind = kind, s_pup_name[i].cls = cls, s_pup_name[i].pick = -1;
    return &s_pup_name[i].pick;
}

// A posed model moved by t (its matrices' translations), for a puppet standing where the active body stands.
static void bake_translate(ModelsBake *b, Vec3 t)
{
    for (u32 i = 0; b->world && i < b->nworld; i++) b->world[i].m[0][3] += t.x, b->world[i].m[1][3] += t.y, b->world[i].m[2][3] += t.z;
    for (u32 i = 0; b->w64 && i < SSB64_JOINTS; i++) b->w64[i].m[3][0] += t.x, b->w64[i].m[3][1] += t.y, b->w64[i].m[3][2] += t.z;
}

// The twin of a player in the band: its own game's motion for the active body's class, at the active body's place and
// facing, in this side's scene (its lights, its units).
static void split_puppet(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const FighterScene *fs,
                         const Entity *act, const Entity *twin)
{
    const CharData *tc = world_char(w, twin->fighter.chr);
    s32 port = act->fighter.port, mg = (s32)twin->game - 1;
    if (!tc || mg < 0 || mg >= MGAME_COUNT || port < 0 || port >= SM_MAX_PORTS) return;
    u8 cls = split_class(w, act);
    if (s_pup_clock[port].cls != cls || w->tick < s_pup_clock[port].since) s_pup_clock[port].cls = cls, s_pup_clock[port].since = w->tick;
    f32 frame = (f32)(w->tick - s_pup_clock[port].since) + alpha;
    s8 *pick = pup_pick(mg, tc->kind, cls);
    if (*pick == -2) return;
    const char *const *names = split_class_motions(cls);
    s32 costume = body_costume(d, w, twin);
    ModelsBakePose pose;
    memset(&pose, 0, sizeof pose);
    pose.yaw = act->posture.facing < 0 ? -90.0F : 90.0F;
    char err[96];
    ModelsBake *b = NULL;
    for (s32 k = *pick >= 0 ? *pick : 0; names[k] && !b; k++) {
        snprintf(pose.motion, sizeof pose.motion, "%s", names[k]);
        pose.frame = 0.0F;
        b = models_bake_begin(m, mg, tc->kind, costume, &pose, err, sizeof err);
        if (!b && !strcmp(err, "not drawable (yet)")) return;   // (still importing: next frame)
        if (b) *pick = (s8)k;
        if (*pick >= 0 && !b) break;
    }
    if (!b) {
        if (*pick < 0) *pick = -2;
        return;
    }
    f32 len = models_bake_length(b);
    if (frame > 0.0F) {   // posed again at the class's frame: looping, or held at its end
        models_bake_end(b);
        pose.frame = split_class_loops(cls) && len > 0.0F ? fmodf(frame, len + 1.0F) : frame;
        b = models_bake_begin(m, mg, tc->kind, costume, &pose, err, sizeof err);
        if (!b) return;
    }
    // where the active body stands (interpolated as the bodies are), in the twin's units
    Vec3 p = act->posture.pos;
    s32 i = entity_index(w, act);
    if (prev && alpha < 1.0F && i < prev->nentities && prev->entities[i].kind == act->kind && prev->entities[i].game == act->game) {
        Vec3 q = prev->entities[i].posture.pos;
        if ((q.x - p.x) * (q.x - p.x) + (q.y - p.y) * (q.y - p.y) < 1e4F)
            p = (Vec3){ q.x + (p.x - q.x) * alpha, q.y + (p.y - q.y) * alpha, q.z + (p.z - q.z) * alpha };
    }
    f32 r = split_scale(w, act->game) / split_scale(w, twin->game);
    bake_translate(b, (Vec3){ p.x * r, p.y * r, 0.0F });
    MeshView v;
    fighters_view(w, fs, twin->game, &v);
    look_view(twin->game, &v);
    theme_gate(m, d, port);
    bake_draw(m, b, &v, m->theme_draw, 0.0F);
    m->theme_draw = true;
    models_bake_end(b);
    m->stats.draws++;
}

// This side's twins of the players in the band.
static void split_puppets(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const FighterScene *fs)
{
    if (!d) return;
    for (s32 port = 0; port < SM_MAX_PORTS; port++) {
        const Entity *a = player_active_c(w, port);
        if (!a || a->kind != SM_KIND_FIGHTER) continue;
        const Entity *t = split_twin_c(w, a);
        if (!t || split_side_of(w, t) != s_split.side) continue;
        if (fabsf(split_anchor(w, a) - w->split.line) > w->split.band) continue;
        split_puppet(m, w, prev, alpha, d, fs, a, t);
    }
}

// Whether a body or article of this side that the whole pass draws stands in the other half (past the line).
static bool split_crossed(const World *w, s32 side)
{
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        if (!entity_live(e) || e->kind == SM_KIND_STAGE || split_side_of(w, e) != side) continue;
        if (e->kind == SM_KIND_FIGHTER && !split_whole(w, e)) continue;
        f32 x = split_anchor(w, e);
        if (side == 0 ? x > w->split.line : x < w->split.line) return true;
    }
    return false;
}

// A split match's picture: side A's whole scene cut to the left of the line, side B's to the right (each with its
// stage in place, sm_split.h split_side_as: the World's stage state and the assets its code reads, restored after),
// then the bodies past the band on the other side and every article whole, each under its side's lights.
static bool draw_split(Models *m, const FSession *s, const World *prev, f32 alpha, Vec2 cc, Vec2 ch, u32 fb_w, u32 fb_h)
{
    World *w = (World *)&s->sim.world;
    const MatchDesc *d = &s->st.desc;
    s32 vp[4];
    mesh_viewport_get(vp);
    f32 xn = ch.x > 0.0F ? (w->split.line - cc.x) / ch.x : 0.0F;
    s32 px = (s32)lroundf((xn + 1.0F) * 0.5F * (f32)vp[2]);
    px = px < 0 ? 0 : px > vp[2] ? vp[2] : px;
    memset(&s_split, 0, sizeof s_split);
    s_split.on = true;
    const s32 stage[2] = { d->stage, d->split_stage };
    bool drew = false;
    f32 us[2] = { 1.0F, 1.0F };
    for (s32 side = 0; side < 2; side++) {
        split_side_as(w, side);
        const MatchAssets *a = world_assets(w);
        us[side] = sm_game_scale(a, a->stage_game, w->rules.xg_size);
        s_split.side = side, s_split.pass = 0;
        if (side == 0) mesh_scissor(true, vp[0], vp[1], px, vp[3]);
        else mesh_scissor(true, vp[0] + px, vp[1], vp[2] - px, vp[3]);
        drew |= draw_stage_scene(m, s, stage[side], prev, alpha, cc, ch, us[side], fb_w, fb_h);
    }
    mesh_scissor(true, vp[0], vp[1], vp[2], vp[3]);
    for (s32 side = 0; side < 2; side++) {
        if (!s_split.fsok[side]) continue;
        // The other half's depth is its own stage's, in its camera and units: a body of this side drawn whole there was tested
        // against it as if in this side's space and vanished behind the other stage's background (Dream Land's leaves, the
        // 2026-12-23 playtest). Cleared first, so a body that crossed the line is never hidden by the other half's stage.
        if (split_crossed(w, side)) {
            if (side == 0) mesh_scissor(true, vp[0] + px, vp[1], vp[2] - px, vp[3]);
            else mesh_scissor(true, vp[0], vp[1], px, vp[3]);
            mesh_clear_depth();
            mesh_scissor(true, vp[0], vp[1], vp[2], vp[3]);
        }
        split_side_as(w, side);
        s_split.side = side, s_split.pass = 1;
        FighterScene fs = { s_split.fsv[side], s_split.fsh[side], s_split.fsl[side] };
        draw_fighters_all(m, w, prev, alpha, d, &fs);
    }
    split_side_as(w, 0);
    s_split.on = false;
    // the scene's camera in side A's units (the effects draw with it, in the stage's units: side A's between ticks)
    MeshView v;
    match_view(&v, cc, ch, us[0]);
    scene_camera(m, &v);
    return drew;
}

void models_set_hdr(bool on)
{
    s_ult_hdr = on;
    s_ult_hdr_fighters = getenv("SM_HDR_FIGHTERS") && atoi(getenv("SM_HDR_FIGHTERS"));
}

bool models_match_bloom(const Models *m, const FSession *s)
{
    if (!m || !s || s->st.phase != SESSION_MATCH || (s->st.desc.split && s->sim.world.split.on)) return false;
    const SessionContent *c = s->content;
    const s32 si = s->st.desc.stage;
    return c && si >= 0 && si < c->nstages && c->stages[si].game == MGAME_ULTIMATE;
}

bool models_draw_match(Models *m, const FSession *s, const World *prev, f32 alpha, Vec2 cam_center, Vec2 cam_half,
                       f32 unit_scale, u32 fb_w, u32 fb_h)
{
    mesh_set_suppress(fighters_only());   // (draw_fighters_all lifts it for the fighters)
    bool drew = draw_match(m, s, prev, alpha, cam_center, cam_half, unit_scale, fb_w, fb_h);
    mesh_set_suppress(false);
    return drew;
}

// --- the game look's reference light (meshlook.h GameLight; the portraits' game-lit composite) ---------------------------

// A name as stages are matched by it: lower case, letters and digits only ("battlefield", "dreamland").
static void ref_key(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (; *in && k + 1 < n; in++) {
        char ch = *in;
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) out[k++] = ch;
    }
    out[k] = 0;
}

s32 models_ref_stage(const SessionContent *c, s32 game)
{
    const char *want = game == MGAME_SSB64 ? "dreamland" : "battlefield";
    for (s32 i = 0; c && i < c->nstages; i++) {
        if (c->stages[i].game != game || !c->stages[i].ok) continue;
        char k[64];
        ref_key(c->stages[i].label, k, sizeof k);
        if (!strcmp(k, want)) return i;
    }
    return -1;
}

// A view's fighter lights as a GameLightSet: the diffuse lights (a point or spot light's direction from the stage's
// middle), the first highlight-only one, the ambient terms.
static void glset_from_view(const MeshView *v, GameLightSet *o)
{
    memset(o, 0, sizeof *o);
    if (!v->nlights) {
        o->n = 1;
        o->dir[0][0] = v->light_dir.x, o->dir[0][1] = v->light_dir.y, o->dir[0][2] = v->light_dir.z;
        memcpy(o->col[0], v->light_col, sizeof o->col[0]);
    }
    for (u32 i = 0; i < v->nlights; i++) {
        const MeshLight *l = &v->lights[i];
        Vec3 d = l->pos;
        f32 n = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z);
        d = n > 1e-6F ? (Vec3){ d.x / n, d.y / n, d.z / n } : (Vec3){ 0, 0, 1 };
        if (l->diffuse && o->n < GAME_LIGHT_MAX) {
            o->dir[o->n][0] = d.x, o->dir[o->n][1] = d.y, o->dir[o->n][2] = d.z;
            memcpy(o->col[o->n], l->col, sizeof o->col[0]);
            o->n++;
        } else if (l->specular && !l->diffuse && o->spec_col[0] + o->spec_col[1] + o->spec_col[2] <= 0.0F) {
            o->spec_dir[0] = d.x, o->spec_dir[1] = d.y, o->spec_dir[2] = d.z;
            memcpy(o->spec_col, l->col, sizeof o->spec_col);
        }
    }
    memcpy(o->ambient, v->ambient, sizeof o->ambient);
    memcpy(o->amb_sky, v->amb_sky, sizeof o->amb_sky), memcpy(o->amb_ground, v->amb_ground, sizeof o->amb_ground);
    memcpy(o->fres_sky, v->fres_sky, sizeof o->fres_sky), memcpy(o->fres_ground, v->fres_ground, sizeof o->fres_ground);
}

static GameLight s_glight[GAME_LOOK_GAMES];
static u8 s_glight_state[GAME_LOOK_GAMES];   // 0 nothing yet, 1 the stand-in (the stage's to come), 2 final
static const char *const kGlDirs[GAME_LOOK_GAMES] = { "ssb64", "melee", "brawl", "sm4sh", "ultimate" };
#define GL_S4_REF_TICK 400.0F   // Smash 4's reference: a match's first seconds (the emulator references' tick)

static bool glight_key(s32 game, const SessionContent *c, s32 si, SmCacheKey *k, char *item, size_t n)
{
    const u64 src = bakeport_game_source(game);
    if (!src) return false;
    snprintf(item, n, "%s", c->stages[si].label);
    *k = (SmCacheKey){ kGlDirs[game], "gamelight", item, sm_cache_mix(src, sizeof(GameLight)), GAME_LIGHT_VERSION };
    return true;
}

// The light the match gives game g's fighters on its reference stage (as models_draw_world_* builds it), or false while
// the stage loads.
static bool glight_build(Models *m, const SessionContent *c, s32 si, s32 game, GameLight *L)
{
    MeshView v;
    memset(&v, 0, sizeof v);
    switch (game) {
    case MGAME_SSB64: {
        StageEntry *se = stage(m, c->stages[si].gkind);
        if (!se) return false;
        light_view(&v, se->sm.light_angle[0], se->sm.light_angle[1]);
        glset_from_view(&v, &L->set);
        return true;
    }
    case MGAME_MELEE: {
        const s32 mi = models_melee_stage_index(c, si);
        MeleeStageEntry *se = mi >= 0 ? melee_stage(m, mi) : NULL;
        if (!se) return false;
        melee_light_view(&v);
        melee_scene_lights(&v, se->m.plights, se->m.nplights);
        glset_from_view(&v, &L->set);
        return true;
    }
    case MGAME_BRAWL: {
        BrawlStageEntry *se = brawl_stage(m, models_brawl_stage_name(c, si));
        if (!se || !se->sm) return false;
        brawl_light_view(&v);
        BrawlLightSet ls;
        if (brawl_stage_lights(se->sm, 0.0F, BRAWL_FIGHTER_LSET, &ls)) brawl_scene_view(&v, &ls, NULL, 1.0F);
        glset_from_view(&v, &L->set);
        return true;
    }
#ifdef SM_HAVE_SM4SH
    case MGAME_SM4SH: {
        Sm4shStageEntry *se = sm4sh_stage(m, models_sm4sh_stage_folder(c, si));
        if (!se || !se->sm) return false;
        sm4sh_light_view(&v);
        const Sm4shStageLight *sl = se->sm->light;
        if (sl) sm4sh_fighter_light(&v, sl, GL_S4_REF_TICK);
        glset_from_view(&v, &L->set);
        if (sl && sl->frames) {
            L->s4_period = (f32)sl->frames * (f32)(sl->ticks_per_frame ? sl->ticks_per_frame : 1);
            for (s32 k = 0; k < GAME_LIGHT_S4_SAMPLES; k++) {
                MeshView sv = v;
                sm4sh_fighter_light(&sv, sl, L->s4_period * (f32)k / (f32)GAME_LIGHT_S4_SAMPLES);
                glset_from_view(&sv, &L->s4[k]);
            }
        }
        return true;
    }
#endif
    case MGAME_ULTIMATE: {
        UltStageEntry *se = ult_stage(m, match_ult_stage(c->stages[si].gkind));
        if (!se) return false;
        ult_light_view(&v);
        ult_stage_light_view(&v, se, 0.0F);   // (the stage's light at its start)
        glset_from_view(&v, &L->set);
        memcpy(L->sh, v.sh, sizeof L->sh);
        memcpy(L->rim_scene, v.rim_scene, sizeof L->rim_scene);
        if (se->light.lut_ok) memcpy(L->lut, se->light.lut, sizeof L->lut), L->lut_ok = 1;
        return true;
    }
    default: return false;
    }
}

// The light the live 3D panel draws a fighter with, as a GameLight (the players' stills, bakedart.h bakedart_set_still_light): the game's
// stand-in view as models.c seq_draw builds it (the select screen's light, preview_lift on top), fixed per game: it knows no stage, no theme
// and no background, so a still composited in it and the live model that takes over from it are lit alike.
const GameLight *models_game_light_still(s32 game)
{
    static GameLight L[GAME_LOOK_GAMES];
    static bool made[GAME_LOOK_GAMES];
    if (game < 0 || game >= GAME_LOOK_GAMES) return NULL;
    if (made[game]) return &L[game];
    static const u8 kModel[GAME_LOOK_GAMES] = { GAME_LIGHT_N64, GAME_LIGHT_GX, GAME_LIGHT_GX, GAME_LIGHT_SM4SH, GAME_LIGHT_ULT };
    GameLight *o = &L[game];
    memset(o, 0, sizeof *o);
    o->version = GAME_LIGHT_VERSION, o->model = kModel[game], o->ok = 1;
    MeshView v;
    memset(&v, 0, sizeof v);
    if (game == MGAME_SSB64) light_view(&v, 45.0F, 45.0F);   // (its select screen's light: mnPlayersVSFuncStart)
    else models_game_light_view(game, &v);
    preview_lift(game, &v);
    glset_from_view(&v, &o->set);
    for (int ch = 0; ch < 3; ch++) {   // (the per-pixel games' ambient: the panel's is flat, so no darker ground than sky)
        o->sh[ch][3] = v.ambient[ch];
        o->set.amb_sky[ch] = o->set.amb_ground[ch] = v.ambient[ch];
    }
    made[game] = true;
    return o;
}

const GameLight *models_game_light(Models *m, const SessionContent *c, s32 game)
{
    if (game < 0 || game >= GAME_LOOK_GAMES) return NULL;
    GameLight *L = &s_glight[game];
    if (s_glight_state[game] == 2) return L;
    static const u8 kModel[GAME_LOOK_GAMES] = { GAME_LIGHT_N64, GAME_LIGHT_GX, GAME_LIGHT_GX, GAME_LIGHT_SM4SH, GAME_LIGHT_ULT };
    if (!s_glight_state[game]) {   // the stand-in (the game's own light without a stage) until the stage's arrives
        memset(L, 0, sizeof *L);
        L->version = GAME_LIGHT_VERSION, L->model = kModel[game];
        MeshView v;
        memset(&v, 0, sizeof v);
        stand_in((GameId)(game + 1), &v);
        glset_from_view(&v, &L->set);
        for (int ch = 0; ch < 3; ch++) {   // (the per-pixel games' ambient as their own kind)
            L->sh[ch][3] = v.ambient[ch];
            L->set.amb_sky[ch] = v.ambient[ch], L->set.amb_ground[ch] = v.ambient[ch] * 0.55F;
        }
        s_glight_state[game] = 1;
    }
    if (!m || !c) return L;
    const s32 si = models_ref_stage(c, game);
    if (si < 0) {
        if (c->nstages) s_glight_state[game] = 2;   // no reference stage: the stand-in for good
        return L;
    }
    SmCacheKey key;
    char item[64];
    const bool keyed = glight_key(game, c, si, &key, item, sizeof item);
    u8 *bytes = NULL;
    size_t len = 0;
    if (keyed && sm_cache_get(&key, &bytes, &len)) {   // (built before: no stage load)
        const GameLight *g = (const GameLight *)bytes;
        if (len == sizeof *L && g->version == GAME_LIGHT_VERSION && g->model == kModel[game]) {
            *L = *g;
            s_glight_state[game] = 2;
        }
        free(bytes);
        if (s_glight_state[game] == 2) return L;
    }
    static GameLight n;
    memset(&n, 0, sizeof n);
    n.version = GAME_LIGHT_VERSION, n.model = kModel[game];
    if (!glight_build(m, c, si, game, &n)) return L;
    n.ok = 1;
    *L = n;
    s_glight_state[game] = 2;
    if (keyed) sm_cache_put(&key, L, sizeof *L);
    SDL_Log("models: %s's reference light from %s (%u lights%s)", kGlDirs[game], c->stages[si].label, (unsigned)L->set.n,
            L->lut_ok ? ", its LUT" : "");
    return L;
}

// Pokemon Stadium 2's big screen (claim ult.stage.ps2-screen): the game shows the match through a camera of its own on the AuroraVision (a fighter
// close up, the stage behind); its files hold no video, the screen's texture (moniter01_D1M) is the target the picture is drawn into. Here: the
// stage and the fighters drawn again into a 512 x 288 target from a camera on one fighter at a time (8 s each), bound as that texture. The
// game's choice of camera and shot is its stage code's and not read: the framing is a stand-in. $SM_ULT_NOSCREEN off; $SM_ULT_SCREENCAM=dx,dy,dz,fov
static void ult_screen_feed(Models *m, const World *w, const World *prev, f32 alpha, const MatchDesc *d, const char *stage, UltStageEntry *se, const MeshView *base, const MeshView *far)
{
    s32 k = -1;
    for (u32 i = 0; i < se->nsets && i < 16; i++)
        if (se->anim.screen[i] && se->gpu[i]) k = (s32)i;
    if (k < 0 || !w || getenv("SM_ULT_NOSCREEN")) return;
    s32 fi[8], nf = 0;
    for (s32 i = 0; i < w->nentities && nf < 8; i++)
        if (w->entities[i].kind == SM_KIND_FIGHTER) fi[nf++] = i;
    if (!nf) return;
    static f32 cam[4] = { -1.0F };
    if (cam[0] < 0.0F && cam[3] == 0.0F) {
        cam[0] = 12.0F, cam[1] = 3.0F, cam[2] = 58.0F, cam[3] = 30.0F;   // (framed by eye on the game frame of stage_look_ps2 300)
        if (getenv("SM_ULT_SCREENCAM")) sscanf(getenv("SM_ULT_SCREENCAM"), "%f,%f,%f,%f", &cam[0], &cam[1], &cam[2], &cam[3]);
    }
    const Entity *e = &w->entities[fi[(w->tick / 480u + (u32)nf - 1u) % (u32)nf]];   // (the last fighter first: the game frame of stage_look_ps2 300 shows its CPU)
    const f32 uk = units_k(w, e->game);
    const Vec3 at = { e->posture.pos.x * uk, e->posture.pos.y * uk + 8.0F, e->posture.pos.z * uk };
    const Vec3 eye = { at.x + cam[0], at.y + cam[1], at.z + cam[2] };
    if (!se->screen) se->screen = mesh_target_create(512, 288);
    if (!se->screen) return;
    f32 proj[16], view[16];
    mesh_mat_perspective(proj, cam[3], 16.0F / 9.0F, 1.0F, 20000.0F);
    for (int c = 0; c < 4; c++) proj[c * 4 + 1] = -proj[c * 4 + 1];   // (the screen's texture rows run the other way: the picture upside down, its faces turned)
    mesh_mat_lookat(view, eye, at, (Vec3){ 0, 1, 0 });
    MeshView v = *base, vf = *far;
    v.mirror = !v.mirror, vf.mirror = !vf.mirror;
    mesh_mat_mul(v.view_proj, proj, view);
    memcpy(v.view, view, sizeof view);
    memcpy(vf.view_proj, v.view_proj, sizeof v.view_proj);
    memcpy(vf.view, view, sizeof view);
    const f32 tick = w->tick ? (f32)(w->tick - 1) : 0.0F;
    mesh_target_begin(se->screen, 0.0F, 0.0F, 0.0F);
    s_ult_skip_screen = true;
    (void)ult_stage_draw(m, stage, tick, &v, &vf);
    s_ult_skip_screen = false;
    ult_stage_light_view(&v, se, tick);
    FighterScene fs = { v, SM_GAME_ULTIMATE, true };
    MeshView fv;
    fighters_view(w, &fs, SM_GAME_ULTIMATE, &fv);
    ult_draw_fighters(m, w, prev, alpha, d, &fv);
    mesh_target_end(se->screen);
    mesh_set_texture_target(se->gpu[k], se->anim.screen[k] - 1, se->screen);
}
