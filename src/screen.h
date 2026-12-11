/* The full-screen run's screen and input: Q2 Pod's framebuffer and the datagrams on
 * tmp_dir/q2-attune.input.sock (q2-pod docs/internals.md, Card games), and what Tuning draws with. */
#ifndef SCREEN_H
#define SCREEN_H
#include <stdint.h>

/* The view: the panel turned, 375 x 320, as Q2 Pod's touches count it. */
#define VIEW_W 375
#define VIEW_H 320
typedef uint32_t pix; /* 0xRRGGBB */
extern pix canvas[VIEW_H][VIEW_W];

/* 1 when the framebuffer and the input socket are open. */
int screen_open(void);
void screen_show(void); /* the canvas, onto the panel */
void screen_close(void);

/* A datagram: k d|u CODE, w N, t d|m|u X Y, or v LEVEL [GAIN]. */
enum { KEY_RETURN = 170, KEY_PLAY = 171, KEY_CENTRE = 218, KEY_PREV = 222, KEY_NEXT = 223 };
typedef struct {
    char kind;   /* 'k', 'w', 't', 'v'; 0 none */
    char act;    /* 'd', 'u', 'm' */
    int a, b, c; /* k: the code; w: the travel; t: x, y; v: the level, then the gain (-1 none,
                  * as on the jack or for hNN, which the DAC applies) */
} event_t;
/* Waits up to ms for one; 1 with it in e, 0 none (or a signal). */
int screen_wait(int ms, event_t *e);
/* A wheel's travel as steps of the Q2's own wheel at the user's sensitivity: + is clockwise. */
int wheel_steps(int travel);
/* The input socket's path, for the volume's answers (bound by screen_open). */
int screen_input_ok(void);

/* ---- Drawing on the canvas: flat colours, text with the Q2's own font ---------------------- */

void fill(int x, int y, int w, int h, pix rgb);
void blend_px(int x, int y, pix rgb, int alpha); /* alpha 0-255 */
/* The glass's rounded corners: how far in row y's content starts (q2-pod docs/ipod.md). */
int inset(int y);

int font_open(void); /* 1 when the font could be read */
int text_w(const char *s, int px);
void text_at(int x, int y, const char *s, int px, pix rgb); /* y: the top of the line */
/* s cut to w pixels with an ellipsis, into out */
const char *text_fit(const char *s, int px, int w, char *out, int n);

/* ---- ui.c: what Tuning and Calibrate draw alike ------------------------------------------- */

#include "dsp.h"
/* The colours, from the theme's pop-ups (Q2_POPUP) when Q2 Pod gives them, else these: black,
 * white text, light greys (small grey text must stay readable on the Q2's screen), a blue accent. theme_init sets them; the rest are mixes of the background and text. */
typedef struct { pix bg, text, dim, hint, grid, axis, sel, box, accent, on_accent; } theme_t;
extern theme_t theme;
void theme_init(void); /* from Q2_POPUP; logs what it took */
void theme_set(pix bg, pix text, pix pick, pix pick_text); /* the rest mixed from these, readable */
double theme_contrast(pix a, pix b); /* WCAG's contrast ratio, 1 to 21 */
#define BG (theme.bg)
#define TEXT (theme.text)
#define DIM (theme.dim)
#define HINT (theme.hint) /* the footer: brighter than DIM, small as it is */
#define GRID (theme.grid)
#define AXIS (theme.axis)
#define SEL (theme.sel)
#define BOX (theme.box) /* a box over the screen, such as the volume's */
#define ACCENT (theme.accent)
#define ON_ACCENT (theme.on_accent) /* text and marks over ACCENT */

#define ROW_Y 124 /* the list: VISIBLE rows of ROW_H from here, then the hint line, which the
                   * glass's corners leave room for only in the middle */
#define ROW_H 28
#define VISIBLE 6
#define HINT_Y (ROW_Y + VISIBLE * ROW_H + 4)
#define CURVE_Y 46
#define CURVE_H 72

void centred(int y, const char *s, int px, pix rgb, int w);
/* The title, and under it sub (TEXT when bright, else DIM). */
void header(const char *title, const char *sub, int bright);
void footer(const char *hint);
/* A message in a box over the middle, framed in the accent, wrapped to three lines (\n breaks one). */
void popup(const char *msg);
/* The volume, 0-100, in a box over the middle, while it changes. */
void volume_box(int level);
/* p's response from 20 Hz to 20 kHz, +-12 dB, in the accent colour or grey; dots (n of them,
 * may be 0) marked at f[i], db[i]. */
void curve(const preset_t *p, int grey, const double *f, const double *db, int n);
/* "+1.5 dB", "-2.0 dB" (a real minus), "0 dB" */
void db_text(double v, char *out, size_t n);
/* A list row at y: its name, and on the right val; with a bar from lo to hi, its zero at zero
 * and its knob at v, when bar. sel: highlighted; taken: being adjusted. */
typedef struct {
    double lo, hi, zero, v;
} bar_t;
void list_row(int y, int sel, int taken, const char *name, const char *val, const bar_t *bar);

#endif
