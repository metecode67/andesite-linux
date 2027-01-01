#include "settings.h"
#include "wallpaper-preview.h"
#include <string.h>

/* --- Taskbar, or menu bar and dock ----------------------------------------- */

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 1.5 * G_PI);
    cairo_close_path(cr);
}

static void draw_style(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    gboolean dock = g_str_equal(data, "dock"), dark = adw_style_manager_get_dark(adw_style_manager_get_default());
    static const double lights[][3] = { { 0.957, 0.384, 0.353 }, { 0.953, 0.725, 0.235 }, { 0.298, 0.749, 0.337 } };
    double bg = dark ? 0.17 : 0.98, bar = dark ? 0.12 : 0.93, text = dark ? 0.85 : 0.25;
    GdkRGBA accent;
    gdk_rgba_parse(&accent, andesite_accent_hex());
    cairo_pattern_t *sky = cairo_pattern_create_linear(0, 0, 0, h);
    if (dock) {
        cairo_pattern_add_color_stop_rgb(sky, 0, dark ? 0.14 : 0.48, dark ? 0.12 : 0.68, dark ? 0.26 : 0.90);
        cairo_pattern_add_color_stop_rgb(sky, 1, dark ? 0.62 : 0.97, dark ? 0.32 : 0.80, dark ? 0.36 : 0.68);
    } else {
        cairo_pattern_add_color_stop_rgb(sky, 0, dark ? 0.12 : 0.80, dark ? 0.14 : 0.85, dark ? 0.18 : 0.90);
        cairo_pattern_add_color_stop_rgb(sky, 1, dark ? 0.26 : 0.66, dark ? 0.28 : 0.70, dark ? 0.33 : 0.76);
    }
    cairo_set_source(cr, sky);
    cairo_paint(cr);
    cairo_pattern_destroy(sky);

    /* a window */
    double x = w * 0.20, y = h * 0.21, ww = w * 0.60, wh = h * 0.50;
    rounded(cr, x, y, ww, wh, 6);
    cairo_set_source_rgb(cr, bg, bg, bg * 1.01);
    cairo_fill(cr);
    for (int i = 0; i < 3; i++) {
        cairo_arc(cr, dock ? x + 9 + i * 8 : x + ww - 9 - i * 8, y + 9, 2.6, 0, 2 * G_PI);
        if (dock) cairo_set_source_rgb(cr, lights[i][0], lights[i][1], lights[i][2]);
        else cairo_set_source_rgba(cr, text, text, text, 0.6);
        cairo_fill(cr);
        rounded(cr, x + 10, y + 22 + i * 10, ww * (0.62 - i * 0.12), 4, 2);
        cairo_set_source_rgba(cr, text, text, text, 0.28);
        cairo_fill(cr);
    }

    /* the bars */
    double size = 8, step = 13, iw = 5 * step - 5, ix = (w - iw) / 2, iy = dock ? h - 17 : h - 11.5;
    if (dock) {
        cairo_rectangle(cr, 0, 0, w, 8);
        cairo_set_source_rgba(cr, bar, bar, bar, 0.88);
        cairo_fill(cr);
        rounded(cr, ix - 6, iy - 4, iw + 12, size + 8, 5);
    } else {
        cairo_rectangle(cr, 0, h - 15, w, 15);
    }
    cairo_set_source_rgba(cr, bar, bar, bar, dock ? 0.72 : 0.96);
    cairo_fill(cr);
    for (int i = 0; i < 5; i++) {
        rounded(cr, ix + i * step, iy, size, size, 2.2);
        if (i) cairo_set_source_rgba(cr, text, text, text, 0.62);
        else gdk_cairo_set_source_rgba(cr, &accent);
        cairo_fill(cr);
    }
    cairo_rectangle(cr, w - 26, dock ? 3 : h - 9, 19, 2.5);
    cairo_set_source_rgba(cr, text, text, text, 0.7);
    cairo_fill(cr);
}

/* --- Dark and light ------------------------------------------------------- */

static void draw_scheme(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    const char *nick = data;
    for (int half = 0; half < 2; half++) {
        gboolean dark = g_str_equal(nick, "dark") || (g_str_equal(nick, "auto") && half);
        double x0 = half ? w / 2.0 : 0;
        cairo_save(cr);
        cairo_rectangle(cr, x0, 0, w / 2.0, h);
        cairo_clip(cr);
        /* columns of rock, then a window on top */
        for (int i = 0; i < 9; i++) {
            double shade = (dark ? 0.12 : 0.70) + 0.03 * ((i * 5) % 7) / (dark ? 2 : 1);
            cairo_set_source_rgb(cr, shade, shade * 1.04, shade * 1.1);
            cairo_rectangle(cr, i * w / 9.0, 0, w / 9.0 + 1, h);
            cairo_fill(cr);
        }
        double bg = dark ? 0.11 : 0.97, fg = dark ? 0.35 : 0.75;
        cairo_set_source_rgb(cr, bg, bg * 1.02, bg * 1.03);
        cairo_rectangle(cr, w * 0.16, h * 0.2, w * 0.68, h * 0.55);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, fg, fg, fg * 1.05);
        for (int i = 0; i < 3; i++) {
            cairo_rectangle(cr, w * 0.22, h * (0.34 + i * 0.12), w * (0.5 - i * 0.1), h * 0.045);
            cairo_fill(cr);
        }
        GdkRGBA accent;
        gdk_rgba_parse(&accent, andesite_accent_hex());
        gdk_cairo_set_source_rgba(cr, &accent);
        cairo_rectangle(cr, w * 0.16, h * 0.2, w * 0.68, h * 0.05);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, bg, bg * 1.02, bg * 1.03);
        cairo_rectangle(cr, 0, h * 0.88, w, h * 0.12);
        cairo_fill(cr);
        cairo_restore(cr);
    }
}

static void on_choice(GtkButton *button, const char *nick)
{
    g_settings_set_string(andesite_settings(), g_object_get_data(G_OBJECT(button), "key"), nick);
}

static void mark_choice(GtkWidget *box)
{
    g_autofree char *now = g_settings_get_string(andesite_settings(), g_object_get_data(G_OBJECT(box), "key"));
    for (GtkWidget *b = gtk_widget_get_first_child(box); b; b = gtk_widget_get_next_sibling(b)) {
        GtkWidget *preview = g_object_get_data(G_OBJECT(b), "preview");
        andesite_option_mark(b, g_str_equal(g_object_get_data(G_OBJECT(b), "nick"), now), preview);
        gtk_widget_queue_draw(preview);
    }
}

/* A picture to choose `nick` for the setting `key`. */
static void add_choice(GtkWidget *box, const char *key, GtkDrawingAreaDrawFunc draw, const char *nick, const char *title)
{
    GtkWidget *button = andesite_option_new(title), *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), 170);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), 108);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw, (gpointer)nick, NULL);
    gtk_widget_add_css_class(area, "andesite-preview");
    gtk_widget_set_overflow(area, GTK_OVERFLOW_HIDDEN);
    gtk_box_append(GTK_BOX(inner), area);
    gtk_box_append(GTK_BOX(inner), gtk_label_new(title));
    gtk_button_set_child(GTK_BUTTON(button), inner);
    gtk_widget_add_css_class(button, "flat");
    g_object_set_data(G_OBJECT(button), "nick", (gpointer)nick);
    g_object_set_data(G_OBJECT(button), "preview", area);
    g_object_set_data(G_OBJECT(button), "key", (gpointer)key);
    g_signal_connect(button, "clicked", G_CALLBACK(on_choice), (gpointer)nick);
    gtk_box_append(GTK_BOX(box), button);
}

static GtkWidget *choices_new(const char *key)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_halign(box, GTK_ALIGN_CENTER);
    g_object_set_data(G_OBJECT(box), "key", (gpointer)key);
    return box;
}

/* The pictures show each other's settings too. */
static void on_shown_setting(GSettings *s, const char *key, GtkWidget *box)
{
    if (g_str_equal(key, "desktop-style") || g_str_equal(key, "color-scheme") || g_str_equal(key, "accent"))
        mark_choice(box);
}

static void choices_add(AdwPreferencesGroup *group, GtkWidget *box)
{
    g_signal_connect_object(andesite_settings(), "changed", G_CALLBACK(on_shown_setting), box, G_CONNECT_AFTER);
    mark_choice(box);
    adw_preferences_group_add(group, box);
}

/* --- Accent --------------------------------------------------------------- */

static const struct { const char *nick, *title, *color; } swatches[] = {
    { "ember", "Ember", "#d9691f" }, { "blue", "Blue", "#3a78c9" }, { "teal", "Teal", "#1f8a91" }, { "green", "Green", "#4a8b3b" },
    { "yellow", "Yellow", "#a87a10" }, { "red", "Red", "#cf4452" }, { "pink", "Pink", "#c44f8c" }, { "purple", "Purple", "#8659bd" },
    { "slate", "Slate", "#62708a" },
};

static void on_accent(GtkButton *button, const char *nick) { g_settings_set_string(andesite_settings(), "accent", nick); }

static void mark_accent(GtkWidget *box)
{
    g_autofree char *now = g_settings_get_string(andesite_settings(), "accent");
    int i = 0;
    for (GtkWidget *b = gtk_widget_get_first_child(box); b; b = gtk_widget_get_next_sibling(b), i++)
        andesite_option_mark(b, g_str_equal(swatches[i].nick, now), NULL);
}

static GtkWidget *accent_row(void)
{
    GtkWidget *row = adw_action_row_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    g_autoptr(GString) css = g_string_new(NULL);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Accent color");
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    for (guint i = 0; i < G_N_ELEMENTS(swatches); i++) {
        GtkWidget *button = andesite_option_new(swatches[i].title);
        g_autofree char *name = g_strdup_printf("swatch-%s", swatches[i].nick);
        gtk_widget_add_css_class(button, "accent-swatch");
        gtk_widget_set_name(button, name);
        gtk_widget_set_tooltip_text(button, swatches[i].title);
        g_signal_connect(button, "clicked", G_CALLBACK(on_accent), (gpointer)swatches[i].nick);
        g_string_append_printf(css, "#%s { background: %s; }\n", name, swatches[i].color);
        gtk_box_append(GTK_BOX(box), button);
    }
    g_autoptr(GtkCssProvider) provider = gtk_css_provider_new();
    gtk_css_provider_load_from_string(provider, css->str);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), box);
    g_signal_connect_object(andesite_settings(), "changed::accent", G_CALLBACK(mark_accent), box, G_CONNECT_SWAPPED);
    mark_accent(box);
    return row;
}

/* --- Wallpaper ------------------------------------------------------------ */

static void on_wallpaper(GtkButton *button, const char *path) { g_settings_set_string(andesite_settings(), "wallpaper", path); }

static void mark_wallpaper(GtkWidget *flow)
{
    g_autofree char *now = g_settings_get_string(andesite_settings(), "wallpaper");
    for (GtkWidget *c = gtk_widget_get_first_child(flow); c; c = gtk_widget_get_next_sibling(c)) {
        GtkWidget *button = gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(c));
        andesite_option_mark(button, g_strcmp0(g_object_get_data(G_OBJECT(button), "path"), now) == 0, NULL);
    }
}

typedef struct { GWeakRef button; } ThumbJob;

static void thumb_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    ThumbJob *job = data;
    g_autoptr(GObject) held = g_weak_ref_get(&job->button);
    g_weak_ref_clear(&job->button);
    g_free(job);
    g_autoptr(GError) error = NULL;
    g_autoptr(GdkPixbuf) pixbuf = wallpaper_preview_finish(result, &error);
    if (!held || !gtk_widget_get_root(GTK_WIDGET(held)))
        return;
    GtkWidget *button = GTK_WIDGET(held);
    if (pixbuf) {
        /* Compact only the tiny decoded preview. Use the explicit memory
         * texture API, which also works with GTK 4.20 and later. */
        int width = gdk_pixbuf_get_width(pixbuf), height = gdk_pixbuf_get_height(pixbuf);
        int channels = gdk_pixbuf_get_n_channels(pixbuf), rowstride = gdk_pixbuf_get_rowstride(pixbuf);
        gsize stride = (gsize)width * channels;
        const guchar *pixels = gdk_pixbuf_read_pixels(pixbuf);
        guchar *copy = g_malloc(stride * height);
        for (int y = 0; y < height; y++)
            memcpy(copy + y * stride, pixels + (gsize)y * rowstride, stride);
        g_autoptr(GBytes) bytes = g_bytes_new_take(copy, stride * height);
        g_autoptr(GdkTexture) texture = gdk_memory_texture_new(width, height,
            channels == 4 ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8, bytes, stride);
        GtkWidget *stack = gtk_button_get_child(GTK_BUTTON(button));
        GtkWidget *picture = gtk_stack_get_child_by_name(GTK_STACK(stack), "picture");
        gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(texture));
        gtk_stack_set_visible_child(GTK_STACK(stack), picture);
    } else if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        /* Choosing a wallpaper is independent of whether decoding its tiny
         * preview is affordable. Leave the selectable placeholder in place. */
        const char *title = gtk_widget_get_tooltip_text(button);
        g_autofree char *tip = title ? g_strdup_printf("%s — Preview unavailable", title) :
                                      g_strdup("Preview unavailable");
        gtk_widget_set_tooltip_text(button, tip);
        gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, "Preview unavailable", -1);
    }
}

static void cancel_thumb(gpointer data)
{
    g_cancellable_cancel(data);
    g_object_unref(data);
}

static void load_thumb(GtkWidget *button, const char *path)
{
    if (!gtk_widget_get_root(button))
        return;
    ThumbJob *job = g_new0(ThumbJob, 1);
    g_weak_ref_init(&job->button, G_OBJECT(button));
    GCancellable *cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(button), "thumb-cancel", cancel, cancel_thumb);
    wallpaper_preview_async(path, cancel, thumb_loaded, job);
}

static void append_wallpaper(GtkWidget *flow, const char *path, const char *shown)
{
    g_autofree char *base = g_path_get_basename(shown);
    const char *title = *path ? base : "Changes with dark and light";
    GtkWidget *button = andesite_option_new(title), *picture = gtk_picture_new();
    GtkWidget *stack = gtk_stack_new(), *placeholder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *icon = gtk_image_new_from_icon_name("image-x-generic-symbolic"), *label = gtk_label_new(title);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 18);
    gtk_widget_set_valign(placeholder, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(placeholder), icon);
    gtk_box_append(GTK_BOX(placeholder), label);
    gtk_stack_add_named(GTK_STACK(stack), placeholder, "placeholder");
    gtk_stack_add_named(GTK_STACK(stack), picture, "picture");
    char *copy = g_strdup(path);
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_COVER);
    gtk_widget_set_size_request(stack, 160, 100);
    gtk_button_set_child(GTK_BUTTON(button), stack);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_add_css_class(button, "andesite-preview");
    gtk_widget_set_overflow(button, GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_tooltip_text(button, title);
    g_object_set_data_full(G_OBJECT(button), "path", copy, g_free);
    g_signal_connect(button, "clicked", G_CALLBACK(on_wallpaper), copy);
    gtk_flow_box_append(GTK_FLOW_BOX(flow), button);
    load_thumb(button, shown);
}

static void add_wallpaper(GtkWidget *flow, const char *path, const char *shown)
{
    for (GtkWidget *c = gtk_widget_get_first_child(flow); c; c = gtk_widget_get_next_sibling(c)) {
        if (!GTK_IS_FLOW_BOX_CHILD(c))
            continue;
        GtkWidget *existing = gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(c));
        if (existing && g_strcmp0(g_object_get_data(G_OBJECT(existing), "path"), path) == 0)
            return;
    }
    append_wallpaper(flow, path, shown);
}

static void on_file(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) flow = data;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (!file)
        return;
    g_autofree char *path = g_file_get_path(file);
    if (path) {
        add_wallpaper(flow, path, path);
        g_settings_set_string(andesite_settings(), "wallpaper", path);
        mark_wallpaper(flow);
    }
}

static void on_choose(GtkButton *button, gpointer flow)
{
    g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new();
    g_autoptr(GtkFileFilter) filter = gtk_file_filter_new();
    gtk_file_filter_set_name(filter, "Pictures");
    gtk_file_filter_add_mime_type(filter, "image/*");
    gtk_file_dialog_set_title(dialog, "Choose a wallpaper");
    gtk_file_dialog_set_default_filter(dialog, filter);
    gtk_file_dialog_open(dialog, GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(button))), NULL, on_file, g_object_ref(flow));
}

static void fill_wallpaper_dir(GtkWidget *flow, const char *dir)
{
    gtk_flow_box_remove_all(GTK_FLOW_BOX(flow));
    g_autoptr(GDir) d = g_dir_open(dir, 0, NULL);
    g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
    const char *name;
    while (d && (name = g_dir_read_name(d)))
        if (g_str_has_suffix(name, ".png") || g_str_has_suffix(name, ".jpg"))
            g_ptr_array_add(names, g_strdup(name));
    g_ptr_array_sort_values(names, (GCompareFunc)strcmp);
    for (guint i = 0; i < names->len; i++) {
        g_autofree char *path = g_build_filename(dir, names->pdata[i], NULL);
        /* "Changes with dark and light" is of two pictures in each desktop style; the other two can be chosen too. */
        gboolean dark = g_str_has_suffix(names->pdata[i], "-dark.png"), pair = dark || g_str_has_suffix(names->pdata[i], "-light.png");
        gboolean standard = pair && g_str_has_prefix(names->pdata[i], andesite_is_dock_style() ? "dock-" : "default-");
        /* Directory entries are already unique. Only the automatic tile
         * can have more than one filename for its empty setting value. */
        if (!standard)
            append_wallpaper(flow, path, path);
        else if (dark)
            add_wallpaper(flow, "", path);
    }
    g_autofree char *now = g_settings_get_string(andesite_settings(), "wallpaper");
    /* The current file need not be a listed tile, even inside this
     * directory: the automatic tile has an empty setting, not a path. */
    if (*now)
        add_wallpaper(flow, now, now);
    mark_wallpaper(flow);
}

static gboolean fill_wallpapers(gpointer flow)
{
    if (gtk_widget_get_root(GTK_WIDGET(flow)))
        fill_wallpaper_dir(GTK_WIDGET(flow), ANDESITE_DATADIR "/backgrounds/andesite");
    return G_SOURCE_REMOVE;
}

static void on_style(GSettings *s, const char *key, gpointer flow)
{
    g_idle_add_full(G_PRIORITY_LOW, fill_wallpapers, g_object_ref(flow), g_object_unref);
}

GtkWidget *page_look_new(void)
{
    AdwPreferencesPage *page = page_new();
    GtkWidget *styles = choices_new("desktop-style"), *schemes = choices_new("color-scheme");
    add_choice(styles, "desktop-style", draw_style, "taskbar", "Taskbar");
    add_choice(styles, "desktop-style", draw_style, "dock", "Menu bar and dock");
    choices_add(group_new(page, "Desktop", "Everything in one bar at the bottom, or a menu bar at the top and a dock, with the window buttons on the left."), styles);
    add_choice(schemes, "color-scheme", draw_scheme, "light", "Light");
    add_choice(schemes, "color-scheme", draw_scheme, "dark", "Dark");
    add_choice(schemes, "color-scheme", draw_scheme, "auto", "By time of day");
    choices_add(group_new(page, "Style", NULL), schemes);
    AdwPreferencesGroup *accent = group_new(page, NULL, NULL);
    adw_preferences_group_add(accent, accent_row());

    AdwPreferencesGroup *paper = group_new(page, "Wallpaper", NULL);
    GtkWidget *flow = gtk_flow_box_new(), *choose = flat_button("Choose picture…", NULL, FALSE);
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 4);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 6);
    g_signal_connect(choose, "clicked", G_CALLBACK(on_choose), flow);
    g_signal_connect_object(andesite_settings(), "changed::wallpaper", G_CALLBACK(mark_wallpaper), flow, G_CONNECT_SWAPPED);
    adw_preferences_group_set_header_suffix(paper, choose);
    adw_preferences_group_add(paper, flow);
    on_style(NULL, NULL, flow);
    g_signal_connect_object(andesite_settings(), "changed::desktop-style", G_CALLBACK(on_style), flow, 0);
    AdwPreferencesGroup *fit = group_new(page, NULL, NULL);
    row_choice(fit, "Picture size", NULL, "wallpaper-fit", (const char *[]){ "fill", "fit", "center", "tile", NULL },
               (const char *[]){ "Fill the screen", "Show the whole picture", "Original size", "Repeat", NULL });

    AdwPreferencesGroup *reading = group_new(page, "Reading and motion", NULL);
    row_slider(reading, "Text size", NULL, "text-scale", 0.75, 2.0, 0.05, "format-text-bold-symbolic", NULL);
    row_choice(reading, "Pointer size", NULL, "cursor-size", (const char *[]){ "24", "32", "48", "64", NULL },
               (const char *[]){ "Normal", "Large", "Larger", "Largest", NULL });
    g_autofree char *orca = g_find_program_in_path("orca");
    if (orca)
        row_switch(reading, "Screen reader", "Says what is on the screen. Super+Alt+S turns it on and off, also on the login screen.", "screen-reader");
    row_switch(reading, "Animations", NULL, "animations");
    row_switch(reading, "Transparent bars", NULL, "transparency");
    return GTK_WIDGET(page);
}
