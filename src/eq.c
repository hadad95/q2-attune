/* Q2 Pod's EQ for a running card app (q2-pod docs/internals.md, Q2 Shelf, Card apps, EQ): the
 * request in tmp_dir/q2-attune.eq, written whole with a new seq on its first line, and the
 * answer in q2-attune.eq.done. Q2 Pod reads the request every 500 ms; one replaced before it was
 * read is never answered, so there is one at a time. */
#include "attune.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

static void eq_path(char *path, const char *ext) {
    snprintf(path, PATH_N, "%s/q2-attune.eq%s", tmp_dir, ext);
}

/* A seq never used before, also across restarts (Q2 Pod takes one its .eq.done already answers
 * as done): the wall clock in ms, and a counter for two in one ms. 1 to 23 of [0-9a-z]. */
static void new_seq(char *seq, size_t n) {
    static unsigned count;
    struct timeval tv;
    gettimeofday(&tv, 0);
    snprintf(seq, n, "%llx%x", (unsigned long long)tv.tv_sec * 1000 + (unsigned)tv.tv_usec / 1000,
             count++ & 0xfff);
}

int eq_send(eq_t *q, const char *body) {
    char path[PATH_N];
    if (q->state == EQ_WAITING) return 0;
    size_t blen = strlen(body), n;
    char *req = malloc(blen + 32);
    if (!req) return 0;
    new_seq(q->seq, sizeof q->seq);
    n = (size_t)snprintf(req, 32, "%s\n", q->seq);
    memcpy(req + n, body, blen);
    eq_path(path, "");
    int ok = file_put(path, req, n + blen, 0);
    free(req);
    if (!ok) {
        LOG("eq: can't write %s", path);
        return 0;
    }
    q->state = EQ_WAITING, q->sent = mono_ms(), q->get = !strcmp(body, "get"), q->apply = 0;
    /* a preset's first line is enough to know it by; a "get", asked for each page, goes unlogged
     * till its answer, which is one line */
    if (!q->get)
        LOG("eq: sent %s: %.*s%s", q->seq, (int)strcspn(body, "\r\n"), body,
            body[strcspn(body, "\r\n")] ? " ..." : "");
    return 1;
}

int eq_answer(eq_t *q, const char *done) {
    size_t sl = strlen(q->seq);
    if (!*q->seq || strncmp(done, q->seq, sl) || done[sl] != ' ') return 0;
    const char *s = done + sl + 1, *eol = s + strcspn(s, "\n");
    free(q->text), q->text = 0, q->mode[0] = q->why[0] = 0;
    if (!strncmp(s, "ok", 2) && (s + 2 == eol || s[2] == '\r')) {
        const char *m = *eol ? eol + 1 : eol, *meol = m + strcspn(m, "\n");
        if (strncmp(m, "mode ", 5)) { /* an ok without the mode is no answer of the kind asked */
            q->state = EQ_ERROR;
            snprintf(q->why, sizeof q->why, "Unexpected answer");
            return 1;
        }
        snprintf(q->mode, sizeof q->mode, "%.*s", (int)strcspn(m + 5, "\r\n"), m + 5);
        q->text = strdup(*meol ? meol + 1 : meol);
        q->state = EQ_OK;
    } else {
        const char *why = strncmp(s, "error ", 6) ? s : s + 6;
        size_t n = (size_t)(eol - why);
        n -= n && why[n - 1] == '\r';
        q->state = EQ_ERROR;
        snprintf(q->why, sizeof q->why, "%.*s", (int)n, why);
    }
    return 1;
}

/* An eq_apply's step, once an answer is in: after the get, keep the PEQ and send the preset;
 * after the preset, record what Pod now has. */
static void apply_next(eq_t *q) {
    char *preset = q->pending;
    q->pending = 0;
    if (!q->get) { /* the preset's answer */
        q->apply = 0;
        if (q->state == EQ_OK) peq_applied(q->text);
        return;
    }
    if (q->state == EQ_OK && preset) {
        int saved = 0;
        if (!peq_backup(q->text, &saved)) {
            q->state = EQ_ERROR, q->apply = 0;
            snprintf(q->why, sizeof q->why, "unchanged, as before_attune.txt couldn't be saved");
        } else {
            q->backed_up = saved, q->state = EQ_IDLE;
            if (eq_send(q, preset)) q->apply = 1;
            else q->state = EQ_ERROR, snprintf(q->why, sizeof q->why, "couldn't be asked");
        }
    } else
        q->apply = 0; /* the get failed: nothing sent */
    free(preset);
}

int eq_apply(eq_t *q, const char *preset) {
    char *p = strdup(preset);
    if (!p || !eq_send(q, "get")) return free(p), 0;
    free(q->pending), q->pending = p, q->apply = 1, q->backed_up = 0;
    return 1;
}

int eq_poll(eq_t *q) {
    char path[PATH_N];
    if (q->state != EQ_WAITING) return q->state;
    eq_path(path, ".done");
    char *done = file_get(path, 0);
    if (done && eq_answer(q, done)) {
        if (q->state == EQ_OK) /* the whole PEQ for an Apply's answer alone */
            LOG("eq: %s %s ok, mode %s, %d bands on, preamp %s, after %lld ms%s%s", q->seq, q->get ? "get" : "set",
                q->mode, peq_bands_on(q->text), peq_auto_preamp(q->text) ? "Auto" : "set", mono_ms() - q->sent,
                q->get ? "" : ":\n", q->get ? "" : q->text);
        else
            LOG("eq: %s error: %s", q->seq, q->why);
    } else if (mono_ms() - q->sent > EQ_WAIT_MS) {
        q->state = EQ_TIMEOUT;
        LOG("eq: %s not answered in %d ms", q->seq, EQ_WAIT_MS);
    }
    free(done);
    if (q->apply && q->state != EQ_WAITING) apply_next(q);
    return q->state;
}

void eq_finish(eq_t *q) {
    long long end = mono_ms() + EQ_FINISH_MS;
    while (eq_poll(q) == EQ_WAITING && mono_ms() < end) usleep(20000);
    if (q->state == EQ_WAITING) LOG("eq: %s left unanswered as the run ends", q->seq);
}

int peq_bands_on(const char *text) {
    int n = 0;
    for (const char *s = text; s && *s; s += strcspn(s, "\n"), s += *s == '\n') {
        s += strspn(s, " \t");
        if (!strncmp(s, "Filter", 6) && strstr(s, ": ON ") &&
            strstr(s, ": ON ") < s + strcspn(s, "\n"))
            ++n;
    }
    return n;
}

int peq_auto_preamp(const char *text) {
    for (const char *s = text; s && *s; s += strcspn(s, "\n"), s += *s == '\n') {
        s += strspn(s, " \t");
        if (!strncmp(s, "Preamp:", 7)) return 0;
    }
    return 1;
}
