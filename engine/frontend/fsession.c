// fsession.c — the frontend session: content, the tick, the two-phase match handoff, snapshots.
#include "sm_mii.h"
#include "fsession.h"
#include "sevent.h"
#include "sm_importreport.h"
#include "brawl_article.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "brawl_disc.h"
#include "brawl_fighters.h"
#include "brawl_game.h"
#include "brawl_ground.h"
#include "brawl_stage.h"
#include "melee_fighters.h"
#include "melee_ft_masterhand.h"
#include "melee_game.h"
#include "melee_stage.h"
#include "packlib.h"
#undef ATTR   // both game headers name their attribute reader ATTR; neither is used here
#include "costname.h"
#include "sm4sh_fighters.h"
#include "sm4sh_game.h"
#include "sm4sh_stage.h"
#include "ssb64_game.h"
#include "ssb64_stage.h"
#include "sm4sh_model.h"
#include "gamedata.h"
#include "ult_fighter.h"
#include "ult_fighters.h"
#include "ult_game.h"
#include "picks.h"
#include "resactor.h"
#include "reslive.h"
#include "sm_lock.h"
#include "sm_start.h"
#include "uisnd.h"
#include "cpu.h"
#include "pausecam.h"
#include "ui/pausemenu.h"
#include "ui/results_pool.h"
#include "ui/mlgcine.h"
#include "ui/vtrans.h"

_Static_assert(sizeof(MatchSlot) == 8 + sizeof(SmInputOpts) + 4, "MatchSlot has no implicit padding");
_Static_assert(SESSION_MAX_PLAYERS <= 4, "a camera subject and a stock line per port (four)");
_Static_assert(sizeof(MatchRot) == 20 && MATCH_ROT_MAX == SM_BEAT_FIGHTERS, "MatchRot has no implicit padding");
_Static_assert(sizeof(MatchDesc) == 24 + (sizeof(MatchSlot) + sizeof(HybridDef)) * SESSION_MAX_PLAYERS + sizeof(BeatRule) + sizeof(MatchRot) * SESSION_MAX_PLAYERS +
                                      sizeof(VmaskRule) + 4 + 8 + sizeof(MatchCycle),   // + the pad, the pack's hash, the stage cycle
               "MatchDesc has no implicit padding");
_Static_assert(sizeof(MatchCycle) == 32 && MATCH_CYCLE_MAX == SM_CYCLE_MAX, "MatchCycle has no implicit padding");
_Static_assert(CSS_XG_RULES == sizeof(((MatchDesc *)0)->xg) && CSS_XG_RULES == sizeof(((MenuState *)0)->xg), "a byte per cross-game rule");
_Static_assert(sizeof(MatchStats) == 48, "MatchStats has no implicit padding");
_Static_assert(sizeof(CpuBrain) == 16 && MSLOT_CPU < 16 && CSS_CPU_LEVEL_MAX < 16, "CpuBrain is packed; a level fits MatchSlot.flags' top bits");
_Static_assert(sizeof(RoomState) == 24 && sizeof(StageSelState) == 5 * SESSION_MAX_PLAYERS, "room and stage select state are packed");
_Static_assert(sizeof(PartyState) == 40 && sizeof(PartyState) % 8 == 0, "PartyState is packed to 8 bytes");
_Static_assert(SESSION_MAX_THEMES <= 24, "the theme rotation's masks (PartyState.rot_allow / rot_played) hold a bit per theme");
_Static_assert(sizeof(FsState) == 32 + sizeof(RoomState) + sizeof(StageSelState) + 8 + sizeof(PartyState) + sizeof(MenuState) + sizeof(MatchDesc) +
                                      sizeof(MatchStats) + sizeof(CpuBrain) * SESSION_MAX_PLAYERS +
                                      sizeof(HybridDef) * SESSION_MAX_PLAYERS + sizeof(BeatRule) + sizeof(MatchRot) * SESSION_MAX_PLAYERS +
                                      sizeof(VmaskRule) + sizeof(KillLog) + sizeof(SmInputOpts) * SESSION_MAX_PLAYERS * MGAME_COUNT +
                                      sizeof(SmInputRule) + 12 + 48 + sizeof(DayHitPlan),
               "FsState has no implicit padding");
_Static_assert(sizeof(FsState) % 8 == 0, "FsState is a multiple of 8 bytes");
_Static_assert(KF_PORTS == SESSION_MAX_PLAYERS && KF_BODIES <= FSESSION_FIGHTER_SLOTS, "the kill frames' log has a row per player");
_Static_assert(SESSION_MAX_THEMES < 0xFF && THEME_MAX_FILES <= 0x40, "a theme index fits PartyState, a file a track option");
_Static_assert(SESSION_MAX_PLAYERS <= 8, "RoomState holds a bit per stream");
_Static_assert(sizeof(PadFrame) == sizeof(SmPad), "the wire pad and the sim pad are the same 8 bytes");
_Static_assert(SM_MAX_ENTITIES <= 0x7FFF, "an entity index fits FsState.closeup_victim");

static void closeup_clear(FsState *st);   // (the final blow's close-up: none)
_Static_assert(MGAME_COUNT <= 8, "MenuState.game and the content's game bits hold a ManifestGame");

// --- content -----------------------------------------------------------------------------------

// The VS character-select grid, left to right, top row then bottom.
// ref: ssb64 src/mn/mnplayers/mnplayersvs.c:mnPlayersVSGetFighterKind
static const char *const kSSB64PortraitOrder[] = {
    "luigi", "mario", "donkey", "link", "samus", "captain",
    "ness", "yoshi", "kirby", "fox", "pikachu", "purin",
};

// The nine VS stages (ground kinds, decomp GRKind order) with a short strip label, then Meta Crystal
// (the 1P game's Metal Mario stage, offered as a VS stage: its ground file has four spawn points, a
// revival point, ledges and blast zones like the VS stages').
static const struct { s32 gkind; const char *label; } kSSB64VSStages[] = {
    { SSB64_GR_CASTLE, "CASTLE" }, { SSB64_GR_SECTOR, "SECTOR Z" }, { SSB64_GR_JUNGLE, "JUNGLE" },
    { SSB64_GR_ZEBES, "ZEBES" }, { SSB64_GR_HYRULE, "HYRULE" }, { SSB64_GR_YOSTER, "YOSHI" },
    { SSB64_GR_PUPUPU, "DREAM LAND" }, { SSB64_GR_YAMABUKI, "SAFFRON" }, { SSB64_GR_INISHIE, "MUSHROOM" },
    { SSB64_GR_METAL, "META CRYSTAL" }, { SSB64_GR_ZAKO, "DUEL ZONE" },
};
_Static_assert(SM_ARRAY_COUNT(kSSB64VSStages) + MATCH_MELEE_STAGES + MATCH_BRAWL_STAGES + MATCH_SM4SH_STAGES + MATCH_ULT_STAGES <= SESSION_MAX_STAGES,
               "every game's stages fit one content (a part's loops add them unchecked)");

// Melee's stages by match_melee_stage id. Fountain of Dreams' platforms, Randall, Pokemon Stadium's
// transformations, Kongo Jungle's bridge, tree platforms and logs and Poke Floats' balloons move
// (melee_ground.h); Dream Land's wind doesn't blow yet, Kongo Jungle has no barrel cannon or
// Klaptrap. Pokemon Stadium's blast zones are its map_head points relative to the default camera
// centre (it has no 0x94 point: Ground_801C39C0's dummy range).
static const char *const kMeleeStageLabels[MATCH_MELEE_STAGES] = {
    "FINAL DEST.", "BATTLEFIELD", "YOSHI'S STORY", "DREAM LAND", "FOUNTAIN", "POKE STADIUM", "KONGO JUNGLE", "POKE FLOATS", "CORNERIA", "JUNGLE JAPES",
};

// Brawl's stages by match_brawl_stage id. Smashville's platform moves (brawl_stage.h motions); Yoshi's
// Island's tilting platform and Lylat Cruise's tilt sit at their models' rest pose; WarioWare plays without
// its microgames. The Pokemon Stadiums load every transformation's collision at once and are kept !ok. Norfair (hazards off),
// Hanenbow and Green Hill Zone: brawl_gimmick.h.
static const char *const kBrawlStageLabels[MATCH_BRAWL_STAGES] = {
    "FINAL DEST.", "BATTLEFIELD", "SMASHVILLE", "YOSHI'S ISLAND", "LYLAT CRUISE", "PKMN STADIUM 2", "PKMN STADIUM",
    "WARIOWARE", "NORFAIR", "HANENBOW", "GREEN HILL ZONE", "DELFINO PLAZA", "LUIGI'S MANSION", "PICTOCHAT",
    "SUBSPACE",   // (MATCH_BRAWL_STAGE_TABUU: Tabuu's arena)
};

// Smash 4's stages by match_sm4sh_stage id: Final Destination and Battlefield, static; then Omega forms; then normal forms.
static const char *const kSm4shStageLabels[MATCH_SM4SH_STAGES] = {
    "FINAL DEST.", "BATTLEFIELD", "FLAT ZONE X OMEGA", "BOXING RING OMEGA", "MIIVERSE OMEGA",
    "KONGO JUNGLE 64 OMEGA", "PALUTENA'S TEMPLE OMEGA", "ORBITAL GATE OMEGA", "BATTLEFIELD OMEGA", "GREAT CAVE OMEGA",
    "COLISEUM OMEGA", "JUNGLE HIJINXS OMEGA", "DUCK HUNT OMEGA", "ONETT OMEGA", "TEMPLE OMEGA", "YOSHI'S ISLAND OMEGA",
    "MARIO GALAXY OMEGA", "GAMER OMEGA", "HYRULE CASTLE 64 OMEGA", "KALOS LEAGUE OMEGA", "MARIO CIRCUIT OMEGA",
    "MARIO MAKER OMEGA", "MUSHROOM KINGDOM U OMEGA", "PYROSPHERE OMEGA", "MIDGAR OMEGA", "PAC-LAND OMEGA",
    "PEACH'S CASTLE 64 OMEGA", "GARDEN OF HOPE OMEGA", "PILOTWINGS OMEGA", "BOXING RING 2 OMEGA", "DREAM LAND 64 OMEGA",
    "SKYLOFT OMEGA", "SUZAKU CASTLE OMEGA", "UMBRA TOWER OMEGA", "TOWN AND CITY OMEGA", "WII FIT STUDIO OMEGA",
    "WILY CASTLE OMEGA", "WINDY HILL OMEGA", "WRECKING CREW OMEGA", "WUHU ISLAND OMEGA", "DELFINO PLAZA OMEGA",
    "75 M OMEGA", "CASTLE SIEGE OMEGA", "PORT TOWN OMEGA", "HALBERD OMEGA", "MARIO CIRCUIT BRAWL OMEGA",
    "LUIGI'S MANSION OMEGA", "NORFAIR OMEGA", "BRIDGE OF ELDIN OMEGA", "SKYWORLD OMEGA", "PIRATE SHIP OMEGA",
    "POKEMON STADIUM 2 OMEGA", "LYLAT CRUISE OMEGA", "SMASHVILLE OMEGA", "GAUR PLAIN OMEGA", "WOOLLY WORLD OMEGA",
    "MIDGAR", "JUNGLE HIJINXS", "WUHU ISLAND", "KONGO JUNGLE 64",
};

// Ultimate's stages by match_ult_stage id: the stages, then their Battlefield (BF) and Omega forms.
static const char *const kUltStageLabels[MATCH_ULT_STAGES] = {
    "FINAL DEST.", "BATTLEFIELD", "SMASHVILLE", "YOSHI'S STORY", "KALOS", "STADIUM 2", "TOWN & CITY", "SMALL BF", "STADIUM", "UNOVA", "GREENS", "NORFAIR", "DREAM LAND",
    "FINAL DEST. BF", "BATTLEFIELD OMEGA", "SMALL BF OMEGA", "SMASHVILLE BF", "SMASHVILLE OMEGA", "YOSHI'S STORY BF", "YOSHI'S STORY OMEGA",
    "KALOS BF", "KALOS OMEGA", "STADIUM 2 BF", "STADIUM 2 OMEGA", "TOWN & CITY BF", "TOWN & CITY OMEGA", "STADIUM BF", "STADIUM OMEGA",
    "UNOVA BF", "UNOVA OMEGA", "GREENS BF", "GREENS OMEGA", "NORFAIR BF", "NORFAIR OMEGA", "DREAM LAND BF", "DREAM LAND OMEGA",
    "LYLAT CRUISE BF", "LYLAT CRUISE OMEGA",
    "PEACH CASTLE", "KONGO JUNGLE", "HYRULE CASTLE", "HAPPY TREE", "SAFFRON", "MUSHROOM KNGDM", "FOUNTAIN", "KONGO FALLS",
    "LYLAT CRUISE", "YOSHI'S ISLAND", "WARIOWARE", "FLAT ZONE X", "BOXING RING",
    "PEACH CASTLE BF", "PEACH CASTLE OMEGA", "KONGO JUNGLE BF", "KONGO JUNGLE OMEGA", "HYRULE CASTLE BF", "HYRULE CASTLE OMEGA",
    "HAPPY TREE BF", "HAPPY TREE OMEGA", "SAFFRON BF", "SAFFRON OMEGA", "MUSHROOM KNGDM BF", "MUSHROOM KNGDM OMEGA",
    "FOUNTAIN BF", "FOUNTAIN OMEGA", "KONGO FALLS BF", "KONGO FALLS OMEGA", "YOSHI'S ISLAND BF", "YOSHI'S ISLAND OMEGA",
    "WARIOWARE BF", "WARIOWARE OMEGA", "FLAT ZONE X BF", "FLAT ZONE X OMEGA", "BOXING RING BF", "BOXING RING OMEGA",
};

// The character select's cells when the content has more than SSB64: canonical ids in Melee's CSS
// order (ref: melee src/melee/mn/mncharsel.c icons[]: Dr. Mario .. Ganondorf, Falco .. Young Link,
// Pichu .. Roy), with Sheik her own cell after Roy since she is her own fighter here. Fighters of
// later games append in roster order (Brawl's: ftKind order).
static const char *const kCanonicalOrder[] = {
    "dr_mario", "mario", "luigi", "bowser", "peach", "yoshi", "donkey_kong", "captain_falcon", "ganondorf",
    "falco", "fox", "ness", "ice_climbers", "kirby", "samus", "zelda", "link", "young_link",
    "pichu", "pikachu", "jigglypuff", "mewtwo", "mr_game_and_watch", "marth", "roy", "sheik",
};

static void upper_copy(char *dst, size_t n, const char *src)
{
    size_t k = 0;
    for (; src[k] && k + 1 < n; k++) dst[k] = (src[k] >= 'a' && src[k] <= 'z') ? (char)(src[k] - 32) : src[k];
    dst[k] = 0;
}

const char *session_game_label(s32 game)
{
    switch (game) {
    case MGAME_SSB64: return "64";
    case MGAME_MELEE: return "MELEE";
    case MGAME_BRAWL: return "BRAWL";
    case MGAME_SM4SH: return "SM4SH";
    case MGAME_ULTIMATE: return "ULT";
    default: return "?";
    }
}

static const char *kind_name(s32 game, s32 kind)
{
    if (game == MGAME_SSB64 && kind >= 0 && kind < SM_ARRAY_COUNT(kSSB64Chars)) return kSSB64Chars[kind].name;
    if (game == MGAME_MELEE && kind >= 0 && kind < SM_ARRAY_COUNT(kMeleeFighters)) return kMeleeFighters[kind].name;
    if (game == MGAME_BRAWL)
        for (s32 i = 0; i < BRAWL_NFIGHTERS; i++)
            if (kBrawlFighters[i].kind == kind) return kBrawlFighters[i].name;
    if (game == MGAME_SM4SH && kind >= 0 && kind < SM4SH_NKINDS_V117) return kSm4shKindNamesV117[kind];
    if (game == MGAME_ULTIMATE && kind >= 0 && kind < ULT_NKINDS) return kUltKindNames[kind];
    return "?";
}

static s32 cell_root(const Manifest *m, s32 fi);

static void fighter_labels(SessionContent *c)
{
    const Manifest *m = c->manifest;
    for (s32 i = 0; i < c->nroster; i++) {
        SessionFighter *f = &c->roster[i];
        bool named = m && f->fighter >= 0 && f->fighter < m->count;
        upper_copy(f->label, sizeof f->label, named ? m->f[f->fighter].name : kind_name(f->game, f->kind));
    }
    for (s32 i = 0; i < c->ncells; i++) {
        SessionCell *cl = &c->cells[i];
        bool named = m && cl->fighter >= 0 && cl->fighter < m->count;
        const char *n = "?";
        if (named) n = m->f[cl->fighter].name;
        else
            for (s32 g = 0; g < MGAME_COUNT; g++)
                if (cl->entry[g] >= 0) {
                    n = kind_name(g, c->roster[cl->entry[g]].kind);
                    break;
                }
        // a group's cell (cell_root: FRONTEND §3.13 "Zones"): the Pokemon Trainer's keeps his name; Pyra's names both, "Pyra/Mythra"
        // (its bodies' names joined, the manifest's order); one with a single body of the group in every game it has (Smash 4's lone
        // Charizard) that body's
        if (named && cell_root(m, cl->fighter) == cl->fighter) {
            s16 forms[SESSION_CELL_FORMS];
            s32 most = 0, lone = -1;
            for (s32 g = 0; g < MGAME_COUNT; g++) {
                if (cl->entry[g] < 0) continue;
                const s32 nf = session_cell_forms(c, i, g, forms);
                if (nf > most) most = nf;
                if (lone < 0 && c->roster[cl->entry[g]].fighter != cl->fighter) lone = cl->entry[g];
            }
            const bool group = !strcmp(m->f[cl->fighter].id, "pokemon_trainer") || !strcmp(m->f[cl->fighter].id, "pyra");
            if (group && most < 2 && lone >= 0 && c->roster[lone].fighter >= 0 && c->roster[lone].fighter < m->count)
                n = m->f[c->roster[lone].fighter].name;
            else if (group && most >= 2 && strcmp(m->f[cl->fighter].id, "pokemon_trainer")) {
                char joined[sizeof cl->label];
                size_t at = 0;
                joined[0] = 0;
                for (s32 fi = 0; fi < m->count; fi++) {
                    if (fi != cl->fighter && cell_root(m, fi) != cl->fighter) continue;
                    at += (size_t)snprintf(joined + at, at < sizeof joined ? sizeof joined - at : 0, "%s%s", at ? "/" : "", m->f[fi].name);
                    if (at >= sizeof joined) break;
                }
                upper_copy(cl->label, sizeof cl->label, joined);
                continue;
            }
        }
        upper_copy(cl->label, sizeof cl->label, n);
    }
}

static void stage_labels(SessionContent *c)
{
    for (s32 i = 0; i < c->nstages; i++) {
        SessionStage *st = &c->stages[i];
        const char *l = "?";
        if (st->game == MGAME_SSB64)
            for (s32 k = 0; k < SM_ARRAY_COUNT(kSSB64VSStages); k++)
                if (kSSB64VSStages[k].gkind == st->gkind) l = kSSB64VSStages[k].label;
        if (st->game == MGAME_MELEE && st->gkind >= 0 && st->gkind < MATCH_MELEE_STAGES) l = kMeleeStageLabels[st->gkind];
        if (st->game == MGAME_BRAWL && st->gkind >= 0 && st->gkind < MATCH_BRAWL_STAGES) l = kBrawlStageLabels[st->gkind];
        if (st->game == MGAME_SM4SH && st->gkind >= 0 && st->gkind < MATCH_SM4SH_STAGES) l = kSm4shStageLabels[st->gkind];
        if (st->game == MGAME_ULTIMATE && st->gkind >= 0 && st->gkind < MATCH_ULT_STAGES) l = kUltStageLabels[st->gkind];
        snprintf(st->label, sizeof st->label, "%s", l);
    }
}

// A game's own costumes for a fighter: what the character select cycles. Melee's from its costume tables,
// Smash 4's by the model folders its archive has (c00..c15), Ultimate's eight; SSB64 and Brawl keep the four the
// select screen always cycled (their owners may give the real counts).
static s32 vanilla_costumes(s32 game, s32 kind, const char *name)
{
    s32 n = 4;
    switch (game) {
    case MGAME_MELEE: n = melee_fighter_costumes(kind); break;
    case MGAME_ULTIMATE: n = 8; if (name && ult_mii_costume_count(name)) n = ult_mii_costume_count(name); break;
    case MGAME_SM4SH: {
        struct Sm4shFs *fs = sm4sh_loader_fs();
        if (!fs || !name) break;
        if (sm4sh_mii_costume_count(name)) {   // (the Miis': c00, c01 and the DLC outfits, sm4sh_model.h)
            n = sm4sh_mii_costume_count(name);
            break;
        }
        s32 k = 0;
        char p[96];
        for (s32 c = 0; c < 16; c++) {
            snprintf(p, sizeof p, "fighter/%s/model/body/c%02d/model.nud", name, (int)c);
            if (sm4sh_fs_exists(fs, p)) k = c + 1;
        }
        // the menus offer 8, or 16 (Little Mac); a stray ninth folder (Roy's c08) isn't a costume (sm4sh_model.h
        // sm4sh_art_costume_count)
        if (k > 8 && k < 16) k = 8;
        if (k) n = k;
        break;
    }
    case MGAME_SSB64:   // with the team and COM colours: Mario, DK, Samus, Yoshi, Falcon, Kirby
        n = kind == 6 || kind == 7 ? 6 : kind == 0 || kind == 2 || kind == 3 || kind == 8 ? 5 : 4;
        break;
    default: break;
    }
    return n < 1 ? 1 : n > SESSION_MAX_COSTUMES ? SESSION_MAX_COSTUMES : n;
}

static void add_fighter(SessionContent *c, const Manifest *m, s32 game, s32 kind, const char *name)
{
    if (c->nroster >= SESSION_MAX_ROSTER) return;
    SessionFighter *f = &c->roster[c->nroster++];
    memset(f, 0, sizeof *f);
    f->game = game;
    f->kind = kind;
    f->ncostumes = (u8)vanilla_costumes(game, kind, name);
    f->fighter = m ? manifest_find_kind(m, (ManifestGame)game, name) : -1;
    f->avail = true;   // complete images; Ultimate's copy is checked per fighter (ult_content_load)
    if (f->fighter >= 0) f->status = m->f[f->fighter].status[game], f->specials = m->f[f->fighter].specials[game];
}

// The manifest fighter whose cell a fighter shares: the Pokemon Trainer's Pokemon (Squirtle, Ivysaur, Charizard) and Mythra sit in their
// base's cell, which shows every body together (the portrait's body offsets). Only those groups: Sheik, Zero Suit Samus and the other
// forms (forms_of) keep cells of their own.
static s32 cell_root(const Manifest *m, s32 fi)
{
    if (m && fi >= 0 && fi < m->count && m->f[fi].forms_of[0]) {
        const s32 b = manifest_find(m, m->f[fi].forms_of);
        if (b >= 0 && (!strcmp(m->f[b].id, "pokemon_trainer") || !strcmp(m->f[b].id, "pyra"))) return b;
    }
    return fi;
}

s32 session_cell_forms(const SessionContent *c, s32 cell, s32 game, s16 out[SESSION_CELL_FORMS])
{
    const Manifest *m = c ? c->manifest : NULL;
    if (!m || cell < 0 || cell >= c->ncells || game < 0 || game >= MGAME_COUNT || c->cells[cell].entry[game] < 0) return 0;
    const s32 root = c->cells[cell].fighter;
    if (root < 0 || root >= m->count) return 0;
    const bool trainer = !strcmp(m->f[root].id, "pokemon_trainer");   // (the Trainer isn't a body: his Pokemon are)
    if (!trainer && strcmp(m->f[root].id, "pyra")) return 0;
    s32 n = 0;
    for (s32 fi = 0; fi < m->count && n < SESSION_CELL_FORMS; fi++) {   // the manifest's order: Pyra, Mythra; Squirtle, Ivysaur, Charizard
        if (fi == root ? trainer : cell_root(m, fi) != root) continue;
        for (s32 r = 0; r < c->nroster; r++)
            if (c->roster[r].fighter == fi && c->roster[r].game == game && c->roster[r].status != MSTATUS_BROKEN) {
                out[n++] = (s16)r;
                break;
            }
    }
    return n >= 2 ? n : 0;
}

// The slices layout's cells (FRONTEND §3.13): one per fighter per game, game by game in roster order (the
// lattice orders each game's slice). A fighter the manifest marks broken in that game gets no cell (merged keeps
// it, dimmed, for the games that run it). Two roster entries of one manifest fighter in one game share a cell.
static void build_slice_cells(SessionContent *c)
{
    c->ncells = 0;
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        s32 first = c->ncells;
        for (s32 r = 0; r < c->nroster && c->ncells < SESSION_MAX_CELLS; r++) {
            const SessionFighter *f = &c->roster[r];
            if (f->game != g || f->status == MSTATUS_BROKEN) continue;
            const s32 root = cell_root(c->manifest, f->fighter);
            s32 at = -1;
            for (s32 i = first; i < c->ncells && f->fighter >= 0 && at < 0; i++) at = c->cells[i].fighter == root ? i : -1;
            if (at >= 0) {   // a form: its base's cell (the base's own entry stands for the cell; else the first form's)
                if (f->fighter == root) c->cells[at].entry[g] = (s16)r;
                continue;
            }
            SessionCell *cl = &c->cells[c->ncells++];
            memset(cl, 0, sizeof *cl);
            cl->fighter = root;
            for (s32 k = 0; k < MGAME_COUNT; k++) cl->entry[k] = -1;
            cl->entry[g] = (s16)r;
            cl->game = (s8)g;
        }
    }
}

// The cells: one per canonical fighter any loaded game has, in kCanonicalOrder, then the rest in
// roster order. SSB64 alone keeps its own grid: its portrait order, 6x2. A roster entry with no
// manifest fighter gets a cell of its own. Up to 27 cells (Melee's cast) take 9 columns; up to 52 (with
// Brawl) 13; up to 72 (with Smash 4) 18; more (with Ultimate) 20. The slices layout: build_slice_cells.
static void build_cells(SessionContent *c)
{
    const Manifest *m = c->manifest;
    bool ssb64_alone = c->games == (1u << MGAME_SSB64);
    s32 own[SESSION_MAX_CELLS];   // the roster entry of a cell without a manifest fighter
    c->ncells = 0;
    if (session_css_slices(c)) {
        build_slice_cells(c);
        c->css_cols = 20;   // (the old grid's; the lattice places the cells)
        css_lattice_build(c);
        return;
    }
    if (!ssb64_alone && m) {
        for (s32 i = 0; i < SM_ARRAY_COUNT(kCanonicalOrder) && c->ncells < SESSION_MAX_CELLS; i++) {
            s32 fi = manifest_find(m, kCanonicalOrder[i]);
            bool any = false;
            for (s32 r = 0; r < c->nroster && fi >= 0; r++) any |= c->roster[r].fighter == fi;
            if (!any) continue;
            own[c->ncells] = -1;
            c->cells[c->ncells++].fighter = fi;
        }
    }
    for (s32 r = 0; r < c->nroster; r++) {
        s32 fi = cell_root(m, c->roster[r].fighter);
        bool have = false;
        for (s32 i = 0; i < c->ncells && fi >= 0; i++) have |= c->cells[i].fighter == fi;
        if (have || c->ncells >= SESSION_MAX_CELLS) continue;
        own[c->ncells] = fi < 0 ? r : -1;
        c->cells[c->ncells++].fighter = fi;
    }
    for (s32 i = 0; i < c->ncells; i++) {
        SessionCell *cl = &c->cells[i];
        for (s32 g = 0; g < MGAME_COUNT; g++) cl->entry[g] = -1;
        for (s32 r = 0; r < c->nroster; r++) {
            const SessionFighter *f = &c->roster[r];
            bool mine = cl->fighter >= 0 ? cell_root(m, f->fighter) == cl->fighter : r == own[i];
            if (mine && cl->entry[f->game] < 0) cl->entry[f->game] = (s16)r;
        }
    }
    c->css_cols = ssb64_alone ? 6 : c->ncells <= 27 ? 9 : c->ncells <= 52 ? 13 : c->ncells <= 72 ? 18 : 20;
    css_lattice_build(c);
}

// Brawl: the playable fighters in ftKind order, offered by the manifest's status (the module runs
// any fighter on its data; data/fighters.toml says which ones do so sensibly), and the stages of
// match_brawl_stage that load with one collision set, a blast zone and four spawn points, with every
// bone-bound part placed (brawl_stage.h). Nana comes with the Ice Climbers; Wario-Man and Giga Bowser
// are Final Smash forms; the Pokemon Trainer is not a fighter body (his Pokemon are).
static void brawl_content_load(SessionContent *c, const Manifest *m)
{
    s32 nok = 0, first = c->nroster, s0 = c->nstages;
    for (s32 i = 0; i < BRAWL_NFIGHTERS; i++) {
        s32 fi = m ? manifest_find_kind(m, MGAME_BRAWL, kBrawlFighters[i].name) : -1;
        if (fi < 0 || !m->f[fi].playable) continue;
        add_fighter(c, m, MGAME_BRAWL, kBrawlFighters[i].kind, kBrawlFighters[i].name);
        SessionFighter *f = &c->roster[c->nroster - 1];
        f->ok = f->status == MSTATUS_VERIFIED || f->status == MSTATUS_UNVERIFIED;
        nok += f->ok;
    }
    s32 fd = -1;
    const BrawlFs *fs = brawl_fs();
    for (s32 i = 0; i < MATCH_BRAWL_STAGES; i++) {
        SessionStage *st = &c->stages[c->nstages++];
        st->game = MGAME_BRAWL;
        st->gkind = i;
        char e[128] = "unreadable";
        Stage tmp;
        BrawlStageInfo info;
        st->ok = fs && brawl_stage_load(fs, match_brawl_stage(i), &tmp, &info);
        if (st->ok) {
            s32 spawns = 0;
            for (s32 k = 0; k < tmp.npoints; k++) spawns |= tmp.points[k].kind == SM_POINT_SPAWN && tmp.points[k].index < 4 ? 1 << tmp.points[k].index : 0;
            // (a stage whose logic switches its collision sets runs it: brawl_ground.h)
            if (info.ncollisions != 1 && brawl_gr_kind(match_brawl_stage(i)) == BRAWL_GR_NONE)
                snprintf(e, sizeof e, "%u collision sets (a transforming stage)", info.ncollisions), st->ok = false;
            else if (!info.have_blast) snprintf(e, sizeof e, "no blast zone"), st->ok = false;
            else if (spawns != 15) snprintf(e, sizeof e, "missing spawn points"), st->ok = false;
            else if (info.unplaced_objects) snprintf(e, sizeof e, "%u moving parts not placed", info.unplaced_objects), st->ok = false;
            brawl_stage_free(&tmp);
        }
        if (!st->ok) fprintf(stderr, "session: Brawl stage %s left out: %s\n", kBrawlStageLabels[i], e);
        if (!st->ok) importreport_check(false, "a stage loads", kBrawlStageLabels[i], "left out: %s", e);
        if (i == 0 && st->ok) fd = c->nstages - 1;
    }
    if (nok && fd >= 0) {
        c->games |= 1u << MGAME_BRAWL;
        c->events |= sevent_files(MGAME_BRAWL);
        c->default_stage[MGAME_BRAWL] = fd;
    } else {
        fprintf(stderr, "session: no usable Brawl fighters or Final Destination (%s); Brawl left out\n",
                m ? "check data/fighters.toml" : "no manifest");
        c->nroster = first;
        c->nstages = s0;
    }
}

// Smash 4: the fighters of the 1.1.7 kind table (sm4sh_fighters.h) the manifest marks playable, offered
// by its status (the module runs any fighter on its data; data/fighters.toml says which ones do so
// sensibly), and the stages of match_sm4sh_stage whose LVD has a blast zone, four spawn points, a
// respawn point and no bone-bound (moving) collision.
static void sm4sh_content_load(SessionContent *c, const Manifest *m)
{
    s32 nok = 0, first = c->nroster, s0 = c->nstages;
    for (s32 k = 0; k < SM4SH_NKINDS_V117; k++) {
        s32 fi = m ? manifest_find_kind(m, MGAME_SM4SH, kSm4shKindNamesV117[k]) : -1;
        if (fi < 0 || !m->f[fi].playable) continue;
        add_fighter(c, m, MGAME_SM4SH, k, kSm4shKindNamesV117[k]);
        SessionFighter *f = &c->roster[c->nroster - 1];
        f->ok = f->status == MSTATUS_VERIFIED || f->status == MSTATUS_UNVERIFIED;
        nok += f->ok;
    }
    s32 fd = -1;
    Sm4shFs *fs = sm4sh_loader_fs();
    for (s32 i = 0; i < MATCH_SM4SH_STAGES; i++) {
        SessionStage *st = &c->stages[c->nstages++];
        st->game = MGAME_SM4SH;
        st->gkind = i;
        char e[128] = "unreadable";
        Stage tmp;
        Sm4shStageInfo info;
        st->ok = fs && sm4sh_stage_load(fs, match_sm4sh_stage(i), &tmp, &info);
        if (st->ok) {
            s32 spawns = 0;
            for (s32 k = 0; k < tmp.npoints; k++) spawns |= tmp.points[k].kind == SM_POINT_SPAWN && tmp.points[k].index < 4 ? 1 << tmp.points[k].index : 0;
            if (!info.have_blast) snprintf(e, sizeof e, "no blast zone"), st->ok = false;
            else if (spawns != 15) snprintf(e, sizeof e, "missing spawn points"), st->ok = false;
            else if (!info.nrespawns) snprintf(e, sizeof e, "no respawn point"), st->ok = false;
            // (bone-bound collisions, Midgar's ring, rest at their bone's place or move with their set: sm4sh_stage_dyn.c)
            sm4sh_stage_free(&tmp);
        }
        if (!st->ok) fprintf(stderr, "session: Smash 4 stage %s left out: %s\n", kSm4shStageLabels[i], e);
        if (!st->ok) importreport_check(false, "a stage loads", kSm4shStageLabels[i], "left out: %s", e);
        if (i == 0 && st->ok) fd = c->nstages - 1;
    }
    if (nok && fd >= 0) {
        c->games |= 1u << MGAME_SM4SH;
        c->default_stage[MGAME_SM4SH] = fd;
    } else {
        fprintf(stderr, "session: no usable Smash 4 fighters or Final Destination (%s); Smash 4 left out\n",
                m ? "check data/fighters.toml" : "no manifest");
        c->nroster = first;
        c->nstages = s0;
    }
}

// Ultimate: the fighters of the 13.0.2 kind table (ult_fighters.h, checked against the one the loader read)
// the manifest marks playable, offered by its status, and the stages of match_ult_stage that build with a
// blast zone, four spawn points and a respawn point.
static void ult_content_load(SessionContent *c, const Manifest *m)
{
    s32 nok = 0, first = c->nroster, s0 = c->nstages;
    for (s32 k = 0; k < ULT_NKINDS; k++)
        if (ult_kind_from_name(kUltKindNames[k]) != k) {
            importreport_check(false, "Ultimate's kind table (fighter_param_table) is 13.0.2's", "every fighter at its 13.0.2 kind",
                               "%s is kind %d in this data.arc (13.0.2: %d)", kUltKindNames[k], (int)ult_kind_from_name(kUltKindNames[k]), (int)k);
            // Two causes, told apart for the library's card: no name for the kind at all (the label lists that name the fighters
            // aren't in the labels folder: the preparation didn't run for this copy), or another fighter's name there (another
            // version of the game, whose fighter table isn't 13.0.2's).
            const UltGame *ug = ult_loader();
            const char *have = ug && (u32)k < ult_game_nkinds(ug) ? ult_game_kind_name(ug, (u32)k) : NULL;
            char hint[192];
            if (!have) {
                snprintf(hint, sizeof hint, "the label lists in %s are missing or damaged: restart the program to prepare it again",
                         ult_loader_labels_dir());
                gamedata_left_out(MGAME_ULTIMATE, "its fighters can't be named", hint);
            } else {
                gamedata_left_out(MGAME_ULTIMATE, "another version of Ultimate, not 13.0.2",
                                  "its fighter table isn't 13.0.2's, so it can't be played: add the romfs (data.arc) of Ultimate 13.0.2");
            }
            fprintf(stderr, "session: Ultimate's kind %d is not %s in this data.arc (%s); Ultimate left out\n", (int)k, kUltKindNames[k],
                    have ? "another version: its table has another fighter there" : "no name for it: the label lists are missing");
            return;
        }
    importreport_check(true, "Ultimate's kind table (fighter_param_table) is 13.0.2's", "every fighter at its 13.0.2 kind", "%d kinds match",
                       (int)ULT_NKINDS);
    const char *names[ULT_NKINDS];
    bool avail[ULT_NKINDS];
    s32 nn = 0;
    for (s32 k = 0; k < ULT_NKINDS; k++) {
        s32 fi = m ? manifest_find_kind(m, MGAME_ULTIMATE, kUltKindNames[k]) : -1;
        if (fi < 0 || !m->f[fi].playable) continue;
        add_fighter(c, m, MGAME_ULTIMATE, k, kUltKindNames[k]);
        SessionFighter *f = &c->roster[c->nroster - 1];
        f->ok = f->status == MSTATUS_VERIFIED || f->status == MSTATUS_UNVERIFIED;
        names[nn++] = kUltKindNames[k];
    }
    // Per fighter, whether this copy has its data: a fighter it lacks is hidden, not the whole game.
    ult_fighters_available(names, (u32)nn, avail);
    for (s32 i = 0; i < nn; i++) {
        SessionFighter *f = &c->roster[first + i];
        f->avail = avail[i];
        if (!f->avail) fprintf(stderr, "session: Ultimate's %s isn't in this copy (its files or move scripts are missing); hidden\n", names[i]);
        if (!f->avail) importreport_check(false, "a fighter's files are in this copy", names[i], "missing (hidden)");
        nok += f->ok && f->avail;
    }
    s32 fd = -1;
    for (s32 i = 0; i < MATCH_ULT_STAGES; i++) {
        SessionStage *st = &c->stages[c->nstages++];
        st->game = MGAME_ULTIMATE;
        st->gkind = i;
        char e[256] = "unreadable";
        // the stage builds into a scratch match setup (FD's floor comes from the shared LVD: ult_match.c)
        MatchAssets scratch;
        match_assets_init(&scratch);
        st->ok = ult_match_begin(&scratch, e, sizeof e) == 0 && ult_match_set_stage(&scratch, match_ult_stage(i), e, sizeof e) == 0;
        if (st->ok) {
            const Stage *sg = &scratch.stage;
            s32 spawns = 0, respawns = 0;
            for (s32 k = 0; k < sg->npoints; k++) {
                spawns |= sg->points[k].kind == SM_POINT_SPAWN && sg->points[k].index < 4 ? 1 << sg->points[k].index : 0;
                respawns += sg->points[k].kind == SM_POINT_RESPAWN;
            }
            if (!(sg->blast.right > sg->blast.left && sg->blast.top > sg->blast.bottom)) snprintf(e, sizeof e, "no blast zone"), st->ok = false;
            else if (spawns != 15) snprintf(e, sizeof e, "missing spawn points"), st->ok = false;
            else if (!respawns) snprintf(e, sizeof e, "no respawn point"), st->ok = false;
        }
        match_assets_free(&scratch);
        if (!st->ok) fprintf(stderr, "session: Ultimate stage %s left out: %s\n", kUltStageLabels[i], e);
        if (!st->ok) importreport_check(false, "a stage loads", kUltStageLabels[i], "left out: %s", e);
        if (i == 0 && st->ok) fd = c->nstages - 1;
    }
    if (nok && fd >= 0) {
        c->games |= 1u << MGAME_ULTIMATE;
        c->default_stage[MGAME_ULTIMATE] = fd;
    } else {
        fprintf(stderr, "session: no usable Ultimate fighters or Final Destination (%s); Ultimate left out\n",
                m ? "check data/fighters.toml" : "no manifest");
        c->nroster = first;
        c->nstages = s0;
    }
}

// Each game in `games` appended to c's roster and stages, its bit set in c->games when it has a usable
// fighter and default stage (else rolled back). Cells, labels and the default game are the caller's.
static void load_games(SessionContent *c, const Manifest *m, u32 games)
{
    if (games & (1u << MGAME_SSB64)) {
        s32 nok = 0, first = c->nroster;
        for (s32 i = 0; i < SM_ARRAY_COUNT(kSSB64PortraitOrder); i++) {
            s32 kind = -1;
            for (s32 k = 0; k < SM_ARRAY_COUNT(kSSB64Chars); k++)
                if (!strcmp(kSSB64Chars[k].name, kSSB64PortraitOrder[i])) kind = k;
            add_fighter(c, m, MGAME_SSB64, kind, kSSB64PortraitOrder[i]);
            SessionFighter *f = &c->roster[c->nroster - 1];
            // Supported = the game module has the fighter's generated tables (ssb64_match_add_char).
            f->ok = kind >= 0 && kSSB64Chars[kind].motions != NULL && f->status != MSTATUS_BROKEN;
            nok += f->ok;
        }
        s32 dl = -1, s0 = c->nstages;
        for (s32 i = 0; i < SM_ARRAY_COUNT(kSSB64VSStages); i++) {
            SessionStage *st = &c->stages[c->nstages++];
            st->game = MGAME_SSB64;
            st->gkind = kSSB64VSStages[i].gkind;
            char e[256];
            Stage tmp;
            st->ok = ssb64_stage_load(&tmp, st->gkind, e, sizeof e) == 0;
            if (st->ok) ssb64_stage_free(&tmp);
            else fprintf(stderr, "session: SSB64 stage %s did not import: %s\n", kSSB64VSStages[i].label, e), importreport_check(false, "a stage loads", kSSB64VSStages[i].label, "left out: %s", e);
            if (st->gkind == SSB64_GR_PUPUPU && st->ok) dl = c->nstages - 1;
        }
        if (nok && dl >= 0) {
            c->games |= 1u << MGAME_SSB64;
            c->default_stage[MGAME_SSB64] = dl;
        } else {
            fprintf(stderr, "session: no usable SSB64 fighters or Dream Land; SSB64 left out\n");
            c->nroster = first;
            c->nstages = s0;
        }
    }
    if (games & (1u << MGAME_MELEE)) {
        s32 nok = 0, first = c->nroster, s0 = c->nstages;
        // Playable kinds in FighterKind order (Master Hand and the rest are the manifest's
        // playable = false; Nana comes with the Ice Climbers).
        for (s32 k = 0; k < SM_ARRAY_COUNT(kMeleeFighters); k++) {
            s32 fi = m ? manifest_find_kind(m, MGAME_MELEE, kMeleeFighters[k].name) : -1;
            if (fi < 0 || !m->f[fi].playable) continue;
            add_fighter(c, m, MGAME_MELEE, k, kMeleeFighters[k].name);
            SessionFighter *f = &c->roster[c->nroster - 1];
            // The module runs any fighter on its generic data; the manifest says which ones do so
            // sensibly (data/fighters.toml `status`).
            f->ok = f->status == MSTATUS_VERIFIED || f->status == MSTATUS_UNVERIFIED;
            nok += f->ok;
        }
        s32 fd = -1;
        // melee_stage_load reads into the loader's arena: one scratch match setup for the probe.
        MatchAssets scratch;
        match_assets_init(&scratch);
        char be[256];
        bool begun = melee_match_begin(&scratch, be, sizeof be) == 0;
        for (s32 i = 0; i < MATCH_MELEE_STAGES; i++) {
            SessionStage *st = &c->stages[c->nstages++];
            st->game = MGAME_MELEE;
            st->gkind = i;
            char e[256];
            snprintf(e, sizeof e, "%s", be);
            Stage tmp;
            st->ok = begun && melee_stage_load(&tmp, match_melee_stage(i), e, sizeof e) == 0;
            if (st->ok) {
                st->ok = tmp.blast.right > tmp.blast.left && tmp.blast.top > tmp.blast.bottom;
                if (!st->ok) snprintf(e, sizeof e, "no blast zones in its map_head");
                melee_stage_free(&tmp);
            }
            if (!st->ok) fprintf(stderr, "session: Melee stage %s left out: %s\n", kMeleeStageLabels[i], e);
            if (!st->ok) importreport_check(false, "a stage loads", kMeleeStageLabels[i], "left out: %s", e);
            if (i == 0 && st->ok) fd = c->nstages - 1;
        }
        if (begun) melee_match_end(&scratch);
        match_assets_free(&scratch);
        if (nok && fd >= 0) {
            c->games |= 1u << MGAME_MELEE;
            c->default_stage[MGAME_MELEE] = fd;
        } else {
            fprintf(stderr, "session: no usable Melee fighters or Final Destination (%s); Melee left out\n",
                    m ? "check data/fighters.toml" : "no manifest");
            c->nroster = first;
            c->nstages = s0;
        }
    }
    if (games & (1u << MGAME_BRAWL)) brawl_content_load(c, m);
    if (games & (1u << MGAME_SM4SH)) sm4sh_content_load(c, m);
    if (games & (1u << MGAME_ULTIMATE)) ult_content_load(c, m);
}

void session_content_part_load(SessionContent *part, const Manifest *m, s32 game)
{
    memset(part, 0, sizeof *part);
    part->manifest = m;
    for (s32 g = 0; g < MGAME_COUNT; g++) part->default_stage[g] = -1;
    part->default_game = -1;
    if (game < 0 || game >= MGAME_COUNT) return;
    load_games(part, m, 1u << game);
    // every fighter's own costumes
    for (s32 r = 0; r < part->nroster; r++) {
        SessionFighter *f = &part->roster[r];
        f->costume0 = (u16)part->ncostume;
        for (s32 k = 0; k < f->ncostumes && part->ncostume < SESSION_MAX_COSTUME_TOTAL; k++)
            part->costume[part->ncostume++] = (SessionCostume){ (s16)k, -1 };
    }
    if (part->games) part->default_game = game;
    fighter_labels(part);
    stage_labels(part);
}

// Copy roster entry `src` of part p's costumes to c's entry `dst`.
static void copy_costumes(SessionContent *c, s32 dst, const SessionContent *p, s32 src)
{
    SessionFighter *d = &c->roster[dst];
    const SessionFighter *s = &p->roster[src];
    d->costume0 = (u16)c->ncostume;
    d->ncostumes = 0;
    for (s32 k = 0; k < s->ncostumes && s->costume0 + k < p->ncostume; k++) {
        if (d->ncostumes >= SESSION_MAX_COSTUMES || c->ncostume >= SESSION_MAX_COSTUME_TOTAL) continue;
        c->costume[c->ncostume++] = p->costume[s->costume0 + k];
        d->ncostumes++;
    }
    if (!d->ncostumes && c->ncostume < SESSION_MAX_COSTUME_TOTAL) {   // (never: a fighter has its own)
        c->costume[c->ncostume++] = (SessionCostume){ 0, -1 };
        d->ncostumes = 1;
    }
}

int session_content_assemble(SessionContent *c, const Manifest *m, const SessionContent *const parts[MGAME_COUNT],
                             const SessionContentFilter *f, u32 flags, char *err, size_t errlen)
{
    memset(c, 0, sizeof *c);
    c->manifest = m;
    c->flags = flags;
    for (s32 g = 0; g < MGAME_COUNT; g++) c->default_stage[g] = -1;
    c->default_game = -1;
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        const SessionContent *p = parts[g];
        if (!p || !(p->games & (1u << g)) || (f && !(f->games & (1u << g)))) continue;
        s32 r0 = c->nroster, s0 = c->nstages, nok = 0, c0 = c->ncostume;
        for (s32 r = 0; r < p->nroster && c->nroster < SESSION_MAX_ROSTER; r++) {
            const SessionFighter *fi = &p->roster[r];
            if (fi->game != g || !fi->avail || (f && !session_filter_kind(f, g, fi->kind))) continue;
            c->roster[c->nroster] = *fi;
            copy_costumes(c, c->nroster, p, r);
            c->nroster++;
            nok += fi->ok;
        }
        s32 d = -1, pd = p->default_stage[g];
        for (s32 i = 0; i < p->nstages; i++) {
            SessionStage st = p->stages[i];
            if (st.game != g) continue;
            if (c->nstages >= SESSION_MAX_STAGES) {   // (a bigger table is a build change, never a silent drop of the last game's stages)
                snprintf(err, errlen, "the games' stages are more than this build holds (SESSION_MAX_STAGES %d)", SESSION_MAX_STAGES);
                return -1;
            }
            if (f && !session_filter_stage(f, g, i)) st.ok = false;
            if (st.ok && (i == pd || (d < 0 && pd < 0))) d = c->nstages;
            c->stages[c->nstages++] = st;
        }
        // The game's default stage, else (a peer can't load it) its first stage every copy loads.
        for (s32 i = s0; i < c->nstages && d < 0; i++)
            if (c->stages[i].ok) d = i;
        if (!nok || d < 0) {
            fprintf(stderr, "session: %s left out: %s\n", session_game_label(g), !nok ? "no runnable fighter everyone has" : "no stage everyone loads");
            c->nroster = r0;
            c->nstages = s0;
            c->ncostume = c0;
            continue;
        }
        c->games |= 1u << g;
        c->events |= p->events & (f ? f->events : ~0u);
        c->default_stage[g] = d;
    }
    for (s32 g = 0; g < MGAME_COUNT && c->default_game < 0; g++)
        if (c->games & (1u << g)) c->default_game = g;
    if (c->default_game < 0) {
        snprintf(err, errlen, "no game with a usable fighter and stage");
        return -1;
    }
    build_cells(c);
    fighter_labels(c);
    stage_labels(c);
    return 0;
}

int session_content_load(SessionContent *c, const Manifest *m, u32 games, char *err, size_t errlen)
{
    SessionContent *parts = calloc(MGAME_COUNT, sizeof *parts);
    const SessionContent *pp[MGAME_COUNT] = { 0 };
    for (s32 g = 0; g < MGAME_COUNT; g++)
        if (games & (1u << g)) session_content_part_load(&parts[g], m, g), pp[g] = &parts[g];
    int r = session_content_assemble(c, m, pp, NULL, 0, err, errlen);
    free(parts);
    return r;
}

typedef struct Rd { const u8 *b; size_t n, at; bool bad; } Rd;
static u32 rd32(Rd *r)
{
    if (r->at + 4 > r->n) { r->bad = true; return 0; }
    u32 v = 0;
    for (int i = 0; i < 4; i++) v |= (u32)r->b[r->at + (size_t)i] << (8 * i);
    r->at += 4;
    return v;
}
static u16 rd16(Rd *r)
{
    if (r->at + 2 > r->n) { r->bad = true; return 0; }
    u16 v = (u16)(r->b[r->at] | (r->b[r->at + 1] << 8));
    r->at += 2;
    return v;
}
static u8 rd8(Rd *r)
{
    if (r->at + 1 > r->n) { r->bad = true; return 0; }
    return r->b[r->at++];
}

// "SMCS" v3: u32 flags, then per game u8 have and, when it has it, 32 bytes of fighter kind bits, a u16 count
// of the part's stages and a bit per stage in (count + 7) / 8 bytes (v1 had a u32 of stage bits, v2 a u64:
// Smash 4's 56 Omega forms and Ultimate's 51 stages came close to it).
#define CS_MAGIC 0x53434D53u
#define CS_VER 4u   // 4: the special events its files can show (sevent.h) at the end
_Static_assert(12 + MGAME_COUNT * (1 + 32 + 2 + SESSION_MAX_STAGES / 8) + 4 <= SESSION_SUMMARY_MAX, "every summary fits SESSION_SUMMARY_MAX");
_Static_assert(SESSION_MAX_STAGES % 8 == 0, "the filter's stage bits are whole bytes");

size_t session_content_summary(const SessionContent *const parts[MGAME_COUNT], u32 flags, u8 *out, size_t cap)
{
    u8 b[SESSION_SUMMARY_MAX];
    size_t n = 0;
    for (int i = 0; i < 4; i++) b[n++] = (u8)(CS_MAGIC >> (8 * i));
    for (int i = 0; i < 4; i++) b[n++] = (u8)(CS_VER >> (8 * i));
    for (int i = 0; i < 4; i++) b[n++] = (u8)(flags >> (8 * i));
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        const SessionContent *p = parts[g];
        bool have = p && (p->games & (1u << g));
        b[n++] = have;
        if (!have) continue;
        u8 *k = b + n;
        memset(k, 0, 32);
        for (s32 r = 0; r < p->nroster; r++)
            if (p->roster[r].game == g && p->roster[r].avail && p->roster[r].kind >= 0 && p->roster[r].kind < 256)
                k[p->roster[r].kind >> 3] |= (u8)(1u << (p->roster[r].kind & 7));
        n += 32;
        const s32 ns = p->nstages < SESSION_MAX_STAGES ? p->nstages : SESSION_MAX_STAGES;
        b[n++] = (u8)ns, b[n++] = (u8)(ns >> 8);
        u8 *sb = b + n;
        memset(sb, 0, (size_t)(ns + 7) / 8);
        for (s32 i = 0; i < ns; i++)
            if (p->stages[i].game == g && p->stages[i].ok) sb[i >> 3] |= (u8)(1u << (i & 7));
        n += (size_t)(ns + 7) / 8;
    }
    u32 ev = 0;
    for (s32 g = 0; g < MGAME_COUNT; g++)
        if (parts[g]) ev |= parts[g]->events;
    for (int i = 0; i < 4; i++) b[n++] = (u8)(ev >> (8 * i));
    if (n <= cap) memcpy(out, b, n);
    return n;
}

bool session_content_filter(const u8 *const summaries[], const size_t lens[], s32 n, SessionContentFilter *f, u32 *flags)
{
    memset(f, 0, sizeof *f);
    f->games = (1u << MGAME_COUNT) - 1u;
    f->events = ~0u;
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        memset(f->stages[g], 0xFF, sizeof f->stages[g]);
        memset(f->kinds[g], 0xFF, 32);
    }
    for (s32 i = 0; i < n; i++) {
        Rd r = { summaries[i], lens[i], 0, false };
        if (rd32(&r) != CS_MAGIC || rd32(&r) != CS_VER) return false;
        u32 fl = rd32(&r);
        if (i == 0 && flags) *flags = fl;
        for (s32 g = 0; g < MGAME_COUNT; g++) {
            if (!rd8(&r)) {
                f->games &= ~(1u << g);
                continue;
            }
            for (s32 k = 0; k < 32; k++) f->kinds[g][k] &= rd8(&r);
            const u16 ns = rd16(&r);
            if (ns > SESSION_MAX_STAGES) return false;
            for (s32 k = 0; k < SESSION_MAX_STAGES / 8; k++) f->stages[g][k] &= k < (ns + 7) / 8 ? rd8(&r) : 0;   // (past the count: not this peer's)
        }
        f->events &= rd32(&r);
        if (r.bad || r.at != r.n) return false;
    }
    return true;
}

// "SMCT" v3, little-endian: u32 games, default_game, css_cols, flags; u32 nroster, (u8 game, s32 kind,
// s32 manifest index, u8 ok, u8 status, u8 specials) each; u32 ncells, (s32 manifest index, s16 entry per game)
// each; u32 nstages, (u8 game, s32 id, u8 ok) each; s32 default stage per game.
#define CT_MAGIC 0x54434D53u
#define CT_VER 25u  // 4: Smash 4, 5: Ultimate (a cell carries an entry per game: MGAME_COUNT grew), 6: flags,
                    // 8: the UI themes (research/ui/party_flow.md), 9: per fighter its
                    // costumes, then the costumes after the themes,
                    // 10: each stage's own tracks (data/picks.toml, picks.h) at the end,
                    // 12: song metadata (FRONTEND §3.12 "Song metadata"): each theme's songs and stage songs, each
                    // stage track's title, artist and art flag,
                    // 13: each theme's costume flag (SessionTheme.costume: the select screen's theme costume) at the end,
                    // 14: no per-fighter mod index, no packs or mod fighters, no pack byte per costume,
                    // 15: a theme's featured and stage-song stages are s16 (SESSION_MAX_STAGES past 127),
                    // 16: the weird themes (night_only, the set stage and its tracks) at the end,
                    // 17: the stage select's stacks (SessionContent.stacks) at the end,
                    // 18: a weird theme's cinematic and 8 set tracks, 19: a theme's second menu song and its share (menu_alt) and the set track "menu" (THEME_MUSIC_MENU),
                    // 20: the special events (SessionContent.events) at the end,
                    // 21: a theme's mode (SessionTheme.mode, Half n Half) after its cinematic, 22: its wide factor (SessionTheme.wide) after that,
                    // 23: the music pool (FRONTEND §3.12 "The music pool"): each stage's weights and modes, each theme's stage songs' at the end,
                    // (24: no featured stages' tracks, 2026-12-22: written up as v24, the number left at 23)
                    // 25: a match's music (FRONTEND §3.12 "Music (2026-12-23)"): a theme's night playlist in place of its stage songs, each
                    // stage's track shares (u16 each) in place of the pool's weights and modes, no per-theme pool section
static size_t put32(u8 *out, size_t at, size_t cap, u32 v)
{
    for (int i = 0; i < 4; i++)
        if (at + (size_t)i < cap) out[at + (size_t)i] = (u8)(v >> (8 * i));
    return at + 4;
}
static size_t put16(u8 *out, size_t at, size_t cap, u16 v)
{
    for (int i = 0; i < 2; i++)
        if (at + (size_t)i < cap) out[at + (size_t)i] = (u8)(v >> (8 * i));
    return at + 2;
}
static size_t put8(u8 *out, size_t at, size_t cap, u8 v)
{
    if (at < cap) out[at] = v;
    return at + 1;
}
static size_t put_str(u8 *out, size_t at, size_t cap, const char *str, size_t max)
{
    size_t l = strnlen(str, max);
    if (l > 255) l = 255;
    at = put8(out, at, cap, (u8)l);
    for (size_t k = 0; k < l; k++) at = put8(out, at, cap, (u8)str[k]);
    return at;
}

size_t session_content_table(const SessionContent *c, u8 *out, size_t cap)
{
    size_t n = 0;
    n = put32(out, n, cap, CT_MAGIC);
    n = put32(out, n, cap, CT_VER);
    n = put32(out, n, cap, c->games);
    n = put32(out, n, cap, (u32)c->default_game);
    n = put32(out, n, cap, (u32)c->css_cols);
    n = put32(out, n, cap, c->flags);
    n = put32(out, n, cap, (u32)c->nroster);
    for (s32 i = 0; i < c->nroster; i++) {
        const SessionFighter *f = &c->roster[i];
        n = put8(out, n, cap, (u8)f->game);
        n = put32(out, n, cap, (u32)f->kind);
        n = put32(out, n, cap, (u32)f->fighter);   // rides in MatchDesc: sim-visible
        n = put8(out, n, cap, f->ok);
        n = put8(out, n, cap, f->status);
        n = put8(out, n, cap, f->specials);
        n = put8(out, n, cap, f->ncostumes);
        n = put16(out, n, cap, f->costume0);
    }
    n = put32(out, n, cap, (u32)c->ncells);
    for (s32 i = 0; i < c->ncells; i++) {
        n = put32(out, n, cap, (u32)c->cells[i].fighter);
        for (s32 g = 0; g < MGAME_COUNT; g++) n = put16(out, n, cap, (u16)c->cells[i].entry[g]);
    }
    n = put32(out, n, cap, (u32)c->nstages);
    for (s32 i = 0; i < c->nstages; i++) {
        n = put8(out, n, cap, (u8)c->stages[i].game);
        n = put32(out, n, cap, (u32)c->stages[i].gkind);
        n = put8(out, n, cap, c->stages[i].ok);
    }
    for (s32 g = 0; g < MGAME_COUNT; g++) n = put32(out, n, cap, (u32)c->default_stage[g]);
    // the themes (v8): u32 count, u32 first; each: u64 id, label (u8 length, bytes), u64 files, u8 bg, s8 menu,
    // u8 nfeatured, (s16 stage) each (v24: no featured tracks since 2026-12-22), then u8 nlabels
    // and (u8 file index, label) for each file an option shows (the menu songs)
    n = put32(out, n, cap, (u32)c->nthemes);
    n = put32(out, n, cap, (u32)c->theme_first);
    for (s32 i = 0; i < c->nthemes; i++) {
        const SessionTheme *t = &c->themes[i];
        n = put32(out, n, cap, (u32)t->id);
        n = put32(out, n, cap, (u32)(t->id >> 32));
        size_t ll = strnlen(t->label, sizeof t->label);
        n = put8(out, n, cap, (u8)ll);
        for (size_t k = 0; k < ll; k++) n = put8(out, n, cap, (u8)t->label[k]);
        n = put32(out, n, cap, (u32)t->files);
        n = put32(out, n, cap, (u32)(t->files >> 32));
        n = put8(out, n, cap, t->bg);
        n = put8(out, n, cap, (u8)t->menu);
        n = put8(out, n, cap, t->nfeatured);
        for (s32 k = 0; k < t->nfeatured; k++) n = put16(out, n, cap, (u16)t->featured[k]);   // (v15) s16: a content stage index
        u64 lab = 0;   // the files an option names
        if (t->menu >= 0) lab |= 1ull << t->menu;
        if (t->menu_alt >= 0) lab |= 1ull << t->menu_alt;
        u8 nl = 0;
        for (s32 f = 0; f < THEME_MAX_FILES; f++) nl = (u8)(nl + ((lab >> f) & 1u));
        n = put8(out, n, cap, nl);
        for (s32 f = 0; f < THEME_MAX_FILES; f++) {
            if (!((lab >> f) & 1u)) continue;
            n = put8(out, n, cap, (u8)f);
            size_t fl = strnlen(t->flabel[f], THEME_LABEL - 1);
            n = put8(out, n, cap, (u8)fl);
            for (size_t k = 0; k < fl; k++) n = put8(out, n, cap, (u8)t->flabel[f][k]);
        }
        // (v12) u8 nsongs, (u8 file, title, artist, s8 art) each; (v25) u8 nplay, (s8 file) each: the night playlist
        n = put8(out, n, cap, t->nsongs);
        for (s32 k = 0; k < t->nsongs; k++) {
            n = put8(out, n, cap, (u8)t->sfile[k]);
            n = put_str(out, n, cap, t->song[k].title, SONG_TEXT - 1);
            n = put_str(out, n, cap, t->song[k].artist, SONG_TEXT - 1);
            n = put8(out, n, cap, (u8)t->song[k].art);
        }
        n = put8(out, n, cap, t->nplay);
        for (s32 k = 0; k < t->nplay; k++) n = put8(out, n, cap, (u8)t->play[k]);
    }
    // the costumes: u32 ncostume, (s16 slot, s16 ui) each
    n = put32(out, n, cap, (u32)c->ncostume);
    for (s32 i = 0; i < c->ncostume; i++) {
        n = put16(out, n, cap, (u16)c->costume[i].slot);
        n = put16(out, n, cap, (u16)c->costume[i].ui);
    }
    // the stages' own tracks (v10): per stage u8 ntracks, then each track id (u8 length, bytes)
    for (s32 i = 0; i < c->nstages; i++) {
        n = put8(out, n, cap, c->stages[i].ntracks);
        for (s32 k = 0; k < c->stages[i].ntracks; k++) {
            n = put_str(out, n, cap, c->stages[i].tracks[k], SESSION_TRACK_ID);
            // (v12) its title, artist and art flag
            n = put_str(out, n, cap, c->stages[i].tmeta[k].title, SONG_TEXT - 1);
            n = put_str(out, n, cap, c->stages[i].tmeta[k].artist, SONG_TEXT - 1);
            n = put8(out, n, cap, (u8)c->stages[i].tmeta[k].art);
        }
    }
    // the themes' costume flags (v13): per theme u8 (SessionTheme.costume)
    for (s32 i = 0; i < c->nthemes; i++) n = put8(out, n, cap, c->themes[i].costume ? 1u : 0u);
    // the weird themes (v16): per theme u8 night_only, u8 nset (0: no set stage), then with one its set stages (s16 content
    // stage index, -1 not here, x nset) and its set tracks (s8 x THEME_SET_TRACKS); (v18) after both, u8 cine
    for (s32 i = 0; i < c->nthemes; i++) {
        const SessionTheme *t = &c->themes[i];
        n = put8(out, n, cap, t->night_only ? 1u : 0u);
        n = put8(out, n, cap, t->nset);
        n = put8(out, n, cap, t->cine);
        n = put8(out, n, cap, t->mode);
        n = put8(out, n, cap, t->wide);
        if (!t->nset) continue;
        for (s32 k = 0; k < t->nset; k++) n = put16(out, n, cap, (u16)t->set_stages[k]);
        for (s32 k = 0; k < THEME_SET_TRACKS; k++) n = put8(out, n, cap, (u8)t->music[k]);
    }
    // the stage select's stacks (v17): u8 nstacks, then per stack MGAME_COUNT s16 content stage indices (-1 past the last)
    n = put8(out, n, cap, (u8)c->nstacks);
    for (s32 i = 0; i < c->nstacks; i++)
        for (s32 g = 0; g < MGAME_COUNT; g++) n = put16(out, n, cap, (u16)c->stacks[i][g]);
    // the menu's second song (v19): per theme s8 menu_alt, u16 its share in thousandths
    for (s32 i = 0; i < c->nthemes; i++) {
        n = put8(out, n, cap, (u8)c->themes[i].menu_alt);
        n = put16(out, n, cap, c->themes[i].menu_alt_pm);
    }
    n = put32(out, n, cap, c->events);   // (v20) the special events
    // the game music's shares (v25): per stage ntracks x u16 (thousandths; all 0 equal)
    for (s32 i = 0; i < c->nstages; i++)
        for (s32 k = 0; k < c->stages[i].ntracks && k < SESSION_STAGE_TRACKS; k++) n = put16(out, n, cap, c->stages[i].tw[k]);
    return n;
}

static void rd_str(Rd *r, char *out, size_t cap)
{
    u8 len = rd8(r);
    size_t k = 0;
    for (u8 i = 0; i < len; i++) {
        char ch = (char)rd8(r);
        if (k + 1 < cap) out[k++] = ch;
    }
    out[k] = 0;
}

// The themes of a table (v8), after its default stages.
static void themes_from_table(SessionContent *c, Rd *r)
{
    u32 nt = rd32(r);
    if (nt > SESSION_MAX_THEMES) {
        r->bad = true;
        return;
    }
    c->nthemes = (s32)nt;
    c->theme_first = (s32)rd32(r);
    if (c->theme_first < 0 || (c->nthemes && c->theme_first >= c->nthemes) || (!c->nthemes && c->theme_first)) r->bad = true;
    for (s32 i = 0; i < c->nthemes && !r->bad; i++) {
        SessionTheme *t = &c->themes[i];
        memset(t, 0, sizeof *t);
        t->id = rd32(r);
        t->id |= (u64)rd32(r) << 32;
        rd_str(r, t->label, sizeof t->label);
        t->files = rd32(r);
        t->files |= (u64)rd32(r) << 32;
        t->bg = rd8(r);
        t->menu = (s8)rd8(r);
        t->nfeatured = rd8(r);
        if (t->bg >= THEME_BG_COUNT || t->nfeatured > THEME_MAX_FEATURED || t->menu >= THEME_MAX_FILES) r->bad = true;
        for (s32 k = 0; k < THEME_MAX_FEATURED; k++) t->featured[k] = -1;
        for (s32 k = 0; k < t->nfeatured && !r->bad; k++) {
            t->featured[k] = (s16)rd16(r);
            if (t->featured[k] >= c->nstages) r->bad = true;
        }
        u8 nl = rd8(r);
        for (u8 k = 0; k < nl && !r->bad; k++) {
            u8 f = rd8(r);
            char tmp[THEME_LABEL];
            rd_str(r, tmp, sizeof tmp);
            if (f >= THEME_MAX_FILES) r->bad = true;
            else memcpy(t->flabel[f], tmp, sizeof tmp);
        }
        for (s32 k = 0; k < THEME_MAX_SONGS; k++) t->sfile[k] = -1;
        for (s32 k = 0; k < THEME_MAX_PLAYLIST; k++) t->play[k] = -1;
        t->nsongs = rd8(r);
        if (t->nsongs > THEME_MAX_SONGS) r->bad = true;
        for (s32 k = 0; k < t->nsongs && !r->bad; k++) {
            t->sfile[k] = (s8)rd8(r);
            rd_str(r, t->song[k].title, SONG_TEXT);
            rd_str(r, t->song[k].artist, SONG_TEXT);
            t->song[k].art = (s8)rd8(r);
            if (t->sfile[k] < 0 || t->sfile[k] >= THEME_MAX_FILES || t->song[k].art >= THEME_MAX_FILES) r->bad = true;
        }
        t->nplay = r->bad ? 0 : rd8(r);
        if (t->nplay > THEME_MAX_PLAYLIST) r->bad = true;
        for (s32 k = 0; k < t->nplay && !r->bad; k++) {
            t->play[k] = (s8)rd8(r);
            if (t->play[k] < 0 || t->play[k] >= THEME_MAX_FILES) r->bad = true;
        }
    }
}

// The costumes of a table, after its themes; every index checked against what it indexes.
static void costumes_from_table(SessionContent *c, Rd *r)
{
    u32 nc = rd32(r);
    if (nc > SESSION_MAX_COSTUME_TOTAL) {
        r->bad = true;
        return;
    }
    c->ncostume = (s32)nc;
    for (s32 i = 0; i < c->ncostume && !r->bad; i++) {
        c->costume[i].slot = (s16)rd16(r);
        c->costume[i].ui = (s16)rd16(r);
    }
    for (s32 i = 0; i < c->nroster && !r->bad; i++) {
        const SessionFighter *f = &c->roster[i];
        if (f->costume0 + f->ncostumes > c->ncostume) r->bad = true;
    }
}

int session_content_from_table(SessionContent *c, const Manifest *m, const u8 *b, size_t n, char *err, size_t errlen)
{
    memset(c, 0, sizeof *c);
    c->manifest = m;
    Rd r = { b, n, 0, false };
    if (rd32(&r) != CT_MAGIC || rd32(&r) != CT_VER) {
        snprintf(err, errlen, "not a content table (or another version)");
        return -1;
    }
    c->games = rd32(&r);
    c->default_game = (s32)rd32(&r);
    c->css_cols = (s32)rd32(&r);
    c->flags = rd32(&r);
    u32 nr = rd32(&r);
    if (nr > SESSION_MAX_ROSTER) {
        snprintf(err, errlen, "content table has %u fighters, this build holds %d", nr, SESSION_MAX_ROSTER);
        return -1;
    }
    c->nroster = (s32)nr;
    for (s32 i = 0; i < c->nroster; i++) {
        SessionFighter *f = &c->roster[i];
        f->game = rd8(&r);
        f->kind = (s32)rd32(&r);
        f->fighter = (s32)rd32(&r);
        f->ok = rd8(&r) != 0;
        f->avail = true;   // a table holds the fighters its content kept
        f->status = rd8(&r);
        f->specials = rd8(&r);
        f->ncostumes = rd8(&r);
        f->costume0 = rd16(&r);
        if (f->game >= MGAME_COUNT || f->ncostumes > SESSION_MAX_COSTUMES) r.bad = true;
    }
    u32 nc = rd32(&r);
    if (nc > SESSION_MAX_CELLS) {
        snprintf(err, errlen, "content table has %u cells, this build holds %d", nc, SESSION_MAX_CELLS);
        return -1;
    }
    c->ncells = (s32)nc;
    for (s32 i = 0; i < c->ncells; i++) {
        c->cells[i].fighter = (s32)rd32(&r);
        for (s32 g = 0; g < MGAME_COUNT; g++) {
            c->cells[i].entry[g] = (s16)rd16(&r);
            if (c->cells[i].entry[g] >= c->nroster) r.bad = true;
        }
    }
    u32 ns = rd32(&r);
    if (ns > SESSION_MAX_STAGES) {
        snprintf(err, errlen, "content table has %u stages, this build holds %d", ns, SESSION_MAX_STAGES);
        return -1;
    }
    c->nstages = (s32)ns;
    for (s32 i = 0; i < c->nstages; i++) {
        c->stages[i].game = rd8(&r);
        c->stages[i].gkind = (s32)rd32(&r);
        c->stages[i].ok = rd8(&r) != 0;
    }
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        c->default_stage[g] = (s32)rd32(&r);
        if (c->default_stage[g] >= c->nstages) r.bad = true;
    }
    if (!r.bad) themes_from_table(c, &r);
    if (!r.bad) costumes_from_table(c, &r);
    for (s32 i = 0; i < c->nstages && !r.bad; i++) {   // (v10) the stages' own tracks
        c->stages[i].ntracks = rd8(&r);
        if (c->stages[i].ntracks > SESSION_STAGE_TRACKS) r.bad = true;
        for (s32 k = 0; k < SESSION_STAGE_TRACKS; k++) c->stages[i].tmeta[k].art = -1;
        for (s32 k = 0; k < c->stages[i].ntracks && !r.bad; k++) {
            rd_str(&r, c->stages[i].tracks[k], SESSION_TRACK_ID);
            rd_str(&r, c->stages[i].tmeta[k].title, SONG_TEXT);
            rd_str(&r, c->stages[i].tmeta[k].artist, SONG_TEXT);
            c->stages[i].tmeta[k].art = (s8)rd8(&r);
        }
    }
    for (s32 i = 0; i < c->nthemes && !r.bad; i++) {   // (v13) the themes' costume flags
        u8 v = rd8(&r);
        if (v > 1) r.bad = true;
        c->themes[i].costume = v;
    }
    for (s32 i = 0; i < c->nthemes && !r.bad; i++) {   // (v16) the weird themes: night only, the set stage and its tracks
        SessionTheme *t = &c->themes[i];
        t->night_only = rd8(&r);
        t->nset = rd8(&r);
        for (s32 k = 0; k < THEME_MAX_SET; k++) t->set_stages[k] = -1;
        for (s32 k = 0; k < THEME_SET_TRACKS; k++) t->music[k] = -1;
        t->cine = rd8(&r);
        t->mode = rd8(&r);
        t->wide = rd8(&r);
        if (t->night_only > 1 || t->cine >= THEME_CINES || t->mode >= THEME_MODES || (t->wide && (t->wide < 101 || t->wide > 250)) || t->nset > THEME_MAX_SET) r.bad = true;
        if (!t->nset || r.bad) continue;
        for (s32 k = 0; k < t->nset; k++) {
            t->set_stages[k] = (s16)rd16(&r);
            if (t->set_stages[k] < -1 || t->set_stages[k] >= c->nstages) r.bad = true;
        }
        for (s32 k = 0; k < THEME_SET_TRACKS; k++) {
            t->music[k] = (s8)rd8(&r);
            if (t->music[k] < -1 || (t->music[k] >= THEME_MAX_FILES && t->music[k] != THEME_MUSIC_MENU)) r.bad = true;
        }
    }
    c->nstacks = rd8(&r);   // (v17) the stage select's stacks
    if (c->nstacks > SESSION_MAX_STACKS) r.bad = true;
    for (s32 i = 0; i < c->nstacks && !r.bad; i++)
        for (s32 g = 0; g < MGAME_COUNT; g++) {
            c->stacks[i][g] = (s16)rd16(&r);
            if (c->stacks[i][g] < -1 || c->stacks[i][g] >= c->nstages) r.bad = true;
        }
    for (s32 i = 0; i < c->nthemes && !r.bad; i++) {   // (v19) the menu's second song
        SessionTheme *t = &c->themes[i];
        t->menu_alt = (s8)rd8(&r);
        t->menu_alt_pm = rd16(&r);
        if (t->menu_alt < -1 || t->menu_alt >= THEME_MAX_FILES || t->menu_alt_pm > 1000) r.bad = true;
    }
    c->events = rd32(&r);   // (v20)
    for (s32 i = 0; i < c->nstages && !r.bad; i++)   // (v25) the game music's shares
        for (s32 k = 0; k < c->stages[i].ntracks && k < SESSION_STAGE_TRACKS; k++) c->stages[i].tw[k] = rd16(&r);
    if (r.bad || c->default_game < 0 || c->default_game >= MGAME_COUNT || c->default_stage[c->default_game] < 0 ||
        c->css_cols <= 0 || !c->ncells) {
        snprintf(err, errlen, "truncated or inconsistent content table");
        return -1;
    }
    css_lattice_build(c);   // (it sets each cell's game)
    fighter_labels(c);
    stage_labels(c);
    return 0;
}

void session_content_free(SessionContent *c) { memset(c, 0, sizeof *c); }

// --- themes (research/ui/party_flow.md) -----------------------------------------------------------------

const char *const kThemeBgNames[THEME_BG_COUNT] = { "default", "rainbow", "night", "sunset", "grid", "image", "flag", "melee_menu", "brawl_css", "brawl_subspace",
                                                    "ssb64_css", "sm4sh_flame", "ultimate_flame",
                                                    "trophy_rain:melee", "trophy_rain:brawl", "trophy_rain:sm4sh", "mlg", "dmca", "roster_spin:ssb64",
                                                    "ultimate_smash", "sm4sh_css", "sm4sh_sky", "ultimate_css" };

void theme_stage_norm(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (; in && *in && k + 1 < n; in++) {
        char ch = *in;
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) out[k++] = ch;
    }
    if (n) out[k] = 0;
}

// A featured stage key's content stage: the stage of that game whose label (normalised) is the key, or whose
// own id is the key's number; -1 when the content hasn't it (or it doesn't import).
static s32 theme_stage_find(const SessionContent *c, s32 game, const char *key)
{
    bool num = key[0] != 0;
    for (const char *p = key; *p; p++) num &= *p >= '0' && *p <= '9';
    s32 id = num ? atoi(key) : -1;
    for (s32 i = 0; i < c->nstages; i++) {
        const SessionStage *st = &c->stages[i];
        if (st->game != game || !st->ok) continue;
        char lab[24];
        theme_stage_norm(st->label, lab, sizeof lab);
        if ((num && st->gkind == id) || (!num && !strcmp(lab, key))) return i;
    }
    // the stage's picks.toml / inventory id ("melee:battle", "ultimate:battle_field")
    for (s32 i = 0; !num && i < c->nstages; i++) {
        const SessionStage *st = &c->stages[i];
        char pid[64], norm[64];
        if (st->game != game || !st->ok || !picks_stage_id(game, st->gkind, pid, sizeof pid)) continue;
        theme_stage_norm(pid, norm, sizeof norm);
        if (!strcmp(norm, key)) return i;
    }
    return -1;
}

static int theme_cmp(const SessionTheme *a, const SessionTheme *b)
{
    int r = strcmp(a->label, b->label);
    return r ? r : a->id < b->id ? -1 : a->id > b->id ? 1 : 0;
}

void session_content_set_css_layout(SessionContent *c, u32 flags)
{
    const u32 both = SESSION_CONTENT_CSS_POSTER | SESSION_CONTENT_CSS_TRAIN | SESSION_CONTENT_CSS_PROFILE, old = c->flags;
    c->flags = (old & ~both) | (flags & both);
    if (c->flags != old && c->ncells > 0) css_lattice_build(c);
}

void session_content_attach_themes(SessionContent *c, const SessionThemeSet *set)
{
    c->nthemes = 0;
    c->theme_first = 0;
    memset(c->themes, 0, sizeof c->themes);
    if (!set) return;
    bool first_gone = false;   // the host's pick needs a game this content lacks
    for (s32 i = 0; i < set->n && c->nthemes < SESSION_MAX_THEMES; i++) {
        SessionTheme t = set->t[i];
        if (t.requires & ~c->games) {   // (theme.toml `requires`: not offered without its games)
            first_gone |= set->first && t.id == set->first;
            continue;
        }
        u64 have = t.files;
        if (t.menu >= 0 && !((have >> t.menu) & 1u)) t.menu = -1;
        s32 nf = 0;
        for (s32 k = 0; k < t.nfeatured && k < THEME_MAX_FEATURED; k++) {
            s32 st = t.fgame[k] < MGAME_COUNT ? theme_stage_find(c, t.fgame[k], t.fkey[k]) : -1;
            // (a stage this content lacks keeps its slot, unresolved: featured stages show in definition order)
            t.featured[nf] = (s16)st;
            t.fgame[nf] = t.fgame[k];
            memmove(t.fkey[nf], t.fkey[k], sizeof t.fkey[nf]);
            nf++;
        }
        t.nfeatured = (u8)nf;
        // songs: an art file not every peer has is no art; the playlist keeps the songs every peer has
        for (s32 k = 0; k < t.nsongs && k < THEME_MAX_SONGS; k++)
            if (t.song[k].art >= 0 && !((have >> t.song[k].art) & 1u)) t.song[k].art = -1;
        s32 np = 0;
        for (s32 k = 0; k < t.nplay && k < THEME_MAX_PLAYLIST; k++)
            if (t.play[k] >= 0 && ((have >> t.play[k]) & 1u)) t.play[np++] = t.play[k];
        for (s32 k = np; k < THEME_MAX_PLAYLIST; k++) t.play[k] = -1;
        t.nplay = (u8)np;
        // a weird theme's set stages (the set stage, then the alternatives): each one's content stage, -1 where this content
        // hasn't it (party_weird_stage takes the first the match can be played on); its set tracks: those every peer has
        for (s32 k = 0; k < THEME_MAX_SET; k++)
            t.set_stages[k] = (s16)(k < t.nset && t.sgame[k] < MGAME_COUNT ? theme_stage_find(c, t.sgame[k], t.skey[k]) : -1);
        s32 nm = 0;
        for (s32 k = 0; k < THEME_SET_TRACKS; k++)
            if (t.music[k] == THEME_MUSIC_MENU || (t.music[k] >= 0 && t.music[k] < THEME_MAX_FILES && ((have >> t.music[k]) & 1u))) t.music[nm++] = t.music[k];
        for (s32 k = nm; k < THEME_SET_TRACKS; k++) t.music[k] = -1;
        for (s32 k = 0; k < THEME_MAX_FILES; k++)
            if (!((have >> k) & 1u)) t.fhash[k] = 0;
        // sorted insert by (label, id)
        s32 at = c->nthemes;
        while (at > 0 && theme_cmp(&c->themes[at - 1], &t) > 0) at--;
        memmove(&c->themes[at + 1], &c->themes[at], (size_t)(c->nthemes - at) * sizeof t);
        c->themes[at] = t;
        c->nthemes++;
    }
    for (s32 i = 0; i < c->nthemes; i++)
        if (set->first && c->themes[i].id == set->first) c->theme_first = i;
    // a pick this content can't offer starts the room on the Default theme (by its name; else the first on the default
    // background), not on whichever sorts first
    if (first_gone) {
        s32 def = -1;
        for (s32 i = 0; i < c->nthemes && def < 0; i++)
            if (!strcmp(c->themes[i].label, "DEFAULT")) def = i;
        for (s32 i = 0; i < c->nthemes && def < 0; i++)
            if (c->themes[i].bg == THEME_BG_DEFAULT) def = i;
        if (def >= 0) c->theme_first = def;
    }
}

s32 session_roster_find(const SessionContent *c, s32 game, s32 kind)
{
    for (s32 i = 0; i < c->nroster; i++)
        if (c->roster[i].game == game && c->roster[i].kind == kind) return i;
    return -1;
}

// The cell of fighter `id` with an entry in `game` (any game: -1).
static s32 cell_find(const SessionContent *c, const char *id, s32 game)
{
    const Manifest *m = c->manifest;
    for (s32 i = 0; i < c->ncells; i++) {
        s32 f = c->cells[i].fighter;
        if (m && f >= 0 && f < m->count && !strcmp(m->f[f].id, id) && (game < 0 || c->cells[i].entry[game] >= 0)) return i;
    }
    // a form sits in its base's cell (cell_root): Squirtle's is the Pokemon Trainer's, Mythra's Pyra's
    for (s32 i = 0; m && i < c->ncells; i++)
        for (s32 g = 0; g < MGAME_COUNT; g++) {
            s32 e = c->cells[i].entry[g];
            s32 fi = e >= 0 ? c->roster[e].fighter : -1;
            if (fi >= 0 && fi < m->count && !strcmp(m->f[fi].id, id) && (game < 0 || g == game)) return i;
        }
    // a group's body (session_cell_forms): Mythra's is Pyra's cell, Ivysaur's the Pokemon Trainer's
    for (s32 i = 0; m && i < c->ncells; i++)
        for (s32 g = 0; g < MGAME_COUNT; g++)
            if ((game < 0 || g == game) && session_cell_form_of(c, i, g, id) >= 0) return i;
    // Without a manifest (a replay verifier): the game's own kind name.
    for (s32 i = 0; i < c->ncells; i++)
        for (s32 g = 0; g < MGAME_COUNT; g++) {
            s32 e = c->cells[i].entry[g];
            if (e >= 0 && (game < 0 || g == game) && !strcmp(kind_name(g, c->roster[e].kind), id)) return i;
        }
    return -1;
}

s32 session_cell_form_of(const SessionContent *c, s32 cell, s32 game, const char *id)
{
    s16 f[SESSION_CELL_FORMS];
    const s32 n = id ? session_cell_forms(c, cell, game, f) : 0;
    for (s32 k = 0; k < n; k++) {
        const s32 fi = c->roster[f[k]].fighter;
        if ((fi >= 0 && fi < c->manifest->count && !strcmp(c->manifest->f[fi].id, id)) || !strcmp(kind_name(game, c->roster[f[k]].kind), id)) return k;
    }
    return -1;
}

s32 session_cell_find(const SessionContent *c, const char *id)
{
    s32 i = session_css_slices(c) && c->default_game >= 0 && c->default_game < MGAME_COUNT ? cell_find(c, id, c->default_game) : -1;
    return i >= 0 ? i : cell_find(c, id, -1);
}

s32 session_mii_class(const SessionContent *c, s32 entry)
{
    if (!c || !c->manifest || entry < 0 || entry >= c->nroster) return -1;
    const SessionFighter *f = &c->roster[entry];
    if ((f->game != MGAME_SM4SH && f->game != MGAME_ULTIMATE) || f->fighter < 0 || f->fighter >= c->manifest->count) return -1;
    return sm_mii_class_id(c->manifest->f[f->fighter].id);
}

s32 session_cell_find_in(const SessionContent *c, const char *id, s32 game)
{
    if (game < 0 || game >= MGAME_COUNT) return -1;
    return cell_find(c, id, game);
}

const char *session_fighter_label(const SessionContent *c, s32 game, s32 kind)
{
    s32 r = session_roster_find(c, game, kind);
    return r >= 0 ? c->roster[r].label : "?";
}

const char *session_costume_label(const SessionContent *c, s32 r, s32 k)
{
    if (!c || r < 0 || r >= c->nroster) return "?";
    const SessionFighter *f = &c->roster[r];
    const char *own = f->ncostumes ? costname_label(f->game, f->kind, session_costume(c, r, k).slot) : NULL;
    return own ? own : f->label;
}

const char *session_slot_label(const SessionContent *c, const MatchSlot *sl)
{
    s32 r = c && sl ? session_roster_find(c, sl->game, sl->kind) : -1;
    return r >= 0 ? session_costume_label(c, r, sl->costume) : "?";
}

// --- descriptor and assets ---------------------------------------------------------------------

MatchDesc fsession_desc_from_menus(const FSession *s)
{
    const SessionContent *c = s->content;
    const MenuState *m = &s->st.menus;
    MatchDesc d;
    memset(&d, 0, sizeof d);
    d.seed = ((u32)s->st.tick * 2654435761u) ^ s->st.seed;
    d.stage = m->stage;
    d.tiebreak = m->tiebreak;
    d.stocks = m->stocks;
    d.wide = party_wide(&s->st, c);
    d.pve = party_pve(&s->st, c);
    d.pack = fsession_room_pack(s);
    memcpy(d.xg, m->xg, sizeof d.xg);
    d.stage_game = (u8)(m->stage >= 0 && m->stage < c->nstages ? c->stages[m->stage].game : c->default_game);
    for (s32 i = 0; i < SESSION_MAX_PLAYERS; i++) {
        if (!m->active[i] || !m->ready[i]) continue;
        // Half n Half: the slot is the player's FIRST fighter and MatchDesc.rot its pair (the second); the match is a split
        const bool hnh = m->hnh && css_hnh_done(m, i);
        s32 e = hnh ? css_slot_entry(m, c, i, 0) : css_pick_entry(m, c, i);   // (a group's cell: the body its zone picked)
        if (e < 0) continue;
        // Melee: a player on Zelda holding A as the match starts plays Sheik first (the other half
        // comes along either way: GameModule.bodies). The Sheik cell starts as Sheik too.
        const bool cpu = css_is_cpu(m, i);
        if (!cpu && c->roster[e].game == MGAME_MELEE && c->roster[e].kind == melee_kind_from_name("zelda") && (m->prev_buttons[i] & PAD_A)) {
            s32 sk = session_roster_find(c, MGAME_MELEE, melee_kind_from_name("sheik"));
            if (sk >= 0 && c->roster[sk].ok) e = sk;
        }
        // Brawl: the Pokemon Trainer's cell plays his Pokemon, Squirtle first (the other two come along
        // as forms: GameModule.bodies); a Pokemon's own cell starts with that one.
        if (c->roster[e].game == MGAME_BRAWL && c->roster[e].kind == brawl_kind_from_name("poketrainer")) {
            s32 sq = session_roster_find(c, MGAME_BRAWL, brawl_kind_from_name("pokezenigame"));
            if (sq >= 0 && c->roster[sq].ok) e = sq;
        }
        const SessionFighter *f = &c->roster[e];
        d.slot[i].active = 1;
        d.slot[i].game = (u8)f->game;
        d.slot[i].fighter = (s16)f->fighter;
        d.slot[i].kind = (s16)f->kind;
        // the theme costume is costume 0 with MSLOT_THEME (the presentation recolours it)
        const s8 cs0 = hnh ? m->costume1[i] : m->costume[i];   // (the costume of the slot's fighter)
        s32 k = cs0 < 0 ? 0 : cs0;
        d.slot[i].costume = (s8)(k < f->ncostumes ? k : 0);
        d.slot[i].flags = (u8)(((c->flags & SESSION_CONTENT_PARTNER) ? MSLOT_PARTNER : 0) | (cs0 < 0 && m->theme_costume ? MSLOT_THEME : 0));
        if (hnh) {
            const s32 e1 = css_pick_entry(m, c, i);
            if (e1 >= 0) {
                const SessionFighter *f1 = &c->roster[e1];
                const s32 k1 = m->costume[i] < 0 ? 0 : m->costume[i];
                MatchRot *rt = &d.rot[i];
                rt->n = 2;
                rt->game[0] = (u8)f->game, rt->kind[0] = (s16)f->kind, rt->costume[0] = d.slot[i].costume;
                rt->game[1] = (u8)f1->game, rt->kind[1] = (s16)f1->kind, rt->costume[1] = (s8)(k1 < f1->ncostumes ? k1 : 0);
                d.split = 1;
            }
        }
        // a hybrid (sm_hybrid.h): the player's definition while its pick is the definition's base
        const HybridDef *hd = &s->st.hybrid[i];
        if (hd->on && hd->game == fsession_sm_game(f->game) && hd->kind[0] == f->kind) d.hybrid[i] = *hd;
        // a to-the-beat rotation (sm_beat.h): the player's while its pick is the rotation's first fighter
        const MatchRot *rt = &s->st.rot[i];
        if (s->st.beat.on && rt->n >= 2 && rt->game[0] == f->game && rt->kind[0] == f->kind) d.rot[i] = *rt;
        if (cpu) {   // a CPU player: its level rides the flags' top bits
            s32 lv = m->cpu_level[i] < CSS_CPU_LEVEL_MIN ? CSS_CPU_LEVEL_DEFAULT : m->cpu_level[i] > CSS_CPU_LEVEL_MAX ? CSS_CPU_LEVEL_MAX : m->cpu_level[i];
            d.slot[i].flags |= (u8)(MSLOT_CPU | (u32)lv << 4);
        }
        // the player's input options for the game of their fighter (a player with several bodies: all are that game's);
        // a CPU plays its game's defaults, the room's rules over both; except UCF, always off for a CPU (it fixes a human's
        // controller, a CPU has none to fix, and Slippi skips CPUs too: research/ui/controls_plan.md §9, decided 2026-12-07)
        if (!cpu) d.slot[i].loadout = css_mii_loadout(m, c, i);
        if (!cpu && f->game >= 0 && f->game < MGAME_COUNT) d.slot[i].input = s->st.inopts[i][f->game];
        fsession_slot_apply_inrule(&d.slot[i], &s->st.inrule);
        if (cpu) d.slot[i].input.set |= SM_INF_UCF, d.slot[i].input.on &= (u8)~SM_INF_UCF;
    }
    if (s->st.beat.on) d.beat = s->st.beat;
    if (s->st.beat.on && s->st.vmask.on) d.vmask = s->st.vmask;
    return d;
}

// A game's module (the core's, for what a player of a fighter brings: GameModule.bodies).
static const GameModule *game_module(s32 mgame)
{
    switch (mgame) {
    case MGAME_SSB64: return &kSSB64Game;
    case MGAME_MELEE: return &kMeleeGame;
    case MGAME_BRAWL: return &kBrawlGame;
    case MGAME_SM4SH: return &kSm4shGame;
    case MGAME_ULTIMATE: return &kUltGame;
    default: return NULL;
    }
}

const GameModule *fsession_game_module(s32 mgame) { return game_module(mgame); }

// --- the players' input options and the room's rules over them (sm_inopts.h, research/ui/controls_plan.md §2, §6) ---

void fsession_slot_apply_inrule(MatchSlot *sl, const SmInputRule *r)
{
    sm_inopts_sanitize(&sl->input);
    if (!sl->active) {
        memset(&sl->input, 0, sizeof sl->input);
        return;
    }
    if (r) sm_inopts_apply_rule(&sl->input, r);
}

void fsession_slot_apply_pack(MatchSlot *sl, const SmPack *pack)
{
    // (Brawl's tab is the only one with a BUFFER IN A PACK row: another game's fighter in such a match keeps its BUFFER FRAMES)
    if (!pack || !pack->controls || !sl->active || sl->game != MGAME_BRAWL) return;
    sm_inopts_take_pack(&sl->input, pack->controls);
}

void fsession_stage_input_opts(FSession *s, s32 p, s32 mgame, const SmInputOpts *o)
{
    if (p < 0 || p >= SESSION_MAX_PLAYERS) return;
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        if (mgame >= 0 && g != mgame) continue;
        s->st.inopts[p][g] = *o;
        sm_inopts_sanitize(&s->st.inopts[p][g]);
    }
}

void fsession_set_inrule(FSession *s, const SmInputRule *r)
{
    s->st.inrule = *r;
    sm_inrule_sanitize(&s->st.inrule);
}

bool fsession_inrule_sets(const FSession *s, SmInOpt opt) { return sm_inrule_sets(&s->st.inrule, opt); }

// A piece of a stream's options on the wire: game g's 8 bytes as two frames of 4 (half h), cy = g * 2 + h.
static void opts_piece(const SmInputOpts *o, s32 h, u8 b[4]) { memcpy(b, (const u8 *)o + h * 4, 4); }

bool fsession_opts_frame(const FSession *s, s32 stream, const SmInputOpts want[MGAME_COUNT], FsOptStamp *st, PadFrame *f)
{
    if (stream < 0 || stream >= SESSION_MAX_PLAYERS || s->st.phase == SESSION_MATCH) return false;
    bool differs[FS_OPT_PIECES];
    s32 ndiff = 0;
    u8 need[FS_OPT_PIECES][4];
    for (s32 i = 0; i < FS_OPT_PIECES; i++) {
        s32 g = i / 2, h = i % 2;
        SmInputOpts w = want[g];
        sm_inopts_sanitize(&w);
        u8 have[4];
        opts_piece(&s->st.inopts[stream][g], h, have);
        opts_piece(&w, h, need[i]);
        differs[i] = memcmp(have, need[i], 4) != 0;
        ndiff += differs[i];
    }
    for (s32 i = 0; i < FS_OPT_PIECES; i++) {
        if (!differs[i]) continue;
        if (st && st->sent[i] && s->st.tick < st->sent[i] + FS_OPT_RESEND_TICKS) continue;   // (one in flight: its tick is not here yet)
        *f = pad_sys(PAD_SYS_OPTS);
        f->cy = (s8)(i | (ndiff > 1 ? FS_OPT_MORE : 0));   // (the others still differ: in flight or next; the session waits for them)
        f->sx = (s8)need[i][0], f->sy = (s8)need[i][1], f->l = need[i][2], f->r = need[i][3];
        if (st) st->sent[i] = s->st.tick ? s->st.tick : 1;
        return true;
    }
    // every piece is there (or in flight): a stream still marked pending says it is done once nothing differs
    if (!ndiff && (s->st.room.opts_pending >> stream & 1u)) {
        if (st && st->done_sent && s->st.tick < st->done_sent + FS_OPT_RESEND_TICKS) return false;
        *f = pad_sys(PAD_SYS_OPTS);
        f->cy = (s8)FS_OPT_DONE;
        if (st) st->done_sent = s->st.tick ? s->st.tick : 1;
        return true;
    }
    return false;
}

bool fsession_rot_frame(const FSession *s, u32 allow, bool repeat, u64 *sent, PadFrame *f)
{
    if (s->st.phase == SESSION_MATCH) return false;
    const PartyState *pa = &s->st.party;
    const u8 flags = (u8)(PARTY_ROT_SET | (repeat ? PARTY_ROT_REPEAT : 0u));
    if (pa->rot_flags == flags && party_rot_u32(pa->rot_allow) == allow) return false;
    if (sent && *sent && s->st.tick < *sent + FS_OPT_RESEND_TICKS) return false;   // (one in flight: its tick is not here yet)
    *f = pad_sys_themes(allow, repeat);
    if (sent) *sent = s->st.tick ? s->st.tick : 1;
    return true;
}

bool fsession_opts_pending(const FSession *s)
{
    const MenuState *m = &s->st.menus;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
        if ((s->st.room.opts_pending >> p & 1u) && m->active[p] && !css_is_cpu(m, p)) return true;
    return false;
}

bool fsession_inrule_frame(const FSession *s, const SmInputRule *want, FsOptStamp *st, PadFrame *f)
{
    if (s->st.phase == SESSION_MATCH) return false;
    SmInputRule w = *want;
    sm_inrule_sanitize(&w);
    for (s32 i = 0; i < SM_INOPT_COUNT; i++) {
        if (s->st.inrule.mode[i] == w.mode[i] && s->st.inrule.value[i] == w.value[i]) continue;
        if (st && st->sent[FS_OPT_PIECES + i] && s->st.tick < st->sent[FS_OPT_PIECES + i] + FS_OPT_RESEND_TICKS) continue;
        *f = pad_sys(PAD_SYS_INRULE);
        f->cy = (s8)i;
        f->sx = (s8)w.mode[i];
        f->sy = (s8)w.value[i];
        if (st) st->sent[FS_OPT_PIECES + i] = s->st.tick ? s->st.tick : 1;
        return true;
    }
    return false;
}

// A PAD_SYS_OPTS frame of stream p: one half of one game's options, as its player's profile says (sanitized when used).
static void opts_frame_apply(FSession *s, s32 p, const PadFrame *f)
{
    s32 i = (s32)(u8)f->cy & ~FS_OPT_MORE;
    if (p >= SESSION_MAX_PLAYERS) return;
    const u8 bit = (u8)(1u << p);
    // pending from a piece that says more follow until the last piece or the done frame (the select screen's START waits)
    if ((u8)f->cy & FS_OPT_MORE) s->st.room.opts_pending |= bit;
    else s->st.room.opts_pending &= (u8)~bit;
    if (i >= FS_OPT_PIECES) return;
    u8 *dst = (u8 *)&s->st.inopts[p][i / 2] + (i % 2) * 4;
    dst[0] = (u8)f->sx, dst[1] = (u8)f->sy, dst[2] = f->l, dst[3] = f->r;
}

// The host's PAD_SYS_INRULE frame: one option's room rule.
static void inrule_frame_apply(FSession *s, const PadFrame *f)
{
    s32 i = (s32)(u8)f->cy;
    if (i >= SM_INOPT_COUNT) return;
    SmInputRule *r = &s->st.inrule;
    if (!sm_inrule_set(r, (SmInOpt)i, (u8)f->sx, (s32)(u8)f->sy)) sm_inrule_set(r, (SmInOpt)i, SM_INRULE_CHOOSE, 0);
}

MatchKey fsession_match_key(const SessionContent *c, const MatchDesc *d)
{
    MatchKey k;
    memset(&k, 0, sizeof k);
    // a stage cycle (sm_cycle.h): the assets are its first stage's with the others in them, whichever is in place
    const s32 si = d->cycle.n >= 2 ? d->cycle.stage[0] : d->stage;
    bool have = si >= 0 && si < c->nstages;
    k.stage_game = have ? fsession_sm_game(c->stages[si].game) : 0;
    k.stage = have ? c->stages[si].gkind : -1;
    for (s32 i = 1; d->cycle.n >= 2 && i < d->cycle.n && i < MATCH_CYCLE_MAX && k.ncycle < 7; i++) {
        const s32 ci = d->cycle.stage[i];
        if (ci < 0 || ci >= c->nstages) continue;
        k.cycle_game[k.ncycle] = fsession_sm_game(c->stages[ci].game);
        k.cycle_stage[k.ncycle++] = c->stages[ci].gkind;
    }
    if (d->split && d->split_stage >= 0 && d->split_stage < c->nstages) {   // a split's side B stage (sm_split.h)
        k.split_stage_game = fsession_sm_game(c->stages[d->split_stage].game);
        k.split_stage = c->stages[d->split_stage].gkind;
    }
    for (s32 i = 0; i < MATCH_KEY_CHARS; i++) k.kinds[i] = -1;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        if (!d->slot[p].active) continue;
        s32 g = fsession_sm_game(d->slot[p].game);
        // the player's fighter, then the other bodies its game gives it (sim_start_match spawns them), then a rotation's
        // other fighters (each of its own game)
        s32 kinds[SM_PLAYER_BODIES];
        s32 nk = 0;
        kinds[nk++] = d->slot[p].kind;
        const GameModule *gm = game_module(d->slot[p].game);
        SmBodySpec b[SM_PLAYER_BODIES];
        u32 nb = gm && gm->bodies ? gm->bodies(d->slot[p].kind, b, SM_PLAYER_BODIES - 1) : 0;
        for (u32 j = 0; j < nb; j++) kinds[nk++] = b[j].kind;
        // a hybrid's donors (sm_hybrid.h): every fighter its definition names, of the slot's game
        const HybridDef *hd = &d->hybrid[p];
        if (hd->on && hd->game == g)
            for (s32 j = 1; j < hd->nbodies && j < SM_HYBRID_BODIES && nk < SM_PLAYER_BODIES; j++) kinds[nk++] = hd->kind[j];
        s32 games[SM_PLAYER_BODIES];
        for (s32 j = 0; j < nk; j++) games[j] = g;
        // a to-the-beat rotation's other fighters (sm_beat.h), each of its own game
        const MatchRot *rt = &d->rot[p];
        if ((d->beat.on || d->split) && rt->n >= 2)
            for (s32 j = 1; j < rt->n && j < MATCH_ROT_MAX && nk < SM_PLAYER_BODIES; j++) {
                games[nk] = fsession_sm_game(rt->game[j]);
                kinds[nk++] = rt->kind[j];
            }
        for (s32 j = 0; j < nk; j++) {
            bool seen = false;
            for (s32 i = 0; i < k.nchars; i++) seen |= k.kinds[i] == kinds[j] && k.games[i] == games[j];
            if (!seen && k.nchars < MATCH_KEY_CHARS) {
                k.games[k.nchars] = games[j];
                k.kinds[k.nchars++] = kinds[j];
            }
        }
    }
    return k;
}

// The Brawl enemy kinds a match's assets hold: the debug list (--pve-enemy), else the Subspace Army's pool (MatchDesc.pve: the same on every peer).
void fsession_key_enemies(const FSession *s, const MatchDesc *d, u8 *out)
{
    memset(out, 0, MATCH_KEY_ENEMIES);
    if (s->pve_enemy[0]) memcpy(out, s->pve_enemy, MATCH_KEY_ENEMIES);
    else if (d->pve == SM_PVE_TABUU) ben_list_add(out, BEN_KIND_TABUU);   // (the Tabuu fight: him alone)
    else if (d->pve) brawl_pve_pool(out);
}

bool fsession_has_enemies(const FSession *s, const MatchDesc *d)
{
    u8 k[MATCH_KEY_ENEMIES];
    fsession_key_enemies(s, d, k);
    for (u32 i = 0; i < MATCH_KEY_ENEMIES; i++)
        if (k[i]) return true;
    return false;
}

bool fsession_pending_key(const FSession *s, MatchKey *k)
{
    // (the stage select's descriptor has no stage yet: nothing to load until the draw)
    if (s->st.phase == SESSION_CSS || s->st.phase == SESSION_STAGE || s->st.phase == SESSION_EVENT) return false;
    *k = fsession_match_key(s->content, &s->st.desc);
    fsession_key_enemies(s, &s->st.desc, k->enemies);
    k->boss = s->boss_kind;
    return true;
}

static const MatchAssets *lookup(const FSession *s)
{
    MatchKey k = fsession_match_key(s->content, &s->st.desc);
    fsession_key_enemies(s, &s->st.desc, k.enemies);
    k.boss = s->boss_kind;
    return s->assets.get ? s->assets.get(s->assets.user, &k) : NULL;
}

const MatchAssets *fsession_match_assets(const FSession *s) { return s && s->content ? lookup(s) : NULL; }

void fsession_set_packs(FSession *s, struct PackStore *packs) { s->packs = packs; }

void fsession_set_boss(FSession *s, s32 kind_plus_1, s32 level, s32 hp)
{
    s->boss_kind = kind_plus_1 > 0 ? kind_plus_1 : 0;
    s->boss_level = (s8)(level < 0 ? 0 : level > 5 ? 5 : level);
    s->boss_hp = hp > 0 ? hp : 0;
}

_Static_assert(MATCH_KEY_ENEMIES == BEN_KINDS, "MatchKey.enemies holds Brawl's kind list");

void fsession_set_pve(FSession *s, const u8 *kinds, s32 count, bool draw, u32 draw_seed)
{
    memset(s->pve_enemy, 0, sizeof s->pve_enemy);
    if (kinds) memcpy(s->pve_enemy, kinds, sizeof s->pve_enemy);
    s->pve_count = (u8)(count > 0 ? (count < 12 ? count : 12) : 0);
    s->pve_draw = draw;
    s->pve_seed = draw_seed;
}

u64 fsession_room_pack(const FSession *s) { return s->st.room.pack_set ? s->st.room.pack : s->content->pack_hash; }

// The pack a descriptor names, from this machine's store: NULL for none (0), and NULL with *missing for a pack it lacks.
static const SmPack *match_pack(const FSession *s, bool *missing)
{
    *missing = false;
    if (!s->st.desc.pack) return NULL;
    const SmPack *p = s->packs ? packstore_get(s->packs, s->st.desc.pack) : NULL;
    *missing = p == NULL;
    return p;
}

bool fsession_can_enter_match(const FSession *s)
{
    if (s->st.phase != SESSION_LOADING || s->st.timer > 1) return true;
    bool missing;
    match_pack(s, &missing);
    return lookup(s) != NULL && !missing;
}

s32 fsession_player_game(const FSession *s, s32 port)
{
    if (port < 0 || port >= SESSION_MAX_PLAYERS) return s->content->default_game;
    if (s->st.phase != SESSION_CSS && s->st.desc.slot[port].active) return s->st.desc.slot[port].game;
    return s->st.menus.game[port];
}

static size_t world_bytes(void) { return offsetof(World, entities) + (size_t)FSESSION_ENTITY_CAP * sizeof(Entity); }

// The Sim's step context for the current phase: bound to the match's assets in MATCH, idle
// otherwise. Context only: the World's bytes are untouched.
// The Sim's event sink: the presentation's, when it has one (FSessionPresent); every presenter's
// when there are several.
static void emit_all(void *user, const SimEvent *ev)
{
    FSession *s = user;
    for (s32 i = 0; i < FSESSION_PRESENTERS; i++)
        if (s->present[i].event) s->present[i].event(s->present[i].user, ev);
}

static void attach_events(FSession *s)
{
    s32 n = 0, last = 0;
    for (s32 i = 0; i < FSESSION_PRESENTERS; i++)
        if (s->present[i].event) n++, last = i;
    if (n <= 1) s->sim.events = (SimEventSink){ n ? s->present[last].event : NULL, n ? s->present[last].user : NULL };
    else s->sim.events = (SimEventSink){ emit_all, s };
}

// The mask a video-mask match's descriptor names, if it is the one this session has (sm_vmask.h).
static const VMask *match_vmask(const FSession *s)
{
    const MatchDesc *d = &s->st.desc;
    if (!d->vmask.on || !s->vmask || s->vmask->hash != vmask_rule_hash(&d->vmask)) return NULL;
    return s->vmask;
}

void fsession_set_vmask(FSession *s, const VMask *m) { s->vmask = m; }

static void bind(FSession *s)
{
    s->sim.entity_cap = FSESSION_ENTITY_CAP;
    s->sim.magic = SIM_MAGIC;
    // The match's assets; the results' live winner (reslive.h) stands on the flat copy of them (a function of the synced World.rules.results, so a snapshot
    // loaded into the covered end of a match or into the results binds the same).
    const bool live = (s->st.phase == SESSION_RESULTS || s->st.phase == SESSION_MATCH) && s->sim.world.rules.results;
    if (live && s->st.dh.on) s->sim.assets = lookup(s);   // (the day scene stands on the match's own stage)
    else if (live) {
        const MatchAssets *flat = reslive_flat(s, lookup(s));
        s->sim.assets = flat;
        s->sim.split_assets[0] = flat, s->sim.split_assets[1] = NULL;
    } else s->sim.assets = s->st.phase == SESSION_MATCH ? lookup(s) : NULL;
    if ((s->st.phase == SESSION_MATCH || (live && s->st.dh.on)) && s->sim.assets) sim_cycle_bind(&s->sim, s->sim.assets);   // (a stage cycle's stage in place)
    s->sim.vmask = s->st.phase == SESSION_MATCH && !live ? match_vmask(s) : NULL;
    {   // (the live winner keeps the match's pack: its World steps on under the same rules)
        bool missing;
        s->sim.pack = s->st.phase == SESSION_MATCH || live ? match_pack(s, &missing) : NULL;
    }
    // the players' input options (sm_inopts.h): the descriptor's, as begin_match bound them (a spectator's snapshot, a rollback)
    for (s32 p = 0; p < SM_MAX_PORTS; p++) {
        sim_set_input_opts(&s->sim, p, p < SESSION_MAX_PLAYERS && (s->st.phase == SESSION_MATCH || live) && s->st.desc.slot[p].active ? &s->st.desc.slot[p].input : NULL);
        sim_set_loadout(&s->sim, p, p < SESSION_MAX_PLAYERS && (s->st.phase == SESSION_MATCH || live) && s->st.desc.slot[p].active ? s->st.desc.slot[p].loadout : 0);
    }
    attach_events(s);
}

// A phase that loads opens the all-ready barrier (FRONTEND §3.10): every present stream reports again.
void fsession_open_barrier(FSession *s)
{
    s->st.room.ready = 0;
    s->st.room.load_cant = 0;
    s->st.room.barrier = s->st.room.present ? 1 : 0;
}

void fsession_start_loading(FSession *s, const MatchDesc *d)
{
    resactor_free(s);
    reslive_free(s);
    s->st.desc = *d;
    s->st.phase = SESSION_LOADING;
    s->st.phase_tick = s->st.tick;
    s->st.timer = FSESSION_LOAD_TICKS;
    sevent_clear(&s->st);   // (a special event's own launch sets its marks again)
    s->st.menus.paused = 0;
    s->st.menus.pause_owner = -1;
    fsession_open_barrier(s);
}

bool fsession_restart_match(FSession *s, const MatchDesc *d)
{
    if (s->st.phase != SESSION_MATCH) return false;
    memset(&s->sim.world, 0, world_bytes());
    fsession_start_loading(s, d);
    bind(s);
    return true;
}

void fsession_open_stage_select(FSession *s, const MatchDesc *d)
{
    s->st.desc = *d;
    s->st.phase = SESSION_STAGE;
    s->st.phase_tick = s->st.tick;
    s->st.timer = 0;
    s->st.menus.paused = 0;
    s->st.menus.pause_owner = -1;
    fsession_open_barrier(s);
    stagesel_open(&s->st, s->content);
    sevent_clear(&s->st);
    s->st.party.event = (u8)sevent_draw(&s->st, s->content, s->event_force);
}

void fsession_set_room(FSession *s, u8 present)
{
    s->st.room.present = present;
    s->st.room.ready = 0;
    s->st.room.load_cant = 0;
    s->st.room.barrier = 0;
}

bool fsession_barrier_waiting(const FSession *s)
{
    return s->st.room.barrier && fsession_barrier_missing(s) != 0 && (s->st.phase == SESSION_STAGE || s->st.phase == SESSION_LOADING || s->st.phase == SESSION_EVENT);
}

s32 fsession_barrier_kind(const FSession *s)
{
    if (!fsession_barrier_waiting(s)) return 0;
    return s->st.phase == SESSION_LOADING ? 2 : s->st.phase == SESSION_EVENT ? 3 : 1;
}

// A player who left the room, in a match: out as the stock rules put a player out (every body stops
// simulating, the port keeps its place in the order of elimination), marked DISCONNECTED. Its bodies
// go at once, whatever they were doing: a fighter it held is left to its own game's release (a gap
// the glitch policy accepts: FRONTEND §3.10).
static void remove_player(FSession *s, s32 p)
{
    World *w = &s->sim.world;
    MatchRules *r = &w->rules;
    MatchStats *m = &s->st.stats;
    m->gone |= (u8)(1u << p);
    if (!s->st.desc.slot[p].active || p >= SM_MAX_PORTS || r->out[p]) return;
    r->stocks[p] = 0;
    r->out[p] = 1;
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *e = &w->entities[i];
        if (e->fighter.port == p && (e->kind == SM_KIND_FIGHTER || e->kind == SM_KIND_DORMANT)) e->kind = SM_KIND_NONE;
    }
    m->out_order[p] = ++m->nout;
}

// The match boundary: bind the Sim to the descriptor's assets and put the fighters in play.
// A stage cycle's swap (sm_cycle.h): the descriptor's stage follows the stage in place, so what reads it (the stage's draw, its
// effects, its music, the HUD) shows the new one. Synced: a function of the World, inside the session's step.
static void cycle_desc_sync(FSession *s)
{
    const World *w = &s->sim.world;
    MatchDesc *d = &s->st.desc;
    if (!w->cycle.on || d->cycle.n < 2 || w->cycle.at >= d->cycle.n || !s->content) return;
    const s16 si = d->cycle.stage[w->cycle.at];
    if (si < 0 || si >= s->content->nstages || d->stage == si) return;
    fprintf(stderr, "stage cycle: session tick %llu (match tick %u): %s -> %s (%u bodies placed by their game since the start)\n", (unsigned long long)s->st.tick,
            (unsigned)w->tick, d->stage >= 0 && d->stage < s->content->nstages ? s->content->stages[d->stage].label : "?", s->content->stages[si].label,
            (unsigned)w->cycle.forced);
    d->stage = si;
    d->stage_game = (u8)s->content->stages[si].game;
}

static void begin_match(FSession *s)
{
    const MatchAssets *a = lookup(s);
    bool pack_missing;
    const SmPack *pack = match_pack(s, &pack_missing);
    if (!a || pack_missing) {
        // The driver let the session advance without the assets or the pack (fsession_can_enter_match).
        // Stay in LOADING: this peer's state now differs, and the desync check will say so.
        s->assets_missing = true;
        s->st.timer = 1;
        return;
    }
    s->assets_missing = false;
    // the pack's controller rules over the players' options (a pack that takes the buffer over: each Brawl player's buffer
    // in a pack), in the descriptor itself, so the state, a spectator's snapshot and the Sim all hold the resolved values
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) fsession_slot_apply_pack(&s->st.desc.slot[p], pack);
    const MatchDesc *d = &s->st.desc;
    sim_init(&s->sim, a, d->seed, FSESSION_ENTITY_CAP);
    sim_set_pack(&s->sim, pack);
    for (s32 p = 0; p < SESSION_MAX_PLAYERS && p < SM_MAX_PORTS; p++)   // (fixed for the match: the descriptor's, as every peer has it)
        if (d->slot[p].active) {
            sim_set_input_opts(&s->sim, p, &d->slot[p].input);
            sim_set_loadout(&s->sim, p, d->slot[p].loadout);
        }
    attach_events(s);
    SimSlot slots[SESSION_MAX_PLAYERS];
    s32 n = 0;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        if (!d->slot[p].active) continue;
        s32 chr = asset_char_for(a, fsession_sm_game(d->slot[p].game), d->slot[p].kind);
        if (chr < 0) continue;
        slots[n++] = (SimSlot){ (CharId)chr, p };
    }
    bool split = false;
    if (d->split && n >= 1 && a->side_b) {
        SplitRule rule = { d->split_rule[0], d->split_rule[1], d->split_rule[2], d->split_rule[3], d->split_rule[4] };
        bool pairs = true;
        for (s32 i = 0; i < n; i++) pairs &= d->rot[slots[i].port].n == 2;
        if (pairs) {
            // Half n Half: each player's own pair (its slot's fighter, then MatchDesc.rot's second one): any two fighters of any
            // games. The first pick is always the left stage's (side A) body and the second the right's (side B), for every player, so
            // the select screen's order is the screen's. A player starts on side A when it is an even-numbered player of the match
            // (the first, third, ...: as its first pick) and on side B when odd (as its second), so the line's two camps fill
            // alternately (research/crossgame.md §18.12)
            SplitPlayer pl[SESSION_MAX_PLAYERS];
            s32 ng = 0;
            bool ok = true;
            for (s32 i = 0; i < n && ok; i++) {
                const MatchRot *rt = &d->rot[slots[i].port];
                CharId ch[2];
                for (s32 j = 0; j < 2; j++) {
                    const s32 c = asset_char_for(a, fsession_sm_game(rt->game[j]), rt->kind[j]);
                    if (c < 0) ok = false;
                    ch[j] = (CharId)(c < 0 ? 0 : c);
                }
                if (!ok) break;
                const u8 home = (u8)(i & 1);
                pl[ng].port = slots[i].port;
                pl[ng].chr[0] = ch[0], pl[ng].chr[1] = ch[1];
                pl[ng].home = home;
                ng++;
            }
            if (ok) split = split_start_players(&s->sim, pl, ng, rule);
        } else if (n == 2) {
            // a split match (sm_split.h) from --split: the first player's fighter is side A's, the second's side B's; each gets both
            split = split_start(&s->sim, slots[0].port, slots[0].chr, slots[1].port, slots[1].chr, rule);
        }
        if (!split) fprintf(stderr, "fsession: the split match couldn't start (research/crossgame.md §18)\n");
        else {
            const SessionContent *c = s->content;
            fprintf(stderr, "fsession: split match: side A %s (stage %d), side B %s (stage %d)\n",
                    d->stage >= 0 && d->stage < c->nstages ? c->stages[d->stage].label : "?", d->stage,
                    d->split_stage >= 0 && d->split_stage < c->nstages ? c->stages[d->split_stage].label : "?", d->split_stage);
        }
    }
    if (!split) sim_start_match(&s->sim, slots, n);
    // the double-fruit testbed: a partner copy for each flagged player (ARCHITECTURE §2.9)
    for (s32 i = 0; i < n && !split; i++)
        if (d->slot[slots[i].port].flags & MSLOT_PARTNER) sim_add_partner(&s->sim, slots[i].port);
    // the hybrid players: their donors, dormant (sm_hybrid.h, research/crossgame.md §19)
    for (s32 i = 0; i < n && !split; i++) {
        const HybridDef *hd = &d->hybrid[slots[i].port];
        char herr[200];
        if (hd->on && !hybrid_start(&s->sim, slots[i].port, hd, herr, sizeof herr)) fprintf(stderr, "fsession: %s\n", herr);
    }
    // a to-the-beat match: each player's rotation, dormant, then the beat (sm_beat.h, research/crossgame.md §20)
    if (d->beat.on && !split) {
        for (s32 i = 0; i < n; i++) {
            s32 p = slots[i].port;
            const MatchRot *rt = &d->rot[p];
            if (rt->n < 2) continue;
            char berr[200];
            if (d->hybrid[p].on) {
                fprintf(stderr, "fsession: beat: P%d is a hybrid: no rotation (research/crossgame.md §20.5)\n", (int)p + 1);
                continue;
            }
            CharId chr[MATCH_ROT_MAX];
            s32 nr = 0;
            bool ok = true;
            for (s32 j = 1; j < rt->n && j < MATCH_ROT_MAX; j++) {
                s32 c = asset_char_for(a, fsession_sm_game(rt->game[j]), rt->kind[j]);
                if (c < 0) ok = false;
                else chr[nr++] = (CharId)c;
            }
            if (!ok) fprintf(stderr, "fsession: beat: P%d's rotation isn't all in the match's assets\n", (int)p + 1);
            else if (!beat_add_rotation(&s->sim, p, chr, nr, berr, sizeof berr)) fprintf(stderr, "fsession: %s\n", berr);
        }
        beat_start(&s->sim, d->beat);
    }
    // the debug PvE enemies (FSession.pve_enemy): Brawl's Subspace enemies around the fighters, spawned after every fighter is in play
    if (s->pve_enemy[0] && s->pve_count && !split) {
        s32 kinds[255];
        s32 made = brawl_enemies_spawn(&s->sim.world, s->pve_enemy, s->pve_count, s->pve_draw, s->pve_seed, kinds);
        char list[512] = "";
        for (u32 i = 0; i < s->pve_count; i++) {
            const char *nm = NULL;
            for (u32 n = 0; kinds[i] >= 0 && kBrawlEnemyNames[n].name && !nm; n++)
                if (kBrawlEnemyNames[n].kind == kinds[i]) nm = kBrawlEnemyNames[n].name;
            size_t at = strlen(list);
            if (nm) snprintf(list + at, sizeof list - at, "%s%s", i ? "," : "", nm);
            else snprintf(list + at, sizeof list - at, kinds[i] >= 0 ? "%sk%d" : "%s-", i ? "," : "", (int)kinds[i]);
        }
        if (s->pve_draw)
            fprintf(stderr, "pve: %d of %d Subspace enemies in play, drawn from %u kinds (match seed %u, draw seed %u): %s\n", (int)made, (int)s->pve_count,
                    (unsigned)ben_list_len(s->pve_enemy), (unsigned)s->sim.world.rules.seed, (unsigned)s->pve_seed, list);
        else fprintf(stderr, "pve: %d of %d Subspace enemies in play: %s\n", (int)made, (int)s->pve_count, list);
    }
    // the debug boss (FSession.boss_kind): Master Hand, Crazy Hand or both, after every fighter is in play (port 7: no player owns it)
    if (s->boss_kind && !split) {
        s32 bk[2], nb = melee_boss_kinds(s->boss_kind, bk);
        CharId bc[2] = { 0, 0 };
        bool have = nb > 0;
        for (s32 b = 0; b < nb; b++) {
            s32 c = asset_char_for(a, SM_GAME_MELEE, bk[b]);
            have &= c >= 0;
            bc[b] = (CharId)(c < 0 ? 0 : c);
        }
        Entity *boss = have ? melee_boss_start(&s->sim.world, s->boss_kind, bc, s->boss_level, s->boss_hp) : NULL;
        fprintf(stderr, "boss: %s (level %d, stamina %d)\n", boss ? "in play" : "could not start", (int)s->boss_level, (int)melee_boss_hp(&s->sim.world, NULL));
    }
    sim_rules_enable(&s->sim, d->stocks ? d->stocks : FSESSION_STOCKS);
    sim_set_tiebreak(&s->sim, d->tiebreak, d->seed);
    // the cross-game rules (sim_rules_enable keeps them; set after it like the tiebreak)
    MatchRules *r = &s->sim.world.rules;
    r->xg_hitlag = d->xg[CSS_XG_HITLAG];
    r->xg_ledge_trump = d->xg[CSS_XG_LEDGE_TRUMP];
    r->xg_size = d->xg[CSS_XG_SIZE];
    r->xg_grab_priority = d->xg[CSS_XG_GRAB_PRIORITY];
    r->wide = d->wide;   // (the room theme's wide rule: sm_wide.h)
    r->pve = d->pve;     // (the Subspace Army: GameModule.pve_step)
    // a video-mask match (sm_vmask.h, research/crossgame.md §21): its rotations are each player's white and black
    // fighters; the mask places its rectangle by the stage's scale (xgame.size, set above)
    if (d->vmask.on && d->beat.on && d->beat.mode == SM_BEAT_VIDEO && !split) {
        const VMask *vm = match_vmask(s);
        if (!vm)
            fprintf(stderr, "fsession: videomask: the descriptor's mask %016llx isn't this session's: every point reads white\n",
                    (unsigned long long)vmask_rule_hash(&d->vmask));
        vmask_start(&s->sim, vm, d->vmask);
    }
    // the match start: the fighters' entrances and the stage's game's countdown (sm_start.h)
    if (!(s->content && (s->content->flags & SESSION_CONTENT_NO_COUNTDOWN))) sim_countdown_enable(&s->sim);
    // a stage cycle (sm_cycle.h, research/crossgame.md §23): the schedule from the countdown's GO; the descriptor's stage is the first's
    if (d->cycle.n >= 2 && !split) {
        if (!sim_cycle_enable(&s->sim, d->cycle.n, d->cycle.every, d->cycle.defer))
            fprintf(stderr, "fsession: the stage cycle couldn't start (%d stages, the assets hold %u more)\n", (int)d->cycle.n, (unsigned)a->ncycle);
        cycle_desc_sync(s);
    }
    memset(&s->st.stats, 0, sizeof s->st.stats);
    memset(&s->st.dh, 0, sizeof s->st.dh);
    kf_log_reset(&s->st.kills);
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) cpu_reset(&s->st.cpu[p]);
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        s->st.stats.last_hit[p] = -1;
        s->st.stats.nplayers += d->slot[p].active;
    }
    s->st.phase = SESSION_MATCH;
    s->st.phase_tick = s->st.tick;
    s->st.timer = 0;
    s->st.end_kind = VTE_ENGINE;
    s->st.end_full = s->st.end_lead = 0;
    closeup_clear(&s->st);
    s->st.cine_end = 0;
    s->st.cine_ran = 0;
    memset(s->st.hit_tick, 0, sizeof s->st.hit_tick);
    memset(s->st.hit_stop, 0, sizeof s->st.hit_stop);
    memset(s->st.hit_body, 0xFF, sizeof s->st.hit_body);
    memset(s->st.hit_by, 0xFF, sizeof s->st.hit_by);
    s->st.match_count++;
    s->st.room.barrier = 0;
    s->st.party.done = 0;
    // A player who left while it loaded is out from the start (the descriptor, and so the assets, keep it).
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
        if ((s->st.room.gone >> p) & 1u) remove_player(s, p);
}

// --- the tick ----------------------------------------------------------------------------------

// --- content changes ---------------------------------------------------------------------------

// The cell showing the same fighter in another content: by canonical fighter, else (no manifest entry)
// by the game's own kind in any game the cell has; -1 when `to` lacks it. `game`: the player's game, which a
// slices cell in `to` must be of (FRONTEND §3.13: the layouts may differ, a content change may switch them).
static s32 same_cell(const SessionContent *from, s32 cell, const SessionContent *to, s32 game)
{
    if (cell < 0 || cell >= from->ncells) return -1;
    s32 fi = from->cells[cell].fighter;
    for (s32 i = 0; i < to->ncells; i++)
        if (fi >= 0 && to->cells[i].fighter == fi && (to->cells[i].game < 0 || to->cells[i].game == game)) return i;
    if (fi >= 0) return -1;
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        s32 e = from->cells[cell].entry[g];
        if (e < 0 || (session_css_slices(to) && g != game)) continue;
        for (s32 i = 0; i < to->ncells; i++) {
            s32 e2 = to->cells[i].entry[g];
            if (e2 < 0) continue;
            if (to->roster[e2].kind == from->roster[e].kind) return i;
        }
    }
    return -1;
}

// The costume of `to`'s entry e2 that is costume k of `from`'s entry e (the same slot), 0 if none.
static s32 same_costume(const SessionContent *from, s32 e, s32 k, const SessionContent *to, s32 e2)
{
    if (e < 0 || e2 < 0) return 0;
    SessionCostume a = session_costume(from, e, k);
    for (s32 j = 0; j < to->roster[e2].ncostumes; j++) {
        SessionCostume b = session_costume(to, e2, j);
        if (b.slot == a.slot) return j;
    }
    return 0;
}

void session_menus_remap(MenuState *m, const SessionContent *from, const SessionContent *to)
{
    s32 mario = session_cell_find(to, "mario");
    if (mario < 0) mario = 0;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        s32 e0 = css_pick_entry(m, from, p);
        if (m->game[p] >= MGAME_COUNT || !(to->games & (1u << m->game[p]))) m->game[p] = (u8)to->default_game, m->ready[p] = 0;
        s32 cell = same_cell(from, m->pick[p], to, m->game[p]);
        if (cell < 0) cell = mario, m->ready[p] = 0;
        m->pick[p] = (s16)cell;
        if (session_cell_game(to, cell) >= 0) m->game[p] = (u8)session_cell_game(to, cell);   // a slices cell is its game's
        s32 e = css_pick_entry(m, to, p);
        if (m->costume[p] >= 0) m->costume[p] = (s8)same_costume(from, e0, m->costume[p], to, e);   // (the default stays)
        if (m->ready[p] && (e < 0 || !to->roster[e].ok)) m->ready[p] = 0;
        css_cursor_to_cell(m, to, p, cell);   // the grid may have moved: the cursor stays on its fighter
    }
    s32 st = -1;
    if (m->stage >= 0 && m->stage < from->nstages)
        for (s32 i = 0; i < to->nstages && st < 0; i++)
            if (to->stages[i].game == from->stages[m->stage].game && to->stages[i].gkind == from->stages[m->stage].gkind && to->stages[i].ok)
                st = i;
    m->stage = (s16)(st >= 0 ? st : to->default_stage[to->default_game]);
    if (m->css_phase != CSS_SELECT) m->css_phase = CSS_SELECT;   // re-armed by css_step when everyone is still locked
}

static const SessionContent *epoch_content(const FSession *s, u32 e)
{
    const FSessionEpoch *x = &s->epochs[e % FSESSION_EPOCHS];
    return x->c && x->epoch == e ? x->c : NULL;
}

void fsession_schedule_content(FSession *s, const SessionContent *c, u32 epoch, u64 at_tick)
{
    if (!c || !epoch) return;
    s->epochs[epoch % FSESSION_EPOCHS].c = c;
    s->epochs[epoch % FSESSION_EPOCHS].epoch = epoch;
    s->epochs[epoch % FSESSION_EPOCHS].at_tick = at_tick;
}

// Start of a step: a scheduled content change takes effect on the first tick at or after its tick that
// begins in the character select (deterministic: the state and the schedule decide).
static void content_step(FSession *s)
{
    u32 e = s->st.content_epoch + 1;
    const SessionContent *from = epoch_content(s, s->st.content_epoch), *to = epoch_content(s, e);
    if (from && to && s->st.phase == SESSION_CSS && s->st.tick >= s->epochs[e % FSESSION_EPOCHS].at_tick) {
        session_menus_remap(&s->st.menus, from, to);
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) { // (the stage select's picks, by (game, stage id))
            s16 *sp = &s->st.stagesel.pick[p];
            s32 st = -1;
            for (s32 i = 0; *sp >= 0 && *sp < from->nstages && i < to->nstages && st < 0; i++)
                if (to->stages[i].game == from->stages[*sp].game && to->stages[i].gkind == from->stages[*sp].gkind) st = i;
            if (st < 0) s->st.stagesel.locked[p] = 0;
            *sp = (s16)st;
        }
        // the room's theme, by its id (the new content's first theme when it doesn't have it)
        PartyState *pa = &s->st.party;
        u64 tid = pa->theme < from->nthemes ? from->themes[pa->theme].id : 0;
        pa->theme = to->nthemes ? (u8)to->theme_first : (u8)PARTY_NONE;
        for (s32 i = 0; i < to->nthemes && tid; i++)
            if (to->themes[i].id == tid) pa->theme = (u8)i;
        u64 nid = pa->next_theme < from->nthemes ? from->themes[pa->next_theme].id : 0;   // (and the next one, dropped
        pa->next_theme = (u8)PARTY_NONE;                                                 // when the new content lacks it)
        for (s32 i = 0; i < to->nthemes && nid; i++)
            if (to->themes[i].id == nid) pa->next_theme = (u8)i;
        {   // the rotation's ticked and played themes, by id (the host's next frame restates its ticks for the new content)
            const u32 al = party_rot_u32(pa->rot_allow), pl = party_rot_u32(pa->rot_played);
            u32 nal = 0, npl = 0;
            for (s32 i = 0; i < from->nthemes && i < 24; i++)
                for (s32 k = 0; k < to->nthemes && k < 24; k++)
                    if (to->themes[k].id == from->themes[i].id) {
                        if (al >> i & 1u) nal |= 1u << k;
                        if (pl >> i & 1u) npl |= 1u << k;
                    }
            party_rot_put(pa->rot_allow, nal);
            party_rot_put(pa->rot_played, npl);
        }
        s->st.content_epoch = e;
        s->switched_at = s->st.tick;
        s->switched_epoch = e;
    }
    const SessionContent *c = epoch_content(s, s->st.content_epoch);
    if (c) s->content = c;
}

void fsession_init(FSession *s, const SessionContent *c, FSessionAssets assets, u32 seed)
{
    KfStore *kf = s->kf;   // (the poses' store outlives a re-init: emptied, not leaked)
    reslive_free(s);
    memset(s, 0, sizeof *s);
    s->kf = kf;
    kf_store_clear(kf);
    s->content = c;
    s->epochs[0].c = c;
    s->assets = assets;
    s->st.phase = SESSION_CSS;
    s->st.seed = seed;
    s->st.room.night = (c->flags & SESSION_CONTENT_NIGHT) != 0;   // (the host's choice at the room's making: later ones are night frames)
    sm_inrule_init(&s->st.inrule, SM_INRULE_NEW_ROOM);   // (a new room's input rules: research/ui/controls_plan.md §2)
    PartyState *pa = &s->st.party;
    pa->theme = c->nthemes ? (u8)c->theme_first : (u8)PARTY_NONE;
    pa->next_theme = (u8)PARTY_NONE;
    pa->picker = pa->chooser = -1;
    pa->track = PARTY_TRACK_GAME;   // (a match set up without the stage select plays its stage's own music)
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) s->st.stagesel.pick[p] = -1;
    css_open(&s->st.menus, c);
    s->st.menus.theme_costume = party_theme_costume(&s->st, c);
    s->st.menus.hnh = party_hnh(&s->st, c);
    bind(s);
}

void fsession_free(FSession *s)
{
    if (!s) return;
    for (s32 i = 0; i < FSESSION_PRESENTERS; i++) {   // (each presenter lets go first: FSessionPresent.gone)
        const FSessionPresent p = s->present[i];
        if (p.user && p.gone) p.gone(p.user, s);
    }
    reslive_free(s);
    kf_store_free(s->kf);
    s->kf = NULL;
}

// Granted seats take effect (FRONTEND §3.11): the lanes join the room on the character select, never
// in a match. Their panels start empty; the new player joins the select screen like anyone.
static void seat_apply(FSession *s)
{
    RoomState *r = &s->st.room;
    r->present |= r->seat;
    r->seat = 0;
}

static void return_to_css(FSession *s)
{
    resactor_free(s);
    reslive_free(s);
    seat_apply(s);
    s->st.phase = SESSION_CSS;
    s->st.phase_tick = s->st.tick;
    s->st.timer = 0;
    s->st.menus.css_phase = CSS_SELECT;
    s->st.menus.paused = 0;
    s->st.menus.pause_owner = -1;
    for (s32 i = 0; i < SESSION_MAX_PLAYERS; i++) {   // the humans unlocked; the CPUs stay on their fighters
        s->st.menus.ready[i] = css_is_cpu(&s->st.menus, i);
        s->st.menus.carry[i] = -1;
    }
    s->st.room.barrier = 0;
    PartyState *pa = &s->st.party;   // any popup ends with the screen it was on
    pa->popup = PARTY_POPUP_NONE;
    pa->chooser = -1;
    pa->locked = 0;
    pa->timer = 0;
    pa->done = 0;
    // the theme drawn or chosen over the results takes over now: the results were the match's
    if (pa->next_theme != PARTY_NONE) pa->theme = pa->next_theme;
    pa->next_theme = (u8)PARTY_NONE;
    memset(&s->sim.world, 0, world_bytes());
    bind(s);
}

// Centred text in a UI face, by the face's fixed width estimate (cap height h per character: Michroma 1.6, Rajdhani 1.0).
static void face_center(UiDrawList *dl, u32 face, f32 y, f32 h, u32 col, const char *t)
{
    const f32 tw = (face == UI_FACE_TITLE ? 1.6F : 1.0F) * (f32)strlen(t) * h;
    uidl_text_face(dl, face, (UI_SPACE_W - tw) * 0.5F, y, h, col, t);
}

static void loading_step(FSession *s)
{
    const SessionContent *c = s->content;
    const MatchDesc *d = &s->st.desc;
    UiDrawList *dl = &s->dl;
    // The loading screen (the app draws its own over it, main.c loading_build; this is what a tool or a peer without
    // that view sees) in the UI's type. The match's "READY" is the stage game's own countdown sign now (app/readygo.h).
    // A synced list: the widths are the faces' fixed estimates (css.c face_w), never the app's measured ones.
    uidl_rect(dl, 0.0F, 0.0F, UI_SPACE_W, UI_SPACE_H, ui_rgba(14, 14, 24, 255));
    face_center(dl, UI_FACE_TITLE, 52.0F, 13.0F, ui_rgba(235, 235, 245, 255), "LOADING");
    char buf[64];
    bool st_ok = d->stage >= 0 && d->stage < c->nstages;
    face_center(dl, UI_FACE_BODY, 76.0F, 8.0F, ui_rgba(235, 235, 245, 255), st_ok ? c->stages[d->stage].label : "?");
    face_center(dl, UI_FACE_BODY, 87.0F, 4.5F, ui_rgba(160, 165, 185, 255), st_ok ? session_game_label(c->stages[d->stage].game) : "?");
    s32 n = 0, at[SESSION_MAX_PLAYERS];
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
        if (d->slot[p].active) at[n++] = p;
    for (s32 i = 0; i < n; i++) {
        snprintf(buf, sizeof buf, "P%d  %s", (int)at[i] + 1, session_slot_label(c, &d->slot[at[i]]));
        const f32 cx = 0.5F * UI_SPACE_W + ((f32)i - 0.5F * (f32)(n - 1)) * 58.0F, th = 4.5F;
        uidl_text_face(dl, UI_FACE_BODY, cx - 0.5F * (f32)strlen(buf) * th, 104.0F, th, ui_player_color(at[i]), buf);
    }
    if (!s->st.room.barrier) { // no barrier (tools, tests): the fixed window, the driver holds the binding tick
        if (--s->st.timer == 0) begin_match(s);
        return;
    }
    // The barrier: at least the window, then the first tick with every present stream ready.
    if (s->st.timer > 1) {
        s->st.timer--;
        return;
    }
    if (fsession_barrier_missing(s)) {
        fsession_emit_waiting(&s->st, 120.0F, dl);
        return;
    }
    s->st.timer = 0;
    if (s->st.room.load_cant) {   // a machine can't load it (its game's files or its cache): back to the select screen, every player still locked
        s->st.room.load_cant = 0;
        s->st.phase = SESSION_CSS;
        s->st.menus.css_phase = CSS_READY;
        s->st.phase_tick = s->st.tick;
        s->st.room.barrier = 0;
        return;
    }
    begin_match(s);
}

void fsession_emit_waiting(const FsState *st, f32 y, UiDrawList *dl)
{
    u8 miss = (u8)(st->room.present & ~st->room.ready);
    if (!st->room.barrier || !miss) return;
    char buf[64] = "WAITING FOR";
    for (s32 p = 0; p < 8; p++) {
        if (!((miss >> p) & 1u)) continue;
        size_t at = strlen(buf);
        snprintf(buf + at, sizeof buf - at, "  P%d", (int)p + 1);
    }
    uidl_text(dl, (UI_SPACE_W - uidl_text_w(buf, 5.0F)) * 0.5F, y, 5.0F, ui_rgba(240, 200, 90, 255), buf);
}

// The synced pause (START pauses everyone on the same tick); its menu is ui/pausemenu.c.
static void pause_step(FSession *s, const PadFrame *in)
{
    MenuState *m = &s->st.menus;
    if (!m->paused) {
        // the MLG final blow runs to its song: no pause before the resume (ui/mlgcine.h; the clock's tick is the session's, a pause would stop it)
        if (s->st.closeup && s->st.closeup_kind == VTC_MLG && s->st.closeup < mlgcine_start(MLG_RESUME) + 1u) return;
        for (s32 i = 0; i < SESSION_MAX_PLAYERS; i++) {
            if (!s->st.desc.slot[i].active || mslot_cpu(&s->st.desc.slot[i]) || ((s->st.room.gone >> i) & 1u) || !(ui_pressed(m, in, i) & PAD_START))
                continue;
            m->paused = 1;
            m->pause_owner = (s8)i;
            pausemenu_open(m);
            pausecam_open(m, &s->sim.world, i);   // the pause camera on the pauser (pausecam.h)
            break; // lowest stream index wins a same-tick press
        }
        if (!m->paused) return;
    } else {
        s32 o = m->pause_owner;
        if (o < 0 || o >= SESSION_MAX_PLAYERS || ((s->st.room.gone >> o) & 1u)) { // its owner left: play on
            m->paused = 0;
            m->pause_owner = -1;
            return;
        }
        PauseOutcome r = pausemenu_step(m, &in[o], ui_pressed(m, in, o), pausemenu_has_lab(s->networked));
        if (r == PAUSE_RESUME) {
            m->paused = 0;
            m->pause_owner = -1;
            return;
        }
        if (r == PAUSE_QUIT) {
            s->st.phase = SESSION_CSS; // fsession_step finishes the return
            return;
        }
        pausecam_step(m, &s->sim.world, &in[o], ui_pressed(m, in, o));   // the rest of the owner's pad turns the camera
    }
    PauseCamParams pc;
    pausecam_params(&s->sim.world, m->pcam_target, &pc);
    pausemenu_draw(m, &s->dl, s->lab_shown, (s32)s->pause_hover - 1, pc.pan_speed > 0.0F, pausemenu_has_lab(s->networked));
}

// Fighters still in (stock rules). With two or more starters and one or none left, the game is decided.
static bool game_decided(const FSession *s)
{
    const World *w = &s->sim.world;
    s32 started = 0, in = 0;
    bool ending = false;   // an eliminated body still in its game's last-stock flow before the game's GAME! (GameModule.last_stock_ending)
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        if (!s->st.desc.slot[p].active) continue;
        started++;
        in += !w->rules.out[p];
        const Entity *e = w->rules.out[p] && p < SM_MAX_PORTS ? player_active_c(w, p) : NULL;
        const GameModule *g = e && e->kind == SM_KIND_FIGHTER ? entity_game(w, e) : NULL;
        ending |= g && g->last_stock_ending && g->last_stock_ending(w, e);
    }
    if (ending) return false;
    // a boss fight: decided when the boss's defeat has played out (the players won) or no player is left (they lost)
    s32 phase = melee_boss_phase(w);
    if (phase != MELEE_BOSS_NONE) return phase == MELEE_BOSS_OVER || (started >= 1 && in == 0);
    // the Tabuu fight: as a boss fight, decided when his defeat has played out or no player is left
    if (w->rules.pve == SM_PVE_TABUU) return brawl_boss_phase(w, NULL, NULL) == BRAWL_BOSS_OVER || (started >= 1 && in == 0);
    // the Subspace Army: the players are on one side, the match is over when every one of them is out
    if (w->rules.pve) return started >= 1 && in == 0;
    return started >= 2 && in <= 1;
}

s32 fsession_credit_port(const World *w, const HitEvent *ev)
{
    s32 f = ev->owner;
    if (f < 0 || f >= w->nentities || !fsession_body_entity(&w->entities[f])) return -1;
    return w->entities[f].fighter.port;
}

s32 fsession_attacker_port(const World *w, s32 i)
{
    if (i < 0 || i >= w->nentities) return -1;
    const Entity *e = &w->entities[i];
    // An article's owner may itself be an article (a projectile's split): follow a few links.
    // world_entity only reads; it takes a mutable World for the sim's own callers.
    for (s32 depth = 0; e && depth < 4 && (e->kind == SM_KIND_ARTICLE || e->kind == SM_KIND_ITEM); depth++)
        e = world_entity((World *)w, e->link.owner);
    return e && fsession_body_entity(e) ? e->fighter.port : -1;
}

// The attacker a fighter body's damage last came from, in its game's own terms (SSB64's
// fp->damage_player, Melee's dmg.x1868_source), as a port; -1 none or not a game that keeps it.
static s32 body_source_port(const World *w, const Entity *e)
{
    s32 a;
    if (e->game == SM_GAME_SSB64) a = ((const SSB64Ext *)e->game_ext)->damage_player;
    else if (e->game == SM_GAME_MELEE) a = melee_cext(e)->h.source;
    else return -1;
    if (e->game == SM_GAME_MELEE && a >= 0 && (a >= w->nentities || !fsession_body_entity(&w->entities[a]))) return -1;
    return fsession_attacker_port(w, a);
}

// Who each fighter last took a hit from, read before the step: a KO in the step is credited to it.
// SSB64 credits fp->damage_player when a fighter dies (the respawn in the same step clears it);
// Melee the attacker its damage last came from (dmg.x1868_source, MeleeHit.source). Brawl's is the
// last step's damage events (World.hitlog, which a step only clears when the next one starts): the
// module keeps the last hit's attacker (BrawlExt.dmg) but a respawn's reset leaves it at entity 0.
// A hit by an article scores for its owner. The article is usually gone by the next step (a laser
// ends on its hit), so its hits are taken from the last step's hit events, whose HitEvent.owner is
// the fighter the article was credited to at the hit (sm_article.h: a reflected shot's is the
// reflector's), in every game; a source that names an article slot (Melee's dmg.x1868_source names
// the item itself) is then left alone.
static void track_hits(FSession *s)
{
    const World *w = &s->sim.world;
    for (u32 i = 0; i < w->hitlog.n; i++) {
        const HitEvent *ev = &w->hitlog.ev[i];
        if (ev->victim < 0 || ev->victim >= w->nentities || ev->attacker < 0) continue;
        const Entity *v = &w->entities[ev->victim];
        s32 p = v->fighter.port;
        // the stock's credit: hits on the player's active body (a partner's own KO: track_kos)
        if (v->kind != SM_KIND_FIGHTER || p < 0 || p >= SESSION_MAX_PLAYERS || !player_is_active(w, v)) continue;
        // the attacker's slot may have been freed in the step (an article that ended on its hit)
        bool article = ev->attacker >= w->nentities || w->entities[ev->attacker].kind != SM_KIND_FIGHTER;
        s32 ap;
        if ((v->game == SM_GAME_BRAWL || v->game == SM_GAME_SM4SH || v->game == SM_GAME_ULTIMATE) && ev->kind == SM_HEV_DAMAGE)
            ap = fsession_credit_port(w, ev);
        else if (article && ev->kind == SM_HEV_HIT)
            ap = fsession_credit_port(w, ev);   // an article's hit (a laser's may have no knockback: no damage event)
        else continue;
        s->st.stats.last_hit[p] = (s8)(ap >= 0 && ap < SESSION_MAX_PLAYERS ? ap : -1);
    }
    for (s32 i = 0; i < w->nentities; i++) {
        const Entity *e = &w->entities[i];
        s32 p = e->fighter.port;
        if (e->kind != SM_KIND_FIGHTER || p < 0 || p >= SESSION_MAX_PLAYERS || !player_is_active(w, e)) continue;
        s32 a;
        if (e->game == SM_GAME_SSB64) a = ((const SSB64Ext *)e->game_ext)->damage_player;
        else if (e->game == SM_GAME_MELEE) a = melee_cext(e)->h.source;
        else continue;
        // An article (a slot past the fighters, maybe freed and trimmed off nentities since):
        // credited from its hit event above.
        if (e->game == SM_GAME_MELEE && a >= 0 && (a >= w->nentities || !fsession_body_entity(&w->entities[a]))) continue;
        // A player with several fighters of several games (a split's twin, a to-the-beat rotation): a body that woke
        // after a hit by another game's fighter names none (the swap carries only SSB64's and Melee's: SplitWake.source);
        // the player's last attacker stands (research/crossgame.md §20.4.1).
        if (a < 0 && (w->split.on || w->beat.on) && w->players[p].n > 1) continue;
        s32 ap = fsession_attacker_port(w, a);
        s->st.stats.last_hit[p] = (s8)(ap >= 0 && ap < SESSION_MAX_PLAYERS ? ap : -1);
    }
}

// The kill frames' candidates (killframe.h), after a step of play: this tick's fighters into the poses' ring, then
// every hit the step logged on a player's active body by another player: its pose (KF_PREHIT_TICKS before) becomes the
// victim's candidate from that attacker and the attacker's last landed hit, and is copied out of the ring. The log is
// synced (FsState.kills); the store is presentation and changes nothing the session computes.
static void track_kill_frames(FSession *s)
{
    const World *w = &s->sim.world;
    if (!s->kf) s->kf = kf_store_new();
    if (s->kf) kf_store_capture(s->kf, w, s->st.match_count), kf_store_due(s->kf, s->st.match_count, w->tick, &s->st.kills);   // (the AFTER poses due now)
    const u32 pose = kf_pose_tick(w->tick);
    if (!pose) return;
    for (u32 i = 0; i < w->hitlog.n; i++) {
        const HitEvent *ev = &w->hitlog.ev[i];
        if (!((ev->kind == SM_HEV_HIT && !ev->mute) || ev->kind == SM_HEV_DAMAGE)) continue;
        if (ev->victim < 0 || ev->victim >= w->nentities) continue;
        const Entity *v = &w->entities[ev->victim];
        s32 p = v->fighter.port;
        if (v->kind != SM_KIND_FIGHTER || p < 0 || p >= SESSION_MAX_PLAYERS || !player_is_active(w, v)) continue;
        s32 ap = fsession_credit_port(w, ev);
        if (ap < 0 || ap >= SESSION_MAX_PLAYERS || ap == p) continue;
        kf_log_hit(&s->st.kills, ap, p, pose);
        if (s->kf) kf_store_hit(s->kf, s->st.match_count, w->tick, &s->st.kills);   // its BEFORE and IMPACT poses, its AFTER scheduled
    }
}

static void track_kos(FSession *s, const u16 *kos_before, const u8 *out_before, const u16 *body_kos_before,
                      const s8 *body_hit_before)
{
    const MatchRules *r = &s->sim.world.rules;
    MatchStats *m = &s->st.stats;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        // A partner KO'd (no stock lost): Melee still scores it for the attacker (ftCo_800D34E0:
        // Player_UpdateKOsBySlot); the partner's own last attacker, as it stood before the step.
        if (r->body_kos[p] > body_kos_before[p]) {
            s32 by = body_hit_before[p];
            if (by >= 0 && by != p) m->kos[by] = (u16)(m->kos[by] + (r->body_kos[p] - body_kos_before[p]));
        }
        if (r->kos[p] > kos_before[p]) {
            u16 n = (u16)(r->kos[p] - kos_before[p]);
            m->falls[p] = (u16)(m->falls[p] + n);
            s32 by = m->last_hit[p];
            if (by >= 0 && by != p) m->kos[by] = (u16)(m->kos[by] + n);
            else m->sds[p] = (u16)(m->sds[p] + n);
            kf_log_ko(&s->st.kills, p, by >= 0 && by != p ? by : -1);   // the killing hit's candidate: a kill frame of by's
            m->last_hit[p] = -1;
        }
    }
    // Eliminations on one tick are a tie. Faithful: port order (the lower port counts as out first
    // and places lower; SSB64's results rank a simultaneous KO P4 1st .. P1 4th the same way). The
    // tiebreak rule may draw the order instead (research/port_priority.md).
    const World *w = &s->sim.world;
    s32 newly[SESSION_MAX_PLAYERS], n = 0;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
        if (r->out[p] && !out_before[p]) newly[n++] = p;
    for (s32 i = 1; i < n; i++)   // insertion sort by (key, port)
        for (s32 j = i; j > 0; j--) {
            u32 ka = sm_tiebreak_key(w, SM_TIE_KO, newly[j - 1]), kb = sm_tiebreak_key(w, SM_TIE_KO, newly[j]);
            if (ka < kb || (ka == kb && newly[j - 1] < newly[j])) break;
            s32 t = newly[j - 1];
            newly[j - 1] = newly[j];
            newly[j] = t;
        }
    for (s32 i = 0; i < n; i++) m->out_order[newly[i]] = ++m->nout;
}

// --- the results' live winner (reslive.h) ---------------------------------------------------------------------------------------------

// $SM_RES_SANDBOX=1 (DEVELOPMENT ONLY, read once): no handoff, the results' winner is the old one-fighter sandbox (resactor.h), to compare the two.
static s32 s_res_sandbox_override = -1;   // (tests: fsession_debug_results_sandbox; -1: the environment's)
void fsession_debug_results_sandbox(s32 mode) { s_res_sandbox_override = mode; }
static bool res_sandbox_only(void)
{
    if (s_res_sandbox_override >= 0) return s_res_sandbox_override == 1;
    static s32 v = -1;
    if (v < 0) {
        const char *e = getenv("SM_RES_SANDBOX");
        v = e && atoi(e) != 0;
    }
    return v == 1;
}

// The port that won, from the latched elimination order: the first joined player nobody put out (open_results' rule, before it writes the places).
static s32 match_winner(const FSession *s)
{
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
        if (s->st.desc.slot[p].active && !s->st.stats.out_order[p]) return p;
    return -1;
}

// the results' narrator's ticks (results_narrate): the "the winner is" line and the name, by the winner's game
static const u16 kNarrateTicks[MGAME_COUNT][2] = {
    [MGAME_SSB64] = { 81, 210 }, [MGAME_MELEE] = { 2, 154 }, [MGAME_BRAWL] = { 2, 154 },
    [MGAME_SM4SH] = { 2, 154 },  [MGAME_ULTIMATE] = { 2, 154 },
};

// --- the day victory screen's finishing blow (dayhit.h; research/ui/dayvic.md) --------------------------------------------------------
// By day, after a match with a winner and a second place, the results screen is a scene: the stage the match was played on, the winner and 2nd place on it
// and nobody else, in a World of the session's own (built at the handoff, under the transition's cover, from the descriptor: the same fighters, costumes
// and input options, the stage's own state at its start; a player who left is recreated the same way). A conductor (dayhit.c) rolls attacks out in a
// scratch Sim and keeps the plan whose contact lands on the narrator's name line and KOs 2nd place at a fixed high percent; the plan is FsState.dh. The
// scene is a function of the synced descriptor, the seed and the two ports: every peer, spectator and resimulation builds the same one.
// Dev switch (this machine; never in a room): $SM_DAY_CLASSIC=1 restores the old day screen (no scene).
static bool day_classic(void) { return vtrans_day_classic(); }

// the place-1 player: the one the results list second (a tie: the lowest port), -1 for none
static s32 second_place(const FSession *s, s32 win)
{
    const MatchStats *m = &s->st.stats;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS && p < SM_MAX_PORTS; p++) {
        if (p == win || !s->st.desc.slot[p].active) continue;
        if (m->out_order[p] && m->nplayers >= 2 && (s32)m->nplayers - (s32)m->out_order[p] == 1) return p;
    }
    return -1;
}

static void day_silence_all(World *w)
{
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *e = &w->entities[i];
        if (e->kind == SM_KIND_NONE) continue;
        const GameModule *g = entity_game(w, e);
        if (g && g->results_silence) g->results_silence(w, e);
    }
}

static DayHitCfg day_cfg(s32 wg)
{
    DayHitCfg c;
    memset(&c, 0, sizeof c);
    c.hit_tick = kNarrateTicks[wg >= 0 && wg < MGAME_COUNT ? wg : 0][1];
    c.taunt = true;
    return c;
}

#define DAY_PREROLL 150u   // silent ticks the pair stand for before the plan (the entrances are over)

// Builds the scene into the session's Sim (the old match World is dropped: its last frame went into the poses' store). False (nothing touched): the old
// results paths stand.
static bool day_scene_begin(FSession *s)
{
    World *ow = &s->sim.world;
    if (day_classic() || session_night(&s->st) || !s->content || ow->nentities < 1 || ow->split.on || ow->hybrid.on || ow->beat.on || ow->vmask.on) return false;
    const s32 win = match_winner(s);
    const s32 vic = win >= 0 ? second_place(s, win) : -1;
    if (win < 0 || vic < 0) return false;
    // a 2nd place who left or was dropped from the room: no staged KO of a player who isn't there; the results' boxes say DISCONNECTED
    if ((s->st.stats.gone >> vic) & 1u) return false;
    const MatchAssets *a = lookup(s);
    bool pack_missing = false;
    const SmPack *pack = match_pack(s, &pack_missing);
    const MatchDesc *d = &s->st.desc;
    if (!a || pack_missing || !d->slot[win].active || !d->slot[vic].active) return false;
    const s32 cw = asset_char_for(a, fsession_sm_game(d->slot[win].game), d->slot[win].kind), cv = asset_char_for(a, fsession_sm_game(d->slot[vic].game), d->slot[vic].kind);
    if (cw < 0 || cv < 0) return false;
    if (s->kf) kf_store_keep_world(s->kf, ow, s->st.match_count, KF_TICK_FINAL, &s->st.kills);   // (the last frame, before the old World goes)
    day_silence_all(ow);
    const u32 old_tick = ow->tick;
    sim_init(&s->sim, a, d->seed, FSESSION_ENTITY_CAP);
    sim_set_pack(&s->sim, pack);
    for (s32 p = 0; p < SESSION_MAX_PLAYERS && p < SM_MAX_PORTS; p++)
        if (p == win || p == vic) {
            sim_set_input_opts(&s->sim, p, &d->slot[p].input);
            sim_set_loadout(&s->sim, p, d->slot[p].loadout);
        }
    s->sim.events = (SimEventSink){ NULL, NULL };   // (the pre-roll and the plan are silent)
    SimSlot slots[2];
    s32 n = 0;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS && n < 2; p++)
        if (p == win) slots[n++] = (SimSlot){ (CharId)cw, p };
        else if (p == vic) slots[n++] = (SimSlot){ (CharId)cv, p };
    World *w = &s->sim.world;
    if (!sim_start_match(&s->sim, slots, n)) {
        fprintf(stderr, "fsession: the day scene's pair couldn't start\n");
    }
    sim_rules_enable(&s->sim, 1);
    sim_set_tiebreak(&s->sim, d->tiebreak, d->seed);
    w->rules.xg_hitlag = d->xg[CSS_XG_HITLAG];
    w->rules.xg_ledge_trump = d->xg[CSS_XG_LEDGE_TRUMP];
    w->rules.xg_size = d->xg[CSS_XG_SIZE];
    w->rules.xg_grab_priority = d->xg[CSS_XG_GRAB_PRIORITY];
    w->rules.wide = d->wide;
    w->rules.lap = 1;   // (a spawn that is off a stage of another game's units falls, never KO'd: the placement puts it back)
    for (u32 i = 0; i < DAY_PREROLL; i++) {
        SmPad pads[SESSION_MAX_PLAYERS];
        memset(pads, 0, sizeof pads);
        sim_step_pads(&s->sim, pads, SESSION_MAX_PLAYERS);
    }
    w->tick = old_tick + 1u;   // (the events' clock goes on from the match's)
    const MatchSlot *ws = &d->slot[win];
    const s32 wg = ws->game;
    DayHitPlan *dh = &s->st.dh;
    DayHitCfg cfg = day_cfg(wg);
    Sim *scratch = dayhit_scratch_new();
    DayHitStats ds;
    const bool ok = scratch && dayhit_plan(&s->sim, scratch, win, vic, &cfg, dh, &ds);
    dayhit_scratch_free(scratch);
    if (!ok) {   // (no blow found: the pair stand, the winner is free at once: the quiet scene)
        memset(dh, 0, sizeof *dh);
        dh->win = (u8)win, dh->vic = (u8)vic, dh->taunt_at = dh->ko = DH_NO;
        w->rules.lap = 1;
    }
    dh->on = 1;
    w->rules.results = 1, w->rules.res_dpad = 0;
    w->go_tick = 0, w->game_status = SM_GS_PLAY;
    s->sim.view_game = 0;
    if (getenv("SM_RES_FRAME"))
        fprintf(stderr, "day scene: P%d (game %d) vs P%d: %s, %s dash %d pre %d, hit %d ko %d taunt %d free %d, pct %.0f%s, place %d; %u rollouts, %u ticks\n", (int)win + 1, (int)wg,
                (int)vic + 1, ok ? "planned" : "NO PLAN", ok ? dayhit_move_name(dh->move) : "-", (int)dh->dash, (int)dh->pre, (int)dh->hit, (int)dh->ko, (int)dh->taunt_at, (int)dh->free_at,
                (double)dh->pct, dh->escalated ? " (raised)" : "", (int)dh->place, (unsigned)ds.rollouts, (unsigned)ds.ticks);
    bind(s);
    return true;
}

// One results tick of the scene: the winner's scripted pad (then its player's own), 2nd place's none, nobody KO'd before the blow's KO.
static void day_step(FSession *s, const PadFrame *fed)
{
    World *w = &s->sim.world;
    const DayHitPlan *dh = &s->st.dh;
    const u32 t = s->st.timer;
    bool live = false;
    SmPad wp = dayhit_pad(dh, t, &live);
    SmPad pads[SESSION_MAX_PLAYERS];
    memset(pads, 0, sizeof pads);
    if (live) {
        reslive_winner_pad(s, fed, &wp);
        pads[dh->win] = wp;
        reslive_cancel(w, dh->win, &wp);
    } else pads[dh->win] = wp;
    if (dh->ok && t == dh->lap_on) w->rules.lap = 1;
    sim_step_pads(&s->sim, pads, SESSION_MAX_PLAYERS);
}

// The handoff (once per match, at the end of the victory lap, hidden under the transition; open_results runs it too if nothing did): the match's World goes on
// as the results' winner's. Every other fighter body is put away as the engine puts an eliminated or departed player's (remove_player: out, its bodies
// SM_KIND_NONE), every article, item and stage entity removed, each with its sounds cut (GameModule.results_silence); the match's assets are swapped for the flat copy
// (one very long floor), the stage's moving state reset onto it, the winner's bodies put on it by their game's own wake (sim_place_body: Wait on the floor, no hitstun,
// percent and the rest kept), and World.rules.results set (the taunt cancel; the stock rules' KO checks stay down: rules.lap). A deterministic function of the
// synced World and state: every peer, spectator and resimulation does the same. False (nothing touched): the live path can't run for this match, the
// old paths stand (a split, hybrid, beat or video-mask match, no winner, a winner mid-revival, no flat copy).
static bool results_handoff(FSession *s)
{
    World *w = &s->sim.world;
    if (w->rules.results) return true;
    if (day_scene_begin(s)) return true;
    if (res_sandbox_only() || !s->content || w->nentities < 1 || w->split.on || w->hybrid.on || w->beat.on || w->vmask.on) return false;
    const s32 win = match_winner(s);
    const MatchAssets *orig = win >= 0 ? lookup(s) : NULL;
    Entity *we = orig ? player_active(w, win) : NULL;
    if (!we || we->kind != SM_KIND_FIGHTER) return false;
    for (s32 i = 0; i < w->nentities; i++) {   // (every body of the winner that is in play must be placeable: the games' wake, not on a revival platform)
        const Entity *b = &w->entities[i];
        if (b->kind != SM_KIND_FIGHTER || b->fighter.port != win) continue;
        const GameModule *g = entity_game(w, b);
        if (!g || !g->split || !g->split->wake || (g->reviving && g->reviving(w, b))) return false;
    }
    const MatchAssets *flat = reslive_flat(s, orig);
    if (!flat) return false;
    if (s->kf) kf_store_keep_world(s->kf, w, s->st.match_count, KF_TICK_FINAL, &s->st.kills);   // (the last frame, before the clean-up)
    s32 n_art = 0, n_lose = 0;   // (counted for $SM_RES_FRAME's log)
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *e = &w->entities[i];
        if (e->kind == SM_KIND_NONE) continue;
        const bool body = e->kind == SM_KIND_FIGHTER || e->kind == SM_KIND_DORMANT;
        if (body && e->fighter.port == win) continue;
        if (body) n_lose++;
        else n_art++;
        const GameModule *g = entity_game(w, e);
        if (g && g->results_silence) g->results_silence(w, e);
        if (body) e->kind = SM_KIND_NONE;
        else world_despawn(w, e);
    }
    for (s32 p = 0; p < SESSION_MAX_PLAYERS && p < SM_MAX_PORTS; p++)
        if (p != win && s->st.desc.slot[p].active) w->rules.stocks[p] = 0, w->rules.out[p] = 1;
    s->sim.assets = flat;
    s->sim.split_assets[0] = flat, s->sim.split_assets[1] = NULL;
    s->sim.view_game = 0;
    memset(&w->cycle, 0, sizeof w->cycle);   // (a stage cycle ends: the flat floor is no stage of it)
    world_reset_stage(w, &flat->stage);
    memset(&w->xholds, 0, sizeof w->xholds);
    for (s32 i = 0; i < w->nentities; i++) {   // (whatever line of the old stage a kept body points at is gone)
        Entity *e = &w->entities[i];
        if (e->kind != SM_KIND_FIGHTER && e->kind != SM_KIND_DORMANT) continue;
        e->coll.floor_line = e->coll.ceil_line = e->coll.lwall_line = e->coll.rwall_line = e->coll.cliff_line = e->coll.ignore_line = -1;
    }
    w->rules.results = 1, w->rules.lap = 1, w->rules.res_dpad = 0;
    w->go_tick = 0, w->game_status = SM_GS_PLAY;   // (a countdown still running, a test's early decision: over; its calls don't come again)
    // the winner at the middle, facing right; its other bodies in play (a partner) behind it
    sim_place_fighter(&s->sim, win, 0.0F, 0.0F, 1);
    if (getenv("SM_RES_FRAME")) fprintf(stderr, "res handoff: GAME! timer %u, world tick %u: winner P%d kept, %d loser body(ies) put away, %d article/item/stage entit(ies) removed\n", (unsigned)s->st.timer, (unsigned)w->tick, (int)win + 1, (int)n_lose, (int)n_art);
    for (s32 i = 0; i < w->nentities; i++) {
        Entity *e = &w->entities[i];
        if (e->kind == SM_KIND_FIGHTER && e->fighter.port == win && e != player_active(w, win)) {
            const GameModule *g = entity_game(w, e);
            sim_place_body(&s->sim, e, -8.0F / (g && g->unit_scale > 0.0F ? g->unit_scale : 1.0F), 0.0F, 1);
        }
    }
    return true;
}

// Places when the results screen opens (stock rules: the survivor is 1st, then in reverse order of elimination; ref:
// src/mn/mnvsmode/mnvsresults.c mnVSResultsInitRankings). The victory screen shows kill frames (killframe.h), not the
// games' victory motions: the World's last frame goes into the poses' store first (the renderer's failsafe for a peer
// that lacks the frames the log names).
static void open_results(FSession *s)
{
    MatchStats *m = &s->st.stats;
    const MatchDesc *d = &s->st.desc;
    m->winner = 0xFF;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        m->place[p] = 0xFF;
        if (!d->slot[p].active) continue;
        m->place[p] = m->out_order[p] ? (u8)(m->nplayers - m->out_order[p]) : 0;
        if (m->place[p] == 0 && m->winner == 0xFF) m->winner = (u8)p;
    }
    const bool live = results_handoff(s);   // (the live winner: the World goes on; false: the old paths, the World is cleared)
    if (!live && s->kf && s->sim.world.nentities) kf_store_keep_world(s->kf, &s->sim.world, s->st.match_count, KF_TICK_FINAL, &s->st.kills);
    // No victory screen of today's (2026-12-24): by day the day scene (a winner and a 2nd place: not a lone player, as in a Subspace run), by
    // night the live winner. Without one the match goes straight back to the character select; the old screens (the winner alone on a flat
    // floor, the kill frames' boxes) are only the dev switch's ($SM_DAY_CLASSIC=1), which the results tests run under.
    if (!day_classic() && !(session_night(&s->st) ? live : s->st.dh.on)) {
        memset(&s->sim.world, 0, world_bytes());
        return_to_css(s);
        return;
    }
    s->st.phase = SESSION_RESULTS;
    s->st.phase_tick = s->st.tick;
    s->st.timer = 0;
    s->st.party.rtaunt = 0, s->st.party.rtaunt_at[0] = s->st.party.rtaunt_at[1] = 0;   // (no taunt yet on this results screen)
    reslive_camera_reset(s);
    if (!live) memset(&s->sim.world, 0, world_bytes());
    bind(s);
    // the next theme: a loser picks (research/ui/party_flow.md), over the results screen; it takes over when they're left
    s->st.party.done |= PARTY_DID_THEME;
    party_open_theme(&s->st, s->content);
}

static FsPadTap s_pad_tap;
static void *s_pad_tap_user;
void fsession_set_pad_tap(FsPadTap fn, void *user) { s_pad_tap = fn, s_pad_tap_user = user; }

// The narrator's "GAME!" (the stage's game's voice, as the countdown's), on the deciding tick or, where the game times it
// by its sign, that many ticks into the GAME! window (the sign's frame: timer 1 shows its frame 0). Melee: the voice is
// GAME!'s entry's sound at its frame 8 (ref: melee src/melee/if/if_2F6E.c ifStatus_803F9628[5], if_2F72.c fn_802F7288).
// SSB64 plays its queued "Game set" at once (ifcommon.c ifCommonBattleSetInterface); Brawl's moment isn't known.
static u32 game_call_delay(const FSession *s) { return s->sim.assets && s->sim.assets->stage_game == SM_GAME_MELEE ? 8u : 0u; }

static void game_call(FSession *s)
{
    u32 call = SM_CALL_GAME;
    sim_emit_game(&s->sim.world, s->sim.assets ? s->sim.assets->stage_game : SM_GAME_NONE, SM_EV_NARRATE, &call, 1);
}

// The game is decided at this step: GAME!, the victory lap from the next step (ui/vtrans.h: the result is latched now), and the
// match end's presentation for this decision (synced state only: the stage's game and the room's day / night).
static void decide(FSession *s)
{
    s->st.timer = 1;
    s->sim.world.rules.lap = 1;
    s->st.end_kind = (u8)vtrans_end_kind_for(s->sim.assets ? s->sim.assets->stage_game : SM_GAME_NONE, session_night(&s->st));
    if (s->st.end_kind == VTE_DAY && s->st.closeup_kind == VTC_MLG && s->st.closeup) s->st.end_kind = VTE_ENGINE;   // (the MLG final blow's end keeps its own: the stage's burst)
    // a final blow's close-up put the stage game's GAME! up before this step (ui/vtrans.h VTC_ULT): the sign goes on from where it is and
    // the lap's full-pace records are what is left of them (vtrans_end_full)
    const u32 sign = s->st.closeup ? vtrans_closeup_sign(s->st.closeup_kind) : 0u;
    const u32 lead = sign && s->st.closeup > sign ? s->st.closeup - 1u - sign : 0u;
    s->st.end_lead = (u8)(lead < 255u ? lead : 255u);
    s->st.end_full = (u8)vtrans_end_full(s->st.end_kind, lead);
    s->st.cine_end = s->st.closeup_kind == VTC_MLG && s->st.closeup;
    closeup_clear(&s->st);
}

static void closeup_clear(FsState *st)
{
    st->closeup_kind = VTC_NONE;
    st->closeup = 0;
    st->closeup_victim = st->closeup_attacker = -1;
    st->closeup_stop = 0;
    st->closeup_rw = 0;
    st->closeup_hit = 0;
}

u32 fsession_end_sign_timer(const FsState *st)
{
    if (st->phase != SESSION_MATCH) return 0;
    if (st->timer) return st->timer + st->end_lead;
    const u32 sign = st->closeup ? vtrans_closeup_sign(st->closeup_kind) : 0u;
    return sign && st->closeup > sign ? st->closeup - sign : 0u;
}

// The final blow (ui/vtrans.h VTC_*): after a step of play, a hit this step that the victim's game's own KO check sends past the blast zone
// (GameModule.ko_predict), on the last stock of one of the last two players in, starts the stage game's close-up. Synced state only (the
// World, the room's day / night), so every peer steps the same close-up.
static void closeup_check(FSession *s)
{
    FsState *st = &s->st;
    const World *w = &s->sim.world;
    if (st->closeup || st->timer || !w->rules.enabled) return;
    const SessionTheme *th = party_theme(st, s->content);   // (the room's theme's own cinematic, by day or night: ui/mlgcine.h)
    // $SM_MLG=1 (dev, this machine only): the MLG cinematic in any match whatever the theme; =2: also on any hit on the last stock's victim, for a
    // game whose KO prediction isn't there (a dev command's screenshots: app/mlgdirector.h). Never set it in a netplay room: the peers must agree.
    const int dev_mlg = getenv("SM_MLG") ? atoi(getenv("SM_MLG")) : 0;   // (read here, after the early returns: a hit's check only)
    if (dev_mlg == 3) return;   // $SM_MLG=3: the rewind alone (never the predicted start)
    const u32 kind = dev_mlg > 0 || (th && th->cine == THEME_CINE_MLG)
                         ? VTC_MLG : vtrans_closeup_kind_for(s->sim.assets ? s->sim.assets->stage_game : SM_GAME_NONE, session_night(st));
    if (kind == VTC_NONE) return;
    s32 in = 0;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) in += st->desc.slot[p].active && !w->rules.out[p];
    if (in != 2) return;
    for (u32 i = 0; i < w->hitlog.n; i++) {
        const HitEvent *ev = &w->hitlog.ev[i];
        if (ev->kind != SM_HEV_DAMAGE || ev->victim < 0 || ev->victim >= w->nentities) continue;
        const Entity *v = &w->entities[ev->victim];
        const s32 p = v->fighter.port;
        if (v->kind != SM_KIND_FIGHTER || p < 0 || p >= SESSION_MAX_PLAYERS || !st->desc.slot[p].active || w->rules.out[p] ||
            w->rules.stocks[p] != 1 || !player_is_active(w, v))
            continue;
        const GameModule *g = entity_game(w, v);
        if (dev_mlg < 2) {   // ($SM_MLG=2: any hit, whatever the prediction)
            if (!g || !g->ko_predict) continue;
            // (the day-time close-ups are the Ultimate and Smash 4 stages' own, shown for those two games' victims as before: a victim of SSB64,
            // Melee or Brawl, whose predictors came with the MLG cinematic, starts only that one)
            if (kind != VTC_MLG && g->id != SM_GAME_ULTIMATE && g->id != SM_GAME_SM4SH) continue;
            if (g->ko_predict(w, v) < 0) continue;
        }
        s32 a = ev->owner >= 0 && ev->owner < w->nentities ? ev->owner : ev->attacker;
        if (a < 0 || a >= w->nentities || w->entities[a].kind != SM_KIND_FIGHTER) a = -1;
        st->closeup_kind = (u8)kind;
        st->closeup = 1;
        st->cine_ran |= kind == VTC_MLG;
        st->closeup_victim = (s16)ev->victim;
        st->closeup_attacker = (s16)a;
        st->closeup_stop = (u8)(ev->hitlag > 0 ? (ev->hitlag < 255 ? ev->hitlag : 255) : 0);
        return;
    }
}

// The close-up's pacing before a step of play: false when the stage game has no record on this tick (its slow motion). The
// sign's narration comes with the sign. A close-up whose KO never came (the decision did not follow) ends.
static bool closeup_tick(FSession *s)
{
    FsState *st = &s->st;
    if (!st->closeup) return true;
    const u32 c = st->closeup, kind = st->closeup_kind, hold = st->closeup_rw;   // (a rewind: the sim holds at the KO through c <= hold)
    if (c > (hold ? hold : vtrans_closeup_len(kind)) + VTC_GIVE_UP) {
        closeup_clear(st);
        return true;
    }
    if (c < 0xFFFFu) st->closeup = (u16)(c + 1u);
    if (vtrans_closeup_sign(kind) && c == vtrans_closeup_sign(kind)) game_call(s);
    if (hold) return c > hold;
    return kind == VTC_MLG ? mlgcine_steps(c, st->closeup_stop) : vtrans_closeup_steps(kind, c);
}

// The decision's step (its block shared by the step that finds the match decided and the end of a rewind's hold).
static void decision(FSession *s)
{
    kf_log_decided(&s->st.kills, s->sim.world.tick);
    if (s->kf) kf_store_keep(s->kf, s->st.match_count, s->sim.world.tick, &s->st.kills);
    decide(s);
    if (!game_call_delay(s) && !s->st.end_lead) game_call(s);
}

// The entity index of a player's fighter body (the camera's subject), -1 none.
static s16 port_body(const World *w, s32 port)
{
    for (s32 i = 0; i < w->nentities; i++)
        if (w->entities[i].kind == SM_KIND_FIGHTER && w->entities[i].fighter.port == port && fsession_body_entity(&w->entities[i])) return (s16)i;
    return -1;
}

// Each player's last damaging hit by an opponent (FsState.hit_tick, the hit's stop): from this step's hit events, for the rewind. After the step; the
// World tick stored is the one the hit's step ended on, as a predicted close-up's hit (nightrec_sim_at gives the match at it).
static void track_dmg(FSession *s)
{
    const World *w = &s->sim.world;
    for (u32 i = 0; i < w->hitlog.n; i++) {
        const HitEvent *ev = &w->hitlog.ev[i];
        if (ev->kind != SM_HEV_DAMAGE || ev->victim < 0 || ev->victim >= w->nentities) continue;
        const Entity *v = &w->entities[ev->victim];
        const s32 p = v->fighter.port;
        if (v->kind != SM_KIND_FIGHTER || p < 0 || p >= SESSION_MAX_PLAYERS || !player_is_active(w, v)) continue;
        const s32 ap = fsession_credit_port(w, ev);   // (a fighter's attack or throw, or an article or item owned by one)
        if (ap < 0 || ap >= SESSION_MAX_PLAYERS || ap == p) continue;
        s->st.hit_tick[p] = w->tick;
        s->st.hit_body[p] = (s16)ev->victim;
        s->st.hit_by[p] = port_body(w, ap);
        s->st.hit_stop[p] = (u8)(ev->hitlag > 0 ? (ev->hitlag < 255 ? ev->hitlag : 255) : 0);
    }
}

// The final blow nobody predicted (ui/mlgcine.h "the rewind"): this step's KO decides the match, on a theme with the MLG cinematic, and the victim's last damaging
// hit by an opponent was at most MLG_REWIND_TICKS before it: the cinematic starts now and the sim holds at the KO (the decision with it) through the close-up.
// out0 / stocks0: the players' state before the step; in0: how many were in.
static bool rewind_check(FSession *s, const u8 *out0, const s8 *stocks0, s32 in0)
{
    FsState *st = &s->st;
    const World *w = &s->sim.world;
    if (st->closeup || st->timer || st->cine_ran || !w->rules.enabled || in0 != 2) return false;
    const SessionTheme *th = party_theme(st, s->content);
    const int dev_mlg = getenv("SM_MLG") ? atoi(getenv("SM_MLG")) : 0;   // ($SM_MLG: this machine only, never in a room)
    if (!(dev_mlg > 0 || (th && th->cine == THEME_CINE_MLG))) return false;
    s32 victim = -1, in = 0;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        if (!st->desc.slot[p].active) continue;
        in += !w->rules.out[p];
        if (!out0[p] && w->rules.out[p] && stocks0[p] == 1 && victim < 0) victim = p;
    }
    if (in != 1 || victim < 0) return false;
    const u32 ht = st->hit_tick[victim];
    if (!ht || ht > w->tick || w->tick - ht > MLG_REWIND_TICKS) return false;
    const u32 d = w->tick - ht, stop = st->hit_stop[victim];
    st->closeup_kind = VTC_MLG;
    st->closeup = 1;
    st->cine_ran = 1;
    st->closeup_victim = st->hit_body[victim];
    st->closeup_attacker = st->hit_by[victim];
    st->closeup_stop = (u8)stop;
    st->closeup_hit = ht;
    st->closeup_rw = (u16)mlgcine_rw_hold(d, stop);
    return true;
}

static void match_step(FSession *s, const PadFrame *in)
{
    if (s->st.timer > 0) { // decided: GAME!, the presentation's transition (ui/vtrans.h), then the results screen
        // (its sign, the stage game's own "GAME!" or the UI's text, is the app's: app/readygo.h readygo_end_*)
        const u32 kind = s->st.end_kind, full = s->st.end_full;
        if (s->st.timer == game_call_delay(s) && !s->st.end_lead) game_call(s);   // (a close-up's sign was called with it)
        if (s->st.timer <= vtrans_end_lap_end(kind, full)) {   // the victory lap: the sim runs on with the players' control, the result latched
            if (vtrans_end_steps(kind, full, s->st.timer)) {   // (the stage game's own end: at its slowed pace, vtrans.h VTE_*)
                SmPad pads[SESSION_MAX_PLAYERS];   // (MatchStats isn't touched; World.rules.lap: nobody is KO'd)
                memcpy(pads, in, sizeof pads);
                if (s_pad_tap) s_pad_tap(s_pad_tap_user, s, &s->sim, pads, SESSION_MAX_PLAYERS);
                sim_step_pads(&s->sim, pads, SESSION_MAX_PLAYERS);
            }
        } else {   // the screen is covered: the handoff (reslive.h), then the winner settles on its floor with a neutral pad, silently
            if (s->st.timer == vtrans_end_handoff(kind, full)) results_handoff(s);
            if (s->sim.world.rules.results && !s->st.dh.on) {
                SmPad pads[SESSION_MAX_PLAYERS];
                memset(pads, 0, sizeof pads);
                const SimEventSink ev = s->sim.events;
                s->sim.events = (SimEventSink){ NULL, NULL };
                sim_step_pads(&s->sim, pads, SESSION_MAX_PLAYERS);
                s->sim.events = ev;
            }
        }
        if (s->st.timer <= vtrans_end_ticks(kind, full)) {
            s->st.timer++;
            return;
        }
        open_results(s);
        return;
    }
    pause_step(s, in);
    if (s->st.phase != SESSION_MATCH || s->st.menus.paused) return;
    const bool held = s->st.closeup && s->st.closeup_rw && s->st.closeup <= s->st.closeup_rw;   // (a rewind's hold)
    if (!closeup_tick(s)) {   // (the final blow's close-up: no record on this tick, ui/vtrans.h VTC_*)
        // the hold's last tick: the decision the KO's step held, as it would have been made there
        if (held && s->st.closeup > s->st.closeup_rw && game_decided(s)) decision(s);
        return;
    }
    SmPad pads[SESSION_MAX_PLAYERS];
    memcpy(pads, in, sizeof pads);   // same layout (static assert above); copied, not cast
    u16 kos[SM_MAX_PORTS], body_kos[SM_MAX_PORTS];
    s8 stocks[SM_MAX_PORTS];
    u8 out[SM_MAX_PORTS];
    s8 body_hit[SM_MAX_PORTS];
    memcpy(kos, s->sim.world.rules.kos, sizeof kos);
    memcpy(out, s->sim.world.rules.out, sizeof out);
    for (s32 p = 0; p < SM_MAX_PORTS; p++) stocks[p] = s->sim.world.rules.stocks[p];
    s32 in0 = 0;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) in0 += s->st.desc.slot[p].active && !out[p];
    memcpy(body_kos, s->sim.world.rules.body_kos, sizeof body_kos);
    const World *w = &s->sim.world;
    for (s32 p = 0; p < SM_MAX_PORTS; p++) {
        body_hit[p] = -1;
        const Entity *b = p < SESSION_MAX_PLAYERS ? player_partner((World *)w, p) : NULL;
        if (b) body_hit[p] = (s8)body_source_port(w, b);
    }
    track_hits(s);
    if (s_pad_tap) s_pad_tap(s_pad_tap_user, s, &s->sim, pads, SESSION_MAX_PLAYERS);
    if (s->boss_force) melee_boss_force(&s->sim.world, s->boss_force);   // (debug: --boss-attack)
    sim_step_pads(&s->sim, pads, SESSION_MAX_PLAYERS);
    cycle_desc_sync(s);
    track_kill_frames(s);
    track_kos(s, kos, out, body_kos, body_hit);
    track_dmg(s);
    closeup_check(s);
    const bool rewind = rewind_check(s, out, stocks, in0);   // (the decision, if the KO made it, waits for the end of the hold)
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)   // (a stock lost: the next stock's hit is its own)
        if (p < SM_MAX_PORTS && s->sim.world.rules.stocks[p] < stocks[p]) s->st.hit_tick[p] = 0;
    if (!rewind && game_decided(s)) decision(s);
}

// The results screen, the one the victory screens' bag deals (ui/results_pool.h): START (any joined player) once
// it is accepted returns to the select screen.
// The results' narrator (every game in the "the winner is... <name>" form, the user's choice: Ultimate's own is
// "<name> wins!"): SM_EV_NARRATE on these ticks of the results screen, in the voice of the WINNING FIGHTER's game (not the stage's:
// a mixed match's winner is announced by their own game's narrator, both "the winner is..." and the name), after a match with a
// winner (party_contest: not a no contest, not a one-player match). Presentation only (the events change nothing synced), so a peer
// and a spectator emit them alike and rollbacks re-emit them as the countdown's.
//   SSB64  81, 210   ref: ssb64 src/mn/mnvsmode/mnvsresults.c:mnVSResultsAnnounceWinner
//   Melee  2, 154    ref: melee src/melee/gm/gmresultplayer.c (x8 == 0x2: 0xC355; x8 == 0x9A: fn_80168E54)
//   Brawl, Smash 4, Ultimate: Melee's (no decomp to follow; the clips fit: "the winner is" is ~2 s)
static void results_narrate(FSession *s)
{
    const MatchDesc *d = &s->st.desc;
    const MatchStats *m = &s->st.stats;
    u32 t = s->st.timer;
    if (m->winner >= SESSION_MAX_PLAYERS) return;
    s32 wg = d->slot[m->winner].game, wk = d->slot[m->winner].kind;   // the winner's own game: its narrator and its timing
    if (wg < 0 || wg >= MGAME_COUNT) wg = d->stage_game < MGAME_COUNT ? d->stage_game : MGAME_SSB64;
    u32 name_at = kNarrateTicks[wg][1];
    if (s->st.dh.on && s->st.dh.ok) name_at = s->st.dh.hit;   // (the day scene: the name lands on the hit, whatever tick the plan put it on)
    if ((t != kNarrateTicks[wg][0] && t != name_at) || !s->sim.events.emit) return;
    if (!party_contest(&s->st)) return;
    if (session_night(&s->st)) return;   // (the night victory screen's narration is the app's own: app/audio.c night_voice)
    SimEvent ev;
    memset(&ev, 0, sizeof ev);
    ev.tick = (u32)s->st.tick;
    ev.entity = -1;
    ev.kind = SM_EV_NARRATE;
    ev.game = (GameId)(wg + 1);   // (GameId: ManifestGame + 1)
    if (t == kNarrateTicks[wg][0]) {
        ev.args[0] = SM_CALL_WINNER_IS;
        ev.nargs = 1;
    } else {
        ev.args[0] = SM_CALL_NAME;
        ev.args[1] = (u32)(wg + 1);
        ev.args[2] = (u32)wk;
        // the winner's costume (its own call where it has one: Larry, Alph; costname.h)
        const s32 r = s->content ? session_roster_find(s->content, wg, wk) : -1;
        ev.args[3] = r >= 0 ? (u32)session_costume(s->content, r, d->slot[m->winner].costume).slot + 1u : 0u;
        ev.nargs = 4;
    }
    s->sim.events.emit(s->sim.events.user, &ev);
}

// The winner's taunt on the results screen, for the pose-by-name box (a fighter the sandbox can't spawn; FRONTEND §3.10): from the WINNER's port's synced
// pad frames, a D-pad edge records {kind, results tick} in PartyState.rtaunt (up, side or down as the games' taunts are; SSB64 and Melee have the up one
// only). The winner's real fighter (resactor.c) needs no record: it steps the winner's pad frames themselves. A function of the synced pad frames: every
// peer, spectator and resimulation agrees. Nobody else's input does anything. Not while the next theme's popup is open (the D-pad is its menu) and never
// on a system frame; a CPU or departed winner does nothing.
static void results_actions(FSession *s, const PadFrame *in)
{
    PartyState *pt = &s->st.party;
    const s32 w = s->st.stats.winner;
    if (w < 0 || w >= SESSION_MAX_PLAYERS) return;
    const MatchSlot *sl = &s->st.desc.slot[w];
    if (!sl->active || mslot_cpu(sl) || ((s->st.room.gone >> w) & 1u) || pt->popup == PARTY_POPUP_THEME || pad_sys_code(&in[w])) return;
    const bool up_only = sl->game == MGAME_SSB64 || sl->game == MGAME_MELEE;
    const u16 pr = ui_pressed(&s->st.menus, in, w);
    s32 k = (pr & PAD_DUP) ? RTAUNT_UP : (pr & (PAD_DLEFT | PAD_DRIGHT)) ? RTAUNT_SIDE : (pr & PAD_DDOWN) ? RTAUNT_DOWN : RTAUNT_NONE;
    if (k == RTAUNT_NONE) return;
    pt->rtaunt = (u8)(up_only ? RTAUNT_UP : k);
    pt->rtaunt_at[0] = (u8)(s->st.timer & 0xFFu), pt->rtaunt_at[1] = (u8)((s->st.timer >> 8) & 0xFFu);
}

// DEVELOPMENT ONLY: $SM_RES_PAD injects the winner's pad on the results screen of this machine's own run (screenshots, audio renders: there is no pad in a
// headless run; it enters the session's own step, so it is synced state: never set it in a room; read once). "tick:buttons:sx:sy[:cx:cy];...", from that
// results tick the pad is that state until the next entry (buttons: the PAD_* bits, decimal or 0x hex; sticks -128..127). The old $SM_RES_TAUNT form is
// kept as a script of such entries: "up,300;side,330;down,360;cancel,390;crouch,420;uncrouch,480" (a D-pad or A press is three ticks).
typedef struct DevPad { u32 tick; PadFrame f; } DevPad;
static const DevPad *dev_pad_script(s32 *n)
{
    static DevPad ev[48];
    static s32 cnt = -1;
    if (cnt < 0) {
        cnt = 0;
        const char *e = getenv("SM_RES_PAD");
        while (e && *e && cnt < 46) {
            unsigned t = 0, b = 0;
            int sx = 0, sy = 0, cx = 0, cy = 0, len = 0;
            if (sscanf(e, "%u:%i:%i:%i%n", &t, &b, &sx, &sy, &len) < 4) break;
            int l2 = 0;
            if (sscanf(e + len, ":%i:%i%n", &cx, &cy, &l2) == 2) len += l2;
            ev[cnt].tick = t, ev[cnt].f = (PadFrame){ (s8)sx, (s8)sy, (s8)cx, (s8)cy, 0, 0, (u16)b };
            cnt++;
            e += len;
            while (*e == ';' || *e == ' ') e++;
        }
        e = getenv("SM_RES_TAUNT");
        while (e && *e && cnt < 44) {
            char name[16] = { 0 };
            unsigned t = 0;
            int len = 0;
            if (sscanf(e, "%15[a-z0-9],%u%n", name, &t, &len) < 2) break;
            u16 b = 0;
            s8 sy = 0;
            const bool hold = !strcmp(name, "crouch") || !strcmp(name, "uncrouch");
            if (!strcmp(name, "up") || !strcmp(name, "1")) b = PAD_DUP;
            else if (!strcmp(name, "side") || !strcmp(name, "2")) b = PAD_DRIGHT;
            else if (!strcmp(name, "down") || !strcmp(name, "3")) b = PAD_DDOWN;
            else if (!strcmp(name, "cancel")) b = PAD_A;
            else if (!strcmp(name, "crouch")) sy = -100;
            else if (!strcmp(name, "uncrouch")) sy = 0;
            else { e += len; while (*e == ';' || *e == ' ') e++; continue; }
            ev[cnt++] = (DevPad){ t, { 0, sy, 0, 0, 0, 0, b } };
            if (!hold) ev[cnt++] = (DevPad){ t + 3u, { 0, 0, 0, 0, 0, 0, 0 } };
            e += len;
            while (*e == ';' || *e == ' ') e++;
        }
        for (s32 i = 1; i < cnt; i++)   // (stable by tick)
            for (s32 j = i; j > 0 && ev[j - 1].tick > ev[j].tick; j--) { DevPad tmp = ev[j]; ev[j] = ev[j - 1]; ev[j - 1] = tmp; }
    }
    *n = cnt;
    return ev;
}

static void results_step(FSession *s, const PadFrame *in)
{
    PadFrame fed[SESSION_MAX_PLAYERS];   // (the pads the winner's fighter sees: the frames, or the development script's for the winner)
    memcpy(fed, in, sizeof fed);
    {
        s32 n = 0;
        const DevPad *dp = dev_pad_script(&n);
        const s32 w = s->st.stats.winner;
        if (n > 0 && w >= 0 && w < SESSION_MAX_PLAYERS && dp[0].tick <= s->st.timer) {
            s32 k = 0;
            while (k + 1 < n && dp[k + 1].tick <= s->st.timer) k++;
            fed[w] = dp[k].f;
        }
    }
    results_actions(s, fed);
    if (s->st.dh.on) day_step(s, fed);
    else if (reslive_active(s)) {   // the match's own World, the winner driven by its pad (reslive.h); its sounds are the match's events
        resactor_free(s);
        const s32 wp = s->st.stats.winner;
        SmPad pads[SESSION_MAX_PLAYERS];
        memset(pads, 0, sizeof pads);
        reslive_winner_pad(s, fed, &pads[wp]);
        reslive_cancel(&s->sim.world, wp, &pads[wp]);
        sim_step_pads(&s->sim, pads, SESSION_MAX_PLAYERS);
        reslive_camera_step(s, &pads[wp], s->st.timer);
    } else resactor_step(s, fed);   // the sandbox: the winner's real fighter in a small Sim of its own (its sounds leave through the session's sink)
    results_narrate(s);
    const ResultsScreen *rs = results_pool_screen(&s->st);
    rs->emit(&s->st, s->content, s->st.timer, &s->dl);
    const u32 start = rs->start_tick;
    if (s->st.party.popup == PARTY_POPUP_THEME) { // the next theme's popup over the results: START waits for it
        if (party_step(&s->st, s->content, in)) party_emit(&s->st, s->content, &s->dl);
        s->st.timer++;
        return;
    }
    if (s->st.timer >= start) {
        bool anyone = false;   // the match's players have all left: anyone still here may go on
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
            anyone |= s->st.desc.slot[p].active && !mslot_cpu(&s->st.desc.slot[p]) && !((s->st.room.gone >> p) & 1u);
        for (s32 p = 0; p < SESSION_MAX_PLAYERS && !anyone; p++)
            if (!((s->st.room.gone >> p) & 1u) && (ui_pressed(&s->st.menus, in, p) & PAD_START)) {
                return_to_css(s);
                return;
            }
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++)
            if (s->st.desc.slot[p].active && !mslot_cpu(&s->st.desc.slot[p]) && !((s->st.room.gone >> p) & 1u) &&
                (ui_pressed(&s->st.menus, in, p) & PAD_START)) {
                return_to_css(s);
                return;
            }
    }
    s->st.timer++;
}

// A stream left the room (its gone frame, FRONTEND §3.10): it leaves the barrier, the select screens
// drop its player, and a match removes its fighter.
static void room_leave(FSession *s, s32 p)
{
    RoomState *r = &s->st.room;
    u8 bit = (u8)(1u << p);
    r->gone |= bit;
    r->present &= (u8)~bit;
    r->ready &= (u8)~bit;
    if (p >= SESSION_MAX_PLAYERS) return;
    memset(s->st.inopts[p], 0, sizeof s->st.inopts[p]);   // (a later player on the lane sends its own)
    r->opts_pending &= (u8)~bit;
    MenuState *m = &s->st.menus;
    m->carry[p] = -1;   // (a CPU token it carried is put down: css_step locks that CPU)
    // A CPU on the port (its lane's stream left without ever joining) plays on: the screens and the match keep it.
    if (css_is_cpu(m, p) || (s->st.phase != SESSION_CSS && mslot_cpu(&s->st.desc.slot[p]))) return;
    m->active[p] = m->ready[p] = 0;
    s->st.stagesel.locked[p] = 0;
    s->st.stagesel.pick[p] = -1;
    if (s->st.phase == SESSION_MATCH && s->st.timer == 0) remove_player(s, p);
    else if (s->st.phase == SESSION_RESULTS || s->st.phase == SESSION_MATCH) s->st.stats.gone |= bit;   // (decided: the result is latched)
    party_player_left(&s->st, s->content, p);   // a picker or chooser leaving passes it on
}

// The system frames first (pad.h): ready frames latch into an open barrier, gone frames remove their
// stream, night frames set the room's day or night (the host's stream only), seat frames grant a lane (applied now on the character select, else when it next opens), and
// all of them reach the phases as neutral frames.
static void room_frames(FSession *s, const PadFrame *in, PadFrame *out)
{
    RoomState *r = &s->st.room;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        out[p] = in[p];
        s32 code = pad_sys_code(&in[p]);
        if (!code) continue;
        memset(&out[p], 0, sizeof out[p]);
        u8 bit = (u8)(1u << p);
        if (code == PAD_SYS_READY && in[p].cy == 1) {   // (this machine can't show the special event's screen)
            if (s->st.phase == SESSION_EVENT) s->st.party.event_skip = 1;
        } else if (code == PAD_SYS_READY && in[p].cy == 2) {   // (this machine can't load the match: pad_sys_ready_noload)
            if (s->st.phase == SESSION_LOADING && r->barrier && (r->present & bit)) r->ready |= bit, r->load_cant |= bit;
        } else if (code == PAD_SYS_READY && r->barrier && (r->present & bit)) r->ready |= bit;
        else if (code == PAD_SYS_GONE && !(r->gone & bit)) room_leave(s, p);
        else if (code == PAD_SYS_NIGHT) {   // the host's only (stream 0; a local session's one player): day or night for the room, from this tick
            if (p == 0 && !(r->gone & 1u)) r->night = in[p].cy != 0;
        }
        else if (code == PAD_SYS_PACK && p == 0 && s->st.phase == SESSION_CSS) {
            // The host's pack change: the high half, then the low (a frame of another half out of order drops the pair).
            if (in[p].cy == 0) r->pack_hi = pad_sys_pack_value(&in[p]), r->pack_hi_set = 1;
            else if (in[p].cy == 1 && r->pack_hi_set) {
                r->pack = ((u64)r->pack_hi << 32) | pad_sys_pack_value(&in[p]);
                r->pack_set = 1;
                r->pack_hi_set = 0;
            } else r->pack_hi_set = 0;
        } else if (code == PAD_SYS_OPTS && !(r->gone & bit)) {
            opts_frame_apply(s, p, &in[p]);   // (the stream's own player's options, as its profile says)
        } else if (code == PAD_SYS_INRULE && p == 0 && !(r->gone & 1u)) {
            inrule_frame_apply(s, &in[p]);    // (the host's room rule)
        } else if (code == PAD_SYS_THEMES && p == 0 && !(r->gone & 1u)) {
            party_rot_apply(&s->st, &in[p]);  // (the host's theme rotation)
        } else if (code == PAD_SYS_THEME && p == 0 && !(r->gone & 1u)) {
            party_theme_select(&s->st, s->content, (u8)in[p].cy);   // (the host's pick from the shell's theme list)
        } else if (code == PAD_SYS_SEAT && (r->present & bit)) {
            // A lane the room never had: not present, not gone, not already granted.
            s32 lane = (s32)(u8)in[p].cy;
            u8 lb = lane < SESSION_MAX_PLAYERS ? (u8)(1u << lane) : 0;
            if (lb && !((r->present | r->gone | r->seat) & lb)) r->seat |= lb;
        }
    }
    if (r->seat && s->st.phase == SESSION_CSS) seat_apply(s);
}

// The stage select: once the barrier is done, picks and locks; when everyone is locked, the draw names
// the stage and LOADING begins. B with nothing locked (stagesel_step) returns to the character select.
static void stage_loading(FSession *s, s32 st)
{
    MatchDesc d = s->st.desc;
    d.stage = (s16)st;
    d.stage_game = (u8)s->content->stages[st].game;
    const s32 s2 = s->st.stagesel.stage2;
    if (s->st.menus.hnh && d.split && s2 >= 0 && s2 < s->content->nstages) {   // Half n Half: the second stage is the split's side B
        d.split_stage = (s16)s2;
        d.split_stage_game = (u8)s->content->stages[s2].game;
    } else if (s->st.menus.hnh) {
        d.split = 0;   // (no second stage: an ordinary match)
        memset(d.rot, 0, sizeof d.rot);
    }
    fsession_start_loading(s, &d);
}

static FsStageHook s_stage_hook;
static void *s_stage_hook_user;
void fsession_set_stage_hook(FsStageHook fn, void *user) { s_stage_hook = fn, s_stage_hook_user = user; }

static void stage_step(FSession *s, const PadFrame *in)
{
    RoomState *r = &s->st.room;
    PartyState *pa = &s->st.party;
    if (s_stage_hook && pa->popup == PARTY_POPUP_NONE) {   // a mode's own screen (the Rhythm Game's song select)
        if (r->barrier && !fsession_barrier_missing(s)) r->barrier = 0;
        if (s_stage_hook(s_stage_hook_user, s, in)) return;
    }
    if (pa->popup == PARTY_POPUP_TRACK) { // the picker chooses the stage's music (B: back to the stages); then LOADING
        if (party_back(&s->st, in)) {
            if (pa->picker >= 0) s->st.stagesel.locked[pa->picker] = 0;
            stagesel_step(&s->st, s->content, in, true, &s->dl);   // (this tick's B isn't the stage select's too)
            return;
        }
        stagesel_step(&s->st, s->content, in, true, &s->dl);   // (the screen under it, frozen)
        if (party_step(&s->st, s->content, in)) {
            party_emit(&s->st, s->content, &s->dl);
            return;
        }
        stage_loading(s, s->st.menus.stage);
        return;
    }
    if (r->barrier && !fsession_barrier_missing(s)) r->barrier = 0;
    s32 st = stagesel_step(&s->st, s->content, in, r->barrier != 0, &s->dl);
    if (s->st.phase == SESSION_CSS) { // backed out
        s->st.phase_tick = s->st.tick;
        r->barrier = 0;
        return;
    }
    if (st == STAGESEL_EVENT) {
        sevent_open(s);
        sevent_step(s, in);   // its first screen this tick
        return;
    }
    if (st < 0) return;
    if (s->st.menus.hnh && s->st.stagesel.stage1 >= 0) st = s->st.stagesel.stage1;   // (Half n Half: the match's stage is the first; the second rides the stage select's state)
    s->st.menus.stage = (s16)st;
    // the stage's music: the picker chooses among the theme's tracks and the stage's own (none: the first)
    pa->track = PARTY_TRACK_MENU;
    if (party_open_track(&s->st, s->content, st)) {
        party_emit(&s->st, s->content, &s->dl);
        return;
    }
    stage_loading(s, st);
}

// A weird theme (data/themes/README.md "Weird themes"; party_weird_stage): no stage select, its set stage's LOADING at
// once, with one of its set tracks (none here: the stage's own music, as the stage select's track draw gives it). False:
// the room's theme sets no stage this content has (or isn't offered now), the stage select as usual.
static bool weird_start(FSession *s, const MatchDesc *desc)
{
    if (s_stage_hook && s_stage_hook(s_stage_hook_user, s, NULL)) return false;   // (a mode that has its own stage select screen)
    const s32 st = party_weird_stage(&s->st, s->content);
    if (st < 0) return false;
    PartyState *pa = &s->st.party;
    s->st.menus.stage = (s16)st;
    pa->picker = -1;
    pa->popup = PARTY_POPUP_NONE;
    if (!party_weird_track(&s->st, s->content, &pa->track)) pa->track = party_own_track(&s->st, s->content, st);   // (never a popup: nobody picked this stage)
    MatchDesc d = *desc;
    d.stage = (s16)st;
    d.stage_game = (u8)s->content->stages[st].game;
    fsession_start_loading(s, &d);
    return true;
}

bool fsession_stage_commit(FSession *s)
{
    if (s->st.phase != SESSION_STAGE) return false;
    s32 st = party_weird_stage(&s->st, s->content);
    for (s32 i = 0; st < 0 && i < s->content->nstages; i++)
        if (s->content->stages[i].ok && css_stage_native(&s->st.menus, s->content, i)) st = i;   // (the roster's own game's first)
    if (st < 0) return false;
    PartyState *pa = &s->st.party;
    s->st.menus.stage = (s16)st;
    pa->picker = -1;
    pa->popup = PARTY_POPUP_NONE;
    if (!party_weird_track(&s->st, s->content, &pa->track)) pa->track = party_own_track(&s->st, s->content, st);
    stage_loading(s, st);
    return true;
}

void fsession_stage_back(FSession *s)
{
    if (s->st.phase != SESSION_STAGE) return;
    s->st.phase = SESSION_CSS;
    s->st.menus.css_phase = CSS_READY;
    s->st.phase_tick = s->st.tick;
    s->st.room.barrier = 0;
}

bool fsession_end_match(FSession *s, const s32 *order, s32 n)
{
    FsState *st = &s->st;
    if (st->phase != SESSION_MATCH || st->timer || n <= 0) return false;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {   // (a CPU or anyone not ranked: out before the players who played)
        bool ranked = false;
        for (s32 k = 0; k < n; k++) ranked |= order[k] == p;
        if (!ranked && st->desc.slot[p].active && !st->stats.out_order[p]) st->stats.out_order[p] = ++st->stats.nout;
    }
    for (s32 k = n - 1; k >= 1; k--)   // (the last place goes out first)
        if (order[k] >= 0 && order[k] < SESSION_MAX_PLAYERS && st->desc.slot[order[k]].active && !st->stats.out_order[order[k]]) st->stats.out_order[order[k]] = ++st->stats.nout;
    kf_log_decided(&st->kills, s->sim.world.tick);
    if (s->kf) kf_store_keep(s->kf, st->match_count, s->sim.world.tick, &st->kills);
    decide(s);
    return true;
}

// The menus' sounds (uisnd.h): one SM_EV_UI per change the step made to the synced menu state, keyed by this tick
// (entity -1, seq UISND_SEQ0 + i) like the sim's events, so the presentation's rollback queue plays each once.
// Presentation only: nothing synced is written.
static void ui_sound_events(FSession *s, const FsState *before)
{
    UiSndTrig t[UISND_MAX_TRIGS];
    s32 n = uisnd_diff(before, &s->st, t);
    for (s32 i = 0; i < n; i++) {
        SimEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.tick = (u32)s->st.tick;
        ev.entity = -1;
        ev.seq = UISND_SEQ0 + (u32)i;
        ev.game = SM_GAME_NONE;
        ev.kind = SM_EV_UI;
        ev.nargs = 6;
        ev.args[0] = t[i].action;
        {   // the stage's game (pause / unpause: its own sound)
            const MatchAssets *as = s->sim.assets ? world_assets(&s->sim.world) : NULL;
            ev.args[5] = as && as->stage_game > SM_GAME_NONE && as->stage_game < SM_GAME_COUNT ? (u32)as->stage_game : 0u;   // (ManifestGame + 1)
        }
        ev.args[1] = t[i].port;
        // the player's fighter (a "name" layer: its narrator's call): its game + 1 and manifest index, 0 none, and its
        // costume (the game's own number + 1: a costume's own call, costname.h)
        const MenuState *m = &s->st.menus;
        s32 p = t[i].port;
        if (p < SESSION_MAX_PLAYERS && s->content && m->pick[p] >= 0 && m->pick[p] < s->content->ncells) {
            s32 e = css_pick_entry(m, s->content, p);
            s32 f = e >= 0 && e < s->content->nroster ? s->content->roster[e].fighter : -1;
            if (f >= 0) ev.args[2] = (u32)m->game[p] + 1u, ev.args[3] = (u32)f;
            if (f >= 0) ev.args[4] = (u32)session_costume(s->content, e, css_costume_index(m, p)).slot + 1u;
        }
        s->sim.events.emit(s->sim.events.user, &ev);
    }
}

// The CPU players' pads (cpu.h): every MSLOT_CPU slot's frame is its CPU's, never its stream's, while the match plays
// (neutral while paused or once it is decided). Inside the tick, from the World and FsState only.
static void cpu_inputs(FSession *s, PadFrame *in)
{
    const MatchDesc *d = &s->st.desc;
    const bool live = s->st.timer == 0 && !s->st.menus.paused && s->sim.assets;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        if (!mslot_cpu(&d->slot[p]) || (s->cpu_external & (1u << p))) continue;
        if (live) in[p] = cpu_think(&s->sim.world, d->seed, p, MSLOT_CPU_LEVEL(d->slot[p].flags), &s->st.cpu[p]);
        else memset(&in[p], 0, sizeof in[p]);
        if ((d->slot[p].loadout & 0xF0) == 0xA0) in[p].buttons &= (u16)~PAD_B;   // (a Fighting Polygon has no specials)
    }
}

// The character select's draw this tick (the Random button): the session's seed and tick, mixed.
u32 fsession_css_seed(const FsState *st)
{
    u32 h = st->seed * 2654435761u ^ (u32)st->tick * 0x9E3779B9u ^ (u32)(st->tick >> 32) * 0x85EBCA6Bu ^ 0x52414E44u;
    h ^= h >> 15, h *= 2246822519u, h ^= h >> 13, h *= 3266489917u, h ^= h >> 16;
    return h;
}

void fsession_step(FSession *s, const PadFrame *raw)
{
    content_step(s);
    s->dl.count = 0;
    attach_events(s);
    for (s32 i = 0; i < FSESSION_PRESENTERS; i++)
        if (s->present[i].step_begin) s->present[i].step_begin(s->present[i].user, s->st.tick);
    PadFrame in[SESSION_MAX_PLAYERS];
    room_frames(s, raw, in);
    // the room theme's costume (it changes between matches): a player on the default follows it
    s->st.menus.theme_costume = party_theme_costume(&s->st, s->content);
    s->st.menus.hnh = party_hnh(&s->st, s->content);
    const bool ui_sounds = s->sim.events.emit != NULL;
    FsState before;
    if (ui_sounds) before = s->st;   // (the menus' sounds: what the phase step changes, uisnd.h)
    switch (s->st.phase) {
    case SESSION_CSS:
        css_step(&s->st.menus, s->content, in, &s->dl, fsession_css_seed(&s->st));
        // A joined player's options still arriving (a profile changed this tick, fsession_opts_frame): START waits for the
        // last piece, then fires (css_step keeps CSS_START while everyone stays locked), so the descriptor copies all of them.
        if (s->st.menus.css_phase == CSS_START && !fsession_opts_pending(s)) {
            // The fighters are latched here (a Zelda held on A plays Sheik, as before); the stage select
            // names the stage.
            MatchDesc d = fsession_desc_from_menus(s);
            if (!weird_start(s, &d)) {
                fsession_open_stage_select(s, &d);
                stage_step(s, in);   // its first screen this tick
            }
        }
        break;
    case SESSION_STAGE: stage_step(s, in); break;
    case SESSION_EVENT: sevent_step(s, in); break;
    case SESSION_LOADING: loading_step(s); break;
    case SESSION_MATCH:
        cpu_inputs(s, in);
        match_step(s, in);
        if (s->st.phase == SESSION_CSS) return_to_css(s);
        break;
    case SESSION_RESULTS: results_step(s, in); break;
    }
    if (ui_sounds) ui_sound_events(s, &before);
    ui_end_tick(&s->st.menus, in, SESSION_MAX_PLAYERS);
    for (s32 i = 0; i < FSESSION_PRESENTERS; i++)
        if (s->present[i].step_end) s->present[i].step_end(s->present[i].user, s->st.tick);
    s->st.tick++;
}

bool fsession_debug_popup(FSession *s, s32 kind)
{
    FsState *st = &s->st;
    if (kind == PARTY_POPUP_TRACK) {
        if (st->phase != SESSION_STAGE) return false;
        s32 pk = st->party.picker, stg = pk >= 0 && st->stagesel.pick[pk] >= 0 ? st->stagesel.pick[pk] : st->menus.stage;
        if (stg < 0) return false;
        st->menus.stage = (s16)stg;
        return party_open_track(st, s->content, stg);
    }
    if (st->phase != SESSION_MATCH) return false;
    // the game decided for P1: everyone else out
    for (s32 p = 1; p < SESSION_MAX_PLAYERS; p++)
        if (st->desc.slot[p].active && !st->stats.out_order[p]) st->stats.out_order[p] = ++st->stats.nout;
    if (kind == PARTY_POPUP_NONE) {   // decided only: GAME!, the victory lap, the transition, then the results as a played match's
        kf_log_decided(&st->kills, s->sim.world.tick);
        if (s->kf) kf_store_keep(s->kf, st->match_count, s->sim.world.tick, &st->kills);
        decide(s);
        return false;
    }
    st->end_kind = VTE_ENGINE;
    st->end_full = st->end_lead = 0;
    closeup_clear(st);
    st->timer = FSESSION_GAME_TICKS + 1;
    open_results(s);
    return st->party.popup == PARTY_POPUP_THEME;
}

// --- snapshots ---------------------------------------------------------------------------------

size_t fsession_world_bytes(void) { return world_bytes(); }
size_t fsession_state_size(void) { return sizeof(FsState) + world_bytes(); }

void fsession_save(const FSession *s, void *buf)
{
    memcpy(buf, &s->st, sizeof s->st);
    memcpy((u8 *)buf + sizeof s->st, &s->sim.world, world_bytes());
}

void fsession_load(FSession *s, const void *buf)
{
    memcpy(&s->st, buf, sizeof s->st);
    memcpy(&s->sim.world, (const u8 *)buf + sizeof s->st, world_bytes());
    const SessionContent *c = epoch_content(s, s->st.content_epoch);
    if (c) s->content = c;
    bind(s);
    reslive_camera_reset(s);
    if (s->st.phase != SESSION_RESULTS) resactor_free(s);   // (the results' winner actor: a load out of the results drops it; into them it rebuilds on its first tick)
    // The kill frames' poses (killframe.h): what the store has of this match past the loaded tick was a discarded
    // future; the loaded tick itself is the ring's again (a spectator's first)
    if (s->kf && s->st.phase == SESSION_MATCH) {
        kf_store_rewind(s->kf, s->st.match_count, s->sim.world.tick);
        kf_store_reschedule(s->kf, s->st.match_count, s->sim.world.tick, &s->st.kills);   // the AFTER poses still ahead of the loaded tick
        if (s->st.timer == 0) kf_store_capture(s->kf, &s->sim.world, s->st.match_count), kf_store_due(s->kf, s->st.match_count, s->sim.world.tick, &s->st.kills);
    }
    for (s32 i = 0; i < FSESSION_PRESENTERS; i++)
        if (s->present[i].loaded) s->present[i].loaded(s->present[i].user, s->st.tick);
}

bool fsession_cycle_start(FSession *s, const MatchCycle *cyc)
{
    if (!s || !cyc || s->st.phase != SESSION_MATCH || cyc->n < 2 || cyc->n > MATCH_CYCLE_MAX || s->sim.world.split.on) return false;
    if (cyc->stage[0] != s->st.desc.stage) return false;
    s->st.desc.cycle = *cyc;
    const MatchAssets *a = lookup(s);
    if (!a) {
        memset(&s->st.desc.cycle, 0, sizeof s->st.desc.cycle);
        return false;
    }
    s->sim.assets = a;
    s->sim.split_assets[0] = a, s->sim.split_assets[1] = NULL;
    s->sim.cycle_base = a;
    if (!sim_cycle_enable(&s->sim, cyc->n, cyc->every, cyc->defer)) {
        memset(&s->st.desc.cycle, 0, sizeof s->st.desc.cycle);
        return false;
    }
    s->sim.world.cycle.start = s->sim.world.tick;   // (the schedule from now: the match is under way)
    return true;
}

u64 fsession_checksum(const FSession *s)
{
    u64 h = sm_hash64(&s->st, sizeof s->st, 0x46534553ull);
    return sm_hash64(&s->sim.world, world_bytes(), h);
}

static void iface_save(void *sim, void *buf) { fsession_save((const FSession *)sim, buf); }
static void iface_load(void *sim, const void *buf) { fsession_load((FSession *)sim, buf); }
static u64 iface_checksum(void *sim) { return fsession_checksum((const FSession *)sim); }
static void iface_step(void *sim, const PadFrame *in, s32 n)
{
    PadFrame pads[SESSION_MAX_PLAYERS];
    memset(pads, 0, sizeof pads);
    if (n > SESSION_MAX_PLAYERS) n = SESSION_MAX_PLAYERS;
    if (n > 0) memcpy(pads, in, sizeof(PadFrame) * (size_t)n);
    fsession_step((FSession *)sim, pads);
}

void fsession_apply_commits(FSession *s, const SessionCommit *commits, s32 n)
{
    for (s32 i = 0; i < n; i++) {
        f32 v;
        memcpy(&v, &commits[i].value, sizeof v);
        sm_param_commit(&s->sim.world.params, commits[i].key, commits[i].owner, v);
    }
}

static void iface_apply_commits(void *sim, const SessionCommit *c, s32 n) { fsession_apply_commits((FSession *)sim, c, n); }

SessionSimIface fsession_iface(void)
{
    SessionSimIface f = { fsession_state_size(), iface_save, iface_load, iface_step, iface_checksum, iface_apply_commits };
    return f;
}
