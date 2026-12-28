// importreport.c — see importreport.h.
#include "crashlog.h"
#include "importreport.h"

#include <ctype.h>
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "applog.h"
#include "library.h"
#include "manifest.h"
#include "sm_assets.h"
#include "sm_cache.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif

static char s_dir[1024], s_gpu[128];

void importreport_set_dir(const char *dir) { snprintf(s_dir, sizeof s_dir, "%s", dir ? dir : ""); }
void importreport_set_gpu(const char *gpu) { snprintf(s_gpu, sizeof s_gpu, "%s", gpu ? gpu : ""); }

const char *importreport_dir(void)
{
    static char d[1100];
    if (s_dir[0]) return s_dir;
    snprintf(d, sizeof d, "%s/import_reports", sm_cache_root());
    return d;
}

s32 importreport_mode(void)
{
    const char *e = getenv("SM_IMPORT_REPORT");
    if (!e || !*e) return 0;
    return !strcmp(e, "all") ? 1 : !strcmp(e, "off") || !strcmp(e, "0") ? -1 : 0;
}

ImportRecord *importreport_start(const char *source)
{
    bool outer = !importreport_active();
    ImportRecord *r = importreport_begin(source);
    if (r && outer) r->mark = applog_tell();
    return r;
}

void importreport_cpu(char *out, size_t n)
{
    char name[128] = "";
    long threads = 0;
#if defined(__APPLE__)
    size_t k = sizeof name;
    if (sysctlbyname("machdep.cpu.brand_string", name, &k, NULL, 0) != 0) name[0] = 0;
    int nc = 0;
    k = sizeof nc;
    if (sysctlbyname("hw.logicalcpu", &nc, &k, NULL, 0) == 0) threads = nc;
#elif defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    threads = (long)si.dwNumberOfProcessors;
#else
    threads = sysconf(_SC_NPROCESSORS_ONLN);
    FILE *f = fopen("/proc/cpuinfo", "rb");
    char line[256];
    while (f && !name[0] && fgets(line, sizeof line, f)) {
        const char *c = strchr(line, ':');
        if (c && (!strncmp(line, "model name", 10) || !strncmp(line, "Hardware", 8) || !strncmp(line, "Model", 5))) {
            snprintf(name, sizeof name, "%s", c + 2);
            name[strcspn(name, "\r\n")] = 0;
        }
    }
    if (f) fclose(f);
#endif
#if defined(__x86_64__) || defined(__i386__)
    if (!name[0]) {   // the CPUID brand string
        unsigned r[12], a, b, c, d;
        if (__get_cpuid(0x80000000u, &a, &b, &c, &d) && a >= 0x80000004u) {
            for (unsigned i = 0; i < 3; i++) __get_cpuid(0x80000002u + i, &r[4 * i], &r[4 * i + 1], &r[4 * i + 2], &r[4 * i + 3]);
            memcpy(name, r, 48);
            name[48] = 0;
        }
    }
#endif
    char *s = name;
    while (*s == ' ') s++;
    if (threads > 0) snprintf(out, n, "%s, %ld threads", *s ? s : "unknown", threads);
    else snprintf(out, n, "%s", *s ? s : "unknown");
}

// --- a growing buffer ---------------------------------------------------------------------------------

typedef struct Buf {
    char *s;
    size_t n, cap;
} Buf;

static void bput(Buf *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 8192;
        while (c < b->n + n + 1) c *= 2;
        char *p = realloc(b->s, c);
        if (!p) return;
        b->s = p, b->cap = c;
    }
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = 0;
}

static void bstr(Buf *b, const char *s) { bput(b, s ? s : "", strlen(s ? s : "")); }

static void bf(Buf *b, const char *fmt, ...) IMPORTREPORT_PRINTF(2, 3);
static void bf(Buf *b, const char *fmt, ...)
{
    char t[2048];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (k > 0) bput(b, t, (size_t)k < sizeof t ? (size_t)k : sizeof t - 1);
}

// --- the source ----------------------------------------------------------------------------------------

static bool sep(char c) { return c == '/' || c == '\\'; }

// The last part of a path (a folder's trailing separators ignored).
static void base_name(const char *p, char *out, size_t n)
{
    size_t e = strlen(p);
    while (e > 1 && sep(p[e - 1])) e--;
    size_t s = e;
    while (s > 0 && !sep(p[s - 1])) s--;
    snprintf(out, n, "%.*s", (int)(e - s), p + s);
}

static void parent_dir(const char *p, char *out, size_t n)
{
    snprintf(out, n, "%s", p);
    size_t e = strlen(out);
    while (e > 1 && sep(out[e - 1])) out[--e] = 0;
    while (e > 0 && !sep(out[e - 1])) e--;
    while (e > 1 && sep(out[e - 1])) e--;
    out[e] = 0;
}

static void human(u64 v, char *out, size_t n)
{
    if (v >= (1ull << 30)) snprintf(out, n, "%.2f GB", (double)v / (double)(1ull << 30));
    else if (v >= (1ull << 20)) snprintf(out, n, "%.1f MB", (double)v / (double)(1ull << 20));
    else if (v >= 1024) snprintf(out, n, "%.1f KB", (double)v / 1024.0);
    else snprintf(out, n, "%llu bytes", (unsigned long long)v);
}

static int cmp_name(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

#define LAYOUT_DEPTH 3
#define LAYOUT_PER_DIR 40
#define LAYOUT_LINES 400

// A folder's tree (names and sizes, relative), what detection looked at.
static void layout(Buf *b, const char *dir, s32 depth, s32 *lines)
{
    DIR *d = opendir(dir);
    if (!d) {
        bf(b, "%*s(cannot read this folder)\n", 2 + 2 * depth, "");
        return;
    }
    char **names = NULL;
    s32 n = 0, cap = 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 64;
            char **p = realloc(names, sizeof *names * (size_t)cap);
            if (!p) break;
            names = p;
        }
        names[n++] = strdup(e->d_name);
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof *names, cmp_name);
    for (s32 i = 0; i < n; i++) {
        if (i >= LAYOUT_PER_DIR || *lines >= LAYOUT_LINES) {
            bf(b, "%*s... %d more\n", 2 + 2 * depth, "", (int)(n - i));
            break;
        }
        char p[2200];
        snprintf(p, sizeof p, "%s/%s", dir, names[i]);
        struct stat st;
        bool isdir = stat(p, &st) == 0 && S_ISDIR(st.st_mode);
        (*lines)++;
        if (isdir) {
            bf(b, "%*s%s/\n", 2 + 2 * depth, "", names[i]);
            if (depth + 1 < LAYOUT_DEPTH) layout(b, p, depth + 1, lines);
        } else {
            char h[32];
            human((u64)st.st_size, h, sizeof h);
            bf(b, "%*s%-40s %12llu  (%s)\n", 2 + 2 * depth, "", names[i], (unsigned long long)st.st_size, h);
        }
    }
    for (s32 i = 0; i < n; i++) free(names[i]);
    free(names);
}

// --- what it means ------------------------------------------------------------------------------------

static const char *meaning(const ImportOutcome *o)
{
    switch (o->kind) {
    case IREP_ACCEPTED:
        return "a version the engine hasn't verified, tried anyway (the player accepted it, or Ultimate's, which is always tried): compare its checks with a working copy's "
               "report (SM_IMPORT_REPORT=all) to see what differs before adding it to the known copies";
    case IREP_PARTIAL:
        return "it opened, but some of it is left out (fighters or stages this copy lacks or that failed to read): the log lines "
               "name each one";
    case IREP_CRASHED:
        return "the program crashed while importing this source: the last step and the log lines show where; a bug in our "
               "handling of this copy";
    case IREP_OK: return "a working copy (written because SM_IMPORT_REPORT=all), to compare with a failing one";
    default: break;
    }
    const char *s = o->status ? o->status : "";
    if (!strcmp(s, "needs keys"))
        return "an encrypted package or image: the engine reads only already-extracted files, so this is expected; a bug only if "
               "the game or package type named is wrong";
    if (!strcmp(s, "needs update"))
        return "Smash 4 without the 1.1.7 update (v304): if the player added the update, the title scan missed it (see the "
               "layout and the title checks)";
    if (!strcmp(s, "unsupported version"))
        return "a version, region or container the engine doesn't read: either it needs support (research/import/formats.md "
               "says what each takes) or detection misread it (see the failed check)";
    if (!strcmp(s, "unrecognized"))
        return "no detector recognised it: if it is a Smash game, its format or layout is new to us (see the format probes, "
               "the header bytes and the layout)";
    if (!strcmp(s, "error"))
        return "detection accepted it, but preparing or opening it failed: a bug in our handling or a damaged copy (the error "
               "and the log lines say where)";
    return "see the checks";
}

static const char *kind_word(ImportReportKind k)
{
    static const char *const w[] = { "failed", "unverified, tried anyway", "partly usable", "crashed", "ok" };
    return k <= IREP_OK ? w[k] : "?";
}

// --- the text -----------------------------------------------------------------------------------------

static void stamp(f64 t, const char *fmt, char *out, size_t n)
{
    time_t tt = (time_t)t;
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    strftime(out, n, fmt, &tm);
}

// This attempt's lines of the app log (already scrubbed there): from the record's mark to now, the last 16 KB.
static void log_lines(Buf *b, const ImportRecord *r)
{
    const char *p = applog_path();
    s64 end = applog_tell();
    if (!p || !p[0] || r->mark < 0 || end < 0) {
        bstr(b, "  (no app log in this process)\n");
        return;
    }
    s64 from = r->mark, cap = 16 << 10;
    if (end - from > cap) from = end - cap;
    FILE *f = fopen(p, "rb");
    if (!f || end <= from) {
        if (f) fclose(f);
        bstr(b, "  (none)\n");
        return;
    }
    char *t = malloc((size_t)(end - from) + 1);
    size_t k = t && fseeko(f, (off_t)from, SEEK_SET) == 0 ? fread(t, 1, (size_t)(end - from), f) : 0;
    fclose(f);
    if (!t) return;
    t[k] = 0;
    char *s = t;
    if (from > r->mark) {   // (cut: start at a line)
        char *nl = strchr(s, '\n');
        s = nl ? nl + 1 : s;
        bstr(b, "  (earlier lines cut)\n");
    }
    for (char *line = s; *line;) {
        char *nl = strchr(line, '\n');
        size_t m = nl ? (size_t)(nl - line) : strlen(line);
        bstr(b, "  ");
        bput(b, line, m);
        bstr(b, "\n");
        line += m + (nl ? 1 : 0);
    }
    free(t);
}

static void render_buf(Buf *b, const ImportRecord *r, const ImportOutcome *o)
{
    char t[64], os[96], cpu[160], name[256], sz[32];
    stamp((f64)time(NULL), "%Y-%m-%d %H:%M:%S", t, sizeof t);
    bf(b, "smashengine import report, format %d\n", IMPORTREPORT_FORMAT);
    bf(b, "written      %s\n", t);
    if (o->kind == IREP_OK) bf(b, "outcome      ok\n");
    else bf(b, "outcome      %s: %s\n", kind_word(o->kind), o->status ? o->status : "");
    bf(b, "means        %s\n", meaning(o));

    bstr(b, "\n[app]\n");
    applog_os(os, sizeof os);
    importreport_cpu(cpu, sizeof cpu);
    bf(b, "build        %s\n", applog_build_short());
    bf(b, "git          %s\n", applog_git_rev()[0] ? applog_git_rev() : "unknown");
    bf(b, "os           %s\n", os);
    bf(b, "cpu          %s\n", cpu);
    bf(b, "gpu          %s\n", s_gpu[0] ? s_gpu : "not known (no renderer in this process)");
    bf(b, "detection    %d\n", LIBDETECT_VERSION);
    bf(b, "reports      %s\n", importreport_mode() > 0 ? "every import (SM_IMPORT_REPORT=all)" : "failures only");

    bstr(b, "\n[source]\n");
    base_name(r->source, name, sizeof name);
    struct stat st;
    bool have = stat(r->source, &st) == 0;
    bool isdir = have && S_ISDIR(st.st_mode);
    bf(b, "name         %s\n", name);
    bf(b, "kind         %s\n", !have ? "missing" : isdir ? "folder" : "file");
    if (have && !isdir) {
        human((u64)st.st_size, sz, sizeof sz);
        bf(b, "size         %llu (%s)\n", (unsigned long long)st.st_size, sz);
    }
    if (have) {
        stamp((f64)st.st_mtime, "%Y-%m-%d %H:%M", t, sizeof t);
        bf(b, "modified     %s\n", t);
    }
    bf(b, "origin       %s\n", o->origin ? o->origin : "");
    if (isdir) {
        bf(b, "layout       (relative, %d levels, %d entries a folder at most)\n", LAYOUT_DEPTH, LAYOUT_PER_DIR);
        s32 lines = 0;
        layout(b, r->source, 0, &lines);
    }

    bstr(b, "\n[what detection read]\n");
    if (r->seen.n) bstr(b, r->seen.s);
    else bstr(b, "(nothing recorded)\n");
    if (r->bytes.n) {
        bf(b, "\n[header bytes] (metadata only, at most %d bytes a dump)\n", IMPORTREPORT_MAX_BYTES);
        bstr(b, r->bytes.s);
    }

    bstr(b, "\n[checks] (in order)\n");
    const ImportCheck *ff = importreport_first_failed(r);
    for (u32 i = 0; i < r->nchecks; i++) {
        const ImportCheck *c = &r->checks[i];
        bf(b, "%3u %-4s %s\n", (unsigned)i + 1, c->ok ? "ok" : "FAIL", c->what);
        bf(b, "         expected  %s\n", c->expected);
        bf(b, "         found     %s\n", c->found);
    }
    if (!r->nchecks) bstr(b, "(none recorded)\n");
    if (ff) bf(b, "first failed: %u (%s)\n", (unsigned)(ff - r->checks) + 1, ff->what);
    else if (r->nchecks) bstr(b, "every check passed\n");

    if (r->steps.n) {
        bstr(b, "\n[steps]\n");
        bstr(b, r->steps.s);
    }

    bstr(b, "\n[result] (what the player saw)\n");
    bf(b, "game         %s\n", o->game >= 0 && o->game < MGAME_COUNT ? kManifestGameKeys[o->game] : "unknown");
    bf(b, "status       %s\n", o->status ? o->status : "");
    if (o->title && o->title[0]) bf(b, "title        %s\n", o->title);
    if (o->version && o->version[0]) bf(b, "version      %s\n", o->version);
    if (o->format && o->format[0]) bf(b, "format       %s\n", o->format);
    bf(b, "message      %s\n", o->message ? o->message : "");
    if (o->hint && o->hint[0]) bf(b, "hint         %s\n", o->hint);
    if (o->error && o->error[0]) bf(b, "error        %s\n", o->error);
    bf(b, "overridable  %s%s\n", o->overridable ? "yes" : "no", o->accepted ? " (accepted)" : "");
    if (o->nfighters) bf(b, "fighters     %d of %d in this copy\n", (int)o->navailable, (int)o->nfighters);

    bstr(b, "\n[app log] (this attempt's lines)\n");
    log_lines(b, r);
    bstr(b, "\n(end of report)\n");
}

// --- scrubbing ----------------------------------------------------------------------------------------

static char fold(char c) { return sep(c) ? '/' : (char)tolower((unsigned char)c); }

// Every occurrence of needle (case and separators folded) replaced by tag.
static void replace_all(Buf *b, const char *needle, const char *tag)
{
    size_t k = needle ? strlen(needle) : 0;
    while (k > 1 && sep(needle[k - 1])) k--;
    if (k < 4 || !b->s) return;
    Buf o = { 0 };
    for (size_t i = 0; i < b->n;) {
        bool hit = i + k <= b->n;
        for (size_t j = 0; hit && j < k; j++) hit = fold(b->s[i + j]) == fold(needle[j]);
        if (hit) {
            bstr(&o, tag);
            i += k;
        } else bput(&o, b->s + i, 1), i++;
    }
    free(b->s);
    *b = o;
}

// An absolute path left (one the needles didn't name): only its last part is kept, "<path>/name".
static void strip_paths(Buf *b)
{
    if (!b->s) return;
    Buf o = { 0 };
    for (size_t i = 0; i < b->n;) {
        char c = b->s[i];
        bool start = i == 0 || strchr(" \t\n'\"(=,", b->s[i - 1]);
        bool unix_abs = c == '/' && i + 1 < b->n && isalnum((unsigned char)b->s[i + 1]);
        bool drive = isalpha((unsigned char)c) && i + 2 < b->n && b->s[i + 1] == ':' && sep(b->s[i + 2]);
        if (start && (unix_abs || drive)) {
            size_t e = i, last = i, nsep = 0;
            while (e < b->n && !strchr(" \t\n'\"),;", b->s[e])) {
                if (sep(b->s[e])) last = e, nsep++;
                e++;
            }
            if (nsep >= 2) {
                bstr(&o, "<path>");
                bput(&o, b->s + last, e - last);
                i = e;
                continue;
            }
        }
        bput(&o, &c, 1);
        i++;
    }
    free(b->s);
    *b = o;
}

static void scrub(Buf *b, const char *source)
{
    char par[1100];
    parent_dir(source, par, sizeof par);
    replace_all(b, source, "<source>");
    replace_all(b, par, "<source folder>");
    replace_all(b, sm_cache_root(), "<cache>");
    const char *home = getenv("HOME");
    if (home) replace_all(b, home, "<home>");
#ifdef _WIN32
    const char *up = getenv("USERPROFILE");
    if (up) replace_all(b, up, "<home>");
#endif
    if (b->s) {
        size_t cap = b->n * 2 + 64;
        char *o = malloc(cap);
        if (o) {
            size_t m = applog_scrub(b->s, b->n, o, cap);
            free(b->s);
            b->s = o, b->n = m, b->cap = cap;
        }
    }
    strip_paths(b);
}

char *importreport_render(const ImportRecord *r, const ImportOutcome *o)
{
    Buf b = { 0 };
    render_buf(&b, r, o);
    scrub(&b, r->source);
    return b.s;
}

// --- the file -----------------------------------------------------------------------------------------

static u32 report_key(const ImportRecord *r, const ImportOutcome *o)
{
    const ImportCheck *ff = importreport_first_failed(r);
    u64 h = sm_hash64(r->source, strlen(r->source), 0x49524550ull);
    char k[600];
    snprintf(k, sizeof k, "%d|%s|%d|%s|%s", (int)o->kind, o->status ? o->status : "", (int)o->game, ff ? ff->what : "",
             o->kind == IREP_FAILED ? (o->error && o->error[0] ? o->error : o->message ? o->message : "") : "");
    h = sm_hash64(k, strlen(k), h);
    return (u32)(h ^ (h >> 32));
}

// A report of this key already in the folder: its name into out (true).
static bool find_key(const char *dir, const char *suffix, char *out, size_t n, bool remove_them)
{
    DIR *d = opendir(dir);
    if (!d) return false;
    bool found = false;
    size_t sl = strlen(suffix);
    for (struct dirent *e; (e = readdir(d));) {
        size_t k = strlen(e->d_name);
        if (k <= sl || strcmp(e->d_name + k - sl, suffix)) continue;
        if (!found) snprintf(out, n, "%s", e->d_name);
        found = true;
        if (remove_them) {
            char p[2200];
            snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
            remove(p);
        }
    }
    closedir(d);
    return found;
}

static bool write_text(const char *dir, const char *fname, const char *text, size_t n)
{
    char p[2200], tmp[2300];
    snprintf(p, sizeof p, "%s/%s", dir, fname);
    snprintf(tmp, sizeof tmp, "%s.part", p);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(text, 1, n, f) == n;
    ok &= fclose(f) == 0;
    if (ok) {
        remove(p);
        ok = rename(tmp, p) == 0;
    }
    if (!ok) remove(tmp);
    return ok;
}

static void file_name(const ImportRecord *r, const ImportOutcome *o, char *out, size_t n, char *suffix, size_t sn)
{
    char date[16];
    stamp((f64)time(NULL), "%Y-%m-%d", date, sizeof date);
    snprintf(suffix, sn, "_%08x.txt", (unsigned)report_key(r, o));
    snprintf(out, n, "%s_%s%s", date, o->game >= 0 && o->game < MGAME_COUNT ? kManifestGameKeys[o->game] : "unknown", suffix);
}

bool importreport_save(const ImportRecord *r, const ImportOutcome *o, bool keep_existing, char *name, size_t n)
{
    if (name && n) name[0] = 0;
    if (!r || !o || importreport_mode() < 0) return false;
    const char *dir = importreport_dir();
    char fname[128], suffix[24], have[256];
    file_name(r, o, fname, sizeof fname, suffix, sizeof suffix);
    if (keep_existing && find_key(dir, suffix, have, sizeof have, false)) {
        if (name) snprintf(name, n, "%s", have);
        return true;
    }
    sm_cache_mkdirs(dir);
    find_key(dir, suffix, have, sizeof have, true);   // (the same source's same failure: replaced)
    char *text = importreport_render(r, o);
    bool ok = text && write_text(dir, fname, text, strlen(text));
    free(text);
    if (!ok) {
        fprintf(stderr, "library: couldn't write the import report %s in the cache's import_reports folder\n", fname);
        return false;
    }
    applog_rotate(dir, "20", ".txt", IMPORTREPORT_KEEP);   // (the reports: their names start with the year)
    fprintf(stderr, "library: import report saved: import_reports/%s (%s)\n", fname, kind_word(o->kind));
    if (name) snprintf(name, n, "%s", fname);
    return true;
}

// --- the crash hook -----------------------------------------------------------------------------------

static volatile sig_atomic_t s_in_crash;

#ifndef _WIN32   // (on Windows the import report hooks crashlog instead: on_crash_hooked below)
// The handler that was there before (crashlog.h's: the CRASH block in the run's log) runs after the report; then the
// default action (the system's crash report).
static struct sigaction s_prev[NSIG];
static void chain(int sig, siginfo_t *si, void *uc)
{
    if (sig > 0 && sig < NSIG && (s_prev[sig].sa_flags & SA_SIGINFO) && s_prev[sig].sa_sigaction) {
        sigaction(sig, &s_prev[sig], NULL);
        s_prev[sig].sa_sigaction(sig, si, uc);
    } else if (sig > 0 && sig < NSIG && s_prev[sig].sa_handler != SIG_DFL && s_prev[sig].sa_handler != SIG_IGN && s_prev[sig].sa_handler) {
        sigaction(sig, &s_prev[sig], NULL);
        s_prev[sig].sa_handler(sig);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

static void on_crash(int sig, siginfo_t *si, void *uc)
{
    ImportRecord *r = importreport_current();
    if (r && !s_in_crash) {
        s_in_crash = 1;
        // Best effort: formatting here isn't async-signal-safe, but the program is going down anyway and the
        // report is worth the try.
        char why[64];
        snprintf(why, sizeof why, "the program crashed (signal %d) while importing", sig);
        ImportOutcome o = { .kind = IREP_CRASHED, .game = -1, .status = "crashed", .message = why, .origin = "an import" };
        importreport_step("crashed here (signal %d)", sig);
        char name[128];
        importreport_save(r, &o, false, name, sizeof name);
    }
    chain(sig, si, uc);
}

#endif

#ifdef _WIN32
static void on_crash_hooked(int sig)
{
    ImportRecord *r = importreport_current();
    if (!r || s_in_crash) return;
    s_in_crash = 1;
    char why[64];
    snprintf(why, sizeof why, "the program crashed (signal %d) while importing", sig);
    ImportOutcome o = { .kind = IREP_CRASHED, .game = -1, .status = "crashed", .message = why, .origin = "an import" };
    importreport_step("crashed here (signal %d)", sig);
    char name[128];
    importreport_save(r, &o, false, name, sizeof name);
}
#endif

void importreport_install_crash_hook(void)
{
    static bool done;
    if (done) return;
    done = true;
    static const int kSig[] = {
        SIGSEGV, SIGILL, SIGFPE, SIGABRT,
#ifdef SIGBUS
        SIGBUS,
#endif
    };
#ifdef _WIN32
    // Not signal(): the C runtime's SIGSEGV handler sits ahead of crashlog's exception filter, which then never ran
    // (crashlog.h). crashlog's report calls this one after its CRASH block.
    (void)kSig;
    crashlog_set_hook(on_crash_hooked);
#else
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < sizeof kSig / sizeof kSig[0]; i++) sigaction(kSig[i], &sa, &s_prev[kSig[i]]);
#endif
}
