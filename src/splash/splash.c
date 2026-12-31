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

typedef struct {
	uint32_t crtc, connector, fb, handle, w, h, pitch;
	uint64_t size;
	uint8_t *map;     /* what the screen shows */
	uint32_t *base;   /* background and logo, w * h */
	int dirty_y0, dirty_y1;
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

static inline uint32_t mix(uint32_t a, uint32_t b, unsigned t) /* t: 0 is a, 255 is b */
{
	uint32_t rb = ((a & 0xff00ff) * (255 - t) + (b & 0xff00ff) * t + 0x800080) >> 8 & 0xff00ff;
	uint32_t g = ((a & 0x00ff00) * (255 - t) + (b & 0x00ff00) * t + 0x008000) >> 8 & 0x00ff00;
	return rb | g;
}

typedef struct {
	uint32_t *px;
	int w, h, y0; /* the band of the screen that is redrawn, from row y0 */
} Canvas;

static void put(Canvas *c, int x, int y, uint32_t color, unsigned a)
{
	y -= c->y0;
	if (a && x >= 0 && y >= 0 && x < c->w && y < c->h)
		c->px[y * c->w + x] = mix(c->px[y * c->w + x], color, a > 255 ? 255 : a);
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
	for (int y = y0 - 1; y <= y0 + h + 1; y++)
		for (int x = x0 - 1; x <= x0 + w + 1; x++) {
			double dx = fmax(fabs(x + .5 - x0 - w / 2) - w / 2 + r, 0);
			double dy = fmax(fabs(y + .5 - y0 - h / 2) - h / 2 + r, 0);
			double d = sqrt(dx * dx + dy * dy) - r;
			double a = d < -.5 ? 1 : d > .5 ? 0 : .5 - d;
			double in = d + 1.5 < -.5 ? 1 : d + 1.5 > .5 ? 0 : -1 - d;
			put(c, x, y, border, a * 255);
			put(c, x, y, fill, in * 255);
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

/* Centred on x; y is the baseline. */
static void text(Canvas *c, const char *s, double x, double y, double size, uint32_t color)
{
	float scale = stbtt_ScaleForPixelHeight(&font, size);
	x -= text_width(s, size) / 2;
	while (*s) {
		int cp = utf8(&s), gw = 0, gh = 0, ox = 0, oy = 0, adv;
		float fx = x - floor(x);
		unsigned char *g = stbtt_GetCodepointBitmapSubpixel(&font, scale, scale, fx, 0, cp, &gw, &gh, &ox, &oy);
		for (int j = 0; j < gh; j++)
			for (int i = 0; i < gw; i++)
				put(c, (int)floor(x) + ox + i, (int)y + oy + j, color, g[j * gw + i]);
		free(g);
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

static void make_base(Output *o)
{
	int w, h, n;
	o->base = malloc((size_t)o->w * o->h * 4);
	if (!o->base)
		return;
	for (size_t i = 0; i < (size_t)o->w * o->h; i++)
		o->base[i] = BG;
	uint8_t *bg = stbi_load_from_memory(img_background, img_background_end - img_background, &w, &h, &n, 3);
	if (bg) { /* cover the screen, keep the proportions, crop the rest */
		double s = fmax((double)o->w / w, (double)o->h / h), ox = (w - o->w / s) / 2, oy = (h - o->h / s) / 2;
		for (unsigned y = 0; y < o->h; y++) {
			double fy = fmin(fmax(oy + (y + .5) / s - .5, 0), h - 1.001);
			int iy = fy, ty = (fy - iy) * 255;
			for (unsigned x = 0; x < o->w; x++) {
				double fx = fmin(fmax(ox + (x + .5) / s - .5, 0), w - 1.001);
				int ix = fx, tx = (fx - ix) * 255;
				const uint8_t *p = bg + (iy * w + ix) * 3, *q = p + w * 3;
#define RGB(p) ((uint32_t)(p)[0] << 16 | (p)[1] << 8 | (p)[2])
				o->base[y * o->w + x] = mix(mix(RGB(p), RGB(p + 3), tx), mix(RGB(q), RGB(q + 3), tx), ty);
			}
		}
		stbi_image_free(bg);
	}
	uint8_t *logo = stbi_load_from_memory(img_logo, img_logo_end - img_logo, &w, &h, &n, 4);
	if (logo) {
		int nh = o->h * 16 / 100, nw = nh * w / h;
		if (nh > h)
			nh = h, nw = w;
		uint8_t *l = shrink(logo, w, h, 4, nw, nh);
		Canvas c = { o->base, o->w, o->h, 0 };
		int x0 = (o->w - nw) / 2, y0 = o->h * 40 / 100 - nh / 2;
		for (int y = 0; l && y < nh; y++)
			for (int x = 0; x < nw; x++)
				put(&c, x0 + x, y0 + y, RGB(l + (y * nw + x) * 4), l[(y * nw + x) * 4 + 3]);
		free(l);
		stbi_image_free(logo);
	}
	o->dirty_y0 = o->h * 54 / 100;
	o->dirty_y1 = o->h * 80 / 100;
}

static void flush(Output *o, int y0, int y1, const uint32_t *px)
{
	for (int y = y0; y < y1; y++)
		memcpy(o->map + (size_t)y * o->pitch, px + (size_t)(y - y0) * o->w, o->w * 4);
	struct drm_clip_rect r = { 0, y0, o->w, y1 };
	struct drm_mode_fb_dirty_cmd d = { .fb_id = o->fb, .num_clips = 1, .clips_ptr = (uintptr_t)&r };
	xioctl(card, DRM_IOCTL_MODE_DIRTYFB, &d);
}

static void draw(Output *o)
{
	int y0 = o->dirty_y0, h = o->dirty_y1 - y0;
	uint32_t *px = malloc((size_t)o->w * h * 4);
	if (!px || !o->base)
		return free(px);
	memcpy(px, o->base + (size_t)y0 * o->w, (size_t)o->w * h * 4);
	Canvas c = { px, o->w, h, y0 };
	double cx = o->w / 2.0, u = fmax(o->h / 1080.0, .72), size = 26 * u;
	double t = now();
	if (asker >= 0) {
		double fw = 420 * u, fh = 52 * u, fy = o->h * .635, r = 6 * u, gap = 20 * u;
		text(&c, prompt, cx, o->h * .61, size, TEXT);
		rounded(&c, cx - fw / 2, fy, fw, fh, 10 * u, SURFACE, EMBER);
		size_t n = 0, max = (fw - 40 * u) / gap;
		for (size_t i = 0; i < secret_len; i++)
			n += (secret[i] & 0xc0) != 0x80;
		n = n > max ? max : n;
		for (size_t i = 0; i < n; i++)
			hexagon(&c, cx + (i - (n - 1) / 2.0) * gap, fy + fh / 2, r, TEXT, 1);
		if (!n && fmod(t, 1.2) < .7)
			rounded(&c, cx - u, fy + fh * .28, 2 * u, fh * .44, 0, TEXT, TEXT);
		text(&c, wrong_answer ? "That was not right. Please try again." : "Press Enter when you are done", cx,
		     fy + fh + 40 * u, 20 * u, wrong_answer ? EMBER : MUTED);
	} else {
		double y = o->h * .60, r = 7 * u;
		if (progress >= 0) {
			double bw = 320 * u, bh = 6 * u;
			rounded(&c, cx - bw / 2, y - bh / 2, bw, bh, bh / 2, LINE, LINE);
			if (progress > 1)
				rounded(&c, cx - bw / 2, y - bh / 2, bw * progress / 100, bh, bh / 2, EMBER, EMBER);
		} else
			for (int i = 0; i < 3; i++) {
				double a = .5 + .5 * sin((t * 1.1 - i * .17) * 2 * M_PI);
				hexagon(&c, cx + (i - 1) * 28 * u, y, r * (.85 + .25 * a), EMBER, .22 + .78 * a * a);
			}
		if (*message)
			text(&c, message, cx, y + 52 * u, 22 * u, MUTED);
	}
	flush(o, y0, o->dirty_y1, px);
	free(px);
}

/* --- display ------------------------------------------------------------------ */

static void close_card(void)
{
	for (int i = 0; i < nouts; i++) {
		if (outs[i].map)
			munmap(outs[i].map, outs[i].size);
		free(outs[i].base);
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
	flush(o, 0, o->h, o->base);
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

static void redraw(void)
{
	if (!hidden && !retained)
		for (int i = 0; i < nouts; i++)
			draw(&outs[i]);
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

static void keys(void)
{
	char b[128];
	ssize_t n = read(tty, b, sizeof b);
	if (n <= 0)
		return;
	if (b[0] == 27) { /* Escape by itself; the arrows and the like send more */
		if (n == 1)
			show(hidden);
		return;
	}
	if (asker < 0)
		return;
	for (ssize_t i = 0; i < n && asker >= 0; i++) {
		unsigned char c = b[i];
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
	wrong_answer = false;
	redraw();
}

/* --- daemon -------------------------------------------------------------------- */

static void command(int fd)
{
	char b[512];
	struct timeval tv = { .tv_sec = 1 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	ssize_t n = recv(fd, b, sizeof b - 1, 0);
	if (n <= 0) {
		close(fd);
		return;
	}
	b[n] = 0;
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
			for (int i = 0; i < nouts; i++)
				flush(&outs[i], outs[i].dirty_y0, outs[i].dirty_y1, outs[i].base + (size_t)outs[i].dirty_y0 * outs[i].w);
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
	s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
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
	if (!text_only && open_card())
		tty_mode(true);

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
	for (;;) {
		struct pollfd f[3] = { { s, POLLIN, 0 }, { tty, POLLIN, 0 }, { asker, 0, 0 } };
		bool animate = !hidden && nouts;
		int r = poll(f, 3, animate ? 70 : 300);
		if (r > 0 && f[0].revents & POLLIN) {
			int c = accept4(s, NULL, NULL, SOCK_CLOEXEC);
			if (c >= 0)
				command(c);
		}
		if (r > 0 && f[1].revents & POLLIN)
			keys();
		if (r > 0 && f[2].fd >= 0 && f[2].fd == asker && f[2].revents & (POLLHUP | POLLERR))
			answer(false);
		if (now() - checked > .4) {
			checked = now();
			tty_check();
			if (nouts && !hidden && card_lost())
				close_card();
			if (!nouts && !hidden && !text_only && open_card())
				tty_mode(true);
		}
		if (animate)
			redraw();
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
