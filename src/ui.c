/* What Tuning and Calibrate draw alike (screen.h): the header, the curve, list rows and the
 * footer, over the screen's 375 x 320 view and within the glass's rounded corners. */
#include "screen.h"
#include "attune.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CURVE_DB 12.0 /* the curve's top and bottom */

void centred(int y, const char *s, int px, pix rgb, int w) {
    char fit[300];
    text_fit(s, px, w, fit, sizeof fit);
    text_at((VIEW_W - text_w(fit, px)) / 2, y, fit, px, rgb);
}

void header(const char *title, const char *sub, int bright) {
    centred(4, title, 18, TEXT, 200);
    if (sub && *sub) centred(26, sub, 15, bright ? TEXT : HINT, 270);
}

void footer(const char *hint) { centred(HINT_Y, hint, 15, HINT, 290); }

void popup(const char *msg) {
    /* msg's words wrapped to the box (a \n breaks a line too), three lines at most */
    enum { PX = 17, LINE = PX + 7, W = 290, PAD = 16 };
    char lines[3][160];
    int n = 0;
    for (const char *s = msg; *s && n < 3;) {
        size_t len = 0, fit = 0;
        char try[160];
        while (s[len] && s[len] != '\n') {
            size_t end = len;
            while (s[end] == ' ') ++end;
            while (s[end] && s[end] != ' ' && s[end] != '\n') ++end;
            if (end >= sizeof try) break;
            memcpy(try, s, end), try[end] = 0;
            if (fit && text_w(try, PX) > W - 2 * PAD) break;
            fit = len = end;
        }
        if (!fit) fit = len = strcspn(s, "\n") < sizeof try - 1 ? strcspn(s, "\n") : sizeof try - 1;
        snprintf(lines[n++], sizeof lines[0], "%.*s", (int)fit, s);
        s += len;
        while (*s == ' ' || *s == '\n') ++s;
    }
    int h = n * LINE + 2 * PAD - 7, x = (VIEW_W - W) / 2, y = (VIEW_H - h) / 2 - 10;
    fill(x - 2, y - 2, W + 4, h + 4, ACCENT);
    fill(x, y, W, h, BOX);
    for (int i = 0; i < n; ++i) centred(y + PAD + i * LINE - 2, lines[i], PX, TEXT, W - 2 * PAD + 10);
}

void volume_box(int level) {
    char n[8];
    int w = 250, h = 74, x = (VIEW_W - w) / 2, y = 112, bw = w - 40;
    level = level < 0 ? 0 : level > 100 ? 100 : level;
    fill(x - 1, y - 1, w + 2, h + 2, AXIS);
    fill(x, y, w, h, BOX);
    snprintf(n, sizeof n, "%d", level);
    text_at(x + 20, y + 12, "Volume", 17, TEXT);
    text_at(x + w - 20 - text_w(n, 20), y + 10, n, 20, TEXT);
    fill(x + 20, y + 48, bw, 8, SEL);
    fill(x + 20, y + 48, bw * level / 100, 8, ACCENT);
}

static int db_y(double db) {
    if (db > CURVE_DB) db = CURVE_DB;
    if (db < -CURVE_DB) db = -CURVE_DB;
    return CURVE_Y + (int)lround((CURVE_DB - db) / (2 * CURVE_DB) * (CURVE_H - 1));
}

#define CX0 34
#define CX1 (VIEW_W - 34)
static int f_x(double f) { return CX0 + (int)lround(log10(f / 20) / 3 * (CX1 - CX0 - 1)); }

void curve(const preset_t *p, int grey, const double *f, const double *db, int n) {
    static const double F[] = { 100, 1000, 10000 };
    static const char *const L[] = { "100", "1k", "10k" };
    const int w = CX1 - CX0;
    for (int d = -12; d <= 12; d += 6) fill(CX0, db_y(d), w, 1, d ? GRID : AXIS);
    for (int i = 0; i < 3; ++i) {
        int x = f_x(F[i]);
        fill(x, CURVE_Y, 1, CURVE_H, GRID);
        text_at(x + 3, CURVE_Y + CURVE_H - 14, L[i], 12, DIM);
    }
    pix line = grey ? DIM : ACCENT;
    int zero = db_y(0), prev = -1;
    double fx[CX1 - CX0], rx[CX1 - CX0];
    for (int x = CX0; x < CX1; ++x) fx[x - CX0] = 20 * pow(1000, (double)(x - CX0) / (w - 1));
    preset_response(p, 48000, fx, rx, w);
    for (int x = CX0; x < CX1; ++x) {
        int y = db_y(rx[x - CX0]);
        if (!grey) /* a faint fill from the line to 0 dB */
            for (int k = y < zero ? y : zero; k <= (y < zero ? zero : y); ++k) blend_px(x, k, ACCENT, 48);
        int a = prev < 0 ? y : prev, lo = a < y ? a : y, hi = a < y ? y : a;
        fill(x, lo, 1, hi - lo + 1, line);
        fill(x, y + 1, 1, 1, line); /* two pixels thick */
        prev = y;
    }
    for (int i = 0; i < n; ++i) fill(f_x(f[i]) - 2, db_y(db[i]) - 2, 5, 5, TEXT);
}

void db_text(double v, char *out, size_t n) {
    if (!v)
        snprintf(out, n, "0 dB");
    else
        snprintf(out, n, "%s%.1f dB", v > 0 ? "+" : "\xe2\x88\x92", fabs(v));
}

void list_row(int y, int sel, int taken, const char *name, const char *val, const bar_t *b) {
    /* one margin for every row, the corners' at the last row's foot */
    int mid = y + ROW_H / 2, left = 10 + inset(ROW_Y + VISIBLE * ROW_H - 4), right = VIEW_W - left;
    char fit[128];
    pix fg = taken ? ON_ACCENT : TEXT;
    if (sel) fill(left - 6, y + 1, right - left + 12, ROW_H - 2, taken ? ACCENT : SEL);
    if (b) {
        int bx = 180, bw = right - 72 - bx; /* the bar, then the value */
        int zx = bx + (int)lround((b->zero - b->lo) / (b->hi - b->lo) * bw);
        int vx = bx + (int)lround((b->v - b->lo) / (b->hi - b->lo) * bw);
        fill(bx, mid, bw, 1, taken ? ON_ACCENT : AXIS);
        fill(zx, mid - 4, 1, 9, taken ? ON_ACCENT : DIM);
        fill(vx < zx ? vx : zx, mid - 2, abs(vx - zx) + 1, 4, taken ? ON_ACCENT : ACCENT);
        fill(vx - 1, mid - 6, 3, 13, fg);
        text_at(left, y + 6, text_fit(name, 15, bx - 10 - left, fit, sizeof fit), 15, fg);
    } else
        text_at(left, y + 6, text_fit(name, 15, right - left - 90, fit, sizeof fit), 15, fg);
    if (val) text_at(right - text_w(val, 15), y + 6, val, 15, taken ? ON_ACCENT : HINT);
}
