// ssb64_model.h — SSB64 models and UI art from the ROM into the shared render model
// (engine/render/rmodel.h), plus the render-side pose helpers the frontend needs (FRONTEND §3.5,
// §3.6, M5). Render-side only: nothing here is read by the sim, and nothing here is sim state.
//
// Fighters (ssb64_fighter_model_load): each joint's display list is rigid to its joint, as in the
// game (ref: src/ft/ftdisplaymain.c:ftDisplayMainDrawDefault). What the game swaps at run time is
// imported as variants the renderer picks per frame:
//   - detail: the high-detail list (the VS default, nFTPartsDetailHigh);
//   - costume: the costume material animation evaluated at frame = costume, as
//     lbCommonAddMObjForFighterPartsDObj does; one model per (fighter, costume);
//   - model parts (FTModelPartContainer, hands and the like) per id the fighter's motion scripts use;
//   - texture parts (FTTexturePartContainer, eyes) for texture ids 0..SSB64_TEXPART_IDS-1;
//   - hidden parts: joints the current motion removes from the tree are simply not drawn (the
//     sim's SSB64Tree says which are present).
// A joint whose parts use the two-list form (FTCommonPart.flags 1: Yoshi) draws its first list in
// its parent's space; those vertices use palette slot RM_PARENT_SLOT(joint). A model part has its own
// form (FTModelPart.flags): Yoshi's head parts are one-list in a two-list fighter.
//
// Poses:
//   - In a match the renderer reads the sim's joint matrices (SSB64Ext.world) and tree. The only
//     thing it derives itself is which model/texture part each joint shows: the game sets those from
//     cosmetic motion-script events the sim drops (ssb64_script.c). ssb64_parts_at replays the
//     current motion's script events up to the state's frame (Entity.sm.frame), render-side.
//   - The character select and results screens have no sim fighter. ssb64_demo_pose evaluates the
//     demo ("submotion") clip with the sim's own skeleton code (ssb64_skel.h) and no World.
//
// Stages (ssb64_stage_model_load): the four MPGroundDesc layers, one part per DObj with its vertices
// in the DObj's space and a palette slot of its own. ssb64_stage_eval animates them render-side on the
// stage clock: the layers' joint streams (not layer 1's: the collision layer, which the sim keeps
// static) and the material streams' texture and palette swaps (imported as variant parts). Some stages'
// own map objects are added as extra DObjs (ssb64_model.c kStageExtras: Dream Land's Whispy face and
// flower rows, Planet Zebes' acid, Yoshi's Island's clouds; the acid as part SSB64_STAGE_LINK12, drawn
// after the fighters). Billboards and the rest (the Arwings, the barrel, Whispy's animation) are not.
#pragma once

#define SSB64_COSTUME_METAL 15   // Mario only: drawn with Metal Mario's model (the 1P ladder)
#include "sm_types.h"
#include "gen/ssb64_data.h"

#define SSB64_COSTUME_POLY  14   // drawn as the Fighting Polygon of its kind (the 1P ladder)
// A Fighting Polygon's main file and its attributes' offset (ref: decomp ftdata.c dFTN*Data); kinds 0..11.
static inline void ssb64_poly_main(int kind, u32 *file, u32 *off)
{
    static const u32 kFile[12] = { llNMarioMainFileID, llNFoxMainFileID, llNDonkeyMainFileID, llNSamusMainFileID,
        llNLuigiMainFileID, llNLinkMainFileID, llNYoshiMainFileID, llNCaptainMainFileID, llNKirbyMainFileID,
        llNPikachuMainFileID, llNPurinMainFileID, llNNessMainFileID };
    static const u32 kOff[12] = { 0x298, 0x2A4, 0x298, 0x3BC, 0x298, 0x2D8, 0x2B8, 0x29C, 0x2C0, 0x2A8, 0x2A0, 0x2F0 };
    *file = kFile[kind], *off = kOff[kind];
}
#define SSB64_LOADOUT_METAL 0xFF // the slot's loadout byte (unused by Mario otherwise): Metal Mario's attributes
#include "rmodel.h"
#include "ssb64_skel.h"

#define SSB64_MODELPART_IDS 14       // model part ids imported per joint (0..13: Kirby's joint 6 holds the 13 hats of the abilities he copies)
#define SSB64_KIRBY_HAT_JOINT 6      // FTKIRBY_COPY_MODELPARTS_JOINT
#define SSB64_TEXPART_IDS 12         // texture ids a texture part can show (0..11: the highest the motion scripts set; Jigglypuff's
                                     // closed eyes are 4..6), imported only where the fighter's scripts use them
#define SSB64_TEXPARTS 2             // FTTexturePartContainer.textureparts
#define SSB64_DEMO_MOTIONS 6         // nFTDemoStatusNull, Win1..Win4, Lose
enum { SSB64_DEMO_WAIT, SSB64_DEMO_WIN1, SSB64_DEMO_WIN2, SSB64_DEMO_WIN3, SSB64_DEMO_WIN4, SSB64_DEMO_LOSE };

// A cosmetic motion-script event that changes what a joint draws.
enum { SSB64_PEV_MODELPART, SSB64_PEV_RESET, SSB64_PEV_HIDE, SSB64_PEV_TEXPART };
typedef struct SSB64PartEvent { u16 frame; u8 kind; s8 a, b; } SSB64PartEvent;
typedef struct SSB64PartTimeline { const SSB64PartEvent *ev; u16 n, _pad; } SSB64PartTimeline;

// What each joint shows now: model part id (-1 hidden) and each texture part's texture id.
typedef struct SSB64PartState { s8 mp[SSB64_JOINTS]; s8 tex[SSB64_TEXPARTS]; } SSB64PartState;

typedef struct SSB64FighterModel {
    s32 kind, costume;
    RmModel rm;
    SSB64Skel skel;                                  // skeleton (rest transforms, setup tree, hidden parts)
    u8 two_list;                                     // FTCommonPart.flags & 0xF == 1 (the DObjDescs' lists)
    s8 texpart_joint[SSB64_TEXPARTS];                // joint of each texture part, -1 none
    // part[j][modelpart id][texture id]: RmModel part index, -1 = none. Texture ids other than 0
    // exist only for texture-part joints.
    s16 part[SSB64_JOINTS][SSB64_MODELPART_IDS][SSB64_TEXPART_IDS];
    // A joint with both texture parts (the two eyes): pair_part[texture of part 0][texture of part 1], model part 0 only
    // (imported for the pairs the fighter's scripts reach); pair_joint -1 when no joint has two.
    s8 pair_joint;
    s16 pair_part[SSB64_TEXPART_IDS][SSB64_TEXPART_IDS];
    // The electric shock's skeleton model (FTAttributes.skeleton: ids 1..3, a list per joint; ftDisplayMainDrawSkeleton): the
    // part each joint shows while the fighter's colour animation sets that skeleton id, -1 none. skel_joint: the joint whose
    // list must exist for the skeleton to draw (skeleton[0], read as a joint id).
    s16 skel_part[4][SSB64_JOINTS];
    s8 skel_joint;
    s8 default_mp[SSB64_JOINTS];                     // FTModelPartStatus.modelpart_id_base: 0, or -1 hidden
    // demo motions (character select, results)
    Clip *demo[SSB64_DEMO_MOTIONS];
    u32 demo_flags[SSB64_DEMO_MOTIONS];
    // per motion id (kSSB64Chars[kind].motions): cosmetic part events of its script
    SSB64PartTimeline *timeline;
    s32 nmotions;
    // every motion of its main motion table (the pose studio's list, ssb64_motion_name): the table kept from the
    // load, and each motion's clip once decoded (the caller loads it, ssb64_clip_load with the
    // stream count ssb64_skel_stream_count gives; the model frees it). Render thread only.
    SSB64MotionDesc *motion;                         // [nmotions]
    const Clip **mclip;                              // [nmotions] NULL until decoded
    f32 load_ms;
} SSB64FighterModel;

// The ROM must be open (ssb64_rom_open). Uses the ROM loader's arena and leaves it empty: never
// call it while a match's assets are being built (assetcache.c builds outside this, on one thread).
bool ssb64_fighter_model_load(SSB64FighterModel *m, s32 kind, s32 costume, char *err, size_t errlen);
void ssb64_fighter_model_free(SSB64FighterModel *m);

void ssb64_parts_default(const SSB64FighterModel *m, SSB64PartState *st);
// The part state `frame` frames into motion `motion` (0-based state frame).
void ssb64_parts_at(const SSB64FighterModel *m, s32 motion, f32 frame, SSB64PartState *st);
// ... with the base model part of one joint given (ftParamSetModelPartDefaultID: what a script's ResetModelPart goes back to;
// Kirby's hat for the ability he has copied)
void ssb64_parts_at_base(const SSB64FighterModel *m, s32 motion, f32 frame, SSB64PartState *st, s32 joint, s32 base_mp);
// ... with what the status kept from before it (FTSTATUS_PRESERVE_MODELPART): the parts `carry_frame` frames into motion
// carry_motion (-1: the defaults), then everything hidden if code hid it (ftParamHideModelPartAll), then the current
// motion's events up to `frame` (SSB64Ext.parts_*)
void ssb64_parts_layered(const SSB64FighterModel *m, s32 carry_motion, f32 carry_frame, bool hide_all, s32 motion, f32 frame,
                         SSB64PartState *st, s32 joint, s32 base_mp);
// The part state `frame` frames into demo motion `demo` (SSB64_DEMO_*: the select and results screens' scripts,
// gen/ssb64_demo_events.h; the eyes and the hands they set).
void ssb64_parts_demo_at(const SSB64FighterModel *m, s32 demo, f32 frame, SSB64PartState *st);
// The part joint j draws in `st`, -1 = nothing.
s32 ssb64_model_part(const SSB64FighterModel *m, s32 j, const SSB64PartState *st);
// The part joint j shows while skeleton id `id` (1..3) is set (-1: nothing); false when the fighter has no such skeleton.
bool ssb64_skeleton_shown(const SSB64FighterModel *m, s32 id);
s32 ssb64_skeleton_part(const SSB64FighterModel *m, s32 id, s32 j);

// Demo pose: motion `demo` (SSB64_DEMO_*) at `time` frames (loops if the clip loops, else holds its
// last frame), the TopN at pos/rot (radians) with a uniform model scale. Fills the world matrices
// and the tree the renderer draws with. Pure: reads only the model.
void ssb64_demo_pose(const SSB64FighterModel *m, s32 demo, f32 time, Vec3 pos, Vec3 rot, f32 scale, Mat43 *world,
                     SSB64Tree *tree);
// A demo clip's length in frames (0 without one).
f32 ssb64_demo_length(const SSB64FighterModel *m, s32 demo);
// Any clip posed the same way, with its FTAnimDesc flags (a main motion's: SSB64MotionDesc.flags).
// The wide rule's factor for the menu poses (every pose below): the theme's, set by the frontend; 1 = off (render thread only).
void ssb64_model_set_wide(f32 k);
void ssb64_model_wide_off_this_thread(bool off);   // this thread's menu poses unstretched (the decal tee's build)
void ssb64_clip_pose(const SSB64FighterModel *m, const Clip *c, u32 flags, f32 time, Vec3 pos, Vec3 rot, f32 scale, Mat43 *world,
                     SSB64Tree *tree);
// Motion id `motion`'s name for fighter kind `kind` (nFTKind; -1: the common motions' names only),
// the decomp's enumerator without its prefix ("Wait", "AttackS4Hi", Mario's "SpecialAirN"); "Motion<id>" when it has
// none (gen/ssb64_motion_names.h).
const char *ssb64_motion_name(s32 kind, s32 motion, char *buf, size_t n);

// The TopN scale the character select and results screens use per fighter kind
// (ref: src/sc/scsubsys/scsubsysdata.c:dSCSubsysFighterScales).
f32 ssb64_demo_scale(s32 kind);
// The demo status the character select plays when a fighter is picked
// (ref: src/mn/mnplayers/mnplayersvs.c:mnPlayersVSGetStatusSelected).
s32 ssb64_css_selected_demo(s32 kind);

// --- stages ---
// The draw groups: the four layers, then the map objects of DL link 12 (after the fighters, with the Z-buffer: Zebes'
// acid), which models.c draws before layer 2.
enum { SSB64_STAGE_LAYERS = 4, SSB64_STAGE_LINK12 = 4, SSB64_STAGE_GROUPS = 5 };
typedef struct SSB64StageModel {
    s32 gkind;
    RmModel rm;                                      // freed after the upload (ssb64_stage_model_drop_rm)
    s32 layer_part[SSB64_STAGE_LAYERS];              // the layer's first part, -1 none (tools)
    RmImage wallpaper;                               // the 2D background sprite (may be empty)
    u8 fog[3];                                       // MPGroundData.fog_color
    f32 light_angle[2];                              // MPGroundData.light_angle x, y (degrees): the fighters' light
    u32 npal;                                        // palette slots (one per DObj)
    f32 load_ms;
    struct SSB64StageAnim *anim;                     // the DObjs, their streams (ssb64_stage_eval)
} SSB64StageModel;
bool ssb64_stage_model_load(SSB64StageModel *m, s32 gkind, char *err, size_t errlen);
void ssb64_stage_model_free(SSB64StageModel *m);
void ssb64_stage_model_drop_rm(SSB64StageModel *m);
// The stage `frame` frames into the match (render-side, a pure function of the frame: replayed from
// the start when the frame goes back): the palette and each layer's parts in draw order. Valid until
// the next call.
typedef struct SSB64StageFrame {
    const Mat43 *pal;
    u32 npal;
    const u32 *parts[SSB64_STAGE_GROUPS];
    u32 nparts[SSB64_STAGE_GROUPS];
} SSB64StageFrame;
const SSB64StageFrame *ssb64_stage_eval(SSB64StageModel *m, u32 frame);

// --- UI art ---
// The art's output version for the import cache (models.c caches the decoded images, keyed by the
// ROM and this): bump it whenever what these loaders return changes.
#define SSB64_ART_CACHE_VERSION 1u
// A libultra Sprite (include/PR/sp.h) from a file: its bitmaps assembled into one RGBA image.
bool ssb64_sprite_load(u32 file_id, u32 offset, RmImage *out);
// The same as the game draws it (ref: src/lb/lbcommon.c:lbCommonPrepSObjAttr): an I sprite takes its colour from the
// primitive colour and its coverage from the texel, an IA sprite blends the environment colour to the primitive colour by
// the texel's intensity (alpha the texel's), any other format is drawn as it is. `prim` (rgba) NULL keeps the sprite's own
// colour (Sprite.red .. alpha); `env` (rgb) NULL is black (a new SObj's).
bool ssb64_sprite_load_lit(u32 file_id, u32 offset, const u8 *prim, const u8 *env, RmImage *out);
// The match start's sign (ref: src/if/ifcommon.c:ifCommonCountdownMakeInterface, ifCommonTrafficMakeSObj,
// ifCommonAnnounceGoMakeInterface; file llIFCommonGameStatusFileID, gGMCommonFiles[1]): the traffic light's rod, frame and
// rod shadow (unlit, and lit for GO), its lamps by dIFCommonTrafficSpriteOffsets' colour id (dim, contour and light, in
// red, yellow and blue, each in its dIFCommonTrafficSpriteColors), and the orange "GO!" letters; each as the game draws it
// (ssb64_sprite_load_lit). Then the match end's: the blue letters of "GAME SET" and "TIME UP"
// (dIFCommonAnnounceGameSetSpriteData, dIFCommonAnnounceTimeUpSpriteData; the same file).
enum {
    SSB64_CD_ROD, SSB64_CD_FRAME, SSB64_CD_SHADOW, SSB64_CD_SHADOW_GO,
    SSB64_CD_LAMP,                      // + colour id 0..8
    SSB64_CD_G = SSB64_CD_LAMP + 9, SSB64_CD_O, SSB64_CD_EXCLAIM,
    SSB64_CD_START_COUNT,               // (the countdown's pieces)
    SSB64_CD_BLUE_G = SSB64_CD_START_COUNT, SSB64_CD_BLUE_A, SSB64_CD_BLUE_M, SSB64_CD_BLUE_E, SSB64_CD_BLUE_S,
    SSB64_CD_BLUE_T, SSB64_CD_BLUE_I, SSB64_CD_BLUE_U, SSB64_CD_BLUE_P,
    SSB64_CD_COUNT
};
bool ssb64_countdown_piece_load(s32 piece, RmImage *out);
// The match HUD's players' panels (ref: src/if/ifcommon.c ifCommonPlayerDamageInitInterface, ...ProcDisplay,
// ifCommonPlayerStockMultiProcDisplay), by piece number:
//   - SSB64_HUD_DAMAGE + 0..9, 10 "%", 11 "HP": the damage characters (dIFCommonPlayerDamageDigitSpriteOffsets, file
//     llIFCommonPlayerDamageFileID, gGMCommonFiles[2]) lit white (the HUD tints them by the damage when it draws);
//     SSB64_HUD_DAMAGE_FLASH + the same: flat white, the hit's flash (the (0,0,0,PRIMITIVE, 0,0,0,TEXEL0) combiner);
//   - SSB64_HUD_STOCK_DIGIT + 0..9, 10 the cross: the stock count's characters past six stocks
//     (dIFCommonPlayerStockDigitSpriteOffsets, file llIFCommonDigitsFileID, gGMCommonFiles[4]) in their own colours;
//   - SSB64_HUD_STOCK_ID(kind, costume): the fighter's stock icon (FTAttributes.sprites->stock_sprite in the palette
//     stock_luts[costume]);
//   - SSB64_HUD_EMBLEM_ID(gkind, kind, colour): its series emblem (sprites->emblem) lit in the stage's
//     MPGroundData.emblem_colors[colour] (colour 0..3 the players', 4 a CPU's: the word after the four, see
//     research/ssb64/claims.toml ssb64.hud.emblem-cpu-colour);
//   - SSB64_HUD_TAG_ID(tag, colour): the player tag over the fighter (ifCommonPlayerTagMakeInterface: file
//     llIFCommonPlayerTagsFileID, gGMCommonFiles[6]; tag 0..3 "1P".."4P", 4 "CP", 5 the 1P game's ally heart, as
//     dIFCommonPlayerTagSpriteOffsets) lit as the game lights it: dIFCommonPlayerTagPrimColors[colour] with the
//     sprite's own alpha, over the black dIFCommonPlayerTagEnvColors (colour 0..3 the ports', 4 a CPU's grey).
enum {
    SSB64_HUD_DAMAGE = 0x0, SSB64_HUD_DAMAGE_FLASH = 0x10, SSB64_HUD_STOCK_DIGIT = 0x20,
    SSB64_HUD_TAG = 0x40,         // + tag * 8 + colour (tag < 6, colour < 5)
    SSB64_HUD_TAGS = 6, SSB64_HUD_TAG_COLOURS = 5,
    SSB64_HUD_DAMAGE_CHARS = 12, SSB64_HUD_STOCK_CHARS = 11,
    SSB64_HUD_STOCK = 0x100,      // + kind * 16 + costume (kind < 12, costume < 16)
    SSB64_HUD_EMBLEM = 0x1000,    // + (gkind * 16 + kind) * 8 + colour (gkind < 32)
    SSB64_HUD_PIECES = 0x2000
};
#define SSB64_HUD_TAG_ID(tag, colour) (SSB64_HUD_TAG + (tag) * 8 + (colour))
#define SSB64_HUD_STOCK_ID(kind, costume) (SSB64_HUD_STOCK + (kind) * 16 + (costume))
#define SSB64_HUD_EMBLEM_ID(gkind, kind, colour) (SSB64_HUD_EMBLEM + ((gkind) * 16 + (kind)) * 8 + (colour))
bool ssb64_hud_piece_load(s32 piece, RmImage *out);
// A fighter's series emblem in white, the sprite's alpha: the select screen's panel's (file 20 FTEmblemSprites, 64 x 48), else (the
// bosses, the polygons) the HUD's FTSprites.emblem when the fighter has one.
bool ssb64_emblem_load(s32 kind, RmImage *out);
// The character select's portrait sprite for a fighter kind
// (ref: src/mn/mnplayers/mnplayersvs.c:mnPlayersVSMakePortrait, file llMNPlayersPortraitsFileID).
bool ssb64_portrait_load(s32 kind, RmImage *out);
// The stage select's art for a ground kind (STAGE_ART_*; gkind -1: the Random tile's): the icon is the
// stage select's sprite (MNMaps, file llMNMapsFileID; ref: mnmaps.c mnMapsMakeStageIcons), the preview the
// stage's wallpaper sprite (MPGroundData.wallpaper, what the stage select shows behind its 3D preview).
bool ssb64_stage_select_art(s32 gkind, s32 which, RmImage *out);
