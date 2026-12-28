// library.c — see library.h.
#include "library.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "fsession.h"
#include "gamedata.h"
#include "importreport.h"
#include "datamiss.h"
#include "sm_cache.h"
#include "sm_gamefile.h"
#include "sm_lock.h"
#include "ultprep.h"

#ifdef _WIN32
#include <windows.h>
static f64 now_ms(void) { return (f64)GetTickCount64(); }
static void sleep_ms(u32 ms) { Sleep(ms); }
#else
#include <time.h>
static f64 now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (f64)ts.tv_sec * 1e3 + (f64)ts.tv_nsec * 1e-6;
}
static void sleep_ms(u32 ms)
{
    struct timespec ts = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}
#endif

const char *const kLibraryStatusNames[LIB_STATUS_COUNT] = {
    "ok", "checking", "importing", "needs keys", "needs update", "unsupported version", "missing", "unrecognized", "error",
};

#define LIB_MAX 64

typedef struct Entry {
    LibrarySource pub;
    char open_path[LIB_PATH_MAX];
    bool used;
    bool dirty;          // changed since the last pump (the listener)
    bool from_scan;      // added by a folder scan: dropped again if it isn't a game
    bool busy;           // a job is queued or running for it
    s32 known_game;      // the game it was last seen to be (the saved list's "#game" line, or a detection): a missing source keeps
                         // its game's card, -1 never known
    u64 fingerprint;     // its main file's at the last detection (0: none): a file dropped over it since is checked again
} Entry;

struct LibraryJob {
    u32 id;
    char path[LIB_PATH_MAX];
    bool accepted;
    bool from_scan;      // a folder scan's child: no report when it isn't a game
    // results (worker -> library_job_done)
    LibDetect det;
    s32 game;
    SessionContent *part;
    bool standby;        // its game is open from another source
    bool opened;
    char err[256];
    LibraryStatus status;
    char report[64];     // the import report written for it (importreport.h), ""
};

static struct {
    Entry e[LIB_MAX];
    s32 n;
    u32 next_id, rev;
    bool init;
    char list_path[LIB_PATH_MAX];
    bool have_list;
    const Manifest *m;
    LibraryListener fn;
    void *fn_user;
    LibrarySubmitFn submit;
    void *submit_user;
    LibraryJob *pending[LIB_MAX];   // without a runner: run inline by library_pump
    s32 npending;
    s32 running;                    // submitted, not done
    bool content_changed;
    bool content_pending;           // library_poll saw a change the app hasn't taken yet
    f64 missing_check_ms;           // when the missing sources were last looked for (library_pump: every LIB_MISSING_CHECK_MS)
} L;

// How often a missing source is looked for again (a drive plugged back in): a stat each, on the main thread.
#define LIB_MISSING_CHECK_MS 3000.0

static void lock(void) { sm_lock(SM_LOCK_LIBRARY); }
static void unlock(void) { sm_unlock(SM_LOCK_LIBRARY); }

static Entry *by_id(u32 id)
{
    for (s32 i = 0; i < L.n; i++)
        if (L.e[i].used && L.e[i].pub.id == id) return &L.e[i];
    return NULL;
}

static Entry *by_path(const char *path)
{
    for (s32 i = 0; i < L.n; i++)
        if (L.e[i].used && !strcmp(L.e[i].pub.path, path)) return &L.e[i];
    return NULL;
}

static void queue(Entry *e);

static void touch(Entry *e)
{
    e->dirty = true;
    L.rev++;
}

// An unverified version put in play: one the player accepted, or Ultimate's, which is always tried (its card warns). Ultimate's
// checks past detection refuse what doesn't fit: a kind table other than 13.0.2's leaves it out of the content
// (fsession.c), a moved exefs table is refused by its CRC (ult_exefs.c), and a copy whose fighters don't load is never READY.
static bool use_unverified(bool accepted, const LibDetect *d)
{
    return d->overridable && d->status == LIB_UNSUPPORTED && (accepted || d->game == MGAME_ULTIMATE);
}

static void apply_detect(Entry *e, const LibDetect *d)
{
    LibrarySource *p = &e->pub;
    if (d->game >= 0) e->known_game = d->game;
    // (a source that isn't there keeps the game it was, so its game's card says its file is missing rather than "drop it here")
    p->game = d->status == LIB_MISSING && e->known_game >= 0 ? e->known_game : d->game;
    p->status = d->status;
    p->overridable = d->overridable;
    p->unverified = use_unverified(p->accepted, d);
    if (p->unverified) p->status = LIB_OK;
    snprintf(p->title, sizeof p->title, "%s", d->title);
    snprintf(p->version, sizeof p->version, "%s", d->version);
    snprintf(p->format, sizeof p->format, "%s", d->format);
    snprintf(p->message, sizeof p->message, "%s", d->message);
    snprintf(p->hint, sizeof p->hint, "%s", d->hint);
    if (d->status == LIB_MISSING && !d->hint[0]) {
        const char *b = p->path + strlen(p->path);
        while (b > p->path && b[-1] != '/' && b[-1] != '\\') b--;
        snprintf(p->hint, sizeof p->hint, "%s isn't there: connect its drive (it's found again by itself) or drop it here", *b ? b : p->path);
    }
    if (p->unverified)
        snprintf(p->hint, sizeof p->hint, "%s: it may behave differently or fail to load%s", p->accepted ? "accepted although unverified" : "tried although unverified",
                 d->game == MGAME_ULTIMATE ? " (the verified version is 13.0.2)" : "");
    snprintf(e->open_path, sizeof e->open_path, "%s", d->open_path);
    e->fingerprint = d->fingerprint;
    p->progress = 1.0F;
    p->step[0] = 0;
}

// --- persistence ---------------------------------------------------------------------------------------

static void save(void)
{
    if (!L.have_list) return;
    char tmp[LIB_PATH_MAX + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", L.list_path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    fprintf(f, "# smashengine game library v1: one source per line (paths only; detected again at start)\n");
    for (s32 i = 0; i < L.n; i++) {
        const Entry *e = &L.e[i];
        if (!e->used || e->pub.external || e->from_scan) continue;
        // (the game it was, on a comment line older builds skip: a source missing at the next start keeps its game's card)
        if (e->known_game >= 0) fprintf(f, "#game\t%s\t%s\n", kManifestGameKeys[e->known_game], e->pub.path);
        fprintf(f, "%s\t%s\n", e->pub.accepted ? "accept" : "source", e->pub.path);
    }
    if (fclose(f) == 0) {
        remove(L.list_path);
        rename(tmp, L.list_path);
    }
}

static Entry *add(const char *path)
{
    Entry *e = NULL;
    for (s32 i = 0; i < L.n && !e; i++)
        if (!L.e[i].used) e = &L.e[i];
    if (!e && L.n < LIB_MAX) e = &L.e[L.n++];
    if (!e) return NULL;
    memset(e, 0, sizeof *e);
    e->used = true;
    e->pub.id = ++L.next_id;
    e->pub.game = -1;
    e->pub.status = LIB_CHECKING;
    e->pub.progress = -1.0F;
    e->known_game = -1;
    snprintf(e->pub.path, sizeof e->pub.path, "%s", path);
    touch(e);
    return e;
}

// A source's path as the list keeps it: absolute (a relative one from a tool's working directory would
// mean nothing to the app), forward slashes, no trailing slash.
static void normalize(const char *in, char *out, size_t n)
{
    char abs[4096];
    const char *p = in ? in : "";
#ifdef _WIN32
    if (*p && GetFullPathNameA(p, (DWORD)sizeof abs, abs, NULL) > 0) p = abs;
#else
    if (*p && realpath(p, abs)) p = abs;
#endif
    snprintf(out, n, "%s", p);
    for (char *c = out; *c; c++)
        if (*c == '\\') *c = '/';
    size_t k = strlen(out);
    while (k > 1 && out[k - 1] == '/') out[--k] = 0;
}

void library_init(const char *list_path, const Manifest *m)
{
    memset(&L, 0, sizeof L);
    L.init = true;
    L.m = m;
    if (list_path && *list_path) {
        snprintf(L.list_path, sizeof L.list_path, "%s", list_path);
        L.have_list = true;
        FILE *f = fopen(list_path, "rb");
        char line[LIB_PATH_MAX + 32];
        static char known[LIB_MAX][LIB_PATH_MAX];   // ("#game" lines: the game each saved source was)
        s32 known_g[LIB_MAX], nknown = 0;
        while (f && fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            char *tab = strchr(line, '\t');
            if (!strncmp(line, "#game\t", 6) && nknown < LIB_MAX) {
                char *t2 = strchr(line + 6, '\t');
                if (!t2) continue;
                *t2 = 0;
                for (s32 g = 0; g < MGAME_COUNT; g++)
                    if (!strcmp(line + 6, kManifestGameKeys[g])) {
                        known_g[nknown] = g;
                        snprintf(known[nknown++], LIB_PATH_MAX, "%s", t2 + 1);
                    }
                continue;
            }
            if (line[0] == '#' || !tab) continue;
            *tab = 0;
            char path[LIB_PATH_MAX];
            normalize(tab + 1, path, sizeof path);
            if (by_path(path)) continue;
            Entry *e = add(path);
            if (e) e->pub.accepted = !strcmp(line, "accept");
        }
        if (f) fclose(f);
        for (s32 k = 0; k < nknown; k++) {   // (after the whole list: save() writes each source's #game line after it)
            char path[LIB_PATH_MAX];
            normalize(known[k], path, sizeof path);
            Entry *e = by_path(path);
            if (e) e->known_game = known_g[k];
        }
    }
    // Detection now (headers only; the start-up path opens the active sources itself). A saved source that is refused
    // (or accepted although unverified) keeps an import report; one already there for the same failure is left alone.
    bool learned = false;   // (a saved source's game seen for the first time: the list keeps it from now on)
    for (s32 i = 0; i < L.n; i++) {
        Entry *e = &L.e[i];
        LibDetect d;
        const s32 known0 = e->known_game;
        importreport_start(e->pub.path);
        importreport_note("library.job = detection of a saved source at start%s", e->pub.accepted ? " (accepted although unverified)" : "");
        library_detect(e->pub.path, &d);
        ImportRecord *r = importreport_end();
        apply_detect(e, &d);
        bool accepted = use_unverified(e->pub.accepted, &d);
        if (r && d.status != LIB_OK && d.status != LIB_MISSING && importreport_mode() >= 0) {
            ImportOutcome o = { .kind = accepted ? IREP_ACCEPTED : IREP_FAILED, .game = d.game, .status = kLibraryStatusNames[d.status],
                                .title = d.title, .version = d.version, .format = d.format, .message = d.message, .hint = d.hint,
                                .overridable = d.overridable, .accepted = e->pub.accepted, .origin = "the saved list, at start" };
            importreport_save(r, &o, true, e->pub.report, sizeof e->pub.report);
        }
        importreport_free(r);
        learned |= e->known_game != known0;
        touch(e);
    }
    if (learned) save();
    // One active OK source per game: the first.
    for (s32 i = 0; i < L.n; i++) {
        Entry *e = &L.e[i];
        bool first = e->pub.status == LIB_OK && e->pub.game >= 0;
        for (s32 k = 0; k < i && first; k++) first = !(L.e[k].pub.status == LIB_OK && L.e[k].pub.game == e->pub.game);
        e->pub.active = first;
    }
}

void library_shutdown(void)
{
    library_wait_idle(L.submit ? 60e3 : 5e3);
    for (s32 i = 0; i < L.npending; i++) {
        free(L.pending[i]->part);
        free(L.pending[i]);
    }
    memset(&L, 0, sizeof L);
}

// --- the panel's API -----------------------------------------------------------------------------------

s32 library_count(void)
{
    s32 n = 0;
    for (s32 i = 0; i < L.n; i++) n += L.e[i].used;
    return n;
}

bool library_source_at(s32 index, LibrarySource *out)
{
    lock();
    bool ok = false;
    for (s32 i = 0, k = 0; i < L.n && !ok; i++) {
        if (!L.e[i].used) continue;
        if (k++ == index) *out = L.e[i].pub, ok = true;
    }
    unlock();
    return ok;
}

bool library_source_find(u32 id, LibrarySource *out)
{
    lock();
    Entry *e = by_id(id);
    if (e) *out = e->pub;
    unlock();
    return e != NULL;
}

u32 library_revision(void) { return L.rev + sm_gamefile_serial(); }   // (a game's files lost or found again change its card)

void library_set_listener(LibraryListener fn, void *user)
{
    L.fn = fn;
    L.fn_user = user;
}

void library_set_runner(LibrarySubmitFn submit, void *user)
{
    L.submit = submit;
    L.submit_user = user;
    // anything queued before the runner existed goes to it now
    s32 n = L.npending;
    L.npending = 0;
    for (s32 i = 0; i < n; i++) {
        if (submit) submit(user, L.pending[i]);
        else L.pending[L.npending++] = L.pending[i];
    }
}

static void queue(Entry *e)
{
    LibraryJob *j = calloc(1, sizeof *j);
    j->id = e->pub.id;
    snprintf(j->path, sizeof j->path, "%s", e->pub.path);
    j->accepted = e->pub.accepted;
    j->from_scan = e->from_scan;
    j->game = -1;
    j->det.game = -1;               // (what a job that never ran reports: cancelled)
    j->det.status = LIB_ERROR;
    j->status = LIB_ERROR;
    snprintf(j->err, sizeof j->err, "the import was cancelled (the program was closing)");
    e->busy = true;
    L.running++;
    if (L.submit) L.submit(L.submit_user, j);
    else if (L.npending < LIB_MAX) L.pending[L.npending++] = j;
    else {
        L.running--;
        e->busy = false;
        free(j);
    }
}

// A folder that isn't a game itself: every child that is one (detected by its job; the others go).
static u32 import_folder(const char *dir, char *err, size_t errlen)
{
    DIR *d = opendir(dir);
    if (!d) {
        snprintf(err, errlen, "cannot read the folder");
        return 0;
    }
    u32 first = 0;
    for (struct dirent *de; (de = readdir(d));) {
        if (de->d_name[0] == '.') continue;
        char p[LIB_PATH_MAX];
        snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
        struct stat st;
        if (stat(p, &st) != 0 || (S_ISREG(st.st_mode) && st.st_size < (1 << 20))) continue;
        if (by_path(p)) continue;
        Entry *e = add(p);   // the job decides whether it's a game; a folder's non-games are dropped then
        if (!e) break;
        e->from_scan = true;
        queue(e);
        if (!first) first = e->pub.id;
    }
    closedir(d);
    if (!first) snprintf(err, errlen, "nothing in this folder looks like a Smash game");
    return first;
}

u32 library_add(const char *path_in, char *err, size_t errlen)
{
    char path[LIB_PATH_MAX];
    normalize(path_in, path, sizeof path);
    if (!path[0]) {
        snprintf(err, errlen, "no path");
        return 0;
    }
    lock();
    Entry *e = by_path(path);
    if (e) {
        u32 id = e->pub.id;
        // Re-check a source that wasn't usable (a key added, the drive plugged in), one only noted, or one whose file was replaced
        // at its path since it was detected (another copy dropped over it: its fingerprint, which follows the file's stat).
        bool replaced = e->pub.status == LIB_OK && e->fingerprint && e->open_path[0] && sm_cache_fingerprint_file(e->open_path) != e->fingerprint;
        if (!e->busy && (e->pub.status != LIB_OK || !e->pub.active || e->pub.external || replaced)) {
            e->pub.external = false;
            e->pub.status = LIB_CHECKING;
            e->pub.progress = -1.0F;
            touch(e);
            queue(e);
        }
        unlock();
        save();
        return id;
    }
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        LibDetect d;
        library_detect(path, &d);
        if (d.game < 0 && d.status == LIB_UNRECOGNIZED) {
            u32 id = import_folder(path, err, errlen);
            unlock();
            return id;
        }
    }
    e = add(path);
    if (!e) {
        unlock();
        snprintf(err, errlen, "the library is full (%d sources)", LIB_MAX);
        return 0;
    }
    queue(e);
    u32 id = e->pub.id;
    unlock();
    save();
    return id;
}

bool library_remove(u32 id)
{
    lock();
    Entry *e = by_id(id);
    bool ok = e && !e->busy;
    if (ok) {
        e->used = false;
        L.rev++;
    }
    unlock();
    if (ok) save();
    return ok;
}


// --- the app's API -------------------------------------------------------------------------------------

const char *library_list_path(void) { return L.init && L.have_list ? L.list_path : NULL; }

const char *library_active_path(s32 game)
{
    if (!L.init) return NULL;
    const char *any = NULL;
    for (s32 i = 0; i < L.n; i++) {
        const Entry *e = &L.e[i];
        if (!e->used || e->pub.game != game || e->pub.status != LIB_OK || e->pub.external) continue;
        if (e->pub.active) return e->open_path;
        if (!any) any = e->open_path;
    }
    return any;
}

bool library_open_later(s32 game)
{
    if (!L.init) return false;
    lock();
    Entry *pick = NULL;
    for (s32 i = 0; i < L.n && !pick; i++) {   // (library_active_path's choice: the active one, else the first OK one)
        Entry *e = &L.e[i];
        if (e->used && e->pub.game == game && e->pub.status == LIB_OK && !e->pub.external && e->pub.active) pick = e;
    }
    for (s32 i = 0; i < L.n && !pick; i++) {
        Entry *e = &L.e[i];
        if (e->used && e->pub.game == game && e->pub.status == LIB_OK && !e->pub.external) pick = e;
    }
    bool ok = pick && !pick->busy;
    if (ok) {
        pick->pub.status = LIB_CHECKING;
        pick->pub.progress = -1.0F;
        touch(pick);
        queue(pick);
    }
    unlock();
    return ok;
}

void library_note_external(s32 game, const char *path_in)
{
    if (!L.init || game < 0 || game >= MGAME_COUNT || !path_in) return;
    char path[LIB_PATH_MAX];
    normalize(path_in, path, sizeof path);
    lock();
    for (s32 i = 0; i < L.n; i++) {   // a library source that is this path (or opens it) is the entry
        Entry *e = &L.e[i];
        if (e->used && (!strcmp(e->pub.path, path) || !strcmp(e->open_path, path))) {
            unlock();
            return;
        }
    }
    Entry *e = add(path);
    if (e) {
        LibDetect d;
        library_detect(path, &d);
        apply_detect(e, &d);
        e->pub.external = true;
        if (e->pub.game < 0) e->pub.game = game;
        touch(e);
    }
    unlock();
}

static void mark_open_locked(s32 game)
{
    const char *op = gamedata_open_path(game);
    const SessionContent *p = gamedata_part(game);
    for (s32 i = 0; i < L.n; i++) {
        Entry *e = &L.e[i];
        if (!e->used || e->pub.game != game) continue;
        bool mine = op && (!strcmp(e->open_path, op) || !strcmp(e->pub.path, op));
        if (mine) {
            e->pub.active = true;
            if (e->pub.status == LIB_UNSUPPORTED || e->pub.status == LIB_CHECKING) e->pub.status = LIB_OK;
            e->pub.nfighters = e->pub.navailable = 0;
            for (s32 r = 0; p && r < p->nroster; r++)
                if (p->roster[r].game == game) e->pub.nfighters++, e->pub.navailable += p->roster[r].avail;
        } else if (e->pub.active) {
            e->pub.active = false;
        }
        touch(e);
    }
}

void library_mark_open(s32 game)
{
    if (!L.init) return;
    lock();
    mark_open_locked(game);
    unlock();
}

// --- jobs ---------------------------------------------------------------------------------------------

static void progress(void *user, f32 p, const char *step)
{
    LibraryJob *j = user;
    lock();
    Entry *e = by_id(j->id);
    if (e) {
        e->pub.status = LIB_IMPORTING;
        e->pub.progress = p;
        snprintf(e->pub.step, sizeof e->pub.step, "%s", step);
        touch(e);
    }
    unlock();
    if (p >= 0.0F) importreport_step("%3.0f%%  %s", (double)p * 100.0, step);
    else importreport_step("      %s", step);
}

static void job_run(LibraryJob *j)
{
    progress(j, -1.0F, "checking what it is");
    lock();
    Entry *e0 = by_id(j->id);
    if (e0) e0->pub.status = LIB_CHECKING;
    unlock();
    library_detect(j->path, &j->det);
    j->game = j->det.game;
    j->status = j->det.status;
    bool usable = j->det.status == LIB_OK || use_unverified(j->accepted, &j->det);
    if (!usable || j->game < 0) return;
    lock();
    Entry *e = by_id(j->id);
    if (e) apply_detect(e, &j->det), e->pub.status = LIB_IMPORTING, touch(e);
    unlock();
    s32 g = j->game;
    // Already open (the start-up path, or another source of the same game): nothing to import.
    if (gamedata_is_open(g)) {
        j->standby = strcmp(gamedata_open_path(g), j->det.open_path) != 0;
        j->status = LIB_OK;
        // Ultimate's copy in play replaced at its path since it opened (its preparation is another data.arc's, or none): the new one
        // is prepared now, so the next start opens it ready, and the card says what to do. (gamedata_open_game never opens it
        // unprepared, so a copy in play that still needs it is one that changed under the running program.)
        if (!j->standby && g == MGAME_ULTIMATE && ultprep_needed(j->det.open_path)) {
            if (ultprep_run(j->det.open_path, progress, j, j->err, sizeof j->err)) {
                j->status = LIB_ERROR;
                return;
            }
            snprintf(j->err, sizeof j->err, "this data.arc was replaced while the program was running: restart the program to play it");
            j->status = LIB_ERROR;
        }
        return;
    }
    if (g == MGAME_ULTIMATE && ultprep_needed(j->det.open_path)) {
        if (ultprep_run(j->det.open_path, progress, j, j->err, sizeof j->err)) {
            j->status = LIB_ERROR;
            return;
        }
    }
    progress(j, 0.95F, "opening");
    sm_lock(fsession_sm_game(g));
    int r = gamedata_open_game(g, j->det.open_path, j->err, sizeof j->err);
    if (!r) {
        progress(j, 0.97F, "reading its fighters and stages");
        j->part = gamedata_build_part(g, L.m);
        j->opened = true;
    }
    sm_unlock(fsession_sm_game(g));
    if (r) {
        j->status = LIB_ERROR;
        return;
    }
    if (!importreport_check(j->part && (j->part->games & (1u << g)), "the game's content part has it", "its fighters and a default stage load",
                            "%s", j->part ? "no fighter and stage of it load (see the content checks)" : "no content part")) {
        snprintf(j->err, sizeof j->err, "opened, but no fighter and stage of it load");
        j->status = LIB_ERROR;
    } else j->status = LIB_OK;
}

// The import report for a finished job (importreport.h): written when it was refused or failed, accepted although
// unverified, or opened with fighters missing (every import with $SM_IMPORT_REPORT=all). Never for a missing source or
// a folder scan's non-game.
static void job_report(LibraryJob *j, const ImportRecord *r)
{
    j->report[0] = 0;
    s32 mode = importreport_mode();
    const LibDetect *d = &j->det;
    if (!r || mode < 0 || d->status == LIB_MISSING || (j->from_scan && d->game < 0)) return;
    bool usable = d->status == LIB_OK || use_unverified(j->accepted, d);
    s32 nf = 0, na = 0;
    for (s32 i = 0; j->part && i < j->part->nroster; i++)
        if (j->part->roster[i].game == j->game) nf++, na += j->part->roster[i].avail;
    ImportOutcome o = { .game = d->game, .title = d->title, .version = d->version, .format = d->format, .message = d->message,
                        .hint = d->hint, .overridable = d->overridable, .accepted = j->accepted, .nfighters = nf, .navailable = na,
                        .origin = j->from_scan ? "found in a folder the player added" : "added or re-checked by the player" };
    if (j->status == LIB_ERROR) o.kind = IREP_FAILED, o.status = kLibraryStatusNames[LIB_ERROR], o.error = j->err;
    else if (!usable) o.kind = IREP_FAILED, o.status = kLibraryStatusNames[d->status];
    else if (d->status != LIB_OK) o.kind = IREP_ACCEPTED, o.status = kLibraryStatusNames[d->status];
    else if (nf && na < nf) o.kind = IREP_PARTIAL, o.status = kLibraryStatusNames[LIB_OK];
    else if (mode > 0) o.kind = IREP_OK, o.status = kLibraryStatusNames[LIB_OK];
    else return;
    importreport_save(r, &o, false, j->report, sizeof j->report);
}

void library_job_run(LibraryJob *j)
{
    importreport_start(j->path);
    importreport_note("library.job = %s%s", j->accepted ? "an import the player accepted although unverified" : "an import",
                      j->from_scan ? " (found in a folder the player added)" : "");
    job_run(j);
    ImportRecord *r = importreport_end();
    job_report(j, r);
    importreport_free(r);
}

void library_job_done(LibraryJob *j)
{
    lock();
    L.running--;
    Entry *e = by_id(j->id);
    if (e) {
        e->busy = false;
        snprintf(e->pub.report, sizeof e->pub.report, "%s", j->report);
        if (j->det.status != LIB_OK || j->game < 0) apply_detect(e, &j->det);
        if (e->from_scan && j->det.game < 0) {
            e->used = false;   // a folder's non-game
            L.rev++;
        } else {
            if (j->status == LIB_ERROR) {
                e->pub.status = LIB_ERROR;
                snprintf(e->pub.message, sizeof e->pub.message, "%s", j->err);
                e->pub.progress = 1.0F;
                e->pub.step[0] = 0;
            } else if (j->status == LIB_OK || use_unverified(j->accepted, &j->det)) {
                e->pub.status = LIB_OK;
                e->pub.progress = 1.0F;
                e->pub.step[0] = 0;
                if (j->standby) {
                    e->pub.active = false;
                    snprintf(e->pub.hint, sizeof e->pub.hint, "standby: another source of this game is in use (remove it and restart to use this one)");
                }
            }
            if (e->from_scan && j->det.game >= 0) e->from_scan = false;   // a game: kept and saved
            touch(e);
        }
    }
    unlock();
    if (j->part) {
        gamedata_publish_part(j->game, j->part);
        j->part = NULL;
        L.content_changed = true;
    }
    if (j->opened || (j->status == LIB_OK && !j->standby && j->game >= 0)) {
        lock();
        mark_open_locked(j->game);
        unlock();
    }
    free(j);
    save();
}

bool library_pump(void)
{
    if (!L.init) return false;
    // Without a runner: run what's queued here.
    while (!L.submit && L.npending) {
        LibraryJob *j = L.pending[0];
        memmove(L.pending, L.pending + 1, sizeof L.pending[0] * (size_t)--L.npending);
        library_job_run(j);
        library_job_done(j);
    }
    // A missing source that is there again (its drive plugged back in): imported as if dropped again.
    if (now_ms() - L.missing_check_ms >= LIB_MISSING_CHECK_MS) {
        L.missing_check_ms = now_ms();
        lock();
        for (s32 i = 0; i < L.n; i++) {
            Entry *e = &L.e[i];
            struct stat st;
            if (!e->used || e->busy || e->pub.status != LIB_MISSING || stat(e->pub.path, &st) != 0) continue;
            e->pub.status = LIB_CHECKING;
            e->pub.progress = -1.0F;
            touch(e);
            queue(e);
        }
        unlock();
    }
    u32 ids[LIB_MAX];
    s32 n = 0;
    lock();
    for (s32 i = 0; i < L.n; i++)
        if (L.e[i].used && L.e[i].dirty) L.e[i].dirty = false, ids[n++] = L.e[i].pub.id;
    unlock();
    for (s32 i = 0; i < n && L.fn; i++) L.fn(L.fn_user, ids[i]);
    bool c = L.content_changed;
    L.content_changed = false;
    return c;
}

// --- the shell's seam --------------------------------------------------------------------------------

void library_poll(void)
{
    if (library_pump()) L.content_pending = true;
}

void library_request_content_change(void) { L.content_pending = true; }

bool library_take_content_change(void)
{
    bool c = L.content_pending;
    L.content_pending = false;
    return c;
}

bool library_import(const char *path, char *err, size_t errlen)
{
    if (!L.init) {
        snprintf(err, errlen, "the library isn't open");
        return false;
    }
    return library_add(path, err, errlen) != 0;
}

static const char *const kTitles[MGAME_COUNT] = {
    "SUPER SMASH BROS.", "SUPER SMASH BROS. MELEE", "SUPER SMASH BROS. BRAWL", "SUPER SMASH BROS. FOR WII U",
    "SUPER SMASH BROS. ULTIMATE",
};
// The version each game's module targets (DESIGN §1.1): what a placeholder asks for.
static const char *const kWant[MGAME_COUNT] = { "US 1.0", "NTSC 1.02", "NTSC rev 2", "1.1.7", "13.0.2" };

// Whether the open game's published part has it (its fighters and a default stage load: session_content_part_load). Main thread.
static bool part_has(s32 game)
{
    const SessionContent *c = gamedata_part(game);
    return c && (c->games & (1u << game));
}

// An open game its part left out: why (gamedata_left_out_why), in the player's words.
static void left_out_detail(s32 game, LibraryEntry *o)
{
    const char *why = gamedata_left_out_why(game), *hint = gamedata_left_out_hint(game);
    snprintf(o->detail, sizeof o->detail, "%s", why && *why ? why : "opened, but none of its fighters load");
    if (hint && *hint) snprintf(o->hint, sizeof o->hint, "%s", hint);
}

static void to_entry(const Entry *e, LibraryEntry *o)
{
    const LibrarySource *p = &e->pub;
    memset(o, 0, sizeof *o);
    o->game = p->game;
    o->id = p->id;
    o->progress = -1.0F;
    o->overridable = p->overridable && !p->unverified;
    o->nfighters = p->nfighters, o->navailable = p->navailable;
    if (p->game >= 0) snprintf(o->title, sizeof o->title, "%s", kTitles[p->game]);
    else snprintf(o->title, sizeof o->title, "%s", p->title[0] ? p->title : "NOT A SMASH GAME");
    snprintf(o->version, sizeof o->version, "%s", p->version);
    snprintf(o->source, sizeof o->source, "%s", p->path);
    snprintf(o->hint, sizeof o->hint, "%s", p->hint);
    snprintf(o->report, sizeof o->report, "%s", p->report);
    switch (p->status) {
    case LIB_OK:
        o->state = p->active && p->game >= 0 && gamedata_is_open(p->game) ? LIB_READY : LIB_FOUND;
        if (o->state == LIB_READY && !part_has(p->game)) {   // (open, but none of its fighters load: never READY)
            o->state = LIB_FAILED;
            left_out_detail(p->game, o);
            break;
        }
        if (o->state == LIB_READY) {   // (open, but its files can't be read now: sm_gamefile.h)
            char lp[512];
            if (sm_gamefile_is_lost((s32)(p->game + 1), lp, sizeof lp, NULL, 0)) {
                o->state = LIB_FAILED;
                snprintf(o->detail, sizeof o->detail, "its files can't be read now");
                datamiss_card_hint(p->game, lp[0] ? lp : p->path, o->hint, sizeof o->hint);
                break;
            }
        }
        if (o->state == LIB_READY && p->nfighters && p->navailable < p->nfighters)
            snprintf(o->detail, sizeof o->detail, "%d of %d fighters in this copy%s", (int)p->navailable, (int)p->nfighters,
                     p->unverified ? " (an unverified version)" : "");
        else if (o->state == LIB_READY && p->unverified)
            snprintf(o->detail, sizeof o->detail, "an unverified version: it may play differently or fail to load");
        else if (o->state == LIB_FOUND) snprintf(o->detail, sizeof o->detail, "%s", p->active ? "not open in this run" : "standby: another copy is in use");
        break;
    case LIB_CHECKING:
    case LIB_IMPORTING:
        o->state = LIB_BUSY;
        o->progress = p->progress >= 0.0F ? p->progress : 0.0F;
        snprintf(o->detail, sizeof o->detail, "%s", p->step[0] ? p->step : "checking");
        break;
    case LIB_MISSING:
        o->state = LIB_ABSENT;
        snprintf(o->detail, sizeof o->detail, "%s", p->message);
        break;
    case LIB_UNSUPPORTED:
        o->state = p->overridable ? LIB_FOUND : LIB_FAILED;
        snprintf(o->detail, sizeof o->detail, "%s", p->message);
        break;
    default:
        o->state = LIB_FAILED;
        snprintf(o->detail, sizeof o->detail, "%s", p->message);
        break;
    }
}

// How good a source is to show for its game: in play, then busy, then usable, then any.
static s32 rank(const Entry *e)
{
    const LibrarySource *p = &e->pub;
    return p->status == LIB_OK && p->active ? 4 : (p->status == LIB_CHECKING || p->status == LIB_IMPORTING) ? 3 : p->status == LIB_OK ? 2 : 1;
}

s32 library_list(LibraryEntry *out, s32 cap)
{
    s32 n = 0;
    bool shown[LIB_MAX] = { 0 };
    lock();
    for (s32 g = 0; g < MGAME_COUNT && n < cap; g++) {
        s32 best = -1;
        for (s32 i = 0; i < L.n; i++)
            if (L.e[i].used && L.e[i].pub.game == g && (best < 0 || rank(&L.e[i]) > rank(&L.e[best]))) best = i;
        if (best >= 0) {
            to_entry(&L.e[best], &out[n++]);
            shown[best] = true;
            continue;
        }
        LibraryEntry *o = &out[n++];
        memset(o, 0, sizeof *o);
        o->game = g;
        o->state = LIB_ABSENT;
        o->progress = -1.0F;
        snprintf(o->title, sizeof o->title, "%s", kTitles[g]);
        const char *path = gamedata_open_path(g) ? gamedata_open_path(g) : gamedata_path(NULL, g);
        snprintf(o->source, sizeof o->source, "%s", path ? path : "");
        if (gamedata_is_open(g) && part_has(g)) o->state = LIB_READY, snprintf(o->version, sizeof o->version, "%s", kWant[g]);
        else if (gamedata_is_open(g)) o->state = LIB_FAILED, left_out_detail(g, o);
        else snprintf(o->detail, sizeof o->detail, "drop the %s copy here", kWant[g]);
    }
    for (s32 i = 0; i < L.n && n < cap; i++)   // the rest: not a game, standby copies, failed imports
        if (L.e[i].used && !shown[i]) to_entry(&L.e[i], &out[n++]);
    unlock();
    return n;
}

bool library_wait_idle(f64 timeout_ms)
{
    f64 t0 = now_ms();
    for (;;) {
        library_pump();
        if (!L.running && !L.npending) return true;
        if (now_ms() - t0 > timeout_ms) return false;
        if (L.submit) sleep_ms(5);   // the runner's pump (the app's importer) delivers library_job_done
    }
}
