// m32launch: a tiny library the M32 controller script loads with package.loadlib(path, "*").
// Loading it runs start_helper() once, which starts m32helper (from the same folder) as a separate
// process and returns at once. It does nothing else inside the MPC software.
// It also gives m32helper execute permission first, so the files can reach the MPC by any route,
// including ones that drop that permission.

#define _GNU_SOURCE
#include <dlfcn.h>
#include <limits.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

__attribute__((constructor)) static void start_helper(void) {
    Dl_info info;
    if (!dladdr((void *)start_helper, &info) || !info.dli_fname) return;

    char path[PATH_MAX];
    size_t len = strlen(info.dli_fname);
    if (len >= sizeof path) return;
    memcpy(path, info.dli_fname, len + 1);
    char *slash = strrchr(path, '/');
    if (!slash) return;
    const char exe[] = "m32helper";
    if ((size_t)(slash + 1 - path) + sizeof exe > sizeof path) return;
    memcpy(slash + 1, exe, sizeof exe);

    struct stat st;
    if (stat(path, &st) != 0) return;
    if ((st.st_mode & 0111) != 0111) chmod(path, (st.st_mode & 07777) | 0755);

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    sigset_t none, all;
    sigemptyset(&none);
    sigfillset(&all);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setsigdefault(&attr, &all);
    struct sched_param sp = {0};
    posix_spawnattr_setschedpolicy(&attr, SCHED_OTHER);
    posix_spawnattr_setschedparam(&attr, &sp);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF |
                                        POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSID);

    char *argv[] = {path, "--detach", NULL};
    pid_t pid;
    if (posix_spawn(&pid, path, NULL, &attr, argv, environ) == 0)
        waitpid(pid, NULL, 0);  // the helper forks and this first process exits right away
    posix_spawnattr_destroy(&attr);
}
