// libdetect.c — what a dropped file or folder is (library.h, library_detect), from its content.
//
// Headers first: an N64 ROM's in any byte order (its game code and version byte), a GameCube or Wii
// disc's (game id and disc revision; Dolphin's RVZ/WIA, WBFS, GCZ and CISO containers carry the same
// header, so they are named even though they must be converted), a Wii U disc image's (WUX magic, the WUD
// magic: named, but not read), Cemu's .wua (ZArchive), Ultimate's data.arc magic, Switch packages (PFS0, XCI).
// Where a header doesn't say which version it is (data.arc has no version), the file's sampled
// fingerprint (sm_cache_fingerprint_file: size plus content samples) is looked up in a small table of
// known-good copies, and an executable's build id (a romfs folder's sibling exefs/main) in another.
// Brawl is read from an extracted game folder (sys/ + files/); a Brawl disc image is named and refused.
// Smash 4 disc images (WUD/WUX) and installable title packages (title.tmd + encrypted .app files) are named
// and refused; a .wua or a folder of extracted titles is read. Where a header names the right version but the
// content may be modified (an SSB64 hack of the US ROM's size, a Melee 1.02 disc with another executable), a
// checksum of the part the engine depends on (the ROM header's CRCs, main.dol's CRC-32) tells them apart.
// Formats, versions and what each takes: research/import/formats.md.
#include "library.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "sm4sh_disc.h"
#include "sm4sh_wua.h"
#include "sm_cache.h"
#include "sm_importreport.h"

// The import report's record (sm_importreport.h): what each detector read and checked, kept only while the
// library has a record open on this thread (no cost otherwise). CHECK records a check and is its condition.
#define NOTE importreport_note
#define CHECK importreport_check

// --- known-good copies ------------------------------------------------------------------------------
// Ultimate's data.arc by fingerprint (sm_cache_fingerprint_file). The romfs a 13.0.x update produces is
// the same bytes for everyone, so one fingerprint names a version; a 13.0.x copy whose fingerprint is in
// this table is accepted. Add a row when another 13.0.x copy has been checked (its kind table and the
// trace suite on it).
static const struct { u64 fp; const char *version; } kUltArcs[] = {
    { 0xb3f0b8411ac55ac1ull, "13.0.2" },   // the patched romfs of the 13.0.2 update (claim ult.version)
};
// Ultimate's executable (exefs/main, an NSO) by its build id (the NSO header's module id, 0x40).
static const struct { const char *build_id; const char *version; } kUltExes[] = {
    { "cbd5a9b56ea859ba11ca069b19b666101ae56f5a", "13.0.2" },
};

// --- helpers ----------------------------------------------------------------------------------------

// sm_cache_fingerprint_file (remembered), or computed when the cache is off.
static u64 fingerprint(const char *p)
{
    u64 f = sm_cache_fingerprint_file(p);
    return f ? f : sm_cache_fingerprint_content(p);
}

static bool is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_file(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static u64 file_size(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 ? (u64)st.st_size : 0;
}

static size_t read_head(const char *p, u64 off, void *buf, size_t n)
{
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    size_t k = 0;
    if (fseeko(f, (off_t)off, SEEK_SET) == 0) k = fread(buf, 1, n, f);
    fclose(f);
    return k;
}

static u32 be32(const u8 *b) { return (u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3]; }
static u32 le32(const u8 *b) { return (u32)b[3] << 24 | (u32)b[2] << 16 | (u32)b[1] << 8 | b[0]; }

static void set(LibDetect *d, s32 game, LibraryStatus st, const char *title, const char *format)
{
    d->game = game;
    d->status = st;
    snprintf(d->title, sizeof d->title, "%s", title ? title : "");
    snprintf(d->format, sizeof d->format, "%s", format ? format : "");
}

// --- N64 ----------------------------------------------------------------------------------------------

static bool detect_n64(const char *path, const u8 *h, size_t n, LibDetect *d)
{
    if (n < 0x40) return false;
    u32 magic = be32(h);
    u8 r[0x40];
    const char *fmt;
    if (magic == 0x80371240u) fmt = "z64 ROM", memcpy(r, h, 0x40);
    else if (magic == 0x37804012u) {   // v64: 16-bit halves swapped
        fmt = "v64 ROM";
        for (int i = 0; i < 0x40; i += 2) r[i] = h[i + 1], r[i + 1] = h[i];
    } else if (magic == 0x40123780u) {   // n64: little-endian words
        fmt = "n64 ROM";
        for (int i = 0; i < 0x40; i += 4) r[i] = h[i + 3], r[i + 1] = h[i + 2], r[i + 2] = h[i + 1], r[i + 3] = h[i];
    } else return false;
    char code[5] = { (char)r[0x3B], (char)r[0x3C], (char)r[0x3D], (char)r[0x3E], 0 };
    u8 ver = r[0x3F];
    snprintf(d->open_path, sizeof d->open_path, "%s", path);
    u64 size = file_size(path);
    if (importreport_active()) {
        char name[21];
        for (int i = 0; i < 20; i++) name[i] = r[0x20 + i] >= 0x20 && r[0x20 + i] < 0x7F ? (char)r[0x20 + i] : '.';
        name[20] = 0;
        NOTE("n64.byte_order = %s (first word %08x)", fmt, (unsigned)magic);
        NOTE("n64.size = %llu", (unsigned long long)size);
        NOTE("n64.name = \"%s\"", name);
        NOTE("n64.game_code = %s", code);
        NOTE("n64.version = %u", (unsigned)ver);
        NOTE("n64.crc1 = %08x, n64.crc2 = %08x", (unsigned)be32(r + 0x10), (unsigned)be32(r + 0x14));
        importreport_bytes("ROM header (big-endian order)", 0, r, 0x40);
    }
    if (!CHECK(memcmp(code, "NAL", 3) == 0, "N64 game code is Super Smash Bros.", "NAL?", "%s", code)) {
        set(d, -1, LIB_UNRECOGNIZED, "", fmt);
        snprintf(d->message, sizeof d->message, "an N64 ROM (game code %s), not Super Smash Bros.", code);
        return true;
    }
    set(d, MGAME_SSB64, LIB_UNSUPPORTED, "Super Smash Bros.", fmt);
    const char *region = code[3] == 'E' ? "US" : code[3] == 'J' ? "Japan" : code[3] == 'P' ? "Europe" : code[3] == 'U' ? "Australia" : "?";
    snprintf(d->version, sizeof d->version, "%s 1.%u", region, (unsigned)ver);
    // The header's CRC1/CRC2 (0x10, 0x14) of the US 1.0 ROM (claim ssb64.rom.us-crc): a hack of the same size
    // that rewrote them is not the ROM the decomp's addresses describe.
    bool us_crc = be32(r + 0x10) == 0x916B8B5Bu && be32(r + 0x14) == 0x780B85A4u;
    CHECK(code[3] == 'E', "region", "E (US)", "%c (%s)", code[3], region);
    CHECK(ver == 0, "version byte", "0 (1.0)", "%u", (unsigned)ver);
    CHECK(size == 16u << 20, "ROM size", "16777216 (16 MB)", "%llu", (unsigned long long)size);
    CHECK(us_crc, "header CRCs (claim ssb64.rom.us-crc)", "916b8b5b 780b85a4", "%08x %08x", (unsigned)be32(r + 0x10), (unsigned)be32(r + 0x14));
    if (code[3] == 'E' && ver == 0 && size == 16u << 20 && !us_crc) {
        snprintf(d->message, sizeof d->message, "a modified US ROM (%s; its header checksum isn't the US 1.0 ROM's: a ROM hack?)", fmt);
        snprintf(d->hint, sizeof d->hint, "the engine reads the unmodified US 1.0 ROM; accept it to try this one anyway");
        d->overridable = true;
        return true;
    }
    if (code[3] == 'E' && ver == 0 && size == 16u << 20) {
        d->status = LIB_OK;
        snprintf(d->message, sizeof d->message, "Super Smash Bros., US 1.0 (%s)", fmt);
        return true;
    }
    if (code[3] == 'E' && size < 16u << 20) {   // (a copy that stopped part way: no hack is smaller than the ROM it changes)
        snprintf(d->message, sizeof d->message, "a US ROM cut short (%llu of 16 MB: a copy that didn't finish, or a damaged file?)",
                 (unsigned long long)(size >> 20));
        snprintf(d->hint, sizeof d->hint, "the engine reads the whole 16 MB US 1.0 ROM: add a complete copy");
        return true;
    }
    if (code[3] == 'E' && size != 16u << 20) {
        snprintf(d->message, sizeof d->message, "a modified US ROM (%llu MB, not 16: a ROM hack?)",
                 (unsigned long long)(size >> 20));
        snprintf(d->hint, sizeof d->hint, "the engine reads the unmodified US 1.0 ROM");
        return true;
    }
    snprintf(d->message, sizeof d->message, "Super Smash Bros., %s version: the engine reads the US 1.0 ROM (its decomp's addresses)", region);
    snprintf(d->hint, sizeof d->hint, "use the US ROM (NALE)");
    return true;
}

// --- GameCube and Wii discs ---------------------------------------------------------------------------

// CRC-32 (the zlib polynomial), for main.dol's check.
static u32 crc32_buf(const u8 *b, size_t n)
{
    static u32 t[256];
    if (!t[1])
        for (u32 i = 0; i < 256; i++) {
            u32 c = i;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
    u32 c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) c = t[(c ^ b[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// A plain GameCube disc image's main.dol (boot.bin's offset at 0x420; its size from the DOL header's
// seven text and eleven data sections): whether it is Melee NTSC 1.02's (claim melee.disc.dol-crc). Mod
// builds keep the 1.02 disc header and change the executable.
static bool melee_dol_is_102(const char *path, const u8 *hdr)
{
    u32 off = be32(hdr + 0x420);
    u8 dh[0x100];
    NOTE("melee.dol_offset = 0x%x", (unsigned)off);
    if (!CHECK(off && read_head(path, off, dh, sizeof dh) == sizeof dh, "main.dol header readable", "a DOL header at boot.bin's 0x420",
               "offset 0x%x", (unsigned)off))
        return false;
    u32 end = 0;
    for (int i = 0; i < 18; i++) {
        u32 o = be32(dh + 4 * i), n = be32(dh + 0x90 + 4 * i);
        if (o && o + n > end) end = o + n;
    }
    if (!CHECK(end == 0x4385E0u, "main.dol size (claim melee.disc.dol-crc)", "0x4385e0", "0x%x", (unsigned)end)) return false;
    u8 *b = malloc(end);
    u32 crc = b && read_head(path, off, b, end) == end ? crc32_buf(b, end) : 0;
    free(b);
    return CHECK(crc == 0xC3784C3Eu, "main.dol CRC-32 (claim melee.disc.dol-crc)", "c3784c3e", "%08x", (unsigned)crc);
}

// The 0x20-byte disc header's id and revision: Melee or Brawl, supported or not.
static void disc_header(const char *path, const u8 *hdr, const char *container, LibDetect *d)
{
    char id[7];
    memcpy(id, hdr, 6);
    id[6] = 0;
    int rev = hdr[7];
    bool gc = be32(hdr + 0x1C) == 0xC2339F3Du, wii = be32(hdr + 0x18) == 0x5D1C9EA3u;
    snprintf(d->open_path, sizeof d->open_path, "%s", path);
    if (importreport_active()) {   // (a container's copy of the header: only its first 0x20 bytes are sure to be in the buffer)
        NOTE("disc.container = %s", container ? container : "plain image");
        NOTE("disc.id = %s, disc.revision = %d, disc.number = %d", id, rev, hdr[6]);
        NOTE("disc.gamecube_magic(0x1c) = %08x, disc.wii_magic(0x18) = %08x", (unsigned)be32(hdr + 0x1C), (unsigned)be32(hdr + 0x18));
        if (!container) {
            char gname[33];
            for (int i = 0; i < 32; i++) gname[i] = hdr[0x20 + i] >= 0x20 && hdr[0x20 + i] < 0x7F ? (char)hdr[0x20 + i] : 0;
            gname[32] = 0;
            NOTE("disc.name = \"%s\"", gname);
        }
        importreport_bytes(container ? "disc header (the container's copy)" : "disc header", 0, hdr, container ? 0x20 : 0x60);
    }
    char fmt[32];
    snprintf(fmt, sizeof fmt, "%s", container ? container : gc ? "GameCube ISO" : "Wii ISO");
    if (gc && !memcmp(id, "GAL", 3)) {
        set(d, MGAME_MELEE, LIB_UNSUPPORTED, "Super Smash Bros. Melee", fmt);
        const char *region = id[3] == 'E' ? "NTSC" : id[3] == 'P' ? "PAL" : id[3] == 'J' ? "NTSC-J" : "?";
        snprintf(d->version, sizeof d->version, "%s 1.%02d", region, rev);
        CHECK(!container, "a plain disc image", "ISO / GCM", "%s", container ? container : "plain");
        CHECK(!strcmp(id, "GALE01"), "Melee's game id", "GALE01 (NTSC)", "%s", id);
        CHECK(rev == 2, "disc revision", "2 (1.02)", "%d", rev);

        if (!strcmp(id, "GALE01") && rev == 2 && !container && !melee_dol_is_102(path, hdr)) {
            snprintf(d->message, sizeof d->message, "Melee NTSC 1.02 with a modified executable (a mod build?)");
            snprintf(d->hint, sizeof d->hint, "the engine reads the unmodified NTSC 1.02 disc; accept it to try this one anyway");
            d->overridable = true;
        } else if (!strcmp(id, "GALE01") && rev == 2 && !container) {
            d->status = LIB_OK;
            snprintf(d->message, sizeof d->message, "Melee NTSC 1.02");
        } else if (container) {
            snprintf(d->message, sizeof d->message, "Melee %s in a %s container", d->version, container);
            snprintf(d->hint, sizeof d->hint, "convert it to a plain ISO first (Dolphin: right-click the game, Convert File..., format ISO)");
        } else {
            snprintf(d->message, sizeof d->message, "Melee %s: the engine reads NTSC 1.02 (the decomp's version)", d->version);
            snprintf(d->hint, sizeof d->hint, "use an NTSC 1.02 disc (GALE01 revision 2)");
            d->overridable = !strcmp(id, "GALE01");   // 1.00/1.01: the same files mostly; the DOL differs
        }
        return;
    }
    if (wii && !memcmp(id, "RSB", 3)) {
        set(d, MGAME_BRAWL, LIB_UNSUPPORTED, "Super Smash Bros. Brawl", fmt);
        const char *region = id[3] == 'E' ? "NTSC-U" : id[3] == 'P' ? "PAL" : id[3] == 'J' ? "NTSC-J" : id[3] == 'K' ? "Korea" : "?";
        snprintf(d->version, sizeof d->version, "%s rev %d", region, rev);
        // A Wii disc image (or the container's contents) is encrypted: the engine reads an extracted folder.
        CHECK(false, "Brawl's form", "an extracted game folder (sys/ + files/)", "a disc image (%s)", fmt);
        snprintf(d->message, sizeof d->message, "Brawl %s disc image: the engine reads an extracted game folder", d->version);
        snprintf(d->hint, sizeof d->hint, "add your already-extracted game folder instead (the one holding sys/ and files/)");
        return;
    }
    set(d, -1, LIB_UNRECOGNIZED, "", fmt);
    CHECK(false, "a Smash game id", "GAL... on a GameCube disc, RSB... on a Wii disc", "%s (%s)", id, gc ? "GameCube" : wii ? "Wii" : "neither magic");
    snprintf(d->message, sizeof d->message, "a %s disc (%s), not Melee or Brawl", gc ? "GameCube" : wii ? "Wii" : "?", id);
}

static bool detect_disc(const char *path, const u8 *h, size_t n, LibDetect *d)
{
    if (n >= 0x20 && (be32(h + 0x1C) == 0xC2339F3Du || be32(h + 0x18) == 0x5D1C9EA3u)) {
        bool nkit = n >= 0x204 && be32(h + 0x200) == 0x4E4B4954u;   // "NKIT" at 0x200
        CHECK(!nkit, "not an NKit image", "no NKIT at 0x200", "%08x at 0x200", (unsigned)be32(h + 0x200));
        if (nkit) {
            disc_header(path, h, "NKit", d);
            if (d->game == MGAME_MELEE) snprintf(d->hint, sizeof d->hint, "the engine reads a full plain ISO: restore this image to one first");
            return true;
        }
        disc_header(path, h, NULL, d);
        // A plain GameCube image whose file table lies past the file's end stopped part way (a copy that didn't finish): said as such,
        // not as a modified copy (its executable and files past the cut read as zeros)
        u8 fh[8];
        const u64 fst_end = read_head(path, 0x424, fh, 8) == 8 ? (u64)be32(fh) + be32(fh + 4) : 0;
        if (be32(h + 0x1C) == 0xC2339F3Du && d->game >= 0 && fst_end > file_size(path)) {
            CHECK(false, "the image is whole", "its file table inside the file", "the table ends at %llu, the file at %llu",
                  (unsigned long long)fst_end, (unsigned long long)file_size(path));
            d->status = LIB_UNSUPPORTED;
            d->overridable = false;
            snprintf(d->message, sizeof d->message, "a disc image cut short (%llu MB: a copy that didn't finish, or a damaged file?)",
                     (unsigned long long)(file_size(path) >> 20));
            snprintf(d->hint, sizeof d->hint, "add a complete copy of the disc image");
        }
        return true;
    }
    // Dolphin's WIA and RVZ: the disc header is in header 2 (0x48 + 0x10).
    if (n >= 0x58 + 0x20 && (!memcmp(h, "WIA\x01", 4) || !memcmp(h, "RVZ\x01", 4))) {
        NOTE("container = %s, version %08x", h[0] == 'R' ? "RVZ" : "WIA", (unsigned)be32(h + 4));
        importreport_bytes("container header", 0, h, 0x20);
        disc_header(path, h + 0x58, h[0] == 'R' ? "RVZ" : "WIA", d);
        return true;
    }
    if (n >= 0x220 && !memcmp(h, "WBFS", 4)) {   // the disc header opens the sector after the header (2^h[8] bytes, usually 512)
        u32 sec = h[8] >= 9 && h[8] <= 15 ? 1u << h[8] : 0x200u;
        if (n < sec + 0x20) sec = 0x200;
        NOTE("container = WBFS, sector shift %u (the disc header at 0x%x)", (unsigned)h[8], (unsigned)sec);
        importreport_bytes("container header", 0, h, 0x20);
        disc_header(path, h + sec, "WBFS", d);
        return true;
    }
    if (n >= 0x20 && le32(h) == 0xB10BC001u) {   // GCZ: the header is compressed; say what it is
        set(d, -1, LIB_UNSUPPORTED, "", "GCZ");
        NOTE("container = GCZ, sub type %08x, compressed size %llu, data size %llu", (unsigned)le32(h + 4),
             (unsigned long long)((u64)le32(h + 8) | (u64)le32(h + 12) << 32), (unsigned long long)((u64)le32(h + 16) | (u64)le32(h + 20) << 32));
        CHECK(false, "a container the engine reads", "a plain ISO", "GCZ (its disc header is compressed: the game isn't named)");
        snprintf(d->message, sizeof d->message, "a Dolphin GCZ (compressed GameCube/Wii image)");
        snprintf(d->hint, sizeof d->hint, "convert it to a plain ISO first (Dolphin: right-click the game, Convert File..., format ISO)");
        return true;
    }
    if (n >= 0x8020 && !memcmp(h, "CISO", 4)) {   // CISO: 0x8000-byte header, then the disc's first block
        NOTE("container = CISO, block size %u", (unsigned)le32(h + 4));
        disc_header(path, h + 0x8000, "CISO", d);
        return true;
    }
    return false;
}

// --- Wii U ---------------------------------------------------------------------------------------------

// The release a title version is, where it is known (claim sm4sh.version.titles): the base game's v16 (and a
// v0 disc's) is 1.0.0, the update's v304 is 1.1.7. The updates between (1.0.1, 1.0.2, 1.0.6 .. 1.1.6 on the
// Wii U) have no checked title version: they show as "v<number>" (an earlier table here guessed a step of 16
// per release, which the Wii U's release list contradicts).
static const char *sm4sh_version_name(u32 v)
{
    return v == 304 ? "1.1.7" : v == 16 || v == 0 ? "1.0.0" : NULL;
}

// A Wii U disc image (WUX/WUD): recognised, but the engine reads only a .wua or a folder of titles.
static void detect_wiiu_disc(const char *path, const char *fmt, LibDetect *d)
{
    snprintf(d->open_path, sizeof d->open_path, "%s", path);
    set(d, MGAME_SM4SH, LIB_UNSUPPORTED, "Super Smash Bros. for Wii U", fmt);
    CHECK(false, "a form the engine reads", "a .wua or folders of extracted titles", "a Wii U disc image (%s, encrypted)", fmt);
    snprintf(d->message, sizeof d->message, "a Wii U disc image (%s): its contents are encrypted, and the engine doesn't read it", fmt);
    snprintf(d->hint, sizeof d->hint, "the engine reads a .wua archive or folders of already-extracted titles (base game, the 1.1.7 update, DLC): add one of those");
}

static void detect_sm4sh(const char *path, const char *fmt, LibDetect *d)
{
    snprintf(d->open_path, sizeof d->open_path, "%s", path);
    set(d, MGAME_SM4SH, LIB_ERROR, "Super Smash Bros. for Wii U", fmt);
    char err[256] = "";
    Sm4shDisc *s = sm4sh_disc_open(path, err, sizeof err);
    if (!CHECK(s != NULL, "the titles open (sm4sh_disc_open)", "a base game title (00050000-...)", "%s", s ? "opened" : err)) {
        d->status = LIB_ERROR;
        snprintf(d->message, sizeof d->message, "%s", err);
        if (strstr(err, "without its base game")) {   // Smash 4's update or DLC alone
            d->status = LIB_UNSUPPORTED;
            snprintf(d->hint, sizeof d->hint, "add the folder that holds the base game's title too (with the update beside it)");
        } else if (strstr(err, "no Wii U base game")) d->game = -1, d->status = LIB_UNRECOGNIZED;
        return;
    }
    u64 base = sm4sh_disc_title_id(s, SM4SH_TITLE_GAME);
    u32 low = (u32)base;
    bool us = low == 0x10144F00u, eu = low == 0x10145000u, jp = low == 0x10110E00u;
    u32 bv = sm4sh_disc_version(s, SM4SH_TITLE_GAME);
    bool upd = sm4sh_disc_has_title(s, SM4SH_TITLE_UPDATE), dlc = sm4sh_disc_has_title(s, SM4SH_TITLE_DLC);
    u32 uv = upd ? sm4sh_disc_version(s, SM4SH_TITLE_UPDATE) : 0;
    if (importreport_active()) {
        NOTE("sm4sh.base = %016llx v%u", (unsigned long long)base, (unsigned)bv);
        if (upd) NOTE("sm4sh.update = %016llx v%u", (unsigned long long)sm4sh_disc_title_id(s, SM4SH_TITLE_UPDATE), (unsigned)uv);
        else NOTE("sm4sh.update = none");
        if (dlc) NOTE("sm4sh.dlc = %016llx v%u", (unsigned long long)sm4sh_disc_title_id(s, SM4SH_TITLE_DLC), (unsigned)sm4sh_disc_version(s, SM4SH_TITLE_DLC));
        else NOTE("sm4sh.dlc = none");
        NOTE("sm4sh.form = %s", sm4sh_disc_is_wua(s) ? ".wua archive" : "folders of titles");
    }
    sm4sh_disc_close(s);
    if (!CHECK(us || eu || jp, "the base title is Smash 4's", "00050000-10144f00 (US), -10145000 (Europe), -10110e00 (Japan)", "%016llx",
               (unsigned long long)base)) {
        d->game = -1, d->status = LIB_UNRECOGNIZED;
        snprintf(d->message, sizeof d->message, "a Wii U title (%016llx), not Smash 4", (unsigned long long)base);
        return;
    }
    const char *region = us ? "US" : eu ? "Europe" : "Japan";
    u32 v = upd ? uv : bv;
    const char *vn = sm4sh_version_name(v);
    if (vn) snprintf(d->version, sizeof d->version, "%s %s (v%u)", region, vn, (unsigned)v);
    else snprintf(d->version, sizeof d->version, "%s v%u", region, (unsigned)v);
    CHECK(upd, "the update title (claim sm4sh.version.titles)", "0005000e-... beside the base", "%s", upd ? "present" : "absent");
    if (upd) CHECK(uv == 304, "the update's version", "304 (1.1.7)", "v%u", (unsigned)uv);
    CHECK(us, "region", "US (10144f00)", "%s", region);
    if (!upd || uv < 304) {
        d->status = LIB_NEEDS_UPDATE;
        snprintf(d->message, sizeof d->message, "Smash 4 %s: base game %s%s(v%u)%s", region, sm4sh_version_name(bv) ? sm4sh_version_name(bv) : "",
                 sm4sh_version_name(bv) ? " " : "", (unsigned)bv, upd ? ", with an older update" : " only");
        snprintf(d->hint, sizeof d->hint,
                 "needs update 1.1.7 (v304), which also carries the DLC fighters: add it (a Cemu .wua with the update, or its "
                 "title folder next to the game's)");
        return;
    }
    if (!us || uv != 304) {
        d->status = LIB_UNSUPPORTED;
        d->overridable = true;
        snprintf(d->message, sizeof d->message, "Smash 4 %s v%u: the engine reads the US copy at 1.1.7 (v304)", region, (unsigned)uv);
        snprintf(d->hint, sizeof d->hint, "use the US copy");
        return;
    }
    d->status = LIB_OK;
    snprintf(d->message, sizeof d->message, "Smash 4 US 1.1.7 (v304)%s", dlc ? " with the DLC" : ", DLC fighters from the update");
}

// A folder holding extracted Wii U titles: an mlc01 tree (usr/title/0005000x/...), one title (meta/meta.xml),
// title folders named "<title id>_v<version>" as in a .wua, or a folder of nothing but title folders under
// other names (each with meta/meta.xml; sm4sh_disc.c reads the same places). A folder that also holds other
// things (a folder of several games) is not one: the library searches it instead.
static bool wiiu_folder(const char *path)
{
    char p[LIB_PATH_MAX + 300];
    static const char *const kTry[] = { "usr/title/00050000", "mlc01/usr/title/00050000", "title/00050000", "00050000",
                                        "usr/title/0005000e", "mlc01/usr/title/0005000e", "title/0005000e", "0005000e", "meta/meta.xml" };
    for (int i = 0; i < 9; i++) {
        snprintf(p, sizeof p, "%s/%s", path, kTry[i]);
        if (i < 8 ? is_dir(p) : is_file(p)) return true;
    }
    DIR *dd = opendir(path);
    if (!dd) return false;
    bool named = false, titles = false, other = false;
    for (struct dirent *e; !named && (e = readdir(dd));) {
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s/meta/meta.xml", path, e->d_name);
        bool t = is_file(p);
        named = t && strlen(e->d_name) >= 19 && e->d_name[16] == '_' && e->d_name[17] == 'v';
        titles |= t, other |= !t;
    }
    closedir(dd);
    return named || (titles && !other);
}

// An installable Wii U title package: title.tmd beside encrypted .app contents (the TMD itself is plain: the
// title id at 0x18C, the version at 0x1DC). Named, not read (LIB_NEEDS_KEYS).
static bool detect_wiiu_package(const char *path, LibDetect *d)
{
    char p[LIB_PATH_MAX + 32];
    u8 t[0x1E0];
    static const char *const kTmd[] = { "title.tmd", "tmd" };
    size_t n = 0;
    for (int i = 0; i < 2 && n < sizeof t; i++) {
        snprintf(p, sizeof p, "%s/%s", path, kTmd[i]);
        n = read_head(p, 0, t, sizeof t);
    }
    if (n < sizeof t || (be32(t) >> 16) != 0x0001u) return false;   // (a signature type 0x0001000x)
    u64 id = (u64)be32(t + 0x18C) << 32 | be32(t + 0x190);
    u32 low = (u32)id, hi = (u32)(id >> 32);
    bool smash = low == 0x10144F00u || low == 0x10145000u || low == 0x10110E00u;
    NOTE("tmd.signature_type = %08x, tmd.title_id = %016llx, tmd.version = %u", (unsigned)be32(t), (unsigned long long)id,
         (unsigned)(be32(t + 0x1DC) >> 16));
    if (hi >> 16 != 0x0005u) return false;
    CHECK(false, "a form the engine reads", "folders of extracted titles (code/, content/, meta/) or a .wua", "an installable title package (encrypted .app contents)");
    snprintf(d->open_path, sizeof d->open_path, "%s", path);
    set(d, smash ? MGAME_SM4SH : -1, LIB_NEEDS_KEYS, smash ? "Super Smash Bros. for Wii U" : "Wii U title package", "title package");
    const char *what = hi == 0x0005000Eu ? "update" : hi == 0x0005000Cu ? "DLC" : "game";
    snprintf(d->version, sizeof d->version, "v%u", (unsigned)(be32(t + 0x1DC) >> 16));
    snprintf(d->message, sizeof d->message, "%s Wii U title package (%s %016llx, %s): its contents are encrypted", smash ? "a Smash 4" : "a",
             what, (unsigned long long)id, d->version);
    snprintf(d->hint, sizeof d->hint, "the engine doesn't decrypt titles: it reads a .wua archive or folders of already-extracted titles "
                                      "(code/, content/, meta/)");
    return true;
}

// --- Ultimate ------------------------------------------------------------------------------------------

// The NSO build id of an exefs main near a romfs folder (its sibling exefs/, or exefs/ inside), "" if none.
static void ult_build_id(const char *romfs_dir, char *out, size_t n)
{
    out[0] = 0;
    char p[LIB_PATH_MAX + 64];
    static const char *const kTry[] = { "%s/exefs/main", "%s/../exefs/main", "%s/main" };
    for (int i = 0; i < 3 && !out[0]; i++) {
        snprintf(p, sizeof p, kTry[i], romfs_dir);
        u8 h[0x60];
        if (read_head(p, 0, h, sizeof h) < sizeof h || memcmp(h, "NSO0", 4)) continue;
        for (int k = 0; k < 20 && (size_t)(2 * k + 2) < n; k++) snprintf(out + 2 * k, 3, "%02x", h[0x40 + k]);
        static const char *const kWhere[] = { "exefs/main inside", "exefs/main beside", "main beside" };
        NOTE("ult.exefs_main = %s the romfs folder, NSO version %u, build id %s", kWhere[i], (unsigned)le32(h + 4), out);
        importreport_bytes("exefs main (NSO header)", 0, h, sizeof h);
    }
}

static void detect_ult(const char *arc, LibDetect *d)
{
    snprintf(d->open_path, sizeof d->open_path, "%s", arc);
    set(d, MGAME_ULTIMATE, LIB_UNSUPPORTED, "Super Smash Bros. Ultimate", "data.arc");
    d->fingerprint = fingerprint(arc);
    if (importreport_active()) {   // the archive's 0x38-byte header: its magic and the offsets of its tables (the stream data follows it)
        u8 ah[0x38];
        size_t an = read_head(arc, 0, ah, sizeof ah);
        NOTE("ult.data_arc.size = %llu", (unsigned long long)file_size(arc));
        NOTE("ult.data_arc.fingerprint = %016llx (sm_cache_fingerprint_file: size plus content samples)", (unsigned long long)d->fingerprint);
        if (an == sizeof ah) {
            u64 f[6];
            for (int i = 0; i < 6; i++) f[i] = (u64)le32(ah + 8 * i + 4) << 32 | le32(ah + 8 * i);
            NOTE("ult.data_arc.header: magic %016llx, stream data at 0x%llx, file data at 0x%llx, shared file data at 0x%llx, "
                 "file system at 0x%llx, file system search at 0x%llx",
                 (unsigned long long)f[0], (unsigned long long)f[1], (unsigned long long)f[2], (unsigned long long)f[3],
                 (unsigned long long)f[4], (unsigned long long)f[5]);
        }
        importreport_bytes("data.arc header", 0, ah, an);
    }
    {   // the header's tables past the file's end: a data.arc that stopped part way (a copy that didn't finish)
        u8 ah[0x38];
        const u64 sz = file_size(arc);
        u64 far = 0;
        if (read_head(arc, 0, ah, sizeof ah) == sizeof ah)
            for (int i = 1; i < 6; i++) {
                const u64 o = (u64)le32(ah + 8 * i + 4) << 32 | le32(ah + 8 * i);
                if (o > far) far = o;
            }
        if (far >= sz) {
            CHECK(false, "data.arc is whole", "its tables inside the file", "a table at %llu, the file ends at %llu", (unsigned long long)far,
                  (unsigned long long)sz);
            snprintf(d->version, sizeof d->version, "unknown");
            snprintf(d->message, sizeof d->message, "a data.arc cut short (%llu MB: a copy that didn't finish, or a damaged file?)",
                     (unsigned long long)(sz >> 20));
            snprintf(d->hint, sizeof d->hint, "add a complete copy of the romfs folder (data.arc)");
            return;
        }
    }
    bool known = false;
    for (size_t i = 0; i < sizeof kUltArcs / sizeof kUltArcs[0]; i++) known |= kUltArcs[i].fp == d->fingerprint;
    CHECK(known, "data.arc fingerprint is a known copy's (kUltArcs)", "b3f0b8411ac55ac1 (13.0.2)", "%016llx", (unsigned long long)d->fingerprint);
    for (size_t i = 0; i < sizeof kUltArcs / sizeof kUltArcs[0]; i++)
        if (kUltArcs[i].fp == d->fingerprint) {
            d->status = LIB_OK;
            snprintf(d->version, sizeof d->version, "%s", kUltArcs[i].version);
            snprintf(d->message, sizeof d->message, "Ultimate %s (a known-good data.arc)", kUltArcs[i].version);
            return;
        }
    // Not a known data.arc: the executable's build id, when the romfs folder has its exefs beside it.
    char dir[LIB_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", arc);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    else snprintf(dir, sizeof dir, ".");
    char bid[48];
    ult_build_id(dir, bid, sizeof bid);
    bool kexe = false;
    for (size_t i = 0; bid[0] && i < sizeof kUltExes / sizeof kUltExes[0]; i++) kexe |= !strcmp(bid, kUltExes[i].build_id);
    CHECK(kexe, "exefs main's build id is a known copy's (kUltExes)", "cbd5a9b56ea859ba11ca069b19b666101ae56f5a (13.0.2)", "%s",
          bid[0] ? bid : "no exefs/main beside the romfs");
    for (size_t i = 0; bid[0] && i < sizeof kUltExes / sizeof kUltExes[0]; i++)
        if (!strcmp(bid, kUltExes[i].build_id)) {
            d->status = LIB_OK;
            snprintf(d->version, sizeof d->version, "%s", kUltExes[i].version);
            snprintf(d->message, sizeof d->message, "Ultimate %s (by its executable's build id; this data.arc isn't in the known table)",
                     kUltExes[i].version);
            return;
        }
    snprintf(d->version, sizeof d->version, "unknown");
    d->overridable = true;
    // (the card's line says it plainly: the version is the problem, and which one is wanted)
    if (bid[0]) snprintf(d->message, sizeof d->message, "not Ultimate 13.0.2: another version (its executable's build id is %.16s...)", bid);
    else snprintf(d->message, sizeof d->message, "not Ultimate 13.0.2: this data.arc is another version, or a modified copy");
    snprintf(d->hint, sizeof d->hint,
             "the engine reads 13.0.2; 13.0.1 and 13.0.3-13.0.5 play the same (their updates changed amiibo and online play), "
             "earlier versions don't: it is tried anyway, with a warning, and left out if its fighters don't load");
}

// An extracted disc folder: sys/boot.bin (game id, revision) and files/, here or under DATA/. Brawl is read
// from one; Melee's is named and refused (the engine reads Melee's disc image); another game's is not Smash.
static bool detect_brawl_folder(const char *path, LibDetect *d)
{
    static const char *const sub[] = { "", "/DATA" };
    for (int i = 0; i < 2; i++) {
        char p[LIB_PATH_MAX + 32];
        snprintf(p, sizeof p, "%s%s/files", path, sub[i]);
        if (!is_dir(p)) continue;
        u8 b[8];
        snprintf(p, sizeof p, "%s%s/sys/boot.bin", path, sub[i]);
        if (read_head(p, 0, b, sizeof b) != sizeof b) continue;
        NOTE("folder.boot_bin%s = id %.6s, revision %u", sub[i], (const char *)b, (unsigned)b[7]);
        importreport_bytes("sys/boot.bin", 0, b, sizeof b);
        if (!memcmp(b, "GAL", 3)) {
            CHECK(false, "Melee's form", "a plain disc image", "an extracted folder");
            set(d, MGAME_MELEE, LIB_UNSUPPORTED, "Super Smash Bros. Melee", "extracted folder");
            snprintf(d->version, sizeof d->version, "%s 1.%02d", b[3] == 'E' ? "NTSC" : b[3] == 'P' ? "PAL" : b[3] == 'J' ? "NTSC-J" : "?", b[7]);
            snprintf(d->message, sizeof d->message, "Melee %s as an extracted folder: the engine reads Melee's disc image", d->version);
            snprintf(d->hint, sizeof d->hint, "add the NTSC 1.02 disc image (a plain ISO) instead");
            return true;
        }
        if (memcmp(b, "RSB", 3) != 0) continue;
        char id[7];
        memcpy(id, b, 6);
        id[6] = 0;
        int rev = b[7];
        set(d, MGAME_BRAWL, LIB_UNSUPPORTED, "Super Smash Bros. Brawl", "extracted folder");
        CHECK(!strcmp(id, "RSBE01"), "Brawl's game id", "RSBE01 (NTSC-U)", "%s", id);
        CHECK(rev == 2, "disc revision", "2", "%d", rev);
        const char *region = id[3] == 'E' ? "NTSC-U" : id[3] == 'P' ? "PAL" : id[3] == 'J' ? "NTSC-J" : id[3] == 'K' ? "Korea" : "?";
        snprintf(d->version, sizeof d->version, "%s rev %d", region, rev);
        if (strcmp(id, "RSBE01") || rev != 2) {
            snprintf(d->message, sizeof d->message, "Brawl %s: the engine reads the NTSC-U revision 2 game (RSBE01 rev 2)", d->version);
            snprintf(d->hint, sizeof d->hint, "use an RSBE01 revision 2 game");
            d->overridable = !strcmp(id, "RSBE01");
            return true;
        }
        d->status = LIB_OK;
        snprintf(d->message, sizeof d->message, "Brawl NTSC-U revision 2");
        return true;
    }
    return false;
}

// --- entry point -----------------------------------------------------------------------------------

void library_detect(const char *path, LibDetect *d)
{
    memset(d, 0, sizeof *d);
    d->game = -1;
    d->status = LIB_UNRECOGNIZED;
    snprintf(d->open_path, sizeof d->open_path, "%s", path);
    struct stat st;
    if (!path || !*path || stat(path, &st) != 0) {
        CHECK(false, "the source is there", "a file or folder", "not found");
        d->status = LIB_MISSING;
        snprintf(d->message, sizeof d->message, "not found (a drive not connected?)");
        return;
    }
    {   // there but not readable (its permissions, a drive that answers stat but not reads): said as such, not as "not a Smash game"
        bool readable;
        if (S_ISDIR(st.st_mode)) {
            DIR *dd = opendir(path);
            readable = dd != NULL;
            if (dd) closedir(dd);
        } else {
            FILE *f = fopen(path, "rb");
            readable = f != NULL;
            if (f) fclose(f);
        }
        if (!readable) {
            const int e = errno;
            CHECK(false, "the source can be read", "opens", "%s", strerror(e));
            d->status = LIB_MISSING;
            snprintf(d->message, sizeof d->message, "can't be read (%s)", e == EACCES || e == EPERM ? "no permission to read it" : strerror(e));
            snprintf(d->hint, sizeof d->hint, "%s",
                     e == EACCES || e == EPERM ? "let your user account read it (its permissions), then drop it here again"
                                               : "check the drive it is on, then drop it here again");
            return;
        }
    }
    if (S_ISDIR(st.st_mode)) {
        char p[LIB_PATH_MAX + 32];
        NOTE("source = a folder");
        snprintf(p, sizeof p, "%s/data.arc", path);
        if (is_file(p)) {
            detect_ult(p, d);
            snprintf(d->format, sizeof d->format, "romfs folder");
            return;
        }
        snprintf(p, sizeof p, "%s/romfs/data.arc", path);
        if (is_file(p)) {
            detect_ult(p, d);
            snprintf(d->format, sizeof d->format, "romfs folder");
            return;
        }
        if (detect_brawl_folder(path, d)) return;
        if (detect_wiiu_package(path, d)) return;
        if (wiiu_folder(path)) {
            detect_sm4sh(path, "title folders", d);
            return;
        }
        snprintf(d->format, sizeof d->format, "folder");
        CHECK(false, "a game at the folder's top",
              "data.arc or romfs/data.arc (Ultimate), sys/boot.bin + files/ here or under DATA/ (Brawl), title.tmd (a Wii U package), "
              "Wii U titles (meta/meta.xml, <title id>_v<version>/, usr/title/0005000x/, or only title folders)",
              "none of them (see the layout)");
        snprintf(d->message, sizeof d->message, "a folder without a Smash game at its top");
        return;
    }
    u8 h[0x8020];
    memset(h, 0, sizeof h);   // (a short file: what it lacks reads as zeros, in the detectors and in a report's header bytes)
    size_t n = read_head(path, 0, h, sizeof h);
    snprintf(d->format, sizeof d->format, "file");
    NOTE("file.size = %llu", (unsigned long long)st.st_size);
    if (detect_n64(path, h, n, d) || detect_disc(path, h, n, d)) return;
    if (n >= 8 && le32(h) == 0x76543210u && le32(h + 4) == 0xABCDEF98u) {
        detect_ult(path, d);
        return;
    }
    if (n >= 8 && !memcmp(h, "WUX0", 4) && le32(h + 4) == 0x1099D02Eu) {
        detect_wiiu_disc(path, "WUX", d);
        return;
    }
    if (sm4sh_wua_probe(path)) {
        detect_sm4sh(path, "Cemu .wua", d);
        return;
    }
    u8 w[4];
    if ((u64)st.st_size > 0x10004 && read_head(path, 0x10000, w, 4) == 4 && be32(w) == 0xCC549EB9u) {
        detect_wiiu_disc(path, "WUD", d);
        return;
    }
    if (n >= 4 && !memcmp(h, "PFS0", 4)) {
        set(d, -1, LIB_NEEDS_KEYS, "Nintendo Switch package", "NSP");
        NOTE("pfs0.files = %u, pfs0.string_table = %u bytes", (unsigned)le32(h + 4), (unsigned)le32(h + 8));
        CHECK(false, "a form the engine reads", "Ultimate's extracted romfs (data.arc)", "a Switch package (NSP / NSZ: encrypted contents)");
        snprintf(d->message, sizeof d->message, "a Switch package (NSP or NSZ): its contents are encrypted");
        snprintf(d->hint, sizeof d->hint,
                 "the engine doesn't decrypt packages: it reads Ultimate's already-extracted romfs (data.arc, the base game with the "
                 "13.0.2 update applied); add that folder or file");
        return;
    }
    if (n >= 0x104 && !memcmp(h + 0x100, "HEAD", 4)) {
        set(d, -1, LIB_NEEDS_KEYS, "Nintendo Switch cartridge image", "XCI");
        CHECK(false, "a form the engine reads", "Ultimate's extracted romfs (data.arc)", "a Switch cartridge image (XCI / XCZ: encrypted contents)");
        snprintf(d->message, sizeof d->message, "a Switch cartridge image (XCI or XCZ): its contents are encrypted");
        snprintf(d->hint, sizeof d->hint,
                 "the engine doesn't decrypt cartridge images: it reads Ultimate's already-extracted romfs (data.arc, the base game with "
                 "the 13.0.2 update applied); add that folder or file");
        return;
    }
    if (n >= 4 && (!memcmp(h, "PK\x03\x04", 4) || !memcmp(h, "7z\xBC\xAF", 4) || !memcmp(h, "Rar!", 4))) {
        snprintf(d->format, sizeof d->format, "archive");
        CHECK(false, "not an archive", "the game's own file", "%s", h[0] == 'P' ? "zip" : h[0] == '7' ? "7z" : "rar");
        snprintf(d->message, sizeof d->message, "a compressed archive (zip/7z/rar)");
        snprintf(d->hint, sizeof d->hint, "extract it first and add what's inside");
        return;
    }
    if (importreport_active()) {
        u8 w2[4] = { 0 };
        read_head(path, 0x10000, w2, 4);
        CHECK(false, "a format the library knows",
              "an N64 ROM (80371240 / 37804012 / 40123780), a GameCube / Wii disc (c2339f3d at 0x1c / 5d1c9ea3 at 0x18), WIA / RVZ, "
              "WBFS, GCZ, CISO, data.arc (76543210 abcdef98), WUX, .wua, WUD (cc549eb9 at 0x10000), PFS0, XCI (HEAD at 0x100), an archive",
              "%08x %08x at 0, %08x at 0x18, %08x at 0x1c, %08x at 0x100, %08x at 0x10000", (unsigned)be32(h), (unsigned)be32(h + 4),
              (unsigned)be32(h + 0x18), (unsigned)be32(h + 0x1C), (unsigned)be32(h + 0x100), (unsigned)be32(w2));
        importreport_bytes("the file's first bytes", 0, h, n < 0x20 ? n : 0x20);
    }
    if (st.st_size == 0) snprintf(d->message, sizeof d->message, "an empty file (0 bytes)");
    else snprintf(d->message, sizeof d->message, "not a Smash game this engine knows");
}
