/* Exercise the actual composed colors, including toolkit state overlays and the
 * shell's caption opacity. A solid ink sample avoids depending on font rasterization. */
#include "andesite.h"
#include <math.h>

static const char *shell_css;

static void ink(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    GdkRGBA fg;
    gtk_widget_get_color(GTK_WIDGET(area), &fg);
    gdk_cairo_set_source_rgba(cr, &fg);
    cairo_rectangle(cr, 0, 0, w / 2, h);
    cairo_fill(cr);
}

static GtkWidget *sample(void)
{
    GtkWidget *w = gtk_drawing_area_new();
    gtk_widget_set_size_request(w, 48, 12);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(w), ink, NULL, NULL);
    return w;
}

static gboolean tick(GtkWidget *w, GdkFrameClock *clock, gpointer data)
{
    return ++*(int *)data < 2;
}

static void settle(GtkWidget *win)
{
    int n = 0;
    guint id = gtk_widget_add_tick_callback(win, tick, &n, NULL);
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (n < 2 && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (n < 2)
        gtk_widget_remove_tick_callback(win, id);
    g_assert_cmpint(n, ==, 2);
}

static double luminance(const guint8 *p)
{
    double c[3];
    for (guint i = 0; i < 3; i++) {
        double v = p[i] / 255.;
        c[i] = v <= .04045 ? v / 12.92 : pow((v + .055) / 1.055, 2.4);
    }
    return .2126 * c[0] + .7152 * c[1] + .0722 * c[2];
}

static void check(GtkWidget *area, GtkWidget *box, const guint8 *pixels, gsize stride,
                  const char *which, const char *accent, const char *scheme, guint state)
{
    graphene_rect_t r;
    g_assert_true(gtk_widget_compute_bounds(area, box, &r));
    const guint8 *row = pixels + (gsize)(r.origin.y + r.size.height / 2) * stride;
    const guint8 *ink = row + 4 * (int)(r.origin.x + r.size.width / 4);
    const guint8 *bg = row + 4 * (int)(r.origin.x + r.size.width * .75);
    g_assert_cmpint(ink[3], ==, 255);
    g_assert_cmpint(bg[3], ==, 255);
    if (state == 0) {
        GdkRGBA swatch;
        g_assert_true(gdk_rgba_parse(&swatch, andesite_accent_hex()));
        g_assert_cmpint((int)lround(swatch.red * 255), ==, bg[0]);
        g_assert_cmpint((int)lround(swatch.green * 255), ==, bg[1]);
        g_assert_cmpint((int)lround(swatch.blue * 255), ==, bg[2]);
    }
    double a = luminance(ink), b = luminance(bg);
    double contrast = (MAX(a, b) + .05) / (MIN(a, b) + .05);
    if (contrast < 4.5)
        g_test_message("%s %s/%s state %u: %.3f:1", which, scheme, accent, state, contrast);
    g_assert_cmpfloat(contrast, >=, 4.5);
}

static void controls(void)
{
    GSettings *s = andesite_settings();
    g_assert_true(g_settings_set_boolean(s, "animations", FALSE));
    andesite_init();
    g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
    gtk_css_provider_load_from_path(css, shell_css);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    GtkWidget *win = gtk_window_new(), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_window_set_child(GTK_WINDOW(win), box);
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    GtkWidget *button = gtk_toggle_button_new(), *label = sample();
    gtk_widget_add_css_class(button, "suggested-action");
    gtk_button_set_child(GTK_BUTTON(button), label);
    gtk_box_append(GTK_BOX(box), button);
    GtkWidget *tile = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *toggle = gtk_toggle_button_new(), *caption = sample();
    gtk_widget_add_css_class(tile, "quick-tile");
    gtk_widget_add_css_class(tile, "on");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(toggle), TRUE);
    gtk_widget_add_css_class(caption, "caption");
    gtk_widget_add_css_class(caption, "state");
    gtk_button_set_child(GTK_BUTTON(toggle), caption);
    gtk_box_append(GTK_BOX(tile), toggle);
    gtk_box_append(GTK_BOX(box), tile);
    gtk_window_present(GTK_WINDOW(win));
    g_autoptr(GdkPaintable) paint = gtk_widget_paintable_new(box);

    /* Query the schema's real accent nicks; no source-text parser or duplicated color table. */
    g_autoptr(GSettingsSchema) schema = NULL;
    g_object_get(s, "settings-schema", &schema, NULL);
    g_autoptr(GSettingsSchemaKey) key = g_settings_schema_get_key(schema, "accent");
    g_autoptr(GVariant) range = g_settings_schema_key_get_range(key);
    g_autoptr(GVariant) values = NULL;
    g_variant_get(range, "(&sv)", NULL, &values);
    g_auto(GStrv) accents = g_variant_dup_strv(values, NULL);
    g_assert_cmpuint(g_strv_length(accents), >, 0);
    for (int d = 0; d < 2; d++) {
        const char *scheme = d ? "dark" : "light";
        g_assert_true(g_settings_set_string(s, "color-scheme", scheme));
        for (guint i = 0; accents[i]; i++) {
            g_assert_true(g_settings_set_string(s, "accent", accents[i]));
            for (guint st = 0; st < 8; st++) {
                guint interaction = st % 4; /* resting, hovered, pressed, keyboard-activating */
                GtkStateFlags flags = interaction == 1 || interaction == 2 ? GTK_STATE_FLAG_PRELIGHT : GTK_STATE_FLAG_NORMAL;
                if (interaction == 2)
                    flags |= GTK_STATE_FLAG_ACTIVE;
                gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(button), st >= 4);
                if (interaction == 3)
                    gtk_widget_add_css_class(button, "keyboard-activating");
                else
                    gtk_widget_remove_css_class(button, "keyboard-activating");
                gtk_widget_unset_state_flags(button, GTK_STATE_FLAG_PRELIGHT | GTK_STATE_FLAG_ACTIVE);
                gtk_widget_unset_state_flags(toggle, GTK_STATE_FLAG_PRELIGHT | GTK_STATE_FLAG_ACTIVE);
                gtk_widget_set_state_flags(button, flags, FALSE);
                gtk_widget_set_state_flags(toggle, flags, FALSE);
                settle(win);
                g_autoptr(GtkSnapshot) snap = gtk_snapshot_new();
                gdk_paintable_snapshot(paint, GDK_SNAPSHOT(snap), gtk_widget_get_width(box), gtk_widget_get_height(box));
                g_autoptr(GskRenderNode) node = gtk_snapshot_to_node(snap);
                g_assert_nonnull(node);
                graphene_rect_t rect = GRAPHENE_RECT_INIT(0, 0, gtk_widget_get_width(box), gtk_widget_get_height(box));
                g_autoptr(GdkTexture) tex = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(win)), node, &rect);
                g_autoptr(GdkTextureDownloader) dl = gdk_texture_downloader_new(tex);
                gdk_texture_downloader_set_format(dl, GDK_MEMORY_R8G8B8A8);
                gsize stride;
                g_autoptr(GBytes) bytes = gdk_texture_downloader_download_bytes(dl, &stride);
                const guint8 *pixels = g_bytes_get_data(bytes, NULL);
                check(label, box, pixels, stride, "suggested action", accents[i], scheme, st);
                check(caption, box, pixels, stride, "quick tile caption", accents[i], scheme, st);
            }
        }
    }
    gtk_window_destroy(GTK_WINDOW(win));
    gtk_style_context_remove_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_assert_cmpint(argc, ==, 2);
    shell_css = argv[1];
    gtk_init();
    g_test_add_func("/style/rendered-accent-controls", controls);
    return g_test_run();
}
