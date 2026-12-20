/* Attune, a Q2 Pod card app (PLAN.md): one binary that serves the app's page ("q2-attune serve
 * DIR", started by run) and, in later phases, the full-screen runs Q2 Pod starts for its screen
 * rows ($Q2_URI set). This is what the parts share. */
#ifndef ATTUNE_H
#define ATTUNE_H
#include "calib.h"
#include "dsp.h"
#include <stddef.h>

/* VERSION is the Makefile's, from the file VERSION. */
#define PATH_N 512

/* ---- common.c ------------------------------------------------------------------------------ */

/* Where things are. app_dir is the app's card folder (/mnt/mmc/.q2/apps/attune, or
 * /mnt/mmc/.attune before Q2 Pod 2.0.6), from run; tmp_dir holds Q2 Pod's files (/tmp); card_dir is
 * the card (/mnt/mmc). On the host, $ATTUNE_TMP moves tmp_dir and the checks set card_dir. */
extern char app_dir[256], tmp_dir[256], card_dir[256];
void paths_init(const char *dir);

/* path's bytes, malloc'd and NUL-terminated, *n their count when n is given; 0 when it can't be
 * read or is over 1 MiB. */
char *file_get(const char *path, size_t *n);
/* path written whole: path.new, then renamed over it, so a reader never sees half of it.
 * sync: fsync it first, for the card. 1 when it was written. */
int file_put(const char *path, const void *data, size_t n, int sync);

/* 1 when /tmp/q2-addon.caps lists word. Firmware without the file has no words. */
int has_cap(const char *word);

long long mono_ms(void);

/* A full-screen run (Tuning, Calibrate) calls run_hold once it is up: it holds a lock on
 * tmp_dir/q2-attune.screen until it ends. run_held says whether one does, so the server does not
 * end itself while the page is silent. */
void run_hold(void);
int run_held(void);

/* ---- log.c: app_dir/attune.log, the only way to debug on a Q2 without a shell -------------- */

/* A line, printf-style, with the time and pid. The file is kept under LOG_MAX: past it, it moves
 * to attune.log.1 (one older file kept) and a new one starts. Never fails loudly. */
#define LOG_MAX (128 * 1024)
void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#define LOG(...) logf_(__VA_ARGS__)

/* ---- eq.c: Q2 Pod's EQ for card apps (docs/internals.md, Q2 Shelf, Card apps, EQ) ---------- */

/* One request at a time: tmp_dir/q2-attune.eq, a new seq on line 1 then the body; the answer in
 * q2-attune.eq.done, "<seq> ok" then the mode and the PEQ, or "<seq> error <why>". */
enum { EQ_IDLE, EQ_WAITING, EQ_OK, EQ_ERROR, EQ_TIMEOUT };
#define EQ_WAIT_MS 3000 /* Q2 Pod reads the file every 500 ms and answers within the same pass */
/* a run leaving waits this long: Q2 Pod KILLs a run 3 s after its TERM (Return held), and each
 * of an Apply's two round trips takes up to 500 ms */
#define EQ_FINISH_MS 2000

typedef struct {
    int state;          /* EQ_ */
    char seq[24];       /* the request out, or answered last */
    long long sent;     /* mono_ms when it went out */
    char why[128];      /* EQ_ERROR's reason, as Q2 Pod gave it */
    char mode[8];       /* EQ_OK: "peq", "3eq" or "off" */
    char *text;         /* EQ_OK: the PEQ as preset text, malloc'd */
    int get;            /* the request out is "get": its answer logged in one line, no PEQ */
    int apply;          /* an eq_apply under way: its get, then its preset */
    char *pending;      /* eq_apply's preset, sent once its get is answered */
    int backed_up;      /* eq_apply saved Pod's PEQ before it to EQ/before_attune.txt */
} eq_t;

/* Sends body ("get", "on", "off" or a preset). 0 when one is still waiting or the file can't be
 * written. */
int eq_send(eq_t *q, const char *body);
/* Looks for the answer; returns q->state. A wait past EQ_WAIT_MS becomes EQ_TIMEOUT. */
int eq_poll(eq_t *q);
/* Apply: preset to Pod's EQ, keeping the PEQ it replaces. A "get" first; when the PEQ it answers
 * isn't one Attune applied (applied.txt), it is saved to the card's EQ/before_attune.txt
 * (q->backed_up), and only then is the preset sent, all within eq_poll's EQ_WAITING. One that
 * can't be saved leaves Pod's EQ as it was: EQ_ERROR. 0 when it can't be asked. */
int eq_apply(eq_t *q, const char *preset);
/* Before a run exits: polls until the answer (an Apply's preset too) is in, or EQ_FINISH_MS has
 * passed, so the preset isn't left unsent and applied.txt is recorded. */
void eq_finish(eq_t *q);
/* The keeping, in store.c: peq_backup saves peq to EQ/before_attune.txt unless it is one of the
 * EQs peq_applied recorded or has no filter (1, *saved when it wrote); peq_applied records the
 * PEQ an Apply left, ahead of the earlier ones. */
int peq_backup(const char *peq, int *saved);
void peq_applied(const char *peq);
/* Parses an answer's text into q (the part of eq_poll a check can drive). 1 when it answers
 * q->seq. */
int eq_answer(eq_t *q, const char *done);

/* The PEQ's bands in use (ON filters) and whether its preamp is Auto (no Preamp: line). */
int peq_bands_on(const char *text);
int peq_auto_preamp(const char *text);

/* ---- store.c: Tuning's sliders and the calibration on the card, and the export ------------- */

/* Profiles, one per IEM: the sliders, calibration and export below are the active one's. */
#define PROFILES_MAX 20
#define PROFILE_NAME 40 /* bytes at most */
typedef struct { char name[PROFILE_NAME + 8]; } prof_t; /* its name, its folder's too */
int profile_list(prof_t *out, int max);       /* by name, case aside; how many */
int profile_active(prof_t *p);                 /* the one in use; makes "Default" when none */
int profile_use(const char *name);             /* 1 when it's now in use */
/* A name fit for the page and for a FAT folder and file name: no / \ : * ? " < > | %, control
 * characters, leading dot or doubled spaces, PROFILE_NAME bytes at most, cut on a character; 0
 * when nothing is left. */
int profile_clean_name(const char *in, char *out, size_t n);
/* A new profile, in use from now, named name (cleaned, made unique; 0: "Profile N"), its name
 * as made into made. 1; 0 when the card can't take it, -1 at PROFILES_MAX, -2 for an empty
 * name. */
int profile_new(const char *name, char *made, size_t n);
int profile_rename(const char *old, const char *name, char *made, size_t n); /* 1; 0 can't; -2 empty */
int profile_delete(const char *name); /* not the last one; another in use if it was */
/* After a power cut: a profile folder left mid-rename is put back under its name, and a
 * calib.txt.next left by a save is finished or removed. Logs each. Not while a run is up (run_held), which may be saving. */
void store_recover(void);

void tuning_load(double v[SLIDERS]);            /* all 0 when there is no file */
int tuning_save(const double v[SLIDERS]);       /* 1 when written */
int tuning_flat(const double v[SLIDERS]);       /* 1 when every slider is at 0 */
/* The song Tuning previews, chosen on the page: its path, 1 when one is chosen. */
int preview_song(char *out, size_t n);
int preview_song_set(const char *path);
void song_name(const char *path, char *out, size_t n); /* its file name less the extension */
int song_file(const char *name);                       /* 1 for an audio file's name */
/* The song the player has, playing or paused, when it's on the card (player=1's state): its path,
 * title, its place in the file (s; a CUE track's start added) and its track's end in the file (0:
 * the file's end). 1 when there is one. */
int playing_song(char *path, size_t n, char *title, size_t tn, double *at_s, double *end_s);
int card_full(void);          /* 1 when the card has less than 256 KB free */
const char *write_error(void); /* why a write failed, for a toast: the card full, or not */
/* The active profile's calib.txt: 1 when there is a whole one, its filters fitted (calib_fit). */
int calib_load(calib_t *c);
int calib_load_prev(calib_t *c);               /* the one before it, calib.txt.1 */
/* that profile's, in use or not: its date, strength and matches, not fitted (no filters, for
 * a list) */
int calib_load_of(const char *name, calib_t *c);
/* Written. fresh: a new session's, dated now, the one before moved to calib.txt.1; so is one not
 * on the card yet (c->saved 0), which keeps the one in use as calib.txt.1. c->saved is 1 once written. */
int calib_save(calib_t *c, int fresh);
/* calib.txt.1 back as calib.txt, or none. A calibration never saved (c->saved 0) touches no file. */
int calib_discard(const calib_t *c);
int calib_reset(void);                         /* none from now: calib.txt moved to calib.txt.1 */
/* The preset: the calibration at its strength (c may be 0), then Tuning's sliders. keep as
 * tuning_bands'. */
void profile_bands(const calib_t *c, const double v[SLIDERS], preset_t *p, int keep);
int profile_text(const calib_t *c, const double v[SLIDERS], char *out, size_t n); /* APO text */
const char *export_name(void);                 /* "Attune - <active profile>.txt" */
int profile_export(const calib_t *c, const double v[SLIDERS]); /* to <card>/EQ/export_name() */

/* ---- tuning.c and calibrate.c: the full-screen runs of the Tuning and Calibrate rows -------- */

int tuning_main(int argc, char **argv);
int calibrate_main(int argc, char **argv);

/* ---- serve.c ------------------------------------------------------------------------------- */

#define REQ_MAX 8192    /* Q2SPOT/1: a request at most */
#define REPLY_MAX 65536 /* a reply at most */
#define ROWS_MAX 50
#define TEXT_MAX 255    /* a title or subtitle at most, cut on a character boundary */

/* Answers Q2SPOT/1 on tmp_dir/q2-attune.browse.sock until TERM, or IDLE_MS without a request
 * while no full-screen run holds its lock (run_hold).
 * Its exit status is the process's: 0 ends run's loop, anything else restarts it. */
int serve_main(void);
/* One request's reply, into out (REPLY_MAX); its length. */
size_t serve_reply(const char *req, size_t n, char *out);
/* The server's EQ state, which serve_reply shows (the checks set it). */
extern eq_t serve_eq;

#endif
