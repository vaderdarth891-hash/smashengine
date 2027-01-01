// uidl.h — the UI draw list: flat, ordered, pointer-free (slosh DESIGN §7, FRONTEND §1.4).
//
// The synced surfaces (engine/frontend/ui) emit it inside the tick; the local overlay and the
// HUD emit their own outside it; ui_render.c rasterizes any of them. For a synced surface it is
// the UI's "pose": rebuilt every tick and every resim, never snapshotted.
//
// Space: abstract UI units, 320x180, origin top-left, +y down. The renderer fits that box to the
// window. Text is a position and a height, never measured: the stroke font advances exactly one
// glyph height per character (UI_TEXT_ADVANCE), so width is len*h without asking a renderer.
#pragma once
#include <string.h>

#include "sm_types.h"

#define UI_SPACE_W 320.0F
#define UI_SPACE_H 180.0F
#define UI_TEXT_MAX 48
#define UI_DL_MAX 8192   // the character select with every game: ~13 commands a cell, ~90 cells
#define UI_TEXT_ADVANCE 1.0F   // per unit of glyph height

typedef enum UiCmdKind {
    UI_CMD_RECT = 1,   // filled rect x,y,w,h
    UI_CMD_BORDER,     // rect outline x,y,w,h
    UI_CMD_LINE,       // segment (x,y) -> (w,h)
    UI_CMD_TEXT,       // x,y top-left, h glyph height
    UI_CMD_IMAGE,      // image `id` (UI_IMG_*) stretched over x,y,w,h, tinted by rgba; arg[0] UI_IMGF_*
    UI_CMD_MODEL,      // a 3D model scene element (UI_MODEL_*) in the rect x,y,w,h; id and arg per scene
    UI_CMD_PORTRAIT,   // a fighter's select-screen portrait over x,y,w,h (uidl_portrait)
    UI_CMD_QUAD,       // a filled rectangle about its centre x,y, size w,h, turned arg[0] degrees (float bits); uidl_quad
    UI_CMD_TRI,        // a filled triangle (x,y) (w,h) (arg[0],arg[1] float bits); uidl_tri
} UiCmdKind;

// Image ids: art the renderer resolves from its asset cache (engine/frontend/app/models.c). A
// missing image draws nothing, so a surface puts its own placeholder under it.
#define UI_IMG_PORTRAIT(kind) (0x100u + (u32)(kind))   // SSB64 character-select portrait, by nFTKind
#define UI_IMG_WALLPAPER(gkind) (0x200u + (u32)(gkind)) // SSB64 stage background, by ground kind
#define UI_IMG_CSS_BG 0x300u                             // SSB64 character-select stone wallpaper
// Melee art (FRONTEND §3.6: each game's own art), by FighterKind (kMeleeFighters index) and costume,
// resolved by the Melee art importer (melee_model.h; research/melee/claims.toml melee.art.*):
#define UI_IMG_MELEE_PORTRAIT(kind) (0x400u + (u32)(kind))   // character select cell icon (MnSlChr)
#define UI_IMG_MELEE_RENDER(kind, costume) (0x1000u + (u32)(kind) * 8u + (u32)(costume)) // selected-fighter render (MnSlChr)
#define UI_IMG_MELEE_STOCK(kind, costume) (0x1400u + (u32)(kind) * 8u + (u32)(costume))  // stock icon (IfAll)
// Brawl art (FRONTEND §3.6), by ftKind (the sim's BrawlChar.base.kind, < 64) and costume (< 16: the
// select screen's index, brawl_costume_file maps it to the file), resolved by the Brawl art importer
// (brawl_model.h; research/brawl/claims.toml brawl.art.*):
#define UI_IMG_BRAWL_PORTRAIT(kind) (0x480u + (u32)(kind))                                  // character select cell (MenSelchrChrFace)
#define UI_IMG_BRAWL_RENDER(kind, costume) (0x2000u + (u32)(kind) * 16u + (u32)(costume))  // selected-fighter render ("char bust")
#define UI_IMG_BRAWL_STOCK(kind, costume) (0x2400u + (u32)(kind) * 16u + (u32)(costume))   // stock icon (InfStc)
#define UI_IMG_BRAWL_FACE(kind, costume) (0x2800u + (u32)(kind) * 16u + (u32)(costume))    // in-match portrait (InfFace)
// Ultimate (ult_model.h ult_art_load, claims ult.art.*): by fighter_param kind index and costume 0..7.
#define UI_IMG_ULT_ICON(kind, costume) (0x3000u + (u32)(kind) * 8u + (u32)(costume))     // chara_0: select-screen cell
#define UI_IMG_ULT_PORTRAIT(kind, costume) (0x3800u + (u32)(kind) * 8u + (u32)(costume)) // chara_1: selected fighter
#define UI_IMG_ULT_STOCK(kind, costume) (0x4000u + (u32)(kind) * 8u + (u32)(costume))    // chara_2: stock icon
#define UI_IMG_ULT_RENDER(kind, costume) (0x4800u + (u32)(kind) * 8u + (u32)(costume))   // chara_3: full render
// Smash 4 art (FRONTEND §3.6), by fighter kind (the sim's Sm4shChar.base.kind: the 1.1.7 kind table,
// sm4sh_fighters.h, < 128) and costume (< 16), resolved by the Smash 4 art importer (sm4sh_model.h;
// research/sm4sh/claims.toml sm4sh.art.*):
#define UI_IMG_SM4SH_ICON(kind, costume) (0x10000u + (u32)(kind) * 16u + (u32)(costume))      // square face icon (chr_00)
#define UI_IMG_SM4SH_PORTRAIT(kind, costume) (0x10800u + (u32)(kind) * 16u + (u32)(costume))  // character select portrait (chr_11)
#define UI_IMG_SM4SH_RENDER(kind, costume) (0x11000u + (u32)(kind) * 16u + (u32)(costume))    // character render (chr_13)
#define UI_IMG_SM4SH_STOCK(kind, costume) (0x11800u + (u32)(kind) * 16u + (u32)(costume))     // stock icon (stock_90)
// The stage select's art (FRONTEND §3.12), every game's, by ManifestGame and the session's stage id
// (SessionStage.gkind; UI_IMG_STAGE_RANDOM: the game's Random tile), resolved through the import cache
// (ui_art.c ART_STAGE; each game's *_stage_select_art). The close-up's picture is at most 1024x512; the
// list's thumbnail is downscaled at import to at most 256x128, so a tile never samples a big texture.
#define UI_IMG_STAGE_RANDOM 0xFFu
#define UI_IMG_STAGE(game, gkind) (0x20000u + (u32)(game) * 0x100u + ((u32)(gkind) & 0xFFu))        // close-up
#define UI_IMG_STAGE_THUMB(game, gkind) (0x20800u + (u32)(game) * 0x100u + ((u32)(gkind) & 0xFFu))  // list tile
// The stage select's stage renders (FRONTEND §3.12 "Stage renders"): a picture of the stage's own model baked from the user's files into
// the import cache (tools/ui/stagebake.py; picks.h stage_render_path), by ManifestGame and SessionStage.gkind; never in the repo. The
// app reads the file off the main thread (models.c), fitted to at most 960x540; a stage without one never resolves (its tile keeps the
// thumbnail under it).
#define UI_IMG_STAGE_RENDER(game, gkind) (0x24000u + (u32)(game) * 0x100u + ((u32)(gkind) & 0xFFu))
// The match start's countdown sign (app/readygo.h), each game's own pieces by ManifestGame and the game's piece number
// (SSB64: SSB64_CD_*, ssb64_model.h), resolved through the import cache (ui_art.c ART_COUNTDOWN).
#define UI_IMG_COUNTDOWN(game, piece) (0x21000u + (u32)(game) * 0x100u + ((u32)(piece) & 0xFFu))
// SSB64's match HUD (app/hudgame_ssb64.c): the players' panels' pieces by number (SSB64_HUD_*, ssb64_model.h: the damage
// characters, the stock count's, each fighter's stock icon by costume and emblem by stage colour), resolved through the
// import cache (ui_art.c ART_SSB64_HUD).
#define UI_IMG_SSB64_HUD(piece) (0x22000u + ((u32)(piece) & 0x1FFFu))
// Melee's player tag over a fighter (app/hudgame_melee.c, melee_model.h melee_tag_load): IfAll's ScInfPnm label (part 0) or arrow
// (part 1) at its animation frame (< 32: the port's or the CPU's colour), lit and turned upright, through the import cache (ui_art.c).
#define UI_IMG_MELEE_TAG(frame, part) (0x25800u + ((u32)(frame) & 0x1Fu) * 2u + ((u32)(part) & 1u))
// The Subspace Emissary's enemy panel (app/hud_sse.c, brawl_advinfo.h), from Brawl's files through the import cache (ui_art.c):
// the bar's texture, and per enemy kind (< 256) the card in its frame and that shape in white (the hit's flash).
#define UI_IMG_BRAWL_ZAKO_BAR 0x21800u
#define UI_IMG_BRAWL_ZAKO_PANEL(kind) (0x21900u + ((u32)(kind) & 0xFFu))
#define UI_IMG_BRAWL_ZAKO_LIT(kind) (0x21A00u + ((u32)(kind) & 0xFFu))
// The Subspace bosses' gauge (app/hud_sse.c hud_sse_boss, brawl_advinfo.h), the same way: the bar's three pieces (its left end, its middle,
// its right end), and per boss kind (< 64) the icon in its frame at each frame of the hit's flash (0 at rest).
#define UI_IMG_BRAWL_BOSS_BAR(piece) (0x21810u + ((u32)(piece) & 3u))
#define UI_IMG_BRAWL_BOSS_PANEL(kind, frame) (0x21C00u + ((u32)(kind) & 0x3Fu) * 16u + ((u32)(frame) & 0xFu))
// A special event's silhouette (sevent.h; ui/eventtile.c's glitching tile), white with its coverage in alpha, square, from the user's own files
// through the import cache: band 0 whole, 1..UI_EVENT_BANDS its horizontal slices from the top.
#define UI_EVENT_BANDS 8
#define UI_IMG_EVENT(event, band) (0x21B00u + ((u32)(event) & 0xFu) * 16u + ((u32)(band) & 0xFu))
// A fighter's series emblem (the character select's player boxes, FRONTEND §3.13 "Series emblems"), by ManifestGame and the session's
// fighter kind (< 0x200) in that game: the game's own mark (SSB64 FTSprites.emblem, Melee IfAll DmgMrk, Brawl InfMark, Smash 4 mark_60,
// Ultimate series_1) as a white shape with its coverage in alpha (tint it), through the import cache (ui_art.c ART_SERIES).
extern int g_ssb64_data_move;   // the special that page's fighter is doing: 0 Up, 1 neutral, 2 Down (models.c)
// SSB64's DATA > CHARACTERS, each a 320x240 layer (ui_art.c profile_page): part 0 the page, 1..3 a special's input and name; fighter 0..11
#define UI_IMG_SSB64_PROFILE(part, fighter) (0x27000u + (u32)(part) * 12u + (u32)(fighter))
#define UI_IMG_SERIES(game, kind) (0x26000u + (u32)(game) * 0x200u + ((u32)(kind) & 0x1FFu))
// The app's own pictures from this machine's files, for a local surface (the Rhythm Game's song select: its tracks' covers, n the track;
// rhgame_ui.c), resolved by the app's source (models_set_pic_source; main.c rhg_pic). Never in a synced list another machine draws.
#define UI_IMG_APP_PIC(n) (0x27800u + ((u32)(n) & 0x7FFu))
// UI_IMGF_BACKDROP: when the image resolves, fill its rect with arg[1]'s colour first, hiding the
// placeholder the surface drew for a missing image. UI_IMGF_COVER: keep the image's aspect, cropping it
// (centred) to fill the rect, instead of stretching it. UI_IMGF_CONTAIN: keep the aspect, the whole image
// centred in the rect (the backdrop still fills all of it).
// UI_IMGF_GRADIENT: instead of the flat backdrop, a vertical gradient of the image's average colour (lighter at the top, darker
// at the bottom) once the image resolves (the renderer measures it: the character select's poster layout); arg[1]'s colour
// until then, and when the renderer can't.
enum { UI_IMGF_FLIP_X = 1, UI_IMGF_BACKDROP = 2, UI_IMGF_COVER = 4, UI_IMGF_CONTAIN = 8, UI_IMGF_GRADIENT = 16,
       UI_IMGF_FACE = 32 /* the Ultimate render's window follows its face (import/artfaces.h: the poster select) */,
       UI_IMGF_OVERFLOW = 64 /* the render's painted mask again, unclipped, over the neighbours (artfaces.h ArtMask); the id carries UI_IMG_OVERFLOW */ };
#define UI_IMG_OVERFLOW 0x40000000u   // or'd into an Ultimate render's id: that image with its mask applied (alpha only where painted)

// Portraits (UI_CMD_PORTRAIT): a fighter's select-screen portrait, one layer per costume of its game's
// portrait array (engine/frontend/import/portrait.h: Brawl, Smash 4 and Ultimate derive them from the
// full-body renders). id = game (ManifestGame) | kind << 8; arg[0] = layer (costume) | UI_PORTRAITF_* << 8
// | port << 16 (the hovering or locked player, when a flag says so); arg[1] = backdrop colour (filled
// under the portrait once it resolves, hiding the surface's placeholder); arg[2] = the cell's index;
// rgba = the player's colour for HOVER/LOCK. The renderer picks the look (the game's own cell art or
// the derived crop, and any effect) from local settings, animated by its own clock: the command only
// carries synced state, so the draw list stays a pure function of it. UI_PORTRAITF_THEME: the room theme's
// costume (FRONTEND §3.18 "The theme costume"): costume 0 recoloured to the theme's colour, approximated in 2D
// (the renderer's; costume 0 itself until it is ready).
enum { UI_PORTRAITF_HOVER = 1, UI_PORTRAITF_LOCK = 2, UI_PORTRAITF_DIM = 4, UI_PORTRAITF_THEME = 8 };

// Model scenes (UI_CMD_MODEL.id). The renderer poses and animates them render-side: the draw list
// only says what to show, so it stays a pure function of synced state (never a frame clock).
enum {
    UI_MODEL_CSS_FIGHTER = 1,     // arg[0]: kind | costume << 8 | port << 16 | UI_MODELF_* << 24
    // (2, 4, 6, 8, 10 were the games' results scenes, each fighter in its victory or defeat motion: the victory screen
    // shows kill frames since, UI_MODEL_KILL_FRAME)
    // Melee's (kind = FighterKind), same argument layout; the SSB64 scene above takes SSB64 kinds only.
    // The Melee character select shows its render (UI_IMG_MELEE_RENDER), as the game does, so its
    // model scene draws nothing.
    UI_MODEL_MELEE_CSS_FIGHTER = 3,
    // Brawl's (kind = ftKind, costume = the select screen's index), same argument layout as Melee's.
    // Its character select scene (like Smash 4's and Ultimate's) draws the live model on SSB64's
    // turntable once it has imported, first filling the rect with arg[1]'s colour (fading in over the
    // render, UI_IMG_BRAWL_RENDER, which is the placeholder until then; models.c css_scene).
    UI_MODEL_BRAWL_CSS_FIGHTER = 5,
    // Smash 4's (kind = the 1.1.7 kind table's index, costume < 16), the same argument layout as Melee's.
    // The select screen's scene is Brawl's (its placeholder the portrait, UI_IMG_SM4SH_PORTRAIT).
    UI_MODEL_SM4SH_CSS_FIGHTER = 7,
    // Ultimate's (kind = fighter_param_table index, costume < 8), the same layout: the select screen's scene is
    // Brawl's (its placeholder the selected fighter's portrait, UI_IMG_ULT_PORTRAIT).
    UI_MODEL_ULT_CSS_FIGHTER = 9,
    UI_MODEL_SEQ_FIGHTER = 11,
    // The victory screen's kill frame (killframe.h, results_generic.c): a match's recorded moment re-posed with just
    // the fighters, any mix of games, in studio lighting, the camera framed on the attacker and the victim. arg[0]: the
    // pose's World tick (killframe.h KfShot.tick; the match is the session's last); arg[1]: attacker | victim << 8 |
    // source (KF_SRC_*) << 16 | the frame's index << 24; arg[2]: ticks into the shot (its fade-in and push-in) | the
    // frames' count << 16 | the moment (KF_MOMENT_*) << 20 | UI_MODELF_THEME << 24 (the attacker's). The renderer finds the pose in the
    // session's store; without it, the hit's earlier moments (AFTER -> IMPACT -> BEFORE), then the match's final frame, then a plain pose
    // of the attacker (the winner).
    UI_MODEL_KILL_FRAME = 12,
    // The victory screen's fighter boxes (results_generic.c): one player's fighter, live in its own game (the winner's: its real fighter code, resactor.h; the others': posed by name on the bake's demo
    // motions, models.c results_scene), framed on the whole body, the fighter turning in front of the camera (the camera orbiting it).
    // arg[0]: kind (low 8 bits) | costume << 8 | port << 16 | UI_MODELF_THEME << 24 (as the select screens'); arg[1]: game (ManifestGame) |
    // role << 8 (UI_RESF_*: 0 stands in its wait, 1 applauds in its "lose") | taunt << 12 (RTAUNT_*: 0 none, 1 up, 2 side, 3 down) | the
    // results tick << 16 (low 16 bits: the loop's clock); arg[2]: the taunt's age in ticks (low 16 bits) | the turn about the fighter in
    // tenths of a degree << 16. Presentation only: all of it a function of the synced state and the tick.
    UI_MODEL_RESULT_FIGHTER = 13,
    UI_MODEL_SSB64_DATA = 18,   // SSB64's DATA > CHARACTERS fighter: arg[0] kind, arg[1] ticks since the page turned
    // The profile character select's fighter (ui/cssprofile.c, models.c profile_scene): one player's fighter, live in its own game
    // (any of the five, through the bake machinery the pose studio and the victory screen use), standing in its regular WAIT (idle)
    // loop, seen from the side and framed waist up. arg[0]: kind (low 8 bits) | costume << 8 | port << 16 | UI_MODELF_THEME << 24;
    // arg[1]: game (ManifestGame). The loop runs on the render clock: presentation only.
    UI_MODEL_PROFILE_FIGHTER = 14,
    // The victory screen's picture (paperfx.c, app/matchshot.h): a screenshot of the match as it was drawn at World tick arg[0] (a hit's
    // IMPACT or the decision), over the paper's picture: x, y its CENTRE, w, h its size, rgba the turn (low 16 bits: s16 tenths of a degree,
    // clockwise on screen) | the opacity << 24. The renderer draws its own kept frame of that tick, or nothing (the placeholder under it shows).
    UI_MODEL_MATCH_SHOT = 15,
    // The night victory screen's picture (results_generic.c, app/nightpic.h): the treated composite of the shot the screen shows, in the rect
    // x, y, w, h (4:3). arg[0]: the shot's pose World tick (KfShot.tick); arg[1]: the match (FsState.match_count); arg[2]: the moment
    // (KF_MOMENT_*) | source (KF_SRC_*) << 4 | attacker << 8 | victim << 16. The renderer draws its own built composite of that shot, or nothing
    // (the placeholder under it shows).
    UI_MODEL_NIGHT_PICTURE = 16,
    // The off-screen magnifier's bubble (app/magnify.h): arg[0] the player's port; the rect is the bubble's square. The renderer draws the
    // bubble the app built for that port this frame (its picture, background and ring), or nothing.
    UI_MODEL_MAGNIFY = 17,
};
enum { UI_RESF_WAIT = 0, UI_RESF_LOSE = 1 };
// UI_MODELF_THEME: the fighter wears the room theme's costume (costume 0 recoloured by the theme's [[costume]]
// rules, FRONTEND §3.18); without it the costume is drawn as it is.
// UI_MODELF_HANDOFF: a select-screen panel taking over from a baked still (models.h models_css_handoff): no backdrop,
// the still's camera and pose first. Presentation only.
// UI_MODELF_STILL: the shot is the SOURCE of a picture the screen draws itself (the victory screen's paper, results_generic.c; the
// bumper studio's stack will composite it): the renderer draws nothing for the command (today, no compositor yet).
enum { UI_MODELF_SELECTED = 1, UI_MODELF_THEME = 4, UI_MODELF_HANDOFF = 8, UI_MODELF_STILL = 16 };   // (2 was the removed results scenes' winner mark)

// Groups (UiCmd.grp): a surface tags its commands so the app can slide the screen in and out without touching what is synced. The
// draw list stays the same bytes for every peer; only the app's copy of it is moved. BACKDROP: the screen's own background (not
// drawn when the app's view is behind it); LEFT / RIGHT: come in from that edge; FADE: fades.
enum { UI_GRP_NONE = 0, UI_GRP_BACKDROP = 1, UI_GRP_LEFT = 2, UI_GRP_RIGHT = 3, UI_GRP_FADE = 4 };

typedef struct UiCmd {
    u32 kind;
    f32 x, y, w, h;
    u32 rgba;          // r | g<<8 | b<<16 | a<<24
    u32 id, arg[3];    // UI_CMD_IMAGE / UI_CMD_MODEL payload (zero otherwise)
    u32 grp;           // UI_GRP_*: how a local view may move it (the app's screen transitions); 0 plain
    char text[UI_TEXT_MAX];
} UiCmd;

typedef struct UiDrawList {
    s32 count;
    UiCmd cmd[UI_DL_MAX];
} UiDrawList;

static inline u32 ui_rgba(u8 r, u8 g, u8 b, u8 a) { return (u32)r | ((u32)g << 8) | ((u32)b << 16) | ((u32)a << 24); }

// Commands are memset before filling so padding never carries stale bytes and two lists built
// from the same state compare equal with memcmp (the resim test relies on it).
static inline UiCmd *uidl_push(UiDrawList *dl, u32 kind, f32 x, f32 y, f32 w, f32 h, u32 rgba)
{
    if (dl->count >= UI_DL_MAX) return NULL;
    UiCmd *c = &dl->cmd[dl->count++];
    memset(c, 0, sizeof *c);
    c->kind = kind;
    c->x = x; c->y = y; c->w = w; c->h = h;
    c->rgba = rgba;
    return c;
}
// Tag the commands pushed since index `from` (dl->count before them) with group `grp`.
static inline void uidl_group(UiDrawList *dl, s32 from, u32 grp)
{
    for (s32 i = from < 0 ? 0 : from; i < dl->count; i++) dl->cmd[i].grp = grp;
}
// Make the LINE / RECT / flat TRI commands pushed since index `from` one layer (`layer` != 0, unique among neighbours): the renderer
// rasterizes them as one anti-aliased shape (the union of the strokes, ui_render.c "layers"), so overlaps stay opaque when the colour
// is translucent. The colour should be the same for all of them (a run of different colours is split into layers).
static inline void uidl_layer(UiDrawList *dl, s32 from, u32 layer)
{
    for (s32 i = from < 0 ? 0 : from; i < dl->count; i++)
        if (dl->cmd[i].kind == UI_CMD_LINE || dl->cmd[i].kind == UI_CMD_RECT || dl->cmd[i].kind == UI_CMD_TRI) dl->cmd[i].id = layer;
}
static inline void uidl_rect(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 c) { uidl_push(dl, UI_CMD_RECT, x, y, w, h, c); }
static inline void uidl_border(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 c) { uidl_push(dl, UI_CMD_BORDER, x, y, w, h, c); }
static inline void uidl_line(UiDrawList *dl, f32 x0, f32 y0, f32 x1, f32 y1, u32 c) { uidl_push(dl, UI_CMD_LINE, x0, y0, x1, y1, c); }
// Line and border with their own stroke width (UI units; the plain ones use the renderer's default). The width rides in
// arg[0] as float bits.
static inline void uidl_stroke_w(UiCmd *c, f32 t) { if (c) memcpy(&c->arg[0], &t, sizeof t); }
static inline void uidl_line_w(UiDrawList *dl, f32 x0, f32 y0, f32 x1, f32 y1, u32 c, f32 t) { uidl_stroke_w(uidl_push(dl, UI_CMD_LINE, x0, y0, x1, y1, c), t); }
static inline void uidl_border_w(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 c, f32 t) { uidl_stroke_w(uidl_push(dl, UI_CMD_BORDER, x, y, w, h, c), t); }
static inline void uidl_text(UiDrawList *dl, f32 x, f32 y, f32 h, u32 c, const char *s)
{
    UiCmd *cmd = uidl_push(dl, UI_CMD_TEXT, x, y, 0.0F, h, c);
    if (!cmd) return;
    size_t n = strlen(s);
    if (n > UI_TEXT_MAX - 1)
        for (n = UI_TEXT_MAX - 1; n && ((u8)s[n] & 0xC0) == 0x80; n--) {}   // (a cut keeps whole UTF-8 code points)
    memcpy(cmd->text, s, n);
    cmd->w = (f32)n * h * UI_TEXT_ADVANCE;
}
static inline void uidl_image(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 id, u32 tint, u32 flags)
{
    UiCmd *c = uidl_push(dl, UI_CMD_IMAGE, x, y, w, h, tint);
    if (c) c->id = id, c->arg[0] = flags;
}
static inline void uidl_image_backdrop(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 id, u32 tint, u32 backdrop)
{
    UiCmd *c = uidl_push(dl, UI_CMD_IMAGE, x, y, w, h, tint);
    if (c) c->id = id, c->arg[0] = UI_IMGF_BACKDROP, c->arg[1] = backdrop;
}
// The same with more flags (UI_IMGF_*; UI_IMGF_BACKDROP is added).
static inline void uidl_image_backdrop_f(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 id, u32 tint, u32 backdrop, u32 flags)
{
    UiCmd *c = uidl_push(dl, UI_CMD_IMAGE, x, y, w, h, tint);
    if (c) c->id = id, c->arg[0] = flags | UI_IMGF_BACKDROP, c->arg[1] = backdrop;
}
// The character select's fighter scenes (UI_MODEL_*_CSS_FIGHTER): arg[0] = kind (low 8 bits) | costume << 8 |
// port << 16 | UI_MODELF_* << 24; a kind past 255 rides in arg[2]
// as UI_MODEL_KIND_EXT | kind.
#define UI_MODEL_KIND_EXT 0x80000000u
static inline void uidl_model(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 scene, u32 a0, u32 a1, u32 a2)
{
    UiCmd *c = uidl_push(dl, UI_CMD_MODEL, x, y, w, h, 0);
    if (c) c->id = scene, c->arg[0] = a0, c->arg[1] = a1, c->arg[2] = a2;
}
static inline void uidl_portrait(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, s32 game, s32 kind, s32 layer, u32 flags, s32 port,
                                 u32 player_rgba, u32 backdrop, s32 cell)
{
    UiCmd *c = uidl_push(dl, UI_CMD_PORTRAIT, x, y, w, h, player_rgba);
    if (!c) return;
    c->id = (u32)(u8)game | (u32)(u16)kind << 8;
    c->arg[0] = (u32)(u8)layer | (flags & 0xFFu) << 8 | (u32)(u8)port << 16;
    c->arg[1] = backdrop;
    c->arg[2] = (u32)cell;
}
// Text in a TrueType face (the app's local surfaces only, never a synced one): UI_CMD_TEXT with arg[0] = UI_FACE_*.
// The renderer draws it through the text hook (ui_render.h) when the app installed one, and in the stroke font
// otherwise. Its width is not len*h: measure with ui_text_w_face (ui_render.h); cmd->w stays the stroke width.
enum { UI_FACE_STROKE = 0, UI_FACE_BODY = 1, UI_FACE_TITLE = 2, UI_FACE_ORBITRON = 3, UI_FACE_NAME = 4, UI_FACE_SUB = 5, UI_FACE_TEXT = 6 };   // (SUB, TEXT: the shell's subheading and body roles, Rajdhani; NAME: the select screen's fighter names, Rajdhani Bold)
static inline void uidl_text_face(UiDrawList *dl, u32 face, f32 x, f32 y, f32 h, u32 c, const char *s)
{
    UiCmd *cmd = uidl_push(dl, UI_CMD_TEXT, x, y, 0.0F, h, c);
    if (!cmd) return;
    size_t n = strlen(s);
    if (n > UI_TEXT_MAX - 1)
        for (n = UI_TEXT_MAX - 1; n && ((u8)s[n] & 0xC0) == 0x80; n--) {}   // (a cut keeps whole UTF-8 code points)
    memcpy(cmd->text, s, n);
    cmd->w = (f32)n * h * UI_TEXT_ADVANCE;
    cmd->arg[0] = face;
}
// The same turned `deg` degrees (clockwise on screen; -90 reads upward) about (x, y), the top-left of its capitals (the app's
// text hook only: the stroke font fallback draws it level). arg[1] holds tenths of a degree.
static inline void uidl_text_face_rot(UiDrawList *dl, u32 face, f32 x, f32 y, f32 h, u32 c, const char *s, f32 deg)
{
    uidl_text_face(dl, face, x, y, h, c, s);
    if (dl->count > 0) dl->cmd[dl->count - 1].arg[1] = (u32)(s32)(deg * 10.0F);
}
// Rotated and gradient shapes (the victory screen's paper and its background; vertex colours, so any gradient is free).
// UI_CMD_QUAD: centre x,y, size w,h, turned `deg` degrees clockwise on screen about its centre (arg[0], float bits); rgba is its
// colour (its top edge's with UI_QUADF_GRAD), arg[1] the bottom edge's colour (GRAD) or, with UI_QUADF_FEATHER, the feather's
// width (float bits: the quad is then a SOLID core fading to nothing over that width outside it, a soft shadow); arg[2] flags.
enum { UI_QUADF_GRAD = 1, UI_QUADF_FEATHER = 2 };
static inline void uidl_quad(UiDrawList *dl, f32 cx, f32 cy, f32 w, f32 h, f32 deg, u32 top, u32 bottom)
{
    UiCmd *c = uidl_push(dl, UI_CMD_QUAD, cx, cy, w, h, top);
    if (!c) return;
    memcpy(&c->arg[0], &deg, sizeof deg);
    c->arg[1] = bottom, c->arg[2] = top == bottom ? 0u : UI_QUADF_GRAD;
}
static inline void uidl_quad_soft(UiDrawList *dl, f32 cx, f32 cy, f32 w, f32 h, f32 deg, f32 feather, u32 rgba)
{
    UiCmd *c = uidl_push(dl, UI_CMD_QUAD, cx, cy, w, h, rgba);
    if (!c) return;
    memcpy(&c->arg[0], &deg, sizeof deg);
    memcpy(&c->arg[1], &feather, sizeof feather);
    c->arg[2] = UI_QUADF_FEATHER;
}
// UI_CMD_TRI: its first vertex has colour rgba, the other two `edge` (0: rgba too): a fan of them is a radial gradient.
static inline void uidl_tri(UiDrawList *dl, f32 x0, f32 y0, f32 x1, f32 y1, f32 x2, f32 y2, u32 rgba, u32 edge)
{
    UiCmd *c = uidl_push(dl, UI_CMD_TRI, x0, y0, x1, y1, rgba);
    if (!c) return;
    memcpy(&c->arg[0], &x2, sizeof x2);
    memcpy(&c->arg[1], &y2, sizeof y2);
    c->arg[2] = edge;
}
// Stroke-font text turned `deg` degrees clockwise about its top-left (x, y) (the stroke font only: a face's own is
// uidl_text_face_rot). arg[0] stays 0 (the stroke font), arg[1] holds tenths of a degree, arg[2] = UI_TEXTF_ROT.
enum { UI_TEXTF_ROT = 1 };
static inline void uidl_text_rot(UiDrawList *dl, f32 x, f32 y, f32 h, u32 c, const char *s, f32 deg)
{
    uidl_text(dl, x, y, h, c, s);
    if (dl->count <= 0) return;
    UiCmd *k = &dl->cmd[dl->count - 1];
    k->arg[1] = (u32)(s32)(deg * 10.0F), k->arg[2] = UI_TEXTF_ROT;
}
// Width the stroke font will give a string: a contract of the font, not a measurement.
static inline f32 uidl_text_w(const char *s, f32 h) { return (f32)strlen(s) * h * UI_TEXT_ADVANCE; }
// An estimate for a face's text where no renderer is asked (presentation only): uidl_text_w by code point, not byte, a code point
// from U+2E80 on (the CJK blocks the app's text layer draws from its fallback font: kana, kanji, full-width forms) 1.4 capitals wide.
static inline f32 uidl_text_w_est(const char *s, f32 h)
{
    f32 w = 0.0F;
    for (const u8 *p = (const u8 *)s; *p; p++)
        if ((*p & 0xC0) != 0x80) w += *p < 0xE2 || (*p == 0xE2 && p[1] < 0xBA) ? 1.0F : 1.4F;
    return w * h * UI_TEXT_ADVANCE;
}
