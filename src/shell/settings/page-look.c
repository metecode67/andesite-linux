#include "settings.h"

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

static void on_scheme(GtkButton *button, const char *nick) { g_settings_set_string(andesite_settings(), "color-scheme", nick); }

static void mark_scheme(GtkWidget *box)
{
    g_autofree char *now = g_settings_get_string(andesite_settings(), "color-scheme");
    for (GtkWidget *b = gtk_widget_get_first_child(box); b; b = gtk_widget_get_next_sibling(b)) {
        GtkWidget *preview = g_object_get_data(G_OBJECT(b), "preview");
        if (g_str_equal(g_object_get_data(G_OBJECT(b), "nick"), now))
            gtk_widget_add_css_class(preview, "selected");
        else
            gtk_widget_remove_css_class(preview, "selected");
        gtk_widget_queue_draw(preview);
    }
}

static void add_scheme(GtkWidget *box, const char *nick, const char *title)
{
    GtkWidget *button = gtk_button_new(), *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(area), 170);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(area), 108);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), draw_scheme, (gpointer)nick, NULL);
    gtk_widget_add_css_class(area, "andesite-preview");
    gtk_widget_set_overflow(area, GTK_OVERFLOW_HIDDEN);
    gtk_box_append(GTK_BOX(inner), area);
    gtk_box_append(GTK_BOX(inner), gtk_label_new(title));
    gtk_button_set_child(GTK_BUTTON(button), inner);
    gtk_widget_add_css_class(button, "flat");
    g_object_set_data(G_OBJECT(button), "nick", (gpointer)nick);
    g_object_set_data(G_OBJECT(button), "preview", area);
    g_signal_connect(button, "clicked", G_CALLBACK(on_scheme), (gpointer)nick);
    gtk_box_append(GTK_BOX(box), button);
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
        if (g_str_equal(swatches[i].nick, now))
            gtk_widget_add_css_class(b, "selected");
        else
            gtk_widget_remove_css_class(b, "selected");
}

static GtkWidget *accent_row(void)
{
    GtkWidget *row = adw_action_row_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
    g_autoptr(GString) css = g_string_new(NULL);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Accent color");
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
    for (guint i = 0; i < G_N_ELEMENTS(swatches); i++) {
        GtkWidget *button = gtk_button_new();
        g_autofree char *name = g_strdup_printf("swatch-%s", swatches[i].nick);
        gtk_widget_add_css_class(button, "accent-swatch");
        gtk_widget_set_name(button, name);
        gtk_widget_set_tooltip_text(button, swatches[i].title);
        gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, swatches[i].title, -1);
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
        if (g_strcmp0(g_object_get_data(G_OBJECT(button), "path"), now) == 0)
            gtk_widget_add_css_class(button, "selected");
        else
            gtk_widget_remove_css_class(button, "selected");
    }
}

static void add_wallpaper(GtkWidget *flow, const char *path, const char *shown)
{
    GtkWidget *button = gtk_button_new(), *picture;
    char *copy = g_strdup(path);
    g_autoptr(GError) error = NULL;
    /* Decode small: wallpapers are large */
    g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new_from_file_at_scale(shown, 340, 220, TRUE, &error);
    if (!pixbuf) {
        g_message("%s: %s", shown, error->message);
        g_free(copy);
        return;
    }
    g_autoptr(GBytes) bytes = gdk_pixbuf_read_pixel_bytes(pixbuf);
    g_autoptr(GdkTexture) texture = gdk_memory_texture_new(gdk_pixbuf_get_width(pixbuf), gdk_pixbuf_get_height(pixbuf),
        gdk_pixbuf_get_has_alpha(pixbuf) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8, bytes, gdk_pixbuf_get_rowstride(pixbuf));
    picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_COVER);
    gtk_widget_set_size_request(picture, 160, 100);
    gtk_button_set_child(GTK_BUTTON(button), picture);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_add_css_class(button, "andesite-preview");
    gtk_widget_set_overflow(button, GTK_OVERFLOW_HIDDEN);
    g_autofree char *base = g_path_get_basename(shown);
    gtk_widget_set_tooltip_text(button, *path ? base : "Changes with dark and light");
    g_object_set_data_full(G_OBJECT(button), "path", copy, g_free);
    g_signal_connect(button, "clicked", G_CALLBACK(on_wallpaper), copy);
    gtk_flow_box_append(GTK_FLOW_BOX(flow), button);
}

static void on_file(GObject *source, GAsyncResult *result, gpointer flow)
{
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (!file)
        return;
    g_autofree char *path = g_file_get_path(file);
    if (path) {
        add_wallpaper(flow, path, path);
        g_settings_set_string(andesite_settings(), "wallpaper", path);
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
    gtk_file_dialog_open(dialog, GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(button))), NULL, on_file, flow);
}

static gboolean fill_wallpapers(gpointer flow)
{
    const char *dir = ANDESITE_DATADIR "/backgrounds/andesite";
    g_autoptr(GDir) d = g_dir_open(dir, 0, NULL);
    g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
    const char *name;
    while (d && (name = g_dir_read_name(d)))
        if (g_str_has_suffix(name, ".png") || g_str_has_suffix(name, ".jpg"))
            g_ptr_array_add(names, g_strdup(name));
    g_ptr_array_sort_values(names, (GCompareFunc)strcmp);
    for (guint i = 0; i < names->len; i++) {
        g_autofree char *path = g_build_filename(dir, names->pdata[i], NULL);
        gboolean standard = g_str_has_prefix(names->pdata[i], "default-");
        if (!standard || g_str_has_prefix(names->pdata[i], "default-dark"))
            add_wallpaper(flow, standard ? "" : path, path);
    }
    g_autofree char *now = g_settings_get_string(andesite_settings(), "wallpaper");
    if (*now && !g_str_has_prefix(now, dir))
        add_wallpaper(flow, now, now);
    mark_wallpaper(flow);
    return G_SOURCE_REMOVE;
}

GtkWidget *page_look_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *style = group_new(page, "Style", NULL);
    GtkWidget *schemes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_halign(schemes, GTK_ALIGN_CENTER);
    add_scheme(schemes, "light", "Light");
    add_scheme(schemes, "dark", "Dark");
    add_scheme(schemes, "auto", "By time of day");
    g_signal_connect_object(andesite_settings(), "changed::color-scheme", G_CALLBACK(mark_scheme), schemes, G_CONNECT_SWAPPED);
    g_signal_connect_object(andesite_settings(), "changed::accent", G_CALLBACK(mark_scheme), schemes, G_CONNECT_SWAPPED);
    mark_scheme(schemes);
    adw_preferences_group_add(style, schemes);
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
    g_idle_add_full(G_PRIORITY_LOW, fill_wallpapers, g_object_ref(flow), g_object_unref);
    AdwPreferencesGroup *fit = group_new(page, NULL, NULL);
    row_choice(fit, "Picture size", NULL, "wallpaper-fit", (const char *[]){ "fill", "fit", "center", "tile", NULL },
               (const char *[]){ "Fill the screen", "Show the whole picture", "Original size", "Repeat", NULL });

    AdwPreferencesGroup *reading = group_new(page, "Reading and motion", NULL);
    row_slider(reading, "Text size", NULL, "text-scale", 0.75, 2.0, 0.05, "format-text-bold-symbolic", NULL);
    row_choice(reading, "Pointer size", NULL, "cursor-size", (const char *[]){ "24", "32", "48", "64", NULL },
               (const char *[]){ "Normal", "Large", "Larger", "Largest", NULL });
    row_switch(reading, "Animations", NULL, "animations");
    row_switch(reading, "Transparent taskbar and menus", NULL, "transparency");
    return GTK_WIDGET(page);
}
