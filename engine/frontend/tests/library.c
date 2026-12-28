// frontend_library — the game library (library.h): detection by content, version messages, per-fighter
// hiding, content changes at the character select, the content negotiation's transport.
//
//   frontend_library
//
// Checks:
//   1. detection of synthetic headers (every N64 byte order, GameCube/Wii ids and revisions, Dolphin
//      containers and other sector sizes, modified SSB64 ROMs and Melee executables, an extracted Melee folder, Switch
//      packages, archives, Wii U title folders (at v16, with the v304 update, under other names, in an mlc01 tree with
//      other games, an update alone, an encrypted title package), a fake
//      data.arc of unknown versions), with the status and message each should give;
//   2. detection of the real sources in $SM_GAMEDATA_DIR (sm_imagepath.h; skipped when unset; read-only;
//      skipped when absent);
//   3. the library list: import, persistence (paths only), remove, a folder of games;
//   4. per-fighter availability: a fighter a copy lacks has no cell; the intersection of two peers'
//      summaries hides what either lacks; a game only one peer has is left out;
//   5. a content change at the character select: the menus remap by canonical fighter, the change waits
//      for its tick and for the select screen (not in LOADING), and a restore across it resimulates
//      byte-identically;
//   6. the content exchange (cxchg.h) completes on both sides under 50% loss and duplication;
//   7. import reports (importreport.h): a refused source (a wrong-region ROM, an encrypted package stub, a Smash 4
//      update without its base, a data.arc of another fingerprint) writes one report with the checks that refused
//      it, its name but no full path, header bytes within the limit; the same failure again replaces it; a good
//      source writes none, and neither do the real sources that detect as usable (part 2's, read-only).
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "applog.h"
#include "cxchg.h"
#include "fsession.h"
#include "gamedata.h"
#include "importreport.h"
#include "library.h"
#include "sm_cache.h"
#include "sm_imagepath.h"

// The .txt files in a folder (part 7's reports): up to cap names, returns the count. (Before DIR below names the test
// folder and hides dirent's type.)
static s32 list_txt(const char *dir, char (*names)[256], s32 cap)
{
    DIR *d = opendir(dir);
    s32 n = 0;
    for (struct dirent *e; d && (e = readdir(d));)
        if (e->d_name[0] != '.' && strstr(e->d_name, ".txt") && !strstr(e->d_name, ".part")) {
            if (names && n < cap) snprintf(names[n], 256, "%s", e->d_name);
            n++;
        }
    if (d) closedir(d);
    return n;
}

#define DIR "/tmp/smashengine/library/test"
#define REPORTS DIR "/import_reports"

static int s_fail;
#define CHECK(c, ...)                                                                                                            \
    do {                                                                                                                         \
        if (!(c)) {                                                                                                              \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                          \
            printf(__VA_ARGS__);                                                                                                 \
            printf("\n");                                                                                                        \
            s_fail++;                                                                                                            \
        }                                                                                                                        \
    } while (0)

static void write_file(const char *name, const void *b, size_t n, u64 size)
{
    char p[512];
    snprintf(p, sizeof p, DIR "/%s", name);
    FILE *f = fopen(p, "wb");
    fwrite(b, 1, n, f);
    if (size > n) { // (a sparse file where the file system has them)
        fseeko(f, (off_t)(size - 1), SEEK_SET);
        fputc(0, f);
    }
    fclose(f);
}

static void mk(const char *rel)
{
    char p[512];
    snprintf(p, sizeof p, DIR "/%s", rel);
    sm_cache_mkdirs(p);
}

static void meta(const char *rel, const char *id, u32 ver)
{
    char d[512], x[512];
    snprintf(d, sizeof d, "%s/meta", rel);
    mk(d);
    snprintf(x, sizeof x, "<?xml version=\"1.0\"?><menu><title_id type=\"hexBinary\" length=\"8\">%s</title_id>"
                          "<title_version type=\"unsignedInt\" length=\"4\">%u</title_version></menu>", id, (unsigned)ver);
    snprintf(d, sizeof d, "%s/meta/meta.xml", rel);
    write_file(d, x, strlen(x), 0);
}

// A title's code/app.xml (the version in hex, as the real ones write it).
static void app(const char *rel, const char *id, u32 ver)
{
    char d[512], x[512];
    snprintf(d, sizeof d, "%s/code", rel);
    mk(d);
    snprintf(x, sizeof x, "<?xml version=\"1.0\"?><app><title_id type=\"hexBinary\" length=\"8\">%s</title_id>"
                          "<title_version type=\"hexBinary\" length=\"2\">%04X</title_version></app>", id, (unsigned)ver);
    snprintf(d, sizeof d, "%s/code/app.xml", rel);
    write_file(d, x, strlen(x), 0);
}

static LibDetect det(const char *rel)
{
    char p[512];
    snprintf(p, sizeof p, DIR "/%s", rel);
    LibDetect d;
    library_detect(p, &d);
    return d;
}

static void expect(const char *rel, s32 game, LibraryStatus st, const char *msg_part)
{
    LibDetect d = det(rel);
    CHECK(d.game == game && d.status == st && (!msg_part || strstr(d.message, msg_part) || strstr(d.hint, msg_part)),
          "%s: game %d status %s message '%s' hint '%s' (want game %d, %s, '%s')", rel, (int)d.game, kLibraryStatusNames[d.status],
          d.message, d.hint, (int)game, kLibraryStatusNames[st], msg_part ? msg_part : "");
}

// --- 1. synthetic headers ------------------------------------------------------------------------------

static void n64(u8 *h, const char *code, u8 ver)
{
    memset(h, 0, 0x40);
    h[0] = 0x80, h[1] = 0x37, h[2] = 0x12, h[3] = 0x40;
    memcpy(h + 0x20, "SMASH BROTHERS", 14);
    memcpy(h + 0x3B, code, 4);
    h[0x3F] = ver;
    if (!memcmp(code, "NALE", 4)) {   // the US 1.0 ROM's header CRCs (claim ssb64.rom.us-crc)
        static const u8 crc[8] = { 0x91, 0x6B, 0x8B, 0x5B, 0x78, 0x0B, 0x85, 0xA4 };
        memcpy(h + 0x10, crc, 8);
    }
}

static void synthetic(void)
{
    u8 h[0x40], s[0x40];
    n64(h, "NALE", 0);
    write_file("us.z64", h, 0x40, 16u << 20);
    for (int i = 0; i < 0x40; i += 2) s[i] = h[i + 1], s[i + 1] = h[i];
    write_file("us.v64", s, 0x40, 16u << 20);
    for (int i = 0; i < 0x40; i += 4) s[i] = h[i + 3], s[i + 1] = h[i + 2], s[i + 2] = h[i + 1], s[i + 3] = h[i];
    write_file("us.bin", s, 0x40, 16u << 20);   // an n64 byte order under another extension
    n64(h, "NALJ", 0);
    write_file("jp.z64", h, 0x40, 16u << 20);
    n64(h, "NALE", 0);
    write_file("remix.z64", h, 0x40, 64u << 20);
    n64(h, "NSME", 0);
    write_file("mario64.z64", h, 0x40, 8u << 20);
    n64(h, "NALE", 0);
    h[0x10] ^= 1;   // a hack of the US ROM's size whose header CRCs differ
    write_file("hack.z64", h, 0x40, 16u << 20);
    expect("us.z64", MGAME_SSB64, LIB_OK, "US 1.0");
    expect("us.v64", MGAME_SSB64, LIB_OK, "v64");
    expect("us.bin", MGAME_SSB64, LIB_OK, "n64");
    expect("jp.z64", MGAME_SSB64, LIB_UNSUPPORTED, "Japan");
    expect("remix.z64", MGAME_SSB64, LIB_UNSUPPORTED, "modified");
    expect("mario64.z64", -1, LIB_UNRECOGNIZED, NULL);
    expect("hack.z64", MGAME_SSB64, LIB_UNSUPPORTED, "modified");
    CHECK(det("hack.z64").overridable, "a same-size SSB64 hack is overridable");
    CHECK(!det("remix.z64").overridable, "a resized SSB64 ROM isn't overridable");

    u8 d[0x440];
    memset(d, 0, sizeof d);
    memcpy(d, "GALE01", 6);
    d[7] = 2;
    d[0x1C] = 0xC2, d[0x1D] = 0x33, d[0x1E] = 0x9F, d[0x1F] = 0x3D;
    write_file("melee102.iso", d, sizeof d, 0);
    d[7] = 1;
    write_file("melee101.iso", d, sizeof d, 0);
    memcpy(d, "GALP01", 6);
    d[7] = 0;
    write_file("meleepal.iso", d, sizeof d, 0);
    // (no 1.02 main.dol in a synthetic header: it reads as a modified 1.02; the real disc is checked in part 2)
    expect("melee102.iso", MGAME_MELEE, LIB_UNSUPPORTED, "modified executable");
    CHECK(det("melee102.iso").overridable, "Melee 1.02 with another main.dol is overridable");
    expect("melee101.iso", MGAME_MELEE, LIB_UNSUPPORTED, "1.02");
    CHECK(det("melee101.iso").overridable, "Melee 1.01 is overridable");
    expect("meleepal.iso", MGAME_MELEE, LIB_UNSUPPORTED, "PAL");
    CHECK(!det("meleepal.iso").overridable, "Melee PAL isn't overridable");

    memset(d, 0, sizeof d);
    memcpy(d, "RSBE01", 6);
    d[7] = 0;
    d[0x18] = 0x5D, d[0x19] = 0x1C, d[0x1A] = 0x9E, d[0x1B] = 0xA3;
    write_file("brawl_rev0.iso", d, sizeof d, 0);
    expect("brawl_rev0.iso", MGAME_BRAWL, LIB_UNSUPPORTED, "extracted game folder");
    u8 w[0x58 + 0x20];
    memset(w, 0, sizeof w);
    memcpy(w, "RVZ\x01", 4);
    memcpy(w + 0x58, d, 0x20);
    w[0x58 + 7] = 2;
    write_file("brawl.rvz", w, sizeof w, 0);
    expect("brawl.rvz", MGAME_BRAWL, LIB_UNSUPPORTED, "extracted game folder");
    u8 wb[0x220];
    memset(wb, 0, sizeof wb);
    memcpy(wb, "WBFS", 4);
    memcpy(wb + 0x200, d, 0x20);
    write_file("brawl.wbfs", wb, sizeof wb, 0);
    expect("brawl.wbfs", MGAME_BRAWL, LIB_UNSUPPORTED, "extracted game folder");
    static u8 wb4[0x1020];   // a WBFS of 4 KB sectors: the disc header opens the second sector
    memcpy(wb4, "WBFS", 4);
    wb4[8] = 12;
    memcpy(wb4 + 0x1000, d, 0x20);
    write_file("brawl4k.wbfs", wb4, sizeof wb4, 0);
    expect("brawl4k.wbfs", MGAME_BRAWL, LIB_UNSUPPORTED, "extracted game folder");
    // Hints say what the engine reads, never how a disc is extracted.
    CHECK(!strstr(det("brawl.wbfs").hint, "emulator"), "Brawl's hint: %s", det("brawl.wbfs").hint);
    // An extracted game folder (sys/boot.bin + files/), at the top or under DATA/.
    u8 bb[8] = { 'R', 'S', 'B', 'E', '0', '1', 0, 2 };
    mk("bx2/sys"), mk("bx2/files");
    write_file("bx2/sys/boot.bin", bb, sizeof bb, 0);
    expect("bx2", MGAME_BRAWL, LIB_OK, "revision 2");
    mk("bx0/DATA"), mk("bx0/DATA/sys"), mk("bx0/DATA/files");
    bb[7] = 0;
    write_file("bx0/DATA/sys/boot.bin", bb, sizeof bb, 0);
    expect("bx0", MGAME_BRAWL, LIB_UNSUPPORTED, "revision 2");
    CHECK(det("bx0").overridable, "Brawl rev 0 folder is overridable");
    // Melee as an extracted folder: named, the disc image asked for.
    u8 mb[8] = { 'G', 'A', 'L', 'E', '0', '1', 0, 2 };
    mk("mx/sys"), mk("mx/files");
    write_file("mx/sys/boot.bin", mb, sizeof mb, 0);
    expect("mx", MGAME_MELEE, LIB_UNSUPPORTED, "disc image");
    u8 g[0x20] = { 0x01, 0xC0, 0x0B, 0xB1 };
    write_file("x.gcz", g, sizeof g, 0);
    expect("x.gcz", -1, LIB_UNSUPPORTED, "GCZ");

    u8 nsp[16] = { 'P', 'F', 'S', '0' };
    write_file("u.nsp", nsp, sizeof nsp, 0);
    expect("u.nsp", -1, LIB_NEEDS_KEYS, "romfs");
    CHECK(!strstr(det("u.nsp").hint, "keys") && !strstr(det("u.nsp").hint, "e.g."), "the NSP hint names no keys or tools: %s",
          det("u.nsp").hint);
    u8 xci[0x110];
    memset(xci, 0, sizeof xci);
    memcpy(xci + 0x100, "HEAD", 4);
    write_file("u.xci", xci, sizeof xci, 0);
    expect("u.xci", -1, LIB_NEEDS_KEYS, NULL);
    u8 zip[8] = { 'P', 'K', 3, 4 };
    write_file("p.zip", zip, sizeof zip, 0);
    expect("p.zip", -1, LIB_UNRECOGNIZED, "extract");
    write_file("junk.bin", "hello", 5, 0);
    expect("junk.bin", -1, LIB_UNRECOGNIZED, NULL);
    expect("does_not_exist.iso", -1, LIB_MISSING, NULL);

    // Wii U title folders: the base game alone (v16) needs the update; with the v304 update it is 1.1.7.
    meta("wiiu16/0005000010144f00_v16", "0005000010144F00", 16);
    expect("wiiu16", MGAME_SM4SH, LIB_NEEDS_UPDATE, "1.1.7 (v304)");
    meta("wiiu117/0005000010144f00_v16", "0005000010144F00", 16);
    meta("wiiu117/0005000e10144f00_v304", "0005000E10144F00", 304);
    expect("wiiu117", MGAME_SM4SH, LIB_OK, "1.1.7");
    meta("wiiu_old/usr/title/00050000/10144f00", "0005000010144F00", 16);
    meta("wiiu_old/usr/title/0005000e/10144f00", "0005000E10144F00", 208);
    expect("wiiu_old", MGAME_SM4SH, LIB_NEEDS_UPDATE, "older update");
    meta("wiiu_eu/0005000010145000_v16", "0005000010145000", 16);
    meta("wiiu_eu/0005000e10145000_v304", "0005000E10145000", 304);
    expect("wiiu_eu", MGAME_SM4SH, LIB_UNSUPPORTED, "Europe");
    // Title folders under other names (found by their meta/meta.xml), and versions without a checked name shown as numbers.
    meta("wiiu_names/Smash Game", "0005000010144F00", 16);
    meta("wiiu_names/Smash Update", "0005000E10144F00", 304);
    expect("wiiu_names", MGAME_SM4SH, LIB_OK, "1.1.7");
    // An update whose meta/meta.xml carries the base game's id (as the 1.1.7 update's does): its code/app.xml names it.
    meta("wiiu_appxml/base", "0005000010144F00", 16);
    app("wiiu_appxml/base", "0005000010144F00", 16);
    meta("wiiu_appxml/update", "0005000010144F00", 304);
    app("wiiu_appxml/update", "0005000E10144F00", 304);
    expect("wiiu_appxml", MGAME_SM4SH, LIB_OK, "1.1.7");
    // ... but not a folder that holds other things too (a folder of games: the library searches it, part 3).
    meta("wiiu_mixed/Smash Game", "0005000010144F00", 16);
    write_file("wiiu_mixed/notes.txt", "x", 1, 0);
    expect("wiiu_mixed", -1, LIB_UNRECOGNIZED, NULL);
    meta("wiiu_288/0005000010144f00_v16", "0005000010144F00", 16);
    meta("wiiu_288/0005000e10144f00_v288", "0005000E10144F00", 288);
    expect("wiiu_288", MGAME_SM4SH, LIB_NEEDS_UPDATE, "older update");
    CHECK(!strcmp(det("wiiu_288").version, "US v288"), "v288's version: '%s'", det("wiiu_288").version);
    // An mlc01 tree with another game's base title before Smash 4's: Smash 4 is the one opened.
    meta("wiiu_mlc/mlc01/usr/title/00050000/10100000", "0005000010100000", 0);   // (another game; any order)
    meta("wiiu_mlc/mlc01/usr/title/00050000/10144f00", "0005000010144F00", 16);
    meta("wiiu_mlc/mlc01/usr/title/0005000e/10144f00", "0005000E10144F00", 304);
    meta("wiiu_mlc/mlc01/usr/title/0005000e/10100000", "0005000E10100000", 32);
    expect("wiiu_mlc", MGAME_SM4SH, LIB_OK, "1.1.7");
    // The mlc01 tree's usr/title folder itself.
    meta("wiiu_ut/00050000/10144f00", "0005000010144F00", 16);
    meta("wiiu_ut/0005000e/10144f00", "0005000E10144F00", 304);
    expect("wiiu_ut", MGAME_SM4SH, LIB_OK, "1.1.7");
    // The update alone: Smash 4's, without its base game.
    meta("wiiu_upd/0005000e10144f00_v304", "0005000E10144F00", 304);
    expect("wiiu_upd", MGAME_SM4SH, LIB_UNSUPPORTED, "without its base game");
    // An installable title package (title.tmd + encrypted .app files): named, needs keys, with the title it is.
    u8 tmd[0x200];
    memset(tmd, 0, sizeof tmd);
    tmd[0] = 0x00, tmd[1] = 0x01, tmd[2] = 0x00, tmd[3] = 0x04;
    static const u8 tid[8] = { 0x00, 0x05, 0x00, 0x00, 0x10, 0x14, 0x4F, 0x00 };
    memcpy(tmd + 0x18C, tid, 8);
    tmd[0x1DC] = 0, tmd[0x1DD] = 16;
    mk("wiiu_pkg");
    write_file("wiiu_pkg/title.tmd", tmd, sizeof tmd, 0);
    write_file("wiiu_pkg/00000000.app", "x", 1, 0);
    expect("wiiu_pkg", MGAME_SM4SH, LIB_NEEDS_KEYS, "encrypted");
    CHECK(!strcmp(det("wiiu_pkg").version, "v16"), "the package's version: '%s'", det("wiiu_pkg").version);

    // Ultimate: a data.arc (by its magic) whose fingerprint isn't a known one.
    u8 arc[64] = { 0x10, 0x32, 0x54, 0x76, 0x98, 0xEF, 0xCD, 0xAB };
    mk("romfs");
    write_file("romfs/data.arc", arc, sizeof arc, 1u << 20);
    expect("romfs", MGAME_ULTIMATE, LIB_UNSUPPORTED, "13.0.2");
    CHECK(det("romfs").overridable, "an unknown data.arc is overridable");
}

// --- 2. the real sources -------------------------------------------------------------------------------

static void real_sources(void)
{
    struct stat st;
    const char *src = SM_IMAGE_DIR();
    if (stat(src, &st) != 0) {
        printf("SKIP: no %s (real-source detection)\n", src);
        return;
    }
    static const struct { const char *rel; s32 game; LibraryStatus st; const char *ver; } k[] = {
        { "smash_64.z64", MGAME_SSB64, LIB_OK, "US 1.0" },
        { "melee_usa.iso", MGAME_MELEE, LIB_OK, "NTSC 1.02" },
        { "../smashengine_cache/brawl_extract", MGAME_BRAWL, LIB_OK, "NTSC-U rev 2" },
        { "smash_wiiu_dlc.wua", MGAME_SM4SH, LIB_OK, "US 1.1.7 (v304)" },
        { "smash_wiiu.wux", MGAME_SM4SH, LIB_UNSUPPORTED, "" },
        { "brawl_rev2.iso", MGAME_BRAWL, LIB_UNSUPPORTED, "NTSC-U rev 2" },
        { "ultimate_work/romfs_patched", MGAME_ULTIMATE, LIB_OK, "13.0.2" },
        { "ultimate_13.0.2.nsp", -1, LIB_NEEDS_KEYS, "" },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; i++) {
        char p[512];
        snprintf(p, sizeof p, "%s/%s", src, k[i].rel);
        if (stat(p, &st) != 0) {
            printf("SKIP: %s absent\n", p);
            continue;
        }
        LibDetect d, d2;
        library_detect(p, &d);
        CHECK(d.game == k[i].game && d.status == k[i].st && !strcmp(d.version, k[i].ver), "%s: game %d %s '%s' (%s)", k[i].rel,
              (int)d.game, kLibraryStatusNames[d.status], d.version, d.message);
        // With an import report's record open (part 7) the answer is the same.
        importreport_start(p);
        library_detect(p, &d2);
        importreport_free(importreport_end());
        CHECK(d2.game == d.game && d2.status == d.status && !strcmp(d2.version, d.version) && !strcmp(d2.message, d.message),
              "%s: the same with a record open (%s / %s)", k[i].rel, d.message, d2.message);
        printf("  %-32s %-9s %-20s %s\n", k[i].rel, d.game >= 0 ? kManifestGameKeys[d.game] : "-", kLibraryStatusNames[d.status], d.version);
    }
}

// --- 3. the list ---------------------------------------------------------------------------------------

static void list(void)
{
    const char *lp = DIR "/library.txt";
    remove(lp);
    library_init(lp, NULL);
    char err[256];
    u32 a = library_add(DIR "/jp.z64", err, sizeof err);   // (a header only: never opened, being unsupported)
    u32 b = library_add(DIR "/wiiu16", err, sizeof err);
    u32 c = library_add(DIR "/junk.bin", err, sizeof err);
    CHECK(a && b && c, "imports got ids");
    CHECK(library_add(DIR "/jp.z64", err, sizeof err) == a, "a path already there keeps its entry");
    library_wait_idle(10e3);
    LibrarySource e;
    CHECK(library_source_find(b, &e) && e.status == LIB_NEEDS_UPDATE && e.game == MGAME_SM4SH, "wiiu16: %s", kLibraryStatusNames[e.status]);
    CHECK(library_source_find(c, &e) && e.status == LIB_UNRECOGNIZED, "junk: %s", kLibraryStatusNames[e.status]);
    CHECK(library_source_find(a, &e) && e.game == MGAME_SSB64 && e.status == LIB_UNSUPPORTED && e.hint[0], "jp.z64: %s %s",
          kLibraryStatusNames[e.status], e.message);
    CHECK(library_remove(c), "remove");
    CHECK(library_count() == 2, "two entries left (%d)", (int)library_count());
    library_shutdown();
    // Persistence: paths only, detected again.
    library_init(lp, NULL);
    CHECK(library_count() == 2, "the list reloads (%d)", (int)library_count());
    CHECK(library_source_at(1, &e) && e.status == LIB_NEEDS_UPDATE && strstr(e.path, "wiiu16"), "reloaded entry detected again");
    library_shutdown();
    // A folder that isn't a game: its games are found one level down, its non-games dropped.
    remove(lp);
    mk("folder");
    u8 h[0x40];
    n64(h, "NALJ", 0);
    write_file("folder/a.z64", h, 0x40, 16u << 20);
    write_file("folder/readme.txt", "x", 1, 2u << 20);
    library_init(lp, NULL);
    u32 f = library_add(DIR "/folder", err, sizeof err);
    library_wait_idle(10e3);
    CHECK(f && library_count() == 1 && library_source_at(0, &e) && e.game == MGAME_SSB64 && e.status == LIB_UNSUPPORTED,
          "folder scan: %d entries", (int)library_count());
    library_shutdown();
}

// --- 7. import reports ----------------------------------------------------------------------------------

static s32 count_reports(char (*names)[256], s32 cap) { return list_txt(REPORTS, names, cap); }

static void clear_reports(void)
{
    char names[64][256];
    s32 n = count_reports(names, 64);
    for (s32 i = 0; i < n && i < 64; i++) {
        char p[600];
        snprintf(p, sizeof p, REPORTS "/%s", names[i]);
        remove(p);
    }
}

static char *slurp(const char *name)
{
    char p[600];
    snprintf(p, sizeof p, REPORTS "/%s", name);
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    size_t k = fread(b, 1, (size_t)n, f);
    b[k] = 0;
    fclose(f);
    return b;
}

// A report's common promises: its sections, no full path (the test folder, the home folder), and no dump longer
// than the header limit.
static void check_report(const char *name, const char *rel, const char *const *want, s32 nwant)
{
    char *t = slurp(name);
    CHECK(t, "%s: report %s readable", rel, name);
    if (!t) return;
    static const char *const kSections[] = { "smashengine import report, format", "[app]", "build ", "git ", "os ", "cpu ", "gpu ",
                                             "detection ", "[source]", "[what detection read]", "[checks]", "[result]", "[app log]",
                                             "means " };
    for (size_t i = 0; i < sizeof kSections / sizeof kSections[0]; i++) CHECK(strstr(t, kSections[i]), "%s: has '%s'", rel, kSections[i]);
    const char *base = strrchr(rel, '/') ? strrchr(rel, '/') + 1 : rel;
    char nm[300];
    snprintf(nm, sizeof nm, "name         %s\n", base);
    CHECK(strstr(t, nm), "%s: the source's name (%s)", rel, base);
    CHECK(!strstr(t, DIR) && !strstr(t, "/tmp/"), "%s: no full path", rel);
    const char *home = getenv("HOME");
    CHECK(!home || strlen(home) < 4 || !strstr(t, home), "%s: no home folder", rel);
    for (s32 i = 0; i < nwant; i++) CHECK(strstr(t, want[i]), "%s: has '%s'", rel, want[i]);
    CHECK(strstr(t, "FAIL"), "%s: a failed check", rel);
    // header bytes: each dump's announced size and its hex lines within IMPORTREPORT_MAX_BYTES
    for (const char *p = strstr(t, " bytes at 0x"); p; p = strstr(p + 1, " bytes at 0x")) {
        const char *q = p;
        while (q > t && q[-1] != ' ') q--;
        u32 nb = (u32)strtoul(q, NULL, 10);
        CHECK(nb <= IMPORTREPORT_MAX_BYTES, "%s: a dump of %u bytes", rel, (unsigned)nb);
        s32 lines = 0;
        for (const char *l = strchr(p, '\n'); l && l[1] == ' ' && l[2] == ' ' && l[3] != ' '; l = strchr(l + 1, '\n')) lines++;
        CHECK(lines * 16 <= IMPORTREPORT_MAX_BYTES + 15, "%s: a dump of %d lines", rel, (int)lines);
    }
    free(t);
}

static void reports(void)
{
    importreport_set_dir(REPORTS);
    sm_cache_mkdirs(REPORTS);
    clear_reports();
    const char *lp = DIR "/library_reports.txt";
    remove(lp);
    // Good sources at start write nothing (the start-up path's detection).
    FILE *f = fopen(lp, "wb");
    fprintf(f, "source\t%s\nsource\t%s\n", DIR "/us.z64", DIR "/bx2");
    fclose(f);
    library_init(lp, NULL);
    CHECK(count_reports(NULL, 0) == 0, "good sources at start: %d reports", (int)count_reports(NULL, 0));
    library_shutdown();
    remove(lp);

    // Refused sources: one report each, with the check that refused it.
    library_init(lp, NULL);
    static const struct { const char *rel, *key; const char *want[4]; } k[] = {
        { "jp.z64", "_ssb64_", { "FAIL region", "found     J (Japan)", "n64.game_code = NALJ", "ROM header" } },
        { "u.nsp", "_unknown_", { "a Switch package (NSP / NSZ", "needs keys", "pfs0.files", NULL } },
        { "wiiu_upd", "_sm4sh_", { "without its base game", "wiiu.title", "0005000e10144f00_v304/", NULL } },
        { "romfs", "_ultimate_", { "FAIL data.arc fingerprint", "ult.data_arc.fingerprint", "data.arc header", "layout" } },
    };
    char err[256];
    u32 ids[4];
    for (int i = 0; i < 4; i++) {
        char p[512];
        snprintf(p, sizeof p, DIR "/%s", k[i].rel);
        ids[i] = library_add(p, err, sizeof err);
    }
    library_wait_idle(10e3);
    char names[64][256];
    s32 n = count_reports(names, 64);
    CHECK(n == 4, "4 refused sources: %d reports", (int)n);
    for (int i = 0; i < 4; i++) {
        LibrarySource e;
        CHECK(library_source_find(ids[i], &e) && e.report[0] && strstr(e.report, k[i].key), "%s: report '%s'", k[i].rel, e.report);
        s32 nw = 0;
        while (nw < 4 && k[i].want[nw]) nw++;
        if (e.report[0]) check_report(e.report, k[i].rel, k[i].want, nw);
    }
    LibraryEntry le[LIBRARY_MAX];
    s32 nl = library_list(le, LIBRARY_MAX), with = 0;
    for (s32 i = 0; i < nl; i++) with += le[i].report[0] != 0;
    CHECK(with >= 3, "the list's entries name their reports (%d)", (int)with);
    // The same failure again replaces its report (re-checking a source that isn't usable).
    for (int i = 0; i < 4; i++) {
        snprintf(err, sizeof err, DIR "/%s", k[i].rel);
        library_add(err, err, sizeof err);
    }
    library_wait_idle(10e3);
    CHECK(count_reports(NULL, 0) == 4, "the same failures again: %d reports", (int)count_reports(NULL, 0));
    library_shutdown();
    // At the next start the saved list's refused sources keep the reports they have (none rewritten); the unknown Ultimate
    // data.arc, which is tried although unverified, adds its "tried" report.
    library_init(lp, NULL);
    CHECK(count_reports(NULL, 0) == 5, "the next start: %d reports", (int)count_reports(NULL, 0));
    LibrarySource e0;
    CHECK(library_source_at(0, &e0) && e0.report[0], "a saved refused source names its report at start");
    library_shutdown();
    // A source detection accepts whose opener then fails (synthetic Smash 4 title folders: meta.xml only, so sm4sh_open
    // finds none of the game's files) writes an error report with the opener's check.
    clear_reports();
    library_init(lp, NULL);
    u32 w = library_add(DIR "/wiiu117", err, sizeof err);
    library_wait_idle(30e3);
    LibrarySource ew;
    CHECK(library_source_find(w, &ew) && ew.status == LIB_ERROR && ew.report[0], "wiiu117 (synthetic): %s, report '%s'",
          kLibraryStatusNames[ew.status], ew.report);
    if (ew.report[0]) {
        char *t = slurp(ew.report);
        CHECK(t && strstr(t, "FAIL the game opens (sm4sh_open)") && strstr(t, "outcome      failed: error") && strstr(t, "[steps]") &&
                  !strstr(t, DIR),
              "wiiu117's error report:\n%s", t ? t : "");
        free(t);
    }
    // A data.arc of an unknown Ultimate version is tried, not left waiting for an accept the player has no way to give
    // (synthetic: its preparation or opening fails, so it ends as an error, never as an unverified copy left unused).
    u32 uu = library_add(DIR "/romfs", err, sizeof err);
    library_wait_idle(60e3);
    LibrarySource eu;
    CHECK(library_source_find(uu, &eu) && eu.status == LIB_ERROR, "an unknown Ultimate data.arc (synthetic) is tried: %s, '%s'",
          kLibraryStatusNames[eu.status], eu.message);
    library_shutdown();
    remove(lp);
    // The report's app-log section holds this attempt's lines only (those written after the record began).
    {
        char ld[512];
        snprintf(ld, sizeof ld, DIR "/logs");
        if (applog_open(ld, 0, NULL)) {
            applog_printf("a line from before the attempt\n");
            importreport_start(DIR "/jp.z64");
            applog_printf("a line of this attempt\n");
            LibDetect d;
            library_detect(DIR "/jp.z64", &d);
            ImportRecord *r = importreport_end();
            ImportOutcome o = { .kind = IREP_FAILED, .game = d.game, .status = kLibraryStatusNames[d.status], .message = d.message };
            char *t = importreport_render(r, &o);
            CHECK(t && strstr(t, "a line of this attempt") && !strstr(t, "a line from before"), "the app log's lines:\n%s", t ? t : "");
            free(t);
            importreport_free(r);
            applog_close();
        }
    }
#ifndef _WIN32
    // A crash while a record is open writes its report (the crash hook), then the process dies as it would have.
    clear_reports();
    pid_t pid = fork();
    if (pid == 0) {
        importreport_install_crash_hook();
        importreport_start(DIR "/jp.z64");
        importreport_check(true, "a check before the crash", "x", "x");
        importreport_step("the step that crashes");
        raise(SIGSEGV);
        _exit(0);
    }
    int ws = 0;
    waitpid(pid, &ws, 0);
    char cn[4][256];
    s32 nc = count_reports(cn, 4);
    CHECK(WIFSIGNALED(ws) && WTERMSIG(ws) == SIGSEGV, "the crashing child died of its signal (%d)", ws);
    CHECK(nc == 1 && strstr(cn[0], "_unknown_"), "a crash during an import: %d reports", (int)nc);
    if (nc == 1) {
        char *t = slurp(cn[0]);
        CHECK(t && strstr(t, "outcome      crashed") && strstr(t, "the step that crashes") && strstr(t, "name         jp.z64"), "the crash report:\n%s",
              t ? t : "");
        free(t);
    }
#endif
    // A missing source writes none; SM_IMPORT_REPORT=off writes none.
    clear_reports();
    remove(lp);
    library_init(lp, NULL);
    library_add(DIR "/does_not_exist.iso", err, sizeof err);
    setenv("SM_IMPORT_REPORT", "off", 1);
    library_add(DIR "/jp.z64", err, sizeof err);
    library_wait_idle(10e3);
    unsetenv("SM_IMPORT_REPORT");
    CHECK(count_reports(NULL, 0) == 0, "a missing source, and reports off: %d reports", (int)count_reports(NULL, 0));
    library_shutdown();
    remove(lp);

    // The real sources (part 2's, read-only): those usable as they are write no report at start.
    struct stat st;
    const char *src = SM_IMAGE_DIR();
    if (stat(src, &st) == 0) {
        static const char *const kGood[] = { "smash_64.z64", "melee_usa.iso", "../smashengine_cache/brawl_extract", "smash_wiiu_dlc.wua",
                                             "ultimate_work/romfs_patched" };
        f = fopen(lp, "wb");
        s32 have = 0;
        for (size_t i = 0; i < sizeof kGood / sizeof kGood[0]; i++) {
            char p[600];
            snprintf(p, sizeof p, "%s/%s", src, kGood[i]);
            if (stat(p, &st) == 0) fprintf(f, "source\t%s\n", p), have++;
        }
        fclose(f);
        library_init(lp, NULL);
        CHECK(count_reports(NULL, 0) == 0, "%d real usable sources at start: %d reports", (int)have, (int)count_reports(NULL, 0));
        for (s32 i = 0; i < library_count(); i++) {
            LibrarySource e;
            if (library_source_at(i, &e)) CHECK(e.status == LIB_OK && !e.report[0], "real %s: %s, report '%s'", e.title, kLibraryStatusNames[e.status], e.report);
        }
        library_shutdown();
        remove(lp);
    }
    clear_reports();
}

// --- 4. availability and intersection ------------------------------------------------------------------

static void part(SessionContent *p, s32 game, s32 n, const bool *avail, s32 nstages)
{
    memset(p, 0, sizeof *p);
    for (s32 g = 0; g < MGAME_COUNT; g++) p->default_stage[g] = -1;
    for (s32 k = 0; k < n; k++) {
        SessionFighter *f = &p->roster[p->nroster++];
        f->game = game, f->kind = k, f->fighter = -1, f->ok = true, f->avail = avail ? avail[k] : true;
    }
    for (s32 i = 0; i < nstages; i++) p->stages[p->nstages].game = game, p->stages[p->nstages].gkind = i, p->stages[p->nstages++].ok = true;
    p->default_stage[game] = 0;
    p->games = 1u << game;
    p->default_game = game;
}

static SessionContent s_parts[4], s_a, s_b;

static void availability(void)
{
    char err[128];
    bool av[6] = { true, true, false, true, true, true };
    part(&s_parts[0], MGAME_ULTIMATE, 6, av, 1);   // a copy missing kind 2
    const SessionContent *pp[MGAME_COUNT] = { 0 };
    pp[MGAME_ULTIMATE] = &s_parts[0];
    CHECK(session_content_assemble(&s_a, NULL, pp, NULL, 0, err, sizeof err) == 0, "assemble: %s", err);
    CHECK(s_a.ncells == 5 && session_roster_find(&s_a, MGAME_ULTIMATE, 2) < 0, "the missing fighter has no cell (%d cells)", (int)s_a.ncells);
    // Two peers: A has Melee (all 4) and Ultimate (missing 2); B has Ultimate (missing 4) only.
    part(&s_parts[1], MGAME_MELEE, 4, NULL, 2);
    bool bv[6] = { true, true, true, true, false, true };
    part(&s_parts[2], MGAME_ULTIMATE, 6, bv, 1);
    const SessionContent *pa[MGAME_COUNT] = { 0 }, *pb[MGAME_COUNT] = { 0 };
    pa[MGAME_MELEE] = &s_parts[1], pa[MGAME_ULTIMATE] = &s_parts[0];
    pb[MGAME_ULTIMATE] = &s_parts[2];
    u8 sa[SESSION_SUMMARY_MAX], sb[SESSION_SUMMARY_MAX];
    size_t na = session_content_summary(pa, 0, sa, sizeof sa), nb = session_content_summary(pb, 0, sb, sizeof sb);
    const u8 *sums[2] = { sa, sb };
    size_t lens[2] = { na, nb };
    SessionContentFilter f;
    u32 flags;
    CHECK(session_content_filter(sums, lens, 2, &f, &flags), "filter");
    CHECK(session_content_assemble(&s_a, NULL, pa, &f, 0, err, sizeof err) == 0, "A: %s", err);
    CHECK(session_content_assemble(&s_b, NULL, pb, &f, 0, err, sizeof err) == 0, "B: %s", err);
    CHECK(s_a.games == (1u << MGAME_ULTIMATE) && s_a.ncells == 4, "A plays Ultimate's 4 shared fighters (games %x, %d cells)", s_a.games,
          (int)s_a.ncells);
    u8 ta[8192], tb[8192];
    size_t la = session_content_table(&s_a, ta, sizeof ta), lb = session_content_table(&s_b, tb, sizeof tb);
    CHECK(la == lb && !memcmp(ta, tb, la), "both peers assemble the same content table");
    // A malformed summary is refused.
    sums[1] = sb + 1;
    CHECK(!session_content_filter(sums, lens, 2, &f, &flags), "a malformed summary is refused");
}

// --- 5. a content change -------------------------------------------------------------------------------

static const MatchAssets *no_assets(void *u, const MatchKey *k)
{
    (void)u, (void)k;
    return NULL;
}

static FSession s_fs, s_fs2;

static void change(void)
{
    char err[128];
    // Content 1: Ultimate 6 fighters; content 2 adds Melee and loses Ultimate's kind 1.
    static SessionContent c1, c2;
    const SessionContent *p1[MGAME_COUNT] = { 0 }, *p2[MGAME_COUNT] = { 0 };
    part(&s_parts[0], MGAME_ULTIMATE, 6, NULL, 1);
    bool av[6] = { true, false, true, true, true, true };
    part(&s_parts[3], MGAME_ULTIMATE, 6, av, 1);
    part(&s_parts[1], MGAME_MELEE, 4, NULL, 2);
    p1[MGAME_ULTIMATE] = &s_parts[0];
    p2[MGAME_MELEE] = &s_parts[1], p2[MGAME_ULTIMATE] = &s_parts[3];
    CHECK(!session_content_assemble(&c1, NULL, p1, NULL, 0, err, sizeof err) && !session_content_assemble(&c2, NULL, p2, NULL, 0, err, sizeof err),
          "contents");
    fsession_init(&s_fs, &c1, (FSessionAssets){ no_assets, NULL }, 1);
    MenuState *m = &s_fs.st.menus;
    s32 c5 = session_roster_find(&c1, MGAME_ULTIMATE, 5), cell5 = -1, cell1 = -1;
    for (s32 i = 0; i < c1.ncells; i++) {
        if (c1.cells[i].entry[MGAME_ULTIMATE] == c5) cell5 = i;
        if (c1.cells[i].entry[MGAME_ULTIMATE] == session_roster_find(&c1, MGAME_ULTIMATE, 1)) cell1 = i;
    }
    m->active[0] = m->active[1] = 1;
    m->pick[0] = (s16)cell5, m->ready[0] = 1, m->game[0] = MGAME_ULTIMATE;
    m->pick[1] = (s16)cell1, m->ready[1] = 1, m->game[1] = MGAME_ULTIMATE;
    PadFrame in[SESSION_MAX_PLAYERS];
    memset(in, 0, sizeof in);
    for (s32 t = 0; t < 5; t++) fsession_step(&s_fs, in);
    u64 at = s_fs.st.tick + 10;
    fsession_schedule_content(&s_fs, &c2, 1, at);
    // Not before its tick; not while LOADING (a match starting); at the first select-screen tick after.
    size_t sz = fsession_state_size();
    u8 *snap = malloc(sz), *after = malloc(sz);
    fsession_save(&s_fs, snap);
    u32 phase = s_fs.st.phase;
    while (s_fs.st.tick < at + 5) {
        if (s_fs.st.tick == at - 2) s_fs.st.phase = SESSION_LOADING, s_fs.st.timer = 1000;   // (a match being loaded)
        if (s_fs.st.tick == at + 3) s_fs.st.phase = phase;                                    // (back at the select screen)
        fsession_step(&s_fs, in);
        if (s_fs.st.tick <= at + 3) CHECK(s_fs.st.content_epoch == 0 && s_fs.content == &c1, "no change before the select screen (tick %llu)",
                                         (unsigned long long)s_fs.st.tick);
    }
    CHECK(s_fs.st.content_epoch == 1 && s_fs.content == &c2 && s_fs.switched_at == at + 3, "the change took effect at tick %llu (want %llu)",
          (unsigned long long)s_fs.switched_at, (unsigned long long)(at + 3));
    // The menus followed the fighters: P1's kind 5 is still its pick and locked; P2's kind 1 is gone.
    s32 e0 = c2.cells[m->pick[0]].entry[MGAME_ULTIMATE];
    CHECK(e0 >= 0 && c2.roster[e0].kind == 5 && m->ready[0], "P1 keeps its fighter (kind %d, ready %d)", e0 >= 0 ? (int)c2.roster[e0].kind : -1,
          (int)m->ready[0]);
    CHECK(!m->ready[1], "P2's fighter is gone: unlocked");
    CHECK(m->stage >= 0 && m->stage < c2.nstages && c2.stages[m->stage].game == MGAME_ULTIMATE, "the stage follows by (game, id)");
    // A restore from before the change resimulates to the same bytes (the epoch is in the state).
    fsession_save(&s_fs, after);
    u64 sum = fsession_checksum(&s_fs);
    s_fs2 = s_fs;
    fsession_load(&s_fs2, snap);
    CHECK(s_fs2.content == &c1, "a restore before the change runs on the old content");
    while (s_fs2.st.tick < at + 5) {
        if (s_fs2.st.tick == at - 2) s_fs2.st.phase = SESSION_LOADING, s_fs2.st.timer = 1000;
        if (s_fs2.st.tick == at + 3) s_fs2.st.phase = phase;
        fsession_step(&s_fs2, in);
    }
    u8 *again = malloc(sz);
    fsession_save(&s_fs2, again);
    CHECK(fsession_checksum(&s_fs2) == sum && !memcmp(again, after, sz), "restore-and-resim across the change is identical");
    free(snap), free(after), free(again);
}

// --- 6. the exchange -----------------------------------------------------------------------------------

typedef struct Wire { u8 buf[64][CX_MAX_PAYLOAD + 32]; u32 len[64]; s32 dest[64]; s32 n; u32 rng; } Wire;
static Wire s_wire;
static void wsend(void *user, s32 dest, const u8 *b, u32 len)
{
    (void)user;
    Wire *w = &s_wire;
    for (s32 copies = 0; copies < 2; copies++) {   // lossy and duplicating
        w->rng = w->rng * 1103515245u + 12345u;
        if ((w->rng >> 16) % 2 || w->n == 64) continue;
        memcpy(w->buf[w->n], b, len), w->len[w->n] = len, w->dest[w->n++] = dest;
    }
}

static void exchange(void)
{
    static CxExchange x[2];
    for (s32 i = 0; i < 2; i++) {
        x[i].send = wsend;
        char pl[32];
        snprintf(pl, sizeof pl, "peer %d", (int)i);
        cx_start(&x[i], i, 3, 1, pl, (u16)strlen(pl), 0);
    }
    s_wire.rng = 99;
    u64 now = 0;
    for (s32 step = 0; step < 400 && !(cx_done(&x[0]) && cx_done(&x[1])); step++, now += 20) {
        for (s32 i = 0; i < 2; i++) cx_poll(&x[i], now);
        Wire w = s_wire;
        s_wire.n = 0;
        for (s32 k = 0; k < w.n; k++) cx_recv(&x[w.dest[k]], w.buf[k], w.len[k]);
    }
    CHECK(cx_done(&x[0]) && cx_done(&x[1]), "the exchange completes on both sides under loss");
    CHECK(x[0].their_len[1] == 6 && !memcmp(x[0].their[1], "peer 1", 6) && !memcmp(x[1].their[0], "peer 0", 6), "payloads arrive");
    // Garbage is not taken.
    u8 b[64];
    memset(b, 0, sizeof b);
    CHECK(!cx_recv(&x[0], b, sizeof b), "garbage is ignored");
}

int main(void)
{
    sm_cache_set_enabled(false);
    sm_cache_mkdirs(DIR);
    importreport_set_dir(REPORTS);   // (parts 3 and 7: never the real cache's folder)
    synthetic();
    real_sources();
    list();
    reports();
    availability();
    change();
    exchange();
    if (s_fail) {
        printf("frontend_library: %d FAILED\n", s_fail);
        return 1;
    }
    printf("frontend_library: ok\n");
    return 0;
}
