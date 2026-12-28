# Game data formats and versions: what the library reads

What a player may have for each game, how the engine's game library (`engine/frontend/libdetect.c`,
`library.c`, FRONTEND §3.8 "Game library") treats it, and what supporting the rest would take. Game data
always comes from the player's own already-extracted files; this note describes formats by their structure
and common file extensions only. Encrypted containers stay unsupported: the engine has no key handling, and
for those the job is a clear message (`LIB_NEEDS_KEYS`), not support.

Written 2026-12-23 (IMPORT-AUDIT). Claims: `ssb64.rom.us-crc`, `melee.disc.dol-crc`, `sm4sh.version.titles`,
`ult.version.list`, `ult.lua.nro-source` (research/<game>/claims.toml).

Status words: **supported** (detected and read), **named** (detected, refused with a message and a hint),
**overridable** (refused by default; a library.txt line `accept<TAB>path` accepts it, and Ultimate's is always tried, with a warning), **not detected** (falls
through to "not a Smash game this engine knows").

## Summary

| Game | Supported | Named / overridable | Not detected |
|---|---|---|---|
| SSB64 | US 1.0 ROM, 16 MB, in z64 / v64 / n64 byte order, any extension | Japan / Europe / Australia ROMs (named); a resized ROM (named: Remix and other hacks); a 16 MB US ROM whose header CRCs differ (overridable, new) | a ROM inside an archive (named as an archive) |
| Melee | plain GameCube disc image (ISO / GCM, scrubbed or trimmed), GALE01 revision 2 with 1.02's main.dol | 1.00 / 1.01 (overridable); 1.02 with another main.dol (overridable, new); PAL, NTSC-J (named); CISO, WIA, RVZ (named, convert to ISO); GCZ (named, game unknown); NKit (named); an extracted Melee folder (named, new) | TGC, split images |
| Brawl | an extracted game partition folder (`sys/boot.bin` + `files/`, at the top or under `DATA/`), RSBE01 revision 2 | revisions 0 / 1 (overridable); PAL, NTSC-J, Korea (named); disc images in ISO, WBFS, CISO, WIA, RVZ, NKit (named: the engine reads the folder) | split ISO / WBFS parts |
| Smash 4 | a `.wua` archive; folders of extracted titles (`code/ content/ meta/`): an mlc01 tree, its `usr/title`, `<title id>_v<version>` folders, one title, or a folder of nothing but title folders under other names (new); base v16 + update v304 (1.1.7) + DLC | base only or an older update (needs update); EU / JP at v304 (overridable); WUD / WUX disc images (named); an installable title package, `title.tmd` + encrypted `.app` files (named, needs keys, new); an update or DLC title without its base game (named, new) | |
| Ultimate | an extracted romfs (`data.arc`, or a folder holding it or `romfs/data.arc`) of the base game with the 13.0.2 update applied | another data.arc (overridable, and tried with a warning: other 13.0.x, older versions, a base-only romfs; left out when its kind table or fighters don't fit); NSP / NSZ, XCI / XCZ (named, needs keys) | NCA files (their headers are encrypted), a bare exefs folder |

## SSB64 (N64)

**Formats.** A cartridge image is 8..64 MB (SSB64: exactly 16 MB, 128 Mbit). Three byte orders exist,
told apart by the first word: big-endian "z64" (`80 37 12 40`), 16-bit-swapped "v64" (`37 80 40 12`) and
little-endian-word "n64" (`40 12 37 80`); extensions (.z64, .v64, .n64, .rom, .bin) are not reliable, so the
library reads the magic. N64 images carry no copier header (unlike SNES). The internal header gives the
game code at 0x3B (`NAL` + region: E US, J Japan, P Europe, U Australia), the version byte at 0x3F and two
checksums (CRC1, CRC2 at 0x10 / 0x14) over the boot-checked region.

**Versions.** One release per region, each version 0 (no revisions): NALJ (Japan, 1999-01), NALE (US,
1999-04), NALP (Europe), NALU (Australia). The decomp matches US only, and the engine's file table address
(`lLBRelocTableAddr`) is US's.

**What the engine does.** `detect_n64` and `ssb64_rom_open` normalise every byte order. US 1.0 at 16 MB with
the US header CRCs (`916B8B5B 780B85A4`, claim ssb64.rom.us-crc) is OK. New 2026-12-23: a 16 MB US ROM with
other CRCs (a re-signed hack, a translation patch) is "a modified US ROM", overridable (before, it was
accepted as US 1.0). A resized ROM (Smash Remix and other expanded hacks) is named and not overridable: its file table is
elsewhere. Other regions are named with "use the US ROM".

**Risks.** A hack that keeps the size and does not re-sign its header passes as US 1.0 (the CRCs only cover the
first megabyte after the boot code); a full-file hash would catch it at ~30 ms a start. Supporting JP would
mean the JP decomp's addresses (`smashbrothers.jp.yaml` exists in the decomp) and a second file-table address:
moderate work, and the JP rules differ (hitlag +4: claim ssb64.hitlag).

## Melee (GameCube)

**Formats.** The plain disc image (.iso / .gcm) is 1,459,978,240 bytes; "scrubbed" images zero the padding
and "trimmed" ones drop the tail, both still plain. The disc header holds the game id at 0 (`GALE01`), the
revision byte at 7, the GameCube magic `C2339F3D` at 0x1C, and at 0x420 / 0x424 the offsets of main.dol and
the file table. Compressed or repacked forms: CISO (a 0x8000-byte block map, then the blocks; the first block,
the disc header, is always present), GCZ (magic `B10BC001` little-endian; zlib blocks behind an offset table:
the header is compressed, so the game can't be named), WIA and RVZ (magic `WIA\1` / `RVZ\1`; the disc header
copied in header 2 at 0x58; groups compressed with bzip2 / LZMA / zstd, RVZ also storing the padding as a
generator seed instead of bytes), NKit (a repacked ISO, or GCZ, with `NKIT` at 0x200, its padding removed and
its size changed), TGC (an image embedded in another disc). An extracted disc folder has `sys/`
(boot.bin, bi2.bin, apploader.img, main.dol, fst.bin) and `files/`.

**Versions.** GALE01 revisions 0, 1, 2 (NTSC 1.00, 1.01, 1.02; 1.02 is the decomp's and the competitive
standard), GALJ01 (NTSC-J) and GALP01 (PAL: another frame rate and balance), each with revisions of its own. The
same 1.02 disc header is also kept by mod builds, which change the executable and files.

**What the engine does.** A plain image of GALE01 rev 2 whose main.dol is 1.02's (size 0x4385E0, CRC-32
`C3784C3E`, claim melee.disc.dol-crc; ~10 ms to check) is OK. New: another executable under the 1.02 header
is "Melee NTSC 1.02 with a modified executable", overridable. 1.00 / 1.01 are overridable: the data files
mostly agree, and the engine's few reads from main.dol (`melee_audio.c`, `melee_vfx.c`: the floor material
table at 1.02's 0x803BF248) check the row's kind before using it, so on an older DOL they find nothing rather
than misreading. PAL and NTSC-J are named, not overridable. CISO / WIA / RVZ show the game and version and ask
for a plain ISO; GCZ is named without the game; NKit asks for a full image. New: an extracted Melee folder is
named ("the engine reads Melee's disc image") instead of being searched as a folder of games and reported as
nothing.

**What it would take.**
- CISO: small (read the block map, translate offsets in `melee_iso.c`'s reads): ~80 lines, low risk; test with a
  synthetic CISO built from a synthetic ISO.
- GCZ: moderate (zlib per block, an offset table; zlib is already linked for Smash 4): ~150 lines, low risk.
- WIA / RVZ: large (group tables, zstd / LZMA / bzip2, RVZ's packed padding; the files never need the padding,
  so the generator can be skipped by writing zeros): ~400 lines plus LZMA and bzip2 decoders the engine
  lacks; RVZ with zstd only would cover the common case. Medium risk; testable on the player's ISO converted
  to RVZ in scratch.
- An extracted folder: a second backend for `GcIso` (files by path under `files/`, main.dol from `sys/`), as
  `brawl_disc.c` has; ~120 lines; the import cache's source identity would come from `sys/main.dol` +
  `sys/fst.bin` as Brawl's does.
- PAL: its own data and balance; not a reader question.

## Brawl (Wii)

**Formats.** A Wii disc image (.iso, 4.7 or 8.5 GB; Brawl is dual-layer, 7.9 GB) is encrypted per partition
(the disc header at 0 is plain: game id `RSBE01`, revision at 7, Wii magic `5D1C9EA3` at 0x18; the partition
table at 0x40000). Containers: WBFS (magic `WBFS`, sector size 2^byte 8, usually 512; the disc header opens
the second sector; unused blocks dropped), CISO, WIA / RVZ (which can store the partitions decrypted inside),
NKit, and FAT32 splits (`.wbf1`, `.part0.iso`). An extracted game partition is `sys/` (boot.bin, bi2.bin,
apploader.img, main.dol, fst.bin) + `files/`, often inside a `DATA/` folder beside `UPDATE/` (and a
`disc/` header folder in some layouts).

**Versions.** RSBE01 revisions 0, 1, 2 (NTSC-U; rev 2 is the decomp-free engine's reference), RSBP01 (PAL),
RSBJ01 (NTSC-J), RSBK01 (Korea).

**What the engine does.** Supported: the extracted folder (`brawl_disc.c`, case-insensitive paths), RSBE01
rev 2; revs 0 / 1 overridable (the engine's one main.dol read, `brawl_model.c`'s costume table at 0x800AF93C,
checks the instruction pattern first). Every disc image or container is named with the game and version and
"the engine reads an extracted game folder". A folder holding `DATA/` is accepted; a folder whose partition
folder has another name is found by the library's one-level search. The hints say what the engine reads, not
how a disc is extracted (changed 2026-12-23: they used to point at the emulator's extraction).

**What it would take.** Reading a Wii disc image directly needs the partition's decryption, which the engine
will not do: refused by design. A WIA / RVZ that stores the partition already decrypted could in principle be
read (its "partition data" groups are plain after decompression), but the container also hashes and
re-encrypts on export, and a reader that only handles the decrypted-storage case is a large job for little:
not planned.

## Smash 4 (Wii U)

**Formats.** Disc images: WUD (25 GB, no magic; the partition table's signature `CC549EB9` at 0x10000)
and WUX (a deduplicated WUD: magic `WUX0` + `1099D02E`), both encrypted. Installable title packages: a folder
of `title.tmd` (plain: title id at 0x18C, version at 0x1DC), `title.tik` and encrypted `.app` contents (+
`.h3` hash files), one folder per title. Extracted titles: `code/` (app.xml: the title id and version, the version
in hex; cos.xml, the .rpx), `content/` and `meta/` (meta.xml: the HOME Menu's names and icons, with an id and version
too, but an update's meta.xml can carry the base game's id: app.xml's is the one read; claim sm4sh.fmt.title-folders), one folder per title: an emulator's install tree
`mlc01/usr/title/0005000{0,e,c}/<low id>/`, or loose folders under any names. The `.wua` archive (ZArchive:
zstd blocks, a file tree, a footer magic; claim sm4sh.fmt.wua) packs extracted titles as
`<title id>_v<version>/` root folders.

**Titles and overlay.** Base game `00050000-10144F00` (US), `-10145000` (Europe), `-10110E00` (Japan);
update `0005000E-` and DLC `0005000C-` with the same low half (claim sm4sh.version.titles). The update does
not replace the base's archive: it adds `content/patch/` (a patchlist of 0x80-byte paths and packs) that
overrides files of the base's `content/` (dt / ls / resource), and the DLC fighters' data ships in the update;
`sm4sh_fs.c` overlays them (claim sm4sh.fmt.patch).

**Versions.** Base 1.0.0 (v16 on the player's US copy); updates 1.0.1, 1.0.2, 1.0.6, 1.0.7, 1.0.8, 1.0.9,
1.1.0 .. 1.1.7 (Wii U list; no 1.0.3 .. 1.0.5), the last balance change 1.1.6, the final 1.1.7 = v304 (amiibo
only). DLC fighters from 1.0.6 (Mewtwo) to 1.1.4 (Bayonetta, Corrin). The title versions of the updates between
are not checked: the library now shows them as "v<number>" (its earlier table guessed 16 a release, which
the release list contradicts).

**What the engine does.** `.wua` and extracted titles are read; base + v304 US is OK (with or without the DLC
title); base alone or an older update: "needs update 1.1.7 (v304)"; EU / JP at v304 overridable. New
2026-12-23:
- `sm4sh_open` refuses any effective version but v16 (base only, which the probe traces also cover) and
  v304, so `--sm4sh-wua` / `$SM4SH_WUA` can't open an in-between update with the 1.1.7 tables (before, only
  the importer tool warned).
- With several base titles in one tree (an mlc01 holding other games), Smash 4's is opened (before: the first
  one read, which could be another game's, and the source showed as "not Smash 4").
- A folder of nothing but title folders under other names is detected as one source (before, the library
  searched it and added the base and the update as two sources, the base showing "needs update" and the
  update "not a Smash game").
- `usr/title` itself (and an mlc01's `usr`) is accepted.
- An update or DLC title alone: "Smash 4's update title ... without its base game" instead of "not a Smash
  game".
- An installable title package (`title.tmd` + `.app`): "a Smash 4 Wii U title package (...): its contents are
  encrypted" (needs keys) instead of "a folder without a Smash game".
- WUD / WUX messages say what the engine reads instead of how to convert.

**Version risks.** The engine's tables are v16's and v304's: kind tables by fighter_param.bin's entry count
(58 / 65), fighter_param.bin field numbers (360 / 354 fields: `SM4SH_FP_FLIP` 296 / 289, `sm4sh_match.c`
picks by count), the MSC common library size (`SM4SH_MSC_COMMON` 2239) and every `// ref: msc script_N` number,
the probe layout (`probes/cemu/sm4sh_layout.h`, v16 and v304 executables). An update from 1.1.4 on has 65
entries and would have passed the kind check with possibly other field numbers and script numbers: now refused
by version. Supporting another update: its fighter_param field map and MSC script numbering checked, its kind
table (by entry count it may collide with v304's), and traces recorded on it; per version a few days, and the
balance differs anyway. EU / JP 1.1.7: the same data layout is likely (same version number), only regional
files differ: low risk, left overridable.

## Ultimate (Switch)

**Formats.** Packages: NSP (a PFS0 container of NCAs; NSZ is the same container with compressed NCZ
contents), XCI (a cartridge image: `HEAD` at 0x100; XCZ compressed). NCAs are encrypted (no plain magic).
Extracted: the game's romfs (one file that matters, `data.arc`, 17.6 GB on 13.0.2; magic `76543210 ABCDEF98`
little-endian at 0) and its exefs (`main`, an NSO: `NSO0`, build id at 0x40; `sdk`, `subsdk*`, `rtld`,
`main.npdm`). An update's own romfs is a patch against the base's and is not a usable data.arc alone: the
usable romfs is the base with the update applied. data.arc holds the files by hash40 path (with `stream:/`
songs and movies and `prebuilt:/nro/release/lua2cpp_*.nro`, the fighters' status code modules).

**Versions.** 1.0.0 (2018-12) .. 12.0.0 (2021-06), 13.0.0 (2021-10: Sora), 13.0.1 (2021-12: the last
balance changes), 13.0.2 (2024-02: Sora amiibo only), 13.0.3 (2024-10: an online fix), 13.0.4 (2025-06:
Mii thumbnails, an online fix), 13.0.5 (2026-09: an online fix; claim ult.version.list). So 13.0.1 .. 13.0.5
share 13.0.2's fighters and balance by the release notes.

**What the engine does.** A data.arc (or the folder holding it, or `romfs/data.arc`) is OK when its sampled
fingerprint is 13.0.2's patched romfs (`kUltArcs`) or an exefs `main` beside it has 13.0.2's build id
(`kUltExes`); anything else is overridable with a hint that now says which versions play the same. NSP / NSZ
and XCI / XCZ are named (needs keys); their hints say what the engine reads (they named a tool before:
removed 2026-12-23).

**Version dependencies, and what each does on another version:**
- Fighter kinds: `ult_fighters.h`'s 13.0.2 table, checked against the archive's `fighter_param_table` at
  content load (`fsession.c`): a different table leaves Ultimate out of the content, with a log line (the
  library then shows "opened, but no fighter and stage of it load"). Safe; the message could name the
  version (left: the check runs after the import).
- Params, motions, scripts: read from the archive by hash40 path: they follow the copy (13.0.0 and older
  would play their own balance against 13.0.2's traces).
- The status code: the lua2cpp modules, run on the interpreter, from the archive (new: before, only from a
  developer's dump folder; see below), with natives bound by symbol name: they follow the copy. The lua
  constants' names by index come from the copy's own lua2cpp_common.nro (`ultx consts`, since 2026-12-26: the
  keys are read from the module, so the table follows the copy), their values from lua_const.rs (bundled,
  `data/ultimate_labels/`), whose values an older copy may number differently (unchecked; an interpreter run on
  such a copy could misbehave without an error). Detection: the
  version gate is the data.arc fingerprint, which is only overridable, so an accepted old copy is the player's
  explicit choice.
- The executable: `ult_exefs.c` reads the particle curl-noise table at 13.0.2's address and checks its CRC-32:
  another executable is refused, not misread (presentation only). The Kirby copy-hat table is names only.
- ACMD: `ultx acmd` extracts from the copy's own modules (stamped with the archive's fingerprint).
- Not checked: whether 13.0.3+ change data.arc at all; if they don't, their romfs matches 13.0.2's fingerprint
  and is accepted outright, which is right.

**Fixed 2026-12-23.** The status interpreter read its modules only from `ULT_NRO_DIR` (default a developer's
`~/emulator_codebases/dumps/ultimate_13.0.2/nro`), and its label lists from a developer drive when
`ULT_LABELS_DIR` was unset: on a player's machine every interpreted fighter failed to load ("ult_lua: cannot
read ...") and fell back to its hand port where it has one. `load_nro` now falls back to
`prebuilt:/nro/release/<module>` in the opened data.arc (through the extraction cache, `ult_fs.c` gaining the
`prebuilt:/` prefix: cache name `prebuilt/...`), and the labels to the directory `ult_open` used. The 98
modules in data.arc are byte-identical to the dump's (claim ult.lua.nro-source); 158 interpreted scenarios gave
identical traces from either source.

**What it would take.** Another 13.0.x: add its data.arc fingerprint (and its exefs build id) to the tables
after the trace suite passes on it: low risk, a day with the copy. 13.0.0 and earlier: the kind table (Sora
missing before 13.0.0), the lua constants of that version, and its own traces: large, and each balance patch
is a different game. Reading packages directly: never (decryption).

## Other inputs

zip / 7z / rar are named ("extract it first"); a folder that is not a game is searched one level deep (every
game in it is added, the rest dropped); a missing path is "not found (a drive not connected?)".

## Left

- Melee containers (CISO, GCZ, RVZ) and an extracted Melee folder, read directly (sizes above).
- A full-file hash for SSB64 (the same-size, un-resigned hack case) and a Brawl main.dol check (no decomp hash
  to check against: it would be the player's copy's).
- Ultimate: name the version when the kind table check leaves the game out (the library's message is the
  generic "no fighter and stage of it load"); fingerprints of other 13.0.x copies when one is available.
- Smash 4: the title versions of the updates between 1.0.0 and 1.1.7 (only needed for nicer messages).

## Reading an import report

Added 2026-12-23 (IMPORT-LOG; FRONTEND "Import reports"). A failed or partial import writes
`<cache>/import_reports/<date>_<game>_<hash>.txt`; what to ask a player for is that file (the games page's IMPORT REPORTS button
opens the folder; SEND REPORT includes the newest three). Nothing else is needed: no screenshots, no paths, no copies of their files.

How to read it, top to bottom:
1. **outcome / means**: the kind (failed, accepted although unverified, partly usable, crashed) and the library's status word.
   "needs keys" is expected for packages and needs no fix unless the game or package type is wrong.
2. **[app]**: the build and git revision (is it older than the fix you're thinking of?), the platform, and `detection N`
   (`LIBDETECT_VERSION`: which rules refused it; bump it with every detection change).
3. **[source]**: name, kind, size and date; for a folder the layout detection looked at. Most folder problems are here: a
   partition folder under another name, an update title beside the base under an unexpected parent, a romfs without `data.arc`.
4. **[what detection read]** and **[header bytes]**: the parsed ids and versions. Compare them with the tables in this note: a new
   revision byte, a title version between v16 and v304, a data.arc fingerprint not in `kUltArcs`, an exefs build id not in
   `kUltExes`. For an unknown file, the first 0x20 bytes and the format probes' found values say what container it is.
5. **[checks]**: every check in order with expected and found; "first failed" is the one that decided. A check that passed but
   shouldn't have (or failed but shouldn't have) is a detection bug: fix it in `libdetect.c` and add the case to
   `frontend_library` part 1 as a synthetic header.
6. **[steps]**, **[result]**, **[app log]**: for an error after detection (an opener, `ultprep`, the content checks), the error
   text and the log lines name the file or table that failed.

Adding a version from a report: for Ultimate, a 13.0.x data.arc's fingerprint and its exefs build id go into `kUltArcs` /
`kUltExes` once the trace suite passes on that copy (the report gives both values, but a fingerprint alone is not a reason to
accept a copy). For Smash 4, a title version between v16 and v304 needs the work in "Version risks" above. A report comparing a
working copy (`SM_IMPORT_REPORT=all`) with a failing one shows which value differs.
