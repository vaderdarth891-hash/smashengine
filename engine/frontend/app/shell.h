// shell.h — the shell: the app's per-machine UI over everything (FRONTEND §3.10), like a console's
// system menu. Never synced, never snapshotted or hashed; it may read the session and never writes it.
//
// On launch it is all there is (no session): devices bottom left, the game library on the right, and
// PLAY LOCAL / PLAY LAN in the middle. Over a running session it is summoned (the app: the mouse
// at the top edge or on the MENU tab, L or R + START held 0.5 s on a controller, F1, a pad's Back) and
// adds RESUME and LEAVE ROOM / STOP GAME. Its screens: HOME, DEVICE (one device: player slot, keys, the
// GameCube adapter port's origin), CONTROLS (the players' controls profiles: ctlscreen.h), ONLINE (PLAY LAN: host a room or join
// one; shell_online.c, research/ui/netplay_hosting_plan.md phase 2) and its pages HOSTROOM, JOINROOM and ROOM (the room screen: the addresses to share, the players and spectators with their round trips, the host's
// kick / start / close), SETTINGS
// (the old F1 rows, overlay.h), REPORT (save this machine's logs, recordings and desync dumps for the developer: report.h;
// what goes, its size, then where the zip is kept, and the page opens its folder to send it by hand).
// HOME shows the build (NETPLAY_BUILD_ID's number and the git revision) in its top right corner.
//
// Immediate mode on the app's UI draw list (the 320x180 UI space, uidl.h), driven by the mouse, the
// keyboard and pads: every clickable thing is also a focus stop (up/down or Tab move, left/right change
// a value, A / Enter / Space activate, B / Esc go back). The app feeds it events (shell_event) and
// the adapter pads' navigation edges (shell_nav), then calls shell_frame once per render frame, which
// draws and returns what the user asked for (ShellAction). Retained state here is fine (local surface).
#pragma once
#include <SDL3/SDL.h>

#include "fakedev.h"
#include "shellcap.h"
#include "netaddr.h"
#include "input.h"
#include "overlay.h"
#include "shell_colors.h"
#include "reportsend.h"
#include "settings.h"
#include "uidl.h"
#include "uisfx.h"
#include "ui/ui.h"

typedef enum ShellScreen { SHELL_HOME, SHELL_DEVICE, SHELL_ONLINE, SHELL_SETTINGS, SHELL_REPORT, SHELL_GAMES, SHELL_TROPHY, SHELL_ASSETS, SHELL_CONTROLS, SHELL_INRULE,
                           SHELL_HOSTROOM, SHELL_JOINROOM, SHELL_ROOM, SHELL_STORAGE, SHELL_CHARACTERS } ShellScreen;   // (SHELL_STORAGE: storage.h)   // (SHELL_TROPHY: trophyscreen.h, SHELL_ASSETS: assetscreen.h, SHELL_CONTROLS: ctlscreen.h, SHELL_INRULE: ctlroom.h)

typedef enum ShellAction {
    SHELL_ACT_NONE,
    SHELL_ACT_PLAY_LOCAL,   // start a local session
    SHELL_ACT_PLAY_1P,      // start the 1P ladder (ladder.h)
    SHELL_ACT_CONNECT,      // start netplay with Shell.conn
    SHELL_ACT_RESUME,       // hide the shell over the running session
    SHELL_ACT_LEAVE,        // stop the local session / leave the room (or cancel a connection)
    SHELL_ACT_QUIT,
    SHELL_ACT_SEAT,         // a spectator asks for a seat at the room's next character select (FRONTEND §3.11)
    SHELL_ACT_NIGHT,        // the day / night button in a session: the value to ask for is Shell.night_to (the app: the host's request, or the local session's)
    SHELL_ACT_REPORT_OPEN,  // the report page opened: what a report would carry now (reportsend_plan)
    SHELL_ACT_REPORT_SEND,  // send it (reportsend_start)
    SHELL_ACT_KICK,         // the host removes Shell.kick_slot (a lane, or a spectator's address 8..15) from its room
    SHELL_ACT_START_ROOM,   // the host starts its room with the players it has
    SHELL_ACT_REPORT_FOLDER,   // show the saved reports' folder (reportsend_open_folder)
    SHELL_ACT_DELAY,        // the host changed the room's input delay (LocalSettings.host_delay): netplay_set_delay
    SHELL_ACT_THEME,        // a theme row picked in a session (daynight.h): the room's theme becomes Shell.theme_to (a content theme index; the
                            // app: the host's PAD_SYS_THEME frame, or the local session's)
    SHELL_ACT_IMPORT_REPORTS,   // show the import reports' folder (importreport_dir: a failed import's details)
} ShellAction;

// The room screen's view of the room (ShellSession.room_view), filled by the app each frame.
#define SHELL_ROOM_MEMBERS 16
typedef struct ShellRoomMember {
    s32 slot;                // its lane 0..7, or its spectator address 8..15 (the kick's argument)
    bool spectator, me, host;
    char where[24];          // IP:PORT as the host's room sees it ("" not known here)
    f32 ping_ms, jitter_ms;  // its round trip and how much that varies (< 0: not measured yet; measured once the room plays)
    f32 heard_s;             // seconds since the host's room last heard from it (< 0: not known here)
} ShellRoomMember;
// A link between two joiners of a 3-4 player room this app hosts (netplay_links): through this host, and direct.
typedef struct ShellRoomLink {
    s32 a, b;                // lanes
    s32 via_ms, direct_ms;   // < 0: not measured; direct_ms < 0 with direct_known: the probes got no answer
    bool direct_known;
} ShellRoomLink;
typedef struct ShellRoomView {
    bool hosting;            // this app hosts the room (it lists the addresses to share, it can kick and start)
    bool started;            // the room has started (the character select onward); false: gathering players
    bool can_start;          // hosting: a START now would go out (2 or more players in, not started)
    bool password;           // the room has a password
    u16 port;                // hosting: the UDP port the room listens on
    const char *dialed;      // a joiner: the address it dialed
    s32 cap, specs_max;      // lanes (max players), spectators admitted (-1: not known here, a joiner)
    s32 nmembers;
    ShellRoomMember m[SHELL_ROOM_MEMBERS];
    // The room's input delay: the host picks it while the room gathers (delay_host), as LocalSettings.host_delay (0 auto);
    // once agreed (the room started) `delay` is the room's, delay_auto / delay_link_ms how it came; before, a hosting app's
    // estimate of the automatic one (0: none yet).
    bool delay_host, delay_agreed, delay_auto;
    s32 delay, delay_link_ms;
    s32 nlinks;
    ShellRoomLink links[6];
} ShellRoomView;

// What the day / night button does (ShellSession.night_mode): before any session it edits LocalSettings.night; in a local session it asks for the
// change (and keeps the setting); a room's host asks; everyone else in a room (and the lobby) only sees the shared value, dimmed.
enum { SHELL_NIGHT_SETTING, SHELL_NIGHT_LOCAL, SHELL_NIGHT_HOST, SHELL_NIGHT_READ };

// What the app says about its session, each frame.
typedef struct ShellSession {
    bool running;           // a session (or a connection on its way) exists
    bool netplay;
    bool playing;           // netplay: in the room's session (not the lobby)
    const char *status;     // netplay's one line (lobby progress, the room code, a failure)
    const char *room;       // the room code once seated ("" before)
    bool can_play;          // the content has a game to play
    bool spectating;        // netplay: watching the room (joined it while it played; FRONTEND §3.11)
    s32 seat;               // a spectator's seat: -1 not asked, 0 asked, 1 granted (at the next select screen), 2 full
    // UI themes (research/ui/party_flow.md): the names this machine has; the host picks the room's first one
    // on PLAY LOCAL and CREATE ROOM (LocalSettings.theme keeps it)
    const char *const *themes;
    s32 nthemes;
    ReportSend *report;     // the report page's plan and upload (NULL: no page)
    const char *song_title, *song_artist;   // the song heard now (the game's: themeplay_now_playing), NULL or "" none: the audio panel's card
    s32 night_mode;         // SHELL_NIGHT_*
    bool night;             // the day / night the button shows: the session's (RoomState.night, or the request made) or the setting's
    const ShellRoomView *room_view;   // netplay: the room screen's view (NULL: none)
    // The room's theme rotation under the day / night buttons (daynight.h; ship plan "Day and night mode"): the themes listed (a
    // session's content themes, else this machine's), bit per entry night-only / in the rotation / the room's theme now, and repeat.
    // Who edits it follows night_mode: a guest reads the room's (rot_on, rot_repeat: the synced PartyState), anyone else edits
    // LocalSettings.theme_off / theme_repeat (the host's settings go to the room as PAD_SYS_THEMES frames).
#define SHELL_ROT_MAX 32
    s32 rot_n;
    const char *rot_name[SHELL_ROT_MAX];
    u32 rot_night, rot_on, rot_now;
    bool rot_repeat;
    // ... each entry's group (theme.h THEME_GROUP_*: the list's headers), the planned themes not made yet (theme.toml
    // `placeholder`: marked COMING SOON, out of the shuffle) and each one's line about it (theme.toml `description`, NULL none)
    u8 rot_group[SHELL_ROT_MAX];
    u32 rot_soon;
    const char *rot_desc[SHELL_ROT_MAX];
} ShellSession;

// The online pages' request (SHELL_ACT_CONNECT): host a room on this app, or join one by the host's address.
typedef struct ShellConnect {
    bool create;
    char server[SETTINGS_STR];   // a join: the host's HOST[:PORT]
    char password[33];           // the room password ("" none; at most RELAY_PASSWORD_MAX, 32 bytes)
    s32 players;                 // create: the room's size (2..4)
    s32 specs;                   // create: the spectators it admits (0..8)
    s32 port;                    // create: its UDP port
} ShellConnect;

typedef struct Shell {
    bool open;
    bool wisp;                   // (mockup) buttons draw only a translucent fill; the outlines are left to the app (wisps, below)
    f32 wisp_cut;                // ... and the cut corner at the bottom right, UI units (0: none)
    f32 wisp_shade, wisp_shadow; // ... a dark backing under each button (opacity 0..1) and the soft shadow past its edge (UI units)
    ShellScreen wisp_screen;     // ... the screen the recorded wisps belong to
    u32 wisp_back;               // ... its colour, 0xRRGGBB
    f32 wisp_fill;               // ... and the fill's opacity, 0..1
    ShellWisp wisps[96];         // the buttons drawn this frame
    s32 nwisps;
    bool cover_on;               // the game's song card is drawn this frame: its cover goes in cover[] (x, y, w, h; UI units) and the app draws
    f32 cover[4];                // the picture over the placeholder there (songart_draw_at); false: no card, or the debug panel's song
    f32 cover_alpha;             // ... its opacity: its side area's fade (side_fade), so the picture dims with the panel it sits in
    s32 cover_cmd;               // (the placeholder's first command in the draw list: which side area holds it)
    f32 label_alpha;             // ... and its opacity multiplier
    f32 label_size;              // (mockup) text height of the SMASHENGINE label in the top left corner
    FakeNowPlaying np;           // the debug panel's song: while its `on` is set it replaces the game's (np_live)
    FakeNowPlaying np_live;      // the song the app reports each frame (ShellSession.song_*); the layout is np.variant
    FakeDevices fake;            // (mockup) the debug panel's override of the devices strip
    bool night_to;               // SHELL_ACT_NIGHT: the day / night asked for (true: night)
    s32 theme_to;                // SHELL_ACT_THEME: the theme row picked (ShellSession.rot_name index: the content theme)
    bool night_popup;            // the first night's popup is open over HOME (daynight.h)
    s32 night_popup_stop;        // ... its OK button's stop last frame (the focus stays there)
    // the attribution cards (credits.h, shellcredits.h): the modal's card, and the thumbnails drawn this frame for the app to paint
    char credit_owner[24], credit_id[48];
    bool credit_modal;
    s32 credit_sel;              // the modal's focused row (a URL, then CLOSE)
    struct { f32 r[4]; u64 key; } credit_thumb[10];   // x, y, w, h (UI units) and credit_image_key; the modal's picture last
    s32 ncredit_thumb;
    f32 music_rect[4];           // HOME's MUSIC volume slider this frame (x, y, w, h; w 0: not drawn): the popup points at it
    s32 rot_scroll;              // the theme rotation list's first row shown
    bool show_panels;            // the devices strip and the volume sliders on HOME; on by default
    // HOME's side areas (the day / night buttons and the theme list on the right, the devices and the volumes on the left), outside
    // a session: translucent at rest, opaque while the mouse is over one or the focus is in it (side_fade). Each one's opacity now,
    // and the clock of the last step (0: not drawn yet, the next one starts at its target)
#define SHELL_SIDES 4   // (0 day / night, 1 the devices, 2 the theme list, 3 the music panel)
    s32 rot_c0, rot_s0;          // where the theme list begins in the draw list and the stops this frame (daynight_panel; 0: not drawn)
    f32 side_alpha[SHELL_SIDES];
    u64 side_ns[SHELL_SIDES];
    u32 debug_games;             // F3's "loaded games" (bit per ManifestGame): the room's games narrowed to these (a debug view; all by default)
    ShellScreen screen;
    // The shell's own sounds (uisfx.h): the event this frame decided on (the latest-listed one wins: shell_sfx), handed to the app in
    // sfx_out when the frame ends (the app takes it and clears it: shell_sfx_take). UiSfxEvent values.
    u8 sfx_ev, sfx_out;
    LocalSettings *ls;
    // this frame's input, accumulated by shell_event / shell_nav and spent by shell_frame
    f32 mx, my;                  // the mouse in UI space
    bool mouse_moved, clicked, wheel_up, wheel_down;
    bool mouse_down;             // the left button held (a slider drags while it is)
    s32 drag;                    // the stop id of the slider being dragged, -1 none
    s32 nav_dy, nav_dx;
    bool accept, back, tab;
    s32 page;                    // a page / tab step this frame (a pad's shoulders, Q / E, Page Up / Down): -1, 0, +1
    bool alt;                    // the page's secondary action on the focused stop (a pad's west button, Delete): the controls
                                 // screen's "reset to All games"
    char typed[64];
    s32 key;                     // this frame's other key (an SDL scancode the navigation doesn't use: a screen's hotkeys), 0 none
    s32 backspace;
    bool enter;
    bool esc;                    // Escape while typing in a field (it also ends the typing: enter)
    s32 key_captured;            // a key pressed while binding (SDL scancode), -1
    // widgets (immediate mode): focus stops counted as drawn
    s32 focus, nstops, prev_nstops;
    // each stop's label as the labelled widgets drew it (shellw.h) in the last frame drawn: the driver finds stops by label
#define SHELL_STOP_LABELS 160
#define SHELL_STOP_LABEL_LEN 32
    char stop_label[SHELL_STOP_LABELS][SHELL_STOP_LABEL_LEN];
    f32 stop_rect[SHELL_STOP_LABELS][4];   // ... and its rect (x, y, w, h; UI units): the driver's click:LABEL aims at its centre
    bool focus_hidden;           // the mouse is far from every stop: the focus (kept in `focus`) is not shown until a pad or key press
    f32 near_d;                  // this frame: the mouse's distance to the nearest stop
    s32 editing;                 // the text field being typed into (its stop), -1
    // the device screen: the position it shows (ctlpos.h) and the device there now (input.h kind and index; found each frame)
    CtlPos dev_pos;
    s32 dev_kind, dev_index;
    // the controller-name list (shell_names_popup): open, for which position, where (the box it hangs off: above it when `up`), the
    // focused row, and whether it was opened by a pad or the keyboard (the focus shows)
    bool npop;
    CtlPos npop_pos;
    f32 npop_rect[4];
    bool npop_up;
    s32 npop_row;
    ShellCapture cap;            // the device screen's controller capture (shellcap.h): while on, a pad's buttons only light the live display
    bool pad_start;              // a pad's START this frame (shell_nav_start)
    s32 bind_action;             // KEY_ACTIONS index awaiting a key, -1
    s32 scroll;
    // the online pages (shell_online.c)
    ShellConnect conn;
    char join_addr[SETTINGS_STR];   // the join page's host address
    char join_pw[33], host_pw[33];  // the passwords typed (never saved; RELAY_PASSWORD_MAX bytes at most)
    char host_port[8];           // the host page's port, as typed
    ShellScreen conn_from;       // the page a connection was made from (a failure returns there: shell_fail)
    char fail[320];              // the last connection's failure, shown on that page until the next attempt
    s32 kick_slot;               // SHELL_ACT_KICK's slot
    NetLocalAddr addrs[8];       // the room screen's addresses to share (netaddr_list), refreshed every few seconds
    s32 naddrs;
    u64 addrs_ns;
    // the on-screen keyboard: shown while a text field is being typed into, driven by a pad (or the mouse)
    s32 osk_x, osk_y;
    bool osk_shift;
    // the settings page
    Overlay settings;
    s32 settings_tab;            // its section (OverlaySection)
    // $SM_SHELL_DEBUG: the developer's entries (HOME's asset browser, the settings' DEBUG tab); off for players
    bool debug;
    const char *const *theme_names;   // this machine's themes, set by the app each frame (the F3 panel's room theme dropdown)
    s32 ntheme_names;
    // messages (a failed connection, the host left, an import)
    char message[200];
    u64 message_ns;
    u64 hint_until_ns;           // the MENU tab shows until then (the mouse moved)
    u64 now_ns;
} Shell;

void shell_init(Shell *sh, LocalSettings *ls);
// The controller-name list (FRONTEND §3.10 "Controller names") for `pos`, hanging off `anchor` (above it when `up`, else below):
// "-" (unset), the names, "+" (a new name: the device page with the name entry). Holds the shell's input while open.
void shell_names_popup(Shell *sh, CtlPos pos, UiRect anchor, bool up);
void shell_open(Shell *sh, ShellScreen screen);
void shell_close(Shell *sh);
// An SDL event; true if the shell consumed it (while open it owns the keyboard and the mouse). The
// mouse is mapped into UI space with the window size and the visible UI rectangle (ui_render_visible).
bool shell_event(Shell *sh, const SDL_Event *ev, f32 win_w, f32 win_h, const f32 vis[4]);
// A controller's navigation edges this frame (the adapter's pads, SDL gamepads' buttons).
void shell_nav(Shell *sh, s32 dy, s32 dx, bool accept, bool back);
void shell_message(Shell *sh, const char *msg);
// A connection made from the online pages failed (or the room closed before it played): back to the page it was made
// from, with the reason shown there.
void shell_fail(Shell *sh, const char *msg);
// A pad's or key's page step (-1 / +1: the controls screen's tabs) and secondary action (reset the focused row).
void shell_nav_page(Shell *sh, s32 page, bool alt);
// A pad's START (SDL gamepad or adapter): the device screen toggles its capture with it; nowhere else uses it.
void shell_nav_start(Shell *sh);
// True while the device screen holds the pad (shell_nav / shell_nav_page drop its input; the app also keeps Back from toggling the shell).
bool shell_pad_captured(const Shell *sh);
// The headless UI driver (tests, screenshots: the app's --shell-nav): one step of a script, applied as this frame's input.
//   up | down | left | right | a | b | alt | pgup | pgdn | enter    the navigation inputs
//   press:LABEL         focus the stop drawn last frame with that label (case-insensitive) and activate it
//   step:LABEL:+1|-1    focus it and step its value
//   focus:LABEL         focus it only
//   click:LABEL         a mouse click at the centre of that stop's rect (the mouse moves there; what the click hits there acts)
//   hover:LABEL         the mouse moved to the centre of that stop's rect, nothing clicked
//   type:TEXT           typed text (into the text field being edited)
//   bs:N                N backspaces
//   open:SCREEN         open the shell on a screen (home, online, host, join, room), even when it is closed
// False when the step is malformed or its label was not drawn last frame (the step does nothing then).
bool shell_drive(Shell *sh, const char *step);
// Note a UI sound event for this frame (uisfx.h): of the events noted in one frame the one listed last in UiSfxEvent plays, so a back
// press that also counts as a button press plays only the back sound. The page code calls it where it acts.
void shell_sfx(Shell *sh, UiSfxEvent e);
// The event the last frame ended with (UISFX_NONE: none), cleared by the call.
UiSfxEvent shell_sfx_take(Shell *sh);
// Draw (into dl, UI space) and act. Closed, it draws only the MENU tab over a session when the mouse
// moved, and opens itself when the mouse reaches the top edge or clicks the tab.
ShellAction shell_frame(Shell *sh, const ShellSession *ss, const f32 vis[4], UiDrawList *dl, u64 now_ns);
