// hudgame_ssb64.c — SSB64's players' damage panels (hudgame.h), drawn in 2D from the ROM's interface sprites
// (UI_IMG_SSB64_HUD, ssb64_hud_piece_load) the way src/if/ifcommon.c places and moves them:
//
//   - the panel stands at x = 55, 125, 195, 265 by PORT (dIFCommonPlayerDamagePositionOffsetsX: a two-player match of
//     ports 1 and 3 uses the first and third places, as the game does) and y = 210 of the N64's 320x240 screen
//     (ifCommonPlayerDamageSetDigitPositions); that screen is fitted into HudView's visible rectangle (its height, or its
//     width when the view is narrower than 4:3), centred, along the bottom;
//   - behind the digits the fighter's series emblem (FTSprites.emblem), centred 3 px right and 3 px up of the panel's
//     point, lit in the stage's emblem colour of the player (MPGroundData.emblem_colors[color]: the port's, a CPU's the
//     fifth), drawn from the match's start, and still after the player is out (ifCommonPlayerDamageProcDisplay draws the
//     gobj's first SObj before its show test);
//   - the damage, truncated and capped at 999, as the damage characters and "%" laid right to left about the panel's
//     point by dIFCommonPlayerDamageDigitWidths (ifCommonPlayerDamageUpdateDigits), shown from GO
//     (ifCommonPlayerDamageSetShowInterface, the countdown thread's timer 300); its colour the port's
//     (dIFCommonPlayerDamageDigitColors: P1 FFF0F0, P2 F0FFF0, P3 F0F0FF, P4 white) darkening linearly to (100, 20, 20)
//     at 300% (ifCommonPlayerDamageProcDisplay);
//   - a hit (the damage up by d): the characters grow to 1 + d / 300 about the point, flash flat white for that one
//     frame (color_id GMCOMMON_PLAYERS_MAX: the (0,0,0,PRIMITIVE, 0,0,0,TEXEL0) combiner), hold the size four frames
//     (pos_adjust_wait 4), then shrink 0.05 a frame back to 1; a drop in damage snaps the size back to 1;
//   - a KO (ftCommonDeadUpdateScore -> ifCommonPlayerDamageStartBreakAnim): the characters shown then break away one
//     by one, every 6 frames a random one of those still standing (frames 0, 6, 12, 18), each thrown with x speed in
//     [-1, 1) and y speed -10 under a gravity of 1 a frame, until the fighter comes back (ifCommonPlayerDamageStopBreakAnim
//     at the rebirth); after the last stock they fall for 180 frames (dead_stopupdate_wait), then the digits are gone;
//   - the stocks (ifCommonPlayerStockMultiProcDisplay): up to six stock icons (FTSprites.stock_sprite in the costume's
//     palette) 10 px apart from 24 px left of the point, 20 px above it; past six, one icon, the cross and the count in
//     the small digits (llIFCommonDigits); none once out.
// The reaction and the break are presentation: computed here from the World's percent and KO count against the last
// tick drawn (a tick going back, a rollback or a rewind, resets them: the panel simply redraws), never fed to the sim;
// the break's random picks are a hash of the port and its KO count, not the game's RNG.
//
// A fighter from another game (a cross-game match on an SSB64 stage): SSB64 has no emblem or stock sprite for it, so its
// own game's stock icon stands in for both (hud.c's stock_art: the emblem's place shows it large, tinted in the port's
// colour; the stocks small), and its digits and colours are the panel's like everyone's.
//
// The player tags over the fighters (ssb64_tag; ref: src/if/ifcommon.c ifCommonPlayerTagMakeInterface, ifCommonPlayerTagProcDisplay):
//   - the "1P".."4P" sprite of a human's port, "CP" for a CPU (mnPlayersVSMakeBattleState: tag = port or GMCOMMON_PLAYERS_MAX), lit
//     in dIFCommonPlayerTagPrimColors[color] (P1 red, P2 blue, P3 yellow, P4 green, a CPU grey: color = port or 4), its arrow's tip at
//     the fighter's TopN joint (its position) raised by its FTAttributes.camera_zoom_base, centred on it: the sprite's bottom edge
//     at that point, through the match camera; its size the N64 screen's pixels fitted to the view as the panels are;
//   - shown only once the fighter's playertag_wait is down to 1 (HgTagWait): Wait, SquatWait and CliffWait set 120 on entry
//     (ftCommonWaitSetStatus, ftCommonSquatWaitSetStatus, ftCommonCliffWaitSetStatus), a hard launch (damage level 3, knockback
//     130 or more: FTCOMMON_DAMAGE_FIGHTER_PLAYERTAG_KNOCKBACK_MIN) 10, the revival, the star KO and the screen KO 1; any other
//     status clears it (ftMainSetStatus) but those changed with FTSTATUS_PRESERVE_PLAYERTAG (the jumps in the air, DamageFall,
//     WallDamage, DownBounce, RebirthStand and RebirthWait); or always while the camera's eye is more than 6000 away (a zoomed-out
//     camera: CObj eye.z > 6000.0F, read here as the view's depth at the fighter on an SSB64 stage); never during the entrance
//     (Entry: is_playertag_hide) or a KO but the star and screen ones, nor off the screen (gmCameraCheckTargetInBounds).
// Not drawn: the stock steal and stock snap effects, time mode's single stock icon, team colours (the sessions have no
// teams), the boss's "HP" count (no boss on an SSB64 stage).
#include "hudgame.h"

#include <math.h>
#include <SDL3/SDL_stdinc.h>
#include <stdlib.h>
#include <string.h>

#include "camera.h"
#include "debug_world.h"
#include "hud.h"
#include "ladder.h"
#include "manifest.h"
#include "models.h"
#include "sm_start.h"
#include "ssb64_game.h"
#include "ssb64_model.h"

enum {
    N64_PANEL_Y = 210,                // gIFCommonPlayerInterface.player_pos_y
    HOLD_FRAMES = 4,                  // pos_adjust_wait
    BREAK_PICKS = 4, BREAK_EVERY = 6, // a character breaks away every 6 frames, while break_anim_frame < 19
    DEAD_SHOW = 180,                  // dead_stopupdate_wait: the last stock's break, then the digits are gone
    MAX_STOCK_ICONS = 6,
};
static const s32 kPanelX[4] = { 55, 125, 195, 265 };   // dIFCommonPlayerDamagePositionOffsetsX
static const s32 kCharW[SSB64_HUD_DAMAGE_CHARS] = { 14, 9, 15, 14, 15, 13, 15, 14, 15, 15, 17, 20 };   // dIFCommonPlayerDamageDigitWidths
static const u8 kDigitRgb[4][3] = { { 0xFF, 0xF0, 0xF0 }, { 0xF0, 0xFF, 0xF0 }, { 0xF0, 0xF0, 0xFF }, { 0xFF, 0xFF, 0xFF } };

typedef struct PortHud {
    bool seen;
    u32 tick;             // the last tick drawn
    s32 damage;           // its damage then (sIFCommonPlayerDamageInterface.damage)
    u16 kos;              // its KO count then
    u32 hit_tick;         // the last rise in damage, and the size it gave (0: none)
    f32 hit_scale;
    bool breaking;        // the KO's break is running
    u32 break_tick;
    s32 break_damage;     // the characters it breaks (the damage shown at the KO)
    u16 break_seed;
} PortHud;

struct HgState {
    PortHud port[HG_MAX_PLAYERS];
    HgTagWait tag[HG_MAX_PLAYERS];   // the players' tag waits (ssb64_tag)
};

static HgState *ssb64_create(char *err, size_t errlen)
{
    (void)err, (void)errlen;
    return calloc(1, sizeof(HgState));   // (the art is the image cache's, loaded as it's first drawn)
}

static void ssb64_destroy(HgState *g) { free(g); }

// The damage's characters (ifCommonPlayerDamageGetPercentArrayID): the digits, then "%"; returns how many.
static s32 damage_chars(s32 damage, u8 *c)
{
    if (damage > 999) damage = 999;
    if (damage < 0) damage = 0;
    s32 n = 0;
    if (damage >= 100) c[n++] = (u8)(damage / 100);
    if (damage >= 10) c[n++] = (u8)(damage / 10 % 10);
    c[n++] = (u8)(damage % 10);
    c[n++] = 10;
    return n;
}

static u32 hash32(u32 x)
{
    x ^= x >> 16, x *= 0x7FEB352Du, x ^= x >> 15, x *= 0x846CA68Bu, x ^= x >> 16;
    return x;
}

// The fighter is back from its KO: SSB64's leaves its Dead* statuses (the rebirth); another game's fighter after
// SSB64's 45 dead frames.
static bool reborn(const HudPlayer *p, u32 since)
{
    if (p->game == SM_GAME_SSB64 && p->e) return !(p->e->sm.id >= SSB64_ST_DEADDOWN && p->e->sm.id <= SSB64_ST_DEADUPFALL);
    return since >= 45;
}

static void update_port(PortHud *h, const HudPlayer *p, const World *w, u32 t)
{
    const s32 damage = (s32)p->percent;
    const u16 kos = w->rules.kos[p->port];
    if (!h->seen || t < h->tick) {   // the first frame, or a rollback / rewind: start over from here
        memset(h, 0, sizeof *h);
        h->seen = true, h->tick = t, h->damage = damage, h->kos = kos;
        return;
    }
    if (t == h->tick) return;   // (drawn again on the same tick)
    if (kos != h->kos) {
        if (kos > h->kos) h->breaking = true, h->break_tick = t, h->break_damage = h->damage, h->break_seed = kos;
        h->kos = kos;
    }
    if (h->breaking && !p->out && reborn(p, t - h->break_tick)) {
        h->breaking = false;
        h->hit_tick = 0;
        h->damage = damage;
    }
    if (!h->breaking) {
        if (damage > h->damage) h->hit_tick = t, h->hit_scale = (f32)(damage - h->damage) / 300.0F + 1.0F;
        else if (damage < h->damage) h->hit_tick = 0;
        h->damage = damage;
    }
    h->tick = t;
}

// The size of the characters at `t` (ifCommonPlayerDamageUpdateDigits: held HOLD_FRAMES frames, then 0.05 a frame).
static f32 digit_scale(const PortHud *h, u32 t)
{
    if (!h->hit_tick || t < h->hit_tick) return 1.0F;
    const u32 since = t - h->hit_tick;
    if (since < HOLD_FRAMES) return h->hit_scale;
    f32 s = h->hit_scale;
    for (u32 i = HOLD_FRAMES; i <= since && s > 1.0F; i++) s -= 0.05F;   // (the game's own repeated f32 step)
    return s < 1.0F ? 1.0F : s;
}

// The screen the panels stand in: the N64's 320x240 fitted into the view, along its bottom.
typedef struct Scr { f32 x0, y0, s; } Scr;
static f32 sx(const Scr *c, f32 x) { return c->x0 + x * c->s; }
static f32 sy(const Scr *c, f32 y) { return c->y0 + y * c->s; }

// A piece with its top-left at N64 (x, y), `scale` times its size.
static void put(UiDrawList *dl, Models *m, const Scr *c, u32 id, f32 x, f32 y, f32 scale, u32 tint)
{
    u32 w = 0, h = 0;
    if (!models_image_size(m, id, &w, &h) || !w || !h) return;
    uidl_image(dl, sx(c, x), sy(c, y), (f32)w * scale * c->s, (f32)h * scale * c->s, id, tint, 0);
}

static bool size_of(Models *m, u32 id, f32 *w, f32 *h)
{
    u32 iw = 0, ih = 0;
    if (!models_image_size(m, id, &iw, &ih) || !iw || !ih) return false;
    *w = (f32)iw, *h = (f32)ih;
    return true;
}

// Another game's stock icon for a fighter SSB64 has no sprites for (0: none).
static u32 foreign_stock(const HudPlayer *p, s32 kind)
{
    const s32 costume = p->costume < 0 ? 0 : p->costume;
    switch (p->game - 1) {   // (GameId = ManifestGame + 1)
    case MGAME_MELEE: return UI_IMG_MELEE_STOCK((u32)kind, (u32)(costume & 7));
    case MGAME_BRAWL: return UI_IMG_BRAWL_STOCK((u32)kind, (u32)(costume & 15));
    case MGAME_SM4SH: return UI_IMG_SM4SH_STOCK((u32)kind, (u32)(costume & 15));
    case MGAME_ULTIMATE: return UI_IMG_ULT_STOCK((u32)kind, (u32)(costume & 7));
    default: return 0;
    }
}

static void draw_panel(const HgState *g, const HudPlayer *p, const World *w, u32 t, f32 px, const Scr *c, Models *m, UiDrawList *dl)
{
    const PortHud *h = &g->port[p->port];
    const f32 py = (f32)N64_PANEL_Y;
    // the body's own fighter (a hybrid's or a rotation's active one), else the slot's
    const CharData *cd = p->e ? entity_char(w, p->e) : NULL;
    const s32 kind = cd ? (s32)cd->kind : p->kind;
    const bool own = p->game == SM_GAME_SSB64 && kind >= 0 && kind < 12;
    const s32 costume = p->costume >= 0 && p->costume < 16 && p->slot_game == MGAME_SSB64 ? p->costume : 0;
    const u32 foreign = own ? 0 : foreign_stock(p, kind);

    // the emblem
    if (own && p->stage_kind >= 0 && p->stage_kind < 32) {
        const u32 id = UI_IMG_SSB64_HUD(SSB64_HUD_EMBLEM_ID(p->stage_kind, costume == 14 ? 14 : kind == 0 && costume == 15 ? 15 : kind, p->cpu ? 4 : p->port & 3));
        f32 ew, eh;
        if (size_of(m, id, &ew, &eh)) put(dl, m, c, id, (f32)(s32)(px - ew * 0.5F) + 3.0F, (f32)(s32)(py - eh * 0.5F) - 3.0F, 1.0F, 0xFFFFFFFFu);
    } else if (foreign) {
        const f32 sz = 22.0F;
        uidl_image(dl, sx(c, px + 3.0F - sz * 0.5F), sy(c, py - 3.0F - sz * 0.5F), sz * c->s, sz * c->s, foreign, (p->color & 0x00FFFFFFu) | 0xB0000000u, 0);
    }

    // the stocks
    if (!p->out && p->stocks > 0) {
        const u32 icon = own ? UI_IMG_SSB64_HUD(SSB64_HUD_STOCK_ID(kind, costume)) : foreign;
        f32 iw = 8.0F, ih = 10.0F;
        const bool sized = own ? size_of(m, icon, &iw, &ih) : icon != 0;
        const f32 iy = (py - (f32)(s32)(ih * 0.5F)) - 20.0F;
        if (sized && p->stocks <= MAX_STOCK_ICONS) {
            for (s32 k = 0; k < p->stocks; k++) {
                const f32 ix = px - 24.0F + (f32)(k * 10) - iw * 0.5F;
                if (own) put(dl, m, c, icon, ix, iy, 1.0F, 0xFFFFFFFFu);
                else uidl_image(dl, sx(c, ix), sy(c, iy), iw * c->s, iw * c->s, icon, 0xFFFFFFFFu, 0);
            }
        } else if (sized) {
            const f32 tx = px + 4.0F;   // dIFCommonPlayerStocksDigitOffsetsX
            if (own) put(dl, m, c, icon, tx - 22.0F - iw * 0.5F, iy, 1.0F, 0xFFFFFFFFu);
            else uidl_image(dl, sx(c, tx - 22.0F - iw * 0.5F), sy(c, iy), iw * c->s, iw * c->s, icon, 0xFFFFFFFFu, 0);
            f32 cw, ch;
            const u32 cross = UI_IMG_SSB64_HUD(SSB64_HUD_STOCK_DIGIT + 10);
            if (size_of(m, cross, &cw, &ch)) put(dl, m, c, cross, tx - 10.5F - cw * 0.5F, py - 20.0F - ch * 0.5F, 1.0F, 0xFFFFFFFFu);
            char buf[8];
            s32 n = 0, v = p->stocks > 99 ? 99 : p->stocks;
            if (v >= 10) buf[n++] = (char)(v / 10);
            buf[n++] = (char)(v % 10);
            for (s32 i = 0; i < n; i++) {
                const u32 d = UI_IMG_SSB64_HUD(SSB64_HUD_STOCK_DIGIT + buf[i]);
                f32 dw, dh;
                if (size_of(m, d, &dw, &dh)) put(dl, m, c, d, tx + (f32)(i * 8) - dw * 0.5F, py - 20.0F - dh * 0.5F, 1.0F, 0xFFFFFFFFu);
            }
        }
    }

    // the damage, from GO
    const SmCountdown *cd64 = sm_countdown(SM_GAME_SSB64);
    u32 go_call = 0;
    for (u32 i = 0; i < cd64->ncalls && i < SM_COUNTDOWN_CALLS; i++)
        if (cd64->call[i] == SM_CALL_GO) go_call = cd64->call_tick[i];
    if (w->go_tick && t < go_call) return;
    if (p->out && (!h->breaking || t - h->break_tick >= DEAD_SHOW)) return;
    u8 ch[4];
    const s32 nc = damage_chars(h->breaking ? h->break_damage : h->damage, ch);
    const bool flash = !h->breaking && h->hit_tick && t == h->hit_tick;
    const f32 scale = h->breaking ? 1.0F : digit_scale(h, t);
    u32 tint = 0xFFFFFFFFu;
    if (!flash) {
        f32 k = 1.0F - (f32)h->damage / 300.0F;
        if (k < 0.0F) k = 0.0F;
        const u8 *b = kDigitRgb[p->port & 3];
        tint = ui_rgba((u8)((s32)((f32)(b[0] - 0x64) * k) + 0x64), (u8)((s32)((f32)(b[1] - 0x14) * k) + 0x14),
                       (u8)((s32)((f32)(b[2] - 0x14) * k) + 0x14), 255);
    }
    // the characters' centres, right to left
    f32 cxs[4], cys[4];
    f32 total = 0.0F;
    for (s32 i = 0; i < nc; i++) total += (f32)kCharW[ch[i]];
    f32 x = px + total * scale * 0.5F;
    for (s32 i = nc - 1; i >= 0; i--) {
        const f32 off = (f32)kCharW[ch[i]] * scale;
        cxs[i] = x - off * 0.5F, cys[i] = py;
        x -= off;
    }
    if (h->breaking) {   // ifCommonPlayerDamageUpdateAnim, frame by frame from the KO
        const u32 frames = t - h->break_tick + 1u;
        bool moving[4] = { false };
        u32 start[4] = { 0 };
        for (u32 f = 0; f < BREAK_PICKS * BREAK_EVERY && f < frames; f += BREAK_EVERY) {
            const s32 left = nc - (s32)(f / BREAK_EVERY);
            if (left <= 0) break;
            s32 r = (s32)(hash32(((u32)p->port << 24) ^ ((u32)h->break_seed << 8) ^ f) % (u32)left), j = 0, i = 0;
            for (; i < nc; i++)
                if (!moving[i] && j++ == r) break;
            if (i < nc) moving[i] = true, start[i] = f;
        }
        for (s32 i = 0; i < nc; i++) {
            if (!moving[i]) continue;
            const f32 vx = (f32)(hash32(((u32)p->port << 24) ^ ((u32)h->break_seed << 8) ^ 0x80u ^ (u32)i) & 0xFFFFu) / 32768.0F - 1.0F;
            const f32 n = (f32)(frames - start[i]);   // its steps so far: vel.y += 1, then pos += vel
            cxs[i] += vx * n;
            cys[i] += -10.0F * n + n * (n + 1.0F) * 0.5F;
        }
    }
    const bool snap = scale == 1.0F && !h->breaking;
    for (s32 i = 0; i < nc; i++) {
        const u32 id = UI_IMG_SSB64_HUD((flash ? SSB64_HUD_DAMAGE_FLASH : SSB64_HUD_DAMAGE) + ch[i]);
        f32 dw, dh;
        if (!size_of(m, id, &dw, &dh)) continue;
        f32 x0 = cxs[i] - dw * 0.5F * scale, y0 = cys[i] - dh * 0.5F * scale;
        if (snap) x0 = (f32)(s32)x0, y0 = (f32)(s32)y0;
        if (y0 > 240.0F) continue;
        put(dl, m, c, id, x0, y0, scale, tint);
    }
}

int ladder_yoshi_icon[LADDER_YOSHIS], ladder_yoshi_count;
int ladder_icon_kind = 6;

static bool ssb64_hud(HgState *g, const World *w, const HudPlayer *p, s32 np, u32 t, const struct HudView *v, Models *m, UiDrawList *dl)
{
    if (!m) return false;
    // the damage characters known first (none yet: the placeholder this frame, not half a panel)
    for (s32 i = 0; i < SSB64_HUD_DAMAGE_CHARS - 1; i++) {
        f32 cw, ch;
        if (!size_of(m, UI_IMG_SSB64_HUD(SSB64_HUD_DAMAGE + i), &cw, &ch)) return false;
    }
    const f32 vw = v->ui_x1 - v->ui_x0, vh = v->ui_y1 - v->ui_y0;
    const f32 s = vw * 240.0F < vh * 320.0F ? vw / 320.0F : vh / 240.0F;
    const Scr c = { (v->ui_x0 + v->ui_x1) * 0.5F - 160.0F * s, v->ui_y1 - 240.0F * s, s };
    for (s32 i = 0; i < np; i++) {
        if (p[i].port < 0 || p[i].port >= HG_MAX_PLAYERS) continue;
        update_port(&g->port[p[i].port], &p[i], w, t);
        // (a mixed row: the four slots' places, lerped to the row's: hudgame.h)
        f32 slots[4];
        for (s32 k = 0; k < 4; k++) slots[k] = (f32)kPanelX[k];
        f32 px = (f32)kPanelX[p[i].port & 3];
        if (p[i].mpos >= 0.0F) px = hg_slot_lerp(slots, p[i].mpos) + hg_row_shift(p[i].mpos, (f32)(kPanelX[1] - kPanelX[0]) * s / vw) * vw / s;
        const s32 from = dl->count;
        draw_panel(g, &p[i], w, t, px, &c, m, dl);
        hudgame_note_dl(p[i].port, dl, from);   // (noted and faded under the fighters)
    }
    // 1P GAME's Yoshi Team: an icon for each one left, two rows at the screen's top left (10, then 8), as the original
    const f32 left = (v->ui_x0 - c.x0) / s, top = (v->ui_y0 - c.y0) / s;
    for (int i = 0; i < ladder_yoshi_count; i++)
        put(dl, m, &c, UI_IMG_SSB64_HUD(SSB64_HUD_STOCK_ID(ladder_yoshi_icon[i] >> 8, ladder_yoshi_icon[i] & 15)),
            left + 10.0F + (f32)(i % 10) * 10.5F, top + 10.0F + (f32)(i / 10) * 11.0F, 1.0F, 0xFFFFFFFFu);
    return true;
}

// --- the player tags --------------------------------------------------------------------------------------------------------

// What entering status `id` does to playertag_wait (hudgame.h HG_TAG_*), the ftMainSetStatus / ftParamSetPlayerTagWait calls of
// its SetStatus function.
static s32 tag_rule(const Entity *e, s32 id)
{
    switch (id) {
    case SSB64_ST_WAIT: case SSB64_ST_SQUATWAIT: case SSB64_ST_CLIFFWAIT: return 120;
    case SSB64_ST_REBIRTHDOWN: case SSB64_ST_DEADUPSTAR: case SSB64_ST_DEADUPFALL: return 1;
    case SSB64_ST_REBIRTHSTAND: case SSB64_ST_REBIRTHWAIT: case SSB64_ST_JUMPAERIALF: case SSB64_ST_JUMPAERIALB:
    case SSB64_ST_DAMAGEFALL: case SSB64_ST_WALLDAMAGE: case SSB64_ST_DOWNBOUNCED: case SSB64_ST_DOWNBOUNCEU: return HG_TAG_KEEP;
    case SSB64_ST_DAMAGEFLYHI: case SSB64_ST_DAMAGEFLYN: case SSB64_ST_DAMAGEFLYLW: case SSB64_ST_DAMAGEFLYTOP: case SSB64_ST_DAMAGEFLYROLL: {
        // ftCommonDamageInitDamageVars: a launch of knockback 130 or more shows the tag after 10 frames. The launch's speed is its
        // knockback (ssb64_damage_launch: the damage velocity is the angle's cos / sin times it), read as the status begins.
        const Vec3 a = e->kin.ch[KIN_KNOCKBACK], g = e->kin.ch[KIN_KNOCKBACK_GROUND];
        const f32 kb = sqrtf(a.x * a.x + a.y * a.y), kg = fabsf(g.x);
        return (kb > kg ? kb : kg) >= 130.0F ? 10 : HG_TAG_CLEAR;
    }
    default: return HG_TAG_CLEAR;
    }
}

static bool ssb64_tag(HgState *g, const FSession *s, const struct HudView *v, const Entity *e, s32 port, bool cpu, f32 x, f32 y, UiDrawList *dl)
{
    (void)x, (void)y;   // (the game's own point instead)
    const World *w = &s->sim.world;
    Models *m = v->models;
    if (!m || port < 0 || port > 3) return false;   // (four ports in SSB64: a fifth player keeps the text tag)
    if (!fsession_player_entity(w, e)) return true;   // (the game tags each player's fighter only)
    const s32 colour = cpu ? 4 : port;
    const u32 id = UI_IMG_SSB64_HUD(SSB64_HUD_TAG_ID(cpu ? 4 : port, colour));
    f32 tw, th;
    if (!size_of(m, id, &tw, &th)) return false;
    // the point: the fighter's position (interpolated as drawn) raised by its camera_zoom_base
    const s32 i = (s32)(e - w->entities);
    const GameModule *gm = entity_game(w, e);
    const f32 sc = gm && gm->unit_scale > 0.0F ? gm->unit_scale : 1.0F;
    const Vec2 p = debug_entity_pos(w, v->prev, v->alpha, i);
    const DataPtr at = ssb64_attr(w, e);
    const Vec2 top = { p.x, p.y + (at ? FTAttributes_camera_zoom_base(at) : 0.0F) * sc };
    const Vec2 u = v->view_proj ? camera_world_to_ui_vp(v->view_proj, v->fb_w, v->fb_h, top)
                                : camera_world_to_ui(v->cam_center, v->cam_half, v->fb_w, v->fb_h, top);
    // shown: the wait down to 1, or the camera far out (its eye.z, in the stage's units, as the depth of the point)
    bool show = hg_tag_wait(&g->tag[port], (u32)w->tick, e->sm.id, e->sm.frame, tag_rule(e, e->sm.id), true);
    if (e->sm.id == SSB64_ST_ENTRY || (e->sm.id >= SSB64_ST_DEADDOWN && e->sm.id <= SSB64_ST_DEADLEFTRIGHT)) return true;   // (is_playertag_hide)
    if (!show && v->view_proj && s->sim.assets && s->sim.assets->stage_game == SM_GAME_SSB64) {
        const f32 *vp = v->view_proj, depth = (vp[3] * top.x + vp[7] * top.y + vp[15]) / sc;
        show = depth > 6000.0F;
    }
    if (SDL_getenv("SM_HUD_TAG_ALWAYS")) show = true;   // (captures: every tag, whatever the wait)
    if (!show) return true;
    if (u.x < v->ui_x0 || u.x > v->ui_x1 || u.y < v->ui_y0 || u.y > v->ui_y1) return true;   // (gmCameraCheckTargetInBounds)
    // the N64 screen's pixel in the view (the panels' fit)
    const f32 vw = v->ui_x1 - v->ui_x0, vh = v->ui_y1 - v->ui_y0;
    const f32 k = vw * 240.0F < vh * 320.0F ? vw / 320.0F : vh / 240.0F;
    uidl_image(dl, u.x - tw * 0.5F * k, u.y - th * k, tw * k, th * k, id, 0xFFFFFFFFu, 0);
    return true;
}

const HgDesc kHudGameSSB64 = { SM_GAME_SSB64, ssb64_create, ssb64_destroy, NULL, ssb64_hud, ssb64_tag };
