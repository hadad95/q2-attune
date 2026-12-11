/* The page's server: Attune's lists over Q2SPOT/1 (q2-pod docs/librespot.md) on
 * tmp_dir/q2-attune.browse.sock, one request a connection, one at a time; Q2 Pod draws the rows.
 * The socket handling and Q2SPOT/1's framing are adapted from q2-videos' serve.c. */
#include "attune.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define IDLE_MS 600000 /* no request this long: the server ends itself, and its loop with it */
#define REQ_MS 2000    /* a request is read, and its reply taken, within this */
#define HEAD_MAX 128   /* a reply's first two lines at most */
#define EQ_FRESH_MS 5000 /* Pod's EQ shown from an answer this old at most; else asked again */

static volatile sig_atomic_t quit;
static void on_term(int sig) {
    (void)sig;
    quit = 1;
}

eq_t serve_eq;

/* ---- Replies ------------------------------------------------------------------------------- */

typedef struct {
    char rows[REPLY_MAX - HEAD_MAX];
    size_t len;
    int count;
    const char *status;
    char msg[64], cursor[12]; /* as they go out: no tab, line end or % in them */
} rep_t;

static int q2_escape(const char *s, char *out, size_t room, size_t max) {
    size_t n = strlen(s), k = 0;
    if (n > max) /* cut before a character's first byte, never inside one */
        for (n = max; n && ((unsigned char)s[n] & 0xc0) == 0x80;) --n;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        int esc = c == '%' || c == '\t' || c == '\n' || c == '\r';
        if (k + (esc ? 3 : 1) > room) return -1;
        if (esc)
            out[k++] = '%', out[k++] = "0123456789ABCDEF"[c >> 4],
            out[k++] = "0123456789ABCDEF"[c & 15];
        else
            out[k++] = (char)c;
    }
    return (int)k;
}

static int hex(char c) {
    return c >= '0' && c <= '9'                 ? c - '0'
           : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10
                                                : -1;
}

/* s with its %XX undone, in place; 0 when it is malformed or would hold a NUL */
static int q2_unescape(char *s) {
    char *o = s;
    for (; *s; ++o) {
        int v = *s != '%'                          ? (unsigned char)*s
                : hex(s[1]) >= 0 && hex(s[2]) >= 0 ? hex(s[1]) << 4 | hex(s[2])
                                                   : 0;
        if (!v) return 0;
        s += *s == '%' ? 3 : 1;
        *o = (char)v;
    }
    *o = 0;
    return 1;
}

/* A row added to the reply; 0 when it has no room for it. */
static int row(rep_t *r, const char *kind, const char *uri, const char *title, const char *sub,
               const char *ctx) {
    const char *f[] = { kind, uri, title, sub, ctx, "" };
    size_t at = r->len;
    if (r->count == ROWS_MAX) return 0;
    for (int i = 0; i < 6; ++i) {
        int k = at < sizeof r->rows ? q2_escape(f[i], r->rows + at, sizeof r->rows - at - 1,
                                                i == 2 || i == 3 ? TEXT_MAX : REQ_MAX)
                                    : -1;
        if (k < 0) return 0;
        at += (size_t)k;
        r->rows[at++] = i < 5 ? '\t' : '\n';
    }
    r->len = at;
    return ++r->count;
}

static void fail(rep_t *r, const char *status, const char *msg) {
    r->status = status;
    snprintf(r->msg, sizeof r->msg, "%s", msg);
}

/* ---- Levels -------------------------------------------------------------------------------- */

/* The words Attune can't do without, and the first of them this firmware lacks, else 0. */
static const char *missing_cap(void) {
    static const char *const NEED[] = { "eq", "screen", "audio2", "volume" };
    for (size_t i = 0; i < sizeof NEED / sizeof *NEED; ++i)
        if (!has_cap(NEED[i])) return NEED[i];
    return 0;
}

/* Pod's EQ as the page says it: asked again when the last answer is old, so the page shows what
 * plays now; "refresh" while an answer is awaited, so Q2 Pod asks again in 2 s. */
static const char *eq_line(rep_t *r, char *out, size_t n) {
    eq_t *q = &serve_eq;
    if (q->state != EQ_WAITING && (q->state == EQ_IDLE || mono_ms() - q->sent > EQ_FRESH_MS))
        eq_send(q, "get");
    switch (eq_poll(q)) {
    case EQ_OK:
        if (!strcmp(q->mode, "peq")) {
            int b = peq_bands_on(q->text);
            snprintf(out, n, "Advanced (PEQ) on, %d band%s", b, b == 1 ? "" : "s");
        } else
            snprintf(out, n, "%s", !strcmp(q->mode, "3eq") ? "Simple (3EQ) on" : "Off");
        break;
    case EQ_ERROR: snprintf(out, n, "Error: %s", q->why); break;
    case EQ_TIMEOUT: snprintf(out, n, "Q2 Pod didn't answer"); break;
    default:
        snprintf(out, n, "Reading\xe2\x80\xa6");
        snprintf(r->msg, sizeof r->msg, "refresh");
    }
    return out;
}

static void menu(rep_t *r) {
    static const char *logged; /* a missing word is logged once, not at every ask */
    char eq[160];
    const char *miss = missing_cap();
    if (miss) {
        if (miss != logged) LOG("caps: no \"%s\": asking for a Q2 Pod update", miss);
        logged = miss;
        row(r, "info", "", "Needs a newer Q2 Pod", "Update to Q2 Pod 2.0.0 or later", "");
        row(r, "list", "about", "About", "", "");
        return;
    }
    const char *later = "Coming in a later version";
    double v[SLIDERS];
    char sub[64];
    int set = 0;
    voice_load(v);
    for (int i = 0; i < SLIDERS; ++i) set += v[i] != 0;
    if (set) snprintf(sub, sizeof sub, "%d slider%s set", set, set == 1 ? "" : "s");
    row(r, "info", "", "Pod's EQ", eq_line(r, eq, sizeof eq), "");
    row(r, "info", "", "Profiles", "None yet", "");
    row(r, "info", "", "Calibrate", later, "");
    row(r, "screen", "voice", "Voice", set ? sub : "Flat", "");
    row(r, "action", "apply", "Apply", "Voice's sliders, to Pod's EQ", "");
    row(r, "action", "save", "Save to EQ folder", export_name(), "");
    row(r, "list", "about", "About", "", "");
}

static void about(rep_t *r) {
    row(r, "info", "", "Attune", "Version " VERSION, "");
    row(r, "info", "", "Calibrate is inspired by", "AudioDore's SoundEQ Dore", "");
    row(r, "info", "", "Voice is inspired by", "HiBy's MSEB", "");
    row(r, "info", "", "Not affiliated with AudioDore or HiBy", "", "");
    row(r, "info", "", "Not a hearing test", "Attune tunes the sound to your taste and IEMs", "");
    row(r, "info", "", "License", "GPL-3.0", "");
}

/* ---- Requests ------------------------------------------------------------------------------ */

/* Apply: Voice's preset to Pod's EQ, the answer awaited here (Q2 Pod's page waits 15 s for a
 * reply; its answer comes within a second), its outcome the toast. */
static void apply(rep_t *r) {
    double v[SLIDERS];
    char text[4096];
    eq_t *q = &serve_eq;
    voice_load(v);
    if (q->state == EQ_WAITING) /* the page's own get: its answer first */
        while (eq_poll(q) == EQ_WAITING) usleep(50000);
    if (!voice_text(v, text, sizeof text) || !eq_send(q, text))
        return fail(r, "error", "Couldn't ask Q2 Pod");
    while (eq_poll(q) == EQ_WAITING) usleep(50000);
    if (q->state == EQ_OK)
        snprintf(r->msg, sizeof r->msg, "Applied to Pod's EQ");
    else if (q->state == EQ_ERROR)
        snprintf(r->msg, sizeof r->msg, "Pod's EQ: %.50s", q->why);
    else
        snprintf(r->msg, sizeof r->msg, "Q2 Pod didn't answer");
}

static void save(rep_t *r) {
    double v[SLIDERS];
    voice_load(v);
    if (voice_export(v))
        snprintf(r->msg, sizeof r->msg, "Saved %s", export_name());
    else
        fail(r, "error", "Couldn't write to the card");
}

static void handle(rep_t *r, const char *op, int args) {
    int ready = !missing_cap();
    if (!strcmp(op, "menu") && args < 2)
        menu(r);
    else if (!strcmp(op, "about") && !args)
        about(r);
    else if (!strcmp(op, "apply") && !args && ready)
        apply(r);
    else if (!strcmp(op, "save") && !args && ready)
        save(r);
    else {
        int known = !strcmp(op, "menu") || !strcmp(op, "about") || !strcmp(op, "apply") ||
                    !strcmp(op, "save");
        LOG("request: %s op \"%.40s\"", known ? "bad" : "unsupported", op);
        fail(r, known ? "bad" : "unsupported", known ? "Bad request" : "Not supported");
    }
}

size_t serve_reply(const char *req, size_t n, char *out) {
    static char text[REQ_MAX + 1];
    static rep_t r;
    char *f[5] = { 0 }, *id = "0";
    int k = 0;
    r.len = 0, r.count = 0, r.status = "ok", r.msg[0] = r.cursor[0] = 0;
    if (n > 9 && n <= REQ_MAX && !memcmp(req, "Q2SPOT/1\n", 9) && !memchr(req, 0, n)) {
        memcpy(text, req + 9, n - 9);
        text[n - 9] = 0;
        text[strcspn(text, "\n")] = 0; /* the request is its one line */
        for (char *s = text; s && k < 5;) f[k++] = strsep(&s, "\t");
        for (int i = 0; i < k; ++i)
            if (!q2_unescape(f[i])) k = 0;
    }
    /* the id, Q2 Pod's request number, is sent back; an op has two arguments at most */
    if (k < 2 || k > 4 || !*f[0] || strlen(f[0]) > 10 || f[0][strspn(f[0], "0123456789")])
        fail(&r, "bad", "Bad request");
    else
        id = f[0], handle(&r, f[1], k - 2);
    size_t head = (size_t)snprintf(out, HEAD_MAX, "Q2SPOT/1\n%s\t%s\t%s\t%s\n", id, r.status, r.msg,
                                   r.cursor);
    memcpy(out + head, r.rows, r.len);
    return head + r.len;
}

/* ---- The socket ---------------------------------------------------------------------------- */

/* One connection: Q2 Pod writes its request and shuts its side; the reply, and the close. */
static void answer(int fd) {
    static char req[REQ_MAX + 1], out[REPLY_MAX];
    struct pollfd p = { fd, POLLIN, 0 };
    struct timeval tv = { REQ_MS / 1000, 0 };
    long long end = mono_ms() + REQ_MS, left;
    size_t n = 0, len, sent = 0;
    ssize_t k = 1;
    while (!quit && n < sizeof req && (left = end - mono_ms()) > 0 && poll(&p, 1, (int)left) > 0 &&
           (k = read(fd, req + n, sizeof req - n)) > 0)
        n += (size_t)k;
    len = serve_reply(req, k ? 0 : n, out); /* a request that never ended is no request */
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    while (!quit && sent < len && (k = send(fd, out + sent, len - sent, MSG_NOSIGNAL)) > 0)
        sent += (size_t)k;
    close(fd);
}

int serve_main(void) {
    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    struct sigaction sa = { .sa_handler = on_term }; /* no SA_RESTART: a TERM ends a wait */
    long long idle = IDLE_MS;
#ifdef HOST
    if (getenv("ATTUNE_IDLE_MS")) idle = atoll(getenv("ATTUNE_IDLE_MS"));
#endif
    sigaction(SIGTERM, &sa, 0), sigaction(SIGINT, &sa, 0);
    signal(SIGPIPE, SIG_IGN);
    prctl(PR_SET_PDEATHSIG, SIGTERM); /* the launcher gone: end as on its TERM */
    if (snprintf(addr.sun_path, sizeof addr.sun_path, "%s/q2-attune.browse.sock", tmp_dir) >=
        (int)sizeof addr.sun_path)
        return 1;
    unlink(addr.sun_path);
    int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0 || bind(listener, (struct sockaddr *)&addr, sizeof addr) ||
        listen(listener, 4)) {
        LOG("serve: can't listen on %s", addr.sun_path);
        return 1;
    }
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/q2-addon.caps", tmp_dir);
    char *caps = file_get(path, 0);
    LOG("serve: Attune %s, uid %d, caps: %s", VERSION, (int)getuid(),
        caps ? caps[strcspn(caps, "\n")] = 0, caps : "(no caps file: Q2 Pod too old)");
    free(caps);
    if (!missing_cap()) eq_send(&serve_eq, "get"); /* the page's first ask has it ready */

    for (long long last = mono_ms(); !quit && mono_ms() - last < idle;) {
        struct pollfd p = { listener, POLLIN, 0 };
        int fd;
        if (poll(&p, 1, 250) > 0 && (fd = accept(listener, 0, 0)) >= 0) answer(fd), last = mono_ms();
        eq_poll(&serve_eq);
    }
    LOG("serve: %s", quit ? "stopped" : "idle, ending");
    close(listener);
    unlink(addr.sun_path);
    return 0;
}
