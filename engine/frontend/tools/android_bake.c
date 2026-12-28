// Android: portraitbake's process has no terminal or HOME
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
__attribute__((constructor)) static void android_bake_setup(void) {
    const char *dir = "/data/data/org.smashengine.android/files";
    chdir(dir);
    setenv("HOME", dir, 1);
    freopen("bake.txt", "w", stderr);
    setvbuf(stderr, NULL, _IONBF, 0);
    dup2(fileno(stderr), 1);
}
