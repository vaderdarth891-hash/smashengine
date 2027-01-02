// bakeport.c — see bakeport.h.
#include "bakeport.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "brawl_game.h"
#include "manifest.h"
#include "melee_game.h"
#include "ssb64_rom.h"
#include "ult_game.h"
#ifdef SM_HAVE_SM4SH
#include "sm4sh_game.h"
#include "sm4sh_fighters.h"
#include "sm_mii.h"
#include "miihead.h"
#include "ult_fighters.h"
#endif

#define BAKEPORT_MAGIC 0x31504B42u   // "BKP1"
#define BAKEPORT_BONES 0x454E4F42u   // "BONE": the bone layer's section (optional, last)
// manifest.c's kManifestGameKeys (this library doesn't link the manifest)
static const char *const kGameKeys[5] = { "ssb64", "melee", "brawl", "sm4sh", "ultimate" };
static void nrm3(f32 *o);

void bakeport_free(BakePortrait *b)
{
    if (!b) return;
    free(b->albedo), free(b->normal), free(b->aux);
    free(b->reg), free(b->mean), free(b->count), free(b->rflags);
    free(b->bone_px), free(b->slot), free(b->bone);
    memset(b, 0, sizeof *b);
}

// --- the payload ------------------------------------------------------------------------------------------------------

// A layer deflated after a horizontal delta per channel (gradients, flat runs: the normals and depth shrink a lot).
static void put_layer(SmWriter *w, const u8 *px, u32 wd, u32 ht)
{
    size_t n = (size_t)wd * ht * 4;
    u8 *d = malloc(n ? n : 1);
    for (u32 y = 0; y < ht; y++) {
        const u8 *row = px + (size_t)y * wd * 4;
        u8 *o = d + (size_t)y * wd * 4;
        for (u32 x = 0; x < wd * 4; x++) o[x] = (u8)(row[x] - (x >= 4 ? row[x - 4] : 0));
    }
    uLongf cap = compressBound((uLong)n);
    u8 *z = malloc(cap);
    if (compress2(z, &cap, d, (uLong)n, 6) != Z_OK) cap = 0;
    sm_put_u32(w, (u32)cap);
    sm_put_bytes(w, z, cap);
    free(z), free(d);
}

// A 16-bit plane (the bone layer's codes) the same way: little-endian, a horizontal delta per value, deflated.
static void put_plane16(SmWriter *w, const u16 *px, u32 wd, u32 ht)
{
    size_t n = (size_t)wd * ht;
    u8 *d = malloc(n * 2 ? n * 2 : 1);
    for (u32 y = 0; y < ht; y++)
        for (u32 x = 0; x < wd; x++) {
            const size_t i = (size_t)y * wd + x;
            const u16 v = (u16)(px[i] - (x ? px[i - 1] : 0));
            d[i * 2] = (u8)v, d[i * 2 + 1] = (u8)(v >> 8);
        }
    uLongf cap = compressBound((uLong)(n * 2));
    u8 *z = malloc(cap);
    if (compress2(z, &cap, d, (uLong)(n * 2), 6) != Z_OK) cap = 0;
    sm_put_u32(w, (u32)cap);
    sm_put_bytes(w, z, cap);
    free(z), free(d);
}

static u16 *get_plane16(SmReader *r, u32 wd, u32 ht)
{
    u32 zn = sm_get_u32(r);
    if (r->bad || zn > r->len - r->pos) return NULL;
    size_t n = (size_t)wd * ht;
    u8 *raw = malloc(n * 2 ? n * 2 : 1);
    uLongf got = (uLongf)(n * 2);
    if (uncompress(raw, &got, r->p + r->pos, zn) != Z_OK || got != n * 2) {
        free(raw);
        return NULL;
    }
    r->pos += zn;
    u16 *px = malloc(n ? n * 2 : 2);
    for (u32 y = 0; y < ht; y++)
        for (u32 x = 0; x < wd; x++) {
            const size_t i = (size_t)y * wd + x;
            const u16 v = (u16)(raw[i * 2] | raw[i * 2 + 1] << 8);
            px[i] = (u16)(v + (x ? px[i - 1] : 0));
        }
    free(raw);
    return px;
}

static u8 *get_layer(SmReader *r, u32 wd, u32 ht)
{
    u32 zn = sm_get_u32(r);
    if (r->bad || zn > r->len - r->pos) return NULL;
    size_t n = (size_t)wd * ht * 4;
    u8 *px = malloc(n ? n : 1);
    uLongf got = (uLongf)n;
    if (uncompress(px, &got, r->p + r->pos, zn) != Z_OK || got != n) {
        free(px);
        return NULL;
    }
    r->pos += zn;
    for (u32 y = 0; y < ht; y++) {
        u8 *row = px + (size_t)y * wd * 4;
        for (u32 x = 4; x < wd * 4; x++) row[x] = (u8)(row[x] + row[x - 4]);
    }
    return px;
}

bool bakeport_write(const BakePortrait *b, SmWriter *w)
{
    if (!b->albedo || !b->normal || !b->aux || b->nreg > SK_MAX_REGIONS) return false;
    sm_put_u32(w, BAKEPORT_MAGIC);
    sm_put_u32(w, BAKEPORT_VERSION);
    sm_put_u32(w, (u32)b->game), sm_put_u32(w, (u32)b->kind), sm_put_u32(w, (u32)b->costume);
    sm_put_str(w, b->fighter);
    sm_put_str(w, b->pose);
    sm_put_u32(w, b->w), sm_put_u32(w, b->h);
    for (int i = 0; i < 16; i++) sm_put_f32(w, b->view[i]);
    for (int i = 0; i < 16; i++) sm_put_f32(w, b->proj[i]);
    sm_put_f32(w, b->dnear), sm_put_f32(w, b->dfar);
    for (int i = 0; i < 4; i++) sm_put_f32(w, b->head[i]);
    sm_put_u8(w, b->head_method);
    for (int i = 0; i < 4; i++) sm_put_f32(w, b->body[i]);
    sm_put_f32(w, b->bake_ms);
    sm_put_f32(w, b->gain);
    sm_put_bytes(w, &b->species, sizeof b->species);
    sm_put_u32(w, b->nreg);
    u32 nr = b->reg ? b->nreg + 1 : 0;
    sm_put_u32(w, nr);
    if (nr) {   // (the cache is keyed by this build's BAKEPORT_VERSION and skinlabel's structs as they are)
        sm_put_bytes(w, b->reg, sizeof *b->reg * nr);
        sm_put_bytes(w, b->mean, sizeof *b->mean * nr);
        sm_put_bytes(w, b->count, sizeof *b->count * nr);
        sm_put_bytes(w, b->rflags, nr);
    }
    put_layer(w, b->albedo, b->w, b->h);
    put_layer(w, b->normal, b->w, b->h);
    put_layer(w, b->aux, b->w, b->h);
    if (b->bone_px && b->slot && b->nslot && b->bone && b->nbone) {   // the bone layer (an optional last section: readers before it stop at aux)
        sm_put_u32(w, BAKEPORT_BONES);
        sm_put_u32(w, b->nbone);
        for (u32 i = 0; i < b->nbone; i++) {
            sm_put_bytes(w, b->bone[i].name, BAKE_BONE_NAME);
            sm_put_u16(w, (u16)b->bone[i].parent);
            sm_put_u8(w, b->bone[i].body);
        }
        sm_put_u32(w, b->nslot);
        for (u32 i = 0; i < b->nslot; i++) {
            for (int k = 0; k < BAKE_SLOT_INFL; k++) sm_put_u16(w, b->slot[i].joint[k]);
            sm_put_bytes(w, b->slot[i].weight, BAKE_SLOT_INFL);
        }
        put_plane16(w, b->bone_px, b->w, b->h);
    }
    return true;
}

static bool read_head(BakePortrait *b, SmReader *rd)
{
    SmReader r = *rd;
    memset(b, 0, sizeof *b);
    if (sm_get_u32(&r) != BAKEPORT_MAGIC || sm_get_u32(&r) != BAKEPORT_VERSION) return false;
    b->game = (s32)sm_get_u32(&r), b->kind = (s32)sm_get_u32(&r), b->costume = (s32)sm_get_u32(&r);
    char *s = sm_get_str(&r);
    snprintf(b->fighter, sizeof b->fighter, "%s", s ? s : "");
    free(s);
    s = sm_get_str(&r);
    snprintf(b->pose, sizeof b->pose, "%s", s ? s : "");
    free(s);
    b->w = sm_get_u32(&r), b->h = sm_get_u32(&r);
    for (int i = 0; i < 16; i++) b->view[i] = sm_get_f32(&r);
    for (int i = 0; i < 16; i++) b->proj[i] = sm_get_f32(&r);
    b->dnear = sm_get_f32(&r), b->dfar = sm_get_f32(&r);
    for (int i = 0; i < 4; i++) b->head[i] = sm_get_f32(&r);
    b->head_method = sm_get_u8(&r);
    for (int i = 0; i < 4; i++) b->body[i] = sm_get_f32(&r);
    b->bake_ms = sm_get_f32(&r);
    b->gain = sm_get_f32(&r);
    sm_get_bytes(&r, &b->species, sizeof b->species);
    b->nreg = sm_get_u32(&r);
    u32 nr = sm_get_u32(&r);
    if (r.bad || b->w == 0 || b->h == 0 || b->w > 8192 || b->h > 8192 || b->nreg > SK_MAX_REGIONS || (nr && nr != b->nreg + 1)) {
        bakeport_free(b);
        return false;
    }
    if (nr) {
        b->reg = calloc(nr, sizeof *b->reg), b->mean = calloc(nr, sizeof *b->mean), b->count = calloc(nr, sizeof *b->count), b->rflags = calloc(nr, 1);
        sm_get_bytes(&r, b->reg, sizeof *b->reg * nr);
        sm_get_bytes(&r, b->mean, sizeof *b->mean * nr);
        sm_get_bytes(&r, b->count, sizeof *b->count * nr);
        sm_get_bytes(&r, b->rflags, nr);
    } else {
        b->nreg = 0;
    }
    if (r.bad) {
        bakeport_free(b);
        return false;
    }
    *rd = r;
    return true;
}

bool bakeport_read_head(BakePortrait *b, const u8 *p, size_t n)
{
    SmReader r = { p, n, 0, false };
    return read_head(b, &r);
}

bool bakeport_read(BakePortrait *b, const u8 *p, size_t n)
{
    SmReader r = { p, n, 0, false };
    if (!read_head(b, &r)) return false;
    b->albedo = get_layer(&r, b->w, b->h);
    b->normal = b->albedo ? get_layer(&r, b->w, b->h) : NULL;
    b->aux = b->normal ? get_layer(&r, b->w, b->h) : NULL;
    if (r.bad || !b->aux) {
        bakeport_free(b);
        return false;
    }
    if (r.len - r.pos >= 8 && sm_get_u32(&r) == BAKEPORT_BONES) {   // the bone layer (absent in older bakes: no pop-out)
        const u32 nb = sm_get_u32(&r);
        bool ok = !r.bad && nb > 0 && nb <= 65535u && (size_t)nb * (BAKE_BONE_NAME + 3) <= r.len - r.pos;
        if (ok) {
            b->bone = calloc(nb, sizeof *b->bone), b->nbone = nb;
            for (u32 i = 0; i < nb; i++) {
                sm_get_bytes(&r, b->bone[i].name, BAKE_BONE_NAME);
                b->bone[i].name[BAKE_BONE_NAME - 1] = 0;
                b->bone[i].parent = (s16)sm_get_u16(&r);
                b->bone[i].body = sm_get_u8(&r);
                if (b->bone[i].parent >= (s32)nb) b->bone[i].parent = -1;
            }
            const u32 ns = sm_get_u32(&r);
            ok = !r.bad && ns > 0 && ns <= 65536u && (size_t)ns * (3 * BAKE_SLOT_INFL) <= r.len - r.pos;
            if (ok) {
                b->slot = calloc(ns, sizeof *b->slot), b->nslot = ns;
                for (u32 i = 0; i < ns; i++) {
                    for (int k = 0; k < BAKE_SLOT_INFL; k++) b->slot[i].joint[k] = sm_get_u16(&r);
                    sm_get_bytes(&r, b->slot[i].weight, BAKE_SLOT_INFL);
                    for (int k = 0; k < BAKE_SLOT_INFL; k++)
                        if (b->slot[i].joint[k] >= nb) b->slot[i].joint[k] = 0, b->slot[i].weight[k] = 0;
                }
                b->bone_px = r.bad ? NULL : get_plane16(&r, b->w, b->h);
                for (size_t i = 0; b->bone_px && i < (size_t)b->w * b->h; i++)
                    if (b->bone_px[i] >= ns) b->bone_px[i] = 0;
            }
        }
        if (!ok || !b->bone_px) {   // (a bad section: the bake without it)
            free(b->bone_px), free(b->slot), free(b->bone);
            b->bone_px = NULL, b->slot = NULL, b->bone = NULL, b->nslot = b->nbone = 0;
        }
    }
    b->feet_x = bakeport_feet_x(b);
    return true;
}

void bakeport_labels(const BakePortrait *b, SkLabels *out)
{
    memset(out, 0, sizeof *out);
    out->species = b->species;
    out->nreg = b->reg ? b->nreg : 0;
    if (b->reg) memcpy(out->reg, b->reg, sizeof *b->reg * (b->nreg + 1));
}

u8 bakeport_label_flags(const SkTaxonomy *t, u8 label)
{
    if (!t || !label) return 0;
    const char *n = sk_label_name(t, label);
    u8 f = 0;
    if (sk_label_in(t, label, "glow") || (n && !strcmp(n, "eye.gloss"))) f |= BAKE_RF_UNLIT;
    if (sk_label_in(t, label, "eye")) f |= BAKE_RF_EYE;
    if (sk_label_in(t, label, "skin")) f |= BAKE_RF_SKIN;
    return f;
}

u32 bakeport_transforms(const BakePortrait *b, const SkRule *rules, s32 nrules, f32 *xf)
{
    for (u32 r = 0; r <= b->nreg; r++) sk_identity(xf + (size_t)r * SK_XF);
    const SkTaxonomy *t = sk_taxonomy();
    if (!t || !b->reg || !nrules) return 0;
    SkLabels *l = malloc(sizeof *l);
    bakeport_labels(b, l);
    u32 n = sk_transforms(t, l, (const f32(*)[3])b->mean, b->count, rules, nrules, xf);
    free(l);
    return n;
}

// --- the parameters -----------------------------------------------------------------------------------------------------

static s32 game_index(const char *s, size_t n)
{
    for (s32 g = 0; g < 5; g++)
        if (strlen(kGameKeys[g]) == n && !strncmp(kGameKeys[g], s, n)) return g;
    return -1;
}

void bake_pose_split(const char *s, char *motion, size_t n, f32 *frame)
{
    const char *at = strchr(s, '@');
    size_t k = at ? (size_t)(at - s) : strlen(s);
    if (k >= n) k = n - 1;
    memcpy(motion, s, k);
    motion[k] = 0;
    *frame = at ? (f32)atof(at + 1) : 0.0F;
}

static BakeSpecTable *spec_table(BakeSpecs *s, s32 game, const char *id, s32 costume)
{
    for (s32 i = 0; i < s->n; i++)
        if (s->t[i].game == game && s->t[i].costume == costume && !strcmp(s->t[i].id, id)) return &s->t[i];
    if (s->n >= BAKE_SPEC_MAX) return NULL;
    BakeSpecTable *t = &s->t[s->n++];
    memset(t, 0, sizeof *t);
    t->game = (s8)game, t->costume = (s8)costume;
    snprintf(t->id, sizeof t->id, "%s", id);
    return t;
}

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

// A quoted string at p ("..."), into out; returns past it, NULL if malformed.
static const char *get_str(const char *p, char *out, size_t n)
{
    if (*p != '"') return NULL;
    const char *e = strchr(p + 1, '"');
    if (!e) return NULL;
    size_t k = (size_t)(e - p - 1);
    if (k >= n) k = n - 1;
    memcpy(out, p + 1, k);
    out[k] = 0;
    return e + 1;
}

// One props entry: "article key=value ..." (BakeProp: keys x y z yaw scale motion frame). False if malformed.
static bool bake_prop_parse(const char *ent, BakeProp *p)
{
    memset(p, 0, sizeof *p);
    p->scale = 1.0F;
    const char *c = skip_ws(ent);
    size_t n = 0;
    while (c[n] && c[n] != ' ' && c[n] != '\t') n++;
    if (!n || n >= sizeof p->art) return false;
    memcpy(p->art, c, n);
    c = skip_ws(c + n);
    while (*c) {
        const char *eq = strchr(c, '=');
        if (!eq) return false;
        char k[16], v[BAKE_NAME];
        size_t kl = (size_t)(eq - c), vl = 0;
        const char *ve = eq + 1;
        while (ve[vl] && ve[vl] != ' ' && ve[vl] != '\t') vl++;
        if (!kl || kl >= sizeof k || !vl || vl >= sizeof v) return false;
        memcpy(k, c, kl), k[kl] = 0, memcpy(v, ve, vl), v[vl] = 0;
        char *e;
        const f32 f = strtof(v, &e);
        const bool num = e != v && !*e;
        if (!strcmp(k, "motion")) snprintf(p->motion, sizeof p->motion, "%s", v);
        else if (!num) return false;
        else if (!strcmp(k, "x")) p->pos[0] = f;
        else if (!strcmp(k, "y")) p->pos[1] = f;
        else if (!strcmp(k, "z")) p->pos[2] = f;
        else if (!strcmp(k, "yaw")) p->yaw = f;
        else if (!strcmp(k, "scale")) p->scale = f > 0.0F ? f : 1.0F;
        else if (!strcmp(k, "frame")) p->frame = f;
        else return false;
        c = skip_ws(ve + vl);
    }
    return true;
}

int bake_specs_parse(BakeSpecs *s, const char *text, char *err, size_t errlen)
{
    memset(s, 0, sizeof *s);
    if (err && errlen) err[0] = 0;
    BakeSpecTable *cur = NULL;
    int line = 0;
    for (const char *p = text; p && *p;) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char buf[512];
        if (len >= sizeof buf) len = sizeof buf - 1;
        memcpy(buf, p, len);
        buf[len] = 0;
        p = eol ? eol + 1 : NULL;
        line++;
        char *hash = NULL;   // a comment (outside quotes)
        bool q = false;
        for (char *c = buf; *c; c++) {
            if (*c == '"') q = !q;
            else if (*c == '#' && !q) { hash = c; break; }
        }
        if (hash) *hash = 0;
        const char *l = skip_ws(buf);
        if (!*l || *l == '\r') continue;
        if (*l == '[') {   // [global] [game] [game.id] [game.id.cN] ([game."ns:id"])
            char segs[3][64] = { "", "", "" };
            s32 ns = 0;
            const char *c = l + 1;
            while (*c && *c != ']' && ns < 3) {
                if (*c == '"') {
                    c = get_str(c, segs[ns], sizeof segs[ns]);
                    if (!c) goto bad;
                } else {
                    size_t k = 0;
                    while (*c && *c != '.' && *c != ']' && k + 1 < sizeof segs[ns]) segs[ns][k++] = *c++;
                    segs[ns][k] = 0;
                }
                ns++;
                if (*c == '.') c++;
            }
            if (*c != ']') goto bad;
            s32 game = -1, costume = -1;
            if (ns == 1 && !strcmp(segs[0], "global")) game = -1;
            else if ((game = game_index(segs[0], strlen(segs[0]))) < 0) {
                snprintf(err, errlen, "line %d: unknown game \"%s\"", line, segs[0]);
                return -1;
            }
            if (ns == 3) {
                if (segs[2][0] != 'c' || !segs[2][1]) goto bad;
                costume = atoi(segs[2] + 1);
            }
            cur = spec_table(s, game, ns >= 2 ? segs[1] : "", costume);
            if (!cur) {
                snprintf(err, errlen, "line %d: too many tables", line);
                return -1;
            }
            continue;
        }
        if (!cur) {
            snprintf(err, errlen, "line %d: a key outside a table", line);
            return -1;
        }
        char key[32];
        size_t k = 0;
        while (*l && *l != ' ' && *l != '=' && *l != '\t' && k + 1 < sizeof key) key[k++] = *l++;
        key[k] = 0;
        l = skip_ws(l);
        if (*l != '=') goto bad;
        l = skip_ws(l + 1);
        BakeSpec *b = &cur->s;
        char sv[64];
        if (!strncmp(key, "cell_", 5)) {   // the grid cell's own render (BakeCellOv)
            BakeCellOv *c = &b->cell;
            const char *ck = key + 5;
            if (!strcmp(ck, "pose") || !strcmp(ck, "face")) {
                if (!get_str(l, sv, sizeof sv)) goto bad;
                if (ck[0] == 'p') bake_pose_split(sv, c->motion, sizeof c->motion, &c->frame), c->set |= BC_POSE;
                else bake_pose_split(sv, c->face, sizeof c->face, &c->face_frame), c->set |= BC_FACE;
            } else if (!strcmp(ck, "yaw") || !strcmp(ck, "fov")) {
                char *e;
                f32 v = strtof(l, &e);
                if (e == l) goto bad;
                if (ck[0] == 'y') c->yaw = v, c->set |= BC_YAW;
                else c->fov = v < 2.0F ? 2.0F : v > 90.0F ? 90.0F : v, c->set |= BC_FOV;
            } else if (!strcmp(ck, "camera") || !strcmp(ck, "bodies")) {
                if (*l != '[') goto bad;
                l++;
                s32 nv = 0;
                f32 v[(BAKE_BODIES - 1) * BAKE_BODY_F];
                while (*(l = skip_ws(l)) && *l != ']' && nv < (BAKE_BODIES - 1) * BAKE_BODY_F) {
                    char *e;
                    v[nv] = strtof(l, &e);
                    if (e == l) goto bad;
                    nv++;
                    l = skip_ws(e);
                    if (*l == ',') l++;
                }
                if (*l != ']') goto bad;
                if (ck[0] == 'c') {
                    if (nv != 6 || v[5] <= 0.0F) goto bad;
                    memcpy(c->cam, v, sizeof c->cam), c->set |= BC_CAMERA;
                } else {
                    const s32 st = nv % 5 == 0 ? 5 : 3;
                    if (nv % st || !nv) goto bad;
                    memset(c->body, 0, sizeof c->body);
                    for (s32 k = 0; k < nv; k++) c->body[k / st][k % st] = v[k];
                    c->nbody_set = (u8)(nv / st), c->set |= BC_BODIES;
                }
            } else {
                snprintf(err, errlen, "line %d: unknown key \"%s\"", line, key);
                return -1;
            }
            cur->set |= BS_CELL;
            continue;
        }
        if (!strcmp(key, "pose") || !strcmp(key, "still") || !strcmp(key, "face")) {
            if (!get_str(l, sv, sizeof sv)) goto bad;
            if (key[0] != 'f') bake_pose_split(sv, b->motion, sizeof b->motion, &b->frame), cur->set |= BS_POSE;
            else bake_pose_split(sv, b->face, sizeof b->face, &b->face_frame), cur->set |= BS_FACE;
        } else if (!strcmp(key, "idle") || !strcmp(key, "select") || !strcmp(key, "select_idle")) {
            if (!get_str(l, sv, sizeof sv)) goto bad;
            if (key[0] == 'i') snprintf(b->idle, sizeof b->idle, "%s", sv), cur->set |= BS_IDLE;
            else if (key[6]) snprintf(b->select_idle, sizeof b->select_idle, "%s", sv), cur->set |= BS_SELECT_IDLE;
            else snprintf(b->select, sizeof b->select, "%s", sv), cur->set |= BS_SELECT;
        } else if (!strcmp(key, "idle_loop") || !strcmp(key, "select_idle_loop")) {
            s32 k = key[0] == 's', mode = -1;
            if (!get_str(l, sv, sizeof sv)) goto bad;
            for (s32 i = 0; i < BAKE_LOOP_MODES; i++)
                if (!strcmp(sv, kBakeLoopNames[i])) mode = i;
            if (mode < 0) {
                snprintf(err, errlen, "line %d: %s is \"wrap\", \"pingpong\" or \"hold\"", line, key);
                return -1;
            }
            b->loop_mode[k] = (u8)mode, cur->set |= k ? BS_SELECT_IDLE_LOOP : BS_IDLE_LOOP;
        } else if (!strcmp(key, "idle_speed") || !strcmp(key, "select_idle_speed")) {
            s32 k = key[0] == 's';
            char *e;
            f32 v = strtof(l, &e);
            if (e == l || !(v > 0.0F && v <= 8.0F)) goto bad;   // (any slowing down: 0.04 is a real choice)
            b->loop_speed[k] = v, cur->set |= k ? BS_SELECT_IDLE_SPEED : BS_IDLE_SPEED;
        } else if (!strcmp(key, "silhouette_outline")) {
            b->sil_outline = !strncmp(l, "true", 4);
            if (!b->sil_outline && strncmp(l, "false", 5)) goto bad;
            cur->set |= BS_SIL_OUTLINE;
        } else if (!strcmp(key, "expand_on")) {
            b->expand_on = !strncmp(l, "true", 4);
            if (!b->expand_on && strncmp(l, "false", 5)) goto bad;
            cur->set |= BS_EXPAND_ON;
        } else if (!strcmp(key, "fx")) {
            b->fx = !strncmp(l, "true", 4);
            if (!b->fx && strncmp(l, "false", 5)) goto bad;
            cur->set |= BS_FX;
        } else if (!strcmp(key, "select_idle_link")) {
            b->select_idle_link = !strncmp(l, "true", 4);
            if (!b->select_idle_link && strncmp(l, "false", 5)) goto bad;
            cur->set |= BS_SELECT_IDLE_LINK;
        } else if (!strcmp(key, "idle_seam") || !strcmp(key, "select_idle_seam")) {
            s32 k = key[0] == 's';
            char *e;
            f32 v = strtof(l, &e);
            if (e == l || v < 0.0F) goto bad;
            b->loop_seam[k] = v, cur->set |= k ? BS_SELECT_IDLE_SEAM : BS_IDLE_SEAM;
        } else if (!strcmp(key, "still_play")) {
            if (*l == '"') {
                if (!get_str(l, sv, sizeof sv) || strcmp(sv, "end")) goto bad;
                b->still_play = BAKE_STILL_PLAY_END;
            } else {
                char *e;
                f32 v = strtof(l, &e);
                if (e == l || v < 0.0F) goto bad;
                b->still_play = v;
            }
            cur->set |= BS_STILL_PLAY;
        } else if (!strcmp(key, "spin")) {
            b->spin = !strncmp(l, "true", 4);
            if (!b->spin && strncmp(l, "false", 5)) goto bad;
            cur->set |= BS_SPIN;
        } else if (!strcmp(key, "camera") || !strcmp(key, "select_frames") || !strcmp(key, "blend") || !strcmp(key, "idle_frames") ||
                   !strcmp(key, "select_idle_frames")) {
            if (*l != '[') goto bad;
            l++;
            s32 nv = 0;
            f32 v[8];
            while (*(l = skip_ws(l)) && *l != ']' && nv < 8) {
                char *e;
                v[nv] = strtof(l, &e);
                if (e == l) goto bad;
                nv++;
                l = skip_ws(e);
                if (*l == ',') l++;
            }
            if (*l != ']') goto bad;
            if (key[0] == 'c') {
                if (nv != 6 || v[5] <= 0.0F) goto bad;
                memcpy(b->cam, v, sizeof b->cam), b->has_cam = true, cur->set |= BS_CAMERA;
            } else if (key[0] == 'i' || !strcmp(key, "select_idle_frames")) {
                if (nv != 2) goto bad;
                s32 k = key[0] == 's';
                b->loop_from[k] = v[0], b->loop_to[k] = v[1], cur->set |= k ? BS_SELECT_IDLE_FRAMES : BS_IDLE_FRAMES;
            } else if (key[0] == 's') {
                if (nv != 2) goto bad;
                b->select_from = v[0], b->select_to = v[1], cur->set |= BS_SELECT_FRAMES;
            } else {
                if (nv != 3 || v[0] < 0.0F || v[1] < 0.0F || v[2] < 0.0F) goto bad;
                memcpy(b->blend, v, sizeof b->blend), cur->set |= BS_BLEND;
            }
        } else if (!strcmp(key, "anchor")) {
            if (!get_str(l, sv, sizeof sv)) goto bad;
            if (!strcmp(sv, "face")) b->anchor = BAKE_ANCHOR_FACE;
            else if (!strcmp(sv, "body")) b->anchor = BAKE_ANCHOR_BODY;
            else {
                snprintf(err, errlen, "line %d: anchor is \"face\" or \"body\"", line);
                return -1;
            }
            cur->set |= BS_ANCHOR;
        } else if (!strcmp(key, "crop_zoom") || !strcmp(key, "flat_zoom") || !strcmp(key, "player_zoom")) {
            char *e;
            f32 v = strtof(l, &e);
            if (e == l) goto bad;
            v = v < 0.1F ? 0.1F : v > 10.0F ? 10.0F : v;
            if (key[0] == 'c') b->crop_zoom = v, cur->set |= BS_CROP_ZOOM;
            else if (key[0] == 'p') b->player_zoom = v, cur->set |= BS_PLAYER_ZOOM;
            else b->flat_zoom = v, cur->set |= BS_FLAT_ZOOM;
        } else if (!strcmp(key, "draw_top") || !strcmp(key, "draw_left") || !strcmp(key, "draw_right")) {
            char *e;
            f32 v = strtof(l, &e);
            if (e == l) goto bad;
            const s32 k = key[5] == 't' ? BAKE_LIMIT_TOP : key[5] == 'l' ? BAKE_LIMIT_LEFT : BAKE_LIMIT_RIGHT;
            b->limit[k] = v < -1.0F ? -1.0F : v > 4.0F ? 4.0F : v, b->has_limit[k] = true;
            cur->set |= k == BAKE_LIMIT_TOP ? BS_DRAW_TOP : k == BAKE_LIMIT_LEFT ? BS_DRAW_LEFT : BS_DRAW_RIGHT;
        } else if (!strcmp(key, "head") || !strcmp(key, "crop_offset") || !strcmp(key, "flat_offset") || !strcmp(key, "player_offset")) {
            if (*l != '[') goto bad;
            l++;
            s32 nv = 0;
            f32 v[4];
            while (*(l = skip_ws(l)) && *l != ']' && nv < 4) {
                char *e;
                v[nv] = strtof(l, &e);
                if (e == l) goto bad;
                nv++;
                l = skip_ws(e);
                if (*l == ',') l++;
            }
            if (*l != ']') goto bad;
            if (key[0] == 'h') {
                if (nv != 4 || v[2] <= v[0] || v[3] <= v[1]) goto bad;
                memcpy(b->head, v, sizeof b->head), b->has_head = true, cur->set |= BS_HEAD;
            } else if (key[0] == 'c') {
                if (nv != 2) goto bad;
                b->crop_off[0] = v[0], b->crop_off[1] = v[1], cur->set |= BS_CROP_OFFSET;
            } else if (key[0] == 'p') {
                if (nv != 2) goto bad;
                b->player_off[0] = v[0], b->player_off[1] = v[1], cur->set |= BS_PLAYER_OFFSET;
            } else {
                if (nv != 2) goto bad;
                b->flat_off[0] = v[0], b->flat_off[1] = v[1], cur->set |= BS_FLAT_OFFSET;
            }
        } else if (!strcmp(key, "yaw") || !strcmp(key, "fov") || !strcmp(key, "zoom")) {
            char *e;
            f32 v = strtof(l, &e);
            if (e == l) goto bad;
            if (key[0] == 'y') b->yaw = v, cur->set |= BS_YAW;
            else if (key[0] == 'f') b->fov = v < 2.0F ? 2.0F : v > 90.0F ? 90.0F : v, cur->set |= BS_FOV;
            else b->zoom = v < 0.1F ? 0.1F : v > 10.0F ? 10.0F : v, cur->set |= BS_ZOOM;
        } else if (!strcmp(key, "skip")) {
            b->skip = !strncmp(l, "true", 4);
            if (!b->skip && strncmp(l, "false", 5)) goto bad;
            cur->set |= BS_SKIP;
        } else if (!strcmp(key, "expand")) {
            if (*l != '[') goto bad;
            l++;
            f32 amt[6] = { 0, 0, 0, 0, 0, 0 };
            s32 np = 0;
            while (*(l = skip_ws(l)) && *l != ']' && np < 6) {
                char *e;
                const f32 ev = strtof(l, &e);
                if (e == l) goto bad;
                l = skip_ws(e);
                if (*l == ',') l++;
                const f32 av = strtof(l, &e);
                if (e == l || ev < 0.0F || ev > 5.0F || av < 0.0F || av > 2.0F) goto bad;
                l = skip_ws(e);
                if (*l == ',') l++;
                amt[(s32)ev] = av, np++;
            }
            if (*l != ']') goto bad;   // ("expand = []", none: what the pose studio writes for an expansion cleared to zero; it overrides an inherited one)
            memcpy(b->expand, amt, sizeof amt), cur->set |= BS_EXPAND;
        } else if (!strcmp(key, "popout") || !strcmp(key, "popout_add") || !strcmp(key, "popout_remove")) {
            if (*l != '[') goto bad;
            l++;
            const s32 which = key[6] == 0 ? 0 : key[7] == 'a' ? 1 : 2, room = which ? BAKE_POP_REGIONS : BAKE_POP_BONES;
            const size_t cap = which ? BAKE_POP_REGION : BAKE_BONE_NAME;
            char *dst = which == 0 ? &b->pop[0][0] : which == 1 ? &b->pop_add[0][0] : &b->pop_rem[0][0];
            s32 nv = 0;
            while (*(l = skip_ws(l)) && *l != ']') {
                char nm[64];
                if (!(l = get_str(l, nm, sizeof nm)) || !nm[0] || strlen(nm) >= cap) goto bad;
                if (nv >= room) {
                    snprintf(err, errlen, "line %d: %s holds at most %d names", line, key, (int)room);
                    return -1;
                }
                snprintf(dst + (size_t)nv * cap, cap, "%s", nm);
                nv++;
                l = skip_ws(l);
                if (*l == ',') l++;
            }
            if (*l != ']') goto bad;
            if (which == 0) b->npop = (u8)nv, cur->set |= BS_POPOUT;
            else if (which == 1) b->npop_add = (u8)nv, cur->set |= BS_POPOUT_ADD;
            else b->npop_rem = (u8)nv, cur->set |= BS_POPOUT_REMOVE;
        } else if (!strcmp(key, "props")) {
            if (*l != '[') goto bad;
            l++;
            s32 nv = 0;
            BakeProp pv[BAKE_PROPS];
            memset(pv, 0, sizeof pv);
            while (*(l = skip_ws(l)) && *l != ']') {
                char ent[160];
                if (!(l = get_str(l, ent, sizeof ent)) || nv >= BAKE_PROPS || !bake_prop_parse(ent, &pv[nv])) goto bad;
                nv++;
                l = skip_ws(l);
                if (*l == ',') l++;
            }
            if (*l != ']') goto bad;
            memcpy(b->prop, pv, sizeof pv), b->nprop = (u8)nv, cur->set |= BS_PROPS;
        } else if (!strcmp(key, "bodies")) {
            if (*l != '[') goto bad;
            l++;
            s32 nv = 0;
            f32 v[(BAKE_BODIES - 1) * BAKE_BODY_F];
            while (*(l = skip_ws(l)) && *l != ']' && nv < (BAKE_BODIES - 1) * BAKE_BODY_F) {
                char *e;
                v[nv] = strtof(l, &e);
                if (e == l) goto bad;
                nv++;
                l = skip_ws(e);
                if (*l == ',') l++;
            }
            // (x, y, scale per body, or x, y, scale, z, yaw: 3, 6, 9 numbers against 5, 10, 15 never mix up)
            const s32 st = nv % 5 == 0 ? 5 : 3;
            if (*l != ']' || nv % st || !nv) goto bad;
            memset(b->body, 0, sizeof b->body);
            for (s32 k = 0; k < nv; k++) b->body[k / st][k % st] = v[k];
            b->nbody_set = (u8)(nv / st), cur->set |= BS_BODIES;
        } else if (!strcmp(key, "offset") || !strcmp(key, "costumes")) {
            if (*l != '[') goto bad;
            l++;
            s32 nv = 0;
            f32 v[16];
            while (*(l = skip_ws(l)) && *l != ']' && nv < 16) {
                char *e;
                v[nv] = strtof(l, &e);
                if (e == l) goto bad;
                nv++;
                l = skip_ws(e);
                if (*l == ',') l++;
            }
            if (*l != ']') goto bad;
            if (key[0] == 'o') {
                if (nv != 2) goto bad;
                b->off[0] = v[0], b->off[1] = v[1], cur->set |= BS_OFFSET;
            } else {
                b->ncostumes = nv;
                for (s32 i = 0; i < nv; i++) b->costumes[i] = (s32)v[i];
                cur->set |= BS_COSTUMES;
            }
        } else {
            snprintf(err, errlen, "line %d: unknown key \"%s\"", line, key);
            return -1;
        }
        continue;
    bad:
        snprintf(err, errlen, "line %d: malformed", line);
        return -1;
    }
    return 0;
}

int bake_specs_load(BakeSpecs *s, const char *path, char *err, size_t errlen)
{
    memset(s, 0, sizeof *s);
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *t = malloc((size_t)(n > 0 ? n : 0) + 1);
    size_t got = n > 0 ? fread(t, 1, (size_t)n, f) : 0;
    t[got] = 0;
    fclose(f);
    int r = bake_specs_parse(s, t, err, errlen);
    free(t);
    return r;
}

static void spec_apply(BakeSpec *o, const BakeSpecTable *t)
{
    if (!t) return;
    const BakeSpec *s = &t->s;
    if (t->set & BS_POSE) memcpy(o->motion, s->motion, sizeof o->motion), o->frame = s->frame;
    if (t->set & BS_FACE) memcpy(o->face, s->face, sizeof o->face), o->face_frame = s->face_frame;
    if (t->set & BS_YAW) o->yaw = s->yaw;
    if (t->set & BS_FOV) o->fov = s->fov;
    if (t->set & BS_ANCHOR) o->anchor = s->anchor;
    if (t->set & BS_ZOOM) o->zoom = s->zoom;
    if (t->set & BS_OFFSET) o->off[0] = s->off[0], o->off[1] = s->off[1];
    if (t->set & BS_HEAD) o->has_head = s->has_head, memcpy(o->head, s->head, sizeof o->head);
    if (t->set & BS_CROP_ZOOM) o->crop_zoom *= s->crop_zoom;   // (these two compose down the chain)
    if (t->set & BS_CROP_OFFSET) o->crop_off[0] += s->crop_off[0], o->crop_off[1] += s->crop_off[1];
    if (t->set & BS_FLAT_ZOOM) o->flat_zoom = s->flat_zoom;   // (a fighter's own, overriding: as zoom and offset)
    if (t->set & BS_FLAT_OFFSET) o->flat_off[0] = s->flat_off[0], o->flat_off[1] = s->flat_off[1];
    if (t->set & BS_PLAYER_ZOOM) o->player_zoom = s->player_zoom;   // (the player's frame's nudge and limits: a fighter's own, overriding)
    if (t->set & BS_PLAYER_OFFSET) o->player_off[0] = s->player_off[0], o->player_off[1] = s->player_off[1];
    if (t->set & BS_DRAW_TOP) o->has_limit[BAKE_LIMIT_TOP] = true, o->limit[BAKE_LIMIT_TOP] = s->limit[BAKE_LIMIT_TOP];
    if (t->set & BS_DRAW_LEFT) o->has_limit[BAKE_LIMIT_LEFT] = true, o->limit[BAKE_LIMIT_LEFT] = s->limit[BAKE_LIMIT_LEFT];
    if (t->set & BS_DRAW_RIGHT) o->has_limit[BAKE_LIMIT_RIGHT] = true, o->limit[BAKE_LIMIT_RIGHT] = s->limit[BAKE_LIMIT_RIGHT];
    if (t->set & BS_COSTUMES) {
        o->ncostumes = s->ncostumes;
        memcpy(o->costumes, s->costumes, sizeof o->costumes);
    }
    if (t->set & BS_SKIP) o->skip = s->skip;
    if (t->set & BS_CAMERA) o->has_cam = s->has_cam, memcpy(o->cam, s->cam, sizeof o->cam);
    if (t->set & BS_STILL_PLAY) o->still_play = s->still_play;
    if (t->set & BS_IDLE) memcpy(o->idle, s->idle, sizeof o->idle);
    if (t->set & BS_SELECT) memcpy(o->select, s->select, sizeof o->select);
    if (t->set & BS_SELECT_FRAMES) o->select_from = s->select_from, o->select_to = s->select_to;
    if (t->set & BS_SELECT_IDLE) memcpy(o->select_idle, s->select_idle, sizeof o->select_idle);
    if (t->set & BS_BLEND) memcpy(o->blend, s->blend, sizeof o->blend);
    if (t->set & BS_SPIN) o->spin = s->spin;
    for (s32 k = 0; k < 2; k++) {
        if (t->set & (k ? BS_SELECT_IDLE_FRAMES : BS_IDLE_FRAMES)) o->loop_from[k] = s->loop_from[k], o->loop_to[k] = s->loop_to[k];
        if (t->set & (k ? BS_SELECT_IDLE_LOOP : BS_IDLE_LOOP)) o->loop_mode[k] = s->loop_mode[k];
        if (t->set & (k ? BS_SELECT_IDLE_SEAM : BS_IDLE_SEAM)) o->loop_seam[k] = s->loop_seam[k];
        if (t->set & (k ? BS_SELECT_IDLE_SPEED : BS_IDLE_SPEED)) o->loop_speed[k] = s->loop_speed[k];
    }
    if (t->set & BS_SIL_OUTLINE) o->sil_outline = s->sil_outline;
    if (t->set & BS_FX) o->fx = s->fx;
    if (t->set & BS_EXPAND) memcpy(o->expand, s->expand, sizeof o->expand);
    if (t->set & BS_EXPAND_ON) o->expand_on = s->expand_on;
    if (t->set & BS_POPOUT) o->npop = s->npop, memcpy(o->pop, s->pop, sizeof o->pop);
    if (t->set & BS_POPOUT_ADD) o->npop_add = s->npop_add, memcpy(o->pop_add, s->pop_add, sizeof o->pop_add);
    if (t->set & BS_POPOUT_REMOVE) o->npop_rem = s->npop_rem, memcpy(o->pop_rem, s->pop_rem, sizeof o->pop_rem);
    if (t->set & BS_PROPS) memcpy(o->prop, s->prop, sizeof o->prop), o->nprop = s->nprop;
    if (t->set & BS_BODIES) memcpy(o->body, s->body, sizeof(f32) * BAKE_BODY_F * (size_t)s->nbody_set), o->nbody_set = s->nbody_set;
    if (t->set & BS_CELL) {   // the cell's own keys, one by one over the chain's
        const BakeCellOv *c = &s->cell;
        BakeCellOv *d = &o->cell;
        if (c->set & BC_POSE) memcpy(d->motion, c->motion, sizeof d->motion), d->frame = c->frame;
        if (c->set & BC_FACE) memcpy(d->face, c->face, sizeof d->face), d->face_frame = c->face_frame;
        if (c->set & BC_YAW) d->yaw = c->yaw;
        if (c->set & BC_FOV) d->fov = c->fov;
        if (c->set & BC_CAMERA) memcpy(d->cam, c->cam, sizeof d->cam);
        if (c->set & BC_BODIES) memcpy(d->body, c->body, sizeof d->body), d->nbody_set = c->nbody_set;
        d->set |= c->set;
    }
    // linked unless said otherwise; a table naming its own select_idle (any of its keys) without saying is unlinked
    if (t->set & BS_SELECT_IDLE_LINK) o->select_idle_link = s->select_idle_link;
    else if (t->set & (BS_SELECT_IDLE | BS_SELECT_IDLE_FRAMES | BS_SELECT_IDLE_LOOP | BS_SELECT_IDLE_SEAM | BS_SELECT_IDLE_SPEED))
        o->select_idle_link = false;
}

static const BakeSpecTable *spec_find(const BakeSpecs *s, s32 game, const char *id, s32 costume)
{
    for (s32 i = 0; s && i < s->n; i++)
        if (s->t[i].game == game && s->t[i].costume == costume && !strcmp(s->t[i].id, id)) return &s->t[i];
    return NULL;
}

// Which victory pose (1..3) a fighter's portrait uses by default: varied by fighter and by game, so a fighter in several
// games shows another win in each (the user's: "vary which default win pose is used for each fighter if they appear in
// multiple games"; three wins over four games: Melee's and Ultimate's coincide). An empty id: 1.
s32 bake_default_win(s32 game, const char *id)
{
    if (!id || !id[0]) return 1;
    u32 h = 2166136261u;   // FNV-1a over the id
    for (const char *p = id; *p; p++) h = (h ^ (u8)*p) * 16777619u;
    return 1 + (s32)((h + (u32)(game < 0 ? 0 : game)) % 3u);
}

bool bake_expand_geom(const f32 vtx[6][2], const f32 amt[6], f32 height, BakeExpand *out)
{
    // The top edge (expand's edge 0): the leftmost of the edges whose midpoints are within 0.26 of the highest. One edge is clearly
    // highest on 10-degree rows; on level rows a vertex is the top and its two edges tie, and the select screen's wave turns each cell
    // by up to 0.25 rad either way, so "the highest" would swap between them frame to frame (the expanded edges flickering). The left
    // one is the 10-degree rows' top edge (the specs' amounts were set on it), and stays it for any turn from -14 degrees on.
    f32 mid[6][2], up[6], best = -2.0F;
    for (s32 k = 0; k < 6; k++) {
        mid[k][0] = 0.5F * (vtx[k][0] + vtx[(k + 1) % 6][0]), mid[k][1] = 0.5F * (vtx[k][1] + vtx[(k + 1) % 6][1]);
        const f32 ml = sqrtf(mid[k][0] * mid[k][0] + mid[k][1] * mid[k][1]) + 1e-6F;
        up[k] = -mid[k][1] / ml;
        best = up[k] > best ? up[k] : best;
    }
    s32 k0 = -1;
    for (s32 k = 0; k < 6; k++)
        if (up[k] >= best - 0.26F && (k0 < 0 || mid[k][0] < mid[k0][0])) k0 = k;
    for (s32 k = 0; k < 6; k++) out->hex[2 * k] = vtx[k][0], out->hex[2 * k + 1] = vtx[k][1];
    out->grow[0] = out->grow[1] = out->grow[2] = out->grow[3] = 0.0F;
    bool any = false;
    for (s32 r = 0; r < 6; r++) {
        const s32 k = (k0 + r) % 6;
        out->edge[r] = k;
        if (amt[r] <= 0.0F) continue;
        const f32 ml = sqrtf(mid[k][0] * mid[k][0] + mid[k][1] * mid[k][1]) + 1e-6F, nx = mid[k][0] / ml, ny = mid[k][1] / ml, ext = amt[r] * height;
        for (s32 v = 0; v < 2; v++) {   // (a vertex two expanded edges share moves by both)
            const s32 i = (k + v) % 6;
            out->hex[2 * i] += nx * ext, out->hex[2 * i + 1] += ny * ext;
        }
        out->grow[0] = fmaxf(out->grow[0], -nx * ext), out->grow[1] = fmaxf(out->grow[1], -ny * ext);
        out->grow[2] = fmaxf(out->grow[2], nx * ext), out->grow[3] = fmaxf(out->grow[3], ny * ext);
        any = true;
    }
    return any;
}

u32 bake_res_for(f32 crop_h, u32 base)
{
    if (base < 192u) base = BAKE_RES;
    const u32 top = base * (BAKE_RES_MAX / BAKE_RES), step = base / 3u;
    u32 need = crop_h > 1e-3F ? (u32)ceilf(BAKE_CROP_PX * (f32)base / (f32)BAKE_RES / crop_h) : top;
    u32 res = base;
    while (res < need && res < top) res += step;
    return res > top ? top : res;
}

// (SMALL, 576, was tried and left out on 2026-12-26: at 0.36 of LARGE's bytes its cells were visibly soft, their outlines stepped, in a
// 4K window's grid and its magnified cell; MEDIUM is close to LARGE there and the same at 1080p. Adding it back is one entry here.)
const u32 kBakeSizes[BAKE_SIZES] = { 1152u, 768u };
const char *const kBakeSizeNames[BAKE_SIZES] = { "LARGE", "MEDIUM" };
const f32 kBakeSizeDisk[BAKE_SIZES] = { 1.0F, 0.55F };   // (Melee's and SSB64's grids measured at each size, 2026-12-26)

s32 bake_size_index(u32 res)
{
    for (s32 i = 0; i < BAKE_SIZES; i++)
        if (kBakeSizes[i] == res) return i;
    return -1;
}

static u32 s_bake_res = BAKE_RES;
static bool s_bake_moving;

void bakeport_set_res(u32 res, bool moving)
{
    s_bake_res = res >= 64u && res <= 2048u ? res : BAKE_RES;
    s_bake_moving = moving;
}
u32 bakeport_res(void) { return s_bake_res; }
bool bakeport_res_moving(void) { return s_bake_moving; }

s32 bakeport_res_alt(u32 out[BAKE_SIZES])
{
    s32 n = 0;
    for (s32 i = 0; s_bake_moving && i < BAKE_SIZES; i++)
        if (kBakeSizes[i] != s_bake_res && n < BAKE_SIZES - 1) out[n++] = kBakeSizes[i];
    return n;
}

void bake_cell_window(const f32 crop[4], const f32 expand[6], f32 sx, f32 sy, f32 rot_deg, f32 out[4])
{
    memcpy(out, crop, sizeof(f32) * 4);
    f32 vtx[6][2];
    const f32 rot = rot_deg * 3.14159265F / 180.0F, cr = cosf(rot), sr = sinf(rot);
    for (s32 k = 0; k < 6; k++) {
        const f32 a = 3.14159265F / 6.0F + (f32)k * 3.14159265F / 3.0F, lx = 0.9F * sx * cosf(a), ly = 0.9F * sy * sinf(a);
        vtx[k][0] = lx * cr - ly * sr, vtx[k][1] = lx * sr + ly * cr;
    }
    BakeExpand ex;
    if (!bake_expand_geom(vtx, expand, 1.8F * 0.9F, &ex)) return;
    const f32 cw = crop[2] - crop[0], ch = crop[3] - crop[1];
    if (cw <= 1e-4F || ch <= 1e-4F) return;
    f32 hq = 1.9F * sy, wq = hq * (cw / ch);   // (the art's quad in a hexagon of radius 1: cssview.c draw_tile)
    if (wq < 1.75F * sx) hq *= 1.75F * sx / wq, wq = 1.75F * sx;
    f32 x0 = crop[0] - ex.grow[0] / wq * cw, x1 = crop[2] + ex.grow[2] / wq * cw;
    f32 y0 = crop[1] - ex.grow[1] / hq * ch, y1 = crop[3] + ex.grow[3] / hq * ch;
    const f32 want = cw / ch;
    f32 w = x1 - x0, h = y1 - y0;
    if (w / h < want) {
        const f32 d = (h * want - w) * 0.5F;
        x0 -= d, x1 += d;
    } else {
        const f32 d = (w / want - h) * 0.5F;
        y0 -= d, y1 += d;
    }
    w = x1 - x0, h = y1 - y0;
    if (w > 1.0F || h > 1.0F) {   // (larger than the bake: scaled down about its middle)
        const f32 k = 1.0F / fmaxf(w, h), cx = 0.5F * (x0 + x1), cy = 0.5F * (y0 + y1);
        x0 = cx - 0.5F * w * k, x1 = cx + 0.5F * w * k, y0 = cy - 0.5F * h * k, y1 = cy + 0.5F * h * k;
        w *= k, h *= k;
    }
    if (x0 < 0.0F) x1 -= x0, x0 = 0.0F;
    if (x1 > 1.0F) x0 -= x1 - 1.0F, x1 = 1.0F;
    if (y0 < 0.0F) y1 -= y0, y0 = 0.0F;
    if (y1 > 1.0F) y0 -= y1 - 1.0F, y1 = 1.0F;
    if (x0 > crop[0] + 1e-4F || x1 < crop[2] - 1e-4F || y0 > crop[1] + 1e-4F || y1 < crop[3] - 1e-4F) return;   // (the crop not inside: none)
    out[0] = x0, out[1] = y0, out[2] = x1, out[3] = y1;
}

// A point on the rect's boundary as a distance round it: 0..1 the top (left to right), 1..2 the right side (down), 2..3 the bottom
// (right to left), 3..4 the left side (up): the order a polygon of positive area (x y' - x' y > 0, y down) runs.
static f32 rect_round(const f32 r[4], f32 x, f32 y)
{
    const f32 w = fmaxf(r[2] - r[0], 1e-6F), h = fmaxf(r[3] - r[1], 1e-6F);
    const f32 dl = fabsf(x - r[0]), dr = fabsf(x - r[2]), dt = fabsf(y - r[1]), db = fabsf(y - r[3]);
    const f32 m = fminf(fminf(dl, dr), fminf(dt, db));
    if (m == dt) return fminf(fmaxf((x - r[0]) / w, 0.0F), 1.0F);
    if (m == dr) return 1.0F + fminf(fmaxf((y - r[1]) / h, 0.0F), 1.0F);
    if (m == db) return 2.0F + fminf(fmaxf((r[2] - x) / w, 0.0F), 1.0F);
    return 3.0F + fminf(fmaxf((r[3] - y) / h, 0.0F), 1.0F);
}

s32 bake_pop_pieces(const f32 *poly, s32 n, const f32 rect[4], const f32 *keep, f32 *out, s32 *npts, s32 max)
{
    enum { MAXN = 128 };
    if (n < 3 || n > MAXN || max <= 0) return 0;
    f32 p[2 * MAXN], area = 0.0F, cx = 0.0F, cy = 0.0F;
    for (s32 k = 0; k < n; k++) area += poly[2 * k] * poly[2 * ((k + 1) % n) + 1] - poly[2 * ((k + 1) % n)] * poly[2 * k + 1];
    if (fabsf(area) < 1e-6F) return 0;
    for (s32 k = 0; k < n; k++) {   // (positive area: the rect's round order)
        const s32 j = area > 0.0F ? k : n - 1 - k;
        p[2 * k] = poly[2 * j], p[2 * k + 1] = poly[2 * j + 1];
        cx += p[2 * k] / (f32)n, cy += p[2 * k + 1] / (f32)n;
    }
    f32 r[4] = { rect[0], rect[1], rect[2], rect[3] };   // (grown to hold the polygon: the picture's own edge is the shader's)
    for (s32 k = 0; k < n; k++) r[0] = fminf(r[0], p[2 * k]), r[1] = fminf(r[1], p[2 * k + 1]), r[2] = fmaxf(r[2], p[2 * k]), r[3] = fmaxf(r[3], p[2 * k + 1]);
    r[0] -= 1.0F, r[1] -= 1.0F, r[2] += 1.0F, r[3] += 1.0F;
    // each vertex's ray from the centre out to the rect: its end (computed once, shared by the two pieces beside it) and where round
    f32 e[2 * MAXN], at[MAXN];
    for (s32 k = 0; k < n; k++) {
        const f32 dx = p[2 * k] - cx, dy = p[2 * k + 1] - cy;
        f32 t = 1e30F;
        if (dx > 1e-9F) t = fminf(t, (r[2] - cx) / dx);
        if (dx < -1e-9F) t = fminf(t, (r[0] - cx) / dx);
        if (dy > 1e-9F) t = fminf(t, (r[3] - cy) / dy);
        if (dy < -1e-9F) t = fminf(t, (r[1] - cy) / dy);
        if (t > 1e29F) t = 1.0F;
        e[2 * k] = fminf(fmaxf(cx + dx * t, r[0]), r[2]), e[2 * k + 1] = fminf(fmaxf(cy + dy * t, r[1]), r[3]);
        at[k] = rect_round(r, e[2 * k], e[2 * k + 1]);
    }
    const f32 corner[8] = { r[2], r[1], r[2], r[3], r[0], r[3], r[0], r[1] };   // (at 1, 2, 3, 4 = 0 round)
    s32 np = 0;
    for (s32 k = 0; k < n && np < max; k++) {
        const s32 j = (k + 1) % n;
        f32 *q = out + 2 * BAKE_POP_PIECE_PTS * np;
        s32 m = 0;
        q[2 * m] = p[2 * k], q[2 * m + 1] = p[2 * k + 1], m++;
        q[2 * m] = e[2 * k], q[2 * m + 1] = e[2 * k + 1], m++;
        f32 a0 = at[k], a1 = at[j];
        if (a1 < a0) a1 += 4.0F;   // (the wedge is under a half turn: from k's end on round to j's)
        for (s32 c = 1; c <= 8 && m < BAKE_POP_PIECE_PTS - 2; c++)
            if ((f32)c > a0 && (f32)c < a1) q[2 * m] = corner[2 * ((c - 1) % 4)], q[2 * m + 1] = corner[2 * ((c - 1) % 4) + 1], m++;
        q[2 * m] = e[2 * j], q[2 * m + 1] = e[2 * j + 1], m++;
        q[2 * m] = p[2 * j], q[2 * m + 1] = p[2 * j + 1], m++;
        if (keep) {
            f32 bx0 = 1e30F, by0 = 1e30F, bx1 = -1e30F, by1 = -1e30F;
            for (s32 i = 0; i < m; i++) bx0 = fminf(bx0, q[2 * i]), by0 = fminf(by0, q[2 * i + 1]), bx1 = fmaxf(bx1, q[2 * i]), by1 = fmaxf(by1, q[2 * i + 1]);
            if (bx1 < keep[0] || bx0 > keep[2] || by1 < keep[1] || by0 > keep[3]) continue;
        }
        npts[np++] = m;
    }
    return np;
}

void bake_pop_window(const f32 crop[4], const f32 pop[4], f32 out[4])
{
    memcpy(out, crop, sizeof(f32) * 4);
    const f32 cw = crop[2] - crop[0], ch = crop[3] - crop[1];
    if (cw <= 1e-4F || ch <= 1e-4F || !(pop[2] > pop[0] && pop[3] > pop[1])) return;
    f32 x0 = fmaxf(fminf(crop[0], pop[0]), crop[0] - BAKE_POP_GROW * cw), x1 = fminf(fmaxf(crop[2], pop[2]), crop[2] + BAKE_POP_GROW * cw);
    f32 y0 = fmaxf(fminf(crop[1], pop[1]), crop[1] - BAKE_POP_GROW * ch), y1 = fminf(fmaxf(crop[3], pop[3]), crop[3] + BAKE_POP_GROW * ch);
    x0 = fmaxf(x0, 0.0F), y0 = fmaxf(y0, 0.0F), x1 = fminf(x1, 1.0F), y1 = fminf(y1, 1.0F);
    // the crop's aspect: the short way widened about the middle, kept inside the bake
    const f32 want = cw / ch;
    f32 w = x1 - x0, h = y1 - y0;
    if (w / h < want) {
        const f32 d = (h * want - w) * 0.5F;
        x0 -= d, x1 += d;
    } else {
        const f32 d = (w / want - h) * 0.5F;
        y0 -= d, y1 += d;
    }
    w = x1 - x0, h = y1 - y0;
    if (w > 1.0F || h > 1.0F) {
        const f32 k = 1.0F / fmaxf(w, h), cx = 0.5F * (x0 + x1), cy = 0.5F * (y0 + y1);
        x0 = cx - 0.5F * w * k, x1 = cx + 0.5F * w * k, y0 = cy - 0.5F * h * k, y1 = cy + 0.5F * h * k;
    }
    if (x0 < 0.0F) x1 -= x0, x0 = 0.0F;
    if (x1 > 1.0F) x0 -= x1 - 1.0F, x1 = 1.0F;
    if (y0 < 0.0F) y1 -= y0, y0 = 0.0F;
    if (y1 > 1.0F) y0 -= y1 - 1.0F, y1 = 1.0F;
    if (x0 > crop[0] + 1e-4F || x1 < crop[2] - 1e-4F || y0 > crop[1] + 1e-4F || y1 < crop[3] - 1e-4F) return;   // (the crop not inside: none)
    out[0] = x0, out[1] = y0, out[2] = x1, out[3] = y1;
}

bool bake_spec_expands(const BakeSpec *s)
{
    if (!s || !s->expand_on) return false;
    for (s32 r = 0; r < 6; r++)
        if (s->expand[r] > 0.0F) return true;
    return false;
}
bool bake_spec_has_popout(const BakeSpec *s) { return s && (s->npop > 0 || s->npop_add > 0) && !bake_spec_expands(s); }

void bake_cell_hex(const f32 crop[4], f32 sx, f32 sy, f32 rot_deg, f32 hex[12])
{
    const f32 cw = crop[2] - crop[0], ch = crop[3] - crop[1], cx = 0.5F * (crop[0] + crop[2]), cy = 0.5F * (crop[1] + crop[3]);
    f32 hq = 1.9F * sy, wq = hq * (ch > 1e-6F ? cw / ch : 1.0F);   // (the art's quad in a hexagon of radius 1: bake_cell_window)
    if (wq < 1.75F * sx) hq *= 1.75F * sx / wq, wq = 1.75F * sx;
    const f32 rot = rot_deg * 3.14159265F / 180.0F, cr = cosf(rot), sr = sinf(rot);
    for (s32 k = 0; k < 6; k++) {
        const f32 a = 3.14159265F / 6.0F + (f32)k * 3.14159265F / 3.0F, lx = 0.9F * sx * cosf(a), ly = 0.9F * sy * sinf(a);
        const f32 x = lx * cr - ly * sr, y = lx * sr + ly * cr;
        hex[2 * k] = cx + x / wq * cw, hex[2 * k + 1] = cy + y / hq * ch;
    }
}

s32 bakeport_popout_joints(const BakePortrait *b, const BakeSpec *s, u8 *sel)
{
    memset(sel, 0, b->nbone);
    s32 found = 0;
    for (s32 n = 0; n < s->npop; n++) {
        bool hit = false;
        for (u32 j = 0; j < b->nbone; j++)
            if (!strcmp(b->bone[j].name, s->pop[n])) sel[j] = 1, hit = true;
        found += hit;
    }
    // every joint under a selected one (a parent may come after its child in the array: passes to a fixed point)
    for (s32 pass = 0; pass < 256; pass++) {
        bool more = false;
        for (u32 j = 0; j < b->nbone; j++) {
            const s16 p = b->bone[j].parent;
            if (!sel[j] && p >= 0 && sel[p]) sel[j] = 1, more = true;
        }
        if (!more) break;
    }
    return found;
}

// A region's label against a popout_add / popout_remove pattern: the label's name, its group ("hair": every hair.*), or a prefix
// ending in '*' ("mark.*").
static bool pop_region_match(const SkTaxonomy *t, u8 label, const char *pat)
{
    if (!t || !label) return false;
    const char *nm = sk_label_name(t, label);
    if (!nm) return false;
    const size_t n = strlen(pat);
    if (n && pat[n - 1] == '*') return !strncmp(nm, pat, n - 1);
    return !strcmp(nm, pat) || sk_label_in(t, label, pat);
}

// A box blur of src (W x H) in place, radius rad, rows then columns, by running sums (the edges clamped). tmp: W * H.
static void box_blur(f32 *src, f32 *tmp, u32 W, u32 H, s32 rad)
{
    for (int dir = 0; dir < 2; dir++) {
        const u32 nl = dir ? W : H, len = dir ? H : W;
        const size_t step = dir ? W : 1;
        for (u32 l = 0; l < nl; l++) {
            const size_t base = dir ? l : (size_t)l * W;
            f32 run = 0.0F;
            for (s32 k = -rad; k <= rad; k++) run += src[base + (size_t)(k < 0 ? 0 : k >= (s32)len ? (s32)len - 1 : k) * step];
            for (u32 x = 0; x < len; x++) {
                tmp[base + (size_t)x * step] = run / (f32)(2 * rad + 1);
                const s32 qo = (s32)x - rad, qi = (s32)x + rad + 1;
                run -= src[base + (size_t)(qo < 0 ? 0 : qo) * step];
                run += src[base + (size_t)(qi >= (s32)len ? (s32)len - 1 : qi) * step];
            }
        }
        memcpy(src, tmp, sizeof *tmp * (size_t)W * H);
    }
}

bool bakeport_popout(const BakePortrait *b, const BakeSpec *s, const SkTaxonomy *tax, u8 *mask, f32 rect[4])
{
    if (!b || !s || !bake_spec_has_popout(s) || !b->bone_px || !b->slot || !b->bone || !b->albedo || !b->aux) return false;
    if (!tax) tax = sk_taxonomy();
    const u32 W = b->w, H = b->h;
    const size_t npx = (size_t)W * H;
    // each slot's share in the pop-out: its weights on the selected joints, eased (a boundary inside a blend of bones stays soft)
    u8 *sel = malloc(b->nbone ? b->nbone : 1);
    bakeport_popout_joints(b, s, sel);
    f32 *sw = malloc(sizeof *sw * b->nslot);
    for (u32 i = 0; i < b->nslot; i++) {
        f32 tot = 0.0F, in = 0.0F;
        for (int k = 0; k < BAKE_SLOT_INFL; k++) {
            const f32 w = (f32)b->slot[i].weight[k];
            tot += w, in += sel[b->slot[i].joint[k]] ? w : 0.0F;
        }
        const f32 x = tot > 0.0F ? in / tot : 0.0F, t = fminf(fmaxf((x - 0.25F) * 2.0F, 0.0F), 1.0F);
        sw[i] = i ? t * t * (3.0F - 2.0F * t) : 0.0F;
    }
    free(sel);
    // regions forced in or out
    s8 rf[256] = { 0 };
    for (u32 r = 1; b->reg && r <= b->nreg && r < 256; r++) {
        for (s32 k = 0; k < s->npop_add; k++)
            if (pop_region_match(tax, b->reg[r].label, s->pop_add[k])) rf[r] = 1;
        for (s32 k = 0; k < s->npop_rem; k++)
            if (pop_region_match(tax, b->reg[r].label, s->pop_rem[k])) rf[r] = -1;
    }
    // the share per pixel (of its coverage), then feathered: a normalized blur over the figure (the share times the coverage
    // blurred, over the coverage blurred), so the edge inside the figure softens and the silhouette's own edge stays the albedo's
    f32 *m = malloc(sizeof *m * npx), *a = malloc(sizeof *a * npx), *tmp = malloc(sizeof *tmp * npx);
    bool any = false;
    for (size_t i = 0; i < npx; i++) {
        const f32 al = (f32)b->albedo[i * 4 + 3] / 255.0F;
        const u8 rg = b->aux[i * 4];
        f32 v = sw[b->bone_px[i]];
        if (rf[rg] > 0) v = 1.0F;
        else if (rf[rg] < 0) v = 0.0F;
        a[i] = al, m[i] = v * al;
        any |= v * al > 0.0F;
    }
    free(sw);
    if (!any) {
        free(m), free(a), free(tmp);
        return false;
    }
    const s32 rad = (s32)(W / 384u) + 1;   // (4 px at 1152, 7 at 2304: about a cell pixel)
    box_blur(m, tmp, W, H, rad);
    box_blur(a, tmp, W, H, rad);
    u32 x0 = W, y0 = H, x1 = 0, y1 = 0;
    for (size_t i = 0; i < npx; i++) {
        const f32 al = (f32)b->albedo[i * 4 + 3] / 255.0F;
        f32 v = a[i] > 1e-4F ? m[i] / a[i] : 0.0F;
        v = fminf(fmaxf(v, 0.0F), 1.0F) * al;
        const u8 q = (u8)(v * 255.0F + 0.5F);
        mask[i] = q;
        if (q >= 8) {
            const u32 x = (u32)(i % W), y = (u32)(i / W);
            x0 = x < x0 ? x : x0, y0 = y < y0 ? y : y0, x1 = x + 1 > x1 ? x + 1 : x1, y1 = y + 1 > y1 ? y + 1 : y1;
        }
    }
    free(m), free(a), free(tmp);
    if (x1 <= x0 || y1 <= y0) return false;
    rect[0] = (f32)x0 / (f32)W, rect[1] = (f32)y0 / (f32)H, rect[2] = (f32)x1 / (f32)W, rect[3] = (f32)y1 / (f32)H;
    return true;
}

// The groups (bakeport.h BakeGroup): the default place of each body after the primary, x in the primary's heights.
static const BakeGroup kGroups[] = {
    // (Melee: the win2 pose already stands them apart, so the offset pulls Nana in: at 0.32 they stood two heads apart, at -0.2 they touch)
    { MGAME_MELEE, "ice_climbers", 2, 15.6F, { "popo", "nana" }, { { -0.2F, 0.0F, 1.0F } } },
    { MGAME_BRAWL, "ice_climbers", 2, 13.2F, { "popo", "nana" }, { { 0.0F, 0.0F, 1.0F } } },
    { MGAME_ULTIMATE, "ice_climbers", 2, 10.4F, { "popo", "nana" }, { { 0.62F, 0.0F, 1.0F } } },
    { MGAME_BRAWL, "pokemon_trainer", 4, 20.0F, { "poketrainer", "pokezenigame", "pokefushigisou", "pokelizardon" },
      { { 0.45F, 0.0F, 1.0F }, { 0.85F, 0.0F, 1.0F }, { 1.4F, 0.0F, 1.0F } } },
    { MGAME_ULTIMATE, "squirtle", 3, 8.2F, { "pzenigame", "pfushigisou", "plizardon" }, { { 1.3F, 0.0F, 1.0F }, { 2.5F, 0.0F, 1.0F } } },
    { MGAME_ULTIMATE, "pyra", 2, 17.0F, { "eflame", "elight" }, { { 0.5F, 0.0F, 1.0F } } },
};

const BakeGroup *bake_group(s32 game, const char *id)
{
    for (size_t i = 0; id && i < sizeof kGroups / sizeof *kGroups; i++)
        if (kGroups[i].game == game && !strcmp(kGroups[i].id, id)) return &kGroups[i];
    return NULL;
}

const BakeGroup *bake_group_of_kind(s32 game, s32 kind)
{
    for (size_t i = 0; i < sizeof kGroups / sizeof *kGroups; i++)
        if (kGroups[i].game == game && kind >= 0 && bake_group_kind(&kGroups[i], 0) == kind) return &kGroups[i];
    return NULL;
}

s32 bake_group_kind(const BakeGroup *g, s32 i)
{
    if (!g || i < 0 || i >= g->n) return -1;
    switch (g->game) {
    case MGAME_MELEE: return melee_kind_from_name(g->kind[i]);
    case MGAME_BRAWL: return brawl_kind_from_name(g->kind[i]);
    case MGAME_ULTIMATE: return ult_kind_from_name(g->kind[i]);
    default: return -1;
    }
}

BakeSpec bake_spec_resolve(const BakeSpecs *s, s32 game, const char *id, s32 costume)
{
    BakeSpec o;
    memset(&o, 0, sizeof o);
    o.fov = 20.0F;
    o.zoom = 1.0F, o.crop_zoom = 1.0F, o.flat_zoom = 1.0F, o.player_zoom = 1.0F;
    o.select_to = -1.0F;
    o.loop_to[0] = o.loop_to[1] = -1.0F;   // (the loops: the whole motion, wrapped, no seam, at the game's rate)
    o.loop_speed[0] = o.loop_speed[1] = 1.0F;
    o.select_idle_link = true;
    o.sil_outline = id && strstr(id, "game_and_watch");   // (black on a dark cell: outlined unless a table says not)
    // Mr. Game & Watch flat in his costume's colour, as every game draws him (the studio light shaded his black or coloured body
    // grey: Melee's torso and arms; claim brawl.gnw.colours, research/ui/baked_portraits.md)
    o.unlit = id && strstr(id, "game_and_watch");
    // The user's sequence: the still's own motion loops from the still on (the idle is the still's motion unless a spec
    // names another), a press plays the select motion, then back to that same loop (no select_idle).
    if (game == MGAME_SSB64) { // its own select screen's "selected" (its wait set aside: the default below loops selected's end)
        snprintf(o.motion, sizeof o.motion, "wait");
        snprintf(o.select, sizeof o.select, "selected");
        o.select_to = -5.0F;   // (its last frames are the loop's: the select stops where the loop starts)
        o.blend[0] = 12.0F, o.blend[1] = 8.0F, o.blend[2] = 0.0F;
    } else { // posed in the win's wait (Melee its wait: its win*_wait is another animation), a cut into the win
        const s32 w = bake_default_win(game, id);
        snprintf(o.motion, sizeof o.motion, game == MGAME_MELEE ? "wait" : "win%d_wait", (int)w);
        snprintf(o.select, sizeof o.select, "win%d", (int)w);
        o.blend[0] = 12.0F, o.blend[1] = 0.0F, o.blend[2] = game == MGAME_MELEE ? 12.0F : 0.0F;   // (win1 runs into win1_wait)
    }
    const BakeGroup *grp = bake_group(game, id);
    if (grp) {   // the group's default row; the tables move its bodies
        o.nbody = (u8)(grp->n - 1);
        memcpy(o.body, grp->def, sizeof o.body);
        o.anchor = BAKE_ANCHOR_BODY;   // (the silhouette of them all, not a head)
    }
    const BakeSpecTable *chain[4] = { spec_find(s, -1, "", -1), spec_find(s, game, "", -1), id && id[0] ? spec_find(s, game, id, -1) : NULL,
                                      id && id[0] ? spec_find(s, game, id, costume) : NULL };
    u32 seen = 0;
    for (int i = 0; i < 4; i++) spec_apply(&o, chain[i]), seen |= chain[i] ? chain[i]->set : 0;
    // SSB64's and Melee's (the user's: "idle loop and select idle loop is a slow loop of the end of a win anim, selected is
    // that same win anim, and still is the first frame from the idle loop"; SSB64 likewise, its wait set aside "so that the
    // still can be the more dynamic looking pose"): where no table names the still or the idle, both come from the select
    // motion's end, its last 5 frames pingponged at 0.1x; the select stops where that loop starts; the select idle
    // (linked) is the same loop
    const u32 own_idle = BS_POSE | BS_IDLE | BS_IDLE_FRAMES | BS_IDLE_LOOP | BS_IDLE_SPEED;
    const bool end_loop = (game == MGAME_MELEE || game == MGAME_SSB64) && !(seen & own_idle);
    if (end_loop) {
        snprintf(o.motion, sizeof o.motion, "%s", o.select), o.frame = -5.0F;
        snprintf(o.idle, sizeof o.idle, "%s", o.select);
        o.loop_from[0] = -5.0F, o.loop_to[0] = -1.0F, o.loop_mode[0] = BAKE_LOOP_PINGPONG, o.loop_seam[0] = 0.0F, o.loop_speed[0] = 0.1F;
        if (!(seen & BS_SELECT_FRAMES)) o.select_to = -5.0F;
        if (!(seen & BS_BLEND)) o.blend[2] = 0.0F;   // (the select stops on the loop's first frame)
    }
    if (!o.idle[0]) snprintf(o.idle, sizeof o.idle, "%s", o.motion);   // the idle: the still's motion, looping
    const u32 sel_idle = BS_SELECT_IDLE | BS_SELECT_IDLE_FRAMES | BS_SELECT_IDLE_LOOP | BS_SELECT_IDLE_SEAM | BS_SELECT_IDLE_SPEED |
                         BS_SELECT_IDLE_LINK;
    if (game == MGAME_SSB64 && !end_loop && !(seen & sel_idle)) {   // (a table's own still or idle: the select's end on its own)   // SSB64's select screen holds the select motion's end (the user's:
        // "wait -> selected -> last few frames of selected at 0.1x speed pingpong"): its last 5 frames, slowly back and forth
        snprintf(o.select_idle, sizeof o.select_idle, "%s", o.select);
        o.select_idle_link = false;
        o.loop_from[1] = -5.0F, o.loop_to[1] = -1.0F, o.loop_mode[1] = BAKE_LOOP_PINGPONG, o.loop_seam[1] = 0.0F, o.loop_speed[1] = 0.1F;
    }
    if (o.select_idle_link) {   // the select's loop is the idle loop: back to it after the select motion
        o.select_idle[0] = 0;
        o.loop_from[1] = o.loop_from[0], o.loop_to[1] = o.loop_to[0], o.loop_mode[1] = o.loop_mode[0];
        o.loop_seam[1] = o.loop_seam[0], o.loop_speed[1] = o.loop_speed[0];
    }
    return o;
}

bool bake_spec_has_cell(const BakeSpec *s) { return s->cell.set != 0; }

BakeSpec bake_spec_cell(const BakeSpec *s)
{
    BakeSpec o = *s;
    const BakeCellOv *c = &s->cell;
    if (c->set & BC_POSE) memcpy(o.motion, c->motion, sizeof o.motion), o.frame = c->frame;
    if (c->set & BC_FACE) memcpy(o.face, c->face, sizeof o.face), o.face_frame = c->face_frame;
    if (c->set & BC_YAW) o.yaw = c->yaw;
    if (c->set & BC_FOV) o.fov = c->fov;
    if (c->set & BC_CAMERA) o.has_cam = true, memcpy(o.cam, c->cam, sizeof o.cam);
    if ((c->set & BC_BODIES) && o.nbody) {   // (only the bodies the group has; the rest stay the still's)
        const s32 n = c->nbody_set < o.nbody ? c->nbody_set : o.nbody;
        memcpy(o.body, c->body, sizeof(f32) * BAKE_BODY_F * (size_t)n);
    }
    // (a cell with its own pose has no live panel to match: the animation keys follow the still's, unused)
    memset(&o.cell, 0, sizeof o.cell);
    o.cell_bake = c->set != 0;
    return o;
}

u64 bake_spec_hash(const BakeSpec *s)
{
    char buf[768];
    int n = snprintf(buf, sizeof buf, "%s@%.3f|%s@%.3f|%.3f|%.3f", s->motion, (double)s->frame, s->face, (double)s->face_frame, (double)s->yaw,
                     (double)s->fov);
    if (s->has_cam)   // (only when set: the automatic camera's bakes keep their keys)
        n += snprintf(buf + n, sizeof buf - (size_t)n, "|cam %.4f %.4f %.4f %.3f %.3f %.4f", (double)s->cam[0], (double)s->cam[1], (double)s->cam[2],
                      (double)s->cam[3], (double)s->cam[4], (double)s->cam[5]);
    for (s32 i = 0; i < s->nbody && n + 40 < (s32)sizeof buf; i++)   // (a group's bodies only: a single body's bakes keep their keys)
    {
        n += snprintf(buf + n, sizeof buf - (size_t)n, "|b%d %.3f %.3f %.3f", (int)i, (double)s->body[i][0], (double)s->body[i][1], (double)s->body[i][2]);
        if (s->body[i][3] != 0.0F || s->body[i][4] != 0.0F)   // (only when set: the older rows keep their keys)
            n += snprintf(buf + n, sizeof buf - (size_t)n, " z%.3f y%.2f", (double)s->body[i][3], (double)s->body[i][4]);
    }
    for (s32 i = 0; i < s->nprop && n + 120 < (s32)sizeof buf; i++) {   // (only when a fighter has props: the others' bakes keep their keys)
        const BakeProp *p = &s->prop[i];
        n += snprintf(buf + n, sizeof buf - (size_t)n, "|p %s %.3f %.3f %.3f y%.2f s%.3f %s@%.2f", p->art, (double)p->pos[0], (double)p->pos[1],
                      (double)p->pos[2], (double)p->yaw, (double)p->scale, p->motion, (double)p->frame);
    }
    if (s->fx && n + 4 < (s32)sizeof buf) n += snprintf(buf + n, sizeof buf - (size_t)n, "|fx");   // (only when on: the default's keys stay)
    if (s->cell_bake && n + 6 < (s32)sizeof buf) n += snprintf(buf + n, sizeof buf - (size_t)n, "|cell");   // (a cell's own bake: its own key)
    if (s->unlit && n + 7 < (s32)sizeof buf) n += snprintf(buf + n, sizeof buf - (size_t)n, "|unlit");   // (only when on: the others' keys stay)
    return sm_hash64(buf, (size_t)n, 0x42414B45ull);
}

// --- the camera -----------------------------------------------------------------------------------------------------------

void bake_camera_matrices(const f32 cam[6], f32 fov, const f32 *mn, const f32 *mx, f32 view[16], f32 proj[16])
{
    const f32 D = 3.14159265F / 180.0F, yaw = cam[3] * D, pitch = cam[4] * D, d = cam[5] > 1e-4F ? cam[5] : 1e-4F;
    f32 t[3] = { cam[0], cam[1], cam[2] };
    f32 e[3] = { t[0] + d * cosf(pitch) * sinf(yaw), t[1] + d * sinf(pitch), t[2] + d * cosf(pitch) * cosf(yaw) };
    // look at t from e, +y up (gluLookAt)
    f32 f[3] = { t[0] - e[0], t[1] - e[1], t[2] - e[2] };
    nrm3(f);
    f32 up[3] = { 0, 1, 0 }, r[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
    if (r[0] * r[0] + r[1] * r[1] + r[2] * r[2] < 1e-10F) r[0] = 1.0F, r[1] = r[2] = 0.0F;   // straight down or up
    nrm3(r);
    f32 u[3] = { r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0] };
    memset(view, 0, sizeof(f32) * 16);
    for (int k = 0; k < 3; k++) view[k * 4 + 0] = r[k], view[k * 4 + 1] = u[k], view[k * 4 + 2] = -f[k];
    view[12] = -(r[0] * e[0] + r[1] * e[1] + r[2] * e[2]);
    view[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]);
    view[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2];
    view[15] = 1.0F;
    // near and far round the box (its centre's distance less and plus its half diagonal), else round the target
    f32 dc = d, R = d * 0.5F;
    if (mn && mx) {
        f32 c[3] = { (mn[0] + mx[0]) * 0.5F - e[0], (mn[1] + mx[1]) * 0.5F - e[1], (mn[2] + mx[2]) * 0.5F - e[2] };
        dc = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
        R = 0.5F * sqrtf((mx[0] - mn[0]) * (mx[0] - mn[0]) + (mx[1] - mn[1]) * (mx[1] - mn[1]) + (mx[2] - mn[2]) * (mx[2] - mn[2]));
    }
    f32 zn = (dc - R) * 0.5F, zf = dc + R * 2.0F;
    if (zn < dc * 0.01F) zn = dc * 0.01F;
    if (zn < 1e-3F) zn = 1e-3F;
    if (zf < zn * 2.0F) zf = zn * 2.0F;
    f32 ft = 1.0F / tanf((fov > 1.0F ? fov : 1.0F) * 0.5F * D);
    memset(proj, 0, sizeof(f32) * 16);
    proj[0] = ft, proj[5] = ft, proj[10] = (zf + zn) / (zn - zf), proj[11] = -1.0F, proj[14] = 2.0F * zf * zn / (zn - zf);
}

void bake_frame_projection(const f32 view[16], f32 proj[16], const f32 mn[3], const f32 mx[3])
{
    f32 lo[2] = { 1e30F, 1e30F }, hi[2] = { -1e30F, -1e30F };
    bool any = false;
    for (int k = 0; k < 8; k++) {   // the box's corners in the camera's NDC
        f32 p[3] = { (k & 1) ? mx[0] : mn[0], (k & 2) ? mx[1] : mn[1], (k & 4) ? mx[2] : mn[2] }, e[4], c[4];
        for (int i = 0; i < 4; i++) e[i] = view[i] * p[0] + view[4 + i] * p[1] + view[8 + i] * p[2] + view[12 + i];
        for (int i = 0; i < 4; i++) c[i] = proj[i] * e[0] + proj[4 + i] * e[1] + proj[8 + i] * e[2] + proj[12 + i] * e[3];
        if (c[3] <= 1e-6F) continue;   // (behind the eye: the near plane cuts it anyway)
        for (int i = 0; i < 2; i++) lo[i] = fminf(lo[i], c[i] / c[3]), hi[i] = fmaxf(hi[i], c[i] / c[3]);
        any = true;
    }
    // what the camera showed of it (a close camera cut the fighter: the part in its square keeps its size)
    for (int i = 0; i < 2; i++) lo[i] = fmaxf(lo[i], -1.0F), hi[i] = fminf(hi[i], 1.0F);
    if (!any || hi[0] <= lo[0] || hi[1] <= lo[1]) return;
    f32 a = fminf(BAKE_FRAME_FILL_H / (hi[1] - lo[1]), BAKE_FRAME_FILL_W / (hi[0] - lo[0]));
    f32 bx = (lo[0] + hi[0]) * 0.5F, by = (lo[1] + hi[1]) * 0.5F;
    // NDC' = a (NDC - b) + (0, rise): clip' x, y = a clip x, y + (t - a b) clip w; z and w as they were
    f32 tx = -a * bx, ty = BAKE_FRAME_RISE - a * by;
    for (int j = 0; j < 4; j++) {   // (column-major: row i of column j at [j * 4 + i])
        f32 w = proj[j * 4 + 3];
        proj[j * 4 + 0] = a * proj[j * 4 + 0] + tx * w;
        proj[j * 4 + 1] = a * proj[j * 4 + 1] + ty * w;
    }
}

f32 bakeport_feet_x(const BakePortrait *b)
{
    if (!b || !b->albedo || !b->w || !b->h || b->body[3] - b->body[1] < 1e-3F) return -1.0F;
    const s32 W = (s32)b->w, H = (s32)b->h;
    s32 y1 = (s32)(b->body[3] * (f32)H), y0 = (s32)((b->body[3] - BAKE_FEET_BAND * (b->body[3] - b->body[1])) * (f32)H);
    y1 = y1 > H ? H : y1, y0 = y0 < 0 ? 0 : y0;
    if (y0 >= y1) y0 = y1 - 1 > 0 ? y1 - 1 : 0;
    f64 sx = 0.0, sw = 0.0;
    for (s32 pass = 0; pass < 2 && sw <= 0.0; pass++)   // (the body's pixels; the whole figure's when they cover none of the band)
        for (s32 y = y0; y < y1; y++)
            for (s32 x = 0; x < W; x++) {
                const size_t i = (size_t)y * (size_t)W + (size_t)x;
                const u8 a = b->albedo[i * 4 + 3];
                if (a < 128 || (pass == 0 && b->bone_px && !b->bone_px[i])) continue;
                sx += ((f64)x + 0.5) * a, sw += a;
            }
    return sw > 0.0 ? (f32)(sx / sw / (f64)W) : -1.0F;
}

static bool rect_ok(const f32 *r) { return r && r[2] - r[0] > 1e-3F && r[3] - r[1] > 1e-3F; }

f32 bake_body_axis(const f32 body[4], const f32 head[4], f32 feet_x)
{
    const bool h = rect_ok(head), f = feet_x >= 0.0F;
    const f32 hx = h ? 0.5F * (head[0] + head[2]) : 0.0F;
    if (h && f) return 0.5F * (hx + feet_x);
    if (h) return hx;
    if (f) return feet_x;
    return rect_ok(body) ? 0.5F * (body[0] + body[2]) : 0.5F;
}

void bake_player_frame(const f32 body[4], const f32 head[4], f32 feet_x, const BakeSpec *s, f32 out[3])
{
    const f32 ox = s ? s->player_off[0] : 0.0F, oy = s ? s->player_off[1] : 0.0F;
    if (!rect_ok(body)) {   // (no silhouette: the square where the box fit put it)
        out[0] = ox, out[1] = oy, out[2] = 1.0F;
        return;
    }
    // the head's top: the head rect's when it lies near the silhouette's top (under raised arms or a raised weapon: BAKE_PLAYER_HEAD_DROP
    // of the figure's height at most); further down it is a detection gone wrong (Smash 4's Marth's: his chest), and the silhouette's
    // top is the head's. (Its middle still serves the axis: a chest is on the body's axis too.)
    const f32 bh = body[3] - body[1];
    const bool hd = rect_ok(head) && head[1] >= body[1] - 0.02F && head[1] <= body[1] + BAKE_PLAYER_HEAD_DROP * bh;
    const f32 top = hd ? fmaxf(head[1], body[1]) : body[1];
    f32 k = BAKE_PLAYER_HEIGHT / fmaxf(body[3] - top, 1e-3F);
    k = k < BAKE_PLAYER_KMIN ? BAKE_PLAYER_KMIN : k > BAKE_PLAYER_KMAX ? BAKE_PLAYER_KMAX : k;
    if (s && s->player_zoom > 0.0F) k *= s->player_zoom;   // (about the feet: they are placed after it)
    const f32 ax = bake_body_axis(body, head, feet_x);
    out[2] = k;
    out[0] = 0.5F - k * ax + ox;
    out[1] = BAKE_PLAYER_FEET - k * body[3] + oy;
}

void bake_frame_square(const f32 *v, s32 n, f32 cx, f32 cy, f32 out[3])
{
    f32 h = 0.0F;
    for (s32 k = 0; k < n; k++) h = fmaxf(h, fmaxf(fabsf(v[2 * k] - cx), fabsf(v[2 * k + 1] - cy)));
    out[0] = cx - h, out[1] = cy - h, out[2] = 2.0F * h;
}

void bake_camera_auto(const f32 mn[3], const f32 mx[3], f32 fov, f32 cam[6])
{
    // portraitbake's automatic framing: level with the box's middle, the square holding its height or width with a
    // 6% margin, from the front
    f32 ctr[3] = { (mn[0] + mx[0]) * 0.5F, (mn[1] + mx[1]) * 0.5F, (mn[2] + mx[2]) * 0.5F };
    f32 H = fmaxf(mx[1] - mn[1], mx[0] - mn[0]) * 0.5F * 1.06F, tn = tanf((fov > 1.0F ? fov : 1.0F) * 0.5F * 3.14159265F / 180.0F);
    cam[0] = ctr[0], cam[1] = ctr[1], cam[2] = ctr[2], cam[3] = 0.0F, cam[4] = 0.0F, cam[5] = H / tn + (mx[2] - ctr[2]);
}

// --- the cache ----------------------------------------------------------------------------------------------------------

static u64 game_source(s32 game);
u64 bakeport_game_source(s32 game) { return game_source(game); }
static u64 game_source(s32 game)
{
    switch (game) {
    case 0: return ssb64_rom_source();
    case 1: return melee_source();
    case 2: return brawl_source();
#ifdef SM_HAVE_SM4SH
    case 3: return sm4sh_source();
#endif
    case 4: return ult_source();
    default: return 0;
    }
}

bool bakeport_key(s32 game, s32 kind, s32 costume, const BakeSpec *spec, u32 res, u32 ss, char *item, size_t n,
                  SmCacheKey *k)
{
    if (game < 0 || game > 4) return bakeport_key_source(0, game, kind, costume, spec, res, ss, item, n, k);
    return bakeport_key_source(game_source(game), game, kind, costume, spec, res, ss, item, n, k);
}

bool bakeport_key_source(u64 src, s32 game, s32 kind, s32 costume, const BakeSpec *spec, u32 res, u32 ss, char *item, size_t n,
                         SmCacheKey *k)
{
    *k = (SmCacheKey){ 0 };   // (false leaves no key a caller could use by mistake)
    if (n) item[0] = 0;
    if (game < 0 || game > 4 || !src) return false;
    // a game's own posing version: what its posed fighter looks like changed (only that game's bakes are redone).
    // Smash 4 1: the results faces (the face packs' bones, the _lang material animations, the eyes' UV); 2: the
    // highlight layer as the linear light its highlight adds, without the fresnel (mesh_gl.c s4_finish).
    if (game == 3) src = sm_cache_mix(src, 2u);
    // SSB64 1: the albedo keeps the light colours a material sets (Yoshi's red feet, Link's green, DK's brown were baked white);
    // 2: the demo motions' own eyes and model parts (their scripts' 40 / 43 commands), and the still's effects (app/vicfx.h)
    // 3: the still's frame stepped before it's drawn, as the match does (vicfx.c start_motion; every game with victory effects)
    // 4: the flat-shaded pieces' normals smoothed in the picture (portraitbake smooth_flat_normals: Pikachu's limbs)
    if (game == 0) src = sm_cache_mix(src, 7u);   // 5: limb stitching and costume accessories; 6: hats and bows outside the framing
    // Melee 1: the demo motions' own faces and model parts (their scripts' 1F / 28 commands), and the still's effects
    // (app/vicfx.h: what its victory motion's script has spawned by the still's frame)
    // 2: the still's frame stepped before it's drawn (vicfx.c start_motion)
    // 3: the highlight layer as the stage program adds it (mesh_gl.c g_hl: Donkey Kong's fur was grey, Kirby's face shone), Peach's
    // skin highlight (portraitbake skin_highlight), the chains settled (melee_hair_settle: Bowser's hair), the floor clipped
    // (MeshView.clip_below; the other games' bakes take it when they are next made)
    // 4: Donkey Kong's fur highlight scaled (portraitbake kHlScale)
    if (game == 1) src = sm_cache_mix(src, 4u);
    // Ultimate 2: the still's effects and props (app/vicfx_ult.c, models.c ult_bake_props), the fast-forward stepping its last frame
    if (game == 4) src = sm_cache_mix(src, 2u);
    // Ultimate 3: a vehicle the pose rides kept in the still (models.c ult_prop_ridden: Wario's bike under him in his win_2)
    if (game == 4) src = sm_cache_mix(src, 3u);
    // Brawl 1: the still's effects and sword trails (app/vicfx_brawl.c), and the alpha channel's own source (claim brawl.model.alpha-chan-source)
    // 2: the still's frame stepped before it's drawn (vicfx.c start_motion)
    // 3: Jigglypuff's added highlight (portraitbake kHlScale)
    if (game == 2) src = sm_cache_mix(src, 3u);

    // Smash 4 (victory effects) 1: the still's effects and sword trails (app/vicfx_sm4sh.c: what its motion's effect script has spawned)
    if (game == 3) src = sm_cache_mix(src, 0x5F0001u);
    // Smash 4 3: Zero Suit Samus's ponytail at its rest (sm4sh_model.c kSwingRest), Mr. Game & Watch's one face (HeadBM, NoseM2 hidden),
    // Sonic's emerald in his win2 (models.c kSm4shPoseArticles)
    if (game == 3) src = sm_cache_mix(src, 3u);
    // Smash 4 4: the joints listed before their parents chained after them (anim_joint_order: Zero Suit Samus's Paralyzer had a dash
    // beside her, Robin's, Ryu's and Mega Lucario's one bone each)
    if (game == 3) src = sm_cache_mix(src, 4u);
    // Smash 4 5: the articles more victories hold (kSm4shPoseArticles: Toon Link's pig and Wind Waker, Bowser Jr.'s kart, ...) and the pose's
    // Model_Changer states (ModelsFxHooks.parts: Toon Link's sword and shield on his back, Bowser Jr. out of the Clown Car in his win2)
    if (game == 3) src = sm_cache_mix(src, 5u);
    // The Miis' heads (their own version, the other fighters' bakes untouched): 1 the game's own guest heads cut from Smash 4's trophies
    // (sm4sh_model.c mii_trophy_head), which Ultimate's Miis wear too when Smash 4 is present (models.c), so theirs fold in Smash 4's source
    if ((game == 3 && sm_mii_class(sm4sh_kind_name(kind) ? sm4sh_kind_name(kind) : "") >= 0) ||
        (game == 4 && sm_mii_class(ult_kind_name(kind) ? ult_kind_name(kind) : "") >= 0))
    {
        src = sm_cache_mix(sm_cache_mix(src, 0x4D490001u), game == 4 ? game_source(3) : 0);
        // and the face asset the head draws when no guest head does (render/miihead.h: the player's, else the package's)
        static const char *const kFace[2][SM_MII_CLASSES] = { { "ssb4_brawler", "ssb4_swordfighter", "ssb4_gunner" },
                                                             { "ssbu_brawler", "ssbu_swordfighter", "ssbu_gunner" } };
        const char *name = game == 3 ? sm4sh_kind_name(kind) : ult_kind_name(kind);
        const s32 cls = sm_mii_class(name ? name : "");
        if (cls >= 0 && cls < SM_MII_CLASSES) src = sm_cache_mix(src, mii_head_face_source(kFace[game == 4][cls]));
    }
    const SkTaxonomy *t = sk_taxonomy();
    src = sm_cache_mix(src, bake_spec_hash(spec));
    src = sm_cache_mix(src, t ? t->hash : 0);
    src = sm_cache_mix(src, (u64)sizeof(SkRegion) << 32 | sizeof(SkSpecies));
    src = sm_cache_mix(src, (u64)res << 16 | ss);
    snprintf(item, n, spec->cell_bake ? "%d/%dc" : "%d/%d", (int)kind, (int)costume);   // (the grid cell's own bake beside the still's)
    *k = (SmCacheKey){ kGameKeys[game], "bakeport", item, src, BAKEPORT_VERSION };
    return true;
}

bool bakeport_variant_key(s32 game, s32 kind, s32 costume, const BakeSpec *spec, u32 res, u32 ss, const char *variant, u64 vhash, char *item, size_t n,
                          SmCacheKey *k)
{
    char plain[48];
    if (!bakeport_key(game, kind, costume, spec, res, ss, plain, sizeof plain, k)) return false;
    if (!variant || !variant[0]) {
        snprintf(item, n, "%s", plain);
        k->item = item;
        return true;
    }
    snprintf(item, n, "%s/%s", variant, plain);
    k->item = item, k->kind = "bakeport_v", k->source = sm_cache_mix(k->source, vhash);
    return true;
}

BakeSpec bake_spec_rel(const BakeSpec *s)
{
    BakeSpec r = *s;
    snprintf(r.motion, sizeof r.motion, "wait");
    r.frame = 0.0F;
    r.face[0] = 0, r.face_frame = 0.0F;
    r.fov = BAKE_REL_FOV;
    r.has_cam = false;
    return r;
}

bool bakeport_rel_key(s32 game, s32 kind, s32 costume, const BakeSpec *spec, char *item, size_t n, SmCacheKey *k)
{
    const BakeSpec r = bake_spec_rel(spec);
    if (!bakeport_key(game, kind, costume, &r, BAKE_REL_RES, BAKE_REL_SS, item, n, k)) return false;
    k->kind = "bakeport_rel", k->version = BAKE_REL_VERSION;   // (its own namespace: the select screen's bakes stay as they are)
    return true;
}

// --- framing -------------------------------------------------------------------------------------------------------------

void bakeport_cell_rect(const BakePortrait *b, const BakeSpec *spec, f32 out[4])
{
    const f32 W = (f32)b->w, H = (f32)b->h, aspect = 45.0F / 43.0F;
    f32 cx, cy, ch;
    bool body = spec->anchor == BAKE_ANCHOR_BODY || (b->head_method == BAKE_HEAD_NONE && !spec->has_head);
    const f32 *hd = spec->has_head ? spec->head : b->head;   // (the head marked by hand over the detected one)
    if (body) {   // the whole silhouette, contained
        f32 bw = (b->body[2] - b->body[0]) * W, bh = (b->body[3] - b->body[1]) * H;
        cx = (b->body[0] + b->body[2]) * 0.5F * W, cy = (b->body[1] + b->body[3]) * 0.5F * H;
        ch = fmaxf(bh, bw / aspect) * 1.06F;
    } else {      // the head, a little below its middle (the chin and the collar in view), about three quarters of the cell
        f32 hw = (hd[2] - hd[0]) * W, hh = (hd[3] - hd[1]) * H;
        cx = (hd[0] + hd[2]) * 0.5F * W, cy = (hd[1] + hd[3]) * 0.5F * H + 0.08F * hh;
        ch = fmaxf(hh * 1.3F, hw * 1.15F / aspect);
    }
    f32 z = (spec->zoom > 0.0F ? spec->zoom : 1.0F) * (spec->crop_zoom > 0.0F ? spec->crop_zoom : 1.0F);
    ch /= z;
    f32 cw = ch * aspect;
    cx += (spec->off[0] + spec->crop_off[0]) * cw, cy += (spec->off[1] + spec->crop_off[1]) * ch;
    out[0] = (cx - cw * 0.5F) / W, out[1] = (cy - ch * 0.5F) / H, out[2] = (cx + cw * 0.5F) / W, out[3] = (cy + ch * 0.5F) / H;
}

// --- the composite --------------------------------------------------------------------------------------------------------

const char *const kBakeLoopNames[BAKE_LOOP_MODES] = { "wrap", "pingpong", "hold" };
const char *const kBakeLightNames[BAKE_LIGHT_COUNT] = { "studio", "warm", "rim", "flat", "portrait", "game" };

static void set3(f32 *o, f32 x, f32 y, f32 z) { o[0] = x, o[1] = y, o[2] = z; }
static void nrm3(f32 *o)
{
    f32 l = sqrtf(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
    if (l > 0.0F) o[0] /= l, o[1] /= l, o[2] /= l;
}

void bakeport_light_preset(BakeLight *l, s32 preset)
{
    memset(l, 0, sizeof *l);
    l->wrap = 0.3F, l->ao = 0.85F, l->spec = 0.6F, l->exposure = 1.45F, l->rim_power = 2.5F;
    l->sat = 1.0F, l->knee = 0.0F;   // (the prototype's four: no grade, the per-channel shoulder)
    l->contrast = 1.0F, l->sss = 0.0F, l->bounce = 0.0F, l->skin = 0.0F;
    switch (preset) {
    default:
    case BAKE_LIGHT_PORTRAIT:   // the default (research/ui/baked_portraits.md "The light"), tuned against the official renders
        set3(l->key_dir, -0.45F, 0.55F, 0.70F), set3(l->key_col, 1.29F, 1.25F, 1.19F);
        set3(l->fill_dir, 0.75F, 0.05F, 0.66F), set3(l->fill_col, 0.20F, 0.21F, 0.23F);
        set3(l->sky, 0.30F, 0.31F, 0.33F), set3(l->ground, 0.10F, 0.10F, 0.09F);
        l->rim_dir[0] = 0.75F, l->rim_dir[1] = 0.66F, set3(l->rim_col, 0.55F, 0.56F, 0.60F);
        l->rim_power = 3.0F, l->wrap = 0.25F, l->ao = 0.75F, l->spec = 0.7F, l->exposure = 1.0F;
        l->sat = 1.0F, l->knee = 0.80F;
        break;
    case BAKE_LIGHT_STUDIO:   // a soft key from the upper left front, a cool fill, a white rim from the upper right behind
        set3(l->key_dir, -0.50F, 0.60F, 0.62F), set3(l->key_col, 1.15F, 1.11F, 1.05F);
        set3(l->fill_dir, 0.70F, -0.05F, 0.70F), set3(l->fill_col, 0.16F, 0.18F, 0.22F);
        set3(l->sky, 0.36F, 0.37F, 0.41F), set3(l->ground, 0.15F, 0.14F, 0.13F);
        l->rim_dir[0] = 0.7F, l->rim_dir[1] = 0.7F, set3(l->rim_col, 0.70F, 0.70F, 0.78F);
        l->wrap = 0.15F, l->spec = 0.8F;
        break;
    case BAKE_LIGHT_WARM:     // sunset: a warm key from the right, a violet fill, an orange rim
        set3(l->key_dir, 0.60F, 0.35F, 0.72F), set3(l->key_col, 1.25F, 0.92F, 0.62F);
        set3(l->fill_dir, -0.70F, 0.10F, 0.70F), set3(l->fill_col, 0.18F, 0.16F, 0.36F);
        set3(l->sky, 0.36F, 0.32F, 0.46F), set3(l->ground, 0.26F, 0.16F, 0.12F);
        l->rim_dir[0] = -0.8F, l->rim_dir[1] = 0.6F, set3(l->rim_col, 0.95F, 0.55F, 0.25F);
        break;
    case BAKE_LIGHT_RIM:      // dramatic: a dim front, strong cyan and magenta rims
        set3(l->key_dir, 0.10F, 0.80F, 0.60F), set3(l->key_col, 0.55F, 0.55F, 0.62F);
        set3(l->fill_dir, -0.60F, -0.30F, 0.74F), set3(l->fill_col, 0.10F, 0.06F, 0.16F);
        set3(l->sky, 0.18F, 0.20F, 0.26F), set3(l->ground, 0.08F, 0.07F, 0.09F);
        l->rim_dir[0] = 0.9F, l->rim_dir[1] = 0.45F, set3(l->rim_col, 0.35F, 1.10F, 1.30F);
        l->rim_power = 1.8F, l->outline = 0.5F;
        break;
    case BAKE_LIGHT_FLAT:     // the albedo under the occlusion alone (a flat, poster look)
        set3(l->key_dir, 0.0F, 0.0F, 1.0F);
        set3(l->sky, 0.80F, 0.80F, 0.80F), set3(l->ground, 0.68F, 0.68F, 0.68F);
        l->ao = 0.6F, l->spec = 0.0F, l->outline = 0.8F;
        break;
    }
    set3(l->fill2_dir, BAKE_FILL2_DIR);   // (its colour black: no second fill until a look sets one)
    nrm3(l->key_dir), nrm3(l->fill_dir), nrm3(l->fill2_dir);
    f32 rl = sqrtf(l->rim_dir[0] * l->rim_dir[0] + l->rim_dir[1] * l->rim_dir[1]);
    if (rl > 0.0F) l->rim_dir[0] /= rl, l->rim_dir[1] /= rl;
}

// The games' material conventions against the official renders: Smash 4's and Ultimate's albedos are paler than what
// their own colour grading (Ultimate's LUTs) and their renders show, Melee's and Brawl's lit channels already carry
// their look (research/ui/baked_portraits.md "The light": measured over every fighter's costume 0, the official render
// against the composite, OKLab chroma and lightness).
const f32 kBakeGameSat[5] = { 1.00F, 1.10F, 0.95F, 1.10F, 1.20F }, kBakeGameExp[5] = { 1.00F, 1.00F, 0.80F, 1.00F, 1.25F };

void bakeport_light_game(BakeLight *l, s32 game)
{
    if (l->knee <= 0.0F) return;   // (the prototype's presets: as they were)
    if (game < 0 || game > 4) return;
    l->sat *= kBakeGameSat[game];
    l->exposure *= kBakeGameExp[game];
}

// The skin's scattering's wrap per channel (x BakeLight.sss): red light travels furthest under skin.
const f32 kBakeSssWrap[3] = { 0.60F, 0.22F, 0.10F };
// The skin's colour's absorption per channel (x BakeLight.skin): a warmer, more saturated skin at the same luminance.
const f32 kBakeSkinAbsorb[3] = { 0.0F, 0.22F, 0.36F };

static f32 to_lin(f32 c) { return c <= 0.04045F ? c / 12.92F : powf((c + 0.055F) / 1.055F, 2.4F); }
static f32 to_srgb(f32 c)
{
    c = c < 0.0F ? 0.0F : c;
    return c <= 0.0031308F ? c * 12.92F : 1.055F * powf(c, 1.0F / 2.4F) - 0.055F;
}

// The eye depth (16 bits) of a pixel, BAKE_DEPTH_BG outside.
static u32 depth_at(const BakePortrait *b, s32 x, s32 y)
{
    if (x < 0 || y < 0 || x >= (s32)b->w || y >= (s32)b->h) return BAKE_DEPTH_BG;
    const u8 *a = b->aux + ((size_t)y * b->w + (size_t)x) * 4;
    return (u32)a[2] << 8 | a[3];
}

f32 bakeport_edge(const BakePortrait *b, s32 x, s32 y)
{
    u32 d = depth_at(b, x, y);
    f32 e = 0.0F, step = 0.035F * 65534.0F;   // 3.5% of the fighter's depth range
    static const s8 kN[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
    for (int k = 0; k < 4; k++) {
        u32 dn = depth_at(b, x + kN[k][0], y + kN[k][1]);
        if (dn == BAKE_DEPTH_BG) e = fmaxf(e, 1.0F);
        else if (d != BAKE_DEPTH_BG && dn > d && (f32)(dn - d) > step) e = fmaxf(e, fminf(1.0F, (f32)(dn - d) / (2.0F * step)));
    }
    return e;
}

// The tone: with a knee, linear below it and a smooth shoulder to white above, on the brightest channel so the hue and
// saturation hold (the colour scaled as a whole); without, the prototype's per-channel shoulder (Reinhard, white at 2).
void bakeport_tone(const BakeLight *l, f32 c[3])
{
    if (l->knee <= 0.0F) {
        for (int k = 0; k < 3; k++) c[k] = c[k] * (1.0F + c[k] * 0.25F) / (1.0F + c[k]);
        return;
    }
    f32 Y = 0.2126F * c[0] + 0.7152F * c[1] + 0.0722F * c[2];
    for (int k = 0; k < 3; k++) c[k] = Y + (c[k] - Y) * l->sat;   // the grade's saturation about the luminance
    for (int k = 0; k < 3; k++) c[k] = c[k] < 0.0F ? 0.0F : c[k];
    if (l->contrast > 0.0F && l->contrast != 1.0F) {   // the contrast about mid grey, on the luminance
        const f32 y = 0.2126F * c[0] + 0.7152F * c[1] + 0.0722F * c[2];
        if (y > 1e-6F) {
            const f32 s = powf(y / 0.18F, l->contrast - 1.0F);
            for (int k = 0; k < 3; k++) c[k] *= s;
        }
    }
    f32 m = fmaxf(c[0], fmaxf(c[1], c[2])), kn = l->knee;
    if (m > kn) {
        f32 t = kn + (1.0F - kn) * (1.0F - expf(-(m - kn) / (1.0F - kn)));
        for (int k = 0; k < 3; k++) c[k] *= t / m;
    }
}

// The face's softening's reach (BakeLight.face): the head rect grown by kBakeFaceGrow of its size each way, faded out over
// kBakeFaceFeather more; out[4]: x0, y0, x1, y1 of the full-strength box in pixels, out[4] the fade's width (pixels). No head
// found: the whole picture.
void bakeport_face_box(const BakePortrait *b, f32 out[5])
{
    const f32 *h = b->head, W = (f32)b->w, H = (f32)b->h;
    const f32 sz = fmaxf((h[2] - h[0]) * W, (h[3] - h[1]) * H);
    if (sz <= 1.0F) {
        out[0] = out[1] = -1e6F, out[2] = out[3] = 1e6F, out[4] = 1.0F;
        return;
    }
    const f32 g = kBakeFaceGrow * sz;
    out[0] = h[0] * W - g, out[1] = h[1] * H - g, out[2] = h[2] * W + g, out[3] = h[3] * H + g, out[4] = fmaxf(kBakeFaceFeather * sz, 1.0F);
}

static f32 face_reach(const f32 bx[5], f32 x, f32 y)
{
    const f32 dx = fmaxf(fmaxf(bx[0] - x, x - bx[2]), 0.0F), dy = fmaxf(fmaxf(bx[1] - y, y - bx[3]), 0.0F);
    return fmaxf(1.0F - sqrtf(dx * dx + dy * dy) / bx[4], 0.0F);
}

void bakeport_composite(const BakePortrait *b, const BakeLight *l, const f32 *xf, u8 *out)
{
    f32 fbox[5];
    bakeport_face_box(b, fbox);
    for (u32 y = 0; y < b->h; y++)
        for (u32 x = 0; x < b->w; x++) {
            size_t i = ((size_t)y * b->w + x) * 4;
            const u8 *al = b->albedo + i, *nm = b->normal + i, *ax = b->aux + i;
            u8 *o = out + i;
            if (!al[3]) {
                o[0] = o[1] = o[2] = o[3] = 0;
                continue;
            }
            f32 srgb[3] = { al[0] / 255.0F, al[1] / 255.0F, al[2] / 255.0F };
            u32 rid = ax[0];
            if (xf && rid && rid <= b->nreg) {   // the theme's recolour, before the light (the model's order)
                f32 lab[3], lab2[3];
                sk_srgb_to_oklab(srgb, lab);
                sk_apply(xf + (size_t)rid * SK_XF, lab, lab2);
                sk_oklab_to_srgb(lab2, srgb);
                for (int k = 0; k < 3; k++) srgb[k] = srgb[k] < 0.0F ? 0.0F : srgb[k] > 1.0F ? 1.0F : srgb[k];
            }
            f32 g = b->gain > 0.0F ? powf(b->gain, 2.2F) : 1.0F;
            f32 lin[3] = { to_lin(srgb[0]) * g, to_lin(srgb[1]) * g, to_lin(srgb[2]) * g };
            f32 n[3] = { nm[0] / 127.5F - 1.0F, nm[1] / 127.5F - 1.0F, nm[2] / 127.5F - 1.0F };
            nrm3(n);
            f32 ao = nm[3] / 255.0F, sp = ax[1] / 255.0F;
            sp *= sp;
            u8 fl = b->rflags && rid <= b->nreg ? b->rflags[rid] : 0;
            f32 c[3];
            if (fl & BAKE_RF_UNLIT) {
                for (int k = 0; k < 3; k++) c[k] = lin[k];
            } else {
                // the face's softening (skin regions): the occlusion's weight held at 1 and reduced, the light compressed
                const f32 fw = l->face > 0.0F && (fl & BAKE_RF_SKIN) ? fminf(l->face, 1.0F) * face_reach(fbox, (f32)x + 0.5F, (f32)y + 0.5F) : 0.0F;
                const bool face = fw > 0.0F;
                const f32 aow = face ? fminf(l->ao, 1.0F) * (1.0F - kBakeFaceAo * fw) + (l->ao - fminf(l->ao, 1.0F)) * (1.0F - fw) : l->ao;
                f32 up = n[1] * 0.5F + 0.5F, occ = 1.0F + (ao - 1.0F) * aow, docc = 1.0F + (ao - 1.0F) * 0.5F * aow;
                f32 kd = fmaxf((n[0] * l->key_dir[0] + n[1] * l->key_dir[1] + n[2] * l->key_dir[2] + l->wrap) / (1.0F + l->wrap), 0.0F);
                f32 fd = fmaxf((n[0] * l->fill_dir[0] + n[1] * l->fill_dir[1] + n[2] * l->fill_dir[2] + l->wrap) / (1.0F + l->wrap), 0.0F);
                const bool fill2 = l->fill2_col[0] > 0.0F || l->fill2_col[1] > 0.0F || l->fill2_col[2] > 0.0F;
                f32 f2d = fill2 ? fmaxf((n[0] * l->fill2_dir[0] + n[1] * l->fill2_dir[1] + n[2] * l->fill2_dir[2] + l->wrap) / (1.0F + l->wrap), 0.0F) : 0.0F;
                f32 nxy = sqrtf(n[0] * n[0] + n[1] * n[1]);
                f32 rd = nxy > 1e-4F ? fmaxf((n[0] * l->rim_dir[0] + n[1] * l->rim_dir[1]) / nxy, 0.0F) : 0.0F;
                f32 rim = powf(fmaxf(1.0F - fmaxf(n[2], 0.0F), 0.0F), l->rim_power) * rd * occ;
                const bool sss = l->sss > 0.0F && (fl & BAKE_RF_SKIN);
                if (l->skin > 0.0F && (fl & BAKE_RF_SKIN)) {   // the skin's colour: green and blue absorbed, the luminance kept
                    const f32 y0 = 0.2126F * lin[0] + 0.7152F * lin[1] + 0.0722F * lin[2];
                    for (int k = 0; k < 3; k++) lin[k] *= fmaxf(1.0F - l->skin * kBakeSkinAbsorb[k], 0.0F);
                    const f32 y1 = 0.2126F * lin[0] + 0.7152F * lin[1] + 0.0722F * lin[2];
                    if (y1 > 1e-6F)
                        for (int k = 0; k < 3; k++) lin[k] *= y0 / y1;
                }
                const f32 ya = 0.2126F * lin[0] + 0.7152F * lin[1] + 0.0722F * lin[2];
                const bool bounce = l->bounce > 0.0F && ya > 1e-4F;
                for (int k = 0; k < 3; k++) {
                    f32 kdk = kd, fdk = fd, f2k = f2d, occk = occ;
                    if (sss) {   // the skin's scattering: this channel's own wrap, the occlusion softened
                        const f32 w = l->wrap + l->sss * kBakeSssWrap[k];
                        kdk = fmaxf((n[0] * l->key_dir[0] + n[1] * l->key_dir[1] + n[2] * l->key_dir[2] + w) / (1.0F + w), 0.0F);
                        fdk = fmaxf((n[0] * l->fill_dir[0] + n[1] * l->fill_dir[1] + n[2] * l->fill_dir[2] + w) / (1.0F + w), 0.0F);
                        if (fill2)
                            f2k = fmaxf((n[0] * l->fill2_dir[0] + n[1] * l->fill2_dir[1] + n[2] * l->fill2_dir[2] + w) / (1.0F + w), 0.0F);
                        if (sss) occk = 1.0F + (occ - 1.0F) * fmaxf(1.0F - l->sss * kBakeSssWrap[k], 0.0F);
                    }
                    f32 amb = (l->ground[k] + (l->sky[k] - l->ground[k]) * up) * occk;
                    if (bounce) amb *= fmaxf(1.0F + l->bounce * (lin[k] / ya - 1.0F), 0.0F);   // the light bounced off the surface itself
                    f32 dif = (l->key_col[k] * kdk + l->fill_col[k] * fdk) * docc;
                    if (fill2) dif += l->fill2_col[k] * f2k * docc;
                    if (face) {   // the light on the skin compressed toward its middle: the shadows lifted, the highlights held
                        const f32 mid = 0.5F * (l->sky[k] + l->ground[k]) + 0.5F * l->key_col[k] + 0.25F * l->fill_col[k];
                        const f32 e = fmaxf(amb + dif, 1e-4F);
                        if (mid > 1e-4F) {
                            const f32 e2 = mid * powf(e / mid, 1.0F - kBakeFaceSquash * fw);
                            amb *= e2 / e, dif *= e2 / e;
                        }
                    }
                    c[k] = lin[k] * (amb + dif) + sp * l->spec * docc + l->rim_col[k] * rim * (0.35F + 0.65F * lin[k]);
                }
            }
            f32 e = l->outline > 0.0F ? bakeport_edge(b, (s32)x, (s32)y) * l->outline : 0.0F;
            for (int k = 0; k < 3; k++) c[k] *= l->exposure * (1.0F - e);
            bakeport_tone(l, c);
            for (int k = 0; k < 3; k++) {
                f32 v = to_srgb(c[k]) * 255.0F + 0.5F;
                o[k] = (u8)(v > 255.0F ? 255.0F : v);
            }
            o[3] = al[3];
        }
}
