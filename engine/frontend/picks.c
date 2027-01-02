// picks.c — see picks.h.
#include "picks.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "assetcache.h"
#include "sm_cache.h"
#include "theme.h"
#include "ult_stage.h"

// --- the TOML subset ----------------------------------------------------------------------------------

typedef struct Px {
    const char *s;
    size_t n, at;
    s32 line;
    char *err;
    size_t errlen;
    bool bad;
} Px;

static void px_fail(Px *x, const char *what)
{
    if (!x->bad) snprintf(x->err, x->errlen, "line %d: %s", (int)x->line, what);
    x->bad = true;
}

static int px_peek(const Px *x) { return x->at < x->n ? (unsigned char)x->s[x->at] : -1; }

static void px_blank(Px *x)   // spaces and tabs
{
    while (px_peek(x) == ' ' || px_peek(x) == '\t' || px_peek(x) == '\r') x->at++;
}

static void px_comment(Px *x)
{
    if (px_peek(x) == '#')
        while (x->at < x->n && x->s[x->at] != '\n') x->at++;
}

// Blanks, comments and newlines (inside an array).
static void px_space(Px *x)
{
    for (;;) {
        px_blank(x);
        px_comment(x);
        if (px_peek(x) != '\n') return;
        x->at++;
        x->line++;
    }
}

// The end of a line: blanks, a comment, then a newline or the end.
static void px_eol(Px *x)
{
    px_blank(x);
    px_comment(x);
    if (px_peek(x) == '\n') x->at++, x->line++;
    else if (px_peek(x) >= 0) px_fail(x, "junk after the value");
}

static bool bare_ch(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

static void px_string(Px *x, char *out, size_t cap)
{
    size_t k = 0;
    if (px_peek(x) != '"') {
        px_fail(x, "expected a string");
        return;
    }
    x->at++;
    for (;;) {
        int c = px_peek(x);
        if (c < 0 || c == '\n') {
            px_fail(x, "unterminated string");
            return;
        }
        x->at++;
        if (c == '"') break;
        if (c == '\\') {
            int e = px_peek(x);
            x->at++;
            c = e == 'n' ? '\n' : e == 't' ? '\t' : e == '"' ? '"' : e == '\\' ? '\\' : -1;
            if (c < 0) {
                px_fail(x, "unknown escape in a string");
                return;
            }
        }
        if (k + 1 < cap) out[k++] = (char)c;
        else {
            px_fail(x, "string too long");
            return;
        }
    }
    out[k] = 0;
}

static void px_key(Px *x, char *out, size_t cap)
{
    if (px_peek(x) == '"') {
        px_string(x, out, cap);
        return;
    }
    size_t k = 0;
    while (bare_ch(px_peek(x))) {
        if (k + 1 < cap) out[k++] = x->s[x->at];
        x->at++;
    }
    out[k] = 0;
    if (!k) px_fail(x, "expected a key");
}

// An array of strings: calls `take` per element (its index); NULL takes nothing (counts only).
typedef void (*PxTake)(void *user, s32 i, const char *v);
static s32 px_array(Px *x, PxTake take, void *user)
{
    if (px_peek(x) != '[') {
        px_fail(x, "expected an array");
        return 0;
    }
    x->at++;
    s32 n = 0;
    for (;;) {
        px_space(x);
        if (px_peek(x) == ']') {
            x->at++;
            return n;
        }
        char v[PICKS_ID_MAX * 2];
        px_string(x, v, sizeof v);
        if (x->bad) return n;
        if (take) take(user, n, v);
        n++;
        px_space(x);
        if (px_peek(x) == ',') x->at++;
        else if (px_peek(x) != ']') {
            px_fail(x, "expected , or ] in an array");
            return n;
        }
    }
}

// --- the picks ---------------------------------------------------------------------------------------

static PicksSource *source_of(Picks *p, const char *key, bool add)
{
    for (s32 i = 0; i < p->nsources; i++)
        if (!strcmp(p->src[i].key, key)) return &p->src[i];
    if (!add || p->nsources >= PICKS_MAX_SOURCES || strlen(key) >= sizeof p->src[0].key) return NULL;
    PicksSource *s = &p->src[p->nsources++];
    memset(s, 0, sizeof *s);
    snprintf(s->key, sizeof s->key, "%s", key);
    return s;
}

const PicksSource *picks_source(const Picks *p, const char *key) { return p ? source_of((Picks *)p, key, false) : NULL; }

static PicksStage *stage_of(PicksSource *s, const char *id, bool add)
{
    for (s32 i = 0; i < s->nstages; i++)
        if (!strcmp(s->stages[i].id, id)) return &s->stages[i];
    if (!add || s->nstages >= PICKS_MAX_STAGES) return NULL;
    PicksStage *st = &s->stages[s->nstages++];
    memset(st, 0, sizeof *st);
    snprintf(st->id, sizeof st->id, "%s", id);
    return st;
}

static bool id_ok(const char *v)
{
    if (!*v || strlen(v) >= PICKS_ID_MAX) return false;
    for (const char *c = v; *c; c++)
        if (*c == ' ' || *c == '\t' || *c == '"' || *c == '\\' || *c == ':') return false;
    return true;
}

typedef struct TakeCtx { Px *x; PicksSource *s; PicksStage *st; } TakeCtx;

static void take_stage(void *u, s32 i, const char *v)
{
    (void)i;
    TakeCtx *t = u;
    if (!id_ok(v)) {
        px_fail(t->x, "a stage id is empty, too long or holds whitespace, '\"', '\\' or ':'");
        return;
    }
    PicksStage *st = stage_of(t->s, v, false);
    if (st && st->listed) {
        fprintf(stderr, "picks: line %d: %s stage %s listed twice\n", (int)t->x->line, t->s->key, v);
        return;
    }
    if (!st) st = stage_of(t->s, v, true);
    if (!st) {
        fprintf(stderr, "picks: line %d: %s: more than %d stages; %s left out\n", (int)t->x->line, t->s->key, PICKS_MAX_STAGES, v);
        return;
    }
    st->listed = true;
}

static void take_track(void *u, s32 i, const char *v)
{
    (void)i;
    TakeCtx *t = u;
    if (!*v || strlen(v) >= PICKS_ID_MAX) {
        px_fail(t->x, "a track ref is empty or too long");
        return;
    }
    if (t->st->ntracks >= PICKS_MAX_REFS) {
        fprintf(stderr, "picks: line %d: %s stage %s: more than %d tracks; %s left out\n", (int)t->x->line, t->s->key, t->st->id,
                PICKS_MAX_REFS, v);
        return;
    }
    snprintf(t->st->tracks[t->st->ntracks++], PICKS_ID_MAX, "%s", v);
}

int picks_parse(Picks *p, const char *text, size_t len, char *err, size_t errlen)
{
    memset(p, 0, sizeof *p);
    char scratch[8];
    if (!err) err = scratch, errlen = sizeof scratch;
    err[0] = 0;
    Px x = { text, len, 0, 1, err, errlen, false };
    PicksSource *cur = NULL;   // the table: NULL = the root
    bool sub = false;          // [<source>.stage_tracks]
    bool skip = false;         // an unknown sub-table: its keys are ignored
    bool have_version = false;
    // The stages of [<source>.stage_tracks] that `stages` doesn't list: the warning comes once the file is read
    // (the stages key may follow the sub-table).
    while (!x.bad) {
        px_space(&x);
        if (px_peek(&x) < 0) break;
        if (px_peek(&x) == '[') {
            x.at++;
            px_blank(&x);
            char a[32], b[32] = "";
            px_key(&x, a, sizeof a);
            if (px_peek(&x) == '.') {
                x.at++;
                px_key(&x, b, sizeof b);
            }
            px_blank(&x);
            if (px_peek(&x) != ']') px_fail(&x, "expected ] after a table name");
            if (x.bad) break;
            x.at++;
            px_eol(&x);
            cur = source_of(p, a, true);
            if (!cur) px_fail(&x, "too many sources (or a source name too long)");
            sub = b[0] != 0;
            skip = sub && strcmp(b, "stage_tracks");
            if (skip) fprintf(stderr, "picks: line %d: unknown table [%s.%s] ignored\n", (int)x.line - 1, a, b);
            continue;
        }
        char key[PICKS_ID_MAX];
        px_key(&x, key, sizeof key);
        px_blank(&x);
        if (px_peek(&x) != '=') px_fail(&x, "expected = after a key");
        if (x.bad) break;
        x.at++;
        px_blank(&x);
        s32 kline = x.line;
        if (!cur) {
            if (strcmp(key, "version")) {
                px_fail(&x, "unknown key before the first table (only version)");
                break;
            }
            s32 v = 0;
            bool digits = false;
            while (px_peek(&x) >= '0' && px_peek(&x) <= '9') v = v * 10 + (x.s[x.at++] - '0'), digits = true;
            if (!digits) px_fail(&x, "version: expected an integer");
            p->version = v;
            have_version = true;
        } else if (skip) {
            if (px_peek(&x) == '[') px_array(&x, NULL, NULL);
            else {
                char v[PICKS_ID_MAX * 2];
                px_string(&x, v, sizeof v);
            }
        } else if (sub) {
            if (!id_ok(key)) {
                px_fail(&x, "a stage id is empty, too long or holds whitespace, '\"', '\\' or ':'");
                break;
            }
            PicksStage *st = stage_of(cur, key, true);
            TakeCtx t = { &x, cur, st };
            if (!st) {
                fprintf(stderr, "picks: line %d: %s: more than %d stages; %s left out\n", (int)kline, cur->key, PICKS_MAX_STAGES, key);
                px_array(&x, NULL, NULL);
            } else
                px_array(&x, take_track, &t);
        } else if (!strcmp(key, "stages")) {
            TakeCtx t = { &x, cur, NULL };
            px_array(&x, take_stage, &t);
        } else if (!strcmp(key, "tracks")) {
            cur->ntracks = px_array(&x, NULL, NULL);
        } else {
            fprintf(stderr, "picks: line %d: unknown key %s.%s ignored\n", (int)kline, cur->key, key);
            if (px_peek(&x) == '[') px_array(&x, NULL, NULL);
            else {
                char v[PICKS_ID_MAX * 2];
                px_string(&x, v, sizeof v);
            }
        }
        if (!x.bad) px_eol(&x);
    }
    if (!x.bad && !have_version) px_fail(&x, "no version");
    if (!x.bad && p->version != 1) {
        snprintf(err, errlen, "version %d (this build reads version 1)", (int)p->version);
        x.bad = true;
    }
    if (x.bad) {
        memset(p, 0, sizeof *p);
        return -1;
    }
    // stages with tracks but not listed: treated as picked, after the listed ones (a stable partition)
    for (s32 i = 0; i < p->nsources; i++) {
        PicksSource *s = &p->src[i];
        PicksStage *tmp = malloc(sizeof *tmp * (size_t)(s->nstages ? s->nstages : 1));
        s32 n = 0;
        for (s32 k = 0; k < s->nstages; k++)
            if (s->stages[k].listed) tmp[n++] = s->stages[k];
        for (s32 k = 0; k < s->nstages; k++)
            if (!s->stages[k].listed) {
                fprintf(stderr, "picks: %s stage %s has stage_tracks but isn't in %s.stages; treated as picked\n", s->key, s->stages[k].id,
                        s->key);
                tmp[n++] = s->stages[k];
            }
        memcpy(s->stages, tmp, sizeof *tmp * (size_t)n);
        free(tmp);
    }
    return 0;
}

int picks_load(Picks *p, const char *path, char *err, size_t errlen)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, errlen, "%s: can't open", path);
        memset(p, 0, sizeof *p);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > (1 << 20)) {
        fclose(f);
        snprintf(err, errlen, "%s: unreadable or too large", path);
        memset(p, 0, sizeof *p);
        return -1;
    }
    char *b = malloc((size_t)n + 1);
    size_t got = fread(b, 1, (size_t)n, f);
    fclose(f);
    char e[200];
    int r = picks_parse(p, b, got, e, sizeof e);
    free(b);
    if (r) snprintf(err, errlen, "%s: %s", path, e);
    return r;
}

// --- the stage select's stage list (data/stage_select.toml) ---------------------------------------------

typedef struct StackTake {
    Px *x;
    StageListStack *st;
} StackTake;

static void take_stack_key(void *u, s32 i, const char *v)
{
    StackTake *t = u;
    (void)i;
    const char *colon = strchr(v, ':');
    if (!colon || colon == v || !colon[1] || strlen(v) >= PICKS_ID_MAX) {
        px_fail(t->x, "a stack's stage is \"<game>:<id>\"");
        return;
    }
    if (t->st->nkeys >= STAGELIST_KEYS) {
        fprintf(stderr, "stage list: line %d: more than %d stages in a stack; %s left out\n", (int)t->x->line, STAGELIST_KEYS, v);
        return;
    }
    snprintf(t->st->keys[t->st->nkeys++], PICKS_ID_MAX, "%s", v);
}

int stagelist_parse(StageList *l, const char *text, size_t len, char *err, size_t errlen)
{
    memset(l, 0, sizeof *l);
    char scratch[8];
    if (!err) err = scratch, errlen = sizeof scratch;
    err[0] = 0;
    Px x = { text, len, 0, 1, err, errlen, false };
    StageListStack *cur = NULL;
    bool have_version = false, over = false;
    s32 version = 0;
    while (!x.bad) {
        px_space(&x);
        if (px_peek(&x) < 0) break;
        if (px_peek(&x) == '[') {   // [[stack]]
            char a[32];
            x.at++;
            if (px_peek(&x) != '[') px_fail(&x, "only [[stack]] tables");
            if (x.bad) break;
            x.at++;
            px_blank(&x);
            px_key(&x, a, sizeof a);
            px_blank(&x);
            if (strcmp(a, "stack") || px_peek(&x) != ']' || (x.at++, px_peek(&x) != ']')) px_fail(&x, "only [[stack]] tables");
            if (x.bad) break;
            x.at++;
            px_eol(&x);
            if (l->n < SESSION_MAX_STACKS) cur = &l->s[l->n++];
            else {
                if (!over) fprintf(stderr, "stage list: more than %d stacks; the rest left out\n", SESSION_MAX_STACKS);
                over = true, cur = NULL;
            }
            continue;
        }
        char key[PICKS_ID_MAX];
        px_key(&x, key, sizeof key);
        px_blank(&x);
        if (px_peek(&x) != '=') px_fail(&x, "expected = after a key");
        if (x.bad) break;
        x.at++;
        px_blank(&x);
        if (!have_version && !cur && !over) {
            if (strcmp(key, "version")) {
                px_fail(&x, "unknown key before the first table (only version)");
                break;
            }
            bool digits = false;
            while (px_peek(&x) >= '0' && px_peek(&x) <= '9') version = version * 10 + (x.s[x.at++] - '0'), digits = true;
            if (!digits) px_fail(&x, "version: expected an integer");
            have_version = true;
        } else if (!strcmp(key, "stages") && (cur || over)) {
            StageListStack sink;
            memset(&sink, 0, sizeof sink);
            StackTake t = { &x, cur ? cur : &sink };
            px_array(&x, take_stack_key, &t);
        } else {
            px_fail(&x, "unknown key (a [[stack]] has only stages)");
        }
        if (!x.bad) px_eol(&x);
    }
    if (!x.bad && !have_version) px_fail(&x, "no version");
    if (!x.bad && version != 1) {
        snprintf(err, errlen, "version %d (this build reads version 1)", (int)version);
        x.bad = true;
    }
    if (x.bad) {
        memset(l, 0, sizeof *l);
        return -1;
    }
    return 0;
}

int stagelist_load(StageList *l, const char *path, char *err, size_t errlen)
{
    memset(l, 0, sizeof *l);
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, errlen, "%s: can't open", path);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > (1 << 20)) {
        fclose(f);
        snprintf(err, errlen, "%s: unreadable or too large", path);
        return -1;
    }
    char *b = malloc((size_t)n + 1);
    size_t got = fread(b, 1, (size_t)n, f);
    fclose(f);
    char e[200];
    int r = stagelist_parse(l, b, got, e, sizeof e);
    free(b);
    if (r) snprintf(err, errlen, "%s: %s", path, e);
    return r;
}

// --- the stage list ------------------------------------------------------------------------------------

// nGRKind<Name> in the decomp's order (ref: ssb64 src/gr/grdef.h), the common stages then the bonus ones.
static const char *const kSsb64Names[] = {
    "Castle", "Sector", "Jungle", "Zebes", "Hyrule", "Yoster", "Pupupu", "Yamabuki", "Inishie", "PupupuSmall", "PupupuNew",
    "Explain", "YosterSmall", "Metal", "Zako", "Bonus3", "Last",
};

bool picks_stage_id(s32 game, s32 gkind, char *out, size_t n)
{
    const char *s = NULL;
    out[0] = 0;
    switch (game) {
    case MGAME_SSB64:
        if (gkind >= 0 && gkind < (s32)SM_ARRAY_COUNT(kSsb64Names)) s = kSsb64Names[gkind];
        break;
    case MGAME_MELEE: s = match_melee_stage(gkind); break;
    case MGAME_BRAWL:
        if ((s = match_brawl_stage(gkind))) {
            snprintf(out, n, "%s", s);
            char *u = strchr(out, '_');
            if (u) *u = 0;
            return out[0] != 0;
        }
        break;
    case MGAME_SM4SH:
        if ((s = match_sm4sh_stage(gkind)) && !strncmp(s, "end/", 4)) {
            s += 4;
            // an Omega form whose stage's normal form is offered too is "<Folder>Omega" (the normal form's id is the folder's)
            for (s32 i = 0; i < MATCH_SM4SH_STAGES; i++) {
                const char *o = match_sm4sh_stage(i);
                if (o && !strcmp(o, s)) {
                    snprintf(out, n, "%sOmega", s);
                    return true;
                }
            }
        }
        break;
    case MGAME_ULTIMATE: {
        const char *name = match_ult_stage(gkind);
        const UltStageDef *d = name ? ult_stage_def(name) : NULL;
        s = d ? (d->ui ? d->ui : d->folder) : name;
        // a form is its own pick: "<id>:battle" / "<id>:end" (a stage's picks never offer its forms by themselves)
        const UltForm form = name ? ult_stage_form(name, NULL, 0) : ULT_FORM_NORMAL;
        if (s && form != ULT_FORM_NORMAL) {
            snprintf(out, n, "%s:%s", s, form == ULT_FORM_BATTLE ? "battle" : "end");
            return true;
        }
        break;
    }
    default: break;
    }
    if (!s) return false;
    snprintf(out, n, "%s", s);
    return true;
}

// Lower-case letters and digits only: "battle_field" and "battlefield" are one stage.
static void norm(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (; *in && k + 1 < n; in++) {
        char c = *in;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[k++] = c;
    }
    out[k] = 0;
}

void picks_resolve(const Picks *p, const SessionContent *c, SessionPicks *out)
{
    memset(out, 0, sizeof *out);
    if (!p) return;
    for (s32 i = 0; i < p->nsources; i++) {
        const PicksSource *s = &p->src[i];
        bool game = false;
        for (s32 g = 0; g < MGAME_COUNT; g++) game |= !strcmp(s->key, kManifestGameKeys[g]);
        if (!game && s->nstages)
            fprintf(stderr, "picks: %s: not a game the engine plays; its %d stage picks are skipped\n",
                    s->key, (int)s->nstages);
    }
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        const PicksSource *s = picks_source(p, kManifestGameKeys[g]);
        if (!s || !(c->games & (1u << g))) continue;
        const char *gl = session_game_label(g);
        s32 n = 0;
        for (s32 k = 0; k < s->nstages && n < SESSION_PICKS_MAX; k++) {
            const PicksStage *ps = &s->stages[k];
            char want[PICKS_ID_MAX], id[PICKS_ID_MAX], have[PICKS_ID_MAX];
            norm(ps->id, want, sizeof want);
            s32 at = -1;
            for (s32 j = 0; j < c->nstages && at < 0; j++)
                if (c->stages[j].game == g && picks_stage_id(g, c->stages[j].gkind, id, sizeof id) && (norm(id, have, sizeof have), !strcmp(have, want)))
                    at = j;
            if (at < 0 || !c->stages[at].ok) {
                fprintf(stderr, "picks: %s stage %s isn't playable yet; left out\n", gl, ps->id);
                continue;
            }
            bool dup = false;
            for (s32 j = 0; j < n; j++) dup |= out->st[g][j].gkind == c->stages[at].gkind;
            if (dup) continue;
            SessionPickStage *o = &out->st[g][n++];
            o->gkind = c->stages[at].gkind;
            for (s32 t = 0; t < SESSION_STAGE_TRACKS; t++) o->meta[t].art = -1;
            for (s32 t = 0; t < ps->ntracks; t++) {
                const char *ref = ps->tracks[t], *colon = strchr(ref, ':');
                if (colon) {
                    if ((size_t)(colon - ref) != strlen(s->key) || strncmp(ref, s->key, (size_t)(colon - ref))) {
                        fprintf(stderr, "picks: %s stage %s: track %s is another source's (its game's adapter can't play it); left out\n", gl,
                                ps->id, ref);
                        continue;
                    }
                    ref = colon + 1;
                }
                if (strlen(ref) >= SESSION_TRACK_ID || o->ntracks >= SESSION_STAGE_TRACKS) {
                    fprintf(stderr, "picks: %s stage %s: track %s left out (more than %d tracks, or its id is too long)\n", gl, ps->id, ref,
                            SESSION_STAGE_TRACKS);
                    continue;
                }
                snprintf(o->tracks[o->ntracks++], SESSION_TRACK_ID, "%s", ref);
            }
        }
        if (!n) {
            if (s->nstages) fprintf(stderr, "picks: %s: none of its %d picks plays yet; every stage it has is offered\n", gl, (int)s->nstages);
            continue;
        }
        out->games |= 1u << g;
        out->n[g] = n;
    }
}

bool stage_render_path(s32 game, s32 gkind, char *out, size_t n)
{
    char id[PICKS_ID_MAX], nid[PICKS_ID_MAX], rel[160];
    if (game < 0 || game >= MGAME_COUNT || !picks_stage_id(game, gkind, id, sizeof id)) return false;
    norm(id, nid, sizeof nid);
    if (!nid[0]) return false;
    snprintf(rel, sizeof rel, "stage_render/%s/%s.png", kManifestGameKeys[game], nid);
    return sm_cache_path(out, n, rel) != NULL;
}

// A content stage of game g by its pick id or its label (normalised), playable; -1 none.
static s32 stage_by_key(const SessionContent *c, s32 g, const char *key)
{
    char want[PICKS_ID_MAX], id[PICKS_ID_MAX], have[PICKS_ID_MAX];
    norm(key, want, sizeof want);
    for (s32 j = 0; j < c->nstages; j++)
        if (c->stages[j].game == g && c->stages[j].ok && picks_stage_id(g, c->stages[j].gkind, id, sizeof id) &&
            (norm(id, have, sizeof have), !strcmp(have, want)))
            return j;
    for (s32 j = 0; j < c->nstages; j++)
        if (c->stages[j].game == g && c->stages[j].ok && (norm(c->stages[j].label, have, sizeof have), !strcmp(have, want))) return j;
    return -1;
}

void stagelist_resolve(const StageList *l, const SessionContent *c, SessionPicks *p)
{
    p->nstacks = 0;
    memset(p->stack_n, 0, sizeof p->stack_n);
    for (s32 i = 0; l && i < l->n && p->nstacks < SESSION_MAX_STACKS; i++) {
        const StageListStack *ls = &l->s[i];
        s32 k = p->nstacks, n = 0;
        for (s32 j = 0; j < ls->nkeys; j++) {
            char gk[PICKS_ID_MAX];
            snprintf(gk, sizeof gk, "%s", ls->keys[j]);
            char *colon = strchr(gk, ':');
            if (!colon) continue;
            *colon = 0;
            s32 g = -1;
            for (s32 q = 0; q < MGAME_COUNT; q++)
                if (!strcmp(gk, kManifestGameKeys[q])) g = q;
            if (g < 0) {
                fprintf(stderr, "stage list: %s: not a game the engine plays; left out\n", ls->keys[j]);
                continue;
            }
            if (!(c->games & (1u << g))) continue;   // (a game this machine hasn't: quietly)
            s32 at = stage_by_key(c, g, colon + 1);
            if (at < 0) {
                fprintf(stderr, "stage list: %s isn't playable yet; left out\n", ls->keys[j]);
                continue;
            }
            bool dup = false;
            for (s32 q = 0; q < n; q++) dup |= p->stack_game[k][q] == (u8)g;
            if (dup) {
                fprintf(stderr, "stage list: %s: its stack has a %s stage already; left out\n", ls->keys[j], kManifestGameKeys[g]);
                continue;
            }
            p->stack_game[k][n] = (u8)g;
            p->stack_gkind[k][n] = (s16)c->stages[at].gkind;
            n++;
        }
        if (n) p->stack_n[p->nstacks++] = (u8)n;
    }
}

// The stacks of p as c's stage indices (stages c lacks dropped, a stack with none left out).
static void apply_stacks(SessionContent *c, const SessionPicks *p)
{
    c->nstacks = 0;
    for (s32 k = 0; p && k < p->nstacks && k < SESSION_MAX_STACKS; k++) {
        s16 *o = c->stacks[c->nstacks];
        s32 n = 0;
        for (s32 g = 0; g < MGAME_COUNT; g++) o[g] = -1;
        for (s32 j = 0; j < p->stack_n[k] && j < MGAME_COUNT; j++)
            for (s32 i = 0; i < c->nstages; i++)
                if (c->stages[i].game == p->stack_game[k][j] && c->stages[i].gkind == p->stack_gkind[k][j] && c->stages[i].ok) {
                    o[n++] = (s16)i;
                    break;
                }
        if (n) c->nstacks++;
    }
}

static bool stacked(const SessionPicks *p, s32 g, s32 gkind)
{
    for (s32 k = 0; k < p->nstacks && k < SESSION_MAX_STACKS; k++)
        for (s32 j = 0; j < p->stack_n[k] && j < MGAME_COUNT; j++)
            if (p->stack_game[k][j] == (u8)g && p->stack_gkind[k][j] == gkind) return true;
    return false;
}

void session_content_apply_picks(SessionContent *c, const SessionPicks *p)
{
    if (!p || (!p->games && !p->nstacks)) return;
    SessionStage *out = malloc(sizeof c->stages);
    s32 n = 0, def[MGAME_COUNT];
    for (s32 g = 0; g < MGAME_COUNT; g++) def[g] = -1;
    for (s32 g = 0; g < MGAME_COUNT; g++) {
        s32 first = n;
        if (p->games >> g & 1u)
            for (s32 k = 0; k < p->n[g] && k < SESSION_PICKS_MAX; k++) {
                const SessionPickStage *ps = &p->st[g][k];
                for (s32 i = 0; i < c->nstages; i++) {
                    const SessionStage *st = &c->stages[i];
                    if (st->game != g || st->gkind != ps->gkind || !st->ok) continue;
                    bool dup = false;
                    for (s32 j = first; j < n; j++) dup |= out[j].gkind == st->gkind;
                    if (dup) break;
                    if (i == c->default_stage[g]) def[g] = n;
                    SessionStage o = *st;
                    o.ntracks = 0;
                    memset(o.tracks, 0, sizeof o.tracks);
                    memset(o.tmeta, 0, sizeof o.tmeta);
                    for (s32 t = 0; t < SESSION_STAGE_TRACKS; t++) o.tmeta[t].art = -1;
                    for (s32 t = 0; t < ps->ntracks && t < SESSION_STAGE_TRACKS; t++) {
                        o.tmeta[o.ntracks] = ps->meta[t];
                        memcpy(o.tracks[o.ntracks++], ps->tracks[t], SESSION_TRACK_ID);
                    }
                    memcpy(o.tw, ps->tw, sizeof o.tw);   // (the game music's shares: picks_set_music)
                    out[n++] = o;
                    break;
                }
            }
        if (n > first)   // governed: the stages the stage list stacks follow its picks (the stacks keep what they name), and a special event's own
            for (s32 i = 0; i < c->nstages; i++) {
                const SessionStage *st = &c->stages[i];
                if (st->game != g || !st->ok || (!stacked(p, g, st->gkind) && !session_stage_event_only(st) && !(g == MGAME_SSB64 && st->gkind == 14))) continue;   // (14: Duel Zone, for the 1P ladder)
                bool dup = false;
                for (s32 j = first; j < n; j++) dup |= out[j].gkind == st->gkind;
                if (dup) continue;
                if (i == c->default_stage[g]) def[g] = n;
                SessionStage o = *st;
                o.ntracks = 0;   // (its own tracks are picks.toml's: none for a stage it doesn't pick)
                memset(o.tw, 0, sizeof o.tw);
                memset(o.tracks, 0, sizeof o.tracks);
                memset(o.tmeta, 0, sizeof o.tmeta);
                for (s32 t = 0; t < SESSION_STAGE_TRACKS; t++) o.tmeta[t].art = -1;
                out[n++] = o;
            }
        if (n == first) {   // not governed, or none of its picks is here: every stage of the game, as it was
            for (s32 i = 0; i < c->nstages; i++)
                if (c->stages[i].game == g) {
                    if (i == c->default_stage[g]) def[g] = n;
                    out[n++] = c->stages[i];
                }
        } else if (def[g] < 0)
            def[g] = first;
    }
    memcpy(c->stages, out, sizeof *out * (size_t)n);
    c->nstages = n;
    for (s32 g = 0; g < MGAME_COUNT; g++) c->default_stage[g] = (c->games >> g & 1u) ? def[g] : -1;
    free(out);
    apply_stacks(c, p);
}

// --- the game songs' odds (data/music/game_songs.toml) -----------------------------------------------------------------

// A bare number (digits, at most one '.') or true / false, as text.
static void px_word(Px *x, char *out, size_t cap)
{
    size_t k = 0;
    while (bare_ch(px_peek(x)) || px_peek(x) == '.') {
        if (k + 1 < cap) out[k++] = x->s[x->at];
        x->at++;
    }
    out[k] = 0;
    if (!k) px_fail(x, "expected a number, true or false");
}

// One inline table: { odds = N } (weight, day, night: checked and ignored since 2026-12-23).
static void gs_entry(Px *x, GameSong *e)
{
    if (px_peek(x) != '{') {
        px_fail(x, "expected { odds = N, weight = W, day = true|false, night = true|false }");
        return;
    }
    x->at++;
    for (;;) {
        px_blank(x);
        if (px_peek(x) == '}') {
            x->at++;
            return;
        }
        char key[16], val[32];
        px_key(x, key, sizeof key);
        px_blank(x);
        if (px_peek(x) != '=') px_fail(x, "expected = after a key");
        if (x->bad) return;
        x->at++;
        px_blank(x);
        px_word(x, val, sizeof val);
        if (x->bad) return;
        char *end = NULL;
        if (!strcmp(key, "odds")) {
            unsigned long v = strtoul(val, &end, 10);
            if (!end || *end || end == val || v > 1000000ul) { px_fail(x, "odds is a whole number from 0 to 1000000"); return; }
            e->has_odds = true;
            e->odds = (u32)v;
        } else if (!strcmp(key, "weight")) {
            double v = strtod(val, &end);
            if (!end || *end || end == val || !(v >= 0.0 && v <= 65.535))
                { px_fail(x, "weight is a number from 0 to 65.535"); return; }
        } else if (!strcmp(key, "day") || !strcmp(key, "night")) {
            if (strcmp(val, "true") && strcmp(val, "false")) { px_fail(x, "day and night are true or false"); return; }
        } else {
            { px_fail(x, "unknown key in a game song (odds, weight, day, night)"); return; }
        }
        px_blank(x);
        if (px_peek(x) == ',') x->at++;
        else if (px_peek(x) != '}') { px_fail(x, "expected , or } in a game song"); return; }
    }
}

int gamesongs_parse(GameSongs *gs, const char *text, size_t len, char *err, size_t errlen)
{
    memset(gs, 0, sizeof *gs);
    char scratch[8];
    if (!err) err = scratch, errlen = sizeof scratch;
    err[0] = 0;
    Px x = { text, len, 0, 1, err, errlen, false };
    s32 game = -1, version = 0;
    char stage[PICKS_ID_MAX] = "";
    bool in_table = false;
    while (!x.bad) {
        px_space(&x);
        if (px_peek(&x) < 0) break;
        if (px_peek(&x) == '[') {
            x.at++;
            px_blank(&x);
            char a[32], b[PICKS_ID_MAX] = "";
            px_key(&x, a, sizeof a);
            if (px_peek(&x) == '.') {
                x.at++;
                px_key(&x, b, sizeof b);
            }
            px_blank(&x);
            if (px_peek(&x) != ']') px_fail(&x, "expected ] after a table name");
            if (x.bad) break;
            x.at++;
            px_eol(&x);
            game = -1;
            for (s32 g = 0; g < MGAME_COUNT; g++)
                if (!strcmp(a, kManifestGameKeys[g])) game = g;
            if (game < 0 || !b[0] || !id_ok(b)) {
                px_fail(&x, "a table is [<game>.<stage id>] (ssb64, melee, brawl, sm4sh, ultimate)");
                break;
            }
            snprintf(stage, sizeof stage, "%s", b);
            in_table = true;
            continue;
        }
        char key[SESSION_TRACK_ID];
        s32 kline = x.line;
        px_key(&x, key, sizeof key);
        px_blank(&x);
        if (px_peek(&x) != '=') px_fail(&x, "expected = after a key");
        if (x.bad) break;
        x.at++;
        px_blank(&x);
        if (!in_table) {
            char v[16];
            px_word(&x, v, sizeof v);
            if (strcmp(key, "version")) px_fail(&x, "unknown key before the first table (only version)");
            else version = atoi(v);
        } else {
            if (strcmp(key, "*") && !id_ok(key)) {
                px_fail(&x, "a track id is empty, too long or holds whitespace, '\"', '\\' or ':'");
                break;
            }
            if (gs->n >= GAMESONGS_MAX) {
                px_fail(&x, "too many game songs (512 at most)");
                break;
            }
            GameSong *e = &gs->s[gs->n];
            memset(e, 0, sizeof *e);
            e->game = (u8)game;
            e->line = kline;
            snprintf(e->stage, sizeof e->stage, "%s", stage);
            snprintf(e->track, sizeof e->track, "%s", key);
            gs_entry(&x, e);
            for (s32 i = 0; i < gs->n && !x.bad; i++)
                if (gs->s[i].game == e->game && !strcmp(gs->s[i].stage, e->stage) && !strcmp(gs->s[i].track, e->track)) px_fail(&x, "that track is named already");
            gs->n++;
        }
        if (!x.bad) px_eol(&x);
    }
    if (!x.bad && version != 1) {
        snprintf(err, errlen, "version %d (this build reads version 1)", (int)version);
        x.bad = true;
    }
    if (x.bad) {
        memset(gs, 0, sizeof *gs);
        return -1;
    }
    return 0;
}

int gamesongs_load(GameSongs *gs, const char *path, char *err, size_t errlen)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, errlen, "%s: can't open", path);
        memset(gs, 0, sizeof *gs);
        return -1;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *text = malloc(n > 0 ? (size_t)n : 1);
    size_t got = n > 0 ? fread(text, 1, (size_t)n, f) : 0;
    fclose(f);
    int r = gamesongs_parse(gs, text, got, err, errlen);
    free(text);
    return r;
}

static const GameSong *gs_find(const GameSongs *gs, s32 g, const char *stage, const char *track)
{
    char a[PICKS_ID_MAX], b[PICKS_ID_MAX];
    norm(stage, a, sizeof a);
    for (s32 i = 0; i < gs->n; i++) {
        if (gs->s[i].game != g || strcmp(gs->s[i].track, track)) continue;
        norm(gs->s[i].stage, b, sizeof b);
        if (!strcmp(a, b)) return &gs->s[i];
    }
    return NULL;
}

void picks_set_music(SessionPicks *p, const GameSongs *gs)
{
    for (s32 g = 0; p && g < MGAME_COUNT; g++)
        for (s32 k = 0; (p->games >> g & 1u) && k < p->n[g] && k < SESSION_PICKS_MAX; k++) {
            SessionPickStage *s = &p->st[g][k];
            memset(s->tw, 0, sizeof s->tw);
            char id[PICKS_ID_MAX];
            if (!gs || !picks_stage_id(g, s->gkind, id, sizeof id)) continue;
            const s32 nt = s->ntracks < SESSION_STAGE_TRACKS ? s->ntracks : SESSION_STAGE_TRACKS;
            const GameSong *e[SESSION_STAGE_TRACKS] = { 0 };
            u64 total = 0;
            bool odds = nt > 0;
            for (s32 t = 0; t < nt; t++) {
                e[t] = gs_find(gs, g, id, s->tracks[t]);
                odds &= e[t] && e[t]->has_odds;
                total += e[t] && e[t]->has_odds ? e[t]->odds : 0;
            }
            if (!odds || !total) continue;   // (equal shares)
            for (s32 t = 0; t < nt; t++) s->tw[t] = (u16)((u64)MUSIC_W_ONE * e[t]->odds / total);
        }
}

// --- bytes ---------------------------------------------------------------------------------------------

void picks_set_meta(SessionPicks *p, SongLib *lib)
{
    for (s32 g = 0; p && g < MGAME_COUNT; g++)
        for (s32 k = 0; (p->games >> g & 1u) && k < p->n[g] && k < SESSION_PICKS_MAX; k++) {
            SessionPickStage *s = &p->st[g][k];
            for (s32 t = 0; t < s->ntracks && t < SESSION_STAGE_TRACKS; t++) theme_songlib_track(lib, g, s->tracks[t], &s->meta[t]);
        }
}

static size_t encode(const SessionPicks *p, u8 *out, size_t cap, bool meta)
{
    size_t at = 0;
#define PUT(v)                          \
    do {                                \
        if (at >= cap) return 0;        \
        out[at++] = (u8)(v);            \
    } while (0)
    const bool stacks = p && p->nstacks > 0;
    bool music = false;   // any stage's game music shares (picks_set_music)
    for (s32 g = 0; p && g < MGAME_COUNT; g++)
        for (s32 k = 0; (p->games >> g & 1u) && k < p->n[g]; k++)
            for (s32 t = 0; t < SESSION_STAGE_TRACKS; t++) music |= p->st[g][k].tw[t] != 0;
    PUT((meta ? 2 : 1) | (stacks ? 0x10 : 0) | (music ? 0x40 : 0));
    PUT(p ? p->games : 0);
    for (s32 g = 0; p && g < MGAME_COUNT; g++) {
        if (!(p->games >> g & 1u)) continue;
        PUT(p->n[g]);
        for (s32 k = 0; k < p->n[g]; k++) {
            const SessionPickStage *s = &p->st[g][k];
            PUT((u32)s->gkind & 0xFF);
            PUT(((u32)s->gkind >> 8) & 0xFF);
            PUT(s->ntracks);
            for (s32 t = 0; t < s->ntracks; t++) {
                size_t l = strnlen(s->tracks[t], SESSION_TRACK_ID - 1);
                PUT(l);
                for (size_t i = 0; i < l; i++) PUT(s->tracks[t][i]);
                if (!meta) continue;
                const SessionSong *m = &s->meta[t];
                l = strnlen(m->title, SONG_TEXT - 1);
                PUT(l);
                for (size_t i = 0; i < l; i++) PUT(m->title[i]);
                l = strnlen(m->artist, SONG_TEXT - 1);
                PUT(l);
                for (size_t i = 0; i < l; i++) PUT(m->artist[i]);
                PUT((u8)m->art);
            }
        }
    }
    if (stacks) {
        PUT(p->nstacks);
        for (s32 k = 0; k < p->nstacks; k++) {
            PUT(p->stack_n[k]);
            for (s32 j = 0; j < p->stack_n[k]; j++) {
                PUT(p->stack_game[k][j]);
                PUT((u32)p->stack_gkind[k][j] & 0xFF);
                PUT(((u32)p->stack_gkind[k][j] >> 8) & 0xFF);
            }
        }
    }
    for (s32 g = 0; music && g < MGAME_COUNT; g++)
        for (s32 k = 0; (p->games >> g & 1u) && k < p->n[g]; k++) {
            const SessionPickStage *s = &p->st[g][k];
            for (s32 t = 0; t < s->ntracks && t < SESSION_STAGE_TRACKS; t++) {
                PUT(s->tw[t] & 0xFF);
                PUT(s->tw[t] >> 8);
            }
        }
#undef PUT
    return at;
}

size_t picks_encode(const SessionPicks *p, u8 *out, size_t cap)
{
    size_t n = encode(p, out, cap, true);
    if (!n) {
        n = encode(p, out, cap, false);
        if (n) fprintf(stderr, "picks: the tracks' titles don't fit the content round; the room shows their ids\n");
    }
    return n;
}

bool picks_decode(const u8 *b, size_t n, SessionPicks *out)
{
    memset(out, 0, sizeof *out);
    if (!n) return true;
    size_t at = 0;
    bool bad = false;
#define GET() (at < n ? b[at++] : (bad = true, 0))
    u32 ver = GET();
    const bool stacks = (ver & 0x10u) != 0, music = (ver & 0x40u) != 0;
    ver &= ~0x50u;   // (0x20, the 2026-12-22 music pool's layout: refused below)
    if (ver != 1 && ver != 2) bad = true;
    u32 games = GET();
    if (games >> MGAME_COUNT) bad = true;
    for (s32 g = 0; g < MGAME_COUNT && !bad; g++) {
        if (!(games >> g & 1u)) continue;
        u32 k = GET();
        if (!k || k > SESSION_PICKS_MAX) bad = true;
        out->n[g] = (s32)k;
        for (u32 i = 0; i < k && !bad; i++) {
            SessionPickStage *s = &out->st[g][i];
            u32 lo = GET(), hi = GET();
            s->gkind = (s32)(s16)(lo | hi << 8);
            s->ntracks = GET();
            if (s->ntracks > SESSION_STAGE_TRACKS) bad = true;
            for (s32 t = 0; t < SESSION_STAGE_TRACKS; t++) s->meta[t].art = -1;
            for (u32 t = 0; t < s->ntracks && !bad; t++) {
                u32 l = GET();
                if (l >= SESSION_TRACK_ID) bad = true;
                for (u32 c = 0; c < l && !bad; c++) s->tracks[t][c] = (char)GET();
                s->meta[t].art = -1;
                if (ver < 2 || bad) continue;
                SessionSong *m = &s->meta[t];
                l = GET();
                if (l >= SONG_TEXT) bad = true;
                for (u32 c = 0; c < l && !bad; c++) m->title[c] = (char)GET();
                l = GET();
                if (l >= SONG_TEXT) bad = true;
                for (u32 c = 0; c < l && !bad; c++) m->artist[c] = (char)GET();
                m->art = (s8)GET();
                if (m->art != -1 && m->art != 0) bad = true;
            }
        }
    }
    if (stacks && !bad) {
        u32 ns = GET();
        if (!ns || ns > SESSION_MAX_STACKS) bad = true;
        out->nstacks = (s32)ns;
        for (u32 k = 0; k < ns && !bad; k++) {
            u32 sn = GET();
            if (!sn || sn > MGAME_COUNT) bad = true;
            out->stack_n[k] = (u8)sn;
            for (u32 j = 0; j < sn && !bad; j++) {
                out->stack_game[k][j] = (u8)GET();
                if (out->stack_game[k][j] >= MGAME_COUNT) bad = true;
                u32 lo = GET(), hi = GET();
                out->stack_gkind[k][j] = (s16)(lo | hi << 8);
            }
        }
    }
    for (s32 g = 0; music && g < MGAME_COUNT && !bad; g++)
        for (s32 k = 0; (games >> g & 1u) && k < out->n[g] && !bad; k++) {
            SessionPickStage *s = &out->st[g][k];
            for (s32 t = 0; t < s->ntracks && t < SESSION_STAGE_TRACKS && !bad; t++) {
                u32 lo = GET(), hi = GET();
                s->tw[t] = (u16)(lo | hi << 8);
                if (s->tw[t] > MUSIC_W_ONE) bad = true;
            }
        }
#undef GET
    if (bad || at != n) {
        memset(out, 0, sizeof *out);
        return false;
    }
    out->games = games;
    return true;
}
