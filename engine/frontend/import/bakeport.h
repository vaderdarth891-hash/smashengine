// bakeport.h — baked portraits (prototype, research/ui/baked_portraits.md): the select screen's portraits made
// from each fighter's own 3D model instead of the games' official renders, one system for every game.
// Render-side and GPU-free (library smuiart): the layered format in the import cache, the bake's parameters
// (data/css/portrait_bake.toml), the framing, and the CPU reference of the runtime composite (the app's shader in
// app/bakedart.c does the same arithmetic on the GPU).
//
// A bake (tools/portraitbake.c) renders a fighter once per costume, posed (a frame of one of its motions, its face
// from another), supersampled, into LAYERS rather than a finished picture:
//   albedo   straight sRGB, alpha the coverage (the model's colour as a white light leaves it: no light, no highlight)
//   normal   the eye-space normal (xyz * 0.5 + 0.5) and, in alpha, the ambient occlusion (offline: the model's
//            own visibility over BAKE_AO_DIRS directions, which the real-time renderer can't afford)
//   aux      the recolour region id (skinlabel.h, 0 none), the highlight (grey), the eye depth (16 bits, BE)
// plus the camera, the head's and the silhouette's rects, and the costume's recolour regions (their labels and
// profiles, this costume's colour per region), so a theme's [[costume]] rules recolour the portrait exactly as
// they recolour the model (sk_transforms on the same regions, the same OKLab transform per pixel), and a few
// light parameters relight it without the model.
//
// Cache: "<game>/bakeport/<kind>/<costume>" keyed by the game image's fingerprint (ui_art's sources), the bake's
// parameters for that fighter and costume (bake_spec_hash), the label taxonomy, and BAKEPORT_VERSION. A label edit
// (data/skins overrides) is not in the key: re-bake (portraitbake --rebuild). Derived from the user's game data:
// the import cache only, never the repo.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "rm_fit.h"
#include "skinlabel.h"
#include "sm_cache.h"
#include "sm_types.h"

#define BAKEPORT_VERSION 6u   // 2: the renderer's Smash 4 soft lighting and Ultimate scattering reach the albedo;
                              // 3: the hexagon's frame (bake_frame_projection), 1152 x 1152;
                              // 4: a bake's side follows its crop (bake_res_for: 1152 .. 2304), a group's bodies, the lights' colours in the albedo
#define BAKE_AO_DIRS 96
#define BAKE_DEPTH_BG 65535u

enum { BAKE_RF_UNLIT = 1, BAKE_RF_SKIN = 2, BAKE_RF_EYE = 4 };   // per region (bakeport_region_flags)
enum { BAKE_HEAD_ZONE, BAKE_HEAD_RULE, BAKE_HEAD_NONE };          // how the head rect was found

typedef struct BakePortrait {
    s32 game, kind, costume;       // ManifestGame, the game's kind, costume
    char fighter[48];              // the manifest's canonical id
    char pose[96];                 // what was baked ("win1@-1 yaw 20 face win1@40"), for reports
    u32 w, h;
    u8 *albedo, *normal, *aux;     // w * h * 4 each, rows top first
    f32 view[16], proj[16];        // the camera (column-major), the 3D panel's to take over from the still
    f32 dnear, dfar;               // the eye distances depth 0 and 65534 stand for
    f32 head[4];                   // the head (normalized x0, y0, x1, y1; y down)
    u8 head_method;                // BAKE_HEAD_*
    f32 body[4];                   // the silhouette's bounding box (normalized)
    f32 feet_x;                    // derived on read, not stored: bakeport_feet_x (< 0 none)
    SkSpecies species;             // the recolour: regions 1..nreg with this costume's colour per region
    u32 nreg;
    SkRegion *reg;                 // [nreg + 1]
    f32 (*mean)[3];                // [nreg + 1]
    u32 *count;                    // [nreg + 1]
    u8 *rflags;                    // [nreg + 1] BAKE_RF_*
    f32 bake_ms;                   // the bake's time (reports)
    f32 gain;                      // the albedo's scale before the light (GameCube/Wii lit channels are captured at an
                                   // average light, mesh.h MESH_CAPTURE_ALBEDO; 1 elsewhere)
    // The bone layer (the pop-out, bakeport_popout: composite time): per pixel a code into slot[] (0: none, the background or
    // what isn't a body's: an object, an effect), the skin of the front surface there; each slot its joints (into bone[]) and
    // weights; bone[] every body's joints by name with their parents (the same array). NULL / 0 in a bake made before it
    // (the file's optional last section: older bakes read as they were, and older builds read these).
    u16 *bone_px;                  // w * h
    u32 nslot;
    struct BakeSlot *slot;         // [nslot] (slot[0] unused)
    u32 nbone;
    struct BakeBone *bone;         // [nbone]
} BakePortrait;
#define BAKE_SLOT_INFL 4
typedef struct BakeSlot { u16 joint[BAKE_SLOT_INFL]; u8 weight[BAKE_SLOT_INFL]; } BakeSlot;   // weight /255; joint into bone[]
#define BAKE_BONE_NAME 32
typedef struct BakeBone { char name[BAKE_BONE_NAME]; s16 parent; u8 body; u8 _pad; } BakeBone;   // parent into bone[], -1 root

void bakeport_free(BakePortrait *b);
// The payload (the layers deflated) and back. read: false if malformed.
bool bakeport_write(const BakePortrait *b, SmWriter *w);
bool bakeport_read(BakePortrait *b, const u8 *p, size_t n);
// The same without the layers (no pixels; bakeport_free still frees it): the header, the regions and their flags. The
// batch's up-to-date check reads only this.
bool bakeport_read_head(BakePortrait *b, const u8 *p, size_t n);
// The regions as skinlabel.h's labels (no texture maps; copied), for sk_transforms.
void bakeport_labels(const BakePortrait *b, SkLabels *out);
// BAKE_RF_* of a label (unlit: glow.*; eye.*, skin.*).
u8 bakeport_label_flags(const SkTaxonomy *t, u8 label);

// --- the bake's parameters (data/css/portrait_bake.toml) -------------------------------------------------------------
//   [global] / [<game>] / [<game>.<id>] / [<game>.<id>.c<N>], each overriding the one before field by field:
//   pose        "motion" or "motion@frame" (models.h ModelsBakePose: "wait", "win1@-1", Ultimate's "win_2@60")
//   face        the expression: another motion's face, "motion@frame" ("" the pose's own)
//   yaw         degrees (+: the fighter's front toward the viewer's right)
//   fov         the camera's vertical field of view in degrees (a longer lens flattens, as the official renders)
//   anchor      the cell's crop: "face" (default: from the head), "body" (the silhouette: Kirby, Jigglypuff)
//   zoom        the cell crop's zoom (> 1 closer)
//   offset      [x, y]: the cell crop's centre moved by these fractions of its size (y down)
//   head        [x0, y0, x1, y1]: the head marked by hand (normalized in the bake's square, y down) in place of the
//               bake's detection, for the face anchor (composite-time like the crop: no re-bake; it is in the camera's
//               frame, so a new camera wants it marked again)
//   crop_zoom   x every cell crop's zoom below this table; crop_zoom and crop_offset COMPOSE down the chain ([global]
//               x [<game>] x ...) instead of overriding, on top of each fighter's own zoom and offset: the pose
//               studio's globals ([global] and [<game>]), how every fighter (or a game's) sits in its cell
//   crop_offset [x, y]: + every cell crop's offset, in the crop's size like offset (y down: < 0 shows more above)
//   flat_offset [x, y]: + the cell crop's offset in the level (0 degree) layout only, the one with one or two games (CssLattice.tilt
//               0): the fighter's framing there, apart from the tilted layout's (10 degrees, three games or more), which the
//               crop above is. In the crop's size like offset; the pose studio's flat preview drags it. Composite-time
//   flat_zoom   x the cell crop's zoom in the level layout only (the same way)
//   player_offset [x, y]: the fighter's nudge in a player's box (bake_player_frame), in frames (the frame's side; y down), after the
//               automatic centring on the body; apart from the cell's crop. Draw-time (no re-bake)
//   player_zoom x the fighter's size in a player's box, about its feet (the same way)
//   draw_top    how far above the player's frame the live model (and its effects) may draw, in frames (0: the frame's top edge; < 0
//               inside it). Absent: no limit but the draw area's margin (cssview.c CSS_LIVE_MARGIN). The baked still is cut there
//               too. Falco's select motion jumps high
//   draw_left, draw_right  the same past the frame's left and right edges (absent: the fighters spill over their neighbours)
//   costumes    [0, 1, 4]: the costumes a full bake makes (portraitbake's default list otherwise)
//   skip        true: no bake (the official art stays)
//   expand      [edge, amount, edge, amount, ...]: the cell's edge expansion: the figure stretches past those edges of its
//               hexagon (0 the top edge, 1..5 clockwise from it), each by `amount` hexagon heights (0.3: a head's worth).
//               Composite-time like the crop. Drawn only with expand_on
//   expand_on   true: the fighter's cell is drawn with its edge expansion in place of its pop-out (big hair a bone can't pick out whole)
//   popout      ["HeadN", "NeckN"]: the pop-out (bakeport_popout): the bones whose parts may stand past the cell's hexagon, each
//               with its whole subtree (by name, as the bake's bone layer names them: the game's bone names; SSB64's nameless
//               joints "joint<N>", Melee's by their part, "HeadN"); a pixel is in it by the front surface's skin weights on
//               them. A fighter with a pop-out draws its art clipped to the hexagon, plus these parts' pixels wherever they lie
//               (over the neighbours): the hexagon's shape is free. Composite-time (no re-bake). [] none
//   popout_add  ["hair", "mark.*"]: recolour regions (data/skins labels, a label or a group) in the pop-out whatever their bones
//   popout_remove  the same, out of it (a cape the head's bones carry)
//   props       ["wariobike x=0.6 y=0 z=0 yaw=-30 scale=1 motion=wait frame=0", ..]: objects beside the fighter (BakeProp: Wario's bike, Olimar's
//               Pikmin, a Luma), up to BAKE_PROPS, each a string "article key=value ..." (keys x y z yaw scale motion frame; x, y, z in
//               the fighter's size, yaw in degrees on top of the still's). Reaches the bake and its framing: a change wants a re-bake
//   bodies      [x, y, scale, ...] or [x, y, scale, z, yaw, ...]: a group's bodies after the primary (bake_group: the Ice Climbers'
//               Nana; Ultimate's Pyra and Mythra; the Pokemon Trainer's Squirtle, Ivysaur and Charizard in Brawl and Ultimate), one
//               entry each, in the group's order, each where it stands beside the primary, which stays at the origin: x, y, z in
//               the primary's heights (the primary's model space: x across, + the viewer's right at yaw 0; y up; z towards the
//               camera, - behind it; so a body behind overlaps the primary instead of standing in a row), scale x its own size, yaw
//               degrees about its own feet on top of the still's yaw (+ the same way as `yaw`). Three numbers an entry (z and yaw
//               0), or five all through. The group is framed as a whole (anchor "body"), so moving a body also moves the cell's
//               framing: tune `bodies` first, then zoom / offset. This key reaches the bake, so a change wants a re-bake (the
//               portraitbake default run does it; the cache key carries it) and not the idle, select and live sequences, which
//               draw the bodies themselves and follow at once. Absent: the group's default row. The pose studio drags them
//               ("bodies (M)": click a body in the view or its zone in the select-screen pane, drag; shift: depth instead of height)
//   cell_pose, cell_face, cell_yaw, cell_fov, cell_camera, cell_bodies: the CSS grid's cell has its own render (bake_spec_cell): these
//               replace the still's pose, face, yaw, fov, camera and bodies for the cell alone, so a group or a pose that frames well
//               in the cell (the Ice Climbers close together, a head-and-shoulders camera) need not be the still's and the live
//               panel's. A key left out is the still's; none set: the cell is cropped from the still's bake as it always was.
//               The cell's crop keys (anchor, zoom, offset, head, crop_*) apply to the cell's bake. Re-bake: portraitbake makes both.
//               cell_bodies is the pose studio's "cell bodies (K)" (FRONTEND §3.13 "The grid cell's own placement"): the view shows the
//               cell's render, a drag or the fields move a body in it alone (the first edit seeds the key from the cell's placement
//               as it is, bakeseq.h bake_table_cell_body_put; "reset the cell bodies" takes it out), the cell re-baked after each edit;
//               written five numbers a body as `bodies` is.
// The pose studio's keys (app/posestudio.cpp; FRONTEND §3.13 "The pose studio"): the still, the camera both the bake
// and the live 3D panel use, and the select screen's animation of the live model (bakeseq.h):
//   still       "motion@frame": the pose the portrait is baked at; `pose` is the same key (the prototype's name)
//   camera      [target x, y, z, yaw, pitch, distance]: an orbit about a target in the fighter's model space (yaw 0
//               looks at its front, + turns the camera to the fighter's left; pitch + looks down), with `fov`; the
//               bake and the live panel use exactly this camera. Absent: the bake frames the posed silhouette.
//   still_play  frames of the still's motion the live model plays on from the still's frame before it blends into
//               the idle loop (0: blends at once), or "end": to the motion's end
//   idle        the idle loop's motion ("": the fighter's wait)
//   select      the motion a press (the player locking the fighter in) plays ("": bake_seq_select_default)
//   select_frames [from, to]: its part played (to < 0 counts from the end: -1 its last frame)
//   select_idle the loop the select motion goes on into while the fighter stays locked in ("": back to the idle
//               loop at the select motion's end, SSB64's select screen); a release blends back to idle
//   idle_frames [from, to]: the part of the idle motion that loops (to < 0 counts from the end: -1 its last frame;
//               default [0, -1]); a still of the same motion before `from` plays on into it (the lead-in)
//   idle_loop   how the loop closes: "wrap" (default: back to `from`), "pingpong" (forward, then back), "hold" (stops
//               on `to`: a half-finished pose, Melee's win waits)
//   idle_seam   frames of crossfade at a wrap: the loop's head starts under its tail, so an unmatched end and start
//               blend instead of jumping (0: a cut; at most the loop's length)
//   idle_speed  x the idle loop's playback rate (default 1; above 0, at most 8)
//   select_idle_frames, select_idle_loop, select_idle_seam, select_idle_speed: the same for the select_idle loop
//   silhouette_outline  true: a light outline round the figure's silhouette in its portraits (composite time, no
//               re-bake), for a figure that would vanish on a dark cell; default on for Mr. Game & Watch (every game's
//               "*game_and_watch" id), off for the rest
//   fx          true: the still's own effects (app/vicfx.h: flames, sparkles, sword trails its motion's script has spawned by
//               the still's frame) are baked into the portrait and drawn in the pose studio's views. Default off for every
//               fighter (2026-12-02, the user's: effects washed Melee Zelda's portrait out); an opt-in for a fighter whose
//               portrait needs its effect. The objects a motion shows (held articles, props) are drawn either way. In the key
//   select_idle_link  true (default): the select_idle loop is the idle loop (its motion, part, mode, seam and
//               speed); a table setting any select_idle* key without it is unlinked (false), so it keeps them
//   blend       [still -> idle, idle -> select, select -> select_idle (or idle)] in frames; a release from the
//               select motion or its loop blends back to idle over the first
// Defaults (bake_spec_resolve), the user's sequence: the still's own motion loops from the still on (idle unset = the
// still's motion, carried on from the still's frame, unblended), a press plays the select motion, then back to that
// loop (no select_idle). Brawl, Smash 4 and Ultimate: still "winN_wait@0", select "winN", back to winN_wait, blends
// [12, 0, 0] (a cut into the win; its end runs into its wait); N = bake_default_win (1..3, varied by fighter and game);
// SSB64 and Melee, where no table names the still or the idle: the select motion (SSB64 "selected", Melee "winN") up to
// its out -5, idle and (linked) select idle its last frames [-5, -1] pingponged at 0.1x, the still the loop's first frame
// ("selected@-5", "winN@-5"); blends SSB64 12/8/0, Melee 12/0/0. SSB64 with a table's own still or idle: still
// "wait@0" / idle as set, and after the select its end's loop (select_idle = the select motion, unlinked, unless a table
// sets a select_idle key).
//   spin        true: SSB64's turntable on the live panel (css_spin_step: turning while hovered, a spin to the
//               front on a press). A [global] setting by intent (any table may set it).
// Presentation only, like portraits.toml: nothing reaches the sim or the session.
#define BAKE_SPEC_MAX 1024
#define BAKE_STILL_PLAY_END (-1.0F)   // still_play = "end"
enum { BAKE_ANCHOR_FACE, BAKE_ANCHOR_BODY };
enum { BS_POSE = 1, BS_FACE = 2, BS_YAW = 4, BS_FOV = 8, BS_ANCHOR = 16, BS_ZOOM = 32, BS_OFFSET = 64, BS_COSTUMES = 128, BS_SKIP = 256,
       BS_CAMERA = 512, BS_STILL_PLAY = 1024, BS_IDLE = 2048, BS_SELECT = 4096, BS_SELECT_FRAMES = 8192, BS_BLEND = 16384, BS_SPIN = 32768,
       BS_SELECT_IDLE = 65536, BS_HEAD = 1u << 17, BS_CROP_ZOOM = 1u << 18, BS_CROP_OFFSET = 1u << 19,
       BS_IDLE_FRAMES = 1u << 20, BS_IDLE_LOOP = 1u << 21, BS_IDLE_SEAM = 1u << 22,
       BS_SELECT_IDLE_FRAMES = 1u << 23, BS_SELECT_IDLE_LOOP = 1u << 24, BS_SELECT_IDLE_SEAM = 1u << 25,
       BS_IDLE_SPEED = 1u << 26, BS_SELECT_IDLE_SPEED = 1u << 27, BS_SELECT_IDLE_LINK = 1u << 28,
       BS_SIL_OUTLINE = 1u << 29, BS_BODIES = 1u << 30 };
#define BS_POPOUT (1ull << 32)          // popout (the set word is 64 bits: past BS_EXPAND)
#define BS_POPOUT_ADD (1ull << 33)
#define BS_POPOUT_REMOVE (1ull << 34)
#define BS_FLAT_ZOOM (1ull << 35)       // flat_zoom
#define BS_FLAT_OFFSET (1ull << 36)     // flat_offset
#define BS_FX (1ull << 37)              // fx
#define BS_PLAYER_ZOOM (1ull << 38)     // player_zoom
#define BS_PLAYER_OFFSET (1ull << 39)   // player_offset
#define BS_DRAW_TOP (1ull << 40)        // draw_top
#define BS_DRAW_LEFT (1ull << 41)       // draw_left
#define BS_DRAW_RIGHT (1ull << 42)      // draw_right
#define BS_EXPAND_ON (1ull << 43)       // expand_on
#define BS_PROPS (1ull << 44)           // props
#define BS_CELL (1ull << 45)            // the table sets a cell_* key (BakeSpec.cell.set says which)
enum { BAKE_LOOP_WRAP, BAKE_LOOP_PINGPONG, BAKE_LOOP_HOLD, BAKE_LOOP_MODES };   // idle_loop / select_idle_loop
extern const char *const kBakeLoopNames[BAKE_LOOP_MODES];                       // "wrap", "pingpong", "hold"
enum { BAKE_LOOP_IDLE, BAKE_LOOP_SELECT_IDLE };                                 // BakeSpec.loop_*[] index
#define BS_EXPAND 0x80000000u   // expand_edge / expand (a flag past the enum: the 32nd)
#define BAKE_BODIES 4   // a group's bodies at most (the Pokemon Trainer and his three)
#define BAKE_BODY_F 5   // a body's place: x, y, scale, z, yaw (bakeport.h BakeSpec.body)
#define BAKE_NAME 48   // a motion name's room ("copy_yoshi_special_air_n_release")
#define BAKE_PROPS 4        // a fighter's props at most (BakeSpec.prop)
#define BAKE_PROP_ART 32    // a prop's article name's room
// An object that stands beside the fighter in its portrait and its still: Wario's bike, Olimar's Pikmin, Rosalina's Luma. `art` names
// it in the game's own terms (models.c models_bake_props_set: Smash 4 and Ultimate a weapon model of the fighter's folder
// ("wariobike", Olimar's Pikmin "r" "y" "b" "w" "v"), Brawl a results prop's name ("bike", "pikmin_win2")); x, y, z where it stands, in the
// fighter's posed size (the larger of its silhouette's height and width, the body alone), from the body's middle in x and z and its lowest point in y (y up), x + the viewer's
// right, z + towards the camera;
// yaw degrees about its own origin on top of the still's yaw; scale x its own size; motion / frame its own animation (an article's motion
// name, or in Brawl the owner's results motion whose clip it plays: "win2"), "" the article at rest.
typedef struct BakeProp {
    char art[BAKE_PROP_ART];
    f32 pos[3];
    f32 yaw, scale;
    char motion[BAKE_NAME];
    f32 frame;
} BakeProp;
#define BAKE_POP_BONES 6      // popout's bones at most
#define BAKE_POP_REGIONS 4    // popout_add's and popout_remove's regions at most
#define BAKE_POP_REGION 24    // a region pattern's room ("mark.*")
// The grid cell's own render (cell_pose, cell_face, cell_yaw, cell_fov, cell_camera, cell_bodies): what the cell's bake takes in place of
// the still's. The still (the keys without the prefix) is the picture the player's box shows and the live 3D panel takes over from;
// the cell is the CSS grid's. A key left out is the still's; with none set the cell is the still's own bake, cropped.
enum { BC_POSE = 1, BC_FACE = 2, BC_YAW = 4, BC_FOV = 8, BC_CAMERA = 16, BC_BODIES = 32 };
typedef struct BakeCellOv {
    u32 set;                       // BC_*
    char motion[BAKE_NAME];
    f32 frame;
    char face[BAKE_NAME];
    f32 face_frame;
    f32 yaw, fov;
    f32 cam[6];
    f32 body[BAKE_BODIES - 1][BAKE_BODY_F];
    u8 nbody_set;
} BakeCellOv;
typedef struct BakeSpec {
    char motion[BAKE_NAME];
    f32 frame;
    char face[BAKE_NAME];
    f32 face_frame;
    f32 yaw, fov;
    u8 anchor;
    bool skip;
    f32 zoom, off[2];
    bool has_head;                 // BS_HEAD: head[] marked by hand
    f32 head[4];
    f32 crop_zoom, crop_off[2];    // BS_CROP_*: resolved, the chain's product and sum (1, 0 none)
    f32 flat_zoom, flat_off[2];    // BS_FLAT_*: the cell's framing in the level (0 degree) layout on top of the crop (1, 0 none)
    f32 player_zoom, player_off[2];   // BS_PLAYER_*: the player's frame's nudge (bake_player_frame; 1, 0 none)
    bool has_limit[3];             // BS_DRAW_TOP, _LEFT, _RIGHT: the live draw's limits past the player's frame (frames); none by default
    f32 limit[3];                  // [BAKE_LIMIT_TOP], [BAKE_LIMIT_LEFT], [BAKE_LIMIT_RIGHT]
    s32 ncostumes;
    s32 costumes[16];
    // the camera (BS_CAMERA): has_cam, then [tx, ty, tz, yaw, pitch, dist]
    bool has_cam;
    f32 cam[6];
    // the live panel's animation (not in the bake's key)
    f32 still_play;                // frames, or BAKE_STILL_PLAY_END
    char idle[BAKE_NAME];
    char select[BAKE_NAME];
    f32 select_from, select_to;
    char select_idle[BAKE_NAME];   // the loop after the select motion ("": back to idle)
    f32 blend[3];                  // frames: still -> idle, idle -> select, select -> select_idle (or idle)
    // the two loops' parts and seams ([BAKE_LOOP_IDLE], [BAKE_LOOP_SELECT_IDLE]): idle_frames, idle_loop, idle_seam, ...
    f32 loop_from[2], loop_to[2];
    u8 loop_mode[2];               // BAKE_LOOP_*
    f32 loop_seam[2];
    f32 loop_speed[2];             // x the loop's playback rate (1: as the game plays it)
    bool select_idle_link;         // the select_idle loop is the idle loop (resolved: select_idle "", [1] = [0])
    // the bodies of a group (bake_group: Ice Climbers, Pokemon Trainer's Pokemon, Pyra and Mythra) after the primary: where each
    // sits (x, y, z: the primary's height, y up, z towards the camera at yaw 0; scale: x its size; yaw: degrees about its own feet,
    // added to the pose's yaw). nbody: how many the fighter's group has (resolved; 0 a single body); nbody_set: how many a table sets
    // (BS_BODIES)
    f32 body[BAKE_BODIES - 1][BAKE_BODY_F];
    u8 nbody, nbody_set;
    // props: the objects beside the fighter (BakeProp; `props = ["wariobike x=0.6 y=0 yaw=-30", ..]`); they are in the bake's key and its framing
    BakeProp prop[BAKE_PROPS];
    u8 nprop;
    // the cell's edge expansion: the figure may stretch past edges of its hexagon (a head over the top). expand[r]: how far past the
    // r'th edge, counted clockwise from the one facing up (0: the top, 1..5), in hexagon heights; 0 none. Composite-time (no re-bake)
    f32 expand[6];
    bool expand_on;                // expand_on: the expansion is drawn, in the pop-out's place (both stay in the file)
    bool sil_outline;              // silhouette_outline: a light line round the figure in its cell and full portrait
    bool unlit;                    // every region baked unlit (BAKE_RF_UNLIT): Mr. Game & Watch, whom his games draw flat (no file key)
    bool fx;                       // fx: the still's own effects baked in and drawn in the pose studio (default off)
    bool spin;
    // the pop-out (composite time): bones by name (each with its subtree), regions added and removed
    u8 npop, npop_add, npop_rem;
    char pop[BAKE_POP_BONES][BAKE_BONE_NAME];
    char pop_add[BAKE_POP_REGIONS][BAKE_POP_REGION];
    char pop_rem[BAKE_POP_REGIONS][BAKE_POP_REGION];
    BakeCellOv cell;               // cell_*: the grid cell's own bake (bake_spec_cell)
    bool cell_bake;                // this spec IS a cell's bake (bake_spec_cell's result: its own cache namespace and key)
} BakeSpec;
typedef struct BakeSpecTable {
    char id[48];                   // "" for [global] and [<game>]
    s8 game;                       // -1 [global]
    s8 costume;                    // -1 the fighter's
    u64 set;                       // BS_*
    BakeSpec s;
} BakeSpecTable;
typedef struct BakeSpecs {
    s32 n;
    BakeSpecTable t[BAKE_SPEC_MAX];
} BakeSpecs;
// Parse (0, or -1 with "line N: ..." in err); load a file (a missing one is empty: 0).
int bake_specs_parse(BakeSpecs *s, const char *text, char *err, size_t errlen);
int bake_specs_load(BakeSpecs *s, const char *path, char *err, size_t errlen);
// The resolved parameters of one costume (the defaults above, and: yaw 0, fov 20, face anchor, zoom 1, crop_zoom 1, the
// automatic camera, still_play 0, the select motion over its whole length, no spin).
// Whether the grid cell has a render of its own (a cell_* key set), and the spec that bake is made from: the still's with the cell_*
// keys in place of its pose, face, yaw, fov, camera and bodies, cell_bake set (its key and cache item differ from the still's) and
// no cell_* left. A spec without them: the still's own bake, unchanged.
bool bake_spec_has_cell(const BakeSpec *s);
BakeSpec bake_spec_cell(const BakeSpec *s);
// The default victory pose (1..3) for a fighter in a game (bake_spec_resolve's; varied by fighter and game).
s32 bake_default_win(s32 game, const char *id);
BakeSpec bake_spec_resolve(const BakeSpecs *s, s32 game, const char *id, s32 costume);
// A fighter that is several bodies in one cell: the Ice Climbers (Popo, Nana), Brawl's Pokemon Trainer (the Trainer, then
// Squirtle, Ivysaur, Charizard), Ultimate's Pokemon (Squirtle first) and Pyra with Mythra. By the game and the fighter's
// manifest id; the first body is the primary (its pose, regions and head frame the portrait). NULL: one body.
typedef struct BakeGroup {
    s32 game;
    const char *id;
    s32 n;                           // bodies, 2..BAKE_BODIES
    f32 unit;                        // the primary's height in the game's model units (the offsets' unit; measured: portraitbake's bounds)
    const char *kind[BAKE_BODIES];   // each one's game kind name
    f32 def[BAKE_BODIES - 1][BAKE_BODY_F];     // the default place of bodies 1..n-1 (BakeSpec.body)
} BakeGroup;
// The geometry of an edge expansion for a hexagon whose six vertices (relative to its centre, clockwise on screen, y down) are
// vtx: its edges ranked clockwise from the one facing up, each pushed out by amt[rank] x height along its normal. hex: the grown
// polygon (relative); grow: how far the picture's rect must reach past the hexagon's, {left, up, right, down}; edge[r]: the vertex
// index an edge of rank r starts at. False: no edge expands.
typedef struct BakeExpand { f32 hex[12], grow[4]; s32 edge[6]; } BakeExpand;
bool bake_expand_geom(const f32 vtx[6][2], const f32 amt[6], f32 height, BakeExpand *out);
// The rect of the bake a cell's picture is composited from: the crop (bakeport_cell_rect) grown on the sides the edge expansion reaches
// past (by the hexagon of the select screen's lattice: sx, sy and its turn in degrees), widened to the crop's aspect, inside the bake.
// The crop itself is then a sub-rect of the picture. No expansion: the crop.
void bake_cell_window(const f32 crop[4], const f32 expand[6], f32 sx, f32 sy, f32 rot_deg, f32 out[4]);
// The pop-out's window (popout): the crop grown to hold the pop-out's rect (pop, normalized in the bake; the mask's extent) on
// every side it reaches past, at most BAKE_POP_GROW crop sizes each way, widened to the crop's aspect, inside the bake. The cell's
// picture is composited from it, so the hexagon may be any shape inside and the pop-out still shows round it.
#define BAKE_POP_GROW 0.6F
void bake_pop_window(const f32 crop[4], const f32 pop[4], f32 out[4]);
// The pop-out drawn round a cell: the picture's rect (x0, y0, x1, y1; grown here to hold the polygon) outside the convex polygon poly
// (n points, either winding) cut into convex pieces, one per edge: the edge, the rays from the polygon's centre out through its two
// ends to the rect, and the rect's corners between them. Neighbouring pieces share their ray's two points and the polygon's own
// vertices exactly, so the pieces and a fan of the polygon itself tile the rect with no crack and no overlap (cutting each piece
// on its own made T-junctions that the rasterizer left as pixel holes, shifting as the cell moved: the pop-out's edges flickered).
// keep (x0, y0, x1, y1, or NULL): only the pieces whose box meets it (the pop-out's own extent). out: the pieces' points, x y
// each, BAKE_POP_PIECE_PTS at most a piece; npts[k]: piece k's count. Returns how many pieces fit in max pieces.
#define BAKE_POP_PIECE_PTS 8
s32 bake_pop_pieces(const f32 *poly, s32 n, const f32 rect[4], const f32 *keep, f32 *out, s32 *npts, s32 max);
// Whether a spec's cell is drawn with its edge expansion (expand_on and an edge set).
bool bake_spec_expands(const BakeSpec *s);
// Whether a spec's cell has a pop-out: it names one (a bone or a region added) and doesn't draw its edge expansion instead.
bool bake_spec_has_popout(const BakeSpec *s);
// The pop-out's mask of a bake under a spec (popout, popout_add, popout_remove): w * h coverage (0..255, at most the albedo's
// alpha: the share of the pixel the pop-out's parts cover, its edges inside the figure feathered over a few pixels), and the
// rect of what it covers (normalized). False: no pop-out (the spec names none, the bake has no bone layer, or it covers
// nothing); mask then untouched. tax: the label taxonomy for the regions (NULL: sk_taxonomy()).
bool bakeport_popout(const BakePortrait *b, const BakeSpec *s, const SkTaxonomy *tax, u8 *mask, f32 rect[4]);
// The joints a spec's pop-out selects on a bake's bones: sel[nbone], 1 for a named bone and every joint under it (on every body).
// Returns how many of the spec's names were found.
s32 bakeport_popout_joints(const BakePortrait *b, const BakeSpec *s, u8 *sel);
// The hexagon of a cell (bakeport_cell_rect's crop) in the bake's square (normalized, y down): the select screen's lattice cell (sx,
// sy, its turn in degrees) as the cell's art covers it (cssview.c draw_tile: the art's quad over a hexagon of radius 0.9).
void bake_cell_hex(const f32 crop[4], f32 sx, f32 sy, f32 rot_deg, f32 hex[12]);
const BakeGroup *bake_group(s32 game, const char *id);
const BakeGroup *bake_group_of_kind(s32 game, s32 kind);   // the group whose primary is this kind (a live fighter: no manifest id)
s32 bake_group_kind(const BakeGroup *g, s32 i);   // body i's kind number in its game, -1 if unknown
// What a bake's cache key folds in of it: the pose, face, yaw and fov, and the camera when it is set (the crop is
// the composite's, the animation the live panel's).
u64 bake_spec_hash(const BakeSpec *s);
// The camera's matrices (column-major, GL conventions) for an orbit cam[6] (BakeSpec.cam) at `fov` degrees, square;
// near and far round the box mn..mx (the posed fighter's extent; NULL: from the distance alone).
void bake_camera_matrices(const f32 cam[6], f32 fov, const f32 *mn, const f32 *mx, f32 view[16], f32 proj[16]);
// The automatic camera as an orbit (what portraitbake frames when no camera is set): level, from the front, the
// square holding the box with a margin.
void bake_camera_auto(const f32 mn[3], const f32 mx[3], f32 fov, f32 cam[6]);
// The frame (2026-10-03, the user's: "the hex should be inside the camera's bounding box"): a bake's square is the
// player's hexagon's bounding square (bake_frame_square), for the still and the live panel alike, so nothing the
// camera sees is cut by the square's edges inside the hexagon. The fighter keeps the place and size the hexagon gave it
// before (its silhouette 1.3 r tall with a 4% margin, at most 1.6 r wide, centred 0.15 r above the hexagon's middle,
// r the hexagon's radius = half the frame): bake_frame_projection widens a camera's projection, off axis, so the
// posed box (its corners projected) lands there in the frame's NDC.
#define BAKE_FRAME_FILL_H 1.25F    // the box's height in the frame's NDC (2 = the frame: 1.3 r / 1.04 of 2 r)
#define BAKE_FRAME_FILL_W 1.54F    // its widest (1.6 r / 1.04)
#define BAKE_FRAME_RISE 0.15F      // its centre above the frame's middle (NDC, y up)
// proj (in place) widened for the frame: the box mn..mx seen through view and proj placed as above.
void bake_frame_projection(const f32 view[16], f32 proj[16], const f32 mn[3], const f32 mx[3]);
// The player's frame (FRONTEND §3.13 "The wings' standing fighters", 2026-12-10): bake_frame_projection fits the whole posed box,
// so an arm or a weapon jutting out (Toon Link's conducting stick, a raised sword, Falco's raised arms) put the fighter off centre
// and smaller. In a player's box the bake's square is placed again at draw time (an affine of the square: exact for the still and
// the live model alike, no re-bake): the body's axis (bake_body_axis) on the frame's middle, the feet (the silhouette's bottom) on
// BAKE_PLAYER_FEET, and the height from the feet to the head's top (the head rect's; else the silhouette's) BAKE_PLAYER_HEIGHT of
// the frame, the width left free (the fighters may spill sideways); then the spec's player_zoom (about the feet) and player_offset.
// out: the square's place in the frame (both normalized, y down): frame point = (out[0] + out[2] u, out[1] + out[2] v).
// body: the silhouette's box, head: the head rect (all 0: none), feet_x: the feet's middle (< 0: none); s may be NULL.
#define BAKE_PLAYER_FEET 0.7375F    // the feet's line in the frame (bake_frame_projection's box's bottom: 0.5 + (FILL_H / 2 - RISE) / 2)
#define BAKE_PLAYER_HEIGHT 0.58F    // the feet to the head's top, in frames (a standing fighter about its size under the box fit)
#define BAKE_PLAYER_HEAD_DROP 0.2F  // the head rect's top this far under the silhouette's top at most (of its height): else the silhouette's
#define BAKE_PLAYER_KMIN 0.6F       // the automatic scale's bounds (against a bad head rect)
#define BAKE_PLAYER_KMAX 1.45F
void bake_player_frame(const f32 body[4], const f32 head[4], f32 feet_x, const BakeSpec *s, f32 out[3]);
// The body's axis for it (normalized x in the bake): the mean of the head rect's middle and the feet's middle. The hips (what a
// figure stands on) are not in the bake, and lie between the two for a standing, leaning or crouched pose; neither moves with an arm
// or a weapon held out, and the mean halves what either errs by (a tail or a sword's tip at the floor, a turned head). One of them
// alone without the other; the silhouette's middle without both.
f32 bake_body_axis(const f32 body[4], const f32 head[4], f32 feet_x);
// The feet's middle of a bake (normalized x; < 0 none): the coverage's mean x over the silhouette's lowest BAKE_FEET_BAND of its
// height, the body's pixels only when the bake has its bone layer (an object or an effect at the floor left out).
#define BAKE_FEET_BAND 0.1F
f32 bakeport_feet_x(const BakePortrait *b);
enum { BAKE_LIMIT_TOP, BAKE_LIMIT_LEFT, BAKE_LIMIT_RIGHT };
// The frame of a hexagon (its n vertices xy, its centre): the square about the centre holding every vertex (x0, y0,
// side). The hexagon is inside it whatever its turn or stretch.
void bake_frame_square(const f32 *v, s32 n, f32 cx, f32 cy, f32 out[3]);
// "motion@frame" -> motion and frame (no '@': frame 0).
void bake_pose_split(const char *s, char *motion, size_t n, f32 *frame);

// --- the cache ----------------------------------------------------------------------------------------------------------
// The bake's quality (the cache key folds it in): the layers' size and the supersampling. The select screen reads the
// defaults' bakes; another --res/--ss bakes beside them (experiments).
#define BAKE_RES_MAX 2304u       // a bake's side at most (a tall fighter's face: bake_res_for)
#define BAKE_CROP_PX 320.0F      // the source pixels a cell crop's height should have: the cell texture's 244, with some to spare
// The side a bake needs for its cell crop, `crop_h` of the frame tall, at the portrait size `base` (one of BAKE_SIZES): a multiple of
// base / 3 from base to 2 base (384 from 1152 to BAKE_RES_MAX at LARGE) holding BAKE_CROP_PX x base / BAKE_RES pixels, so a tall
// fighter's small face gets more pixels than a short fighter's big one and the portraits have alike detail at every size.
u32 bake_res_for(f32 crop_h, u32 base);
#define BAKE_RES 1152u   // (the frame is the hexagon's square: the fighter fills about 0.63 of it, as many pixels
#define BAKE_SS 2u       // as it had at 768 filling 0.94; 2 x 2 samples keep the capture at 2304 square)
// The portrait sizes the player picks from (SETTINGS > FOLDERS > STORAGE, LocalSettings.portrait_size; FRONTEND "Storage"): the
// bake's side before bake_res_for raises it. The size is in the bake's key (bakeport_key's res), so a new size is a new bake, and
// sm_cache_put_sole removes the old size's copy of an item as its new one lands. LARGE is BAKE_RES (the bakes before the setting).
// The disk ratios are the measured bakes' (a portrait's bytes against LARGE's, 2026-12-26): the storage page's estimates.
#define BAKE_SIZES 2
extern const u32 kBakeSizes[BAKE_SIZES];            // 1152, 768
extern const char *const kBakeSizeNames[BAKE_SIZES];  // "LARGE", "MEDIUM"
extern const f32 kBakeSizeDisk[BAKE_SIZES];          // 1, 0.55
// Its index in kBakeSizes, -1 for another side (an experiment's --res).
s32 bake_size_index(u32 res);
// The size this process bakes and looks bakes up at (default BAKE_RES): the app sets it from the settings, portraitbake from --res.
// `moving`: a size change is under way (the old size's bakes still stand in where the new one isn't made yet: bakeport_res_alt).
// Every consumer (app/bakedart.c's keys, app/gameprep.c's checks and its portraitbake arguments) reads it from here, so they agree.
void bakeport_set_res(u32 res, bool moving);
u32 bakeport_res(void);
bool bakeport_res_moving(void);
// The sizes a stand-in may be at while one is moving (the offered sizes but bakeport_res, LARGE first): up to BAKE_SIZES - 1 into
// out; 0 while none is moving.
s32 bakeport_res_alt(u32 out[BAKE_SIZES]);
// The key of (game, kind, costume) baked with `spec` at res x ss; false when the game isn't open (no source identity).
// The item names the costume ("<kind>/<costume>"); the source folds in the game
// image, the pose (bake_spec_hash), the label taxonomy, the quality, and the key's version BAKEPORT_VERSION
// (bumped whenever the bake or the renderer's capture changes what a bake holds).
// The game image's identity in the import cache (0: not open): a game's derived data keys on it.
u64 bakeport_game_source(s32 game);
bool bakeport_key(s32 game, s32 kind, s32 costume, const BakeSpec *spec, u32 res, u32 ss, char *item, size_t n,
                  SmCacheKey *k);
// The same from the game image's identity `src` (bakeport_game_source; a test's made-up one).
bool bakeport_key_source(u64 src, s32 game, s32 kind, s32 costume, const BakeSpec *spec, u32 res, u32 ss, char *item, size_t n,
                         SmCacheKey *k);
// The same bake with a theme's props on the fighter (suits, sunglasses: a themed variant of the portrait): its own namespace in
// the import cache ("bakeport_v", item "<variant>/<kind>/<costume>": the plain bakes are never touched) keyed also by `vhash`, what
// the props are made of (suitdraw_variant_hash: the props asked for, the suits' sets and per-game files, the anchors). Made by hand
// with `portraitbake --theme-props DIR`; the select screen shows the plain portraits only (its themed grid was removed on 2026-12-23). `variant`: a
// theme's name, "" none (then this is bakeport_key).
bool bakeport_variant_key(s32 game, s32 kind, s32 costume, const BakeSpec *spec, u32 res, u32 ss, const char *variant, u64 vhash, char *item, size_t n,
                          SmCacheKey *k);

// --- the relative-scale bakes (a test: the train_rel theme, portraitbake --relative) ---------------------------------------
// Every fighter of every game rendered through ONE camera: the same field of view, the same distance and the same ground
// row, only moved along x onto each fighter, so every bake has the same pixels per world unit (the engine's canonical
// match units: each game's own model scale in its matches, times its GameModule.unit_scale) and the fighters keep their
// true sizes against each other. Posed in the in-game wait (the idle) at frame 0 (Melee: its action Wait1, its "wait"
// being the select screen's), the spec's yaw. The frame is a
// BAKE_REL_RES square: the biggest fighter of the roster (portraitbake --relative measures every one) is BAKE_REL_FILL
// of its height, every fighter's feet (the model's origin, y 0) on the row BAKE_REL_GROUND of the way down. Their own
// namespace in the import cache ("bakeport_rel"): the select screen's bakes are untouched. The key is the pose's, not
// the shared camera's: portraitbake --relative re-renders them all when the roster's biggest fighter changes.
#define BAKE_REL_VERSION 2u      // the rel bakes' own (their namespace's) key version: 2, Melee in Wait1
#define BAKE_REL_RES 512u
#define BAKE_REL_SS 2u
#define BAKE_REL_FOV 30.0F       // degrees, vertical
#define BAKE_REL_GROUND 0.86F    // the ground's row (from the top, in frame heights; below it the feet nearer the camera)
#define BAKE_REL_FILL 0.74F      // the biggest fighter's height in frame heights (above: its parts nearer the camera)
// The rel bake's pose of a spec: its wait at frame 0, the spec's yaw, no face, no pose studio camera, the rel field of view.
BakeSpec bake_spec_rel(const BakeSpec *s);
bool bakeport_rel_key(s32 game, s32 kind, s32 costume, const BakeSpec *spec, char *item, size_t n, SmCacheKey *k);

// --- framing -------------------------------------------------------------------------------------------------------
// The cell's crop (normalized x0, y0, x1, y1; 45:43 in pixels) under the spec's anchor (and its head mark), zoom and
// offset, and the globals' crop_zoom and crop_offset: zoom x crop_zoom, offset + crop_offset. Only b's w, h, head,
// head_method and body are read (the pose studio calls it on those alone).
void bakeport_cell_rect(const BakePortrait *b, const BakeSpec *spec, f32 out[4]);

// --- the composite (the runtime's arithmetic; app/bakedart.c is its shader) --------------------------------------------
// Lights in the portrait's eye space (x right, y up, z toward the viewer), linear RGB.
typedef struct BakeLight {
    f32 key_dir[3], key_col[3];    // the key light: direction toward it, colour x intensity
    f32 fill_dir[3], fill_col[3];  // the fill
    f32 sky[3], ground[3];         // the ambient, by the normal's up-ness
    f32 rim_dir[2], rim_col[3];    // the rim: from behind, its screen direction; colour
    f32 rim_power;
    f32 wrap;                      // diffuse wrap (0 Lambert; softer as it grows)
    f32 ao;                        // how much the occlusion darkens (0..1)
    f32 spec;                      // the highlight layer's weight
    f32 outline;                   // the outline's darkness (0 none), at depth and silhouette edges
    f32 exposure;
    f32 sat;                       // the grade's saturation about the luminance (1 none)
    f32 knee;                      // the tone: linear to the knee, then a shoulder to white on the brightest channel
                                   // (hue and saturation kept); 0: the prototype's per-channel shoulder
    f32 contrast;                  // presets with a knee: the luminance's contrast about mid grey (0.18 linear), as a
                                   // power before the shoulder, hue and saturation kept (1, or 0: none)
    f32 sss;                       // the skin's scattering (BAKE_RF_SKIN regions): red wraps further round the
                                   // terminator than green and blue, the ambient's occlusion softer (0 none)
    f32 bounce;                    // the ambient tinted by the surface's own colour (its chroma about its luminance, x
                                   // 1 + bounce): light bounced inside the figure, coloured shadows (0 none)
    f32 skin;                      // the skin's colour (BAKE_RF_SKIN regions): green and blue absorbed at the same
                                   // luminance (kBakeSkinAbsorb), warmer and more saturated (0 none)
    f32 fill2_dir[3], fill2_col[3];  // a second fill (diffuse, the wrap's; black: none). The look's [bake] fill2 sets it:
                                     // by default low and in front (a bounce card under the camera), or from behind as a kicker
    f32 face;                      // the face's softening (BAKE_RF_SKIN regions, 0 none, 1 full): the occlusion's weight held
                                   // at 1 and halved (kBakeFaceAo), the light compressed toward the rig's half-lit level
                                   // (kBakeFaceSquash): lighter shadows and calmer highlights on the face; only near the
                                   // bake's head (bakeport_face_box), so a skin-labelled body (Bowser's scales) keeps its light
} BakeLight;
// The presets (--portrait-light): PORTRAIT is the default everywhere (settings css.portrait_light), the prototype's
// four stay for experiments. Indices are stored in the settings: new ones go at the end.
// GAME: each fighter lit the way its game's match lights it on its reference stage, with the game look (meshlook.h;
// app/bakedart.c's game-lit composite, the app's default: BAKE_LIGHT_APP_DEFAULT); on the CPU (bakeport_composite, the
// tools) it falls back to PORTRAIT, the studio rig.
enum { BAKE_LIGHT_STUDIO, BAKE_LIGHT_WARM, BAKE_LIGHT_RIM, BAKE_LIGHT_FLAT, BAKE_LIGHT_PORTRAIT, BAKE_LIGHT_GAME, BAKE_LIGHT_COUNT };
#define BAKE_LIGHT_APP_DEFAULT BAKE_LIGHT_PORTRAIT   // (2026-10-03: the user's choice, back from game-lit)
#define BAKE_LIGHT_DEFAULT BAKE_LIGHT_PORTRAIT
extern const char *const kBakeLightNames[BAKE_LIGHT_COUNT];
void bakeport_light_preset(BakeLight *l, s32 preset);
// The game's grade on a preset with a knee (its saturation and exposure against the official renders); the
// prototype's presets are left as they are.
void bakeport_light_game(BakeLight *l, s32 game);
// Its table (SSB64, Melee, Brawl, Smash 4, Ultimate): the look's [grade] defaults (app/css/look.h).
extern const f32 kBakeGameSat[5], kBakeGameExp[5];
extern const f32 kBakeSssWrap[3], kBakeSkinAbsorb[3];   // the skin's scattering: the wrap per channel at sss 1 (app/bakedart.c's shader too)
#define kBakeFaceAo 0.5F        // BakeLight.face 1: the occlusion's weight on skin x (1 - this), at most 1 first (app/bakedart.c's shader too)
#define kBakeFaceSquash 0.5F    // BakeLight.face 1: the light on skin as mid x (light / mid)^(1 - this), mid the rig's half-lit level
#define kBakeFaceGrow 0.25F     // BakeLight.face's reach: the head rect grown by this x its size each way (bakeport_face_box)
#define kBakeFaceFeather 0.35F  // ... then faded out over this x its size
void bakeport_face_box(const BakePortrait *b, f32 out[5]);   // the face's reach in pixels: x0, y0, x1, y1, the fade
#define BAKE_FILL2_DIR -0.10F, -0.55F, 0.83F   // the second fill's default direction: low, a little left, in front
// The grade and the tone on a linear colour (in place): the composite's last step before sRGB.
void bakeport_tone(const BakeLight *l, f32 c[3]);
// out: w * h * 4, straight sRGB. xf: SK_XF floats per region (0..nreg) from sk_transforms, NULL: the costume as it is.
void bakeport_composite(const BakePortrait *b, const BakeLight *l, const f32 *xf, u8 *out);
// The outline's strength at a pixel (0..1): the silhouette's edge or a step in depth toward the back.
f32 bakeport_edge(const BakePortrait *b, s32 x, s32 y);
// The theme's rules as this portrait's region transforms (xf: (nreg + 1) * SK_XF). Returns the regions changed.
u32 bakeport_transforms(const BakePortrait *b, const SkRule *rules, s32 nrules, f32 *xf);
