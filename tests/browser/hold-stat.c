/* Test fixture: hold metadata lookups for named files until the harness releases them. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void mark(const char *path, const char *suffix)
{
    char out[PATH_MAX];
    if (snprintf(out, sizeof(out), "%s.%s", path, suffix) >= (int)sizeof(out)) return;
    int fd = open(out, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
    if (fd >= 0) close(fd);
}

static int hold(const char *path)
{
    const char *a = getenv("ANDESITE_HOLD_OPEN"), *b = getenv("ANDESITE_HOLD_CLOSE");
    if (!path || ((!a || strcmp(path, a)) && (!b || strcmp(path, b)))) return 0;
    char release[PATH_MAX];
    if (snprintf(release, sizeof(release), "%s.release", path) >= (int)sizeof(release)) return 0;
    mark(path, "entered");
    for (int i = 0; i < 1500 && access(release, F_OK) != 0; i++) usleep(10000);
    return 1;
}

#define HOOK(name, signature, args)                       \
int name signature                                        \
{                                                         \
    typeof(&name) original = dlsym(RTLD_NEXT, #name);      \
    int held = hold(path);                                \
    int result = original args, saved = errno;            \
    if (held) mark(path, "returned");                     \
    errno = saved;                                        \
    return result;                                        \
}
HOOK(stat, (const char *path, struct stat *buf), (path, buf))
HOOK(lstat, (const char *path, struct stat *buf), (path, buf))
HOOK(fstatat, (int fd, const char *path, struct stat *buf, int flags), (fd, path, buf, flags))
HOOK(statx, (int fd, const char *path, int flags, unsigned mask, struct statx *buf), (fd, path, flags, mask, buf))
