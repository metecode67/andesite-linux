/* andesite-splash: the picture between the boot loader and the greeter.
 *
 * Draws on the kernel's display interface (KMS, dumb buffers) with nothing but
 * libc, so that it can run from the initramfs. Other programs talk to it through
 * a socket: see usage(). SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/kd.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_GIF
#define STB_IMAGE_STATIC
#include "stb_image.h"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"
#pragma GCC diagnostic pop

#ifndef SOCKET_DIR
#define SOCKET_DIR "/run/andesite"
#endif
#define SOCKET_NAME "splash"
#define SOCKET SOCKET_DIR "/" SOCKET_NAME
#ifndef DEV_DIR
#define DEV_DIR "/dev"
#endif
#define EMBER 0xf0883e
#define TEXT 0xd5dbe5
#define MUTED 0x8893a6
#define SURFACE 0x1c2027
#define LINE 0x2c333f
#define BG 0x14171c

#define EMBED(name, file)                                                                                    \
	__asm__(".section .rodata\n.balign 16\n.globl " #name "\n" #name ":\n.incbin \"" ASSETS "/" file     \
		"\"\n.globl " #name "_end\n" #name "_end:\n.byte 0\n.previous\n");                           \
	extern const unsigned char name[], name##_end[]
EMBED(img_background, "background.jpg");
EMBED(img_logo, "logo.png");
EMBED(font_data, "font.ttf");

typedef struct { int x0, y0, x1, y1; } Rect;

typedef struct {
	uint32_t crtc, connector, fb, handle, w, h, pitch;
	uint64_t size;
	uint8_t *map;     /* what the screen shows */
	uint32_t *base;   /* background and logo, w * h */
	uint32_t *stage;  /* the part of the screen being redrawn */
	size_t stage_cap;
	Rect last;        /* where the last dynamic picture was drawn */
	struct drm_mode_modeinfo mode;
} Output;

static Output outs[8];
static int nouts, card = -1;
static int dev_dir = -1, run_dir = -1;
static char card_path[64];
static int tty = -1;
static struct termios tty_saved;
static bool tty_raw, hidden, retained, text_only;
static char message[256], prompt[200], secret[512];
static size_t secret_len;
static int progress = -1, asker = -1; /* asker: the client that waits for a passphrase */
static bool wrong_answer;
static stbtt_fontinfo font;

enum {
	KEY_NONE,
	KEY_ESC, /* an ESC at the end of a read; it may start a sequence */
	KEY_CSI_START, /* ESC [ */
	KEY_CSI, /* ESC [ ... */
	KEY_LINUX_FN, /* Linux console F1-F5: ESC [[ A through E */
	KEY_SS3, /* ESC O ... */
};
static int key_state;
static double key_esc_at;
#define KEY_ESC_DELAY 0.03 /* max gap between bytes of a terminal sequence */

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;
	do
		r = ioctl(fd, req, arg);
	while (r < 0 && (errno == EINTR || errno == EAGAIN));
	return r;
}

/* --- drawing ---------------------------------------------------------------- */

static inline uint32_t rgb(const uint8_t *p)
{
	return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}

/* mix(c, c, 0) twice, which is what the scaling loop does to a pixel that
 * needs no interpolation. */
static inline uint32_t flatten(unsigned c)
{
	if (c > 128)
		c = c == 129 ? 128 : c - 2;
	return c;
}

static inline uint32_t mix(uint32_t a, uint32_t b, unsigned t) /* t: 0 is a, 255 is b */
{
	uint32_t rb = ((a & 0xff00ff) * (255 - t) + (b & 0xff00ff) * t + 0x800080) >> 8 & 0xff00ff;
	uint32_t g = ((a & 0x00ff00) * (255 - t) + (b & 0x00ff00) * t + 0x008000) >> 8 & 0x00ff00;
	return rb | g;
}

typedef struct {
	uint32_t *px;
	int stride;
	int left, top, right, bottom; /* clip bounds in screen coordinates */
} Canvas;

static void put(Canvas *c, int x, int y, uint32_t color, unsigned a)
{
	if (!a || x < c->left || y < c->top || x >= c->right || y >= c->bottom)
		return;
	uint32_t *p = &c->px[(size_t)(y - c->top) * c->stride + (x - c->left)];
	*p = mix(*p, color, a > 255 ? 255 : a);
}

/* A hexagon with a flat left and right side, like the columns of the logo. */
static void hexagon(Canvas *c, double cx, double cy, double r, uint32_t color, double alpha)
{
	for (int y = cy - r - 1; y <= cy + r + 1; y++)
		for (int x = cx - r - 1; x <= cx + r + 1; x++) {
			double dx = fabs(x + .5 - cx), dy = fabs(y + .5 - cy);
			double d = fmax(dx, dx * .5 + dy * .8660254) - r * .8660254;
			double a = d < -.5 ? 1 : d > .5 ? 0 : .5 - d;
			put(c, x, y, color, a * alpha * 255);
		}
}

static void rounded(Canvas *c, double x0, double y0, double w, double h, double r, uint32_t fill, uint32_t border)
{
	int xlo = (int)(x0 - 1), xhi = (int)floor(x0 + w + 1);
	int ylo = (int)(y0 - 1), yhi = (int)floor(y0 + h + 1);
	if (xlo < c->left)
		xlo = c->left;
	if (xhi >= c->right)
		xhi = c->right - 1;
	if (ylo < c->top)
		ylo = c->top;
	if (yhi >= c->bottom)
		yhi = c->bottom - 1;
	if (xlo > xhi || ylo > yhi)
		return;
	/* Away from the edge the border is covered completely by the opaque
	 * fill, whose result no longer depends on the pixel underneath. */
	double inside = r - 2.001, limit = inside * inside;
	uint32_t solid = mix(0, fill, 255);
	for (int y = ylo; y <= yhi; y++) {
		double dy = fmax(fabs(y + .5 - y0 - h / 2) - h / 2 + r, 0);
		uint32_t *row = c->px + (size_t)(y - c->top) * c->stride;
		for (int x = xlo; x <= xhi; x++) {
			double dx = fmax(fabs(x + .5 - x0 - w / 2) - w / 2 + r, 0);
			double d2 = dx * dx + dy * dy;
			uint32_t *p = &row[x - c->left];
			if (inside > 0 && d2 < limit) {
				*p = solid;
				continue;
			}
			double d = sqrt(d2) - r;
			double a = d < -.5 ? 1 : d > .5 ? 0 : .5 - d;
			double in = d + 1.5 < -.5 ? 1 : d + 1.5 > .5 ? 0 : -1 - d;
			unsigned ua = a * 255, ui = in * 255;
			if (ua)
				*p = mix(*p, border, ua > 255 ? 255 : ua);
			if (ui)
				*p = mix(*p, fill, ui > 255 ? 255 : ui);
		}
	}
}

static int utf8(const char **s)
{
	const unsigned char *p = (const unsigned char *)*s;
	int n = *p < 0x80 ? 0 : (*p & 0xe0) == 0xc0 ? 1 : (*p & 0xf0) == 0xe0 ? 2 : (*p & 0xf8) == 0xf0 ? 3 : -1;
	if (n < 0) {
		*s = (const char *)(p + 1);
		return '?';
	}
	int wanted = n, cp = n <= 0 ? *p : *p & (0x3f >> n);
	p++;
	while (n > 0 && (*p & 0xc0) == 0x80) {
		cp = cp << 6 | (*p++ & 0x3f);
		n--;
	}
	*s = (const char *)p;
	/* A cut-off or overlong sequence, a surrogate, or a value past Unicode
	 * becomes one replacement character instead of a bogus glyph. */
	if (n > 0 || (wanted == 1 && cp < 0x80) || (wanted == 2 && (cp < 0x800 || (cp >= 0xd800 && cp <= 0xdfff))) ||
	    (wanted == 3 && (cp < 0x10000 || cp > 0x10ffff)))
		return '?';
	return cp;
}

static double text_width(const char *s, double size)
{
	double w = 0, scale = stbtt_ScaleForPixelHeight(&font, size);
	while (*s) {
		int adv, cp = utf8(&s);
		stbtt_GetCodepointHMetrics(&font, cp, &adv, NULL);
		w += adv * scale;
	}
	return w;
}

#define GLYPH_CACHE 64
typedef struct {
	bool used;
	int cp, w, h, ox, oy;
	float scale, fx;
	unsigned char *px;
} Glyph;
static Glyph glyphs[GLYPH_CACHE];
static unsigned glyph_next;

static unsigned char *glyph_bitmap(int cp, float scale, float fx, int *w, int *h, int *ox, int *oy)
{
	for (int i = 0; i < GLYPH_CACHE; i++) {
		Glyph *g = &glyphs[i];
		if (g->used && g->cp == cp && g->scale == scale && g->fx == fx) {
			*w = g->w, *h = g->h, *ox = g->ox, *oy = g->oy;
			return g->px;
		}
	}
	int slot = -1;
	for (int i = 0; i < GLYPH_CACHE && slot < 0; i++)
		if (!glyphs[i].used)
			slot = i;
	if (slot < 0)
		slot = (int)(glyph_next++ % GLYPH_CACHE);
	Glyph *g = &glyphs[slot];
	unsigned char *px = stbtt_GetCodepointBitmapSubpixel(&font, scale, scale, fx, 0, cp, w, h, ox, oy);
	free(g->px);
	g->used = true, g->cp = cp, g->scale = scale, g->fx = fx;
	g->w = *w, g->h = *h, g->ox = *ox, g->oy = *oy, g->px = px;
	return px;
}

/* Centred on x; y is the baseline. */
static void text(Canvas *c, const char *s, double x, double y, double size, uint32_t color)
{
	float scale = stbtt_ScaleForPixelHeight(&font, size);
	x -= text_width(s, size) / 2;
	while (*s) {
		int cp = utf8(&s), gw = 0, gh = 0, ox = 0, oy = 0, adv;
		float fx = x - floor(x);
		unsigned char *g = glyph_bitmap(cp, scale, fx, &gw, &gh, &ox, &oy);
		for (int j = 0; j < gh; j++)
			for (int i = 0; i < gw; i++)
				put(c, (int)floor(x) + ox + i, (int)y + oy + j, color, g[j * gw + i]);
		stbtt_GetCodepointHMetrics(&font, cp, &adv, NULL);
		x += adv * scale;
	}
}

/* Scale a picture with bilinear filtering; shrinking averages first. */
static uint8_t *shrink(const uint8_t *in, int w, int h, int n, int nw, int nh)
{
	uint8_t *out = malloc((size_t)nw * nh * n);
	if (!out)
		return NULL;
	for (int y = 0; y < nh; y++)
		for (int x = 0; x < nw; x++) {
			int x0 = (int64_t)x * w / nw, x1 = (int64_t)(x + 1) * w / nw, y0 = (int64_t)y * h / nh,
			    y1 = (int64_t)(y + 1) * h / nh;
			x1 += x1 == x0, y1 += y1 == y0;
			for (int k = 0; k < n; k++) {
				unsigned sum = 0;
				for (int j = y0; j < y1; j++)
					for (int i = x0; i < x1; i++)
						sum += in[(j * w + i) * n + k];
				out[(y * nw + x) * n + k] = sum / ((x1 - x0) * (y1 - y0));
			}
		}
	return out;
}

static void fill_base(Output *o, uint32_t color)
{
	for (size_t i = 0; i < (size_t)o->w * o->h; i++)
		o->base[i] = color;
}

static uint32_t scaled_pixel(const uint8_t *bg, int w, int h, int ow, int oh, int x, int y)
{
	double s = fmax((double)ow / w, (double)oh / h), ox = (w - ow / s) / 2, oy = (h - oh / s) / 2;
	double fy = fmin(fmax(oy + (y + .5) / s - .5, 0), h - 1.001);
	int iy = fy, ty = (fy - iy) * 255;
	double fx = fmin(fmax(ox + (x + .5) / s - .5, 0), w - 1.001);
	int ix = fx, tx = (fx - ix) * 255;
	const uint8_t *p = bg + (iy * w + ix) * 3, *q = p + w * 3;
	return mix(mix(rgb(p), rgb(p + 3), tx), mix(rgb(q), rgb(q + 3), tx), ty);
}

static bool scale_background(Output *o, const uint8_t *bg, int w, int h)
{
	int ow = o->w, oh = o->h;
	if (ow == w && oh == h) { /* the common case: the picture already fits */
		for (int y = 0; y < oh; y++) {
			uint32_t *d = o->base + (size_t)y * ow;
			if (y < oh - 1) {
				const uint8_t *p = bg + (size_t)y * w * 3;
				for (int x = 0; x < ow - 1; x++, p += 3)
					d[x] = flatten(p[0]) << 16 | flatten(p[1]) << 8 | flatten(p[2]);
				d[ow - 1] = scaled_pixel(bg, w, h, ow, oh, ow - 1, y);
			} else /* the last row and column clamp at w - 1.001 and h - 1.001 */
				for (int x = 0; x < ow; x++)
					d[x] = scaled_pixel(bg, w, h, ow, oh, x, y);
		}
		return true;
	}
	int *xoff = malloc((size_t)ow * sizeof *xoff);
	unsigned char *txs = malloc((size_t)ow);
	uint32_t *r0 = malloc((size_t)ow * 4), *r1 = malloc((size_t)ow * 4);
	if (!xoff || !txs || !r0 || !r1) {
		free(xoff);
		free(txs);
		free(r0);
		free(r1);
		return false;
	}
	/* cover the screen, keep the proportions, crop the rest */
	double s = fmax((double)ow / w, (double)oh / h), ox = (w - ow / s) / 2, oy = (h - oh / s) / 2;
	for (int x = 0; x < ow; x++) {
		double fx = fmin(fmax(ox + (x + .5) / s - .5, 0), w - 1.001);
		int ix = fx;
		xoff[x] = ix * 3;
		txs[x] = (fx - ix) * 255;
	}
	int cached0 = -1, cached1 = -1;
	for (int y = 0; y < oh; y++) {
		double fy = fmin(fmax(oy + (y + .5) / s - .5, 0), h - 1.001);
		int iy = fy, ty = (fy - iy) * 255;
		/* Blend the two source rows horizontally once and reuse them: the
		 * rounding step by step is the same as blending four pixels each time. */
		if (iy == cached1) {
			uint32_t *p = r0;
			r0 = r1, r1 = p;
			cached0 = cached1, cached1 = -1;
		}
		if (iy != cached0) {
			const uint8_t *row = bg + (size_t)iy * w * 3;
			for (int x = 0; x < ow; x++)
				r0[x] = mix(rgb(row + xoff[x]), rgb(row + xoff[x] + 3), txs[x]);
			cached0 = iy;
		}
		if (iy + 1 != cached1) {
			const uint8_t *row = bg + (size_t)(iy + 1) * w * 3;
			for (int x = 0; x < ow; x++)
				r1[x] = mix(rgb(row + xoff[x]), rgb(row + xoff[x] + 3), txs[x]);
			cached1 = iy + 1;
		}
		uint32_t *dst = o->base + (size_t)y * ow;
		for (int x = 0; x < ow; x++)
			dst[x] = mix(r0[x], r1[x], ty);
	}
	free(xoff);
	free(txs);
	free(r0);
	free(r1);
	return true;
}

static void make_base(Output *o)
{
	int w, h, n;
	o->base = malloc((size_t)o->w * o->h * 4);
	if (!o->base)
		return;
	uint8_t *bg = stbi_load_from_memory(img_background, img_background_end - img_background, &w, &h, &n, 3);
	if (!bg || !scale_background(o, bg, w, h))
		fill_base(o, BG);
	if (bg)
		stbi_image_free(bg);
	uint8_t *logo = stbi_load_from_memory(img_logo, img_logo_end - img_logo, &w, &h, &n, 4);
	if (logo) {
		int nh = o->h * 16 / 100, nw = nh * w / h;
		if (nh > h)
			nh = h, nw = w;
		uint8_t *l = shrink(logo, w, h, 4, nw, nh);
		Canvas c = { o->base, o->w, 0, 0, o->w, o->h };
		int x0 = (o->w - nw) / 2, y0 = o->h * 40 / 100 - nh / 2;
		for (int y = 0; l && y < nh; y++)
			for (int x = 0; x < nw; x++)
				put(&c, x0 + x, y0 + y, rgb(l + (y * nw + x) * 4), l[(y * nw + x) * 4 + 3]);
		free(l);
		stbi_image_free(logo);
	}
	o->last = (Rect){ 0 };
}

static bool rect_empty(Rect r)
{
	return r.x1 <= r.x0 || r.y1 <= r.y0;
}

static void rect_add(Rect *r, double x0, double y0, double x1, double y1)
{
	int a = (int)floor(x0), b = (int)floor(y0), c = (int)ceil(x1), d = (int)ceil(y1);
	if (c <= a || d <= b)
		return;
	if (rect_empty(*r)) {
		*r = (Rect){ a, b, c, d };
		return;
	}
	if (a < r->x0)
		r->x0 = a;
	if (b < r->y0)
		r->y0 = b;
	if (c > r->x1)
		r->x1 = c;
	if (d > r->y1)
		r->y1 = d;
}

static Rect rect_union(Rect a, Rect b)
{
	if (rect_empty(a))
		return b;
	if (rect_empty(b))
		return a;
	return (Rect){ a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0,
		       a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1 };
}

/* The exact glyph pixels text() can touch at the given position. */
static void text_rect(Rect *r, const char *s, double cx, double y, double size)
{
	if (!*s)
		return;
	float scale = stbtt_ScaleForPixelHeight(&font, size);
	double x = cx - text_width(s, size) / 2;
	while (*s) {
		int cp = utf8(&s), adv, gx0, gy0, gx1, gy1;
		float fx = x - floor(x);
		stbtt_GetCodepointBitmapBoxSubpixel(&font, cp, scale, scale, fx, 0, &gx0, &gy0, &gx1, &gy1);
		if (gx1 > gx0 && gy1 > gy0) {
			int bx = (int)floor(x), by = (int)y;
			rect_add(r, bx + gx0, by + gy0, bx + gx1, by + gy1);
		}
		stbtt_GetCodepointHMetrics(&font, cp, &adv, NULL);
		x += adv * scale;
	}
}

static void flush(Output *o, int x0, int y0, int x1, int y1, const uint32_t *px, int stride)
{
	int rw = x1 - x0;
	for (int y = y0; y < y1; y++)
		memcpy(o->map + (size_t)y * o->pitch + (size_t)x0 * 4, px + (size_t)(y - y0) * stride,
		       (size_t)rw * 4);
	struct drm_clip_rect r = { x0, y0, x1, y1 };
	struct drm_mode_fb_dirty_cmd d = { .fb_id = o->fb, .num_clips = 1, .clips_ptr = (uintptr_t)&r };
	xioctl(card, DRM_IOCTL_MODE_DIRTYFB, &d);
}

/* Where the part of the picture that changes is drawn, in screen pixels. */
static Rect paint_rect(const Output *o)
{
	Rect r = { 0 };
	double cx = o->w / 2.0, u = fmax(o->h / 1080.0, .72), size = 26 * u;
	if (asker >= 0) {
		double fw = 420 * u, fh = 52 * u, fy = o->h * .635, radius = 6 * u, gap = 20 * u;
		text_rect(&r, prompt, cx, o->h * .61, size);
		rect_add(&r, cx - fw / 2 - 2, fy - 2, cx + fw / 2 + 2, fy + fh + 2);
		size_t n = 0, max = (fw - 40 * u) / gap;
		for (size_t i = 0; i < secret_len; i++)
			n += (secret[i] & 0xc0) != 0x80;
		n = n > max ? max : n;
		if (n) {
			double half = (n - 1) / 2.0 * gap;
			rect_add(&r, cx - half - radius - 2, fy + fh / 2 - radius - 2, cx + half + radius + 2,
				 fy + fh / 2 + radius + 2);
		} else
			rect_add(&r, cx - u - 2, fy + fh * .28 - 2, cx + u + 2, fy + fh * .28 + fh * .44 + 2);
		text_rect(&r, wrong_answer ? "That was not right. Please try again." : "Press Enter when you are done", cx,
			  fy + fh + 40 * u, 20 * u);
	} else {
		double y = o->h * .60, radius = 7 * u;
		if (progress >= 0) {
			double bw = 320 * u, bh = 6 * u;
			rect_add(&r, cx - bw / 2 - 2, y - bh / 2 - 2, cx + bw / 2 + 2, y + bh / 2 + 2);
		} else
			for (int i = 0; i < 3; i++) {
				double x = cx + (i - 1) * 28 * u, reach = radius * 1.1 + 2;
				rect_add(&r, x - reach, y - reach, x + reach, y + reach);
			}
		if (*message)
			text_rect(&r, message, cx, y + 52 * u, 22 * u);
	}
	if (r.x0 < 0)
		r.x0 = 0;
	if (r.y0 < 0)
		r.y0 = 0;
	if (r.x1 > (int)o->w)
		r.x1 = o->w;
	if (r.y1 > (int)o->h)
		r.y1 = o->h;
	return r;
}

static void paint(Output *o, Canvas *c, double t)
{
	double cx = o->w / 2.0, u = fmax(o->h / 1080.0, .72), size = 26 * u;
	if (asker >= 0) {
		double fw = 420 * u, fh = 52 * u, fy = o->h * .635, r = 6 * u, gap = 20 * u;
		text(c, prompt, cx, o->h * .61, size, TEXT);
		rounded(c, cx - fw / 2, fy, fw, fh, 10 * u, SURFACE, EMBER);
		size_t n = 0, max = (fw - 40 * u) / gap;
		for (size_t i = 0; i < secret_len; i++)
			n += (secret[i] & 0xc0) != 0x80;
		n = n > max ? max : n;
		for (size_t i = 0; i < n; i++)
			hexagon(c, cx + (i - (n - 1) / 2.0) * gap, fy + fh / 2, r, TEXT, 1);
		if (!n && fmod(t, 1.2) < .7)
			rounded(c, cx - u, fy + fh * .28, 2 * u, fh * .44, 0, TEXT, TEXT);
		text(c, wrong_answer ? "That was not right. Please try again." : "Press Enter when you are done", cx,
		     fy + fh + 40 * u, 20 * u, wrong_answer ? EMBER : MUTED);
	} else {
		double y = o->h * .60, r = 7 * u;
		if (progress >= 0) {
			double bw = 320 * u, bh = 6 * u;
			rounded(c, cx - bw / 2, y - bh / 2, bw, bh, bh / 2, LINE, LINE);
			if (progress > 1)
				rounded(c, cx - bw / 2, y - bh / 2, bw * progress / 100, bh, bh / 2, EMBER, EMBER);
		} else
			for (int i = 0; i < 3; i++) {
				double a = .5 + .5 * sin((t * 1.1 - i * .17) * 2 * M_PI);
				hexagon(c, cx + (i - 1) * 28 * u, y, r * (.85 + .25 * a), EMBER, .22 + .78 * a * a);
			}
		if (*message)
			text(c, message, cx, y + 52 * u, 22 * u, MUTED);
	}
}

static void draw_at(Output *o, double t)
{
	if (!o->base || !o->map)
		return;
	Rect next = paint_rect(o), r = rect_union(o->last, next);
	if (rect_empty(r))
		return;
	int rw = r.x1 - r.x0, rh = r.y1 - r.y0;
	size_t need = (size_t)rw * rh * 4;
	if (need > o->stage_cap) {
		uint32_t *p = realloc(o->stage, need);
		if (!p)
			return;
		o->stage = p;
		o->stage_cap = need;
	}
	uint32_t *px = o->stage;
	for (int y = r.y0; y < r.y1; y++)
		memcpy(px + (size_t)(y - r.y0) * rw, o->base + (size_t)y * o->w + r.x0, (size_t)rw * 4);
	Canvas c = { px, rw, r.x0, r.y0, r.x1, r.y1 };
	paint(o, &c, t);
	flush(o, r.x0, r.y0, r.x1, r.y1, px, rw);
	o->last = next;
}

static void draw(Output *o)
{
	draw_at(o, now());
}

/* --- display ------------------------------------------------------------------ */

static void close_card(void)
{
	for (int i = 0; i < nouts; i++) {
		if (outs[i].map)
			munmap(outs[i].map, outs[i].size);
		free(outs[i].base);
		free(outs[i].stage);
	}
	memset(outs, 0, sizeof outs);
	nouts = 0;
	if (card >= 0)
		close(card);
	card = -1;
}

static bool set_output(int fd, struct drm_mode_card_res *res, uint32_t *crtcs, uint32_t conn_id, uint32_t *used)
{
	struct drm_mode_modeinfo modes[128];
	uint32_t encs[32], props[128];
	uint64_t values[128];
	struct drm_mode_get_connector c = { .connector_id = conn_id };
	if (xioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.connection != 1 || !c.count_modes || c.count_modes > 128 ||
	    c.count_encoders > 32 || c.count_props > 128)
		return false;
	c.modes_ptr = (uintptr_t)modes, c.encoders_ptr = (uintptr_t)encs;
	c.props_ptr = (uintptr_t)props, c.prop_values_ptr = (uintptr_t)values;
	if (xioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes)
		return false;
	Output *o = &outs[nouts];
	memset(o, 0, sizeof *o);
	o->connector = conn_id;
	o->mode = modes[0];
	for (unsigned i = 0; i < c.count_modes; i++)
		if (modes[i].type & DRM_MODE_TYPE_PREFERRED) {
			o->mode = modes[i];
			break;
		}
	for (unsigned e = 0; e < c.count_encoders && !o->crtc; e++) {
		struct drm_mode_get_encoder enc = { .encoder_id = encs[e] };
		if (xioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc))
			continue;
		for (unsigned i = 0; i < res->count_crtcs; i++)
			if (enc.possible_crtcs & 1u << i && !(*used & 1u << i)) {
				o->crtc = crtcs[i];
				*used |= 1u << i;
				break;
			}
	}
	if (!o->crtc)
		return false;
	o->w = o->mode.hdisplay, o->h = o->mode.vdisplay;
	struct drm_mode_create_dumb d = { .width = o->w, .height = o->h, .bpp = 32 };
	if (xioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &d))
		return false;
	o->handle = d.handle, o->pitch = d.pitch, o->size = d.size;
	struct drm_mode_fb_cmd fb = { .width = o->w, .height = o->h, .pitch = d.pitch, .bpp = 32, .depth = 24, .handle = d.handle };
	struct drm_mode_map_dumb m = { .handle = d.handle };
	if (xioctl(fd, DRM_IOCTL_MODE_ADDFB, &fb) || xioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m))
		return false;
	o->fb = fb.fb_id;
	o->map = mmap(NULL, d.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, m.offset);
	if (o->map == MAP_FAILED) {
		o->map = NULL;
		return false;
	}
	make_base(o);
	if (!o->base)
		return false;
	flush(o, 0, 0, o->w, o->h, o->base, o->w);
	draw(o);
	struct drm_mode_crtc s = { .crtc_id = o->crtc, .fb_id = o->fb, .set_connectors_ptr = (uintptr_t)&o->connector,
				   .count_connectors = 1, .mode = o->mode, .mode_valid = 1 };
	if (xioctl(fd, DRM_IOCTL_MODE_SETCRTC, &s))
		return false;
	return true;
}

static bool open_card(void)
{
	int dri = openat(dev_dir, "dri", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *d = dri < 0 ? NULL : fdopendir(dri);
	struct dirent *e;
	while (d && !nouts && (e = readdir(d))) {
		uint32_t crtcs[32], conns[64], encs[64], fbs[1], used = 0;
		if (strncmp(e->d_name, "card", 4))
			continue;
		snprintf(card_path, sizeof card_path, "dri/%.40s", e->d_name);
		int fd = openat(dev_dir, card_path, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;
		card = fd;
		struct drm_get_cap cap = { .capability = DRM_CAP_DUMB_BUFFER };
		struct drm_mode_card_res r = { 0 };
		if (!xioctl(fd, DRM_IOCTL_GET_CAP, &cap) && cap.value && !xioctl(fd, DRM_IOCTL_SET_MASTER, NULL) &&
		    !xioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r) && r.count_crtcs <= 32 && r.count_connectors <= 64 &&
		    r.count_encoders <= 64) {
			r.count_fbs = 0;
			r.fb_id_ptr = (uintptr_t)fbs, r.crtc_id_ptr = (uintptr_t)crtcs;
			r.connector_id_ptr = (uintptr_t)conns, r.encoder_id_ptr = (uintptr_t)encs;
			if (!xioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &r))
				for (unsigned i = 0; i < r.count_connectors && nouts < 8; i++) {
					if (set_output(fd, &r, crtcs, conns[i], &used))
						nouts++;
					else {
						if (outs[nouts].map)
							munmap(outs[nouts].map, outs[nouts].size);
						free(outs[nouts].base);
						free(outs[nouts].stage);
						memset(&outs[nouts], 0, sizeof *outs);
					}
				}
		}
		if (!nouts)
			close_card();
	}
	if (d)
		closedir(d);
	return nouts > 0;
}

/* The firmware's frame buffer goes away when the real driver starts. */
/* When a real driver replaces the framebuffer of the firmware, writing to the old
 * picture raises SIGBUS until card_lost() notices. Let those writes go nowhere. */
static void bus_error(int sig, siginfo_t *si, void *ctx)
{
	(void)sig, (void)ctx;
	for (int i = 0; i < nouts; i++) {
		char *a = si->si_addr, *m = (char *)outs[i].map;
		if (m && a >= m && a < m + outs[i].size &&
		    mmap(m, outs[i].size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == m)
			return;
	}
	_exit(1);
}

static bool card_lost(void)
{
	struct drm_mode_card_res r = { 0 };
	struct stat a, b;
	return xioctl(card, DRM_IOCTL_MODE_GETRESOURCES, &r) || fstatat(dev_dir, card_path, &a, 0) || fstat(card, &b) || a.st_rdev != b.st_rdev;
}

/* --- keyboard ----------------------------------------------------------------- */

static void tty_open(void)
{
	static bool saved;
	tty = openat(dev_dir, "tty1", O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK);
	if (tty < 0 || (!saved && tcgetattr(tty, &tty_saved)))
		return;
	saved = true;
	struct termios t = tty_saved;
	cfmakeraw(&t);
	t.c_oflag |= OPOST | ONLCR;
	tty_raw = !tcsetattr(tty, TCSAFLUSH, &t);
}

/* A service that had the console as its terminal hangs it up when it ends;
 * then our descriptor is dead as well. */
static void tty_check(void)
{
	int mode;
	if (tty >= 0 && ioctl(tty, KDGETMODE, &mode) && errno != ENOTTY) {
		close(tty);
		tty_open();
	}
}

static void tty_mode(bool graphics)
{
	tty_check();
	if (tty >= 0)
		ioctl(tty, KDSETMODE, graphics ? KD_GRAPHICS : KD_TEXT);
}

static void tty_close(void)
{
	if (tty < 0)
		return;
	if (tty_raw)
		tcsetattr(tty, TCSAFLUSH, &tty_saved);
	close(tty);
	tty = -1, tty_raw = false;
}

static void tty_print(const char *fmt, ...)
{
	char b[600];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (tty >= 0 && n > 0 && write(tty, b, n > (int)sizeof b - 1 ? sizeof b - 1 : (size_t)n) < 0)
		return;
}

static double drawn_at; /* the time the picture on the screen was drawn for */

static void redraw_at(double t)
{
	drawn_at = t;
	if (!hidden && !retained)
		for (int i = 0; i < nouts; i++)
			draw_at(&outs[i], t);
}

static void redraw(void)
{
	redraw_at(now());
}

static void show(bool on)
{
	if (on == !hidden)
		return;
	hidden = !on;
	if (hidden) {
		close_card(); /* the text console comes back when nobody has the card open */
		tty_mode(false);
		if (asker >= 0)
			tty_print("\n%s ", prompt);
	} else {
		tty_mode(true);
		if (!open_card())
			tty_mode(false);
	}
}

static void wipe(void)
{
	explicit_bzero(secret, sizeof secret);
	secret_len = 0;
}

static void answer(bool ok)
{
	if (asker < 0)
		return;
	if (ok) {
		secret[secret_len] = '\n';
		if (write(asker, secret, secret_len + 1) < 0)
			ok = false;
	}
	close(asker);
	asker = -1;
	wipe();
	if (hidden || !nouts)
		tty_print("\n");
	redraw();
}

/* Returns true when c belongs to the escape sequence and must not be treated
 * as typed input. A lone ESC toggles the view when the next byte arrives, or
 * when keys_timeout() sees that no sequence followed it. */
static bool consume_escape(unsigned char c)
{
	key_esc_at = now();
	if (key_state == KEY_CSI_START) {
		if (c == '[') {
			key_state = KEY_LINUX_FN;
			return true;
		}
		key_state = KEY_CSI;
	}
	switch (key_state) {
	case KEY_CSI:
		if (c == 27) {
			key_state = KEY_ESC;
			return true;
		}
		if (c >= 0x40 && c <= 0x7e) {
			key_state = KEY_NONE;
			return true;
		}
		if (c >= 0x20 && c <= 0x3f)
			return true;
		key_state = KEY_NONE; /* malformed sequence: keep the byte */
		return false;
	case KEY_LINUX_FN:
		key_state = KEY_NONE;
		return c >= 'A' && c <= 'E';
	case KEY_SS3:
		if (c == 27) {
			key_state = KEY_ESC;
			return true;
		}
		key_state = KEY_NONE;
		return c >= 0x40 && c <= 0x7e;
	case KEY_ESC:
		if (c == '[') {
			key_state = KEY_CSI_START;
			return true;
		}
		if (c == 'O') {
			key_state = KEY_SS3;
			return true;
		}
		key_state = KEY_NONE;
		show(hidden);
		return false;
	default:
		return false;
	}
}

static void keys_timeout(void)
{
	bool lone_escape = key_state == KEY_ESC;
	key_state = KEY_NONE;
	if (lone_escape)
		show(hidden);
}

static void keys(void)
{
	char b[128];
	ssize_t n = read(tty, b, sizeof b);
	if (n <= 0)
		return;
	bool handled = false;
	for (ssize_t i = 0; i < n; i++) {
		unsigned char c = b[i];
		if (key_state != KEY_NONE && consume_escape(c))
			continue;
		if (c == 27) {
			key_state = KEY_ESC;
			key_esc_at = now();
			continue;
		}
		if (asker < 0)
			continue;
		handled = true;
		if (c == '\r' || c == '\n') {
			answer(true);
			return;
		}
		if (c == 127 || c == 8) {
			while (secret_len && (secret[--secret_len] & 0xc0) == 0x80)
				;
			secret[secret_len] = 0;
		} else if (c == 21)
			wipe();
		else if (c >= 32 && secret_len < sizeof secret - 2)
			secret[secret_len++] = c;
	}
	if (handled) {
		wrong_answer = false;
		redraw();
	}
}

/* --- daemon -------------------------------------------------------------------- */

static void command(int fd, char *b)
{
	b[strcspn(b, "\n")] = 0;
	char *arg = strchr(b, ' ');
	if (arg)
		*arg++ = 0;
	else
		arg = b + strlen(b);
	if (!strcmp(b, "message")) {
		progress = -1;
		snprintf(message, sizeof message, "%s", arg);
		if ((hidden || !nouts) && *message)
			tty_print("%s\n", message);
	} else if (!strcmp(b, "progress")) {
		char *rest;
		progress = strtol(arg, &rest, 10);
		progress = progress > 100 ? 100 : progress;
		if (*rest == ' ')
			snprintf(message, sizeof message, "%s", rest + 1);
	} else if (!strcmp(b, "password") || !strcmp(b, "retry")) {
		answer(false);
		asker = fd;
		wrong_answer = !strcmp(b, "retry");
		wipe();
		snprintf(prompt, sizeof prompt, "%s", *arg ? arg : "Passphrase");
		if (hidden || !nouts)
			tty_print("\n%s%s: ", wrong_answer ? "That was not right. " : "", prompt);
		redraw();
		return; /* the answer closes it */
	} else if (!strcmp(b, "hide") || !strcmp(b, "show"))
		show(*b == 's');
	else if (!strcmp(b, "quit") || !strcmp(b, "retain")) {
		answer(false);
		bool keep = *b == 'r' && nouts && !hidden;
		if (!keep) {
			close_card();
			tty_mode(false);
			tty_close();
		} else {
			/* Leave the picture until the greeter has drawn its own: the
			 * console would return if the card were closed now. */
			for (int i = 0; i < nouts; i++) {
				Rect r = outs[i].last;
				if (!rect_empty(r))
					flush(&outs[i], r.x0, r.y0, r.x1, r.y1,
					      outs[i].base + (size_t)r.y0 * outs[i].w + r.x0, outs[i].w);
			}
			tty_close();
			xioctl(card, DRM_IOCTL_DROP_MASTER, NULL);
			retained = true;
		}
		unlinkat(run_dir, SOCKET_NAME, 0);
		if (send(fd, "ok\n", 3, MSG_NOSIGNAL) < 0) {}
		close(fd);
		if (keep)
			sleep(12);
		exit(0);
	}
	redraw();
	if (send(fd, "ok\n", 3, MSG_NOSIGNAL) < 0) {}
	close(fd);
}

static int daemon_main(void)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = SOCKET };
	mkdir(SOCKET_DIR, 0755);
	int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	umask(077);
	if (!connect(s, (struct sockaddr *)&a, sizeof a))
		return 0; /* one is running */
	close(s);
	s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	unlink(SOCKET);
	if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 8)) {
		perror("andesite-splash: " SOCKET);
		return 1;
	}
	if (!stbtt_InitFont(&font, font_data, 0))
		return 1;
	/* The program outlives the initramfs: after switch_root its "/" is empty,
	 * but these directories stay reachable through descriptors. */
	dev_dir = open(DEV_DIR, O_PATH | O_DIRECTORY | O_CLOEXEC);
	run_dir = open(SOCKET_DIR, O_PATH | O_DIRECTORY | O_CLOEXEC);
	struct sigaction bus = { .sa_sigaction = bus_error, .sa_flags = SA_SIGINFO };
	sigaction(SIGBUS, &bus, NULL);
	/* shutdown(8) sends SIGTERM to everything; stay until SIGKILL. */
	signal(SIGTERM, SIG_IGN);
	signal(SIGHUP, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	tty_open();
	if (!text_only && open_card()) {
		tty_mode(true);
		drawn_at = now();
	}

	pid_t p = fork();
	if (p)
		_exit(p < 0);
	setsid();
	if (chdir("/")) {}
	int null = open("/dev/null", O_RDWR);
	for (int i = 0; i < 3 && null >= 0; i++)
		dup2(null, i);
	if (null > 2)
		close(null);

	double start = now(), checked = start;
	enum { MAX_CLIENTS = 16 };
	struct Client { int fd; char buf[512]; size_t len; double since; } clients[MAX_CLIENTS];
	for (int i = 0; i < MAX_CLIENTS; i++)
		clients[i].fd = -1;
	for (;;) {
		struct pollfd f[3 + MAX_CLIENTS];
		int slot[3 + MAX_CLIENTS];
		double t = now();
		for (int i = 0; i < MAX_CLIENTS; i++)
			if (clients[i].fd >= 0 && t - clients[i].since >= 1.0) {
				close(clients[i].fd);
				clients[i].fd = -1;
			}
		/* The three hexagons move; a progress bar stands still; an empty
		 * passphrase field only blinks, so wake at each change, not 14 times a second. */
		bool animate = !hidden && nouts && asker < 0 && progress < 0;
		bool blink = !hidden && nouts && asker >= 0 && secret_len == 0;
		if (key_state != KEY_NONE && now() - key_esc_at >= KEY_ESC_DELAY)
			keys_timeout();
		int timeout = 300;
		if (animate)
			timeout = 70;
		else if (blink) {
			double phase = fmod(now(), 1.2), wait = phase < .7 ? .7 - phase : 1.2 - phase;
			int ms = (int)ceil(wait * 1000) + 1;
			if (ms < 1)
				ms = 1;
			if (ms > 300)
				ms = 300;
			timeout = ms;
		}
		if (key_state != KEY_NONE) {
			int ms = (int)ceil((KEY_ESC_DELAY - (now() - key_esc_at)) * 1000);
			if (ms < 0)
				ms = 0;
			if (ms < timeout)
				timeout = ms;
		}
		f[0] = (struct pollfd){ s, POLLIN, 0 };
		f[1] = (struct pollfd){ tty, POLLIN, 0 };
		f[2] = (struct pollfd){ asker, 0, 0 };
		int nfds = 3;
		for (int i = 0; i < MAX_CLIENTS; i++)
			if (clients[i].fd >= 0) {
				slot[nfds] = i;
				f[nfds++] = (struct pollfd){ clients[i].fd, POLLIN, 0 };
			}
		int r = poll(f, (nfds_t)nfds, timeout);
		if (r > 0) {
			for (int k = 3; k < nfds; k++) {
				if (!(f[k].revents & (POLLIN | POLLHUP | POLLERR)))
					continue;
				int idx = slot[k];
				struct Client *cl = &clients[idx];
				if (cl->fd < 0)
					continue;
				ssize_t n = recv(cl->fd, cl->buf + cl->len, sizeof cl->buf - 1 - cl->len, MSG_DONTWAIT);
				if (n > 0) {
					cl->len += (size_t)n;
					cl->buf[cl->len] = 0;
					if (memchr(cl->buf, '\n', cl->len) || cl->len == sizeof cl->buf - 1) {
						int fd = cl->fd;
						cl->fd = -1;
						command(fd, cl->buf);
					}
				} else if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
					if (n == 0 && cl->len) {
						int fd = cl->fd;
						cl->fd = -1;
						cl->buf[cl->len] = 0;
						command(fd, cl->buf);
					} else {
						close(cl->fd);
						cl->fd = -1;
					}
				}
			}
		}
		if (r > 0 && f[0].revents & POLLIN) {
			for (;;) {
				int c = accept4(s, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
				if (c < 0) {
					if (errno == EINTR)
						continue;
					break;
				}
				int use = -1, oldest = -1;
				for (int i = 0; i < MAX_CLIENTS; i++) {
					if (clients[i].fd < 0) {
						use = i;
						break;
					}
					if (oldest < 0 || clients[i].since < clients[oldest].since)
						oldest = i;
				}
				if (use < 0) {
					use = oldest;
					close(clients[use].fd);
				}
				clients[use] = (struct Client){ .fd = c, .len = 0, .since = now() };
			}
		}
		if (r > 0 && f[1].revents & POLLIN)
			keys();
		if (r > 0 && f[2].fd >= 0 && f[2].fd == asker && f[2].revents & (POLLHUP | POLLERR))
			answer(false);
		if (r == 0 && key_state != KEY_NONE && now() - key_esc_at >= KEY_ESC_DELAY)
			keys_timeout();
		if (now() - checked > .4) {
			checked = now();
			tty_check();
			if (nouts && !hidden && card_lost())
				close_card();
			if (!nouts && !hidden && !text_only && open_card()) {
				tty_mode(true);
				drawn_at = now();
			}
		}
		if (r == 0 && animate)
			redraw_at(now());
		else if (r == 0 && blink) {
			double t = now();
			if ((fmod(t, 1.2) < .7) != (fmod(drawn_at, 1.2) < .7))
				redraw_at(t);
		}
	}
}

/* --- client --------------------------------------------------------------------- */

static int client(int argc, char **argv)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = SOCKET };
	char b[512] = "";
	int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof a)) {
		if (!strcmp(argv[0], "quit") && !unlink(SOCKET)) { /* it died: bring the text back in its place */
			int t = open(DEV_DIR "/tty1", O_RDWR | O_NOCTTY | O_CLOEXEC);
			if (t >= 0) {
				ioctl(t, KDSETMODE, KD_TEXT);
				close(t);
			}
		}
		return 3; /* none is running */
	}
	for (int i = 0; i < argc; i++)
		snprintf(b + strlen(b), sizeof b - strlen(b), "%s%s", i ? " " : "", argv[i]);
	for (char *p = b; *p; p++)
		if (iscntrl((unsigned char)*p))
			*p = ' ';
	strncat(b, "\n", sizeof b - strlen(b) - 1);
	if (send(s, b, strlen(b), MSG_NOSIGNAL) < 0)
		return 1;
	bool secret_wanted = !strcmp(argv[0], "password") || !strcmp(argv[0], "retry");
	size_t n = 0;
	ssize_t r;
	while (n < sizeof b - 1 && (r = recv(s, b + n, sizeof b - 1 - n, 0)) > 0)
		n += r;
	if (!n)
		return 1;
	if (secret_wanted) { /* without the newline, as cryptsetup --key-file wants it */
		n -= b[n - 1] == '\n';
		if (write(1, b, n) != (ssize_t)n)
			return 1;
		explicit_bzero(b, sizeof b);
	}
	return 0;
}

static void usage(FILE *f)
{
	fputs("Usage: andesite-splash <command>\n"
	      "  daemon              show the splash and wait for commands (returns at once)\n"
	      "  daemon --text       the same without a picture\n"
	      "  message [TEXT]      the line below the logo\n"
	      "  progress N [TEXT]   a bar at N percent\n"
	      "  password [PROMPT]   ask for a passphrase and print it, without a newline\n"
	      "  retry [PROMPT]      the same after a wrong one\n"
	      "  hide, show          switch to the text console and back, like Escape\n"
	      "  retain              end, but leave the picture for the next program\n"
	      "  quit                end and go back to the text console\n"
	      "Exit status 3: no splash is running.\n",
	      f);
}

int main(int argc, char **argv)
{
	if (argc < 2 || !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) {
		usage(argc < 2 ? stderr : stdout);
		return argc < 2 ? 2 : 0;
	}
	if (!strcmp(argv[1], "daemon")) {
		text_only = argc > 2 && !strcmp(argv[2], "--text");
		return daemon_main();
	}
	static const char *cmds[] = { "message", "progress", "password", "retry", "hide", "show", "retain", "quit" };
	for (size_t i = 0; i < sizeof cmds / sizeof *cmds; i++)
		if (!strcmp(argv[1], cmds[i]))
			return client(argc - 1, argv + 1);
	usage(stderr);
	return 2;
}
