/* app_dir/attune.log: start, caps, EQ requests and answers, errors. The Q2's release firmware has
 * no shell, so this file, read off the card, is how the app is debugged on the device. Each line
 * is one write() in append mode, so a crash loses nothing written before it (a power cut can). */
#include "attune.h"
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void logf_(const char *fmt, ...) {
    char path[PATH_N], old[PATH_N + 2], line[1024];
    struct stat st;
    time_t now = time(0);
    struct tm tm;
    va_list ap;
    snprintf(path, sizeof path, "%s/attune.log", app_dir);
    if (!stat(path, &st) && st.st_size > LOG_MAX) {
        snprintf(old, sizeof old, "%s.1", path);
        rename(path, old);
    }
    localtime_r(&now, &tm);
    int n = (int)strftime(line, sizeof line, "%Y-%m-%d %H:%M:%S", &tm);
    n += snprintf(line + n, sizeof line - (size_t)n, " [%d] ", (int)getpid());
    va_start(ap, fmt);
    int k = vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
    va_end(ap);
    n = k < 0 ? n : n + k < (int)sizeof line - 1 ? n + k : (int)sizeof line - 2; /* cut */
    line[n++] = '\n';
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    if (write(fd, line, (size_t)n) < 0) { /* nowhere left to say so */
    }
    close(fd);
}
