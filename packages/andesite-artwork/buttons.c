/*
 * buttons: draws the title bar buttons of the labwc theme.
 *
 *   buttons OUTPUT-DIRECTORY RRGGBB-ACTIVE RRGGBB-INACTIVE          signs in these colours
 *   buttons OUTPUT-DIRECTORY RRGGBB-ACTIVE RRGGBB-INACTIVE lights   coloured lights; the sign shows under
 *                                       the pointer. INACTIVE is the lights' colour without the focus.
 */
#include <cairo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SIZE = 64 };

static void iconify(cairo_t *c) { cairo_move_to(c, 21, 41); cairo_line_to(c, 43, 41); }
static void max(cairo_t *c) { cairo_rectangle(c, 22, 22, 20, 20); }
static void closex(cairo_t *c)
{
	cairo_move_to(c, 22, 22); cairo_line_to(c, 42, 42);
	cairo_move_to(c, 42, 22); cairo_line_to(c, 22, 42);
}
static void restore(cairo_t *c)
{
	cairo_rectangle(c, 20, 26, 17, 17);
	cairo_move_to(c, 26, 21); cairo_line_to(c, 43, 21); cairo_line_to(c, 43, 38);
}
static void menu(cairo_t *c)
{
	for (int y = 24; y <= 40; y += 8) {
		cairo_move_to(c, 22, y);
		cairo_line_to(c, 42, y);
	}
}

static const struct { const char *name; void (*draw)(cairo_t *); unsigned light; } buttons[] = {
	{"iconify", iconify, 0xf3b93c}, {"max", max, 0x4cbf56}, {"max_toggled", restore, 0x4cbf56}, {"close", closex, 0xf4625a}, {"menu", menu, 0}};

static void color(cairo_t *c, unsigned long rgb, double alpha)
{
	cairo_set_source_rgba(c, (rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0, alpha);
}

/* The same as in src/shell/data/style/dock.css: 14 of 22 pixels. */
static int lights(const char *dir, unsigned long inactive)
{
	for (int state = 0; state < 2; state++)
		for (int hover = 0; hover < 2; hover++)
			for (size_t i = 0; i < sizeof buttons / sizeof *buttons; i++) {
				if (!buttons[i].light)
					continue;
				char path[4096];
				snprintf(path, sizeof path, "%s/%s%s-%s.png", dir, buttons[i].name, hover ? "_hover" : "", state ? "inactive" : "active");
				cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, SIZE, SIZE);
				cairo_t *c = cairo_create(s);
				double r = SIZE * 7 / 22.0;
				cairo_arc(c, SIZE / 2.0, SIZE / 2.0, r, 0, 2 * M_PI);
				color(c, state && !hover ? inactive : buttons[i].light, 1);
				cairo_fill_preserve(c);
				cairo_arc_negative(c, SIZE / 2.0, SIZE / 2.0, r - SIZE / 22.0, 2 * M_PI, 0);
				color(c, 0, 0.14);
				cairo_fill(c);
				if (hover) {
					cairo_translate(c, SIZE / 2.0, SIZE / 2.0);
					cairo_scale(c, 0.72, 0.72);
					cairo_translate(c, -SIZE / 2.0, -SIZE / 2.0);
					cairo_set_line_width(c, 5);
					cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
					cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
					color(c, 0, 0.62);
					cairo_new_path(c);
					if (buttons[i].draw == iconify) {
						cairo_move_to(c, 21, 32);
						cairo_line_to(c, 43, 32);
					} else {
						buttons[i].draw(c);
					}
					cairo_stroke(c);
				}
				cairo_destroy(c);
				cairo_status_t st = cairo_surface_write_to_png(s, path);
				cairo_surface_destroy(s);
				if (st) {
					fprintf(stderr, "buttons: %s: %s\n", path, cairo_status_to_string(st));
					return 1;
				}
			}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 5 && !strcmp(argv[4], "lights"))
		return lights(argv[1], strtoul(argv[3], NULL, 16));
	if (argc != 4) {
		fprintf(stderr, "usage: buttons OUTPUT-DIRECTORY RRGGBB-ACTIVE RRGGBB-INACTIVE [lights]\n");
		return 2;
	}
	for (int state = 0; state < 2; state++) {
		unsigned long rgb = strtoul(argv[2 + state], NULL, 16);
		for (size_t i = 0; i < sizeof buttons / sizeof *buttons; i++) {
			char path[4096];
			snprintf(path, sizeof path, "%s/%s-%s.png", argv[1], buttons[i].name, state ? "inactive" : "active");
			cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, SIZE, SIZE);
			cairo_t *c = cairo_create(s);
			cairo_set_line_width(c, 3.6);
			cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
			cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
			color(c, rgb, 1);
			buttons[i].draw(c);
			cairo_stroke(c);
			cairo_destroy(c);
			cairo_status_t st = cairo_surface_write_to_png(s, path);
			cairo_surface_destroy(s);
			if (st) {
				fprintf(stderr, "buttons: %s: %s\n", path, cairo_status_to_string(st));
				return 1;
			}
		}
	}
	return 0;
}
