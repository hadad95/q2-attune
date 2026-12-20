/* Paths, whole files, Q2 Pod's capability words and the clock. Adapted from q2-videos' common.c. */
#include "attune.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#define FILE_MAX (1u << 20)

char app_dir[256] = "/mnt/mmc/.attune", tmp_dir[256] = "/tmp", card_dir[256] = "/mnt/mmc";

void paths_init(const char *dir) {
    if (dir && *dir && strlen(dir) < sizeof app_dir) strcpy(app_dir, dir);
#ifdef HOST
    const char *tmp = getenv("ATTUNE_TMP");
    if (tmp && *tmp && strlen(tmp) < sizeof tmp_dir) strcpy(tmp_dir, tmp);
#endif
}

char *file_get(const char *path, size_t *n) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    size_t room = 4096, len = 0;
    char *s = malloc(room);
    ssize_t k = 0;
    while (s && (k = read(fd, s + len, room - 1 - len)) > 0) { /* to the end: /proc says 0 */
        len += (size_t)k;
        if (len + 1 < room) continue;
        char *more = room < FILE_MAX ? realloc(s, room *= 2) : 0;
        if (!more) free(s);
        s = more;
    }
    close(fd);
    if (!s || k < 0) return free(s), (char *)0;
    s[len] = 0;
    if (n) *n = len;
    return s;
}

int file_put(const char *path, const void *data, size_t n, int sync) {
    char tmp[PATH_N];
    if (snprintf(tmp, sizeof tmp, "%s.new", path) >= (int)sizeof tmp) return 0;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return 0;
    size_t done = 0;
    ssize_t k;
    while (done < n && (k = write(fd, (const char *)data + done, n - done)) > 0) done += (size_t)k;
    int ok = done == n && (!sync || !fsync(fd));
    if (close(fd)) ok = 0;
    if (ok && !rename(tmp, path)) return 1;
    unlink(tmp);
    return 0;
}

int has_cap(const char *word) {
    char path[PATH_N];
    size_t n = strlen(word);
    int has = 0;
    snprintf(path, sizeof path, "%s/q2-addon.caps", tmp_dir);
    char *caps = file_get(path, 0);
    for (const char *s = caps; s && *s && !has; s += strcspn(s, " \t\r\n")) {
        s += strspn(s, " \t\r\n");
        has = *s && !strncmp(s, word, n) && (!s[n] || strchr(" \t\r\n", s[n]));
    }
    free(caps);
    return has;
}

long long mono_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000ll + t.tv_nsec / 1000000;
}

/* The lock on tmp_dir/q2-attune.screen that a full-screen run holds while it is up, so the server
 * knows the page is silent for a reason. Kept until the process ends, and the kernel drops it then. */
static int run_fd = -1;

void run_hold(void) {
    char path[PATH_N];
    int got = 0;
    if (run_fd >= 0) close(run_fd), run_fd = -1;
    snprintf(path, sizeof path, "%s/q2-attune.screen", tmp_dir);
    run_fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC, 0666);
    for (int i = 0; run_fd >= 0 && !got && i < 20; ++i) {
        got = !flock(run_fd, LOCK_EX | LOCK_NB);
        if (!got) usleep(10000); /* run_held's shared lock lasts a moment */
    }
    if (!got) LOG("run: can't hold %s: the server may end during the run", path);
}

int run_held(void) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-attune.screen", tmp_dir);
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return 0;
    int held = flock(fd, LOCK_SH | LOCK_NB) && errno == EWOULDBLOCK;
    close(fd);
    return held;
}
