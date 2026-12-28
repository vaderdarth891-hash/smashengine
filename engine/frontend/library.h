// library.h — the game library (FRONTEND §3.8 "Game library", §3.10): the user's game sources, what each one
// is, and importing them. Two layers:
//   - the shell's seam (the first section): the four functions and LibraryEntry the shell's library panel
//     (app/shell.c) and the window's drag-and-drop use; one entry per game in ManifestGame order, then the
//     sources that aren't a usable game (unrecognized, needing keys or an update, ...);
//   - the backend's (the rest): sources with ids, detection (libdetect.c), import jobs, the app's hooks.
//
// A source is a file or folder the user dropped (or named on the command line): an SSB64 ROM, a Melee or
// Brawl disc, Smash 4's Cemu archive / disc image / title folders, Ultimate's data.arc (or the romfs folder
// holding it). What it is comes from its content, never its extension (library_detect). The
// list persists in a small text file (library_init's path: the app keeps it next to its settings) holding
// paths only; everything else is detected again at start.
//
// Status (LibraryStatus): OK sources feed the content; one source per game is `active` (the first OK
// one; others wait as standby). A source that isn't usable says why in `message` and what to do in `hint`
// (another version, keys, the Smash 4 update, a container to convert), and, where a copy only differs by
// version, the user may accept it anyway (library_accept).
//
// Importing runs off the main thread (the app's importer threads, library_set_runner): detection, then
// the game's first-run preparation (Ultimate: the community label lists and the move scripts from its
// code modules, `ultx acmd`), opening it, and its part of the session content (session_content_part_load:
// per-fighter availability). The main thread only calls library_poll, which publishes finished work. A newly
// imported game reaches the session at its next character select, locally at once and in netplay through
// the synced content-change barrier (netplay.h), never during a match.
//
// Threads: every function here is for the main thread, except library_job_run (a worker's). Entries are
// snapshots (copies), so the panel never holds a pointer into the library.
#pragma once
#include "manifest.h"
#include "sm_types.h"

// --- the shell's seam -------------------------------------------------------------------------------------

typedef enum LibraryState {
    LIB_ABSENT,      // no image where it's expected
    LIB_FOUND,       // an image is there but isn't in play (not in this run's --games, a standby copy, or one
                     // whose version the engine hasn't verified: `overridable`)
    LIB_READY,       // open: its content is in play
    LIB_BUSY,        // an import or preparation is running (progress, detail)
    LIB_FAILED,      // the last import failed, or the copy can't be used (detail and hint say why)
} LibraryState;

typedef struct LibraryEntry {
    s32 game;             // ManifestGame, -1 for an image not identified yet
    LibraryState state;
    char title[48];       // "SUPER SMASH BROS. MELEE"
    char version[32];     // "NTSC 1.02", empty when unknown
    char source[512];     // the image's path (or folder)
    char detail[96];      // a status line: "importing fighters 12/33", the error, empty
    f32 progress;         // 0..1 while LIB_BUSY, else negative
    // (the backend's additions)
    char hint[192];       // what to do about it: another version, keys, the update, converting; "" when nothing
    char report[64];      // the import report saved for its last import (importreport.h; a name in importreport_dir), ""
    u32 id;               // its source's id (library_source_find, library_accept, library_remove), 0 for a placeholder
    s32 nfighters, navailable;   // the game's fighters the engine knows / this copy has (0 before import)
    bool overridable;     // library_accept(id) would put an unverified version in play
} LibraryEntry;

#define LIBRARY_MAX 16

// Every game in ManifestGame order (its active source, else its best other one, else a LIB_ABSENT
// placeholder with where the image is expected), then the sources that aren't a game in play. Returns the count.
s32 library_list(LibraryEntry *out, s32 cap);
// Bumps whenever library_list's answer changes, so a panel can re-read only then.
u32 library_revision(void);
// Start importing a dropped file or folder. False (with a reason) when it can't start; otherwise the
// entry shows LIB_BUSY and then its outcome.
bool library_import(const char *path, char *err, size_t errlen);
// Once per frame on the main thread: progress, finished imports.
void library_poll(void);

// --- the backend -----------------------------------------------------------------------------------------

typedef enum LibraryStatus {
    LIB_OK,                 // usable: its game is in the content (active) or waits as standby
    LIB_CHECKING,           // just dropped: being detected
    LIB_IMPORTING,          // being prepared / opened (progress, step)
    LIB_NEEDS_KEYS,         // a packaged or encrypted image the engine does not read (Switch packages and cartridges, Wii U title packages)
    LIB_NEEDS_UPDATE,       // Smash 4 without the 1.1.7 update (v304), which also carries the DLC fighters
    LIB_UNSUPPORTED,        // a version, region or container the engine doesn't read (see hint)
    LIB_MISSING,            // the file or folder isn't there (a drive not mounted)
    LIB_UNRECOGNIZED,       // not a Smash game
    LIB_ERROR,              // it failed to open or prepare (message says why)
    LIB_STATUS_COUNT
} LibraryStatus;
extern const char *const kLibraryStatusNames[LIB_STATUS_COUNT];   // "ok", "checking", "importing", ...

#define LIB_PATH_MAX 1024

typedef struct LibrarySource {
    u32 id;                       // stable for the program's run
    char path[LIB_PATH_MAX];      // as dropped / saved
    s32 game;                     // ManifestGame, -1 when not (yet) known
    LibraryStatus status;
    bool active;                  // this source feeds its game's content
    bool external;                // from the command line or an environment variable (not saved)
    bool accepted;                // the user accepted an unverified version (library_accept)
    bool overridable;             // library_accept would make it usable
    bool unverified;              // in play although its version isn't verified (accepted, or Ultimate's: always tried, with a warning)
    char title[48];               // "Super Smash Bros. Melee"
    char version[48];             // "NTSC 1.02", "1.1.7 (v304)", "13.0.2", "US 1.0", "v0.9.6"
    char format[32];              // "ISO", "z64 ROM", "Cemu .wua", "data.arc", "folder"
    char message[256];            // one line: what it is, or what's wrong
    char hint[256];               // what to do about it ("" when nothing)
    f32 progress;                 // 0..1 while CHECKING / IMPORTING (-1 unknown), else 1
    char step[96];                // the current step ("extracting move scripts 37/99: fox")
    s32 nfighters, navailable;    // the game's fighters the engine knows / this copy has (0 before import)
    char report[64];              // its last import's report (importreport.h: a file name in importreport_dir), "" none
} LibrarySource;

typedef struct LibraryFighter {
    s32 fighter;                  // manifest index (canonical id), -1
    s32 kind;                     // the game's own fighter kind
    char name[40];
    bool available;               // this copy has its data (else its cell is hidden)
    bool runnable;                // the engine runs it (SessionFighter.ok)
} LibraryFighter;

// --- the sources (the panel's richer view, smlibrary, the tests) -------------------------------------------
// Sources in the order they were added. False past the end.
s32 library_count(void);
bool library_source_at(s32 index, LibrarySource *out);
bool library_source_find(u32 id, LibrarySource *out);
// A file or folder to add (library_import's backend): queued for detection and import, returns its source's id
// (an existing source's if the path is already there). A folder that isn't itself a game is searched one level deep and
// every game in it is added (returns the first; 0 and err when nothing in it is a game).
u32 library_add(const char *path, char *err, size_t errlen);
// Forget a source (saved list too). Its game stays open until the program restarts (a running session
// keeps its content); another source of the same game becomes active at the next start.
bool library_remove(u32 id);
// Called from library_pump (main thread) with the id of each entry that changed.
typedef void (*LibraryListener)(void *user, u32 id);
void library_set_listener(LibraryListener fn, void *user);

// --- the app's API ----------------------------------------------------------------------------------
// Load the saved list (path: a text file; NULL keeps it in memory only) and detect every entry
// (synchronously: headers only). The manifest names fighters in library_fighters.
void library_init(const char *list_path, const Manifest *m);
void library_shutdown(void);
// Main thread: publish finished jobs, call the listener (library_poll does this once a frame). Returns true
// when a game's content part changed; library_poll keeps that for
// library_take_content_change.
bool library_pump(void);
// Whether a game's content part changed since the last call (the app's local content follows: libjobs.c).
bool library_take_content_change(void);
// Ask for a content change without a library one (a content rule changed, such as the character select's layout:
// the app's content flags): library_take_content_change reports it once.
void library_request_content_change(void);
// The path of the active OK source of a game (gamedata's default when no flag or variable names one),
// NULL if none.
const char *library_active_path(s32 game);
// The start-up path's alternative to opening a game itself: its active source's import job is queued (the game is prepared and
// opened there, its progress on the card; its part arrives as any import's). For Ultimate when its preparation must run first
// (ultprep_needed), so the shell doesn't hold its start for it. False when there's no such source (or a job is already on it).
bool library_open_later(s32 game);
const char *library_list_path(void);   // the list file library_init read (NULL: none)
// A game the app opened from the command line or the environment: shown as an external entry.
void library_note_external(s32 game, const char *path);
// A source's game is open and its content part published (the app's synchronous start-up path).
void library_mark_open(s32 game);

// Where jobs run. The app submits each to its importer (lock domain SM_LOCK_LIBRARY_JOBS, so one at a
// time; the job takes its game's lock itself where it opens the game); library_job_run on a worker, library_job_done on the main
// thread afterwards (importer_pump). Without a runner (tools, tests) jobs run inline in library_pump.
typedef struct LibraryJob LibraryJob;
typedef void (*LibrarySubmitFn)(void *user, LibraryJob *job);
void library_set_runner(LibrarySubmitFn submit, void *user);
void library_job_run(LibraryJob *job);
void library_job_done(LibraryJob *job);
// Block until no job is queued or running (tools and tests; pumps meanwhile). False on timeout.
bool library_wait_idle(f64 timeout_ms);

// --- detection (libdetect.c) ------------------------------------------------------------------------
// The detection rules' version, printed in import reports (importreport.h): bump it when a detector's checks or
// tables change (a new known copy, a new format), so a report says which rules refused a copy.
#define LIBDETECT_VERSION 3   // 3: cut-short copies (an N64 ROM under 16 MB, a disc image or data.arc whose tables pass its end), unreadable sources, empty files
typedef struct LibDetect {
    s32 game;                     // ManifestGame, -1
    LibraryStatus status;         // LIB_OK: a supported copy (CHECKING/IMPORTING are never returned)
    bool overridable;             // an unverified version library_accept may allow
    char title[48], version[48], format[32], message[256], hint[256];
    char open_path[LIB_PATH_MAX]; // what gamedata opens (data.arc inside a romfs folder)
    u64 fingerprint;              // sm_cache_fingerprint_file of the main file (0: not computed)
} LibDetect;
// What a file or folder is, from its content: headers and, where they don't tell, a sampled fingerprint
// against a small table of known-good copies. Encrypted images are named from their plain headers only (the
// engine handles no keys). Formats and versions: research/import/formats.md.
void library_detect(const char *path, LibDetect *d);
