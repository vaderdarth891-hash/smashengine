// shell.c — the shell (see shell.h, FRONTEND §3.10). A local surface: immediate mode over the UI draw
// list, retained state in Shell, LocalSettings edited in place (saved when a page closes).
#include "ladder.h"
#include "shell.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_timer.h>

#include "applog.h"
#include "gcadapter.h"
#include "library.h"
#include "manifest.h"
#include "prclient.h"
#include "assetscreen.h"
#include "ctlroom.h"
#include "ctlscreen.h"
#include "shellw.h"
#include "shell_online.h"
#include "storage.h"
#include "trophyscreen.h"
#include "ui_render.h"
#include "ui/ui.h"
#include "shell_colors.h"
#include <math.h>
#include "daynight.h"   // (HOME's day and night buttons, the theme rotation, the first night's popup)
#include "ctrl_art_user.h"   // (the user's traced controllers, tools/art/gen_krita_icons.py)
#include "ctrl_art.h"   // (mockup: controller line art, tools/art/gen_controller_art.py)
#include "sm_cache.h"   // (the settings' FOLDERS: the import cache's root)
#include "theme.h"   // (... and the themes folder's default)
#include "shellcredits.h"
#include "look.h"   // (css_game_accent: each game's colour)
#include "gameprep.h"   // (a ready game's preparing lines: its portrait bakes and its shaders)
#include "shaderjob.h"

// Shell type (FRONTEND §3.10 "Shell type"): the shell is local presentation, so it may measure text. Body text is
// Rajdhani (UI_FACE_TEXT; subheadings and buttons UI_FACE_SUB, Orbitron), headings Michroma (UI_FACE_TITLE), drawn through ui_render's text hook; without
// the fonts the same calls fall back to the stroke font and its one-height advance (ui_text_w_face).
// The draw list's text commands hold UI_TEXT_MAX - 1 characters: longer lines go out in pieces.
static f32 s_vis[4];   // the visible UI rectangle of the frame being drawn (home anchors to the window edge)

static void shtxt_face(UiDrawList *dl, u32 face, f32 x, f32 y, f32 h, u32 col, const char *s)
{
    char piece[UI_TEXT_MAX];
    size_t n = strlen(s), k = UI_TEXT_MAX - 1;
    for (size_t at = 0; at < n; at += k) {
        snprintf(piece, sizeof piece, "%.*s", (int)k, s + at);
        uidl_text_face(dl, face, x, y, h, col, piece);
        x += ui_text_w_face(face, piece, h);
    }
}
// The three roles (flag.params font_title / font_sub / font_text): title Michroma, subheading (and buttons) Orbitron, body Rajdhani Medium.
static void shtxt(UiDrawList *dl, f32 x, f32 y, f32 h, u32 col, const char *s) { shtxt_face(dl, UI_FACE_TEXT, x, y, h, col, s); }
static void shsub(UiDrawList *dl, f32 x, f32 y, f32 h, u32 col, const char *s) { shtxt_face(dl, UI_FACE_SUB, x, y, h, col, s); }
static f32 shsub_w(const char *s, f32 h) { return ui_text_w_face(UI_FACE_SUB, s, h); }
static void shtitle(UiDrawList *dl, f32 x, f32 y, f32 h, u32 col, const char *s) { shtxt_face(dl, UI_FACE_TITLE, x, y, h, col, s); }
static f32 shtxt_w(const char *s, f32 h) { return ui_text_w_face(UI_FACE_TEXT, s, h); }
static f32 shtitle_w(const char *s, f32 h) { return ui_text_w_face(UI_FACE_TITLE, s, h); }

// --- palette --------------------------------------------------------------------------------------

// The palette the pages draw with: s_col (shell_colors.h), editable live. C_GOOD / C_BAD / the backgrounds stay fixed.
static ShellColors s_col;
static u32 shcol(const f32 c[4])
{
    return ui_rgba((u8)(c[0] * 255.0F + 0.5F), (u8)(c[1] * 255.0F + 0.5F), (u8)(c[2] * 255.0F + 0.5F), (u8)(c[3] * 255.0F + 0.5F));
}
#define C_PANEL shcol(s_col.panel)
#define C_FRAME shcol(s_col.stroke)
#define C_BTN shcol(s_col.btn)
#define C_BTN_FOCUS shcol(s_col.btn_focus)
#define C_BTN_OFF shcol(s_col.btn_off)
#define C_TEXT shcol(s_col.text)
#define C_DIM shcol(s_col.dim)
#define C_FAINT shcol(s_col.faint)
#define C_ACCENT shcol(s_col.stroke_focus)

static void rgba4(f32 *o, s32 r, s32 g, s32 b, s32 a) { o[0] = (f32)r / 255.0F, o[1] = (f32)g / 255.0F, o[2] = (f32)b / 255.0F, o[3] = (f32)a / 255.0F; }
void shell_colors_default(ShellColors *c)
{
    rgba4(c->panel, 22, 24, 36, 240);
    rgba4(c->stroke, 78, 82, 120, 255);
    rgba4(c->btn, 34, 37, 56, 255);
    rgba4(c->btn_focus, 60, 68, 110, 255);
    rgba4(c->btn_off, 24, 25, 34, 255);
    rgba4(c->text, 232, 232, 242, 255);
    rgba4(c->dim, 140, 142, 165, 255);
    rgba4(c->faint, 80, 82, 98, 255);
    rgba4(c->stroke_focus, 255, 214, 110, 255);
}
ShellColors *shell_colors(void) { return &s_col; }
static bool light_ui(void) { return s_col.panel[0] > 0.6F; }   // (a light palette: a pale panel)
#define C_BG (light_ui() ? ui_rgba(238, 240, 247, 255) : ui_rgba(12, 13, 20, 255))
#define C_DIM_BG (light_ui() ? ui_rgba(232, 234, 244, 205) : ui_rgba(6, 6, 12, 205))
#define C_GOOD (light_ui() ? ui_rgba(30, 140, 70, 255) : ui_rgba(110, 210, 130, 255))
#define C_BAD (light_ui() ? ui_rgba(200, 50, 40, 255) : ui_rgba(235, 110, 95, 255))

// --- widgets --------------------------------------------------------------------------------------

#define ICON_T 0.35F   // the controller icons
#define ART_T 0.3F   // the stroke of the icons and the games tiles (the default 0.7 is for buttons)

static void text_fit(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h_max, u32 col, const char *s)
{
    f32 h = h_max, tw = shtxt_w(s, 1.0F);
    if (tw * h > w && tw > 0.0F) h = w / tw;
    shtxt(dl, x, y + (h_max - h) * 0.5F, h, col, s);
}

// text_fit, centred in its width, in the subheading face (tab labels).
static void sub_fit_c(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h_max, u32 col, const char *s)
{
    f32 h = h_max, tw = shsub_w(s, 1.0F);
    if (tw * h > w && tw > 0.0F) h = w / tw;
    shsub(dl, x + (w - tw * h) * 0.5F, y + (h_max - h) * 0.5F, h, col, s);
}

// text_fit, centred in its width.
static void text_fit_c(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h_max, u32 col, const char *s)
{
    f32 h = h_max, tw = shtxt_w(s, 1.0F);
    if (tw * h > w && tw > 0.0F) h = w / tw;
    shtxt(dl, x + (w - tw * h) * 0.5F, y + (h_max - h) * 0.5F, h, col, s);
}

static void text_center(UiDrawList *dl, f32 cx, f32 y, f32 h, u32 col, const char *s)
{
    shtxt(dl, cx - shtxt_w(s, h) * 0.5F, y, h, col, s);
}

static bool hovered(const Shell *sh, UiRect r) { return ui_hit(r, sh->mx, sh->my); }

// A focus stop: its id, focused by the mouse passing over it. The mouse far from every stop hides the focus (the
// remembered one stays in sh->focus; a pad or key press brings it back).
static s32 stop(Shell *sh, UiRect r)
{
    s32 id = sh->nstops++;
    if (id >= 0 && id < SHELL_STOP_LABELS)   // (its rect: the driver's click:LABEL, side_fade's areas)
        sh->stop_rect[id][0] = r.x, sh->stop_rect[id][1] = r.y, sh->stop_rect[id][2] = r.w, sh->stop_rect[id][3] = r.h;
    if ((sh->mouse_moved || sh->clicked) && hovered(sh, r)) sh->focus = id, sh->focus_hidden = false;
    f32 dx = fmaxf(fmaxf(r.x - sh->mx, sh->mx - (r.x + r.w)), 0.0F), dy = fmaxf(fmaxf(r.y - sh->my, sh->my - (r.y + r.h)), 0.0F);
    f32 d = sqrtf(dx * dx + dy * dy);
    if (d < sh->near_d) sh->near_d = d;
    return id;
}
// Whether stop `id` shows and acts as focused.
static bool focused(const Shell *sh, s32 id) { return sh->focus == id && !sh->focus_hidden; }
// A stop with its label recorded for the frame (shell_drive finds stops by label).
static s32 stop_named(Shell *sh, UiRect r, const char *label)
{
    s32 id = stop(sh, r);
    if (id >= 0 && id < SHELL_STOP_LABELS && label) snprintf(sh->stop_label[id], SHELL_STOP_LABEL_LEN, "%s", label);
    return id;
}

static void frame_rect(UiDrawList *dl, UiRect r, u32 fill, u32 border)
{
    uidl_rect(dl, r.x, r.y, r.w, r.h, fill);
    uidl_border(dl, r.x, r.y, r.w, r.h, border);
}

// A button: clicked, or activated while focused.
// A button's shape as the wisp style fills it: the rectangle without its bottom right corner (cut, UI units; < 0.3: whole).
static void wisp_shape(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, f32 cut, u32 col)
{
    if (cut < 0.3F) {
        uidl_rect(dl, x, y, w, h, col);
        return;
    }
    uidl_rect(dl, x, y, w, h - cut, col);   // the body, then the cut corner's remainder as thin rows
    for (s32 j = 0; j < 6; j++) {
        f32 y0 = y + h - cut + cut * (f32)j / 6.0F;
        uidl_rect(dl, x, y0, w - cut * ((f32)j + 0.5F) / 6.0F, cut / 6.0F + 0.05F, col);
    }
}

// Under every button of the last frame, before any of them is drawn (so no button's shadow lands on another's label): a soft
// shadow past each edge and a dark backing in the button's shape, so the background's strands do not poke into the buttons.
static void wisp_backs(Shell *sh, UiDrawList *dl)
{
    if (!sh->wisp || !sh->open || sh->wisp_shade <= 0.0F || sh->wisp_screen != sh->screen) return;
    const u32 back = sh->wisp_back & 0x00FFFFFFu;
    const f32 sh1 = sh->wisp_shade > 1.0F ? 1.0F : sh->wisp_shade;
    for (s32 k = 3; k >= 1 && sh->wisp_shadow > 0.0F; k--) {   // all the shadows first, the widest layer under the others
        f32 g = sh->wisp_shadow * (f32)k / 3.0F;
        u32 ga = (u32)(255.0F * sh1 * 0.22F * (4.0F - (f32)k) / 3.0F + 0.5F);
        for (s32 i = 0; i < sh->nwisps; i++) {
            const ShellWisp *w = &sh->wisps[i];
            uidl_rect(dl, w->x - g, w->y - g, w->w + 2.0F * g, w->h + 2.0F * g, back | (ga << 24));
        }
    }
    for (s32 i = 0; i < sh->nwisps; i++) {
        const ShellWisp *w = &sh->wisps[i];
        f32 cut = sh->wisp_cut > 0.0F ? sh->wisp_cut : 0.0F;
        if (cut > 0.55F * w->h) cut = 0.55F * w->h;
        if (cut > 0.30F * w->w) cut = 0.30F * w->w;
        wisp_shape(dl, w->x, w->y, w->w, w->h, cut, back | ((u32)(255.0F * sh1 + 0.5F) << 24));
    }
}

static bool button(Shell *sh, UiDrawList *dl, UiRect r, const char *label, bool enabled)
{
    s32 id = stop_named(sh, r, label);
    bool foc = focused(sh, id);
    if (sh->wisp) {   // the app draws the outline; here only a translucent fill, and a record of where the button is
        u32 fill = !enabled ? C_BTN_OFF : foc ? C_BTN_FOCUS : C_BTN;
        u32 a = (u32)((f32)(fill >> 24) * sh->wisp_fill + 0.5F);
        u32 fc = (fill & 0x00FFFFFFu) | (a << 24);
        f32 cut = sh->wisp_cut > 0.0F ? sh->wisp_cut : 0.0F;
        if (cut > 0.55F * r.h) cut = 0.55F * r.h;
        if (cut > 0.30F * r.w) cut = 0.30F * r.w;
        wisp_shape(dl, r.x, r.y, r.w, r.h, cut, fc);
        if (sh->nwisps < (s32)(sizeof sh->wisps / sizeof sh->wisps[0]))
            sh->wisps[sh->nwisps++] = (ShellWisp){ r.x, r.y, r.w, r.h, !enabled ? 2 : foc ? 1 : 0, (u32)id + 1U };
    } else {
        frame_rect(dl, r, !enabled ? C_BTN_OFF : foc ? C_BTN_FOCUS : C_BTN, foc && enabled ? C_ACCENT : C_FRAME);
    }
    f32 h = r.h * 0.45F;
    if (h > 6.0F) h = 6.0F;
    f32 tw = shsub_w(label, h);   // buttons use the subheading face (2026-12-17)
    if (tw > r.w - 4.0F) h *= (r.w - 4.0F) / tw, tw = r.w - 4.0F;
    shsub(dl, r.x + (r.w - tw) * 0.5F, r.y + (r.h - h) * 0.5F, h, enabled ? C_TEXT : C_FAINT, label);
    const bool hit = enabled && ((sh->clicked && hovered(sh, r)) || (foc && sh->accept));
    if (hit) shell_sfx(sh, UISFX_CLICK);
    return hit;
}

// A row with a label and a value: -1/+1 when stepped (left/right while focused; a click or A is +1).
static s32 cycler(Shell *sh, UiDrawList *dl, UiRect r, const char *label, const char *value)
{
    s32 id = stop_named(sh, r, label);
    bool foc = focused(sh, id);
    frame_rect(dl, r, foc ? C_BTN_FOCUS : C_BTN, foc ? C_ACCENT : C_FRAME);
    f32 h = r.h * 0.5F > 4.0F ? 4.0F : r.h * 0.5F;
    text_fit(dl, r.x + 2.0F, r.y + (r.h - h) * 0.5F, r.w * 0.55F - 3.0F, h, C_DIM, label);
    char v[64];
    snprintf(v, sizeof v, "< %s >", value);
    text_fit(dl, r.x + r.w * 0.55F, r.y + (r.h - h) * 0.5F, r.w * 0.45F - 2.0F, h, foc ? C_ACCENT : C_TEXT, v);
    if (foc && sh->nav_dx) return shell_sfx(sh, UISFX_CLICK), sh->nav_dx;
    if ((sh->clicked && hovered(sh, r)) || (foc && sh->accept)) return shell_sfx(sh, UISFX_CLICK), 1;
    return 0;
}

// A percent slider: its label, a track and the value. A click on it or a drag started there sets the value from the
// mouse; left/right step 5 while it has the focus. True when the value changed.
// A slider. A row under 5 units tall is drawn bare (no frame); an empty label gives the track the whole row.
static bool slider(Shell *sh, UiDrawList *dl, UiRect r, const char *label, s32 *v)
{
    s32 id = stop_named(sh, r, label);
    bool foc = focused(sh, id);
    const bool bare = r.h < 5.0F;
    if (!bare) frame_rect(dl, r, foc ? C_BTN_FOCUS : C_BTN, foc ? C_ACCENT : C_FRAME);
    f32 h = r.h * 0.5F > 3.4F ? 3.4F : r.h * 0.5F;
    if (bare) h = r.h * 0.62F;
    const f32 lf = label[0] ? 0.3F : 0.0F, px = bare ? 0.0F : 2.0F;
    if (label[0]) text_fit(dl, r.x + px, r.y + (r.h - h) * 0.5F, r.w * lf - 3.0F, h, foc ? C_ACCENT : C_DIM, label);
    const f32 tx = r.x + r.w * lf, tw = r.w * (0.82F - lf), ty = r.y + r.h * 0.5F;
    s32 old = *v;
    if (sh->clicked && hovered(sh, r)) sh->drag = id, sh->focus = id;
    if (sh->drag == id && sh->mouse_down) *v = (s32)((sh->mx - tx) / tw * 100.0F + 0.5F);
    else if (foc && sh->nav_dx) *v += sh->nav_dx * 5;
    if (*v < 0) *v = 0;
    if (*v > 100) *v = 100;
    f32 k = (f32)*v / 100.0F;
    const f32 th = r.h < 5.0F ? 2.6F : 4.0F;
    uidl_rect(dl, tx, ty - 0.3F, tw, 0.6F, C_FRAME);
    uidl_rect(dl, tx, ty - 0.3F, tw * k, 0.6F, foc ? C_ACCENT : C_TEXT);
    uidl_rect(dl, tx + tw * k - 0.5F, ty - th * 0.5F, 1.0F, th, foc ? C_ACCENT : C_TEXT);
    char t[8];
    snprintf(t, sizeof t, "%d", (int)*v);
    text_fit(dl, tx + tw + 2.0F, r.y + (r.h - h) * 0.5F, r.x + r.w - tx - tw - 2.0F - px, h, foc ? C_ACCENT : C_TEXT, t);
    return *v != old;
}

// A one-line text field: a click or A starts typing (the app turns SDL's text input on while
// Shell.editing >= 0), Enter / A / Esc ends it.
static void textfield_mask(Shell *sh, UiDrawList *dl, UiRect r, const char *label, char *buf, size_t cap, bool mask, bool show_label)
{
    s32 id = stop_named(sh, r, label);
    bool foc = focused(sh, id), editing = sh->editing == id;
    if (editing) {
        size_t n = strlen(buf);
        for (s32 i = 0; i < sh->backspace && n > 0; i++) buf[--n] = 0;
        for (const char *t = sh->typed; *t && n + 1 < cap; t++)
            if ((unsigned char)*t >= 32 && (unsigned char)*t < 127) buf[n++] = *t, buf[n] = 0;
        if (sh->enter || (sh->clicked && !hovered(sh, r))) sh->editing = -1, editing = false;
    } else if ((sh->clicked && hovered(sh, r)) || (foc && sh->accept)) {
        sh->editing = id, editing = true;
    }
    frame_rect(dl, r, editing ? ui_rgba(40, 44, 70, 255) : foc ? C_BTN_FOCUS : C_BTN, editing ? C_ACCENT : foc ? C_ACCENT : C_FRAME);
    f32 h = 4.0F;
    if (show_label) shtxt(dl, r.x, r.y - h - 1.0F, 3.0F, C_DIM, label);   // (above the field; the settings page puts its own beside it)
    char shown[160];
    char stars[64];
    size_t ns = strlen(buf) < sizeof stars - 1 ? strlen(buf) : sizeof stars - 1;
    memset(stars, '*', ns), stars[ns] = 0;
    snprintf(shown, sizeof shown, "%s%s", mask ? stars : buf, editing && (sh->now_ns / 400000000ull) % 2u == 0 ? "_" : "");
    text_fit(dl, r.x + 2.0F, r.y + (r.h - h) * 0.5F, r.w - 4.0F, h, C_TEXT, shown);
}

static void textfield(Shell *sh, UiDrawList *dl, UiRect r, const char *label, char *buf, size_t cap)
{
    textfield_mask(sh, dl, r, label, buf, cap, false, true);
}

// --- the widgets for pages in other files (shellw.h) ------------------------------------------------

u32 shw_col(s32 which)
{
    switch (which) {
    case SHW_PANEL: return C_PANEL;
    case SHW_FRAME: return C_FRAME;
    case SHW_BTN: return C_BTN;
    case SHW_BTN_FOCUS: return C_BTN_FOCUS;
    case SHW_BTN_OFF: return C_BTN_OFF;
    case SHW_DIM: return C_DIM;
    case SHW_FAINT: return C_FAINT;
    case SHW_ACCENT: return C_ACCENT;
    case SHW_GOOD: return C_GOOD;
    case SHW_BAD: return C_BAD;
    default: return C_TEXT;
    }
}
void shw_text(UiDrawList *dl, f32 x, f32 y, f32 h, u32 col, const char *s) { shtxt(dl, x, y, h, col, s); }
void shw_text_fit(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h_max, u32 col, const char *s) { text_fit(dl, x, y, w, h_max, col, s); }
void shw_sub(UiDrawList *dl, f32 x, f32 y, f32 h, u32 col, const char *s) { shsub(dl, x, y, h, col, s); }
f32 shw_sub_w(const char *s, f32 h) { return shsub_w(s, h); }
void shw_title(UiDrawList *dl, f32 x, f32 y, f32 h, u32 col, const char *s) { shtitle(dl, x, y, h, col, s); }
f32 shw_title_w(const char *s, f32 h) { return shtitle_w(s, h); }
f32 shw_text_w(const char *s, f32 h) { return shtxt_w(s, h); }
void shw_frame(UiDrawList *dl, UiRect r, u32 fill, u32 border) { frame_rect(dl, r, fill, border); }
s32 shw_stop(Shell *sh, UiRect r, const char *label) { return stop_named(sh, r, label); }
bool shw_focused(const Shell *sh, s32 id) { return focused(sh, id); }
bool shw_hovered(const Shell *sh, UiRect r) { return hovered(sh, r); }
bool shw_clicked(const Shell *sh, UiRect r) { return sh->clicked && hovered(sh, r); }
bool shw_button(Shell *sh, UiDrawList *dl, UiRect r, const char *label, bool enabled) { return button(sh, dl, r, label, enabled); }
s32 shw_cycler(Shell *sh, UiDrawList *dl, UiRect r, const char *label, const char *value) { return cycler(sh, dl, r, label, value); }
void shw_textfield(Shell *sh, UiDrawList *dl, UiRect r, const char *label, char *buf, size_t cap) { textfield(sh, dl, r, label, buf, cap); }
void shw_password(Shell *sh, UiDrawList *dl, UiRect r, const char *label, char *buf, size_t cap) { textfield_mask(sh, dl, r, label, buf, cap, true, true); }
static void theme_cycler(Shell *sh, const ShellSession *ss, UiDrawList *dl, UiRect r);
static void wrapped(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 col, const char *s, s32 max);
void shw_theme_cycler(Shell *sh, const ShellSession *ss, UiDrawList *dl, UiRect r) { theme_cycler(sh, ss, dl, r); }
void shw_wrapped(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 col, const char *s, s32 max) { wrapped(dl, x, y, w, h, col, s, max); }

// --- the devices ----------------------------------------------------------------------------------

// The devices the shell shows: the connected ones (input.h), or with the debug panel's / $SM_FAKE_DEVICES' made-up ones that mix
// (GameCube controllers on adapter 1's ports, then adapter 2's; generic pads; PlayStation pads; a keyboard), each at its position.
static s32 shell_devices(const Shell *sh, InputDevice *dev, s32 cap)
{
    const FakeDevices *fk = &sh->fake;
    if (!fk->on) return input_devices(dev, cap);
    s32 n = 0;
    for (s32 i = 0; i < fk->gc && i < 8 && n < cap; i++) dev[n] = (InputDevice){ INPUT_DEV_PAD, n, i & 3, -1, "FAKE GAMECUBE", ctlpos_gc(i / 4, i & 3) }, n++;
    for (s32 i = 0; i < fk->pad && n < cap; i++) dev[n] = (InputDevice){ INPUT_DEV_PAD, n, -1, -1, "FAKE PRO CONTROLLER", ctlpos_pad(i) }, n++;
    for (s32 i = 0; i < fk->ps && n < cap; i++) dev[n] = (InputDevice){ INPUT_DEV_PAD, n, -1, -1, "FAKE DUALSENSE", ctlpos_pad(fk->pad + i) }, n++;
    if (fk->keys && n < cap) dev[n] = (InputDevice){ INPUT_DEV_KEYBOARD, 0, -1, -1, "FAKE KEYBOARD", ctlpos_keys(0) }, n++;
    return n;
}

// The device page on a device: its position's edit session (ctlscreen.h) begins. `mouse`: opened with a click (a pad is for the
// live display then: shellcap.h).
static void open_device(Shell *sh, const InputDevice *d, bool mouse)
{
    sh->dev_pos = d->pos, sh->dev_kind = d->kind, sh->dev_index = d->index;
    shell_open(sh, SHELL_DEVICE);
    ctledit_begin(sh, d->pos, ctlpos_type(d->pos));
    if (mouse && d->kind == INPUT_DEV_PAD) shellcap_event(&sh->cap, SHCAP_OPEN_MOUSE);
}

// The device page on a position (the name list's "+"), with the name entry open.
static void open_device_naming(Shell *sh, CtlPos pos)
{
    InputDevice d[16];
    const s32 n = shell_devices(sh, d, 16);
    for (s32 i = 0; i < n; i++)
        if (ctlpos_eq(d[i].pos, pos)) {
            open_device(sh, &d[i], false);
            ctledit_new_name(sh);
            return;
        }
}

void shell_names_popup(Shell *sh, CtlPos pos, UiRect anchor, bool up)
{
    char names[CTLN_MAX][CTLN_LEN];
    if (!ctlnames_list(sh, names, CTLN_MAX)) {   // (no names yet: straight to the device page to make one)
        open_device_naming(sh, pos);
        return;
    }
    sh->npop = true, sh->npop_pos = pos, sh->npop_up = up;
    sh->npop_rect[0] = anchor.x, sh->npop_rect[1] = anchor.y, sh->npop_rect[2] = anchor.w, sh->npop_rect[3] = anchor.h;
    const char *cur = ctlpos_name(&sh->ls->names, pos);
    const s32 n = ctlnames_list(sh, names, CTLN_MAX);
    sh->npop_row = 0;
    for (s32 i = 0; i < n; i++)
        if (!strcmp(names[i], cur)) sh->npop_row = 1 + i;   // (the focus starts on the name it has)
}

typedef struct NpopHeld { bool clicked, accept, back, enter; s32 nav_dy, nav_dx, page; } NpopHeld;

// The list: "-", the names, "+", one row each, over the page (which got none of this frame's input: npop_hold).
static void names_popup(Shell *sh, const NpopHeld *h, UiDrawList *dl)
{
    char names[CTLN_MAX][CTLN_LEN];
    const s32 n = ctlnames_list(sh, names, CTLN_MAX), rows = n + 2;
    const f32 rh = 5.4F, w = sh->npop_rect[2] > 16.0F ? sh->npop_rect[2] : 16.0F;
    const f32 x = sh->npop_rect[0] + (sh->npop_rect[2] - w) * 0.5F;
    const f32 top = sh->npop_up ? sh->npop_rect[1] - 1.0F - rh * (f32)rows : sh->npop_rect[1] + sh->npop_rect[3] + 1.0F;
    const f32 y0 = top < 2.0F ? 2.0F : top;
    sh->npop_row = ((sh->npop_row + h->nav_dy) % rows + rows) % rows;
    frame_rect(dl, (UiRect){ x - 0.8F, y0 - 0.8F, w + 1.6F, rh * (f32)rows + 1.6F }, C_PANEL, C_ACCENT);
    const char *cur = ctlpos_name(&sh->ls->names, sh->npop_pos);
    s32 picked = -1;
    for (s32 r = 0; r < rows; r++) {
        const UiRect b = { x, y0 + rh * (f32)r, w, rh - 0.4F };
        char lab[SHELL_STOP_LABEL_LEN];
        const char *t = r == 0 ? "-" : r == rows - 1 ? "+" : names[r - 1];
        snprintf(lab, sizeof lab, "NAME %s", t);
        const s32 id = stop_named(sh, b, lab);
        if (r == sh->npop_row) sh->focus = id, sh->focus_hidden = false;   // (the list holds the focus)
        const bool foc = r == sh->npop_row, on = r > 0 && r < rows - 1 && !strcmp(t, cur);
        if (hovered(sh, b) && sh->mouse_moved) sh->npop_row = r;
        uidl_rect(dl, b.x, b.y, b.w, b.h, foc ? C_BTN_FOCUS : C_BTN);
        if (on) uidl_rect(dl, b.x, b.y, 0.8F, b.h, C_ACCENT);
        text_center(dl, b.x + b.w * 0.5F, b.y + (b.h - 3.2F) * 0.5F, 3.2F, foc ? C_ACCENT : r == 0 || r == rows - 1 ? C_DIM : C_TEXT, t);
        if ((h->clicked && hovered(sh, b)) || (foc && (h->accept || h->enter))) picked = r;
    }
    const bool outside = h->clicked && picked < 0;
    if (picked == 0) ctlnames_assign(sh, sh->npop_pos, NULL);
    else if (picked > 0 && picked < rows - 1) ctlnames_assign(sh, sh->npop_pos, names[picked - 1]);
    if (picked >= 0 || outside || h->back) {
        sh->npop = false;
        if (picked >= 0) shell_sfx(sh, UISFX_CLICK);
        else shell_sfx(sh, UISFX_BACK);
        if (picked == rows - 1) open_device_naming(sh, sh->npop_pos);
    }
}

// --- API ------------------------------------------------------------------------------------------

void shell_init(Shell *sh, LocalSettings *ls)
{
    shell_colors_default(&s_col);
    memset(sh, 0, sizeof *sh);
    sh->ls = ls;
    sh->editing = -1;
    sh->show_panels = true;
    sh->debug_games = (1u << 5) - 1u;   // (every game: MGAME_COUNT)
    {   // $SM_FAKE_DEVICES="gc,pad,ps,keys" counts (development: the devices strip in a headless screenshot)
        const char *e = SDL_getenv("SM_FAKE_DEVICES");
        if (e) { s32 g = 0, pd = 0, ps = 0, k = 0; sscanf(e, "%d,%d,%d,%d", &g, &pd, &ps, &k); sh->fake.on = true, sh->fake.gc = g, sh->fake.pad = pd, sh->fake.ps = ps, sh->fake.keys = k != 0; }
    }   // the devices strip and the volume sliders on HOME (the debug panel can hide them)
    {   // $SM_SHELL_DEBUG=1: the developer's entries on HOME and the settings' DEBUG tab
        const char *e = SDL_getenv("SM_SHELL_DEBUG");
        sh->debug = e && e[0] && strcmp(e, "0") != 0;
    }
    sh->drag = -1;
    sh->bind_action = -1;
    sh->key_captured = -1;
    sh->np = (FakeNowPlaying){ false, 0, "DREAM LAND", "HIROKAZU ANDO", 3 };
    sh->conn.players = ls->room_players;
    snprintf(sh->host_port, sizeof sh->host_port, "%d", (int)ls->host_port);
    sh->kick_slot = -1;
}

void shell_sfx(Shell *sh, UiSfxEvent e)
{
    if (e > (UiSfxEvent)sh->sfx_ev) sh->sfx_ev = (u8)e;
}

UiSfxEvent shell_sfx_take(Shell *sh)
{
    const UiSfxEvent e = (UiSfxEvent)sh->sfx_out;
    sh->sfx_out = UISFX_NONE;
    return e;
}

// How deep a screen sits in the shell's page tree (HOME the root): a change to a lower one is backing out, to the same or a higher one a
// button pressed.
static s32 screen_depth(ShellScreen s)
{
    switch (s) {
    case SHELL_HOME: return 0;
    case SHELL_HOSTROOM: case SHELL_JOINROOM: return 2;
    case SHELL_CONTROLS: return 3;   // (from a device's page)
    default: return 1;
    }
}

static void leave_page(Shell *sh)
{
    if (sh->settings.dirty) {
        settings_save(sh->ls);
        sh->settings.dirty = false;
    }
    sh->editing = -1;
    sh->bind_action = -1;
    shellcap_event(&sh->cap, SHCAP_LEAVE);
}

void shell_open(Shell *sh, ShellScreen screen)
{
    static struct { ShellScreen screen; s32 focus; } trail[16];   // the way here, for going back
    static int depth;
    if (!sh->open) depth = 0, sh->focus = 0;
    else if (sh->screen != screen) {
        int i = depth;
        while (i > 0 && trail[i - 1].screen != screen) i--;
        if (i > 0) depth = i - 1, sh->focus = trail[depth].focus;
        else {
            if (depth < 16) trail[depth].screen = sh->screen, trail[depth].focus = sh->focus, depth++;
            sh->focus = 0;
        }
    }
    leave_page(sh);
    sh->open = true;
    sh->screen = screen;
    sh->scroll = 0;
}

void shell_close(Shell *sh)
{
    leave_page(sh);
    sh->open = false;
    sh->screen = SHELL_HOME;
}

void shell_message(Shell *sh, const char *msg)
{
    snprintf(sh->message, sizeof sh->message, "%s", msg ? msg : "");
    sh->message_ns = sh->now_ns;
}

void shell_fail(Shell *sh, const char *msg)
{
    const ShellScreen back = sh->conn_from == SHELL_HOSTROOM || sh->conn_from == SHELL_JOINROOM ? sh->conn_from : SHELL_ONLINE;
    shell_open(sh, back);
    snprintf(sh->fail, sizeof sh->fail, "%s", msg && msg[0] ? msg : "the connection ended");
}

bool shell_pad_captured(const Shell *sh) { return sh->open && sh->screen == SHELL_DEVICE && sh->cap.on; }

void shell_nav_start(Shell *sh)
{
    if (sh->open && sh->screen == SHELL_DEVICE) sh->pad_start = true;
}

void shell_nav_page(Shell *sh, s32 page, bool alt)
{
    if (!sh->open || shell_pad_captured(sh)) return;
    if (page) sh->page = page > 0 ? 1 : -1;
    sh->alt |= alt;
}

static bool label_eq(const char *a, const char *b, size_t bn)
{
    size_t i = 0;
    for (; i < bn && a[i]; i++) {
        char x = a[i], y = b[i];
        if (x >= 'a' && x <= 'z') x = (char)(x - 32);
        if (y >= 'a' && y <= 'z') y = (char)(y - 32);
        if (x != y) return false;
    }
    return i == bn && !a[i];
}

// The stop drawn last frame with that label (the first), -1 none.
static s32 find_label(const Shell *sh, const char *label, size_t n)
{
    for (s32 i = 0; i < sh->prev_nstops && i < SHELL_STOP_LABELS; i++)
        if (label_eq(sh->stop_label[i], label, n)) return i;
    return -1;
}

bool shell_drive(Shell *sh, const char *st)
{
    if (st && !strncmp(st, "open:", 5)) {   // (the one step that works on a closed shell)
        static const struct { const char *name; ShellScreen s; } k[] = {
            { "home", SHELL_HOME }, { "online", SHELL_ONLINE }, { "host", SHELL_HOSTROOM }, { "join", SHELL_JOINROOM },
            { "room", SHELL_ROOM },
        };
        // open:device (the first pad: with $SM_FAKE_DEVICES a made-up one), open:keyboard (its left half), open:device:POSITION
        // (a position's key, ctlpos.h: gamepad.2, gamecube.1.3, keyboard.1)
        if (!strncmp(st + 5, "device", 6) || !strcmp(st + 5, "keyboard")) {
            InputDevice d[16];
            const s32 n = shell_devices(sh, d, 16);
            CtlPos want = { 0 };
            if (!strcmp(st + 5, "keyboard")) want = ctlpos_keys(0);
            else if (st[11] == ':' && !ctlpos_parse(st + 12, &want)) return false;
            for (s32 i = 0; i < n; i++)
                if (ctlpos_valid(want) ? ctlpos_eq(d[i].pos, want) : d[i].kind == INPUT_DEV_PAD) {
                    open_device(sh, &d[i], false);
                    return true;
                }
            return false;
        }
        for (size_t i = 0; i < sizeof k / sizeof k[0]; i++)
            if (!strcmp(st + 5, k[i].name)) {
                shell_open(sh, k[i].s);
                return true;
            }
        return false;
    }
    if (!sh->open || !st) return false;
    if (!strcmp(st, "up")) sh->nav_dy--;
    else if (!strcmp(st, "down")) sh->nav_dy++;
    else if (!strcmp(st, "left")) sh->nav_dx = -1;
    else if (!strcmp(st, "right")) sh->nav_dx = 1;
    else if (!strcmp(st, "a")) sh->accept = true;
    else if (!strcmp(st, "b")) sh->back = true;
    else if (!strcmp(st, "esc")) {   // (the Escape key: ends a field's typing, else a back)
        if (sh->editing >= 0) sh->enter = sh->esc = true;
        else sh->back = true;
    }
    else if (!strcmp(st, "alt")) sh->alt = true;
    else if (!strncmp(st, "pad:", 4)) {   // pad:up|down|left|right|a|b|start|l|r|west: a pad's button, through the entry the app's pads use
        const char *b = st + 4;
        shell_nav(sh, !strcmp(b, "up") ? -1 : !strcmp(b, "down") ? 1 : 0, !strcmp(b, "left") ? -1 : !strcmp(b, "right") ? 1 : 0, !strcmp(b, "a"), !strcmp(b, "b"));
        if (!strcmp(b, "start")) shell_nav_start(sh);
        if (!strcmp(b, "l") || !strcmp(b, "r") || !strcmp(b, "west")) shell_nav_page(sh, !strcmp(b, "l") ? -1 : !strcmp(b, "r") ? 1 : 0, !strcmp(b, "west"));
    }
    else if (!strcmp(st, "expect:captured") || !strcmp(st, "expect:free")) return shell_pad_captured(sh) == (st[7] == 'c');   // (a failed expectation is a step that did nothing)
    else if (!strcmp(st, "pgup")) sh->page = -1;
    else if (!strcmp(st, "pgdn")) sh->page = 1;
    else if (!strcmp(st, "enter")) sh->enter = true;
    else if (!strncmp(st, "type:", 5)) snprintf(sh->typed, sizeof sh->typed, "%s", st + 5);
    else if (!strncmp(st, "bs:", 3)) sh->backspace += atoi(st + 3);
    else if (!strncmp(st, "click:", 6) || !strncmp(st, "hover:", 6)) {
        const s32 id = find_label(sh, st + 6, strlen(st + 6));
        if (id < 0) return false;
        const f32 *r = sh->stop_rect[id];
        sh->mx = r[0] + r[2] * 0.5F, sh->my = r[1] + r[3] * 0.5F;
        sh->mouse_moved = true;
        sh->clicked = st[0] == 'c';
    }
    else if (!strncmp(st, "press:", 6) || !strncmp(st, "focus:", 6) || !strncmp(st, "step:", 5)) {
        const bool step = st[0] == 's';
        const char *l = st + (step ? 5 : 6), *colon = step ? strrchr(l, ':') : NULL;
        if (step && !colon) return false;
        const s32 id = find_label(sh, l, colon ? (size_t)(colon - l) : strlen(l));
        if (id < 0) return false;
        sh->focus = id, sh->focus_hidden = false;
        if (st[0] == 'p') sh->accept = true;
        if (step) sh->nav_dx = atoi(colon + 1) < 0 ? -1 : 1;
    } else return false;
    return true;
}

void shell_nav(Shell *sh, s32 dy, s32 dx, bool accept, bool back)
{
    if (!sh->open || shell_pad_captured(sh)) return;
    sh->nav_dy += dy;
    if (dx) sh->nav_dx = dx;
    sh->accept |= accept;
    sh->back |= back;
}

bool shell_event(Shell *sh, const SDL_Event *ev, f32 win_w, f32 win_h, const f32 vis[4])
{
    switch (ev->type) {
    case SDL_EVENT_MOUSE_MOTION:
        sh->mx = vis[0] + ev->motion.x / (win_w > 0.0F ? win_w : 1.0F) * (vis[2] - vis[0]);
        sh->my = vis[1] + ev->motion.y / (win_h > 0.0F ? win_h : 1.0F) * (vis[3] - vis[1]);
        sh->mouse_moved = true;
        sh->hint_until_ns = sh->now_ns + 2000000000ull;
        return sh->open;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        sh->mx = vis[0] + ev->button.x / (win_w > 0.0F ? win_w : 1.0F) * (vis[2] - vis[0]);
        sh->my = vis[1] + ev->button.y / (win_h > 0.0F ? win_h : 1.0F) * (vis[3] - vis[1]);
        if (ev->button.button == SDL_BUTTON_LEFT) sh->clicked = sh->mouse_down = true;
        sh->hint_until_ns = sh->now_ns + 2000000000ull;
        return sh->open;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (ev->button.button == SDL_BUTTON_LEFT) sh->mouse_down = false, sh->drag = -1;
        return sh->open;
    case SDL_EVENT_MOUSE_WHEEL:
        if (ev->wheel.y > 0) sh->wheel_up = true;
        if (ev->wheel.y < 0) sh->wheel_down = true;
        return sh->open;
    case SDL_EVENT_TEXT_INPUT:
        if (!sh->open || sh->editing < 0) return false;
        {
            size_t n = strlen(sh->typed);
            snprintf(sh->typed + n, sizeof sh->typed - n, "%s", ev->text.text);
        }
        return true;
    case SDL_EVENT_KEY_DOWN: {
        if (!sh->open) return false;
        SDL_Scancode sc = ev->key.scancode;
        if (sh->bind_action >= 0) { // the device screen waits for a key: any key but Esc is it
            if (sc == SDL_SCANCODE_ESCAPE) sh->bind_action = -1;
            else sh->key_captured = (s32)sc;
            return true;
        }
        if (sh->editing >= 0) {
            if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_TAB)
                sh->enter = true;
            if (sc == SDL_SCANCODE_ESCAPE) sh->esc = true;   // (a dialog over a field may take it as a close: ctlscreen.h's name entry)
            else if (sc == SDL_SCANCODE_BACKSPACE) sh->backspace++;
            return true;
        }
        switch (sc) {
        case SDL_SCANCODE_UP: sh->nav_dy--; break;
        case SDL_SCANCODE_DOWN: sh->nav_dy++; break;
        case SDL_SCANCODE_TAB: sh->nav_dy += (ev->key.mod & SDL_KMOD_SHIFT) ? -1 : 1; break;
        case SDL_SCANCODE_LEFT: sh->nav_dx = -1; break;
        case SDL_SCANCODE_RIGHT: sh->nav_dx = 1; break;
        case SDL_SCANCODE_J: sh->accept = true; break;
        case SDL_SCANCODE_K: sh->back = true; break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_SPACE: sh->accept = true; break;
        case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: sh->back = true; break;
        case SDL_SCANCODE_PAGEUP: case SDL_SCANCODE_Q: sh->page = -1, sh->key = (s32)sc; break;
        case SDL_SCANCODE_PAGEDOWN: case SDL_SCANCODE_E: sh->page = 1, sh->key = (s32)sc; break;
        case SDL_SCANCODE_DELETE: sh->alt = true; break;
        default: sh->key = (s32)sc; break;
        }
        return true;
    }
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_TEXT_EDITING:
        return sh->open;
    default: return false;
    }
}

// The room's first theme (the host's pick, research/ui/party_flow.md): a cycler over this machine's themes,
// kept in LocalSettings.theme by name.
static void theme_cycler(Shell *sh, const ShellSession *ss, UiDrawList *dl, UiRect r)
{
    if (!ss->nthemes) return;
    s32 at = 0;
    for (s32 i = 0; i < ss->nthemes; i++)
        if (!strcmp(ss->themes[i], sh->ls->theme)) at = i;
    s32 d = cycler(sh, dl, r, "THEME", ss->themes[at]);
    if (!d) return;
    at = (at + d + ss->nthemes) % ss->nthemes;
    snprintf(sh->ls->theme, sizeof sh->ls->theme, "%s", ss->themes[at]);
    sh->settings.dirty = true;
}

// --- pages ----------------------------------------------------------------------------------------

static const char *state_word(LibraryState s)
{
    switch (s) {
    case LIB_READY: return "READY";
    case LIB_FOUND: return "FOUND";
    case LIB_BUSY: return "IMPORTING";
    case LIB_FAILED: return "FAILED";
    default: return "MISSING";
    }
}

static u32 state_color(LibraryState s)
{
    return s == LIB_READY ? C_GOOD : s == LIB_FAILED ? C_BAD : s == LIB_BUSY ? C_ACCENT : s == LIB_FOUND ? C_DIM : C_FAINT;
}

// What each game's image can be, by ManifestGame (the drop target takes these; the hint says which).
static const char *game_formats(s32 game)
{
    static const char *const f[] = { ".Z64 .V64 .N64", ".ISO", "EXTRACTED FOLDER", ".WUA", "ROMFS FOLDER" };   // (Brawl: the folder holding sys/ and files/)
    return game >= 0 && game < (s32)(sizeof f / sizeof f[0]) ? f[game] : "";
}

#define MEDIA_T 0.75F   // the media's stroke: half of each drawing is cut off, so it is drawn heavier than the icons' 0.3
#define MEDIA_A 0.3F    // the media's opacity while a game isn't ready: a backdrop to the card's text
#define MEDIA_READY_A 0.9F   // a ready game's medium, in its colour (the player, 2026-12-21)
// A line clipped to a rectangle (the media graphics run off their tile's right edge).
static void cline(UiDrawList *dl, UiRect c, f32 x0, f32 y0, f32 x1, f32 y1, u32 col)
{
    f32 t0 = 0.0F, t1 = 1.0F, dx = x1 - x0, dy = y1 - y0;
    const f32 p[4] = { -dx, dx, -dy, dy }, q[4] = { x0 - c.x, c.x + c.w - x0, y0 - c.y, c.y + c.h - y0 };
    for (s32 i = 0; i < 4; i++) {
        if (p[i] == 0.0F) { if (q[i] < 0.0F) return; continue; }
        f32 t = q[i] / p[i];
        if (p[i] < 0.0F) { if (t > t1) return; if (t > t0) t0 = t; }
        else { if (t < t0) return; if (t < t1) t1 = t; }
    }
    uidl_line_w(dl, x0 + t0 * dx, y0 + t0 * dy, x0 + t1 * dx, y0 + t1 * dy, col, MEDIA_T);
}

static void carc(UiDrawList *dl, UiRect c, f32 cx, f32 cy, f32 r, f32 a0, f32 a1, s32 n, u32 col)
{
    for (s32 i = 0; i < n; i++) {
        f32 u0 = a0 + (a1 - a0) * (f32)i / (f32)n, u1 = a0 + (a1 - a0) * (f32)(i + 1) / (f32)n;
        cline(dl, c, cx + r * cosf(u0), cy + r * sinf(u0), cx + r * cosf(u1), cy + r * sinf(u1), col);
    }
}

// A filled rectangle clipped to the tile (the media's distinguishing details).
static void cfill(UiDrawList *dl, UiRect c, f32 x, f32 y, f32 w, f32 h, u32 col)
{
    const f32 x0 = fmaxf(x, c.x), y0 = fmaxf(y, c.y), x1 = fminf(x + w, c.x + c.w), y1 = fminf(y + h, c.y + c.h);
    if (x1 > x0 && y1 > y0) uidl_rect(dl, x0, y0, x1 - x0, y1 - y0, col);
}

// A rounded rectangle outline: straight sides and quarter-circle corners of radius r.
static void crrect(UiDrawList *dl, UiRect c, f32 x, f32 y, f32 w, f32 h, f32 r, u32 col)
{
    cline(dl, c, x + r, y, x + w - r, y, col), cline(dl, c, x + r, y + h, x + w - r, y + h, col);
    cline(dl, c, x, y + r, x, y + h - r, col), cline(dl, c, x + w, y + r, x + w, y + h - r, col);
    carc(dl, c, x + r, y + r, r, 3.14159F, 4.71239F, 4, col), carc(dl, c, x + w - r, y + r, r, 4.71239F, 6.28318F, 4, col);
    carc(dl, c, x + w - r, y + h - r, r, 0.0F, 1.5708F, 4, col), carc(dl, c, x + r, y + h - r, r, 1.5708F, 3.14159F, 4, col);
}

// The physical media, all at one scale and clipped to the card; each drawing is centred on the card's RIGHT edge (cx), so its left half
// shows. Real sizes (FRONTEND "The games page"): the 12 cm Wii and Wii U discs are the tallest, the GameCube's mini disc is 8 cm, the
// N64 Game Pak 11.6 x 7.66 cm (as wide as a disc, nearly as tall as the mini disc), the Switch card 2.1 x 3.1 cm. `k` is UI units to
// the cm. Proportions inside each shape are measured off photographs (plain shapes only, no printing): fractions below are of the
// body's width, height or disc radius. The whole drawing is one layer (uidl_layer): anti-aliased, opaque where strokes cross.
enum { MEDIA_N64, MEDIA_GCDISC, MEDIA_DISC, MEDIA_WIIU, MEDIA_SWITCH };
static void media_draw(UiDrawList *dl, UiRect c, s32 kind, f32 cx, f32 cy, f32 k, u32 col)
{
    const s32 c0 = dl->count;
    if (kind == MEDIA_N64) {   // 11.6 x 7.66 cm (1.51 : 1); a shallow arched top, a wing each side (0.2 w), the label 0.26-0.75 w
        k *= 0.85F;   // (drawn at 85 %: at true scale it crowded its card; 2026-12-20)
        const f32 w = 11.6F * k, h = 7.66F * k, x = cx - w * 0.5F, y = cy - h * 0.5F;
        const f32 wl = x + 0.2F * w, wr = x + 0.8F * w, wy = y + 0.05F * h;   // (the wing seams, and the wing tops' height)
        cline(dl, c, x, y + h, x + w, y + h, col);
        cline(dl, c, x, y + h, x, y + 0.14F * h, col), cline(dl, c, x + w, y + h, x + w, y + 0.14F * h, col);
        cline(dl, c, x, y + 0.14F * h, wl, wy, col), cline(dl, c, x + w, y + 0.14F * h, wr, wy, col);
        cline(dl, c, wl, wy, wl, y + h, col), cline(dl, c, wr, wy, wr, y + h, col);
        cline(dl, c, wl, y + 0.04F * h, wl, wy, col), cline(dl, c, wr, y + 0.04F * h, wr, wy, col);
        {   // (the arch: 0.04 h of rise over 0.6 w)
            const f32 ch = 0.6F * w, sag = 0.04F * h, R = (ch * ch * 0.25F + sag * sag) / (2.0F * sag), half = asinf(ch * 0.5F / R);
            carc(dl, c, x + 0.5F * w, y + R, R, 4.71239F - half, 4.71239F + half, 10, col);
        }
        cline(dl, c, x, y + 0.7F * h, x + 0.1F * w, y + 0.7F * h, col), cline(dl, c, x + 0.1F * w, y + 0.7F * h, x + 0.1F * w, y + h, col);
        cline(dl, c, x + w, y + 0.7F * h, x + 0.9F * w, y + 0.7F * h, col), cline(dl, c, x + 0.9F * w, y + 0.7F * h, x + 0.9F * w, y + h, col);
        crrect(dl, c, x + 0.26F * w, y + 0.09F * h, 0.49F * w, 0.83F * h, 0.1F * k, col);
        cfill(dl, c, x + 0.9F * w - 0.12F * k, y + 0.2F * h, 0.24F * k, 0.42F * h, col);   // the highlight: a vertical bar down the right wing
    } else if (kind == MEDIA_SWITCH) {   // 2.1 x 3.1 cm: rounded corners, the label inset 0.08 w, the logo bar its top 0.17 h
        const f32 w = 2.1F * k, h = 3.1F * k, x = cx - w * 0.5F, y = cy - h * 0.5F;
        crrect(dl, c, x, y, w, h, 0.2F * k, col);
        crrect(dl, c, x + 0.085F * w, y + 0.067F * h, 0.83F * w, 0.70F * h, 0.08F * k, col);
        cfill(dl, c, x + 0.085F * w, y + 0.067F * h, 0.83F * w, 0.17F * h, col);   // the logo bar
        cline(dl, c, x + 0.4F * w, y + 0.91F * h, x + 0.5F * w, y + 0.94F * h, col), cline(dl, c, x + 0.5F * w, y + 0.94F * h, x + 0.6F * w, y + 0.91F * h, col);
    } else {   // a disc centred on the card's right edge: 8 cm (GameCube) or 12 cm
        const f32 R = (kind == MEDIA_GCDISC ? 4.0F : 6.0F) * k;
        const f32 hub = kind == MEDIA_GCDISC ? 0.32F : 0.20F;   // (the hub's radius, of R; the Wii U's drawn as the Wii's, 2026-12-20)
        // (the Wii U's inner ring is the Wii's rim, its own rim 1/0.94 outside it: the disc reads slightly bigger, its hole the Wii's; 2026-12-20)
        carc(dl, c, cx, cy, kind == MEDIA_WIIU ? R / 0.94F : R, 0.0F, 6.28318F, 96, col);
        carc(dl, c, cx, cy, R * hub, 0.0F, 6.28318F, 40, col);
        carc(dl, c, cx, cy, R * hub * (kind == MEDIA_GCDISC ? 0.35F : 0.55F), 0.0F, 6.28318F, 24, col);
        if (kind == MEDIA_GCDISC) {   // the strip below 0.24 R, filled around the hub
            const f32 rh = R * hub, step = 0.5F;
            for (f32 d = 0.24F * R; d < R - 0.2F; d += step) {
                const f32 dm = d + step * 0.5F, hw = sqrtf(fmaxf(R * R - dm * dm, 0.0F));
                if (dm < rh) {
                    const f32 hh = sqrtf(rh * rh - dm * dm);
                    cfill(dl, c, cx - hw, cy + d, hw - hh, step * 1.2F, col), cfill(dl, c, cx + hh, cy + d, hw - hh, step * 1.2F, col);
                } else cfill(dl, c, cx - hw, cy + d, 2.0F * hw, step * 1.2F, col);
            }
        } else if (kind == MEDIA_DISC) {   // the Wii logo's place: a rectangle left of the hub
            cfill(dl, c, cx - 0.8F * R, cy - 0.07F * R, 0.39F * R, 0.18F * R, col);
        } else {   // Wii U: a ring just inside the rim, and the logo cap at the top: a shallow arc (the reference disc's) across 1.1 R, 0.11 R deep
            const f32 Ro = R / 0.94F;   // (the rim; the ring at R)
            carc(dl, c, cx, cy, R, 0.0F, 6.28318F, 80, col);
            const f32 chord = 1.1F * Ro, sag = 0.11F * Ro, ar = (chord * chord * 0.25F + sag * sag) / (2.0F * sag), half = asinf(chord * 0.5F / ar);
            // the cap's ends stopped on the inner ring (0.94 R) rather than crossing it: |p|^2 = ar^2 + yc^2 + 2 yc ar sin(u) = (0.94 R)^2
            const f32 yc = -0.69F * Ro - ar, ri = R, sv = (ri * ri - ar * ar - yc * yc) / (2.0F * yc * ar);
            const f32 lim = sv > -1.0F && sv < 1.0F ? acosf(sv) : half;
            carc(dl, c, cx, cy + yc, ar, 1.5708F - fminf(half, lim), 1.5708F + fminf(half, lim), 24, col);
        }
    }
    uidl_layer(dl, c0, (u32)c0 + 1u);
}

// A game's colour on the games page: the select screen's for it (look.h css_game_accent: the slices layout, the roster region, the
// game themes' accent), at opacity a.
static u32 game_color(s32 game, f32 a)
{
    f32 c[3];
    css_game_accent(game, c);
    return ui_rgba((s32)(c[0] * 255.0F), (s32)(c[1] * 255.0F), (s32)(c[2] * 255.0F), (s32)(a * 255.0F + 0.5F));
}

// The games page: a card per game in one row, framed like the buttons (the year at the top left, its media drawn to scale, the state
// with the version, what went wrong or is going on, the file in play and the formats it takes, or that an import report was saved),
// then the files that aren't a game and the drop hint. Returns whether any source has an import report (importreport.h).
// A time to go, short: "40 S", "3 MIN", "" unknown.
static void eta_text(f64 s, char *out, size_t n)
{
    if (s < 0.0) out[0] = 0;
    else if (s < 90.0) snprintf(out, n, " %d S", (int)(s + 0.5));
    else snprintf(out, n, " %d MIN", (int)(s / 60.0 + 0.5));
}

// "PREPARING BRAWL 42%  ULTIMATE 10%": the games whose grid isn't ready (they can't be picked until it is). False: none.
static bool prep_note(char *out, size_t n)
{
    static const char *const kName[5] = { "SSB64", "MELEE", "BRAWL", "SMASH 4", "ULTIMATE" };
    size_t o = 0;
    out[0] = 0;
    for (s32 g = 0; g < 5; g++) {
        GamePrep gp;
        gameprep_get(g, &gp);
        if (!gp.open || gp.ready) continue;
        int w = snprintf(out + o, n - o, "%s%s %d%%", o ? "  " : "PREPARING ", kName[g], (int)gameprep_grid_pct(g));
        if (w < 0 || (size_t)w >= n - o) break;
        o += (size_t)w;
    }
    return o > 0;
}

// A ready game's preparing lines (gameprep.h, shaderjob.h; FRONTEND "Preparing a game"): the portraits (the grid's cells first: the one
// thing a match waits for), then the shaders. Each its text, its share done, whether it runs now. Returns how many.
static s32 prep_lines(s32 g, char text[2][40], f32 k[2], bool on[2])
{
    GamePrep gp;
    gameprep_get(g, &gp);
    ShaderJobProgress sp;
    shaderjob_progress(g, &sp);
    s32 n = 0;
    char eta[16];
    if (gp.open && gp.grid_total) {
        if (gp.grid_have < gp.grid_total) {   // (the gate, while it runs: the grid's cells; "GRID": what isn't made won't be here)
            eta_text(gp.grid_eta_s, eta, sizeof eta);
            if (gp.runner && !gp.ready) snprintf(text[n], 40, "PREPARING GRID %d%%%s", (int)((s64)gp.grid_have * 100 / gp.grid_total), eta);
            else snprintf(text[n], 40, "GRID %d/%d", (int)gp.grid_have, (int)gp.grid_total);
            k[n] = (f32)gp.grid_have / (f32)gp.grid_total, on[n] = gp.phase == GP_GRID;
        } else if (gp.all_total && gp.all_have < gp.all_total) {
            snprintf(text[n], 40, "COSTUMES %d/%d", (int)gp.all_have, (int)gp.all_total);
            k[n] = (f32)gp.all_have / (f32)gp.all_total, on[n] = gp.phase == GP_COSTUMES;
        } else {
            snprintf(text[n], 40, "PORTRAITS DONE");
            k[n] = 1.0F, on[n] = false;
        }
        n++;
    }
    if (sp.total && !sp.off) {
        if (sp.done < sp.total) {
            eta_text(sp.eta_s, eta, sizeof eta);
            snprintf(text[n], 40, "SHADERS %d/%d%s", (int)sp.done, (int)sp.total, sp.active ? eta : "");
        } else snprintf(text[n], 40, "SHADERS DONE");
        k[n] = (f32)sp.done / (f32)sp.total, on[n] = sp.active;
        n++;
    }
    return n;
}

static bool library_panel(Shell *sh, const ShellSession *ss, UiDrawList *dl, UiRect r)
{
    (void)sh;
    static const struct { const char *year; s32 media; } kInfo[] = {
        { "1999", MEDIA_N64 }, { "2001", MEDIA_GCDISC }, { "2008", MEDIA_DISC }, { "2014", MEDIA_WIIU }, { "2018", MEDIA_SWITCH },
    };
    LibraryEntry e[LIBRARY_MAX];
    s32 n = library_list(e, LIBRARY_MAX), loose = 0;
    {   // $SM_GAMES_STATES=R,B,A,F,R (development: a capture of each state, one letter a game: R ready, B importing, A absent, F failed,
        // S found on standby, U found in a version not verified, P ready with some fighters missing)
        const char *fs = SDL_getenv("SM_GAMES_STATES");
        for (s32 i = 0; fs && i < n; i++) {
            const s32 g = e[i].game;
            const char ch = g >= 0 && g < 5 && (size_t)g * 2 < strlen(fs) ? fs[g * 2] : 0;
            if (ch == 'B') e[i].state = LIB_BUSY, e[i].progress = 0.42F, snprintf(e[i].detail, sizeof e[i].detail, "reading the game's files"), e[i].hint[0] = 0;
            else if (ch == 'A') e[i].state = LIB_ABSENT, e[i].nfighters = e[i].navailable = 0, e[i].source[0] = 0, e[i].version[0] = 0, snprintf(e[i].hint, sizeof e[i].hint, "drop the game's file here");
            else if (ch == 'F') e[i].state = LIB_FAILED, snprintf(e[i].detail, sizeof e[i].detail, "the file did not open: it is not the expected version"), snprintf(e[i].hint, sizeof e[i].hint, "drop another copy here");
            else if (ch == 'S') e[i].state = LIB_FOUND, snprintf(e[i].detail, sizeof e[i].detail, "standby: another copy is in use"), snprintf(e[i].hint, sizeof e[i].hint, "standby: another source of this game is in use (remove it and restart to use this one)");
            else if (ch == 'U') e[i].state = LIB_FOUND, e[i].overridable = true, snprintf(e[i].detail, sizeof e[i].detail, "this version has not been verified"), e[i].hint[0] = 0;
            else if (ch == 'P') e[i].state = LIB_READY, e[i].navailable = e[i].nfighters > 2 ? e[i].nfighters - 2 : e[i].nfighters, snprintf(e[i].detail, sizeof e[i].detail, "%d of %d fighters in this copy", (int)e[i].navailable, (int)e[i].nfighters), e[i].hint[0] = 0;
        }
    }
    const f32 cw = 58.0F, gap = 4.0F, ch = 140.0F, x0 = r.x + (r.w - 5.0F * cw - 4.0F * gap) * 0.5F, y = r.y + 4.0F;
    bool any_report = false, loose_report = false;
    for (s32 i = 0; i < n; i++) any_report |= e[i].report[0] != 0;
    bool drawn[5] = { false };   // (library_list puts each game's card first; its other sources, a standby or a missing copy, aren't drawn over it)
    for (s32 i = 0; i < n; i++) {
        const s32 g = e[i].game;
        if (g < 0 || g >= 5) { loose++, loose_report |= e[i].report[0] != 0; continue; }
        if (drawn[g]) continue;
        drawn[g] = true;
        const f32 x = x0 + (f32)g * (cw + gap), pd = 3.0F, iw = cw - 2.0F * pd;
        const bool ready = e[i].state == LIB_READY, absent = e[i].state == LIB_ABSENT;
        const u32 sc = state_color(e[i].state);
        uidl_rect(dl, x, y, cw, ch, C_PANEL);
        uidl_border_w(dl, x, y, cw, ch, C_FRAME, ART_T);   // (the buttons' edge colour, whatever the state)
#ifdef __ANDROID__
        if (shw_clicked(sh, (UiRect){ x, y, cw, ch })) SDL_SendAndroidMessage(0x8000, g);
#endif
        shtxt(dl, x + pd, y + 3.0F, 2.8F, C_DIM, kInfo[g].year);   // (the medium says which game it is; the year is the only label)
        // The card's lines stack up from its foot (the formats, the file, then the state and what there is to say about it), so the media
        // gets all the room between the header and the stack: the import's progress and the messages show in the same place.
        const bool busy = e[i].state == LIB_BUSY && e[i].progress >= 0.0F, show_detail = e[i].detail[0] && !absent, show_hint = e[i].hint[0] && !ready;
        const f32 foot = y + ch - 12.5F;   // (above the file and format lines)
        // a ready game's preparation on this machine (gameprep.h): its select-screen grid's bakes, the other costumes', its shaders
        char prep[2][40];
        f32 prep_k[2];
        bool prep_on[2] = { false, false };
        s32 nprep = 0;
        if (ready) nprep = prep_lines(g, prep, prep_k, prep_on);
        const f32 stack_h = 5.5F + (busy ? 3.0F : 0.0F) + (show_detail ? 10.6F : 0.0F) + (show_hint ? 10.6F : 0.0F) + 4.6F * (f32)nprep;
        const f32 media_top = y + 9.0F, ready_h = foot - 10.0F - 1.0F - media_top, zone = foot - stack_h - 1.0F - media_top;
        // (a 12 cm disc fills 94 % of the room a ready card leaves; a card with more to say shrinks its media to fit)
        const f32 mk = fminf(ready_h, zone) * 0.94F / 12.0F;
        // (the medium at 90 % in the game's colour once it is ready, the state's green beside it; neutral at 30 % otherwise)
        media_draw(dl, (UiRect){ x + 0.8F, y + 0.8F, cw - 1.6F, ch - 1.6F }, kInfo[g].media, x + cw, media_top + zone * 0.5F, mk,
                   ready ? game_color(g, MEDIA_READY_A) : (C_DIM & 0x00FFFFFFu) | ((u32)(MEDIA_A * 255.0F + 0.5F) << 24));
        f32 ty = foot - stack_h;
        {   // the state, a dot before it; the version on the right
            uidl_rect(dl, x + pd, ty + 0.6F, 2.0F, 2.0F, sc);
            char st[24];
            if (busy) snprintf(st, sizeof st, "IMPORTING %d%%", (int)(e[i].progress * 100.0F));
            else snprintf(st, sizeof st, "%s", state_word(e[i].state));
            shtxt(dl, x + pd + 3.2F, ty, 3.2F, sc, st);
            if (e[i].version[0] && !busy) text_fit(dl, x + cw - pd - fminf(shtxt_w(e[i].version, 2.4F), iw * 0.45F), ty + 0.5F, iw * 0.45F, 2.4F, C_DIM, e[i].version);
            ty += 5.5F;
        }
        if (busy) {   // (an import: its bar)
            uidl_rect(dl, x + pd, ty, iw, 1.0F, C_FRAME);
            uidl_rect(dl, x + pd, ty, iw * fminf(fmaxf(e[i].progress, 0.0F), 1.0F), 1.0F, C_ACCENT);
            ty += 3.0F;
        }
        for (s32 k = 0; k < nprep; k++) {   // (a line and its bar under it: the accent while it runs, faint once done)
            text_fit(dl, x + pd, ty, iw, 2.3F, prep_on[k] ? C_TEXT : C_DIM, prep[k]);
            uidl_rect(dl, x + pd, ty + 2.9F, iw, 0.6F, C_FRAME);
            uidl_rect(dl, x + pd, ty + 2.9F, iw * fminf(fmaxf(prep_k[k], 0.0F), 1.0F), 0.6F, prep_on[k] ? C_ACCENT : C_DIM);
            ty += 4.6F;
        }
        // what is going on or wrong, then what to do about it (a missing game: where it's expected comes in the source line)
        if (show_detail) wrapped(dl, x + pd, ty, iw, 2.3F, e[i].state == LIB_FAILED ? C_BAD : C_DIM, e[i].detail, 3), ty += 10.6F;
        if (show_hint) wrapped(dl, x + pd, ty, iw, 2.3F, C_DIM, e[i].hint, 3);
        if (e[i].source[0] && !absent) {   // the file in play: its name (the folder's last part)
            const char *b = e[i].source + strlen(e[i].source);
            while (b > e[i].source && (b[-1] == '/' || b[-1] == '\\')) b--;
            const char *end = b;
            while (b > e[i].source && b[-1] != '/' && b[-1] != '\\') b--;
            char name[96];
            snprintf(name, sizeof name, "%.*s", (int)(end - b), b);
            for (char *c = name; *c; c++) *c = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);   // (the UI's type is capitals)
            text_fit(dl, x + pd, y + ch - 11.0F, iw, 2.4F, C_DIM, name);
        }
        // (the formats it takes; a failed or partial import's report instead: IMPORT REPORTS at the top opens its folder)
        if (e[i].report[0] && !ready) text_fit(dl, x + pd, y + ch - 6.0F, iw, 2.4F, C_DIM, "IMPORT REPORT SAVED");
        else text_fit(dl, x + pd, y + ch - 6.0F, iw, 2.4F, C_FAINT, game_formats(g));
    }
    const f32 by = y + ch + 5.0F;
    if (loose) {
        char m[48];
        snprintf(m, sizeof m, "%d UNRECOGNISED FILE%s%s", (int)loose, loose == 1 ? "" : "S", loose_report ? " (IMPORT REPORT SAVED)" : "");
        text_center(dl, r.x + r.w * 0.5F, by - 1.0F, 2.4F, C_BAD, m);
    }
    if (ss->netplay) { // a room's games are fixed when it is made or joined (netplay.h)
        text_center(dl, r.x + r.w * 0.5F, by + 4.0F, 2.4F, C_DIM, "A ROOM KEEPS ITS GAMES: LEAVE IT, THEN MAKE OR JOIN ONE AGAIN");
    } else text_center(dl, r.x + r.w * 0.5F, by + 4.0F, 2.6F, C_DIM, "DROP A GAME'S FILE OR FOLDER ON THE WINDOW TO ADD IT");
    return any_report;
}

static void devices_panel(Shell *sh, UiDrawList *dl, UiRect r)
{
    frame_rect(dl, r, C_PANEL, C_FRAME);
    shtitle(dl, r.x + 3.0F, r.y + 3.0F, 4.5F, C_TEXT, "DEVICES");
    InputDevice d[8];
    s32 n = input_devices(d, 8);
    f32 y = r.y + 10.0F;
    for (s32 i = 0; i < n && y + 8.0F <= r.y + r.h; i++, y += 9.0F) {
        UiRect b = { r.x + 3.0F, y, r.w - 6.0F, 8.0F };
        s32 pl = input_device_player(sh->ls, d[i].kind, d[i].index);
        char label[80];
        snprintf(label, sizeof label, "%s%s", pl >= 0 ? "" : "- ", d[i].name);
        if (button(sh, dl, b, "", true)) {
            sh->dev_kind = d[i].kind, sh->dev_index = d[i].index;
            shell_open(sh, SHELL_DEVICE);
            if (sh->clicked && d[i].kind == INPUT_DEV_PAD) shellcap_event(&sh->cap, SHCAP_OPEN_MOUSE);   // (opened with the mouse: the pad is for the display)
        }
        text_fit(dl, b.x + 2.0F, b.y + 2.2F, b.w - 16.0F, 3.4F, pl >= 0 ? C_TEXT : C_DIM, label);
        char tag[8];
        snprintf(tag, sizeof tag, pl >= 0 ? "P%d" : "--", (int)pl + 1);
        shtxt(dl, b.x + b.w - 11.0F, b.y + 2.0F, 3.8F, pl >= 0 ? ui_player_color(pl) : C_FAINT, tag);
    }
}

// --- the audio corner: the song playing, and the volumes (this computer's, settings.h): master, music, and the game's
// sound effects with its voices (one slider moves both; the settings page keeps them apart). The card has several
// layouts to choose from (the debug panel); all are thin, bottom left.
enum { NP_CARD_ABOVE, NP_ART_LEFT, NP_TICKER, NP_MUSIC_ROW, NP_BARE, NP_VBARS, NP_VARIANTS };

// A vertical hairline slider with no text: the track, its fill from the bottom, a small cross-tick for the thumb.
// Up or right raises it. Returns true when the value changed; *hot is set when the mouse or focus is on it.
static bool vslider(Shell *sh, UiDrawList *dl, UiRect r, s32 *v, bool *hot)
{
    s32 id = stop(sh, r);
    bool foc = focused(sh, id);
    s32 old = *v;
    if (sh->clicked && hovered(sh, r)) sh->drag = id, sh->focus = id;
    const f32 top = r.y + 0.8F, hh = r.h - 1.6F;
    if (sh->drag == id && sh->mouse_down) *v = (s32)((top + hh - sh->my) / hh * 100.0F + 0.5F);
    else if (foc) *v += (sh->nav_dx - sh->nav_dy) * 5;
    if (*v < 0) *v = 0;
    if (*v > 100) *v = 100;
    if (foc || (sh->drag == id && sh->mouse_down) || hovered(sh, r)) *hot = true;
    const f32 cx = r.x + r.w * 0.5F, k = (f32)*v / 100.0F, ty = top + hh * (1.0F - k);
    const u32 c = foc ? C_ACCENT : C_TEXT;
    uidl_rect(dl, cx - 0.3F, top, 0.6F, hh, C_FRAME);
    uidl_rect(dl, cx - 0.3F, ty, 0.6F, top + hh - ty, c);
    uidl_rect(dl, cx - 1.3F, ty - 0.3F, 2.6F, 0.6F, c);
    return *v != old;
}

// Tiny line icons for the three volumes, centred on (cx, cy) in a box of about 2.6: a speaker (master), a note
// (music), a spark (sound effects).
static void vol_icon(UiDrawList *dl, s32 which, f32 cx, f32 cy, u32 c)
{
    const s32 c0 = dl->count;   // (one anti-aliased layer, uidl_layer)
    if (which == 0) {
        uidl_line_w(dl, cx - 1.3F, cy - 0.5F, cx - 0.5F, cy - 0.5F, c, ART_T), uidl_line_w(dl, cx - 1.3F, cy + 0.5F, cx - 0.5F, cy + 0.5F, c, ART_T);
        uidl_line_w(dl, cx - 1.3F, cy - 0.5F, cx - 1.3F, cy + 0.5F, c, ART_T);
        uidl_line_w(dl, cx - 0.5F, cy - 0.5F, cx + 0.3F, cy - 1.3F, c, ART_T), uidl_line_w(dl, cx - 0.5F, cy + 0.5F, cx + 0.3F, cy + 1.3F, c, ART_T);
        uidl_line_w(dl, cx + 0.3F, cy - 1.3F, cx + 0.3F, cy + 1.3F, c, ART_T);
        uidl_line_w(dl, cx + 1.0F, cy - 0.6F, cx + 1.0F, cy + 0.6F, c, ART_T);
    } else if (which == 1) {
        uidl_line_w(dl, cx + 0.5F, cy - 1.3F, cx + 0.5F, cy + 0.8F, c, ART_T), uidl_line_w(dl, cx + 0.5F, cy - 1.3F, cx + 1.3F, cy - 0.6F, c, ART_T);
        uidl_line_w(dl, cx - 0.9F, cy + 0.8F, cx + 0.5F, cy + 0.8F, c, ART_T), uidl_line_w(dl, cx - 0.9F, cy + 0.8F, cx - 0.9F, cy + 1.4F, c, ART_T);
        uidl_line_w(dl, cx - 0.9F, cy + 1.4F, cx + 0.5F, cy + 1.4F, c, ART_T);
    } else {
        uidl_line_w(dl, cx, cy - 1.4F, cx, cy + 1.4F, c, ART_T), uidl_line_w(dl, cx - 1.4F, cy, cx + 1.4F, cy, c, ART_T);
        uidl_line_w(dl, cx - 0.8F, cy - 0.8F, cx + 0.8F, cy + 0.8F, c, ART_T), uidl_line_w(dl, cx - 0.8F, cy + 0.8F, cx + 0.8F, cy - 0.8F, c, ART_T);
    }
    uidl_layer(dl, c0, (u32)c0 + 1u);
}

// A placeholder album cover: a 3x3 of blocks whose shades come from the seed (the game will supply the real one).
static void album_art(UiDrawList *dl, UiRect r, s32 seed)
{
    uidl_rect(dl, r.x, r.y, r.w, r.h, C_BTN);
    const f32 c = (r.w - 1.0F) / 3.0F;
    u32 h = (u32)seed * 2654435761u;
    for (s32 j = 0; j < 3; j++)
        for (s32 i = 0; i < 3; i++) {
            h = h * 1664525u + 1013904223u;
            u32 col = (h >> 28) < 6 ? C_ACCENT : (h >> 28) < 11 ? C_DIM : C_FAINT;
            uidl_rect(dl, r.x + 0.5F + i * c, r.y + 0.5F + j * c, c - 0.3F, c - 0.3F, col);
        }
    uidl_rect(dl, r.x, r.y, r.w, 0.4F, C_FRAME), uidl_rect(dl, r.x, r.y + r.h - 0.4F, r.w, 0.4F, C_FRAME);
    uidl_rect(dl, r.x, r.y, 0.4F, r.h, C_FRAME), uidl_rect(dl, r.x + r.w - 0.4F, r.y, 0.4F, r.h, C_FRAME);
}

// The card's cover: the placeholder, and for the game's own song (not the debug panel's) its rectangle is reported, inside the frame,
// for the app to draw the real picture over.
static void cover_art(Shell *sh, UiDrawList *dl, UiRect r, const FakeNowPlaying *np)
{
    const s32 c = dl->count;
    album_art(dl, r, np->art_seed);
    if (np != &sh->np_live) return;
    sh->cover_alpha = 1.0F, sh->cover_cmd = c;
    const f32 in = 0.4F;
    sh->cover_on = true;
    sh->cover[0] = r.x + in, sh->cover[1] = r.y + in, sh->cover[2] = r.w - 2.0F * in, sh->cover[3] = r.h - 2.0F * in;
}

// Title over artist in the room given.
static void song_text(UiDrawList *dl, f32 x, f32 y, f32 w, f32 th, const FakeNowPlaying *np)
{
    text_fit(dl, x, y, w, th, C_TEXT, np->title);
    text_fit(dl, x, y + th + 0.7F, w, th * 0.8F, C_DIM, np->artist);
}

static f32 audio_h(const FakeNowPlaying *np)
{
    const f32 rh = 4.2F, g = 0.8F, rows = 3.0F * rh + 2.0F * g;   // three thin rows
    if (!np->on) return rows + 5.0F;
    switch (np->variant) {
    case NP_CARD_ABOVE: return 3.0F + 10.0F + 2.0F + rows + 2.5F;
    case NP_ART_LEFT: return 2.5F + 8.5F + 1.5F + rows + 2.5F;
    case NP_TICKER: return 8.0F + 2.0F + rows + 5.0F;
    case NP_MUSIC_ROW: return 2.5F + 2.0F * rh + g + 9.5F + 2.0F * g + 2.5F;
    case NP_VBARS: return 2.5F + 13.8F + 2.5F;
    default: return 2.5F + 9.0F + 2.0F + 3.0F * 3.8F + 2.0F * 0.8F + 2.5F;
    }
}

static void audio_panel(Shell *sh, UiDrawList *dl, f32 x, f32 bottom)
{
    LocalSettings *ls = sh->ls;
    const FakeNowPlaying *np = sh->np.on ? &sh->np : &sh->np_live;   // (the debug panel's song, else the game's)
    const f32 W = 76.0F, rh = 4.2F, g = 0.8F, pd = 2.5F;
    f32 y = bottom - audio_h(np);
    bool ch = false;
    // the three sliders from (sx, sy), in a width of sw
#define SLIDERS(sx, sy, sw, rowh) do { \
        f32 yy_ = (sy); \
        ch |= slider(sh, dl, (UiRect){ (sx), yy_, (sw), (rowh) }, "MASTER", &ls->vol_master); yy_ += (rowh) + g; \
        sh->music_rect[0] = (sx), sh->music_rect[1] = yy_, sh->music_rect[2] = (sw), sh->music_rect[3] = (rowh); \
        ch |= slider(sh, dl, (UiRect){ (sx), yy_, (sw), (rowh) }, "MUSIC", &ls->vol_music); yy_ += (rowh) + g; \
        if (slider(sh, dl, (UiRect){ (sx), yy_, (sw), (rowh) }, "SFX", &ls->vol_sfx)) ls->vol_voice = ls->vol_sfx, ch = true; \
    } while (0)
    const f32 rows = 3.0F * rh + 2.0F * g;
    UiRect song_r = { x, y, W, 0.0F };   // the song display's rectangle: a click or select on it opens the song's credit card (h 0: no song)
    if (!np->on) {
        frame_rect(dl, (UiRect){ x, y, W, audio_h(np) }, C_PANEL, C_FRAME);
        SLIDERS(x + 2.5F, y + 2.5F, W - 5.0F, rh);
    } else switch (np->variant) {
    case NP_CARD_ABOVE: {   // one frame: art and song on top, the sliders under a rule
        frame_rect(dl, (UiRect){ x, y, W, audio_h(np) }, C_PANEL, C_FRAME);
        song_r = (UiRect){ x + pd, y + 3.0F, W - 2.0F * pd, 10.0F };
        cover_art(sh, dl, (UiRect){ x + pd, y + 3.0F, 10.0F, 10.0F }, np);
        song_text(dl, x + pd + 12.0F, y + 3.6F, W - 2.0F * pd - 12.0F, 3.2F, np);
        uidl_rect(dl, x + pd, y + 15.0F, W - 2.0F * pd, 0.4F, C_FRAME);
        SLIDERS(x + pd, y + 17.0F, W - 2.0F * pd, rh);
        break;
    }
    case NP_ART_LEFT: {   // a thin song line, the art running down the left beside the sliders
        frame_rect(dl, (UiRect){ x, y, W, audio_h(np) }, C_PANEL, C_FRAME);
        text_fit_c(dl, x + pd, y + pd + 1.0F, W - 2.0F * pd, 3.2F, C_TEXT, np->title);   // (centred in the card, and in its band)
        text_fit_c(dl, x + pd, y + pd + 1.0F + 3.9F, W - 2.0F * pd, 2.56F, C_DIM, np->artist);
        song_r = (UiRect){ x + pd, y + pd, W - 2.0F * pd, 8.5F };
        const f32 ay = y + pd + 8.5F + 1.5F - 0.5F, as = rows + 0.5F;
        cover_art(sh, dl, (UiRect){ x + pd, ay, as, as }, np);
        SLIDERS(x + pd + as + 2.0F, ay + 0.25F, W - 2.0F * pd - as - 2.0F, rh);
        break;
    }
    case NP_TICKER: {   // a one-line bar above its own slider frame
        const f32 bh = 8.0F;
        song_r = (UiRect){ x, y, W, bh };
        frame_rect(dl, (UiRect){ x, y, W, bh }, C_PANEL, C_FRAME);
        cover_art(sh, dl, (UiRect){ x + 1.5F, y + 1.5F, 5.0F, 5.0F }, np);
        char line[100];
        snprintf(line, sizeof line, "%s  -  %s", np->title, np->artist);
        text_fit(dl, x + 8.5F, y + 2.4F, W - 11.0F, 3.0F, C_TEXT, line);
        frame_rect(dl, (UiRect){ x, y + bh + 2.0F, W, rows + 5.0F }, C_PANEL, C_FRAME);
        SLIDERS(x + pd, y + bh + 2.0F + 2.5F, W - 2.0F * pd, rh);
        break;
    }
    case NP_MUSIC_ROW: {   // the MUSIC slider is the song card: art, title and artist, the track along its foot
        frame_rect(dl, (UiRect){ x, y, W, audio_h(np) }, C_PANEL, C_FRAME);
        f32 yy = y + pd;
        const f32 w = W - 2.0F * pd;
        ch |= slider(sh, dl, (UiRect){ x + pd, yy, w, rh }, "MASTER", &ls->vol_master);
        yy += rh + g + 0.5F;
        song_r = (UiRect){ x + pd, yy, w, 5.8F };   // (the art and the song's two lines; the slider under them is its own stop)
        cover_art(sh, dl, (UiRect){ x + pd, yy, 8.5F, 8.5F }, np);
        song_text(dl, x + pd + 10.5F, yy - 0.4F, w - 10.5F, 2.6F, np);
        ch |= slider(sh, dl, (UiRect){ x + pd + 10.5F, yy + 5.9F, w - 10.5F, 2.8F }, "", &ls->vol_music);
        yy += 8.5F + g + 0.5F;
        if (slider(sh, dl, (UiRect){ x + pd, yy, w, rh }, "SFX", &ls->vol_sfx)) ls->vol_voice = ls->vol_sfx, ch = true;
        break;
    }
    case NP_VBARS: {   // art and song on the left; to the right three hairline bars with a line icon under each
        frame_rect(dl, (UiRect){ x, y, W, audio_h(np) }, C_PANEL, C_FRAME);
        const f32 as = 13.8F, bw = 4.0F, bg = 1.2F, barsw = 3.0F * bw + 2.0F * bg, bh = 10.0F;
        song_r = (UiRect){ x + pd, y + pd, W - 2.0F * pd - barsw - 2.5F, as };
        cover_art(sh, dl, (UiRect){ x + pd, y + pd, as, as }, np);
        const f32 tx = x + pd + as + 2.5F, bx = x + W - pd - barsw;
        s32 *vol[3] = { &ls->vol_master, &ls->vol_music, &ls->vol_sfx };
        static const char *const nm[3] = { "MASTER", "MUSIC", "SFX" };
        bool hot[3] = { false, false, false };
        for (s32 i = 0; i < 3; i++) {
            const f32 cx = bx + i * (bw + bg);
            if (vslider(sh, dl, (UiRect){ cx, y + pd, bw, bh }, vol[i], &hot[i])) {
                ch = true;
                if (i == 2) ls->vol_voice = ls->vol_sfx;
            }
            vol_icon(dl, i, cx + bw * 0.5F, y + pd + bh + 2.1F, hot[i] ? C_ACCENT : C_DIM);
        }
        const f32 tw = bx - tx - 2.5F, ty = y + pd + (as - 6.46F) * 0.5F;   // (centred between the art and the bars, and down the art's height)
        text_fit_c(dl, tx, ty, tw, 3.2F, C_TEXT, np->title);
        s32 h = hot[0] ? 0 : hot[1] ? 1 : hot[2] ? 2 : -1;
        if (h >= 0) {   // (no numbers on the bars: the one under the mouse or focus reads out in place of the artist)
            char t[40];
            snprintf(t, sizeof t, "%s %d", nm[h], (int)*vol[h]);
            text_fit_c(dl, tx, ty + 3.9F, tw, 2.56F, C_ACCENT, t);
        } else text_fit_c(dl, tx, ty + 3.9F, tw, 2.56F, C_DIM, np->artist);
        break;
    }
    default: {   // no frames inside: a small cover and song, then hairline sliders
        frame_rect(dl, (UiRect){ x, y, W, audio_h(np) }, C_PANEL, C_FRAME);
        song_r = (UiRect){ x + pd, y + pd, W - 2.0F * pd, 9.0F };
        cover_art(sh, dl, (UiRect){ x + pd, y + pd, 9.0F, 9.0F }, np);
        song_text(dl, x + pd + 11.0F, y + pd + 0.8F, W - 2.0F * pd - 11.0F, 3.0F, np);
        SLIDERS(x + pd, y + pd + 11.0F, W - 2.0F * pd, 3.8F);
        break;
    }
    }
#undef SLIDERS
    if (ch) sh->settings.dirty = true;
    if (np->on && song_r.h > 0.0F) shcredit_now_stop(sh, dl, song_r);   // (a stop after the sliders': the first focus and the driver's labels stay where they were)
    shcredit_stack(sh, dl, x, y - 2.0F, W);   // the attribution cards, above the music display
}

// Line art (ctrl_art.h) fitted into a tile, drawn with draw-list lines. Returns the scale and origin so a caller can
// put labels on the art.
typedef struct ArtPlace { f32 sc, ox, oy; } ArtPlace;
static ArtPlace art_draw(UiDrawList *dl, UiRect r, const float *a, f32 aw, f32 ah, u32 col)
{
    const f32 m = 0.9F;
    f32 sc = fminf((r.w - 2.0F * m) / aw, (r.h - 2.0F * m) / ah);
    ArtPlace p = { sc, r.x + (r.w - aw * sc) * 0.5F, r.y + (r.h - ah * sc) * 0.5F };
    while (*a > 0.5F) {
        s32 n = (s32)*a++;
        for (s32 i = 0; i + 1 < n; i++) uidl_line_w(dl, p.ox + a[2 * i] * sc, p.oy + a[2 * i + 1] * sc, p.ox + a[2 * i + 2] * sc, p.oy + a[2 * i + 3] * sc, col, ICON_T);
        a += 2 * n;
    }
    return p;
}

ShwArt shw_art_gc(UiDrawList *dl, UiRect r, u32 col)
{
    const s32 c0 = dl->count;
    ArtPlace p = art_draw(dl, r, CA_GC, CA_GC_W, CA_GC_H, col);
    uidl_layer(dl, c0, (u32)c0 + 1u);
    return (ShwArt){ p.sc, p.ox, p.oy };
}

// The traced icons' filled discs (cx, cy, rx, ry per disc, in the art's units), placed as art_draw placed the lines.
static void art_fill(UiDrawList *dl, ArtPlace p, const float *f, s32 n, u32 col)
{
    for (s32 d = 0; d < n; d++, f += 4) {
        const f32 cx = p.ox + f[0] * p.sc, cy = p.oy + f[1] * p.sc, rx = f[2] * p.sc, ry = f[3] * p.sc;
        for (s32 i = 0; i < 20; i++) {
            const f32 a0 = (f32)i * 0.314159F, a1 = (f32)(i + 1) * 0.314159F;
            uidl_tri(dl, cx, cy, cx + rx * cosf(a0), cy + ry * sinf(a0), cx + rx * cosf(a1), cy + ry * sinf(a1), col, 0);
        }
    }
}


static bool has_word(const char *name, const char *word)
{
    char up[64];
    size_t i = 0;
    for (; name[i] && i < sizeof up - 1; i++) up[i] = (char)((name[i] >= 'a' && name[i] <= 'z') ? name[i] - 32 : name[i]);
    up[i] = 0;
    return strstr(up, word) != NULL;
}

// The device types, in the order the strip shows them: GameCube controllers, generic controllers, keyboards.
enum { DT_GC, DT_PAD, DT_KEYS, DT_COUNT };
static s32 dev_type(const InputDevice *d)
{
    if (d->kind == INPUT_DEV_KEYBOARD) return DT_KEYS;
    if (d->gc_port >= 0 || has_word(d->name, "GAMECUBE")) return DT_GC;
    return DT_PAD;
}

// A generic pad wears PlayStation symbols when its name says so, and A B X Y otherwise (Switch, Xbox, anything else).
static bool dev_is_playstation(const InputDevice *d)
{
    static const char *const w[] = { "PLAYSTATION", "DUALSHOCK", "DUALSENSE", "PS3", "PS4", "PS5" };
    for (size_t i = 0; i < sizeof w / sizeof w[0]; i++)
        if (has_word(d->name, w[i])) return true;
    return false;
}

// A letter as strokes, centred on (cx, cy), half its height h: A B X Y, for the pad's buttons (the font is too fine at this size).
static void glyph(UiDrawList *dl, char ch, f32 cx, f32 cy, f32 h, u32 col)
{
    typedef struct { f32 x0, y0, x1, y1; } Sg;
    static const Sg A[] = { { -0.55F, 0.6F, 0.0F, -0.6F }, { 0.0F, -0.6F, 0.55F, 0.6F }, { -0.3F, 0.2F, 0.3F, 0.2F } };
    static const Sg B[] = { { -0.4F, -0.6F, -0.4F, 0.6F }, { -0.4F, -0.6F, 0.15F, -0.6F }, { 0.15F, -0.6F, 0.4F, -0.35F }, { 0.4F, -0.35F, 0.15F, -0.05F }, { 0.15F, -0.05F, -0.4F, -0.05F },
                           { 0.2F, -0.05F, 0.45F, 0.22F }, { 0.45F, 0.22F, 0.2F, 0.6F }, { 0.2F, 0.6F, -0.4F, 0.6F } };
    static const Sg X[] = { { -0.5F, -0.6F, 0.5F, 0.6F }, { 0.5F, -0.6F, -0.5F, 0.6F } };
    static const Sg Y[] = { { -0.5F, -0.6F, 0.0F, 0.0F }, { 0.5F, -0.6F, 0.0F, 0.0F }, { 0.0F, 0.0F, 0.0F, 0.6F } };
    const Sg *g = ch == 'A' ? A : ch == 'B' ? B : ch == 'X' ? X : Y;
    const s32 n = ch == 'A' ? 3 : ch == 'B' ? 8 : ch == 'X' ? 2 : 3;
    for (s32 i = 0; i < n; i++) uidl_line_w(dl, cx + g[i].x0 * h, cy + g[i].y0 * h, cx + g[i].x1 * h, cy + g[i].y1 * h, col, ICON_T);
}

// The labels on a generic pad's four round buttons (north, east, south, west): letters, or PlayStation symbols
// (triangle, circle, cross, square), drawn as strokes filling most of each button.
static void pad_labels(UiDrawList *dl, ArtPlace p, bool ps, u32 col)
{
    static const char abxy[4] = { 'X', 'A', 'B', 'Y' };
    const f32 R = CA_PAD_BTN_R * p.sc, r = R * 0.55F;
    for (s32 i = 0; i < 4; i++) {
        const f32 cx = p.ox + CA_PAD_BTN[i][0] * p.sc, cy = p.oy + CA_PAD_BTN[i][1] * p.sc;
        if (!ps) { glyph(dl, abxy[i], cx, cy, R * 1.05F, col); continue; }
        switch (i) {
        case 0: uidl_line_w(dl, cx, cy - r, cx + r, cy + r * 0.8F, col, ICON_T), uidl_line_w(dl, cx + r, cy + r * 0.8F, cx - r, cy + r * 0.8F, col, ICON_T), uidl_line_w(dl, cx - r, cy + r * 0.8F, cx, cy - r, col, ICON_T); break;
        case 1: for (s32 k = 0; k < 10; k++) {
                    f32 a0 = (f32)k * 0.628318F, a1 = (f32)(k + 1) * 0.628318F;
                    uidl_line_w(dl, cx + r * cosf(a0), cy + r * sinf(a0), cx + r * cosf(a1), cy + r * sinf(a1), col, ICON_T);
                } break;
        case 2: uidl_line_w(dl, cx - r, cy - r, cx + r, cy + r, col, ICON_T), uidl_line_w(dl, cx + r, cy - r, cx - r, cy + r, col, ICON_T); break;
        default: uidl_line_w(dl, cx - r, cy - r, cx + r, cy - r, col, ICON_T), uidl_line_w(dl, cx + r, cy - r, cx + r, cy + r, col, ICON_T),
                 uidl_line_w(dl, cx + r, cy + r, cx - r, cy + r, col, ICON_T), uidl_line_w(dl, cx - r, cy + r, cx - r, cy - r, col, ICON_T); break;
        }
    }
}

// The devices: a rectangle on the window's left edge with one cropped tile per connected device, grouped by type
// (GameCube, generic, keyboard), and under each tile its position's controller NAME (FRONTEND §3.10 "Controller names"): "+"
// when it has none. Nothing is drawn for a device that is not there, and nothing says which player has it: ports are the game's
// to assign, not this screen's. A tile opens its device page; its name opens the name list above the box.
static f32 devices_strip(Shell *sh, UiDrawList *dl, f32 x, f32 bottom)
{
    InputDevice dev[16];
    const s32 n = shell_devices(sh, dev, 16);
    const f32 tw = 11.0F, th = tw * CA_GC_H / CA_GC_W, gap = 1.5F, ggap = 3.5F, pad = 2.0F, lh = 4.6F;
    const f32 y = bottom - th - lh - 2.0F * pad;
    const InputDevice *list[DT_COUNT][8] = { { NULL } };
    s32 count[DT_COUNT] = { 0 }, total = 0, groups = 0;
    bool kb_done = false;
    for (s32 i = 0; i < n; i++) {
        s32 g = dev_type(&dev[i]);
        if (g == DT_KEYS) { if (kb_done) continue; kb_done = true; }   // (one tile for the keyboard; its halves are bindings)
        if (count[g] < 8) list[g][count[g]++] = &dev[i], total++;
    }
    for (s32 g = 0; g < DT_COUNT; g++) groups += count[g] > 0;
    if (!total) return bottom;
    f32 w = 2.0F * pad + total * tw + (total - groups) * gap + (groups - 1) * ggap;
    uidl_rect(dl, x, y, w, th + lh + 2.0F * pad, C_PANEL);   // (stretched round the names under the tiles)
    uidl_border_w(dl, x, y, w, th + lh + 2.0F * pad, C_FRAME, ART_T);
    f32 cx = x + pad;
    bool first = true;
    for (s32 g = 0; g < DT_COUNT; g++) {
        if (!count[g]) continue;
        if (!first) cx += ggap - gap;   // (groups are told apart by the wider gap)
        first = false;
        for (s32 k = 0; k < count[g]; k++, cx += tw + gap) {
            const InputDevice *d = list[g][k];
            UiRect b = { cx, y + pad, tw, th };
            const u32 col = C_TEXT;
            char pk[CTLPOS_KEY_LEN], lab[SHELL_STOP_LABEL_LEN];
            ctlpos_key(d->pos, pk, sizeof pk);
            snprintf(lab, sizeof lab, "DEVICE %s", pk);
            const s32 id = stop_named(sh, b, lab);
            const bool foc = focused(sh, id);
            uidl_rect(dl, b.x, b.y, b.w, b.h, foc ? C_BTN_FOCUS : C_BTN);
            uidl_border_w(dl, b.x, b.y, b.w, b.h, foc ? C_ACCENT : C_FRAME, ART_T);
            const bool open = (sh->clicked && hovered(sh, b)) || (foc && sh->accept);
            {   // the position's name under the tile ("+": none), centred; it opens the name list above the box
                const UiRect nb = { cx - gap * 0.5F + 0.2F, b.y + th + 0.4F, tw + gap - 0.4F, lh - 0.6F };
                const char *nm = ctlpos_name(&sh->ls->names, d->pos);
                snprintf(lab, sizeof lab, "NAME %s", pk);
                const s32 nid = stop_named(sh, nb, lab);
                const bool nf = focused(sh, nid), nh = hovered(sh, nb);
                if (nf || nh) uidl_rect(dl, nb.x, nb.y, nb.w, nb.h, C_BTN_FOCUS);
                text_center(dl, nb.x + nb.w * 0.5F, nb.y + (nb.h - 3.2F) * 0.5F, 3.2F, nf ? C_ACCENT : nm[0] ? C_TEXT : C_DIM, nm[0] ? nm : "+");
                if ((sh->clicked && nh) || (nf && sh->accept))
                    shell_names_popup(sh, d->pos, (UiRect){ cx + tw * 0.5F - 9.0F, y, 18.0F, 0.0F }, true);   // (over its column)
            }
            if (open) open_device(sh, d, sh->clicked);
            const s32 art0 = dl->count;   // (the tile's icon is one anti-aliased layer, opaque where its strokes cross: uidl_layer)
            if (g == DT_GC) {   // (a GameCube pad: always the traced one, its whole half with filled buttons)
                const bool gc = g == DT_GC, ps = !gc && dev_is_playstation(d);
                const float *poly = gc ? CAU_GC : ps ? CAU_PS : CAU_PRO, *fill = gc ? CAU_GC_FILL : ps ? CAU_PS_FILL : CAU_PRO_FILL;
                ArtPlace p = art_draw(dl, b, poly, gc ? CAU_GC_W : ps ? CAU_PS_W : CAU_PRO_W, gc ? CAU_GC_H : ps ? CAU_PS_H : CAU_PRO_H, col);
                art_fill(dl, p, fill, gc ? CAU_GC_NFILL : ps ? CAU_PS_NFILL : CAU_PRO_NFILL, col);
            } else if (g == DT_GC) art_draw(dl, b, CA_GC, CA_GC_W, CA_GC_H, col);
            else if (g == DT_KEYS) {
                art_draw(dl, b, CA_KEYS_DIM, CA_KEYS_DIM_W, CA_KEYS_DIM_H, C_FAINT);   // (the other keys, dimmed)
                art_draw(dl, b, CA_KEYS, CA_KEYS_W, CA_KEYS_H, col);
            } else {
                ArtPlace p = art_draw(dl, b, CA_PAD, CA_PAD_W, CA_PAD_H, col);
                pad_labels(dl, p, dev_is_playstation(d), col);
            }
            uidl_layer(dl, art0, (u32)art0 + 1u);
        }
    }
    return y;
}

// HOME's side areas (ship plan: the panels round the edges stay out of the way until used): the commands drawn since `c0` and the
// stops since `s0` are side area `k`. Outside a session they are drawn at SIDE_REST of their opacity unless the mouse is over the
// area (the box round what it drew, with a small margin) or the focus is on one of its stops (a pad or the keyboard selecting it),
// or `hold` (the first night's popup points at the MUSIC slider); the change fades over SIDE_FADE_S. The theme list (area 2) and the
// music panel (area 3) rest at 0, hidden, and are shown the same way. Presentation only.
#define SIDE_REST 0.35F
#define SIDE_FADE_S 0.15F
static void side_fade_to(Shell *sh, UiDrawList *dl, s32 c0, s32 c1, s32 s0, s32 s1, s32 k, bool on, bool hold, f32 rest);

// (the same over the commands [c0, c1) and the stops [s0, s1), at rest at `rest` of the opacity; the theme list rests at 0: hidden until hovered)
static void side_fade_to(Shell *sh, UiDrawList *dl, s32 c0, s32 c1, s32 s0, s32 s1, s32 k, bool on, bool hold, f32 rest)
{
    if (k < 0 || k >= SHELL_SIDES || c1 <= c0) return;
    f32 x0 = 1e9F, y0 = 1e9F, x1 = -1e9F, y1 = -1e9F;
    for (s32 i = c0; i < c1; i++) {   // (the area: its frames, text and the stops' rects)
        const UiCmd *c = &dl->cmd[i];
        if (c->kind != UI_CMD_RECT && c->kind != UI_CMD_BORDER && c->kind != UI_CMD_TEXT) continue;
        x0 = fminf(x0, c->x), y0 = fminf(y0, c->y), x1 = fmaxf(x1, c->x + c->w), y1 = fmaxf(y1, c->y + c->h);
    }
    bool focus = false;
    for (s32 i = s0; i < s1 && i < SHELL_STOP_LABELS; i++) {
        const f32 *r = sh->stop_rect[i];
        x0 = fminf(x0, r[0]), y0 = fminf(y0, r[1]), x1 = fmaxf(x1, r[0] + r[2]), y1 = fmaxf(y1, r[1] + r[3]);
        focus |= sh->focus == i && !sh->focus_hidden;
        focus |= sh->drag == i;
    }
    const f32 m = 2.0F;
    const bool over = x1 > x0 && sh->mx >= x0 - m && sh->mx <= x1 + m && sh->my >= y0 - m && sh->my <= y1 + m;
    const f32 target = !on || hold || over || focus ? 1.0F : rest;
    f32 a = sh->side_alpha[k];
    if (!sh->side_ns[k]) a = target;
    else {
        const f32 dt = fminf(fmaxf((f32)(sh->now_ns - sh->side_ns[k]) * 1e-9F, 0.0F), 0.1F), step = dt * (1.0F - SIDE_REST) / SIDE_FADE_S;   // (one speed for every area: a hidden one takes a little longer)
        a = a < target ? fminf(a + step, target) : fmaxf(a - step, target);
    }
    sh->side_alpha[k] = a, sh->side_ns[k] = sh->now_ns ? sh->now_ns : 1;
    if (sh->cover_on && sh->cover_cmd >= c0 && sh->cover_cmd < c1) sh->cover_alpha = a;   // (the song card's real cover, drawn by the app over it, too)
    if (a >= 0.999F) return;
    for (s32 i = c0; i < c1; i++) {   // every colour's alpha scaled (a triangle's edge colour too); models and portraits as they are
        UiCmd *c = &dl->cmd[i];
        if (c->kind == UI_CMD_MODEL || c->kind == UI_CMD_PORTRAIT) continue;
        c->rgba = (c->rgba & 0x00FFFFFFu) | ((u32)((f32)(c->rgba >> 24) * a + 0.5F) << 24);
        if (c->kind == UI_CMD_TRI && c->arg[2]) c->arg[2] = (c->arg[2] & 0x00FFFFFFu) | ((u32)((f32)(c->arg[2] >> 24) * a + 0.5F) << 24);
    }
}

int ladder_pick, ladder_level = 3, ladder_first;
static int s_local_menu;   // 0 the launch screen, 1 VS MODE / 1P GAME, 2 the 1P fighter pick

static ShellAction local_menu(Shell *sh, UiDrawList *dl)
{
    static const char *const kNames[LADDER_FIGHTERS] = { "MARIO", "FOX", "DONKEY KONG", "SAMUS", "LUIGI", "LINK",
                                                         "YOSHI", "FALCON", "KIRBY", "PIKACHU", "JIGGLYPUFF", "NESS" };
    ShellAction act = SHELL_ACT_NONE;
    const f32 bw = 96.0F, bh = 13.0F, gap = 4.0F, bx = 160.0F - bw * 0.5F;
    if (s_local_menu == 1) {
        if (button(sh, dl, (UiRect){ bx, 58.0F, bw, bh }, "VS MODE", true)) s_local_menu = 0, act = SHELL_ACT_PLAY_LOCAL;
        if (button(sh, dl, (UiRect){ bx, 58.0F + bh + gap, bw, bh }, "1P GAME", true)) s_local_menu = 2;
        if (button(sh, dl, (UiRect){ bx, 58.0F + 2.0F * (bh + gap), bw, bh }, "BACK", true)) s_local_menu = 0;
        return act;
    }
    text_center(dl, 160.0F, 30.0F, 4.0F, C_DIM, "1P GAME: PICK YOUR FIGHTER");
    for (int i = 0; i < LADDER_FIGHTERS; i++) {
        const UiRect r = { 16.0F + (f32)(i % 4) * 73.0F, 44.0F + (f32)(i / 4) * (bh + gap), 69.0F, bh };
        if (button(sh, dl, r, kNames[i], true)) ladder_pick = i, s_local_menu = 0, act = SHELL_ACT_PLAY_1P;
    }
    char lv[32];
    snprintf(lv, sizeof lv, "CPU LEVEL %d", ladder_level);
    if (button(sh, dl, (UiRect){ bx, 100.0F, bw, bh }, lv, true)) ladder_level = ladder_level % 9 + 1;
    char at[32];
    snprintf(at, sizeof at, "START AT FIGHT %d", ladder_first + 1);
    if (button(sh, dl, (UiRect){ bx, 100.0F + bh + gap, bw, bh }, at, true)) ladder_first = (ladder_first + 1) % LADDER_FIGHTS;
    if (button(sh, dl, (UiRect){ bx, 100.0F + 2.0F * (bh + gap), bw, bh }, "BACK", true)) s_local_menu = 1;
    return act;
}

static s32 s_home_sel, s_home_away;   // the HOME button last opened, and whether to select it again
static ShellAction home(Shell *sh, const ShellSession *ss, UiDrawList *dl)
{
    if (ss->running) s_local_menu = 0;
    else if (s_local_menu) return local_menu(sh, dl);
    if (s_home_away) sh->focus = s_home_sel, s_home_away = 0;
    // The mockup's launch screen: no title (SMASHENGINE is a faint label in the corner), two buttons (PLAY LOCAL / PLAY LAN, or RESUME / STOP GAME
    // or LEAVE ROOM over a session), SETTINGS and QUIT, and the build in the bottom right corner. The devices,
    // volume, library and theme panels (devices_panel, audio_panel, library_panel, theme_cycler) are parked.
    ShellAction act = SHELL_ACT_NONE;
    DaynightHeld held;   // the first night's popup (daynight.h) holds HOME's input while it is open
    const bool modal = daynight_popup_open(sh);
    if (modal) daynight_hold(sh, &held);
    ShcreditHeld cheld;   // an attribution card's modal (shellcredits.h) holds it the same way
    const bool cmodal = sh->credit_modal;
    if (cmodal) shcredit_hold(sh, &cheld);
    sh->music_rect[2] = 0.0F;   // (audio_panel records its MUSIC slider: the popup points at it)
    {
        u32 lc = C_DIM;
        f32 la = sh->label_alpha < 0.0F ? 0.0F : sh->label_alpha > 1.0F ? 1.0F : sh->label_alpha;
        if (sh->label_size > 0.0F) lc = (lc & 0x00FFFFFFu) | ((u32)((f32)(lc >> 24) * la + 0.5F) << 24);   // (size 0: not set by the host)
        shtxt(dl, 6.0F, 6.0F, sh->label_size > 0.0F ? sh->label_size : 3.0F, lc, "SMASHENGINE");
    }   // (faint, top left: the build text's twin)
    {   // the build: what a friend reads out when the room says their build differs
        char b[64];
        snprintf(b, sizeof b, "BUILD %s%s%s", applog_build_short() + 2, applog_git_rev()[0] ? "  REV " : "", applog_git_rev());
        shtxt(dl, 314.0F - shtxt_w(b, 3.0F), 172.0F, 3.0F, C_DIM, b);
    }
    char st[200];
    st[0] = 0;
    if (ss->running && !ss->netplay) snprintf(st, sizeof st, "LOCAL SESSION (PAUSED UNDER THIS MENU)");
    else if (ss->running && ss->spectating)
        snprintf(st, sizeof st, "ROOM %s  SPECTATING%s", ss->room && ss->room[0] ? ss->room : "-",
                 ss->seat == 1 ? " (A SEAT AT THE NEXT CHARACTER SELECT)" : ss->seat == 2 ? " (THE ROOM IS FULL)" : ss->seat == 0 ? " (ASKING FOR A SEAT)" : "");
    else if (ss->running) snprintf(st, sizeof st, "ROOM %s  %s", ss->room && ss->room[0] ? ss->room : "-", ss->playing ? "(THE ROOM PLAYS ON)" : "");
    if (st[0]) text_center(dl, 160.0F, 49.0F, 3.4F, C_DIM, st);

    const f32 bw = 96.0F, bh = 13.0F, gap = 4.0F, bx = 160.0F - bw * 0.5F;
    f32 y = 58.0F;   // (the button block is centred on the screen: 63 units tall)
    if (ss->running) {
        if (button(sh, dl, (UiRect){ bx, y, bw, bh }, "RESUME", !ss->netplay || ss->playing)) act = SHELL_ACT_RESUME;
        y += bh + gap;
        if (ss->netplay) {   // the room screen (its players, their round trips, the host's controls) beside the way out
            const f32 h2 = (bw - gap) * 0.5F;
            if (button(sh, dl, (UiRect){ bx, y, h2, bh }, "ROOM", true)) shell_open(sh, SHELL_ROOM);
            if (button(sh, dl, (UiRect){ bx + h2 + gap, y, h2, bh }, "LEAVE ROOM", true)) act = SHELL_ACT_LEAVE;
        } else if (button(sh, dl, (UiRect){ bx, y, bw, bh }, "STOP GAME", true)) {
            act = SHELL_ACT_LEAVE;
        }
        y += bh + gap;
        if (ss->spectating) { // a free seat, taken at the room's next character select
            if (button(sh, dl, (UiRect){ bx, y, bw, bh }, "TAKE A SEAT", ss->playing && ss->seat < 0)) act = SHELL_ACT_SEAT;
            y += bh + gap;
        }
        // (ROOM INPUT RULES was a button here until 2026-12-20: it is a row of SETTINGS > NETWORK now, ctlroom.h)
    } else {
        // (beside PLAY LOCAL and PLAY LAN: the games whose select-screen grid is still being made, which can't be picked yet: gameprep.h)
        // (not in the app's first second: a game whose grid is ready reads as unready for a frame or two while the library
        // checks it at launch, and the note would flicker)
        char prep[96];
        const bool preparing = SDL_GetTicks() >= 1000 && prep_note(prep, sizeof prep);
        if (button(sh, dl, (UiRect){ bx, y, bw, bh }, "PLAY LOCAL", ss->can_play)) s_home_sel = sh->nstops - 1, s_home_away = 1, s_local_menu = 1;
        if (preparing) text_fit(dl, bx + bw + 3.0F, y + (bh - 2.6F) * 0.5F, 312.0F - (bx + bw + 3.0F), 2.6F, C_DIM, prep);
        y += bh + gap;
        if (button(sh, dl, (UiRect){ bx, y, bw, bh }, "PLAY LAN", true)) s_home_sel = sh->nstops - 1, s_home_away = 1, shell_open(sh, SHELL_ONLINE);
        if (preparing) text_fit(dl, bx + bw + 3.0F, y + (bh - 2.6F) * 0.5F, 312.0F - (bx + bw + 3.0F), 2.6F, C_DIM, prep);
        y += bh + gap;
    }
    {   // GAMES: full width, the label on the left; on the right how many are installed (green) and, when some failed, how many (red)
        LibraryEntry le[LIBRARY_MAX];
        s32 n = library_list(le, LIBRARY_MAX), ok = 0, bad = 0;
        for (s32 i = 0; i < n; i++) ok += le[i].state == LIB_READY, bad += le[i].state == LIB_FAILED;
        UiRect r = { bx, y, bw, bh * 0.75F };
        const s32 gid = sh->nstops;   // (the label is drawn below, on the left: the stop is named for the driver)
        if (button(sh, dl, r, "", true)) s_home_sel = sh->nstops - 1, s_home_away = 1, shell_open(sh, SHELL_GAMES);
        if (gid >= 0 && gid < SHELL_STOP_LABELS) snprintf(sh->stop_label[gid], SHELL_STOP_LABEL_LEN, "GAMES");
        const f32 th = r.h * 0.45F, ty = r.y + (r.h - th) * 0.5F, dot = 2.6F, pad = 3.0F;
        shsub(dl, r.x + pad, ty, th, C_TEXT, "GAMES");
        f32 rx = r.x + r.w - pad;
        for (s32 k = bad > 0 ? 0 : 1; k < 2; k++) {   // red first when there is one: it reads right to left, green outermost
            s32 v = k == 0 ? bad : ok;
            u32 col = k == 0 ? C_BAD : C_GOOD;
            char num[8];
            snprintf(num, sizeof num, "%d", (int)v);
            uidl_rect(dl, rx - dot, r.y + (r.h - dot) * 0.5F, dot, dot, col);
            rx -= dot + 1.8F;
            rx -= shtxt_w(num, th);
            shtxt(dl, rx, ty, th, col, num);
            rx -= 4.0F;
        }
        y += r.h + gap;
        if (button(sh, dl, (UiRect){ bx, y, bw, bh * 0.75F }, "CHARACTERS", true)) s_home_sel = sh->nstops - 1, s_home_away = 1, shell_open(sh, SHELL_CHARACTERS);
        y += r.h + gap + 2.0F;   // (a gap before SETTINGS / QUIT: GAMES belongs with the buttons above)
    }
    // SETTINGS and QUIT: half the width each, side by side. (CONTROLS left the row for the release: the devices strip, bottom
    // left, opens a device's page and its controls; --shell-screen controls still opens the screen. TROPHIES left too: the
    // trophy gallery isn't shipped, --trophy still opens it.)
    const f32 hw = (bw - gap) * 0.5F;
    if (button(sh, dl, (UiRect){ bx, y, hw, bh * 0.75F }, "SETTINGS", true)) s_home_sel = sh->nstops - 1, s_home_away = 1, shell_open(sh, SHELL_SETTINGS);
    if (button(sh, dl, (UiRect){ bx + hw + gap, y, hw, bh * 0.75F }, "QUIT", true)) act = SHELL_ACT_QUIT;
    if (!ss->can_play && !ss->running) text_center(dl, 160.0F, y + bh + 2.0F, 2.8F, C_DIM, "NO GAME DATA OPEN");
    // the asset browser is a developer's tool ($SM_SHELL_DEBUG; --assets opens it from the command line)
    if (sh->debug && assetscreen_available() && button(sh, dl, (UiRect){ 206.0F, 161.0F, 52.0F, 7.0F }, "ASSETS (DEBUG)", true)) {
        if (assetscreen_open(sh, -1, NULL)) act = SHELL_ACT_NONE;
    }
    {   // top right, on the window's edge: DAY and NIGHT, the room's theme rotation under them (daynight.h; after the menu's
        // buttons, so the first focus stays on the menu's first button)
        const s32 c0 = dl->count, s0 = sh->nstops;
        sh->rot_c0 = 0;
        ShellAction dn = daynight_panel(sh, ss, dl);
        if (dn != SHELL_ACT_NONE) act = dn;
        const s32 c1 = sh->rot_c0 > c0 ? sh->rot_c0 : dl->count, s1 = sh->rot_c0 > c0 ? sh->rot_s0 : sh->nstops;   // (the buttons end where the list begins)
        side_fade_to(sh, dl, c0, c1, s0, s1, 0, !ss->running, modal || daynight_popup_open(sh), SIDE_REST);
        if (sh->rot_c0 > c0 && dl->count > c1)   // the theme list: hidden outside a session until the mouse or the focus is in its area
            side_fade_to(sh, dl, c1, dl->count, s1, sh->nstops, 2, !ss->running, false, 0.0F);
    }
    // bottom left, on the window's edge: the devices, and the volume sliders on top of them (shorter)
    if (sh->show_panels) {   // (the UI theme panel's checkbox hides them)
        const s32 c0 = dl->count, s0 = sh->nstops;
        const f32 lx = s_vis[0] + 6.0F;
        f32 top = devices_strip(sh, dl, lx, 174.0F);
        const s32 c1 = dl->count, s1 = sh->nstops;
        audio_panel(sh, dl, lx, top - (top < 174.0F ? 3.0F : 0.0F));
        side_fade_to(sh, dl, c0, c1, s0, s1, 1, !ss->running, modal, SIDE_REST);
        // the music panel (the song card, the volumes, the credits above it): hidden outside a session like the theme list, until the
        // mouse or the focus is in its area, or the first night's popup points at its MUSIC slider
        side_fade_to(sh, dl, c1, dl->count, s1, sh->nstops, 3, !ss->running, modal || daynight_popup_open(sh), 0.0F);
    }
    (void)devices_panel, (void)library_panel, (void)theme_cycler;
    if (sh->credit_modal) {   // a card's credit, over everything; opened this frame, the press that opened it is spent
        if (!cmodal) shcredit_hold(sh, &cheld), memset(&cheld, 0, sizeof cheld);
        shcredit_modal(sh, &cheld, dl);
        return cmodal ? SHELL_ACT_NONE : act;
    }
    if (daynight_popup_open(sh)) {   // over everything; opened this frame, the press that opened it is spent
        if (!modal) daynight_hold(sh, &held), memset(&held, 0, sizeof held);
        daynight_popup(sh, &held, dl);
        return modal ? SHELL_ACT_NONE : act;
    }
    if (sh->back && ss->running) act = SHELL_ACT_RESUME;
    return act;
}

static const char *key_name(s32 sc)
{
    const char *n = SDL_GetScancodeName((SDL_Scancode)sc);
    return n && n[0] ? n : "?";
}

// The device screen's live display: the sticks, triggers and every button as the bound player's game reads them (Melee's
// GameCube units). For a pad it is a focus stop and the controller capture (shellcap.h): captured, the pad's buttons only
// light this display and never move the menu (the app drops them in shell_nav; shellin keeps them out of the session
// whatever happens here). Entered with A / Enter / a click, left with START, a click outside, or the keyboard moving the
// focus. A keyboard device is shown without the capture (its keys always work).
static void live_panel(Shell *sh, UiDrawList *dl, UiRect r, bool connected)
{
    const bool pad = sh->dev_kind == INPUT_DEV_PAD;
    if (!connected || !pad) shellcap_event(&sh->cap, SHCAP_LEAVE);
    PadFrame f;
    bool have = false;
    if (connected) {
        have = input_device_state(sh->ls, sh->dev_kind, sh->dev_index, MGAME_MELEE, &f);
        if (!have && sh->fake.on && pad) {   // (a made-up pad: A, Y and R held, the sticks leaning)
            memset(&f, 0, sizeof f);
            f.buttons = PAD_A | PAD_Y | PAD_R | PAD_DLEFT, f.sx = 70, f.sy = 40, f.cx = -30, f.cy = 100, f.l = 40, f.r = 200;
            have = true;
        }
    }
    s32 id = -1;
    bool foc = false;
    if (pad && connected) {
        id = stop_named(sh, r, "LIVE");
        foc = focused(sh, id);
        const bool inside = hovered(sh, r);
        if (sh->clicked && inside) shellcap_event(&sh->cap, SHCAP_ACTIVATE);
        else if (sh->clicked) shellcap_event(&sh->cap, SHCAP_CLICK_OUT);
        else if (foc && sh->accept) shellcap_event(&sh->cap, SHCAP_ACTIVATE);
        else if (sh->nav_dy && sh->cap.on) shellcap_event(&sh->cap, SHCAP_KEY_NAV);   // (only the keyboard gets here: a pad's is dropped)
        if (sh->pad_start) shellcap_event(&sh->cap, SHCAP_PAD_START);
    }
    const bool cap = pad && sh->cap.on;
    frame_rect(dl, r, cap ? C_BTN_FOCUS : C_PANEL, cap || foc ? C_ACCENT : C_FRAME);
    if (cap) uidl_border_w(dl, r.x + 0.8F, r.y + 0.8F, r.w - 1.6F, r.h - 1.6F, C_ACCENT, 0.35F);
    const f32 lx = r.x, ly = r.y;
    shtitle(dl, lx + 4.0F, ly + 3.0F, 3.8F, C_TEXT, "LIVE");
    if (pad && connected) {
        const char *hint = cap ? "START: RELEASE CONTROLLER" : "A: TEST BUTTONS";
        shsub(dl, lx + r.w - 4.0F - shsub_w(hint, 3.0F), ly + 3.2F, 3.0F, cap ? C_TEXT : C_DIM, hint);
        if (cap) shsub(dl, lx + 24.0F, ly + 3.2F, 3.0F, C_TEXT, "CAPTURED: THE PAD ONLY LIGHTS THIS DISPLAY");
    }
    if (!have) {
        shtxt(dl, lx + 6.0F, ly + 22.0F, 3.6F, C_DIM, "NOT CONNECTED");
        return;
    }
    // the sticks: a square each with a cross, a dot where they point
    const f32 bs = 44.0F, top = ly + 11.0F;
    const UiRect sq[2] = { { lx + 8.0F, top, bs, bs }, { lx + 60.0F, top, bs, bs } };
    const s32 sv[2][2] = { { f.sx, f.sy }, { f.cx, f.cy } };
    const u32 sc[2] = { C_ACCENT, ui_rgba(250, 230, 60, 255) };
    for (s32 k = 0; k < 2; k++) {
        frame_rect(dl, sq[k], C_BTN, C_FRAME);
        uidl_line(dl, sq[k].x + bs * 0.5F, sq[k].y + 1.0F, sq[k].x + bs * 0.5F, sq[k].y + bs - 1.0F, C_FAINT);
        uidl_line(dl, sq[k].x + 1.0F, sq[k].y + bs * 0.5F, sq[k].x + bs - 1.0F, sq[k].y + bs * 0.5F, C_FAINT);
        const f32 px = sq[k].x + bs * 0.5F + (f32)sv[k][0] / 128.0F * bs * 0.5F, py = sq[k].y + bs * 0.5F - (f32)sv[k][1] / 128.0F * bs * 0.5F;
        uidl_rect(dl, px - 1.6F, py - 1.6F, 3.2F, 3.2F, sc[k]);
        shsub(dl, sq[k].x, sq[k].y + bs + 1.2F, 2.6F, C_DIM, k ? "C-STICK" : "STICK");
    }
    // the triggers
    for (s32 k = 0; k < 2; k++) {
        const f32 tv = (f32)(k ? f.r : f.l) / 255.0F, tx = lx + 114.0F + (f32)k * 9.0F;
        uidl_rect(dl, tx, top + bs * (1.0F - tv), 6.0F, bs * tv, C_GOOD);
        uidl_border(dl, tx, top, 6.0F, bs, C_FRAME);
        shsub(dl, tx + 0.5F, top + bs + 1.2F, 2.6F, C_DIM, k ? "R" : "L");
    }
    // the buttons, each a box that fills when it is down
    static const char *const kBits[12] = { "A", "B", "X", "Y", "Z", "L", "R", "S", "UP", "DOWN", "LEFT", "RIGHT" };
    const f32 bw = 24.0F, bh = 15.0F, bgx = 2.5F;
    for (s32 b = 0; b < 12; b++) {
        const bool on = (f.buttons >> b) & 1u;
        const UiRect br = { lx + 142.0F + (f32)(b % 6) * (bw + bgx), top + (f32)(b / 6) * (bh + bgx), bw, bh };
        frame_rect(dl, br, on ? C_ACCENT : C_BTN, on ? C_ACCENT : C_FRAME);
        const f32 th = 4.4F, tw = shsub_w(kBits[b], th);
        const f32 k2 = tw > bw - 2.0F ? (bw - 2.0F) / tw : 1.0F;
        shsub(dl, br.x + (bw - tw * k2) * 0.5F, br.y + (bh - th * k2) * 0.5F, th * k2, on ? ui_rgba(10, 12, 24, 255) : C_DIM, kBits[b]);
    }
    char nums[96];
    snprintf(nums, sizeof nums, "STICK %d, %d     C %d, %d     L %u     R %u", f.sx, f.sy, f.cx, f.cy, f.l, f.r);
    text_fit(dl, lx + 142.0F, top + 2.0F * (bh + bgx) + 2.0F, r.w - 146.0F, 3.4F, C_TEXT, nums);
    text_fit(dl, lx + 142.0F, top + 2.0F * (bh + bgx) + 8.0F, r.w - 146.0F, 2.6F, C_FAINT, "IN MELEE'S UNITS, AFTER THE NAME'S LAYOUT");
}

static void device_page(Shell *sh, UiDrawList *dl)
{
    InputDevice d[16];
    s32 n = shell_devices(sh, d, 16), at = -1;
    for (s32 i = 0; i < n; i++)
        if (ctlpos_eq(d[i].pos, sh->dev_pos)) at = i;
    if (at >= 0) sh->dev_kind = d[at].kind, sh->dev_index = d[at].index;   // (the device at the position now)
    const bool fake_pad = sh->fake.on && at >= 0 && sh->dev_kind == INPUT_DEV_PAD;   // ($SM_FAKE_DEVICES: a made-up pad, for captures)
    if (!ctledit_on(sh->dev_pos)) ctledit_begin(sh, sh->dev_pos, ctlpos_type(sh->dev_pos));
    char title[96];
    snprintf(title, sizeof title, "DEVICE  %s", at >= 0 ? d[at].name : "(DISCONNECTED)");
    {   // (a heading, fitted to the room left of BACK)
        f32 th = 6.0F, tw = shtitle_w(title, 1.0F);
        if (tw * th > 255.0F && tw > 0.0F) th = 255.0F / tw;
        shtitle(dl, 8.0F, 6.5F + (6.0F - th) * 0.5F, th, C_TEXT, title);
    }
    {   // the name entry over the page (ctlscreen.h): naming, or a leave that asked for a name
        const s32 m = ctledit_modal(sh, dl);
        if (m == 2) {
            shell_open(sh, SHELL_HOME);
            return;
        }
        if (m == 1) return;
    }
    if (button(sh, dl, (UiRect){ 270.0F, 5.0F, 42.0F, 9.0F }, "BACK", true) || (sh->back && sh->bind_action < 0)) {
        sh->back = false;
        if (ctledit_leave(sh)) shell_open(sh, SHELL_HOME);   // (unnamed changes: the name entry first, a second close discards)
        return;
    }
    const f32 x = 10.0F, w = 150.0F, rh = 7.0F;
    f32 y = 20.0F;
    {   // whose layout this device plays with: its position's NAME (the name list: unset, switch, or make one)
        char pt[64], v[24];
        const char *nm = ctledit_name();
        snprintf(v, sizeof v, "%s", nm[0] ? nm : "+");
        const UiRect nb = { x, y, w, rh - 1.0F };
        frame_rect(dl, nb, C_PANEL, C_FRAME);
        shsub(dl, nb.x + 2.0F, nb.y + 1.6F, 3.0F, C_DIM, "NAME");
        const UiRect vb = { nb.x + 40.0F, nb.y, 40.0F, nb.h };
        if (button(sh, dl, vb, v, true)) shell_names_popup(sh, sh->dev_pos, (UiRect){ vb.x, vb.y + vb.h, vb.w, 0.0F }, false);
        text_fit(dl, vb.x + vb.w + 3.0F, nb.y + 1.8F, nb.w - vb.w - 45.0F, 2.6F, C_DIM, ctlpos_title(sh->dev_pos, pt, sizeof pt));
        y += rh;
        text_fit(dl, x + 1.0F, y, w - 2.0F, 2.6F, C_FAINT,
                 nm[0] ? "THIS CONTROLLER PLAYS WITH THE NAME'S LAYOUT FOR ITS TYPE: CHANGES ARE SAVED AS YOU GO"
                       : "NO NAME: THE DEFAULTS. CHANGE SOMETHING AND YOU NAME IT BEFORE LEAVING (OR LEAVE TWICE TO DISCARD)");
        y += 5.0F;
    }
    CtlProfile *lay = ctledit_layout();
    if (sh->dev_kind == INPUT_DEV_KEYBOARD) {
        s32 half = sh->dev_pos.a & 1;
        const s32 *def = settings_default_keys(half);
        if (sh->bind_action >= 0 && sh->key_captured >= 0) {
            lay->keys[sh->bind_action] = (s16)(sh->key_captured == def[sh->bind_action] ? 0 : sh->key_captured);
            sh->bind_action = -1;
            ctledit_touch(sh);
        }
        const f32 cw2 = (w + 2.0F * 8.0F), colx[2] = { x, x + cw2 / 2.0F + 4.0F };   // (two columns: the live panel takes the bottom)
        const s32 per = (KEY_ACTIONS + 1) / 2;
        if (button(sh, dl, (UiRect){ colx[1] + cw2 / 2.0F + 4.0F, y, 300.0F - colx[1] - cw2 / 2.0F, rh - 1.0F }, "OPTIONS: CONTROLS", true)) {
            ctlscreen_open(sh);   // (the keyboard layout's game options: the session goes on there)
            return;
        }
        for (s32 a = 0; a < KEY_ACTIONS; a++) {
            UiRect r = { colx[a / per], y + (f32)(a % per) * rh, cw2 / 2.0F - 2.0F, rh - 1.0F };
            bool waiting = sh->bind_action == a;
            char lab[64];
            snprintf(lab, sizeof lab, "%s", waiting ? "PRESS A KEY (ESC CANCELS)" : key_name(lay->keys[a] > 0 ? lay->keys[a] : def[a]));
            if (button(sh, dl, r, "", true) && sh->bind_action < 0) sh->bind_action = a;
            text_fit(dl, r.x + 2.0F, r.y + 1.6F, r.w * 0.5F - 2.0F, 3.2F, C_DIM, kKeyActionNames[a]);
            text_fit(dl, r.x + r.w * 0.5F, r.y + 1.6F, r.w * 0.5F - 2.0F, 3.2F, waiting ? C_ACCENT : lay->keys[a] > 0 ? C_ACCENT : C_TEXT, lab);
        }
        y += (f32)per * rh;
        if (button(sh, dl, (UiRect){ x, y + 1.0F, cw2 / 2.0F - 2.0F, rh - 1.0F }, "RESTORE DEFAULT KEYS", true)) {
            memset(lay->keys, 0, sizeof lay->keys);
            ctledit_touch(sh);
        }
        {   // the walk key's lean (was the settings' KEYBOARD WALK; a keyboard layout's since 2026-12-17)
            const s32 wv0 = ctlp_get(lay, CTLP_TAB_ALL, CTL_F_WALK);
            s32 wp = wv0 >= CTL_WALK_MIN && wv0 <= CTL_WALK_MAX ? wv0 : CTL_WALK_DEFAULT;
            char wv[16];
            snprintf(wv, sizeof wv, "%d%%", (int)wp);
            const s32 dw = cycler(sh, dl, (UiRect){ colx[1], y + 1.0F, cw2 / 2.0F - 2.0F, rh - 1.0F }, "WALK LEAN", wv);
            if (dw) {
                wp += 5 * dw;
                if (wp > CTL_WALK_MAX) wp = CTL_WALK_MIN;
                if (wp < CTL_WALK_MIN) wp = CTL_WALK_MAX;
                ctlp_set(lay, CTLP_TAB_ALL, CTL_F_WALK, wp == CTL_WALK_DEFAULT ? 0 : wp);
                ctledit_touch(sh);
            }
        }
    } else {
        // the buttons' actions, the deadzone and the options: the name's layout for this type (the CONTROLS screen, ctlscreen.h)
        if (button(sh, dl, (UiRect){ x, y, w, rh }, "BUTTONS AND OPTIONS: CONTROLS", true)) {
            ctlscreen_open(sh);   // (this position's layout: the session goes on there)
            return;
        }
        y += rh + 3.0F;   // (Brawl's partial shield: the layout's Brawl tab, TRIGGER SHIELD)
        s32 gc = at >= 0 ? d[at].gc_port : -1;
        if (gc >= 0) {
            if (button(sh, dl, (UiRect){ x, y, w, rh + 1.0F }, "RE-ORIGIN (HANDS OFF THE STICKS)", true))
                shell_message(sh, gcadapter_reorigin(gc) ? "RE-ORIGINED: THE STICKS AND TRIGGERS AT REST ARE THE NEW CENTRE" : "THE PORT IS EMPTY");
            y += rh + 3.0F;
            GcRaw raw, org;
            if (gcadapter_raw(gc, &raw, &org)) {
                char l1[96], l2[96];
                snprintf(l1, sizeof l1, "STICK %u, %u     C %u, %u     L %u     R %u", raw.sx, raw.sy, raw.cx, raw.cy, raw.l, raw.r);
                snprintf(l2, sizeof l2, "STICK %u, %u     C %u, %u     L %u     R %u", org.sx, org.sy, org.cx, org.cy, org.l, org.r);
                const f32 nx = x + shtxt_w("ORIGIN ", 3.0F);   // (proportional type: the numbers start in one column)
                shtxt(dl, x, y, 3.0F, C_DIM, "RAW");
                shtxt(dl, nx, y, 3.0F, C_DIM, l1);
                shtxt(dl, x, y + 4.5F, 3.0F, C_DIM, "ORIGIN");
                shtxt(dl, nx, y + 4.5F, 3.0F, C_DIM, l2);
            }
            text_fit(dl, x, y + 9.5F, w, 2.6F, C_FAINT, "X+Y+START HELD 3 S ON THE PAD DOES THE SAME");
        } else if (at >= 0 && d[at].rt_port >= 0) {
            // tools/padrouter holds the adapter (docs/PLAYTEST.md): it takes each port's origin itself
            text_fit(dl, x, y, w, 2.8F, C_FAINT, "PADROUTER: THE ROUTER TAKES THE ORIGIN (X+Y+START HELD 3 S ON THE PAD)");
            s32 m = prclient_mode();
            char rl[96];
            snprintf(rl, sizeof rl, "ROUTING: %s%s", m >= 0 ? kPlModeNames[m] : "NO ROUTER", m >= 0 && !prclient_live() ? " (NEUTRAL HERE)" : "");
            for (char *c = rl; *c; c++) *c = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
            text_fit(dl, x, y + 4.0F, w, 2.8F, C_DIM, rl);
        } else if (at >= 0) {
            text_fit(dl, x, y, w, 2.8F, C_FAINT, "SDL GAMEPAD: CALIBRATED BY SDL (NO ORIGIN TO TAKE)");
        }
    }
    live_panel(sh, dl, (UiRect){ 8.0F, 103.0F, 304.0F, 70.0F }, at >= 0 || fake_pad);
}

// The games page; IMPORT REPORTS (beside BACK) once a source has an import report: the app shows their folder.
// SSB64's character profiles, from the player's ROM.
static ShellAction characters_page(Shell *sh, UiDrawList *dl)
{
    static s32 who;
    if (sh->back) {   // (B, as the original)
        shell_open(sh, SHELL_HOME);
        return SHELL_ACT_NONE;
    }
    sh->accept = false;   // (left / right or a tap on an arrow turns the page: nothing to press)
    if (sh->nav_dx) who = (who + 12 + (sh->nav_dx > 0 ? 1 : -1)) % 12;
    // the original's 320x240 screen at 3/4 size, centred: x = 40 + 0.75 px, y = 0.75 px
    uidl_rect(dl, -UI_SPACE_W, -UI_SPACE_H, 3.0F * UI_SPACE_W, 3.0F * UI_SPACE_H, 0xFF000000u);   // (past the 16:9 area: a wider screen's sides)
    const s32 page = dl->count;   // what follows is zoomed as one
    uidl_image(dl, 15.5F, -10.0F, 126.0F, 126.0F, UI_IMG_SERIES(MGAME_SSB64, who), 0xFF30343Cu, UI_IMGF_CONTAIN);   // the series emblem
    uidl_image(dl, 40.0F, 0.0F, 240.0F, 180.0F, UI_IMG_SSB64_PROFILE(0, who), 0xFFFFFFFFu, 0);
    uidl_image(dl, -150.0F, 0.0F, 197.75F, 180.0F, UI_IMG_SSB64_PROFILE(4, who), 0xFFFFFFFFu, 0);   // the outline, on to the screen's edge
    const u32 move = (u32)g_ssb64_data_move;
    if (move < 3u) uidl_image(dl, 40.0F, 0.0F, 240.0F, 180.0F, UI_IMG_SSB64_PROFILE(1 + move, who), 0xFFFFFFFFu, 0);
    // the fighter doing its specials, on the original's viewport (10..310 x 10..230)
    static s32 shown = -1;
    static u64 since;
    if (shown != who) shown = who, since = SDL_GetTicks(), g_ssb64_data_move = -1;
    uidl_model(dl, 47.5F, 7.5F, 225.0F, 165.0F, UI_MODEL_SSB64_DATA, (u32)who, (u32)((SDL_GetTicks() - since) * 60u / 1000u), 0u);
    // zoomed to fill the height: every picture and the fighter by the same factor, so nothing moves against the rest
    for (s32 i = page; i < dl->count; i++) {
        UiCmd *c = &dl->cmd[i];
        c->x = 160.0F + (c->x - 160.0F) * 1.12F, c->y = 90.0F + (c->y - 92.5F) * 1.12F;
        c->w *= 1.12F, c->h *= 1.12F;
    }
    // tap areas over the arrows: the stops without their drawing
    const s32 drawn = dl->count;
    if (button(sh, dl, (UiRect){ 233.9F, 13.8F, 15.7F, 22.4F }, "<", true)) who = (who + 11) % 12;
    if (button(sh, dl, (UiRect){ 251.8F, 13.8F, 15.7F, 22.4F }, ">", true)) who = (who + 1) % 12;
    dl->count = drawn;
    return SHELL_ACT_NONE;
}

static ShellAction games_page(Shell *sh, const ShellSession *ss, UiDrawList *dl)
{
    shtitle(dl, 8.0F, 6.0F, 8.0F, C_TEXT, "GAMES");
    if (button(sh, dl, (UiRect){ 262.0F, 5.0F, 50.0F, 9.0F }, "BACK", true) || sh->back) {
        shell_open(sh, SHELL_HOME);
        return SHELL_ACT_NONE;
    }
    if (library_panel(sh, ss, dl, (UiRect){ 0.0F, 17.0F, 320.0F, 150.0F }) && button(sh, dl, (UiRect){ 196.0F, 5.0F, 62.0F, 9.0F }, "IMPORT REPORTS", true))
        return SHELL_ACT_IMPORT_REPORTS;
    return SHELL_ACT_NONE;
}

// A settings row's value: "< VALUE >" in a frame, the row's label recorded for the driver (the label itself is drawn beside it).
// -1/+1 when stepped (left/right while focused; a click or A is +1), as cycler().
static s32 value_cycler(Shell *sh, UiDrawList *dl, UiRect r, const char *label, const char *value)
{
    const s32 id = stop_named(sh, r, label);
    const bool foc = focused(sh, id);
    frame_rect(dl, r, foc ? C_BTN_FOCUS : C_BTN, foc ? C_ACCENT : C_FRAME);
    char v[80];
    snprintf(v, sizeof v, "<  %s  >", value);
    text_fit_c(dl, r.x + 2.0F, r.y + (r.h - 3.4F) * 0.5F, r.w - 4.0F, 3.4F, foc ? C_ACCENT : C_TEXT, v);
    if (foc && sh->nav_dx) return sh->nav_dx;
    if ((sh->clicked && hovered(sh, r)) || (foc && sh->accept)) return 1;
    return 0;
}

// A settings row's value that opens a page: the value in a button (the row's label recorded for the driver). True when activated.
static bool value_button(Shell *sh, UiDrawList *dl, UiRect r, const char *label, const char *value)
{
    const s32 id = stop_named(sh, r, label);
    const bool foc = focused(sh, id);
    frame_rect(dl, r, foc ? C_BTN_FOCUS : C_BTN, foc ? C_ACCENT : C_FRAME);
    text_fit_c(dl, r.x + 2.0F, r.y + (r.h - 3.4F) * 0.5F, r.w - 4.0F, 3.4F, foc ? C_ACCENT : C_TEXT, value);
    return (sh->clicked && hovered(sh, r)) || (foc && sh->accept);
}

// The settings page (overlay.h's table): the sections as tabs (VIDEO, AUDIO, CONTROLS, NETWORK, FOLDERS, and DEBUG with
// $SM_SHELL_DEBUG), each row its label and one-line explanation on the left and its value on the right. Focus order: the tabs
// (left / right on one switches to its neighbour), the rows, BACK. Q / E, Page Up / Down and a pad's shoulders change the tab.
static void settings_page(Shell *sh, UiDrawList *dl, const f32 vis[4])
{
    shtitle(dl, 8.0F, 6.0F, 8.0F, C_TEXT, "SETTINGS");
    shtxt(dl, 8.0F, 16.0F, 2.8F, C_FAINT, "THIS COMPUTER ONLY: NOTHING HERE REACHES THE GAME'S STATE. SAVED AS YOU GO");
    const s32 ntabs = sh->debug ? OV_SECTIONS : OV_DEBUG;
    if (sh->settings_tab < 0 || sh->settings_tab >= ntabs) sh->settings_tab = 0;
    if (sh->page) {
        sh->settings_tab = (sh->settings_tab + sh->page + ntabs) % ntabs;
        sh->focus = sh->settings_tab, sh->scroll = 0;
    }
    {   // the tabs
        const f32 tx = 8.0F, tw_all = 304.0F, gap = 2.0F, tw = (tw_all - gap * (f32)(ntabs - 1)) / (f32)ntabs, ty = 22.0F, th = 8.0F;
        s32 to = -1;   // (a step on a focused tab: applied after the strip, so the tab it lands on doesn't take the same step)
        for (s32 t = 0; t < ntabs; t++) {
            const UiRect r = { tx + (f32)t * (tw + gap), ty, tw, th };
            const s32 id = stop_named(sh, r, kOverlaySectionNames[t]);
            const bool foc = focused(sh, id), on = t == sh->settings_tab;
            frame_rect(dl, r, on ? C_BTN_FOCUS : C_BTN, foc ? C_ACCENT : C_FRAME);
            sub_fit_c(dl, r.x + 2.0F, r.y + 2.2F, r.w - 4.0F, 3.8F, on || foc ? C_TEXT : C_DIM, kOverlaySectionNames[t]);
            if (on) uidl_rect(dl, r.x + 1.0F, r.y + r.h - 1.4F, r.w - 2.0F, 0.6F, C_ACCENT);
            if ((sh->clicked && hovered(sh, r)) || (foc && sh->accept)) sh->settings_tab = t, sh->scroll = 0;
            if (foc && sh->nav_dx) to = (t + sh->nav_dx + ntabs) % ntabs;
        }
        if (to >= 0) sh->settings_tab = to, sh->focus = to, sh->scroll = 0;
    }
    s32 rows[64];
    const s32 nrows = overlay_section_rows(sh->settings_tab, rows, 64);
    const f32 lx = 14.0F, lw = 150.0F, vx = 170.0F, vw = 136.0F, rh = 11.5F, y0 = 35.0F;
    s32 fit = (s32)((vis[3] - 8.0F - y0) / rh);
    if (fit > nrows) fit = nrows;
    if (fit < 1) fit = 1;
    const s32 first = sh->nstops;   // the rows' stops start here (a row above or below the window still counts one: the ids stay put)
    const s32 fr = sh->focus - first;
    if (sh->wheel_down) sh->scroll += 2;
    if (sh->wheel_up) sh->scroll -= 2;
    if (fr >= 0 && fr < nrows && fr < sh->scroll) sh->scroll = fr;
    if (fr >= 0 && fr < nrows && fr >= sh->scroll + fit) sh->scroll = fr - fit + 1;
    if (sh->scroll > nrows - fit) sh->scroll = nrows - fit;
    if (sh->scroll < 0) sh->scroll = 0;
    sh->nstops += sh->scroll;
    for (s32 k = sh->scroll; k < sh->scroll + fit; k++) {
        const s32 row = rows[k];
        const f32 y = y0 + rh * (f32)(k - sh->scroll);
        char label[64], value[96];
        overlay_describe(sh->ls, row, label, value, sizeof label);
        if (k > sh->scroll) uidl_line(dl, lx, y - 0.9F, vx + vw, y - 0.9F, C_FAINT);
        shsub(dl, lx, y + 1.2F, 3.6F, C_TEXT, label);
        text_fit(dl, lx, y + 5.9F, lw, 2.5F, C_DIM, overlay_help(row));
        const UiRect vr = { vx, y + 1.0F, vw, 8.0F };
        switch (overlay_kind(row)) {
        case OVK_CYCLE: {
            const s32 d = value_cycler(sh, dl, vr, label, value);
            if (d) {
                overlay_change(&sh->settings, sh->ls, row, d);
                sh->conn.players = sh->ls->room_players;   // (ROOM SIZE: the host page's copy follows)
            }
            break;
        }
        case OVK_PORT: {
            textfield_mask(sh, dl, vr, label, sh->host_port, sizeof sh->host_port, false, false);
            const s32 port = atoi(sh->host_port);
            if (sh->editing < 0 && port >= 1024 && port <= 65535 && port != sh->ls->host_port) sh->ls->host_port = port, sh->settings.dirty = true;
            break;
        }
        case OVK_THEMES_DIR: {
            char before[SETTINGS_STR];
            snprintf(before, sizeof before, "%s", sh->ls->themes_dir);
            textfield_mask(sh, dl, vr, label, sh->ls->themes_dir, sizeof sh->ls->themes_dir, false, false);
            if (strcmp(before, sh->ls->themes_dir)) sh->settings.dirty = true;
            if (!sh->ls->themes_dir[0] && sh->editing < 0) {   // (empty: the default folder, faint, where the text would be)
                char def[1024];
                theme_user_dir("", def, sizeof def);
                text_fit(dl, vr.x + 2.0F, vr.y + 2.5F, vr.w - 4.0F, 3.0F, C_FAINT, def);
            }
            break;
        }
        case OVK_INRULE: {   // the room's input rules (ctlroom.h): what they set, and their page (BACK returns here)
            char v[160];
            ctlroom_rule_summary(ctlroom_rule(), v, sizeof v);
            if (!v[0]) snprintf(v, sizeof v, "PLAYERS CHOOSE");
            if (value_button(sh, dl, vr, label, v)) {
                ctlroom_open_rules(sh);
                return;
            }
            break;
        }
        case OVK_STORAGE: {   // the cache's use and the portraits' size (storage.h): a summary, and its page (BACK returns here)
            char v[64];
            storage_summary(v, sizeof v);
            if (value_button(sh, dl, vr, label, v)) {
                storage_open(sh);
                return;
            }
            break;
        }
        case OVK_GAMES: {
            LibraryEntry le[LIBRARY_MAX];
            s32 n = library_list(le, LIBRARY_MAX), ok = 0;
            for (s32 i = 0; i < n; i++) ok += le[i].state == LIB_READY;
            char v[48];
            snprintf(v, sizeof v, "%d READY: OPEN THE GAMES PAGE", (int)ok);
            if (value_button(sh, dl, vr, label, v)) {
                shell_open(sh, SHELL_GAMES);
                return;
            }
            break;
        }
        case OVK_CACHE:
        case OVK_SETTINGS_DIR: {   // (a path to read: a stop all the same, so the rows' ids stay one each)
            char path[1024];
            if (overlay_kind(row) == OVK_CACHE) snprintf(path, sizeof path, "%s", sm_cache_root());
            else settings_dir(path, sizeof path);
            const s32 id = stop_named(sh, vr, label);
            frame_rect(dl, vr, C_DIM_BG, focused(sh, id) ? C_ACCENT : C_FRAME);
            text_fit(dl, vr.x + 2.0F, vr.y + 2.5F, vr.w - 4.0F, 3.0F, C_DIM, path);
            break;
        }
        }
    }
    sh->nstops += nrows - (sh->scroll + fit);
    if (nrows > fit) {   // (more rows than the window holds: where the view is)
        char m[32];
        snprintf(m, sizeof m, "%d-%d OF %d", (int)sh->scroll + 1, (int)(sh->scroll + fit), (int)nrows);
        shtxt(dl, vx + vw - shtxt_w(m, 2.4F), y0 - 2.7F, 2.4F, C_FAINT, m);
    }
    if (button(sh, dl, (UiRect){ 262.0F, 5.0F, 50.0F, 9.0F }, "BACK", true) || (sh->back && sh->editing < 0)) {
        shell_open(sh, SHELL_HOME);
        return;
    }
    // a playtest's sound (docs/PLAYTEST.md "Sound"; after the rows, so their focus ids stay): each side muted / unmuted live,
    // through the router when it is there (as the chord + D-pad right, Shift+F9 / Ctrl+F9)
    if (prclient_enabled() || prclient_sound_off()) {
        if (button(sh, dl, (UiRect){ 148.0F, 5.0F, 56.0F, 9.0F }, prclient_sound_off() ? "APP: MUTED" : "APP: SOUND ON", true))
            prclient_sound_cmd(PL_SIDE_ENGINE);
        s32 emu = prclient_emu_sound_off();
        if (button(sh, dl, (UiRect){ 206.0F, 5.0F, 54.0F, 9.0F }, emu < 0 ? "EMU: NO ROUTER" : emu ? "EMU: MUTED" : "EMU: SOUND ON",
                   emu >= 0))
            prclient_sound_cmd(PL_SIDE_EMU);
    }
}

// Lines of at most `w` UI units from s, broken at spaces (or anywhere in a long path), up to `max` of them.
static void wrapped(UiDrawList *dl, f32 x, f32 y, f32 w, f32 h, u32 col, const char *s, s32 max)
{
    for (s32 line = 0; *s && line < max; line++, y += h * 1.4F) {
        s32 n = (s32)strlen(s);
        // the longest run that fits w (measured: the type is proportional), broken at a space when one is near
        char probe[256];
        s32 per = 1;
        for (; per < n && per < 255; per++) {
            snprintf(probe, sizeof probe, "%.*s", (int)(per + 1), s);
            if (shtxt_w(probe, h) > w) break;
        }
        if (n > per) {
            n = per;
            for (s32 k = per; k > per / 2; k--)
                if (s[k] == ' ') {
                    n = k;
                    break;
                }
        }
        char piece[256];
        snprintf(piece, sizeof piece, "%.*s", n < 255 ? (int)n : 255, s);
        shtxt(dl, x, y, h, col, piece);
        s += n;
        while (*s == ' ') s++;
    }
}

static ShellAction report_page(Shell *sh, const ShellSession *ss, UiDrawList *dl)
{
    ShellAction act = SHELL_ACT_NONE;
    ReportSend *r = ss->report;
    // the report is saved, never uploaded (reportsend.h): the page says SAVE and opens the folder
    shtitle(dl, 8.0F, 6.0F, 8.0F, C_TEXT, "SAVE A REPORT");
    shtxt(dl, 8.0F, 16.0F, 2.8F, C_FAINT, "FOR THE DEVELOPER, WHEN SOMETHING WENT WRONG: WHAT HAPPENED ON THIS COMPUTER");
    if (button(sh, dl, (UiRect){ 262.0F, 5.0F, 50.0F, 9.0F }, "BACK", true) || sh->back || !r) {
        shell_open(sh, SHELL_HOME);
        return act;
    }
    ReportState st = reportsend_state(r);
    bool busy = st == REPORT_ZIPPING;
    // what goes: the files, newest first, and the total
    const f32 x = 40.0F, w = 240.0F;
    frame_rect(dl, (UiRect){ x, 22.0F, w, 72.0F }, C_PANEL, C_FRAME);
    shsub(dl, x + 3.0F, 25.0F, 3.4F, C_TEXT, "WHAT IS SAVED");
    f32 y = 31.0F;
    for (s32 i = 0; i < r->plan.n && i < 10; i++, y += 4.6F) {
        char sz[24];
        u64 b = r->plan.item[i].size;
        if (b >= 1048576u) snprintf(sz, sizeof sz, "%.1f MB", (double)b / 1048576.0);
        else snprintf(sz, sizeof sz, "%.0f KB", (double)b / 1024.0 + 0.5);
        text_fit(dl, x + 4.0F, y, w - 40.0F, 3.0F, C_DIM, r->plan.item[i].name);
        shtxt(dl, x + w - 4.0F - shtxt_w(sz, 3.0F), y, 3.0F, C_DIM, sz);
    }
    if (!r->plan.n) shtxt(dl, x + 4.0F, y, 3.0F, C_BAD, "NOTHING YET: NO LOG IN THE LOG FOLDER");
    char tot[96];
    snprintf(tot, sizeof tot, "%d FILES, %.1f MB BEFORE COMPRESSION", (int)r->plan.n, (double)r->plan.total / 1048576.0);
    shtxt(dl, x + 3.0F, 22.0F + 72.0F - 11.0F, 3.0F, C_TEXT, tot);
    text_fit(dl, x + 3.0F, 22.0F + 72.0F - 6.0F, w - 6.0F, 2.6F, C_FAINT,
             "YOUR FOLDERS, GAME FILES AND KEYS ARE NOT IN THEM: THE LOGS SAY <HOME>, <ROM:MELEE> ...");
    const char *label = st == REPORT_SAVED  ? "SAVE ANOTHER"
                        : st == REPORT_FAILED ? "TRY AGAIN"
                        : busy                ? "SAVING..."
                                              : "SAVE";
    if (button(sh, dl, (UiRect){ x + w * 0.25F, 98.0F, w * 0.5F, 11.0F }, label, !busy && r->plan.n > 0)) act = SHELL_ACT_REPORT_SEND;
    // the folder the zips are kept in: offered whenever one is (or will be) there to send by hand
    const UiRect folder = { x + w * 0.25F, 150.0F, w * 0.5F, 9.0F };
    // where it goes
    y = 114.0F;
    if (st == REPORT_IDLE) {
        text_center(dl, 160.0F, y, 3.0F, C_DIM, "NOTHING LEAVES THIS COMPUTER:");
        text_center(dl, 160.0F, y + 5.0F, 3.0F, C_DIM, "THE REPORT IS SAVED IN THE APP'S REPORTS FOLDER, TO SEND BY HAND");
        if (button(sh, dl, folder, "OPEN FOLDER", true)) act = SHELL_ACT_REPORT_FOLDER;
    } else if (st == REPORT_SAVED) {
        text_center(dl, 160.0F, y, 3.2F, C_GOOD, "SAVED. SEND THIS FILE TO THE DEVELOPER BY HAND:");
        wrapped(dl, x, y + 6.0F, w, 2.8F, C_TEXT, r->zip, 3);
        if (button(sh, dl, folder, "OPEN FOLDER", true)) act = SHELL_ACT_REPORT_FOLDER;
    } else if (st == REPORT_ZIPPING) {
        text_center(dl, 160.0F, y, 3.6F, C_DIM, "PACKING THE FILES...");
    } else if (st == REPORT_FAILED) {
        text_center(dl, 160.0F, y, 3.4F, C_BAD, "NOT SAVED");
        wrapped(dl, x, y + 6.0F, w, 3.0F, C_TEXT, r->error, 5);
        if (r->zip[0] && button(sh, dl, folder, "OPEN FOLDER", true)) act = SHELL_ACT_REPORT_FOLDER;
    }
    return act;
}

// --- the frame ------------------------------------------------------------------------------------

ShellAction shell_frame(Shell *sh, const ShellSession *ss, const f32 vis[4], UiDrawList *dl, u64 now_ns)
{
    memcpy(s_vis, vis, sizeof s_vis);
    sh->sfx_ev = UISFX_NONE;
    sh->sfx_out = UISFX_NONE;
    const ShellScreen screen0 = sh->screen;
    const bool open0 = sh->open, popup0 = sh->night_popup, card0 = sh->credit_modal;
    {   // the game's song for the audio panel's card; its placeholder cover takes its shades from the title
        FakeNowPlaying *lv = &sh->np_live;
        lv->on = ss->song_title && ss->song_title[0];
        lv->variant = sh->np.variant;
        snprintf(lv->title, sizeof lv->title, "%s", lv->on ? ss->song_title : "");
        snprintf(lv->artist, sizeof lv->artist, "%s", lv->on && ss->song_artist ? ss->song_artist : "");
        u32 h = 2166136261u;
        for (const char *c = lv->title; *c; c++) h = (h ^ (u8)*c) * 16777619u;
        lv->art_seed = (int)(h & 0xFFFFu);
    }
    wisp_backs(sh, dl);
    sh->nwisps = 0;
    sh->cover_on = false;
    sh->ncredit_thumb = 0;
    sh->wisp_screen = sh->screen;
    sh->now_ns = now_ns;
    ShellAction act = SHELL_ACT_NONE;
    if (!sh->open) {
        // over a session: the MENU tab while the mouse moves; the top edge or the tab opens the shell
        if (ss->running && now_ns < sh->hint_until_ns && strcmp(SDL_GetPlatform(), "Android")) {   // (Android has a MENU touch button)
            UiRect tab = { 140.0F, vis[1], 40.0F, 8.0F };
            frame_rect(dl, tab, C_DIM_BG, C_FRAME);
            text_center(dl, 160.0F, vis[1] + 2.2F, 3.6F, C_TEXT, "MENU");
            bool edge = sh->mouse_moved && sh->my <= vis[1] + 2.5F;
            if (edge || (sh->clicked && hovered(sh, tab))) shell_open(sh, SHELL_HOME);
        }
        if (!sh->open) {
            if (ss->running) shcredit_tv_closed(sh, dl, vis);   // (the Random button's TV card, while a cursor rests on it)
            goto done;
        }
    }
    // the first pad or key press after the mouse left only brings the remembered focus back
    if (sh->focus_hidden && (sh->nav_dy || sh->nav_dx || sh->accept || sh->enter)) {
        sh->focus_hidden = false;
        sh->nav_dy = sh->nav_dx = 0;
        sh->accept = sh->enter = false;
    }
    // navigation from the last frame's stop count
    if (sh->prev_nstops > 0 && sh->editing < 0 && sh->bind_action < 0) {
        sh->focus += sh->nav_dy;
        while (sh->focus < 0) sh->focus += sh->prev_nstops;
        while (sh->focus >= sh->prev_nstops) sh->focus -= sh->prev_nstops;
    }
    shell_osk_input(sh);   // (a text field being typed into: the pad types on the on-screen keyboard, before the page reads it)
    const bool back_in = sh->back;   // (a B / Esc press the pages will see)
    sh->nstops = 0;
    sh->near_d = 1.0e9F;
    memset(sh->stop_label, 0, sizeof sh->stop_label);   // (refilled as the page draws; shell_drive reads the last frame's)
    if (ss->running) uidl_rect(dl, vis[0], vis[1], vis[2] - vis[0], vis[3] - vis[1], C_DIM_BG);
    else (void)0;   // (mockup: no opaque launch fill; the theme background shows through)
    NpopHeld npop_held = { 0 };   // the controller-name list holds the page's input while it is open (it is drawn over the page)
    const bool npop = sh->npop;
    if (npop) {
        npop_held = (NpopHeld){ sh->clicked, sh->accept, sh->back, sh->enter, sh->nav_dy, sh->nav_dx, sh->page };
        sh->clicked = sh->accept = sh->back = sh->enter = sh->alt = false;
        sh->nav_dy = sh->nav_dx = sh->page = sh->key = 0;
    }
    switch (sh->screen) {
    case SHELL_HOME: act = home(sh, ss, dl); break;
    case SHELL_DEVICE: device_page(sh, dl); break;
    case SHELL_ONLINE: act = online_page(sh, ss, dl); break;
    case SHELL_HOSTROOM: act = host_page(sh, ss, dl); break;
    case SHELL_JOINROOM: act = join_page(sh, ss, dl); break;
    case SHELL_ROOM: act = room_page(sh, ss, dl); break;
    case SHELL_SETTINGS: settings_page(sh, dl, vis); break;
    case SHELL_REPORT: act = report_page(sh, ss, dl); break;
    case SHELL_CHARACTERS: act = characters_page(sh, dl); break;
    case SHELL_GAMES: act = games_page(sh, ss, dl); break;
    case SHELL_TROPHY:
        if (trophyscreen_page(sh, dl, vis, now_ns)) {
            trophyscreen_release();
            shell_open(sh, SHELL_HOME);
        }
        break;
    case SHELL_ASSETS:
        if (assetscreen_page(sh, dl, vis, now_ns)) {
            assetscreen_release();
            shell_open(sh, SHELL_HOME);
        }
        break;
    case SHELL_CONTROLS:
        if (ctlscreen_page(sh, dl, vis)) shell_open(sh, ctlscreen_return_screen());
        break;
    case SHELL_INRULE:
        if (ctlroom_rules_page(sh, dl, vis)) shell_open(sh, SHELL_SETTINGS);   // (reached from SETTINGS > NETWORK)
        break;
    case SHELL_STORAGE:
        if (storage_page(sh, dl, vis)) shell_open(sh, SHELL_SETTINGS);   // (reached from SETTINGS > FOLDERS)
        break;
    }
    if (npop && sh->npop) names_popup(sh, &npop_held, dl);
    shell_osk_draw(sh, dl);   // (over the page: while a text field is being typed into)
    if (sh->message[0] && now_ns - sh->message_ns < 8000000000ull) text_center(dl, 160.0F, 166.0F, 3.4F, C_ACCENT, sh->message);
    sh->prev_nstops = sh->nstops;
    if (sh->mouse_moved && !sh->mouse_down && sh->nstops > 0 && sh->near_d > 14.0F) sh->focus_hidden = true;   // (the mouse is well away from every button)
    if (act == SHELL_ACT_RESUME) shell_close(sh);
    // the shell's sounds: what the frame did, beyond the button presses the widgets noted (uisfx.h)
    if (open0) {
        if (act == SHELL_ACT_PLAY_LOCAL || (act == SHELL_ACT_CONNECT && !sh->conn.create)) shell_sfx(sh, UISFX_PLAY);
        else if (act == SHELL_ACT_LEAVE) shell_sfx(sh, UISFX_LEAVE);
        else if (sh->screen != screen0 ? screen_depth(sh->screen) < screen_depth(screen0)
                                       : back_in && (act == SHELL_ACT_RESUME || screen0 != SHELL_HOME || (popup0 && !sh->night_popup) || (card0 && !sh->credit_modal)))
            shell_sfx(sh, UISFX_BACK);
    }
done:
    sh->sfx_out = sh->sfx_ev;
    sh->mouse_moved = sh->clicked = sh->wheel_up = sh->wheel_down = false;
    sh->nav_dy = sh->nav_dx = 0;
    sh->accept = sh->back = sh->tab = sh->enter = sh->alt = sh->pad_start = sh->esc = false;
    sh->page = 0;
    sh->typed[0] = 0;
    sh->key = 0;
    sh->backspace = 0;
    sh->key_captured = -1;
    return act;
}
