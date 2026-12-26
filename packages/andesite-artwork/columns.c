/*
 * columns: draws the Andesite Linux wallpaper, a field of columnar jointed rock
 * at dusk. Everything is computed; the same arguments give the same picture.
 *
 *   columns WIDTH HEIGHT OUT.png [dim|light]
 *
 * "dim" darkens the picture for use behind boot menus and lock screens, "light"
 * draws the same rocks in the morning.
 */
#include <cairo.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { double r, g, b; } rgb;

/* Dusk; "light" switches to a bright morning haze. */
static rgb sky_top  = {0.055, 0.067, 0.090};
static rgb sky_low  = {0.165, 0.180, 0.220};
static rgb rock     = {0.300, 0.335, 0.395};
static rgb ember    = {0.941, 0.533, 0.243};
static double floor_shade = 0.22;   /* how dark the sides get towards the ground */

static rgb mix(rgb a, rgb b, double t)
{
	return (rgb){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

static rgb scale(rgb a, double k) { return (rgb){a.r * k, a.g * k, a.b * k}; }
static double clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
static double smooth(double t) { t = clamp(t, 0, 1); return t * t * (3 - 2 * t); }

static double hash(int x, int y, uint32_t seed)
{
	uint32_t h = seed ^ (uint32_t)x * 0x8da6b343u ^ (uint32_t)y * 0xd8163841u;
	h ^= h >> 15; h *= 0x2c1b3c6du;
	h ^= h >> 12; h *= 0x297a2d39u;
	h ^= h >> 15;
	return h / 4294967295.0;
}

static double noise(double x, double y, uint32_t seed)
{
	int ix = (int)floor(x), iy = (int)floor(y);
	double fx = smooth(x - ix), fy = smooth(y - iy);
	double a = hash(ix, iy, seed), b = hash(ix + 1, iy, seed);
	double c = hash(ix, iy + 1, seed), d = hash(ix + 1, iy + 1, seed);
	return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
}

static void stop(cairo_pattern_t *p, double at, rgb c, double a)
{
	cairo_pattern_add_color_stop_rgba(p, at, c.r, c.g, c.b, a);
}

/* One column: a regular hexagon seen from above at a slant, and its three visible sides. */
static void column(cairo_t *cr, double x, double y, double size, double depth, double tone,
                   double glow, double fog)
{
	const double squash = 0.52;
	double px[6], py[6];
	for (int i = 0; i < 6; i++) {
		double a = M_PI / 3 * i;
		px[i] = x + size * cos(a);
		py[i] = y + size * squash * sin(a);
	}
	/* Vertices 0, 1, 2, 3 run along the front from right to left. */
	static const double shade[3] = {0.36, 0.50, 0.68};
	for (int f = 0; f < 3; f++) {
		rgb c = scale(rock, shade[f] * tone);
		rgb top = mix(mix(c, ember, glow * 0.40), sky_low, fog);
		rgb low = mix(scale(c, floor_shade), sky_top, fog * 0.6);
		cairo_pattern_t *p = cairo_pattern_create_linear(0, y, 0, y + depth);
		stop(p, 0, top, 1);
		stop(p, 0.45, mix(top, low, 0.72), 1);
		stop(p, 1, low, 1);
		cairo_move_to(cr, px[f], py[f]);
		cairo_line_to(cr, px[f + 1], py[f + 1]);
		cairo_line_to(cr, px[f + 1], py[f + 1] + depth);
		cairo_line_to(cr, px[f], py[f] + depth);
		cairo_close_path(cr);
		cairo_set_source(cr, p);
		cairo_fill_preserve(cr);
		cairo_set_line_width(cr, size * 0.012);
		cairo_stroke(cr);
		cairo_pattern_destroy(p);
	}
	/* Top face, lit from the upper left. */
	rgb t = scale(rock, tone);
	rgb lit = mix(mix(scale(t, 1.16), ember, glow), sky_low, fog);
	rgb drk = mix(mix(scale(t, 0.84), ember, glow * 0.80), sky_low, fog);
	cairo_pattern_t *p = cairo_pattern_create_linear(px[3], y - size * squash, px[0], y + size * squash);
	stop(p, 0, lit, 1);
	stop(p, 1, drk, 1);
	cairo_move_to(cr, px[0], py[0]);
	for (int i = 1; i < 6; i++)
		cairo_line_to(cr, px[i], py[i]);
	cairo_close_path(cr);
	cairo_set_source(cr, p);
	cairo_fill(cr);
	cairo_pattern_destroy(p);

	/* Weathered edge: a thin highlight on the front rim. */
	rgb e = mix(mix(scale(t, 1.55), ember, glow * 0.6), sky_low, fog);
	cairo_move_to(cr, px[0], py[0]);
	for (int i = 1; i < 4; i++)
		cairo_line_to(cr, px[i], py[i]);
	cairo_set_line_width(cr, size * 0.022);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	cairo_set_source_rgba(cr, e.r, e.g, e.b, 0.75);
	cairo_stroke(cr);
}

int main(int argc, char **argv)
{
	int dim = argc == 5 && !strcmp(argv[4], "dim"), light = argc == 5 && !strcmp(argv[4], "light");
	if (argc < 4 || argc > 5 || (argc == 5 && !dim && !light)) {
		fprintf(stderr, "usage: columns WIDTH HEIGHT OUT.png [dim|light]\n");
		return 2;
	}
	if (light) {
		sky_top = (rgb){0.780, 0.835, 0.890};
		sky_low = (rgb){0.930, 0.925, 0.915};
		rock = (rgb){0.690, 0.730, 0.780};
		ember = (rgb){1.000, 0.700, 0.440};
		floor_shade = 0.55;
	}
	int w = atoi(argv[1]), h = atoi(argv[2]);
	if (w < 16 || h < 16 || w > 16384 || h > 16384) {
		fprintf(stderr, "columns: size out of range\n");
		return 2;
	}
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
	cairo_t *cr = cairo_create(s);
	double u = h / 1080.0, horizon = h * 0.34;

	cairo_pattern_t *p = cairo_pattern_create_linear(0, 0, 0, h * 0.55);
	stop(p, 0, sky_top, 1);
	stop(p, 1, sky_low, 1);
	cairo_set_source(cr, p);
	cairo_paint(cr);
	cairo_pattern_destroy(p);

	/* The last light, low and off centre. */
	double gx = w * 0.69, gy = horizon + 70 * u;
	p = cairo_pattern_create_radial(gx, gy, 0, gx, gy, h * 0.80);
	stop(p, 0.00, ember, 0.62);
	stop(p, 0.18, ember, 0.34);
	stop(p, 0.50, ember, 0.09);
	stop(p, 1.00, ember, 0.0);
	cairo_save(cr);
	cairo_translate(cr, 0, gy);
	cairo_scale(cr, 1, 0.55);
	cairo_translate(cr, 0, -gy);
	cairo_set_source(cr, p);
	cairo_paint(cr);
	cairo_restore(cr);
	cairo_pattern_destroy(p);

	/* Rows of columns from back to front; the size grows towards the viewer. */
	double y = horizon;
	for (int row = 0; y < h * 1.45; row++) {
		double near = clamp((y - horizon) / (h - horizon), 0, 1.4);
		double size = (15 + 88 * pow(near, 1.12)) * u;
		double fog = 0.80 * pow(1 - clamp(near * 1.15, 0, 1), 1.7);
		/* Odd columns of the same row sit half a step nearer, so draw them last. */
		for (int half = 0; half < 2; half++) {
			int n = (int)(w / (3 * size)) + 3;
			for (int i = -n; i <= n; i++) {
				double x = w * 0.5 + (3 * i + (half ? 1.5 : 0)) * size;
				double yy = y + (half ? size * 0.52 * 0.866 : 0);
				double wx = (x - w * 0.5) / size, side = fabs(x / w - 0.5) * 2;
				int id = i * 2 + half;
				double lump = noise(wx * 0.16 + 40, row * 0.33 + 9, 7);
				double rise = (lump * 2.1 + hash(id, row, 11) * 0.80) * size;
				rise += smooth((side - 0.42) / 0.58) * 2.9 * size * (0.55 + 0.45 * lump);
				double tone = 0.74 + 0.40 * hash(id, row, 23);
				double r = hash(id, row, 31), glow = 0;
				double dist = hypot((x - gx) / w, (yy - gy) / h);
				/* A few columns near the light catch it fully. */
				if (near > 0.03 && r > 0.93 && dist < 0.50)
					glow = 0.95 - dist * 0.55;
				glow = fmax(glow, 0.22 * exp(-dist * dist * 38));
				column(cr, x, yy - rise, size * 0.985, rise + size * 4, tone, glow, fog);
			}
		}
		y += size * 0.52 * 1.732;
	}

	/* Vignette: keeps the bar and window edges readable. */
	p = cairo_pattern_create_linear(0, 0, 0, h);
	stop(p, 0.00, sky_top, 0.35);
	stop(p, 0.22, sky_top, 0.0);
	stop(p, 0.62, sky_top, 0.0);
	stop(p, 1.00, sky_top, light ? 0.30 : 0.72);
	cairo_set_source(cr, p);
	cairo_paint(cr);
	cairo_pattern_destroy(p);
	if (dim) {
		cairo_set_source_rgba(cr, sky_top.r, sky_top.g, sky_top.b, 0.62);
		cairo_paint(cr);
	}

	/* Ordered dither: 8-bit gradients this dark show bands otherwise. */
	cairo_surface_flush(s);
	unsigned char *d = cairo_image_surface_get_data(s);
	int stride = cairo_image_surface_get_stride(s);
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++) {
			int n = (int)(hash(i & 63, j & 63, 97) * 3) - 1;
			for (int c = 0; c < 3; c++) {
				unsigned char *q = d + (size_t)j * stride + i * 4 + c;
				int v = *q + n;
				*q = v < 0 ? 0 : v > 255 ? 255 : v;
			}
		}
	cairo_surface_mark_dirty(s);

	cairo_status_t st = cairo_surface_write_to_png(s, argv[3]);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	if (st) {
		fprintf(stderr, "columns: %s: %s\n", argv[3], cairo_status_to_string(st));
		return 1;
	}
	return 0;
}
