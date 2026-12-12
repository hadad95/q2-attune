/* The page's server: Attune's lists over Q2SPOT/1 (q2-pod docs/librespot.md) on
 * tmp_dir/q2-attune.browse.sock, one request a connection, one at a time; Q2 Pod draws the rows.
 * The socket handling and Q2SPOT/1's framing are adapted from q2-videos' serve.c. */
#include "attune.h"
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <dirent.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define IDLE_MS 600000 /* no request this long, and no full-screen run up: the server ends itself */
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

/* A row added to the reply, with its position field (a field row's text to open with); 0 when it
 * has no room for it. */
static int row_at(rep_t *r, const char *kind, const char *uri, const char *title, const char *sub,
                  const char *ctx, const char *pos) {
    const char *f[] = { kind, uri, title, sub, ctx, pos };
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

static int row(rep_t *r, const char *kind, const char *uri, const char *title, const char *sub,
               const char *ctx) {
    return row_at(r, kind, uri, title, sub, ctx, "");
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
    case EQ_ERROR: snprintf(out, n, "Error: %.100s", q->why); break;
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
    double v[SLIDERS];
    char sub[64], cal_sub[96];
    calib_t cal;
    int set = 0;
    tuning_load(v);
    for (int i = 0; i < SLIDERS; ++i) set += v[i] != 0;
    if (set) snprintf(sub, sizeof sub, "%d slider%s set", set, set == 1 ? "" : "s");
    if (calib_load(&cal))
        snprintf(cal_sub, sizeof cal_sub, "%.10s, strength %d%%", cal.date, cal.strength);
    else
        snprintf(cal_sub, sizeof cal_sub, "Not yet: about 4 minutes, IEMs in");
    row(r, "info", "", "Pod's EQ", eq_line(r, eq, sizeof eq), "");
    prof_t prof;
    profile_active(&prof);
    row(r, "list", "profiles", "Profile", prof.name, "");
    char song[PATH_N], name[256];
    if (preview_song(song, sizeof song)) song_name(song, name, sizeof name);
    row(r, "screen", "calibrate", "Calibrate", cal_sub, "");
    if (cal.have) row(r, "action", "uncal", "Reset calibration", "Stop using this calibration", "");
    row(r, "list", "song", "Preview song", preview_song(song, sizeof song) ? name : "None: Tuning plays the song that's on", "");
    row(r, "screen", "tuning", "Tuning", set ? sub : "Flat", "");
    row(r, "action", "apply", "Apply", cal.have ? "Send calibration and Tuning to Pod's EQ" : "Send Tuning to Pod's EQ", "");
    row(r, "action", "save", "Save to EQ folder", export_name(), "");
    row(r, "list", "about", "About", "", "");
}

static void about(rep_t *r) {
    row(r, "info", "", "Attune", "Version " VERSION, "");
    row(r, "info", "", "Calibrate is inspired by", "AudioDore's SoundEQ Dore", "");
    row(r, "info", "", "Tuning is inspired by", "HiBy's MSEB", "");
    row(r, "info", "", "Not affiliated with AudioDore or HiBy", "", "");
    row(r, "info", "", "Not a hearing test", "Attune tunes the sound to your taste and IEMs", "");
    row(r, "info", "", "License", "GPL-3.0", "");
}

/* ---- Profiles ------------------------------------------------------------------------------ */

#define DELETE_MS 10000 /* a delete's second press within this */

/* "profiles": each profile, the one in use marked; New; Rename and Delete for the one in use. A
 * row names its profile in its context: a row from before a rename finds it gone. */
static void profiles(rep_t *r) {
    prof_t l[PROFILES_MAX], cur;
    char sub[96], title[PROFILE_NAME + 16];
    profile_active(&cur);
    int n = profile_list(l, PROFILES_MAX), field = has_cap("field");
    for (int i = 0; i < n; ++i) {
        calib_t cal;
        calib_load_of(l[i].name, &cal);
        snprintf(sub, sizeof sub, "%s%s%.10s", !strcmp(l[i].name, cur.name) ? "In use \xc2\xb7 " : "",
                 cal.have ? "Calibrated " : "Not calibrated", cal.have ? cal.date : "");
        row(r, "action", "use", l[i].name, sub, l[i].name);
    }
    if (n < PROFILES_MAX) {
        if (field) row(r, "field", "pnew", "New profile", "Name it for your IEMs", "");
        else row(r, "action", "pnew", "New profile", "Named Profile N", "");
    }
    if (field && n) {
        snprintf(title, sizeof title, "Rename %s", cur.name);
        row_at(r, "field", "pren", title, "", cur.name, has_cap("fieldtext") ? cur.name : "");
    }
    if (n > 1) {
        snprintf(title, sizeof title, "Delete %s", cur.name);
        row(r, "action", "pdel", title, "Its calibration and sliders too", cur.name);
    }
}

static void use(rep_t *r, const char *name) {
    if (!profile_use(name)) fail(r, "error", "That profile is gone");
    /* no toast: the list is asked again at once, its mark moved */
}

static void pnew(rep_t *r, int args, char **a) {
    char made[PROFILE_NAME + 8];
    int ok = profile_new(args ? a[0] : 0, made, sizeof made);
    if (ok == -1) return fail(r, "error", "20 profiles at most");
    if (ok == -2) return fail(r, "error", "That name has no letters");
    if (!ok) return fail(r, "error", write_error());
    if (args) profiles(r); /* a field's reply is the level's own */
    else snprintf(r->msg, sizeof r->msg, "Made %.50s", made);
}

static void pren(rep_t *r, const char *old, const char *name) {
    int ok = profile_rename(old, name, 0, 0);
    if (ok == -2) return fail(r, "error", "That name has no letters");
    if (!ok) return fail(r, "error", card_full() ? write_error() : "Couldn't rename it");
    profiles(r);
}

static char del_armed[PROFILE_NAME + 8]; /* the profile a first Delete press named, "" none */
static long long del_at;

static void pdel(rep_t *r, const char *name) {
    prof_t l[PROFILES_MAX];
    int n = profile_list(l, PROFILES_MAX), there = 0;
    for (int i = 0; i < n; ++i) there |= !strcmp(l[i].name, name);
    if (!there) return fail(r, "error", "That profile is gone");
    if (n < 2) return fail(r, "error", "The last profile stays");
    if (strcmp(del_armed, name) || mono_ms() - del_at > DELETE_MS) {
        snprintf(del_armed, sizeof del_armed, "%s", name), del_at = mono_ms();
        snprintf(r->msg, sizeof r->msg, "Press again to delete %.40s", name);
        return;
    }
    del_armed[0] = 0;
    if (!profile_delete(name)) return fail(r, "error", "Couldn't delete it: its folder has other files");
    snprintf(r->msg, sizeof r->msg, "Deleted %.50s", name);
}

/* ---- Requests ------------------------------------------------------------------------------ */

/* Apply: the calibration's and Tuning's preset to Pod's EQ, the answer awaited here (Q2 Pod's page waits 15 s for a
 * reply; its answer comes within a second), its outcome the toast. */
static void apply(rep_t *r) {
    double v[SLIDERS];
    char text[4096];
    eq_t *q = &serve_eq;
    calib_t cal;
    tuning_load(v), calib_load(&cal);
    if (q->state == EQ_WAITING) /* the page's own get: its answer first */
        while (eq_poll(q) == EQ_WAITING) usleep(50000);
    if (!profile_text(&cal, v, text, sizeof text) || !eq_apply(q, text))
        return fail(r, "error", "Couldn't ask Q2 Pod");
    while (eq_poll(q) == EQ_WAITING) usleep(50000);
    if (q->state == EQ_OK) {
        prof_t p;
        profile_active(&p);
        if (q->backed_up) snprintf(r->msg, sizeof r->msg, "Applied. The EQ before is in EQ/before_attune.txt");
        else snprintf(r->msg, sizeof r->msg, "Applied %.40s to Pod's EQ", p.name);
    }
    else if (q->state == EQ_ERROR)
        snprintf(r->msg, sizeof r->msg, "Pod's EQ: %.50s", q->why);
    else
        snprintf(r->msg, sizeof r->msg, "Q2 Pod didn't answer");
}

static void save(rep_t *r) {
    double v[SLIDERS];
    calib_t cal;
    tuning_load(v), calib_load(&cal);
    if (profile_export(&cal, v))
        snprintf(r->msg, sizeof r->msg, "Saved %.56s", export_name());
    else
        fail(r, "error", write_error());
}

/* ---- The preview song: the card's folders and songs, and the pick ----------------------- */

#define SONG_ROWS 50 /* a page of the browser */

typedef struct {
    char name[256];
    int dir;
} entry_t;

static int entry_cmp(const void *a, const void *b) {
    const entry_t *x = a, *y = b;
    return x->dir != y->dir ? y->dir - x->dir : strcasecmp(x->name, y->name);
}

/* path, resolved, when it is the card's root or within it, into out (PATH_MAX) */
static int on_card(const char *path, char *out) {
    char root[PATH_N], rr[PATH_MAX];
    card_root(root, sizeof root);
    if (!realpath(root, rr) || !realpath(path, out)) return 0;
    size_t n = strlen(rr);
    return !strncmp(out, rr, n) && (out[n] == 0 || out[n] == '/');
}

int playing_song(char *path, size_t n, char *title, size_t tn, double *at_s, double *end_s) {
    char f[PATH_N], *s;
    int on = 0;
    double sec = 0, cs = 0, ce = 0;
    *path = *title = 0;
    snprintf(f, sizeof f, "%s/q2-player", tmp_dir);
    if (!(s = file_get(f, 0))) return 0;
    for (char *l = s, *next; *l; l = next) {
        next = l + strcspn(l, "\n");
        if (*next) *next++ = 0;
        if (!strcmp(l, "status=playing") || !strcmp(l, "status=paused")) on = 1;
        else if (!strncmp(l, "path=", 5)) snprintf(path, n, "%s", l + 5);
        else if (!strncmp(l, "title=", 6)) snprintf(title, tn, "%s", l + 6);
        else if (!strncmp(l, "sec=", 4)) sec = atof(l + 4);
        else if (!strncmp(l, "cuestart=", 9)) cs = atof(l + 9) / 1000;
        else if (!strncmp(l, "cueend=", 7)) ce = atof(l + 7) / 1000;
    }
    free(s);
    /* sec counts from the track's start, a CUE track's too; cuestart and cueend (ms) place the
     * track in its file */
    if (at_s) *at_s = cs + (sec > 0 ? sec : 0);
    if (end_s) *end_s = ce > cs ? ce : 0;
    char real[PATH_MAX];
    return on && *path && on_card(path, real) && song_file(path);
}

/* A folder systems keep on a card for themselves, never music: Windows' and Android's, and a disk
 * check's FOUND.000. */
static int system_dir(const char *name) {
    static const char *const SYS[] = { "System Volume Information", "$RECYCLE.BIN", "RECYCLER", "LOST.DIR" };
    for (size_t i = 0; i < sizeof SYS / sizeof *SYS; ++i)
        if (!strcasecmp(name, SYS[i])) return 1;
    return !strncasecmp(name, "FOUND.", 6) && strlen(name) == 9 && strspn(name + 6, "0123456789") == 3;
}

/* A folder's page: its folders, then its songs, from index from; a cursor when there are more. */
static void songs(rep_t *r, const char *dir, int from) {
    char real[PATH_MAX], chosen[PATH_N], path[PATH_MAX + 260];
    if (!on_card(dir, real)) return fail(r, "error", "That folder isn't on the card");
    DIR *d = opendir(real);
    if (!d) return fail(r, "error", "Couldn't read that folder");
    entry_t *e = 0;
    int n = 0, cap = 0;
    for (struct dirent *de; (de = readdir(d));) {
        struct stat st;
        if (de->d_name[0] == '.') continue; /* hidden, the app folders among them */
        snprintf(path, sizeof path, "%s/%s", real, de->d_name);
        if (stat(path, &st)) continue;
        int isdir = S_ISDIR(st.st_mode);
        if (isdir && system_dir(de->d_name)) continue;
        if (!isdir && !(S_ISREG(st.st_mode) && song_file(de->d_name))) continue;
        if (n == cap) {
            entry_t *m = realloc(e, sizeof *e * (size_t)(cap = cap ? 2 * cap : 64));
            if (!m) break;
            e = m;
        }
        snprintf(e[n].name, sizeof e[n].name, "%s", de->d_name), e[n++].dir = isdir;
    }
    closedir(d);
    if (n) qsort(e, (size_t)n, sizeof *e, entry_cmp);
    preview_song(chosen, sizeof chosen);
    int i = from;
    for (; i < n; ++i) {
        char name[256];
        snprintf(path, sizeof path, "%s/%s", real, e[i].name);
        if (e[i].dir ? !row(r, "list", "song", e[i].name, "", path)
                     : (song_name(e[i].name, name, sizeof name),
                        !row(r, "action", "pick", name, strcmp(path, chosen) ? "" : "Preview song", path)))
            break;
    }
    if (i < n) /* the rest on the next page, which Q2 Pod asks for itself with "pages" */
        snprintf(r->cursor, sizeof r->cursor, "%d", i), snprintf(r->msg, sizeof r->msg, "%s", has_cap("pages") ? "pages" : "");
    if (!n && !from && !r->count) row(r, "info", "", "No folders or songs here", "", "");
    free(e);
}

/* "song": the song playing, then the card's root; "song DIR": that folder; a cursor last. */
static void song_level(rep_t *r, int args, char **a) {
    char root[PATH_N], path[PATH_N], title[256];
    const char *dir = args && a[0][0] == '/' ? a[0] : 0;
    const char *cur = args && a[args - 1][0] != '/' ? a[args - 1] : 0;
    int from = cur ? atoi(cur) : 0;
    card_root(root, sizeof root);
    if (!dir && !from && playing_song(path, sizeof path, title, sizeof title, 0, 0)) {
        char name[256];
        song_name(path, name, sizeof name);
        row(r, "action", "pick", "Use the song playing now", *title ? title : name, path);
    }
    songs(r, dir ? dir : root, from < 0 ? 0 : from);
}

static void pick(rep_t *r, const char *path) {
    char real[PATH_MAX], name[256];
    struct stat st;
    if (!on_card(path, real) || stat(real, &st) || !S_ISREG(st.st_mode) || !song_file(real))
        return fail(r, "error", "That song isn't on the card");
    if (!preview_song_set(real)) return fail(r, "error", write_error());
    song_name(real, name, sizeof name);
    size_t n = strlen(name);
    if (n > 40) /* the toast's room, cut before a character's first byte */
        for (n = 40; n && ((unsigned char)name[n] & 0xc0) == 0x80;) --n;
    name[n] = 0;
    for (char *c = name; *c; ++c) /* the message goes out as it is: none of these in it */
        if (*c == '%' || *c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
    snprintf(r->msg, sizeof r->msg, "Preview song: %.40s", name); /* already cut: the bound is gcc's */
}

static void op_menu(rep_t *r, int args, char **a) { menu(r); }
static void op_song(rep_t *r, int args, char **a) { song_level(r, args, a); }
static void op_pick(rep_t *r, int args, char **a) { pick(r, a[0]); }
static void op_uncal(rep_t *r, int args, char **a) {
    if (calib_reset()) snprintf(r->msg, sizeof r->msg, "Calibration reset. Apply to update Pod's EQ");
    else fail(r, "error", "There's no calibration");
}
static void op_profiles(rep_t *r, int args, char **a) { profiles(r); }
static void op_use(rep_t *r, int args, char **a) { use(r, a[0]); }
static void op_pren(rep_t *r, int args, char **a) { pren(r, a[0], a[1]); }
static void op_pdel(rep_t *r, int args, char **a) { pdel(r, a[0]); }
static void op_about(rep_t *r, int args, char **a) { about(r); }
static void op_apply(rep_t *r, int args, char **a) { apply(r); }
static void op_save(rep_t *r, int args, char **a) { save(r); }

/* The page's ops: their arguments, at least and at most, and whether they need Q2 Pod's caps
 * (the page shows what's missing till then). */
static const struct {
    const char *op;
    int min, max, caps;
    void (*run)(rep_t *r, int args, char **a);
} OPS[] = {
    { "menu", 0, 1, 0, op_menu },         { "about", 0, 0, 0, op_about },
    { "song", 0, 2, 1, op_song },         { "pick", 1, 1, 1, op_pick },
    { "uncal", 0, 0, 1, op_uncal },       { "profiles", 0, 1, 1, op_profiles },
    { "use", 1, 1, 1, op_use },           { "pnew", 0, 1, 1, pnew },
    { "pren", 2, 2, 1, op_pren },         { "pdel", 1, 1, 1, op_pdel },
    { "apply", 0, 0, 1, op_apply },       { "save", 0, 0, 1, op_save },
};

static void handle(rep_t *r, const char *op, int args, char **a) {
    for (size_t i = 0; i < sizeof OPS / sizeof *OPS; ++i) {
        if (strcmp(op, OPS[i].op)) continue;
        if (args >= OPS[i].min && args <= OPS[i].max && (!OPS[i].caps || !missing_cap())) return OPS[i].run(r, args, a);
        LOG("request: bad op \"%.40s\"", op);
        return fail(r, "bad", "Bad request");
    }
    LOG("request: unsupported op \"%.40s\"", op);
    fail(r, "unsupported", "Not supported");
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
        id = f[0], handle(&r, f[1], k - 2, f + 2);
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
    if (!run_held()) store_recover(); /* not while a Calibrate or Tuning run is up and may be saving */
    if (!missing_cap()) eq_send(&serve_eq, "get"); /* the page's first ask has it ready */

    for (long long last = mono_ms(); !quit;) {
        struct pollfd p = { listener, POLLIN, 0 };
        int fd;
        if (poll(&p, 1, 250) > 0 && (fd = accept(listener, 0, 0)) >= 0) answer(fd), last = mono_ms();
        eq_poll(&serve_eq);
        if (mono_ms() - last < idle) continue;
        if (!run_held()) break;
        last = mono_ms(); /* a full-screen run is up: its page is silent, not gone */
    }
    LOG("serve: %s", quit ? "stopped" : "idle, ending");
    close(listener);
    unlink(addr.sun_path);
    return 0;
}
