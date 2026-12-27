// m32launch: a tiny library the M32 controller script loads with package.loadlib(path, "*").
// Loading it runs start_helper() once, which starts the helper from the same folder as a separate
// process and returns at once: m32helper in the 32-bit build, m32helper64 in the 64-bit build.
// It does nothing else inside the MPC software. It gives the helper execute permission first, so
// the files can reach the MPC by any route, including ones that drop that permission.

#define _GNU_SOURCE
#include <dlfcn.h>
#include <limits.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

// MPC's environment without LD_PRELOAD. MPC preloads the libraries of its add-ins that way, and the
// helper must not load them too. Falls back to the environment as it is if there is no memory.
static char **environment(void) {
    size_t n = 0;
    while (environ && environ[n]) n++;
    char **copy = malloc((n + 1) * sizeof *copy);
    if (!copy) return environ;
    size_t kept = 0;
    for (size_t i = 0; i < n; i++)
        if (strncmp(environ[i], "LD_PRELOAD=", 11) != 0) copy[kept++] = environ[i];
    copy[kept] = NULL;
    return copy;
}

__attribute__((constructor)) static void start_helper(void) {
    Dl_info info;
    if (!dladdr((void *)start_helper, &info) || !info.dli_fname) return;

    char path[PATH_MAX];
    size_t len = strlen(info.dli_fname);
    if (len >= sizeof path) return;
    memcpy(path, info.dli_fname, len + 1);
    char *slash = strrchr(path, '/');
    if (!slash) return;
#if defined(__aarch64__)
    const char exe[] = "m32helper64";  // Gen 2 MPCs: 64-bit only
#else
    const char exe[] = "m32helper";    // Gen 1 MPCs: 32-bit
#endif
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
    char **env = environment();
    pid_t pid;
    if (posix_spawn(&pid, path, NULL, &attr, argv, env) == 0)
        waitpid(pid, NULL, 0);  // the helper forks and this first process exits right away
    if (env != environ) free(env);
    posix_spawnattr_destroy(&attr);
}
