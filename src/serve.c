/* The page's server: one page of text over Q2SPOT/1 (q2-pod docs/librespot.md), one request a
 * connection, one at a time; Q2 Pod draws the rows. The socket handling and Q2SPOT/1's framing are
 * adapted from q2-videos' serve.c. */
#include "attune.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define IDLE_MS 600000 /* no request this long: the server ends itself */
#define REQ_MS 2000    /* a request is read, and its reply taken, within this */

/* kind, uri, title, subtitle, context, position. Rows that do nothing, on one screen without
 * scrolling: a title has room for about 34 characters, a subtitle for about 46. */
static const char PAGE[] =
    "info\t\tAttune moved to Ear Lab\tThis app no longer tunes anything\t\t\n"
    "info\t\t1. Install or update Ear Lab\tIn Library \xe2\x86\x92 App Store\t\t\n"
    "info\t\t2. Open Ear Lab, then Tuning\tCheck that Profile has your profiles\t\t\n"
    "info\t\t3. Then remove Attune\tIt deletes your profiles, so do step 2 first\t\t\n";

static volatile sig_atomic_t quit;
static void on_term(int sig) {
    (void)sig;
    quit = 1;
}

static long long mono_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec * 1000ll + now.tv_nsec / 1000000;
}

/* "Q2SPOT/1", then a line of the request's number, sent back, and the op, with arguments after it
 * (menu's is a cursor, and there is one page). */
size_t serve_reply(const char *req, size_t len, char *out) {
    char line[64] = "", id[11] = "0", op[16] = "";
    const char *status = "bad", *msg = "Bad request", *rows = "";
    if (len > 9 && len <= REQ_MAX && !memcmp(req, "Q2SPOT/1\n", 9)) {
        size_t room = len - 9 < sizeof line - 1 ? len - 9 : sizeof line - 1;
        memcpy(line, req + 9, room);
        line[strcspn(line, "\n")] = 0;
        size_t digits = strspn(line, "0123456789");
        if (digits && digits < sizeof id && line[digits] == '\t' && line[digits + 1]) {
            snprintf(id, sizeof id, "%.*s", (int)digits, line);
            snprintf(op, sizeof op, "%.*s", (int)strcspn(line + digits + 1, "\t"), line + digits + 1);
            if (!strcmp(op, "menu")) status = "ok", msg = "", rows = PAGE;
            else status = "unsupported", msg = "Attune moved to Ear Lab";
        }
    }
    return (size_t)snprintf(out, REPLY_MAX, "Q2SPOT/1\n%s\t%s\t%s\t\n%s", id, status, msg, rows);
}

/* One connection: Q2 Pod writes its request and shuts its side; the reply, and the close. */
static void answer(int client) {
    static char req[REQ_MAX + 1], out[REPLY_MAX];
    struct pollfd wait = { client, POLLIN, 0 };
    struct timeval limit = { REQ_MS / 1000, 0 };
    long long end = mono_ms() + REQ_MS, left;
    size_t got = 0, len, sent = 0;
    ssize_t count = 1;
    while (!quit && got < sizeof req && (left = end - mono_ms()) > 0 && poll(&wait, 1, (int)left) > 0 &&
           (count = read(client, req + got, sizeof req - got)) > 0)
        got += (size_t)count;
    len = serve_reply(req, count ? 0 : got, out); /* a request that never ended is no request */
    setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
    while (!quit && sent < len && (count = send(client, out + sent, len - sent, MSG_NOSIGNAL)) > 0)
        sent += (size_t)count;
    close(client);
}

int serve_main(void) {
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    struct sigaction action = { .sa_handler = on_term }; /* no SA_RESTART: a TERM ends a wait */
    const char *tmp = "/tmp";
    long long idle = IDLE_MS;
#ifdef HOST
    if (getenv("ATTUNE_TMP")) tmp = getenv("ATTUNE_TMP");
    if (getenv("ATTUNE_IDLE_MS")) idle = atoll(getenv("ATTUNE_IDLE_MS"));
#endif
    sigaction(SIGTERM, &action, 0), sigaction(SIGINT, &action, 0);
    prctl(PR_SET_PDEATHSIG, SIGTERM); /* the launcher gone: end as on its TERM */
    if (snprintf(addr.sun_path, sizeof addr.sun_path, "%s/q2-attune.browse.sock", tmp) >= (int)sizeof addr.sun_path)
        return 1;
    unlink(addr.sun_path);
    int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0 || bind(listener, (struct sockaddr *)&addr, sizeof addr) || listen(listener, 4)) return 1;
    for (long long last = mono_ms(); !quit && mono_ms() - last < idle;) {
        struct pollfd wait = { listener, POLLIN, 0 };
        int client;
        if (poll(&wait, 1, 250) > 0 && (client = accept(listener, 0, 0)) >= 0) answer(client), last = mono_ms();
    }
    close(listener);
    unlink(addr.sun_path);
    return 0;
}
