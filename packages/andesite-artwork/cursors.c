/*
 * cursors: draws the Andesite cursor theme and writes it in Xcursor format.
 *
 *   cursors OUTPUT-DIRECTORY
 *
 * Every shape is a path on a 24 unit grid, stroked with a light outline and
 * filled dark, so that it stays visible on any background.
 */
#include <cairo.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const int sizes[] = {24, 32, 48, 64};
enum { NSIZES = 4, FRAMES = 12 };

#define DARK  0.078, 0.090, 0.110
#define LIGHT 0.925, 0.941, 0.965
#define EMBER 0.941, 0.533, 0.243

static void paint(cairo_t *c)
{
	cairo_path_t *p = cairo_copy_path(c);
	cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
	cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
	cairo_set_source_rgb(c, LIGHT);
	cairo_set_line_width(c, 2.6);
	cairo_stroke(c);
	cairo_append_path(c, p);
	cairo_set_source_rgb(c, DARK);
	cairo_fill(c);
	cairo_path_destroy(p);
}

/* Open strokes: a light line with a dark core. */
static void lines(cairo_t *c, double w)
{
	cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
	cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
	cairo_set_source_rgb(c, LIGHT);
	cairo_set_line_width(c, w + 2.4);
	cairo_stroke_preserve(c);
	cairo_set_source_rgb(c, DARK);
	cairo_set_line_width(c, w);
	cairo_stroke(c);
}

static void arrow(cairo_t *c)
{
	cairo_move_to(c, 4, 3);
	cairo_line_to(c, 4, 18.6);
	cairo_line_to(c, 8.1, 14.9);
	cairo_line_to(c, 10.8, 21);
	cairo_line_to(c, 13.6, 19.8);
	cairo_line_to(c, 10.9, 13.8);
	cairo_line_to(c, 16.2, 13.6);
	cairo_close_path(c);
	paint(c);
}

static void bar(cairo_t *c, double x, double y, double w, double h)
{
	double r = w / 2;
	cairo_new_sub_path(c);
	cairo_arc(c, x + r, y + r, r, M_PI, 0);
	cairo_arc(c, x + r, y + h - r, r, 0, M_PI);
	cairo_close_path(c);
}

static void hand(cairo_t *c, const double top[4], double thumb)
{
	/* Four fingers, a thumb and the palm, painted as one silhouette. */
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < 4; i++)
			bar(c, 7.0 + i * 2.75, top[i], 2.75, 18 - top[i]);
		cairo_move_to(c, 7, 13);
		cairo_line_to(c, 18, 13);
		cairo_line_to(c, 18, 16.5);
		cairo_curve_to(c, 18, 19.5, 16, 21.5, 13, 21.5);
		cairo_curve_to(c, 10, 21.5, 8.6, 20.5, 7.4, 18.5);
		cairo_line_to(c, thumb, 14.6);
		cairo_curve_to(c, thumb - 0.6, 13, thumb + 1.6, 12, 7, 14.2);
		cairo_close_path(c);
		if (pass == 0) {
			cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
			cairo_set_source_rgb(c, LIGHT);
			cairo_set_line_width(c, 2.6);
			cairo_stroke(c);
		} else {
			cairo_set_fill_rule(c, CAIRO_FILL_RULE_WINDING);
			cairo_set_source_rgb(c, DARK);
			cairo_fill(c);
		}
	}
	/* Gaps between the fingers. */
	cairo_set_source_rgba(c, LIGHT, 0.55);
	cairo_set_line_width(c, 0.6);
	for (int i = 1; i < 4; i++) {
		double y = top[i] > top[i - 1] ? top[i] : top[i - 1];
		cairo_move_to(c, 7.0 + i * 2.75, y + 1.8);
		cairo_line_to(c, 7.0 + i * 2.75, 13.5);
	}
	cairo_stroke(c);
}

static void two_way(cairo_t *c, double angle)
{
	cairo_translate(c, 12, 12);
	cairo_rotate(c, angle);
	cairo_move_to(c, -9.5, 0);
	cairo_line_to(c, -4.8, -4.6);
	cairo_line_to(c, -4.8, -1.3);
	cairo_line_to(c, 4.8, -1.3);
	cairo_line_to(c, 4.8, -4.6);
	cairo_line_to(c, 9.5, 0);
	cairo_line_to(c, 4.8, 4.6);
	cairo_line_to(c, 4.8, 1.3);
	cairo_line_to(c, -4.8, 1.3);
	cairo_line_to(c, -4.8, 4.6);
	cairo_close_path(c);
	paint(c);
}

/* Busy: a hexagon with a glowing edge that travels round it. */
static void spinner(cairo_t *c, double x, double y, double r, int frame)
{
	for (int i = 0; i <= 6; i++) {
		double a = M_PI / 3 * i;
		if (i == 0) cairo_move_to(c, x + r * cos(a), y + r * sin(a));
		else cairo_line_to(c, x + r * cos(a), y + r * sin(a));
	}
	cairo_close_path(c);
	lines(c, r * 0.32);
	double t = frame * 6.0 / FRAMES;
	cairo_set_source_rgb(c, EMBER);
	cairo_set_line_width(c, r * 0.32);
	for (int s = 0; s <= 6; s++) {
		double u = t + s * 0.25;
		int e = (int)u;
		double f = u - e, a = M_PI / 3 * e, b = a + M_PI / 3;
		double px = x + r * (cos(a) * (1 - f) + cos(b) * f), py = y + r * (sin(a) * (1 - f) + sin(b) * f);
		if (s == 0) cairo_move_to(c, px, py);
		else {
			if ((int)(u - 0.25) != e)
				cairo_line_to(c, x + r * cos(a), y + r * sin(a));
			cairo_line_to(c, px, py);
		}
	}
	cairo_stroke(c);
}

static void d_default(cairo_t *c, int f) { (void)f; arrow(c); }
static void d_pointer(cairo_t *c, int f) { (void)f; hand(c, (double[]){2.5, 8, 8.6, 9.6}, 3.6); }
static void d_grab(cairo_t *c, int f) { (void)f; hand(c, (double[]){4.6, 3, 3.6, 5.6}, 3.2); }
static void d_grabbing(cairo_t *c, int f) { (void)f; hand(c, (double[]){9.4, 8.8, 9.2, 10}, 5.0); }
static void d_ew(cairo_t *c, int f) { (void)f; two_way(c, 0); }
static void d_ns(cairo_t *c, int f) { (void)f; two_way(c, M_PI / 2); }
static void d_nwse(cairo_t *c, int f) { (void)f; two_way(c, M_PI / 4); }
static void d_nesw(cairo_t *c, int f) { (void)f; two_way(c, -M_PI / 4); }

static void d_text(cairo_t *c, int f)
{
	(void)f;
	cairo_move_to(c, 8.5, 4);
	cairo_curve_to(c, 10.5, 4, 12, 4.6, 12, 6);
	cairo_curve_to(c, 12, 4.6, 13.5, 4, 15.5, 4);
	cairo_move_to(c, 12, 6);
	cairo_line_to(c, 12, 18);
	cairo_curve_to(c, 12, 19.4, 10.5, 20, 8.5, 20);
	cairo_move_to(c, 12, 18);
	cairo_curve_to(c, 12, 19.4, 13.5, 20, 15.5, 20);
	lines(c, 1.3);
}

static void d_crosshair(cairo_t *c, int f)
{
	(void)f;
	cairo_move_to(c, 12, 3); cairo_line_to(c, 12, 9.5);
	cairo_move_to(c, 12, 14.5); cairo_line_to(c, 12, 21);
	cairo_move_to(c, 3, 12); cairo_line_to(c, 9.5, 12);
	cairo_move_to(c, 14.5, 12); cairo_line_to(c, 21, 12);
	lines(c, 1.4);
	cairo_arc(c, 12, 12, 0.9, 0, 2 * M_PI);
	cairo_set_source_rgb(c, EMBER);
	cairo_fill(c);
}

static void d_move(cairo_t *c, int f)
{
	(void)f;
	cairo_translate(c, 12, 12);
	for (int i = 0; i < 4; i++) {
		if (i == 0) cairo_move_to(c, 1.2, -1.2);
		else cairo_line_to(c, 1.2, -1.2);
		cairo_line_to(c, 1.2, -5.6);
		cairo_line_to(c, 3.8, -5.6);
		cairo_line_to(c, 0, -9.6);
		cairo_line_to(c, -3.8, -5.6);
		cairo_line_to(c, -1.2, -5.6);
		cairo_line_to(c, -1.2, -1.2);
		cairo_rotate(c, -M_PI / 2);
	}
	cairo_close_path(c);
	paint(c);
}

static void d_denied(cairo_t *c, int f)
{
	(void)f;
	cairo_arc(c, 12, 12, 7.2, M_PI * 0.75, M_PI * 2.75);
	cairo_move_to(c, 12 + 7.2 * cos(M_PI * 0.75), 12 + 7.2 * sin(M_PI * 0.75));
	cairo_line_to(c, 12 - 7.2 * cos(M_PI * 0.75), 12 - 7.2 * sin(M_PI * 0.75));
	lines(c, 2.4);
}

static void zoom(cairo_t *c, int plus)
{
	cairo_move_to(c, 15, 15); cairo_line_to(c, 20, 20);
	lines(c, 2.4);
	cairo_arc(c, 10.5, 10.5, 6, 0, 2 * M_PI);
	lines(c, 1.6);
	cairo_move_to(c, 8, 10.5); cairo_line_to(c, 13, 10.5);
	if (plus) { cairo_move_to(c, 10.5, 8); cairo_line_to(c, 10.5, 13); }
	lines(c, 1.2);
}
static void d_zoom_in(cairo_t *c, int f) { (void)f; zoom(c, 1); }
static void d_zoom_out(cairo_t *c, int f) { (void)f; zoom(c, 0); }
static void d_wait(cairo_t *c, int f) { spinner(c, 12, 12, 7.5, f); }
static void d_progress(cairo_t *c, int f) { arrow(c); spinner(c, 18.6, 6.4, 3.4, f); }

static const struct {
	const char *name;
	void (*draw)(cairo_t *, int);
	int hx, hy, frames;
	const char *links; /* other names, separated by spaces */
} cursors[] = {
	{"default", d_default, 4, 3, 1, "left_ptr arrow top_left_arrow context-menu help question_arrow copy alias dnd-ask"},
	{"pointer", d_pointer, 8, 3, 1, "hand1 hand2 pointing_hand"},
	{"text", d_text, 12, 12, 1, "xterm ibeam vertical-text"},
	{"crosshair", d_crosshair, 12, 12, 1, "cross tcross cell plus"},
	{"move", d_move, 12, 12, 1, "all-scroll fleur size_all all-resize dnd-move"},
	{"grab", d_grab, 12, 12, 1, "openhand"},
	{"grabbing", d_grabbing, 12, 13, 1, "closedhand"},
	{"ew-resize", d_ew, 12, 12, 1, "e-resize w-resize col-resize sb_h_double_arrow h_double_arrow left_side right_side size_hor"},
	{"ns-resize", d_ns, 12, 12, 1, "n-resize s-resize row-resize sb_v_double_arrow v_double_arrow top_side bottom_side size_ver"},
	{"nwse-resize", d_nwse, 12, 12, 1, "nw-resize se-resize top_left_corner bottom_right_corner size_fdiag"},
	{"nesw-resize", d_nesw, 12, 12, 1, "ne-resize sw-resize top_right_corner bottom_left_corner size_bdiag"},
	{"not-allowed", d_denied, 12, 12, 1, "no-drop crossed_circle forbidden dnd-no-drop"},
	{"wait", d_wait, 12, 12, FRAMES, "watch"},
	{"progress", d_progress, 4, 3, FRAMES, "left_ptr_watch half-busy"},
	{"zoom-in", d_zoom_in, 10, 10, 1, ""},
	{"zoom-out", d_zoom_out, 10, 10, 1, ""},
};

static void put(FILE *f, uint32_t v)
{
	unsigned char b[4] = {v, v >> 8, v >> 16, v >> 24};
	fwrite(b, 1, 4, f);
}

static int fail(const char *what)
{
	fprintf(stderr, "cursors: %s: %s\n", what, strerror(errno));
	return 1;
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: cursors OUTPUT-DIRECTORY\n");
		return 2;
	}
	if (chdir(argv[1]))
		return fail(argv[1]);
	for (size_t i = 0; i < sizeof cursors / sizeof *cursors; i++) {
		FILE *f = fopen(cursors[i].name, "wb");
		if (!f)
			return fail(cursors[i].name);
		int n = NSIZES * cursors[i].frames;
		uint32_t at = 16 + 12 * n;
		fwrite("Xcur", 1, 4, f);
		put(f, 16), put(f, 0x10000), put(f, n);
		for (int s = 0; s < NSIZES; s++)
			for (int k = 0; k < cursors[i].frames; k++) {
				put(f, 0xfffd0002), put(f, sizes[s]), put(f, at);
				at += 36 + 4 * sizes[s] * sizes[s];
			}
		for (int s = 0; s < NSIZES; s++)
			for (int k = 0; k < cursors[i].frames; k++) {
				int z = sizes[s];
				double u = z / 24.0;
				cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, z, z);
				cairo_t *c = cairo_create(img);
				cairo_scale(c, u, u);
				cursors[i].draw(c, k);
				cairo_destroy(c);
				cairo_surface_flush(img);
				put(f, 36), put(f, 0xfffd0002), put(f, z), put(f, 1), put(f, z), put(f, z);
				put(f, (uint32_t)(cursors[i].hx * u)), put(f, (uint32_t)(cursors[i].hy * u)), put(f, 60);
				const unsigned char *d = cairo_image_surface_get_data(img);
				int stride = cairo_image_surface_get_stride(img);
				for (int y = 0; y < z; y++)
					for (int x = 0; x < z; x++) {
						uint32_t v;
						memcpy(&v, d + y * stride + x * 4, 4);
						put(f, v);
					}
				if (k == 0 && z == 64 && getenv("CURSOR_PREVIEW")) {
					char name[96];
					snprintf(name, sizeof name, "%s.png", cursors[i].name);
					cairo_surface_write_to_png(img, name);
				}
				cairo_surface_destroy(img);
			}
		if (fclose(f))
			return fail(cursors[i].name);
		char links[256];
		snprintf(links, sizeof links, "%s", cursors[i].links);
		for (char *l = strtok(links, " "); l; l = strtok(NULL, " "))
			if (symlink(cursors[i].name, l) && errno != EEXIST)
				return fail(l);
	}
	return 0;
}
