// audio.c — the frontend's sound (see audio.h).
#include "audio.h"
#include "au_own.h"
#include "audioown.h"
#include "challenger.h"
#include "loadtrace.h"

#include <SDL3/SDL.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "assetcache.h"
#include "gamedata.h"
#include "manifest.h"
#include "sm_cache.h"
#include "au_clip.h"
#include "nightbeat.h"
#include "nightpool.h"
#include "nightplaylist.h"
#include "nightvar.h"
#include "sm_path.h"
#include "au_game.h"
#include "au_label.h"
#include "au_mix.h"
#include "au_musnorm.h"
#include "brawl_audio.h"
#include "rhythm_take.h"
#include "melee_audio.h"
#include "resmusic.h"
#include "themesnd.h"
#include "uiplayer.h"
#include "melee_stage.h"
#include "sm4sh_audio.h"
#include "sm_lock.h"
#include "mlgcine.h"
#include "narrator.h"
#include "mlg_victor.h"
#include "weeb_victor.h"
#include <math.h>
#include "stutter.h"
#include "cinesync.h"
#include "ssb64_audio.h"
#include "ult_audio.h"
#include "mlgdirector.h"
#include "packplay.h"
#include "shellsong.h"
#include "tvchan.h"
#include "uisfx.h"
#include "sm_xhit.h"
#include "melee_sound.h"
#include "ssb64_sound.h"
#include "brawl_sound.h"
#include "sm4sh_sound.h"
#include "ult_sound.h"

#define NARRATOR_PACK_DUCK 0.5F   // the pack's event cues while the theme's narrator speaks (-6 dB, eased over ~150 ms)
#define QUEUE_FRAMES (AU_RATE / 20)   // ~50 ms queued ahead: the output latency
#define QUEUE_CINE_FRAMES (AU_RATE * 3 / 20)   // ~150 ms while a cinematic's song is all there is to hear: a slow frame doesn't empty the queue

static bool s_tt_quiet;   // the timing test: the games' own stage music stays off (app_audio_tt_quiet)
static s32 s_nv_narr = -1;   // the night narration (app_audio_night_narration): -1 the default (app_audio_victory_narrator_default), 0 off, 1 on

typedef struct ShapeOf { u32 cause, delay, hold, len, anchor, trim, skip; f32 gain; u64 note, first; } ShapeOf;
static void shape_voice(struct AppAudio *a, ShapeOf *s, AuVoice *v);

struct AppAudio {
    SDL_AudioStream *stream;
    bool ready;
    AuMixer mix;
    FxQueue fx;
    AuGame game[SM_GAME_COUNT];       // the match's adapters by GameId (self NULL = none)
    MeleeAudio *melee;
    Ssb64Audio *ssb64;
    BrawlAudio *brawl;
    Sm4shAudio *sm4sh;
    UltAudio *ult;
    FSession *session;                // whose hooks point here
    bool have_match;
    u32 deferred;                     // the match's adapters still to build, a bit per GameId: their game's importer lock was busy
    u64 defer_since_ns;               // when the match's build began (past DEFER_BLOCK_NS the rest wait for the lock, as before)
    // Ultimate's files fetched into the import cache ahead of its adapter's build, on a thread of its own (ult_audio_prefetch:
    // a cold cache's files are an ultx run each, 43 s of them on the main thread on a PC reading its games from a USB drive)
    SDL_Thread *ult_pf;               // the prefetch running or not yet joined (NULL none)
    SDL_AtomicInt ult_pf_done;        // 1 once it has returned
    bool ult_pf_mine;                 // it is this match's (one left from a match dropped while it ran isn't)
    bool ult_pf_ok;                   // this match's files are fetched: the build reads the cache
    u64 ult_pf_ns;                    // when it started
    AuSetup ult_pf_setup;             // its own copy of the setup, its strings below
    char ult_pf_stage[64], ult_pf_song[96];
    char ult_pf_songs[AU_SETUP_SONGS][RM_ID];   // its songs_ahead (the results screen's jingles and theme)
    bool results_quiet;               // the match's music stopped for its results screen
    // The victory screen's music (resmusic.h): the winner's jingle, then the game's results theme, from the adapter of the winner's
    // game. Presentation only: keyed off the synced winner and the results tick; never hashed.
    ResMusic resm;
    bool resm_tried, resm_ok;         // the table (data/victory/themes.toml) was read / parsed
    struct {
        bool known;                   // the cue below was worked out for results screen `match`
        u32 match;                    // FsState.match_count it is for
        ResCue cue;
        bool valid;                   // there is something to play and an adapter that can
        u32 start;                    // the results tick it starts at
        bool started;
        RmPhase phase;                // what plays now
        u32 phase_at;                 // the results tick it began at
    } rc;
    // The night victory screen's narrator (night_voice): Fred's lines (data/victory/voice/<voice>/, tools/voice/render_voice.py)
    struct {
        bool known;                   // worked out for results screen `match`
        u32 match;
        Narrator *n;                  // whose clips (the theme's narrator, else the night screen's own voice: night_nar)
        bool has_lead, has_name;
        char id[48];                  // the winner's fighter id
        u32 lead_voice, name_voice;   // their voices (0: not started)
        s16 *jingle;                  // the night pool's jingle for this match (nightpool.h), its voice on the music bus
        AuPcm jingle_pcm;
        u32 jingle_voice;
        u32 pool_ver;                 // the pool's version the pick was made under
        u32 lead_end;                 // the results tick the lead ended at (0: not yet)
        bool jump_cued;               // the MLG winner scene's jump cues (quickscope, hit marker) were played for this match
        u32 jump_voice[2];
        u32 fading;                   // nv_leave: the song's voice fading out after the screen closed (it still reads `jingle`)
    } nv;
    // The shell's menu music (app_audio_menu_music): an installed game's own menu track, from that game's adapter built for the
    // music alone, while there is no session.
    struct {
        bool on;                      // the app asks for it this frame
        bool night;                   // night mode is on (read at each draw only: switching day / night never re-draws the song playing)
        bool opened;                  // a shell song has started since the app opened (the first is always a day song: the launcher's)
        u32 games;                    // the installed games, a bit per ManifestGame
        u32 tried;                    // kMenuTracks entries that failed (not found, no adapter) since it was last asked for
        s32 track;                    // the kMenuTracks entry playing (-1 none)
        AuGame g;                     // its adapter (self NULL: none)
        bool stopping;                // fading out (the shell closed, a session began)
        u64 stop_frame;               // the app_audio_frame it began at
        // The shell's own songs (shellsong.h, data/menu_music.txt): while any is on this machine they play in place of the games' tracks.
        ShellSongs songs;
        bool songs_read;              // the table was read
        u32 present, bad;             // which of its files exist; which failed to open since the shell was last asked for the music
        u32 art;                      // which have their album art beside them (shellsong_art_name), found with `present`
        u8 *clip;                     // the playing song's file (read whole: it is streamed from memory, decoded as it plays)
        AuClipStream *stream;
        s32 clip_idx;                 // its table entry
        bool data, data_playing;      // the Characters page wants its own track / is what plays
        u32 gen;                      // the mixer's music_gen when it started the music: another start since means the music isn't its any more
    } mm;
    u32 logged_trips, logged_faults;  // the mixer's safety counters last reported
    AuPcm tt_pcm;                     // the timing test's music (timingtest.h): the caller owns the samples
    u32 tt_voice;                     // its voice (0: none)
    bool tt_have;
    MatchDesc match;                  // the descriptor the adapters were built for
    f32 scratch[QUEUE_CINE_FRAMES * 2];
    u32 queue_frames;                 // frames kept queued ahead now (QUEUE_FRAMES, or the cinematic's)
    AuMusnorm norm;                   // the games' music loudness normalisation (au_musnorm.h)
    bool offline;                     // an offline render: measures run in place (every render alike)
    char norm_logged[112];            // the track whose gain was last logged
    ThemePlayer *theme;               // the room's UI theme (themeplay.h)
    UiSfx *sfx;                       // the shell's own sounds (uisfx.h): buttons, backing out, the import loop
    bool sfx_tried;
    TvChan *tv;                       // the Random button's TV channel (tvchan.h): its picture, and its sound crossfaded with the music
    f32 tv_vol;                       // the music volume the TV's sound plays at (master x music bus, unducked)
    bool tv_tried;
    bool tv_hover;                    // a local cursor is on the Random button (app_audio_tv_hover)
    // The theme's narrator (theme.toml `narrator`, narrator.h): its calls and names play instead of the games' announcers.
    Narrator *nar;
    Narrator *nv_nar;                 // the night victory screen's own voice (night_voice), where the theme names no narrator
    char nar_want[32];                // the voice nar was set for (the theme's)
    PackPlayer *pack;                 // the room theme's sound pack (packplay.h): cues layered over the games', the hit marker, the victory music
    PackTrig trig;                    // its detector's per-tick state (packtrig.h)
    u32 pack_extra[FX_MAX];           // a pack voice started alongside another event's own sound (the menus'), by fx slot
    u32 pack_marker[FX_MAX];          // a pack event's hit marker, by fx slot
    u32 pack_logged;                  // cue log lines written (the first ones of a match)
    u32 pack_gated_tick;              // the sim tick whose gated cues (a cutscene) were last logged
    UiPlayer *ui;                     // the menus' sounds (uiplayer.h): SM_EV_UI and the shell's
    u64 final_tick;                   // the last frame's final tick (a menu sound far behind it is a catch-up's: silent)
    bool replaced[FX_MAX];            // fx instances the theme's sound map took (by slot)
    u64 frames;                       // app_audio_frame calls
    u64 events, cancelled, finals;    // totals over every match (the queue's own restart per match)
    // The game's own sounds off (app_audio_set_game_quiet); the song and the click as voices (the rhythm studio, the Rhythm Game).
    bool game_quiet;
    // The night victory screen holds the games' sounds off (night_screen): from its first frame the match's voices fade out, loops
    // included, no sim event reaches an adapter and the mixer refuses every voice not started with `keep` (au_mix.h games_quiet).
    bool night_quiet;
    u32 night_released;               // the match's voices it faded out as it opened (the log's)
    u64 voice_logged;                 // the mixer's start order last logged ($SM_AUDIO_VOICELOG, voice_log)
    bool music_quiet;                 // every match music off (the games' stream and the theme's songs), their sounds kept: the chart's song is the music
    f32 fighter_gain;                 // the fighters' sounds' level (app_audio_set_fighter_gain: the Rhythm Game's fighter_sfx_gain), 1 normally
    f32 game_pitch;                   // the games' sounds' pitch (app_audio_set_game_pitch: a weird theme's [stage_mod] sfx_pitch), 1 normally
    AuPcm rh_song;                    // the caller owns the samples
    u32 rh_song_voice, rh_click_voice;
    u32 rh_grain_voice;               // the rhythm studio's scrub grain (app_audio_rhythm_grain)
    u32 pv_voice;                     // the Rhythm Game's song select preview (app_audio_preview)
    const AuPcm *pv_pcm;              // what it plays (the caller's)
    u64 rendered;                     // output frames rendered so far (the rhythm song's schedule counts on it)
    AppAudioEventLog ev_log;          // told of each game sound event the adapters start voices for (the rhythm studio's sound lanes)
    void *ev_log_user;
    AppAudioCapture cap;              // each voice's dry output, attributed to its sound event (the rhythm studio's clips)
    void *cap_user;
    AppAudioCaptureVoice capv;        // the same with the voice's start order (the rhythm fight's sound check)
    void *capv_user;
    AppAudioEventShape ev_shape;      // each game sound's level and delay, decided as its event spawns (the rhythm fight's gate and snap)
    void *ev_shape_user;
    // ...by cause (fi->user), direct-mapped: an adapter's voices that start later take it. A blob (AppAudioShape.hold_ms) keeps its envelope
    // (frames), the note's mixer frame (0: no alignment), the anchor, and its first voice's start (0: none yet), where the delay is decided;
    // trim: how much of a late blob's start may be skipped to put its anchor on the note anyway, skip: what was.
    ShapeOf shape_of[1024];
    struct { u32 cause; f32 gain; } hit_gain[256];
    // SM_AUDIO_HITMEASURE=1 (offline renders; crossgame.md §2.13 "Loudness"): each hit sound's voices measured as mixed in (their dry output at the
    // adapter's own level, before the buses), printed at the end: its game and id, peak and RMS
    struct HitMeasure { u8 game; char what[23]; u32 cause; u64 order[4]; u32 nv; f32 peak; f64 sumsq; u64 frames; } hm[96];
    u32 nhm;   // a hit sound's level in a mixed match (hit_level), by its fx instance: for the voices an adapter starts later
    u32 blob_sounds, blob_late, blob_trimmed;   // blobs aligned, those whose anchor was still past the note (late), and those trimmed
    f32 blob_late_ms;                 // ...the latest of them
    bool rh_pending;                  // the song scheduled to start later (a lead-in): its frame 0 at output frame rh_sched_frame
    u64 rh_sched_frame;
    f32 rh_pitch;                     // the song's playback speed (the stems and the click follow it)
    // The HUD's own game sounds (app_audio_hud_clip: the magnifier's tick), decoded the first time, at the game's level
    struct {
        s32 game;
        char rel[64];
        s16 *data;
        AuPcm pcm;
        bool ok;
    } hud[4];
    s32 nhud;
    // The room theme's menu track (theme.toml menu_track, menu_track below): a game's own track on the character and stage
    // selects, played by a music-only adapter of that game (no fighters, no stage) made for it. Presentation only.
    struct {
        AuGame ad;                    // self NULL: none
        char key[64];                 // "<game>:<id>" it plays
        char failed[64];              // the last key that couldn't be made or played (not tried again until another is wanted)
    } mt;
    // The device's thread (dev_pull, each time the device takes sound from the stream): what it found and what it mixed itself while
    // the main thread was away (audioown.h). Atomics: the main thread reads them.
    _Atomic bool dev_rescue_ok;       // the main thread lets it mix (app_audio_frame, each frame; off at once by what it mustn't mix: no_rescue)
    _Atomic u64 dev_topup_ns;         // the main thread's last top-up (0: none yet)
    _Atomic u32 dev_pulls, dev_underruns, dev_rescues;   // the device's pulls; those the stream couldn't fill (silence); those it mixed for
    _Atomic u64 dev_short_frames, dev_rescue_frames, dev_rescue_max_ns;
    u32 dev_logged_underruns;         // the device's underruns last reported
    u64 dev_logged_ns;
    s8 sfx_loop_want;                 // app_audio_ui_sfx_loop's ask, for app_audio_frame (-1 none yet)
    bool mono;                        // SETTINGS > AUDIO, "OUTPUT"
    s32 dev_rescue_env;               // $SM_AUDIO_RESCUE=0: the main thread alone mixes, as before (measurements; -1 unread)
};

static void no_rescue(AppAudio *a);   // (the device's thread mixes nothing of the caller's: below)

// --- the session's hooks -> the fx queue -> the game adapters ----------------------------------------

static void hk_step_begin(void *u, u64 tick) { AU_OWN(); fx_step_begin(&((AppAudio *)u)->fx, tick); }
static void hk_event(void *u, const SimEvent *ev) { AU_OWN(); fx_event(&((AppAudio *)u)->fx, ev); }
static void pack_emit(AppAudio *a, u64 tick);
static void hk_step_end(void *u, u64 tick)
{
    AU_OWN();
    pack_emit(u, tick);
    fx_step_end(&((AppAudio *)u)->fx, tick);
}
static void hk_loaded(void *u, u64 next) { AU_OWN(); fx_rollback(&((AppAudio *)u)->fx, next); }

static AuGame *route(AppAudio *a, const SimEvent *ev)
{
    // Ultimate's results say "the winner is..." in Smash 4's clip (the same narrator; Ultimate's own results
    // say "... wins!"): its Smash 4 adapter, built narrator-only when the match has an Ultimate fighter (build_others)
    if (ev->kind == SM_EV_NARRATE && ev->game == SM_GAME_ULTIMATE && ev->nargs >= 1 && ev->args[0] == SM_CALL_WINNER_IS &&
        a->game[SM_GAME_SM4SH].self)
        return &a->game[SM_GAME_SM4SH];
    return ev->game < SM_GAME_COUNT && a->game[ev->game].self ? &a->game[ev->game] : NULL;
}

// The theme's narrator (theme.toml `narrator`; narrator.h): set when the theme's voice changes, NULL while the theme has none or this
// machine has none of its clips (the games' announcers speak then).
static Narrator *theme_narrator(AppAudio *a)
{
    const ThemeDef *d = a->theme ? themeplay_def(a->theme) : NULL;
    const char *want = d ? d->narrator : "";
    if (strcmp(a->nar_want, want)) {
        snprintf(a->nar_want, sizeof a->nar_want, "%s", want);
        const bool ok = narrator_set_voice(a->nar, want);
        if (want[0]) SDL_Log("audio: theme narrator %s: %s", want, ok ? "its clips loaded" : "NO clips on this machine (the games' announcers speak)");
    }
    return narrator_active(a->nar) ? a->nar : NULL;
}

// The fighter's id of a narrator call or a menu event: a manifest index (SM_EV_UI's args[3]) or a game and kind (SM_CALL_NAME's).
static const char *narrated_fighter(const AppAudio *a, const SimEvent *ev)
{
    const SessionContent *c = a->session ? a->session->content : NULL;
    const Manifest *mf = c ? c->manifest : NULL;
    if (!mf) return NULL;
    if (ev->kind == SM_EV_UI) return ev->nargs >= 4 && ev->args[2] && ev->args[3] < (u32)mf->count ? mf->f[ev->args[3]].id : NULL;
    if (ev->nargs < 3 || !ev->args[1]) return NULL;
    const s32 r = session_roster_find(c, (s32)ev->args[1] - 1, (s32)ev->args[2]);
    const s32 f = r >= 0 ? c->roster[r].fighter : -1;
    return f >= 0 && f < mf->count ? mf->f[f].id : NULL;
}

// Does the theme's narrator have a clip for this narrator event? (a call it doesn't have keeps the game's)
static bool narrator_takes(AppAudio *a, const SimEvent *ev)
{
    Narrator *n = ev->kind == SM_EV_NARRATE ? theme_narrator(a) : NULL;
    return n && narrator_event_takes(n, ev, ev->nargs >= 1 && ev->args[0] == SM_CALL_NAME ? narrated_fighter(a, ev) : NULL);
}

// The night victory screen is up (FRONTEND.md "The night victory screen"): the results of a night room, not the MLG winner's scene (cine_end:
// its own cinematic, whose match sounds play over its song by design) nor a mode that owns the sound itself (the Rhythm Game's game_quiet /
// music_quiet). Nothing the sim makes is heard there: the winner's results fighter (resactor.h, reslive.h) steps a Sim whose events reach the
// session's sink, and the match's own loops would ring on under the song. Read from the session's state at the event's own step, so a
// rollback across the results' first tick gates exactly the ticks that are the screen's.
// Dev, captures: $SM_NIGHT_MUTE_OFF=1 leaves the games' sounds on there (the leak, for a before render and the test's own check that it sees one).
static bool night_screen(const AppAudio *a, const FSession *s)
{
    static int off = -1;
    if (off < 0) off = getenv("SM_NIGHT_MUTE_OFF") && atoi(getenv("SM_NIGHT_MUTE_OFF")) != 0;
    return !off && s && s->st.phase == SESSION_RESULTS && session_night(&s->st) && !s->st.cine_end && !a->game_quiet && !a->music_quiet;
}

// The theme's sound map takes an event the game's adapter would play (themesnd.h): its clip plays on the
// theme's mixer instead, keyed by the same fx instance, so a resim that doesn't re-emit it cancels it.
static bool fx_want(void *u, const SimEvent *ev)
{
    AppAudio *a = u;
    if (ev->kind != SM_EV_UI && night_screen(a, a->session)) return false;   // (the night victory screen: the menus' sounds only)
    if (ev->kind == SM_EV_PACK) return packplay_pack(a->pack) != NULL;
    if (a->game_quiet && ev->kind != SM_EV_UI) return false;   // (app_audio_set_game_quiet)
    if (themeplay_replace(a->theme, ev) >= 0) return true;
    if (ev->kind == SM_EV_NARRATE && narrator_takes(a, ev)) return true;
    if (ev->kind == SM_EV_UI) return a->ui != NULL;   // (a theme's map may take them first, by its classify: none yet)
    AuGame *g = route(u, ev);
    if (g && g == &a->game[SM_GAME_SM4SH] && ev->game != SM_GAME_SM4SH) {   // (route's redirect: asked as Smash 4's)
        SimEvent as = *ev;
        as.game = SM_GAME_SM4SH;
        return g->want && g->want(g->self, &as);
    }
    return g && g->want && g->want(g->self, ev);
}

static s32 slot_of(AppAudio *a, const FxInst *fi) { return (s32)(fi - a->fx.inst); }

// --- the room theme's sound pack (packplay.h, packtrig.h) ---------------------------------------------------------------------------------
// The detector runs on the World after each step (hk_step_end) and its cues enter the fx queue as SM_EV_PACK events keyed by (tick, entity, seq),
// so a resim that doesn't repeat one cancels its voice (2 ms) and its marker, and one it repeats isn't started twice.

// KOCINE: whether the MLG final blow's cinematic ran through to this match's decision. FsState keeps no record of it after the decision (decide()
// clears closeup_kind), so until the cinematic's director records it this says no: the pack's victory music then plays on every match's results.
static bool pack_cinematic_ran(const FSession *s) { return s && s->st.cine_end; }

// The room theme's pack (its folder on this machine): selected while the theme names one.
static void pack_select(AppAudio *a)
{
    const ThemeDef *d = themeplay_def(a->theme);
    char folder[512];
    if (d && d->sound_pack[0] && themeplay_folder(a->theme, folder, sizeof folder)) packplay_select(a->pack, folder, d->sound_pack);
    else packplay_select(a->pack, NULL, NULL);
}

static void pack_emit(AppAudio *a, u64 tick)
{
    if (!a->pack || !packplay_pack(a->pack) || !a->session || a->session->st.phase != SESSION_MATCH) return;
    const World *w = &a->session->sim.world;
    PackOut out[PACKTRIG_MAX_RAW];
    PackRaw raw[PACKTRIG_MAX_RAW];
    u32 nraw = 0;
    const u32 n = packtrig_step(&a->trig, packplay_pack(a->pack), w, out, raw, &nraw);
    // The MLG cutscenes: the final blow's cinematic (FsState.closeup_kind from the hit to the decision, the final hit's own cues and marker
    // included) and the winner's scene after it (the lap, then the results: cine_end), run on the match's own sim, whose events must not reach the
    // pack's event layer. The scenes' own cues (scripted_cue, the song) are not events and are not gated. A voice started before the scene
    // plays out (the cues are short; cancelling would click). A rewind's KO is the hit's step of a predicted one: its cues are gated alike.
    const bool cine = (a->session->st.closeup_kind == VTC_MLG && a->session->st.closeup) || a->session->st.cine_end;
    for (u32 i = 0; i < n; i++) {
        if (cine) {
            if (a->pack_logged < 4000 && w->tick != a->pack_gated_tick) {   // (a held sim tick reports the same events every frame)
                a->pack_logged++;
                SDL_Log("pack: tick %u %s gated (cutscene: closeup %u, cine_end %u)", (unsigned)w->tick, kPackEventNames[out[i].raw.ev % PK_EVENT_COUNT], (unsigned)a->session->st.closeup,
                        (unsigned)a->session->st.cine_end);
            }
            continue;
        }
        SimEvent ev;
        memset(&ev, 0, sizeof ev);
        ev.tick = w->tick, ev.entity = out[i].raw.entity, ev.seq = 0x7000u + i, ev.game = SM_GAME_NONE, ev.kind = SM_EV_PACK, ev.nargs = 8;
        f32 f[4] = { out[i].gain, out[i].raw.x, out[i].raw.y, out[i].raw.mag };
        ev.args[0] = (u32)(u16)out[i].cue | (u32)(u16)out[i].clip << 16;
        memcpy(&ev.args[1], f, sizeof f);
        ev.args[5] = out[i].marker | (u32)out[i].raw.ev << 8;
        ev.args[6] = (u32)out[i].raw.port;
        ev.args[7] = 0;
        fx_event(&a->fx, &ev);
    }
    if (cine && n) a->pack_gated_tick = w->tick;
    (void)tick;
}

static void pack_spawn(AppAudio *a, FxInst *fi)
{
    const u32 *g = fi->ev.args;
    const s32 cue = (s16)(g[0] & 0xFFFF), clip = (s16)(g[0] >> 16);
    f32 f[4];
    memcpy(f, &g[1], sizeof f);
    if (fi->tick + 30 < a->final_tick) return;   // (a spectator catching up steps through what happened long ago)
    if (cue >= 0) fi->user = packplay_start(a->pack, cue, clip, f[0]);
    if (g[5] & 1) a->pack_marker[slot_of(a, fi)] = packplay_marker_start(a->pack, fi->tick, f[1], f[2], f[3] > 1.0F ? 1.0F : f[3] < 0.0F ? 0.0F : f[3]);
    if (a->pack_logged < 4000) {
        a->pack_logged++;
        const FsState *fs = a->session ? &a->session->st : NULL;
        SDL_Log("pack: tick %u (session %llu) %s%s port %d%s [closeup %u kind %u cine_end %u]", (unsigned)fi->ev.tick, (unsigned long long)fi->tick, kPackEventNames[(g[5] >> 8) % PK_EVENT_COUNT], cue >= 0 ? (fi->user ? "" : " (silent)") : " (marker)",
                (int)(s32)g[6], g[5] & 1 ? " +marker" : "", fs ? (unsigned)fs->closeup : 0u, fs ? (unsigned)fs->closeup_kind : 0u, fs ? (unsigned)fs->cine_end : 0u);
    }
}

static PackEvent pack_menu_event(s32 action)
{
    switch (action) {
    case UISND_CONFIRM: case UISND_FORWARD: case UISND_STAGE_SELECT: case UISND_STAGE_PICK: return PK_MENU_ACCEPT;
    case UISND_BACK: return PK_MENU_BACK;
    case UISND_CSS_SELECT: return PK_CSS_PICK;
    default: return PK_EVENT_COUNT;
    }
}

// A menu sound's pack cue (menu_accept, menu_back, css_pick), layered on the menu's own; true when a cue that replaces it played.
static bool pack_menu(AppAudio *a, FxInst *fi, s32 action, s32 port)
{
    const ThemePack *p = packplay_pack(a->pack);
    const PackEvent ev = pack_menu_event(action);
    if (!p || ev == PK_EVENT_COUNT || fi->tick + 30 < a->final_tick) return false;
    bool replace = false;
    for (s32 ci = themepack_next_cue(p, ev, 0); ci >= 0; ci = themepack_next_cue(p, ev, ci + 1)) {
        const PackCue *c = &p->cue[ci];
        const u32 h = pack_hash(0x4D454E55u, (u32)fi->tick, port, ev, (u32)ci);
        if (!pack_chance(c, h)) continue;
        const u32 handle = packplay_start(a->pack, ci, pack_pick(c, h), powf(10.0F, c->gain_db / 20.0F));
        if (handle) {
            a->pack_extra[slot_of(a, fi)] = handle;
            replace = c->replace;
        }
        break;
    }
    return replace;
}

// --- hit sounds in a match of several games (research/crossgame.md §2.13 "Loudness") ----------------------------------------------------
// Each game's hit sounds at its own mix level: Smash 4's and Ultimate's common hits are recorded 4-6 LU louder than the older games',
// so in a match of several games each game's hits are scaled by its row here. Measured with hitloud (engine/frontend/tools/hitloud.c:
// punch, kick, slash, electric and fire at S, M and L through each adapter, the K-weighted loudness of their first 400 ms), the means
// SSB64 -16.5, Melee -18.0, Brawl -18.6, Smash 4 -12.1, Ultimate -13.7 LUFS; each is brought to the older three's mean, -17.7, where
// that lowers it (a voice's gain is 0..1: Melee's and Brawl's stay 1). The table is in crossgame.md §2.13. A match of one game plays
// its hits as the game does.
static const f32 kHitLevel[SM_GAME_COUNT] = {
    [SM_GAME_SSB64] = 0.87F, [SM_GAME_MELEE] = 1.0F, [SM_GAME_BRAWL] = 1.0F, [SM_GAME_SM4SH] = 0.52F, [SM_GAME_ULTIMATE] = 0.63F,
};

// Is this event one of its game's hit sounds (a body hit's, as each game's sim marks them)? `what` gets a few words for the log.
static bool hit_event(const SimEvent *ev, char *what, size_t n)
{
    const u32 *g = ev->args;
    switch (ev->game) {
    case SM_GAME_SSB64:
        if (ev->kind != SSB64_EV_SFX || ev->nargs < SSB64_SFX_NARGS || !(g[SSB64_SFX_FLAGS] & SSB64_SFX_F_HIT)) return false;
        snprintf(what, n, "fgm %u", (unsigned)g[SSB64_SFX_ID]);
        return true;
    case SM_GAME_MELEE:
        if (ev->kind != MELEE_EV_SFX || ev->nargs < MSFX_NARGS || !(g[MSFX_FLAGS] & MSFX_F_HIT)) return false;
        snprintf(what, n, "sfx %u", (unsigned)g[MSFX_ID]);
        return true;
    case SM_GAME_BRAWL:
        if (ev->kind != BRAWL_EV_HIT_SFX || ev->nargs < 2) return false;
        snprintf(what, n, "type %u level %u", (unsigned)g[0], (unsigned)g[1]);
        return true;
    case SM_GAME_SM4SH:
        if (ev->kind != S4_EV_HIT_SE || ev->nargs < 2) return false;
        snprintf(what, n, "type %u level %u", (unsigned)g[0], (unsigned)g[1]);
        return true;
    case SM_GAME_ULTIMATE:
        if (ev->kind != ULT_EV_HIT_SE || ev->nargs < 2) return false;
        snprintf(what, n, "attr 0x%x level %u", (unsigned)g[0], (unsigned)g[1]);
        return true;
    default: return false;
    }
}

// A clank's sound (for the log only): Melee's 0x6A / 107-109, Smash 4's common clank, Ultimate's se_common_offset
static bool clank_event(const SimEvent *ev)
{
    const u32 *g = ev->args;
    switch (ev->game) {
    case SM_GAME_MELEE: return ev->kind == MELEE_EV_SFX && ev->nargs > 0 && (g[MSFX_ID] == 0x6A || (g[MSFX_ID] >= 107 && g[MSFX_ID] <= 109));
    case SM_GAME_SM4SH: return ev->kind == S4_EV_COMMON_SE && ev->nargs > 0 && g[0] == S4_COMMON_CLANK;
    case SM_GAME_ULTIMATE: return ev->kind == ULT_EV_SE && ev->nargs > 1 && g[0] == 0x377BD77Au && (g[1] & 0xFF) == 0x10u;
    default: return false;
    }
}

// Fighters of more than one game in the match (its descriptor's players)
static bool mixed_match(const AppAudio *a)
{
    const FSession *s = a->session;
    if (!s) return false;
    s32 first = -1;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        if (!s->st.desc.slot[p].active) continue;
        if (first < 0) first = s->st.desc.slot[p].game;
        else if (s->st.desc.slot[p].game != first) return true;
    }
    return false;
}

static f32 hit_level(const AppAudio *a, const SimEvent *ev, char *what, size_t n)
{
    if (!hit_event(ev, what, n)) return -1.0F;
    return mixed_match(a) && ev->game < SM_GAME_COUNT && kHitLevel[ev->game] > 0.0F ? kHitLevel[ev->game] : 1.0F;
}

static const char *const kXgGameNames[SM_GAME_COUNT] = { [SM_GAME_SSB64] = "ssb64", [SM_GAME_MELEE] = "melee", [SM_GAME_BRAWL] = "brawl",
                                                         [SM_GAME_SM4SH] = "sm4sh", [SM_GAME_ULTIMATE] = "ultimate" };

static int hit_log_level(void)
{
    static int on = -1;
    if (on < 0) on = getenv("SM_AUDIO_HITLOG") ? atoi(getenv("SM_AUDIO_HITLOG")) : 0;
    return on;
}
static bool hit_log(void) { return hit_log_level() > 0; }       // SM_AUDIO_HITLOG=1: each hit sound (its game and id) and clank
static bool hit_log_all(void) { return hit_log_level() > 1; }   // =2: every sound
static bool hit_measure(void)
{
    static int on = -1;
    if (on < 0) on = getenv("SM_AUDIO_HITMEASURE") && atoi(getenv("SM_AUDIO_HITMEASURE")) > 0;
    return on > 0;
}

static void mix_capture(void *user, const AuVoice *v, const f32 *frames, u32 n, u64 at);

// A hit sound's measure record, its voices those this spawn started (later ones join by their cause in mix_on_start)
static void hm_begin(AppAudio *a, const FxInst *fi, const char *what, u64 order0)
{
    if (!hit_measure() || a->nhm >= SM_ARRAY_COUNT(a->hm)) return;
    struct HitMeasure *m = &a->hm[a->nhm++];
    memset(m, 0, sizeof *m);
    m->game = (u8)fi->ev.game, m->cause = fi->user;
    snprintf(m->what, sizeof m->what, "%s", what);
    for (s32 i = 0; i < AU_MAX_VOICES && m->nv < 4; i++)
        if (a->mix.v[i].active && a->mix.v[i].order > order0 && a->mix.v[i].tag) m->order[m->nv++] = a->mix.v[i].order;
    a->mix.capture = mix_capture, a->mix.capture_user = a;
}

static void hm_join(AppAudio *a, u32 cause, u64 order)
{
    for (u32 k = 0; cause && k < a->nhm; k++)
        if (a->hm[k].cause == cause && a->hm[k].nv < 4) a->hm[k].order[a->hm[k].nv++] = order;
}

static void hm_feed(AppAudio *a, const AuVoice *v, const f32 *frames, u32 n)
{
    for (u32 k = 0; k < a->nhm; k++) {
        struct HitMeasure *m = &a->hm[k];
        bool mine = false;
        for (u32 j = 0; j < m->nv; j++) mine |= m->order[j] == v->order;
        if (!mine) continue;
        for (u32 i = 0; i < 2 * n; i++) {
            const f32 x = frames[i] < 0.0F ? -frames[i] : frames[i];
            if (x > m->peak) m->peak = x;
            m->sumsq += (f64)frames[i] * frames[i];
        }
        m->frames += n;
        return;
    }
}

static void hm_report(const AppAudio *a)
{
    for (u32 k = 0; k < a->nhm; k++) {
        const struct HitMeasure *m = &a->hm[k];
        if (!m->frames) continue;
        // RMS over the sound's audible part: the frames above -60 dB of its peak are what a listener hears; the plain mean over a long tail would
        // reward short sounds. Here: over all its frames (both channels), with its length, so a reader can weigh both.
        const f64 rms = sqrt(m->sumsq / (2.0 * (f64)m->frames));
        SDL_Log("audio: hitloud %s %s peak %.4f (%.1f dBFS) rms %.5f (%.1f dBFS) over %.3f s", m->game < SM_GAME_COUNT ? kXgGameNames[m->game] : "?", m->what,
                (double)m->peak, m->peak > 0.0F ? 20.0 * log10((double)m->peak) : -999.0, rms, rms > 0.0 ? 20.0 * log10(rms) : -999.0, (double)m->frames / AU_RATE);
    }
}

static void fx_spawn(void *u, FxInst *fi)
{
    AppAudio *a = u;
    narrator_event_final(a->nar, slot_of(a, fi));   // (a slot's last event expired without a callback: forget it)
    if (fi->ev.kind == SM_EV_PACK) {
        pack_spawn(a, fi);
        return;
    }
    s32 f = themeplay_replace(a->theme, &fi->ev);
    a->replaced[slot_of(a, fi)] = f >= 0;
    if (f >= 0) {
        char key[48];
        fi->user = themeplay_clip_start(a->theme, f, theme_sound_classify(&fi->ev, key, sizeof key) == TSND_VOICE);
        return;
    }
    if (fi->ev.kind == SM_EV_NARRATE && narrator_takes(a, &fi->ev)) {   // the theme's narrator speaks instead of the game's announcer
        Narrator *n = theme_narrator(a);
        narrator_event_spawn(n, slot_of(a, fi), &fi->ev, fi->ev.args[0] == SM_CALL_NAME ? narrated_fighter(a, &fi->ev) : NULL);
        SDL_Log("audio: narrator %s (theme): \"%s\" at tick %u", narrator_voice(n), fi->ev.args[0] < SM_CALL_COUNT ? kSmCallNames[fi->ev.args[0]] : "?", (unsigned)fi->ev.tick);
        return;
    }
    if (fi->ev.kind == SM_EV_UI) {   // the menus' sounds (uisnd.h)
        s32 action = (s32)fi->ev.args[0], port = fi->ev.args[1] == UISND_NOBODY ? -1 : (s32)fi->ev.args[1];
        if (fi->tick + 30 < a->final_tick) return;   // (a spectator catching up steps through what happened long ago)
        // the player's fighter, for a "name" layer (uisnd.h SM_EV_UI's args)
        s32 game = fi->ev.nargs >= 4 && fi->ev.args[2] ? (s32)fi->ev.args[2] - 1 : -1;
        const Manifest *mf = a->session && a->session->content ? a->session->content->manifest : NULL;
        const char *fid = game >= 0 && mf && fi->ev.args[3] < (u32)mf->count ? mf->f[fi->ev.args[3]].id : NULL;
        const s32 costume = fi->ev.nargs >= 5 && fi->ev.args[4] ? (s32)fi->ev.args[4] - 1 : -1;   // (its own call, costname.h)
        Narrator *tn = action == UISND_CSS_SELECT && fid ? theme_narrator(a) : NULL;   // (the select's name call: the theme's narrator says it)
        const bool said = tn && narrator_has_name(tn, fid) && uiplayer_port_local(a->ui, port);
        if (pack_menu(a, fi, action, port)) {   // (the pack's cue replaces the menu's own sound; the narrator still says the name)
            if (said) narrator_name_event(tn, slot_of(a, fi), fid);
            return;
        }
        uiplayer_set_name_replaced(a->ui, said, said ? narrator_name_seconds(tn, fid) : 0.0F);
        if (action == UISND_PAUSE || action == UISND_UNPAUSE)   // the paused game's own (args[5]: the stage's game + 1)
            fi->user = uiplayer_play_own(a->ui, action, port, fi->ev.nargs >= 6 && fi->ev.args[5] ? (s32)fi->ev.args[5] - 1 : -1);
        else
            fi->user = uiplayer_play_fighter_costume(a->ui, action, port, game, fid, costume);
        uiplayer_set_name_replaced(a->ui, false, 0.0F);
        if (said && uiplayer_port_local(a->ui, port)) narrator_name_event(tn, slot_of(a, fi), fid);
        SDL_Log("audio: ui %s %c%c at tick %llu%s%s%s%s", action >= 0 && action < UISND_COUNT ? kUiSndActionNames[action] : "?", port >= 0 ? (char)'P' : (char)'-', port >= 0 ? (char)('1' + port) : (char)'-',
                (unsigned long long)fi->tick, fi->user ? "" : " (silent)", fid ? " (" : "", fid ? fid : "", fid ? ")" : "");
        return;
    }
    AuGame *g = route(u, &fi->ev);
    const u64 order0 = a->mix.order;   // (the voices this spawn starts: the log's)
    if (fi->ev.kind == SM_EV_NARRATE)   // (rare: the match start's and end's calls)
        SDL_Log("audio: narrator %s: \"%s\" at tick %u%s", fi->ev.game > 0 && fi->ev.game <= MGAME_COUNT ? kManifestGameKeys[fi->ev.game - 1] : "?",
                fi->ev.args[0] < SM_CALL_COUNT ? kSmCallNames[fi->ev.args[0]] : "?", (unsigned)fi->ev.tick,
                g && g->spawn ? "" : " (no sound for that game)");
    if (g && g->spawn) g->spawn(g->self, fi);
    if (!g || !g->spawn) return;
    AppAudioEvent e = { fi->ev.tick, fi->ev.entity, (u8)fi->ev.game, fi->ev.kind, { 0 }, 0, 0.0F, 0, fi->user };
    for (u32 i = 0; i < SM_ARRAY_COUNT(e.args) && i < fi->ev.nargs && i < SM_EVENT_ARGS; i++) e.args[i] = fi->ev.args[i];
    if (a->ev_shape) {   // the sound's level and delay: the voices this spawn started now, and (by its cause) those its adapter starts later (mix_on_start)
        AppAudioShape sh = { 1.0F, 0.0F, 0.0F, 0.0F, -1.0F, 0.0F, 0.0F };
        a->ev_shape(a->ev_shape_user, &e, &sh);
        const f32 gv = sh.gain >= 0.0F && sh.gain <= 1.0F ? sh.gain : sh.gain > 1.0F ? 1.0F : 0.0F;
        const u32 dv = sh.delay_ms > 0.0F && sh.delay_ms < 1000.0F ? (u32)(sh.delay_ms * (f32)AU_RATE / 1000.0F + 0.5F) : 0;
        const f32 fpm = (f32)AU_RATE / 1000.0F;
        ShapeOf so = { fi->user, dv, 0, 0, 0, 0, 0, gv, 0, 0 };
        if (sh.hold_ms > 0.0F && sh.hold_ms < 2000.0F) {   // a blob: its envelope, and its note (the delay is decided at its first voice's start)
            so.hold = (u32)(sh.hold_ms * fpm);
            so.len = so.hold + (u32)((sh.decay_ms > 1.0F && sh.decay_ms < 2000.0F ? sh.decay_ms : 1.0F) * fpm);
            if (sh.note_ms >= 0.0F && sh.note_ms < 2000.0F) {
                so.note = a->mix.frames_rendered + (u64)(sh.note_ms * fpm + 0.5F) + 1u;   // (+1: 0 is "no note")
                so.anchor = sh.anchor_ms > 0.0F && sh.anchor_ms < 1000.0F ? (u32)(sh.anchor_ms * fpm + 0.5F) : 0;
                so.trim = sh.trim_ms > 0.0F && sh.trim_ms < 1000.0F ? (u32)(sh.trim_ms * fpm + 0.5F) : 0;
            }
        }
        ShapeOf *slot = fi->user ? &a->shape_of[fi->user % SM_ARRAY_COUNT(a->shape_of)] : &so;
        *slot = so;
        for (s32 i = 0; i < AU_MAX_VOICES; i++)
            if (a->mix.v[i].active && a->mix.v[i].order > order0 && a->mix.v[i].tag) shape_voice(a, slot, &a->mix.v[i]);   // (tag 0: the frontend's own, e.g. a burst the shape started)
    }
    bool hg_set = false;   // (this sound's cause took a hit level below: the fighters' level multiplies it)
    {   // a hit sound's level in a mixed match (hit_level), on the voices it started now and (by its cause) later
        char what[48];
        const f32 hg = hit_level(a, &fi->ev, what, sizeof what);
        if (hg >= 0.0F) {
            hm_begin(a, fi, what, order0);
            if (hg != 1.0F) {
                hg_set = fi->user != 0;
                for (s32 i = 0; i < AU_MAX_VOICES; i++)
                    if (a->mix.v[i].active && a->mix.v[i].order > order0 && a->mix.v[i].tag) a->mix.v[i].gain *= hg;
                if (fi->user) a->hit_gain[fi->user % SM_ARRAY_COUNT(a->hit_gain)].cause = fi->user, a->hit_gain[fi->user % SM_ARRAY_COUNT(a->hit_gain)].gain = hg;
            }
            if (hit_log())
                SDL_Log("audio: hit %s %s entity %d tick %u level %.2f%s", fi->ev.game < SM_GAME_COUNT ? kXgGameNames[fi->ev.game] : "?", what, (int)fi->ev.entity,
                        (unsigned)fi->ev.tick, (double)hg, fi->ev.entity < 0 ? " (as the stage's game)" : "");
        } else if (hit_log() && clank_event(&fi->ev)) {
            SDL_Log("audio: clank %s entity %d tick %u", fi->ev.game < SM_GAME_COUNT ? kXgGameNames[fi->ev.game] : "?", (int)fi->ev.entity, (unsigned)fi->ev.tick);
        } else if (hit_log_all()) {   // (SM_AUDIO_HITLOG=2: every other sound too, its event's first words)
            SDL_Log("audio: sound %s kind 0x%x args %x %x %x entity %d tick %u", fi->ev.game < SM_GAME_COUNT ? kXgGameNames[fi->ev.game] : "?", (unsigned)fi->ev.kind,
                    (unsigned)fi->ev.args[0], (unsigned)fi->ev.args[1], (unsigned)fi->ev.args[2], (int)fi->ev.entity, (unsigned)fi->ev.tick);
        }
    }
    // The fighters' level (the Rhythm Game's fighter_sfx_gain): a sound a fighter, its item or its projectile makes (an entity's), not the stage's
    // (entity < 0) nor the narrator's; on the voices it started now and, by its cause, those its adapter starts later (mix_on_start).
    if (a->fighter_gain != 1.0F && fi->ev.entity >= 0 && fi->ev.kind != SM_EV_NARRATE) {
        for (s32 i = 0; i < AU_MAX_VOICES; i++)
            if (a->mix.v[i].active && a->mix.v[i].order > order0 && a->mix.v[i].tag) a->mix.v[i].gain *= a->fighter_gain;
        if (fi->user) {
            const u32 k = fi->user % SM_ARRAY_COUNT(a->hit_gain);
            a->hit_gain[k].gain = hg_set ? a->hit_gain[k].gain * a->fighter_gain : a->fighter_gain, a->hit_gain[k].cause = fi->user;
        }
    }
    if (a->ev_log) {   // (an adapter that starts its voices later, on its own clock — Melee's — leaves seconds 0)
        for (s32 i = 0; i < AU_MAX_VOICES; i++) {
            const AuVoice *v = &a->mix.v[i];
            if (!v->active || v->order <= order0 || !v->pcm || !v->pcm->rate) continue;
            const f32 d = (f32)((f64)v->pcm->frames / v->pcm->rate / (v->pitch > 0.0F ? v->pitch : 1.0F));
            if (d > e.seconds) e.seconds = d, e.bus = v->bus;
            e.voices++;
        }
        a->ev_log(a->ev_log_user, &e);
    }
}

void app_audio_set_event_log(AppAudio *a, AppAudioEventLog fn, void *user)
{
    AU_OWN();
    if (a) no_rescue(a), a->ev_log = fn, a->ev_log_user = user;
}

// A voice of a shaped sound starting now: its level, its delay and, for a blob, its envelope. A blob's first voice decides the delay that puts
// the sound's anchor on its note's frame (so the adapter's own clock, Melee's 5 ms script slots, is taken off); its later voices take the same
// delay (the sound shifts whole) and start part-way into the envelope.
static void shape_voice(struct AppAudio *a, ShapeOf *s, AuVoice *v)
{
    const u64 now = a->mix.frames_rendered;
    v->gain = s->gain;
    if (s->len && !s->first) {
        s->first = now + 1u;
        if (s->note) {
            const s64 d = (s64)(s->note - 1u) - (s64)now - (s64)s->anchor;
            s->delay = d > 0 ? (u32)d : 0;
            s->skip = d < 0 ? ((u64)-d < s->trim ? (u32)-d : s->trim) : 0;   // (late: the start skipped, as far as trim allows)
            a->blob_sounds++;
            if (d + (s64)s->skip < 0) {
                a->blob_late++;
                const f32 late = (f32)(-(d + (s64)s->skip)) * 1000.0F / (f32)AU_RATE;
                if (late > a->blob_late_ms) a->blob_late_ms = late;
            }
            if (s->skip) a->blob_trimmed++;
        }
    }
    v->delay = v->delay0 = s->delay;
    if (s->len) v->shape_pos = (u32)(now + 1u - s->first) + s->skip, v->shape_hold = s->hold, v->shape_len = s->len;
    if (s->skip) {   // (every voice of the sound skips as much, so its layers keep their places; a 1 ms rise, no click)
        v->pos = (f64)s->skip * (f64)v->step * (f64)v->rate;
        v->env = 0.0F, v->env_to = 1.0F, v->env_rate = 1.0F / (f32)(AU_RATE / 1000);
    }
}

// A game's own sound, for the games' pitch (app_audio_set_game_pitch): an adapter's voice (a tag), or a labelled one an adapter started without a
// tag (Ultimate's stage schedule: Final Destination's hum and thunder); not the frontend's own (`keep`, or neither: the songs, the clicks, a theme's
// clips), and not the game's narrator or its menu sounds. The games' music never comes through here: their streams (au_music_play: Melee's,
// Brawl's, Smash 4's and Ultimate's tracks, SSB64's sequencer, n64seq.h) are the mixer's music, apart from its voices.
static bool is_game_sound(const AuVoice *v)
{
    if (v->keep || (!v->tag && v->label == AU_LABEL_NONE)) return false;
    return v->label != AU_LABEL_NARRATOR && v->label != AU_LABEL_UI;
}

// A voice starting: a game adapter's (its voice_cause knows its tag) takes its sound event's level and delay, if the shape gave that event any.
static void mix_on_start(void *user, AuVoice *v)
{
    AppAudio *a = user;
    if (a->game_pitch != 1.0F && is_game_sound(v)) v->rate = a->game_pitch;   // (first: a shape's skip below reads the voice's rate)
    if (!v->tag) return;   // (the frontend's own voices: never a game sound's)
    for (s32 g = 0; g < SM_GAME_COUNT; g++) {
        const AuGame *ag = &a->game[g];
        const u32 c = ag->self && ag->voice_cause ? ag->voice_cause(ag->self, v->tag) : 0;
        if (!c) continue;
        const u32 k = c % SM_ARRAY_COUNT(a->shape_of);
        if (a->ev_shape && a->shape_of[k].cause == c) shape_voice(a, &a->shape_of[k], v);
        const u32 h = c % SM_ARRAY_COUNT(a->hit_gain);
        if (a->hit_gain[h].cause == c) v->gain *= a->hit_gain[h].gain;   // (a hit sound's level in a mixed match: fx_spawn's hit_level)
        if (a->nhm) hm_join(a, c, v->order);
        return;
    }
}

void app_audio_blob_stats(const AppAudio *a, u32 *sounds, u32 *late, f32 *late_ms, u32 *trimmed)
{
    AU_OWN();
    *sounds = a ? a->blob_sounds : 0, *late = a ? a->blob_late : 0, *late_ms = a ? a->blob_late_ms : 0.0F, *trimmed = a ? a->blob_trimmed : 0;
}

void app_audio_set_event_shape(AppAudio *a, AppAudioEventShape fn, void *user)
{
    AU_OWN();
    if (!a) return;
    no_rescue(a);
    a->ev_shape = fn, a->ev_shape_user = user;
    memset(a->shape_of, 0, sizeof a->shape_of);
    a->mix.on_start = mix_on_start, a->mix.on_start_user = a;   // (always: the hit levels use it too)
}

// The mixer's capture: a voice's output to the adapter whose voice it is (its voice_cause knows its tag).
static void mix_capture(void *user, const AuVoice *v, const f32 *frames, u32 n, u64 at)
{
    AppAudio *a = user;
    if (a->nhm) hm_feed(a, v, frames, n);
    for (s32 g = 0; g < SM_GAME_COUNT; g++) {
        const AuGame *ag = &a->game[g];
        if (!ag->self || !ag->voice_cause) continue;
        const u32 c = ag->voice_cause(ag->self, v->tag);
        if (c) {
            if (a->cap) a->cap(a->cap_user, (u8)g, c, frames, n, at);
            if (a->capv) a->capv(a->capv_user, (u8)g, c, v->order, v->delay0, v->shape_len != 0, frames, n, at);
            return;
        }
    }
}

void app_audio_set_capture(AppAudio *a, AppAudioCapture fn, void *user)
{
    AU_OWN();
    if (!a) return;
    no_rescue(a);
    a->cap = fn, a->cap_user = user;
    a->mix.capture = fn || a->capv || a->nhm ? mix_capture : NULL, a->mix.capture_user = fn || a->capv || a->nhm ? a : NULL;
}

void app_audio_set_capture_voice(AppAudio *a, AppAudioCaptureVoice fn, void *user)
{
    AU_OWN();
    if (!a) return;
    no_rescue(a);
    a->capv = fn, a->capv_user = user;
    a->mix.capture = fn || a->cap || a->nhm ? mix_capture : NULL, a->mix.capture_user = fn || a->cap || a->nhm ? a : NULL;
}

u64 app_audio_mix_frames(const AppAudio *a) { AU_OWN(); return a ? a->mix.frames_rendered : 0; }

static void fx_cancel(void *u, FxInst *fi)
{
    AppAudio *a = u;
    if (a->pack_extra[slot_of(a, fi)]) packplay_cancel(a->pack, a->pack_extra[slot_of(a, fi)]), a->pack_extra[slot_of(a, fi)] = 0;
    if (narrator_event_cancel(a->nar, slot_of(a, fi))) {   // the theme's narrator's call, mispredicted
        if (fi->ev.kind != SM_EV_UI) return;   // (a menu event's own sound goes on below)
    }
    if (fi->ev.kind == SM_EV_PACK) {
        packplay_cancel(a->pack, fi->user);
        packplay_marker_cancel(a->pack, a->pack_marker[slot_of(a, fi)]);
        a->pack_marker[slot_of(a, fi)] = 0;
        return;
    }
    if (a->replaced[slot_of(a, fi)]) {
        themeplay_clip_cancel(a->theme, fi->user);
        a->replaced[slot_of(a, fi)] = false;
        return;
    }
    if (fi->ev.kind == SM_EV_UI) {   // a mispredicted menu sound: cut in 2 ms
        uiplayer_cancel(a->ui, fi->user);
        return;
    }
    AuGame *g = route(u, &fi->ev);
    if (g && g->cancel) g->cancel(g->self, fi);
}

static void fx_final(void *u, FxInst *fi)
{
    AppAudio *a = u;
    a->pack_extra[slot_of(a, fi)] = 0;
    if (narrator_event_final(a->nar, slot_of(a, fi)) && fi->ev.kind != SM_EV_UI) return;   // (the narrator's call plays out by itself)
    if (fi->ev.kind == SM_EV_PACK) {   // (plays out by itself; its marker stays its own lifetime)
        a->pack_marker[slot_of(a, fi)] = 0;
        return;
    }
    if (a->replaced[slot_of(a, fi)]) {   // (the clip plays out by itself)
        a->replaced[slot_of(a, fi)] = false;
        return;
    }
    if (fi->ev.kind == SM_EV_UI) return;   // (plays out by itself)
    AuGame *g = route(u, &fi->ev);
    if (g && g->final) g->final(g->self, fi);
}

static void rh_sched(AppAudio *a);

// The games' mix and the theme's, summed (each limited; the sum held under the same ceiling).
static void render_all(AppAudio *a, f32 *out, u32 frames)
{
    if (a->rh_pending && a->rh_sched_frame > a->rendered && a->rh_sched_frame < a->rendered + frames) {   // (a scheduled song starts inside this
        const u32 n1 = (u32)(a->rh_sched_frame - a->rendered);                                               // block: split there, sample-accurate)
        render_all(a, out, n1);
        render_all(a, out + 2 * n1, frames - n1);
        return;
    }
    rh_sched(a);
    a->rendered += frames;
    au_mix_render(&a->mix, out, frames);
    themeplay_render_add(a->theme, out, frames);
    packplay_render_add(a->pack, out, frames);
    uiplayer_render_add(a->ui, out, frames);
    tv_render_add(a->tv, out, frames, a->tv_vol);
    uisfx_render_add(a->sfx, out, frames);
    if (a->mono)
        for (u32 i = 0; i < frames; i++) out[2 * i] = out[2 * i + 1] = 0.5F * (out[2 * i] + out[2 * i + 1]);
}


// The rhythm fight's metronome (rhythmfight.h): a short generated click on the match's mixer, started on the tick of each beat (the same
// tick the beat's hits' own sounds start on: one clock), the bar's first beat higher.
void app_audio_click(AppAudio *a, bool accent)
{
    AU_OWN();
    static s16 pcm[2][AU_RATE / 25];
    static bool made;
    if (!a) return;
    if (!made) {
        for (s32 k = 0; k < 2; k++)
            for (u32 i = 0; i < sizeof pcm[0] / sizeof pcm[0][0]; i++) {
                const f32 t = (f32)i / (f32)AU_RATE, f = k ? 1900.0F : 1250.0F;
                pcm[k][i] = (s16)(sinf(6.2831853F * f * t) * expf(-t * 180.0F) * 22000.0F);
            }
        made = true;
    }
    static const AuPcm pc[2] = { { pcm[0], AU_RATE / 25, AU_RATE, 1, 0, 0 }, { pcm[1], AU_RATE / 25, AU_RATE, 1, 0, 0 } };
    AuVoiceDesc d = { &pc[accent ? 1 : 0], 0.8F, 0.5F, 1.0F, AU_BUS_SFX, 255, -1, 0.0F, 0, 0, 0 };
    au_voice_start(&a->mix, &d);
}

void app_audio_burst(AppAudio *a, f32 delay_ms, f32 level)
{
    AU_OWN();
    enum { N = AU_RATE * 3 / 20 };   // 150 ms
    static s16 pcm[N];
    static bool made;
    if (!a) return;
    if (!made) {   // filtered noise (a deterministic LCG through a band of two one-pole filters) and a low thump, 1 ms rise, ~30 ms fall
        u32 seed = 0x2545F491u;
        f32 lp = 0.0F, lp2 = 0.0F;
        for (u32 i = 0; i < N; i++) {
            seed = seed * 1664525u + 1013904223u;
            const f32 w = (f32)(s32)(seed >> 8) / 8388608.0F - 1.0F, t = (f32)i / (f32)AU_RATE;
            lp += 0.35F * (w - lp), lp2 += 0.02F * (lp - lp2);   // (~3 kHz low pass, the band above ~150 Hz)
            const f32 env = (t < 0.001F ? t / 0.001F : 1.0F) * expf(-t / 0.030F);
            const f32 thump = sinf(6.2831853F * 95.0F * t) * expf(-t / 0.045F) * (t < 0.001F ? t / 0.001F : 1.0F);
            pcm[i] = (s16)((1.6F * (lp - lp2) * env + 0.45F * thump) * 26000.0F);
        }
        made = true;
    }
    static const AuPcm pc = { pcm, N, AU_RATE, 1, 0, 0 };
    AuVoiceDesc d = { &pc, level > 0.0F && level <= 1.0F ? level : 1.0F, 0.5F, 1.0F, AU_BUS_SFX, 255, -1, 0.0F, 0, 0, 0 };
    const u32 h = au_voice_start(&a->mix, &d);
    AuVoice *v = au_voice_get(&a->mix, h);
    if (v && delay_ms > 0.0F && delay_ms < 2000.0F) v->delay = v->delay0 = (u32)(delay_ms * (f32)AU_RATE / 1000.0F + 0.5F);
}

// The timing test's music (timingtest.h): a voice on the music bus over the whole decoded file, its position slaved to the sim clock. `media_s` is the
// music's position the player should hear NOW (the sim's tick since the attempt began / 60); the mixer renders ahead of the speaker by what the output
// queue holds, so the voice is kept that far in front (in media time: the queue's real seconds x the game speed). A drift is corrected by nudging the
// rate (a proportional pull over a quarter second, at most 3 %), a larger error by a seek. `restart` cancels the voice first (a restart, a playback).
void app_audio_tt_quiet(bool quiet) { AU_OWN(); s_tt_quiet = quiet; }
void app_audio_night_narration(bool on) { AU_OWN(); s_nv_narr = on ? 1 : 0; }
void app_audio_night_narration_reset(void) { AU_OWN(); s_nv_narr = -1; }
// Off since 2026-12-22 (the player's call: the victory screen plays its song alone for now); $SM_VICTORY_NARRATOR=1 brings the lines back.
bool app_audio_victory_narrator_default(void)
{
    const char *e = SDL_getenv("SM_VICTORY_NARRATOR");
    return e && atoi(e) != 0;
}

void app_audio_tt_set(AppAudio *a, const s16 *pcm, u32 frames, u32 rate, u32 channels)
{
    AU_OWN();
    if (!a) return;
    no_rescue(a);
    a->tt_pcm = (AuPcm){ pcm, frames, rate, (u8)channels, 0, 0 };
    a->tt_have = pcm && frames && rate;
}

void app_audio_tt_sync(AppAudio *a, f64 media_s, f32 speed, bool restart)
{
    AU_OWN();
    if (!a || !a->tt_have) return;
    no_rescue(a);
    const f64 rate = (f64)a->tt_pcm.rate;
    f64 ahead_s = 0.0;
    if (a->stream) ahead_s = (f64)(SDL_GetAudioStreamQueued(a->stream) / (s32)(2 * sizeof(f32))) / (f64)AU_RATE * (f64)speed;
    const f64 target = (media_s + ahead_s) * rate;
    AuVoice *v = a->tt_voice ? au_voice_get(&a->mix, a->tt_voice) : NULL;
    if (restart && v) {
        au_voice_cancel(&a->mix, a->tt_voice);
        a->tt_voice = 0;
        v = NULL;
    }
    if (!v) {
        if (target >= (f64)a->tt_pcm.frames || target < 0.0) return;   // the song is over, or not begun (a playback's visual lead)
        AuVoiceDesc d = { &a->tt_pcm, 1.0F, 0.5F, speed, AU_BUS_MUSIC, 255, -1, 0.0F, 0, 0, 0 };
        a->tt_voice = au_voice_start(&a->mix, &d);
        v = a->tt_voice ? au_voice_get(&a->mix, a->tt_voice) : NULL;
        if (v) v->pos = target;
        return;
    }
    const f64 err_s = (target - v->pos) / rate;
    f32 pitch = speed;
    if (err_s > 0.05 || err_s < -0.05) v->pos = target;
    else {
        f32 corr = (f32)(err_s / 0.25);
        corr = corr > 0.03F ? 0.03F : corr < -0.03F ? -0.03F : corr;
        pitch = speed * (1.0F + corr);
    }
    v->pitch = pitch;
    v->step = (f32)(rate / (f64)AU_RATE) * pitch;
}

// --- the songs on a clock (the Rhythm Game, the rhythm studio) ------------------------------------------------------------------------------------

void app_audio_set_game_quiet(AppAudio *a, bool quiet) { AU_OWN(); if (a) a->game_quiet = quiet; }
void app_audio_set_music_quiet(AppAudio *a, bool quiet) { AU_OWN(); if (a) a->music_quiet = quiet; }
void app_audio_set_fighter_gain(AppAudio *a, f32 gain) { AU_OWN(); if (a) a->fighter_gain = isfinite(gain) && gain >= 0.0F && gain <= 1.0F ? gain : 1.0F; }
void app_audio_set_game_pitch(AppAudio *a, f32 pitch) { AU_OWN(); if (a) a->game_pitch = isfinite(pitch) && pitch >= 0.5F && pitch <= 2.0F ? pitch : 1.0F; }

void app_audio_bake_reset(AppAudio *a)
{
    AU_OWN();
    if (!a) return;
    fx_clear(&a->fx);
    au_voice_kill_all(&a->mix);
    au_mix_safety_reset(&a->mix);
}

static void rh_song_start(AppAudio *a, f64 pos)
{
    AuVoiceDesc d = { &a->rh_song, 1.0F, 0.5F, a->rh_pitch, AU_BUS_MUSIC, 255, -1, 0.0F, 0, 0, 0 };
    a->rh_song_voice = au_voice_start(&a->mix, &d);
    AuVoice *v = a->rh_song_voice ? au_voice_get(&a->mix, a->rh_song_voice) : NULL;
    if (v && pos > 0.0) v->pos = pos;
}

// A scheduled song whose frame 0 is due by the block about to render: started now, its position the frames it is late (render_all splits a
// block at the scheduled frame, so it is on time: 0 frames late; late only when scheduled in the past).
static void rh_sched(AppAudio *a)
{
    if (!a->rh_pending || a->rendered < a->rh_sched_frame) return;
    a->rh_pending = false;
    if (SDL_getenv("SM_RHS_LOG_CLOCK"))   // (dev: the lead-in's end, for timing checks)
        fprintf(stderr, "rhythm song: frame 0 at output frame %llu (scheduled %llu: %lld frames late)\n", (unsigned long long)a->rendered,
                (unsigned long long)a->rh_sched_frame, (long long)(a->rendered - a->rh_sched_frame));
    rh_song_start(a, (f64)(a->rendered - a->rh_sched_frame) * a->rh_song.rate / AU_RATE * a->rh_pitch);
}

void app_audio_rhythm_song(AppAudio *a, const s16 *pcm, u32 frames, u32 rate, u32 channels, f64 start_s, f32 pitch)
{
    AU_OWN();
    if (!a) return;
    no_rescue(a);
    if (a->rh_song_voice) au_voice_cancel(&a->mix, a->rh_song_voice), a->rh_song_voice = 0;
    if (a->rh_click_voice) au_voice_cancel(&a->mix, a->rh_click_voice), a->rh_click_voice = 0;
    if (a->rh_grain_voice) au_voice_cancel(&a->mix, a->rh_grain_voice), a->rh_grain_voice = 0;
    a->rh_pending = false;
    if (!pcm || !frames || start_s * rate >= (f64)frames) return;
    a->rh_pitch = pitch > 0.0F ? pitch : 1.0F;
    a->rh_song = (AuPcm){ pcm, frames, rate, (u8)channels, 0, 0 };
    if (start_s >= 0.0) rh_song_start(a, start_s * (f64)rate);
    else a->rh_pending = true, a->rh_sched_frame = a->rendered + rh_lead_frames(start_s * 1000.0, a->rh_pitch, AU_RATE);   // (a lead-in: the song later; rhythm_take.h)
}

// The song's position: rendered (the voice's; a scheduled one's, negative until it starts), and heard (less what the output queue holds).
// False without the song.
static bool rh_song_pos(AppAudio *a, f64 *render_s)
{
    if (a && a->rh_pending) {
        *render_s = -((f64)a->rh_sched_frame - (f64)a->rendered) / AU_RATE * a->rh_pitch;
        return true;
    }
    AuVoice *v = a && a->rh_song_voice ? au_voice_get(&a->mix, a->rh_song_voice) : NULL;
    if (!v || !a->rh_song.rate) return false;
    *render_s = v->pos / (f64)a->rh_song.rate;
    return true;
}

bool app_audio_rhythm_clock(AppAudio *a, f64 *heard_s)
{
    AU_OWN();
    f64 r;
    if (!a || !rh_song_pos(a, &r)) return false;
    if (!a->stream) return *heard_s = r, true;   // (an offline render: what is rendered is what is "heard")
    const f64 queued = (f64)(SDL_GetAudioStreamQueued(a->stream) / (s32)(2 * sizeof(f32))) / (f64)AU_RATE;
    *heard_s = r - queued * (f64)a->rh_pitch;   // (the queue's output seconds are fewer song seconds when slowed)
    return true;
}

bool app_audio_rhythm_render(AppAudio *a, f64 *render_s) { AU_OWN(); return a && rh_song_pos(a, render_s); }

// A voice that plays `pcm` (its frame 0 at song second start_s) sample-locked to the song's render position, at the song's speed.
static u32 rh_locked(AppAudio *a, u32 *voice, const AuPcm *pcm, f64 start_s, f64 now_s, AuBus bus)
{
    if (*voice) au_voice_release(&a->mix, *voice, AU_RATE / 100), *voice = 0;   // (a cut: the old one fades in 10 ms)
    if (!pcm || !pcm->frames) return 0;
    f64 r;
    const f64 at = rh_song_pos(a, &r) ? r : now_s;
    f64 pos = (at - start_s) * (f64)pcm->rate;
    if (pos < 0.0) pos = 0.0;
    if (pos >= (f64)pcm->frames) return 0;
    AuVoiceDesc d = { pcm, 1.0F, 0.5F, a->rh_pitch > 0.0F ? a->rh_pitch : 1.0F, bus, 255, -1, 0.0F, 0, 0, 0 };
    *voice = au_voice_start(&a->mix, &d);
    AuVoice *v = *voice ? au_voice_get(&a->mix, *voice) : NULL;
    if (v) v->pos = pos;
    return *voice;
}

void app_audio_rhythm_click(AppAudio *a, const AuPcm *click, f64 now_s)
{
    AU_OWN();
    if (a) no_rescue(a);
    if (a) rh_locked(a, &a->rh_click_voice, click, 0.0, now_s, AU_BUS_SFX);
}

// The Rhythm Game's song select preview (audio.h): one music voice on the music bus. A new one fades in while the old one fades out, so a
// spin through the list is a crossfade of what you land on, never a cut. The caller keeps the samples until the voice is gone (a fade later).
void app_audio_preview(AppAudio *a, const AuPcm *pcm, f64 start_s, f32 fade_s)
{
    AU_OWN();
    if (!a) return;
    no_rescue(a);
    const u32 fr = (u32)((fade_s > 0.02F ? fade_s : 0.02F) * (f32)AU_RATE);
    if (a->pv_voice && au_voice_alive(&a->mix, a->pv_voice)) au_voice_release(&a->mix, a->pv_voice, fr);
    a->pv_voice = 0, a->pv_pcm = NULL;
    if (!pcm || !pcm->frames || !pcm->rate) return;
    const f64 pos = start_s * (f64)pcm->rate;
    if (pos < 0.0 || pos >= (f64)pcm->frames) return;
    AuVoiceDesc d = { pcm, 1.0F, 0.5F, 1.0F, AU_BUS_MUSIC, 200, -1, 0.0F, 0, 0, 0 };
    a->pv_voice = au_voice_start(&a->mix, &d);
    AuVoice *v = a->pv_voice ? au_voice_get(&a->mix, a->pv_voice) : NULL;
    if (!v) return;
    v->pos = pos;
    au_voice_fade_in(&a->mix, a->pv_voice, fr);
    a->pv_pcm = pcm;
}

bool app_audio_preview_pos(const AppAudio *a, f64 *s)
{
    AU_OWN();
    if (!a || !a->pv_voice || !a->pv_pcm) return false;
    AuVoice *v = au_voice_get((AuMixer *)&a->mix, a->pv_voice);
    if (!v) return false;
    if (s) *s = v->pos / (f64)a->pv_pcm->rate;
    return true;
}

void app_audio_rhythm_grain(AppAudio *a, const AuPcm *grain)
{
    AU_OWN();
    if (!a) return;
    no_rescue(a);
    if (a->rh_grain_voice) au_voice_cancel(&a->mix, a->rh_grain_voice), a->rh_grain_voice = 0;   // (2 ms: a retrigger never clicks)
    if (!grain || !grain->frames) return;
    AuVoiceDesc d = { grain, 1.0F, 0.5F, 1.0F, AU_BUS_MUSIC, 255, -1, 0.0F, 0, 0, 0 };   // (the song's bus and volume)
    a->rh_grain_voice = au_voice_start(&a->mix, &d);
}

bool app_audio_game_music(const AppAudio *a, const char **game, const char **id)
{
    if (!a || !a->norm.have || !a->norm.id[0]) return false;
    *game = a->norm.game, *id = a->norm.id;
    return true;
}
bool app_audio_menu_song(const AppAudio *a, ShellSongInfo *out)
{
    if (!a || !a->mm.stream || a->mm.stopping || a->mm.clip_idx < 0 || a->mm.clip_idx >= a->mm.songs.n || a->mix.music_gen != a->mm.gen) return false;
    *out = a->mm.songs.info[a->mm.clip_idx];
    if (!out->title[0]) {   // (no info line: the file's name without its extension)
        snprintf(out->title, sizeof out->title, "%s", a->mm.songs.file[a->mm.clip_idx]);
        char *dot = strrchr(out->title, '.');
        if (dot) *dot = 0;
        for (char *c = out->title; *c; c++) if (*c == '_') *c = ' ';
    }
    return true;
}
bool app_audio_menu_song_art(const AppAudio *a, char *path, size_t n)
{
    ShellSongInfo si;
    char art[SHELLSONG_NAME];
    if (!app_audio_menu_song(a, &si) || !(a->mm.art >> a->mm.clip_idx & 1u) || !shellsong_art_name(a->mm.songs.file[a->mm.clip_idx], art, sizeof art))
        return false;
    snprintf(path, n, "%s/menu_music/%s", sm_data_dir(), art);
    return true;
}
ThemePlayer *app_audio_theme(AppAudio *a) { return a ? a->theme : NULL; }

void app_audio_theme_state(AppAudio *a, char *out, size_t n)
{
    AU_OWN();
    const ThemeDef *d = a ? themeplay_def(a->theme) : NULL;
    const ThemePack *pk = a ? packplay_pack(a->pack) : NULL;
    const ThemePlayStatus ts = a && a->theme ? themeplay_status(a->theme) : (ThemePlayStatus){ 0 };
    snprintf(out, n, "player=%016llx def=%s player_bg=%s narrator=%s pack=%s pack_victory=%s", (unsigned long long)themeplay_theme_id(a ? a->theme : NULL),
             d ? d->name : "-", ts.bg ? ts.bg : "-", a && a->nar_want[0] ? a->nar_want : "-", d && d->sound_pack[0] ? d->sound_pack : "-",
             pk && pk->music_victory[0] ? pk->music_victory : "-");
}
UiPlayer *app_audio_ui(AppAudio *a) { return a ? a->ui : NULL; }

// The select screen's balance (uiplayer.h UiPlayerBalance): on; dev: $SM_CSS_BALANCE=0 plays the fighters' sounds and the
// narrator's calls as extracted (before/after renders with --audio-wav).
static void ui_balance_env(UiPlayer *ui)
{
    const char *e = SDL_getenv("SM_CSS_BALANCE");
    if (e && e[0] == '0') uiplayer_set_balance(ui, (UiPlayerBalance){ false, false, false });
}

// The TV channel (tvchan.h): data/tv's playlist and media, when this machine has them.
static TvChan *tv_open_default(bool offline, bool audio)
{
    char dir[1100];
    snprintf(dir, sizeof dir, "%s/tv", sm_data_dir());
    TvChan *t = tv_create(dir, audio, offline);
    if (t && !tv_available(t)) {
        tv_destroy(t);
        return NULL;
    }
    return t;
}

// The shell's own sounds (uisfx.h): data/ui_sfx.toml and data/ui_sfx/media/, read on first use ($SM_UI_SFX=0: none for this run).
static UiSfx *sfx_get(AppAudio *a)
{
    if (!a->sfx && !a->sfx_tried) {
        a->sfx_tried = true;
        const char *off = SDL_getenv("SM_UI_SFX");
        if (!(off && off[0] == '0')) a->sfx = uisfx_create(sm_data_dir());
    }
    return a->sfx;
}

void app_audio_ui_sfx(AppAudio *a, s32 event)
{
    AU_OWN();
    if (a && event > 0 && event < UISFX_COUNT) uisfx_play(sfx_get(a), (UiSfxEvent)event);
}

void app_audio_ui_sfx_loop(AppAudio *a, bool on)
{
    // (asked for from the shell's draw each frame, inside an away section: kept, and told to the shell's sounds at the frame's top-up, app_audio_frame,
    // which comes before any of it is mixed)
    if (a) a->sfx_loop_want = on ? 1 : 0;
}

void app_audio_tv_hover(AppAudio *a, bool hover) { AU_OWN(); if (a) a->tv_hover = hover; }
bool app_audio_tv_live(const AppAudio *a) { return a && tv_live(a->tv); }
const TvItem *app_audio_tv_card(const AppAudio *a) { return a ? tv_card(a->tv) : NULL; }
Video *app_audio_tv_video(const AppAudio *a) { return a ? tv_video(a->tv) : NULL; }

// What the device's thread mustn't mix: samples a caller owns and may free or change without asking the audio first (the rhythm songs,
// stems and clicks, the song select's preview, the timing test's file), and the captures, event logs and shapes, whose callbacks reach
// the caller's own state (the rhythm modes and studio: they keep the old push model).
static void no_rescue(AppAudio *a) { atomic_store(&a->dev_rescue_ok, false); }
static bool rescue_ok(AppAudio *a)
{
    if (a->dev_rescue_env < 0) a->dev_rescue_env = SDL_getenv("SM_AUDIO_RESCUE") ? atoi(SDL_getenv("SM_AUDIO_RESCUE")) != 0 : 1;
    if (!a->dev_rescue_env || a->cap || a->capv || a->ev_log || a->ev_shape || a->rh_pending) return false;
    const u32 caller[] = { a->rh_song_voice, a->rh_click_voice, a->rh_grain_voice, a->pv_voice, a->tt_voice };
    for (u32 i = 0; i < SM_ARRAY_COUNT(caller); i++)
        if (caller[i] && au_voice_alive(&a->mix, caller[i])) return false;
    return true;
}

// SDL's get callback, on the device's thread, before each pull of `total` bytes (`additional` of them not queued). The main thread tops
// the queue up once a frame (app_audio_frame); when a frame runs long the queue runs dry and the device plays silence: an underrun,
// counted here. If the main thread is away (audioown.h: a load, the swap, a frame's draw) and this pull leaves less than another, the
// mix it would have made is made here, to the same depth: the main thread's next top-up finds the queue full.
static void SDLCALL dev_pull(void *user, SDL_AudioStream *st, int additional, int total)
{
    AppAudio *a = user;
    const int fb = (int)(2 * sizeof(f32));
    atomic_fetch_add(&a->dev_pulls, 1u);
    if (!atomic_load(&a->dev_topup_ns)) return;   // (nothing fed yet: the stream's first frames)
    const s32 avail = SDL_GetAudioStreamQueued(st) / fb, want = total / fb, shortf = additional / fb;
    s32 made = 0;
    if (avail - want < want && atomic_load(&a->dev_rescue_ok) && audioown_try()) {
        s32 need = (s32)a->queue_frames - avail;
        if (need < shortf) need = shortf;
        if (need > QUEUE_CINE_FRAMES) need = QUEUE_CINE_FRAMES;
        if (need > 0 && atomic_load(&a->dev_rescue_ok)) {   // (again under the lock: the main thread may have just turned it off)
            const u64 t0 = SDL_GetTicksNS();
            render_all(a, a->scratch, (u32)need);
            SDL_PutAudioStreamData(st, a->scratch, need * fb);
            const u64 ns = SDL_GetTicksNS() - t0;
            made = need;
            atomic_fetch_add(&a->dev_rescues, 1u), atomic_fetch_add(&a->dev_rescue_frames, (u64)need);
            if (ns > atomic_load(&a->dev_rescue_max_ns)) atomic_store(&a->dev_rescue_max_ns, ns);
        }
        audioown_drop();
    }
    if (shortf > made) {
        atomic_fetch_add(&a->dev_underruns, 1u), atomic_fetch_add(&a->dev_short_frames, (u64)(shortf - made));
        static int log = -1;   // $SM_AUDIO_DEVLOG=1 (dev): each underrun, from the device's thread
        if (log < 0) log = SDL_getenv("SM_AUDIO_DEVLOG") && atoi(SDL_getenv("SM_AUDIO_DEVLOG")) != 0;
        if (log)
            SDL_Log("audio: device underrun: %d of %d frames short (%d queued), %.1f ms after the main thread's last top-up, the device's thread %s", (int)(shortf - made),
                    (int)want, (int)avail, (double)(SDL_GetTicksNS() - atomic_load(&a->dev_topup_ns)) * 1e-6,
                    !atomic_load(&a->dev_rescue_ok) ? "not allowed to mix" : made ? "mixed too little" : "found the main thread holding the audio");
    }
}

AppAudioDeviceStats app_audio_device_stats(const AppAudio *a)
{
    AppAudioDeviceStats d = { 0 };
    if (!a) return d;
    AppAudio *m = (AppAudio *)a;
    d.pulls = atomic_load(&m->dev_pulls), d.underruns = atomic_load(&m->dev_underruns), d.rescues = atomic_load(&m->dev_rescues);
    d.short_ms = (f64)atomic_load(&m->dev_short_frames) * 1000.0 / (f64)AU_RATE;
    d.rescue_ms = (f64)atomic_load(&m->dev_rescue_frames) * 1000.0 / (f64)AU_RATE;
    d.rescue_max_ms = (f64)atomic_load(&m->dev_rescue_max_ns) * 1e-6;
    return d;
}

AppAudio *app_audio_create(void)
{
    AU_OWN();
    AppAudio *a = calloc(1, sizeof *a);
    a->sfx_loop_want = -1;
    au_mix_init(&a->mix);
    a->mix.on_start = mix_on_start, a->mix.on_start_user = a;   // (a hit sound's level in a mixed match, a shape's: mix_on_start)
    a->fighter_gain = 1.0F;
    a->game_pitch = 1.0F;
    au_musnorm_init(&a->norm);
    a->theme = themeplay_create();
    a->pack = packplay_create(false);
    themeplay_set_latency(a->theme, (f32)QUEUE_FRAMES / (f32)AU_RATE);   // (what is queued ahead of the device)
    a->ui = uiplayer_create();
    ui_balance_env(a->ui);
    FxHooks h = { a, fx_want, fx_spawn, fx_cancel, fx_final, NULL };
    fx_init(&a->fx, &h);
    a->nar = narrator_create(&a->mix);
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SDL_Log("audio: init failed (%s); sound off", SDL_GetError());
        return a;
    }
    SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, AU_RATE };
    a->dev_rescue_env = -1;
    a->queue_frames = QUEUE_FRAMES;
    a->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, dev_pull, a);
    if (!a->stream) {
        SDL_Log("audio: no playback device (%s); sound off", SDL_GetError());
        return a;
    }
    audioown_init();   // (this thread holds the audio from now on; the device's may mix while it is away)
    SDL_ResumeAudioStreamDevice(a->stream);
    SDL_Log("audio: output on SDL's %s driver", SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?");
    a->ready = true;
    return a;
}

AppAudio *app_audio_create_offline(void)
{
    AU_OWN();
    AppAudio *a = calloc(1, sizeof *a);
    a->sfx_loop_want = -1;
    au_mix_init(&a->mix);
    a->mix.on_start = mix_on_start, a->mix.on_start_user = a;   // (a hit sound's level in a mixed match, a shape's: mix_on_start)
    a->fighter_gain = 1.0F;
    a->game_pitch = 1.0F;
    au_musnorm_init(&a->norm);
    a->offline = true;
    a->theme = themeplay_create();
    a->pack = packplay_create(true);
    themeplay_set_offline(a->theme, true);   // (its videos wait for their decoders: every render alike)
    a->ui = uiplayer_create();
    ui_balance_env(a->ui);
    FxHooks h = { a, fx_want, fx_spawn, fx_cancel, fx_final, NULL };
    fx_init(&a->fx, &h);
    a->nar = narrator_create(&a->mix);
    a->ready = true;   // no stream: app_audio_render pulls the mix
    return a;
}

void app_audio_render(AppAudio *a, f32 *out, u32 frames)
{
    AU_OWN();
    if (a) render_all(a, out, frames);
}

static void drop_match(AppAudio *a)
{
    a->events += a->fx.spawned;
    a->cancelled += a->fx.cancelled;
    a->finals += a->fx.finals;
    // the adapters' instances go with them; the menus' sounds stay (a rollback across LOADING's first tick re-emits
    // its stage pick: the queue must still know it, or it would play twice)
    static FxInst ui[FX_MAX];
    static bool keep[FX_MAX];
    for (u32 i = 0; i < FX_MAX; i++)
        if ((keep[i] = a->fx.inst[i].alive && a->fx.inst[i].ev.kind == SM_EV_UI)) ui[i] = a->fx.inst[i];
    fx_clear(&a->fx);
    for (u32 i = 0; i < FX_MAX; i++)
        if (keep[i]) a->fx.inst[i] = ui[i];
    for (s32 g = 0; g < SM_GAME_COUNT; g++) {
        if (a->game[g].self && a->game[g].destroy) a->game[g].destroy(a->game[g].self);
        memset(&a->game[g], 0, sizeof a->game[g]);
    }
    a->melee = NULL;
    a->ssb64 = NULL;
    a->brawl = NULL;
    a->sm4sh = NULL;
    a->ult = NULL;
    a->have_match = false;
    a->deferred = 0;
    au_label_set_world(NULL);
}

static void menu_track_drop(AppAudio *a);
static void mm_drop(AppAudio *a);   // (the shell's menu music, below)

static void ult_pf_join(AppAudio *a);

void app_audio_destroy(AppAudio *a)
{
    AU_OWN();
    if (!a) return;
    ult_pf_join(a);   // (an Ultimate prefetch still running: it reads only its own copy of the setup)
    if (a->stream) {   // (first: no device pull runs from here on)
        no_rescue(a);
        const AppAudioDeviceStats d = app_audio_device_stats(a);
        SDL_DestroyAudioStream(a->stream), a->stream = NULL;
        SDL_Log("audio: device: %u pulls, %u underruns (%.1f ms of silence), %u mixed on the device's thread while the main thread was away "
                "(%.1f ms of sound, the longest mix %.2f ms)", d.pulls, d.underruns, d.short_ms, d.rescues, d.rescue_ms, d.rescue_max_ms);
        audioown_report();
    }
    hm_report(a);
    // The session's hook let go of (as app_effects_destroy does): the session can outlive the audio (SDL_AppQuit frees the local
    // one after this), and its fsession_free calls every hooked presenter's gone. Left hooked, that call read this freed AppAudio:
    // a player's crash on quitting from the character select (2026-12-27). A session already freed (netplay frees its own) let go
    // of us itself: a->session is NULL then.
    if (a->session && a->session->present[FSESSION_PRESENT_AUDIO].user == a)
        memset(&a->session->present[FSESSION_PRESENT_AUDIO], 0, sizeof a->session->present[0]);
    a->session = NULL;   // (nothing steps it after this)
    drop_match(a);
    menu_track_drop(a);
    mm_drop(a);
    packplay_destroy(a->pack);
    free(a->nv.jingle), a->nv.jingle = NULL;   // (the night jingle; the mixer goes with it)
    narrator_destroy(a->nv_nar);
    narrator_destroy(a->nar);
    for (s32 i = 0; i < a->nhud; i++) free(a->hud[i].data);
    SDL_Log("audio: %llu frames; %llu sound events (%llu cancelled by rollback, %llu final), %u voices started (%u stolen, %u refused); "
            "safety: %u faults, %u trips, %llu limited frames",
            (unsigned long long)a->frames, (unsigned long long)a->events, (unsigned long long)a->cancelled,
            (unsigned long long)a->finals, a->mix.started, a->mix.stolen, a->mix.refused, a->mix.faults, a->mix.trips,
            (unsigned long long)a->mix.limited_frames);
    {   // the sounds' labels (au_label.h): how many voices of each, and how they were decided
        u32 bl[AU_LABEL_COUNT], bh[AU_HOW_COUNT], be[AU_EL_COUNT];
        au_label_counts(bl, bh, be);
        char line[1024];
        size_t at = 0;
        for (u32 i = 1; i < AU_LABEL_COUNT && at < sizeof line - 32; i++)
            if (bl[i]) at += (size_t)snprintf(line + at, sizeof line - at, " %s %u", kAuLabelNames[i], bl[i]);
        at += (size_t)snprintf(line + at, sizeof line - at, ";");
        for (u32 i = 1; i < AU_HOW_COUNT && at < sizeof line - 32; i++)
            if (bh[i]) at += (size_t)snprintf(line + at, sizeof line - at, " %s %u", kAuHowNames[i], bh[i]);
        if (bh[AU_HOW_HINT] + bh[AU_HOW_CAUSE] + bh[AU_HOW_NAME] + bh[AU_HOW_LOUDNESS] + bh[AU_HOW_OTHER] + bh[AU_HOW_OVERRIDE]) SDL_Log("audio: labels:%s", line);
    }
    au_musnorm_free(&a->norm);

    themeplay_destroy(a->theme);
    tv_destroy(a->tv);
    uisfx_destroy(a->sfx);
    uiplayer_destroy(a->ui);
    free(a);
}

// The stage's own track the stage-track popup chose (PARTY_TRACK_GAME 1..n: SessionStage.tracks, from
// data/picks.toml), NULL: the game's own pick for the stage.
static const char *chosen_song(const FSession *s)
{
    const PartyState *pa = &s->st.party;
    const MatchDesc *d = &s->st.desc;
    const SessionContent *c = s->content;
    if (PARTY_TRACK_KIND(pa->track) != PARTY_TRACK_GAME || !c) return NULL;
    u8 k = PARTY_TRACK_INDEX(pa->track);
    if (!k || d->stage < 0 || d->stage >= c->nstages || k > c->stages[d->stage].ntracks) return NULL;
    return c->stages[d->stage].tracks[k - 1];
}

// Melee's setup for a descriptor: its fighters, and its stage (the music) when the stage is Melee's.
static void melee_setup(const MatchDesc *d, const SessionContent *c, MeleeAudioSetup *st)
{
    memset(st, 0, sizeof *st);
    for (s32 i = 0; i < 8; i++) st->fighter_kinds[i] = -1;
    if (d->stage_game == MGAME_MELEE && d->stage >= 0 && d->stage < c->nstages) st->stage = melee_stage_name(c->stages[d->stage].gkind);
    for (s32 p = 0; p < SESSION_MAX_PLAYERS && st->nfighters < 8; p++) {
        if (!d->slot[p].active) continue;
        if (d->slot[p].game == MGAME_MELEE) st->fighter_kinds[st->nfighters++] = d->slot[p].kind;
        // a pair's other fighters (Half n Half, a rotation: MatchDesc.rot; the first is the slot's own)
        for (s32 k = 1; k < d->rot[p].n && k < MATCH_ROT_MAX && st->nfighters < 8; k++)
            if (d->rot[p].game[k] == MGAME_MELEE) st->fighter_kinds[st->nfighters++] = d->rot[p].kind[k];
    }
}

// A match slot's costume as its game numbers it (SessionCostume.slot: the costume banks' _c<NN>); the slot holds the
// roster entry's costume index.
static s32 slot_costume(const SessionContent *c, const MatchSlot *sl)
{
    const s32 r = c ? session_roster_find(c, sl->game, sl->kind) : -1;
    return r >= 0 ? session_costume(c, r, sl->costume).slot : sl->costume;
}

// Whose sounds an entity's are (AuSetup.who): a fighter body's kind (a form's own) and its player's
// costume, or those of the fighter that owns an article. Read between steps; presentation only. The
// results too: the live winner is the match's World going on (reslive.h), its voice its costume's.
static bool who(void *u, s32 entity, s32 *kind, s32 *costume)
{
    const AppAudio *a = u;
    const FSession *s = a->session;
    if (!s || !a->have_match || (s->st.phase != SESSION_MATCH && s->st.phase != SESSION_RESULTS)) return false;
    const World *w = &s->sim.world;
    for (s32 hop = 0; hop < 4 && entity >= 0 && entity < w->nentities; hop++) {
        const Entity *e = &w->entities[entity];
        if (e->kind == SM_KIND_FIGHTER || e->kind == SM_KIND_DORMANT) {
            const CharData *cd = entity_char(w, e);
            s32 port = e->fighter.port;
            if (!cd || port < 0 || port >= SESSION_MAX_PLAYERS) return false;
            *kind = cd->kind;
            *costume = slot_costume(s->content, &a->match.slot[port]);
            return true;
        }
        if (e->link.owner == SM_NO_ENTITY) return false;
        entity = (s32)((u32)e->link.owner & 0xFFu);   // (entity_handle: the slot below the generation)
    }
    return false;
}

// The setup of a game other than Melee for a descriptor (au_game.h): its fighters (with the other
// bodies their players bring: a form's banks are its own) and costumes, and the stage when it is that
// game's (its adapter then plays the music). False if the game isn't in the match.
static bool game_setup(const MatchDesc *d, const SessionContent *c, s32 mgame, bool enemies, AuSetup *st)
{
    memset(st, 0, sizeof *st);
    st->stage = -1;
    for (s32 i = 0; i < AU_SETUP_FIGHTERS; i++) st->fighter_kinds[i] = -1;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS && st->nfighters < AU_SETUP_FIGHTERS; p++) {
        if (!d->slot[p].active) continue;
        // the player's fighters of this game: its slot's, and a pair's others (Half n Half, a rotation: MatchDesc.rot; entry 0 is the slot's own)
        for (s32 f = 0; f < 1 + (s32)d->rot[p].n && f < 1 + MATCH_ROT_MAX; f++) {
            MatchSlot fs = d->slot[p];
            if (f > 0) {
                const s32 k = f - 1;
                if (k == 0 || d->rot[p].game[k] == MGAME_COUNT) continue;
                fs.game = d->rot[p].game[k], fs.kind = d->rot[p].kind[k], fs.costume = d->rot[p].costume[k] < 0 ? 0 : d->rot[p].costume[k];
            }
            if (fs.game != mgame) continue;
            s32 kinds[SM_PLAYER_BODIES], nk = 0;
            kinds[nk++] = fs.kind;
            const GameModule *gm = fsession_game_module(fs.game);
            SmBodySpec b[SM_PLAYER_BODIES];
            u32 nb = gm && gm->bodies ? gm->bodies(fs.kind, b, SM_PLAYER_BODIES - 1) : 0;
            for (u32 j = 0; j < nb; j++) kinds[nk++] = b[j].kind;
            for (s32 j = 0; j < nk && st->nfighters < AU_SETUP_FIGHTERS; j++) {
                st->fighter_costumes[st->nfighters] = slot_costume(c, &fs);
                st->fighter_kinds[st->nfighters++] = kinds[j];
            }
        }
    }
    if (d->stage_game == mgame && d->stage >= 0 && d->stage < c->nstages) {
        st->music = true;
        st->stage = c->stages[d->stage].gkind;
        switch (mgame) {
        case MGAME_BRAWL: st->stage_name = match_brawl_stage(st->stage); break;
        case MGAME_SM4SH: st->stage_name = match_sm4sh_stage(st->stage); break;
        case MGAME_ULTIMATE: st->stage_name = match_ult_stage(st->stage); break;
        default: break;   // SSB64: the ground kind is the stage
        }
    }
    if (s_tt_quiet) st->music = false;
    // Smash 4's narrator for an Ultimate winner: the results' "the winner is..." (route), whichever game's stage it is (the results'
    // narrator speaks in the winning fighter's game: fsession.c results_narrate)
    bool narrator = false;
    if (mgame == MGAME_SM4SH)
        for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) narrator |= d->slot[p].active && d->slot[p].game == MGAME_ULTIMATE;
    // Brawl's Subspace enemies (fsession_has_enemies) are Brawl entities: their sounds come from Brawl's banks whatever the fighters' and the stage's games
    // (research/crossgame.md §2.13; before, with no Brawl fighter or stage there was no Brawl adapter and every enemy sound was dropped)
    return st->nfighters > 0 || st->music || narrator || (enemies && mgame == MGAME_BRAWL);
}

// A game's adapter is built once its game's importer lock is free (sm_lock.h), as the effects' are (effects.c): an importer job
// (the match's stage model) may hold it for a few hundred ms at LOADING's start, and the main thread used to wait for it here
// (docs/PLAYTEST.md "Our app's load": Ultimate's banks waited for Final Destination's model). main.c's match_ready holds LOADING
// until none is deferred: the same adapters at the match's first tick. A busy lock is only tried for the first DEFER_BLOCK_NS
// (the main thread kept free: it draws the loading screen and, in a room, keeps the peers hearing from it; it was 0.4 s, and a
// cold Ultimate's 43 s wait on the main thread had a room's host take the PC for gone: netplay.h NETPLAY_SILENCE_MS); past it
// the build waits for the lock, as before.
#define DEFER_BLOCK_NS 30000000000ull

// Whether the deferred adapter of `game` is built now (its bit cleared): its game's lock taken (held for the build, so an
// importer job waits for this short build rather than this thread for the job; the caller unlocks), or waited for once late.
static bool take(AppAudio *a, s32 game, bool late)
{
    const u32 bit = 1u << game;
    if (!(a->deferred & bit)) return false;
    if (late && !sm_trylock(game)) {   // (the wait for an importer job of its game: an away section, audioown.h; the lock is the importer's, never the audio's)
        SDL_Log("audio: %s's adapter waits for its game's lock (%.1f s into the loading)", game == SM_GAME_ULTIMATE ? "Ultimate" : "a game",
                (double)(SDL_GetTicksNS() - a->defer_since_ns) * 1e-9);
        audioown_away_begin();
        sm_lock(game);
        audioown_away_end();
    } else if (!late && !sm_trylock(game)) return false;
    a->deferred &= ~bit;
    return true;
}

bool app_audio_match_ready(const AppAudio *a) { AU_OWN(); return !a || !a->deferred; }

// The results music's table (data/victory/themes.toml), read once.
static bool resm_ready(AppAudio *a)
{
    if (!a->resm_tried) {
        char err[200] = "";
        a->resm_tried = true;
        a->resm_ok = resmusic_load(&a->resm, err, sizeof err) == 0;
        if (!a->resm_ok) SDL_Log("audio: results music: %s", err);
    }
    return a->resm_ok;
}

// The songs the results screen may play for a match, each fighter of game `mgame` its winner: its jingle and the game's results
// theme (resmusic_cue), at most AU_SETUP_SONGS, into out[] (ids as the adapter's play_song takes them); their count. They are fetched
// with the adapter's files at LOADING (ult_audio_prefetch), so the jingle's start reads the cache only.
static u32 results_songs(AppAudio *a, const MatchDesc *d, const SessionContent *c, s32 mgame, char out[][RM_ID])
{
    if (!c || !resm_ready(a) || !resmusic_enabled()) return 0;
    u32 n = 0;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        const MatchSlot *sl = &d->slot[p];
        if (!sl->active || sl->game != mgame) continue;
        s32 f = sl->fighter;
        if (f < 0) {
            const s32 r = session_roster_find(c, sl->game, sl->kind);
            f = r >= 0 ? c->roster[r].fighter : -1;
        }
        const Manifest *mf = c->manifest;
        ResCue cue;
        if (!mf || f < 0 || f >= mf->count || !resmusic_cue(&a->resm, mf, mgame, mf->f[f].id, &cue)) continue;
        const char *ids[2] = { cue.jingle, cue.results };
        for (u32 k = 0; k < 2; k++) {
            bool dup = !ids[k][0];
            for (u32 j = 0; j < n && !dup; j++) dup = !strcmp(out[j], ids[k]);
            if (!dup && n < AU_SETUP_SONGS - 1) snprintf(out[n++], RM_ID, "%s", ids[k]);
        }
    }
    return n;
}

static int ult_pf_main(void *user)
{
    AppAudio *a = user;
    ult_audio_prefetch(&a->ult_pf_setup);
    SDL_SetAtomicInt(&a->ult_pf_done, 1);
    return 0;
}

static void ult_pf_join(AppAudio *a)
{
    if (!a->ult_pf) return;
    SDL_WaitThread(a->ult_pf, NULL);
    a->ult_pf = NULL;
}

// Whether Ultimate's adapter may be built for `st`: its files fetched ahead of it (ult_audio_prefetch) on a thread, started
// here on the first call of a match. A thread that can't be made: the build reads (and extracts) them itself, as before.
static bool ult_prefetched(AppAudio *a, const AuSetup *st)
{
    if (a->ult_pf_ok) return true;
    if (a->ult_pf) {
        if (!SDL_GetAtomicInt(&a->ult_pf_done)) return false;
        ult_pf_join(a);
        if (a->ult_pf_mine) {
            a->ult_pf_ok = true;
            SDL_Log("audio: Ultimate's sound files fetched ahead of its build in %.0f ms (a thread)", (double)(SDL_GetTicksNS() - a->ult_pf_ns) * 1e-6);
            return true;
        }
    }
    a->ult_pf_setup = *st;
    a->ult_pf_setup.who = NULL, a->ult_pf_setup.who_user = NULL;
    snprintf(a->ult_pf_stage, sizeof a->ult_pf_stage, "%s", st->stage_name ? st->stage_name : "");
    snprintf(a->ult_pf_song, sizeof a->ult_pf_song, "%s", st->song ? st->song : "");
    a->ult_pf_setup.stage_name = st->stage_name ? a->ult_pf_stage : NULL;
    a->ult_pf_setup.song = st->song ? a->ult_pf_song : NULL;
    for (u32 i = 0; i < AU_SETUP_SONGS; i++) {
        snprintf(a->ult_pf_songs[i], RM_ID, "%s", st->songs_ahead[i] ? st->songs_ahead[i] : "");
        a->ult_pf_setup.songs_ahead[i] = st->songs_ahead[i] ? a->ult_pf_songs[i] : NULL;
    }
    SDL_SetAtomicInt(&a->ult_pf_done, 0);
    a->ult_pf_ns = SDL_GetTicksNS();
    a->ult_pf = SDL_CreateThread(ult_pf_main, "ult audio prefetch", a);
    a->ult_pf_mine = a->ult_pf != NULL;
    if (!a->ult_pf) a->ult_pf_ok = true;
    return a->ult_pf_ok;
}

// BUILD_AWAY: an adapter's build (its banks read and decoded: a few hundred ms for Ultimate's fighters on a cold cache) is an away section
// (audioown.h). It touches no audio state before its first call to the mixer (au_mix_set_policy, a ticker, its song: AU_OWN takes the audio
// back there, and the rest of the build is the main thread's as before), so the device's thread may mix through the reading.
//
// The other games' adapters (SSB64, Brawl, Smash 4, Ultimate), each for its own fighters and, when the
// stage is its game's, the music.
static void build_others(AppAudio *a, const FSession *s, bool late)
{
    const MatchDesc *d = &s->st.desc;
    const SessionContent *c = s->content;
    static const struct { s32 mgame; GameId game; const char *name; } kGames[] = {
        { MGAME_SSB64, SM_GAME_SSB64, "SSB64" }, { MGAME_BRAWL, SM_GAME_BRAWL, "Brawl" },
        { MGAME_SM4SH, SM_GAME_SM4SH, "Smash 4" }, { MGAME_ULTIMATE, SM_GAME_ULTIMATE, "Ultimate" },
    };
    for (u32 i = 0; i < SM_ARRAY_COUNT(kGames); i++) {
        GameId g = kGames[i].game;
        if (a->game[g].self || !(a->deferred & (1u << g))) continue;   // built already
        AuSetup st;
        if (!game_setup(d, c, kGames[i].mgame, fsession_has_enemies(s, d), &st)) {   // (not in this match: nothing to wait for)
            a->deferred &= ~(1u << g);
            continue;
        }
        if (st.music) st.song = chosen_song(s);
        st.play_local = true;   // (a sound's or a song's file read at play time comes from what was fetched: never an extraction mid-match)
        char ahead[AU_SETUP_SONGS][RM_ID];
        const u32 nahead = g == SM_GAME_ULTIMATE ? results_songs(a, d, c, kGames[i].mgame, ahead) : 0;
        for (u32 k = 0; k < nahead; k++) st.songs_ahead[k] = ahead[k];
        if (g == SM_GAME_ULTIMATE && !ult_prefetched(a, &st)) continue;   // not yet: its files are being fetched (a thread)
        if (!take(a, g, late)) continue;   // not yet: its game's importer lock is busy
        if (st.song) SDL_Log("audio: %s plays the picked track %s", kGames[i].name, st.song);
        st.who = who;
        st.who_user = a;
        void *ad = NULL;
        AuGame ag;
        memset(&ag, 0, sizeof ag);
        audioown_away_begin();   // (BUILD_AWAY)
        switch (g) {
        case SM_GAME_SSB64:
            if ((a->ssb64 = ssb64_audio_create(&a->mix, &st))) ad = a->ssb64, ag = ssb64_audio_game(a->ssb64);
            break;
        case SM_GAME_BRAWL:
            if ((a->brawl = brawl_audio_create(&a->mix, &st))) ad = a->brawl, ag = brawl_audio_game(a->brawl);
            break;
        case SM_GAME_SM4SH:
            if ((a->sm4sh = sm4sh_audio_create(&a->mix, &st))) ad = a->sm4sh, ag = sm4sh_audio_game(a->sm4sh);
            break;
        case SM_GAME_ULTIMATE:
            if ((a->ult = ult_audio_create(&a->mix, &st))) ad = a->ult, ag = ult_audio_game(a->ult);
            break;
        default: break;
        }
        audioown_away_end();
        if (ad) a->game[g] = ag;
        SDL_Log("audio: %s sound for %s with %d fighters: %s", kGames[i].name,
                st.stage_name ? st.stage_name : st.music ? "its stage" : "another game's stage", (int)st.nfighters,
                ad ? "ready" : "unavailable");
        char what[48];
        snprintf(what, sizeof what, "sound %s", kGames[i].name);
        loadtrace_mark(what);
        sm_unlock(g);
    }
}

// The adapters still deferred, those whose game's lock is free now (all of them once late).
static void build_step(AppAudio *a, const FSession *s)
{
    const MatchDesc *d = &s->st.desc;
    const SessionContent *c = s->content;
    const bool late = SDL_GetTicksNS() - a->defer_since_ns > DEFER_BLOCK_NS;
    build_others(a, s, late);
    bool melee_fighters = false;
    for (s32 p = 0; p < SESSION_MAX_PLAYERS; p++) {
        melee_fighters |= d->slot[p].active && d->slot[p].game == MGAME_MELEE;
        for (s32 k = 1; k < d->rot[p].n && k < MATCH_ROT_MAX; k++) melee_fighters |= d->slot[p].active && d->rot[p].game[k] == MGAME_MELEE;
    }
    if (!(d->stage_game == MGAME_MELEE || melee_fighters) || a->melee) a->deferred &= ~(1u << SM_GAME_MELEE);
    if (take(a, SM_GAME_MELEE, late)) {
        MeleeAudioSetup st;
        melee_setup(d, c, &st);
        if (d->stage_game != MGAME_MELEE) st.stage = NULL;   // another game's stage: the music is that game's

        audioown_away_begin();   // (BUILD_AWAY)
        a->melee = melee_audio_create(&a->mix, &st);
        audioown_away_end();
        if (st.stage && chosen_song(s)) {
            melee_audio_set_song(a->melee, chosen_song(s));
            SDL_Log("audio: Melee plays the picked track %s", chosen_song(s));
        }
        if (a->melee) a->game[SM_GAME_MELEE] = melee_audio_game(a->melee);
        SDL_Log("audio: Melee sound for %s with %d fighters: %s", st.stage ? st.stage : "another game's stage",
                (int)st.nfighters, a->melee ? "ready" : "unavailable");
        loadtrace_mark("sound Melee");
        sm_unlock(SM_GAME_MELEE);
    }
    if (!a->deferred) loadtrace_mark("sound ready");
}

// The adapters for the match about to start (LOADING) or running: each game's for its own fighters,
// and the stage's game's for the music.
static void build_match(AppAudio *a, const FSession *s)
{
    packtrig_reset(&a->trig);
    mm_drop(a);   // (the shell's menu music, if its fade isn't over: the match's adapters take the mixer)
    a->match = s->st.desc;
    a->have_match = true;
    au_label_set_world(&s->sim.world);   // (the sounds' labels read what started each one: the World right after the step that emitted it, au_label.h)
    a->results_quiet = false;
    a->deferred = 0;
    au_mix_safety_reset(&a->mix);   // a new match's audio: re-arm the runaway guard, fade in
    if (!a->ready || !s->content) return;
    a->deferred = 1u << SM_GAME_SSB64 | 1u << SM_GAME_MELEE | 1u << SM_GAME_BRAWL | 1u << SM_GAME_SM4SH | 1u << SM_GAME_ULTIMATE;
    a->defer_since_ns = SDL_GetTicksNS();
    a->ult_pf_ok = false, a->ult_pf_mine = false;   // (a prefetch still running is the last match's)
    build_step(a, s);
}

// --- the victory screen's music (resmusic.h) ----------------------------------------------------------------------

static AuGame *rc_adapter(AppAudio *a)
{
    const s32 g = (s32)a->rc.cue.game + 1;   // (GameId: ManifestGame + 1)
    return g > 0 && g < SM_GAME_COUNT && a->game[g].self && a->game[g].play_song ? &a->game[g] : NULL;
}

// Start what `ph` calls for from the winner's game's adapter; false if it can't (not found, no adapter).
static bool rc_play(AppAudio *a, RmPhase ph, u32 t)
{
    AuGame *g = rc_adapter(a);
    const char *id = ph == RM_JINGLE ? a->rc.cue.jingle : ph == RM_RESULTS ? a->rc.cue.results : "";
    if (!g || !id[0]) return false;
    const bool ok = g->play_song(g->self, id);
    SDL_Log("audio: results music: %s %s %s at results tick %u (session tick %llu)", ph == RM_JINGLE ? "jingle" : "results theme", id, ok ? "started" : "NOT FOUND",
            (unsigned)t, (unsigned long long)a->final_tick);
    return ok;
}

// Once per frame. On the results screen: work the cue out (the winner's fighter -> its jingle and the game's results theme), start the jingle
// when the paper has landed, and hand over to the results theme when the jingle's stream ends. A viewer who joins later starts at the phase
// the cue's clock says (its jingle from the top, or the results theme once the jingle is over). Outside the results: forget it.
// The voice the night victory screen speaks in: the theme's narrator where it has clips, else the environment's (SM_VICTORY_VOICE) or Fred,
// a Narrator of the screen's own (a->nv_nar). Dropping the night screen's narration drops only this.
static Narrator *night_narrator(AppAudio *a)
{
    Narrator *t = theme_narrator(a);
    if (t) return t;
    const char *voice = SDL_getenv("SM_VICTORY_VOICE") ? SDL_getenv("SM_VICTORY_VOICE") : "Fred";
    if (!a->nv_nar) a->nv_nar = narrator_create(&a->mix);
    if (strcmp(narrator_voice(a->nv_nar), voice)) narrator_set_voice(a->nv_nar, voice);
    return a->nv_nar;
}

// Any audio file (WAV, MP3, OGG), decoded whole and levelled to the themes' target; false when it isn't there or doesn't decode.
static bool nv_load_file(const char *path, s16 **out, AuPcm *pcm)
{
    size_t n = 0;
    void *b = SDL_LoadFile(path, &n);
    if (!b) return false;
    u32 frames = 0, ch = 0, rate = 0;
    s16 *d = au_clip_decode(b, n, &frames, &ch, &rate);
    SDL_free(b);
    if (!d) return false;
    f32 peak = 0;
    const f32 ld = au_clip_loudness(d, frames, ch, rate, &peak);
    au_clip_apply_gain(d, (size_t)frames * ch, au_clip_norm_gain(ld, peak, AU_CLIP_TARGET_DB, AU_CLIP_PEAK_CEILING));
    *out = d;
    *pcm = (AuPcm){ d, frames, rate, (u8)ch, 0, 0 };
    return true;
}

static void nv_forget(AppAudio *a)
{
    // (the song's voices read a->nv.jingle, freed below: stopped now, not after a 2 ms cancel; a fade still reading it: nv_leave)
    for (u32 *h = &a->nv.jingle_voice; h; h = h == &a->nv.jingle_voice ? &a->nv.fading : NULL) {
        AuVoice *v = *h ? au_voice_get(&a->mix, *h) : NULL;
        if (v) v->active = 0;
    }
    nightpool_jingle_set(NULL, NULL);
    if (a->nv.lead_voice) au_voice_cancel(&a->mix, a->nv.lead_voice);
    if (a->nv.name_voice) au_voice_cancel(&a->mix, a->nv.name_voice);
    free(a->nv.jingle);
    nightbeat_set_song(NULL, NULL, 0, 0, 0);
    memset(&a->nv, 0, sizeof a->nv);
}

// Leaving the night victory screen (START, the results over): the lines stop, the song fades out over NV_LEAVE_FADE instead of the 2 ms cut,
// so a song longer than the screen (the victory songs run 2-4 minutes; the wire close-up's ten scenes take 46 s, then go round again) ends
// softly wherever the player leaves it. The decoded song stays until the fade is over (the voice reads it): the next nv_forget frees it.
#define NV_LEAVE_FADE (AU_RATE * 3u / 4u)
#define NIGHT_QUIET_FADE (AU_RATE / 20u)   // the match's sounds as the night victory screen opens: 50 ms, no click
static void nv_leave(AppAudio *a)
{
    SDL_Log("audio: night victory screen left (song voice %u, %s)", (unsigned)a->nv.jingle_voice, a->nv.jingle_voice && au_voice_alive(&a->mix, a->nv.jingle_voice) ? "playing" : "not playing");
    if (a->nv.jingle_voice && au_voice_alive(&a->mix, a->nv.jingle_voice)) {
        au_voice_release(&a->mix, a->nv.jingle_voice, NV_LEAVE_FADE);
        SDL_Log("audio: night victory jingle: fading out over %.2f s (left the results)", (double)NV_LEAVE_FADE / (double)AU_RATE);
        const u32 keep = a->nv.jingle_voice;
        a->nv.jingle_voice = 0;   // (nv_forget mustn't cut the fade)
        if (a->nv.lead_voice) au_voice_cancel(&a->mix, a->nv.lead_voice);
        if (a->nv.name_voice) au_voice_cancel(&a->mix, a->nv.name_voice);
        a->nv.lead_voice = a->nv.name_voice = 0;
        nightpool_jingle_set(NULL, NULL);
        nightbeat_set_song(NULL, NULL, 0, 0, 0);
        a->nv.known = false, a->nv.fading = keep;
        return;
    }
    nv_forget(a);
}

// A HUD sound of a game (magnify.h): <cache>/<game>/sysaudio/<rel>.wav on the effects bus, as the game's data has it (no levelling).
// Silent when the clip isn't extracted (tools: sysaudio).
void app_audio_hud_clip(AppAudio *a, s32 game, const char *rel)
{
    AU_OWN();
    if (!a || game <= SM_GAME_NONE || game >= SM_GAME_COUNT || !rel || a->game_quiet) return;
    s32 k = 0;
    while (k < a->nhud && !(a->hud[k].game == game && !strcmp(a->hud[k].rel, rel))) k++;
    if (k == a->nhud) {
        if (a->nhud == (s32)SM_ARRAY_COUNT(a->hud)) return;
        a->nhud++;
        memset(&a->hud[k], 0, sizeof a->hud[k]);
        a->hud[k].game = game;
        snprintf(a->hud[k].rel, sizeof a->hud[k].rel, "%s", rel);
        char r[160], path[1024];
        snprintf(r, sizeof r, "%s/sysaudio/%s.wav", kManifestGameKeys[game - 1], rel);
        size_t n = 0;
        void *b = sm_cache_path(path, sizeof path, r) ? SDL_LoadFile(path, &n) : NULL;
        u32 frames = 0, ch = 0, rate = 0;
        s16 *d = b ? au_clip_decode(b, n, &frames, &ch, &rate) : NULL;
        if (b) SDL_free(b);
        if (d) a->hud[k].data = d, a->hud[k].pcm = (AuPcm){ d, frames, rate, (u8)ch, 0, 0 }, a->hud[k].ok = true;
        SDL_Log("audio: HUD sound %s:%s %s", kManifestGameKeys[game - 1], rel, d ? "loaded" : "not extracted (silent)");
    }
    if (!a->hud[k].ok) return;
    AuVoiceDesc vd;
    memset(&vd, 0, sizeof vd);
    vd.pcm = &a->hud[k].pcm, vd.vol = 1.0F, vd.pan = 0.5F, vd.pitch = 1.0F, vd.bus = AU_BUS_SFX, vd.priority = 200, vd.owner = -1;
    vd.keep = 1;   // (the frontend's own clip, a->hud's: not an adapter's)
    au_voice_start(&a->mix, &vd);
}

static u32 nv_play_bus(AppAudio *a, const AuPcm *p, AuBus bus)
{
    AuVoiceDesc d;
    memset(&d, 0, sizeof d);
    d.pcm = p, d.vol = 1.0F, d.pan = 0.5F, d.pitch = 1.0F, d.bus = bus, d.priority = 255, d.owner = -1;
    d.keep = 1;   // (the match's adapters go as the screen closes, au_voice_kill_adapters: the song fades out on its own, nv_leave)
    return au_voice_start(&a->mix, &d);
}
// The night victory screen's narration: "<lead>" at results tick NV_LEAD_AT, then (NV_GAP ticks after it ends) the winner's name.
// Presentation only, keyed off the synced winner and results tick. A results tick before NV_LEAD_AT (a rollback) starts it over.
#define NV_JINGLE_AT 1u   // the night pool's jingle (nightpool.h): from the victory screen's first tick, under the lines
#define NV_LEAD_AT 15u
#define NV_GAP 18u
typedef struct { s32 var; const NpPlaylist *pl; } NvJingleFilter;   // var < 0: not filtered by the variation; pl NULL: not by a playlist
static bool nv_jingle_ok(const char *name, void *user)
{
    const NvJingleFilter *f = (const NvJingleFilter *)user;
    return (f->var < 0 || nightvar_jingle_allowed(f->var, name)) && nightpl_has_jingle(f->pl, name);
}
// (a library song, "song:<id>", is a candidate only where a filter lists it: nightpool.h)
static bool nv_jingle_named(const char *name, void *user)
{
    const NvJingleFilter *f = (const NvJingleFilter *)user;
    return (f->var >= 0 && nightvar_jingle_listed(f->var, name)) || (f->pl && f->pl->njingles && nightpl_has_jingle(f->pl, name));
}
// The cinematic's and the winner scene's own scripted cues (packplay_cue_now): logged with the session's close-up / results tick, so a render's
// log says which sounds the scene itself played (the event cues' own lines are "pack: tick ...").
static u32 scripted_cue(AppAudio *a, const FsState *st, PackEvent ev, u32 salt, f32 scale)
{
    SDL_Log("pack: scripted cue %s at closeup %u results/timer %u phase %d", kPackEventNames[ev % PK_EVENT_COUNT], (unsigned)st->closeup, (unsigned)st->timer, (int)st->phase);
    return packplay_cue_now_scaled(a->pack, ev, salt, scale);
}

// The MLG winner scene's cues at its camera jump (app/mlg_victor.h): the pack's quickscope and the hit marker's sound, once; taken back with the
// 2 ms fade when the results tick goes back before the jump (a seek). Kept in one place with the narrator's lines (night_voice below).
static void mlgv_jump_cues(AppAudio *a, const FsState *st, u32 t, s32 jump)
{
    if (!a->pack || !packplay_pack(a->pack)) return;
    if (jump < 0 || t < (u32)jump) {
        if (a->nv.jump_cued)
            for (int i = 0; i < 2; i++)
                if (a->nv.jump_voice[i]) packplay_cancel(a->pack, a->nv.jump_voice[i]), a->nv.jump_voice[i] = 0;
        a->nv.jump_cued = false;
        return;
    }
    if (a->nv.jump_cued) return;
    a->nv.jump_cued = true;
    a->nv.jump_voice[0] = scripted_cue(a, st, PK_QUICKSCOPE, st->match_count, 1.0F);
    a->nv.jump_voice[1] = scripted_cue(a, st, PK_HIT, st->match_count, 1.0F);   // (the pack's first hit cue: the hit marker's sound)
    SDL_Log("audio: MLG winner scene: quickscope and hit marker at results tick %u", (unsigned)t);
}

static void night_voice(AppAudio *a, FSession *s)
{
    const FsState *st = &s->st;
    const u32 t = st->timer, w = st->stats.winner;
    if (a->nv.known && a->nv.match == st->match_count && t < NV_LEAD_AT && (a->nv.lead_voice || a->nv.name_voice)) {   // (taken back before the lead: again)
        if (a->nv.lead_voice) au_voice_cancel(&a->mix, a->nv.lead_voice);
        if (a->nv.name_voice) au_voice_cancel(&a->mix, a->nv.name_voice);
        a->nv.lead_voice = a->nv.name_voice = 0, a->nv.lead_end = 0;
    }
    if (a->nv.known && a->nv.match == st->match_count && t < NV_JINGLE_AT && a->nv.jingle_voice)
        au_voice_cancel(&a->mix, a->nv.jingle_voice), a->nv.jingle_voice = 0;
    if (a->nv.known && a->nv.pool_ver != nightpool_version() && t < NV_JINGLE_AT) a->nv.known = false;   // (the pool changed before it started: pick again)
    if (!a->nv.known || a->nv.match != st->match_count) {
        nv_forget(a);
        a->nv.known = true, a->nv.match = st->match_count;
        a->nv.n = night_narrator(a);
        a->nv.has_lead = narrator_has_call(a->nv.n, SM_CALL_WINNER_IS);
        const Manifest *m = s->content ? s->content->manifest : NULL;
        const s32 fi = w < SESSION_MAX_PLAYERS ? st->desc.slot[w].fighter : -1;
        const char *id = m && fi >= 0 && fi < m->count ? m->f[fi].id : "";
        snprintf(a->nv.id, sizeof a->nv.id, "%s", id);
        const bool named = id[0] && narrator_has_name(a->nv.n, id);
        a->nv.has_name = named;
        SDL_Log("audio: night victory narrator (%s): lead %s, name %s%s", narrator_voice(a->nv.n), a->nv.has_lead ? "loaded" : "MISSING", id[0] ? id : "(no winner)", named ? "" : " (no line)");
        char jp[1300], jref[NIGHT_NAME_MAX];
        a->nv.pool_ver = nightpool_version();
        const s32 var = nightvar_pick(s);   // (the jingles this match's night variation may play, nightvar.h)
        // the picture's playlist narrows it too (nightplaylist.h): both filters, else (an empty intersection) the playlist's own list, else the variation's
        const NpPlaylist *pl = var == NV_PICTURE ? nightpl_pick(st->seed, st->match_count) : NULL;
        NvJingleFilter both = { var, pl }, only_pl = { -1, pl }, only_var = { var, NULL };
        nightpool_jingle_set(NULL, NULL);
        // The room theme's own screen (weeb_victor.h, the dance): its victory_song, looping, in place of the variation's jingle.
        const ThemeDef *dance = a->theme ? themeplay_def(a->theme) : NULL;
        if (!weebv_applies(st, dance) || !dance->victory_song[0]) dance = NULL;
        if (dance) {
            if (nightpool_jingle_path(dance->victory_song, jp, sizeof jp) && nv_load_file(jp, &a->nv.jingle, &a->nv.jingle_pcm)) {
                a->nv.jingle_pcm.loop = 1, a->nv.jingle_pcm.loop_start = 0;
                nightpool_jingle_set(dance->victory_song, jp);
                SDL_Log("audio: the dance's song (weeb_victor.h): %s -> %s, looping (%.1f s)", dance->victory_song, jp,
                        a->nv.jingle_pcm.rate ? (double)a->nv.jingle_pcm.frames / (double)a->nv.jingle_pcm.rate : 0.0);
            } else {
                SDL_Log("audio: the dance's song %s isn't in the song library (or doesn't decode): no song", dance->victory_song);
            }
        } else if (!st->cine_end &&   // (the MLG final blow's song plays on: no jingle to decode)
            (nightpool_pick_jingle_if(st->seed, st->match_count, nv_jingle_ok, nv_jingle_named, &both, jref, sizeof jref, jp, sizeof jp) ||
            (pl && pl->njingles && nightpool_pick_jingle_if(st->seed, st->match_count, nv_jingle_ok, nv_jingle_named, &only_pl, jref, sizeof jref, jp, sizeof jp)) ||
            (pl && pl->njingles && nightpool_pick_jingle_if(st->seed, st->match_count, nv_jingle_ok, nv_jingle_named, &only_var, jref, sizeof jref, jp, sizeof jp)) ||
            // (a list that names nothing on this machine, e.g. the wire close-up's "song:victory_*" before the songs are imported: any switched-on pool jingle)
            (var >= 0 && nightvar_get(var)->njingles && nightpool_pick_jingle_if(st->seed, st->match_count, nv_jingle_ok, nv_jingle_named, &(NvJingleFilter){ -1, NULL }, jref, sizeof jref, jp, sizeof jp)))) {
            nightpool_jingle_set(jref, jp);
            const bool ok = nv_load_file(jp, &a->nv.jingle, &a->nv.jingle_pcm);
            const SongLibSong *so = ok ? nightpool_jingle_song(jref) : NULL;
            if (so && (so->has_start || so->has_end)) {   // a library song's start and end (theme.h): it plays once, that part, faded at its end
                u32 fr = a->nv.jingle_pcm.frames;
                au_clip_window_pcm(a->nv.jingle, &fr, a->nv.jingle_pcm.channels, a->nv.jingle_pcm.rate, so->has_start ? (f64)so->start : 0.0,
                                   so->has_end ? (f64)so->end : 0.0, AU_CLIP_END_FADE_S);
                a->nv.jingle_pcm.frames = fr;
            }
            SDL_Log("audio: night victory jingle (%s): %s -> %s%s", nightvar_key(var), jref, jp, ok ? "" : " (doesn't decode)");
            if (ok) nightbeat_set_song(jref, a->nv.jingle, a->nv.jingle_pcm.frames, a->nv.jingle_pcm.channels, a->nv.jingle_pcm.rate);   // (its beats: the screen's cuts snap to them)
        }
    }
    if (!a->ready) return;
    // The lines (Fred's, or the theme's narrator's): off by default (app_audio_victory_narrator_default). The MLG winner scene's own lines
    // (its name lands on the camera's jump: mlg_victor.h) are that theme's own victory and speak unless the studio switches them off.
    const bool mute = s_nv_narr < 0 ? !(st->cine_end || app_audio_victory_narrator_default()) : !s_nv_narr;
    if (mute) {   // (muted: the lines stop if they were playing; the jingle goes on)
        if (a->nv.lead_voice && au_voice_alive(&a->mix, a->nv.lead_voice)) au_voice_cancel(&a->mix, a->nv.lead_voice);
        if (a->nv.name_voice && au_voice_alive(&a->mix, a->nv.name_voice)) au_voice_cancel(&a->mix, a->nv.name_voice);
    }
    // The MLG winner's scene (mlg_victor.h): the final blow's song plays on instead of the jingle; the lead comes sooner and the name at the jump + MV_NAME_AFTER.
    const bool mlgv = st->cine_end;
    const u32 lead_at = mlgv ? MV_LEAD_AT : NV_LEAD_AT;
    const s32 jump = mlgv ? mlgvictor_jump_tick(s) : -1;
    if (mlgv) mlgv_jump_cues(a, st, t, jump);
    static int no_song = -1;   // ($SM_NIGHT_NO_SONG=1, dev: the song left out, for a render of the screen's other sounds alone)
    if (no_song < 0) no_song = getenv("SM_NIGHT_NO_SONG") && atoi(getenv("SM_NIGHT_NO_SONG")) != 0;
    if (!mlgv && !no_song && t >= NV_JINGLE_AT && a->nv.jingle && !a->nv.jingle_voice) a->nv.jingle_voice = nv_play_bus(a, &a->nv.jingle_pcm, AU_BUS_MUSIC);
    if (mute) return;
    if (t >= lead_at && a->nv.has_lead && !a->nv.lead_voice) {
        a->nv.lead_voice = narrator_lead(a->nv.n);
        SDL_Log("audio: night victory narrator: the lead at results tick %u (%.2f s)", (unsigned)t, (double)narrator_lead_seconds(a->nv.n));
    }
    if (a->nv.lead_voice && !a->nv.lead_end && narrator_lead_done(a->nv.n)) a->nv.lead_end = t;
    const bool lead_done = !a->nv.has_lead || a->nv.lead_end;
    if (lead_done && a->nv.has_name && !a->nv.name_voice && t >= (a->nv.lead_end ? a->nv.lead_end : lead_at) + NV_GAP &&
        (!mlgv || (jump >= 0 && t >= (u32)jump + MV_NAME_AFTER)))
        a->nv.name_voice = narrator_name(a->nv.n, a->nv.id), SDL_Log("audio: night victory narrator: the name at results tick %u", (unsigned)t);
}

static void results_music(AppAudio *a, FSession *s, bool in_results)
{
    // the sound pack's victory music replaces the game's when the match ended without the cinematic (theme.toml sound_pack; pack.toml [music] victory)
    const ThemePack *pk = packplay_pack(a->pack);
    const bool pack_vic = in_results && pk && pk->music_victory[0] && !pack_cinematic_ran(s);
    packplay_victory_music(a->pack, pack_vic);
    if (pack_vic) {
        if (a->rc.known) memset(&a->rc, 0, sizeof a->rc);
        themeplay_yield_results(a->theme, true);
        return;
    }
    if (in_results && session_night(&s->st)) {   // night: no jingle, no theme music; Fred's lines instead
        if (a->rc.known) memset(&a->rc, 0, sizeof a->rc);
        themeplay_yield_results(a->theme, true);
        night_voice(a, s);
        return;
    }
    if (a->nv.known) nv_leave(a);
    else if (a->nv.fading && !au_voice_alive(&a->mix, a->nv.fading)) nv_forget(a);   // (the fade is over: the song's buffer goes)
    if (!in_results) {
        if (a->rc.known) memset(&a->rc, 0, sizeof a->rc);
        themeplay_yield_results(a->theme, false);
        return;
    }
    const FsState *st = &s->st;
    if (!a->rc.known || a->rc.match != st->match_count) {
        memset(&a->rc, 0, sizeof a->rc);
        a->rc.known = true, a->rc.match = st->match_count;
        SDL_Log("audio: results screen opened (match %u, results tick %u, session tick %llu)", (unsigned)st->match_count, (unsigned)st->timer, (unsigned long long)a->final_tick);
        resm_ready(a);
        if (a->resm_ok && resmusic_enabled() && resmusic_cue_of(&a->resm, st, s->content, &a->rc.cue)) {
            a->rc.start = resmusic_start_tick(st);
            a->rc.valid = rc_adapter(a) != NULL;
            SDL_Log("audio: results music: %s winner: jingle %s%s (%.2f s), results theme %s, from results tick %u%s", kManifestGameKeys[a->rc.cue.game],
                    a->rc.cue.jingle[0] ? a->rc.cue.jingle : "-", a->rc.cue.jingle_loops ? " (loops)" : "", (double)a->rc.cue.jingle_seconds,
                    a->rc.cue.results[0] ? a->rc.cue.results : "-", (unsigned)a->rc.start, a->rc.valid ? "" : " (no adapter for it)");
        }
    }
    themeplay_yield_results(a->theme, a->rc.valid);   // (the theme's menu music gives the screen to the game's)
    if (!a->rc.valid || !a->ready) return;
    const u32 t = st->timer;
    if (t < a->rc.start) {   // (a rollback took the screen back before the paper landed)
        if (a->rc.started) {
            au_music_stop(&a->mix, AU_RATE / 20);
            a->rc.started = false, a->rc.phase = RM_NONE;
        }
        return;
    }
    const u32 elapsed = t - a->rc.start;
    // (a song's start reads its file through the game's loader: only with the game's lock free, else the next frame, so the
    // frame never waits out an importer job or the victory extraction)
    const s32 rg = (s32)a->rc.cue.game + 1;
    if (!a->rc.started) {
        if (!sm_trylock(rg)) return;
        a->rc.started = true;
        RmPhase want = resmusic_phase_at(&a->rc.cue, elapsed);
        if (want == RM_JINGLE && !rc_play(a, RM_JINGLE, t)) want = a->rc.cue.results[0] ? RM_RESULTS : RM_NONE;
        if (want == RM_RESULTS && !rc_play(a, RM_RESULTS, t)) want = RM_NONE;
        sm_unlock(rg);
        a->rc.phase = want, a->rc.phase_at = t;
        return;
    }
    if (a->rc.phase == RM_JINGLE && !a->rc.cue.jingle_loops && t > a->rc.phase_at + 2u) {
        // the jingle's stream ended (the mixer drops music_on), or it plays on past its known length (a stream the table calls unlooped)
        const u32 len = (u32)(a->rc.cue.jingle_seconds * 60.0F + 0.999F);
        const bool ended = !a->mix.music_on, overran = len && t > a->rc.phase_at + len + 30u;
        if ((ended || overran) && sm_trylock(rg)) {
            if (overran && !ended) au_music_stop(&a->mix, AU_RATE / 20);
            RmPhase next = a->rc.cue.results[0] && rc_play(a, RM_RESULTS, t) ? RM_RESULTS : RM_NONE;
            sm_unlock(rg);
            if (overran && !ended) SDL_Log("audio: results music: the jingle overran its %.2f s", (double)a->rc.cue.jingle_seconds);
            a->rc.phase = next, a->rc.phase_at = t;
        }
    }
}

static void hk_gone(void *u, FSession *s);

static void attach(AppAudio *a, FSession *s)
{
    FSessionPresent *mine = s ? &s->present[FSESSION_PRESENT_AUDIO] : NULL;
    if (a->session == s && s && mine->user == a) return;
    if (a->session && a->session != s && a->session->present[FSESSION_PRESENT_AUDIO].user == a)
        memset(&a->session->present[FSESSION_PRESENT_AUDIO], 0, sizeof a->session->present[0]);
    if (a->session != s) {
        drop_match(a);
        fx_clear(&a->fx);   // (another session's ticks: its menu sounds' keys mean nothing here)
        a->final_tick = 0;
    }
    a->session = s;
    if (s) *mine = (FSessionPresent){ a, hk_step_begin, hk_event, hk_step_end, hk_loaded, hk_gone };
}

// The session is being freed (fsession_free): let go of it while it's still whole, whoever frees it.
static void hk_gone(void *u, FSession *s)
{
    AppAudio *a = u;
    if (a && a->session == s) attach(a, NULL);
}

void app_audio_detach(AppAudio *a)
{
    AU_OWN();
    if (a) attach(a, NULL);
}

// --- the room theme's menu track (theme.h menu_track) --------------------------------------------------------

static void menu_track_drop(AppAudio *a)
{
    if (a->mt.ad.self && a->mt.ad.destroy) a->mt.ad.destroy(a->mt.ad.self);   // (its stream goes with it)
    memset(&a->mt.ad, 0, sizeof a->mt.ad);
    a->mt.key[0] = 0;
}

// Once per frame, before the match's adapters are built: on the character and stage selects, the room theme's menu_track (when
// it has no menu_music of its own) from a music-only adapter of the track's game, made from the user's files the first frame
// its game's importer lock is free; anywhere else (LOADING on: the match's adapters take the music) it is dropped.
static void menu_track(AppAudio *a, const FSession *s)
{
    const ThemeDef *d = themeplay_def(a->theme);
    const bool menus = s && (s->st.phase == SESSION_CSS || s->st.phase == SESSION_STAGE);
    const s32 g = menus && a->ready && d && d->menu < 0 && d->menu_track[0] ? d->menu_track_game : -1;
    if (g < 0 || g >= MGAME_COUNT || !gamedata_is_open(g)) {
        if (a->mt.ad.self) menu_track_drop(a);
        a->mt.failed[0] = 0;
        return;
    }
    char key[sizeof a->mt.key];
    snprintf(key, sizeof key, "%s:%s", kManifestGameKeys[g], d->menu_track);
    if (a->mt.ad.self && !strcmp(key, a->mt.key)) return;   // playing
    if (!strcmp(key, a->mt.failed)) return;
    menu_track_drop(a);
    const s32 gid = g + 1;   // (GameId: ManifestGame + 1)
    if (!sm_trylock(gid)) return;   // an importer job holds the game: next frame
    AuSetup st;
    memset(&st, 0, sizeof st);
    st.stage = -1;
    for (s32 i = 0; i < AU_SETUP_FIGHTERS; i++) st.fighter_kinds[i] = -1;
    AuGame ag;
    memset(&ag, 0, sizeof ag);
    audioown_away_begin();   // (BUILD_AWAY)
    switch (gid) {
    case SM_GAME_SSB64: { Ssb64Audio *x = ssb64_audio_create(&a->mix, &st); if (x) ag = ssb64_audio_game(x); } break;
    case SM_GAME_MELEE: {
        MeleeAudioSetup ms;
        memset(&ms, 0, sizeof ms);
        for (s32 i = 0; i < 8; i++) ms.fighter_kinds[i] = -1;
        MeleeAudio *x = melee_audio_create(&a->mix, &ms);
        if (x) ag = melee_audio_game(x);
    } break;
    case SM_GAME_BRAWL: { BrawlAudio *x = brawl_audio_create(&a->mix, &st); if (x) ag = brawl_audio_game(x); } break;
    case SM_GAME_SM4SH: { Sm4shAudio *x = sm4sh_audio_create(&a->mix, &st); if (x) ag = sm4sh_audio_game(x); } break;
    case SM_GAME_ULTIMATE: { UltAudio *x = ult_audio_create(&a->mix, &st); if (x) ag = ult_audio_game(x); } break;
    default: break;
    }
    audioown_away_end();
    const bool ok = ag.self && ag.play_song && ag.play_song(ag.self, d->menu_track);
    sm_unlock(gid);
    SDL_Log("audio: the theme's menu track %s %s", key, ok ? "started" : ag.self ? "NOT FOUND" : "(no sound for its game)");
    if (!ok) {
        if (ag.self && ag.destroy) ag.destroy(ag.self);
        snprintf(a->mt.failed, sizeof a->mt.failed, "%s", key);
        return;
    }
    a->mt.ad = ag;
    snprintf(a->mt.key, sizeof a->mt.key, "%s", key);
}

// --- the games' music loudness (au_musnorm.h) -------------------------------------------------------------

typedef struct NormThread { void (*fn)(void *); void *arg; } NormThread;

static int norm_thread(void *u)
{
    NormThread t = *(NormThread *)u;
    free(u);
    t.fn(t.arg);
    return 0;
}

// A measure on a detached thread (it owns a copy of the track's bytes and frees itself); in place if no
// thread starts.
static void norm_run(void (*fn)(void *), void *arg)
{
    NormThread *t = malloc(sizeof *t);
    SDL_Thread *th = t ? (*t = (NormThread){ fn, arg }, SDL_CreateThread(norm_thread, "musicnorm", t)) : NULL;
    if (th) {
        SDL_DetachThread(th);
        return;
    }
    free(t);
    fn(arg);
}

// The stage music's track (whichever adapter plays it) to the normaliser, and the gain it sets logged once.
static void music_norm(AppAudio *a, const LocalSettings *set)
{
    AuMusicSource src;
    bool have = false;
    for (s32 g = 0; g < SM_GAME_COUNT && !have; g++)
        if (a->game[g].self && a->game[g].music) have = a->game[g].music(a->game[g].self, &src);
    if (!have && a->mt.ad.self && a->mt.ad.music) have = a->mt.ad.music(a->mt.ad.self, &src);   // (the theme's menu track)
    if (!have && a->mm.g.self && a->mm.g.music && !a->mm.stopping) have = a->mm.g.music(a->mm.g.self, &src);   // (the shell's menu music)
    au_musnorm_frame(&a->norm, &a->mix, have ? &src : NULL, set->normalize_music, a->offline ? NULL : norm_run);
    if (!a->norm.have) return;
    char k[sizeof a->norm_logged];
    snprintf(k, sizeof k, "%s:%s%s", a->norm.game, a->norm.id, a->norm.known ? "" : "?");
    if (!strcmp(k, a->norm_logged)) return;
    snprintf(a->norm_logged, sizeof a->norm_logged, "%s", k);
    if (a->norm.known)
        SDL_Log("audio: music %s:%s loudness %.1f dBFS (peak %.2f, %.0f s measured) at level %.2f: gain %.2f%s", a->norm.game,
                a->norm.id, (double)a->norm.lv.loudness_db, (double)a->norm.lv.peak, (double)a->norm.lv.seconds,
                (double)a->norm.level, (double)au_musnorm_gain(&a->norm.lv, a->norm.level), set->normalize_music ? "" : " (normalize off)");
    else
        SDL_Log("audio: music %s:%s not measured yet: gain %.2f while it is", a->norm.game, a->norm.id, (double)a->norm.applied);
}

// --- the shell's menu music (app_audio_menu_music) ------------------------------------------------------------------

// Each game's own menu tracks, as its adapter's play_song takes them (the ids its loaders and the picks use).
static const struct { s32 mgame; s32 game; const char *id; } kMenuTracks[] = {
    { MGAME_SSB64, SM_GAME_SSB64, "ModeSelect" },          // the main menu (gmsound.h nSYAudioBGMModeSelect)
    { MGAME_SSB64, SM_GAME_SSB64, "Data" },                // DATA > CHARACTERS alone (app_audio_menu_data), never drawn at random
    { MGAME_MELEE, SM_GAME_MELEE, "menu01" },              // audio/menu01.hps: the main menu
    { MGAME_MELEE, SM_GAME_MELEE, "menu3" },               // audio/menu3.hps: its alternate
    { MGAME_BRAWL, SM_GAME_BRAWL, "X02" },                 // sound/strm/X02.brstm: Menu 1
    { MGAME_BRAWL, SM_GAME_BRAWL, "X03" },                 // sound/strm/X03.brstm: Menu 2
    { MGAME_SM4SH, SM_GAME_SM4SH, "CRS01_Menu" },          // snd_bgm_CRS01_Menu: the menu
    { MGAME_ULTIMATE, SM_GAME_ULTIMATE, "crs2_01_menu" },  // bgm_crs2_01_menu: the menu
};
#define MM_TRACKS ((s32)(sizeof kMenuTracks / sizeof kMenuTracks[0]))

// The shell's songs: the table read once, the files that exist found each time the shell's music starts (a song imported while the
// app runs is heard at the next start; a missing one is skipped).
static void mm_songs_refresh(AppAudio *a)
{
    if (!a->mm.songs_read) {
        a->mm.songs_read = true;
        char path[4300];
        snprintf(path, sizeof path, "%s/menu_music.txt", sm_data_dir());
        size_t len = 0;
        char *txt = SDL_LoadFile(path, &len);
        shellsong_parse(&a->mm.songs, txt);
        SDL_free(txt);
    }
    a->mm.present = 0, a->mm.art = 0;
    const char *only_games = SDL_getenv("SM_MENU_MUSIC");   // =games: the games' own tracks as before (development: a loudness comparison)
    for (s32 i = 0; i < a->mm.songs.n && !(only_games && !strcmp(only_games, "games")); i++) {
        char path[4400];
        snprintf(path, sizeof path, "%s/menu_music/%s", sm_data_dir(), a->mm.songs.file[i]);
        SDL_PathInfo pi;
        if (SDL_GetPathInfo(path, &pi) && pi.type == SDL_PATHTYPE_FILE) a->mm.present |= 1u << i;
        char art[SHELLSONG_NAME];
        if (!shellsong_art_name(a->mm.songs.file[i], art, sizeof art)) continue;
        snprintf(path, sizeof path, "%s/menu_music/%s", sm_data_dir(), art);
        if (SDL_GetPathInfo(path, &pi) && pi.type == SDL_PATHTYPE_FILE) a->mm.art |= 1u << i;
    }
}

void app_audio_menu_music(AppAudio *a, bool on, u32 games, bool night)
{
    AU_OWN();
    if (!a) return;
    a->mm.night = night;
    // (asked for again later: every track is a candidate again. Cleared when the shell asks again, not on every frame it doesn't:
    // a room that keeps the shell's song (menu_shell) plays with `on` false, and a cleared mask there tried a game track whose file
    // had gone missing again on every frame)
    if (on && !a->mm.on) a->mm.tried = 0, a->mm.bad = 0, mm_songs_refresh(a);
    a->mm.on = on, a->mm.games = games;
}

void app_audio_menu_data(AppAudio *a, bool on)
{
    AU_OWN();
    if (a) a->mm.data = on;
}

static bool mm_active(const AppAudio *a) { return a->mm.g.self || a->mm.stream; }

// Its adapter gone now, the mixer's music with it (a fade not finished is cut).
static void mm_drop(AppAudio *a)
{
    if (!mm_active(a)) return;
    // (the stream is the adapter's or ours: never read after it is freed. Unless another source has taken the mixer's music since:
    // a session's theme track started over the shell's song, and cutting the mixer here cut that one off a second in.)
    if (a->mix.music_gen == a->mm.gen) a->mix.music_on = false, a->mix.music.read = NULL;
    if (a->mm.g.self && a->mm.g.destroy) a->mm.g.destroy(a->mm.g.self);
    memset(&a->mm.g, 0, sizeof a->mm.g);
    if (a->mm.stream) au_clip_stream_close(a->mm.stream);
    SDL_free(a->mm.clip);
    a->mm.stream = NULL, a->mm.clip = NULL;
    a->mm.track = -1, a->mm.stopping = false;
}

// An adapter for game `t`'s music alone (no fighters, no stage), its game's importer lock held for the build and the song's start
// (play_song reads the song's file through the game's loader: outside the lock it waited out an importer job or the victory
// extraction on the main thread). False: the lock is busy (try again next frame); *ok false: it couldn't be built; *played: the
// track started.
static bool mm_build(AppAudio *a, s32 t, bool *ok, bool *played)
{
    const s32 g = kMenuTracks[t].game;
    if (!sm_trylock(g)) return false;
    AuSetup st;
    memset(&st, 0, sizeof st);
    st.stage = -1;
    for (s32 i = 0; i < AU_SETUP_FIGHTERS; i++) st.fighter_kinds[i] = -1;
    AuGame ag;
    memset(&ag, 0, sizeof ag);
    audioown_away_begin();   // (BUILD_AWAY)
    switch (g) {
    case SM_GAME_SSB64: { Ssb64Audio *x = ssb64_audio_create(&a->mix, &st); if (x) ag = ssb64_audio_game(x); break; }
    case SM_GAME_MELEE: {
        MeleeAudioSetup ms;
        memset(&ms, 0, sizeof ms);
        for (s32 i = 0; i < 8; i++) ms.fighter_kinds[i] = -1;
        MeleeAudio *x = melee_audio_create(&a->mix, &ms);
        if (x) ag = melee_audio_game(x);
        break;
    }
    case SM_GAME_BRAWL: { BrawlAudio *x = brawl_audio_create(&a->mix, &st); if (x) ag = brawl_audio_game(x); break; }
    case SM_GAME_SM4SH: { Sm4shAudio *x = sm4sh_audio_create(&a->mix, &st); if (x) ag = sm4sh_audio_game(x); break; }
    case SM_GAME_ULTIMATE: { UltAudio *x = ult_audio_create(&a->mix, &st); if (x) ag = ult_audio_game(x); break; }
    default: break;
    }
    audioown_away_end();
    *ok = ag.self != NULL;
    *played = *ok && ag.play_song && ag.play_song(ag.self, kMenuTracks[t].id);
    sm_unlock(g);
    a->mm.g = ag;
    return true;
}

// Once a frame. Asked for with no session: a track picked at random from the installed games' (one that failed isn't tried again
// until the shell is left), played until it ends (then another) on the mixer's music, so the music bus and the sound switch apply.
// Not asked for, or a session: it fades out (a quarter second) and its adapter goes.
static bool s_mm_marked;   // (the load trace's "menu music": the first song since the app opened)
bool app_audio_menu_music_started(void) { return s_mm_marked; }

static void menu_music(AppAudio *a, const FSession *s)
{
    // the songs this draw may take: the first since the app opened and every day draw keep to the day groups (data/menu_music.txt:
    // the launcher's song); a night draw takes the "night" groups too. A day / night switch doesn't end the song playing.
    const u32 avail = a->mm.present & ~a->mm.bad & (a->mm.opened && a->mm.night ? ~0u : shellsong_day_mask(&a->mm.songs));
    const bool songs = avail != 0 && !a->mm.data;
    // A room whose theme names no music of its own (theme.toml menu_music = "shell", the Default theme) keeps the shell's song playing
    // through its character and stage selects: the same stream, never restarted. Any other phase (a match: the stage's music) ends it.
    const ThemeDef *rd = s && (s->st.phase == SESSION_CSS || s->st.phase == SESSION_STAGE) ? themeplay_room_def(a->theme, s) : NULL;
    const bool inherit = rd && rd->menu_shell;
    if (inherit && !a->mm.songs_read) mm_songs_refresh(a);   // (a room opened without the shell first, --theme: the table is read now)
    // (the shell plays nothing until a game is installed: PLAY LOCAL's own test, the library's ready games)
    const bool want = (inherit || (a->mm.on && !s)) && !a->have_match && a->ready && a->mm.games && !s_tt_quiet &&
                      !a->game_quiet && !a->music_quiet;
    if (!want || a->mm.stopping || (mm_active(a) && a->mm.data_playing != a->mm.data)) {
        if (mm_active(a) && !a->mm.stopping) {
            if (a->mix.music_gen == a->mm.gen) au_music_stop(&a->mix, AU_RATE / 4);   // (not another source's music started over it)
            a->mm.stopping = true, a->mm.stop_frame = a->frames;
            SDL_Log("audio: menu music: %s fades out", a->mm.stream ? a->mm.songs.file[a->mm.clip_idx] : kMenuTracks[a->mm.track].id);
        } else if (mm_active(a) && (!a->mix.music_on || a->mix.music_mute || a->mix.music_gen != a->mm.gen || a->frames - a->mm.stop_frame > 30)) {
            mm_drop(a);
        }
        if (!want) return;
        if (mm_active(a)) return;   // (asked for again during the fade: a new pick once it is over)
    }
    if (mm_active(a)) {
        if (a->mix.music_on) return;   // (playing)
        mm_drop(a);                    // (a song or a track without loop points ended: another draw)
    }
    if (!mm_active(a)) a->mm.data_playing = a->mm.data;
    if (songs) {
        const u64 t0 = SDL_GetTicksNS();
        u64 r = SDL_GetPerformanceCounter() ^ (a->frames * 0x9E3779B97F4A7C15ull);
        r ^= r >> 29, r *= 0xBF58476D1CE4E5B9ull, r ^= r >> 32, r *= 0x94D049BB133111EBull, r ^= r >> 29;
        s32 i = shellsong_pick(&a->mm.songs, avail, r);
        const char *only = SDL_getenv("SM_MENU_SONG");   // (development: a capture of one song, by its file name)
        if (only && only[0])
            for (s32 k = 0; k < a->mm.songs.n; k++)
                if (!strcmp(only, a->mm.songs.file[k]) && (a->mm.present & ~a->mm.bad) >> k & 1u) i = k;
        if (i < 0) return;
        char path[4400];
        snprintf(path, sizeof path, "%s/menu_music/%s", sm_data_dir(), a->mm.songs.file[i]);
        size_t len = 0;
        u8 *bytes = SDL_LoadFile(path, &len);
        AuClipStream *st = bytes ? au_clip_stream_open(bytes, len, false, 1.0F) : NULL;
        if (!st) {
            SDL_free(bytes);
            a->mm.bad |= 1u << i;
            SDL_Log("audio: menu music: %s doesn't open: skipped", a->mm.songs.file[i]);
            return;   // (the next frame draws again, or falls back to the games' tracks)
        }
        a->mm.clip = bytes, a->mm.stream = st, a->mm.clip_idx = i, a->mm.track = -1, a->mm.opened = true;
        const AuStream as = au_clip_stream_au(st);
        au_music_set_norm(&a->mix, 1.0F, 0);   // (a game track's gain doesn't carry over: the songs are levelled by the importer)
        au_music_play(&a->mix, &as, 1.0F, AU_RATE / 4);
        a->mm.gen = a->mix.music_gen;
        SDL_Log("audio: menu music: %s started (%.0f ms)", a->mm.songs.file[i], (double)(SDL_GetTicksNS() - t0) * 1e-6);
        if (!s_mm_marked) s_mm_marked = true, loadtrace_mark("menu music");
        return;
    }
    s32 cand[MM_TRACKS], n = 0;
    for (s32 t = 0; t < MM_TRACKS; t++)
        if ((a->mm.games >> kMenuTracks[t].mgame & 1u) && !(a->mm.tried >> t & 1u) && !strcmp(kMenuTracks[t].id, "Data") == a->mm.data) cand[n++] = t;
    if (!n) return;
    u64 r = SDL_GetPerformanceCounter() ^ (a->frames * 0x9E3779B97F4A7C15ull);
    r ^= r >> 29, r *= 0xBF58476D1CE4E5B9ull, r ^= r >> 32;
    const s32 t = cand[r % (u64)n];
    bool ok = false, played = false;
    const u64 t0 = SDL_GetTicksNS();
    if (!mm_build(a, t, &ok, &played)) return;   // (its game's importer is busy: next frame)
    SDL_Log("audio: menu music: %s %s %s (%.0f ms)", kManifestGameKeys[kMenuTracks[t].mgame], kMenuTracks[t].id,
            played ? "started" : ok ? "NOT FOUND" : "no adapter", (double)(SDL_GetTicksNS() - t0) * 1e-6);
    a->mm.track = t;
    a->mm.gen = a->mix.music_gen;
    if (played && !s_mm_marked) s_mm_marked = true, loadtrace_mark("menu music");
    if (!played) {
        a->mm.tried |= 1u << t;
        mm_drop(a);
    }
}


// --- the MLG final blow's song (ui/mlgcine.h; app/mlgdirector.h) ----------------------------------------------------------------------------
// The pack's [music] cinematic (data/themes/mlg/pack.toml; PB-MLG-SFX's pack player will own the parse, this is the one small reader until it lands) starts at
// MLG_SONG_AT on the hit's step and is locked to the close-up's tick (app_audio_tt_sync corrects a drift past 50 ms by a seek, smaller by the rate). From the
// hit to the resume the stage's music and every game sound are off; then the game's sounds return over it and the song plays on, through the KO and the
// results, until the player leaves them (the match count changes or the phase leaves). Presentation only: it reads FsState.closeup and cine_end.
// The file is decoded on a thread as soon as a sound pack names it (mlg_song_prepare, every frame): decoding it on the hit's step stalled the frame the freeze starts on.
typedef struct MlgDecode { u8 *file; size_t len; s16 *pcm; u32 frames, rate, ch; SDL_AtomicInt done; } MlgDecode;
static struct { s16 *pcm; u32 frames, rate, ch; bool tried, on; u32 match, last_c; CineSync sync; u64 sync_ns; MlgDecode *dec; SDL_Thread *th; u32 crowd; bool crowd_out; } s_mlg;

static int SDLCALL mlg_decode_main(void *user)
{
    MlgDecode *d = user;
    d->pcm = au_clip_decode(d->file, d->len, &d->frames, &d->ch, &d->rate);
    SDL_SetAtomicInt(&d->done, 1);
    return 0;
}

// The thread's result taken (wait: joined however long it takes). True once the song is here.
static bool mlg_song_poll(bool wait)
{
    MlgDecode *d = s_mlg.dec;
    if (d && (wait || SDL_GetAtomicInt(&d->done))) {
        if (s_mlg.th) SDL_WaitThread(s_mlg.th, NULL);
        s_mlg.pcm = d->pcm, s_mlg.frames = d->frames, s_mlg.rate = d->rate, s_mlg.ch = d->ch;
        if (!s_mlg.pcm) SDL_Log("mlg: the cinematic's song didn't decode");
        SDL_free(d->file), SDL_free(d);
        s_mlg.dec = NULL, s_mlg.th = NULL;
    }
    return s_mlg.pcm != NULL;
}

static void mlg_song_prepare(AppAudio *a)
{
    char path[640];
    if (s_mlg.pcm || mlg_song_poll(false) || s_mlg.tried || !a->pack || !packplay_music_path(a->pack, 0, path, sizeof path) || !path[0]) return;
    MlgDecode *d = SDL_calloc(1, sizeof *d);
    if (!d) return;
    d->file = SDL_LoadFile(path, &d->len);
    if (!d->file) { SDL_free(d); return; }   // (mlg_song_load's fallback tries at the cinematic)
    s_mlg.tried = true, s_mlg.dec = d;
    s_mlg.th = SDL_CreateThread(mlg_decode_main, "mlg song", d);
    if (!s_mlg.th) mlg_decode_main(d);
}

static bool mlg_song_load(AppAudio *a)
{
    if (s_mlg.pcm) return true;
    if (s_mlg.dec) return mlg_song_poll(a && !a->stream);   // (still decoding: the song comes in late, on its place; an offline render waits)
    if (s_mlg.tried) return false;
    s_mlg.tried = true;
    char dir[512], path[640], *toml;
    size_t len = 0;
    u8 *file = NULL;
    // the sound pack's own accessor (packplay.h) first; the pack.toml reader below is only the fallback when no pack is selected (a dev run)
    if (a && a->pack && packplay_music_path(a->pack, 0, path, sizeof path) && path[0]) file = SDL_LoadFile(path, &len);
    if (file) {
        s_mlg.pcm = au_clip_decode(file, len, &s_mlg.frames, &s_mlg.ch, &s_mlg.rate);
        SDL_free(file);
        if (s_mlg.pcm) return true;
    }
    snprintf(dir, sizeof dir, "%s/themes/mlg", sm_data_dir());
    snprintf(path, sizeof path, "%s/pack.toml", dir);
    size_t n = 0;
    toml = SDL_LoadFile(path, &n);
    if (!toml) return false;
    char rel[256] = "";
    bool in_music = false;
    for (char *l = toml; l && *l;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        while (*l == ' ' || *l == '\t') l++;
        if (*l == '[') in_music = !strncmp(l, "[music]", 7);
        else if (in_music && !strncmp(l, "cinematic", 9)) {
            const char *q = strchr(l, '"'), *e = q ? strchr(q + 1, '"') : NULL;
            if (e && (size_t)(e - q - 1) < sizeof rel) memcpy(rel, q + 1, (size_t)(e - q - 1)), rel[e - q - 1] = 0;
        }
        l = nl ? nl + 1 : NULL;
    }
    SDL_free(toml);
    if (!*rel) return false;
    snprintf(path, sizeof path, "%s/%s", dir, rel);
    len = 0;
    file = SDL_LoadFile(path, &len);
    if (!file) return false;
    s_mlg.pcm = au_clip_decode(file, len, &s_mlg.frames, &s_mlg.ch, &s_mlg.rate);
    SDL_free(file);
    if (!s_mlg.pcm) SDL_Log("mlg: the cinematic's song didn't decode (%s)", path);
    return s_mlg.pcm != NULL;
}

void app_audio_tt_stop(AppAudio *a)
{
    AU_OWN();
    if (a && a->tt_voice) au_voice_cancel(&a->mix, a->tt_voice), a->tt_voice = 0;
}

// The song's voice on the close-up's clock: started at its place, then left at its own speed unless it is really off (cinesync.h).
static void mlg_song_sync(AppAudio *a, f64 media_s, bool restart)
{
    const f64 rate = (f64)s_mlg.rate;
    const f64 ahead_s = a->stream ? (f64)(SDL_GetAudioStreamQueued(a->stream) / (s32)(2 * sizeof(f32))) / (f64)AU_RATE : 0.0;
    const u64 now = SDL_GetTicksNS();
    const f64 dt = a->stream ? (f64)(now - s_mlg.sync_ns) * 1e-9 : 1.0 / 60.0, target = (media_s + ahead_s) * rate;
    s_mlg.sync_ns = now;
    AuVoice *v = a->tt_voice ? au_voice_get(&a->mix, a->tt_voice) : NULL;
    bool jump = restart || !v;
    f32 speed = 1.0F;
    if (jump) s_mlg.sync = (CineSync){ 0 };
    else speed = cinesync_step(&s_mlg.sync, (target - v->pos) / rate, dt, &jump);
    if (jump) {   // (the old voice fades out under the new one)
        if (v) SDL_Log("mlg: the song moved %.0f ms to its picture", (target - v->pos) / rate * 1000.0);
        app_audio_tt_stop(a);
        if (target < 0.0 || target >= (f64)s_mlg.frames) return;
        const AuVoiceDesc d = { &a->tt_pcm, 1.0F, 0.5F, 1.0F, AU_BUS_MUSIC, 255, -1, 0.0F, 0, 0, 0 };
        a->tt_voice = au_voice_start(&a->mix, &d);
        v = a->tt_voice ? au_voice_get(&a->mix, a->tt_voice) : NULL;
        if (v) v->pos = target;
        return;
    }
    if (v->pitch != speed) v->pitch = speed, v->step = (f32)(rate / (f64)AU_RATE) * speed;
}

// How many ticks earlier than its picture a sound has to be started now, for the deeper queue of a cinematic (0 outside one).
static u32 cine_lead_ticks(const AppAudio *a) { return a->stream && a->queue_frames > QUEUE_FRAMES ? (a->queue_frames - QUEUE_FRAMES) * 60u / AU_RATE : 0u; }

// The song's onsets in the blast's aftermath (the trickshot's bursts go on them): the energy flux of the decoded PCM, found once when the song is
// here. A hop's energy is that of the sample-to-sample difference (it favours the attacks over the sustained low notes), its flux the rise over
// the mean of the hops before it; a peak is a local maximum over the mean + one deviation of the window's fluxes, at least a fifth of a second
// from the one before. Times are in song seconds; none until the song is decoded.
#define MLG_ONS_MAX 16
#define MLG_ONS_FROM 44.5   // (the window: the shot at 44.95 to the cinematic's end at 50; a little either side for the peaks' neighbours)
#define MLG_ONS_TO 50.5
static struct { f32 t[MLG_ONS_MAX], w[MLG_ONS_MAX]; s32 n; bool done; } s_ons;

static void mlg_onsets_find(void)
{
    s_ons.done = true;
    if (!s_mlg.pcm || !s_mlg.rate || !s_mlg.ch) return;
    const u32 hop = s_mlg.rate / 100u;   // (10 ms)
    const u32 f0 = (u32)(MLG_ONS_FROM * (f64)s_mlg.rate), f1 = (u32)(MLG_ONS_TO * (f64)s_mlg.rate);
    if (f1 > s_mlg.frames) return;
    const s32 nh = (s32)((f1 - f0) / hop);
    if (nh < 20 || nh > 1024) return;
    static f32 e[1024], fx[1024];
    for (s32 h = 0; h < nh; h++) {
        f64 sum = 0.0;
        for (u32 i = 0; i < hop; i++) {
            const u32 fr = f0 + (u32)h * hop + i;
            f32 m = 0.0F, m0 = 0.0F;
            for (u32 c = 0; c < s_mlg.ch; c++) m += (f32)s_mlg.pcm[(size_t)fr * s_mlg.ch + c], m0 += (f32)s_mlg.pcm[(size_t)(fr - 1u) * s_mlg.ch + c];
            const f32 d = (m - m0) / (f32)s_mlg.ch;
            sum += (f64)d * (f64)d;
        }
        e[h] = sqrtf((f32)(sum / (f64)hop));
    }
    f32 mean = 0.0F;
    for (s32 h = 0; h < nh; h++) {
        f32 b = 0.0F;
        s32 nb = 0;
        for (s32 k = h - 8; k < h; k++)
            if (k >= 0) b += e[k], nb++;
        fx[h] = nb ? (e[h] - b / (f32)nb > 0.0F ? e[h] - b / (f32)nb : 0.0F) : 0.0F;
        mean += fx[h];
    }
    mean /= (f32)nh;
    f32 var = 0.0F;
    for (s32 h = 0; h < nh; h++) var += (fx[h] - mean) * (fx[h] - mean);
    const f32 thr = mean + sqrtf(var / (f32)nh);
    s32 last = -1000;
    for (s32 h = 3; h < nh - 3; h++) {
        bool pk = fx[h] > thr;
        for (s32 k = -3; k <= 3 && pk; k++)
            if (k && fx[h + k] > fx[h]) pk = false;
        if (!pk) continue;
        if (h - last < 20 && s_ons.n && fx[h] > s_ons.w[s_ons.n - 1]) { s_ons.t[s_ons.n - 1] = (f32)(MLG_ONS_FROM + (f64)h * 0.01), s_ons.w[s_ons.n - 1] = fx[h], last = h; continue; }   // (too close: the stronger one stays)
        if (h - last < 20 || s_ons.n >= MLG_ONS_MAX) continue;
        s_ons.t[s_ons.n] = (f32)(MLG_ONS_FROM + (f64)h * 0.01), s_ons.w[s_ons.n] = fx[h], s_ons.n++, last = h;
    }
    SDL_Log("audio: the cinematic's song: %d onsets between %.1f and %.1f s", (int)s_ons.n, MLG_ONS_FROM, MLG_ONS_TO);
}

// The onsets found (times in song seconds, strongest weight w): how many, 0 while the song isn't decoded. Found once, on the first call after it is.
s32 app_audio_mlg_onsets(f32 *t, f32 *w, s32 cap)
{
    AU_OWN();
    if (!s_ons.done && s_mlg.pcm) mlg_onsets_find();
    const s32 n = s_ons.n < cap ? s_ons.n : cap;
    for (s32 i = 0; i < n; i++) t[i] = s_ons.t[i], w[i] = s_ons.w[i];
    return n;
}

// The cinematic's crowd (the pack's crowd_long: one of the player's three long hype clips, picked by the match's seed): it starts as the scope comes into
// focus (MLG_POV), plays to the pause (MLG_RETURN), is silent through it and goes on from where it was at the resume (MLG_RESUME), then plays out on its
// own. Its place is a pure function of the cinematic's tick (`cq`, the tick being queued now), so a seek lands right: a voice more than 0.3 s from where
// it should be is started again there.
static f64 mlg_crowd_at(u32 cq, bool *on)
{
    const u32 p = mlgcine_start(MLG_POV), r = mlgcine_start(MLG_RETURN), q = mlgcine_start(MLG_RESUME);
    *on = (cq >= p && cq < r) || cq >= q;
    return cq < r ? (f64)(cq > p ? cq - p : 0u) / 60.0 : (f64)(r - p + (cq > q ? cq - q : 0u)) / 60.0;
}
#define MLG_CROWD_GAIN 2.2F   // (about 4 dB under the song: -22 dBFS against its -18 in the scope, measured offline)

static void mlg_crowd(AppAudio *a, const FsState *st, u32 cq)
{
    bool on;
    const f64 want = mlg_crowd_at(cq, &on);
    f64 at = 0.0;
    const bool alive = s_mlg.crowd && packplay_voice_at(a->pack, s_mlg.crowd, &at);
    if (!on) {
        if (alive) packplay_release(a->pack, s_mlg.crowd, 0.08F), SDL_Log("pack: the crowd pauses at closeup %u (%.2f s in)", (unsigned)st->closeup, at);
        s_mlg.crowd = 0, s_mlg.crowd_out = false;
        return;
    }
    if (alive && fabs(at - want) < 0.3) return;
    if (alive) packplay_release(a->pack, s_mlg.crowd, 0.05F);
    else if (s_mlg.crowd_out) return;   // (the clip has played out)
    s_mlg.crowd = packplay_cue_at(a->pack, PK_CROWD_LONG, st->seed, MLG_CROWD_GAIN, want);
    s_mlg.crowd_out = s_mlg.crowd == 0 && packplay_ready(a->pack);   // (0 from a ready pack: past the clip's end)
    if (s_mlg.crowd) SDL_Log("pack: the crowd %s at closeup %u, %.2f s into its clip", want > 0.05 ? "goes on" : "starts", (unsigned)st->closeup, want);
}

static void mlg_music(AppAudio *a, const FSession *s)
{
    a->queue_frames = QUEUE_FRAMES;
    mlg_song_prepare(a);
    const bool cine = s && s->st.phase == SESSION_MATCH && !s->st.timer && s->st.closeup && s->st.closeup_kind == VTC_MLG;
    const bool after = s && s->st.cine_end && s_mlg.on && s_mlg.match == s->st.match_count &&
                       (s->st.phase == SESSION_RESULTS || (s->st.phase == SESSION_MATCH && s->st.timer));
    if (cine && !s_tt_quiet && mlg_song_load(a)) {
        app_audio_tt_set(a, s_mlg.pcm, s_mlg.frames, s_mlg.rate, s_mlg.ch);
        const u32 c = s->st.closeup - 1u;   // (a rewind too: the song starts with the freeze on the KO's step)
        static int no_song = -1;   // ($SM_MLG_NO_SONG=1: the song left out, for a render of the cinematic's other sounds alone: the crowd's level by part)
        if (no_song < 0) no_song = getenv("SM_MLG_NO_SONG") && atoi(getenv("SM_MLG_NO_SONG")) != 0;
        if (!no_song) mlg_song_sync(a, (f64)MLG_SONG_AT + (f64)c / 60.0, !s_mlg.on);
        // deep until just before the resume (the game's sounds come back with their usual latency: the queue drains to it meanwhile)
        if (c + 12u < mlgcine_start(MLG_RESUME)) a->queue_frames = QUEUE_CINE_FRAMES;
        // From the freeze to the shot only the song is heard (the player, 2026-12-21): what the match's cues left playing (a rewind's KO cheer, a
        // hit's crowd clip) fades as the song starts, and the stills' contacts play no sound (they played the pack's hit_medium, a crowd clip, until then).
        const u32 cq = c + cine_lead_ticks(a);
        if (a->pack && (!s_mlg.on || s_mlg.match != s->st.match_count)) {
            packplay_release_all(a->pack, 0.25F), s_mlg.crowd = 0, s_mlg.crowd_out = false;
            // the hit that starts it (a rewind's KO): the pack's quickscope, once, over the song's start (the player, 2026-12-26). Not on a seek
            // into the middle of the cinematic.
            if (c < 6u) scripted_cue(a, &s->st, PK_QUICKSCOPE, s->st.match_count + 3u, 1.0F);
        }
        if (a->pack) mlg_crowd(a, &s->st, cq);
        // the trickshot's cues, each once as its tick is passed (a seek back plays none): the quickscope at the shot, the pack's biggest hit for the
        // blast a moment after it
        if (a->pack && s_mlg.on && s_mlg.match == s->st.match_count && cq > s_mlg.last_c && cq - s_mlg.last_c < 14u) {
            const u32 tq = mlgcine_start(MLG_NOSCOPE), tb = tq + MLG_BLAST_TICKS;   // (the blast starts as the picture's does: app/mlg_trick.c)
            if (tq > s_mlg.last_c && tq <= cq) scripted_cue(a, &s->st, PK_QUICKSCOPE, s->st.match_count, 1.0F);
            if (tb > s_mlg.last_c && tb <= cq) scripted_cue(a, &s->st, PK_HIT_BIG, s->st.seed, 1.0F);
            // the replay's moments (mlgdirector.c "MLG_REPLAY"): the hit marker's sound on each one's hit; the best's the quickscope's too
            u32 mt[4];
            bool mb[4];
            const s32 nm = mlgdir_replay_cues(s, mt, mb, 4);
            for (s32 i = 0; i < nm; i++) {
                if (mt[i] <= s_mlg.last_c || mt[i] > cq) continue;
                if (mb[i]) scripted_cue(a, &s->st, PK_QUICKSCOPE, s->st.match_count + 7u, 1.0F);
                scripted_cue(a, &s->st, PK_HIT, s->st.match_count + (u32)i, 1.0F);   // (the pack's first hit cue: the hit marker's sound)
            }
        }
        if (!s_mlg.on || s_mlg.match != s->st.match_count || cq > s_mlg.last_c) s_mlg.last_c = cq;   // (the queue growing shallow again doesn't replay one)
        s_mlg.on = true, s_mlg.match = s->st.match_count;
        a->music_quiet = true;
        a->game_quiet = c < mlgcine_start(MLG_RESUME);   // (from the hit to the resume nothing of the game; then its sounds over the song)
    } else if (after) {
        a->music_quiet = true, a->game_quiet = false;   // (the song plays on on its own, at its own speed)
        AuVoice *v = a->tt_voice ? au_voice_get(&a->mix, a->tt_voice) : NULL;
        if (v && v->pitch != 1.0F) v->pitch = 1.0F, v->step = (f32)((f64)s_mlg.rate / (f64)AU_RATE);
    } else if (s_mlg.on) {
        app_audio_tt_stop(a);
        if (s_mlg.crowd) packplay_release(a->pack, s_mlg.crowd, 1.0F), s_mlg.crowd = 0;
        a->music_quiet = a->game_quiet = false;
        s_mlg.on = false;
    }
}

// $SM_AUDIO_VOICELOG=1 (dev, tests: tools/test_app_night_mute.py): each voice the mixer started since the last frame, one line, with the
// session's phase and results tick (keep: the frontend's own; a game adapter's carries its label).
static void voice_log(AppAudio *a, const FSession *s)
{
    static int on = -1;
    if (on < 0) on = getenv("SM_AUDIO_VOICELOG") && atoi(getenv("SM_AUDIO_VOICELOG")) != 0;
    if (!on) return;
    for (s32 i = 0; i < AU_MAX_VOICES; i++) {
        const AuVoice *v = &a->mix.v[i];
        if (!v->active || v->order <= a->voice_logged) continue;
        SDL_Log("audio: voice %llu started: bus %u label %s keep %u owner %d, phase %d results tick %u%s rate %.3f tag %u", (unsigned long long)v->order,
                (unsigned)v->bus, v->label < AU_LABEL_COUNT ? kAuLabelNames[v->label] : "?", (unsigned)v->keep, (int)v->owner, s ? (int)s->st.phase : -1,
                s ? (unsigned)s->st.timer : 0u, a->night_quiet ? " (night victory screen)" : "", (double)v->rate, (unsigned)v->tag);
    }
    a->voice_logged = a->mix.order;
}

// The device's underruns since the last report, at most a line a second.
static void dev_report(AppAudio *a)
{
    const u32 n = atomic_load(&a->dev_underruns);
    const u64 now = SDL_GetTicksNS();
    if (n == a->dev_logged_underruns || now - a->dev_logged_ns < 1000000000ull) return;
    const AppAudioDeviceStats d = app_audio_device_stats(a);
    SDL_Log("audio: the device ran short %u time(s) since the last report (%u in all, %.1f ms of silence; %u mixes on its own thread)", n - a->dev_logged_underruns, n,
            d.short_ms, d.rescues);
    a->dev_logged_underruns = n, a->dev_logged_ns = now;
}

void app_audio_frame(AppAudio *a, FSession *s, u64 final_tick, const LocalSettings *set, const AppAudioView *view)
{
    AU_OWN();
    if (!a) return;
    a->frames++;
    if (a->sfx_loop_want >= 0) uisfx_loop(sfx_get(a), a->sfx_loop_want != 0), a->sfx_loop_want = -1;
    mlg_music(a, s);
    attach(a, s);
    menu_track(a, s);
    // the match's adapters: built from LOADING on, kept through its results (the narrator's "the winner is..."),
    // dropped once those are over
    bool in_match = s && (s->st.phase == SESSION_LOADING || s->st.phase == SESSION_MATCH ||
                          (s->st.phase == SESSION_RESULTS && a->have_match));
    if (in_match && (!a->have_match || memcmp(&a->match, &s->st.desc, sizeof a->match))) {
        drop_match(a);
        build_match(a, s);
    } else if (!in_match && a->have_match) {
        drop_match(a);
    } else if (in_match && a->deferred) {
        build_step(a, s);
    }
    if (in_match && s->st.phase == SESSION_RESULTS && !a->results_quiet) {   // the stage's music ends with the match
        au_music_stop(&a->mix, AU_RATE / 4);
        a->results_quiet = true;
    }
    // The night victory screen takes over: the match's sounds stop (a short fade, loops and the stage's beds included) and the games' stay
    // held off until it closes; its own sounds (the song, the narrator's lines: `keep` voices; the menus' on their own mixer) play.
    const bool nq = night_screen(a, s);
    if (nq != a->night_quiet) {
        a->night_quiet = nq;
        a->mix.games_quiet = nq;
        if (nq) {
            a->night_released = au_voice_release_adapters(&a->mix, NIGHT_QUIET_FADE);
            for (s32 g = 0; g < SM_GAME_COUNT; g++)
                if (a->game[g].self && a->game[g].stage) a->game[g].stage(a->game[g].self, -1, NULL);
            a->mix.quiet_refused = 0;
            SDL_Log("audio: night victory screen: the match's sounds stopped (%u voice(s) faded), the games' held off until it closes (session tick %llu, %llu frames rendered)",
                    (unsigned)a->night_released, (unsigned long long)s->st.tick, (unsigned long long)a->mix.frames_rendered);
        } else {
            SDL_Log("audio: night victory screen closed: the games' sounds back (%u voice(s) refused while it was up)", (unsigned)a->mix.quiet_refused);
        }
    }
    theme_narrator(a);   // (a changed voice loads here, outside the tick's events)
    packplay_duck(a->pack, narrator_speaking(a->nar) ? NARRATOR_PACK_DUCK : 1.0F);   // (the pack's event cues a little under the narrator)

    results_music(a, s, in_match && s->st.phase == SESSION_RESULTS);
    menu_music(a, s);
    voice_log(a, s);
    fx_finalize(&a->fx, final_tick);
    a->final_tick = final_tick;
    // the room's theme: its music (the games' muted while it plays), its background, its sound map
    // (an offline render's clock is its frames: one per tick, unpaced)
    // (the cinematic's song, the song select's preview, the Rhythm Game's song (music_quiet): the theme's music gives way to it, keeping its place.
    // A theme song drawn for the match's stage, a library song offered there, plays on the theme's own mixer: mix.music_mute below doesn't reach it.)
    themeplay_hush(a->theme, s_mlg.on || a->music_quiet || (a->pv_voice && au_voice_alive(&a->mix, a->pv_voice)));
    const u64 now_ms = a->stream ? SDL_GetTicksNS() / 1000000ull : a->frames * 1000ull / 60ull;
    themeplay_frame(a->theme, s, final_tick, now_ms);
    // the Random button's TV (tvchan.h): open while the character select is up; its sound takes the music's place while a cursor rests on it
    if (!a->tv && !a->tv_tried) a->tv_tried = true, a->tv = tv_open_default(a->offline, a->ready);   // (made on the first frame: whether a device opened is known)
    tv_frame(a->tv, now_ms, s && s->st.phase == SESSION_CSS, a->tv_hover);
    const f32 duck = tv_music_gain(a->tv);
    challenger_audio(&a->mix, s);   // (a special event's screen: its siren)
    pack_select(a);
    // $SM_AUDIO_SOLO=nomusic (dev, offline renders: tools/trailer/trailer.py --no-music): the games' music streams muted alone, the music
    // bus's other voices (a stage's background sounds: Ultimate's Final Destination hum and thunder, Melee's beds) kept at their volume
    static int nomusic = -1;
    if (nomusic < 0) nomusic = SDL_getenv("SM_AUDIO_SOLO") && !strcmp(SDL_getenv("SM_AUDIO_SOLO"), "nomusic");
    a->mix.music_mute = themeplay_mutes_game_music(a->theme) || s_tt_quiet || a->game_quiet || a->music_quiet || nomusic;   // (game_quiet: the victory studio's fast match and replay, the music too)   // (the timing test: the file is the music; its voice isn't the stream)
    // the menus' sounds: a game's the cache lacks is extracted while no match's adapters exist (it reads the game here)
    uiplayer_poll(a->ui, !a->have_match && (!s || s->st.phase == SESSION_CSS || s->st.phase == SESSION_STAGE));
    // positional pan: each entity's screen x, from the renderer's framing
    const World *w = s && s->st.phase == SESSION_MATCH ? &s->sim.world : NULL;
    for (s32 i = 0; i < AU_MAX_ENTITIES; i++) {
        bool known = w && view && view->valid && i < w->nentities && w->entities[i].kind != SM_KIND_NONE && view->ch.x > 0.0F;
        f32 x = known ? (w->entities[i].posture.pos.x * view->scale - view->cc.x) / view->ch.x : 0.0F;
        au_mix_set_entity_x(&a->mix, i, x, known);
    }
    // the stage's own sounds (au_game.h's stage hook): a schedule of the World's tick, panned in the stage game's units
    if (w) {
        AuView av = { 0 };
        if (view && view->valid && view->scale > 0.0F && view->ch.x > 0.0F)
            av = (AuView){ view->cc.x / view->scale, view->cc.y / view->scale, view->ch.x / view->scale, view->ch.y / view->scale,
                           tanf(15.0F * 3.14159265F / 180.0F), true };   // (the framing's 30-degree field of view: main.c's camera)
        for (s32 g = 0; g < SM_GAME_COUNT; g++)
            if (a->game[g].self && a->game[g].stage) a->game[g].stage(a->game[g].self, (s32)w->tick, &av);
    } else if (a->have_match) {   // the match is over (its results): the stage's sounds end with it (tick -1)
        for (s32 g = 0; g < SM_GAME_COUNT; g++)
            if (a->game[g].self && a->game[g].stage) a->game[g].stage(a->game[g].self, -1, NULL);
    }
    if (!a->ready) return;
    music_norm(a, set);
    a->mix.master = set->sound ? (f32)set->vol_master / 100.0F : 0.0F;
    a->mix.bus_vol[AU_BUS_SFX] = (f32)set->vol_sfx / 100.0F;
    xg_sound_set_mode((u32)set->xg_hit_sound);   // (sm_xhit.h: whose game plays a cross-game hit's sound; the sim's events only)
    a->mix.bus_vol[AU_BUS_VOICE] = (f32)set->vol_voice / 100.0F;
    a->mix.bus_vol[AU_BUS_MUSIC] = (f32)set->vol_music / 100.0F;
    static int solo = -1;   // $SM_AUDIO_SOLO (dev, offline renders: tools/test_app_sfx_pitch.py): "music" the music bus alone, "sounds" the others alone
    if (solo < 0) solo = SDL_getenv("SM_AUDIO_SOLO") ? !strcmp(SDL_getenv("SM_AUDIO_SOLO"), "music") ? 1 : !strcmp(SDL_getenv("SM_AUDIO_SOLO"), "sounds") ? 2 : 0 : 0;
    if (solo == 1) a->mix.bus_vol[AU_BUS_SFX] = a->mix.bus_vol[AU_BUS_VOICE] = 0.0F;
    if (solo == 2) a->mix.bus_vol[AU_BUS_MUSIC] = 0.0F;
    themeplay_volumes(a->theme, a->mix.master, a->mix.bus_vol[AU_BUS_SFX], a->mix.bus_vol[AU_BUS_VOICE], a->mix.bus_vol[AU_BUS_MUSIC] * duck);
    a->tv_vol = a->mix.master * a->mix.bus_vol[AU_BUS_MUSIC];
    a->mix.bus_vol[AU_BUS_MUSIC] *= duck;   // (the games' / the shell's music; the TV's own sound is mixed at the unducked level)
    uiplayer_volumes(a->ui, a->mix.master, a->mix.bus_vol[AU_BUS_SFX]);
    uisfx_set(a->sfx, set->ui_sfx && set->sound, a->mix.master, a->mix.bus_vol[AU_BUS_SFX]);
    a->mono = set->audio_mono;
    packplay_volumes(a->pack, a->mix.master, a->mix.bus_vol[AU_BUS_SFX], a->mix.bus_vol[AU_BUS_MUSIC]);
    if (!a->stream) return;   // offline: the caller renders
    atomic_store(&a->dev_rescue_ok, rescue_ok(a));
    dev_report(a);
    s32 queued = SDL_GetAudioStreamQueued(a->stream) / (s32)(2 * sizeof(f32));
    const s32 qf = (s32)a->queue_frames;
    s32 need = qf - queued;
    u64 st_t0 = SDL_GetTicksNS();
    if (need <= 0) {
        stutter_audio(queued, qf, AU_RATE, 0, st_t0);
        atomic_store(&a->dev_topup_ns, st_t0);
        return;
    }
    render_all(a, a->scratch, (u32)need);
    stutter_audio(queued, qf, AU_RATE, SDL_GetTicksNS() - st_t0, st_t0);   // (stutter.h: an empty queue is an underrun)
    SDL_PutAudioStreamData(a->stream, a->scratch, need * (s32)(2 * sizeof(f32)));
    atomic_store(&a->dev_topup_ns, st_t0);
    if (a->mix.trips != a->logged_trips) {
        SDL_Log("audio: SAFETY: runaway output (sustained loud or DC) - muted until the next match");
        a->logged_trips = a->mix.trips;
    }
    if (a->mix.faults != a->logged_faults) {
        SDL_Log("audio: safety: %u invalid values/samples dropped so far", a->mix.faults);
        a->logged_faults = a->mix.faults;
    }
}

// --- the sound pack's API for the cinematic (packplay.h) ---------------------------------------------------------------------------------
PackPlayer *app_audio_pack(AppAudio *a) { return a ? a->pack : NULL; }
