/* Calibrate's signals, session and fit (calib.h). */
#include "calib.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979323846

const double CAL_FC[CAL_BANDS] = { 2000.0, 2519.84, 3174.80, 4000.0, 5039.68,
                                   6349.60, 8000.0, 10079.37, 12699.21, 16000.0 };
const char *const CAL_NAME[CAL_BANDS] = { "2 kHz", "2.5 kHz", "3.15 kHz", "4 kHz", "5 kHz",
                                          "6.3 kHz", "8 kHz", "10 kHz", "12.5 kHz", "16 kHz" };

static unsigned rng(unsigned *s) { /* xorshift32 */
    unsigned x = *s ? *s : 0x9e3779b9u;
    x ^= x << 13, x ^= x >> 17, x ^= x << 5;
    return *s = x;
}

/* ---- The signals --------------------------------------------------------------------------- */

float *tone_burst(double fc) {
    float *b = malloc(sizeof(float) * BURST);
    if (!b) return 0;
    /* the narrow band of noise: white noise of a fixed seed through a band-pass at fc (RBJ, 0 dB
     * at its peak), run in a while first so it starts settled */
    double w = 2 * PI * fc / TONE_RATE, al = sin(w) / (2 * TONE_NOISE_Q), a0 = 1 + al;
    double b0 = al / a0, b2 = -al / a0, a1 = -2 * cos(w) / a0, a2 = (1 - al) / a0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0, ph = 0, sn = 0, ss = 0;
    unsigned seed = (unsigned)fc * 2654435761u | 1;
    static double noise[BURST];
    for (int i = -TONE_RATE / 10; i < BURST; ++i) {
        double x = (rng(&seed) >> 8) / 8388608.0 - 1, y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1, x1 = x, y2 = y1, y1 = y;
        if (i >= 0) noise[i] = y, sn += y * y;
    }
    double sd = sqrt(sn / BURST + 1e-30), nk = TONE_NOISE / sd * M_SQRT1_2; /* against the sine's RMS */
    for (int i = 0; i < BURST; ++i) {
        double f = fc * (1 + TONE_WOBBLE * sin(2 * PI * TONE_WOBBLE_HZ * i / TONE_RATE));
        ph = fmod(ph + 2 * PI * f / TONE_RATE, 2 * PI);
        /* the noise's rare spikes rounded off past 2.5 times its RMS, so the peak stays low */
        b[i] = (float)(sin(ph) + nk * 2.5 * sd * tanh(noise[i] / (2.5 * sd)));
        if (i >= RAMP && i < BURST - RAMP) ss += (double)b[i] * b[i];
    }
    double g = 1 / sqrt(ss / (BURST - 2 * RAMP)); /* unit RMS between the ramps */
    for (int i = 0; i < BURST; ++i) {
        int e = i < RAMP ? i : BURST - 1 - i < RAMP ? BURST - 1 - i : RAMP;
        b[i] = (float)(b[i] * g * (e < RAMP ? 0.5 - 0.5 * cos(PI * e / RAMP) : 1));
    }
    return b;
}

void tones_fill(tones_t *t, float *lr, int frames) {
    const float ref = (float)pow(10, REF_DBFS / 20);
    if (t->quiet) {
        t->seen = t->req, t->playing = T_NONE;
        memset(lr, 0, sizeof(float) * 2 * (size_t)frames);
        return;
    }
    if (t->req != t->seen) { /* an ask: from the start */
        t->seen = t->req, t->playing = t->kind, t->at = 0, t->cur = t->band;
        t->vs = t->kind == T_PAIR ? t->against : 0;
        t->g = ref * powf(10, t->level / 20);
    }
    for (int i = 0; i < frames; ++i) {
        int at = t->at, test = at - (BURST + GAP);
        float s = 0;
        if (t->playing == T_NONE)
            s = 0;
        else if (at < BURST) {
            const float *r = t->vs > 0 && t->vs <= CAL_BANDS ? t->test[t->vs - 1] : t->ref;
            s = r ? r[at] * ref : 0;
        }
        else if (t->playing == T_PAIR && test >= 0 && test < BURST && t->cur >= 0 && t->cur < CAL_BANDS &&
                 t->test[t->cur])
            s = t->test[t->cur][test] * t->g;
        s = s > PEAK_MAX ? PEAK_MAX : s < -PEAK_MAX ? -PEAK_MAX : s;
        lr[2 * i] = lr[2 * i + 1] = s;
        if (t->playing != T_NONE && ++t->at >= (t->playing == T_REF ? BURST : PAIR_LEN))
            t->playing = T_NONE, t->at = 0;
    }
}

int tones_phase(int kind, long long ms, int *next) {
    static const int END[] = { 0, BURST, BURST + GAP, PAIR_LEN }; /* each phase's, in frames */
    int last = kind == T_PAIR ? P_TEST : kind == T_REF ? P_REF : -1;
    for (int p = P_BEFORE; p <= last; ++p) {
        int end = END[p] * 1000ll / TONE_RATE;
        if (ms < end) return *next = (int)(end - ms), p;
    }
    return *next = -1, P_OVER;
}

/* ---- The session --------------------------------------------------------------------------- */

const cmp_t CAL_CMP[CAL_CMPS] = {
    { 0, -1, 1 }, /* 2 kHz against 1 kHz: an octave */
    { 1, 0, 1 },  { 2, 1, 1 }, { 3, 2, 1 }, { 4, 3, 1 }, { 5, 4, 1 },
    { 6, 5, 1 },  { 7, 6, 1 }, { 8, 7, 1 }, { 9, 8, 1 }, /* neighbours */
    { 3, -1, 0.5 }, { 6, -1, 0.5 }, { 9, -1, 0.5 }, /* 4, 8 and 16 kHz against 1 kHz */
};

static void next_cmp(session_t *s) {
    int left[CAL_CMPS], n = 0, other = 0;
    for (int i = 0; i < CAL_CMPS; ++i)
        if (!s->c[i].done) left[n++] = i, other += i != s->cur;
    if (!n) return;
    int pick;
    do pick = left[rng(&s->seed) % (unsigned)n];
    while (other && pick == s->cur); /* never the same twice running, while there is another */
    s->cur = pick;
}

#define NONE 2 /* stair_t.last: nothing asked of this edge yet */

void session_init(session_t *s, unsigned seed) {
    memset(s, 0, sizeof *s);
    s->seed = seed ? seed : 1;
    for (int i = 0; i < CAL_CMPS; ++i) {
        stair_t *b = &s->c[i];
        b->side = rng(&s->seed) % 2 ? 1 : -1; /* which edge first, and a dB either way: no pattern to learn */
        b->level = b->side * CAL_START + (int)(rng(&s->seed) % 3) - 1;
        b->last = NONE, b->same = NAN;
    }
    s->cur = -1;
    next_cmp(s);
}

static double in_range(double l) { return fmax(CAL_MIN, fmin(CAL_MAX, l)); }

static void settle(stair_t *b, double match) { b->match = match, b->done = 1; }

/* the edge being sought lies at e, or wasn't found (missed): the other one next, or the match */
static void edge_found(stair_t *b, double e, int missed) {
    if (b->stage) {
        /* with one edge alone, the range's end stands for the other */
        settle(b, b->missed && missed ? NAN : (b->first + e) / 2);
        return;
    }
    b->first = e, b->missed = missed, b->stage = 1, b->side = -b->side, b->last = NONE;
    /* from clearly past it again; further out when even the range's end wasn't clear */
    b->level = in_range(missed ? b->side * CAL_LOST : b->same + b->side * CAL_START);
}

/* a: +1 the test was louder, -1 quieter, 0 the same */
static void stair_answer(stair_t *b, int a) {
    ++b->trials, b->quiets += a < 0;
    if (b->quiets == b->trials && b->level >= CAL_LOST) { /* never anything but quieter */
        b->lost = 1, settle(b, b->level);
        return;
    }
    if (b->stage == 2) { /* halfway between a louder level and a quieter one, CAL_STEP apart */
        settle(b, b->level - a * CAL_STEP / 4);
        return;
    }
    int past = a == b->side, turned = b->last != NONE && past != (b->last == b->side);
    double at = b->level, mid = (at + b->prev) / 2;
    if (!a && !b->stage && !((b->same - at) * b->side <= 0)) b->same = at; /* NAN at first */
    if (turned) {
        if (!b->stage && (past ? b->last : a) == -b->side) /* louder to quieter in one move */
            b->stage = 2, b->level = mid;
        else
            edge_found(b, mid, 0);
        return;
    }
    b->last = a, b->prev = at;
    b->level = in_range(at + (past ? -b->side : b->side) * CAL_STEP); /* in while clear, out till it is */
    if (b->level == at) { /* the range's end */
        if (past || a) settle(b, at); /* louder, or quieter, all the way */
        else edge_found(b, at, 1);
    } else if (b->stage && past && (b->level - b->same) * b->side <= 0)
        edge_found(b, (at + b->same) / 2, 0); /* the next level in is known: past neither edge */
}

int session_answer(session_t *s, int ans) {
    if (s->cur < 0 || s->c[s->cur].done) return 1;
    stair_answer(&s->c[s->cur], ans == ANS_LOUDER ? 1 : ans == ANS_QUIETER ? -1 : 0);
    ++s->answers;
    for (int i = 0; i < CAL_CMPS; ++i)
        if (!s->c[i].done) return next_cmp(s), 0;
    return 1;
}

double session_diff(const session_t *s, int c) { return s->c[c].match; }

double session_progress(const session_t *s) {
    double p = 0;
    for (int i = 0; i < CAL_CMPS; ++i) {
        const stair_t *b = &s->c[i];
        p += b->done ? 1 : fmin(0.9, b->trials / 5.0); /* about 5 answers each */
    }
    return p / CAL_CMPS;
}

unsigned session_unheard(const session_t *s) {
    unsigned lost = 0, judged = 0;
    for (int c = 0; c < CAL_CMPS; ++c) {
        if (s->c[c].lost) lost |= 1u << CAL_CMP[c].test;
        if (!isnan(s->c[c].match)) judged |= 1u << CAL_CMP[c].test;
    }
    return lost | (~judged & ((1u << CAL_BANDS) - 1));
}

void session_solve(const double *d, unsigned unheard, double m[CAL_BANDS]) {
    /* each comparison says m[test] - m[against] = d (m of 1 kHz is 0): the normal equations
     * A'WA m = A'W d, solved by Gaussian elimination with partial pivoting */
    double a[CAL_BANDS][CAL_BANDS + 1] = { { 0 } };
    for (int c = 0; c < CAL_CMPS; ++c) {
        int t = CAL_CMP[c].test, v = CAL_CMP[c].against;
        double w = CAL_CMP[c].weight;
        if (isnan(d[c]) || unheard >> t & 1 || (v >= 0 && unheard >> v & 1)) continue;
        a[t][t] += w, a[t][CAL_BANDS] += w * d[c];
        if (v >= 0) a[v][v] += w, a[t][v] -= w, a[v][t] -= w, a[v][CAL_BANDS] -= w * d[c];
    }
    for (int k = 0; k < CAL_BANDS && unheard; ++k) {
        if (unheard >> k & 1) a[k][k] = 1, a[k][CAL_BANDS] = 0; /* left at 0, tied to nothing */
        /* a band cut off from 1 kHz by an unheard one (a link of the chain gone, no anchor its
         * side) is held near 0 rather than left free */
        else a[k][k] += 1e-6;
    }
    for (int k = 0; k < CAL_BANDS; ++k) {
        int piv = k;
        for (int i = k + 1; i < CAL_BANDS; ++i)
            if (fabs(a[i][k]) > fabs(a[piv][k])) piv = i;
        for (int j = 0; j <= CAL_BANDS; ++j) {
            double x = a[k][j];
            a[k][j] = a[piv][j], a[piv][j] = x;
        }
        for (int i = k + 1; i < CAL_BANDS; ++i) {
            double f = a[i][k] / a[k][k];
            for (int j = k; j <= CAL_BANDS; ++j) a[i][j] -= f * a[k][j];
        }
    }
    for (int k = CAL_BANDS - 1; k >= 0; --k) {
        double x = a[k][CAL_BANDS];
        for (int j = k + 1; j < CAL_BANDS; ++j) x -= a[k][j] * m[j];
        m[k] = x / a[k][k];
    }
}

/* ---- The fit ------------------------------------------------------------------------------- */

double calib_target(const calib_t *c, double f) {
    double x = log2(f / CAL_REF_HZ) * 3; /* third octaves above 1 kHz: the centres at 3 to 12 */
    if (x <= 0) return 0;
    if (x < 3) return c->corr[0] * x / 3;
    if (x >= 3 + CAL_BANDS - 1) return c->corr[CAL_BANDS - 1];
    int i = (int)x - 3;
    double t = x - 3 - i;
    return c->corr[i] + (c->corr[i + 1] - c->corr[i]) * t;
}

/* the fit's grid: twelfth octaves from 1 kHz to 16 kHz, the last band (nothing is known past it),
 * at 48 kHz (Q2 Pod's EQ runs at the song's rate; 44.1 and 48 kHz differ by under 0.1 dB up to
 * there for these filters); misses under the answers' own step are left */
#define GRID 49
#define FIT_RATE 48000.0
#define FIT_TOL 0.5
static double grid_f(int k) { return CAL_REF_HZ * pow(2, k / 12.0); }
static double GRID_F[GRID];

static void response(const calib_t *c, double *resp) {
    preset_t p = { 0 };
    calib_bands(c, 100, &p, 0);
    preset_response(&p, FIT_RATE, GRID_F, resp, GRID);
}

static double r1(double v, double step) { return round(v / step) * step + 0.0; }

void calib_fit(calib_t *c) {
    static const double Q[] = { 0.7, 1.0, 1.4, 2.0, 2.8, 4.0 };
    double tgt[GRID], resp[GRID];
    /* the correction: smoothed (1 2 1 across neighbours), boosts halved, capped */
    for (int i = 0; i < CAL_BANDS; ++i) {
        /* an unheard band stays at 0, and its 0 doesn't pull on its neighbours */
        if (c->unheard >> i & 1) { c->corr[i] = 0; continue; }
        double m = c->match[i], s;
        double lo = i && !(c->unheard >> (i - 1) & 1) ? c->match[i - 1] : m;
        double hi = i < CAL_BANDS - 1 && !(c->unheard >> (i + 1) & 1) ? c->match[i + 1] : m;
        if (i == 0) s = (2 * m + hi) / 3;
        else if (i == CAL_BANDS - 1) s = (2 * m + lo) / 3;
        else s = (lo + 2 * m + hi) / 4;
        if (s > 0) s /= 2;
        c->corr[i] = r1(fmax(-CAL_CAP, fmin(CAL_CAP, s)), 0.1);
    }
    for (int k = 0; k < GRID; ++k) GRID_F[k] = grid_f(k);
    for (int k = 0; k < GRID; ++k) tgt[k] = calib_target(c, grid_f(k)), resp[k] = 0;
    c->nf = 0;
    while (c->nf < CAL_FILTERS) {
        int at = 0;
        for (int k = 1; k < GRID; ++k)
            if (fabs(tgt[k] - resp[k]) > fabs(tgt[at] - resp[at])) at = k;
        double miss = tgt[at] - resp[at];
        if (fabs(miss) < FIT_TOL) break;
        band_t best = { F_PK, grid_f(at), miss, 1 };
        double best_e = INFINITY;
        for (unsigned q = 0; q < sizeof Q / sizeof *Q; ++q) {
            preset_t one = { 1, { { F_PK, grid_f(at), miss, Q[q] } } };
            double e = 0, bdb[GRID];
            preset_response(&one, FIT_RATE, GRID_F, bdb, GRID);
            for (int k = 0; k < GRID; ++k) {
                double d = tgt[k] - resp[k] - bdb[k];
                e += d * d;
            }
            if (e < best_e) best_e = e, best = one.b[0];
        }
        c->f[c->nf++] = best;
        /* the gains settled together: each moved by the miss at its centre */
        for (int pass = 0; pass < 6; ++pass) {
            response(c, resp);
            for (int j = 0; j < c->nf; ++j) {
                double fj = c->f[j].fc, mj = calib_target(c, fj);
                preset_t p = { 0 };
                calib_bands(c, 100, &p, 0);
                mj -= preset_db(&p, fj, FIT_RATE);
                c->f[j].gain = fmax(-2 * CAL_CAP, fmin(2 * CAL_CAP, c->f[j].gain + 0.8 * mj));
            }
        }
        response(c, resp);
    }
    /* as the preset text gives them, so the preview and Apply run the same filters */
    int n = 0;
    for (int j = 0; j < c->nf; ++j) {
        band_t b = { F_PK, round(c->f[j].fc), r1(c->f[j].gain, 0.1), r1(c->f[j].q, 0.01) };
        if (fabs(b.gain) >= 0.1) c->f[n++] = b;
    }
    c->nf = n;
    response(c, resp);
    c->err = 0;
    for (int k = 0; k < GRID; ++k)
        if (grid_f(k) >= 1600 && grid_f(k) <= 16000) c->err = fmax(c->err, fabs(tgt[k] - resp[k]));
}

void calib_bands(const calib_t *c, int strength, preset_t *p, int keep) {
    if (!c->have && !c->nf) return;
    for (int j = 0; j < c->nf && p->n < BANDS_MAX; ++j) {
        band_t b = c->f[j];
        b.gain = r1(b.gain * strength / 100, 0.01);
        if (b.gain || keep) p->b[p->n++] = b;
    }
}

double calib_diff(const calib_t *a, const calib_t *b) {
    double d = 0;
    for (int i = 0; i < CAL_BANDS; ++i) d = fmax(d, fabs(a->corr[i] - b->corr[i]));
    return d;
}
