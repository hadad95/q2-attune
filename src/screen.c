/* The screen and input (screen.h). The framebuffer and the input socket follow q2-groovebox's
 * platform_q2.c (GPL-3.0), the text q2-videos' draw.c (GPL-3.0): stb_truetype over the Q2's own
 * font, in its rootfs. */
#include "screen.h"
#include "attune.h"
#include <fcntl.h>
#include <linux/fb.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"
#pragma GCC diagnostic pop

pix canvas[VIEW_H][VIEW_W];

/* ---- The framebuffer ------------------------------------------------------------------------ */

static int fb = -1, sock = -1;
static struct fb_var_screeninfo var;
static uint32_t *mem;
static unsigned line, page0, back, mem_len;
static char sock_path[PATH_N];

int screen_open(void) {
    struct fb_fix_screeninfo fix;
    fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fb < 0 || ioctl(fb, FBIOGET_VSCREENINFO, &var) || ioctl(fb, FBIOGET_FSCREENINFO, &fix)) {
        LOG("screen: no framebuffer");
        return 0;
    }
    line = fix.line_length / 4, page0 = var.yoffset, back = page0 ? 0 : VIEW_W;
    /* the Q2's panel only: 320 x 375 portrait, 32 bpp, red at 16, two pages */
    if (var.xres != VIEW_H || var.yres != VIEW_W || var.yres_virtual < 2 * VIEW_W ||
        var.bits_per_pixel != 32 || var.red.offset != 16 || line < VIEW_H ||
        2 * VIEW_W * line * 4 > fix.smem_len) {
        LOG("screen: unexpected framebuffer %ux%u, %u bpp", var.xres, var.yres, var.bits_per_pixel);
        return 0;
    }
    mem_len = fix.smem_len;
    mem = mmap(0, mem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (mem == MAP_FAILED) return LOG("screen: can't map the framebuffer"), mem = 0, 0;
    LOG("screen: %ux%u, virtual %ux%u, showing page at %u, line %u bytes, %u bytes", var.xres,
        var.yres, var.xres_virtual, var.yres_virtual, var.yoffset, fix.line_length, fix.smem_len);

    struct sockaddr_un addr = { .sun_family = AF_UNIX };
    snprintf(sock_path, sizeof sock_path, "%s/q2-attune.input.sock", tmp_dir);
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", sock_path);
    sock = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    unlink(sock_path);
    if (sock >= 0 && bind(sock, (struct sockaddr *)&addr, sizeof addr)) close(sock), sock = -1;
    if (sock < 0) LOG("screen: can't bind %s", sock_path);
    return 1;
}

int screen_input_ok(void) { return sock >= 0; }

static int pan_failed;

void screen_show(void) {
    /* turned onto the portrait panel: view (x, y) is panel (H-1-y, x) */
    if (!mem) return;
    uint32_t *page = mem + back * line;
    for (int py = 0; py < VIEW_W; ++py) {
        uint32_t *row = page + py * line;
        /* the top byte is alpha to the Q2's display controller: 0 there shows black (Videos
         * writes 0xffRRGGBB for the same reason) */
        for (int px = 0; px < VIEW_H; ++px) row[px] = 0xff000000u | canvas[VIEW_H - 1 - px][py];
    }
    var.yoffset = back;
    if (ioctl(fb, FBIOPAN_DISPLAY, &var) && !pan_failed++) LOG("screen: the page flip to %u failed", back);
    back = back ? 0 : VIEW_W;
}

void screen_close(void) {
    if (mem && var.yoffset != page0) var.yoffset = page0, ioctl(fb, FBIOPAN_DISPLAY, &var);
    if (mem) munmap(mem, mem_len), mem = 0;
    if (fb >= 0) close(fb), fb = -1;
    if (sock >= 0) close(sock), sock = -1, unlink(sock_path);
}

/* ---- Input ---------------------------------------------------------------------------------- */

static int num(const char **s, int *h) {
    int n = 0, neg = 0;
    while (**s == ' ') ++*s;
    if (h) *h = **s == 'h', *s += *h;
    if (**s == '-') neg = 1, ++*s;
    if (**s < '0' || **s > '9') return -1;
    while (**s >= '0' && **s <= '9') n = n * 10 + *(*s)++ - '0';
    return neg ? -n : n;
}

int screen_wait(int ms, event_t *e) {
    struct pollfd p = { sock, POLLIN, 0 };
    char msg[64];
    memset(e, 0, sizeof *e);
    if (poll(&p, sock >= 0, ms) <= 0) return 0;
    ssize_t n = recv(sock, msg, sizeof msg - 1, MSG_DONTWAIT);
    if (n <= 0) return 0;
    msg[n] = 0;
    const char *r = msg + 1;
    int h = 0;
    e->kind = msg[0];
    switch (e->kind) {
    case 'k':
    case 't':
        while (*r == ' ') ++r;
        e->act = *r ? *r++ : 0;
        e->a = num(&r, 0), e->b = num(&r, 0);
        break;
    case 'w': e->a = num(&r, 0); break;
    case 'v':
        e->a = num(&r, 0), e->b = num(&r, &h);
        if (h) e->b = -1;
        break;
    default: e->kind = 0;
    }
    return e->kind != 0;
}

/* Q2 Pod's wheel: 448 sixteenths of travel a step at 50% sensitivity (q2-toolbox's input.go
 * reads it the same way), the user's percentage in /mnt/data/config.ini, [Q2POD]
 * WHEELSENSITIVITY. A pause of 140 ms, or a turn the other way, starts the count again. */
#define WHEEL_FINE 16
#define WHEEL_DEFAULT (28 * WHEEL_FINE)
static int wheel_units(void) {
    char *ini = file_get("/mnt/data/config.ini", 0), *s = ini;
    int units = WHEEL_DEFAULT, in = 0;
    for (char *l; s && *s; s += *s == '\n') {
        l = s, s += strcspn(s, "\n");
        int pct;
        if (*l == '[')
            in = !strncmp(l, "[Q2POD]", 7);
        else if (in && sscanf(l, " WHEELSENSITIVITY = %d", &pct) == 1 && pct >= 10 && pct <= 200 &&
                 pct % 10 == 0)
            units = (WHEEL_DEFAULT * 50 + pct / 2) / pct;
    }
    free(ini);
    return units;
}

int wheel_steps(int travel) {
    static int units, carry;
    static long long last;
    long long now = mono_ms();
    if (!units) units = wheel_units();
    if (now - last > 140 || (carry && (travel ^ carry) < 0)) carry = 0;
    last = now;
    if (travel > 200) travel = 200;
    if (travel < -200) travel = -200;
    carry += travel * WHEEL_FINE;
    int ticks = carry / units;
    carry %= units;
    return -ticks; /* travel rises anticlockwise */
}

/* ---- Drawing -------------------------------------------------------------------------------- */

void fill(int x, int y, int w, int h, pix rgb) {
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (x + w > VIEW_W) w = VIEW_W - x;
    if (y + h > VIEW_H) h = VIEW_H - y;
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) canvas[y + j][x + i] = rgb;
}

void blend_px(int x, int y, pix rgb, int a) {
    if (x < 0 || y < 0 || x >= VIEW_W || y >= VIEW_H || a <= 0) return;
    if (a > 255) a = 255;
    pix d = canvas[y][x], o = 0;
    for (int sh = 0; sh < 24; sh += 8) {
        int dc = (int)(d >> sh & 255), sc = (int)(rgb >> sh & 255);
        o |= (pix)(dc + (sc - dc) * a / 255) << sh;
    }
    canvas[y][x] = o;
}

#define GLASS 80 /* the radius of the glass's corners */
int inset(int y) {
    int d = y < VIEW_H - 1 - y ? y : VIEW_H - 1 - y;
    if (d < 0) d = 0;
    if (d >= GLASS) return 0;
    return (int)ceilf(GLASS - sqrtf((float)(GLASS * GLASS - (GLASS - d) * (GLASS - d))));
}

/* ---- Text ----------------------------------------------------------------------------------- */

#define FONT "/release/assets/default/raw/fonts/default.ttf"
#define GLYPHS 512

typedef struct {
    unsigned key; /* the code point and the size; 0 an empty slot */
    short w, h, x0, top;
    float advance;
    unsigned char *bits;
} glyph_t;

static stbtt_fontinfo font;
static int font_ok, font_up;
static glyph_t cache[GLYPHS];
static int cached;

int font_open(void) {
    const char *path = getenv("ATTUNE_FONT");
    struct stat st;
    int fd = open(path && *path ? path : FONT, O_RDONLY | O_CLOEXEC), down, gap;
    if (fd < 0) return LOG("screen: no font at %s", path && *path ? path : FONT), 0;
    void *data =
        fstat(fd, &st) ? MAP_FAILED : mmap(0, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (data == MAP_FAILED) return 0;
    if (!stbtt_InitFont(&font, data, stbtt_GetFontOffsetForIndex(data, 0)))
        return munmap(data, (size_t)st.st_size), 0;
    stbtt_GetFontVMetrics(&font, &font_up, &down, &gap);
    return font_ok = 1;
}

static unsigned utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p, n = c >= 0xf0 && c < 0xf8 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xc2 && c < 0xe0 ? 1 : 0;
    if (!c) return 0;
    if (n) {
        unsigned v = c & (0x3fu >> n), k = 1;
        for (; k <= n && (p[k] & 0xc0) == 0x80; ++k) v = v << 6 | (p[k] & 0x3f);
        if (k > n) return *s += n + 1, v;
    }
    return *s += 1, c;
}

static const glyph_t *glyph(unsigned cp, int px) {
    static const glyph_t none;
    if (!font_ok || px < 4 || px > 255) return &none;
    unsigned key = cp | (unsigned)px << 21 | 1u << 31, at = key * 2654435761u % GLYPHS;
    for (; cache[at].key; at = (at + 1) % GLYPHS)
        if (cache[at].key == key) return &cache[at];
    if (cached >= GLYPHS * 3 / 4) { /* full: emptied whole (a screen of text is far less) */
        for (int i = 0; i < GLYPHS; ++i) free(cache[i].bits);
        memset(cache, 0, sizeof cache), cached = 0;
        at = key * 2654435761u % GLYPHS;
    }
    glyph_t *g = &cache[at];
    float sc = stbtt_ScaleForPixelHeight(&font, (float)px);
    int index = stbtt_FindGlyphIndex(&font, (int)cp), adv, lsb, x0, y0_, x1, y1;
    stbtt_GetGlyphHMetrics(&font, index, &adv, &lsb);
    stbtt_GetGlyphBitmapBox(&font, index, sc, sc, &x0, &y0_, &x1, &y1);
    g->key = key, g->advance = (float)adv * sc;
    g->x0 = (short)x0, g->top = (short)y0_, g->w = (short)(x1 - x0), g->h = (short)(y1 - y0_);
    if (g->w > 0 && g->h > 0 && (g->bits = malloc((size_t)(g->w * g->h))))
        stbtt_MakeGlyphBitmap(&font, g->bits, g->w, g->h, g->w, sc, sc, index);
    else
        g->w = g->h = 0;
    ++cached;
    return g;
}

int text_w(const char *s, int px) {
    float w = 0;
    for (unsigned cp; (cp = utf8_next(&s));) w += glyph(cp, px)->advance;
    return (int)(w + 0.5f);
}

void text_at(int x, int y, const char *s, int px, pix rgb) {
    if (!font_ok) return;
    float pen = (float)x, sc = stbtt_ScaleForPixelHeight(&font, (float)px);
    int base = y + (int)((float)font_up * sc + 0.5f);
    for (unsigned cp; (cp = utf8_next(&s));) {
        const glyph_t *g = glyph(cp, px);
        int gx = (int)floorf(pen + 0.5f) + g->x0, gy = base + g->top;
        for (int k = 0; k < g->h; ++k)
            for (int i = 0; i < g->w; ++i) blend_px(gx + i, gy + k, rgb, g->bits[k * g->w + i]);
        pen += g->advance;
    }
}

#define DOTS "\xe2\x80\xa6"
const char *text_fit(const char *s, int px, int w, char *out, int n) {
    if (text_w(s, px) <= w && (int)strlen(s) < n) return strcpy(out, s);
    int used = text_w(DOTS, px);
    const char *p = s, *end = s;
    float pen = (float)used;
    for (unsigned cp; (cp = utf8_next(&p));) {
        pen += glyph(cp, px)->advance;
        if (pen > (float)w || (int)(p - s) + (int)sizeof DOTS > n) break;
        if (cp != ' ') end = p;
    }
    snprintf(out, (size_t)n, "%.*s%s", (int)(end - s), s, DOTS);
    return out;
}
