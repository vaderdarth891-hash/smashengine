# smashengine — Frontend and netplay

## 0. Summary

The frontend is everything around the simulation: the SDL3 app (`engine/frontend/app/`), the rolled-back
session that runs menus and matches (`engine/session/`, `engine/frontend/fsession.[ch]`), netplay, the renderer
and each game's render-side importers (models, stages, art, effects, sound), the shell with its themes and
modes, and the tools that drive all of it headless. Netcode, UI and replays are tier **Ours** (DESIGN §1.1): they
are judged by feel and consistency, not traces.

Netplay is rollback over inputs only, with no authority: every peer simulates everything, and the World, the
game modules and the core never learn that rollback exists; they obey a short rollback contract (§3.3). The
unit that rolls back is the session (menus, the match descriptor and the World), so the character select, stage
select, pause and match all roll back alike. Rooms are peer to peer: a player's app hosts the room on an
embedded room server (`engine/session/hostrelay.c`, `--host-room`), others join it (`--join - --relay
HOST[:PORT]`), and two peers can also play over direct UDP (`--direct`). Every peer builds the match's
immutable `MatchAssets` from its own copy of the games (the user's own already-extracted files) and the
handshake checks that the copies agree. Each game presents its fighters with its own art and models; fighters
of different games can share one match (§3.7).

Contents:
- 1. The rollback foundations (the protocol, transports, synced UI and replays this design is built on)
- 2. The World's rollback readiness (what makes a memcpy snapshot work; sizes and budget)
- 3. The frontend
  - 3.1 Architecture
  - 3.2 Input format
  - 3.3 Rollback and the game modules; the oracle
  - 3.4 Reused pieces
  - 3.5 Rendering
  - 3.6 Unified portraits and character renders
  - 3.7 Mixed-game matches
  - 3.8 Milestones
  - 3.9 Local input and latency
  - 3.10 The shell and the session flow
  - 3.11 Spectators and late joiners
  - 3.12 UI themes, the stage select and the party popups
  - 3.13 The character select
  - 3.14 Video in the UI themes
  - 3.15 (mod packs: not in this build)
  - 3.16 The stage and music inventory, and picks.toml
  - 3.17 Smash 4 Omega stages and Ultimate Battlefield
  - 3.18 Costume recolour: texture labels and the themes' [[costume]] rules
  - 3.19 The menus' sounds (ui_sounds.toml)
  - 3.20 Playtest diagnostics: logs, recordings, desync dumps, reports
  - 3.21 Attribution cards (credits)
  - 3.22 The specials table
- 4. Decisions (the standing rules)
- 5. Later features

## 1. The rollback foundations

The netplay design comes from slosh, the project smashengine grew out of; its protocol was ported nearly
as-is. This section states the model the code implements.

### 1.1 Rollback model

- **Inputs only, full mesh, no authority.** "Host" means slot 0 and the room's owner, nothing more.
- **Input delay** is a symmetric constant (`NET_DEFAULT_DELAY` 2). The input stamped while simulating tick T is
  for T+delay; the first ticks are neutral by convention and never sent.
- **Prediction** repeats the last confirmed frame. Frames are integers (`PadFrame`, §3.2), so a prediction
  compares exactly; prediction is local and never crosses the wire.
- **Rollback only on a real misprediction.** A `used` ring records what the sim consumed; an arriving frame
  that matches it costs nothing. The earliest contradicted tick is restored from the snapshot ring and the
  session resimulates forward.
- **Depth cap** (`NET_DEFAULT_MAX_PREDICT` 8): the session stalls rather than predicting deeper, so the restore
  target is always in the 16-slot ring (`SNAP_DEFAULT_SLOTS`).
- **No NACKs.** Every packet carries the sender's frames from the receiver's last ack forward, up to
  `NET_SEND_WINDOW` (16); a sender never stamps a frame outside the window, so any loss heals with the next packet.
- **Desync detection:** FNV-1a 64 over the saved state of a *confirmed* tick (confirmed snapshots are never
  resimulated). Every packet carries the newest (tick, checksum); a mismatch latches `desynced` and logs loudly.
  The tests' mutation runs (one peer corrupts an input) must trip the latch on both sides.
- **Several players per machine:** a machine owns a set of streams, and acks are per (peer, stream).
- **Cosmetics under rollback:** effects and sounds are keyed by (tick, entity, seq), confirmed when a resim
  re-emits them and cancelled when it doesn't, so a predicted-then-wrong hit spark or sound never fires twice
  (§3.3 rule 3, §3.8 "Sound").
- **Time sync:** a peer running ahead of the slowest link drops or stretches frames so rollbacks stay symmetric
  instead of stalling (`net_sync_ahead_q`).

### 1.2 Transports

- **The transport seam** (`engine/session/netsock.h`) is "a datagram pipe to one destination"; the UDP
  implementation is `netsock_udp.c`.
- **Envelope** (`relay_wire.[ch]`): a 12-byte header (magic, version, kind, destination, flags, room) in front of a
  bare protocol packet. The room server routes on the envelope and never parses the payload; a direct datagram is
  a bare packet. Payloads stay under `NET_MAX_PACKET` (512 B).
- **Rooms** run on the hosting player's app (`hostrelay.[ch]`, UDP port 43434 by default); joiners reach it through
  `relay_client.[ch]`.

### 1.3 Streams, lanes and controllers

A stream is on the wire and lives in net state (not snapshotted); a lane is a fighter in the sim; a controller is
hardware. Unoccupied streams are authoritative-neutral. Admitting a stream (`session_admit`) happens at an agreed
tick on every peer; during a match the stream set is frozen. The lobby is part of the sim: the character select
runs as synced state, and the handoff from the select screen to a match is a pure function of (state, content),
called inside the resim loop, so a start on a predicted tick rolls back cleanly.

### 1.4 The rollback UI

Two layers.

**Synced surfaces** (the character select, stage select, results, pause) follow four invariants:
1. They are immediate mode inside the tick.
2. The only snapshotted UI state is declared, fixed-capacity menu state: cursors, picks, ready flags, grab
   ownership and press-edge history.
3. They emit a flat, pointer-free **draw list** (`engine/render/uidl.h`) in an abstract UI space. The draw list is
   regenerated every tick and every resim and never snapshotted.
4. There is no glyph measurement in the sim: text is a position and a height.

Cursors are driven by the input stream, so picks and readies roll back and resync like any other input; conflicts
between pointers resolve by player index.

**Local surfaces** (the shell's own screens, settings, the ImGui inspector on F3) may read sim state and never write
it. The one exception is the lab: a committed parameter value enters the sim as a tick-stamped input event, never
by a direct write (research/ui/modes_and_transitions.md).

### 1.5 Replays

- Replays record inputs, not state, plus a checksum per tick (`engine/session/replay.[ch]`).
- **Record at confirmation, never at simulation**: the recorder hangs off the confirmed-checksum walk, so
  predicted frames can't leak in and it needs no rollback handling.
- Tick 0 is rebuilt from the header and checked against the recorded tick-0 checksum, which turns "content changed
  under the log" into a clear error.
- `--replay` is a headless, unpaced loop that names the first diverging tick.

### 1.6 The render seam

The app runs on SDL3's main-callback loop. Rendering goes through a thin seam (`engine/render/gfx.[ch]`) with two
backends split by file: SDL_GPU (`gfx_gpu.c`, `mesh_gpu.c`, ...; the default where it is built) and GL 3.3
(`gfx_gl.c`, `mesh_gl.c`, ...). Debug draw geometry and the UI draw list are shared; only the GPU half is per
backend (§3.4 "SDL_GPU").

### 1.7 Testing rules

- **The protocol has no transport.** The tests drive the real `net.c` over an in-memory channel with loss, jitter
  and duplication, so the proof covers what ships.
- **Confirmed-tick hooks** carry recording, checksums and commits.
- **Every harness has a negative control** (a mutation that must make it fail): tests have passed while the code
  was broken often enough that a harness without one is not trusted.
- Stream admission and ack bootstrap are where meshes deadlock; a refusal by a non-requesting peer is a desync.

## 2. The World's rollback readiness

### 2.1 What makes a memcpy snapshot work

- The World is one fixed-size POD (`sm_world.h`): an inline array of `SM_MAX_ENTITIES` (32) entities, no heap, the
  RNG streams inside it. `world_init`/`world_spawn` memset, so padding starts at zero.
- Cross-entity references are handles ((slot, generation) where they must survive a rollback). Read-only data is
  named by integer handles into `MatchAssets` (`GameId`, `CharId`, `ClipId`, `ScriptId`), never by pointer, so the
  World is position-independent and its bytes compare across machines.
- `game_ext` inside `Entity` stays POD with no pointers.
- f32 with `-ffp-contract=off` and no libm in sim paths.
- `rng_gameplay` and `rng_cosmetic` are separate streams, so a cosmetic draw during a resim can't shift gameplay.
- The oracle lives in the step context, not the World, and is NULL in live play.

### 2.2 What netplay requires of the World

| # | Requirement | Why | How it is met |
|---|---|---|---|
| 1 | **No raw pointers in snapshot state** | A byte checksum would include pointer values, which differ per machine (ASLR/PIE), and it would rule out state on disk and diffing two peers' states. | Small integer handles into per-match tables every peer builds identically from the match descriptor, resolved through `MatchAssets` (`engine/core/sm_assets.h`); the oracle is in the step context. |
| 2 | **No loading in the sim** | A lazy decode inside a resim causes a hitch, and nothing in the sim loop may load. | A **`MatchAssets` build at match setup** loads every fighter's clips and scripts, the stage and params into immutable tables before tick 0. The same step produces the content hash for the handshake. |
| 3 | **Mutable stage state inside the World** | Moving platforms and hazards outside the snapshot wouldn't roll back. | `Stage` is immutable geometry in `MatchAssets`; its moving parts are `StageState` inside `World`. |
| 4 | **A rollback discipline for game modules** | A sim-path `static` would break resimulation silently. | The contract in §3.3, and a restore-and-resim test per game module. |

`DataArena` (imported game data, read-only after load) belongs to `MatchAssets` and stays outside the snapshot.

### 2.3 Snapshot size and budget

The session snapshots `FsState` plus the World up to `FSESSION_ENTITY_CAP` entities, fixed for the whole session:
`FSESSION_FIGHTER_SLOTS` (two bodies per player) plus `FSESSION_ITEM_SLOTS` (24), which together fill the World's
32 slots (`fsession.h`). Each slot is a whole `Entity` in every snapshot (the pose holds `SM_MAX_BONES` 200 bones,
which Ultimate's skeletons need). With the current headers (arm64) an `Entity` is about 29 KB and the World about
977 KB, so the 16-slot ring is about 16 MB.

- Why 24 item slots: Melee has no cap on fighter articles, so the pool is sized from the moves. Four Sheiks throwing
  a full charge of six needles each is the worst case. A spawn with no free slot is dropped with a one-time warning
  (`melee: no entity slot`), which `frontend_melee_items` fails on.
- Costs: a save is a hot-cache memcpy (microseconds); the checksum hashes the saved bytes once per confirmed tick.
  The worst rollback frame (one restore, 9 steps, 9 saves, one checksum at depth 8) measures well under a
  millisecond for Smash 4 or Ultimate at the cap (`sm_harness.c`).
- If the size ever matters, the cheap fixes are an item entity without a `Pose` or saving only up to `nentities`
  plus the slots' generations; neither is needed.

## 3. The frontend

### 3.1 Architecture

```
engine/frontend/app/   SDL3 app: window, input devices, render, the shell, audio, netplay driver
engine/frontend/       FSession (the rolled-back session), MatchAssets cache, game library, UI surfaces, tools
engine/session/        Session: snapshot ring, net protocol, room server and client, replays
engine/core/, games/   World + GameModules (they obey the rollback contract and know nothing of netplay)
```

- **The session is the unit that rolls back, not the World.** `FsState` (tick, phase, menus, `MatchDesc`;
  padding-free) plus the `Sim`'s World is the `SessionSimIface`, so the character select, stage select, pause and
  match all roll back. During the select screens the World is idle; at a match start it is rebuilt from the
  descriptor.
- **`MatchDesc`** is small and pointer-free:
  - game and character per slot (canonical fighter id §3.6 plus game id and costume);
  - stage (game, stage id);
  - rules and seed, including the `tiebreak` rule (who wins a same-frame tie: random by default, or port order; the
    select screen's TIES toggle; research/port_priority.md) and the cross-game rules (§3.7);
  - per-slot input options (§3.2).
- **`MatchAssets`** is built from the `MatchDesc` plus the local cache (`assetcache.[ch]`, keyed by stage and
  distinct fighters). It is immutable, never snapshotted, and hashed. Peers exchange the hash with a build id
  (`NETPLAY_BUILD_ID`), because each player imports from their own copy of the games and must end up with identical
  data. No peer ever sends another its game data.
- **World/GameModule/core** get no netplay code. The session calls the step and memcpys the state.
- **Tick order:**
  1. pump packets;
  2. resim if needed;
  3. stamp local input;
  4. send, always;
  5. advance;
  6. run the confirmed walk (checksum, recorder, commits).

### 3.2 Input format

- **Canonical pad on the wire.** Each frame is `PadFrame { s8 sx, sy, cx, cy; u8 l, r; u16 buttons; }`, 8 bytes: a
  GameCube-superset pad, integers only, so comparing a prediction is an exact `memcmp`. Buttons: A B X Y Z L R
  Start, D-pad ×4, and spare bits (N64 C-buttons, later consoles' buttons). A GameCube controller goes out as the
  console's own `PADStatus` (origin-relative, the triggers' real click bits), §3.9.
- **Local remapping happens before the wire.** Each device is first read into the canonical (GameCube) pad; then
  the local part of its layout (the device's controller name's layout for its type, §3.10 "Controller names":
  button → action for the game of the stream's fighter, the stick deadzone; `ctlmap.[ch]`, applied in `input.c` per
  device before a stream's devices merge, edited on the controls screen) rewrites that frame, and the result is what
  goes on the wire. Actions: attack A, special B, jump X, shield the L trigger (click and full travel), grab Z
  (SSB64: the N64 R on its classic layout), taunt D-pad up, smash a press-edge macro (stick along its axis + A),
  none. Melee's light shield off lives in the same layer (`gcpad_light_shield_off` in `ctlmap_apply`): a trigger
  travel Melee reads as pressed goes out as full travel. Controller profiles and hardware calibration never enter the
  sim. research/ui/controls_plan.md §4.2.
- **Game interpretation happens after the wire, inside the sim.** Each fighter's `GameModule` converts `PadFrame`
  into its native `InputRaw` with `input_from_pad(pad, opts, out)` (integer math, deterministic), then runs its own
  input policy (ARCHITECTURE §4.1). `opts` is the port's `SmInputOpts` (NULL or all zero = the game's own). For
  SSB64 that means scaling the stick to ±80 and mapping the buttons by the player's layout (GameCube by default, or
  the classic N64 one) and the C-stick mode. What needs the previous tick (SSB64's C-stick smash edge, the C-stick
  modes of the later games) is the game's input stage, which reads the fighter's options with
  `sm_entity_input_opts`.
- **A per-player choice that changes sim input is synced** in the descriptor as `MatchSlot.input` (`SmInputOpts`,
  `engine/core/sm_inopts.h`): the player's controls profile (`engine/frontend/ctlprofile.h`) resolved for their
  fighter's game, with the room's rules over it. Examples: SSB64's layout and C-stick mode, C-stick smash hold, tap
  jump, buffers, Melee's UCF. Pure device remaps stay local. research/ui/controls_plan.md §6.
  - A param pack can take a controller option over (its `[controls]` section, data/README.md "packs/"; `pm_lite`
    takes the buffer): at the match start each Brawl slot's buffer becomes the pack's (`SmInputOpts.pack_buffer`,
    `fsession_slot_apply_pack`), after the room's buffer rule, which still wins (controls_plan.md §4.3.1).
  - **Input delay**: `SmInputOpts.delay` (0..10 ticks, profile key `delay`, per game, default OFF) delays one
    player's fighter input, for players used to Smash 4's and Ultimate's console lag; a CPU's is 0 and the room has no
    rule over it (`sm_inrule_own`). The sim applies it in one place for all five games: `sim_step_pads`
    (`engine/core/sm_sim.c`) writes the pad into the port's ring `World.indelay` and hands the fighter the one from
    `delay` ticks before. The ring is sim state, so snapshots, rollback and replays carry the pads in flight; menus and
    the shell never go through it. Tests: `frontend_indelay`, `frontend_inopts`, `frontend_ctlmap`,
    `frontend_ctlprofile`.
  - Which profile: the port's default, or the one the player picks over the select screen (§3.10 "The select
    screen's controls").
  - **Lock-in timing**: a change goes out a piece a tick as `PAD_SYS_OPTS` frames on the player's own stream, each
    saying whether more follow (`FS_OPT_MORE`, `FS_OPT_DONE`); the session marks the stream pending
    (`RoomState.opts_pending`) and the select screen holds START while a joined human is pending
    (`fsession_opts_pending`). So a match started on the tick a profile changed still copies all of it.
  - Melee's UCF (`engine/games/melee/melee_ucf.c`, controls_plan.md §4.2.1) is on by default; the trace harnesses pin
    it off (`sm_inopts_pin_recorded`) so every trace stays vanilla.
  - Smash 4 reads the buffer (`sm4sh_cmd_life`) and tap jump; Ultimate the buffer frames, the hold buffer and the
    short-hop macro (`pad_commands`, ult_game.c); the C-stick mode and smash hold of Melee, Brawl, Smash 4 and
    Ultimate are read in each game's input stage (`sm_cstick_button`, sm_sim.h). controls_plan.md §3, §4.4, §4.5.
- **Options read in a game's input stage** where they need the fighter's state: Ultimate's tap jump, stick
  sensitivity and A + B smash (ult_game.c), Smash 4's A + B smash (sm4sh_game.c); controls_plan.md "A + B smash, tap
  jump and stick sensitivity".
- **In mixed matches** each fighter runs its own game's policy over the same `PadFrame`, so a Melee Fox and an SSB64
  Pikachu read the same pad differently, as DESIGN §2 wants.

### 3.3 Rollback and the game modules; the oracle

**Rollback contract** for core and every game module (ARCHITECTURE §2.1):
1. All mutable sim state lives in `World`: no `static` or global mutable state in sim paths, and `game_ext` stays
   POD.
2. No I/O or allocation inside the step. Assets come from `MatchAssets` by handle.
3. Cosmetic output (effects, sound, rumble, from script thread 1 and `rng_cosmetic`) is emitted as **events keyed by
   (tick, entity, seq)** into a presentation queue outside the World (`engine/audio/au_fx.c`): confirmed on
   re-emit, cancelled if a resim doesn't vouch for it.
4. No reading of the snapshot ring or any history outside `World`.
5. Gameplay randomness only through `rng_gameplay`, seeded from `MatchDesc.seed`.

- **The oracle doesn't exist in live play**: it is a step-context argument the session passes as NULL; trace tests
  pass their source.
- **The trace suite doubles as a rollback test**: scenarios rerun with restore-and-resim injected must produce
  byte-identical output.
- **Defaults:** input delay 2, max prediction 8, ring 16, plus time sync (§1.1).

### 3.4 Reused pieces

| Piece | Where it lives | Notes |
|---|---|---|
| Net protocol | `engine/session/net.[ch]` | The protocol with `PadFrame` (8 B, prediction by plain repeat), occupancy, admission, listener mode and per-(peer, stream) acks; its own magic. |
| In-memory channel, net tests, mutation runs | `engine/session/tests/` | The most valuable part. |
| Snapshot ring | `engine/session/snap.[ch]` | Copies the session's state. |
| Envelope | `engine/session/relay_wire.[ch]` | Used by the embedded room server. |
| UDP transport | `engine/session/netsock_udp.c` | |
| Effect lifetimes | `engine/audio/au_fx.c` | **Effect lifetimes**: the cosmetic event queue (§3.3, §3.8 "Sound"); the visual effects share it (§3.5 "Visual effects"). |
| Recording and replay | `engine/session/replay.[ch]` | The header carries the descriptor and the `MatchAssets` hash. |
| Main loop | `engine/frontend/app/main.c` | Same tick sequence and main-callback model, split into app modules (shell, net pump, render, input). |
| gfx seam, debug draw, UI rasterizer | `engine/render/` | **SDL_GPU**: the default backend (`gfx_gpu.c`, shaders GLSL → SPIR-V → MSL; docs/sdl_gpu_port.md); built when CMake finds glslang and SPIRV-Cross (`SM_GPU`), `SM_GFX=gl` or a build without it uses the GL 3.3 backend. |
| Synced UI substrate | `engine/frontend/ui/` | In C, keeping the four invariants (§1.4) and the draw-list format. |
| ImGui inspector | `engine/frontend/app/imgui_ui.*` | Read-only, with rewind through the ring (F2, local play only) and a net panel. |

Models come from per-game importers (§3.5).

### 3.5 Rendering

- **Debug shapes** (F4, a local setting) draw through `ddraw` in canonical units (`GameModule.unit_scale`): stage
  lines coloured by kind and flags, blast zones and the camera rect, the collision diamond and ledge probe, the
  skeleton (`GameModule.bones`), hurtboxes, swept hitboxes, grab boxes and shields, articles in the owner's port
  colour. Over the models, or the whole picture when a match has no models.
- **The camera:** each game's match camera where it is built (Melee's, Brawl's controller for Brawl, Smash 4 and
  Ultimate stages, SSB64's), else a follow-all debug framing; F7 toggles the game camera locally, `--debug-camera`
  forces the debug one. The camera's smoothing is presentation state outside the session: stepped once per
  displayed tick after the session advanced, never inside a resim, so a rollback's correction is absorbed by the
  smoothing instead of making the view jump.
- **Models** are render-side importers into a shared **render model** (`engine/render/rmodel.h`: skinned meshes,
  materials, decoded textures), posed from the World's bone matrices; the sim computes bones and the renderer only
  reads them. Rendering data never enters the World or a snapshot.
  - SSB64: F3DEX2 display lists, N64 texture formats (`ssb64_gbi.c`, `ssb64_model.c`; M5);
  - Melee: HSD JObj/DObj/PObj/MObj and GX textures (`melee_hsd.c`, `melee_model.c`; M6);
  - Brawl: BRRES MDL0 and TEX0 (`brawl_mdl0.c`, `brawl_model.c`; M6b);
  - Smash 4: NUD/NUT/VBN and GX2-tiled BC textures (`sm4sh_nud.c`, `sm4sh_model.c`; M6c);
  - Ultimate: NUMDLB/NUMSHB/NUMATB and NUTEXB (`ult_mdl.c`, `ult_tex.c`, `ult_model.c`; M6d).
  The texture decoders are shared with the portrait pipeline (§3.6).
- **Cache** (ARCHITECTURE §3.1). Imports go through the persistent import cache where that measurably pays:
  Brawl's stage collision and every game's select-screen art. Decoded models are not cached: with their sources
  cached they decode faster than their bigger decoded form reads back. `smcache prewarm` fills the cache; `smcache
  bench` measures it.
- **Async import** (`engine/frontend/app/importer.[ch]`, `importq.[ch]`, `assetjobs.[ch]`, models.c). Fighter
  imports take milliseconds to tens of milliseconds (Ultimate's most: BC7 decoded on the CPU), so they run on two
  importer threads; the main thread only uploads, a strip of texture rows at a time within ~3 ms a frame, and draws a
  placeholder (the art, the name box) until the model is ready.
  - *Threads.* Every game's importer state is guarded by that game's lock (`sm_lock.h`); the job table never runs two
    jobs of one game at once, so no importer had to become reentrant, and different games import in parallel. The
    main thread never waits on a lock: its own small imports (SSB64's and Melee's outside the select screen, Melee's
    sound banks, Ultimate's lazily loaded match motions) only try their game's lock. Checked under ThreadSanitizer
    (`csspanelshot --stress`).
  - *Prefetch.* A hovered fighter's costume first, then, once the cursor rests 20 frames, its other costumes; a
    costume just cycled to; once every joined player is locked in, the match's fighters, stage and MatchAssets.
    Requests nobody repeats for 10 frames are dropped before they start.
  - *Match start* goes through the same path: MatchAssets are built on an importer thread (same bytes, same hash), and
    the last LOADING tick holds until the assets and the match's models are ready.
  - *LRU.* Models live in RAM and on the GPU up to a byte budget (settings `model_cache_mb`, default 384); past it the
    least recently drawn go, never one drawn in the last two seconds.
  - `csspanelshot --measure` measures hover-to-visible and frame times; `SM_PERF=1` logs the worst frame and the
    importer's state every second.
  - *Load time* (docs/PLAYTEST.md §12): every match start logs `load: match start N ms after the process started |
    phase +ms, ...` (`loadtrace.h`; `SM_LOADTRACE=1` prints each phase as it happens). Ultimate's extraction cache
    keeps the files the archive lacks across processes (`ult_fs.c`), the effects and sound adapters wait for a busy
    game lock without blocking the main thread, and Ultimate's status modules load during LOADING
    (`ult_lua_prewarm`).

- **Game library** (`engine/frontend/library.[ch]`, `libdetect.c`, `ultprep.[ch]`, `cxchg.[ch]`, `app/libjobs.[ch]`,
  `tools/smlibrary.c`). The backend of the shell's library panel (§3.10: drag a game in to import it). `library.h`
  has the shell's seam (`library_list`, `library_import`, `library_poll`, `LibraryEntry`: one entry per game, its
  best source or a placeholder) and the backend (`LibrarySource`, `library_add`, `library_remove`,
  `library_fighters`, detection, jobs).
  - *Sources.* A persistent list of paths (`library.txt` in the per-user pref directory; everything detected again
    at start). One OK source per game is active; the library is `gamedata`'s default source when no flag (`--rom`,
    `--iso`, `--brawl-iso`, `--sm4sh-wua`, `--ult-arc`) or variable names one (`gamedata_origin`).
  - *Detection by content* (`library_detect`): N64 ROMs in z64/v64/n64 order (US 1.0 only; other regions and resized
    ROMs are named); GameCube/Wii headers (Melee NTSC 1.02; 1.00/1.01 overridable, PAL/JP not; Brawl read from an
    extracted game folder, sys/ + files/, RSBE01 rev 2, rev 0/1 overridable); disc containers (RVZ/WIA/WBFS/CISO/GCZ,
    NKit) are named with a hint that the engine reads an extracted folder; Wii U disc images are named but not read
    (the engine reads a Cemu `.wua` or extracted title folders: base v16 alone says "needs update 1.1.7 (v304)", EU/JP
    overridable); Ultimate's data.arc or its romfs folder (fingerprints of known-good 13.0.x copies, then the exefs
    build id; an unknown one is tried anyway, its card warning "an unverified version", and the checks past detection
    (the kind table, the fighters loading) leave it out if it doesn't fit); Switch packages are named as a form the engine doesn't read (it reads the
    user's already-extracted romfs). Every unusable source carries a message and a hint. A dropped folder that isn't
    a game is searched one level deep.
  - *Import jobs* run on the importer (`SM_LOCK_LIBRARY_JOBS`; `library_pump` publishes on the main thread): detect,
    Ultimate's first-run preparation, open the game under its lock (`gamedata_open_game`), build its content part
    (`session_content_part_load`).
  - *Ultimate's preparation* (`ultprep.c`): the label lists (names only, no game data) are copied from the app's
    `data/ultimate_labels` into `<cache>/ultimate/labels` (§5 "Ultimate's label lists ship with the app"), then
    `ultx acmd <data.arc> <labels> <acmd>` (the Rust tool in `tools/import/ultimate`) writes every module's move
    scripts in seconds. A `.source` stamp (the archive's fingerprint, the extractor's version) keys the output.
  - *Per-fighter availability.* Content is assembled from per-game parts (`session_content_part_load`,
    `session_content_assemble`): each fighter carries `avail`, and a fighter a copy lacks gets no cell instead of the
    game failing.
  - *Netplay content negotiation* (`cxchg.h`, "SMCX"): before the session, rounds of an all-to-all exchange agree on
    the content: (A) each peer's summary (games, available fighter kinds, stages), intersected, each peer assembling
    the content from its own parts through that filter; (B) each game's reference MatchAssets hash: a game whose
    copies differ is left out with a note instead of refusing the connection; (C) the agreed table's hash. The games
    a room offers are fixed when it is made or joined; a game imported later is for the next room.
  - *Applying a change* locally (`fsession_schedule_content`, `libjobs_frame`): `FsState.content_epoch` says which
    content a state runs on; a change takes effect at the first tick on the select screen (never in a match),
    remapping the menus by canonical fighter (`session_menus_remap`); a restore across it resimulates on the old
    content.
  - Tests: `frontend_library` (synthetic headers of every kind, persistence, intersection, a deferred change
    resimulated identically, the exchange under loss). `smlibrary detect|import|list` is the command line.
  - Known gaps: a source replacing an already-open game waits for a restart; SSB64 models need the ROM at start.

- **Visual effects** (`engine/fx/`, `engine/render/vfx_gl.c` and `vfx_gpu.c`, `engine/frontend/app/effects.c`).
  - *Events.* The sim emits effects as cosmetic events (ARCHITECTURE §2.1 rule 3) where the game's code spawns them.
    Emitting reads sim state and nothing else: no RNG draw, no write; with no sink it returns at once.
  - *Rollback* (`vfx.h`): the audio layer's `FxQueue` keys and confirms the events; an adapter (`VfxGame`, one per
    game) spawns on a new key, keeps running on a re-emission (compared by the effect's identity, so a spark moved by
    a hair isn't restarted), fades out on a cancel. Effects live on the display clock: one step per session tick shown,
    never in a resimulation; one spawned for a tick already passed is fast-forwarded by its age. The session fans its
    presentation hooks out to both presenters (`FSESSION_PRESENT_AUDIO`, `_VISUAL`).
  - *Drawing* (`vfx_draw.h`): adapters fill a draw list of triangle batches (world-space vertices, prim and env
    colours, blending, a GX-style alpha test, depth state, wrap and filter) and model draws, drawn after the opaque
    scene in list order with the scene's own camera (`models_scene_camera`; model effects 6 units toward the viewer,
    `VfxView.model_zbias`). Adding a game is a `VfxGame` plus, if it has particles, a producer of these batches.
  - *Melee* (`melee_vfx.c`, `melee_ptcl.c`, `melee_effect.c`): the effect banks, the gfx id dispatch generated from
    the decomp (`tools/melee_efx_gen.py` → `gen/melee_efx_table.h`), model effects, the sword trail and the HSD
    particle system. `meleefxshot` draws a scenario at chosen ticks (`MFX_CLOSE=entity,dist,dy` for a close-up);
    `tools/fxcompare.py` sets it beside the emulator's frames.
  - *SSB64* (`ssb64_effect.[ch]`, `ssb64_vfx.c`, `ssb64_ptcl.c`, `gen/ssb64_efx_table.h`): the scripts' effect ops, the
    code sites' efManager effects and the ROM's particle banks. Its effects draw from the presentation's RNG, not the
    gameplay one the game uses (divergence `ssb64.vfx.rng`). `SSB64_VFX_LOG=1` lists events;
    `tools/ssb64fx_compare.sh` compares `ssb64fxshot` with the emulator on `tests/ssb64/fx_*.txt`.
  - *House effects* (`engine/fx/vfx_house.[ch]`): a shared set for the games whose own effect files aren't read (Brawl,
    Smash 4, Ultimate). The house reads the World after each step and feeds cosmetic events of its own
    (`VFX_HOUSE_GAME`) through the same queue, so they confirm, restart or fade under rollback like the sim's.
- **Articles' models**: SSB64's weapons from the ROM's display lists (`ssb64_wpmodel.[ch]`; docs/porting/ssb64.md
  "Effects, screen shake and the match start"); Melee's items from their article model; Smash 4's and Ultimate's
  weapons from their own folders (`sm4sh_artmodel.[ch]`, models.c `sm4sh_draw_articles`, `ult_draw_articles`;
  Ultimate's template shots take their special's article, `kUltShotArticle`). A weapon without a mesh stays in the
  debug shapes. Presentation only. `--demo-shoot n|s|hi|lw` has P1 fire a special every 50 ticks.
- **Fighter shadows**: each game's own where built (§5 "Fighter shadows, each game's own"); a soft disc otherwise
  (models.c `shadows_draw`).
- **Graphics for SSB64, Brawl, Smash 4 and Ultimate** ("decent", not faithful):
  - *Stage animation* render-side on the stage clock, a pure function of the World on display (`brawl_stage_eval`,
    `ssb64_stage_eval`, `sm4sh_stage_eval`; research/brawl/stages.md).
  - *Lights and fog* from each game's data where imported (Brawl's SCN0, Smash 4's `light.bin`, Ultimate's light sets,
    probes and LUT; research/sm4sh/graphics.md, research/ultimate/graphics.md).
  - *One lighting for every game's fighters on any stage* (`FighterScene`, `guest_view`, `n64_guest`): guests take the
    host stage's strongest lights at their own game's brightness.
  - *Materials*: Brawl's GX channels (claim `brawl.model.gx-channel`); Smash 4 and Ultimate lit per pixel (`RM_PIXEL`;
    claims `ult.model.pbr`, `sm4sh.model.shading`).
  - Known gaps: Brawl's indirect TEV and stage modules' logic, the later games' own effect files, Ultimate's stage
    motions, fighters' material animations.

#### Headless runs (screenshots, bakes, comparisons)

A run that only makes pictures never shows a window or takes the keyboard focus:
- **`--headless`**, implied by `--screenshot` and `--shot-at` unless **`--show`** is given: before `SDL_Init` the app
  sets `SDL_HINT_MAC_BACKGROUND_APP` and `SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN=0`, creates its window hidden, and draws
  every frame into an offscreen framebuffer (`gfx_set_offscreen`) at the size the window's drawable would have; the
  screenshot is read back from it. A hidden window's own framebuffer is undefined on macOS, so code that returns to
  "the screen" binds `gfx_gl_screen_fbo`, never 0. The studios' screenshot paths and the shell go through the same
  loop; `portraitbake` is always headless. Headless and `--show` frames match except for rounding on a fraction of a
  percent of the pixels.
- **Window resizes**: nothing listens for resize events; every frame takes its size from `gfx_frame_begin`, and each
  frame starts with no mesh viewport (`mesh_viewport_forget`), so no draw lands in the old size's rectangle.
  Presentation only. `--shell-nav "resize:WxH"` resizes a headless run.
- **Mip chains**: a model texture carries the file's own mip levels (`RmTexture.levels`, `rm_chain_bytes`), and each
  draw says how its texture is minified (`RmDraw.mip`, `RmDraw.lod_bias`) from the game's own sampler (claims
  `ult.fmt.matl-sampler`, `sm4sh.model.tex-filter`, `brawl.model.texref-lod`, `melee.model.tobj-lod`). Nothing is
  generated where a file has no chain; SSB64's RDP LOD mode is not read. Both backends upload and sample every level.
  `$SM_NO_MIPS=1` reads level 0 alone; `$SM_MIP_CHECK=1` checks each chain against a box filter of the level above;
  `$SM_MIP_DUMP=DIR` writes the levels as PNGs.
- **Comparison hooks** (presentation only): `$SM_SHOT_IDLE` (a `--quick` screenshot's scripted inputs off),
  `$SM_NO_HUD`, `$SM_MATCH_CAMERA="ex,ey,ez,ax,ay,az,fovy"` (a fixed camera), `$SM_FIGHTERS_ONLY` (a mask of the
  fighters), `$SM_GFX_GAIN` (the Smash 4 / Ultimate stage lighting's gains).
- **The emulators** (`tools/emu_match.py --headless`, `tools/emu_bg.py`) run as background apps that never take
  focus.

- **Smash 4's match camera** (`engine/frontend/sm4cam.[ch]`, `engine/render/brawl_camera.[ch]`): Brawl's camera
  controller with Smash 4's stage block (`sm4_cam_stage`): 16:9, the view inside the LVD's camera range, the stage's
  `param/<Folder>_stprm.bin`, and subjects from fighter_param.bin's camera range; a KO'd fighter's subject is held
  where it was lost (claims `sm4sh.camera.*`). Another game's fighter gets matchcam.c's generic subject
  (`foreign_subjects`); `xgame_camera` checks every host. Presentation only. Divergences in
  research/sm4sh/divergences.toml `sm4sh.camera.*`.

### 3.6 Unified portraits and character renders

**How each game presents fighters.** Most games have one **character render** per fighter and crop it for the UI:

| Game | Select-screen cell | Selected-fighter area | Results |
|---|---|---|---|
| SSB64 | a small sprite (no character renders) | the 3D model, live with its select animation | 3D scene |
| Melee | a render | the character render | 3D scene |
| Brawl onward | a crop of the character render | the character render | 3D scene |

Stock icons are their own art in every game. Where each piece lives is recorded in `research/<game>/claims.toml`
(`*.art.*`).

**Identity manifest.** `data/fighters.toml` holds only ids, names and extraction recipes, no art:

```toml
[fighter.captain_falcon]
name = "Captain Falcon"
ssb64 = { kind = "captain" }       # nFTKind / cache name
melee = { kind = "captain" }       # kMeleeFighters name
brawl = { kind = "captain" }
sm4sh = { kind = "captain" }
ultimate = { kind = "captain" }    # ui_chara_captain
# (crops: data/css/portraits.toml, §3.13 "Portrait crops")

[fighter.sheik]      { forms_of = "zelda", melee = { kind = "seak" }, ... }
[fighter.ice_climbers] { melee = { kind = "popo", partner = "nana" }, ... }
[fighter.dark_samus] { echo_of = "samus", ultimate = { kind = "samusd" } }
```

- **Canonical ids** are English snake_case names; per-game internal names map through aliases (`seak`, `popo`,
  `koopa`, `purin`). Forms (Zelda/Sheik, Pyra/Mythra, Pokémon Trainer) and echoes are explicit fields.
- **The select screen keys its cells by canonical id**, so Fox is one cell with a game picker, not five cells.
- **Costume** is separate from identity: `(fighter, game, costume)`.
- Namespaced ids are resolved to indices once at load.

**Style.**
- **Each game's own art**, used the way that game uses it.
- **Results:** one generic victory screen from a pool for every game (§3.10 "The victory screen").
- **SSB64 has no renders,** so its panel shows the live model with its select animation.

**Character select: the live model** (models.c `css_scene`, `css_turntable`; ref: `mnPlayersVSFighterProcUpdate`,
`mnPlayersVSMakeFighter`, `mnPlayersVSUpdateFighter`). The selected-fighter panel of Brawl, Smash 4 and Ultimate shows
the live model of the current costume on SSB64's turntable: 2 degrees a frame while hovered, a new fighter or
costume keeps the rotation; once picked it spins at 20 a frame to the front, then poses. The pose is the fighter's own
up taunt facing right (Brawl subaction 0x1BC, Smash 4 `AppealHiR`/`AppealHi`, Ultimate `appeal_hi_r`; the body only),
then the wait loop, blended over 10 frames; if the up taunt leaves the panel's framing by more than a third, the side
taunt, then the down one. Framing fits the wait pose's measured extent so small and large fighters both fill the panel;
lighting is the game's match renderer's. The art is the placeholder while the model imports. Presentation only: the
state is render-side, keyed off the synced hover, lock and costume. Known gap: the second body of two-body fighters.

**Where assets live.** Everything goes under the import cache's root (ARCHITECTURE §3.1: `$SM_CACHE_DIR` or the
default cache directory):
- The art the synced surfaces draw is cached decoded, per piece (`<root>/<game>/art/*.smc`,
  `engine/frontend/import/ui_art.c`), keyed by the game image's fingerprint and the importer's art version.
- The model tools' `--png` dumps go under the root too, for inspection.

### 3.7 Mixed-game matches (DESIGN §5 step 6)

Designed in [research/crossgame.md](research/crossgame.md). The summary:
- **One World, several games.** The frame dispatches per entity. Fighters keep their own game's units, physics,
  input policy and states; the stage's game owns geometry, hazards, blast zones, respawn points and music. SSB64's
  1/30 scale is exact for stages and speeds; each fighter keeps its home size unless the SIZE rule normalises it.
  `MatchAssets` gets a scaled copy of the stage per unit system, and `EnvRules` splits into body rules (fighter's
  game) and stage hooks (stage's game).
- **Hits cross a boundary.** Same-game pairs run their own code. A cross-game hit leaves the attacker's game as an
  `XHit` (damage after staling, knockback values, a shared element, the direction) and the victim's game resolves it
  with its own knockback, hitstun, DI and shield rules; the victim's game also sets the attacker's hitlag, so the pair
  unfreezes together. Clanks are decided per side; grabs are driven by the grabber's game.
- **Verification**: a loopback mode (same-game hits sent through the boundary must leave every trace suite
  byte-identical), invariants on mixed scenarios, rollback fuzz, bot fuzz and golden replays.
- **Milestones:** M7a Melee vs Brawl, M7b all five games, M7c grabs and projectiles, M7d players with several bodies:
  all built. Items stay off in mixed matches (`frontend_xgame` checks that none appears).

**What M7a's frontend does** (with M7b and M7c, the current behaviour):
- *Select screen* (`css.c`): any mix of SSB64, Melee, Brawl, Smash 4 and Ultimate fighters runs; each panel's name bar
  carries its fighter's game badge. The stage strip offers every stage of every game (`mix_stage`), each labelled
  with its game, and the match's game is the picked stage's.
- *Cross-game rules* (research/crossgame.md §9): four toggles, shown when the content has several games: HITLAG
  (victim's game / longer), LEDGE (trump / exclusive), SIZE (home / normalised) and GRAB (grabber's game / grab wins /
  hit wins / both; `xg_grab_priority`). Path: `MenuState.xg` → `MatchDesc.xg` (in `FsState`, so every checksum covers
  it) → `World.rules.xg_*` in `begin_match`.
- *HUD* (`hud.c`, `hudgame.[ch]`): each player's panel (percent, stock icons, portrait, name plate) is drawn by its
  fighter's own game's HUD backend, whatever the stage's game; the stage's game keeps the shared parts (countdown, GO,
  timer, pause). A mixed row sits in the four-player layout, centred and spread to one pitch (`HG_MIX_PITCH`), so
  panels never overlap. A game with no backend or files keeps the placeholder panel. Presentation only.
  **The HUD fades under the fighters** (`hudgame_fade_update`): while any fighter's on-screen box (its placed
  hurtboxes' and collision diamond's bounds through the match camera) overlaps a panel's box, that panel eases to 30%
  opacity over 9 ticks and back once nothing overlaps; every game, the placeholder and the Subspace Emissary's enemy
  panels alike. A panel's box is the union of what its backend drew last frame. `$SM_HUD_FADE_DBG` draws the boxes.
  **The tags over the heads** (`hudgame_tag`): each fighter wears its own game's player tag where that game's backend
  has one (`HgDesc.tag`: `ult_tag`, `ssb64_tag`, `melee_tag`, `brawl_tag`, `sm4sh_tag`; claims `*.hud.tag`), with that
  game's show/hide timing (decomp citations in each file's header), else hud.c's text tag ("P1" / "CP1").
  `$SM_HUD_TAG_ALWAYS` draws every SSB64 / Melee tag (captures).
- *Camera*: the stage game's camera; a foreign fighter feeds it a generic box (its collision diamond in the stage's
  units plus a margin), held through a KO as a native fighter's is (research/crossgame.md §22.4; ctest
  `xgame_camera`).
- *Models*: each fighter is drawn by its own game's renderer, scaled to the stage's units (`models.c` `unit_view`,
  `sm_game_scale`), lit as §3.5 "One lighting".
- *Audio and effects*: events are routed by `SimEvent.game`; each game in the match gets its adapter.
- *Tools and tests*: `frontend_xgame` (the select screen through to the results, with rollback identity, including
  SSB64 against Ultimate on Brawl's Battlefield); app flags `--game2`, `--fighter2`, `--demo-fight`, `--stage-game
  G`; `smpeer --fight`, `--local --game2/--fighter2`, `--stage-game G`; `--replay` and `--local` count hits across
  games (`xhits=`).

### 3.8 Milestones

The frontend was built in these milestones; all are built. Each ended with something playable or a test that can
fail, and every harness has a negative control (§1.7). The entries say what each delivered and where it lives.

- **M0 — Rollback-ready World.** Handles instead of pointers (§2.2 #1), the oracle in a step context, the
  `MatchAssets` preload (§2.2 #2), the rollback contract in ARCHITECTURE, and a resim-injection run of the trace
  suites (§3.3).
- **M1 — Local play.** The SDL3 app, debug shapes, `PadFrame` from keyboard or pad. The ImGui inspector with F2
  rewind through the ring (local play only) and F5 pause / F6 step. Its focus camera (the inspector's "focus camera"
  section, or `--focus-cam PORT[:LON[:LAT[:DIST]]]`) puts a local perspective camera on one fighter in any game:
  longitude and latitude orbit it, distance and aim height are in the fighter's heights; right-drag orbits, the
  wheel zooms. Presentation only.
- **M2 — Rollback, no network.** `net.c` over the in-memory lossy channel: two in-process peers at 25% loss with
  jitter end byte-identical, and the mutation control fires on both.
- **M3 — Netplay.**
  - The rolled-back unit is `engine/frontend/fsession.[ch]` (§3.1, §2.3).
  - **Assets are a pure function of the descriptor, built outside the tick.** START latches the `MatchDesc` and
    enters LOADING for `FSESSION_LOAD_TICKS` (30: more than delay + prediction, so the descriptor's tick is confirmed
    before it binds). Each peer makes that match's `MatchAssets` present outside the tick; the last LOADING tick binds
    the `Sim` by lookup, and a snapshot load rebinds by the same lookup. The driver holds the session on the binding
    tick until the assets are present and agreed; a menu change only changes the key.
  - `engine/frontend/netplay.[ch]`: a room on the host's app (`--host-room [PORT]`) joined with `--join - --relay
    HOST[:PORT]` (`--password PW`), or direct UDP (`--direct :PORT` / `--direct HOST:PORT`). The handshake carries the
    build id and the content agreement (§3.5 "Game library"); each match also exchanges its `match_assets_hash`.
    Recording at confirmation (`--record`); artificial latency, jitter and loss for tests.
  - The net panel in the local overlay: ping, rollback depth and max, resim frames per second, frames ahead,
    confirmed tick, desync latch.
  - `engine/frontend/tools/netplay_e2e.sh`: two `smpeer`s (the real FSession and driver, scripted by `bot.c`) in a
    room the host's smpeer runs on loopback with 40 ± 30 ms and 5% loss: per game two rounds on two stages and a replay,
    direct UDP, the multi-body and specials runs, the cross-game runs and a mutation control per game. Every confirmed
    tick's checksum must agree in the clean runs. `ONLY=a,b` picks runs.
- **M4 — Synced session UI.** The select screen, stage select, results and return as C synced surfaces; several
  players on one machine; the select screen's cells through the manifest (§3.6).
- **M5 — SSB64 models.** Render-side import (`ssb64_gbi.c`, `ssb64_model.c`, library `ssb64render`, kept out of the
  sim library): an F3DEX2 interpreter turns each joint's display list into the render model, with the RDP's
  two-cycle combiner, modes and TMEM texture loads; fighters per (fighter, costume), the parts the motion scripts
  switch replayed render-side (`ssb64_parts_at`); the stages' four `MPGroundDesc` layers animated on the stage clock
  (`ssb64_stage_eval`; the collision layer stays static as in the sim); the select-screen art (claims
  `ssb64.art.*`). Menus pose demo clips through the sim's skeleton code with no World (`ssb64_demo_pose`). Model and
  image commands are draw-list kinds (`UI_CMD_MODEL`, `UI_CMD_IMAGE`) the renderer resolves, so the draw list stays a
  pure function of synced state. Results are a synced phase (`SESSION_RESULTS`: places, KO credit, falls and
  self-destructs in `FsState.stats`, rolled back; `frontend_results`). Tool: `ssb64modeltool --png DIR`.
- **M6 — Melee in the frontend.** Content is every game whose data opens (`gamedata.[ch]`, `--games`):
  `SessionContent` holds (game, kind) roster entries, cells keyed by canonical id, and stages per game; the game
  picker is per player (`MenuState.game[]`). Render side (library `meleerender`: `melee_hsd.c`, `melee_model.c`, GX
  textures in `engine/render/gxtex.c`): the HSD joint tree, envelope skinning (`RmSkin`), materials as a TEV-like
  stage program (`RM_STAGED`), visibility from `FtPartsDesc` and the scripts (`melee_parts_at`), an HSD animation
  player (`hsd_anim_*`), every map GObj in the game's draw passes with the stages' presentation logic render-side
  (`melee_stagegfx.c`, `MeleeStageRt`: a pure function of the World with its own seeded generator), GX lights and fog
  from the stage's data (claims `melee.art.*`, `melee.model.*`). **Melee's match camera**
  (`engine/render/melee_camera.[ch]`, fed by `engine/frontend/matchcam.[ch]`) follows cm/camera.c and ft/ftcamera.c
  from the stage's grGroundParam and each kind's ftData; verified with `meleecam` against the emulator's logged camera
  and `frontend_melee_camera` (divergences `melee.camera.*`). **Items**: Melee's projectiles are `SM_KIND_ARTICLE`
  entities (`melee_item.h`); a hit by an article scores for its owner (`fsession_attacker_port`, through `Link.owner`,
  which a reflect hands to the reflector); `frontend_melee_items`. Tools: `meleemodeltool`, `meleeshot`, `meleegfx`
  with `tools/melee_gfx.sh` and `tools/melee_gfx_compare.py` (scenarios in tests/melee_gfx/). Test: `frontend_melee`
  (game picker, a match through the Sim, results, restore-and-resim identity every tick with a flipped-input control).
- **M6b — Brawl in the frontend.** Content: an extracted game folder (`$BRAWL_ISO` / `--brawl-iso`). Input: the
  GameCube layout Brawl's `pad_input` reads (controls_plan.md §4.3). Render side (library `brawlrender`:
  `brawl_mdl0.c`, `brawl_model.c`): MDL0 bones and NodeMix blends, materials as `RM_STAGED` from the TEV setup,
  costumes in the select screen's order from the executable's table, visibility from the moveset and the subactions,
  every scenery model of the stage, the art (claims `brawl.model.*`, `brawl.art.*`). Tools: `brawlmodeltool`,
  `brawlshot`. Test: `frontend_brawl` (`--roster` sweeps every fighter in a scripted mirror match).
- **M6c — Smash 4 models and art, render side.** Library `sm4shrender` (`sm4sh_nud.c`, `sm4sh_model.c`; textures
  through `engine/render/bctex.c`: BC1-BC5 and the GX2 tiling): one entry function per asset
  (`sm4sh_fighter_model_import`, `sm4sh_stage_model_import`, `sm4sh_art_import`) returning a self-contained result;
  the art through `ui_art` keyed by `sm4sh_source()`; models aren't cached (§3.5 "Cache"). Meshes are cut into
  palette groups of at most `RM_MAX_BONES` slots; a mirroring placement turns the faces over (`MeshView.mirror`).
  Tools: `sm4shmodeltool`, `sm4shshot`; `render_bctex` checks the decoders.
- **M6e — Smash 4 in the frontend.** Content: the 1.1.7 `.wua` (`$SM4SH_WUA` / `--sm4sh-wua`). `GameModule.ko` lets
  the stock rules count the game's own Dead/Standby; a GameCube `input_from_pad` (claim `sm4sh.input.gc-pad`). Test:
  `frontend_sm4sh` (`--roster`, `--bench`).
- **M6f — Ultimate in the frontend.** Content: data.arc (`$ULT_ARC` / `--ult-arc`); the extraction tree, label lists
  and ACMD under the import cache's `ultimate/` (`$ULT_EXTRACT_DIR`, `$ULT_LABELS_DIR`, `$ULT_ACMD_DIR` override them);
  roster entries listed in `ult_fighters.h` and checked against the loader's table. The 1v1 multiplier is the sim's
  start-of-match rule. Test: `frontend_ultimate`.
- **M6d — Ultimate, render side.** Library `ultimaterender` (`ult_mdl.c`, `ult_tex.c`, `ult_model.c`; decoders
  `tegra_swizzle.c`, `bc7tex.c`, `bctex.c`): files through the module's loader (`ult_open`), one entry function per
  asset (`ult_model_import`, `ult_fighter_model_load`, `ult_stage_model_load`, `ult_art_load`), skinning up to 4
  bones (`RM_MAX_BONES` 8192), visibility from .numshexb and the motions' tracks (claim `ult.model.visibility`), art
  keyed by `ult_source()`. Poses from `ult_pose_world`. Tools: `ultmodeltool`, `ultshot`. Known gaps:
  expression-script visibility, texture mirroring, the Miis' bodies, the game's own effect files.
- **Sound** (research/survey/audio.md). Built:
  - The shared layer, `engine/audio/` (headless, no SDL; library `smaudio`):
    - `au_fx`: the cosmetic event queue over `SimEvent`. An event is keyed by (session tick, entity, per-entity seq).
      A new key spawns (the sound starts at once, predicted or not); a resim that re-emits it confirms it; a tick
      resimulated without it cancels it; `fx_finalize` marks everything up to the newest tick no rollback can reach as
      final (netplay: the confirmed tick; local play: every tick). Instances stay cancellable for 24 ticks (more than
      the prediction cap), then leave the queue while their sound plays on.
    - `au_mix`: voices over decoded PCM (resampled to 48 kHz), buses (effects, voices, music) under a master, pan
      (positional from the owner's screen x), pitch, a release envelope, cancel (2 ms: a misprediction) and a counted
      duck (a predicted stop: silent but in step, back if the stop is cancelled). Per-game plug-ins: `AuPolicy` (voice
      limit, who gives way) and tickers. One music stream (a pull decoder). Aux buses: effect chains a game runs live
      on its sounds (`au_voice_send`, `au_voice_dry_off`); see "The narrators' effects" in §3.10.
    - `au_aux` (the Wii SDK's AXFXReverbHi and AXFXDelay, FMOD Ex's Freeverb and echo), `au_dsp` (GC/Wii DSP ADPCM),
      `au_wav`, `au_game.h` (a game's adapter: want, spawn, cancel, final).
  - The session: `FSessionPresent` (fsession.h) brackets each step's events and reports each snapshot load; context
    only, so a session with or without audio steps to the same bytes (`frontend_audio` checks it).
  - The app, `engine/frontend/app/audio.c`: one SDL3 stream, push model (each frame tops the device queue up to
    ~50 ms), the match's adapters built when LOADING starts, the final tick from the netplay confirmation; volumes in
    `settings.ini`. `--screenshot ... --audio-wav out.wav` renders a scripted run's sound offline (`--demo-attack`
    adds hits). Game audio stays out of `MatchAssets` and its hash: a peer without it hears silence and plays the
    same match.
  - Each game: `<game>_sound.c` sim side, `<prefix>_audio*.c` presentation (research/survey/audio.md §5 Melee, checked
    with `tools/sfxdiff.py`; §6 the others). One adapter per game in the match (`AuSetup`; the stage's game plays the
    music); a sound plays from its owner's costume banks first (`AuSetup.who`).
  - Cross-game contacts (research/crossgame.md §2.13): a hit's sound is by default the attacker's game's; "Cross-game
    hit sounds" (`xg_hit_sound`, `--xg-hit-sound attacker|victim|stage`) chooses, presentation only; levels are measured
    per game (`audio.c` `kHitLevel`, the `hitloud` tool). `--demo-xg` runs a scripted cross-game exchange;
    `SM_AUDIO_HITLOG=1` and `SM_AUDIO_HITMEASURE=1` log hit sounds and their levels.
  - The sounds' labels (`engine/audio/au_label.h`, research/ui/audio_labels.md): every voice carries a rough label
    (hit, shield hit, clank, swing, KO, voice line, narrator, UI, ...) and an element, the same vocabulary in all five
    games, with the player's overrides in `data/audio_labels.toml`. Labels only: nothing reads them to change what
    plays. `$SM_AU_LABEL_LOG=1` logs them; `tools/audio_labels.py` summarises a log.
  - The taunts, in every game (D-pad up; Brawl, Smash 4 and Ultimate also left / right / down): statuses with their
    animations and scripts, Melee's and SSB64's from the decomps, the others approximate (research/survey/audio.md
    §6.1); `frontend_taunts` checks one per game.
  - `sndaudit` (engine/frontend/tools): every fighter's moves against the sound commands their scripts declare,
    resolved through the game's adapter; `--wav DIR [--reel]` renders the runs.
  - The games' music is loudness-normalised to the themes' level (§3.12 "Game music loudness").
  - SSB64's music (`engine/audio/n64seq.[ch]`, `games/ssb64/ssb64_audio_music.[ch]`): libultra's n_audio sequence
    player reimplemented from the decomp over the ROM's sequence and instrument banks, a 32 kHz pull stream; the
    stage's theme plays (`ssb64_bgm_for_stage`), `AuGame.play_song` takes any BGM (`ssb64_bgm_by_name`), and a
    jingle's end cues the results theme. Approximated: the resampler and event timing. Checked against the emulator's
    output (`tools/music/ssb64_music_check.sh N`). `audio_ssb64_music --ids 9,22` renders BGMs; `audio_n64seq` tests
    the player without game data.
  - Known gaps: reverb on the effects, crowd, the announcer beyond the match start's and end's calls (§3.10 "The
    match start").
- **Game library** (importing games from the shell, per-fighter availability, the content negotiation): §3.5 "Game library".
- **M7 — Mixed-game matches**: §3.7.
- **Later, optional:** NAT punching, model-rendered portraits.

### 3.9 Local input and latency

**The console's path** (Melee, NTSC 1.02). The Wii U GameCube adapter sends a 37-byte report every 8 ms (0x21, then 9
bytes per port: status, two button bytes, stick X/Y, C-stick X/Y, L and R analog). On the console the PAD library turns
a poll into a `PADStatus` (`libs/dolphin/src/dolphin/pad/pad.c:SPEC2_MakeStatus`, analog mode 3): sticks are the byte
minus 128, then `ClampS8` against the origin the controller reported when connected; triggers are `ClampU8` against
theirs. The trigger's digital click is its own button bit (`PAD_TRIGGER_L/R`), a switch at the end of travel. Melee's
HSD layer clamps (`HSD_PadClamp`: sticks to radius 80, triggers to 140) and normalizes (`HSD_PadADConvert`). The
fighter (`fighter.c:Fighter_procInput`, our `melee_game.c` `input_latch`) reads an analog value at or under 0.3 (42
above rest) as 0; above it the fighter holds a light shield, and the digital bit forces the trigger to 1.0. The **air
dodge** (and so the wavedash) is a *digital* press only (`ftCo_EscapeAir.c:ftCo_80099A58`): no analog value can
produce it. The origin is the first report after a controller is plugged in; X+Y+Start held 3 s takes a new one.

**How we read it** (`engine/frontend/gcpad.[ch]`, SDL-free; `engine/frontend/app/gcadapter.[ch]`; input.c):
- The adapter is read directly through SDL's hid API with SDL's GameCube driver off
  (`SDL_HINT_JOYSTICK_HIDAPI_GAMECUBE=0`): SDL's driver auto-calibrates every axis and derives the click from the analog
  value, which shifts every deadzone and loses the physical click. Each port's first report is its origin;
  `gcpad_status` is `SPEC2_MakeStatus`; X+Y+Start held 3 s recalibrates.
- The PadFrame carries the console's `PADStatus` for the games that read a GameCube pad natively (Melee, Brawl, Smash
  4) and the triggers' real click bits as PAD_L / PAD_R; SSB64 and Ultimate get the stick scaled so 80 is their full
  tilt (claim `ult.input.gc-pad`). One trigger policy (`gcpad_triggers`): Melee takes the click bit alone; SSB64, Smash
  4 and Ultimate also shield past ~30% of the travel; Brawl keeps a dead zone below it; a pad with no click bits gets
  Melee's click at 230 of 255.
- Reports are drained at each tick's `input_poll`, keeping the newest. If the adapter can't be opened or goes silent for
  1.5 s, SDL's driver takes over (logged); the GAMECUBE ADAPTER setting is in the DEBUG tab (`$SM_SHELL_DEBUG`).
- Tests: `frontend_gcpad` (raw report → PadFrame per game; with Melee's data: the light shield's threshold, no air
  dodge without the click, a wavedash from raw bytes).

**Latency.** The loop polls input right after the display's flip, ticks, renders and swaps, so the newest tick is always
on screen, like a console.
- **Display pacing** (`FRAME PACING: DISPLAY`, the default for local play) runs one tick per refresh (§3.9 "Real
  time on a slow machine" for slow machines and high refresh rates). It falls back to the timer when the swap doesn't
  wait for the display (an occluded window), under the inspector's speed control, and in netplay (whose time sync
  assumes 60 Hz wall time).
- **Interpolation** between ticks is off by default (`INTERPOLATE (+LAG)`: it shows a state up to a tick old).
  `GPU SYNC (LATENCY)` (on) bounds the queue on drivers that pre-render frames.
- What remains is about 1.5 refreshes on average plus the adapter's 0–8 ms, no more than an emulator adds. Local play
  has no input delay (`NET_DEFAULT_DELAY` is netplay's only).
- Playtests (docs/PLAYTEST.md): `tools/padrouter` routes the adapter to our app (`--padrouter`; app/prclient.c) or the
  emulators. A local session can be recorded (`--record`) and replayed (`--replay`, app/playtest.c).
- Instrumentation: `SM_LATENCY=1` logs pacing and timings per second; `SM_LATPROBE=1 [SM_LATPROBE_SECS=N]` adds a
  synthetic-input latency probe. `--pacing display|timer`, `--interpolate 0|1`, `--gpu-sync 0|1` override the
  settings for one run; `--no-pads` opens no controller.
- **Stutter log** (`engine/frontend/stutter.h`, always on): a frame over 1.5 refreshes (`SM_STUTTER_MS=N`) logs a
  `stutter: HITCH` line with its cause in words (sim, swap/compositor, render CPU, asset work, or outside our code), its
  phases and what it ran into; `TICK SKIP` / `DOUBLE TICK` in display pacing; `AUDIO UNDERRUN` / `AUDIO SLOW`. A 10 s
  summary and a run total go to the run's log. `SM_STUTTER_CSV=path` writes every frame; `SM_STUTTER=0` turns it off;
  `SM_GPU_PROF` times GPU passes.

**Windows.** A borderless fullscreen GL window is composed by DWM. On machines whose display gives Windows no usable
vblank, DWM composes on the 64 Hz system timer, and whatever waits on DWM (a swap with `glFinish`, `DwmFlush`, a DXGI
flip-model swap chain) slips refreshes with a 4 Hz beat; a swap interval of 1 may not throttle at all.
- *What the GL backend does* (`gfx_gl.c`, Windows only): the swap keeps interval 1 (no tearing where a driver does flip
  a fullscreen window), `GPU SYNC` waits on a fence for the frame's own GPU work instead of `glFinish`, and with vsync
  on a **frame limiter** sleeps after the swap to the next boundary of a refresh grid: DWM's refresh period
  (`DwmGetCompositionTimingInfo`, or SDL's refresh rate), its phase pulled towards DWM's `qpcVBlank` by an eighth of the
  error a frame (on a machine with a real vblank the loop locks to it). `SDL_DelayPrecise` wakes within ~0.1 ms. A frame
  that is already late starts at once. The loop runs at exactly the refresh, so display pacing holds on Windows too,
  and netplay's timer pacing gets one tick a frame. `--frame-limiter 0` turns it off for one run. macOS keeps the plain
  swap and `glFinish`.
- *SDL_GPU*: the Windows frame limiter is not ported to the SDL_GPU backend yet; there the present mode alone paces the
  loop (`gfx_gpu.c` logs it once).

#### Quality: the tier and the governor

The frame's cost is adapted to the machine, never the game: everything here is presentation (`app/perfgov.h`,
`render/perfgl.h`; the measurements and the design's reasons in research/perf/auto_settings.md). The sim, its tick rate,
the replays, netplay and the checksums never read it; a match runs the same ticks on any machine, only drawn
differently.

- *Tier.* At the first launch, and whenever the GL renderer string changes, a silent probe (well under a second) times
  a fixed fill workload and a submission workload: LOW, MEDIUM or HIGH from the two times, never from the device's
  name. The SDL_GPU backend has no probe and starts HIGH. The result is saved (`perf.tier`, `perf.gpu`,
  `perf.fill_x100`, `perf.submit_x100` in settings.ini).
- *Ladder.* Seven levels, 0 the best, each a step cheaper in the order low-end profiles say they pay: the shadow map at
  half size, the match's 3D scene at 85% then 75% of the window, the shadow maps and Ultimate's bloom off, the scene at
  60% then 50%. The scene is drawn into a smaller target and scaled into the window before the HUD, which stays at full
  size (gl only; some full-screen effects always draw at full size). HIGH starts every game at level 0, MEDIUM at 2,
  LOW at 4; the select screen's prefetch follows the tier (off on LOW).
- *Governor.* In a live match only, each frame's cost is the larger of its main-thread work and its GPU time
  (`GL_TIMESTAMP` queries read four frames later, never waited on), against the tick's 16.7 ms; the first 120 frames
  of a match and loads are left out. It steps down a level when the 75th percentile of the last 1.5 s is over budget
  (with GL, only when the GPU is the limit; a CPU-paced frame gains nothing from GPU knobs), and up when the level
  above is predicted to fit under 70% of the budget. Without GPU times (SDL_GPU) a step that didn't help is undone and
  remembered (`perf.futile.<game>`). A change waits for a safe frame (no hitlag, no close-up or cinematic). The level
  is learned per game (`perf.level.<game>`).
- *Pins.* SETTINGS > VIDEO: QUALITY (AUTO shows the probed tier; LOW, MEDIUM or HIGH fix that tier's level and turn the
  governor off), 3D RESOLUTION, SHADOWS, BLOOM (ULTIMATE), SELECT SCREEN PREFETCH: each AUTO or pinned. A pinned knob is
  never changed.
- *Captures and tests.* A run that saves pictures (`--screenshot`, `--shot-at`) draws at level 0 with no probe or
  governor, so reference captures don't depend on the machine. `$SM_PERF_TIER=low|medium|high` sets the tier,
  `$SM_PERF_LEVEL=N` fixes a level, `$SM_PERF_LOG=1` logs the cost once a second; every change is logged.

#### Real time on a slow machine: ticks decoupled from drawn frames

The game runs 60 ticks a second of game time on every machine; a machine that can't draw 60 frames draws fewer, never
slower (research/perf/render_decouple.md).

- *Refresh counting.* Display pacing adds each frame's interval, in refreshes, to a phase (`vphase`) and runs a tick for
  each whole refresh (each `vdiv`-th on a 120/144 Hz display), at most `MAX_TICKS_PER_FRAME` (8). Captures (`--ticks`,
  `--screenshot`, `--shot-at`, the drawlog, `$SM_SHOT_WORLD_TICK`) count one refresh a frame, so their output doesn't
  depend on the machine. Timer pacing keeps its accumulator; in netplay its catch-up cap is 30 ticks a frame and a
  frame counts up to 500 ms, so a slow peer catches up within its own frame instead of making the time sync hold
  everyone.
- *FRAME RATE.* The governor's last steps, below the ladder's last level: draw every 2nd tick (30 fps), then every 3rd
  (20), when the GPU is the limit with no level left or the main thread is over budget. The budget becomes 33.3 or
  50 ms; the rate steps back up before any level does, is learned per game (`perf.div.<game>`), and applies in a match
  only. With vsync the GL swap interval becomes the divider (`gfx_set_swap_interval`); otherwise a sleep, during which
  the audio device thread keeps mixing. SETTINGS > VIDEO > FRAME RATE: AUTO, 60, 30, 20 (`q.fps`); a pinned rate
  turns the step off. `$SM_PERF_DIV=N` fixes it for a run (headless runs keep 1). Tested by `app_perfgov`.
- *Short presses.* A frame's ticks run back to back, so a press made and released between two frames of a slow machine
  would never be read. An SDL event watch latches every key and gamepad button press as it is queued, and the adapter's
  thread keeps every button that went down since the last read (`gcadapter_status_take`): the next poll holds the press
  for its first tick. Buttons only; a latch older than 250 ms is dropped.
- Known gap: no interpolation for the divider's frames.

#### Simple graphics

SETTINGS > VIDEO > GRAPHICS: FULL / SIMPLE (`gfx.simple`; `--graphics full|simple` or `$SM_GRAPHICS` for a run), for
machines that can't hold 60 on the full look and for high refresh rates. A choice the player makes: AUTO and the
governor never set it. Presentation only: the sim, replays and netplay don't see it, so two players in one room may each
use either.

- *The stage* is drawn from the live collision (`simplegfx.c`, `world_stage_view`: moving platforms follow, objects that
  are off vanish), the same code for all five games: closed loops of ground lines filled as polygons, drop-through
  platforms thin and teal, walls and ceilings as edge bands, ledges as yellow squares, the blast zone as faint red
  lines, stage entities with hitboxes as their boxes, on a flat background. One tri2d batch through stagemod's
  flat-shape API (`stagemod_flat_begin/quad/end`).
- *Not drawn:* the stage's models (`models_set_stage_hidden`), its effects, shadows, bloom, the theme's stage silhouette,
  the stage cycle's wipe. Fighters, items, projectiles, their effects and the HUD are unchanged.
- *Loading:* the stage is still imported, uploaded and animated (switching back to FULL in a match draws it at once);
  its meshes upload with lazy programs (`models_set_lazy_stage`), so the loading screen doesn't build the stage's
  material programs.
- *Where FULL is kept:* the look presets, stage-only views, the victory mask, split screen, the day scene and the MLG
  theme's stage.
- Measured in research/perf/simple_gfx.md; tested by `app_simplegfx`.


### 3.10 The shell and the session flow

Two layers: a per-machine **shell** that never enters synced state, and the synced **session** under it.

**Screen map.**

```
launch ─▶ SHELL (no session)                                  local, never synced/snapshotted/hashed
          ├ devices (bottom left) ─▶ DEVICE: its position's NAME, keyboard keys and walk lean, GC re-origin
          │   (a name under each:    ─▶ CONTROLS: the name's layout for that type: six tabs, buttons and options
          │    + or NAME, its list)
          ├ GAMES ─────────────────▶ a card per game (library.h, the import backend behind it)
          ├ PLAY LOCAL ────────────▶ a local session, shell hidden
          ├ PLAY LAN ──────────────▶ HOST A ROOM (this app runs the room server: port, password, players 2-4,
          │                          spectators) / JOIN A ROOM (the host's address, password, recent hosts)
          │                          ─▶ ROOM (addresses to share, players with round trips, kick / start / close)
          │                          ─▶ the room's session (shell_online.c; the player's guide: docs/ONLINE.md)
          └ SETTINGS ──────────────▶ tabs VIDEO / AUDIO / NETWORK / FOLDERS (+ DEBUG: $SM_SHELL_DEBUG)
session:  CSS ─▶ STAGE SELECT ─▶ LOADING ─▶ MATCH ─▶ RESULTS ─▶ CSS          synced, rolled back
```

- **The shell** (`app/shell.[ch]`) is what the app shows on launch: no FSession, no Netplay. Over a running session it is
  *summoned*: moving the mouse shows a MENU tab at the top edge (hover the top 4% or click it), and on a controller **L or R
  held with START held for 0.5 s (30 ticks)** opens it. While L or R is held, START is kept from the session, so the combo
  never pauses a match. F1 opens the settings, a pad's Back toggles the shell, Esc closes it (on the launch shell, quits).
  While the shell is open this machine's streams send neutral frames (`shellin.[ch]`, SDL-free and unit-tested). Local play
  pauses under it; netplay keeps running. Its entries are RESUME, LEAVE ROOM / STOP GAME and the settings. CLI runs
  (`--quick`, `--host/--join`, `--screenshot`) start their session directly with the shell hidden.
- **Smash 4's select sky** (research/ui_backdrops.md "Smash 4: the sky"). Backdrop `sm4sh:css_sky`
  (`app/backdrop_sm4sh_sky.c`): the pastel sky with mist puffs, floating blocks and 26 light rays, from the user's own
  `ui/lumen/com_bg02` files through the Lumen player and `tri2d.h`. Each ray runs the game's own script (a 2 % roll per idle
  tick, never its full-alpha frame 0). `sm4sh:css` is the sky then the flame band, theme background `sm4sh_css`
  (`THEME_BG_SM4SH_CSS`); without Smash 4's files the select screens show `10_flame_tunnel_gold`. The Smash 4 theme itself
  uses `sm4sh_flame`. Presentation only; claim `sm4sh.ui.css-sky`.
- **Ultimate's Smash-mode triangles** (research/ui_backdrops.md). Backdrop `ultimate:smash_tri` (`app/backdrop_ult_smash.c`),
  theme background `ultimate_smash` (fallback `10_flame_tunnel_crimson`): the red gradient and 260 tumbling triangles from
  the user's own `com_bg_melee` layouts, the motion a closed form of time (claim `ult.ui.smash-bg`). Colours and motion are
  knobs (`UltSmashParams`), the `ut_*` rows of `bg_params.c` (panel group "Ultimate triangles"), saved by presets
  (`ult_sky.bgp`) and edited live from the character select's panel (F3, then "CSS panel", or `--css-panel`;
  `$SM_CSS_PANEL_GROUP` opens a group for captures). `backdropshot --ult-smash-pose FILE` / `--ult KEY=VALUE,...`.
- **Per-theme look and style** (`css/themelook.[ch]`, test `app_themelook`). The select screen has three tiers: the
  background preset (`data/css/bg`), the look (`data/css/look.toml`) and the style (`data/css/style.txt`, `CssStyle`). A
  theme's folder may hold its own `look.toml` and `style.txt` whose keys replace the global ones while it is active
  (`themeplay.c bg_apply` -> `css_theme_look_set`; rebuilt on every theme change, `[game.*]` tables global). The panel
  (`cssui.cpp`) marks overridden keys and saves per tier "for this theme", "for all themes" or resets; a theme without its
  own `@preset` can "save as new preset for this theme" (`data/css/bg/<name>.bgp`, theme.toml's `background =
  "<base>@<name>"`). `--css-theme-look DIR` applies a folder's overrides for captures.
- **The high-level UI's look and sound** (research/ui/shell_cleanup.md). With no session the shell's background is the default Flag theme's
  (`flag.c`); a theme's own backdrop (`themebd.h`) is its room's select screens'. The Flag background (`FlagParams.bg_mode`:
  0 the torn banner, 1 the shattered disc, 2 the scattered keyboard) is drawn each time the shell becomes all there is, 90%
  the banner, 5% each other (`flag_bg_pick`, an unsynced local draw; not saved in `flag.params`); with no game installed,
  always the banner. `$SM_FLAG_BG` (`banner|disc|keys` or `0|1|2`) forces one; headless runs draw the banner. SETTINGS is
  one table (`overlay.[ch]`): tabs VIDEO, AUDIO, NETWORK (with ROOM INPUT RULES) and FOLDERS, each row a label, a one-line
  explanation and its value; Q / E or a pad's shoulders change tabs. Developer entries (the DEBUG tab: debug layers, F4 /
  F7, the pad router, portrait test effects; HOME's asset browser) show only with `$SM_SHELL_DEBUG=1`.
- **Menu music.** `data/menu_music.txt` lists the shell's own songs as weighted groups (`<weight> <file> ...`), the files
  in the gitignored `data/menu_music/`, written by `tools/themes/menu_music_import.py SRC` from the player's own files
  (Ogg Vorbis, levelled to the games' menu tracks). A song is drawn (`shellsong.[ch]`, unit-tested) each time the music
  starts and when one ends, decoded as the mixer pulls it; its album art is the `.jpg` beside it (`shellsong_art_name`,
  shown by `songart_draw_at`). Without songs the shell plays an installed game's own menu track through that game's audio
  adapter (`app_audio_menu_music`). Music starts only once a game is ready (`LIB_READY`) and fades out in a quarter second
  on entering a room, unless the theme has `menu_music = "shell"` (the Default theme), whose rooms keep the shell's stream
  through the selects. `$SM_MENU_MUSIC=0|games`, `$SM_MENU_SONG=file.ogg`; captures hear it with `--audio-wav FILE
  --shell-nav "audio:MS;..."`.
- **Settings.** VIDEO's BLOOM is BLOOM (ULTIMATE). CHARACTER SELECT (`css_layout`) and PORTRAITS (`css.portrait_game_art`)
  are hidden (still read and written). Music normalization is always on. The keyboard's walk is the keyboard layout's WALK
  LEAN on its device screen. Brawl's shield is a layout's Brawl-tab option TRIGGER SHIELD (`brawl_shield = "default" |
  "click"`, CTL_F_BRAWL_SHIELD, local: `CtlLocalMap.brawl_click`); an older `brawl_partial_shield=0` is migrated once by
  `controls_migrate`. GAMECUBE ADAPTER is on the DEBUG tab (the direct read falls back to SDL's driver). Driver:
  `open:keyboard` opens the keyboard's device screen.
- **The shell's own sounds** (`app/uisfx.[ch]`, `data/ui_sfx.toml`): short sounds for button presses, backing out, PLAY
  LOCAL and JOIN, DAY / NIGHT and theme rows, STOP GAME / LEAVE ROOM / CLOSE ROOM, the night popup's warning, and an
  optional loop while a game imports. Widgets note events with `shell_sfx`; `shell_frame` keeps one per frame (the
  latest-listed of `UiSfxEvent`), played by `app_audio_ui_sfx` on a private mixer at the master and EFFECTS volumes.
  `data/ui_sfx.toml` maps each event to a file in the gitignored `data/ui_sfx/media/` (filled by
  `tools/sfx/ui_sfx_import.py SRC`; `tools/sfx/ui_loop_audition.py` renders loop variants) with a gain and the loop's cut
  (`start_ms`, `end_ms`, `snap_ms`, `seam_ms`, `gap_ms`). A missing file is silent. SETTINGS > AUDIO > MENU SOUNDS
  (`ui_sfx`) or `$SM_UI_SFX=0` turns them off; captures use `--audio-wav FILE --shell-nav "click:SETTINGS;audio:500;..."`
  (`sfxloop:on|off`).
- **Controller names** (`ctlpos.[ch]`, `ctlname.[ch]`, tested in `frontend_ctlpos`). The shell has no ports.
  - A **position** is a connected device's stable identity (`gamepad.2`, `gamecube.1.3` for adapter 1's port 3,
    `keyboard.1` for the keyboard's left half, a pad router's port). Per type a device takes the lowest free index when it
    connects and keeps it until it disconnects (`CtlPosAlloc`), as a console's ports would. A GameCube controller's
    position is its adapter and the adapter's printed port.
  - A **name** (1 to 4 upper-case letters or digits) owns one layout per controller type in
    `controls/names/<NAME>/{gamecube,keyboard,gamepad}.toml` (full controls profiles, ctlprofile.h). A position carries at
    most one name (`name.<position>=NAME` in settings.ini; local, never synced); a device plays with its position's name's
    layout, else the defaults. The devices strip shows a name under each tile ("+" for none) that opens the name list.
  - The device page and its CONTROLS screen edit the name's layout, saved as you go; unnamed changes ask "NAME YOUR
    CHANGES" on leaving.
  - Streams stay fixed underneath (keyboard halves and pad slots feed streams 1..4; the select screen seats whoever
    presses); a stream's GAMEPLAY options come from its pad's name, else its keyboard half's.
  - `ctln_migrate_profiles` turns settings older than version 8 into names once.
  - Driver: `open:device:<position>`, `esc`; `$SM_FAKE_DEVICES` fakes up to 8 GameCube controllers. Tests:
    `frontend_ctlpos`, `tools_app_device`, `tools_app_controls`, `tools_app_roomui`.
- **The controls screen** (`app/ctlscreen.[ch]`; research/ui/controls_plan.md §5). Opened from a device page on that
  position's name and type (NAME, NEW, DELETE). Six tabs, ALL GAMES first: the controller picture with each button's action
  and the tab's options from one table (`ctltable.[ch]`) grouped BUTTONS (local) and GAMEPLAY (synced, "sent to the room";
  "set by room" when a room rule decides, `ctlscreen_set_room_rule`). A game tab shows inherited values dim and overrides
  highlighted with a reset x; "copy overrides to" and "reset tab to All games". The Brawl tab has BUFFER IN A PACK under
  BUFFER FRAMES (it replaces BUFFER FRAMES in a match whose pack takes the buffer over, as PM-lite does); every game tab has
  INPUT DELAY (OFF, 1..10 frames). Changes save at once (`ctln_save`) and reload layouts (`input_layouts_reload`). The
  widgets (`ctlw_tabs`, `ctlw_pad`, `ctlw_option`, `app/shellw.h`) are shared with the rules page.
  **The UI driver**: `--shell-nav "STEP;..."` (or `$SM_SHELL_NAV`) with a `--shell-screen` screenshot drives the shell a
  step a frame (`shell_drive`: directions, a / b / alt / pgup / pgdn / enter, `press:LABEL`, `step:LABEL:+1`,
  `focus:LABEL`, `type:TEXT`, `bs:N`, `shot:PATH`, `resize:WxH`, `ticks:N`); stops are found by the labels the widgets drew,
  and an unknown label fails the run. It works over a session too (`--shell-open`). `--shell-screen controls[:TAB]`.
  Tests: `frontend_ctlmap`, `tools_app_controls`.
- **The select screen's controls**: room input rules (`app/ctlroom.[ch]`, `--shell-screen inrule`; research/ui/controls_plan.md §2), from SETTINGS >
  NETWORK: per sim option PLAYERS CHOOSE / EVERYONE: GAME DEFAULT / FORCED: a value (BUFFER IN A PACK follows BUFFER
  FRAMES). A local player or the room's host sets them (stamped as the host's `PAD_SYS_INRULE` frames). Saved as
  `room_input_rule` (`sm_inrule_format`), seeded by `--room-input-rule`. Test: `tools_app_roomui`.
- **The pause menu** (`ui/pausemenu.[ch]`, synced like the select screen). START in a match pauses everyone on the same
  tick (`fsession.c pause_step`) and the pauser drives the menu: RESUME, LAB MODE (ON / OFF), QUIT TO CHARACTER SELECT
  (D-pad and A; START or B resume, Z quits). **The pause camera** (`pausecam.[ch]`): the rest of the owner's pad moves the
  view: the stick turns round the pauser's fighter, X / Y (held) zoom, R / L (pressed) step through the fighters and, where
  the stage's game has it, the C-stick pans and one more stop is the match camera's own view (Brawl, Smash 4, Ultimate). One
  camera for every game, the numbers the stage game's (`PauseCamParams`, claims `<game>.pause.camera`):

  | | SSB64 | Melee | Brawl | Smash 4 / Ultimate |
  |---|---|---|---|---|
  | start | the pauser, its closeup_camera_zoom, level | the pauser's camera subject, the stage's pausecam_zpos_init (FD 100), 14 deg above | as Melee | the pauser at 80, 8 deg above |
  | turn | 0.000333 rad / tick / stick unit | (dist x 0.025 + 0.2) a tick | Melee's | Melee's rate |
  | zoom | (ours) 3 % a tick | X out / Y in, dist x 0.05 + 1 a tick, the stage's zpos min..max (FD 40..200) | X in / Y out | 20..300 |
  | pan | - | - | C-stick | C-stick, +-100 |
  | ease | 10 % a tick | 50 % a tick | 30 % | 30 % |

  The games' turn limits are not applied (full yaw, pitch to 85 degrees); ours adds the shared buttons and starts on the
  pauser in every game (divergences `<game>.pause.camera`). The controls are synced state (`MenuState.pcam_*`, stepped by
  `pausecam_step` from the owner's PadFrame, plain f32), so every peer and replay frame the same view; the drawn pose eases
  toward it (`pausecam_frame`). The HUD hides while the pause camera frames and fades back over 6 ticks
  (`pcam_hud_fade`). **Sounds**: the UI sounds' `pause` / `unpause` (§3.19); unset, the stage game's own pause sound
  (`uiplayer_play_own`) 6 dB under the map's volume (`UIPLAYER_OWN_PAUSE_DB`); resuming is silent. **Lab mode** is local UI
  (this machine's lab panel on the window's right edge; edits enter the sim only as commits,
  research/ui/modes_and_transitions.md): the tick only counts it (`MenuState.pause_lab`, `pause_lab_by`). A mouse click on
  LAB MODE toggles the panel at once; on RESUME or QUIT it becomes the owner's START or Z next tick when the owner plays
  here. Dev: `$SM_DEMO_PAUSE=lab` with `--ui-demo`, `$SM_DEMO_SESSION_TICKS=1`. Tests: `frontend_pausemenu`,
  `frontend_uisnd`.
- **The library panel** reads a small interface (`engine/frontend/library.h`: `library_list`, `library_revision`,
  `library_import`, `library_poll`) backed by the import backend (§3.5 "Game library", `library.c`); drag-and-drop goes to
  `library_import`.
- **The stage select** is a synced phase (`SESSION_STAGE`, `ui/stagesel.c`; the drawn picker is §3.12) after the CSS. START on
  a ready CSS latches the fighters (`MatchDesc`) and opens it; each joined player locks a stage with A (B unlocks; B with
  nothing locked returns everyone to the CSS). When every joined player has locked, **one of their picks is drawn**: player
  `h(seed, match_count) mod n` in port order among the locked players, a pure function of synced state, so every peer and
  every resim draws the same.
- **The all-ready barrier.** `FsState.present` is the room's streams (set once at session start, identically on every peer;
  0 turns the barrier off for tools and tests). The phases that load (the stage select's entry and LOADING) open a barrier:
  `FsState.ready` latches each present stream whose frame is a **ready frame**, a *system frame* (`pad.h`: the D-pad with all
  four directions held, which no controller sends since input.c clears opposed pairs, and a code in `cx`). While a barrier is
  open a driver sends ready frames once its side is ready and neutral frames before that. Ready means the phase's tick is
  confirmed (a predicted START can't make anyone load the wrong match) and, for LOADING, this match's MatchAssets are present
  and agreed by hash and its models are loaded. LOADING lasts at least `FSESSION_LOAD_TICKS` and binds the match on the first
  tick after that with every present stream latched; the screen names who it waits for ("WAITING FOR P3"). The latch is a
  function of the input stream, so every peer binds on the same tick and a prediction can't bind early. Ticks keep running
  through the wait.
- **Leaving.** A player who leaves (LEAVE ROOM sends a BYE) or is dropped (the room's drop timeout or the host, "Gaps" below)
  is removed at an agreed tick. Each remaining peer broadcasts a REPORT (the leaver's stream, the last tick it holds of it,
  and its last up to 32 frames) until it holds every remaining peer's report; missing frames are taken from the reports, and
  the leaver's stream is **retired** at `T = max(last) + 1` (`net_retire`): from T it is authoritatively a *gone frame* (system
  code 2), the same bytes on every peer, and ticks simulated past T on a guess roll back. No peer can have confirmed a tick at
  or past T. The session sees the gone frame: the stream leaves `present`, its CSS panel and stage pick are dropped, and in a
  match its fighter is eliminated by the stock rules' own path (`remove_player`: stocks 0, out, every body of the port removed,
  its place in the elimination order, `MatchStats.gone`), so every peer, spectator and replay removes it on the same tick. A
  match that started with two or more fighters and drops to one is decided (GAME!, then results with the leaver marked
  DISCONNECTED; the day victory scene declines when the 2nd place was dropped). One-player matches stay legal (practice) and
  end only by the pause menu. Covered for all five games by `frontend_dropout`.
- **A long frame isn't leaving.** A peer whose main thread is stuck in one frame (a cold import from a slow drive, a slow
  shader build) sends no datagrams, so `netplay.c`'s *away* thread sends a small "still here" datagram (`SMKA`,
  `NETPLAY_AWAY_MS`: once a frame has run 500 ms, then every 250 ms) to every peer until the frame ends, carrying the peer's
  state (busy, loading, resuming). It never touches the session or the input stream (frame and thread share one lock around
  the sockets). The log names each such frame. A peer really gone sends nothing and is dropped.
- **Gaps** (`netplay.c` "gaps", `netplay_gap`, `hud.c hud_net_gap`). A peer whose input stops costs nothing for the
  rollback window (`NET_DEFAULT_MAX_PREDICT` 8 frames), then every machine stalls on the same frame.
  - *The gap.* A stall of `NETPLAY_GAP_MS` (1 s) puts a pause screen on every machine naming whom it waits for and why:
    **lost** (nothing heard for 500 ms), **busy** / **loading** (from `SMKA`), **not hearing this computer** (packets come,
    acks don't), **resuming**, with the time waited and the time left before the drop.
  - *The countdown.* When input returns, or a machine returns from a long frame, an undecided match holds
    `NETPLAY_RESUME_MS` (1.5 s: 3, 2, 1); every machine holds while any peer counts down, so the room resumes together.
  - *The drop.* The host's timeout (`NetplayConfig.drop_s`, SETTINGS > NETWORK > DROP AFTER, `host_drop_s`, 2..120 s,
    default 15; agreed in the HELLO) starts the leave agreement (`leave_step`). The host may drop waited-for players
    sooner by holding Y for a second on the pause screen (`netplay_drop`, `hostrelay_kick`); `netplay_kick` starts it at
    once. A retired stream heard again is told (`leave_tell_gone`) and closes with "this machine was dropped from the room".
  - *Tests.* `frontend_dropout`; `room_e2e.sh` freeze, blackout, froze, hostdrop; smpeer's `--freeze-at TICK:MS`,
    `--blackout-at TICK:MS`, `--drop-after S`, `--host-drop-ms MS`. Dev: `$SM_SHOT_GAP`.
  - *Known gaps.* A dropped player can return only as a spectator; the rollback window isn't capped per machine.
- **The host (stream 0) leaving closes the room**: every peer returns to the shell with "the host left". Nothing else is
  special about stream 0, so host migration could reuse the retirement path.
- **Wire.** The synced state above (`SESSION_STAGE`, `FsState.present/ready/gone`, stage picks, `MatchStats.gone`) and the
  system frames are sim inputs and snapshot state, under `NETPLAY_BUILD_ID`. The leave REPORT/BYE packets are netplay's
  (`"SMLV"`), outside `net.c`'s protocol, which only adds `net_retire` and `net_inject`.
- **Tests.** `frontend_room` (in-process, the shipped rollback Session over a lossy channel): a slow loader and the barrier,
  the drawn stage, a vanishing peer retired on the same tick, a leaver ending a two-player match, a solo player, the draw's
  spread. `frontend_shellin`: nothing pressed in the shell reaches the session. `engine/frontend/tools/room_e2e.sh`: the same
  over real sockets with 40 ± 30 ms and 5% loss (barrier, leave with a BYE, vanish without one, the host leaving, the last
  opponent leaving). A leaver's fighter holding someone is removed without its game's release.
- **CLI.** `--host-room/--join/--direct`, `--quick` and `--screenshot` still start sessions for tests and tools.
  `--shell-screen home|device|online|settings` with `--screenshot` draws the shell; `--shell-open` draws it over a `--quick`
  match; `--stage-select` opens the stage select with the `--quick` players.

#### The match start: the countdown, the narrator and the entrances

A match starts the way the **stage's** game starts one, whoever the fighters are (engine/core/sm_start.h):
- **Countdown (sim).** `begin_match` calls `sim_countdown_enable` after the stock rules: `World.game_status` is
  `SM_GS_COUNTDOWN` and `World.go_tick` the stage game's GO; until then `sim_step_pads` feeds every fighter a neutral pad,
  so the countdown is synced, rolls back and replays like any other state. Per game (`sm_countdown`): SSB64 3-2-1 at
  210/270/330, GO 390 (ifcommon.c); Melee "Ready" at 0, control at 85, "GO!" at 95, no 3-2-1 in VS (gmvs.c); Brawl GO 211,
  Smash 4 228, Ultimate 217 (probe traces; their 3-2-1 a second apart is a tier-4 claim). `SESSION_CONTENT_NO_COUNTDOWN`
  starts matches at once (tests scripted from the first tick).
- **Entrances (sim).** `GameModule.entry` puts each fighter body into its game's entrance: Melee Entry/EntryStart/EntryEnd
  (melee_entry.c: the delay per slot, the fighter rising on the trophy stand, which isn't drawn), Brawl Entry (0x10E), Smash
  4 ENTRY, Ultimate ENTRY. SSB64's fighters stand (its Appear motions are not built). `GameModule.match_hold` holds what a
  game starts at GO (Melee's stage callbacks, the others' input_enabled).
- **The players one after another (sim).** SSB64, Brawl, Smash 4 and Ultimate bring the players in one at a time; Melee all
  at once. `GameModule.entry_delay(w, e, order, count)` gives a leader's entrance tick; `sim_countdown_enable` stores it per
  port in `World.entry_tick` (synced) and the countdown's step calls `entry` for that port's bodies on the tick; until then
  `sm_entry_pending` is true and the app draws none of the fighter (models.c `split_draws`, the shadows) and no head tag.
  Brawl: port k of n on 90 k / (n - 1) - 1 (stOperatorAppearanceFighter's table, claim brawl.entry.stagger); Smash 4: 12, then
  31 apart; Ultimate: 4, then 31 apart (traces; past two players assumed). SSB64 and Melee keep their own schedules
  (ssb64_entry.c, melee_entry.c).
- **The entrance cameras (presentation).** *Brawl* (render/brawl_camera.c `brawl_entry_cam`, run by matchcam.c before
  `BRAWL_CAM_START_TICK`): the operator's camera: a shot per player (start position + 10, the eye 10 above and 140 in front),
  the visits it drops with three or four players, the 20 % jump to the overview, the Bezier moves (5 ticks to a player, 30 to
  the overview) and holds (claim brawl.entry.camera); its random draws hash the match seed. *SSB64, Smash 4, Ultimate*
  (entrycam.c `entrycam_box`, over the generic framing camera): SSB64's focus variant 2 zooms on each fighter 30 ticks after
  its Appear (gmCameraSetStatusPlayerZoom, 10 % a tick); Smash 4 and Ultimate show a close view of P1, pan to each next player
  48 ticks after its ENTRY (20 % a tick) and return to the stage 81 ticks later (claims sm4sh.entry.camera,
  ult.entry.camera). A pure function of the World and the base framing. Checked by `render_brawl_entry_cam` (Dolphin
  recordings with 2, 3 and 4 players) and `frontend_countdown`. Dev: `$SM_SHOT_WORLD_TICK=1` makes `--shot-at` / `--quit-at`
  count the match's World ticks.
- **The narrator (presentation).** On each call's tick the sim emits `SM_EV_NARRATE` (game = the stage's game, entity -1);
  the session emits "GAME!" when the game is decided. The app routes it to that game's audio adapter, which plays its own
  narrator: Melee's nr_name/nr_vs ids, SSB64's announcer FGMs, Brawl's snd_se_narration_*, Smash 4's
  snd_se_narration_common, Ultimate's vc_narration_common. The log says `audio: narrator <game>: "<call>" at tick T`.
- **Brawl's narrator effects (presentation).** Brawl's narrator clips are dry and the game adds effects live, so the
  adapter sends its calls through the mixer's aux buses (`au_aux.h`; claims `brawl.audio.aux-*`): AUX A/B/C at each RWSD's
  fx sends, B sndSystem's boot ReverbHi (AXFXReverbHi's structure with the SDK's delay lengths), C its 200 ms delay, A the
  stage's own effect from its STPM (cleared with the stage, so the results hear B and C only). Only the narrator takes the
  sends (divergence `brawl.audio.aux-sfx`); the character select's name calls use B and C. Checked by `audio_aux`,
  `audio_narrator_fx`, `frontend_uisnd`, and against a Dolphin audio dump of the countdown (the tail within 1.5 dB).
- **Name calls (presentation).** `SM_CALL_NAME` (args: the fighter's SmGame and kind) is a fighter's name as its game's
  narrator says it ("Fox!"); `SM_CALL_WINS` the results' "...wins!" where a game has one. Each adapter maps its own game's
  kinds (`ssb64_audio_name_fgm`: mnVSResultsAnnounceWinner's table; `melee_audio_name_id`: gm_80168C5C;
  `brawl_audio_name_sound`, `sm4sh_audio_name_tone`: the sounds' names, DLC fighters' own banks; `ult_audio_name_label`:
  ui_chara_db's characall_label_c00) and loads a name's sound when first called; a call for another game's fighter is
  silent.
- **The results' announcement.** Every game says "the winner is... <name>". `results_narrate` (fsession.c) emits
  SM_EV_NARRATE on the results screen's ticks in the stage game's voice after a match with a winner (none after a no contest
  or a one-player match): SSB64 81 and 210 (mnVSResultsAnnounceWinner), Melee 2 and 154 (gmresultplayer.c), Brawl, Smash 4
  and Ultimate Melee's. The name is the stage game's call for the same fighter when that game has one, else the winner's own
  game's. Ultimate's data has no "the winner is...", so on an Ultimate stage the app builds a narrator-only Smash 4 adapter
  for that call (`snd_se_menu_Narration_WinnerIs`, the same narrator; audio.c `route`); without Smash 4's data it is silent.
  The match's adapters live through the results and are dropped after.
- **The sign (presentation; app/readygo.[ch]).** The stage game's own countdown sign, read from the user's files and drawn
  over the match, under the HUD, as a pure function of the World's tick. SSB64: the traffic light and "GO!" sprites
  (`UI_IMG_COUNTDOWN`, `ssb64_countdown_piece_load`, `ssb64_sprite_load_lit`) moved as ifCommonCountdownThread moves them.
  Melee: IfAll's `ScInfCnt_scene_models` 3 ("Ready") and 4 ("GO!") with their animations (readygo_melee.c). Brawl:
  info2/info_en.pac's InfCount_TopN and InfGo_TopN (readygo_brawl.c; claim brawl.start.sign). Smash 4: ui/info's Lumen
  movies through the Lumen player (app/lumen.[ch], a pure function of the frame, drawn by render/tri2d.h; claims
  sm4sh.start.sign, sm4sh.lumen.*). Ultimate: the info_center layout (BFLYT / BFLAN / BNTX) through the layout player
  (ult_layout.h, app/lytplay.h; claim ult.start.sign). Without the files, hud.c's own text (`sm_countdown_call_at`). The
  signs add no sound.
- **The match end's sign** (`readygo_end_*`): the stage game's own "GAME!" (SSB64's "GAME SET" letters, Melee's
  `ScInfCnt_scene_models` 5, Brawl's InfGameset_TopN, Smash 4's gameset_us_en.flx, Ultimate's gameset; claims
  brawl.end.sign, sm4sh.end.sign, ult.end.sign), a pure function of the GAME! timer (`FsState.timer`), held until the
  results open; `RgDesc.draw_end`, kinds `RG_END_GAME` / `RG_END_TIME` / `RG_END_SUDDEN_DEATH` (only GAME is reached). Melee's
  narrator call moves to the sign's frame 8 (fsession.c `game_call_delay`). SSB64 and Melee freeze the match at GAME!; ours
  runs on (divergences ssb64.end.freeze, melee.end.freeze). Dev: `$SM_DECIDE_AT=T` decides the match for P1 at tick T.
- **Extraction.** `sysaudio` (engine/frontend/tools) writes every game's narrator calls (as the adapters play them) and its
  narrator and system banks to `<cache>/<game>/sysaudio/` as WAVs with an `index.tsv`, and every fighter's name call to
  `names/<fighter id>.wav`; nothing of it enters the repo. The clips are dry (`aux_bypass`): live effects are added where they
  play. `tools/announcers.py page` writes `<cache>/announcers/index.html`, a static page to listen to all of them.
- **Checked by** `frontend_countdown` (the tables; per game the lock until GO, the entrance, the calls on the stage game's
  ticks, a resim across GO; a Brawl fighter on Melee's stage hearing Melee and the reverse).
- **Known gaps:** SSB64's entrances; entrance articles (pipes, Arwings) and Melee's stand model; a HUD panel appearing with
  its player; the games' start places (Brawl's port 0 is on the right of Final Destination, ours on the left); team results;
  the timer's calls.

**Shell type.** Shell text goes out as `UI_CMD_TEXT` with a face in `arg[0]` (`uidl_text_face`); 0 is the stroke font, so
every synced surface is unchanged and `uidl_text` / `uidl_text_w` keep their contract. The shell has three type roles:
*title* (page titles, panel headings, codes: Michroma, `UI_FACE_TITLE`, `flag.params` `font_title`), *subheading*
(`UI_FACE_SUB`, `font_sub`, default `Orbitron.ttf`: buttons, settings and controls tabs, settings row names, the live
display's labels) and *body* (`UI_FACE_TEXT`, `font_text`, default `Rajdhani-Medium.ttf`). They are set in the debug panel's
Fonts section and saved in the theme's `flag.params`. `UI_FACE_BODY` (Orbitron) is the select screen's body;
`UI_FACE_NAME` (Rajdhani Bold) its fighter names, as the look's `[name] font` default `"rajdhani_bold"`. `engine/render`
stays app-free: `ui_render_set_text_hook` (`UiTextHook`: `text`, `flush`, `width`) is installed by `app/uitext.c`
(`uitext_install`, after `ui_render_init`) on top of `css/text.c`'s atlas (`tx_text_face`, `tx_measure`). `ui_render_draw`
flushes its triangle batch before a face string and the hook's quads before any other command, so text interleaves with
rects and images in list order. Layout widths come from `ui_text_w_face(face, s, h)`, used by the shell through `shtxt` /
`shtitle` / `shsub` and their `_w` forms; `h` is the cap height. Missing font files: no hook, the stroke font. ImGui
(`imgui_ui.cpp`) loads `data/fonts/Rajdhani-SemiBold.ttf` at 15 points (baked at the framebuffer scale), falling back to its
built-in font.

**The device screen** (`device_page`, `live_panel`): the player slot and the key bindings on top, the *live* display along
the bottom (both sticks, the trigger bars, every button as a box that fills when pressed, the numbers). For a pad the live
panel is a focus stop (label LIVE) and the **controller capture** (`shellcap.[ch]`, SDL-free, tested by `frontend_shellcap`):
captured, the pad's D-pad, A, B, shoulders, west and Back never move the menu (`shell_nav` / `shell_nav_page` drop them;
`gamepad_nav` keeps Back from toggling the shell) and only light the display ("START: RELEASE CONTROLLER"); free, it shows
"A: TEST BUTTONS". Enter: A / Enter on the panel, a click on it, a pad's START (`shell_nav_start`), or opening the screen with a
mouse click (the mouse is in use, so the pad is for testing; a pad opening leaves it free). Leave: START, a click outside, the
keyboard moving the focus, leaving the screen or the device vanishing. Mouse and keyboard are never blocked. Keyboard devices
show the display with no capture. Nothing here touches the session. Dev: `$SM_FAKE_DEVICES` also gives the device screen a
made-up pad; driver steps `open:device`, `pad:up|down|left|right|a|b|start|l|r|west` and `expect:captured|free`; test
`tools_app_device` (`tools/test_app_device.py`).

**SDL_GPU backend, phase 1** (docs/sdl_gpu_port.md). The graphics seam `gfx.h` has two backends: SDL_GPU (`gfx_gpu.c`,
the default where built) and GL (`gfx_gl.c`, the fallback). **`SM_GFX=gl|gpu`** chooses (`gfx_backend_select_from_env`, the
app only); unset, the app uses gpu and falls back to GL when no SDL_GPU device opens or the build lacks `SM_GPU`. A renderer
with no gpu half is skipped through `gfx_gl_guard("name")` (logged once). Every drawing path has a gpu half sharing one
GLSL body with its gl half: `ui_render`, `ddraw`, `imgarray`, `css/text.c` (`*_gpu.c`), the character select
(`css/bg_gpu.c`, `bakedart_gpu.c`, `css/draw_gpu.c`, drawn into an RGBA8 canvas, `css/cssgpu.[ch]`) and the mesh renderer
(`mesh_gpu.c`).
- **Files.** `gfx.h` (`GfxTarget`, `gfx_pass_begin/end`, `gfx_screen_target`, `gfx_target_read`), `gfx.c` (dispatch through
  `GfxBackendOps`), `gfx_gl.c`, `gfx_gpu.c` + `gfx_gpu.h` (typed accessors; only gpu files include it), `gfx_gpu2d.[ch]`,
  `gfx_shader.[ch]`, `gfx_dialect.[ch]`, `gfx_pipeline.[ch]`, `gfx_spvopt.cpp`. Tests (label `gpu`; skip, 77, without a
  device): `render_gfx_dialect`, `render_gfx_gpu` (exact pixel compares), `render_gfx_gpu_mesh`, `app_gpu2b`.
- **Frames.** Live: `SDL_WaitAndAcquireGPUSwapchainTexture` in `gfx_frame_begin` (a minimised window is `GFX_FRAME_SKIP`),
  present mode from vsync, screen depth D32F. Headless: the window is never claimed; every frame draws into an RGBA8 target
  read back top-down by `gfx_read_pixels`. **Pacing (§3.9):** the swapchain wait replaces the swap's blocking and is
  reported in `gfx_last_submit`'s `swap_ns`.
- **Passes and uploads.** One pass open at a time; copies and uploads are queued and recorded before the next pass. Targets
  read back top first on both backends; a pass into a later-sampled target is compiled with `SM_RT_FLIP` (GL's layout).
  Uploads go through a ring of three staging buffers (`$SM_GFX_UPLOAD_MB`, default 16 each) with a per-frame budget; 2D
  drawers use a streaming vertex ring (`gfx_gpu_stream_write`); `gfx_gpu_side_upload_texture` is legal inside a pass.
- **Shaders.** `gfx_shader_compile(_async)`: glslang's preprocessor, `gfx_dialect_rewrite` (std140 blocks and sampler sets
  per stage, `layout(location)` matched by name), SPIR-V, optional SPIRV-Tools `-O` (`$SM_GFX_SPVOPT`, on), SPIRV-Cross
  reflection (bind by name: `gfx_program_sampler/_uniform`) and MSL, then `SDL_CreateGPUShader`. SPIR-V and reflection are
  cached in the import cache (`<root>/gpu/spv`). Worker pool `gfx_work_submit` (`$SM_GFX_WORKERS`). Debug:
  `$SM_GFX_DUMP_DIR`, `$SM_GFX_MSL_NONCE`.
- **Pipelines.** `GfxState` keys them; `gfx_pipeline_get` never blocks (a miss queues the build, logs "gfx: pipeline miss",
  calls the app's hook `stutter_note` and returns NULL); `gfx_pipeline_get_sync` for start-up and tests.
- **The mesh renderer.** `mesh_gl.c` keeps the public functions and forwards to `mesh_gpu_*` when `gfx_gl_active` is false
  (`mesh_priv.h`); one GLSL body (`mesh_glsl_src`, `mesh_spec_header`) serves both. A material's program compiles on the
  workers when its model uploads, its pipelines are prewarmed (`gfx_pipeline_prewarm`) and a shared "uber" program draws
  it meanwhile; the LOADING barrier waits for them (`mesh_programs_pump`), so nothing compiles on the main thread after
  init. An unpredicted state is one skipped draw, recorded in `gpu/meshstates` for the next run. A `MeshTarget`'s passes
  are flipped so its memory is GL's. `$SM_MESH_DEBUG`, `$SM_MESH_STATS`, `$SM_MESH_UBER=1`.
- **Dear ImGui.** `imgui_impl_sdlgpu3` in gpu mode, `imgui_impl_opengl3` in gl mode.
- **Build.** CMake `SM_GPU` (default ON when found): glslang, SPIRV-Cross and SPIRV-Tools from `SM_GPU_PREFIX` (on macOS
  `brew install glslang spirv-cross spirv-tools`; `SM_GLSLANG_*` / `SM_SPIRV_*` cache entries for another layout). Nothing
  is vendored. `-DSM_GPU=OFF` builds GL only.

**The rhythm fight** (`rhythmfight.[ch]`, `app/rfaudio.[ch]`, `--rhythm-fight BPM`, tests/rhythmfight.c; design and
measurements in research/ui/rhythm_fight.md). Two CPU fighters trade blows live in the sim, a contact (a hit, trade, clank,
shield or dodge) on every beat it can reach. `smashengine --rhythm-fight BPM [--game G] [--rf-every N] [--rf-kinds MASK]
[--rf-rules MASK] [--rf-hitstun F] [--rf-heal PCT] [--rf-air MASK] [--rf-kb X] [--rf-no-pack] [--rf-no-turbo] [--rf-align]
[--no-click] [--beat-report] [--seed N]` is a quick match with both ports the conductor's, stocks 99.
- *The conductor* (a function of the World and the seed) picks each exchange's kind from a shuffled bag (hit, trade, clank,
  shield, spot dodge, roll) and alternates the attacker. Exchanges chain from contact to contact, up to 3 planned ahead
  from the state the lookahead predicts, the live checksum compared at each start. The lookahead runs the real engine in a
  scratch Sim loaded from a snapshot: the defender's movement, the attacker's approach and normal (ground and aerial),
  fitted so the contact lands on the beat, and the defender's response. A kind with no plan falls back to a hit, then the
  other attacker, then a missed beat. A percent past `--rf-heal` (80) resets both to 0.
- *Mode rules, not speed* (the game stays at 60 ticks a second), committed to `World.params` for this match only: the
  act-out rules `rule.act.hitstun` / `shieldstun` / `landing` / `dodge` / `getup` / `rebound` (a new input leaves the status
  through the gates its own IASA runs once the lag is over), Turbo with Turbo-always (`World.rules.turbo`), air params
  (`--rf-air`: an extra jump, faster drift, less air friction, knockback x0.7 as `rule.kb.mul`) and a pack of speeds and
  lags.
- *Sound*: a click on each beat. *The blob* (the default, `--rf-sound blob|gate|all|burst`): around each note only the
  contact's hit sound plays (`rhythmfight_blob_pick`), shaped to one burst (`AuVoice.shape_*`) and delayed by the mixer so
  its measured attack lands on the note's frame; other game sounds are muted (`--rf-others DB`). The planner aims one tick
  early (`--rf-shift N`). Sound leads and attacks are measured offline (`--audio-wav`) and cached per game in
  `<cache>/<game>/rhythmfight_sounds.txt` / `_blobs.txt` (`$SM_RF_SOUNDS`, `$SM_RF_BLOBS`).
- *Chart targets*: in list mode (`RfConfig.list`, `rhythmfight_set_targets`) contacts go on a chart's notes; notes closer
  than `RF_MERGE_GAP` (15 ticks) merge (`rhythmfight_merge_targets`); an unreachable target is skipped, never moved; a gap
  over 150 ticks is a rest. *Filler* (`RfConfig.filler`, on in list mode; `--rf-idle` / `--rf-filler`) fills waits with
  neutral play that touches nobody. *Critical blows*: `rhythmfight_set_blows` / `rhythmfight_blow_winner`. The rhythm
  studio's preview runs it ("The rhythm studio"); `--rf-chart PATH` runs a chart's notes.
- *Games* (research/ui/rhythm_fight.md §16): the conductor's questions go through `RfGameOps` (`rhythmfight_game.h`), one
  file per game (`rf_melee.c`, `rf_ssb64.c`, `rf_brawl.c`, `rf_sm4sh.c`, `rf_ultimate.c`) registered in `rf_games.c`; each
  game's sim reads `rule.act.*`, `rule.kb.mul` and Turbo-always for this mode (`<game>_act_window` / `_act_cancel`). Melee
  plays on Final Destination, SSB64 on Dream Land (no spot or air dodge), Brawl, Smash 4 and Ultimate on Final Destination;
  Ultimate's rollouts are slow enough that a live fight stalls at its plans. Rhythm mode runs two fighters of one
  registered game on ports 1 and 2.
- `--beat-report` prints the summary and every exchange. Dev: `$RF_DEBUG`, `$RFA_DEBUG`. Tested by `app_chartfight` (`--game
  G [--fighters A B] [--stage S]`, `--chart PATH`, `--gaps`, `--contests`) on `data/rhythm/fight_test.toml`. Not supported:
  specials and grabs, netplay (it writes the sim between ticks).

**The victory studio** (`app/bumperstudio.cpp`, `--bumper-studio [--studio-game G]`): a quick match in the window's top
left (game, stage, stocks, up to four CPUs or pads) is kept (`main.c` vs_record: a first-tick snapshot and every pad).
PLAY ENDING replays it fast (vs_fast_forward, unpaced and quiet, stopping one drawn frame on each hit the victory screen
keeps so its screenshots are this build's, `matchshot.h`) to where PLAY starts (the last second, the decision or the
victory screen), then plays the ending full window with the game's own presentation; REPLAY again, Esc or BACK to return.
The studio sets the room's day / night and the theme background (`css_bg_try`); choices live in
`data/victory/victory_studio.toml`. SAVE writes `<cache>/victory_matches/<time>.smvs` (a savestate, never the repo; plays
only on the build that wrote it). The Play section forces the day transition's kind (`victoryfx_force_kind`) and the
paper's entrance (`paper_anim_force`), as `$SM_VTRANS_KIND` / `$SM_VICTORY_ANIM` do. Dev: `SM_VS_FROM=0|1|2`,
`SM_VS_AUTO=N` (unattended), `SM_VS_AUTOSAVE=1`, `SM_VS_NIGHT=0|1`, `SM_VS_DAYKIND`, `SM_VS_PAPER`, `$SM_VS_PLAY_FILE`.

**The silhouette lab** (an experiment; `app/silab.cpp`, `--silhouette-lab`): poses random fighters on random attack or
launch motions side-on and rates each frame's silhouette (limbs by distance transform, reach, contrast, hull spread; for
victims elongation and lean). Dev: `SM_SILAB_AUTO=N`, `SM_SILAB_GAMES`, `SM_SILAB_LOG`, `SM_SILAB_ROLE`, `SM_SILAB_COMPARE`.

**The day match end: slow motion and a hard cut** (`ui/vtrans.h` VTE_DAY). By day (not `$SM_DAY_CLASSIC`) the decision picks
the end kind VTE_DAY: no wireframe, no wipe. The victory lap runs through the whole GAME! window at a third of the pace (a sim
step every `VTE_DAY_SLOW` = 3rd tick, control kept, nobody KO'd), the HUD live, the game's own GAME! sign over it; the
effects' clock follows the sim's steps (`vtrans_end_lag`, app/effects.c), so the final KO's blast slows too. The GAME! window
(133 ticks) and the results' opening tick are unchanged; the day scene is built in the step that opens the results (handoff
`VT_GAME_TICKS + 1`), so the next frame is the victory screen. Night keeps the wireframe; an MLG final blow keeps its own
end. The pace is synced (`FsState.end_kind`). Each slowed step holds 3 frames (no pose interpolation). Dev: `$SM_DAY_WIRE=1`
(this machine, never in a room) gives the day the wireframe end; `$SM_SHOT_END=1` makes `--shot-at` / `--quit-at` count the
GAME! timer, then `134 + the results' tick`.

**PRESS START**: the victory screens' prompt is in the UI's subheading face (UI_FACE_SUB), `PS_H` 5 units high, on the day
scene (fading in from `max(free_at, RESULTS_GENERIC_START_TICK)`), the classic day screen (blinking), the MLG winner scene,
and the night screen (half the day's opacity, bottom centre, fading in from RESULTS_GENERIC_START_TICK).

**The night victory screen** (`results_generic.c` results_night_emit, `app/audio.c` night_voice; plan in
research/ui/night_variations.md). When the room is at night (`session_night`) the victory screen is its own screen: a black
ground and, by default, the full-window wire close-up below; none of the day's paper, boxes or theme background (main.c
skips `cssview_backdrop`); START as by day. Everything is presentation keyed off the synced winner, seed, match counter and
results tick: peers with the same files show the same.
- *Sound.* No results music and no game announcer (`results_narrate` emits nothing at night). The night song (a jingle per
  match) plays on the music bus from results tick 1, levelled to the themes' target. Narration is off by default
  (`app_audio_night_narration`: the studio's switch, else the default; on only for the MLG winner scene's own lines);
  `$SM_VICTORY_NARRATOR=1` brings it back: "This game's winner is" (`data/victory/voice/<voice>/lead.wav`, rendered by
  `tools/voice/render_voice.py`, `$SM_VICTORY_VOICE` picks another voice) at results tick 15, then the winner's name
  (`names/<manifest id>.wav`), or the theme's TTS narrator when it has one.
- *The pool* (`app/nightpool.[ch]`): `data/victory/night/images/` (PNG, JPG, BMP, TGA) and `jingles/` (WAV, MP3, OGG, OPUS),
  every file in unless `night.toml` switches it off (`off = "<kind>/<file>"`). A jingle per match and an image per scene are
  picked by a hash of the session seed, the match counter and (for an image) the scene's pose tick; the victory studio's
  every PLAY rerolls (`nightpool_reroll`). The studio's "Night" section lists both with switches, previews and delete; files
  are added by path or by dropping them on the window. Dev: `SM_VS_NIGHT_IMPORT=a.png,b.mp3`.
- *The variations* (`app/nightvar.[ch]`): `data/victory/night/variations.toml` holds a `[key]` section per variation:
  `weight = <n>` and `jingle = "<file>"` lines (a `*` suffix names every jingle it starts, nightvar.c `entry_names`; none
  listed means any switched-on one). The top-level `default = "wire_closeup"` (also the meaning of no line) is shown on every
  night match: its screen waits for its replay (nightwcu.c idles until `nightrec_ready`); `default = "weights"` returns to
  the weighted draw (`nightvar_pick`, among variations that are built, weighted above 0 and whose condition holds,
  `nightvar_condition_ok`). Ahead of either: a forced variation (`$SM_NIGHT_VARIATION=<key>`, the studio's "PLAY shows",
  saved as `variation`), the hex TV switch and, under the weights, a streak. audio.c picks the jingle among the variation's
  own (`nightpool_pick_if`). The ship step counts only the default's jingles as used (tools/ship/ship.py
  `night_default_only`). Dev: `SM_VS_VARIATION=<key>|random`, `SM_NIGHT=1` (night whatever the settings say).
- *The match log* (`app/nightrec.[ch]`): every match, local or netplay, keeps a log through fsession's pad tap
  (`fsession_set_pad_tap`): each World tick's pads, the victory-lap flag, percents and last landed hits (KillLog
  `land_tick` / `land_victim`), plus a `sim_save` snapshot every 300 ticks, at most 24 kept (when full, every other one goes
  and the spacing doubles). A rollback truncates it, so at the decision the log is the confirmed match. Replays step from
  the nearest snapshot with the logged pads (`nightrec_sim_at`, `nightrec_step`, `nightrec_hits`) and check the logged
  percents. It is recorded whenever the active variation replays it. Verified over loopback netplay with latency and
  jitter: both peers built the same scenes with no desync.
- *The default and its songs.* The default variation is the wire close-up (above) with narration off and its own
  songs. `python3 tools/music/import_victory_songs.py FOLDER [--content DIR]` adds every audio or video file of FOLDER
  to the user's song library (songs.toml and songs/ in the user content folder, never the repo) as
  `song:victory_<file name>` (a stereo MP3 and a video frame as art, via musictool.py; ffmpeg needed). A `<name>.info.json`
  beside a file gives title, artist, `url` and `credit`. The wire close-up's list is `jingle = "song:victory_*"`; with none
  imported, any switched-on pool jingle. While a library song plays, the music display and the now-playing card (§3.21)
  show it (main.c `night_jingle_card`). The song plays once; leaving the screen fades it out over 0.75 s (`nv_leave`,
  `NV_LEAVE_FADE`). Game adapters' teardown uses `au_voice_kill_adapters`, which spares voices started with
  `AuVoiceDesc.keep` (the frontend's own: the night song, the narrator lines).
- *Other variations* (weight 0 by default; reachable by weight, `default = "weights"` or forcing), each with its studio
  section and keys in victory_studio.toml:
  - `picture` (`app/nightpic.[ch]`, `UI_MODEL_NIGHT_PICTURE`): a 4:3 composite of the day screen's shots (`kf_shot_at`),
    built per shot by `nightpic_pre_frame` from the fighters' cutout, normals and the stage behind them through a CPU layer
    stack on the look `data/victory/bumper.toml`; the winner's hardest hits add frames (`results_night_kills`).
    `$SM_NIGHTPIC_DEBUG=<dir>`. *Light sphere* (`sphere`, `app/nightsphere.[ch]pp`, `sp_*`) lights the same poses from a
    glowing sphere with cube-map shadows; *The shadow* (`shadow`, `app/nightshadow.[ch]`, `sh_*`) shows only their soft
    shadow on the floor from above.
  - *The scenes* (`scenes`, `app/nightscene.[ch]`, `sc_*` / `pj_*` / `st_*`): up to 4 windows scored by damage, flurries, trades and KOs
    (`nightscene_choose`), replayed from the log in a Sim of their own with slow motion round the hit, a tracking camera
    per scene (`NsConfig.vary`), and the stage in a material picked per match (`NsConfig.mat_mask`; `SM_NS_MAT=bump|proj|
    chrome|brushed`, `SM_NS_ENV`): BUMP (an image plane fitted behind the camera move given the picture's bump-reflect
    material, with soft-edge modes `st_soft`), PROJ (projectors throw the image onto the stage), CHROME (the default: a
    mirrored environment) or BRUSHED. *The wire look* (`scenes_wire`) draws the same clips as triangle-edge wire with Canny edges on top
    (`$SM_NSW_<NAME>`). Dev: `SM_VS_SEED`, `SM_VS_SCENES`, `SM_VS_SCENE_SET=key=value,...`, `SM_NS_CARD`, `SM_NS_DEBUG`,
    `SM_NS_TRACE`, `SM_NS_DUMP`, `SM_NS_SLEEP=<ms>` (pacing headless runs; 40 ms is safe).
  - *Near miss* (`near miss`, `app/nightmiss.[ch]`, `nm_*`): the scenes' machinery on the attacks that came closest without connecting
    (`nightmiss_scan` grows each hitbox against the opponent's hurtboxes with its game's own test, skipping shields and
    intangibility); `SM_NM_GAP`.
  - *The rewind* (`rewind`, `app/nightrewind.[ch]`, `rw_*`): the match backwards from a fixed camera, built from the log in snapshot
    intervals, keys and reversed chunks; `$SM_RW_TRACE`. `flat` (`app/nightflat.[ch]`, `flat_*`): windows straight on with
    no perspective (`models_set_ortho`). *The void* (`void`, `app/nightvoid.[ch]`, `void_*`): windows on the stage without its
    background, using the stage split (`models.c` `ModelsSplit`, opt-in: each game's background pass plus a geometry
    heuristic, with per-stage overrides in `data/victory/night/void_stages.toml` edited from the studio's part picker;
    `$SM_VOID_SHOW=0..3`). `solitaire` (`app/nightsol.[ch]`, `sol_*`): the busiest stretch drawn over its own trail, the
    Windows Solitaire win cascade; `SM_SOL_DUMP`. `ant` (`app/nightant.c`, `ant_*`): a wide floor camera looking up, the best
    three windows in slow motion.
  - *Cutout* (`cutout`, `app/nightcutout.[ch]`, `ct_*`): stills from their own camera presets with the fighters as construction paper
    over the stage; `$SM_CT_TRACE`, `$SM_CT_DUMP`.
  - *The terminals*: `netstats` and `streak` (`app/nightterm.[ch]`, `tm_*`): a terminal look with the fighters' spinning silhouettes.
    netstats lists round trips and this machine's rollback counters (`NetplayStats`, local only, so each peer shows its
    own view; netplay only); streak shows a player who won this and the two previous matches with the same fighter
    (recorded locally, so a late joiner may disagree).
  - The hex TV (`app/nighttv.[ch]`, `NV_HEXTV`): a hexagonal screen assembling from pieces on a diagonal sweep while the
    match end's wireframe lingers, then the fighters as line art. `NTV_DEFAULT_ON` 0; `$SM_NIGHT_HEXTV=1` per machine makes
    it every night screen.
  - `nightvar_pick` is latched once the results are up, so a variation ready late never takes over mid-show.
- *Beats* (`app/nightbeat.[ch]`, `app/nightbeat_ui.cpp`): a sidecar per night song,
  `<data>/victory/night/beats/<ref>.toml` (`bpm`, `offset_ms`, `length_ms`, `beats = [ms...]`, `cues = [beat indices]`),
  written only by the studio's Save; a song without one is detected in memory (`nightbeat_set_song`, `rhythm_beats.c`).
  `nightbeat_warp` snaps each segment's end to the nearest cue (else beat) within [-25%, +40%], remapping only the local
  shot clock (`results_night_warp`, `nightscene.c scene_at`). API: `nightbeat_next_cue`, `nightbeat_next_beat`,
  `nightbeat_song_ms`, `nightbeat_song`. The studio's "Night: beats" editor shows the waveform, beats and cues (click adds,
  drag moves, right-click deletes, C toggles a cue, T taps, Space plays; auto-detect, save). Dev: `SM_VS_BEATS=<ref>`,
  `SM_VS_BEATS_DETECT=1|2`.
- **The wire close-up** (`app/nightwcu.[ch]`, variation `NV_WIRECU`, key `wire_closeup`: the default night screen). Stills
  of the match drawn as wire on black, full window. Only the fighters are drawn (`SM_WCU_BG=1` adds shards, strands, dust
  and cracks made in the composite shader); the attacker's wire is cyan, the victim's periwinkle. The hidden-line layer
  (`MESH_CAPTURE_WIRE`) dominates; an x-ray layer with no culling (`SM_WCU_XRAY` 0.45, `mesh_set_wire_xray_both`) shows the
  far side faintly; outline, depth contours and a halo come from a position capture. GPU backend only.
  - *The wire close-up, scenes.* A looping sequence of `SM_WCU_SCENES` (10) scenes from the match log. Each animates in over
    `IN` (2.0 s), holds `HOLD` (2.6 s) and animates out while the next comes in (two slots, each its own Sims and targets).
    The fighters are frozen at the scene's last tick; only the camera moves. *Types* (dealt by `W1`..`W5`, default
    3,2,2,2,1, shuffled by the seed, or `ORDER`): **1, pair** (the hit's two fighters on an orbit of `TURN` degrees, the arc
    chosen so their hulls stay apart and inside `FILL` at every view); **2, victor** (the winner just after a strong hit);
    **3, victim** (the victim at its launch); **4, dutch** (the impact rolled `DUTCH` degrees; overlapping fighters nudged
    apart on screen, the draw's move only, `NUDGE`); **5, ant** (from under the pair, at most `ANT_TILT` off straight up).
    *Moments*: the log's landed hits scored by damage plus 25 for a KO, the strongest free one each type allows (`STRONG`),
    at least `APART` ticks from the others, else an ant's view on a free stretch.
  - *Animate-in and out* (`mesh_set_wire_in`, `MESH_CAPTURE_ANCHOR`): every triangle and shed piece flies in as one rigid
    piece (turned, scaled, offset, transparent) on a diagonal sweep from the top left, and out the same way reversed. An
    anchor pass gives each triangle one texel (`gl_VertexID / 3` plus a per-call base spanning only the triangles the call
    draws, `render/mesh_gpu.c` `win_span`), so its three corners share a pivot.
  - *Limb shed* (types 1-3; `mesh_set_shed`, `mesh_set_shed_bones`, `models_joint_capture`). The victim's skeleton is read
    at the detach tick, one rule for every game from the joint tree alone: a child is significant when its reach plus bone
    length is at least 18 % of the skeleton's size; the hips are the first joint with two significant children; the spine
    runs to the chest; the core is the hips' ancestors, hips, spine and chest, every other joint an extremity's. `EXT_P`
    (0.75) of the extremity triangles are shed, leaving holes. The anchors sample the victim at up to `SAMPLES` ticks along
    its path; each piece lies still where its velocity from there (`VANIM`, `VLAUNCH`, `VMAX`) plus an outward kick from the
    impact (`SPREAD`, `KICK`, `SCATTER`, `SCATTER_MAX`) took it, turned up to `TWIST`, drifting only by `EXPAND`.
  - *Line styles* (`SM_WCU_STYLE`): `walk` (the default) walks strokes along the mesh's own welded edges: `WK_SEEDS` walkers
    take turns along untaken edges, preferring straight on (`WK_STRAIGHT`, `WK_PERSIST`), passing a corner at most
    `WK_VISITS` times, jumping to an untouched corner when stuck (`WK_JUMP`), until `WK_EDGES` / `WK_MAX`; `traced` (*The wire close-up, traced lines*) lays
    `TR_LINES` Poisson-spread strokes per fighter along the nearest bone; `wire` draws the true triangle edges. Walk and
    traced build segments on the CPU (`app/wiretrace.[ch]`, test `app_wiretrace`) from a non-blocking readback of three
    corner passes (`mesh_target_read_start` / `_poll`) and draw them in the wire pass's fragment shader from a grid data
    texture.
  - Tunables are `SM_WCU_<NAME>` (the names above and WIDTH, TIGHT, YAW, TILT, PUSH, HIT, colours). Dev:
    `SM_NIGHT_VARIATION=wire_closeup`, `SM_WCU_ONLY=<n>`, `SM_WCU_CLOCK=<s>`, `SM_WCU_IN_LOOP=<s>`, `SM_WCU_AB=1`,
    `SM_WCU_TRACE=1`. The traced lines take a few frames, so capture with `SM_SHOT_SEQ=T,T+1` (keep the second) and
    `SM_MLG=0`. *Known gaps:* the hulls are hurtboxes, so swords and capes can overlap or crop; the framing ignores the
    shed pieces.
- *The games' sounds held off* (`app/audio.c` `night_screen`, `engine/audio/au_mix.h` `games_quiet`). The results keep the
  winner as a live fighter on the player's pad (`resactor.h`, `reslive.h`), so on the night screen, where it isn't shown,
  nothing the sim makes may be heard. From the screen's first frame (a night room's results, not the MLG winner's scene nor
  a mode that owns the sound, the Rhythm Game's `game_quiet` / `music_quiet`): the match's voices fade out over 50 ms
  (`au_voice_release_adapters`, loops and stage beds included), no sim event but `SM_EV_UI` reaches an adapter (`fx_want`,
  decided at the event's own step, so a rollback gates exactly the screen's ticks), and the mixer refuses every voice not
  started with `AuVoiceDesc.keep` while the screen is up (`AuMixer.games_quiet`). `keep` marks the frontend's own voices:
  the song, the narrators' lines (`narrator.c`), HUD clips, the challenger's siren. The screen's re-simulations have no
  event sink and are silent anyway. By day the results fighter's sounds stay. Dev: `$SM_AUDIO_VOICELOG=1` logs each voice
  started, `$SM_NIGHT_NO_SONG=1` leaves the song out of a render, `$SM_NIGHT_MUTE_OFF=1` switches the hold off. Test:
  `tools_app_night_mute`.
- *Dev, captures*: `$SM_DEMO_RESULTS_START=N` (a scripted run's P1 presses START N ticks into the results); with
  `$SM_SHOT_RESULTS`, `--frames-out`'s `--frames-from/to` count the victory screen's ticks, as `--shot-at` does.
- *The match end's wireframe* (`app/victoryfx.c`): straight lines by default; `$SM_WIRE_CLOTH=1` (`VFX_CLOTH_DEFAULT` 0)
  draws each edge as a wispy strand (`VFX_STRAND_FN`) with faint background strands (`VFX_MIST_N`). With the hex TV on, the
  edges linger to `NTV_WIRE_FADE_AT` and fade into the results (`victoryfx_wire_night`, `nighttv_bridge_draw`).

**The victory screen** (`ui/results_pool.[ch]`, `ui/results_generic.c`, `ui/vtrans.[ch]`, `app/victoryfx.[ch]`,
`render/meshwire.[ch]`). Every game ends the same way:
- *The pool.* `kResultsScreens` (results_pool.c) lists the victory screens (name, emit function, START tick). Each match's
  screen is dealt from a shuffled bag: rounds of n, each a Fisher-Yates permutation keyed by the session's seed and the
  round. `results_pool_deal(seed, match, n)` is pure and `results_pool_screen(st)` reads `FsState.seed` and `match_count`,
  so peers, spectators, replays and resimulations agree. *Adding a screen*: write its emit (`results_generic_emit` is the
  model; a synced surface, ui.h rules), add its line, bump `NETPLAY_BUILD_ID`.
- *The generic screen* (entry 0, START from tick 90; `ui/paperfx.[ch]`). A 4:3 sheet of paper (an 8 margin, a 20 caption
  strip, a soft shadow, a slight rest tilt) comes on with one of `PAPER_ANIMS` (8) entrances dealt by `paper_seed(session
  seed, match, winner)`: drop, spin-in, pop, slam, flip, unroll, flutter, swing; each lands by `paper_land_tick` and then
  floats. The strip is stamped "<NAME> WINS!" two ticks after it lands. The background is the theme's select-screen
  backdrop (`cssview_backdrop`). The picture is the match's own screenshot (`app/matchshot.[ch]`, `UI_MODEL_MATCH_SHOT`):
  the frame drawn right after each hit the kill log keeps and at the decision, captured as drawn (a 4:3 cut kept on the
  GPU). In the studio's PLAY the frame is chosen instead (`matchshot_pick`, `matchshot_plan`, `MS_*`): a first silent replay
  collects every landed hit and notes body boxes; for each hit the first frame after the impact where the victim is
  launched, within `MS_GAP_MAX` of the attacker and in front of it (a KO relaxes to `MS_GAP_MAX_KO`); the gallery (at most
  `KF_PER_PLAYER`, 8) is every KO, each attacker's hardest hit, then the rest, 90 ticks apart, the deciding KO last,
  captioned "HIT i/n" / "KO i/n". A peer without the frame shows a placeholder card in the winner's colour. The kill frame
  is also emitted as `UI_MODEL_KILL_FRAME` flagged `UI_MODELF_STILL` (a source for the night composite; drawn as nothing).
  Draw-list commands (uidl.h, ui_render.c, both backends): `UI_CMD_QUAD` (a turned rect, gradient or feathered edge),
  `UI_CMD_TRI`, `uidl_text_rot`. UI code has no libm: `pf_sin` / `pf_cos` are a corrected parabola (error 0.001). Dev, this
  machine only: `$SM_VICTORY_ANIM=0..7`, `$SM_VICTORY_BG=0..4`. Session logic: places, stock ranking, the theme popup,
  no-contest and pause-quit rules, `results_narrate`, START back to the select screen.
- **The fighter boxes** (`results_generic.c`; UI units, 320 x 180): the winner's box is a tall rectangle at the right
  (`RG_WIN_X/Y/W/H` = 216, 5, 98 x 170); the others' boxes are a row under the paper (`RG_LOSE_Y/H` = 129, 42, right-aligned to
  `RG_LEFT_W` = 210), 2nd place nearest the winner (`RG_LOSERS_RIGHT_TO_LEFT`); each a `UI_MODEL_RESULT_FIGHTER` command in the
  player's colour, sliding in from tick 20. The losers loop their game's **lose** (applause) motion (`results_scene`). **The
  winner is controllable**, run by its game's real fighter code from its own synced pad.
  - *The live winner* (`reslive.[ch]`, `fsession.c` `results_handoff`). The match's own World goes on into the results. At
    `RES_HANDOFF_TICK` (`VT_LAP_END` + 1, the screen covered) the handoff puts every other body away as an eliminated
    player's, removes every article, item and stage entity with its sounds cut first (`GameModule.results_silence`), swaps
    the match's assets for a flat copy (`resactor_make_flat`: one floor +-`RA_FLAT_HALF` canonical units long with the match
    stage's floor surface, built by `match_assets_with_stage`), resets the stage (`world_reset_stage`), places the winner by
    its game's own wake (`sim_place_fighter` / `sim_place_body`) and sets `World.rules.results` (`rules.lap` stays, so no KO
    fires). It is a deterministic function of the synced World, and rollback is exact with no ring (the World is in the
    snapshot and checksum); only the box camera is context (`ResLive`). It declines for a split, hybrid or video-mask
    match, no winner or a winner mid-revival. From the results' first tick `results_step` steps it with the winner's pad
    (`resactor_winner_pad`: a human winner still in the room, START removed, neutral while the theme popup is open; a
    loser's pad is never forwarded). The match's effect adapters stay alive and bound (`app_effects_tick`), and
    `res_actor_scene` draws the World's articles with each game's match draws and the effects list into the box
    (`models_set_effects_source`, the view in the World's own units, the box's viewport restored per op by
    `mesh_gpu_apply_vs`). Held items and stage effects are not drawn.
  - *Taunts* can't be interrupted in a match; the results-only `GameModule.results_cancel` leaves one on the next input (any
    button but START, a stick or trigger past `RA_STICK_DEAD` / `RA_TRIGGER_DEAD`, a new D-pad press) by the game's own
    change to Wait after stopping the fighter's sounds.
  - *The sandbox* (`resactor.[ch]`, the fallback, `$SM_RES_SANDBOX=1`): a Sim of its own with the winner alone on the flat
    stage, presentation only, with a ring of its own state (`RA_RING` 32 ticks) for rollbacks.
  - **The camera** (`rescam.[ch]`, constants at the top of `rescam.h`) is centred on the fighter at a fixed distance, so
    nothing drifts. It orbits (`RESCAM_ORBIT_DEG`); any input while armed boosts it (`RESCAM_BOOST_VEL`) toward the profile
    view (`RESCAM_PROFILE_YAW`) on a critically damped spring (`RESCAM_SPRING_W`), lingers `RESCAM_LINGER_TICKS`, then
    eases back into the orbit; it re-arms after `RESCAM_REARM_QUIET` ticks without input.
  - Tests: `frontend_rescam`, `frontend_resactor`, `frontend_reslive`, `frontend_party` F / G / H, `frontend_taunts`. Dev:
    `$SM_RES_DEBUG`, `$SM_RES_FRAME`, `$SM_RES_PAD="tick:buttons:sx:sy[:cx:cy];..."`, `$SM_RES_TAUNT="up,300;cancel,330;..."`
    (both enter the session's own step: never in a room), `$SM_PERF=1`.
- *Kill frames* (`killframe.[ch]`, `models.c` `kf_scene`).
  - *The log* (`KillLog`, `FsState.kills`: synced and hashed). After each step (`track_kill_frames`) every hit on a player's
    active body by another player (a non-muted `SM_HEV_HIT` or an `SM_HEV_DAMAGE`, credited to `HitEvent.owner`'s port)
    records a candidate under [victim][attacker] at `KF_PREHIT_TICKS` before the hit's step; a stock lost credited to `by`
    (`MatchStats.last_hit`) commits [victim][by] as a kill frame (a ring of `KF_PER_PLAYER`). Self-destructs commit nothing.
  - *Moments*: BEFORE (the logged tick), IMPACT and AFTER, derived from the one tick (`kf_moment_tick`); `KF_SHOW_MOMENT` is
    BEFORE, `$SM_KF_MOMENT=before|impact|after` overrides it locally.
  - *The poses* (`KfStore`, presentation): a ring of recent ticks' fighter bodies and a pool of copied poses keyed by match
    and tick; a load drops and recaptures past the loaded tick, so the store matches a straight run (`frontend_killframe`,
    `kf_check.h`). The draw list carries only ticks and ports.
  - *The sequence* (`kf_shot_at`, pure): the deciding KO first, then the others, each held `VICTORY_FRAME_HOLD_TICKS`;
    failsafes: the winner's last landed hit, the decided tick's pose, a plain pose.
  - *The scene* (`kf_scene`): the pose rebuilt in a Sim of its own on the match's assets, only the fighters (attacker, victim
    and any within `KF_OTHERS_RADIUS`), studio lighting, a 3/4 camera (`KF_CAM_*`) fitted to the hurtboxes. Constants live
    in killframe.h and models.c.
  - `$SM_SHOT_RESULTS` makes `--shot-at` / `--quit-at` count ticks into the victory screen.
- *The classic day end* (`$SM_DAY_CLASSIC=1`, this machine, never in a room; `vtrans_day_classic`). *Light mode's
  transition* (`ui/vtrans.[ch]` `vtrans_at_light`, `vtrans_light_pieces`), after SSB64's (`ifCommonBattleSetInterface`
  freezes the frame under "GAME!", then `lbTransitionMakeTransition` breaks a photo of it into pieces over the results):
  the frame at `VT_START` is held whole (`VT_FREEZE`) to the results, whose first `VTL_TICKS` (40) ticks the photo's pieces
  leave one of `VTL_KINDS` (4) ways dealt from the synced match (doors, blinds, blocks, falling board); a pure function of
  (tick, alpha, seed). `$SM_VTRANS_LIGHT=0|1`, `$SM_VTRANS_KIND=0..3`. *The stage game's own end* (`ui/vtrans.h` `VTE_*`,
  `app/gameend.[ch]`; claims ult.rules.game-sequence, ult.end.result-card, sm4sh.rules.last-stock-end, sm4sh.end.timing):
  on an Ultimate or Smash 4 stage the lap is paced as that game paces its end (`FsState.end_kind`, `vtrans_end_steps`, so
  every peer steps the same lap): Ultimate's slowed records, black ink and the winner's series mark on a card (results at
  t 251); Smash 4's freeze on the sign, slowed records and a white stroke (results at t 131).
- *The final blow* (`ui/vtrans.h` `VTC_*`, `app/gameend.c` `gameend_closeup_*`, `GameModule.ko_predict`; claim
  sm4sh.end.ko-zoom). By day on a Smash 4 stage, a hit that the victim's game's own KO check (the launch alone, read-only
  after the hit's step) sends out on the last stock of the last two players starts Smash 4's zoom onto the two, held
  through the stop (`fsession.c closeup_check`, synced `FsState.closeup*`, `vtrans_closeup_kind_for`). Ultimate's finish
  camera (`VTC_ULT`, claim ult.end.finish-camera) is kept in code but off. A close-up whose KO doesn't come gives up 240
  ticks later. `$SM_FINAL_BLOW_AT=T` (local sessions) sets one up for captures.
  *The MLG theme's final blow* (`ko_cinematic = "mlg"`, VTC_MLG; research/ui/mlg_theme.md): a 33-second cinematic on the
  theme's song, one timeline in `ui/mlgcine.h` (a pure function of the close-up tick, so a rollback is a seek), drawn by
  `app/mlgdirector.c` and its shot modules, cut on fixed beats (`mlgcine_beat`): the victim's angles, the winner's run and
  jumps, the scope's crosshair beats to the shot, then three of the winner's best moments replayed from the match log under
  montage overlays (`app/mlg_hype.[ch]`), the pause and the resume. All presentation: the sim's pacing (`mlgcine_steps`) is
  fixed.
- *The victory lap and the transition*. At the decision the result is LATCHED (MatchStats stop counting; a player leaving
  now only marks DISCONNECTED) and the sim runs on with the players' control, while `World.rules.lap` (MatchRules.lap,
  synced) keeps anyone from being KO'd: the core's `rules_step` counts no KO and every game's blast-zone check passes (SSB64
  `ssb64_dead_check`, Melee `dead_check`, Brawl `brawl_check_dead`, Smash 4 and Ultimate `ko_check`). The match's audio keeps
  playing. The night timeline (ticks of the GAME! window; ui/vtrans.h, a pure function of the timer):

  | Ticks | Phase | What shows |
  |---|---|---|
  | 1 to 30 | LAP (`VT_START` 30) | the live game: the final KO's effect and the KO'd fighter's exit, "GAME!" over it |
  | 30 to 48 | BURST (`VT_BURST_TICKS` 18, eased out `VT_BURST_EASE` 2) | the LIVE frame (drawn into the screen copy each frame) over the wireframe, opening in a soft-edged circle (`VT_BURST_SOFT` 0.35) from the KO's screen point; the sim and the camera still run |
  | 48 | `VT_LAP_END` | the burst covers the screen: the sim stops, the camera freezes |
  | 30 to 130 | DRIFT (`VT_DRIFT_TICKS` 100) | every edge leaves its place with its own random linear and angular velocity, slowing to rest, shrinking a little, fading out |
  | 130 to 133 | DARK (`VT_DARK_GAP` 3) | the dark background; the results open at 134 (`FSESSION_GAME_TICKS` = `VT_GAME_TICKS` 133) |

  From `VT_START` the burst frames draw the match's UI (HUD, the stage game's 3D HUD parts and end sign, the UI's GAME!)
  into the copy after the world, so the circle takes it away and only the wireframe is left (`victoryfx_ui_gone`; light
  mode, the stage games' ends and the MLG cinematic keep their own handling). The UI's "GAME!" text leaves at `VT_TEXT_UNTIL`
  (75); the games' own signs stay to the results. Before `VT_START` the world draws as usual; from it to `VT_LAP_END` each
  frame's world goes into the screen copy (`gfx_gpu_screen_capture_begin/end`) and is drawn over the edges with the burst's
  mask; after it the edges alone. The stage's edges are recorded once in world space at the first transition frame; later
  frames record the camera alone (`meshwire_begin_camera`). Layers, back to front: the dark clear colour, the wireframe
  (additive), the live frame (premultiplied). `$SM_VTRANS_FRAME` (debugging): the live frame alone, dimming to black.
- *Where the fighter went out*: read once at the first decided frame from synced state: the player eliminated last
  (`MatchStats.out_order` == `nout`) and its body's position. Each burst frame projects it for the burst's centre, held
  within `VFX_BURST_EDGE` of the screen keeping its direction; behind the camera, the point is held within the stage's
  centre +- `VFX_ORIGIN_MARGIN` R. No KO found: the stage's centre.
- *The scatter*: each edge (cut into at most `VFX_CUT_MAX` pieces when longer than `VFX_CUT_LEN` of the screen) leaves its
  true place with its own random velocity and turn, eased out as (1 - e^-kt) / (1 - e^-k), shrinking and fading; the
  randomness is a hash of the edge's index, the same on every frame and machine. Drawn through each frame's camera,
  additive. Tunables at the top of app/victoryfx.c (compiled into the shader):

  | Constant | Default | What it sets |
  |---|---|---|
  | `VFX_V_MIN` / `VFX_V_MAX` | 0.25 / 0.6 | an edge's travel by the time it rests, x R |
  | `VFX_SPIN_MAX` | 2.5 | an edge's most turn, radians |
  | `VFX_MOTION_EASE` | 2.5 | the ease-out's rate k |
  | `VFX_GRAVITY` | 0 | a fall over the drift, x R |
  | `VFX_ORIGIN_MARGIN` | 1.15 | the KO's point held within the stage's centre +- this x R |
  | `VFX_BURST_EDGE` | 1.1 | the burst's centre held within this of the screen (NDC) |
  | `VFX_SHRINK_TO` / `VFX_THIN_TO` | 0.4 / 0.7 | the lines' final length / width, fractions |
  | `VFX_FADE_START` | 0.45 | where in the drift the lines start fading out |
  | `VFX_CUT_LEN` / `VFX_CUT_MAX` | 0.30 / 4 | the on-screen length (NDC y) past which an edge is cut, and into how many |
  | `VFX_PIECES_MAX` | 40000 | pieces at most |

- *The wireframe's source*: the stage models every game draws through the mesh renderer keep a compact copy of their
  vertices from upload (`mesh_wire_retain` around the stage uploads in models.c; 14 bytes a vertex). Edges are unique, back
  faces of culled draws and edges under 2.5 px skipped, at most 30 000 (the longest kept). Each edge carries its draw's
  camera; the camera with the most edges is the frame's, and backdrop layers with cameras of their own are left out.
  Fighters, items and effects are in the copy, not the wireframe. A big stage's first transition frame costs up to ~12 ms
  on the main thread.
- *Rollback and netplay*: the lap is synced (`MatchRules.lap`, the GAME! timer), so every peer runs the same lap. The
  presentation is keyed by the match and the decided tick; a rollback that takes the decision back drops it. The GL backend
  draws the lap live and no transition over it.
- *Tests*: `frontend_resultspool` (the bag, the generic screen's draw list, the transition's phases), `render_meshwire`,
  `frontend_results` and each game's test (START from tick 90, rollback identity through the end; the victory lap,
  tests/lap_check.h: survivors put past the blast line during the lap are not KO'd and the latched result stands),
  `frontend_party`.
- *Known gaps*: no occlusion in the wireframe (hidden edges show); stages drawn mostly as wallpapers (SSB64's backdrops) give
  a thin wireframe.

**Day and night** (`RoomState.night`, `session_night()`, `PAD_SYS_NIGHT`, `SESSION_CONTENT_NIGHT`). The room is at DAY (the
plain Smash UI) or NIGHT (the themed one: which UI themes and ending screens appear depends on it). It is **one shared
value**, `RoomState.night`, synced like the rest of the room and read only through `session_night(&FsState)`, never
`LocalSettings.night`. It **starts** as the host's setting (`LocalSettings.night`): the app puts it in the content's flags
(`SESSION_CONTENT_NIGHT`), the content rounds take stream 0's, and `fsession_init` seeds `RoomState.night`. It **changes**
only by the host's night frame: a system frame (pad.h, code 4, 0 day / 1 night in `cy`) on stream 0, applied by
`room_frames` at its tick on every peer (other streams' are ignored), so it rides the input stream through rollbacks and
spectators' feeds; a late spectator gets it in its snapshot. The request is stamped at the next tick that is neither in a
match nor under a barrier. In the shell: with no session the buttons edit the setting; in a local session they request
the change and keep the setting; in a room only the host's work, others see the shared value dimmed. Tests: `frontend_room`
E, `frontend_spectate` D.

**Day and night buttons, the theme rotation, the first night's popup** (research/ui/ship_plan.md "Day and night mode";
`app/daynight.c`, `party_rot_*`, `PAD_SYS_THEMES`, `PartyState.rot_*`). HOME has two buttons, DAY (sun) and NIGHT (moon).
Under them the room's theme list works like a playlist: SHUFFLE draws the next theme at a decided match's end
(`party_open_theme`) among the themes that may appear, none twice until every one has played and never the room's own
while another may (`PartyState.rot_played`); REPEAT (the default) keeps the room on its theme; a tick per theme says
whether the shuffle may draw it. Night-only themes (theme.toml `night_only = true`, `SessionTheme.night`) are listed and
drawn only at night; themes whose `requires` aren't met are never in the content. The ticks and mode are the host's
settings (`LocalSettings.theme_off` by name, `theme_repeat`), turned into a mask over the content's themes and stamped as
the host's `PAD_SYS_THEMES` system frame (code 8: `cy` bit 0 repeat, `sx` / `sy` the mask) on stream 0 outside matches
(`fsession_rot_frame`; `netplay_set_theme_rotation` in a room). Every peer applies it at its tick (`party_rot_apply`) and
draws the same next theme: no per-peer randomness. A guest's list shows the room's ticks dimmed. A room with no first theme
picked starts on the Default theme (`themes_first`). The content's themes are sorted by label (synced; the masks and
`PAD_SYS_THEME` index them) while the rows show this machine's list order, mapped back by `App.rot_map`. The first time
NIGHT is picked (`LocalSettings.night_warned`, saved), a popup warns that night mode turns on meme features and music that
can get a stream copyright-struck and points at HOME's MUSIC volume slider; it holds HOME's input until closed (with
`$SM_SHELL_DEBUG=1` it opens every time).

On HOME outside a session the side areas rest at 0.35 of their opacity (`SIDE_REST`, shell.c `side_fade`) and fade to full
(0.15 s) under the mouse or the focus; the theme list rests hidden (its area still live) and a click or A while it is below
0.6 only reveals it. Each row's tick box is a click target and pad stop of its own; the rest of the row picks the theme as
the current one (ringed in a light outline). Before a session that is `LocalSettings.theme` (the room's first theme); in a
local session or as a host it is the room's theme now: the host's `PAD_SYS_THEME` system frame (code 9: `cy` the content
theme) on stream 0, stamped and applied only outside a match (`netplay_request_theme`, `party_theme_select`; it counts as
played and replaces a theme already drawn for after the results). A guest's rows are read-only. Tests: `frontend_party`
(rotation), `tools_app_daynight`.

#### The trophy screen (a bonus; research/trophies.md)

Melee, Brawl and Smash 4 have trophies, 3D models on a stand with a name, a series and a description. The user's own files
are the only source: each game's provider (`trophy.h`, registered at start-up: `app/trophy_providers.h`) reads its list,
text and models when asked (through the game's importer, nothing stored) and draws one on its stand through the mesh pass;
the screen knows no game's format. `app/trophyscreen.[ch]` is a shell page (`SHELL_TROPHY`): a list of the names (up / down,
the wheel, a click; left / right change the game, or step ten), the selected trophy turning on its stand in a 3D rectangle
(`TrophyView`: camera, turntable yaw, `fit` = the figure's height with its stand on y = 0, the stand on or off), and its
name, series and description in a panel. It opens from HOME's small `TROPHIES` button (shown only when a provider has
trophies), from `--trophy-gallery`, or as the viewer of one with `--trophy GAME:ID` (the game's own entry name, "TyMario",
or its number or name); `--trophy-yaw DEG` holds the turntable, `--trophy-shots DIR [--trophy-step N]` writes one
screenshot per trophy of `--trophy GAME` into DIR (`melee_000_TyMario.png`, headless). Presentation only, never synced; the
screen keeps four models loaded and drops them when left.

#### The asset browser (a bonus; research/assets.md)

Every model and effect asset a game uses, grouped by what each piece is and does in the game, behind a stable id other
features look up and draw (`asset.h`: `asset_lookup`, `asset_ref_draw`, `asset_draw_id`). Providers per game
(`app/asset_providers.h`; Melee's is `app/asset_melee.c` over `melee_assets.h`'s catalogue) and the trophy providers
wrapped as assets (`asset_register_trophies`). `app/assetscreen.[ch]` is a shell page (`SHELL_ASSETS`: HOME's `ASSETS
(DEBUG)`, shown only with `$SM_SHELL_DEBUG=1`): a tree of groups (game > category > group), a thumbnail grid
(`app/assetthumb.[ch]`: rendered offscreen once, cached in sm_cache), and a viewer (orbit, clips played or scrubbed,
wireframe and bounds overlays, lighting presets; the id, role and evidence beside it, C copies the id). `--assets [GAME[:GROUP
| :ID]]` opens it (an id opens the viewer), `--asset-view CLIP,FRAME,FLAGS,YAW,LIGHT` holds the viewer for a screenshot.
`assetshot` (engine/frontend/tools) lists the catalogue, shoots assets and renders every thumbnail headless.

**The games page's media and the draw list's layers** (`shell.c` `library_panel` / `media_draw`, `ui_render.c` "layers",
`uidl.h` `uidl_layer`).
- *Layout*: a card's header is only the game's year at its top left. Its lines stack up from its foot (formats, file, the
  state, the import's bar and messages: IMPORTING n %, the bar, the detail line), so the physical-media drawing gets the
  room between; with more to say the media shrinks to fit. Every card is framed in the buttons' edge colour (`C_FRAME`).
  The medium is drawn in the game's colour (`game_color`) at 90 % opacity (`MEDIA_READY_A`) when the game is READY, in
  `C_DIM` at 30 % (`MEDIA_A`) otherwise, stroke 0.75 (`MEDIA_T`). A copy missing fighters says so in its detail line. Dev:
  `$SM_GAMES_STATES=R,B,A,F,R` (one letter per game: ready, importing, absent, failed) fakes states; `--shell-screen games`
  captures the page.
- *Scale*: one scale (UI units to the cm) for every card, the 12 cm discs 94 % of the room a ready card leaves. Real sizes:
  Wii / Wii U disc 12.0 cm, GameCube mini disc 8.0 cm, N64 Game Pak 11.6 x 7.66 cm, Switch card 2.1 x 3.1 cm. Each drawing is
  centred on the card's right edge and clipped to the card. Smash 4's disc has the logo cap's shallow arc and the ring just
  inside the rim.
- *Layers*: consecutive `UI_CMD_LINE` / `RECT` / flat `TRI` commands with the same non-zero `UiCmd.id` and colour are
  rasterized as one shape (`uidl_layer(dl, from, id)`): a 16-sample coverage mask at the target's resolution, the samples
  OR-ed (the union of the strokes), emitted as runs of equal coverage at colour alpha x coverage. That anti-aliases the
  strokes and makes an icon fade as one, with no double-blended overlaps. Used by the media, the devices strip's controller
  icons, the CONTROLS screen's controller (`shw_art_gc`) and the volume icons. A layer over 1 M pixels draws plainly.
  Presentation only (the id is zero on every synced surface). `$SM_UI_LAYERS=0` draws layers as plain triangles.

### 3.11 Spectators and late joiners

A client that JOINs a room already playing watches it (a **spectator**), and may take a free seat, which it gets at the
room's next character select. The room server is the host's own (`engine/session/hostrelay.c`, embedded in the app).

**Roles and addresses.** The room server admits a late JOIN as a *listener* and gives it an **address**: `8 + id` (id
0..7, the lowest free; JOINED's fourth byte), so a room has sixteen addresses, 0..7 seated streams and 8..15 spectators
(`NET_MAX_ADDRS`). DATA to 8..15 reaches that spectator (the snapshot needs it). The address stays the client's for as
long as it is in the room, seated or not.

**Catch-up: a peer snapshot, then confirmed inputs.** The spectator says HELLO ("SMSP" packets, `spectate.h`) to every
stream; each seated peer answers INFO (build id, seed, lanes, occupancy and retirement ticks, content id, its confirmed
tick). A different build or content ends the watch.
- *Source.* The lowest-numbered seated stream other than the host (the host has the room's other duties), chosen once all
  have answered or a second has passed; the host when alone.
- *What.* SNAPREQ: the source sends SNAPMETA (its newest confirmed tick T, the session checksum at T, the blob's content
  id) and the `fsession_save` snapshot of T from its rollback ring (`fsession_state_size`; a few KB after zstd) as an asset
  transfer (`assets.h` "SEAS", selective repeat, paced). The content id (FNV-1a) guards the bytes; after `fsession_load`
  the spectator's `fsession_checksum` must equal the confirmed one. Snapshots are byte-portable (handles, not pointers:
  §2.2).
- *The MatchDesc / content-table boundary.* The snapshot carries only synced state; what it refers to is the spectator's
  to provide. Content (§3.8): CONTREQ fetches the room's agreed table and reference-match hashes, each checked against the
  spectator's own copy (a mismatch or a missing game ends the watch, naming it). Spectators take no part in the content
  round, and the content never changes once agreed. MatchAssets for a match at or after T are built from the spectator's
  own data on the importer thread; its sim doesn't step a binding tick until they're present
  (`fsession_can_enter_match`).
- *The source leaving.* Chunks stopping for 2 s, or an INFO showing the source gone, moves to the next responder (a new
  nonce). The host leaving closes the room (§3.10).
- *Inputs after T.* Every seated peer keeps a ring of 4096 confirmed ticks' inputs (all lanes, as consumed) and checksums,
  and sends each spectator a FEED every 4 confirmed ticks (the last up to 16 ticks, under 512 B, with the last checksum).
  Several peers feed each spectator. GAPREQ fills a gap from a peer's ring. A spectator silent for 5 s (HELLO is once a
  second) is dropped.
- *Fallback: replay from the start.* The lowest present stream also writes each FEED to the room server's log (DEST_LOG)
  under the host's tick-0 boundary (seed, lanes, streams, content id); `--spectate-log` replays it (LOGREQ, then the live
  push) while the log still holds tick 1.

**Watching.** The spectator has an FSession and no Session: no stream, no prediction, no rollback. It steps only ticks for
which it holds every lane's confirmed input, about 6 ticks behind its confirmed frontier (several ticks a frame while
catching up), compares its checksum with each FEED's, and records them (`--sums`) like a player. Its input never reaches
the sim. It is not in `FsState.room.present`, so no barrier waits for it. It sees the character select, the stage select,
LOADING, the match and the results as the room moves through them.

**Taking a seat (at the next character select).** SEATREQ to the host, which picks the lowest never-occupied lane under the
room's cap (a retired lane is never reused), answers SEAT (or "full"), and stamps a **seat frame** (system frame code 3,
the lane in `cy`) at its next frame outside a match and an open barrier. The frame latches `RoomState.seat`, applied (the
lane joins `present`) on the character select, so every peer and spectator agree on the tick C. Each seated peer admits
the stream at `A = C + FSESSION_SEAT_TICKS` (30), always in its future since a peer sees C confirmed at most `max_predict +
1` ticks late. The new player builds its rollback Session at C, asks the room server for the lane (SEAT), injects the
confirmed inputs it holds until the peers' packets carry on, and stamps its first frame for A+1 (`session_frame` keeps the
room's input delay). Until A the lane is neutral. A seated CPU's port passes to the joiner at the next select screen.

**Wire.** `RoomState.seat` and the seat frame are synced state under `NETPLAY_BUILD_ID`. The "SMSP" packets are netplay's,
outside `net.c`. The room server's side: the listener address (JOINED's fourth byte), DATA routing to 8..15, the SEAT
control message, and the log's retention (one FEED record per 4 ticks).

**Tests.** `frontend_spectate` (in process: real netplay drivers in `NP_LOOP` mode over a router standing in for the room
server, 40 ± 30 ms and 5% loss on a fake clock, SSB64): A, a spectator arriving mid-match agrees with both players at every
tick after, then is seated at the next character select (admitted on the same tick everywhere) and plays the second match;
B, the snapshot source vanishes mid-transfer and the next one serves it; C, a full room refuses the seat and the spectator
keeps watching; D, day and night seeded and changed under a spectator. `room_e2e.sh` over real sockets with the same link:
`spectate` (joins ~10 s in, every tick equal to the host's), `specsrc` (the source dies mid-snapshot), `speclog`
(`--spectate-log`, the log replayed from tick 1), `seat` (a late joiner takes lane 2 and plays the next match with three),
`cpuseat` (the same over a CPU's port).

**Known gaps.** Host migration (the room closes); a seat is granted only by the host and waits for the next character
select even while the room sits in the results; the log fallback replays at most the log's retention and doesn't switch to
a snapshot mid-replay; a leave still being agreed while a new player is seated is not handled; the new player's first frames
land one round trip after the admission tick, a short stall on the character select.

### 3.12 UI themes, the stage select and the party popups

Design notes: research/ui/party_flow.md.

**Themes on disk** (`theme.[ch]`, data/themes/README.md). A theme is a folder with a `theme.toml` (a TOML subset like
fighters.toml: unknown keys are errors) and the files it names (songs and their metadata: "Song metadata" below). Its keys
include `name`, `background` (a preset: default, rainbow, night, sunset, grid; or an image), `random_art` (the character
select's Random button: an image or a looped, muted video, its `[fallbacks]` still where it can't play; §3.13 "Random"),
`menu_music`, `[[featured]]` stages (`"<game>:<stage>"`, up to 8, each with up to 3 `tracks`), `[sounds]` (the
replacement map), `[[costume]]` rules (§3.18) and `[[props]]` (parsed, not used yet). Two folders are scanned: the user's
content folder and the samples. The content folder is the `themes_dir` setting, else `$SM_THEMES_DIR`, else `themes/`
under the import cache's root (on Windows `%LOCALAPPDATA%\smashengine\cache\themes`). The shipped sample is the Default
theme (`background = "default"`). The tests' fixture themes (synthesised tones in WAV, OGG and MP3, two generated videos)
are generated by `tools/themes/make_samples.py --fixtures` into `<build>/test_themes` (CMake's `test_themes` step) and by
room_e2e.sh. A theme's id is its `theme.toml`'s hash; its files are numbered in first-mention order, each with a content
hash.

**Synced state.** `SessionContent` carries the room's themes (`SessionTheme`), and the content table carries them too:
id, label, agreed file bits, background preset, menu music, featured stages resolved to content stage indices with their
tracks, and the labels of every file an option shows. The definition never crosses the wire. `FsState.party`
(`PartyState`, 32 bytes) holds the room's theme index, the stage select's picker and page, the popup (kind, chooser,
options, cursor, lock, timer, preview count), the match's track, and the next theme. The next theme (drawn, or chosen in
the results' popup) waits in `next_theme` and becomes the room's theme only when the results are left (`return_to_css`),
so the results' music and background stay on the match's theme. Nothing reaches the World. A content change remaps both
by id (`content_step`).

**Netplay** (netplay.h "Content negotiation"). The themes ride the content rounds. Stage A's payload is `u64 proposal, u16
summary length, summary, u8 n, u64 first, n × (u64 id, u64 file bits)`, at most 445 of cxchg's 480 bytes with 12 themes.
Every peer keeps the themes all peers have, each file's bit ANDed, and stream 0's `first`. Stage B adds one hash per agreed
theme over its agreed files' content hashes. A theme whose files differ on some peer is left out with a note ("theme NIGHT
DRIVE left out: a player's files differ"). Stage C's table hash covers the result. Spectators take no part but get the
table. Only files in the agreed mask play; nothing is fetched from other peers.

**The stage select** (`ui/stagesel.c`). One player picks: `party_draw`, `h(seed, match_count)` over the joined players
still in the room, drawn when the screen opens and again if the picker leaves. A picks (Random: `stagesel_random_stage`),
B goes back to the CSS (picker only). Everyone else sees the picker's cursor. A pick draws the match's track from the
stage's real options (the theme's featured or offered tracks and the stage's own music), seeded by
`party_hash(SALT_TRACK)` so every peer agrees; the stage-track popup is off (`party_track_popup` false; `frontend_party`
turns it on to test it), and when on, the chooser's B (`party_back`) returns to the stage select with the stage unpicked.
- *The tabs* (the default layout). One tab per game: its stages the match can be played on (`css_stage_offered`, and that
  load) in the content's order, as 16:9 tiles with their renders, as large as the tab's count allows, Random last, picking
  among the tab's stages. The tab bar at the bottom right: an L chip, a chip per game of the room that has stages, an R
  chip; the shown tab is lit, a game with no playable stage dim and skipped. The picker's L / R (in netplay the picker's
  stream) or A on a chip changes the tab; `PartyState.page` holds the tab's game. `stagesel_page_of` is a stage's tab,
  `stagesel_arrow_rect(st, c, dir)` the L / R chips (bots and tests step with them). The app swipes a tab change (`main.c`
  `stage_present`, `TAB_SWIPE_S` 0.16 s). Groups for the app: LEFT the top line, RIGHT the tiles, FADE the bottom line and
  the tab bar.
- *No stage restriction by the roster.* `css_stage_offered` is every game's stage (not the event-only ones such as Tabuu's
  arena, and only those that load) that the engine runs the joined players' fighters on (`match_key_mixed_ok`: today every
  stage of the five games, research/crossgame.md §17). A one-game roster on another game's stage is a cross-game match
  (§3.7: the stage's game hosts, `MatchDesc.stage_game` is the stage's, each fighter keeps its own game's rules). A stage the
  engine refused for a roster would stay on its tab, dim. The roster's own strip is `css_stage_native`; a weird theme's set
  stage and `stage_alt` and the Rhythm Game's stage (`fsession_stage_commit`) go by it. The screen opens on P1's game's tab
  (P1's fighter's game, Half n Half's first; P1 not joined: the lowest joined port's), the cursor on the last stage's tile
  when it is on that tab, else the first.
- *The pop-in.* When the select screen's flow has emptied the grid, each tile (and Random) pops open on its own:
  `stage_tiles` (main.c) cuts the draw list where its tiles (`UI_GRP_RIGHT`) start and end, draws the header before and the
  tab bar and cursor after plainly (fading in over `STAGE_FADE_S` 0.12 s), and hands the tiles to `cssview_tv_tiles` with
  their rects (`stagesel_tile_rects`): each tile's window drawn back squeezed about its own middle (an ease-out-back over
  0.24 s, about 10% past full) through its own bad signal (`css/tvfx.h`, the character select's TV), clearing by its end.
  Tiles start staggered over `STAGE_STAGGER_S` (0.14 s, 70% left to right, 30% top to bottom); the whole is `STAGE_IN_S`
  (0.55 s). B back to the character select runs it backwards in 0.2 s. The classic layout pops as one picture
  (`cssview_tv_layer`). SDL_GPU only: on GL the tiles draw plainly. `$SM_STAGE_SLOW=N` (dev) slows it N times for frame
  sequences (`$SM_SHOT_SEQ`).
- *The stacks.* `data/stage_select.toml` lists stacks (the same stage in several games, `[[stack]] stages =
  ["melee:battle", "brawl:BATTLEFIELD", ...]`, picks.h `StageList`), resolved with the picks (`gamedata_resolve_picks` ->
  `stagelist_resolve`) and applied by `session_content_apply_picks`, which keeps every stacked stage in the content and sets
  `SessionContent.stacks` (riding the host's picks bytes and the content table). The tabs don't draw stacks;
  `--no-stage-list` skips the file.
- *The classic layout* (`SESSION_CONTENT_SSS_CLASSIC`, a content rule from the host's setting `stage_select_classic` or
  `--sss-classic`): a close-up on the left of the stage under the picker's cursor (or Random's) with its title and game,
  and on the right the theme's featured stages (starred) and a Random tile first, then the other offered stages in pages
  of 9 with arrow tiles. The background is tinted by the theme's preset. Scripted players use `stagesel_cell_rect`; a bot
  whose stage has no tile goes to Random.
- *Stage renders.* `UI_IMG_STAGE_RENDER(game, gkind)`: a picture of the stage's own model baked from the user's files by
  `tools/stagebake/stagebake.py` into the import cache (`<cache root>/stage_render/<game>/<id>.png`, `stage_render_path`;
  never the repo). `--mode match` (the default) frames the stage as its game frames a match: a headless 1v1 to tick 400
  writes the match camera (`$SM_CAMERA_OUT`), then the stage alone (`$SM_STAGE_ONLY`, `$SM_NO_HUD`) is drawn under it
  (`$SM_MATCH_CAMERA`) pulled back and recentred (`PULL`, `RAISE`, per-stage `FRAMING`); `--mode extent` uses a plain camera
  on the collision extent (`$SM_STAGE_ONLY=zoom`). `--recapture`, `--out-dir`, `--sheet`. 1920x1080, read on the importer
  and fitted to 960x540; a stage without one keeps its thumbnail.
- *Weird themes* (data/themes/README.md "Weird themes"). `night_only = true` themes are offered only at night
  (`session_theme_offered`). With a set `stage` (and fallbacks `stage_alt`) START on the character select skips the stage
  select: `weird_start` goes straight to LOADING on `party_weird_stage` (the first key on the roster's own strip,
  `css_stage_native`) with `party_weird_track` (one of its `music` files every peer has, by `party_hash(SALT_TRACK)`; none:
  the stage's own music); otherwise the stage select opens as usual. `[stage_mod]` (`app/stagemod.[ch]`, presentation)
  grades the match scene before the HUD (tint, veil, vignette; `hide = ["stage"]` via `models_set_stage_hidden`). A set
  stage's background (`themeview_backdrop`) is the theme's coded backdrop (themebd.h), else its image `background` cropped
  to fill (a video gives its still, `themeplay_bg_still`). Example: Downward Spiral DMCA (data/themes/downward_spiral_dmca),
  whose `dmca` background is a warped fBm noise on a log-polar map (backdrop_dmca.c; `SM_DMCA_SPIRAL=0` the older arms).
- *Stage art.* The close-up shows `UI_IMG_STAGE(game, gkind)`, the tiles `UI_IMG_STAGE_THUMB`: the stage's own game's
  stage-select art over a placeholder card (the game's colour and the stage's initials) that a stage without art keeps
  (`UI_IMGF_BACKDROP`, cropped with `UI_IMGF_COVER`). The Random tile is a drawn striped card with a yellow "?". Sources
  (each game's `*_stage_select_art`; claims `melee.art.stage-icons`, `brawl.art.stage-select`, `sm4sh.art.stage-select`,
  `ult.art.stage-select`): SSB64 MNMaps icons (file 30) and the stage's wallpaper sprite for the close-up; Melee MnSlMap's
  icons; Brawl sc_selmap_en.pac `MenSelmapPrevbase.NN`; Smash 4 ui/replace/stage `stage_11` / `stage_10`; Ultimate
  `stage_2` / `stage_1` (linear premultiplied, `ult_ui_art_to_srgb`). Built by `ui_art.c` `ART_STAGE` through the import
  cache (`<game>/art/stage/<gkind>/<rev>`, `STAGE_ART_REV`; builder `ui_art_set_stage_builder`) on an importer thread,
  scaled by `ui_art_fit` in linear light.

**Popups** (`ui/party.c`). Each popup has one chooser, and everyone sees the options and the chooser's cursor ("P2 IS
CHOOSING..."). The chooser moves with the D-pad or stick, A locks, and X previews. The first 20 ticks take no input. The
timer is 12 s; its default is "keep the menu music" for the track and a hashed random option for the others. A locked
choice shows for 75 ticks. A chooser who leaves passes the popup to a player of the same kind (another winner or loser),
else to anyone still here, else the default is taken.
- *Stage track*, after the pick, chosen by the picker (when `party_track_popup` is on). Options: keep the menu music (if
  the theme has one), the theme's tracks for that stage, and the stage's own music or, since the picks (§3.16), a stage's
  picked tracks (up to 8 options in all). Fewer than two options means no popup; a stage with two or more picked tracks
  has it even without a theme.
- *Next theme*, over the results screen, chosen by a random loser. START waits for it.
- No popups without a theme, after a no contest (fewer than two of the match's players still in the room, or no winner),
  or after a pause-menu quit or a one-player match (neither reaches the results).

**Presentation** (`app/themeplay.[ch]`, `engine/audio/au_clip.[ch]`). A second mixer sums with the games'. The music is a
function of the displayed state: the menu music on the menus; the chosen track in a match (`PARTY_TRACK_GAME`: the theme is
quiet and the game's adapter plays); once the game is decided, the games' music muted (`AuMixer.music_mute`) and the
results' music. A preview plays for 6 s on the chooser's machine only; the stage's own music has no preview (its game's
adapter isn't built until LOADING).

*The victory music* (`resmusic.[ch]`, `app/audio.c` `results_music`, `themeplay_yield_results`; data
`data/victory/themes.toml`, written by `tools/music/victory_themes.py`). By day, when the paper has landed (results tick
`paper_land_tick + 2`) the winner's own game's adapter (`AuGame.play_song`; a mixed match uses the winner's game) plays the
winner's victory jingle, and when that stream ends the game's results theme (Brawl X08, Smash 4 and Ultimate CRS24; Melee
has none, so the jingle is all). A jingle with loop points (Smash 4's Cloud; Ultimate's Cloud, Joker, Sephiroth) plays on;
a silent one (Ultimate's Kazuya) goes straight to the results theme; a fighter with no entry takes its parent's
(`forms_of`: Wario-Man) or the game's default. With no cue (no winner, a no contest, an adapter that can't play) the
theme's menu music plays; once there is a cue the theme is quiet from the screen's first tick. Presentation only: the cue
is a function of the synced winner and results tick; a late viewer starts at the cue clock's phase (`resmusic_phase_at`).
`$SM_RES_MUSIC=0` switches it off (development). The announcer's two calls play over it (`results_narrate`).

Sound replacement goes through the fx queue. `themesnd.[ch]` classifies every game's sound events (hit, voice, step, sfx,
plus `<game>:<id>`). An event the map takes is spawned as a clip on the theme's mixer instead of going to the game's
adapter, and is cancelled by a resim exactly like the original. Only files in the agreed mask play.

Decoding uses vendored single-file decoders (dr_wav, dr_mp3, stb_vorbis; engine/audio/vendor, public domain or MIT-0). Ogg
Opus (`.opus`) goes through the system's libopus (`AU_HAVE_OPUS`) under au_clip.c's own small Ogg demuxer (multistream
heads folded to stereo, pre-skip dropped, the last granule trimming the end, output gain applied, 48 kHz), decoded whole.
Loudness is a gated 400 ms block measure (BS.1770 without K-weighting), normalised to −18 dBFS with peaks held under −1
dBFS. The gain is cached in the import cache by content hash (`themes/gain`); user files are never written. Music
streams; clips decode whole.

**Game music loudness** (`engine/audio/au_musnorm.[ch]`). The games' own stage music is normalised to the theme songs'
level, so every track plays alike. The music adapter describes its track (`AuGame.music`, `AuMusicSource`); its first
`AU_MUSNORM_SECONDS` (120 s) are decoded off the main thread and measured (`au_clip_loudness`), cached as
`<game>/musicgain/<id>` (keyed by the image's fingerprint, a sample of the bytes and `AU_MUSNORM_VERSION`). The level heard
(stream loudness plus the adapter's own level) is brought to `AU_CLIP_TARGET_DB` (−18 dBFS) under `AU_CLIP_PEAK_CEILING`,
boosts capped at `AU_MUSNORM_MAX_BOOST` (+6 dB) so quiet tracks don't rise over the effects. The mixer applies it on the
music path only (`au_music_set_norm`); an unknown track starts at its game's mean gain and eases to its own over 1 s.
Stage beds balanced against the music (Melee's Jungle Japes, `AuVoice.bed`) take the same gain. SSB64's sequenced music is
measured by rendering a packed copy through the same synth (`ssb64_audio_music.c`). Always on; `--normalize-music 0`
turns it off for a run. `smsong games --store` measures the picked tracks ahead. Local presentation only. Test:
`audio_musnorm`.

The background goes through `ui/css_bg.h` (`css_bg_set(preset)`, `css_bg_set_image(path)`, `css_bg_set_video`,
`css_bg_set_image_bytes`), implemented by the CSS view (§3.13).

**Shell and CLI.** The room's first theme is the host's `theme` setting. CLI flags:
- the app: `--themes-dir DIR`, `--theme NAME`, `--no-themes`, `--track-popup`, `--popup track|theme --popup-at T
  [--popup-preview T] [--popup-lock T] [--popup-cursor N]` (screenshots);
- smpeer: `--themes DIR`, `--theme NAME`, `--no-themes`, `--popup-pick N` (-1: the timer decides), `--popup-preview`.

**Tests.**
- `audio_clip`: the formats decode and stream (looping or not); the loudness of known sines; the gain ceiling; windows and
  seeks.
- `frontend_party`: A, fixture folders that differ (a missing theme, a missing clip, a changed file) under real netplay
  (NP_LOOP, 40 ± 30 ms, 5% loss): the peers agree on the common themes with the odd one left out with a note and
  byte-identical tables, the track popup's timer, a spectator joining inside the popup; B, a local session's results
  popup passed from a leaving chooser, START waiting for it, no popups after a no contest; C, the picker draw's spread and
  a departed player never drawn; D, the sound map and the parser's errors; the rotation. `frontend_room` D checks the
  picker draw; every game's scripted pickers use the screen.
- `room_e2e.sh` `themes`: different folders, both peers print the same `THEMES room ...`, tracks by the timer, a spectator
  inside the popup, every tick equal.
- Screenshots: `--quick --stage-select`, and `--popup` on the popups.

**Song metadata.** Songs carry a title, an artist or source, and optional album art; the popups and the now-playing
displays show them.
- *Where it lives.* All in the user content folder, never the repo:
  - **The song library**: `songs.toml` at the content folder's root, its files under it (`songs/` by convention).
    `[song.<id>]` gives `file` (WAV, OGG, MP3 or Opus), `title`, `artist`, `art` (PNG or JPEG), and optionally `start`,
    `end`, `url`, `credit`. `[track."<game>:<id>"]` gives a picked game track's `title`, `artist` and `art` (overrides).
    Paths are relative to the content folder. The format is in theme.h; data/themes/README.md shows it.
  - **theme.toml**: `"song:<id>"` names a library song anywhere a sound file goes (`menu_music`, a weird theme's `music`);
    `[[song]]` blocks (`file`, `title`, `artist`, `art`, `start`, `end`) give the theme's own files metadata or override a
    library song's. A library song's file and art become theme files (`song:<id>`, `song:<id>:art`), numbered after the
    definition's own. Keys that no longer mean anything (`songs = [...]`, a `[[featured]]` stage's `tracks`, a `[[song]]`
    block's `stages`, `weight`, `day`, `night`) are read, syntax-checked and ignored with a stderr line.
  - **Game tracks**: the title is songs.toml's override, else the stage and music inventory's title
    (`<cache>/inventory/data/<game>.json`, the games' own title tables, §3.16), else the id. The artist defaults to the
    game's name. Art comes only from songs.toml.
- *Display.* `theme_song_text` folds UTF-8 for the UI's faces (Latin to capitals without accents, plain dashes and
  quotes, full-width narrowed); other printable code points (kana, kanji, symbols) are kept and drawn from the fallback
  font; text is cut to 39 bytes on a code point boundary. The rhythm game's song select and the credit cards use the same
  text; renderer-free width estimates count a CJK code point as 1.4 capitals (`uidl_text_w_est`).
- *The fallback font* (`app/css/text.c`): a code point the face lacks comes from the system's own fonts (macOS Hiragino,
  PingFang, Arial Unicode, Apple Symbols; Windows Yu Gothic, Meiryo, MS Gothic, Microsoft YaHei, Segoe UI Symbol; Linux
  Noto Sans CJK, Droid Sans Fallback, DejaVu Sans), then a Noto Sans JP / CJK the player drops into `data/fonts` (OFL, not
  shipped), loaded lazily (up to four) and rasterized one glyph at a time into the same atlas, scaled to the face's
  capitals and baseline. ASCII never reaches it.
- *Netplay.* The displayed text rides the content table (each theme's songs, each stage track's title, artist and art
  flag); a theme's id mixes in every library entry it uses. Game tracks show the host's metadata from the picks bytes (v2;
  v1 and ids when they don't fit `NP_PICKS_CHUNKS`). Art pixels are each machine's own; the layout depends only on the
  table.
- *The popup* (`party_emit`, `party_option_song`, `party_art_rect`): titles with the artist under them, covers as small
  squares at the rows' right ends (`app/songart.[ch]`: decoded and cropped on a worker, resampled to 256 px by
  `rm_fit_crop`, twelve cached).
- *Start and end.* `start = <seconds>` and `end = <seconds>` on a library song or `[[song]]` block (the block's wins) set
  where it plays from and stops. The theme player seeks (`au_clip_stream_seek`, sample-exact; a video, `video_seek`) and
  plays a song with an end through a window (`TpWin`, themeplay.c) that either fades out over `AU_CLIP_END_FADE_S` and
  stops (the popup's preview) or loops back to the start with a 20 ms crossfade (the menu music, a match's theme track,
  the results' theme music). The window covers audio files, a video's sound or fallback sound, and `game:<game>:<track>`
  files (`gamesong_rewind`). The night screen's library song is cut after decoding (`au_clip_window_pcm`). The parser
  checks the values (`line N: a song's end comes after its start`); `smsong parse` checks an end against the file. Tests:
  `frontend_picks`, `audio_clip`, `app_video` G (offline renders, never played), `tools_musictool`.
- *Loudness.* A library song is a theme file, normalised by content hash; `smsong gain --store` precomputes it
  (`THEME_GAIN_VERSION`).
- *The music tool* (`tools/music/`, its README): a local page and Python standard-library server on 127.0.0.1 editing the
  library, the night playlist, the themes' menu music and game-track overrides; it copies media in and writes atomically
  (values kept, comments not). Audio plays only on click.
- *Tests.* `frontend_picks` D (folding, parsing and errors, library songs in themes, the popup's layout, inventory titles,
  picks bytes v2 / v1, the content table round trip).

**Music (2026-12-23)** (`party_music_pool`, `party_music_pick` in ui/party.c; playlist.toml, `theme_playlist_parse`; the
music tool's music page, tools/music/README.md "Music"). Every normal theme picks a match's song the same way:
- *The rule* (the stage-track popup off, as by default):
  - the stage's **game music**: its picked tracks (data/picks.toml stage_tracks) by the game's odds
    (data/music/game_songs.toml `[<game>.<stage id>]` `odds`, normalised to shares in thousandths, `SessionStage.tw`:
    Melee's Battlefield, Final Destination and Pokémon Stadium 88 / 12, from the stage's grGroundParam alternate-song
    chance, claim `melee.audio.alt-song-chance`; tracks without odds share equally), else the game's own pick
    (`PARTY_TRACK_GAME | 0`: the adapter's own, e.g. Brawl's My Music main song, Smash 4's and Ultimate's lists by their
    weights);
  - **by day** always the game music;
  - **at night** one roll, `party_hash(SALT_MUSIC)` (the session's seed and match count: every peer and resimulation the
    same): its bit 0 a coin, 0 the game music, 1 one song of the **night playlist**, uniformly; the roll's other bits draw
    within the side the coin took. An empty playlist (none written, all its ids unknown, none of its files at every peer,
    or no theme): the game music.
  - Also: a weird theme's set stage plays its `music` (`party_weird_track`; its other stages follow the rule), the Rhythm
    Game's chart song plays over everything (the draw is hushed), and with `--track-popup` the popup's options are the
    menu music, the playlist's songs and the stage's own.
- *The playlist*: `playlist.toml` beside songs.toml in the user content folder (never the repo): `version = 1`, `night =
  ["<song id>", ...]` (at most `THEME_MAX_PLAYLIST` 32, once each). `theme_lib_scan` reads it once for every theme, leaves
  out an id the library lacks (logged), and every theme carries the songs as its "song:<id>" files in the playlist's order
  (`ThemeDef.offer`, `SessionTheme.play`). The playlist's ids in order are mixed into every theme's id, so two peers with
  other playlists don't share a theme.
- *Ignored keys*: songs.toml's `stages`, `weight`, `day`, `night` and game_songs.toml's `weight`, `day`, `night` and `"*"` are
  syntax-checked and ignored, and change no theme's id.
- *Synced*: what the draw reads. The content table carries per theme `u8 nplay, (s8 file) each` and per stage
  `ntracks x u16` shares; the host's picks bytes carry the shares under version flag `| 0x40` (`ntracks x u16` per picked
  stage; older layouts are refused). The sim is unchanged.
- *The music pool*: `party_music_pool(st, c, stage, night, opt, ppm)` lists the candidates with their chance in millionths
  (rounded down): by day the game's shares; at night half of each game share and 500000 / n per playlist song. `smsong
  pool` prints them per stage; the music tool's page shows them and edits the playlist (add, remove, reorder). `smsong
  parse --playlist FILE` checks a playlist.
- *Tests.* `frontend_picks` D and F (the playlist in every theme and in the theme's id, odds and shares in the picks
  bytes, 40,000 draws per stage and mode within 1 % of `party_music_pool`'s chances, two peers' separately scanned folders
  drawing the same song, empty and partial playlists), `frontend_party`, `tools_musictool` PoolTest,
  `tools_app_rhythm_audio`.

**Known gaps.** Props are parsed only (costumes: §3.18). The stage's own music has no preview. There is no team mode, so "a
random winner" is drawn among the first-placed players. Theme folders are read at start-up only. A theme file's gain is
measured on the main thread the first time it plays (about 25 ms for a 15 s OGG) unless precomputed.

**Theme editor** (tools/music/README.md "Theme editor"; `themeedit.py`, the music tool's `/themes.html`): edits what a
shipped theme's theme.toml says (name, background preset or uploaded image / video, `random_art`, menu music,
`[[featured]]`, `[fallbacks]`, `[sounds]`, `[[costume]]`, the raw file; `[[props]]` read only). Uploads are converted with
ffmpeg (H.264 within 1920x1080, or 640x360 for random_art, with a JPEG fallback still; audio as the songs page does). Every
write is first checked by the engine's own parser (`smsong parse FILE` on a temporary file, then `os.replace`), and other
text is kept as written. Only the five background presets are offered (another would change the content table's preset
byte). Tests: `tools_musictool`.

#### Special events

One time in ten, in an ordinary theme, the stage select's Random tile is a special event (`sevent.h`): `SESSION_EVENT` sits
between the stage select and LOADING, behind its own barrier. The table, the synced state, the dev options (`--event`,
`--event-screen`) and what isn't built are in research/ui/special_events.md; the one screen there is, Brawl's
challenger-approaching screen, in research/brawl/challenger.md.

*The Tabuu fight.* Tabuu's screen leads to his fight: `sevent_launch` sets `MatchDesc.pve = SM_PVE_TABUU` (2) on Brawl's
Final Destination, so `MatchRules.pve` 2 makes Brawl's `pve_step` bring Tabuu in at the first tick of play (one enemy
article, his own scripts), the match's assets hold his data (`fsession_key_enemies`, which also needs
`stage/adventure/420101.pac`), and `game_decided` ends the match when his defeat has played out (`brawl_boss_phase` OVER)
or every player is out. He is hit through his own hurt parts (his archive's `HitDataSet` capsules, posed by his motions;
debug shapes draw them) and is intangible where his scripts say (the Off Waves, the Dive); spot dodges, rolls and air
dodges avoid the Off Waves through the shared intangibility. His points are scaled onto Final Destination's floor, his
effects (`ef_taboo`) play, and both the Brawl match camera and the debug camera frame his parts' box. The boss gauge is the
game's own panel (`menu2/if_adv_mngr_en.pac`'s `InfAdvBoss*`): his icon in its frame top left, the long red bar, the name;
it rises into place over 8 frames, pulses and flashes red on a hit, fades over 60 frames at his defeat, and takes the
game's wide places at 16:9. `hud_sse_boss` (app/hud_sse.c) draws it from UI images built from the player's files
(`ART_BRAWL_BOSS`: `brawl_boss_panel_image`, `brawl_boss_bar_image`); `hud.c draw_boss` keeps a plain bar ("TABUU" and his
hit points) when the files lack them. Dev: `SM_TABUU_ATTACK=N` forces his next attack status (local only); `--quick ...
--demo-tabuu` has P1 spot-dodge each pulse while P2 stands. Details: research/brawl/tabuu.md sections 10 and 18.


### 3.13 The character select (the cssmock mockup in the engine)

The character select takes its look and interaction from the C mockup it began as (prototypes in research/ui/css_prototypes/).
What a cursor points at is synced sim code; everything drawn is local presentation.

**Synced (sim code, `ui/csslattice.c`, `ui/css.c`).**
- *The lattice.* Angled hexes (rows tilted 10°, cells 0.875 wide over tall) in UI space (320x180), sized so every cell fits with
  all four players' 7-cell flowers reserved (a join never changes the cell size). Built once per content (`css_lattice_build`,
  into `SessionContent.css`) as a pure function of the content table: f32 under `-ffp-contract=off`, no libm, total-order sorts.
- *The order.* `data/css/roster_order.txt`, compiled in: a line per franchise, `Name (x, y): ids`, x its popularity, y its overlap
  with Nintendo's audience (≥ 50: the Nintendo block; rubric research/ui/css_prototypes/nintendo_overlap.py). A cell matches by
  canonical id or snake_case display name. There is a placement per joined-player set (16); on a join hovering cursors ride their
  fighter to its new cell on the same tick. The pose studio's layout lab has the **Roster graph** (`app/rostergraph.[ch]`) to edit
  it as a local preview (`css_lattice_order_override`, set only in the studio, so netplay always uses the compiled order); save
  writes the file, which reaches everyone at the next build. `SM_POSE_STUDIO_PANE=lab,graph`, `SM_POSE_STUDIO_ROSTER="Name=x,y;..."`.
- *Blobs* (csslattice.c "placement"). In each region (a game's band, or the whole grid when merged) each franchise is one compact,
  connected blob, grown in turn (Mario first from the top-left, then by y, then x) towards a target from x and y, never cutting
  the free region in two; spare slots sit bottom-right with the unnamed cells above them. A split franchise is re-seeded (at most 8
  times; `frontend_csslattice` checks none ends split). A blob's first fighter takes its top-left cell.
- *Pointing.* Cursors are free (`ui_move_cursor`); a joining player's starts mid-screen on nothing. Each joined, unlocked player
  hovering a cell has a fisheye lens on it (x1.6, radius 4 cells, leaning 0.4 to the cursor); lenses compose in player order. A
  cell is hovered when its lensed centre is nearest in units of its lensed size, within 1.2 (the current one's distance x0.8, so
  it holds). `MenuState.hover` says whose cursor is over its pick. A locked player's cursor stays live and B brings it back onto
  the fighter. Locking pops the box over `PANEL_POP_S` (0.16 s). Scripted players aim at `css_cell_aim` (through the lenses). The
  session's draw list is a plain fallback (`--css-fallback`).

**Local presentation (`app/css`).** `cssview_frame` draws the background (`bg*.c`, presets in `data/css/bg`), the lattice bleeding
past the window with its waves, the eased lenses, gliding fighters, the players' boxes, the in/out flow transition (1.8 s in, 0.9 s
out, `flow.c`/`voronoi.c`), the portraits composited (`draw.c`: levels, grade, duotone, inner shadow, rim light), and type through
stb_truetype (`text.c`; Rajdhani, Michroma, Orbitron in `data/fonts`, OFL; a system fallback for Japanese, §3.12 "Song metadata").
Cells show the game's cell art (`models_cell_art`), else a placeholder silhouette, never another fighter's art. Entering the screen
re-places the grid and rebuilds the flow at u = 0; the GPU vertex ring (gfx_gpu.c `gfx_gpu_stream_write`) grows instead of
skipping heavy frames' draws.
- Dev: `--shell-nav "live;playlocal;seq:N:PREFIX"` captures an entry's first frames (`$SM_SHOT_SEQ_EVERY=K` every Kth;
  `SM_SHELL_NAV_STOPS=1` lists the drawn stops), `SM_CSS_TRACE=1` logs the transition, `$SM_FLOW_DEBUG=1` draws the screens under
  the transitions white and the background black, and `tools/flow_check.py` (ctest `tools_flow_check`) checks each entry's white
  curve starts full, never returns, and ends empty.
- *Cell art* (models.c `cellart_*`, in the import cache `<game>/cellart/...`, keyed by the game image and `CELLART_VERSION`;
  `SM_CELLART_DUMP=DIR`): SSB64's 45x43 portraits with the baked-in name and frame cut away (claim ssb64.art.portrait-name),
  enlarged 4x by pixel replication; Melee's MnSlChr icons registered in each costume's CSP (Donkey Kong, Jigglypuff, Pichu and the
  Ice Climbers take the icon's art); Brawl, Smash 4 and Ultimate their derived portrait layers.
- *Background API* (`ui/css_bg.h`, for themes via app/themeplay.c): `css_bg_set(preset)` maps theme names onto `data/css/bg`
  presets (`default`, `rainbow`, `night`, `sunset`, `grid`; else a preset or a `.bgp` path); `css_bg_set_image(path)` (PNG/JPEG)
  replaces it and drives the waves by its brightness, NULL restores; `css_bg_current()`; `--css-bg`, `--css-bg-image`.
- *Developer panel*: F3's "CSS panel" or `--css-panel` (every background parameter, presets, save, randomize, intro/outro);
  `--css-hold U` holds the transition at U, `--css-demo` runs four scripted players, `SM_CSS_BENCH=1` times the view.

**Layouts.** `SESSION_CONTENT_CSS_MERGED` in `SessionContent.flags` picks one of two:
- *Slices* (default): a cell is (fighter, game), one per roster entry (`build_slice_cells`, fsession.c; manifest-broken fighters
  left out), in a band per game left to right (`css_lat_column` buckets, `CSS_SLICE_GAP` between bands, `CSS_SLICE_HEAD` 7 units
  down for the labels; `CssLattice.band[mask][game]`), each band tinted in its game's hue and named. `SessionCell.game` is the cell's
  game; hovering sets `MenuState.game`, so there are no game tabs. The players' boxes sit in a row along the bottom
  (`CssLattice.strip`, `panel`; `CSS_ROW_PANEL_K`), so a join never moves the roster; an unjoined box reads PRESS A.
- *Merged*: one cell per canonical fighter, a game picker on each player's box.

`--css-layout slices|merged` or the settings' `css_layout` ("CSS LAYOUT (ROOMS YOU HOST)") sets it at content assembly; outside
netplay a change asks for a content change (`library_request_content_change`); in a room the host's flags win. Limits:
`SESSION_MAX_CELLS` / `CSS_LAT_CELLS` 1024 (`MenuState.pick` is an s16), `CSS_LAT_SLOTS` 2400.

**Costumes.** The grid shows every fighter in its default costume (costume 0, or the room theme's costume when the theme has
`[[costume]]` rules, §3.18 "The theme costume"); a player's choice shows on their own box only. `MenuState.costume` is an index or
`CSS_COSTUME_DEFAULT` (-1); joining or hovering another fighter resets it to the default. X cycles default, then the fighter's
costumes (skipping costume 0 when it is the default); the box's swatches show the theme dot and up to eight around the chosen one
("THEME", "COLOR n"). Synced in `css_step`; `MenuState.theme_costume` follows the room's theme each tick (`party_theme_costume`);
`fsession_desc_from_menus` writes the theme costume as costume 0 with `MSLOT_THEME`. `--css-x N` / `--css-x2 N` script X presses.
Test: `frontend_csslattice` "costumes".

**Costume names.** Where a game names a costume (Bowser Jr.'s Koopalings, Olimar's Alph, Steve's Alex, Zombie and Enderman),
everything that shows or says the name uses it. The names are the games' UI text read at run time (`costname.h`; Ultimate's
ui_chara_db into msg_name.msbt, `ult_costume.h`, claim ult.ui.costume_names; Smash 4's ui_character_db into melee.msbt,
`sm4sh_costume.h`, claim sm4sh.ui.costume_names); SSB64, Melee and Brawl have none. `session_costume_label` /
`session_slot_label` (fsession.h) feed the select screen, stage select, loading screen, HUD (`HudPlayer.name`), results and
networking list. The narrator plays a costume's own call where the data has one (`SM_CALL_NAME` args[3];
`sm4sh_audio_name_tone_costume`; on the select screen `uiplayer_play_fighter_costume` plays `names/<id>_c<NN>.wav`, which
`sysaudio --calls-only` adds). Presentation only. `$SM_CSS_TARGETS` takes `id@game~N`. Tests: `frontend_costname`,
`frontend_selpicks`.

**Random.** A synced button at the bottom right (`csslattice.c` `random_poly`, `CssLattice.rnd`: a wide hexagon in the grid's
angles, `CSS_RANDOM_K`, `CSS_RANDOM_E`, the roster laid out round it). A cursor on it (`css_random_hit`) lights it
(`MenuState.rnd_hover`) and hovers no cell; A draws among the fighters the player can lock (`css_random_candidates`), never the
current one when there is another, on the default costume, and locks it (`MenuState.rnd_pick`). The draw hashes the session seed
and tick (`fsession_css_seed`) with the port, so every peer agrees. Sounds: `css_hover` onto it, `css_select` (with the name call)
on a draw. The look (`cssview.c` `draw_random`): a "?" and RANDOM, and the theme's `random_art` (§3.12: an image or a looped muted
video, `css_random_set_video`, at most 960x540, its `[fallbacks]` still where it can't play). `--css-random hover|pick|again`
scripts it. Tests: `frontend_csslattice` "random_button", `frontend_uisnd` C, `app_video`.

**The TV** (`engine/frontend/app/tvchan.[ch]`, presentation only). The Random button's picture is a channel: a fixed playlist
(`data/tv/playlist.toml`: file, title, uploader, url, duration, gain per `[[video]]`) of short historic Smash videos played in place
of the theme's art, falling back to it when no clip is present. The clips are other people's videos: `data/tv/media/` is
gitignored and `tools/themes/tv_import.py SRC` fills it from the player's own copies. What is on is the wall clock modulo the cycle
(`tv_schedule`; `$SM_TV_AT=<epoch s>` fixes it). A local cursor resting on the button for `TV_HOVER_MS` (1 s) crossfades the music
out and the clip's sound in over 3 s; leaving fades back. Idle, the picture is a dim, choppy bad signal on a grey ramp
(`css/tvfx.[ch]`, `tvfx_at`, `tv_quiet`; the stage select's pop-in uses the same look, §3.12 "The pop-in"); hovered, clean and in
colour (`TV_EASE_S`). While its sound plays the clip's credit card `("tv", "now")` (§3.21) is shown and links the source
(`shcredit_tv_closed`). Capture with `--css-random hover --ticks 330 --audio-wav out.wav`. Tests: `app_tvchan`, `app_tvfx`.

**Mii special-move loadouts.** A Mii of Smash 4 or Ultimate has four special slots of three variants, written as four digits
("1312"). While a human's pick is a Mii, four boxes down their panel's edge cycle with A (skipping variants the module doesn't run,
`sm_mii_variant_ok`), a card listing the slot's moves. Synced in `MenuState.mii[player][game * 3 + class]` (`sm_mii.h`); the
descriptor derives `MatchSlot.loadout`, bound by `sim_set_loadout` and read via `sm_entity_loadout` (claims `ult.mii.loadout`,
`sm4sh.mii.loadout`). `SM_CSS_TARGETS` takes `:mii=NNNN`. Tests: `frontend_miipick`, `frontend_mii`.

**CPU players.** Any port no human holds can be a computer player, set from the select screen with a human's cursor.
- *Controls* (any joined human; hints on screen): A on an empty port's **+ CPU** tag adds one and puts its token in your hand;
  the CPU then hovers what your cursor points at, **A** places it (locked on that fighter and game), **B** puts it down where it
  is, **A on Random** draws one; **A on the CPU's hexagon** takes the token back. The **< LV n >** chip sets the level (1..9,
  default 5, kept per port). **X** / **Y** change its costume (in the merged layout Y and the tabs its game). A on the tag again
  removes it; A or START on that port's own controller lets a human take the port.
- *State* (synced, `css.c` "CPU players"): `MenuState.cpu` (a bit per port), `cpu_level[4]`, `carry[4]`. A CPU has no cursor and
  is locked unless carried; START waits while a token is in hand. Rects: `css_cpu_toggle_rect`, `css_cpu_level_rect`,
  `css_panel_hit`; drawn by `cssview.c` `draw_cpu_chips`.
- *The match* (`cpu.c`, sim code): the descriptor writes `MSLOT_CPU` and the level (the top four bits of `MatchSlot.flags`). Each
  tick a CPU slot's frame is `cpu_think(World, MatchDesc.seed, port, level, &FsState.cpu[port])`, a function of synced state
  only (a 16-byte `CpuBrain` per port), f32 without libm, so every peer, spectator, replay and resimulation computes the same
  pads. The brain is game-agnostic (the shared Entity, live hitboxes, canonical units via `sm_game_scale`) and speaks the
  canonical pad; it is not any game's CPU AI (DESIGN §1: tier 3). It moves, attacks, grabs, shields, uses specials and aerials,
  recovers, handles ledges and jumps out of wall clings.
- *Levels* (`cpu.c` tables) scale decision rate (every 40 ticks at 1 to 4 at 9), engagement, attack choice, shielding, recovery
  (drift, jumps, up special, timing) and edge awareness.
- CPUs count as players for stocks, KOs and places and are marked "CPn"; the stage select's picker and popup choosers are never a
  CPU (`party.c` `human`). A lane whose stream leaves keeps its CPU (`room_leave`).
- *Tools*: `--players G:F,... --cpus LANES [--cpu-level N]`; `--css-cpu carry|set`; the bot (`smpeer --cpus PORTS --cpu-fighter
  ID`). Tests: `frontend_cpu`, room_e2e `cpuseat`. Known gaps: no team, handicap or stamina rules; no per-fighter knowledge,
  items or hazards.

**Zones.** Pyra's cell and the Pokemon Trainer's (fsession.c `cell_root`) pick their body by where the cursor is in them, with
nothing drawn to show it: Pyra on the left half, Mythra on the right; Squirtle at the top, Ivysaur bottom left, Charizard bottom
right (`css_form_zone`, about the lensed cell's centre). The hovered body is the player's fighter; A locks it.
- *Synced:* `MenuState.form[p]` (an index into `session_cell_forms`), set in `css_step` (`set_form`); `css_pick_entry` is the
  pick with the zone applied. Random draws a body too; a CPU added on a group's cell takes its adder's.
- *Where:* Brawl's and Ultimate's Pokemon Trainer, Ultimate's Pyra, in every layout with a cursor (the profile layout keeps the
  first body). The grid names the group (POKEMON TRAINER, PYRA/MYTHRA via `fighter_labels`); the player's box names the body.
  `session_cell_find`, `--fighter mythra` and `$SM_CSS_TARGETS="0:mythra@4:lock"` (`css_cell_aim_form`) pick a zone.
- *Team preview* (`models.c` `team_draw`): in the Pokemon Trainer's 3D panel the picked body plays in front and the others stand
  at `data/css/layout.toml`'s `[team.<game>]` places (`poke_a_*`, `poke_b_*`, `trainer_*`; `models_css_team_default`), cut to the
  player's box and prefetched on hover (`models_css_team_prefetch`). Pyra and Mythra show alone. Ultimate's team is the three
  Pokemon (the Trainer has no fighter kind there).
- *Group bodies in the bake:* `bodies` (bakeport.h; Nana, Mythra, the Pokemon) is `[x, y, scale]` or `[x, y, scale, z, yaw]` per
  body (never mixed), shared by the still, the sequences and the live model (`body_matrix`). *The grid cell's own placement*:
  `cell_bodies` gives the grid cell its own render (`bake_spec_cell`); the pose studio edits both ("bodies (M)", "cell bodies (K)"; seeded by
  `bake_table_cell_body_put`, removed by `bake_table_cell_bodies_reset`) and re-bakes only the cell after an edit
  (`cell_rebake`). `$SM_POSE_STUDIO_PANE=css,cellbodies`, `$SM_POSE_STUDIO_CELL_BODIES="x,y,size,z,yaw;..."`. Test:
  `uiart_bakeseq`.
- *Props beside a fighter:* `props` (bakeport.h `BakeProp`, at most `BAKE_PROPS`), strings like
  `"article x=0.8 y=0 z=-0.35 yaw=150 scale=0.75 motion=wait frame=0"`, placed in the posed body's size (from its middle in x
  and z, its lowest point in y). Smash 4 and Ultimate name a weapon model of the fighter's folder (`wariobike`; Pikmin by colour
  `r y b w v`), Brawl a results prop (`BrawlResultProp.name`: `bike`, `pikmin_win1..3`). `bake_draw_props` draws them into the
  bake; the live panel draws them too (models.c `seq_props`, measured between frames by `models_seq_props_pump`).
- `expand = []` reads as no expansion, overriding an inherited one. Each game's live fighters get a stand-in light lift
  (`preview_lift`). Test: `frontend_csslattice` (zones).

**Portrait crops.** The derived layers' crops (`portrait.h`: found by registering the game's select portrait in its render, else
a head rule) can be moved in `data/css/portraits.toml` (`import/portraitparams.h`; `--portraits FILE`). `[global]` and `[<game>]`
take `zoom` and `offset_y`; `[<game>.<id>]` (and `.c<N>` for one costume) take `anchor` (`"face"` default, `"head"`, `"body"`
for round fighters), `offset = [x, y]`, `zoom`, `rect = [cx, cy, h]` (an explicit crop in costume 0's render) and `globals`.
`portrait_adjusted_crop` composes anchor, fighter, then globals (the defaults give the found crop bit for bit); a fighter's rect is
carried to each costume relative to costume 0's. A layer's cache key folds in its adjustment (`portrait_adjust_hash`) and found
crops are kept (`<game>/portraitfit/...`), so edits re-crop only what they move. The portrait studio (`app/portraitstudio.cpp`,
`--portrait-studio [--studio-game G] [--studio-fighter ID] [--studio-costume N]`) shows the registered (green), found (yellow) and
layer (magenta) crops to drag, the cell at rest and under the lens, sliders, save (ctrl+S), undo. `--wait-portraits` makes a
select-screen screenshot wait for the layers; `cssportraits --rebuild` forgets the fits (`portrait_forget`). Test: `uiart_portrait`.

**Baked portraits** (research/ui/baked_portraits.md). The default portraits are baked from the fighters' own models, every game
alike (`--portrait-style baked|official`, setting `css.portrait_style`; official is the fallback while a fighter has no bake).
`portraitbake` bakes layers (albedo, normal with AO, recolour region, highlight, depth) into the import cache (`import/bakeport.h`;
parameters in `data/css/portrait_bake.toml`) and `app/bakedart.c` composites them by shader: the theme costume recoloured on the
bake's regions, one light (`--portrait-light`, default `portrait`), a per-game grade. Only composites stay on the GPU.
`portraitbake --out DIR --all` bakes every fighter and costume present, skipping cached bakes (keyed by image, pose, label
taxonomy, quality, `BAKEPORT_VERSION`), with fallback poses and `--summary TSV`; `--sheets`, `--measure`, `--motions`.
- *Instant portraits*: composited pictures persist in the *cell cache* (`import/bakecells.h`, `ui/bakecells/cells`; off with
  `--no-cache`), keyed by everything that makes them (the bake, crop, outline, light, `css_look_bake_hash`, theme rules, size,
  `BAKECELLS_VERSION`) and read on a thread at start (`bakedart_preload`), so baked fighters show from the first frame; misses are
  composited with worker-thread decodes (`BA_JOBS`), showing a cached older picture or a neutral placeholder (`BAKEDART_WAIT`)
  meanwhile. Limits: 3 per costume and kind, 80 MB, LRU. Test: `uiart_bakecells`.
- *Themed portraits*: a theme's `[[props]]` (`suit`, `sunglasses`, `shirt`; data/suits/README.md) dress the live fighter in the
  player boxes as a match does (`suit_ctx_posed`, `suitdraw_glasses_carry`, `suit_prefetch`); the grid keeps plain portraits.
  `portraitbake --theme-props DIR` can bake a themed variant (`bakeport_variant_key`), which the app doesn't read. WEEB TRASH's look
  is the partner (`kind = "partner"`, app/partner.c; data/suits/README.md "The partner"); its shirt (`kind = "shirt"`, pictures
  from `weebart.[ch]`) stays selectable for the playable roster (`weebart_set_manifest`); data/themes/README.md "WEEB TRASH".
- *The cell and the still*: the bake's keys (`still`/`pose`, `face`, `yaw`, `fov`, `camera`, `bodies`, `props`) are the still's
  (the player's box, where the live model takes over); `cell_pose`, `cell_face`, `cell_yaw`, `cell_fov`, `cell_camera`,
  `cell_bodies` (`BakeCellOv`, `bake_spec_cell`) give the grid cell a second bake (`<kind>/<costume>c`) read only by
  `bakedart_cell`. The crop keys belong to the cell. The still is composited in the live panel's own light
  (`bakedart_set_still_light`, `BAKE_LIGHT_GAME`), so the hand-over keeps the light. Dev: `$SM_STILL_LIGHT=0`,
  `$SM_CSS_HANDOFF=still|live`.
- *The hexagon's frame*: a bake's square is the player's hexagon's bounding square (`bake_frame_square`), the projection widened off axis to
  keep the body's place and size (`bake_frame_projection`, `BAKE_FRAME_FILL_H`, `_W`, `_RISE`); 1152 x 1152, 2 x 2 supersampled.

**Series emblems.** Each player's box shows its fighter's series mark behind it in the port's colour (cssview.c `draw_emblem`),
read from the fighter's own game through the import cache (`UI_IMG_SERIES(game, kind)`; SSB64 FTEmblemSprites, Melee IfAll's
DmgMrk, Brawl InfMark_TopN via `brawl_menu_series`, Smash 4 `mark_30_<series>.nut`, Ultimate `series_1_<series>.bntx`) as a white
coverage shape. `[panel]` keys `emblem` (opacity 0.3), `emblem_size`, `emblem_y`; a new mark fades in over 0.25 s.
`$SM_SERIES_DUMP=DIR` writes them.

**The wings' standing fighters.** In the wings layout the players' boxes are a short row along the bottom (27 UI units, 32 with one
or two games) and each fighter stands in a square above its box's bottom (`css_wing_frame`, `CssTune.wing_view_h`), over the
roster's bottom row; text stays at the box's bottom over the legs, and input is the box's alone (`css_panel_hit`). In the flow to
and from the stage select the boxes drop off the bottom far enough to take the fighter with them (`panel_poly`;
`$SM_CSS_TRANS_SLOW=N` slows it).
- Fighters are not clipped at the sides; the live model's viewport is grown by `CSS_LIVE_MARGIN` (0.5 frames) with the projection
  scaled to match (`models_css_sequence_area`); per-fighter `draw_top`, `draw_left`, `draw_right` (portrait_bake.toml) limit it.
  Motion objects and effects are cut to the box (`models_css_sequence_props_clip`); Ultimate win poses keep their Trans height
  (`ult_fighter_demo_pose_lift`).
- Draw order: boxes, then fighters in selection order (`Player.sel_seq`, the latest on top), then all text, tabs and chips.
- *Centring*: the bake is re-placed at draw time (`bake_player_frame`): the body's axis (`bake_body_axis`, from the head rect and
  `bakeport_feet_x`) centred, the feet on the line, head-to-feet `BAKE_PLAYER_HEIGHT` (0.58) of the frame, scale 0.6 .. 1.45;
  `player_offset` and `player_zoom` nudge it. `$SM_CSS_FRAME_LOG`; `$SM_CSS_TARGETS` `:lockN`. Test: `uiart_bakeport`.

**The wings' hexagon window** (`wing_frame = "hex"` in a layout.toml table, `CssWingHex`; `$SM_CSS_WING_FRAME=hex|stand`): each fighter in
a hexagon of the roster's shape (`css_wing_hex`, `hex_size` 0.625), clipped by polygon or depth mask (`mesh_viewport_mask`).
`css_hex_framing` extends the cell's crop down the silhouette by how much of the figure the crop holds (half or less: cut at the
hips; 1.1 or more: all of it); tunes `hex_size`, `hex_zoom`, and per fighter `hex_zoom`, `hex_x`, `hex_y`.

**The stock count.** A synced box of its own (`css_rules_rect`, `CssLattice.rules`): in the wings at the players' row's left end,
mirroring Random (`wing_rw0`), A on its halves takes or adds a stock from any player. The cross-game rules' toggles
(`SESSION_CONTENT_XG_BAR`, the cross-game test's content) stack above it; in the poster layout it runs along the top of the hole
(`CSS_POSTER_RULES_H`).

**The pop-out.** `popout = ["HeadN"]` in portrait_bake.toml (bones, each with its subtree; `popout_add` / `popout_remove` for
recolour regions) lets those parts stand past the cell's hexagon over its neighbours. The bake keeps an optional bone layer
(`BakePortrait.bone_px`: per pixel the skin slot, `MESH_CAPTURE_SLOT`; slots' joints and weights, `models_bake_slot`; joints by name,
`models_bake_bones`). The mask is composite-time (`bakeport_popout`): the selected joints' weight share with an inner feather.
bakedart makes a second picture of those parts (`bake_pop_window`, `BAKECELL_POP`), drawn outside each cell's polygon after every
cell, cut into convex pieces that tile the rect exactly (`bake_pop_pieces`, `BakedTex.pop_rect`). `portraitbake --popout-seed`
proposes bones. `[tile] pop_shadow`, `pop_shadow_size`, `pop_shadow_dx` / `_dy`, `pop_shadow_color` and a light contour
`pop_rim`, `pop_rim_size`, `pop_rim_color` give pop-outs a drop shadow (`dr_portrait_shadow`). Names are drawn after everything
(`names_draw`); `[name] backing_mode = "cutout"` (default) cuts the band to the background (`dr_capture_bg_full`), tinted by
`backing_tint`, and `[name] blend = "contrast"` (default) or `"furthest"` keeps the text readable.
- `expand_on = true` draws the cell with `expand` (edges pushed out) instead of its pop-out (`bake_spec_expands`,
  `bake_spec_has_popout`).
- `flat_offset = [x, y]` and `flat_zoom` frame a fighter only while the rows are level (tilt 0), for every level layout at once.
- A still's own effects are not baked unless `fx = true`; held objects and props always are.

**The live fighter after the still** (`import/bakeseq.h`, `models.c` `seq_scene`, `cssview.c` `handoff`). In the baked style a
player's hexagon, every game alike, shows the baked still at once on hover and asks for the live model (`UI_MODEL_SEQ_FIGHTER`,
`models_css_sequence`, the importer's hover priority). The model appears exactly at the still (its motion, frame, face and the
bake's camera, which stays throughout) and the still fades out over 0.3 s. Then:
- The still's motion plays on for `still_play` frames (0, or "end"), then blends into the idle loop over `blend[0]`.
- A press (`MenuState.ready`) blends into the select motion over `blend[1]`, plays `select_frames`, then the `select_idle` loop
  over `blend[2]` while locked (none: back to idle). A release blends to idle over `blend[0]`. Hovering another fighter or
  costume starts over from the still.
- *Loops*: `idle_frames = [from, to]` (to < 0 from the end), closed by `idle_loop` `"wrap"` (`idle_seam = N` frames of
  crossfade), `"pingpong"` or `"hold"`; `idle_speed` (0 < s ≤ 8) scales its clock; `select_idle_*` the same.
  `select_idle_link` (default true) makes the select idle the idle loop itself; a table setting any `select_idle*` key without
  it is unlinked. `bake_seq_loop_frame` is the arithmetic; the seam is a second pose of the track (`BakeSeqPose.t2`, `w2`).
- *Per-game defaults*: Brawl, Smash 4, Ultimate: still `winN_wait@0`, select `winN`, back to `winN_wait`. Melee: `winN` stops
  at out -5 and its last frames `[-5, -1]` loop pingponged at 0.1x, the still the loop's first frame. SSB64: still
  `selected@-5`, the same end-of-motion loop. The win is `bake_default_win(game, id)` = 1 + (FNV-1a(id) + game) mod 3, so a
  fighter's portraits vary across games; the pose studio's "win 1 / 2 / 3" buttons write a whole win sequence.
- *Spin* (`[global] spin`, default off): a turntable on the live model (`css_spin_step`).
- Blends are bone-matrix lerps with a smoothstep weight. A motion the fighter lacks is replaced by the first it has of
  `bake_motion_fallbacks` (`models_seq_resolve`), and `portraitbake` bakes the same fallback (`bake_spec_rebase_still` for
  older bakes).
- The state machine is pure and GPU-free (`bake_seq_step`, `bake_seq_pose`); test `uiart_bakeseq`. `$SM_CSS_SEQ="t,press"`
  fixes a hexagon's clock and logs each resolved sequence; `--wait-portraits` waits for the live models
  (`models_css_sequence_pending`). The official style keeps the old panels (a turntable and up taunt; Melee the render).

*The spec's keys* (`data/css/portrait_bake.toml`: `[global]`, `[<game>]`, `[<game>.<id>]`, `[<game>.<id>.cN]`, each overriding
the one before key by key; `pose` reads as `still`):

```toml
[ultimate.mario]
still = "win_2@40"                  # the bake's pose: motion@frame (< 0 from its end: -1 its last frame)
face = "win_1@60"                   # optional: another motion's face (expression) on the still
camera = [-2.7, 7.5, -1.6, 15, 6, 44]   # target x, y, z (model space), yaw, pitch (degrees), distance; with fov
fov = 20
still_play = "end"                  # frames of the still's motion played on before idle (0 at once), or "end"
idle = "wait"                       # the idle loop
select = "appeal_s_r"               # played on a press
select_frames = [0, -1]             # its [from, to] (to < 0 from its end)
select_idle = "win_1_wait"          # the loop after it while locked in ("": back to idle)
blend = [16, 0, 0]                  # frames: still -> idle (and a release -> idle), idle -> select, select -> select_idle

[melee.fox]
still = "win1_wait@0"
idle_frames = [0, 52]               # the part of the idle motion that loops (to < 0 from its end)
idle_loop = "wrap"                  # "wrap" | "pingpong" | "hold" (stops on its last frame)
idle_seam = 8                       # wrap: frames of crossfade of the end into the start
idle_speed = 0.75                   # x the loop's playback rate
select_idle_link = false            # (default true: the select idle is the idle loop)
select_idle_frames = [0, -1]        # the same for the select idle loop
select_idle_loop = "hold"
select_idle_seam = 0

[global]
spin = false                        # a turntable on the live panel
crop_zoom = 0.7                     # x every cell's zoom (the globals compose, [global] x [<game>], on top of
crop_offset = [0, 0.05]             # + every cell's offset   each fighter's own zoom and offset)

[sm4sh.bowser]
anchor = "face"                     # the cell's crop: from the head ("face") or the whole silhouette ("body")
zoom = 0.6                          # its zoom (> 1 closer) and offset (fractions of the crop, y down)
offset = [-0.2, 0.05]
head = [0.42, 0.18, 0.58, 0.34]     # the head marked by hand (the bake's square, normalized) over the detection
```

The crop keys (`anchor`, `zoom`, `offset`, `head`, `crop_zoom`, `crop_offset`) are the composite's, never the bake's key:
bakedart crops the cell again from the same bake (`bakeport_cell_rect`), so they apply live. `crop_zoom` and `crop_offset`
compose down the chain instead of overriding; `head` is in the camera's frame, so a new camera wants it marked again. The camera
orbits its target (yaw 0 the fighter's front, + to its left; pitch + looks down); without it the bake frames the posed
silhouette (`bake_camera_auto`). The bake's key folds in the camera only when set and never the animation keys: a sequence
edit needs no re-bake; a still, face, yaw, fov or camera edit does.

*Motion names* (`models_bake_motions`, `bake_motion_name`): every animation a fighter has, in every game. First the shared short
names of each game's results and select motions (`wait`, `selected`, `win1..4`, `win*_wait`, `lose`, `appeal_hi/s/lw`), then
the fighter's own animations by the game's names in one spelling (lower case, `_` before each capital: `Win2Wait` ->
`win2_wait`, `AppealSR` -> `appeal_s_r`): SSB64 its motion table by the decomp's names (`gen/ssb64_motion_names.h`), Melee its
action table's animations (`..._ACTION_Wait1_figatree` -> `wait1`), Brawl its motion file's CHR0s, Smash 4 motion/body's,
bodyresult's and bodyentry's, Ultimate every motion kind. The list is names only; a motion is decoded the first time it is
posed. `portraitbake --motions` prints each fighter's list.

**The pose studio** (`app/posestudio.cpp`, `--pose-studio [--studio-game G] [--studio-fighter ID] [--studio-costume N]
[--studio-motion M] [--studio-frame F] [--studio-view still|browse|sequence] [--bake-spec FILE]`), for hand-picking every
fighter's portrait and sequence:
- *Left*: the game's fighters, curated (`C`) or default; top: game, fighter, costume (`[` `]`).
- *The 3D view*: the bake's square under the working camera (the still, the browsed animation or the sequence) with the cell crop
  (magenta) and silhouette box (cyan); "bake over it" blends the baked still in. Mouse modes: *camera* (Esc), *crop* (C: written
  as `zoom`/`offset` relative to the anchor, the globals inverted out), *mark the head* (T: `head`), *pop-out* (B: hover names a
  bone and region; click, shift+click, A / X to edit `popout`, `popout_add`, `popout_remove`), *bodies* (M), *cell bodies* (K).
  The view split is kept in the cache folder's `studio/pose_view_split.txt`.
- *Previews*: the cell in the tilted layout and in the level one (`css_tune_default_for`; its framing is `flat_offset` /
  `flat_zoom`), under the lens, and the pop-out alone. `silhouette_outline` draws a light line round the figure (default on for
  Mr. Game & Watch).
- *Centre tabs* (G): *the animations* (every motion, a scrubber; set the still, face, idle or select from the frame; I / O set a
  track's range, a loop's mode and seam, "preview the loop") and *the select screen* (`cssview_frame` on the full roster with the
  working parameters; a click edits that fighter; F full window).
- *Right*: the player's hexagon (R hover again, space press, loop, spin), the crop, the globals (`crop_zoom` / `crop_offset`), the
  sequence, the camera ("automatic camera"), reset, re-bake this costume or all (`portraitbake` with the working spec).
- *File*: save (ctrl+S) rewrites only the changed tables and keys (`bake_specs_rewrite`), undo / redo, revert. The app's portraits
  follow the working parameters while it is open.
- Screenshots: `$SM_POSE_STUDIO_T="t,press"`, `$SM_POSE_STUDIO_PANE=animations|css[,crop|head|bodies|cellbodies|popout|full]`,
  `$SM_POSE_STUDIO_RANGE=still|idle|select|select_idle[,preview]`, `SM_POSE_STUDIO_HOVER=u,v`.

**The look studio** (`app/lookstudio.cpp`, `app/css/look.h`; research/ui/look_studio.md has the pipeline and every knob). The
select screen's post-processing and the portraits' light in one place, presentation only.
- *The look file* `data/css/look.toml` (`--look FILE`; format: research/ui/look_studio.md "The look file") has six groups in
  pipeline order: `[bake]` (the light: key, fill, a second fill `fill2`, ambient with `sky` / `ground`, rim, wrap, AO, spec,
  outline, exposure, saturation, knee; directions `key_turn`/`key_tilt`, `fill_turn`/`fill_tilt`), `[grade]` (per game, with
  portrait-only terms off by default), `[composite]` (draw.c's shader), `[tile]`, `[name]` (including blend modes, which
  `text.c` supports per quad) and `[panel]`. An unset key keeps the code's default. `[bake]`, `[grade]` and the backdrop keys
  re-composite from the cache (`bakedart_set_look`); the rest apply next frame.
- *Launch*: `SDL_AUDIO_DRIVER=dummy smashengine --no-pads --look-studio [--studio-view lineup|select|match] [--studio-game G
  --studio-fighter ID] [--look FILE]`. Stage 1, lineup: twelve fighters per game (`cssview_lineup_frame`) as cells or full
  portraits over a chosen backdrop. Stage 2: `cssview_frame` with those twelve at the full roster's cell size
  (`$SM_LOOK_WHOLE=1`: everyone). Stage 3: a local match on the game's reference stage with four at a time (`LookStudioMatch`).
- *Controls* (Tab hides them): undo / redo, save (ctrl+S), copy as toml, revert, per-key reset, light "arrangements"
  (research/ui/baked_portraits.md), the background's parameters ("save preset as" a `.bgp`). B (or the SAVED / EDITED button)
  compares the look file against the edits; SAVED is an offscreen still, so the swap is a texture swap. L is a x2..x8 loupe.
- Screenshots: `$SM_LOOK_AB=saved`, `$SM_LOOK_AB_BENCH=N`, `$SM_LOOK_LOUPE=4`, `$SM_LOOK_LINEUP=...`, `$SM_LOOK_PANEL=0`,
  `$SM_LOOK_MATCH=0|1|2[,cells]`, `$SM_LOOK_SET=twelve|skin|custom:ID,...`, `$SM_LOOK_OPEN=...`, `$SM_LOOK_ARRANGE=0..5`,
  `$SM_LOOK_EDIT='[bake]|fill2 = 2'` (look TOML, "|" for line breaks; none saved).
- *The game look* (`render/meshlook.[ch]`, research/ui/look_studio.md "The game look"): per game, a grade (exposure, contrast,
  gamma, OKLab saturation, white balance, levels) run last in the model pass's fragment shader (`mesh_set_look`, around each
  game's fighters in `models.c draw_fighters_all`), light factors (`look_lights`; rim, specular, occlusion, wrap) and the game's
  own (Ultimate's LUT, Smash 4's light.bin time). Saved as `[game.<game>]` tables, read by the match renderer too
  (`cssview_look_init`); it applies in every match and in the portraits.
- *Game-lit portraits* (`--portrait-light game`; the default is the `portrait` rig): `bakedart.c` relights the cached layers with
  the light that game's fighters get on its reference stage (`models_game_light`, cached), through the game's lighting model and
  grade. No re-bake.
- Test: `app_look`.

Known gaps in cell art: Melee's Sheik uses Zelda's cell; the four Melee icon-art layers show one colour for every costume. The
out transition cuts to the next screen at its end rather than blending.

#### The profile layout

A theme's `character_select = "profile"` (data/themes/profile; `--css-profile` anywhere) makes the select screen one tall
rectangle per joined player instead of a grid (`css_profile_split`: one player the whole screen, more in equal columns). Each
holds the player's own two slim bands at the left, GAMES (short labels 64 / MEL / BRL / S4 / ULT) and FIGHTERS (the game's
cells as portrait icons, the selection always the middle row, wrapping), and the fighter live in the rest: from the side
(turned -90 degrees, facing the lists), framed on the upper body (`PROFILE_SPAN`: the wait pose's top down to 58% of the
fighter's height; `PROFILE_MAXHALF` when the box is narrow), playing the game's wait loop. The head shows `P1` and the game's
title; the foot the name, game, colour `n / m` and the lock (`READY PRESS START` once all have locked).

**Where it hooks.** `SESSION_CONTENT_CSS_PROFILE` (a content flag set by the theme like POSTER and TRAIN: `theme_content`,
`session_content_set_css_layout`); the lattice is built as the train layout's slots with `CssLattice.profile` set, so the lock
rules and descriptor are shared. `cssview_frame` returns false for it, so the session's draw list (`ui/cssprofile.c`
`css_profile_emit`: rects, faces and one `UI_MODEL_PROFILE_FIGHTER` per player) is drawn over a flat dark ground.

**Input is synced, the draw is not.** `css.c` `profile_step` maps the pad onto `MenuState`: up / down step the focused list
(wrapping; held repeats after 18 ticks, then every 6), left / right move the focus (`MenuState.prof_focus`); a game step picks
the same fighter by name in the next game; picks go through `set_pick`, A locks (`lockable`), B unlocks then leaves, X / Y
cycle the colour. Hold counters live in `cursor_x` / `cursor_y`. There is no CPU, Random or stock-count UI in this layout.

**The model.** `models.c` `profile_scene` poses the bake machinery's `"wait"` (every game, so SSB64 and Melee show a live model)
turned -90 degrees. SSB64's and Melee's extents are measured from their vertices at import (`ssb64_measure`, `melee_measure`);
the others use the select panel's measured extent. Dev: `$SM_PROFILE_ZOOM=k`, `$SM_PROFILE_DEBUG=1`; screenshots:
`--css-profile --game G --fighter ID [--game2 G2 --fighter2 ID2]`, `SM_CSS_TARGETS="0:x:lock,1:x"`. Test: `frontend_cssprofile`.

#### Layout tunes

The lattice's shape and room are tuned per set of games (csslattice.h `CssTune`; app/csslayout.[ch]): the cell aspect, the
largest cell, the players' row height (27 by default), the fighter render's size (`wing_view_h`), the roster's span and height
share, centring, and the rows' tilt (automatic: level with one or two games, 10 degrees with more). The defaults are constants,
with a second set for one or two games (`css_tune_default_for`, `CSS_TUNE_FLAT_*`, `CSS_FRAME_FLAT_ZOOM`).
`data/css/layout.toml` overrides them per game set, one table per set (keys joined by `+`: `[melee]`, `[ssb64+melee]`), and a
content's lattice takes the table whose games are exactly its own. Every reader takes the lattice's values (`CssLattice.tune`,
`sx`, `sy`, `tilt`, `label_y`). Synced like the rest of the lattice: peers must share the file. The shipped file has a `[melee]`
override (taller cells, no centring, three rows across the screen) and `center = 0` for all five games, so SSB64's band keeps
its slots at the left edge.

The pose studio's **layout lab** (L; `SM_POSE_STUDIO_PANE=lab`) edits it: the game set, the tune's sliders, F3's CSS panel, and
the select screen live under this machine's controllers. A table also frames the portraits in that layout (presentation only):
`frame_zoom`, `frame_x`, `frame_y`, and `[<games>.<fighter id>]` tables (`zoom`, `x`, `y`) composed on portrait_bake.toml's
crops (zooms multiply, offsets add, y down), re-cropped live. It also picks the players' fighters' frame (`wing_frame`,
`hex_size`, `hex_zoom`, per fighter `hex_zoom`, `hex_x`, `hex_y`). `--css-tunes FILE` reads the tunes from another file.

**Load latency: the held picture and what is made ahead** (research/perf/css_load.md). A player's box never shows the
placeholder silhouette while a pick's baked still is on its way (cssview.c `panel_art`): it holds what it showed last (picture
and live model) for up to 1 s for the same fighter (a costume cycle) or 0.25 s for another, else the fighter's costume 0 if
ready, else stays empty for 0.15 s before the placeholder. The layout and hand-off follow the fighter actually shown.
Made ahead, within the composite budget and never evicting a shown picture (`bakedart_prefetch_full`, up to `BA_FULL_MAX` 16
full portraits): a pick's costumes +1, +2 and -1 once it has rested 0.1 s; the default costume of the six nearest cells'
fighters once a cursor has rested 0.1 s (`prefetch_neighbours`; not while locked, in Half n Half or the train layout); the live
model's next costume after `CSS_DWELL_FRAMES`. A full portrait's composite redoes the cell only when a cell is shown and stale
(bakedart.c `entry_work`).
- On the select screen SSB64's and Melee's models import on the importer like the other games' (`JOB_SSB64_F`, `JOB_MELEE_F`),
  textures uploaded in chunks within `models_pump`'s budget; elsewhere their load is synchronous. Effects backends only try
  their lock on the render thread (`vicfx.c` hook_draw, `VicFxBackend.domain`); a frame that can't get it draws no effects.
- A press before the model is ready is kept: the sequence (`bakeseq.h`, "late") counts the press's age, and on arrival plays
  the select from where it would be now (capped at `BSEQ_CATCHUP_MAX` frames), so sound and motion line up. A costume change
  while locked carries the press (`models_css_sequence`, `seq_key`).
- Dev: `$SM_CSS_LOADLOG` logs each pick's image and model latency, held and empty frames, slow frames and composites;
  `$SM_CSS_SWEEP="id@game,..."` (with `_DWELL`, `_FLICK`, `_FLICKS`, `_SELECT`) drives P1 over fighters and costumes under
  `--css-demo`; `tools/dev/csssweep.py` runs both per game headless and summarises.

### 3.15 Mod packs (removed)

Mod packs and their fighters are not part of this engine; older code comments that cite §3.15 refer to them. The two
character-select features below are kept here under their headings.

#### The Subspace Army (PvE mode theme)

The night theme "Subspace Army" (`game_mode = "subspace"`, Brawl rooms only) is a PvE mode: a match on Final Destination (the
theme's set stage, so no stage select) where waves of Brawl's Subspace enemies come at the players until every player is out
of stocks. `MatchDesc.pve` -> `MatchRules.pve` -> Brawl's `GameModule.pve_step` once a tick of play; the wave state is in
`BrawlWorld` (synced). The design, the pool by tier and the cap: research/brawl/subspace.md §30. The enemy panel draws as for
`--pve-enemy`. There is no score or wave strip yet.

#### Half n Half and the box click (the character select)

- **Half n Half** (theme `game_mode = "half_n_half"`): each player's box is 1.5x wide and holds two fighters, both live (model
  keys the port and the port plus four). A locks the first ("FIGHTER 1 LOCKED"), the second is picked next ("FIGHTER 2
  PICKING"), A again and the player is ready; B steps back. The pair is free (any two fighters of any games), except a fighter
  that brings bodies of its own (Ice Climbers, Pokemon Trainer, Pyra/Mythra, Zelda/Sheik, a partner) or whose game has no split
  rules, refused with the reason in the box (`css_hnh_refuse`, the rule the fuzzer's Half n Half family uses: docs/FUZZ.md §11).
  The first fighter is always the left stage's (side A) and the second the right's (side B); which a player starts as follows
  crossgame §18.12. The stage select then asks for stage 1 (the left world) and stage 2 (the right), any stage of any game, the
  same one twice allowed; B undoes stage 1. All of it is synced menu state, so it works the same in a room.
- **Clicking your own box** (A with the cursor on it) or **Z** cycles a group cell's bodies (Pokemon Trainer's three,
  Pyra/Mythra): the one shown is the one the match starts with. Zelda/Sheik keep the A-held rule. The pin holds until the cursor
  moves to another cell.

### 3.14 Video in the UI themes

Themes can use video clips for their background, the Random button's art and their music.

**The player** (`app/video.[ch]`): a demux thread and a decode thread per stream, frames tagged with a generation a seek bumps, a
precise seek, VideoToolbox on the Mac, swscale and swresample. Its sound is an `AuStream` the theme mixer pulls (stereo s16 at
48 kHz), so `--audio-wav`, the music bus, loudness gain and mute apply. The clock is the caller's (`video_tick(now_ms)`), and
`video_set_blocking` makes offline runs deterministic. Pictures come out as RGBA (capped at 1280x720, backgrounds 1920x1080) with an
optional 160x90 luminance map for the grid's waves. Loops are seamless (a pass-length marker keeps one timeline). A clip nobody
draws pauses after 300 ms (`VIDEO_AUTO_PAUSE`).

**Hardening.** Every open goes through `input_open`: bytes only from our AVIO over a buffer or one file; `protocol_whitelist`
"none" and `io_open` refusing nested opens (HLS segments, concat entries, mov data references; `enable_drefs` 0);
`format_whitelist` mov/mp4, matroska/webm, ogg, mp3, wav (re-checked after the open); codecs checked by *name* (h264, hevc, vp8,
vp9, av1, aac, mp3, opus, vorbis, flac, PCM), since codec ids can differ between a libavcodec build and its headers; caps of
256 MB, 3840x2160 and 600 s; any error fails the clip over to its fallbacks.

**Build.** CMake `SM_VIDEO` (default ON) links libav through pkg-config: Homebrew's on the Mac; on Windows a trimmed LGPL FFmpeg
that `tools/windows/build.sh` cross-compiles (dav1d static, only the decoders, demuxers and parsers above, D3D11VA/DXVA2 hwaccels,
no protocols, network, encoders, muxers, filters or devices). OFF: `video_available()` is false and videos play their fallbacks.

**Themes** (theme.h, data/themes/README.md). `background`, `menu_music` and `[[featured]] tracks` accept `.mp4 .m4v .mov .webm
.mkv`; `[fallbacks]` gives a video a still and/or a sound (`"win.mp4" = ["win.png", "win.ogg"]`). The background loops muted via
`css_bg_set_video` (its luminance drives the waves, `bg_brightness_override`; fallback `css_bg_set_image` / `_bytes`); the Random
art likewise in a second slot (themeplay.c `vis_apply`, `kVisRandom`, `css_random_set_video`); music uses the clip's sound only;
popup previews show the picture above the popup. Sound is levelled like audio files.

**Lifecycle** (themeplay.h): a clip decodes pictures only where they can be on screen. The select screen's clips are open on the
character select, stage select and results; LOADING, the match and no session close them (`vis_park`), keeping their place for a
precise-seek resume. Music from a video discards the picture stream at the demuxer (`AVDISCARD_ALL`). A theme switch replaces the
clips; a clip resumes only for the same file. When a video can't play (no video in the build, a decode failure) its fallbacks do
(themeplay.c `src_open`). `--ui-demo` also runs live for measurements.

**Skinning uploads** (mesh_gl.c "TexPool"): bone palettes and recolour tables come from texture pools (six size classes) reused
only `MESH_FRAMES_IN_FLIGHT` (3) frames later (`mesh_frame_end`; `mesh_target_read` frees them for the bakes), so the driver
never waits on a texture in use; a table identical to one already uploaded that frame reuses its texture.

**Rollback.** Playback is presentation: the synced state says which clip and when. A music switch happens at once; what it
switched away from is *held* (sound read silently, clock running) until the switch's tick is confirmed (`final_tick`), so a
rollback that undoes it resumes the old clip in place. **Netplay**: video files are theme files, hashed and agreed like the rest.

**Tests.** `app_video`: decoding sample and generated clips (vp9+opus webm, h264+flac mkv, hevc+aac mp4, av1+opus mkv, mp3, wav),
seamless loops, precise seek, pause; hardening (HLS, ffconcat, truncated, random and garbled files, MPEG-4 part 2, over 4K, over
600 s, over the cap all refused); the theme player; fallbacks; F, the lifecycle through the flow.

**Known gaps.** Video backgrounds are for the character select only; RGBA upload costs a copy per frame; a spectator joining
mid-clip starts it from 0; a video's loudness is measured on the main thread at first play.

### 3.16 The stage and music inventory, and picks.toml

A local tool, not part of the app, lists every stage and track of each game so the user can choose what the stage select, the
stage-track popup and the themes offer (§3.12).

**The tool** (`tools/inventory/`). `inventory.py` runs a module per game (`inv_ssb64`, `inv_melee`, `inv_brawl`, `inv_sm4sh`,
`inv_ult`, sharing `inv_common.Inv`) over the user's own already-extracted game files. `sminv` (a CMake target) is its C helper:
`sminv stages` prints each game's stage list as `session_content_part_load` builds it, with the `ok` ("playable now") flag;
`sminv clip | clip-many FORMAT` decodes a song with the engine's readers (Melee HPS `MeleeHps`, Brawl BRSTM `brstm_open`, Smash 4
IDSP `au_idsp`, Ultimate `.nus3audio` via `ult_audio_opus`) into a 30 s clip normalised like theme clips (`au_clip_loudness`,
−18 dBFS) and Opus-encoded by ffmpeg. It only writes files (under `SDL_AUDIO_DRIVER=dummy`), to `<cache>/inventory/` (the page,
`inventory.js`, `data/<source>.json`, `img/`, `audio/`, `work/`), never the repo. Each track's `title_src` says where its title
came from; the claims are in each game's claims.toml (`brawl.sound.bgm-titles`, `melee.ui.sss-icons`, `sm4sh.ui.sound-db`,
`ult.inv.*`, ...).

**The picker** (`tools/inventory/page/`, plain HTML and JS via `file://`): Stages, Music and Summary tabs, filters and search,
a play button per clip (one at a time, only on a click) and a checkbox per pick; picks live in `localStorage` and export to and
import from `picks.toml`.

**picks.toml v1** (spec: `tools/inventory/page/README.md`), a strict TOML subset: `version = 1`, then a table per game (`ssb64`,
`melee`, `brawl`, `sm4sh`, `ultimate`) with `stages` (stage ids), `tracks` (tracks picked on their own) and
`[<game>.stage_tracks]` (`stage id = [track refs]`, a ref a bare id or `"<game>:<id>"`). Ids never contain whitespace, `"`, `\` or
`:`.

**The loader** (`picks.[ch]`). The app reads `<data>/picks.toml` at start (`--picks FILE`, `--no-picks`; a bad file is logged and
ignored); smpeer only with `--picks FILE`. The shipped file is `data/picks.toml`.
- `picks_parse` / `picks_load`: errors at their line, unknown keys warned and skipped, a stage with tracks but not in `stages`
  treated as picked. File order is the stage select's order.
- `picks_resolve` matches ids against the content's stages via `picks_stage_id` (SSB64's `nGRKind<Name>`, Melee's stage name,
  Brawl's disc name up to its first `_`, Smash 4's folder, Ultimate's `ui_stage_db` name), letters and digits, case-insensitive.
  Picks that don't load are left out with a log line; a game with no playable picks keeps every stage. The result is a
  `SessionPicks`: per game the stages in order, each with up to 6 tracks.
- `session_content_apply_picks` (after `session_content_assemble`) makes each governed game's stages its loadable picks, each
  `SessionStage` carrying its `tracks`; the default stage is kept if picked, else the first. The list is in the content table.
- **Netplay**: the host's picks govern a room. The host sends `picks_encode`'s bytes beside the content round's stage A
  (`NP_PICKS_CHUNKS`, 4 exchanges); every peer applies stream 0's, so the table hash covers the list. smpeer prints
  `STAGES round N: game:LABEL|...`.
- **The stage-track popup** (§3.12; `party_track_options`): a stage's picked tracks are offered as `PARTY_TRACK_GAME | k`, labelled
  by id (`MELEE: HYAKU`). With the popup off (the default) the match music follows §3.12 "Music (2026-12-23)". The chosen track
  reaches the adapter (`AuSetup.song`; `melee_audio_set_song`). SSB64's sequenced music offers no picks.
- `SESSION_MAX_STAGES` 256, `SESSION_PICKS_MAX` 64.
- Tests: `frontend_picks` A (parser), B (resolve, apply, popup, netplay bytes), C (with the data, each stage select offers exactly
  the playable picks in order); `netplay_e2e.sh` `picks`.
- Known gaps: stages without select-screen art have no image; the Smash 4 stage ↔ My Music mapping is inferred (tier 4); Brawl's
  `kStageList` gives Melee Pokémon Stadium Brinstar's My Music list (41 for 37), recorded in `brawl.sound.mymusic-lists`.

### 3.17 Smash 4 Omega stages and Ultimate Battlefield

Hazards and gimmicks are left out (Omega forms have none).

**Smash 4 Omega forms** (claims `sm4sh.stage.omega-*`; `research/sm4sh/stages.md`). A stage's Omega form is its own folder,
`stage/end/<Name>/`, beside the normal `stage/melee/<Name>/`.
- Collision: the form's LVD (`param/Z_<Name>_00.lvd`; `sm4sh_stage_load(fs, "end/<Name>")` finds it whatever it is called):
  an FD-shaped body (floor at y 0, Boxing Ring 0.54; ledges at x ±86.9), the shared blast zone (l −240, r 240, t 180, b −115)
  and camera, 4 or 8 spawns. Boxing Ring's walls are open below.
- Models: `sm4sh_stage_model_import(fs, "end/<Name>")`; `sm4sh_stage_model_shown` picks the sets, keeping one state of what the
  game switches between (a time of day, a look). Boxing Ring leaves out the light boards' KO, chance and sudden-death states and
  the big screen (a live camera feed at run time); Miiverse leaves out the post templates. `SM4SH_STAGE_ONLY=<substring>`
  imports only the matching sets.
- Content: all 56 Omega forms are in `kSm4shStages` / `MATCH_SM4SH_STAGES` (Flat Zone X, Boxing Ring and Miiverse first, then
  the rest in folder order; a stage number is part of a `MatchKey`, so the table only appends), labelled by
  `kSm4shStageLabels` ("MARIO GALAXY OMEGA"). Stored stage indices are s16 (`MenuState.stage`, `StageSelState.pick`, a theme's
  featured and stage-song stages), the netplay content summary carries a counted stage bitmap per game, and a content past the
  cap is an error from `session_content_assemble`. `--stage` takes the folder (`Galaxy`) or the label. An Omega form's music is
  its stage's My Music list.
- Netplay: the content table and assets hash carry the stage index (`MatchKey.stage`); a different table is a different
  `NETPLAY_BUILD_ID`.

**The Miiverse posts** (`sm4sh_miiverse.[ch]`, claims `sm4sh.stage.miiverse-*`; presentation only, never synced).
- The game's data holds no posts: its code clones a template card per post, a board quad (`stc_messageboard_set`, 51.2 × 19.2
  units, 8:3) in a frame (`stc_frame_set`: a light-grey rim and a soft shadow). `Miiverse_stdat.bin` gives ten slots at two
  depths (−100, −140), a card scale of 1.25 and display times of 540–800 frames shown, 270–400 away. Cards pop in with
  `dyr_FighterCallMotion`'s scale curve and shake with `dyr_shootDownMotion`'s jitter on a KO.
- Ours: posts from `data/miiverse_posts.txt` (`nickname | message`, `{name}` a player of the match), rasterized with
  stb_truetype into a 384 × 144 card (a Mii-icon stand-in coloured from the nickname, the nickname, a divider, the message on
  two lines) and drawn on the template's geometry at the stdat's slots. Each slot cycles on the match clock (a post picked by
  hash stays 9–13 s, shrinks away, returns with another); every card shakes after a KO. Built when the players change
  (`models.c` `miiverse_draw`); each peer draws its own file.

**Ultimate Battlefield** (claims `ult.stage.bf-*`).
- Collision: its own `battlefield_00.lvd` through `ult_match_set_stage`'s generic path: the main body (floor x ±80, ledges),
  three drop-through platforms (y 24.1 and 47.2), 8 spawns, blast zone l −240, r 240, t 192, b −140.
- Models (`ult_model.c` `kStages`): the sky dome, sun, ground and falls as the far backdrop, then the ring, platforms, plants,
  banners and water. `UltStageDef.ui` holds its `ui_stage_db` name (`battle_field`) for the audio playlist and the picks.

**Known gaps** (claim `sm4sh.stage.omega-hazards`): the normal forms' gimmicks (Flat Zone X's Game & Watch scenes, Boxing Ring's
ropes, truss, screen and light boards, Miiverse's platforms) aren't implemented; Ultimate Battlefield's day-to-night cycle
(`battlefield.stdat`) isn't imported, so it stays at day; the sky islands (`bg_far_skycity_set`) are left out until their
material's cut-out is read; these stages' spawns, ledges and blast zones are from the data (tier 3), and Battlefield's 1v1
start on the side platforms is unconfirmed (`ult.stage.bf-spawns`).

### 3.18 Costume recolour: texture labels and the themes' [[costume]] rules

A theme can recolour the fighters by body part, in every game (design: research/ui/party_flow.md "Themes"): a labeller finds the
parts, a shader recolours them, and the theme's rules say how.

**Labels in UV space.** Every albedo texture of a fighter gets a *label map*: per texel a region id, each region one UV island's
colour cluster with one label `group.part` from `data/skins/labels.toml` (skin, body, hair, eye, mouth, clothing, armor, weapon,
mark, glow, other, and their parts). One labelling covers every costume that puts the texture in the same place (the 64 x 64 UV
silhouette, IoU >= 0.85). The engine's part is game-neutral (`engine/render/skinlabel.[ch]`, library rmodel); Ultimate's is
`engine/games/ultimate/ult_skin.[ch]`.

**The labeller** (`sk_label_texture`, `sk_labels_finish`; deterministic): UV islands from the draws' welded triangles; per island
k-means in OKLab over every official costume's colours (up to 5 clusters), so what changes together stays together; then a label
per cluster from the overrides, names (`keywords`), the texture's class (`[classes]`, claim `ult.skins.texture-names`), the
material (scattering: skin; emissive: glow; metalness: metal), the bone zone, the costumes' variance (a constant patch where its
island changes is `mark.emblem`), colour and the species (`data/skins/species.toml`). Regions merge across islands and textures
(at most 255). Profiles per region and label record how the official costumes change it (rate, hue range, dE).
- *Cache*: `ultimate/skins/<fighter>` keyed by `SK_LABELLER_VERSION`, `ULT_SKIN_VERSION`, the costumes' `model.numatb` and the
  data files' bytes; `ultmodeltool --labels all` builds them ahead (else the app labels on the importer thread). A model no group
  covers is labelled alone (`<game>/skins-alone/...`).
- *Overrides* (`data/skins/<game>/<fighter>.toml`, format in `data/skins/README.md`): `species`, `[[region]]` (texture, island,
  optional cluster), `[[texture]]`, `[[mesh]]`, `[[material]]` -> label; painted in the skin studio (below). Each game's review
  verdicts are in its `review.toml`.

**The recolour** (`mesh.h` `mesh_set_regions`, `mesh_set_recolor`; GL and GPU backends). A texture's region map (R8, nearest) makes
its draw recolour per region before lighting: the texel to OKLab, `ab' = M ab + t`, `L' = ls L + lo`, back to sRGB; 8 floats a
region in a 512 x 1 RGBA32F texture per draw. Normal and PRM maps are untouched; the metal F0 uses the recoloured albedo.

**Rules to transforms** (`sk_transforms`). Per region, the last rule taking its label (targets minus `exclude`; `"skin"` also takes
`body.*` on a skinless species; identity labels `eye.*`, `mark.*` only under `force`) moves the region's mean to a target colour,
each texel keeping its offset (hue rotated, chroma scaled, neutrals shifted, gamut-capped).
- `force`: the rule's hue and chroma; `keep_shading` keeps each texel's lightness.
- `natural`: only regions the official costumes change, within their hue and chroma ranges, at most 1.25 x their largest shift.
- `bold`: those ranges widened by 30 degrees, chroma x 0.8..1.3, up to 1.5 x the largest shift.

**Themes.** `[[costume]]` (theme.h `ThemeCostume`, up to 8; one `[costume]` table is one rule): `targets`, `color = "#rrggbb"`,
`mode`, `keep_shading` (default true), `exclude`; unknown tags are logged and ignored. Presentation only: the theme is agreed by
id (§3.12). The app hands the rules to the model cache each frame (`themeplay_def`, `models_set_costume_theme`); only a fighter on
the theme costume is recoloured (`MSLOT_THEME`, `UI_MODELF_THEME`; `models.c` `theme_gate`). Test fixtures (`make_samples.py
--fixtures`): `im_blue`, `pink_natural`.

**Tools.** `ultmodeltool --labels FIGHTER|all [--png DIR] [--regions] [--cells]`; `ultshot --roster MOTION --roster-per N
--roster-list a,b --costume K --theme DIR --tag NAME`; `csspanelshot --theme DIR`. **Tests**: `render_skins`, `frontend_party` D.

**Known gaps.** Ultimate's `ult_skin.c` keeps its own build (its island numbers stay fixed for the overrides). Creatures' parts
sharing the body's texture, Steve, Pac-Man, Mr. Game & Watch and Wii Fit Trainer label poorly; Inkling's costumes 3-7 and the
Koopalings' textures stay unlabelled (UVs differ from costume 0); hair as skin and faces as headwear are the commonest mislabels.

#### The theme costume

A theme with `[[costume]]` rules gives every fighter a "theme" costume: costume 0 recoloured by the rules, the select screen's
default (§3.13 "Costumes") and first in the X cycle. A player on an official costume gets it unrecoloured. The choice is synced
(`MenuState.costume` `CSS_COSTUME_DEFAULT` with `MenuState.theme_costume`; `MSLOT_THEME` on costume 0 in `MatchDesc`); the
recolour is presentation. After each match the room's next theme takes over when the results are left, and a player on the
default follows it. A theme without costume rules adds no costume.

#### The theme costume in 2D

`import/recolor2d.[ch]` (library smuiart) and `models.c` `models_theme_art` give the 2D art an approximation (method A2 of
research/ui/costume_recolor.md); 3D models get the real recolour. A mask is learned per fighter from its palette-swap costumes
(silhouette IoU > 0.9): the pixels at least two swaps change, grouped by k-means (4). The theme's main colour
(`models_theme_color`) goes to the largest chromatic group, the others keeping or moving to a harmonious hue, every pixel keeping
its lightness. A render can't tell skin from clothes, so only the hue is used. With no swaps to learn from the chromatic pixels
lean 60% towards the hue (`RC2_TINT`), skin-like tones kept; opaque art with none is left alone (`RC2_NONE`). Cells are recoloured
through their crop (`rc2_apply_crop`); Melee's icon cells keep costume 0; SSB64 takes the tint. Jobs run on the importer below the
hovered fighter; masks and results are cached (`<game>/theme2d-model/...`, `<game>/theme2d/.../<rrggbb>`, `RC2_VERSION`).
`SM_THEMEART_LOG=1`, `SM_THEMEART_DUMP=DIR`. Test: `uiart_recolor2d`.

#### Every game: skinbuild, flat sources, colour layers

Smash 4, Brawl, Melee and SSB64 go through one game-neutral builder (`engine/render/skinbuild.[ch]`) and a module per game
(`brawl_skin`, `sm4sh_skin`, `melee_skin`, `ssb64_skin`) turning a costume model into an `SkbModelIn` (the RmModel, texture and
draw names, flat keys, the palette slots' body zones, from bone names or by position via `skb_zone_at`, and colour layers).
`skb_build` groups and labels the costumes' textures and flat sources; `skb_attach` matches a drawn costume and measures its colours.
- **Names** (claims brawl.skins.names, sm4sh.skins.names, melee.skins.names, ssb64.skins.costumes): Brawl's TEX0 and material
  names, Smash 4's NUT ids with the costume byte cleared and NUD mesh names; Melee and SSB64 are positional. Their draws are
  `SK_DRAW_ANON`, so kept skin tones are skin and a nameless human's kept head part is hair.
- **Flat sources** (`SkFlatIn`): a draw with no UV-mapped albedo but a colour source (`rm_color_source`: the N64 combiner's
  primitive or environment colour, a program's colour constant, vertex colours) is one colour per costume under a key (`@d012`),
  labelled and overridden like a texture.
- **Palettes**: colour-indexed textures are decoded per costume's palette, so entries that change together cluster together.
- **Colour layers**: Smash 4's second diffuse layer and Ultimate's Texture1 and emission layers are labelled in their own UVs;
  eye textures' `_w_` / `_b_` / `_g_` letters give the white, iris and highlight (`eye.gloss`).
- **The shader**: `mesh_set_draw_regions` moves a flat draw's colour source (constants per draw, `sk_apply`; vertex colours in the
  vertex stage, `u_rvc`); region maps bind per map (`u_rc`). models.c keeps a `FighterSkin` per entry and sets the transforms
  before each draw, mixed matches included.
- **Tools**: `brawlmodeltool`, `sm4shmodeltool`, `meleemodeltool`, `ssb64modeltool --labels NAME|all [--regions] [--png DIR]`;
  `csspanelshot --grid [--grid-layout CxR@WxH] [--grid-only a,b] --theme DIR --tag NAME`. **Tests**: `render_skins`,
  `frontend_skins`.

#### Skin studio

A developer tool inside the app for the two hand-made halves of the recolour, painting the labels (the override files) and editing
the themes' `[[costume]]` rules, both with a live preview. Presentation tooling only.

**Opening it.** F3's **Skin studio** button, or `smashengine --skin-studio` (no session). Flags: `--studio-game
ultimate|brawl|sm4sh|melee|ssb64`, `--studio-fighter NAME`, `--studio-costume N`, `--studio-tab paint|review|theme|eyeline`,
`--studio-texture N|NAME`, `--studio-select ISLAND[:CLUSTER][,...]`, `--studio-motion KIND`, `--studio-yaw DEG`, `--studio-theme
DIR`, `--studio-grid a,b,c`, `--studio-hue-cycle`, and for scripted runs `--studio-assign LABEL`, `--studio-save`. `--skins-dir
DIR` points at another copy of `data/skins`; `--themes-dir` the user's themes. `--screenshot` waits for loads and thumbnails.

**Design.** `app/skinstudio.cpp` (Dear ImGui) is game-neutral: a `StudioBackend` (`app/studio.h`; `app/studio_games.c` for Brawl,
Smash 4, Melee and SSB64, `app/studio_ult.c` for Ultimate) lists fighters and costumes and loads a `StudioModel` (the CPU model,
names, labels with islands and clusters, the costume's recolour maps). The documents are `engine/render/skinedit.[ch]` (the
override file as an editable list, its writer, undo, the *cells* — island x cluster — and the review file) and
`engine/frontend/themeedit.[ch]` (a theme's rules written back). The 3D view is lit as a match lights Ultimate
(`models_ult_light_view`): drag orbits, right/middle-drag pans, wheel zooms, F frames.

**Label painter.** The model and the texture atlas side by side with label colours and island (white) and cluster (grey)
outlines; the model's overlay is drawn by the recolour path itself, so it is lit like the costume (O toggles it). Hover picks a
cell in both views (a ray against the CPU-skinned triangles); click selects, shift-click adds or removes, I whole islands, L lasso.
A palette label assigns `[[region]]` entries; buttons apply it as `[[texture]]`, `[[mesh]]` or `[[material]]`; "auto" removes the
selection's entries; a species row overrides the species table. The profile panel shows the cell's label, source and how the
official costumes change it, and flags suspicious labels. Save writes `<skins>/<game>/<fighter>.toml` sparse and normalized
(comments kept), relabels and refreshes the model cache. *Review* (`--studio-tab review`) walks the game's fighters with "looks
right" and "fix" into `<skins>/<game>/review.toml`.

**Theme editor.** Lists the user's themes and the samples; a theme's rules (add up to 8, remove, reorder), each with target and
exclude chips (unknown tags red), colour, mode and keep_shading; a live 3D fighter and grid follow the colour, and the hue cycle
turns every rule's hue. Save rewrites `theme.toml` keeping every other byte and unchanged rules' text (themeedit.h); "new" creates
`<user themes>/<name>/theme.toml`.

**Keys** (Cmd for Ctrl on the Mac): Space play/pause, F frame, Tab switch tools. Painter: 1 skin.skin, 2 hair.hair, 3 clothing.top,
4 clothing.bottom, 5 clothing.accessory, 6 the species' body label, 7 eye.sclera, 8 mark.emblem, 9 armor.metal, 0 or
Delete/Backspace auto (shift+0 other.other); Ctrl+Z, Ctrl+Shift+Z / Ctrl+Y, Ctrl+S; Esc clear; I, L, O; [ ] texture; PageUp/PageDown
fighter; in review Enter looks right, X fix. Theme editor: Ctrl+S, Ctrl+Z / Ctrl+Y, H hue cycle.

**Tests.** `render_skinedit` (the writer round-trips byte for byte, sparse and ordered, and every shipped override is in its form),
`frontend_themeedit`.

**Eyeline anchors** (`data/anchors/README.md`). The studio's **eyeline** tab sets, per fighter, an anchor for face accessories
(the sunglasses) in `data/anchors/<game>.toml`: a palette slot plus a frame in its space (position, forward, up, width = the eye
span) and hand tweaks (`off`, `rot`, `scale`). Code: `app/eyeline.[ch]`, `app/skineyeline.inc`.
- *Detection* (`eye_detect`): over 17 sampled poses the vertices on `eye.*` label cells give the eyes and their normal; the slot
  whose carried point drifts least from the eyes wins. With no eyes (`how = "none"`) the head is the top 16% of the model and
  forward comes from `eye_face_guess`; with one eye or a merged blob (`eyes = 1`) the face's midline is found by a mean shift.
  The span is held to 0.2-0.38 of the head's extent.
- Costume blocks `[name.cNN]` inherit the fighter's tweaks (`eyefile_resolve`, `eye_anchor_uninherit`); `inherit = false` opts
  out (written for costumes on another skeleton, the Koopalings). `world` / `world_fwd` placements convert at the wait pose's
  frame 0, the slot found by `eye_slot_near`; `reslot = N | "auto"` moves an anchor to another slot keeping its drawn place
  (`eye_reslot`).
- Headless: `--studio-tab eyeline` with `--studio-frame F`, `--studio-zoom head[,points]`, `--screenshot`; `--eyeline-auto
  GAME|all` detects and writes the file (never over `manual` or tweaked entries) and draws `<out>/eyeline_<game>.png`;
  `--eyeline-sheet GAME|all` the sheet alone; `--eyeline-out DIR`, `--eyeline-dir DIR`; `EYE_REVIEW=1` review panels.
- Known gaps: the facing guess is the root's; Melee's and SSB64's eyes are mostly texture swaps the labels don't mark; painted-on
  eyes that change with the expression can't be followed by any slot.

**Known gaps.** No brush or sub-island split (the override format keys on islands and clusters; the lasso selects whole cells).
SSB64's backend has no preview grid. The preview grid frames the rest bounds, so big fighters come out small. The studio keeps no
state between runs.

### 3.19 The menus' sounds (ui_sounds.toml)

The engine's own game screens (the character select, the stage select, the party popups, the results; not the shell, the
high-level menu, which makes no menu sounds) play sounds for their actions, taken from any game's own menu sounds or the user's
files, mixed freely: a sound map says which plays for each action.

**The actions** (`engine/frontend/uisnd.h`):

| action | when |
|---|---|
| `css_hover` | character select: a cursor onto another fighter (another cell, or the same cell in another game), or back onto one; onto the Random button |
| `css_select` | character select: a fighter locked in (the Random button's draw too, again while locked) |
| `css_costume` | character select: the costume changed (X); unset, it plays `cursor` |
| `css_ready` | character select: every joined player locked (the "ready to fight" banner) |
| `confirm` | START on a ready select screen (the stage select opens); a popup's choice made |
| `stage_move` | stage select: the picker's cursor onto another stage, or another page (a page plays it once: stages swiping under the cursor don't tick, `StageSelState.swipe`) |
| `stage_select` | stage select: a stage picked that goes straight to the match |
| `stage_pick` | stage select: a stage picked that opens the music choice; unset, it plays `stage_select` |
| `forward` | a player joins; a popup opens; the results go on to the character select |
| `back` | a player leaves or unlocks; the stage select backs out; a popup closes with B |
| `cursor` | a generic move: a popup's option, the stock count; unset, it plays `stage_move` |
| `pause` | the match paused (§3.10 "The pause menu"); unset (the default), the paused match's stage game's own pause sound |
| `unpause` | the match resumed (not a quit); unset, the stage game's own (silent where the game has none) |

**Triggers (presentation only).** `fsession_step` copies the synced state before the tick's phase step (after the room's system
frames, so a leaver's removal is silent) and, after it, `uisnd_diff` compares the two: the menu state, the stage select's picks,
the party popups and the phase. Each change is one `SM_EV_UI` event (args: the action, the player's port or none; entity -1, seq
`UISND_SEQ0 + i`) through the presentation hooks, keyed by the session tick like the sim's events. A player's most important
change wins a tick, and each action sounds once a tick. The audio's rollback queue (au_fx.h) plays each once: a resimulated tick
re-emits the same event (confirmed, not replayed), a mispredicted one is cancelled in 2 ms. Nothing synced is written, and a
session without presenters (tools, tests, smpeer) does nothing more.
- *Whose moves:* every player's, on every machine, as one console plays all four cursors' sounds, so a peer hears the others'
  moves and a spectator hears the room. `players = "local"` keeps only this machine's streams (and the screen's own port-less
  sounds).
- *Layers*: an action plays up to 4 sounds at once, each with its volume and delay (`[ "a", { sound = "b", volume, delay } ]`);
  one play is one handle, so a rollback's cancel takes every layer. A `"name"` layer is the narrator's call of the player's
  fighter (SM_EV_UI's args[2..3]: its game and manifest index) in its own game's voice, from the sysaudio extraction
  (`<cache>/<game>/sysaudio/names/<id>.wav`). The default (Brawl's): `css_select` the coin and the name, `confirm` and
  `stage_select` the click and the crowd (`snd_se_audience_suddendeath`).
- *Not sounded:* the popups' previews (their clip plays) and the stage select's Random tile and page arrows while only hovered.

**The map.** `data/ui_sounds.toml` is the shipped default; `ui_sounds.toml` in the user's content folder (next to `songs.toml`,
theme.h `theme_user_dir`; `--ui-sounds-dir DIR` for runs) goes over it action by action. The format (data/README.md):

```toml
version = 1
volume = 1.0                  # every UI sound (0..2), on top of the effects volume
players = "all"               # "all" or "local"
[sounds]
css_hover = "melee:sfx_174"                                    # a game's sound
css_select = { sound = "brawl:snd_se_system_Plate_Off", volume = 0.8 }
css_ready = "ultimate:se_system_r2f"
confirm = "sounds/ready.ogg"                                   # an own WAV/OGG/MP3, relative to the content folder
back = "none"                                                  # silence (no fallback)
```

A game's sound is `"<game>:<name>"` (ssb64, melee, brawl, sm4sh, ultimate), the name as the extraction names it: SSB64
`fgm_<id>` (the FGM id), Melee `sfx_<id>` (bank × 10000 + index), Brawl the RSAR sound's name, Smash 4 the nus3bank tone's,
Ultimate the nus3audio entry's. Any clip of a game's sysaudio index also works (`"melee:main/sample_0119"`).

**The default is Brawl's set**, the one game whose every action was read from its menu code (claims `brawl.ui.*`):
`snd_se_system_cursor` (hover, costume, stage cursor, cursor), `snd_se_system_Plate_Off` (select), `snd_se_select_r2f` (ready),
`snd_se_system_fixed` (confirm, forward), `SND_SE_SYSTEM_FIXED_L` (stage pick), `snd_se_system_cancel` (back).

**The games' sounds** (`engine/frontend/uisound/uisndx.c`): a catalogue of 1–4 candidates per action and game with where each
comes from (claims `<game>.ui.*`); `tools/ui_sounds.py page` (below) lists them side by side.

**Extraction.** `sysaudio` writes each game's catalogued candidates as the app plays them:
`<cache>/<game>/sysaudio/ui/<action>/<name>.wav` and `ui/index.tsv`; `--ui-only` writes those alone. SSB64's, Melee's, Brawl's
and Smash 4's resident sounds are rendered through their adapters (the game's own volume; 48 kHz stereo); Ultimate's and Smash 4's
other banks are the data's samples at their adapter's level. `tools/ui_sounds.py page` writes `<cache>/ui_sounds/index.html`:
every action's candidates side by side with the line to paste. Nothing of it enters the repo.

**The player** (`engine/frontend/uisound/uiplayer.c`, library `smuisound`): its own small mixer, summed after the games' and the
theme's, on the effects bus. The map's clips are decoded once when it loads (a game's from the cache's `ui/index.tsv`, an own file
by au_clip). A catalogued sound the cache lacks is extracted by the app once, when that game is open and no match is loading or
playing; a peer without the game is silent there. An action's new sound cuts its last one (10 ms). The log names each sound
(`audio: ui css_hover P1 at tick 11`) and the map at start. A Brawl name call goes through its narrator's live effects (§3.10
"The narrators' effects").

**The theme hook.** audio.c asks the room theme's sound map (themesnd.h) first for every event; `theme_sound_classify` gives UI
events no class, so a theme can't replace them yet (a `ui:<action>` key would be added there).

**The select screen's own sounds (`data/css/select_sounds.toml`).** A fighter locked in can have its own sounds instead of the
map's `css_select` layers: per game and fighter up to 16 picks, each a clip starting `at` seconds (0..20) after the lock-in, at
a `gain` (0..1) and `pitch` semitones (-24..24). The file is written by the clip picker (`python3 tools/sounds/clippicker.py
build`, then `serve`: a page to listen to each fighter's sounds and pick them; format version 2, version 1 still read); the content
folder's `select_sounds.toml` goes over it fighter by fighter. `uisound/selpicks.c` reads it (bad entries skipped and logged once,
numbers clamped); `uisound/selpicksx.c` extracts a pick `"<game>:<name>"` to `<cache>/<game>/sysaudio/picks/<name>.wav` the first
time it is needed (leading silence cut, at most 6 s, peak 0.7; failures listed in `picks/failed.txt`; `sysaudio --picks [FILE]`
extracts ahead). `"name"` is the narrator call. Playing (`uiplayer_play_fighter`): the call at once, the picks after it ends plus
their `at` (`UIPLAYER_PICK_GAP`), each its own voice, `pitch` as playback rate. Picks are cut by the player's next lock-in, its
`back`, or anyone's `confirm`; a rollback's cancel takes the whole play. Test: `frontend_selpicks`.

**The victory motions' own sounds** (`docs/ui/victory_sounds.md`). The select motion is nearly always a victory pose whose script
fires voice lines and effects; with `source = "victory"` (the default) a locked fighter plays those instead of its picks
(`"picks"` keeps the picks). Collectors (`uisound/victoryx*.c`; `sysaudio --victory [FIGHTER]`, or the app on a worker thread) walk
each fighter's `selected`, `win1`..`win4` and `appeal_*` scripts (`vic_walk`; SSB64 from a generated table,
`tools/sounds/ssb64_victory_gen.py` -> `uisound/gen/ssb64_victory.h`) into `<cache>/<game>/sysaudio/victory/<fighter>/` and an
`index.tsv` (`victory.h`). Smash 4 and Ultimate costumes with voices in banks of their own (claims `sm4sh.audio.costume-bank`,
`ult.audio.costume-bank`) get their own sets `<fighter>@c<NN>` (`VicCollectCostumes`, `vic_find_costume`). The events play from
the lock-in on the live model's resolved select motion (`uiplayer_set_motion_fn`); `victory_start = "after_call"` delays both the
timeline and the live motion until the call ends (`uiplayer_select_delay` -> `models_css_select_delay`). Test: `frontend_victory`.

**The balance** (`uisound/vicnorm.{c,h}`, `engine/audio/au_lufs.{c,h}`, uiplayer.h `UiPlayerBalance`; select screen only): each
fighter's lock-in sound is brought to -22 LUFS (`VN_FIGHTER_LUFS`, BS.1770; peak under 0.7, boost at most +12 dB) and each
narrator call to -16 LUFS (`VN_NARRATOR_LUFS`), measured once per game into the import cache (`<game>/vicloud/index`). The fighters
play on their own mixer with headroom (`UIPLAYER_HEADROOM`), ducked `UIPLAYER_DUCK_DB` (3 dB) while a call is heard, and send at
0.2 to one small-room AX ReverbHi bus (au_aux.h). `sysaudio --loudness` measures everything; `sysaudio --css-mix DIR
game:fighter,...` renders lock-ins; `SM_CSS_BALANCE=0` plays everything as extracted. Test: `frontend_cssbalance`.

**The victory motions' own effects** (`docs/ui/victory_fx.md`). The same scripts' effects, sword trails, props, model parts,
faces and visibility switches are indexed per fighter and motion (`uisound/vicfxindex.{c,h}`,
`<cache>/<game>/victory_fx/index.tsv`; `sysaudio --victory-fx`, or the app on a worker thread) and played on the posed body by
`app/vicfx.h`: the select screen's live fighter (through `models_seq_draw`'s `models_set_fx` hook), the pose studio, and the baked
portraits when a fighter opts in (§3.13, `fx = true`). A game's backend (`kVicFxBackends`) drives its match's own
effect code on the skeleton with no World (Melee: `melee_vfx_puppet`; parts and faces via `melee_parts_demo_at`). The effects run
on the sequence's own clock and random streams; a restart fast-forwards from frame 0, so a bake and the live model's first frame
agree. For Ultimate the puppet's frame is the model's own with the demo pose's removed Trans restored (`SM_VICFX_BODYFRAME=1`: the
old frame), and articles' clips and `IS_EXIST_ARTICLE` are answered from the index. Presentation only. Test: `frontend_vicfx`.

**Checked by** `frontend_uisnd`: the map (every form, errors, the user's over the shipped one, a sound for every action), the
player (volumes, "none", fallbacks, `players = "local"`, a cancel, sound off), `uisnd_diff` on hand-made states, and (with SSB64's
data) a scripted session under the real rollback queue. `smashengine --screenshot S --ticks 280 --audio-wav W --ui-demo
--no-themes` renders the scripted character and stage select offline.

**Known gaps.** No per-player pan; no theme `ui:` keys; Ultimate's select sounds are inferred from names only, Smash 4's hover and
costume from Brawl's.

### 3.20 Playtest diagnostics: logs, recordings, desync dumps, reports

When something goes wrong in a playtest on another machine, the player can save one archive with what is needed to debug it.
None of it reads anything but the session's saved states and counters; nothing changes the wire or the synced state.

**The log** (engine/frontend/applog.h). Every app run writes `smashengine_<date>_<time>.log` in the per-user log folder
(`%LOCALAPPDATA%\smashengine\logs`, `~/Library/Application Support/smashengine/logs`, `$XDG_DATA_HOME/smashengine/logs`;
`--log-dir DIR` another, `--no-log` none; a `--screenshot` / `--shot-at` / `--quit-at` run writes none unless `--log-dir` names a
folder). stdout and stderr go through a pipe a thread copies to the console and the file, so the file holds everything printed.
Its header names the build (`NETPLAY_BUILD_ID` and the git revision, `sm_gitrev.h`), the OS and the command line; then each
opened game's version and image fingerprint and the content table's hash. A netplay room's code is appended to the name once
seated. Scrubbed as written: the home folder becomes `<home>`, each game image `<rom:melee>` (its folder `<romdir:melee>`, other
sources `<rom>`), key files `<keys>`, key values `<key>`, any run of 32+ hex digits `<hex>`. The newest 20 logs are kept.
A crash (engine/frontend/crashlog.h) ends the log in a `crash: CRASH:` block written directly: the signal or exception and the
faulting address, the thread, the frame's place and tick (`while [css] at tick 5965`), the main image's load address and the stack
as module+offset with symbols (for `atos -o smashengine -l <base> <pc>...` or `addr2line`); on Windows also a minidump beside the
log (`.dmp`, the newest 3). Then the default action runs, so the system's own crash report is still written. Test:
`frontend_crashlog`.

**Netplay** (netplay.h `record_dir`, `desync_dir`, `stats_every_ms`; the app sets all three to the log folder). Every session is
recorded (`match_<date>_<room>_s<stream>.smrep`; `smpeer --replay` plays it; it stops at a content change). A `NETSTATS` line every
5 s gives per peer the ping and input packets per second, rollbacks, depth, resimulated ticks, stalls and holds, packets in/out,
resent frames and gaps; "match start" says when this machine had its assets, models and shader programs; the room's events (ROOM,
SEATED, PLAYING, LEAVING, GONE, BYE, CLOSED) are printed. A peer whose HELLO carries another `NETPLAY_BUILD_ID` is refused at once
and plainly ("your build (45) is older than the host's (46) - update smashengine").

**Desync dumps** (desyncdump.h). When the desync exchange latches, `desync_<date>_<room>_s<stream>.smds` holds the confirmed
snapshots still in the session's ring nearest the latched tick (up to 8 full states, ~6.5 MB, ~40 KB zipped) and a `.txt` with
each part's hash. Parts are FsState's and World's fields and each entity's (`fs.menus`, `world.rng`, `world.entities[3].kin`,
...), cut at field offsets so they cover every byte. `smdesync A B` (or `smdev desync A B`, which also takes report zips) compares
the ticks both dumps hold and names the first differing part, its offset and bytes. Test: `frontend_report` (an injected
divergence; with SSB64's data two in-process peers, one misreading a stick from tick 240).

**Reports** (report.h, app/reportsend.h). The shell's report page (`--shell-screen report`) lists what goes (the 3 newest logs, 2
recordings, 4 dumps with their .txt) and its size; SAVE zips them on a thread with a report.txt (build, OS, room) into
`<log folder>/reports`, and the page shows its path and OPEN FOLDER, for the player to send it by hand. `smashengine
--send-report` does it without a window (`REPORT SAVED <zip>`). Nothing is uploaded.

**The build on screen.** HOME's top right corner shows `BUILD 45  REV <git>`. `tools/windows/publish.sh` uploads the Windows zip
for playtesters.

**Picture: image playlists** (`nightplaylist.h`, nightpic.cpp, the victory studio's Night panel).
`data/victory/night/playlists.toml` (`[[playlist]]`: `name`, `weight`, `pictures` = KO scenes cycled (0 all; `results_night_cap`),
`image = "<file>"` and `jingle = "<file>"` lines, none listed = all). One playlist is picked per match from the synced seed, match
counter and reroll (`nightpl_pick`; weight 0 or no usable image: never; no file: one implicit playlist of every switched-on image).
Per image `images/<stem>.toml` (`render = "normal"|"bump"`; `[bounds]` x / y / scale: the box, centre and size as fractions of the
4:3 picture, into which the fighters' alpha extent is fitted; `[camera]` yaw / pitch, applied via `models_kf_cam_offset`) and
`images/<stem>.mask.png` (white: the image covers the fighters). Jingles: the playlist's list intersected with the variation's
(audio.c), falling back to the playlist's. The studio's "picture playlists" panel edits the list (saved at once) and its image
editor drags the bounds, paints the mask, and sets camera and render mode over the last PLAY's pose; SAVE writes the sidecar and
mask.

### 3.21 Attribution cards (credits)

Who made what the player sees or hears is shown where they are looking, with a link to the source.

A **card** is a small tile (a thumbnail and a short title) drawn above the music display on HOME. Clicking or selecting it (mouse,
pad A / Enter, or `click:` / `press:` in a `--shell-nav` script) opens a modal with the whole credit: title, artist and author,
licence, notes, free-form lines and the source URLs. A URL row is a link opened in the system browser (`SDL_OpenURL`) only on a
player's click; a `--screenshot` or `--headless` run installs no opener (`$SM_CREDIT_NO_OPEN=1` does the same anywhere), logging
`credits: would open ...`. Only `http://` and `https://` open.

Presentation only, local: the registry is this machine's (`engine/frontend/credits.[ch]`, pure C). Cards never reach the sim,
netplay or a replay. At most four cards show (the newest nearest the music display, "+N MORE" under the rest); the registry holds
48.

**The C API** (`credits.h`). A card is `(owner, id)`: the owner names who pushes ("theme", "css", "match", "music"), the id is the
owner's own key. Strings are copied; pushing an existing `(owner, id)` updates the card in place.

```c
CreditCard c = { 0 };
snprintf(c.title, sizeof c.title, "Fan art");
snprintf(c.image, sizeof c.image, "%s/credits/fan.png", dir);     // an absolute path; optional
snprintf(c.artist, sizeof c.artist, "Name");
snprintf(c.url[c.nurl++], CREDIT_URL, "https://example.org/post/1");
credit_push("css", "p0:fan", &c);     // false: refused (no owner, id or title, or the registry is full)
credit_remove("css", "p0:fan");
credit_clear("css");                  // all of one owner's cards, e.g. when the screen closes
```

**Static cards from data.** A theme's `theme.toml` declares cards (`credit_decl_parse` reads the same blocks from any TOML text).
Image paths are relative to the declaring folder and may not leave it:

```toml
[[credit]]                           # up to 12 a theme
title = "Theme pack"                 # required, 47 characters at most
image = "credits/pack.png"           # thumbnail and the modal's picture (PNG or JPEG, shown as a centred square)
artist = "Name"                      # each field below is optional; the modal shows the ones given
author = "Name"
url = "https://example.org/pack"     # or urls = ["...", "..."] (up to 3)
licence = "CC BY 4.0"
notes = "Recoloured."
lines = ["Free-form line.", "Another."]   # up to 5
for = "shirt_03.png"                 # optional: a keyed card (below); without it the card shows while the theme is current
```

**Keyed cards and the image hooks.** A `[[credit]]` with `for = "<file name>"` shows only while that image is on screen (a hovered
fighter's picture on the character select, or the match). The place that shows the image calls

```c
credit_image_show("css:p0", path_or_name);   // this image is showing in this slot: pushes its card (matched by file name),
                                             // or removes the slot's card if the theme's table has none for it
credit_image_hide("css:p0");                 // nothing of that slot is showing now
```

A slot shows one image at a time (`"css:p0"` for the first cursor, `"match"`). The thumbnail is the declaration's `image`, else the
shown image. The app keeps the current theme's table (`credits_theme_sync` in main.c: the room theme in a session, else the
settings'). `--shell-nav` has `credit:show:SLOT:FILE` and `credit:hide:SLOT` to drive the hooks in a capture.

**Pictures from the data as cards.** A card needn't be declared: the WEEB TRASH theme's pictures come from a list the player's own
import writes (`weebart.h`; one picture per fighter and costume, `weebart_find(game, fighter, costume)`), so the select screen
pushes `("weeb", <character tag>)` for each picture a player's box shows (`cssview_art_shown`, main.c `weeb_art_sync`; a
character in two boxes is one card). With the shell closed, `shellcredits.c` `art_cards_closed` draws them above the TV card
(§3.13 "The TV"), bottom left: thumbnail, character, series; a click opens the character's MyAnimeList page.

**The song as a card.** The song heard now is the card `("music", "now")`, flagged `now`: the music display is its face and a
click opens the modal. The app pushes it every frame from:
- the shell's own songs (`data/menu_music.txt`): an optional line per song, `info <file> | <title> | <artist> | <url> |
  <licence>`, fields empty when unknown (the picture: the song's `<name>.jpg` beside it, when there);
- a game track or library song in `songs.toml`: the optional `url = "https://..."` and `credit = "free line"` keys of
  `[song.<id>]` and `[track."<game>:<id>"]` (data/themes/README.md);
- the night victory screen's song while it plays, when it is a library song (`tools/music/import_victory_songs.py` writes their
  url and credit; main.c `night_jingle_card`, §3.10 "The default and its songs").

Tests: `frontend_credits` (registry, parse, hooks, URL policy) and `app_shellsong` (the info lines).

### 3.22 The specials table (directors' move data)

What each fighter's special moves are like, for the presentation's directors (the MLG final blow, the rhythm conductor, the pause
and hit cameras): hits and whether a multi-hit ends in a launcher, strength (damage, knockback, a launch score comparable across
games, WEAK / MEDIUM / STRONG / KILL per game), charge or the mechanic in its place (counter, reflector, command grab, stance), kind
and element, and timing (first active frame, active frames, length). Measured in our own sim by `tools/specials.py run`
(`tools/specials/smspecials.c`: one scripted headless run per special against a dummy; `build`, `show`, `check` against the wiki
tables, `summary`), written to the import cache (`<cache>/specials/<game>.json`, never the repo), hand corrections and strength
thresholds in `data/specials_corrections.toml`. The table is research output: no engine reader uses it yet, and nothing synced may
depend on it. The guide: research/ui/specials.md.

## 4. Decisions

The standing rules the frontend is built on. Code cites them by number.

1. **Rollback UI = synced menus.** The character select, stage select and results are synced phase code that rolls back
   with the match (§1.4). The ImGui inspector is a developer tool.
2. **Platforms: Windows and macOS** (Linux builds too). Winsock differences are handled in the socket layer
   (`netsock_udp.c`). There is no browser build.
3. **Game data:** each peer imports from their own already-extracted files. Peers agree on content through the
   content-hash handshake; no game data is ever sent between machines.
4. **Rooms are peer to peer.** A host's app runs the room (`hostrelay.c`, on its own thread) and joiners dial its
   address (`relay_client.c` over `relay_wire.c`, slosh's envelope, which is why those names keep "relay"). The project
   runs no server and the repo ships none.
5. **Input mapping** (e.g. the C-stick on SSB64 fighters) is a per-user setting in the **local, unsynced overlay**:
   remaps, graphics and settings never enter synced state (`settings.h`). Shield and grab are the player's game's own
   buttons. Defaults are shipped; there is no global default.
6. **Portrait style:** each game's own art, used as that game uses it. SSB64 gets its dynamic 3D model portrait
   reproduced (§3.6).

## 5. Later features

Features added after the plan in §3 was written, one section each. Where a feature is a developer tool, it is compiled
only with `SM_DEV_TOOLS` (§5.20 "Developer tools and the release build").

### 5.1 The loading watchdog and the effects pass on SDL_GPU

**Loading watchdog** (`main.c` `match_ready`, `models_loading_report`). A LOADING that lasts over 4 s logs
`loading: STILL WAITING after N s ...` every 5 s: the match's assets, each model request still waiting or failed, the shader
programs pending, the importer's queued / running / done counts, the model cache's state against its budget, the loading
barrier (kind, waiting, timer, the room's present and ready bits) and local or netplay. A stuck load names its cause in the log.
`importer_main_held` reports any importer domain lock the main thread still holds between frames
(`importer: BUG: the main thread still holds the domain lock(s)`). `tools/loadstress.sh` starts many headless matches on random
fighters and stages and keeps the log of any that never starts (`STUCK`) or dies (`CRASH`).

**Effects on SDL_GPU** (docs/sdl_gpu_port.md "Phase 3"): the effects pass on the GPU backend (`vfx_gpu.[ch]`, the same GLSL body
as `vfx_gl.c` via `vfx_glsl.h`, picked in `effects.c`): particles with alpha / add / subtract blends, the alpha test, per-op
depth test and write, the mask, and frame-buffer refraction (the match is drawn into an RGBA8 canvas so it can be copied).
`SM_VFX_DUMP=dir [SM_VFX_DUMP_EVERY=N SM_VFX_DUMP_MAX=N]` records draw lists and `vfxreplay` draws them on either backend.
Test `render_gfx_vfx`.

### 5.2 Turbo Mode

Project M's Turbo Mode as a Melee rule (`World.rules.turbo`, 0 in every normal match, trace and replay; developer builds
only: `--turbo`, `--turbo-always`, `--turbo-shield`). Bit 0: a move that has connected with a hit may be left for any action;
bit 1: a shield hit counts too. `melee_hit.c` marks the attacker's move as connected (`MeleeHit.turbo_conn`); in `act_pass` pass 3
`melee_turbo_cancel` (melee_states.c) runs Wait's gates (ground) or Fall's gates plus jumpaerial (air) at the first frame out of
hitlag, with the live pad, so any action starts through the normal motion change. Hitstun and knockback are untouched.

Bit 2 (`--turbo-always`, which the timing test sets): a move in progress (an attack, throw or special) is left at any frame,
hit or no hit, by a new input (a newly pressed button or trigger, or a stick newly leaving its deadzone), through the same gates
(`melee_turbo_cancel_always`). Never inside hitlag; presses accumulate and the first free frame takes them. Test `frontend_turbo`.

### 5.3 The timing test

A Melee practice mode (developer builds) for timing your own inputs and combos to a beat (`app/timingtest.[ch]`, tests
`app_timingtest`, `frontend_turbo`):

```
smashengine --timing-test --music SONG.(wav|ogg|mp3) [--bpm N] [--offset-ms N] [--speed S] [--audio-offset-ms N]
            [--tt-subdiv 1|2] [--tt-visual-lead N] [--fighter ID] [--fighter2 ID] [--stage N|NAME] [--turbo-shield]
```

A local Melee match (default Fox against a standing Marth on Final Destination, 99 stocks) at game speed S (0.1 to 1,
default 0.5). Other audio formats go through macOS `afconvert` when it exists. The stage's own music is off.

- **Music slaved to the sim clock.** Media time is `(World.tick - the attempt's first tick) / 60` s at any speed. Each tick
  `app_audio_tt_sync` places the song voice at that time and nudges its rate to absorb drift (at most 3 %; a seek past 50 ms),
  so the music runs at S times speed (the pitch drops; no time stretch) and never drifts from the game. The attempt starts when
  both fighters stand in Wait on the floor.
- **The beat grid.** `--bpm` and `--offset-ms`, or estimated from the audio (an onset envelope in two bands, autocorrelation over
  60-180 BPM with a tempo prior, shown as ESTIMATED; a fast tempo may come out an octave down: use `--tt-subdiv 2`). Slots are
  beats and half beats (`--tt-subdiv 1`: beats only).
- **Feedback.** Pulsing beat boxes; a status line (BPM, grid, speed, LIVE / RECORDING / PLAYBACK); the last inputs and hits with
  their offset from the nearest slot in ticks and ms; a summary (within +-3 and +-1 ticks, mean error, streak). An input is a new
  press of A B X Y Z L R, a trigger, or a stick crossing out of its deadzone; a hit is the victim's percent rising.
- **Controls.** D-pad down / down arrow restarts from the attempt's snapshot; D-pad up / up arrow plays the recorded inputs back
  from the snapshot at regular speed, then the mode goes on live from where the playback ends. A KO restarts the attempt.
- Dev: `$SM_TT_PAD="tick:BTNS[:sx[:sy]];..."`, `$SM_TT_LOG`, `$SM_TT_SHOT_PLAYBACK=N`, `$SM_TT_LIVE`, `$SM_TT_SHOT_PLAY`.

**The play mode** (the playback as a rhythm chart): in a playback the recorded inputs are the NOTES, and you press them again in
time with the recording and the song at regular speed; the sim keeps consuming the recorded frames, so your presses move nothing.
- *Chart* (`timingtest_chart`, edges by `timingtest_edges`): one note per action-input edge. Ten lanes, the rhythm mode's:
  **A B X Y L R Z STICK CSTICK DPAD**. The stick lanes are directional here; a near-diagonal press counts for both neighbouring
  directions.
- *Judge* (`TtJudge`, a pure state machine): each press goes to the nearest unmatched note of its lane. By the absolute offset
  in ticks: **EXCELLENT** <= 2 (33 ms), **GREAT** <= 4 (66 ms), **GOOD** <= 7 (116 ms), up to 12 (200 ms) a **MISS** that keeps
  its offset; a note unmatched 12 ticks past it is a MISS; a press that matches nothing is an **EXTRA** (counted, not scored).
  Score 1000 / 700 / 400 / 0 times `1 + min(combo, 40) / 20`; a MISS breaks the combo. Accuracy weights 1 / 0.75 / 0.5 / 0. Grade
  S >= 95 %, A >= 85, B >= 70, C >= 50, else D. Every threshold and weight is in the constants block at the top of timingtest.c
  (`TT_WIN_*`, `TT_MAX_WINDOW`, `TT_EXTRA_PENALTY`, `TT_COMBO_*`, `kTtPoints`, `kTtAccW`, `TT_GRADE_*`, `TT_LOOKAHEAD`).
- *UI*: a horizontal highway (`rhythm_highway.c`), one row per lane, notes scrolling 2.1 s ahead to a hit line; judgments with
  EARLY / LATE +-N F; COMBO, SCORE, ACC; a RESULT panel when the playback ends.
- *Visual lead* (`--tt-visual-lead N`, -60..60 ticks): the sim runs N ticks ahead of the notes and music, for charts whose notes
  sit later than the inputs that made them. The sim is untouched.

### 5.4 The rhythm mode

The rhythm chart and its play rules (`app/rhythm_chart.[ch]`, `app/rhythm_take.[ch]`, test `app_rhythm`; plan in
research/ui/rhythm_mode.md). The Rhythm Game mode (§5.5) and the rhythm studio (§5.6) read and judge charts through this one
code; there is no separate `--rhythm` player.

**The chart file** (rhythm_chart.h has the reference). A TOML subset: one key a line, arrays may run over lines. Times can be
written in song ticks (60 a second), milliseconds (`"4000ms"`) or beats (`"8b"`). Formats:

- *Format 1*: a song, a `[match]` table (game, p1, p2, stage), a `[beats]` beat map (`bpm` + `offset_ms`, or tapped
  `ms = [...]`, linear between taps; `per_bar`, default 4), and `[[scene]]` tables. Scene tables and `[[whiff]]` tables still
  parse and are ignored by play.
  ```toml
  format = 1
  title = "Demo"
  music = "song.ogg"            # relative to the chart's folder; --music overrides it
  [match]
  game = "melee"
  p1 = "fox"
  p2 = "marth"
  stage = "fd"
  [beats]
  bpm = 120
  offset_ms = 0
  ```
- *Format 2* (what the studio writes for a chart of taps): `notes = ["2500.0ms X", "3000.0ms CSTICK", ...]` ("TIME LANE"), at
  absolute times, ten lanes **A B X Y L R Z STICK CSTICK DPAD**. The sticks and the D-pad have no direction: any motion is a hit.
  Reading format 1, `JUMP` is X and `SHIELD` is R.
- *Format 3*: a note may carry a HOLD after the lane (`"1300.0ms B 250.0ms"`, or a plain number of ticks; beats are refused).
  Written only when a note is a hold; a chart of taps stays format 2 byte for byte. A gapless stick hold is written with its
  length ending exactly on the next note of its lane. `RhNoteDef.hold_ms` (0: a tap).
- *Format 4*: CONTEST AREAS, `[[contest]]` tables with `start`, `end`, `finalize` (start < finalize <= end) and `blow` (after
  finalize), `ko = true|false`, in time order without overlap (`RhContest`, `RH_CONTESTS` 64). `rh_contest_check` warns when the
  blow comes sooner than `RH_CONTEST_GAP_MS` (1067 ms) after the finalize point. `rh_chart_contests_text` writes them.

Notes before 0:00 are refused ("is before the song").

**Hits** (`RhDetect`, one definition for judging and for recording takes). A button, a trigger (its click or the analog crossing
`trigger`) or a D-pad direction newly pressed is a hit. A STICK / CSTICK hit comes from **motion**, not position: a hit is the
stick travelling `travel` from its motion's start, outside the `neutral` circle, moving outward; one hit per motion. The start
follows the stick while it rests (moved less than `rest_radius` over `rest_ms`), and a turn back of `reverse` starts a new motion.
So a flick and its spring back is one hit, left-hold-right two, a slow drift or centre jitter none. Defaults (distances in full
stick throws): `travel` 0.45, `neutral` 0.35, `rest_ms` 50, `rest_radius` 0.08, `reverse` 0.25, `trigger` 80, `dpad_merge_ms` 60,
`hold_angle` 25, `hold_min` 0.5, `play_hold_angle` 40, `play_hold_min` 0.35, `hold_link_ms` 100. Read from
`<content folder>/rhythm/stick.toml` (the studio's "Stick feel" writes it), then `$SM_RH_STICK` (`"travel=0.5,neutral=0.3"`).

**Judging** (`RhPlay`) uses the play mode's windows (§5.3) on the chart's notes, each press matching a note of its own lane.
- *Hold notes*: the press is judged as a tap; then the RELEASE within the hold's end: EXCELLENT 3 ticks (50 ms), GREAT 6, GOOD 10.5
  (`RH_REL_EXCELLENT` / `_GREAT` / `_GOOD`, 1.5 times the press windows). Let go earlier than the end less the GOOD window: BROKEN
  (combo to 0, a 0 in the accuracy). Held past the end: completes as GOOD by itself (`RH_REL_AUTO`). A judged release adds one to
  the combo. A hold whose press missed is DROPPED. The highway draws a tail with an end bar, lit while held, dimmed when broken.
- *Stick holds*: a flick after which the stick stays out in that direction. Recording: the flick settles (until the stick rests,
  or `RH_STICK_SETTLE_MS` 100 ms), then the hold lasts while the stick stays within `hold_angle` and at least `hold_min` out. It
  ends at the next hit of that stick (gapless: the end is that hit's time) or where the stick left the tolerance. In play the head
  is judged as a tap and the hold is KEPT while the stick stays in the play tolerance; ending earlier than the end less the grace
  (`RH_STICK_GRACE` 12 ticks, at most half the hold) BREAKS it. A kept stick hold weighs as an EXCELLENT.
- *The D-pad padding* (`dpad_merge_ms`, default `RH_DPAD_PAD_MS` 60 ms): one thumb press can send several directions a few ms
  apart (a diagonal, a roll, a bounce). A new direction within the padding of the last D-pad hit is no new hit, in recording,
  in the chart (closer notes are merged: `rh_notes_merge_dpad`) and in judging (ignored, not an extra). 60 ms sits between the
  measured bounce cluster (15-57 ms) and the fastest deliberate repeats.
- *Lead-in*: every start and restart begins `lead_in_ms` (`<content folder>/rhythm/studio.toml`, default `RH_LEAD_MS` 3000) before
  song tick 0. The song's frame 0 is scheduled sample-accurately on the output (`app_audio_rhythm_song` with a negative start), so
  the clock runs through negative time into the song without a seam. Chart notes start at 0: the lead-in is time to get ready.
- *Latency*: `--audio-offset-ms`, else `latency_ms` in studio.toml (the studio's calibration, §5.6), is taken off every press.

### 5.5 The Rhythm Game mode

The theme "Rhythm Game" (night only) sets `game_mode = "rhythm"` (`ThemeDef.rhythm`; `app/rhgame.[ch]`, `rhgsel.c`,
`rhgame_ui.c`, `rhgpreview.[ch]`, `rhgmode.[ch]`, test `app_rhgame`). The character select is the normal one; the stage select
is replaced by a **song select**, and the match plays the chosen song while every human player is judged on the chart's notes.

- **Hook.** The stage select is synced phase code, so the mode doesn't edit it: `fsession_set_stage_hook` gives a local-only
  step/query pair, active only in a local Rhythm-theme room (not netplay, not a replay). Picking calls `fsession_stage_commit`,
  B `fsession_stage_back`, and the song's end `fsession_end_match` with the score order. No synced struct is involved.
- **Tracks.** `rhg_scan` lists `<content>/rhythm/*.toml` that parse, have notes and whose song exists, by title. None: "NO TRACKS
  YET". Stars 1-5 come from notes per second; the preview is the busiest 12 s of the chart.
- **The wheel** (`rhgsel.c`): a critically damped spring to a whole-track target. Mouse wheel, drag with a fling, stick / D-pad /
  arrows (with repeat), L/R/Z three tracks, A/Enter/click picks, B/Esc backs out. Landing on a track crossfades its preview in
  (decoded on a thread) over the hushed theme music.
- **Covers.** A track's picture (`rhg_track_art`): songs.toml's `art`, else an image beside the song with its name, else a video
  beside it (a frame a fifth of the way in), else the file's embedded cover (MP3 ID3v2 PIC / APIC, FLAC PICTURE; `app/covertag.[ch]`).
  Shown in the left panel and the selected card, decoded by the shared cover cache (`songart_image`) for the selected track and
  two either side.
- **The preview's stop.** `rhgm_watch` runs before every session tick and once a frame; whenever the select isn't the thing on
  screen (theme changed, session left, a popup or page over it, app paused) the preview fades out in 0.3 s and a decode in flight
  is abandoned. Preview and song voices are centred (pan 0.5, so stereo sources play in stereo).
- **Lane rule.** Every human plays the whole chart on the same ten lanes, each judged on their own. A CPU slot has no score.
- **Windows** are the play mode's (`TT_WIN_*`, §5.3), judged per 60 Hz step against the heard audio clock less `latency_ms`.
- **Display.** The song's name and a progress bar on top; under them the shared highway (`app/rhythm_highway.[ch]`) covering the
  screen on a see-through backing (`RhwLayout.overlay`, `highway_layout` in rhgame_ui.c), so the fighters stay in view. Each human
  is a view of the same notes (a hit ringed in the player's colour when two or more play). The mode's messages (GET READY, the
  contest's time and banner, CRITICAL BLOW) share one line above the highway. A score / combo / accuracy strip and judgment popups
  per player sit over their HUD panel. Text uses the UI faces (Orbitron, Michroma). The results show rank, grade, score,
  accuracy, max combo and counts.
- **Seam for the fighters** (`rhgmode.c` `rhgm_match_tick`, the `RHG SEAM` comment): the human pads are read for judging, then
  zeroed to START only. Nothing in judging reaches the sim.
- **The fight** (research/ui/rhythm_fight.md §14-15): in a Melee match of exactly two fighters on ports 1 and 2, the rhythm
  fight's conductor writes both pads after the seam (a human's START kept): a contact on each note, neutral play between them,
  each contest area's critical blow. A CPU slot is steered too (`FSession.cpu_external`, local only). Other matches keep a
  standing fighter for a human and the engine's CPU for a CPU slot; so does studio.toml `fight = false`.
- **Contest areas** (chart format 4; `rhg_area_score` / `rhg_area_decide`): an area's score per player is the points of its notes
  in [start, finalize]. At the finalize tick the winner is fixed: most points, then the tighter mean timing, else a DRAW and no
  blow. One human: accuracy against a par (studio.toml `contest_par`, default 85); at or above it the human's fighter lands the
  blow. HUD: "CONTEST n x.x s", per-player area points, a banner ("P1 WINS THE CONTEST", "PAR CLEARED", "DRAW: NO CRITICAL
  BLOW"), then "CRITICAL BLOW!". Tests `app_rhgame`, `app_chartfight`.
- **Sound.** The chart's song is the only music from the pick through the results: `app_audio_set_music_quiet` mutes the games'
  music stream and hushes the theme player (`themeplay_hush`). The stages' ambience stays. Fighters' sounds play at studio.toml
  `fighter_sfx_gain` (default 0.7, `app_audio_set_fighter_gain`). Test `tools_app_rhythm_audio`.
- **Netplay.** Not supported; the plan is to exchange judgments with their ticks, not pads (research/ui/rhythm_mode.md).
- **Dev switches.** `SM_RHG_SCRIPT="tick:op;..."` (m<N> move, w<F> wheel, p pick, b back, d<Y> drag, u release),
  `SM_RHG_BOT="ms:miss%,..."` (a bot per human slot), `SM_RHG_STEPCLOCK=1` (a step clock when the audio clock doesn't advance).

### 5.6 The rhythm studio

The chart authoring tool (developer builds; `--rhythm-studio`; `app/rhstudio.[ch]`, `app/rhstudio_edit.[ch]`,
`app/rhythm_beats.[ch]`, `app/rhythm_wave.[ch]`, `app/rhythm_sections.[ch]`; tests `app_rhythm_beats`, `app_rhythm_wave`,
`app_rhstudio_edit`, `app_rhythm_sections`). A full-window Dear ImGui studio, native so taps are timed on the clock the game
judges by.

- *Songs:* the content folder's `songs.toml` library and every theme's audio files, filterable, songs with charts first. A song's
  chart is `<content folder>/rhythm/<song key>.toml`, made on first save; the last song reopens (`rhythm/.studio_song`).
- *Two screens:* **Beats** (the beat map) and **Takes** (the notes).
- *The Beats screen* is for tapping the song's notes (no BPM or bars): a waveform, the song's onset envelope, a ruler, the taps
  and a playhead. Space plays / pauses; T or J taps at the key event's own timestamp on the heard clock less the latency. Paused,
  a click adds a tap. "Snap taps" moves a tap onto the strongest attack within 50 ms. Speeds 100 / 75 / 50 / 25 %, a click track.
  Each tap is coloured by its distance to the nearest attack (green within 8 ms, yellow 20, red beyond). Drag, delete, nudge
  (1 ms, shift 10), undo / redo. Ctrl+S rewrites only the chart's `[beats]` table (`rh_chart_beats_text`).
- *Waveform views and scrubbing* (`app/rhythm_wave.[ch]`; saved in studio.toml as `wave_view`, `wave_attacks`, `scrub`):
  **classic**; **bands** (LOW < 200 Hz, MID, HIGH > 2.5 kHz through a Linkwitz-Riley 4th-order split, each band's peak envelope
  scaled to its own loud level); **spectrogram** (a column every 2.5 ms, 128 log rows from 30 Hz to 16 kHz, two Hann windows
  crossfaded at 500 Hz, on up to four threads, in memory only). *Attacks* mark each band's onsets. *Scrubbing*: dragging the
  paused playhead snaps to a step that follows the zoom (1 ms up to 1 s, or a tick) and plays a 48 ms grain of the song there
  (`rh_grain`, `app_audio_rhythm_grain`); `,` and `.` step it.
- *The Takes screen*: record several spontaneous takes on a pad, then build the chart from them.
  - *Recording:* Record (R, or Start on a pad) plays from the playhead at the speed slider's speed (0.5-1.0x) and keeps every
    connected pad's hits (adapter ports, SDL pads, the pad router's ports; each with its own detector) as a TAKE, in song time:
    each hit is the heard clock at its instant less the latency times the speed (`rh_take_song_ms`), so a 0.8x take lines up
    at 1x. Saved at once as `<chart>.takes/<n>.toml` (`take`, `speed`, `latency_ms`, `date`, `timing`,
    `notes = ["2514.7 X 182.0", ...]`: song ms, lane, optional hold ms). `--rh-record SONG [--rh-speed 0.8]` opens armed.
  - *Latency calibration* ("Calibrate..."): a metronome played as the studio's song (`rh_calib_metronome`), tapped on any pad
    button or Space. Each tap's offset is from the heard clock reaching the click to the tap (`rh_calib_tap`): the output's
    latency past its queue, the pad's, and your anticipation, which is exactly what the latency field takes off every hit. The
    estimator (`rh_calib_result`) ignores the count-in and doubled taps, rejects outliers beyond max(3 x 1.4826 x MAD, 15 ms) and
    takes the median. Positive: the sound reaches you late. "Use N ms" saves `latency_ms`.
  - *Shifting takes* (`rhstudio_edit.h` `take_shift`): re-time takes recorded before the latency was right, to a latency L (each
    moves by -(L - its latency_ms) x its speed) or by N ms. A take's `latency_ms` is updated, so re-timing twice moves nothing.
    One undo step.
  - *Input timing* (input.h "Time-stamped samples", `RhClock`). A hit's instant is its input event's own time, not the frame that
    read it: SDL pad events (a sampler thread updates joysticks every millisecond while the studio is open), adapter reports (the
    same thread), router datagrams (the kernel's receive stamp, `netsock_recv_at`). Song time comes from `RhClock`: the heard
    position read with SDL's time each frame, a least-squares line through the last second of readings, restarted on a seek. A
    source with no times falls back to a frame poll (~17 ms); the bar shows which, and a take records it (`timing = "events" |
    "adapter" | "router" | "frame" | "mixed"`). SDL drops pad input while the app has no focus unless background joystick
    events are allowed.
  - *Holds:* every press-lane hit keeps how long it was held (`rh_take_feed_at`; the D-pad is held while any direction is). A hit
    held at least the hold threshold (`hold_min_ms`, default `RH_HOLD_MIN_MS` 250 ms, saved in studio.toml) becomes a hold note in
    the chart; shorter, a tap. 250 ms sits in the trough between tap durations (median ~113 ms) and deliberate holds (300-450 ms).
    H toggles hold / tap; a hold's end drags. Stick holds follow §5.4; a linked stick hold (`rh_take_linked`) ends exactly on the
    next note (`rh_notes_link`).
  - *Lead-in and negative time:* song time runs from -LEAD (`lead_in_ms`, the toolbar's field, default 3000) to the end. Play,
    Record and Preview from the song's start begin at -LEAD (`rh_lead_start`, `rh_lead_frames`); takes keep negative hits; chart
    notes stay at 0 or later (picked notes before 0:00 are left out, and the bar says so).
  - *The rows:* **CHART**, **PROPOSAL** (Combine's, amber), the take being recorded, then the takes (a scrolling area). A take can
    be collapsed into a strip (saved in `<chart>.takes/state.toml`: `format = 1`, `collapsed = [...]`, `collapsed_open`).
  - *Picking and editing:* click, shift / cmd, box select, or a take's label; Enter ("Add to chart") copies the selection into the
    chart (no doubles within 1 ms). Drag, nudge, G snaps to the grid (1/1 .. 1/8 of the beat map's beats), Delete, double-click
    adds. Copy / cut / paste with a ghost under the mouse, "Paste at..." by beats or ms, ctrl+D duplicates onto the next beat.
    Undo / redo cover all of it; ctrl+S saves (format 2, 3 with holds, 4 with contests).
  - *Combine* (`rh_combine`): the notes that N of the ticked takes agree on within +-W ms, at their mean (snapped to the grid when
    set). Each proposed note's hold is decided from its votes (`rh_hold_decide`: a hold when more than half held it, its length
    the median). The result is a PROPOSAL; "Accept" or "Discard".
  - *Contest areas:* the **CONTESTS** row; drag to add an area, drag its edges, F (finalize) and B (blow) markers; right-click
    toggles KO; warnings in amber, errors (which Save refuses) in red.
  - *Section notes* (`app/rhythm_sections.[ch]`): the charter's text notes on spans of the song, on the NOTES row; saved to
    `<chart>.takes/notes.toml` (`format = 1`, `[[section]]` with `start`, `end` in song seconds and `text`), never in the chart.
  - *Stick feel:* the detector's tunables as live sliders; "Save" writes `rhythm/stick.toml`.
  - *Preview:* plays the chart's notes as a rhythm level (the judge, not a match): the highway over a stage picture, every pad
    judged by `RhPlay`, live counts. Space / Start pauses with the REPORT (`rh_play_report`: grade, accuracy, counts, mean
    offset, per lane). Notes are judged on whole song ticks.
  - *The fight:* the "fight" checkbox runs the rhythm fight behind the preview: a Melee match of two chosen fighters on Final
    Destination (`RhStudioMatch`), its conductor taking the run's notes as targets, the match stepped to the song's render
    position so each contact and its hit sound land on its note. The merge gap (`RF_MERGE_GAP`, default 15 ticks) groups close
    notes on one contact. The hit sound mode (`fight_hit_sound`: blob, gate, all, burst) is saved in studio.toml.
- Dev: `$SM_RHS_SCREEN=takes`, `$SM_RHS_SONG`, `$SM_RHS_TAPS`, `$SM_RHS_SAVE`, `$SM_RHS_PLAY=S`, `$SM_RHS_AT=S`,
  `$SM_RHS_REC_SCRIPT`, `$SM_RHS_REC_LIVE`, `$SM_RHS_COMBINE=N,W,DIV`, `$SM_RHS_ACCEPT`, `$SM_RHS_LV`, `$SM_RHS_LV_SCRIPT`,
  `$SM_RHS_LV_LIVE`, `$SM_RHS_FIGHT`, `$SM_RHS_CAL`, `$SM_RHS_SHIFT`, `$SM_RHS_AREA`, `$SM_RHS_WAVE`, `$SM_RHS_SCRUB`,
  `$SM_RHS_LOG_CLOCK`; input timing: `$SM_VPAD="MS:KEYS[:SX];..."` (a scripted SDL virtual pad), `$SM_INPUT_FRAME` (force the
  frame poll), `$SM_FRAME_HZ=60`. `app_prclient_stamps` checks the router path's timestamps.

### 5.7 The select screen's backdrops and the roster's look

Local presentation; nothing here is synced.
- **Box props cut** (`cssview.c box_cuts_props`): the motion's objects are cut to the player's box only for the fighters in
  `kBoxedProps` (Steve, Sephiroth); `SM_CSS_BOX_ALL=1` cuts all.
- **The grid mask** (`app/backdrop_mask.[ch]`): the 3D backdrops' objects (the SSB64 roster wall's fighters, the trophy galleries'
  trophies) are pulled into the background where the select screen's cells are. `build_cells` hands the filled cells to
  `bgmask_begin/cell/end`, which rasterise them (grown by `pad`, blurred by `soft`) into a mask; `bgmask_apply` lays a grey of the
  background's luminance (`contrast`) and the background's colour (`tint`) with the mask as alpha, depth-gated
  (`mesh_set_image_over_depth`) so only the objects are dimmed. Tunables in `BgMaskStyle` tables; `$SM_BGMASK_PAD / SOFT /
  CONTRAST / TINT / OFF / DEBUG / FORCE`. It fades in and out over 0.3 s with the grid. The DMCA vortex's 2D pictures use
  `bgmask_quads_*` instead.
- **Final Destination behind the trophies** (`app/backdrop_stagebg.[ch]`, `models_draw_stage_bg`): the Melee and Brawl galleries'
  background is that game's Final Destination, on a per-game speed (Brawl 0.1; `$SM_STAGEBG_SPEED`, `$SM_STAGEBG_TIME`).
- **Brawl Night themes:** `background = "brawl_css@<preset>"` picks a preset whose `bd_*` parameters re-colour Brawl's backdrop
  per material (`look_material`: the field to `bd_base`, shape colours mapped through `bd_ink` and `bd_gain`), a true dark mode
  that keeps the shading. Eight `brawl_dark_*` presets; the `bb_*` keys (glow, per-part tint / mul / gain / alpha, outline, speed,
  zoom, pan) tune it (`BackdropBrawl`).
- **Ultimate's select backdrop** (`app/backdrop_ult_css.c`, theme background `ultimate_css`): the game's select_bg layout through
  the layout player, from the user's own files. `uc_band` toggles the game's mode bar and band.
- **Cell windows** (`cell_window = "<background>"` in theme.toml): a second backdrop shown through the character select's cells,
  captured once a frame and drawn into each cell's polygon with screen-space UVs, so it reads as one picture behind the grid
  (Ultimate: the red triangles behind, the mist in the cells; Smash 4: the flame). SDL_GPU only. `--css-window` for captures.
- **The cells' backing** (look `[tile] backing`, `backing_size`, `backing_color`; `draw_backing`): a solid border behind each filled
  cell.
- **The roster region** (look `[roster]`, `draw_roster`): a tint over every grid hex in a rectangle round the roster (`margin`,
  `pad`), coloured per game column (`mode = "games"`) or one colour (`"theme"`), hex or rect `shape`, `soft`, `line`. `blend_mode`
  (normal, hue, color, luminosity, saturation, multiply, screen, overlay, soft_light, hard_light, add, difference; the W3C
  compositing formulas, through `dr_blend_begin` / `dg_blend`, SDL_GPU only), `layer` (over / under the windows), `window`
  (the masked background's extent: cells, region, off). Editable in the CSS panel (F3).
- **The game themes' accent** (look `[colors] accent_game`, `css_game_accent`): the select screen's accent (ready bar, TV tint,
  Random button) becomes that game's colour.

### 5.8 SSB64's match camera

On an SSB64 stage the camera is the game's own (`ssb64cam.h`, after gmCameraDefaultFuncCamera): a box over the fighters held in
the stage's camera bounds, scaled for one to four fighters, seen through 38 degrees at a distance between 2500 and 30000. Checked
against the emulator's camera in the entrance traces (distance within 13 units). The frontend's damping approaches the box at its
own rate; a 16:9 window shows more at the sides. The stage renders' bake (`tools/stagebake`) uses the same camera.

### 5.9 Fighter shadows, each game's own

Each game's own shadow kind, picked by the stage's game, cast by every fighter of any game; presentation only.
- SSB64 (`models.c ssb64_shadows_draw`): the game's textured quad on the floor line below, bent along it (claim
  `ssb64.shadow.quad`).
- Melee: lbShadow silhouettes projected onto the materials map_head lists (`melee.shadow.lbshadow`).
- Brawl: the stage's shadow camera through its shadow materials (`brawl.shadow.texture`).
- Smash 4: a variance shadow map from the key light onto the flag-0x40 materials (`sm4sh.shadow.receivers`).
- Ultimate: the sun's variance map.
- The last four share one 1024 float target (`shadow_pass`). `$SM_SHADOWS=0` turns all off, `=ssb64,melee,...` keeps those;
  `$SM_FIGHTERS_ONLY` hides them.

### 5.10 Stage cycle: the stage changes mid-match through the hex wipe

A cinematic effect for trailers (developer builds): the stage changes from one game's to the next during a match while the
fighters stay. The sim side (the swap, its rules, determinism) is research/crossgame.md §23; app side `app/stagecycle.[ch]`.

- **Run it.** `smashengine --headless --window 960x540 --players melee:fox,melee:marth --cpus 1,2
  --stage-cycle ssb64:dreamland,melee:battlefield,brawl:battlefield --stage-cycle-every 4 --ticks 1750 --screenshot end.png
  --frames-out trailer.mp4 --frames-from 560 --frames-to 1720`. Entries are `GAME:STAGE`; `--stage-cycle-every N` (seconds),
  `Nb` (beats at `--bpm`) or `Nt` (ticks), default 8 s; `--stage-cycle-defer` the most a swap waits for a safe moment (default
  3 s). Works live and over `--replay` (a quick session's recording keeps the `cycle*` keys). Two to eight stages; not with
  `--split` or `--video`.
- **Frames.** `--frames-out PATH` draws every World tick from `--frames-from` to `--frames-to`: `.mp4` / `.mov` piped to ffmpeg
  (`$SM_FFMPEG`; `$SM_FRAMES_ENC` replaces the encoder's arguments), anything else `PATH_<tick>.png`.
- **Loading.** Every stage of the cycle is in the match's assets (MatchKey's `cycle_game` / `cycle_stage`) and requested at the
  loading barrier, so a swap loads nothing. `MatchDesc.stage` follows the stage in place (`cycle_desc_sync`), so draw, effects,
  HUD and music read the new one. Effects in flight are dropped at the swap (the adapters rebuild).
- **Order.** The sim swaps at the end of the due tick; the first frame showing it starts the wipe (`SC_WIPE_TICKS` 36;
  `$SM_CYCLE_WIPE`). The old stage is drawn from a copy of the World one tick before, so the fighters are always on the stage
  they collide with. The swap waits for a safe moment so nobody is seen dropping through the old floor.
- **The wipe (GPU backend).** The old stage alone into a screen capture, the frame as usual, then the capture drawn back outside
  the holes (`stagecycle_composite`) and the fighters again over it (`models_draw_fighters_over`). The holes are the stage
  select -> match stencil's tilted hexagons (`css/cssview.c reveal_holes`). The GL backend cuts.
- **Camera.** For `SC_BLEND_TICKS` (60; `$SM_CYCLE_BLEND`) the camera eases from the pre-swap framing to the new game's camera.
- **Known gaps.** The old stage's foreground layers and bloom aren't drawn during the wipe; effects alive across a swap end.
  Determinism across swaps is tested by `frontend_stagecycle`.

### 5.11 The prop studio

One correction loop for the room-theme props drawn on each fighter's own model: the sunglasses (MLG, DOWNWARD SPIRAL:
`[[props]] kind = "sunglasses"`, data/anchors/README.md), the WEEB TRASH decal tee (`kind = "shirt"`, `mode = "decal"`,
data/suits/README.md "Decal boxes") and the DOWNWARD SPIRAL suit (`kind = "suit"`). It is the skin studio's **props** tab
(`app/skinprop.inc`; developer builds), because it reuses the skin studio's loading, camera, poses, eyeline detection and suit bake:

```
smashengine --prop-studio [--prop-theme glasses|shirt|suit] [--prop-art DIR] [--studio-game GAME] [--studio-fighter NAME]
            [--eyeline-dir DIR] [--suit-dir DIR] [--suit-set NAME] [--cache-dir DIR]
```

- **The list:** a tab per game, every fighter's costumes as thumbnails (`<cache>/propstudio/thumbs/`), each marked green
  (corrected), red (missing: a match won't draw it), grey (no decal / `body = "none"`) or flagged. J / K next / previous costume
  (shift: fighter), N the next flagged, X flags "looks wrong" (`<cache>/propstudio/flags.txt`).
- **The view** is the match's own draw: the props are built by suitdraw (`suitdraw_build_own`) and edits go into that build
  (`suitdraw_glasses_set`, `suitdraw_edit_box`, `suitdraw_decal_refit`, `suitdraw_edit_suit`), so what shows is what a match
  shows. Orbit, pan, zoom; 1 2 3 front / side / back; T the bind pose, W the wait, or any motion with a frame slider.
  `--studio-motion rest` shows the bind pose in the skin studio.
- **The glasses:** the anchor's how, slot and drift; tweaks (offsets in eye spans, pitch / yaw / roll, width) as knobs and a ring
  to drag. **reslot** moves the anchor to another detected slot keeping the glasses in place (`eye_reslot`); copy from costume 0,
  copy to all costumes, reset to auto. **style**: shades or round (`suitdraw_set_glasses_style`), both on the same anchor.
  Saved into `data/anchors/<game>.toml`; untouched blocks are written back byte for byte.
- **The shirt:** the side, no decal, the front / back boxes (drawn and dragged at the T pose), the skeleton joints the projection
  weighs (ticks written as `cut` / `keep`), the picture's face box and its fit (`suit_decal_fit`). Saved into
  `data/suits/decal_boxes.toml` through `app/decalbox.c` (only the block's own lines change) and the face into `faces_fix.toml`.
- **The suit:** the set (global: its colour and slot pictures from `data/suits/details/`, saved into `sets.toml`), the global
  `[tuning]` knobs (data/suits/README.md "Tuning"), and per fighter or costume (`[name.cNN]`, inheriting): body kind, each joint's
  region (shirt, pants, none, the parent's), hide and bare ticks per draw, the cuts, skirt, offset and smoothing, and the details'
  frames (`shirt_front`, `shirt_back`, `pants_front`, `cuff`, `belt`, `skirt_hem`). Saved by `app/suitedit.c` into
  `data/suits/<game>.toml`, only the changed lines; then the regions bake is remade.
- **Facing.** The details' frames face the chest's front, not the head's, in Brawl and Smash 4 (`suit.c suit_body_facing`,
  `SuitShellIn.fwd_body`; their waits turn the head away from the chest); `SUIT_FACE_FACING=1` draws the old way. Smash 4's glasses
  detection takes front and up from the head's slot (`eye_bind_front`), so its anchors are square at the bind pose; `EYE_FACING=1`
  and `SUIT_DEBUG=1` log facings.
- **Save, A/B, undo:** ctrl+S saves the fighter and remakes what a match needs (the regions bake
  `<cache>/suits/<game>/<fighter>.s<slot>.bin`, the thumbnail). B shows the saved values; undo / redo per costume.
- **Headless:** `$SM_PROP_EDIT` (`;`-separated edits: glasses `off=`, `rot=`, `scale=`, `reslot=`, `style=`, `bind`, `from0`,
  `toall`, `reset`; shirt `front=`, `back=`, `side=`, `skip=`, `cut=`, `keep=`, `face=`, `noface`; suit `region=`, `hide=`,
  `bare=`, `body=`, `cut_above=`, `offset=`, `SLOT=x,y,s`, `set=`, `setcolor=`, `tune=KEY:VALUE`; `save`, `flag`, `ab`),
  `$SM_PROP_VIEW`, `$SM_PROP_POSE`, `$SM_PROP_YAW`, `$SM_PROP_THEME`, `$SM_PROP_LIST=1`, `$SM_PROP_GLASSES_STYLE`.
- **Tests:** `app_propfiles` (the anchors, decal boxes, suit and sets files round-trip byte for byte; an edit touches only its
  lines) and `tools_app_propstudio` (edits on scratch copies with SSB64's Mario; skips without its data).

Presentation tooling only. The themes' pictures and media stay outside the repo.

### 5.12 The Subspace Army: camera, stage, victory screen

- **Enemies in the camera** (`matchcam.c enemy_subjects`): each living, non-boss Subspace enemy inside the blast zone near a
  player (70 units across, 60 up or down) joins the camera's subjects until it is 25 further out; at most four, nearest first.
  Its box is its hurt parts' (`brawl_enemy_extent`). A boss keeps its own subject. Test `frontend_enemy` (`camera` row).
- **Brawl's Final Destination only.** The Subspace Army theme (`THEME_MODE_PVE`) takes its set stage (`brawl:final`) for any
  roster (`party_weird_stage`) and skips the stage select. The Tabuu fight starts on his own arena (`sevent.c`).
- **Enemies on the night victory screens.** The match log (`nightrec.c`) also logs enemies' landed hits and KOs
  (`nightrec_hits_all`; an enemy is `NR_ENEMY` 0x40 + its entity index). The wire close-up and the scene picker read them; an
  enemy is drawn in the wire passes like a fighter (`models_set_enemy_filter`, framed by `nightrec_enemy_box`).

### 5.13 Smash 4's launch and KO sounds; the sounds on every stage

- **The KO** (`sm4sh_damage.c` `dead_blast_sound`): a blast plays snd_se_common_stage_fall (Mega Man his own) and the fighter's
  scream when fighter param 0x4C's draw says so (claim `sm4sh.dead.ko-voice`; the draw uses the cosmetic stream, divergence
  `sm4sh.dead.ko-voice-rng`).
- **The launch** (`sm4sh_damage_fly_se`): a tumble plays snd_se_common_futtobi_s / m / l by knockback once it has flown 15 units
  (claim `sm4sh.audio.fly-se`). The crowd's cheer is not played (divergence `sm4sh.audio.crowd`).
- **The check** (`sndaudit --hosts`, ctest `xgame_sounds`, label `xgame_audio`): each game's Mario plays a jab, tilts, a smash, a
  projectile, launches and a KO on every game's default stage; each move's sounds must be the ones it makes on its own stage.
  `--fighter ID`, `--games LIST`, `--wav DIR`, `-v`.

**The Miis' heads in the portraits.** Smash 4's and Ultimate's Mii fighters wear the game's guest heads cut from Smash 4's Mii
trophies (claims `sm4sh.mii.trophy-head`, `ult.mii.lent-head`). `bakeport.c` folds a Mii-head version into the Miis' bake keys
only. Ultimate's Miis' HUD and stock icons use the `_00` picture (claim `ult.mii.art-00`).

### 5.14 The WEEB TRASH dance

WEEB TRASH's own night victory screen (`app/weeb_victor.[ch]`), in place of the night variations: the winner dances in front of a
green 4:3 wall, standing right, with a hard drop shadow on the wall to the left.

- **Chosen by** theme.toml keys (theme.h): `victory_screen = "dance"`, `victory_song = "song:<id>"`, `victory_bpm` (40..240),
  `victory_beat` (the first beat, seconds). On a night room on such a theme main.c sets `results_night_dance`; a night results
  screen with a winner emits a `UI_MODEL_NIGHT_PICTURE` command (arg[1] `RESULTS_WEEB_DANCE_MAGIC`) that `night_draw` hands to
  `weebv_draw`. The draw is a function of the synced results tick and winner; nothing synced changes.
- **The scene.** The fighter is drawn by the victor machinery (`models_victor_draw`, with the theme's props) into a 960x720 target
  from a front-on 14-degree camera. One shader draws the wall (a soft striped green), the shadow (the target's coverage sampled
  offset and thresholded) and the fighter.
- **The taunt.** The first of `appeal_hi`, `appeal_hi_r`, `appeal`, `appeal_r`; the opening `WV_PART` (0.4) of it, 10..36 frames,
  with exceptions in `kOverride`, played as a ping-pong. The framing is measured from the pose at nine frames
  (`models_victor_extent`). No effects, no pose sounds.
- **The beat.** A forward pass lasts one or two beats (whichever is nearer the motion's own rate) and starts on each beat of the
  song's clock: `weebv_frame_at(t) = N * tri((t - 1 - beat0) / pass)`. The BPM and first beat come from the engine's beat
  tracker (`rh_tempo_period`, `rh_track_beats`) run on the song.
- **The song** (app/audio.c `night_voice`): the theme's `victory_song`, levelled as the jingles are, looped on the music bus from
  results tick 1.
- **Dev.** `$SM_WEEBV_DBG=1` (2: every tick).

### 5.15 Trailer shots

The trailer's footage (developer builds): CPU matches and scripted events cut into clips under dynamic cameras. The sim is the
match's as any `--players` match runs it; a scripted shot's `place` / `percent` are the playtest's debug edits.

```
tools/trailer/trailer.py tools/trailer/shots/shot1.toml [...] [--out DIR] [--only BATCH] [--limit N] [--dry] [--probe N]
                         [--keep] [--shot-dir DIR] [--audio-only [--no-music]] [-v]
```

writes `DIR/<shot>/` (default `$SM_CACHE_DIR/TRAILER/`): per clip `NAME.mp4` (1920x1080, 60 fps; `[render] enc = "h264" |
"prores" | "h265"`, `crf`), `NAME.wav` (48 kHz 24-bit), `NAME_sheet.jpg`, then `index.html` and `clips.json`. Every run is the
app headless with dummy audio and a scratch settings file; nothing opens a window or plays aloud. The runs set `SDL_ASSERT=abort`.

- **How a clip is made.** A logging pass (`--trailer-log`, small window) records every World tick's bodies; the driver finds hits
  and KOs, picks the clip's ticks, writes a camera key per tick (`--trailer` file) and renders the same match again
  (`--frames-out`, `--audio-wav`), checking the render's log against the first pass's.
- **Cameras** (`camera_path`): `orbit`, `low`, `dolly`, `track`, `hero`, `high`; each tracks the bodies' smoothed centre, frames
  them at 16:9, never goes under the floor, and punches in with a shake at the biggest hit. The spec's `seed` picks sides and ranges.
- **CPU batches** (`kind = "cpu"`): `matchups` x `seeds`, `search` ticks, `cpu_level`, `stage`; the best `clips` windows of
  `length = [min, max]` around KOs and big hits; `cameras`, `cameras_n`. A fighter is `GAME:ID[:COSTUME]`.
- **Scripted batches** (`kind = "script"`): `players`, `cpus`, and `[[batch.variants]]` with `pads` (`TICK PORT BUTTONS SX SY
  [CX CY]`), `edits` (`place`, `percent`, `shade PORT FROM TO [FADE]`), `hit = { attacker, victim, after, min_dmg }` or
  `hit = { slowed = PORT, ... }`, `window`, `solo`, `focus`, `about`.
- **Stage transitions** (`transition = { to = "GAME:STAGE", styles = [...], at, dissolve, slowmo }`): a two-stage cycle (§5.10
  "Stage cycle") swapping at the hit's tick. Styles: `cut`, `hex`, `dissolve`, `cut_slow` / `hex_slow`, and any style +
  `_grade` (a violet, desaturated grade over the slowed ticks). A swap between stages whose floors differ moves every body; the
  camera keys move with them (`outro.mid` centres the wide view).
- **More keys:** `steal = { ticks, also, keep }` (the look-at handed from the victim to the attacker at the hit); `opener = {
  attacker, victim, after, min_dmg, lead, keep }` (a third fighter launched first); `outro = { ports, at, ease, mid }` (an ease out
  to a wide match view); `end = { hits = [...], post, required }`; `park = [...]` (hold a fighter at a point until it enters);
  `reveal = { port, fade }` (a silhouette until the main event); `splice = { at, pads }` (frames from `at` come from a second
  run); `params`, `params_at`, `params_note` (tuned parameters committed through the param lab's path).
- **The app's side** (`app/trailer.[ch]`): `--trailer FILE` with `cam T EX EY EZ AX AY AZ FOVY` keys, `place` / `percent` edits
  (refused in a recording, a replay or netplay), `shade` (a dark silhouette: `models.c trailer_shade_view`), `hide PORT FROM TO`,
  `hide table` (Steve's crafting table, `models_set_hide_table`), `param T NAME VALUE` (a parameter committed before tick T, in
  `--screenshot` runs only). `$SM_FRAMES_SLOW=FROM:TO:K` keeps ticks as K interpolated frames each. The app takes 4 players.
- **Audio without the music:** `--audio-only --no-music` re-runs a shot for `CLIP_nomusic.wav` (`$SM_AUDIO_SOLO=nomusic`: the
  games' music streams muted, the stage ambience kept); without `--no-music` it writes `CLIP_audio.wav` to check a build
  reproduces a shot. A mix with streamed music isn't run-to-run identical; with the music muted it is.
- **Timing a script:** `--probe N` runs the logging pass only and prints the events and every Nth tick of each body.
- **The shots** live in tools/trailer/shots/ (1-8: Melee 1v1s, cross-game launches with a stage swap, top tiers by game, Witch
  Time on Meta Crystal).
- **Known gaps:** a freeze-frame on the hit and audio under slow motion are left to the editor.

### 5.16 A weird theme's sound pitch

`[stage_mod] sfx_pitch` (theme.toml, 0.5..2; data/themes/README.md "Weird themes") plays every game sound at that playback rate in
a match on the theme's set stage (main.c `game_pitch_sync`). WEEB TRASH sets 0.8.
- **Pitched:** the mixer voices that are a game's (an adapter's, or labelled by one): fighters, hits, items, projectiles, the
  stage's sounds. **Not:** the narrator (`AU_LABEL_NARRATOR`), menu sounds (`AU_LABEL_UI`), the frontend's own voices, and all
  music (the mixer's music stream and the theme player).
- **How:** `AuVoice.rate` (au_mix.h), a multiplier on the adapter's own `step`, so the games' own pitch bends still apply. A plain
  rate change (no duration-keeping shift). Local presentation.
- **Dev:** `$SM_SFX_PITCH` (1: off), `$SM_AUDIO_SOLO=music|sounds`, `$SM_AUDIO_VOICELOG`. Test `tools_app_sfx_pitch`.

### 5.17 Sound through loads

The device queue (~50 ms, topped up once a frame by the main thread) doesn't run dry while the main thread loads. The stream has a
get callback (app/audio.c `dev_pull`): it counts underruns, and when the main thread is in an **away section** (app/audioown.h) and
the queue would run short, it mixes the next piece itself under the audio's lock (try only; the device thread never waits). Away
sections: the frame's draw (uploads, program builds, swap), LOADING's status and asset checks, adapter builds and importer-lock
waits. Every entry to live audio state calls `AU_OWN()` (engine/audio/au_own.h) first, taking the audio back for the rest of the
section, so audio state is still touched by one thread at a time. Offline renders never hand the audio away; the rhythm modes keep
the push model.
- **Logs:** an exit summary (`audio: device: N pulls, N underruns ...`), `audio: the device ran short ...`; `$SM_AUDIO_DEVLOG=1`,
  `$SM_AUDIO_OWNLOG=1`.
- **Dev:** `$SM_AUDIO_RESCUE=0` (main thread only), `--hitch MS:EVERY_S` with `$SM_HITCH_LOAD=1`. Test `tools_app_audio_load`.
  Measurements: research/perf/audio.md.
- **Not covered:** a stall while the main thread holds the audio (the sim's tick, first-time sound extraction), and the OS event
  pump during a window drag.

### 5.18 The game library's formats and versions

What the library accepts for each game, and the versions the engine supports: research/import/formats.md.
- **Detection** (`libdetect.c`, tests `frontend_library`): a US SSB64 ROM whose header CRCs aren't 1.0's is reported as modified
  (overridable; claim `ssb64.rom.us-crc`); a Melee 1.02 disc with a different main.dol likewise (`melee.disc.dol-crc`); extracted
  Melee folders, WBFS of any sector size, and Smash 4 folder layouts (title folders under any name, `usr/title`, an mlc01 tree,
  an update or DLC without its base, which is named as such) are recognised. Encrypted packages are refused. Smash 4 version
  names only where checked (v16 1.0.0, v304 1.1.7; `sm4sh.version.titles`); the Ultimate hint names the supported 13.0.x
  versions (`ult.version.list`).
- **Hints say what the engine reads, never how data is obtained** (`brawl_disc.c`, `sm4sh_disc.c` and the detectors).
- **Smash 4 versions:** `sm4sh_open` refuses an effective version other than v16 and v304 (the kind tables, fighter_param.bin
  fields and MSC script numbers are those two's).
- **Ultimate's status interpreter** takes its lua2cpp modules from the opened data.arc (`prebuilt:/nro/release/`, through the
  extraction cache; `ult_fs.c` handles `prebuilt:/` like `stream:/`) unless `ULT_NRO_DIR` names a folder (claim
  `ult.lua.nro-source`).

### 5.19 Import reports

When a game source fails to import, or imports only in part, the library writes a self-contained text report a developer can use
to add support for that copy, without asking the player for anything but the file.
- **When** (`library.c`): detection refuses a source; preparing or opening fails (`ultprep_run`, `gamedata_open_game`, Smash 4's
  version gate); content leaves the game out; an unverified copy was tried (an unknown Ultimate data.arc, or a source saved as `accept` in library.txt); fighters are missing;
  or a crash during an import (`importreport_install_crash_hook`). Not for a missing source. `$SM_IMPORT_REPORT=all` writes one
  for every import, `=off` none.
- **Where:** `<cache>/import_reports/<YYYY-MM-DD>_<game key or unknown>_<8 hex>.txt`; the same source failing the same way
  replaces its report; the newest 50 are kept. The games page shows IMPORT REPORT SAVED on the card and an IMPORT REPORTS
  button that opens the folder (`SHELL_ACT_IMPORT_REPORTS`, `reportsend_open_dir`). SEND REPORT's zip carries the newest three
  (`report_plan_imports`).
- **What** (`importreport.h`, format 1): build id, git revision, OS, CPU, GPU, `LIBDETECT_VERSION`; the source by name, kind,
  size, date and (for a folder) its layout; what detection read (ids, revisions, header fields and CRCs, title ids, archive
  header) with at most 0x60 raw header bytes a dump (never code or assets); every check with what it expected and found; the
  import's steps; this attempt's app log lines; what the player saw; and what the outcome means.
- **Privacy:** paths are scrubbed before writing (`<source>`, `<source folder>`, `<home>`, `<cache>`; any other absolute path
  keeps only its last part).
- **Recording** (`engine/core/sm_importreport.h`): a per-thread record opened around each detection and import;
  `importreport_note` / `_check` / `_bytes` / `_step` return at once when none is open, so the success path costs nothing.
- **Dev:** `smlibrary report PATH...` prints the report detection would write. Tests: `frontend_library` part 7. How to read one:
  research/import/formats.md "Reading an import report".

### 5.20 Developer tools and the release build

One CMake option, `SM_DEV_TOOLS`, separates the game a player gets from the tools it is built with. It defaults on in the local
builds (RelWithDebInfo, Debug) and off in a Release build, which is what tools/windows/build.sh and tools/linux/build.sh make
(`SM_WIN_DEV_TOOLS=ON` / `SM_LINUX_DEV_TOOLS=ON` put the tools back). It is a compile definition everywhere (`SM_DEV_TOOLS=1`),
so the sims, the frontend library and the app agree.

- **Not compiled without it** (`SM_DEV_APP_REGEX`): the rhythm studio, the skin and prop studio with its eyeline and suit tabs
  (and `suitedit`), the pose, victory ("bumper"), look, portrait and art studios, the silhouette lab, the asset browser, the
  trophy gallery, the trailer shots and the stage cycle. `app/devtools_off.c` stands in for their entry points ("the X is a
  developer tool, not in this build"). The studio backends (`studio_games.c`, `studio_ult.c`) are in every build, because the
  theme props (`suitdraw.c`) are built on them. Wire trace stays: the victory screen's wire close-up uses it.
- **Refused options** (main.c `dev_option_refused`, before anything opens): the studios' options (`--rhythm-studio`, `--rh-*`,
  `--skin-studio`, `--prop-*`, `--eyeline-*`, `--suit-*`, `--studio-*`, `--pose-studio`, `--look-studio`, `--portrait-studio`,
  `--silhouette-lab`, `--art-studio`, ...), the asset browser's and trophy gallery's, `--trailer*`, `--stage-cycle*`, the
  playtest router's glue (`--padrouter*`, `--tick-lock`, `--place-at`, `--rotate-*`, `--speed-at`), the timing test, the demo
  drivers (`--demo-*`, `--css-demo`, `--rhythm-fight`, `--boss*`, `--pve-enemy`), and features kept in the code but not shipped:
  lab mode (`--lab`), param packs (`--pack`), beat swap (`--beat`), turbo and items (`--turbo*`, `--items`), the video mask
  (`--video`) and hybrid fighters.
- **Refused environment switches** (`dev_env_refuse`): the demo drivers' and studios' variables (`SM_DEMO_*`, `SM_CSS_SWEEP*`,
  `SM_RHG_BOT`, `SM_RHG_SCRIPT`, `SM_TT_*`, `SM_RHS_*`, `SM_LOOK_*`, `SM_SILAB_*`, `SM_POSE_STUDIO_*`, `SM_VS_*`, ...) are named
  as ignored and removed from the environment before anything reads them.
- **The sims' switches** go through engine/core/sm_devenv.h (`sm_dev_env`, each read once): without the option it is a constant
  NULL, so a player's sim reads no environment and every switch takes its default branch. Data paths (ULT_ARC, ULTX,
  ULT_LABELS_DIR) are not switches.
- **Lab mode in the pause menu** (`pausemenu_has_lab`): a local match's menu has no LAB MODE row without the option. A room keeps
  the row in every build (the rows are synced state and builds may mix); there it reads N/A.
- **Stays in every build** (decision 1): the developer keys (F2 rewind, F3 inspector, F4 hitboxes, F5/F6 pause and step, F7
  camera) and the settings' DEBUG tab.
- **The package's data:** tools/package_exclude.py lists what the packages leave out of data/: unlisted themes (`unlisted = true`),
  CSS background presets no listed theme reaches, and developer files and test fixtures the app never loads.
- **Tests:** a build without the option disables the ctests that drive a developer tool ("Not Run (Disabled)", not failed).

### 5.21 The launch to the main menu

A warm launch reaches the main menu, drawn with its music, in well under a second; research/perf/launch.md has the numbers.
- **Theme file hashes** (theme.c `theme_load_offering`): each theme file's content hash (`Theme.fhash`, the netplay check) comes
  from `sm_cache_file_hash`, remembered by path and stat identity in the process and across runs (`sources/filehash`), so a
  launch reads a theme file again only if it changed.
- **The room's background made ahead** (`shell_prewarm`, called during init when the launch goes to the shell): a new seed's
  flames render on three threads (css/bg.c `flame_worker`) and the first render is cached (`ui/bgflames`). PLAY LOCAL's hold
  (`PLAY_HOLD_MS`) covers a cold cache.
- **The select screen's first frames** (bakedart.c `cache_take`): a cell picture past the frame's upload budget is kept for the
  next frame (`pre_keep`), not inflated again.
- **Measuring:** `$SM_LAUNCH_PROBE=menu|css` adds load-trace marks; `tools/dev/launchtime.py BIN` prints each phase's median.
  Test `tools_app_launch`.

### 5.22 The theme switch

**The rule.** When the room's theme changes (a player's theme popup, the rotation after the victory screen, a host's choice), every
value drawn or heard that comes from a theme is the new theme's, or the default where the new theme sets none, from the frame the
switch lands on. A room switched to a theme shows exactly what a room started on it shows. Presentation only: the room's theme
index is already synced.

**One path.** The theme player (app/themeplay.c `apply_theme`, through `bg_apply`) is the one place a theme's look reaches the
select screen: background (preset, game backdrop, flag, image, video), Random art, cell window, disco box, per-theme look and
style. Every one is set on every change, including to "none". A picture or clip background resets the preset under it to the
default (`vis_request`). The other readers take the room's theme live (`room_theme_def`, `themeplay_room_def`); a night-only
theme by day counts as none for everything (`session_theme_offered`). `themeplay_apply` runs after the frame's ticks and before
its draw, so the switch's first frame is already the new theme's.

The flame worker's results and the prepared backgrounds are keyed by the preset's own values, so a late result never shows under
the new theme. One limit: the select screen's layout content (`theme_content`) is the room's first theme's, because it is part of
the synced room content.

**Testing.** `--bot-room` (a live local room played by `--bots` lanes), `$SM_THEME_AT="PHASE:VISIT:TICKS:THEME;..."` (switch
there), `$SM_THEME_STATE="PHASE:VISIT:TICKS,..."` (log a `themestate` line: the theme player's state, `cssview_theme_state`, the
costume rules, props and credits), `$SM_THEME_STATE_SHOT`, `$SM_THEME_STATE_QUIT=1`. `tools/test_app_theme_switch.py` (ctest
`tools_app_theme_switch`) runs four switches against fresh rooms on the target theme and needs every value to match.

### 5.23 Preparing a game: the grid's bakes, the shaders, and the gate

After a game's import, this machine prepares it in the background (app/gameprep.h, app/shaderjob.h; numbers in
research/perf/shader_bg.md, the renderer's side in docs/sdl_gpu_port.md "The shader job"):

- **The portrait bakes.** portraitbake runs as a child process beside the app (it ships next to the executable), one at a time,
  at below-normal priority (`--nice`, `--jobs 1 --threads 2 --import-threads 1`, the app's `--cache-dir` and `--library`): every
  open game's grid first (`--fighters all --costumes 0`), then the other costumes (`--all`), then the program scan
  (`--progset`). A child is stopped while a match loads or runs; a bake already cached is skipped, so work resumes. Its log is
  `<cache>/prep/portraitbake_<game>.log`. A checker thread notices arrived bakes and the cell is composited again
  (`bakedart_forget`). Without portraitbake, or with `SM_GAMEPREP=0`, nothing runs and nothing is gated. `--headless` /
  `--screenshot` runs have no runner unless `SM_GAMEPREP=1`; `SM_GAMEPREP_GAMES=ssb64,brawl` limits it.
- **The shaders.** The shader job builds every game's program set ahead, the most likely needed first (the fighter under a
  player's cursor), paused in matches.
- **The GAMES screen.** Each ready game's card has two progress lines (`PREPARING GRID 40% 2 MIN`, `COSTUMES 120/350`,
  `PORTRAITS DONE`; `SHADERS 120/253 40 S`, `SHADERS DONE`). A game whose grid is still being made is named beside PLAY LOCAL and
  PLAY LAN (`PREPARING BRAWL 42%`).
- **The gate.** A game's grid is fully baked before a match can start with it here. A hovered cell of a game still preparing is
  dimmed with `PREPARING` and `<GAME> N%`; A does nothing and START is held. Other costumes and the shaders never hold anything up.
  A grid phase that ran to its end opens the gate even if bakes failed. With the official portrait style nothing is gated.
- **Netplay.** Each machine gates only its own players' pads, before they reach the session (`gameprep_filter`). Nothing changes
  on the wire or in the sim.

### 5.24 The shipped bundles

`tools/ship/ship.sh [mac|windows|linux|all]` makes the bundles players get (tools/ship/README.md has what goes in;
`tools/ship/leave_out.txt` is the one list of left-out charts and paths; `ship.py` does the work, including the macOS app's
dylibs). What the app does differently in a package (`sm_packaged`: its data/ found next to the program, or in a macOS app's
`Contents/Resources`):
- **The content folder** is the package's own `content/` beside `data/` when neither the `themes_dir` setting nor
  `$SM_THEMES_DIR` names one (`theme_user_dir`). The song library and the Rhythm Game charts are read only from the content folder.
- **The import cache root** is `--cache-dir`, then `$SM_CACHE_DIR`, then for a package (any platform) and every Windows build the
  platform's per-user folder (`%LOCALAPPDATA%`, `~/Library/Application Support/smashengine/cache`,
  `$XDG_CACHE_HOME/smashengine` or `~/.cache/smashengine`), otherwise a build tree's `cache/`.
- **A package's data/ is never written:** the night pool's folders (nightpool.h) are made only when a file is imported into them.

### 5.25 The WEEB TRASH cut-outs as masks

A cut-out (`weebart.h` `WeebArt.cut`, named by `cut.toml` beside the pictures) is the character's matte alone: an 8-bit grey PNG,
`cut/img/<name>.mask.png`, written by `tools/themes/weeb_cutout.py` (about 30 times smaller than an RGBA cut-out).
- **The join** (`engine/frontend/weebcut.c`, pure C): the mask as alpha; the picture's colour where the matte is at least half;
  under clearer texels that a bilinear sample can reach, the colour `weeb_cutout.py`'s `bleed()` gives (a normalised Gaussian of
  the solid texels at sigma 1, 2, 4, ...). `suit_cut_load` (app/suit.h) decodes picture and mask and joins them; an RGBA cut-out
  is still read. Readers: the decal tee and the partner (`partner.c`). The join matches the RGBA form within 3 levels a channel
  (the JPEG decoder's difference).
- **Converting:** `tools/themes/weeb_masks.py` checks each RGBA cut-out against its picture, writes and verifies the mask, deletes
  the RGBA and renames `cut.toml`'s entries.
- **The bake key:** `weebart_hash` covers the mask's name, size and time and `WEEBCUT_VERSION`.

### 5.26 WEEB TRASH's pictures in one pack file

The shipped bundles keep the theme's pictures in one file, `data/themes/weeb_trash/media.smpack`, so a zip extracts quickly.
- **The format** (`engine/core/sm_filepack.h`, also written by `tools/ship/smpack.py`): a 24-byte header ("SMPACK01", the count,
  the index's length), an index sorted by name (offset, size, the loose file's time, the relative name), then the files
  uncompressed. Generic: any folder can be packed. Damaged packs (bad magic, entries past the end, unsorted or unsafe names) are
  refused.
- **The lookup** (`smfile_stat` / `smfile_read` / `smfile_exists`): the loose file first; otherwise each folder above it (up to
  four) may have `<folder>.smpack` beside it. A checkout reads loose files; a loose file in a bundle wins over the pack. Packs are
  opened once; each file is one positional read; thread-safe.
- **Its readers:** `weebart.c`, `suit.c` (`suit_cut_load`), `partner.c`, `css/cssview.c`, `songart.c`, `credits.c`, the prop
  studio, and `theme.c` (`theme_file_read`, so any theme file can be packed). Pictures decode through `app/smimg.h`.
- **Hashes:** `sm_cache_file_hash` hashes a packed file's bytes as it hashes a loose one's, so a bundle and a checkout with the
  same bytes agree on a theme's identity (`core_filepack`). The bake key takes a packed file's time from the index.
- **The bundle:** the ship script packs every staged media file but the tables, removes the loose copies, and checks every
  picture the tables name is present.

### 5.27 Ultimate's label lists ship with the app

Ultimate's preparation (`engine/frontend/ultprep.c`) downloads nothing: the label lists come from `data/`, and a missing one is an
error naming it ("your copy of the app is missing data/ultimate_labels/..."). Sources, commits, licences and credits:
`data/ultimate_labels/README.md`.
- `ParamLabels.csv` (`data/`), `lua_const.rs` and `Hashes` (`data/ultimate_labels/`) are copied into `<cache>/ultimate/labels`; a
  cached copy whose size differs is replaced. These are names only, never game data.
- `const_value_table.csv` is made, not shipped: `ultx consts <data.arc> <lua_const.rs> <out>` reads the table's keys from the
  game's `lua2cpp_common.nro` and names each by the lua_const.rs name whose xxHash64 (seed all ones, the game's lua_bind_hash) it
  is (claim `ult.acmd.const-key-hash`). `.const_value_table.source` stamps it; `ULTPREP_ACMD_VERSION` re-extracts the move
  scripts when it changes.
- `tools/ultimate_fetch_labels.sh` (a developer tool) fetches the upstream lists and compares them with the bundled copies.
  Test `frontend_ultprep`.

### 5.28 Game files and cache files going missing

**The rule.** A game's files or the import cache going missing, at start or during play, is never a crash, a hang, a busy loop or a
silent half-broken state. The games page shows the game missing or needing to be added again, with a plain line naming the file
(its last part, never a full path) and what to do. A match that loses its data goes on degraded or goes back to the character
select, and says so once. A damaged cache entry is rebuilt or reported, never trusted half-written. No line says how game data is
obtained.

**At start** (`libdetect.c`, `library.c`, `LIBDETECT_VERSION` 3):
- A saved source that is gone keeps its game: the list writes a `#game\t<key>\t<path>` comment after each source, so a missing copy
  stays on its card as MISSING ("<file> isn't there: connect its drive ... or drop it here"). `library_pump` looks again every 3 s.
- An unreadable file is MISSING with "can't be read"; an empty file is named as such.
- A copy cut short is named as such (an N64 ROM under 16 MB, a GameCube image whose file table lies past its end, a `data.arc`
  whose tables lie past its end). Melee's disc reader (`melee_iso.c`) bounds its file table and every name offset.
- The games page draws one card a game (`shell.c`).

**During play** (`engine/core/sm_gamefile.h`, `engine/frontend/datamiss.h`):
- Each game's file layer reports a loss once (`sm_gamefile_lost`) and a recovery (`sm_gamefile_found`). Melee's disc and Smash 4's
  `.wua` reopen by path every 2 s while lost; `sm_gamefile_watch` moves a serial on when the path is back, so what failed is tried
  again. SSB64 is read whole at start.
- `datamiss` shows one line over the screen for 8 s (the loss, the recovery, or a match that can't load); the card shows FAILED.
- A match whose assets can't be built doesn't wait in LOADING for ever: the machine's ready frame says "can't load"
  (`pad_sys_ready_cant`, `RoomState.load_cant`), and when the barrier passes the room goes back to the character select with every
  player still locked. Netplay sends the same frame (`netplay_set_load_cant`).
- Anything loaded keeps playing; what loads later without its files stays silent or absent until they're back.

**Ultimate's extraction cache** (`ult_fs.c`): no `ultx` runs while `data.arc` is gone, and a run during which it went away records
nothing as missing; each fetch has its own request list; each extracted file's size is kept (`.ultx_sizes_<key>`), and a cached
copy of another size, or an empty one, is extracted again.

**Known gap.** In netplay, the other players aren't told which machine can't load.

Tests: `frontend_missingdata`, `tools_app_missing_startup_missing`, `tools_app_missing_startup_corrupt`,
`tools_app_missing_midmatch_missing` (through `tools/dev/iofault.c`, an interposer that fails a path's reads once a trigger file
exists) and `tools_app_missing_cache_damaged`; the app tests skip without `$MELEE_ISO`.

**No compiled-in locations.** Game files come only from the command line, the game's variable (`$SSB64_ROM`, `$MELEE_ISO`,
`$BRAWL_ISO`, `$SM4SH_WUA`, `$ULT_ARC`) or the library's active source; otherwise `gamedata_path` returns NULL, logs
`gamedata: <Game>: not found`, and the library lists the game absent (`GAMEDATA_FROM_NONE`). Tests and developer tools
(`sm_imagepath.h`, the Python and shell tools) use the game's variable, else a conventional name under `$SM_GAMEDATA_DIR`, else
skip. Tests: `frontend_nodefaults`, `tools_app_nodefaults`.

### 5.29 Storage: the portraits' size and the cache's space

SETTINGS > FOLDERS > STORAGE (`app/storage.[ch]`, SHELL_STORAGE; the logic GPU-free in `import/cachestore.[ch]`), on the shell's
widgets, by mouse, keyboard or pad (`--shell-screen storage`):

- **PORTRAIT SIZE:** LARGE 1152 (the default) or MEDIUM 768 (`bakeport.h kBakeSizes`, saved as `css.portrait_size`), each with what
  the bakes would take (a MEDIUM bake is about 0.55 of a LARGE one). The size is the bake's side before a tall fighter's raise
  (`bake_res_for(crop, size)`), and part of the bake's key, read from one place (`bakeport_res()`). A change re-bakes in the
  background (`gameprep_resize`): while it moves, a cell without a new-size bake shows the old size's and the gate counts it, so the
  grid never closes; `sm_cache_put_sole` removes each item's old copy as the new one lands; then the size settles
  (`gameprep_take_settled`). `--portrait-size 1152|768` for a run. (A smaller size was visibly soft at 4K.)
- **CACHE USE:** per game its portraits (bakeport, bakeport_rel, bakeport_rel_bounds, bakeport_v, portrait, portraitfit, cellart),
  its game data (every other kind) and Ultimate's extracted files (`ultimate/arc`); the shared entries (ui, gpu, sources, themes);
  the total; the folder with OPEN FOLDER. Measured on a thread when the page opens and after every action.
- **REGENERATE:** per game and for all, RE-RENDER (the game's portrait kinds deleted; `gameprep_rebake` runs its phases again),
  CLEAR GAME DATA (the game's other entries, rebuilt on next use) and PRUNE OLD COPIES (`sm_cache_prune_kind_ex`, with a dry run for
  the number). Each asks first (CANCEL focused), is refused during a match or while that game imports, stops a running bake first
  (`gameprep_hold`) and says what it freed. Only cache entries (`*.smc`, stray `*.smc.tmp.*`) under a game's kind folders are
  removed: never game files, settings, the library, recordings, logs, reports, themes or packs.
- **Under the missing-data rule:** after a deletion `bakedart_forget_game` drops the game's entries; other cache reads treat a
  missing entry as a miss. A cell whose bake went shows the official art until it is baked again.

Tests: `uiart_cachestore` (a made-up cache; no game data) and `tools_app_storage` (headless, skipped without `$MELEE_ISO`).

### 5.30 The Rhythm Game's pause

The pause menu in the Rhythm Game mode (`app/rhgmode.c` `rhgm_match_tick`, `app/rhgame.[ch]` `RhgHold`, `app/hud.c`
`hud_resume_countdown`).

- **While the menu is up** the pads go to the menu untouched (the mode's seam, which cuts pads to START, is bypassed), the song
  stops after the last judged song tick, and nothing is judged. QUIT goes to the character select as in every mode; the mode drops
  its match (`rhgm_drop_match`: the song, the chart, the music mute, the fighters' level) and logs
  `rhythm game: the match dropped (left from the pause menu)`.
- **The tick the menu resumes on** is a play tick (`fsession.c` `pause_step` steps the World on it). The mode runs the menu's step
  on a copy (`pausemenu_step`) to know, and gives that tick play's pads, with the owner's press handed to the menu as START.
- **The 3-2-1:** the song restarts `RHG_RESUME_MS` (1.5 s, the netplay gap's `NETPLAY_RESUME_MS`) before the held point
  (`RhgHold.at_f`) while the session doesn't step, with the gap's countdown over the highway (`hud_resume_countdown`, shared with
  `hud_net_gap`). Play resumes on the tick the song's clock is within half a tick of `at_f` (or a second late if the clock never
  gets there). The music is rewound, not held, so the player hears the beat before the next note, and the chart and the fight's
  beat grid stay exactly where the pause left them. A pause in the lead-in restarts in the lead-in.
- **The message line** reads "GET READY" (no number) until the lead-in's count starts.
- **Dev:** `--pause-resume-at T[:N]`, `--pause-quit-at`, `--note-at` (also in offline renders); `$SM_FRAMES_STEPS=1` makes
  `--frames-from` / `--frames-to` count the offline loop's steps.
- **Tests:** `app_rhgame` (the hold) and `tools_app_rhythm_pause` (headless: the quit drops the match and silences the song; the
  resume brings the song back 1.5 s earlier, measured on a chirp in the render).

### 5.31 The straight start

The weird themes with a set stage (DOWNWARD SPIRAL DMCA, MLG, WEEB TRASH, the Rhythm Game by night) and the Subspace Army go from
the character select straight to LOADING (fsession.c `weird_start`). Presentation rules on that path:
- `session_stop` clears the last stage select's kept draw list (`stage_ghost`) and flags, and the select screen drops it once it
  has slid out, so it only ever comes from this round's stage select.
- `cssview_frame` ends the select screen's view in the match once no reveal is running; when no loading text came in, the reveal
  opens its holes in the view as it stands.
- The Random button's TV clip is taken from the audio again just before the view draws (`render`), since the frame's audio may
  close it when the select screen goes.
- **Checking:** `$SM_SHOT_SEQ_PACED=1` makes `--shell-nav` `seq:` steps tick by the wall clock (60 a second, at most 8 a frame) as
  live play does, so clock-timed transitions look as they do live; `$SM_DEMO_STAGE=N` presses A on the stage select N ticks in;
  `$SM_FLOW_DEBUG` logs each frame's phase. `tools/mode_flow_check.py` (ctest `tools_mode_flow_check`) runs a default room left at
  its stage select and then a straight-start room, and fails if any frame shows the old stage select or the view covers the match.

### 5.32 Ultimate follows its data.arc; READY means its fighters load

From a player's report (FIX1227): a data.arc replaced at the same path showed READY with no fighters ("Ultimate's kind 0 is not
mario in this data.arc"). The start-up path opened the library's source without its preparation, so the fighters had no names.
- **One rule:** `gamedata_open_game` never opens Ultimate without `ultprep` for that exact data.arc (`ultprep_needed`: the stamps
  carry the archive's fingerprint). Whoever opens it (the start-up path, a tool, the library's import) runs what's missing first.
  The library's import still runs it before the open, with its progress on the card.
- **The fingerprint follows the file:** `sm_cache_fingerprint_file` checks the file's stat identity (size, modification time,
  device, inode) on every call, so a file dropped over a source while the program runs gets a new fingerprint. `ult_source` is
  taken when the game opens, as the other games' sources are, so the open copy's keys don't change under it.
- **A source replaced while the program runs:** adding it again re-checks it (`library_add` compares its fingerprint). If its
  game is in play, the new copy is prepared and the card says "this data.arc was replaced while the program was running: restart
  the program to play it".
- **READY** (`library.c` `to_entry`) needs the game's published part to have it (its fighters and a default stage load).
  Otherwise the card fails with `gamedata_left_out_why` / `_hint`. Ultimate's loader (`fsession.c` `ult_content_load`) tells the
  two causes apart: no name for a kind (the label lists are missing: "its fighters can't be named"), or another fighter's name
  there ("another version of Ultimate, not 13.0.2"). An unknown data.arc is detected as "not Ultimate 13.0.2: this data.arc is
  another version, or a modified copy".
- **The Miis' portraits:** Ultimate's Miis wear Smash 4's guest heads when Smash 4 is open, and their bake keys mix in Smash 4's
  source (`bakeport_key_source`). So `portraitbake --games ultimate` also opens Smash 4, when the player has it and the Miis are
  being baked, without baking Smash 4's own fighters. Each bake then matches what the app's select screen asks for. With no Smash
  4, both sides use source 0 and the Miis bake with the blank head (`render/miihead.h`).
- Test `frontend_ultlibrary`. It uses a scratch cache, and `$ULT_ARC` for the start-up part.

### 5.33 Specialised model programs and constant indexes

A player's RTX 3080 (drivers 610 and 621, the GL backend) failed to link every specialised model program: "error C1068: array
index out of bounds". A specialised program (mesh_gl.c `mesh_spec_header`) makes each stage's input selector a constant, and
NVIDIA's compiler folds it through `sin_c` / `sin_a` into the branches that aren't taken as well, where `R[i - 16]` with i = 3 is
`R[-13]`. Those indexes are clamped to their arrays now: folded, the clamp costs nothing; in the shared program it is a min and
a max on the branch taken. Pictures are unchanged.
- **Checking:** `$SM_MESH_DUMP=DIR` writes each specialised program's source as the GL backend compiles it;
  `tools/dev/glsl_index_check.py DIR` compiles each with glslangValidator, inlines it and folds its constants with spirv-opt
  without removing dead branches, and lists every constant index out of its array or vector. The ctest
  `render_mesh_spec_index` runs it on the shared program and on specialised sources whose selectors take every input value.
- Any new indexing in the model pass's GLSL by something a specialisation makes constant needs the same care.
