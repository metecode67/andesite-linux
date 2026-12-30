/*
 * dunes: draws the wallpaper of the desktop with a dock, ridges of sand one behind
 * the other. Everything is computed; the same arguments give the same picture.
 *
 *   dunes WIDTH HEIGHT OUT.png [light]
 */
#include <cairo.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double r, g, b; } rgb;
enum { RIDGES = 7 };

/* Sky from top to horizon, then lit and shaded side of the farthest and the nearest ridge. */
typedef struct { rgb sky[3], sun, far_lit, far_dark, near_lit, near_dark; } palette;
static const palette dusk = {
	{{0.075, 0.085, 0.180}, {0.260, 0.180, 0.380}, {0.880, 0.440, 0.360}}, {1.000, 0.780, 0.520},
	{0.700, 0.360, 0.420}, {0.400, 0.220, 0.400}, {0.300, 0.150, 0.290}, {0.060, 0.050, 0.110}};
static const palette day = {
	{{0.420, 0.640, 0.880}, {0.700, 0.820, 0.930}, {0.985, 0.900, 0.810}}, {1.000, 0.980, 0.900},
	{0.960, 0.830, 0.740}, {0.790, 0.690, 0.740}, {0.960, 0.700, 0.500}, {0.560, 0.430, 0.560}};

static rgb mix(rgb a, rgb b, double t)
{
	return (rgb){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

static void stop(cairo_pattern_t *p, double at, rgb c, double a) { cairo_pattern_add_color_stop_rgba(p, at, c.r, c.g, c.b, a); }

static void fill(cairo_t *cr, cairo_pattern_t *p)
{
	cairo_set_source(cr, p);
	cairo_fill(cr);
	cairo_pattern_destroy(p);
}

static double hash(int x, int y)
{
	uint32_t h = (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u;
	h ^= h >> 15; h *= 0x2c1b3c6du;
	h ^= h >> 12; h *= 0x297a2d39u;
	h ^= h >> 15;
	return h / 4294967295.0;
}

/* Height of a ridge at t (0 to 1 across), in parts of its size: long slopes and sharp crests. */
static double ridge(int i, double t)
{
	static const double phase[RIDGES] = {0.35, 0.90, 0.10, 0.62, 0.28, 0.80, 0.45}, length[RIDGES] = {2.3, 1.9, 1.7, 1.35, 1.2, 1.0, 0.8};
	double x = t * length[i] + phase[i], f = x - floor(x);
	double slope = f < 0.68 ? f / 0.68 : (1 - f) / 0.32;
	slope = slope * slope * (3 - 2 * slope);
	return 0.82 * pow(slope, 1.25) + 0.18 * (0.5 + 0.5 * sin(x * 4.1 + i));
}

int main(int argc, char **argv)
{
	int light = argc == 5 && !strcmp(argv[4], "light");
	int w = argc > 3 ? atoi(argv[1]) : 0, h = argc > 3 ? atoi(argv[2]) : 0;
	if (argc > 5 || (argc == 5 && !light) || w < 16 || h < 16 || w > 16384 || h > 16384) {
		fprintf(stderr, "usage: dunes WIDTH HEIGHT OUT.png [light]\n");
		return 2;
	}
	const palette *c = light ? &day : &dusk;
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	cairo_t *cr = cairo_create(s);

	cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, 0, h * 0.62);
	stop(p, 0, c->sky[0], 1);
	stop(p, 0.52, c->sky[1], 1);
	stop(p, 1, c->sky[2], 1);
	cairo_set_source(cr, p);
	cairo_paint(cr);
	cairo_pattern_destroy(p);

	double sx = w * 0.30, sy = h * 0.45;
	p = cairo_pattern_create_radial(sx, sy, 0, sx, sy, h * 0.62);
	stop(p, 0, c->sun, 0.85);
	stop(p, 0.10, c->sun, 0.42);
	stop(p, 0.45, c->sun, 0.10);
	stop(p, 1, c->sun, 0);
	cairo_set_source(cr, p);
	cairo_paint(cr);
	cairo_pattern_destroy(p);

	for (int i = 0; i < RIDGES; i++) {
		double near = i / (RIDGES - 1.0), base = h * (0.60 + 0.42 * pow(near, 1.15)), size = h * (0.10 + 0.20 * near);
		rgb lit = mix(c->far_lit, c->near_lit, near), dark = mix(c->far_dark, c->near_dark, near);
		double top = base - size;
		cairo_new_path(cr);
		cairo_move_to(cr, 0, h);
		for (int x = 0; x <= w; x += 2)
			cairo_line_to(cr, x, base - size * ridge(i, (double)x / w));
		cairo_line_to(cr, w, h);
		cairo_close_path(cr);
		p = cairo_pattern_create_linear(0, top, 0, top + size * 2.1);
		stop(p, 0, lit, 1);
		stop(p, 1, dark, 1);
		cairo_set_source(cr, p);
		cairo_fill_preserve(cr);
		cairo_pattern_destroy(p);
		/* The side towards the light, and a thin bright crest. */
		p = cairo_pattern_create_radial(sx, top, 0, sx, top, w * 0.55);
		stop(p, 0, c->sun, 0.34 - 0.20 * near);
		stop(p, 1, c->sun, 0);
		fill(cr, p);
		for (int x = 0; x <= w; x += 2)
			(x ? cairo_line_to : cairo_move_to)(cr, x, base - size * ridge(i, (double)x / w));
		cairo_set_line_width(cr, h / 1080.0 * 1.6);
		cairo_set_source_rgba(cr, c->sun.r, c->sun.g, c->sun.b, 0.30 - 0.16 * near);
		cairo_stroke(cr);
	}

	/* Darker towards the edges, where the menu bar and the dock are. */
	p = cairo_pattern_create_linear(0, 0, 0, h);
	stop(p, 0, c->near_dark, light ? 0.10 : 0.34);
	stop(p, 0.14, c->near_dark, 0);
	stop(p, 0.80, c->near_dark, 0);
	stop(p, 1, c->near_dark, light ? 0.16 : 0.40);
	cairo_set_source(cr, p);
	cairo_paint(cr);
	cairo_pattern_destroy(p);

	/* Dither: 8-bit gradients this smooth show bands otherwise. */
	cairo_surface_flush(s);
	unsigned char *d = cairo_image_surface_get_data(s);
	int stride = cairo_image_surface_get_stride(s);
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++) {
			int n = (int)(hash(i & 63, j & 63) * 3) - 1;
			for (int k = 0; k < 3; k++) {
				unsigned char *q = d + (size_t)j * stride + i * 4 + k;
				int v = *q + n;
				*q = v < 0 ? 0 : v > 255 ? 255 : v;
			}
		}
	cairo_surface_mark_dirty(s);
	cairo_status_t st = cairo_surface_write_to_png(s, argv[3]);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	if (st) {
		fprintf(stderr, "dunes: %s: %s\n", argv[3], cairo_status_to_string(st));
		return 1;
	}
	return 0;
}
