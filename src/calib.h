/* Calibrate's parts that need no screen or sound, so the host checks drive them (PLAN.md,
 * Calibrate): the test signals, the session's trials, and the fit of the answers to filters. */
#ifndef CALIB_H
#define CALIB_H
#include "dsp.h"

/* ---- The bands: third octaves from 2 to 12.5 kHz, matched against 1 kHz ------------------- */

/* none at 16 kHz: many can barely hear it, and a tone that faint is always judged quieter */
#define CAL_BANDS 9
extern const double CAL_FC[CAL_BANDS];         /* exact centres, 1000 * 2^(k/3) */
extern const char *const CAL_NAME[CAL_BANDS];  /* their nominal names, "2 kHz", "2.5 kHz" */
#define CAL_REF_HZ 1000.0

/* ---- The signals --------------------------------------------------------------------------- */

#define TONE_RATE 48000
#define BURST (TONE_RATE / 2)           /* 500 ms */
#define RAMP (TONE_RATE / 100)          /* 10 ms raised-cosine ramps, inside the burst */
#define GAP (TONE_RATE * 150 / 1000)    /* 150 ms */
#define CYCLE (2 * (BURST + GAP))       /* reference, gap, test, gap */
#define REF_DBFS -18.0                  /* the reference's RMS: loud enough to judge easily (the
                                         * Q2 at a normal listening volume), with room for +12 dB */
#define PEAK_MAX 0.95f                  /* every sample is held within -0.5 dBFS */
#define TONE_WOBBLE 0.015               /* the tone's gentle warble: +-1.5% of its frequency, */
#define TONE_WOBBLE_HZ 5.0              /* five times a second */
#define TONE_NOISE 0.032                /* and a trace of noise in a narrow band about it, at -30 dB
                                         * (-14 dB muffled the tone) */
#define TONE_NOISE_Q 10.0
/* A burst at fc: a sine with a gentle warble and a little narrow-band noise about it, so it stays
 * clear and steady to judge (a pure sine first; a +-5% warble before it wavered through the IEM's
 * peaks and dips) while no single narrow dip decides it. Unit RMS between its ramps, its peak
 * within CREST of that; malloc'd, BURST samples, the same each time (the noise's seed is fc's). */
#define CREST 1.85
float *tone_burst(double fc);

/* The sound Calibrate plays, on demand, filled a block at a time on the output thread: silence
 * until the UI asks (req raised, the rest set first), then the 1 kHz reference alone (T_REF), or
 * a comparison (T_PAIR): what it is against (the 1 kHz reference, or a band, at the reference's
 * level), a gap, and the test band at its level; then silence again. A new ask starts over. */
enum { T_NONE, T_REF, T_PAIR };
typedef struct {
    float *ref, *test[CAL_BANDS];
    volatile int band;        /* the test band for T_PAIR */
    volatile int against;     /* what it is compared with: 0 the 1 kHz reference, k + 1 band k */
    volatile float level;     /* its level, dB from the reference */
    volatile int kind;        /* T_REF or T_PAIR, for the next ask */
    volatile unsigned req;    /* raised by one for each ask */
    volatile int quiet;       /* silence now, the ask dropped */
    unsigned seen;            /* the output thread's: the ask it is on */
    int playing, at, cur, vs; /* what it plays (T_), the frame it is at, the band, against */
    float g;
} tones_t;
#define PAIR_LEN (2 * BURST + GAP)
void tones_fill(tones_t *t, float *lr, int frames);

/* Where an ask of kind (T_) is, ms after its sound starts (negative before); *next gets the ms
 * until that changes, -1 when it won't. What the screen shows of a sound changes only then. */
enum { P_BEFORE, P_REF, P_GAP, P_TEST, P_OVER };
int tones_phase(int kind, long long ms, int *next);

/* ---- The session: a staircase per comparison, the comparisons interleaved, then solved ---- */

/* Each band against its neighbour below (an easy judgement, a third of an octave apart), 2 kHz
 * against 1 kHz, and 4, 8 and 10 kHz against 1 kHz too, so the chain of neighbours can't drift:
 * calib.c solves the bands' matches from all of them together. */
#define CAL_CMPS 12
typedef struct {
    int test, against;  /* bands; against -1: the 1 kHz reference */
    double weight;      /* in the solve: a far comparison is the harder judgement */
} cmp_t;
extern const cmp_t CAL_CMP[CAL_CMPS];

#define CAL_MIN -12.0       /* the test band's level range, dB from what it is against */
#define CAL_MAX 12.0
#define CAL_START 6.0       /* each edge is sought from this far out: clearly louder, or quieter */
#define CAL_STEP 3.0        /* a move, dB */
#define CAL_LOST 9.0        /* "quieter" every time up to here: the test isn't heard */

enum { ANS_QUIETER, ANS_SAME, ANS_LOUDER };
/* One comparison: its two edges are sought, where the test stops sounding louder and where it
 * stops sounding quieter, each from a level clearly past it; the match is their middle. */
typedef struct {
    double level, prev; /* the level to ask, and the one answered before */
    double first;       /* the first edge */
    double same;        /* the innermost level past the first edge: the second lies beyond it */
    double match;       /* the result, once done; NAN when no difference was heard either way */
    int side;           /* the edge sought: +1 louder's, -1 quieter's */
    int last;           /* the answer before, of this edge: -1, 0, 1; NONE at its start */
    int stage;          /* 0 the first edge, 1 the second, 2 both passed in one move: between them */
    int missed;         /* the first edge wasn't found, to the end of the range */
    int trials, quiets, lost, done; /* quiets: its "quieter" answers; lost: the test isn't heard */
} stair_t;
typedef struct {
    stair_t c[CAL_CMPS];
    int cur, answers;
    unsigned seed;
} session_t;

void session_init(session_t *s, unsigned seed); /* s->cur: the first comparison to ask */
/* The answer for comparison s->cur at its level; moves s->cur to another comparison still going,
 * at random. 1 when every one is done. */
int session_answer(session_t *s, int ans);
/* A comparison's result: the test band's level, dB, where it sounded as loud; NAN when no
 * difference was heard, however large. */
double session_diff(const session_t *s, int c);
double session_progress(const session_t *s); /* 0 to 1 */
/* The bands that couldn't be judged, bit i for CAL_FC[i]: not heard (a comparison of one answered
 * "quieter" every time, up to CAL_LOST: its result would be a boost of all the room there was),
 * or no difference heard in any comparison of it. */
unsigned session_unheard(const session_t *s);
/* The bands' matches against 1 kHz, from every comparison's result by weighted least squares
 * (cmp_diffs: CAL_CMPS results, a NAN left out); an unheard band's comparisons left out, its
 * match 0. */
void session_solve(const double *cmp_diffs, unsigned unheard, double match[CAL_BANDS]);

/* ---- The result ---------------------------------------------------------------------------- */

#define CAL_FILTERS 8
#define CAL_CAP 6.0       /* the correction stays within +-6 dB */
#define STRENGTH_STEP 10

typedef struct {
    int have;
    char date[24];             /* "2026-12-11 21:40", local time */
    int strength;              /* % */
    double match[CAL_BANDS];   /* the answers: each band's match, dB */
    unsigned unheard;          /* bands not judged (session_unheard): match 0, left uncorrected */
    double corr[CAL_BANDS];    /* the correction at each centre, at 100% (calib_fit) */
    int nf;
    band_t f[CAL_FILTERS];     /* the fitted filters, at 100% */
    double err;                /* the fit's largest miss over 1.6 to 12.5 kHz, dB */
    int saved;                 /* it is on the card: calib.txt is this one */
} calib_t;

/* From match: corr (a band that sounds too loud is cut by as much: smoothed across neighbours,
 * boosts halved, capped at CAL_CAP), then at most CAL_FILTERS PK filters fitted to it greedily,
 * checked against their combined response (err). */
void calib_fit(calib_t *c);
/* The correction curve at f, at 100%: 0 up to 1 kHz (the reference), the centres' values joined
 * in log frequency, the last held. */
double calib_target(const calib_t *c, double f);
/* The filters at strength % appended to p. A filter at 0 dB adds none, unless keep (as
 * tuning_bands' keep). */
void calib_bands(const calib_t *c, int strength, preset_t *p, int keep);
/* The largest difference between two calibrations' corrections, dB. */
double calib_diff(const calib_t *a, const calib_t *b);

#endif
