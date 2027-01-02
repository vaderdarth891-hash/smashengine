// ui_art.c — see ui_art.h.
#include "ui_art.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "brawl_advinfo.h"
#include "brawl_infotag.h"
#include "brawl_game.h"
#include "brawl_model.h"
#include "gen/ssb64_render_data.h"
#include "melee_game.h"
#include "melee_model.h"
#undef ATTR   // melee_game.h's and ssb64's attribute macros share a name; unused here
#include "challenger_art.h"
#include "rm_cache.h"
#include "rm_png.h"
#include "sevent.h"
#include "ssb64_model.h"
#include "ssb64_rom.h"
#include "uidl.h"
#include "ult_fighter.h"
#include "ult_game.h"
#include "ult_model.h"
#ifdef SM_HAVE_SM4SH
#include "sm4sh_fighter.h"
#include "sm4sh_fighters.h"
#include "sm4sh_game.h"
#include "sm4sh_model.h"
#endif

// A UI image id as the art it names: which importer, the piece's name in the key and the loader's
// two arguments.
typedef enum ArtKind {
    ART_BRAWL_RENDER, ART_BRAWL_STOCK, ART_BRAWL_FACE, ART_BRAWL_CELL, ART_MELEE_RENDER, ART_MELEE_STOCK,
    ART_MELEE_CELL, ART_SSB64_PORTRAIT, ART_SSB64_CSS_BG,
    ART_SSB64_PROFILE,            // a: part * 12 + fighter (UI_IMG_SSB64_PROFILE)
    ART_SM4SH_ICON, ART_SM4SH_PORTRAIT, ART_SM4SH_RENDER, ART_SM4SH_STOCK,   // SM4SH_ART_* order
    ART_ULT_ICON, ART_ULT_PORTRAIT, ART_ULT_STOCK, ART_ULT_RENDER,
    ART_STAGE, ART_STAGE_THUMB,   // a: ManifestGame, b: the session's stage id (-1 Random)
    ART_COUNTDOWN,                // a: ManifestGame, b: the game's piece (UI_IMG_COUNTDOWN)
    ART_SSB64_HUD,                // a: the piece (UI_IMG_SSB64_HUD, SSB64_HUD_*)
    ART_BRAWL_ZAKO,               // a: 0 the bar, 1 the panel, 2 its flash; b: the enemy kind (UI_IMG_BRAWL_ZAKO_*)
    ART_EVENT,                    // a: the special event (SEVENT_*), b: its band (UI_IMG_EVENT)
    ART_MELEE_TAG,                // a: the frame, b: the part (UI_IMG_MELEE_TAG)
    ART_SERIES,                   // a: ManifestGame, b: the fighter kind (UI_IMG_SERIES)
    ART_BRAWL_BOSS,               // a: -1 the bar (b its piece), else the boss kind (b the hit's frame) (UI_IMG_BRAWL_BOSS_*)
} ArtKind;
typedef struct Art { ArtKind kind; s32 a, b; } Art;
static const char *const kPieceName[] = { "render", "stock", "face", "cell", "render", "stock", "cell", "portrait", "css_bg", "profile7",
                                          "icon", "portrait", "render", "stock", "chara_0", "chara_1", "chara_2", "chara_3",
                                          "stage", "stage_thumb", "countdown", "hud", "zako", "event", "tag", "series", "boss" };

// The stage art's own revision, in its key's last part (the games' art versions stay as they are): bump it
// when what the builder or the fitting returns changes. 1: Brawl's tiles from their previews.
#define STAGE_ART_REV 1u
// The countdown sign's pieces' own revision (the same way): bump it when what a game's piece loader returns changes.
#define COUNTDOWN_ART_REV 1u
// SSB64's HUD pieces' own revision (the same way).
#define SSB64_HUD_ART_REV 2u
// The Subspace enemy panel's pieces' (brawl_advinfo.h), the same way.
#define ZAKO_ART_REV 1u
// The Subspace bosses' gauge's (the same way).
#define BOSS_ART_REV 6u
// Melee's player tags' (the same way).
#define MELEE_TAG_ART_REV 1u
// The special events' silhouettes' (the same way): bump it when the pose or the size changes.
#define EVENT_ART_REV 1u
#define EVENT_ART_W 256
// The series emblems' (the same way): bump it when a game's mark loader or the whitening changes.
#define SERIES_ART_REV 4u
static UiArtStageBuild s_stage_build;
void ui_art_set_stage_builder(UiArtStageBuild build) { s_stage_build = build; }

// ManifestGame order (manifest.h): the cache's game names.
enum { STAGE_GAMES = 5, STAGE_GAME_SSB64 = 0 };
static const char *const kStageGame[STAGE_GAMES] = { "ssb64", "melee", "brawl", "sm4sh", "ultimate" };

static bool art_of(u32 id, bool have_ssb64, Art *art)
{
    if (id >= UI_IMG_STAGE(0, 0) && id < UI_IMG_STAGE_THUMB(STAGE_GAMES, 0) && (id < UI_IMG_STAGE(STAGE_GAMES, 0) || id >= UI_IMG_STAGE_THUMB(0, 0))) {
        bool thumb = id >= UI_IMG_STAGE_THUMB(0, 0);
        u32 k = id - (thumb ? UI_IMG_STAGE_THUMB(0, 0) : UI_IMG_STAGE(0, 0));
        s32 game = (s32)(k >> 8), gk = (s32)(k & 0xFFu);
        if (!s_stage_build || (game == STAGE_GAME_SSB64 && !have_ssb64)) return false;
        *art = (Art){ thumb ? ART_STAGE_THUMB : ART_STAGE, game, gk == (s32)UI_IMG_STAGE_RANDOM ? -1 : gk };
        return true;
    }
    if (id >= UI_IMG_COUNTDOWN(0, 0) && id < UI_IMG_COUNTDOWN(STAGE_GAMES, 0)) {
        s32 game = (s32)((id - UI_IMG_COUNTDOWN(0, 0)) >> 8), piece = (s32)(id & 0xFFu);
        if (game != STAGE_GAME_SSB64 || !have_ssb64 || piece >= SSB64_CD_COUNT) return false;   // (SSB64's: the others draw models)
        *art = (Art){ ART_COUNTDOWN, game, piece };
        return true;
    }
    if (id >= UI_IMG_SSB64_HUD(0) && id < UI_IMG_SSB64_HUD(0) + SSB64_HUD_PIECES) {
        if (!have_ssb64) return false;
        *art = (Art){ ART_SSB64_HUD, (s32)(id - UI_IMG_SSB64_HUD(0)), 0 };
        return true;
    }
    if (id >= UI_IMG_SSB64_PROFILE(0, 0) && id < UI_IMG_SSB64_PROFILE(5, 0)) {
        if (!have_ssb64) return false;
        *art = (Art){ ART_SSB64_PROFILE, (s32)(id - UI_IMG_SSB64_PROFILE(0, 0)), 0 };
        return true;
    }
    if (id >= UI_IMG_SERIES(0, 0) && id < UI_IMG_SERIES(STAGE_GAMES, 0)) {
        const u32 k = id - UI_IMG_SERIES(0, 0);
        *art = (Art){ ART_SERIES, (s32)(k / 0x200u), (s32)(k % 0x200u) };
        return art->a != STAGE_GAME_SSB64 || have_ssb64;
    }
    if (id >= UI_IMG_MELEE_TAG(0, 0) && id <= UI_IMG_MELEE_TAG(31, 1)) {
        *art = (Art){ ART_MELEE_TAG, (s32)((id - UI_IMG_MELEE_TAG(0, 0)) >> 1), (s32)(id & 1u) };
        return true;
    }
    if (id >= UI_IMG_EVENT(1, 0) && id < UI_IMG_EVENT(SEVENT_COUNT, 0)) {
        const u32 k = id - UI_IMG_EVENT(0, 0);
        *art = (Art){ ART_EVENT, (s32)(k / 16), (s32)(k % 16) };
        return art->b <= UI_EVENT_BANDS;
    }
    if (id >= UI_IMG_BRAWL_BOSS_BAR(0) && id <= UI_IMG_BRAWL_BOSS_BAR(2)) {
        *art = (Art){ ART_BRAWL_BOSS, -1, (s32)(id - UI_IMG_BRAWL_BOSS_BAR(0)) };
        return true;
    }
    if (id >= UI_IMG_BRAWL_BOSS_PANEL(0, 0) && id <= UI_IMG_BRAWL_BOSS_PANEL(0x3F, 0xF)) {
        const u32 k = id - UI_IMG_BRAWL_BOSS_PANEL(0, 0);
        *art = (Art){ ART_BRAWL_BOSS, (s32)(k / 16), (s32)(k % 16) };
        return art->b <= BRAWL_BOSS_DEFEAT_LOOK;
    }
    if (id == UI_IMG_BRAWL_ZAKO_BAR || (id >= UI_IMG_BRAWL_ZAKO_PANEL(0) && id <= UI_IMG_BRAWL_ZAKO_LIT(0xFF))) {
        *art = (Art){ ART_BRAWL_ZAKO, id == UI_IMG_BRAWL_ZAKO_BAR ? 0 : id < UI_IMG_BRAWL_ZAKO_LIT(0) ? 1 : 2, (s32)(id & 0xFFu) };
        return true;
    }
    if (id >= UI_IMG_BRAWL_RENDER(0, 0) && id < UI_IMG_BRAWL_STOCK(0, 0)) {
        u32 k = id - UI_IMG_BRAWL_RENDER(0, 0);
        *art = (Art){ ART_BRAWL_RENDER, (s32)(k / 16), (s32)(k % 16) };
    } else if (id >= UI_IMG_BRAWL_STOCK(0, 0) && id < UI_IMG_BRAWL_FACE(0, 0)) {
        u32 k = id - UI_IMG_BRAWL_STOCK(0, 0);
        *art = (Art){ ART_BRAWL_STOCK, (s32)(k / 16), (s32)(k % 16) };
    } else if (id >= UI_IMG_BRAWL_FACE(0, 0) && id < UI_IMG_BRAWL_FACE(64, 0)) {
        u32 k = id - UI_IMG_BRAWL_FACE(0, 0);
        *art = (Art){ ART_BRAWL_FACE, (s32)(k / 16), (s32)(k % 16) };
    } else if (id >= UI_IMG_BRAWL_PORTRAIT(0) && id < UI_IMG_BRAWL_PORTRAIT(64)) {
        *art = (Art){ ART_BRAWL_CELL, (s32)(id - UI_IMG_BRAWL_PORTRAIT(0)), 0 };
    } else if (id >= UI_IMG_MELEE_RENDER(0, 0) && id < UI_IMG_MELEE_STOCK(0, 0)) {
        u32 k = id - UI_IMG_MELEE_RENDER(0, 0);
        *art = (Art){ ART_MELEE_RENDER, (s32)(k / 8), (s32)(k % 8) };
    } else if (id >= UI_IMG_MELEE_STOCK(0, 0) && id < UI_IMG_MELEE_STOCK(64, 0)) {
        u32 k = id - UI_IMG_MELEE_STOCK(0, 0);
        *art = (Art){ ART_MELEE_STOCK, (s32)(k / 8), (s32)(k % 8) };
    } else if (id >= UI_IMG_MELEE_PORTRAIT(0) && id < UI_IMG_MELEE_PORTRAIT(64)) {
        *art = (Art){ ART_MELEE_CELL, (s32)(id - UI_IMG_MELEE_PORTRAIT(0)), 0 };
    } else if (id >= UI_IMG_ULT_ICON(0, 0) && id < UI_IMG_ULT_RENDER(0, 0) + 0x800u) {
        // Ultimate's by fighter_param kind index and costume, 0x800 ids a kind of art
        u32 k = (id - UI_IMG_ULT_ICON(0, 0)) % 0x800u;
        *art = (Art){ (ArtKind)(ART_ULT_ICON + (id - UI_IMG_ULT_ICON(0, 0)) / 0x800u), (s32)(k / 8), (s32)(k % 8) };
#ifdef SM_HAVE_SM4SH
    } else if (id >= UI_IMG_SM4SH_ICON(0, 0) && id < UI_IMG_SM4SH_STOCK(128, 0)) {
        u32 k = id - UI_IMG_SM4SH_ICON(0, 0);
        *art = (Art){ (ArtKind)(ART_SM4SH_ICON + k / 0x800u), (s32)((k % 0x800u) / 16u), (s32)(k % 16u) };
#endif
    } else if (!have_ssb64) {
        return false;
    } else if (id >= UI_IMG_PORTRAIT(0) && id < UI_IMG_PORTRAIT(12)) {
        *art = (Art){ ART_SSB64_PORTRAIT, (s32)(id - UI_IMG_PORTRAIT(0)), 0 };
    } else if (id == UI_IMG_CSS_BG) {
        *art = (Art){ ART_SSB64_CSS_BG, 0, 0 };
    } else {
        return false;
    }
    return true;
}

// --- fitting (the stage select's art) -----------------------------------------------------------------

static f32 s_lin[256];   // sRGB byte -> linear
static u8 s_srgb[4096];  // linear (12 bits) -> sRGB byte

static void fit_tables(void)
{
    if (s_srgb[4095]) return;   // (two threads filling it at once write the same values)
    for (int i = 0; i < 256; i++) {
        f32 c = (f32)i / 255.0F;
        s_lin[i] = c <= 0.04045F ? c / 12.92F : powf((c + 0.055F) / 1.055F, 2.4F);
    }
    for (int i = 0; i < 4096; i++) {
        f32 l = (f32)i / 4095.0F;
        f32 c = l <= 0.0031308F ? l * 12.92F : 1.055F * powf(l, 1.0F / 2.4F) - 0.055F;
        s_srgb[i] = (u8)(c * 255.0F + 0.5F);
    }
}

bool ui_art_fit(RmImage *im, u32 max_w, u32 max_h)
{
    if (!im->rgba || !im->w || !im->h || (im->w <= max_w && im->h <= max_h)) return true;
    f32 s = (f32)max_w / (f32)im->w;
    if ((f32)max_h / (f32)im->h < s) s = (f32)max_h / (f32)im->h;
    u32 ow = (u32)((f32)im->w * s + 0.5F), oh = (u32)((f32)im->h * s + 0.5F);
    if (ow < 1) ow = 1;
    if (oh < 1) oh = 1;
    fit_tables();
    // a separable area average of premultiplied linear colour: rows into tmp, then columns
    const u32 iw = im->w, ih = im->h;
    f32 *tmp = malloc(sizeof *tmp * 4 * (size_t)ow * ih);
    u8 *out = malloc((size_t)ow * oh * 4);
    if (!tmp || !out) {
        free(tmp), free(out);
        return false;
    }
    const f32 sx = (f32)iw / (f32)ow, sy = (f32)ih / (f32)oh;
    for (u32 y = 0; y < ih; y++) {
        const u8 *row = im->rgba + (size_t)y * iw * 4;
        for (u32 x = 0; x < ow; x++) {
            f32 x0 = (f32)x * sx, x1 = x0 + sx, acc[4] = { 0, 0, 0, 0 };
            for (u32 i = (u32)x0; i < iw && (f32)i < x1; i++) {
                f32 w = ((f32)(i + 1) < x1 ? (f32)(i + 1) : x1) - ((f32)i > x0 ? (f32)i : x0);
                const u8 *p = row + (size_t)i * 4;
                f32 a = (f32)p[3] / 255.0F * w;
                acc[0] += s_lin[p[0]] * a, acc[1] += s_lin[p[1]] * a, acc[2] += s_lin[p[2]] * a, acc[3] += a;
            }
            memcpy(tmp + ((size_t)y * ow + x) * 4, acc, sizeof acc);
        }
    }
    for (u32 x = 0; x < ow; x++)
        for (u32 y = 0; y < oh; y++) {
            f32 y0 = (f32)y * sy, y1 = y0 + sy, acc[4] = { 0, 0, 0, 0 };
            for (u32 j = (u32)y0; j < ih && (f32)j < y1; j++) {
                f32 w = ((f32)(j + 1) < y1 ? (f32)(j + 1) : y1) - ((f32)j > y0 ? (f32)j : y0);
                const f32 *p = tmp + ((size_t)j * ow + x) * 4;
                for (int c = 0; c < 4; c++) acc[c] += p[c] * w;
            }
            u8 *q = out + ((size_t)y * ow + x) * 4;
            f32 a = acc[3] / (sx * sy);
            q[3] = (u8)(a > 1.0F ? 255 : a * 255.0F + 0.5F);
            for (int c = 0; c < 3; c++) {
                f32 l = acc[3] > 0.0F ? acc[c] / acc[3] : 0.0F;   // straight again
                s32 k = (s32)(l * 4095.0F + 0.5F);
                q[c] = s_srgb[k < 0 ? 0 : k > 4095 ? 4095 : k];
            }
        }
    free(tmp);
    free(im->rgba);
    im->rgba = out;
    im->w = (u16)ow, im->h = (u16)oh;
    return true;
}

// The close-up's picture (the game's preview, else its icon) or the list's thumbnail (the icon, else the
// preview), fitted.
static bool stage_build(const Art *a, RmImage *im)
{
    s32 first = a->kind == ART_STAGE ? STAGE_ART_PREVIEW : STAGE_ART_ICON;
    bool ok = s_stage_build(a->a, a->b, first, im);
    if (!ok) {
        rm_image_free(im);
        memset(im, 0, sizeof *im);
        ok = s_stage_build(a->a, a->b, first == STAGE_ART_PREVIEW ? STAGE_ART_ICON : STAGE_ART_PREVIEW, im);
    }
    if (!ok || !im->rgba || !im->w || !im->h) {
        rm_image_free(im);
        memset(im, 0, sizeof *im);
        return false;
    }
    return a->kind == ART_STAGE ? ui_art_fit(im, 1024, 512) : ui_art_fit(im, 256, 128);
}

// One piece from its game's data (the disc or ROM must be open).
// A special event's silhouette (UI_IMG_EVENT): its mask as white with the coverage in alpha, or one band of it.
static bool event_image(s32 event, s32 band, RmImage *im)
{
    RmImage m;
    if (event != SEVENT_TABUU || !challenger_silhouette(&kChallengerTabuuTile, EVENT_ART_W, EVENT_ART_W, &m)) return false;
    const u32 y0 = band ? (u32)(band - 1) * EVENT_ART_W / UI_EVENT_BANDS : 0, y1 = band ? (u32)band * EVENT_ART_W / UI_EVENT_BANDS : EVENT_ART_W;
    for (u32 i = 0; i < EVENT_ART_W * EVENT_ART_W; i++) memset(m.rgba + i * 4, 255, 3);
    memmove(m.rgba, m.rgba + (size_t)y0 * EVENT_ART_W * 4, (size_t)(y1 - y0) * EVENT_ART_W * 4);
    m.h = (u16)(y1 - y0);
    *im = m;
    return true;
}

// A series mark as a white shape, its coverage in alpha. The games store theirs as white on clear (SSB64's lit white, Ultimate's),
// one intensity channel that is its own alpha (Melee's I4, Brawl's), or red on opaque black (Smash 4's mark_30): the coverage is the
// smaller of the alpha and the brightest channel, which is each of those, scaled so the mark's solid parts are opaque. Fitted to at
// most 512.
static bool series_image(s32 game, s32 kind, RmImage *im)
{
    bool ok = false;
    switch (game) {
    case STAGE_GAME_SSB64: ok = ssb64_emblem_load(kind, im); break;
    case 1: ok = melee_emblem_load(kind, im); break;
    case 2: {
        const s32 id = brawl_menu_id(kind);
        ok = id >= 0 && brawl_info_mark_image(brawl_menu_series(id), im);
        break;
    }
    case 3: {
#ifdef SM_HAVE_SM4SH
        Sm4shFs *fs = sm4sh_loader_fs();
        const Sm4shKinds *k = fs ? sm4sh_fs_kinds(fs) : NULL;
        ok = k && kind >= 0 && kind < k->n && sm4sh_series_mark_import(fs, k->names[kind], "mark_30", im);
#endif
        break;
    }
    case 4: {
        const UltGame *g = ult_loader();
        const char *name = g ? ult_game_kind_name(g, (u32)kind) : NULL;
        ok = name && ult_series_mark_load(ult_ui_name(name), 1, im);
        break;
    }
    default: break;
    }
    if (!ok || !im->rgba || !im->w || !im->h) {
        rm_image_free(im);
        memset(im, 0, sizeof *im);
        return false;
    }
    const char *dump = getenv("SM_SERIES_DUMP");   // (dev: each mark as the game gives it, then as kept, into that folder)
    char path[1024];
    if (dump) snprintf(path, sizeof path, "%s/%s_%d_game.png", dump, kStageGame[game], (int)kind), rm_write_png(path, im->rgba, im->w, im->h);
    u32 top = 0;
    for (u32 i = 0; i < (u32)im->w * im->h; i++) {
        u8 *p = im->rgba + 4 * (size_t)i;
        const u8 l = p[0] > p[1] ? (p[0] > p[2] ? p[0] : p[2]) : (p[1] > p[2] ? p[1] : p[2]);
        p[3] = p[3] < l ? p[3] : l;
        p[0] = p[1] = p[2] = 255;
        top = p[3] > top ? p[3] : top;
    }
    for (u32 i = 0; top && top < 255 && i < (u32)im->w * im->h; i++)   // (a mark stored translucent, SSB64's: its solid parts solid)
        im->rgba[4 * (size_t)i + 3] = (u8)(((u32)im->rgba[4 * (size_t)i + 3] * 255u + top / 2u) / top);
    const bool ok2 = ui_art_fit(im, 512, 512);
    if (dump) snprintf(path, sizeof path, "%s/%s_%d.png", dump, kStageGame[game], (int)kind), rm_write_png(path, im->rgba, im->w, im->h);
    return ok2;
}

// DATA > CHARACTERS, composed as the game lays it out on its 320x240 screen (ref: src/mn/mndata/mncharacters.c).
static void profile_put(RmImage *cv, u32 file, u32 off, u32 rgb, int x, int y)
{
    const u8 prim[4] = { (u8)(rgb >> 16), (u8)(rgb >> 8), (u8)rgb, 255 };
    RmImage t;
    memset(&t, 0, sizeof t);
    if (ssb64_sprite_load_lit(file, off, prim, NULL, &t))
        for (int j = 0; j < t.h && y + j < cv->h; j++)
            for (int i = 0; i < t.w && x + i < cv->w; i++) {
                const u8 *p = &t.rgba[((size_t)j * t.w + (size_t)i) * 4];
                u8 *q = &cv->rgba[((size_t)(y + j) * cv->w + (size_t)(x + i)) * 4];
                const u32 sa = p[3], da = q[3] * (255u - sa) / 255u, oa = sa + da;
                if (!oa) continue;
                for (int c = 0; c < 3; c++) q[c] = (u8)((p[c] * sa + q[c] * da) / oa);
                q[3] = (u8)oa;
            }
    free(t.rgba);
}

// part 0: the fighter's page; parts 1..3: its Up, neutral and Down special's input and name
static bool profile_page(int part, int f, RmImage *im)
{
    static const u32 kName[12] = { 0x2F98, 0x33A0, 0x4290, 0x4910, 0x4F78, 0x5398, 0x58F8, 0x6828, 0x6E48, 0x7628, 0x82E0, 0x8828 };
    static const u32 kStory[12] = { 0xACA8, 0xD128, 0xF5A8, 0x11A28, 0x13EA8, 0x16328, 0x187A8, 0x1AC28, 0x1D0A8, 0x1F528, 0x219A8, 0x23E28 };
    static const u32 kWorks[12] = { 0x25AB8, 0x26518, 0x26F78, 0x279D8, 0x28438, 0x28E98, 0x298F8, 0x2A358, 0x2ADB8, 0x2B818, 0x2C278, 0x2CCD8 };
    static const u8 kNameAt[12][2] = { { 33, 50 }, { 46, 51 }, { 24, 51 }, { 24, 51 }, { 38, 50 }, { 44, 49 }, { 32, 49 }, { 24, 48 }, { 34, 49 }, { 23, 50 }, { 34, 49 }, { 42, 52 } };
    static const u32 kInput[3] = { 0x2CDA8, 0x2CE78, 0x2CF48 };
    static const u32 kMove[3][12] = {
        { 0x2D088, 0x2D1C8, 0x2D308, 0x2D448, 0x2D088, 0x2D588, 0x2D6C8, 0x2D808, 0x2D948, 0x2DA88, 0x2DBC8, 0x2DD08 },
        { 0x2DE48, 0x2DF88, 0x2E0C8, 0x2E208, 0x2DE48, 0x2E348, 0x2E488, 0x2E5C8, 0x2E740, 0x2E888, 0x2E9C8, 0x2EB08 },
        { 0x2EC48, 0x2ED88, 0x2EEC8, 0x2F008, 0x2F148, 0x2F288, 0x2F3C8, 0x2F508, 0x2F648, 0x2F788, 0x2F8C8, 0x2FA08 } };
    im->rgba = calloc(320u * 240u, 4);
    if (!im->rgba) return false;
    im->w = 320, im->h = 240;
    if (part == 4) {   // one column of the name tag's outline, for the page to stretch out to the left
        RmImage t;
        memset(&t, 0, sizeof t);
        const bool tag_tall = f == 7 || f == 10;
        const u8 brown[4] = { 0x7D, 0x45, 0x07, 255 };
        if (ssb64_sprite_load_lit(0x10u, tag_tall ? 0x28F0 : 0x1230, brown, NULL, &t) && t.w > 12)
            for (int j = 0, y = tag_tall ? 44 : 45; j < t.h && y + j < 240; j++)
                for (int i = 0; i < 320; i++) memcpy(&im->rgba[((size_t)(y + j) * 320u + (size_t)i) * 4], &t.rgba[((size_t)j * t.w + 12u) * 4], 4);
        free(t.rgba);
        return true;
    }
    if (part > 0) {
        profile_put(im, 0x10u, kInput[part - 1], 0xE37D0C, 24, 199);
        profile_put(im, 0x10u, kMove[part - 1][f], 0xE37D0C, 24, 210);
        return true;
    }
    const bool tall = f == 7 || f == 10;                    // Captain Falcon, Jigglypuff
    profile_put(im, 0x20u, 0xB40, 0x5F5846, 23, 17);        // DATA
    profile_put(im, 0x10u, 0x630, 0xF2C70D, 157, 23);       // Characters
    profile_put(im, 0x20u, 0xBE0, 0xE37D0C, 257, 40);       // arrows
    profile_put(im, 0x20u, 0xC80, 0xE37D0C, 275, 40);
    profile_put(im, 0x10u, 0x30888, 0x000000, 126, 54);     // the bio's backing, the bio
    profile_put(im, 0x10u, tall ? 0x28F0 : 0x1230, 0x7D4507, 10, tall ? 44 : 45);
    profile_put(im, 0x10u, kName[f], 0x7D4507, kNameAt[f][0], kNameAt[f][1]);
    profile_put(im, 0x10u, kStory[f], 0xFFFFFF, 126, 54);
    profile_put(im, 0x10u, 0x25058, 0xCFCFAE, 116, 173);    // the Works panel, the list
    profile_put(im, 0x10u, kWorks[f], 0xBCBFFF, 139, 180);
    RmImage line;   // the outline's left tip, from the same column the page stretches, so the two join without a step
    memset(&line, 0, sizeof line);
    if (profile_page(4, f, &line))
        for (int y = 0; y < 240; y++)
            if (line.rgba[(size_t)y * 320u * 4 + 3])
                for (int x = 10; x < 22; x++) memcpy(&im->rgba[((size_t)y * 320u + (size_t)x) * 4], &line.rgba[(size_t)y * 320u * 4], 4);
    free(line.rgba);
    return true;
}

static bool art_build(void *user, RmImage *im)
{
    const Art *a = user;
    switch (a->kind) {
    case ART_STAGE: case ART_STAGE_THUMB: return stage_build(a, im);
    case ART_COUNTDOWN: return a->a == STAGE_GAME_SSB64 && ssb64_countdown_piece_load(a->b, im);
    case ART_SSB64_HUD: return ssb64_hud_piece_load(a->a, im);
    case ART_EVENT: return event_image(a->a, a->b, im);
    case ART_MELEE_TAG: return melee_tag_load(a->a, a->b, im, NULL);
    case ART_SERIES: return series_image(a->a, a->b, im);
    case ART_BRAWL_ZAKO: return a->a == 0 ? brawl_zako_bar_image(im) : brawl_zako_panel_image(a->b, a->a == 2, im);
    case ART_BRAWL_BOSS: return a->a < 0 ? brawl_boss_bar_image(a->b, im) : brawl_boss_panel_image(a->a, a->b, im);
    case ART_BRAWL_RENDER: return brawl_portrait_load(a->a, a->b, im);
    case ART_BRAWL_STOCK: return brawl_stock_icon_load(a->a, a->b, im);
    case ART_BRAWL_FACE: return brawl_hud_face_load(a->a, a->b, im);
    case ART_BRAWL_CELL: return brawl_css_icon_load(a->a, im);
    case ART_MELEE_RENDER: return melee_portrait_load(a->a, a->b, im);
    case ART_MELEE_STOCK: return melee_stock_icon_load(a->a, a->b, im);
    case ART_MELEE_CELL: return melee_css_icon_load(a->a, im);
    case ART_SSB64_PORTRAIT: return ssb64_portrait_load(a->a, im);
    // ref: mnPlayersVSMakeWallpaper: llMNSelectCommonStoneBackgroundSprite (file 21), wrapped
    case ART_SSB64_CSS_BG: return ssb64_sprite_load(llMNSelectCommonFileID, llMNSelectCommonStoneBackgroundSprite, im);
    case ART_SSB64_PROFILE: return a->a >= 0 && a->a < 60 && profile_page(a->a / 12, a->a % 12, im);
    case ART_ULT_ICON: case ART_ULT_PORTRAIT: case ART_ULT_STOCK: case ART_ULT_RENDER: {
        // (the game's data must be open: ult_open)
        static const s32 kChara[] = { ULT_ART_CSS_ICON, ULT_ART_CSS_RENDER, ULT_ART_STOCK, ULT_ART_RENDER };
        const UltGame *g = ult_loader();
        const char *name = g ? ult_game_kind_name(g, (u32)a->a) : NULL;
        char err[256];
        return name && ult_art_load(ult_ui_name(name), kChara[a->kind - ART_ULT_ICON], a->b, im, err, sizeof err);
    }
    case ART_SM4SH_ICON: case ART_SM4SH_PORTRAIT: case ART_SM4SH_RENDER: case ART_SM4SH_STOCK: {
#ifdef SM_HAVE_SM4SH
        // the kind through the image's kind table (1.1.7's for the .wua)
        Sm4shFs *fs = sm4sh_loader_fs();
        const Sm4shKinds *k = fs ? sm4sh_fs_kinds(fs) : NULL;
        if (!k || a->a < 0 || a->a >= k->n) return false;
        return sm4sh_art_import(fs, (u32)(a->kind - ART_SM4SH_ICON), k->names[a->a], a->b, im);
#else
        return false;
#endif
    }
    }
    return false;
}

bool ui_art_known(u32 id, bool have_ssb64)
{
    Art a;
    return art_of(id, have_ssb64, &a);
}

// Brawl's pieces take ~4.5 ms each to import (each one expands its menu archive again), a cached
// one a fraction of a millisecond; SSB64's and Melee's go the same way.

bool ui_art_load(u32 id, bool have_ssb64, RmImage *out, bool *hit)
{
    memset(out, 0, sizeof *out);
    if (hit) *hit = false;
    Art a;
    if (!art_of(id, have_ssb64, &a)) return false;
    if (a.kind == ART_COUNTDOWN) {
        u64 source = ssb64_rom_source();
        if (!source) return art_build(&a, out);
        char item[64];
        snprintf(item, sizeof item, "%s/%d/%u", kPieceName[a.kind], (int)a.b, COUNTDOWN_ART_REV);
        SmCacheKey k = { kStageGame[a.a], "art", item, source, SSB64_ART_CACHE_VERSION };
        return rm_cache_image(&k, art_build, &a, out, hit);
    }
    if (a.kind == ART_SSB64_HUD) {
        u64 source = ssb64_rom_source();
        if (!source) return art_build(&a, out);
        char item[64];
        snprintf(item, sizeof item, "%s/%d/%u", kPieceName[a.kind], (int)a.a, SSB64_HUD_ART_REV);
        SmCacheKey k = { "ssb64", "art", item, source, SSB64_ART_CACHE_VERSION };
        return rm_cache_image(&k, art_build, &a, out, hit);
    }
    if (a.kind == ART_MELEE_TAG) {
        u64 source = melee_source();
        if (!source) return art_build(&a, out);
        char item[64];
        snprintf(item, sizeof item, "%s/%d/%d/%u", kPieceName[a.kind], (int)a.a, (int)a.b, MELEE_TAG_ART_REV);
        SmCacheKey k = { "melee", "art", item, source, MELEE_ART_CACHE_VERSION };
        return rm_cache_image(&k, art_build, &a, out, hit);
    }
    if (a.kind == ART_BRAWL_ZAKO || a.kind == ART_EVENT || a.kind == ART_BRAWL_BOSS) {
        u64 source = brawl_source();
        if (!source) return art_build(&a, out);
        char item[64];
        snprintf(item, sizeof item, "%s/%d/%d/%u", kPieceName[a.kind], (int)a.a, (int)a.b,
                 a.kind == ART_EVENT ? EVENT_ART_REV : a.kind == ART_BRAWL_BOSS ? BOSS_ART_REV : ZAKO_ART_REV);
        SmCacheKey k = { "brawl", "art", item, source, BRAWL_ART_CACHE_VERSION };
        return rm_cache_image(&k, art_build, &a, out, hit);
    }
    if (a.kind == ART_STAGE || a.kind == ART_STAGE_THUMB || a.kind == ART_SERIES) {
        // the stage's (the fighter's) game's art, keyed by its source like the rest
        s32 g = a.a;
        if (g < 0 || g >= STAGE_GAMES) return false;
        u64 source = 0;
        u32 version = 0;
        switch (g) {
        case 0: source = ssb64_rom_source(), version = SSB64_ART_CACHE_VERSION; break;
        case 1: source = melee_source(), version = MELEE_ART_CACHE_VERSION; break;
        case 2: source = brawl_source(), version = BRAWL_ART_CACHE_VERSION; break;
#ifdef SM_HAVE_SM4SH
        case 3: source = sm4sh_source(), version = SM4SH_ART_CACHE_VERSION; break;
#endif
        case 4: source = ult_source(), version = ULT_ART_CACHE_VERSION; break;
        default: break;
        }
        if (!source) return art_build(&a, out);
        char item[64];
        snprintf(item, sizeof item, "%s/%d/%u", kPieceName[a.kind], (int)a.b, a.kind == ART_SERIES ? SERIES_ART_REV : STAGE_ART_REV);
        SmCacheKey k = { kStageGame[g], "art", item, source, version };
        return rm_cache_image(&k, art_build, &a, out, hit);
    }
    const char *game;
    u64 source;
    u32 version;
    if (a.kind <= ART_BRAWL_CELL) game = "brawl", source = brawl_source(), version = BRAWL_ART_CACHE_VERSION;
    else if (a.kind <= ART_MELEE_CELL) game = "melee", source = melee_source(), version = MELEE_ART_CACHE_VERSION;
    else if (a.kind >= ART_ULT_ICON) game = "ultimate", source = ult_source(), version = ULT_ART_CACHE_VERSION;
#ifdef SM_HAVE_SM4SH
    else if (a.kind >= ART_SM4SH_ICON) game = "sm4sh", source = sm4sh_source(), version = SM4SH_ART_CACHE_VERSION;
#endif
    else game = "ssb64", source = ssb64_rom_source(), version = SSB64_ART_CACHE_VERSION;
    if (!source) return art_build(&a, out);
    char item[64];
    snprintf(item, sizeof item, "%s/%d/%d", kPieceName[a.kind], (int)a.a, (int)a.b);
    SmCacheKey k = { game, "art", item, source, version };
    return rm_cache_image(&k, art_build, &a, out, hit);
}
