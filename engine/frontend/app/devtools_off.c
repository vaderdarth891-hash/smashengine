// devtools_off.c — what a build without SM_DEV_TOOLS has in place of the developer tools (CMakeLists.txt SM_DEV_APP_REGEX,
// FRONTEND "Developer tools and the release build"): the studios, the asset browser, the trophy gallery, the trailer and the
// stage cycle are not compiled, and these stand in for their entry points. main.c refuses the tools' options before any of this is reached (dev_option_refused);
// an open that still arrives says so on stderr and opens nothing. Every query answers "closed", "nothing", "not in this build".
#include <stdio.h>

#include "asset_providers.h"
#include "assetjobs.h"
#include "assetscreen.h"
#include "rhstudio.h"
#include "stagecycle.h"
#include "studio.h"
#include "trailer.h"
#include "trophyscreen.h"

static void not_here(const char *what) { fprintf(stderr, "smashengine: the %s is a developer tool, not in this build\n", what); }

// --- the studios (studio.h, rhstudio.h) ---
void skinstudio_open(const StudioEnv *env, const StudioArgs *args) { (void)env, (void)args, not_here("skin studio"); }
bool skinstudio_is_open(void) { return false; }
void skinstudio_frame(void) {}
bool skinstudio_busy(void) { return false; }
void skinstudio_pre_frame(void) {}
void skinstudio_shutdown(void) {}

void posestudio_open(const PoseStudioEnv *env, const PoseStudioArgs *args) { (void)env, (void)args, not_here("pose studio"); }
bool posestudio_is_open(void) { return false; }
void posestudio_frame(void) {}
void posestudio_pre_frame(void) {}
bool posestudio_busy(void) { return false; }
void posestudio_shutdown(void) {}
const struct FSession *posestudio_models_session(void) { return NULL; }

void lookstudio_open(const LookStudioEnv *env, const LookStudioArgs *args) { (void)env, (void)args, not_here("look studio"); }
bool lookstudio_is_open(void) { return false; }
void lookstudio_frame(void) {}
bool lookstudio_busy(void) { return false; }
void lookstudio_shutdown(void) {}

void bumperstudio_open(const BumperStudioEnv *env, const char *game) { (void)env, (void)game, not_here("victory studio"); }
bool bumperstudio_is_open(void) { return false; }
void bumperstudio_frame(void) {}
bool bumperstudio_busy(void) { return false; }
void bumperstudio_drop(const char *path) { (void)path; }
void bumperstudio_pre_frame(void) {}
void bumperstudio_shutdown(void) {}

void silab_open(struct Models *models, const struct SessionContent *content) { (void)models, (void)content, not_here("silhouette lab"); }
bool silab_is_open(void) { return false; }
void silab_frame(void) {}
void silab_pre_frame(void) {}
bool silab_busy(void) { return false; }
void silab_shutdown(void) {}

void portraitstudio_open(const PortraitStudioEnv *env, const PortraitStudioArgs *args) { (void)env, (void)args, not_here("portrait studio"); }
bool portraitstudio_is_open(void) { return false; }
void portraitstudio_frame(void) {}
bool portraitstudio_busy(void) { return false; }
void portraitstudio_shutdown(void) {}

void artstudio_open(const ArtStudioEnv *env, const ArtStudioArgs *args) { (void)env, (void)args, not_here("art studio"); }
bool artstudio_is_open(void) { return false; }
void artstudio_frame(void) {}
bool artstudio_busy(void) { return false; }
void artstudio_shutdown(void) {}

// (the studio backends, studio_games.c and studio_ult.c, are in every build: the theme props draw on them)

void rhstudio_open(const RhStudioEnv *env) { (void)env, not_here("rhythm studio"); }
void rhstudio_close(void) {}
bool rhstudio_is_open(void) { return false; }
bool rhstudio_event(const SDL_Event *ev) { (void)ev; return false; }
void rhstudio_frame(void) {}
bool rhstudio_busy(void) { return false; }
bool rhstudio_hold_quit(void) { return false; }

// --- the asset browser (assetscreen.h, assetjobs.h, asset_providers.h) ---
void asset_melee_register(void) {}
void asset_brawl_register(void) {}
void asset_sm4sh_register(void) {}
void asset_ult_register(void) {}
bool assetscreen_available(void) { return false; }
bool assetscreen_open(Shell *sh, s32 game, const char *spec)
{
    (void)sh, (void)game, (void)spec;
    not_here("asset browser");
    return false;
}
bool assetscreen_page(Shell *sh, UiDrawList *dl, const f32 vis[4], u64 now_ns) { (void)sh, (void)dl, (void)vis, (void)now_ns; return false; }
void assetscreen_prepare(void) {}
void assetscreen_release(void) {}
void assetscreen_scene(u32 fb_w, u32 fb_h, const f32 vis[4]) { (void)fb_w, (void)fb_h, (void)vis; }
void assetscreen_set_view(s32 clip, f32 frame, u32 flags, f32 yaw_deg, s32 light) { (void)clip, (void)frame, (void)flags, (void)yaw_deg, (void)light; }
void assetscreen_thumbs_all(void) {}

// --- the trophy gallery (trophyscreen.h) ---
bool trophyscreen_open(Shell *sh, s32 game, const char *id, bool single)
{
    (void)sh, (void)game, (void)id, (void)single;
    not_here("trophy gallery");
    return false;
}
bool trophyscreen_page(Shell *sh, UiDrawList *dl, const f32 vis[4], u64 now_ns) { (void)sh, (void)dl, (void)vis, (void)now_ns; return false; }
void trophyscreen_scene(u32 fb_w, u32 fb_h, const f32 vis[4]) { (void)fb_w, (void)fb_h, (void)vis; }
void trophyscreen_release(void) {}
s32 trophyscreen_count(void) { return 0; }
bool trophyscreen_current(s32 *game, s32 *index, char *id, size_t n) { (void)game, (void)index, (void)id, (void)n; return false; }
void trophyscreen_select(s32 index) { (void)index; }
void trophyscreen_set_yaw(f32 deg) { (void)deg; }

// --- trailer shots and the stage cycle (trailer.h, stagecycle.h) ---
bool trailer_load(const char *path, char *err, size_t errlen)
{
    (void)path;
    if (err && errlen) snprintf(err, errlen, "the trailer shots are a developer tool, not in this build");
    return false;
}
void trailer_log_open(const char *path) { (void)path; }
void trailer_tick(const FSession *s) { (void)s; }
void trailer_between(FSession *s) { (void)s; }
bool trailer_camera(const World *w, f32 alpha, CameraPersp *cp) { (void)w, (void)alpha, (void)cp; return false; }
f32 trailer_shade(const World *w, s32 port, f32 alpha) { (void)w, (void)port, (void)alpha; return 0.0F; }
bool trailer_hide_table(void) { return false; }
bool stagecycle_frame(const FSession *s, const Sim *prev, f32 alpha, StageCycleFrame *out) { (void)s, (void)prev, (void)alpha, (void)out; return false; }
void stagecycle_camera(const StageCycleFrame *f, f32 sc, CameraPersp *cp) { (void)f, (void)sc, (void)cp; }
bool stagecycle_capture_begin(void) { return false; }
void stagecycle_capture_end(void) {}
bool stagecycle_composite(f32 t, u32 w, u32 h) { (void)t, (void)w, (void)h; return false; }

// Android: no Dear ImGui, so no inspector
#include "imgui_ui.h"
#include "labpanel.h"
void labpanel_select_tab(const char *name) { (void)name; }
void imgui_ui_frame(const FSession *s, const PadFrame *last_input, InspectorCtl *ctl, struct Shell *shell) {
    (void)s, (void)last_input, (void)ctl, (void)shell;
}

#ifdef __ANDROID__
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
__attribute__((constructor)) static void android_setup(void) {
    const char *dir = "/data/data/org.smashengine.android/files";
    mkdir(dir, 0700);
    chdir(dir);
    setenv("HOME", dir, 1);
    setenv("SM_PERF_TIER", "high", 1);
    setenv("SM_CACHE_DIR", "/data/data/org.smashengine.android/files/cache", 1);
    freopen("stderr.txt", "w", stderr);
    setvbuf(stderr, NULL, _IONBF, 0);
    dup2(fileno(stderr), 1);
}
#endif
