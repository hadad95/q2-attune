/* Attune's state on the card. Profiles, one per IEM, each a folder app_dir/profiles/<name>/ (its
 * name is the profile's, so the card reads plainly in a reader) holding Tuning's slider values in
 * tuning.txt ("key=value" a line, dB), the calibration in
 * calib.txt (its matches and strength; the filters are fitted again when it is read) and the one
 * before it in calib.txt.1; app_dir/profile.txt names the one in use. The preset of the one in
 * use is exported to the card's EQ folder as "Attune - <name>.txt", where Q2 Pod's EQ page
 * imports from. The preview song, app_dir/preview.txt, is shared. */
#include "attune.h"
#include "calib.h"
#include "dsp.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <time.h>
#include <unistd.h>

#define TUNING_FILE "tuning.txt"
#define CALIB_FILE "calib.txt"
#define ACTIVE_FILE "profile.txt"

/* ---- Profiles ------------------------------------------------------------------------------ */

static void prof_path(const char *name, const char *file, char *out, size_t n) {
    snprintf(out, n, "%s/profiles/%s%s%s", app_dir, name, file ? "/" : "", file ? file : "");
}

static int by_name(const void *a, const void *b) { return strcasecmp(((const prof_t *)a)->name, ((const prof_t *)b)->name); }

int profile_list(prof_t *out, int max) {
    char dir[PATH_N], path[PATH_N];
    int n = 0;
    snprintf(dir, sizeof dir, "%s/profiles", app_dir);
    DIR *d = opendir(dir);
    for (struct dirent *de; d && n < max && (de = readdir(d));) {
        struct stat st;
        if (de->d_name[0] == '.' || strlen(de->d_name) > PROFILE_NAME) continue; /* hidden, ours mid-rename */
        prof_path(de->d_name, 0, path, sizeof path);
        if (stat(path, &st) || !S_ISDIR(st.st_mode)) continue;
        memcpy(out[n].name, de->d_name, strlen(de->d_name) + 1), ++n; /* within PROFILE_NAME: checked */
    }
    if (d) closedir(d);
    qsort(out, (size_t)n, sizeof *out, by_name);
    return n;
}

/* name is a profile's: exactly one profile_list gives, so no "..", no "/" and no hidden folder
 * (the name comes from the page too). A folder on the card under an unclean name still counts. */
static int exists(const char *name) {
    prof_t l[PROFILES_MAX];
    int n = profile_list(l, PROFILES_MAX);
    for (int i = 0; i < n; ++i)
        if (!strcmp(l[i].name, name)) return 1;
    return 0;
}

static int set_active(const char *name) {
    char path[PATH_N], text[PROFILE_NAME + 2];
    snprintf(path, sizeof path, "%s/" ACTIVE_FILE, app_dir);
    int n = snprintf(text, sizeof text, "%s\n", name);
    return file_put(path, text, (size_t)n, 1);
}

static int make_dir(const char *name) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/profiles", app_dir);
    mkdir(path, 0755);
    prof_path(name, 0, path, sizeof path);
    return !mkdir(path, 0755) || errno == EEXIST;
}

/* The profile in use: profile.txt's, else the first by name; with none at all, "Default" is made,
 * taking any slider and calibration files a version before profiles left in app_dir. */
int profile_active(prof_t *p) {
    static prof_t l[PROFILES_MAX];
    char path[PATH_N];
    int n = profile_list(l, PROFILES_MAX);
    if (!n) {
        static const char *const OLD[] = { TUNING_FILE, CALIB_FILE, CALIB_FILE ".1" };
        snprintf(p->name, sizeof p->name, "Default");
        if (!make_dir("Default")) {
            LOG("store: can't make the Default profile");
            return 0;
        }
        for (size_t i = 0; i < sizeof OLD / sizeof *OLD; ++i) {
            char old[PATH_N], to[PATH_N];
            snprintf(old, sizeof old, "%s/%s", app_dir, OLD[i]);
            prof_path("Default", OLD[i], to, sizeof to);
            if (!rename(old, to)) LOG("store: %s moved to the Default profile", OLD[i]);
        }
        set_active("Default");
        LOG("store: profile Default made");
        return 1;
    }
    snprintf(path, sizeof path, "%s/" ACTIVE_FILE, app_dir);
    char *s = file_get(path, 0);
    if (s) s[strcspn(s, "\n")] = 0;
    *p = l[0];
    for (int i = 0; s && i < n; ++i) /* case aside: FAT can't tell names apart by case alone */
        if (!strcasecmp(l[i].name, s)) *p = l[i];
    free(s);
    return 1;
}

/* the active profile's folder, for a file in it */
static void file_path(const char *file, char *out, size_t n) {
    prof_t p;
    if (profile_active(&p)) prof_path(p.name, file, out, n);
    else snprintf(out, n, "%s/%s", app_dir, file); /* the card can't take a folder: app_dir's */
}

int profile_use(const char *name) {
    if (!exists(name)) return 0;
    int ok = set_active(name);
    LOG("store: profile %s %s", name, ok ? "in use" : "not set: can't write");
    return ok;
}

int profile_clean_name(const char *in, char *out, size_t n) {
    size_t k = 0, max = n - 1 < PROFILE_NAME ? n - 1 : PROFILE_NAME;
    for (const unsigned char *c = (const unsigned char *)in; *c;) {
        /* one character whole: its lead byte says how long; a stray byte counts as one */
        size_t len = *c >= 0xf0 ? 4 : *c >= 0xe0 ? 3 : *c >= 0xc0 ? 2 : 1;
        for (size_t i = 1; i < len; ++i)
            if ((c[i] & 0xc0) != 0x80) len = 1;
        unsigned char ch = len > 1 ? 0 : *c < 32 || *c == 127 ? ' ' : strchr("/\\:*?\"<>|%", *c) ? '-' : *c;
        /* none leading or doubled; no leading dot, which would hide the folder (% goes too: the page's
         * toasts carry a name unescaped) */
        if ((ch == ' ' && (!k || out[k - 1] == ' ')) || (ch == '.' && !k)) { c += len; continue; }
        if (k + len > max) break;
        if (len > 1) memcpy(out + k, c, len);
        else out[k] = (char)(ch >= 0x80 ? '-' : ch); /* a stray byte of no character */
        k += len, c += len;
    }
    while (k && (out[k - 1] == ' ' || out[k - 1] == '.')) --k; /* nor a trailing one; FAT drops dots */
    out[k] = 0;
    return k > 0;
}

/* name, made unique among the profiles (but not against skip's own): "Name 2", "Name 3"... The
 * card's FAT doesn't tell case apart, so neither does this. */
static void unique(char *name, size_t n, const char *skip) {
    prof_t l[PROFILES_MAX];
    int count = profile_list(l, PROFILES_MAX);
    char base[PROFILE_NAME + 1], try[PROFILE_NAME + 8];
    snprintf(base, sizeof base, "%s", name);
    snprintf(try, sizeof try, "%s", base);
    for (int k = 2;; ++k) {
        int clash = 0;
        for (int i = 0; i < count; ++i)
            if ((!skip || strcasecmp(l[i].name, skip)) && !strcasecmp(l[i].name, try)) clash = 1;
        if (!clash) break;
        /* room for " k" within PROFILE_NAME, the base cut on a character and then of any space or dot at
         * its end, as profile_clean_name would have it */
        size_t room = PROFILE_NAME - (size_t)snprintf(0, 0, " %d", k), bl = strlen(base);
        if (bl > room) {
            for (bl = room; bl && ((unsigned char)base[bl] & 0xc0) == 0x80;) --bl;
            while (bl && (base[bl - 1] == ' ' || base[bl - 1] == '.')) --bl;
        }
        snprintf(try, sizeof try, "%.*s %d", (int)bl, base, k);
    }
    snprintf(name, n, "%s", try);
}

int profile_new(const char *name_in, char *made, size_t n) {
    prof_t l[PROFILES_MAX];
    char name[PROFILE_NAME + 8];
    int count = profile_list(l, PROFILES_MAX);
    if (count >= PROFILES_MAX) return -1;
    if (name_in) {
        if (!profile_clean_name(name_in, name, sizeof name)) return -2;
    } else
        snprintf(name, sizeof name, "Profile %d", count + 1);
    unique(name, sizeof name, 0);
    if (!make_dir(name) || !set_active(name)) {
        LOG("store: can't make profile %s", name);
        return 0;
    }
    LOG("store: profile %s made, in use", name);
    if (made) snprintf(made, n, "%s", name);
    return 1;
}

/* a profile's folder moved from one name to another; a change of case alone goes by
 * profiles/.renaming-<to>, FAT taking the two names for one. The new name is on the card meanwhile,
 * so store_recover can finish the move. */
static int move_profile(const char *from, const char *to) {
    char a[PATH_N], b[PATH_N], mid[PATH_N];
    prof_path(from, 0, a, sizeof a), prof_path(to, 0, b, sizeof b);
    if (strcasecmp(from, to)) return !rename(a, b);
    snprintf(mid, sizeof mid, "%s/profiles/.renaming-%s", app_dir, to);
    if (rename(a, mid)) return 0;
    if (!rename(mid, b)) return 1;
    if (rename(mid, a)) LOG("store: profile %s left in %s: can't move it back", from, mid);
    return 0;
}

int profile_rename(const char *old, const char *name_in, char *made, size_t n) {
    char name[PROFILE_NAME + 8];
    prof_t cur;
    if (!exists(old)) return 0;
    if (!profile_clean_name(name_in, name, sizeof name)) return -2;
    unique(name, sizeof name, old);
    profile_active(&cur);
    int ok = 1;
    if (strcmp(old, name)) {
        ok = move_profile(old, name);
        /* the one in use must follow its folder; when the card can't take that, the folder goes back (no room
         * needed) and the card is full */
        if (ok && !strcmp(cur.name, old) && !set_active(name)) {
            ok = 0;
            if (!move_profile(name, old)) LOG("store: profile %s not moved back to %s", name, old);
        }
    }
    LOG("store: profile %s %s %s", old, ok ? "renamed" : "not renamed: can't", name);
    if (ok && made) snprintf(made, n, "%s", name);
    return ok;
}

int profile_delete(const char *name) {
    static const char *const FILES[] = { TUNING_FILE, CALIB_FILE, CALIB_FILE ".1" };
    prof_t l[PROFILES_MAX], cur;
    char path[PATH_N], keep[PROFILE_NAME + 8];
    int n = profile_list(l, PROFILES_MAX);
    if (n < 2 || !exists(name)) return 0; /* the last one stays */
    snprintf(keep, sizeof keep, "%s", name); /* name may be one of l's, or cur's */
    profile_active(&cur);
    for (size_t i = 0; i < sizeof FILES / sizeof *FILES; ++i) {
        char tmp[PATH_N + 8];
        prof_path(keep, FILES[i], path, sizeof path);
        unlink(path);
        snprintf(tmp, sizeof tmp, "%s.new", path), unlink(tmp);
        snprintf(tmp, sizeof tmp, "%s.next", path), unlink(tmp);
    }
    prof_path(keep, 0, path, sizeof path);
    if (rmdir(path)) { /* something of the user's in it: left, and the profile with it */
        LOG("store: profile %s not deleted: its folder holds other files", keep);
        return 0;
    }
    if (!strcmp(cur.name, keep))
        for (int i = 0; i < n; ++i)
            if (strcmp(l[i].name, keep)) { set_active(l[i].name); break; }
    LOG("store: profile %s deleted", keep);
    return 1;
}

void tuning_load(double v[SLIDERS]) {
    char path[PATH_N];
    file_path(TUNING_FILE, path, sizeof path);
    char *s = file_get(path, 0);
    memset(v, 0, sizeof(double) * SLIDERS);
    for (char *line = s, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        for (int i = 0; i < SLIDERS; ++i)
            if (!strcmp(line, SLIDER[i].key)) v[i] = slider_clamp(i, strtod(eq + 1, 0));
    }
    free(s);
}

int tuning_save(const double v[SLIDERS]) {
    char path[PATH_N], text[512];
    size_t n = 0;
    for (int i = 0; i < SLIDERS; ++i)
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%g\n", SLIDER[i].key, v[i]);
    file_path(TUNING_FILE, path, sizeof path);
    int ok = file_put(path, text, n, 1);
    if (!ok) LOG("store: can't write %s", path);
    return ok;
}

int tuning_flat(const double v[SLIDERS]) {
    for (int i = 0; i < SLIDERS; ++i)
        if (v[i]) return 0;
    return 1;
}

/* ---- The card's room ------------------------------------------------------------------------ */

#define ROOM_MIN (256 * 1024) /* less free than this: the card is taken as full */

int card_full(void) {
    struct statvfs v;
    return !statvfs(app_dir, &v) && (unsigned long long)v.f_bavail * v.f_frsize < ROOM_MIN;
}

const char *write_error(void) {
    return card_full() ? "The card is full: free some space" : "Couldn't write to the card";
}

/* ---- The preview song: app_dir/preview.txt, its path on the card ------------------------- */

#define PREVIEW_FILE "preview.txt"

int preview_song(char *out, size_t n) {
    char path[PATH_N];
    snprintf(path, sizeof path, "%s/" PREVIEW_FILE, app_dir);
    char *s = file_get(path, 0);
    if (s) s[strcspn(s, "\n")] = 0;
    int ok = s && *s && strlen(s) < n;
    snprintf(out, n, "%s", ok ? s : "");
    free(s);
    return ok;
}

int preview_song_set(const char *song) {
    char path[PATH_N], text[PATH_N + 1];
    snprintf(path, sizeof path, "%s/" PREVIEW_FILE, app_dir);
    int n = snprintf(text, sizeof text, "%s\n", song);
    int ok = n > 0 && n < (int)sizeof text && file_put(path, text, (size_t)n, 1);
    LOG("store: preview song %s%s", ok ? "" : "not saved: ", song);
    return ok;
}

void song_name(const char *path, char *out, size_t n) {
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    const char *dot = strrchr(b, '.');
    size_t len = dot && dot > b ? (size_t)(dot - b) : strlen(b);
    snprintf(out, n, "%.*s", (int)len, b);
}

int song_file(const char *name) {
    static const char *const EXT[] = { "flac", "mp3", "wav", "m4a", "aac", "ogg", "oga", "opus",
                                       "ape", "wv", "aif", "aiff", "alac", "wma", "mp2" };
    const char *dot = strrchr(name, '.');
    if (!dot || name[0] == '.') return 0;
    for (size_t i = 0; i < sizeof EXT / sizeof *EXT; ++i)
        if (!strcasecmp(dot + 1, EXT[i])) return 1;
    return 0;
}

void card_root(char *out, size_t n) {
    /* the card's root is the app folder's parent: /mnt/mmc/.attune -> /mnt/mmc */
    snprintf(out, n, "%s", app_dir);
    char *slash = strrchr(out, '/');
    if (slash && slash != out) *slash = 0;
}

/* ---- Pod's PEQ before Attune's -------------------------------------------------------------- */

#define APPLIED_FILE "applied.txt"   /* in app_dir: the EQs Attune's Applies left, newest first */
#define APPLIED_MAX (64 * 1024)      /* applied.txt's size: older entries are dropped past it */
#define BACKUP_FILE "before_attune.txt" /* in the card's EQ folder, for Pod's EQ page to import */

/* applied.txt's entries, each an EQ with its lines and the '\n' of its last, an empty line between
 * two. Gives the next entry from *p (moving *p past it) and its length in *n; 0 at the end. */
static const char *applied_next(const char **p, size_t *n) {
    const char *s = *p, *e;
    while (*s == '\n') ++s;
    if (!*s) {
        *p = s;
        return 0;
    }
    e = strstr(s, "\n\n");
    *n = e ? (size_t)(e - s) + 1 : strlen(s);
    *p = s + *n;
    return s;
}

/* 1 when the entry e (n bytes) is the EQ peq, both without the '\n' they end with */
static int same_eq(const char *e, size_t n, const char *peq) {
    size_t pl = strlen(peq);
    if (pl && peq[pl - 1] == '\n') --pl;
    if (n && e[n - 1] == '\n') --n;
    return n == pl && !memcmp(e, peq, n);
}

int peq_backup(const char *peq, int *saved) {
    char path[PATH_N + 32], dir[PATH_N + 4];
    *saved = 0;
    if (!strstr(peq, "Filter")) return 1; /* nothing to keep */
    snprintf(path, sizeof path, "%s/" APPLIED_FILE, app_dir);
    char *applied = file_get(path, 0);
    const char *p = applied, *e;
    size_t n;
    int ours = 0;
    while (applied && !ours && (e = applied_next(&p, &n))) ours = same_eq(e, n, peq);
    free(applied);
    if (ours) return 1;
    card_root(dir, PATH_N);
    strcat(dir, "/EQ");
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/" BACKUP_FILE, dir);
    int ok = file_put(path, peq, strlen(peq), 1);
    LOG("store: Pod's PEQ before Attune's %s %s", ok ? "saved to" : "couldn't be saved to", path);
    return *saved = ok;
}

/* Records peq first in applied.txt, then the earlier entries (not peq's own) while they fit in
 * APPLIED_MAX: an entry is kept whole or dropped, from the oldest end. */
void peq_applied(const char *peq) {
    char path[PATH_N], *old, *text;
    size_t pl = strlen(peq), n, el, cap = pl + 2 > APPLIED_MAX ? pl + 2 : APPLIED_MAX;
    int nl = pl && peq[pl - 1] == '\n';
    const char *p, *e;
    snprintf(path, sizeof path, "%s/" APPLIED_FILE, app_dir);
    text = malloc(cap);
    if (!text) { /* no memory: peq alone */
        if (!file_put(path, peq, pl, 1)) LOG("store: can't write %s", path);
        return;
    }
    memcpy(text, peq, pl), n = pl;
    if (!nl) text[n++] = '\n';
    old = file_get(path, 0), p = old;
    while (old && (e = applied_next(&p, &el))) {
        size_t cost = el + (e[el - 1] != '\n') + 1; /* with the empty line before it */
        if (same_eq(e, el, peq)) continue;
        if (n + cost > APPLIED_MAX) break;
        text[n++] = '\n';
        memcpy(text + n, e, el), n += el;
        if (e[el - 1] != '\n') text[n++] = '\n';
    }
    free(old);
    if (!file_put(path, text, n, 1)) LOG("store: can't write %s", path);
    free(text);
}

/* ---- The calibration ----------------------------------------------------------------------- */

/* fit: the filters fitted too, as the preset needs; without, the date, strength and matches alone */
static int calib_read_at(calib_t *c, const char *path, int fit) {
    char *s = file_get(path, 0);
    int bands = 0;
    memset(c, 0, sizeof *c);
    c->strength = 50;
    for (char *line = s, *next; line && *line; line = next) {
        next = line + strcspn(line, "\n");
        if (*next) *next++ = 0;
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "date")) snprintf(c->date, sizeof c->date, "%s", v);
        else if (!strcmp(line, "strength")) c->strength = atoi(v);
        else if (!strcmp(line, "unheard"))
            for (char *t = v; *t; t += strcspn(t, ",") + !!t[strcspn(t, ",")]) {
                double hz = strtod(t, 0);
                for (int i = 0; i < CAL_BANDS; ++i)
                    if (fabs(hz - CAL_FC[i]) < CAL_FC[i] * 0.05) c->unheard |= 1u << i;
            }
        else if (!strncmp(line, "match", 5)) {
            double hz = strtod(line + 5, 0), m = strtod(v, 0);
            for (int i = 0; i < CAL_BANDS; ++i)
                if (fabs(hz - CAL_FC[i]) < CAL_FC[i] * 0.05)
                    c->match[i] = m < CAL_MIN ? CAL_MIN : m > CAL_MAX ? CAL_MAX : m, bands |= 1 << i;
        }
    }
    free(s);
    if (c->strength < 0 || c->strength > 100) c->strength = 50;
    c->strength = c->strength / STRENGTH_STEP * STRENGTH_STEP;
    if (bands != (1 << CAL_BANDS) - 1) return memset(c, 0, sizeof *c), 0; /* none, or not whole */
    c->have = c->saved = 1;
    if (fit) calib_fit(c);
    return 1;
}

static int calib_read(calib_t *c, const char *name) {
    char path[PATH_N];
    file_path(name, path, sizeof path);
    return calib_read_at(c, path, 1);
}

int calib_load_of(const char *name, calib_t *c) {
    char path[PATH_N];
    prof_path(name, CALIB_FILE, path, sizeof path);
    return calib_read_at(c, path, 0);
}

int calib_load(calib_t *c) { return calib_read(c, CALIB_FILE); }
int calib_load_prev(calib_t *c) { return calib_read(c, CALIB_FILE ".1"); }

int calib_save(calib_t *c, int fresh) {
    char path[PATH_N], old[PATH_N + 4], next[PATH_N + 8], text[1024];
    file_path(CALIB_FILE, path, sizeof path);
    snprintf(old, sizeof old, "%s.1", path);
    snprintf(next, sizeof next, "%s.next", path);
    if (fresh || !c->date[0]) {
        time_t now = time(0);
        strftime(c->date, sizeof c->date, "%Y-%m-%d %H:%M", localtime(&now));
    }
    size_t n = (size_t)snprintf(text, sizeof text, "date=%s\nstrength=%d\n", c->date, c->strength);
    for (int i = 0; i < CAL_BANDS; ++i)
        n += (size_t)snprintf(text + n, sizeof text - n, "match%.0f=%g\n", round(CAL_FC[i]), c->match[i]);
    /* the bands not heard, by their centres: "unheard=16000" */
    for (int i = 0, first = 1; i < CAL_BANDS; ++i)
        if (c->unheard >> i & 1)
            n += (size_t)snprintf(text + n, sizeof text - n, "%s%.0f", first ? "unheard=" : ",", round(CAL_FC[i])), first = 0;
    if (c->unheard) n += (size_t)snprintf(text + n, sizeof text - n, "\n");
    /* a fresh one written whole first, and only then the one before moved to .1 (for comparing
     * and Discard): a full card leaves the calibration in use as it was. One not on the card yet
     * is a fresh one too, so the one in use is kept as .1 */
    int ok = fresh || !c->saved ? file_put(next, text, n, 1) && (rename(path, old), !rename(next, path))
                                : file_put(path, text, n, 1);
    if (!ok) unlink(next);
    if (!ok) LOG("store: can't write %s", path);
    c->have = ok || c->have;
    if (ok) c->saved = 1;
    return ok;
}

int calib_reset(void) {
    char path[PATH_N], old[PATH_N + 4];
    file_path(CALIB_FILE, path, sizeof path);
    snprintf(old, sizeof old, "%s.1", path);
    int ok = !rename(path, old); /* kept as the one before, as a session's Discard would find it */
    LOG("store: calibration %s", ok ? "reset, kept as calib.txt.1" : "not reset: none");
    return ok;
}

int calib_discard(const calib_t *c) {
    char path[PATH_N], old[PATH_N + 4];
    if (!c->saved) { /* never on the card: calib.txt is the one in use, so nothing to bring back */
        LOG("store: calibration discarded, it was never saved");
        return 1;
    }
    file_path(CALIB_FILE, path, sizeof path);
    snprintf(old, sizeof old, "%s.1", path);
    int ok = !rename(old, path) || !unlink(path);
    LOG("store: calibration discarded, %s", access(path, 0) ? "none kept" : "the one before back");
    return ok;
}

/* ---- Recovery after a power cut ------------------------------------------------------------ */

/* The first entry in profiles/ named .renaming or .renaming-<rest>, a folder: its name in out.
 * 0 when there is none. */
static int find_renaming(char *out, size_t n) {
    char dir[PATH_N];
    struct stat st;
    int found = 0;
    snprintf(dir, sizeof dir, "%s/profiles", app_dir);
    DIR *d = opendir(dir);
    for (struct dirent *de; d && !found && (de = readdir(d));) {
        if (strcmp(de->d_name, ".renaming") && strncmp(de->d_name, ".renaming-", 10)) continue;
        if (!fstatat(dirfd(d), de->d_name, &st, 0) && S_ISDIR(st.st_mode)) snprintf(out, n, "%s", de->d_name), found = 1;
    }
    if (d) closedir(d);
    return found;
}

/* A folder left mid-rename gets its profile's name, or "Recovered" when its rest is no clean name.
 * Found one entry at a time, since each rename changes the listing; a failed rename stops the pass. */
static void recover_folders(void) {
    char from[PATH_N], to[PATH_N], found[256], name[PROFILE_NAME + 8];
    while (find_renaming(found, sizeof found)) {
        int clean = !strncmp(found, ".renaming-", 10) && profile_clean_name(found + 10, name, sizeof name) &&
                    !strcmp(name, found + 10);
        if (!clean) snprintf(name, sizeof name, "Recovered");
        unique(name, sizeof name, 0);
        prof_path(found, 0, from, sizeof from), prof_path(name, 0, to, sizeof to);
        if (rename(from, to)) {
            LOG("store: profile folder %s not recovered", found);
            return;
        }
        LOG("store: profile folder %s recovered as %s", found, name);
    }
}

/* A save cut between its renames leaves calib.txt.next, the fresh calibration. Where calib.txt is
 * in place the save moved nothing, so the leftover goes; where it is not, a whole one takes its
 * place and one that isn't whole is removed. */
static void recover_calibs(void) {
    prof_t l[PROFILES_MAX];
    int n = profile_list(l, PROFILES_MAX);
    for (int i = 0; i < n; ++i) {
        char next[PATH_N], path[PATH_N];
        struct stat st;
        calib_t c;
        prof_path(l[i].name, CALIB_FILE ".next", next, sizeof next);
        prof_path(l[i].name, CALIB_FILE, path, sizeof path);
        if (stat(next, &st) || !S_ISREG(st.st_mode)) continue;
        if (!access(path, F_OK)) {
            unlink(next);
            LOG("store: profile %s: calib.txt.next removed, calib.txt is in place", l[i].name);
        } else if (!calib_read_at(&c, next, 0)) {
            unlink(next);
            LOG("store: profile %s: calib.txt.next removed, not whole", l[i].name);
        } else if (!rename(next, path)) {
            LOG("store: profile %s: calib.txt.next put back as calib.txt", l[i].name);
        } else
            LOG("store: profile %s: calib.txt.next not put back", l[i].name);
    }
}

/* Run at the server's start: finishes or undoes what a power cut left between two renames. Logs
 * each thing done. Makes nothing on a card with no profiles folder. */
void store_recover(void) {
    char dir[PATH_N];
    struct stat st;
    snprintf(dir, sizeof dir, "%s/profiles", app_dir);
    if (stat(dir, &st) || !S_ISDIR(st.st_mode)) return;
    recover_folders();
    recover_calibs();
}

/* ---- The preset: the calibration at its strength, then Tuning's sliders ------------------------ */

void profile_bands(const calib_t *c, const double v[SLIDERS], preset_t *p, int keep) {
    if (c && c->have) calib_bands(c, c->strength, p, keep);
    tuning_bands(v, p, keep);
}

int profile_text(const calib_t *c, const double v[SLIDERS], char *out, size_t n) {
    preset_t p = { 0 };
    profile_bands(c, v, &p, 0);
    return preset_text(&p, out, n) > 0;
}

const char *export_name(void) {
    static char name[PROFILE_NAME + 32];
    prof_t p;
    profile_active(&p);
    snprintf(name, sizeof name, "Attune - %s.txt", p.name);
    return name;
}

int profile_export(const calib_t *c, const double v[SLIDERS]) {
    char dir[PATH_N + 4], path[PATH_N + 72], text[4096];
    card_root(dir, PATH_N);
    strcat(dir, "/EQ"); /* /mnt/mmc/EQ, where Pod's EQ page imports from */
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/%s", dir, export_name());
    int ok = profile_text(c, v, text, sizeof text) && file_put(path, text, strlen(text), 1);
    LOG("store: %s %s", ok ? "exported" : "can't export", path);
    return ok;
}
