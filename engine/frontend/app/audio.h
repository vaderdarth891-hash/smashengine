// audio.h — the frontend's sound (research/survey/audio.md §4.1, FRONTEND §3.4 "Effect lifetimes").
//
// Presentation only, like the renderer: it reads the session and never writes it.
//   - The session's presentation hooks (FSessionPresent) feed the rollback event queue (au_fx):
//     a predicted sound starts at once; if a resim doesn't re-emit it, it fades out in 2 ms; a stop
//     ducks its sounds until its tick is confirmed, then releases them.
//   - Each game's adapter (au_game.h: Melee's is melee_audio.c) turns its events into voices on
//     one mixer (au_mix), built when a match's LOADING starts (outside the tick, like its assets)
//     and dropped when the match ends. A game without an adapter is silent, as is a peer without
//     the game's data; neither changes a byte of the session.
//   - Output: one SDL3 audio stream, push model: each render frame tops the device queue up to
//     about 50 ms from the main thread. While the main thread is away (audioown.h: a stretch of a
//     frame that touches no audio, like a load's uploads, the swap, a frame's draw) and late, the
//     device's thread mixes the next piece itself under the audio's lock, so a long frame doesn't
//     empty the queue; an entry to the audio state on the main thread (AU_OWN, au_own.h) takes the
//     lock back first. The sim's events and their timing are the main thread's as before.
//   - Local settings (settings.h): sound on/off, master, effects, voices and music volumes.
//   - The menus' sounds (uiplayer.h): the session's SM_EV_UI events through the same queue (a resim doesn't
//     replay them, a misprediction cancels them), the shell's navigation directly, on a third small mixer.
//   - The room's UI theme (themeplay.h; research/ui/party_flow.md): its music and clips on a second mixer
//     summed with the games', the games' music muted while the theme's plays, and the theme's sound
//     replacement taking the fx queue's events it maps (spawned, cancelled and finalised like the rest).
// Fails soft: no audio device (CI, a headless run) means no sound and nothing else changes.
#pragma once
#include "fsession.h"
#include "settings.h"
#include "narrator.h"
#include "shellsong.h"
#include "themeplay.h"

typedef struct AppAudio AppAudio;

// What the renderer framed this frame (positional pan): the view's centre and half-extents in
// canonical units, and the stage's game's unit scale. valid = false outside a match.
typedef struct AppAudioView {
    Vec2 cc, ch;
    f32 scale;
    bool valid;
} AppAudioView;

AppAudio *app_audio_create(void);
// No device: the mixer is rendered by the caller (app_audio_render), for an offline WAV of a
// scripted run (--screenshot ... --audio-wav PATH).
AppAudio *app_audio_create_offline(void);
void app_audio_render(AppAudio *a, f32 *out, u32 frames);
void app_audio_destroy(AppAudio *a);
// The live device's side (app_audio_create's): its pulls, those the queue couldn't fill (the device played silence: an underrun, the
// stutter a player hears) and how much was short, and the mixes made on the device's own thread while the main thread was away
// (audioown.h: a load, the swap, a frame's draw) and late. Zero offline. $SM_AUDIO_RESCUE=0 leaves the mixing to the main thread alone.
typedef struct AppAudioDeviceStats {
    u32 pulls, underruns, rescues;
    f64 short_ms, rescue_ms, rescue_max_ms;
} AppAudioDeviceStats;
AppAudioDeviceStats app_audio_device_stats(const AppAudio *a);
// The Random button's TV channel (tvchan.h): tell it once a frame, before app_audio_frame, whether a local cursor is on the button; the
// card it wants shown (NULL: none) is the clip heard now, read after app_audio_frame. The channel's picture goes to the button by itself.
void app_audio_tv_hover(AppAudio *a, bool hover);
bool app_audio_tv_live(const AppAudio *a);   // the TV is hovered and its sound is in (the picture plays live, in colour)
const struct TvItem *app_audio_tv_card(const AppAudio *a);
struct Video *app_audio_tv_video(const AppAudio *a);   // the clip on the button's picture (css_random_set_tv), NULL none
// The high-level UI's own sounds (uisfx.h; data/ui_sfx.toml, the player's files in data/ui_sfx/media/): an event (UiSfxEvent as a number) now, and
// the import loop on or off. Silent without the files, with the MENU SOUNDS setting off or the sound switch off. They follow the master and
// the effects volumes. Presentation only.
void app_audio_ui_sfx(AppAudio *a, s32 event);
void app_audio_ui_sfx_loop(AppAudio *a, bool on);
// Once per render frame. `final_tick`: the newest session tick no rollback can reach (netplay: the
// confirmed tick; local play: the latest). s may be NULL (netplay before its session exists).
void app_audio_frame(AppAudio *a, FSession *s, u64 final_tick, const LocalSettings *set, const AppAudioView *view);
// Let go of the session app_audio_frame last saw (its hooks unhooked, its match's sounds dropped), before that session is
// freed: STOP GAME, leaving a room, the look studio's match. The next frame's session is then a new one, and the old one's
// memory is never read again (a freed session read here crashed the Windows build on STOP GAME).
void app_audio_detach(AppAudio *a);
// The cinematic's song's onsets (song seconds, with their weights) between 44.5 and 50.5 s, found once from the decoded PCM: how many were written (at most
// cap), 0 until the song is decoded or without one (app/mlg_trick.c puts the blast's bursts on them).
s32 app_audio_mlg_onsets(f32 *t, f32 *w, s32 cap);
// The shell's menu music (research/ui/ship_plan.md "High-level UI"): with `on` and no session, one of the installed games' own menu
// tracks (`games`: a bit per ManifestGame installed and open; 0 none: silence), picked at random and played from the user's game
// files through that game's adapter, built for the music alone. On the mixer's music: the music volume, the master and the sound
// switch apply. Not on (a session or a connection, a studio), or a session given to app_audio_frame: it fades out in a quarter
// second and its adapter goes (at once when a match's LOADING builds its own). Once a frame, before app_audio_frame. While it plays,
// app_audio_game_music reports its track. `night`: night mode is on, so a draw may take data/menu_music.txt's "night" groups (the
// first song since the app opened never does); it is read only when a song is drawn, so a day / night switch doesn't change the song.
void app_audio_menu_music(AppAudio *a, bool on, u32 games, bool night);
// Whether the shell's menu music has started once since the app opened (the load trace's "menu music" mark).
bool app_audio_menu_music_started(void);
// The Characters page is up: the menu music is SSB64's "Data" track.
void app_audio_menu_data(AppAudio *a, bool on);
// The shell's own song playing now (data/menu_music.txt: its info line, else the file's name as the title): false when none plays or
// it is fading out. The now-playing display and its credit card read it.
bool app_audio_menu_song(const AppAudio *a, ShellSongInfo *out);
// That song's album art (data/menu_music/<name>.jpg beside it, shellsong.h; looked for each time the shell's music starts): its path,
// false when no shell song plays or it has none.
bool app_audio_menu_song_art(const AppAudio *a, char *path, size_t n);
// The game's stage music playing now (its adapter's track, as the loudness normaliser sees it): the game's key ("melee", ...)
// and the track's id in it. False: none.
bool app_audio_game_music(const AppAudio *a, const char **game, const char **id);
// False while some of the match's adapters wait for their game's importer lock (built by a later app_audio_frame; main.c's
// match_ready holds LOADING for them). True with no match yet, and for NULL.
bool app_audio_match_ready(const AppAudio *a);
// The theme player (never NULL for a created AppAudio): the app gives it the theme library and its streams.
ThemePlayer *app_audio_theme(AppAudio *a);
// The audio's theme-derived values (the theme player's theme and background, the theme narrator, the sound pack) as one line: the theme-switch test's.
void app_audio_theme_state(AppAudio *a, char *out, size_t n);
// The rhythm fight's metronome click (rhythmfight.h), on the beat's tick; accent: the bar's first beat.
void app_audio_click(AppAudio *a, bool accent);
// The rhythm fight's synthetic hit (research/ui/rhythm_fight.md §13, the comparison to the game's own): a 150 ms burst of filtered noise and a
// low thump, its attack delay_ms from now, at `level` (0..1). A frontend voice (never shaped or gated).
void app_audio_burst(AppAudio *a, f32 delay_ms, f32 level);
// A game's HUD sound now (the off-screen magnifier's tick, magnify.h): <cache>/<game>/sysaudio/<rel>.wav, `game` a GameId.
void app_audio_hud_clip(AppAudio *a, s32 game, const char *rel);
// The timing test's music (timingtest.h): the decoded samples (the caller keeps them), a voice slaved to the sim clock, the games' own stage music off.
void app_audio_tt_quiet(bool quiet);
// The night victory screen's narration (Fred's lines, or the theme's narrator) on or off: the victory studio's switch, and
// app_audio_night_narration_reset back to the default when it closes. The default (2026-12-22): off, but for the MLG winner scene's own lines
// (that theme's victory); $SM_VICTORY_NARRATOR=1 turns the lines on everywhere (app_audio_victory_narrator_default). The song plays either way.
void app_audio_night_narration(bool on);
void app_audio_night_narration_reset(void);
bool app_audio_victory_narrator_default(void);
void app_audio_tt_set(AppAudio *a, const s16 *pcm, u32 frames, u32 rate, u32 channels);
void app_audio_tt_sync(AppAudio *a, f64 media_s, f32 speed, bool restart);
void app_audio_tt_stop(AppAudio *a);   // the voice off
// game_quiet: the session's game sounds are not played (a victory scan's fast-forward). An offline AppAudio (app_audio_create_offline) renders
// tick by tick; bake_reset forgets its queue and voices. The song (the Rhythm Game, the rhythm studio, the night screen's beat): a voice from its
// start, never slaved: its position IS the clock (heard_s: what the speaker plays now; an offline render's: its render position; false with no
// song voice).
// A log of the game's sound events as the adapters spawn them (the rhythm mode's bakes: the studio's sound lanes): the event's world tick,
// entity, game, kind and first arguments, and the voices the spawn started at once (the longest one's bus and length, its pitch counted;
// an adapter that starts its voices on its own clock, as Melee's does, leaves them 0). NULL: none.
typedef struct AppAudioEvent { u32 tick; s32 entity; u8 game; u32 kind, args[8]; u8 bus; f32 seconds; u32 voices, cause; } AppAudioEvent;   // (args: the event's first 8)
typedef void (*AppAudioEventLog)(void *user, const AppAudioEvent *e);
void app_audio_set_event_log(AppAudio *a, AppAudioEventLog fn, void *user);
// A capture of each game voice's dry output as it's mixed (offline bakes: the rhythm studio's per-sound clips), attributed to the sound event
// that started it (game, cause: the AppAudioEvent's), at the mixer's frame position (app_audio_mix_frames). NULL: none.
typedef void (*AppAudioCapture)(void *user, u8 game, u32 cause, const f32 *frames, u32 n, u64 at);
void app_audio_set_capture(AppAudio *a, AppAudioCapture fn, void *user);
u64 app_audio_mix_frames(const AppAudio *a);
// The same capture with the voice's start order (AuVoice.order), which tells a voice that began before its sound event from one the event
// started (an adapter may hand a playing voice to a reused instance), its start delay (frames: the shape's) and whether a blob's envelope
// shapes it. Both captures may be set at once.
typedef void (*AppAudioCaptureVoice)(void *user, u8 game, u32 cause, u64 order, u32 delay, bool shaped, const f32 *frames, u32 n, u64 at);
void app_audio_set_capture_voice(AppAudio *a, AppAudioCaptureVoice fn, void *user);
// A level and a start delay on each game sound, decided once as its event spawns (the rhythm fight: the studio preview's sound gate and the
// hit sounds snapped onto the beat, research/ui/rhythm_fight.md §11-12): fn fills *s (given as level 1, no delay; level 0..1, delay in ms)
// for the event (as the log has it); every voice the event's sound starts, at once or later on the adapter's own clock (Melee's script
// voices), plays at that level for its whole life (AuVoice.gain) and that much later (AuVoice.delay), so the sound shifts whole. A voice
// that isn't a game sound's (the clicks, the song, the stems) is never touched. Presentation only. NULL: none.
// A BLOB (research/ui/rhythm_fight.md §13; hold_ms > 0): the sound kept to one compact burst and put on a note. Its voices take a time
// envelope counted from its first voice's start (full for hold_ms, then down to silence over decay_ms; a voice starting after that is
// silent), and with note_ms >= 0 the delay is decided at that first voice's start, to the output frame: the sound's anchor (anchor_ms after
// its first voice starts) lands note_ms after the event's spawn (delay_ms is then unused). An anchor already past the note: up to trim_ms of
// the sound's start is skipped (every voice as much, a 1 ms rise), and the rest plays undelayed.
typedef struct AppAudioShape { f32 gain, delay_ms, hold_ms, decay_ms, note_ms, anchor_ms, trim_ms; } AppAudioShape;
typedef void (*AppAudioEventShape)(void *user, const AppAudioEvent *e, AppAudioShape *s);
void app_audio_set_event_shape(AppAudio *a, AppAudioEventShape fn, void *user);
// The blobs aligned so far, how many of them still came late (their anchor past the note after any trim), the latest of those (ms), and how
// many were trimmed.
void app_audio_blob_stats(const AppAudio *a, u32 *sounds, u32 *late, f32 *late_ms, u32 *trimmed);
void app_audio_set_game_quiet(AppAudio *a, bool quiet);
// Every match music off while the games' sounds still play (the Rhythm Game's match, the rhythm studio's fight preview: the chart's song is
// the music): the games' music stream and the room theme's songs (a theme track or a library song drawn for the stage) alike.
void app_audio_set_music_quiet(AppAudio *a, bool quiet);
// The fighters' sounds' level, 0..1 (1: as the games have them; anything else out of range is 1): each game sound an entity makes (a fighter,
// its item or projectile; not the stage's, not the narrator's), on every voice it starts, multiplied with the mixed match's hit level. The
// Rhythm Game sets its studio.toml fighter_sfx_gain for its match. Presentation only.
void app_audio_set_fighter_gain(AppAudio *a, f32 gain);
// The games' sounds' pitch, a playback-rate multiplier 0.5..2 (1: as the games have them; anything else out of range is 1): every game sound
// (the fighters' voices, hits, swings, steps, items and projectiles, the stage's own sounds; not the music, the narrator, the games' menu sounds
// nor the frontend's own clips), on each voice as it starts: lower and slower, a plain rate change. A weird theme's [stage_mod] sfx_pitch on its
// set stage (main.c). Presentation only.
void app_audio_set_game_pitch(AppAudio *a, f32 pitch);
void app_audio_bake_reset(AppAudio *a);
// The song from song second start_s at a speed (pitch: 1 normal; the rhythm studio's slow playback); stops the stem and the click. A negative
// start_s is a lead-in: the song's frame 0 is scheduled that far ahead on the output's frames, and the clock counts up through the negative.
void app_audio_rhythm_song(AppAudio *a, const s16 *pcm, u32 frames, u32 rate, u32 channels, f64 start_s, f32 pitch);
bool app_audio_rhythm_clock(AppAudio *a, f64 *heard_s);
// The song's RENDER position (song seconds; false when it isn't playing): where the mixer is, ahead of the heard clock by the output's queue.
// A sound started now is heard when the song is here: the rhythm studio's fight preview steps its match to it (rhstudio.h fight_clock).
bool app_audio_rhythm_render(AppAudio *a, f64 *render_s);
// The rhythm studio's click track (frame 0 at the song's start), sample-locked to the song's render position; NULL stops it.
void app_audio_rhythm_click(AppAudio *a, const AuPcm *click, f64 now_s);
// The rhythm studio's scrub GRAIN (rhythm_wave.h rh_grain): a few ms of the song played once now, on the song's bus at its volume (so
// through the same output and latency as playback); the previous grain is cut (a 2 ms fade). The caller keeps the samples until the
// voice is done (the grain's length plus a frame). NULL: just the cut. Starting or stopping the song cuts it too.
void app_audio_rhythm_grain(AppAudio *a, const AuPcm *grain);
// The Rhythm Game's song select preview: `pcm` (the caller's; keep it until the voice is gone: a fade after the next call) from song second
// start_s, fading in over fade_s while the previous preview fades out (a crossfade); NULL: just the fade out. The room theme's own music gives way
// to it while it plays and comes back after. app_audio_preview_pos: where the preview voice is (false: none playing). Presentation only.
void app_audio_preview(AppAudio *a, const AuPcm *pcm, f64 start_s, f32 fade_s);
bool app_audio_preview_pos(const AppAudio *a, f64 *s);
// The menus' sound player (uiplayer.h; FRONTEND §3.19): the app loads its map and gives it its streams. The
// session's menu sounds reach it through the rollback queue (SM_EV_UI); the shell's local navigation plays here.
struct UiPlayer;
struct UiPlayer *app_audio_ui(AppAudio *a);

// The room theme's sound pack (packplay.h), NULL without an AppAudio: the cinematic plays named cues (packplay_cue_now), asks for the pack's
// music files (packplay_music_path) and quiets the event cues (packplay_mute_events, packplay_duck); the renderer draws its hit markers.
struct PackPlayer;
struct PackPlayer *app_audio_pack(AppAudio *a);
