// sm_path.c — see sm_path.h.
#include "sm_path.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdlib.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

#ifndef SM_SOURCE_DIR
#define SM_SOURCE_DIR "."
#endif

bool sm_exe_dir(char *out, size_t n)
{
    char buf[4096];
#if defined(_WIN32)
    DWORD len = GetModuleFileNameA(NULL, buf, (DWORD)sizeof buf);
    if (!len || len >= sizeof buf) return false;
    buf[len] = 0;
    for (char *c = buf; *c; c++)
        if (*c == '\\') *c = '/';
#elif defined(__APPLE__)
    uint32_t len = sizeof buf;
    char raw[sizeof buf];
    if (_NSGetExecutablePath(raw, &len) != 0 || !realpath(raw, buf)) return false;
#elif defined(__linux__)
    ssize_t len = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (len <= 0) return false;
    buf[len] = 0;
#else
    (void)buf;
    return false;
#endif
    char *slash = strrchr(buf, '/');
    if (!slash) return false;
    *slash = 0;
    return snprintf(out, n, "%s", buf) < (int)n;
}

// The packaged data/ (fighters.toml in it), into dir; false when the program runs from a build tree.
static bool packaged_data(char *dir, size_t n)
{
    char exe[4096], probe[4300];
    struct stat st;
    if (!sm_exe_dir(exe, sizeof exe)) return false;
    snprintf(probe, sizeof probe, "%s/data/fighters.toml", exe);
    if (stat(probe, &st) == 0) return snprintf(dir, n, "%s/data", exe) < (int)n;
#if defined(__APPLE__)
    // a macOS app bundle (tools/ship/ship.sh mac): the programs in Contents/MacOS, data/ in Contents/Resources
    snprintf(probe, sizeof probe, "%s/../Resources/data/fighters.toml", exe);
    if (stat(probe, &st) == 0) {
        char res[4200], real[4200];
        snprintf(res, sizeof res, "%s/../Resources/data", exe);
        return snprintf(dir, n, "%s", realpath(res, real) ? real : res) < (int)n;
    }
#endif
    return false;
}

bool sm_packaged(void)
{
    char dir[4200];
    return packaged_data(dir, sizeof dir);
}

const char *sm_data_dir(void)
{
#ifdef __ANDROID__
    return "/data/data/org.smashengine.android/files/data";   // unpacked from the APK (Assets.java)
#endif
    static char dir[4200];
    if (packaged_data(dir, sizeof dir)) return dir;
    return SM_SOURCE_DIR "/data";
}
