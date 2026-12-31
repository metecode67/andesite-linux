/* Start: pinned programs, all programs, recent files, one search field; and the Run dialog.
 * The desktop with a dock has the same parts in two other forms: all programs on the whole screen, and the
 * search field alone. */
#include "shell.h"
#include "start-query.h"

static Panel *panel, *run_panel;
static void all_reset(void), all_show(void), all_stop(void);
static GtkWidget *entry, *stack, *pins, *recent, *recent_title, *all_list, *results, *all_button;
static GtkWidget *person, *person_name;
static GtkWidget *sections[RESULT_COMMAND + 1];
static GtkWidget *run_entry, *run_error, *body, *footer, *results_scroll;
static enum { START, LAUNCHER, SEARCH } form;
static StartQuery query;

gboolean start_is_open(void) { return panel && panel_is_open(panel); }
gboolean start_covers_screen(void) { return start_is_open() && form == LAUNCHER; }

static void toggle(int next, GdkMonitor *monitor)
{
    if (panel_is_open(panel)) {
        panel_close(panel);
        if ((int)form == next)
            return;
    }
    form = next;
    panel_open(panel, monitor);
}

void start_toggle(GdkMonitor *monitor) { toggle(andesite_is_dock_style() ? LAUNCHER : START, monitor); }
void start_search(GdkMonitor *monitor) { toggle(andesite_is_dock_style() ? SEARCH : START, monitor); }

/* --- Launching ------------------------------------------------------------ */

static void open_path(const char *path)
{
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autofree char *uri = g_file_get_uri(file);
    g_autoptr(GdkAppLaunchContext) context = gdk_display_get_app_launch_context(gdk_display_get_default());
    g_autoptr(GError) error = NULL;
    panels_close_all();
    if (!g_app_info_launch_default_for_uri(uri, G_APP_LAUNCH_CONTEXT(context), &error))
        notify_send("launch", "dialog-error-symbolic", "This file cannot be opened", error->message, NULL, FALSE, NULL, NULL, NULL);
}

static gboolean run_command(const char *command, GError **error)
{
    g_auto(GStrv) argv = NULL;
    if (!g_shell_parse_argv(command, NULL, &argv, error))
        return FALSE;
    return g_spawn_async(g_get_home_dir(), argv, NULL,
                         G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, error);
}

/* A program that is being installed: the button turns into its progress. */
static void on_job_finished(AndesiteJob *job, gboolean ok, const char *message, char *name)
{
    g_autofree char *title = g_strdup_printf(ok ? "%s is installed" : "%s was not installed", name);
    notify_send("install", ok ? "org.andesite.Software" : "dialog-error-symbolic", title, ok ? "It is ready to use." : message,
                NULL, FALSE, NULL, NULL, NULL);
    g_object_unref(job);
}

static void free_closure(gpointer data, GClosure *closure) { g_free(data); }

static void on_job_percent(AndesiteJob *job, GParamSpec *spec, GtkWidget *bar)
{
    double p = andesite_job_get_percent(job);
    if (p < 0) gtk_progress_bar_pulse(GTK_PROGRESS_BAR(bar));
    else gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar), p / 100);
}

static void on_install_reply(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) button = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    const char *name = g_object_get_data(G_OBJECT(button), "target");
    if (!reply) {
        g_autofree char *text = andesite_error_text(error);
        if (text)
            notify_send("install", "dialog-error-symbolic", "Nothing was installed", text, NULL, FALSE, NULL, NULL, NULL);
        gtk_widget_set_sensitive(button, TRUE);
        return;
    }
    const char *path;
    g_variant_get(reply, "(&o)", &path);
    AndesiteJob *job = andesite_job_new(path);
    GtkWidget *bar = gtk_progress_bar_new();
    gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(bar, 72, -1);
    gtk_button_set_child(GTK_BUTTON(button), bar);
    g_signal_connect_object(job, "notify::percent", G_CALLBACK(on_job_percent), bar, 0);
    g_signal_connect_data(job, "finished", G_CALLBACK(on_job_finished), g_strdup(name), free_closure, 0);
}

static void on_install(GtkButton *button, gpointer data)
{
    const char *name = g_object_get_data(G_OBJECT(button), "target");
    g_autofree char *reason = g_strdup_printf("Install %s", name);
    gtk_widget_set_sensitive(GTK_WIDGET(button), FALSE);
    andesite_call("Packages", "Install", g_variant_new_parsed("([%s],)", name), reason, NULL, on_install_reply, g_object_ref(button));
}

static void remember(const char *text)
{
    g_auto(GStrv) old = g_settings_get_strv(andesite_settings(), "recent-searches");
    g_autoptr(GStrvBuilder) next = g_strv_builder_new();
    int n = 1;
    g_strv_builder_add(next, text);
    for (char **o = old; *o && n < 8; o++)
        if (!g_str_equal(*o, text)) {
            g_strv_builder_add(next, *o);
            n++;
        }
    g_auto(GStrv) out = g_strv_builder_end(next);
    g_settings_set_strv(andesite_settings(), "recent-searches", (const char *const *)out);
}

static void on_result(GtkButton *button, gpointer data)
{
    ResultKind kind = GPOINTER_TO_INT(data);
    const char *target = g_object_get_data(G_OBJECT(button), "target");
    g_autofree char *text = g_strdup(gtk_editable_get_text(GTK_EDITABLE(entry)));
    if (*text)
        remember(text);
    switch (kind) {
    case RESULT_APP: {
        GDesktopAppInfo *app = apps_get(target);
        if (app)
            apps_launch(app, NULL);
        break;
    }
    case RESULT_SETTING:
        panels_close_all();
        andesite_open_settings(target);
        break;
    case RESULT_CALC:
        gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(button)), target);
        panels_close_all();
        osd_show("message", 0, "Copied");
        break;
    case RESULT_FILE:
        open_path(target);
        break;
    case RESULT_PACKAGE: {
        g_autofree char *uri = g_strdup_printf("andesite-software:info?package=%s", target);
        panels_close_all();
        andesite_launch("org.andesite.Software.desktop", uri);
        break;
    }
    case RESULT_COMMAND: {
        g_autoptr(GError) error = NULL;
        panels_close_all();
        if (!run_command(target, &error))
            notify_send("launch", "dialog-error-symbolic", "The command did not start", error->message, NULL, FALSE, NULL, NULL, NULL);
        break;
    }
    }
}

/* --- Search results ------------------------------------------------------- */

static const char *const section_titles[] = { "Apps", "Settings", "Calculator", "Files", "Install", "Command" };

static void clear(GtkWidget *box)
{
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(box)))
        gtk_box_remove(GTK_BOX(box), c);
}

static void on_app_right(GtkGestureClick *g, int n, double x, double y, const char *id)
{
    GDesktopAppInfo *app = apps_get(id);
    if (app)
        apps_popup_menu(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)), app, x, y);
}

static void add_app_menu(GtkWidget *w, const char *id)
{
    GtkGesture *g = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(g), GDK_BUTTON_SECONDARY);
    g_signal_connect_data(g, "pressed", G_CALLBACK(on_app_right), g_strdup(id), free_closure, 0);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(g));
}

static void set_icon(GtkImage *image, GIcon *icon)
{
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    if (icon && (G_IS_FILE_ICON(icon) || gtk_icon_theme_has_gicon(theme, icon)))
        gtk_image_set_from_gicon(image, icon);
    else
        gtk_image_set_from_icon_name(image, "application-x-executable");
}

static GtkWidget *result_row(SearchResult *r, gboolean search_result)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *icon = gtk_image_new(), *button = gtk_button_new(), *title = gtk_label_new(r->title);
    set_icon(GTK_IMAGE(icon), r->icon);
    gtk_image_set_pixel_size(GTK_IMAGE(icon), r->kind == RESULT_SETTING || r->kind == RESULT_COMMAND ? 20 : 32);
    gtk_widget_set_size_request(icon, 32, 32);
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(texts), title);
    if (r->kind == RESULT_CALC)
        gtk_widget_add_css_class(title, "calc");
    if (r->subtitle && *r->subtitle) {
        GtkWidget *sub = gtk_label_new(r->subtitle);
        gtk_label_set_xalign(GTK_LABEL(sub), 0);
        gtk_label_set_ellipsize(GTK_LABEL(sub), r->kind == RESULT_FILE ? PANGO_ELLIPSIZE_MIDDLE : PANGO_ELLIPSIZE_END);
        gtk_widget_add_css_class(sub, "caption");
        gtk_widget_add_css_class(sub, "dim-label");
        gtk_box_append(GTK_BOX(texts), sub);
    }
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(row), icon);
    gtk_box_append(GTK_BOX(row), texts);
    gtk_button_set_child(GTK_BUTTON(button), row);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_add_css_class(button, "result");
    gtk_widget_set_hexpand(button, TRUE);
    g_object_set_data_full(G_OBJECT(button), "target", g_strdup(r->target), g_free);
    g_object_set_data_full(G_OBJECT(button), "name", g_strdup(r->title), g_free);
    if (search_result)
        start_query_connect(&query, button, G_CALLBACK(on_result), GINT_TO_POINTER(r->kind));
    if (r->kind == RESULT_APP)
        add_app_menu(button, r->target);
    if (r->kind != RESULT_PACKAGE)
        return button;
    GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *install = gtk_button_new_with_label("Install");
    gtk_widget_set_valign(install, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_end(install, 6);
    g_object_set_data_full(G_OBJECT(install), "target", g_strdup(r->target), g_free);
    start_query_connect(&query, install, G_CALLBACK(on_install), NULL);
    gtk_box_append(GTK_BOX(line), button);
    gtk_box_append(GTK_BOX(line), install);
    return line;
}

static void mark_first(void)
{
    static GtkWidget *marked;
    static char *said;
    if (marked) {
        gtk_widget_remove_css_class(marked, "first");
        g_object_remove_weak_pointer(G_OBJECT(marked), (gpointer *)&marked);
    }
    marked = start_query_first(&query);
    if (marked) {
        gtk_widget_add_css_class(marked, "first");
        g_object_add_weak_pointer(G_OBJECT(marked), (gpointer *)&marked);
        /* What Enter would open; the focus stays in the search field. */
        const char *name = g_object_get_data(G_OBJECT(marked), "name");
        if (g_strcmp0(name, said) != 0)
            andesite_say(entry, name);
        g_free(said);
        said = g_strdup(name);
    }
}

static void on_results(ResultKind source, GPtrArray *list, gpointer data)
{
    if (GPOINTER_TO_UINT(data) != query.generation)
        return; /* answer to an earlier query, which finished late */
    GtkWidget *box = sections[source];
    clear(box);
    gtk_widget_set_visible(box, list->len > 0);
    if (list->len) {
        GtkWidget *title = gtk_label_new(section_titles[source]);
        gtk_label_set_xalign(GTK_LABEL(title), 0);
        gtk_widget_add_css_class(title, "section");
        gtk_box_append(GTK_BOX(box), title);
        for (guint i = 0; i < list->len; i++)
            gtk_box_append(GTK_BOX(box), result_row(list->pdata[i], TRUE));
    }
    mark_first();
    if (form == SEARCH)
        gtk_widget_set_visible(stack, start_query_first(&query) != NULL);
    if (source == RESULT_FILE || source == RESULT_PACKAGE)
        start_query_found(&query); /* the others come at once, before on_search() ends */
}

static void on_search(GtkEditable *e, gpointer data)
{
    const char *text = gtk_editable_get_text(e);
    if (form == SEARCH && !*text)
        gtk_widget_set_visible(stack, FALSE); /* else on_results() decides */
    if (!*text) {
        start_query_clear(&query);
        gtk_stack_set_visible_child_name(GTK_STACK(stack), form == LAUNCHER ? "all" : "home");
        if (form == LAUNCHER)
            all_show();
        else
            all_stop();
        gtk_widget_set_visible(all_button, TRUE);
        return;
    }
    if (!start_is_open())
        return; /* a pending search-changed timeout after the panel closed */
    GCancellable *pending = start_query_begin(&query);
    if (!pending)
        return; /* Enter was faster than the delay of search-changed */
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "results");
    all_stop();
    gtk_widget_set_visible(all_button, FALSE);
    search_run(text, pending, on_results, GUINT_TO_POINTER(query.generation));
}

static void on_search_escape(GtkSearchEntry *e, gpointer data)
{
    if (*gtk_editable_get_text(GTK_EDITABLE(e))) gtk_editable_set_text(GTK_EDITABLE(e), "");
    else panels_close_all();
}

/* --- Home and all programs ------------------------------------------------- */

static void on_app(GtkButton *b, gpointer data)
{
    GDesktopAppInfo *app = apps_get(g_object_get_data(G_OBJECT(b), "target"));
    if (app)
        apps_launch(app, NULL);
}

static GtkWidget *app_tile(GDesktopAppInfo *app, int size)
{
    GtkWidget *button = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6), *image = gtk_image_new();
    GtkWidget *label = gtk_label_new(g_app_info_get_display_name(G_APP_INFO(app)));
    apps_set_image(GTK_IMAGE(image), app);
    gtk_image_set_pixel_size(GTK_IMAGE(image), size);
    gtk_widget_set_valign(box, GTK_ALIGN_START);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
    gtk_label_set_lines(GTK_LABEL(label), 2);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(label), size > 44 ? 14 : 11);
    gtk_box_append(GTK_BOX(box), image);
    gtk_box_append(GTK_BOX(box), label);
    gtk_button_set_child(GTK_BUTTON(button), box);
    gtk_widget_add_css_class(button, "flat");
    gtk_widget_add_css_class(button, "tile");
    gtk_widget_set_tooltip_text(button, g_app_info_get_description(G_APP_INFO(app)));
    const char *id = g_app_info_get_id(G_APP_INFO(app));
    g_object_set_data_full(G_OBJECT(button), "target", g_strdup(id), g_free);
    g_signal_connect(button, "clicked", G_CALLBACK(on_app), NULL);
    add_app_menu(button, id);
    return button;
}

static void fill_pins(gpointer data)
{
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(pins)))
        gtk_grid_remove(GTK_GRID(pins), c);
    g_auto(GStrv) ids = g_settings_get_strv(andesite_settings(), "start-pins");
    int n = 0;
    for (char **id = ids; *id && n < 18; id++) {
        GDesktopAppInfo *app = apps_get(*id);
        if (app) {
            gtk_grid_attach(GTK_GRID(pins), app_tile(app, 44), n % 6, n / 6, 1, 1);
            n++;
        }
    }
    for (int c = n; c < 6; c++) /* keep the width of six columns */
        gtk_grid_attach(GTK_GRID(pins), gtk_label_new(NULL), c, 0, 1, 1);
}

/* The all-programs grid is built only when it is shown, a few rows at a time, and dropped
 * when the panel closes. With several hundred apps, building and realizing every tile up
 * front delayed the shell start and every Start opening, even while the page was hidden. */
static GtkWidget *all_grid;
static guint all_next, all_idle;
enum { ALL_CHUNK = 42, ALL_PAUSE_MS = 5 };

static gboolean all_visible(void)
{
    return start_is_open() && g_str_equal(gtk_stack_get_visible_child_name(GTK_STACK(stack)), "all");
}

static void all_stop(void)
{
    g_clear_handle_id(&all_idle, g_source_remove);
}

static void all_reset(void)
{
    all_stop();
    all_grid = NULL;
    all_next = 0;
    clear(all_list);
}

static void all_chunk(void)
{
    GPtrArray *apps = apps_all();
    gboolean large = andesite_is_dock_style();
    int columns = large ? 7 : 6;
    if (!all_grid) {
        all_grid = gtk_grid_new();
        gtk_grid_set_column_homogeneous(GTK_GRID(all_grid), TRUE);
        if (large) {
            gtk_grid_set_column_spacing(GTK_GRID(all_grid), 4);
            gtk_grid_set_row_spacing(GTK_GRID(all_grid), 12);
        }
        gtk_box_append(GTK_BOX(all_list), all_grid);
    }
    guint end = MIN(all_next + ALL_CHUNK, apps->len);
    for (; all_next < end; all_next++)
        gtk_grid_attach(GTK_GRID(all_grid), app_tile(apps->pdata[all_next], large ? 72 : 44),
                        all_next % columns, all_next / columns, 1, 1);
}

static gboolean all_more(gpointer data)
{
    if (!all_visible()) {
        all_idle = 0;
        return G_SOURCE_REMOVE;
    }
    all_chunk();
    if (all_next < apps_all()->len)
        return G_SOURCE_CONTINUE;
    all_idle = 0;
    return G_SOURCE_REMOVE;
}

/* Show the page now: the first rows right away, the rest a frame apart. */
static void all_show(void)
{
    if (!all_grid)
        all_chunk();
    if (all_next < apps_all()->len && !all_idle)
        all_idle = g_timeout_add(ALL_PAUSE_MS, all_more, NULL);
}

static void on_apps(gpointer data)
{
    all_reset();
    if (all_visible())
        all_show();
}

static void on_pins(GSettings *s, const char *key, gpointer data) { fill_pins(NULL); }
static void on_style(GSettings *s, const char *key, gpointer data) { all_reset(); panel_close(panel); }

static void on_recent(GtkButton *b, gpointer data) { open_path(g_object_get_data(G_OBJECT(b), "target")); }

static int by_visit(gconstpointer a, gconstpointer b)
{
    return g_date_time_compare(gtk_recent_info_get_modified((GtkRecentInfo *)b), gtk_recent_info_get_modified((GtkRecentInfo *)a));
}

static void fill_recent(void)
{
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(recent)))
        gtk_grid_remove(GTK_GRID(recent), c);
    GList *items = g_list_sort(gtk_recent_manager_get_items(gtk_recent_manager_get_default()), by_visit);
    int n = 0;
    for (GList *l = items; l && n < 4; l = l->next) {
        g_autofree char *path = gtk_recent_info_is_local(l->data) ? gtk_recent_info_get_uri_display(l->data) : NULL;
        if (!path || !g_file_test(path, G_FILE_TEST_EXISTS))
            continue;
        g_autoptr(GIcon) icon = gtk_recent_info_get_gicon(l->data);
        g_autofree char *dir = g_path_get_dirname(path), *folder = g_path_get_basename(dir);
        SearchResult r = { RESULT_FILE, (char *)gtk_recent_info_get_display_name(l->data), folder, path, icon, 0 };
        GtkWidget *row = result_row(&r, FALSE);
        g_signal_connect(row, "clicked", G_CALLBACK(on_recent), NULL);
        gtk_grid_attach(GTK_GRID(recent), row, n % 2, n / 2, 1, 1);
        n++;
    }
    g_list_free_full(items, (GDestroyNotify)gtk_recent_info_unref);
    gtk_widget_set_visible(recent_title, n > 0);
    gtk_widget_set_visible(recent, n > 0);
}

static void on_all(GtkButton *b, gpointer data)
{
    gboolean all = !g_str_equal(gtk_stack_get_visible_child_name(GTK_STACK(stack)), "all");
    gtk_stack_set_visible_child_name(GTK_STACK(stack), all ? "all" : "home");
    gtk_button_set_label(b, all ? "Back" : "All apps");
    if (all)
        all_show();
    else
        all_stop();
}

/* --- Footer --------------------------------------------------------------- */

static void on_person(GtkButton *b, gpointer data)
{
    panels_close_all();
    andesite_open_settings("users");
}

static void on_power(GtkButton *b, gpointer data) { power_menu(); }
static void on_settings(GtkButton *b, gpointer data) { panels_close_all(); andesite_open_settings(NULL); }

static void on_users(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GVariant) reply = andesite_call_finish(result, NULL);
    if (!reply)
        return;
    g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) u = g_variant_get_child_value(list, i);
        if (!g_str_equal(andesite_dict_string(u, "name"), g_get_user_name()))
            continue;
        const char *full = andesite_dict_string(u, "full_name"), *icon = andesite_dict_string(u, "icon");
        const char *name = *full ? full : g_get_user_name();
        g_autoptr(GdkTexture) picture = *icon ? gdk_texture_new_from_filename(icon, NULL) : NULL;
        gtk_label_set_text(GTK_LABEL(person_name), name);
        adw_avatar_set_text(ADW_AVATAR(person), name);
        adw_avatar_set_custom_image(ADW_AVATAR(person), GDK_PAINTABLE(picture));
    }
}

static void load_person(void) { andesite_call("Users", "ListUsers", NULL, NULL, NULL, on_users, NULL); }
static void on_users_changed(GVariant *params, gpointer data) { load_person(); }

static GtkWidget *footer_button(const char *icon, const char *tip, GCallback fn)
{
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_add_css_class(b, "circular");
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", fn, NULL);
    return b;
}

/* --- Building ------------------------------------------------------------- */

static GtkWidget *scrolled(GtkWidget *child, int max_width)
{
    GtkWidget *s = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    if (max_width) {
        GtkWidget *clamp = adw_clamp_new();
        adw_clamp_set_maximum_size(ADW_CLAMP(clamp), max_width);
        adw_clamp_set_tightening_threshold(ADW_CLAMP(clamp), max_width);
        adw_clamp_set_child(ADW_CLAMP(clamp), child);
        child = clamp;
    }
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s), child);
    return s;
}

/* A size request would make these dimensions a minimum, pushing the footer
 * off a short screen. Let GTK fit the card around the taskbar and its CSS
 * margins, giving the remaining height to the scrolling part. */
static void measure_start(GtkWidget *bin, GtkOrientation axis, int for_size, int *minimum, int *natural,
                          int *min_baseline, int *nat_baseline)
{
    gtk_widget_measure(adw_bin_get_child(ADW_BIN(bin)), axis, for_size, minimum, natural, min_baseline, nat_baseline);
    if (form == START)
        *natural = MAX(*minimum, axis == GTK_ORIENTATION_HORIZONTAL ? 664 : 640);
    else if (form == SEARCH && axis == GTK_ORIENTATION_HORIZONTAL)
        *natural = MAX(*minimum, 620);
}

static void allocate_start(GtkWidget *bin, int width, int height, int baseline)
{
    gtk_widget_allocate(adw_bin_get_child(ADW_BIN(bin)), width, height, baseline, NULL);
}

static void shape(GtkWidget *window, GtkWidget *card)
{
    static const struct { const char *class; int entry_width; GtkAlign align, valign, entry; } forms[] = {
        [START] = { NULL, -1, GTK_ALIGN_CENTER, GTK_ALIGN_END, GTK_ALIGN_FILL },
        [LAUNCHER] = { "launcher", 320, GTK_ALIGN_FILL, GTK_ALIGN_FILL, GTK_ALIGN_CENTER },
        [SEARCH] = { "spotlight", -1, GTK_ALIGN_CENTER, GTK_ALIGN_START, GTK_ALIGN_FILL } };
    if (forms[form].class)
        gtk_widget_add_css_class(window, forms[form].class);
    gtk_widget_remove_css_class(card, "from-top");
    if (form == LAUNCHER) { /* behind the menu bar and the dock too */
        gtk_layer_set_exclusive_zone(GTK_WINDOW(window), -1);
        gtk_widget_set_margin_top(card, MENUBAR_HEIGHT);
        gtk_widget_set_margin_bottom(card, dock_zone());
    }
    gtk_widget_set_halign(card, forms[form].align);
    gtk_widget_set_valign(card, forms[form].valign);
    gtk_widget_set_halign(entry, forms[form].entry);
    gtk_widget_set_size_request(entry, forms[form].entry_width, -1);
    gtk_widget_set_visible(footer, form == START);
    gtk_widget_set_visible(stack, form != SEARCH);
    /* The search field alone grows with what it found. */
    gtk_stack_set_vhomogeneous(GTK_STACK(stack), form != SEARCH);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(results_scroll), form == SEARCH);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(results_scroll), form == SEARCH ? 420 : -1);
}

static void on_opened(gpointer p)
{
    all_reset();
    shape(GTK_WIDGET(panel_window(panel)), gtk_window_get_child(panel_window(panel)));
    gtk_editable_set_text(GTK_EDITABLE(entry), "");
    gtk_stack_set_visible_child_name(GTK_STACK(stack), form == LAUNCHER ? "all" : "home");
    gtk_button_set_label(GTK_BUTTON(all_button), "All apps");
    fill_recent();
    gtk_search_entry_set_key_capture_widget(GTK_SEARCH_ENTRY(entry), GTK_WIDGET(panel_window(panel)));
    gtk_widget_grab_focus(entry);
    g_autofree char *align = g_settings_get_string(andesite_settings(), "taskbar-align");
    if (form == START && g_str_equal(align, "left"))
        gtk_widget_set_halign(gtk_window_get_child(panel_window(panel)), GTK_ALIGN_START);
    if (form == LAUNCHER)
        all_show();
}

static void on_closed(gpointer p)
{
    all_reset();
    gtk_search_entry_set_key_capture_widget(GTK_SEARCH_ENTRY(entry), NULL);
    start_query_clear(&query);
}

static GtkWidget *heading(const char *text)
{
    GtkWidget *l = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_widget_set_hexpand(l, TRUE);
    gtk_widget_add_css_class(l, "heading");
    return l;
}

static void run_activate(GtkEntry *e, gpointer data)
{
    g_autoptr(GError) error = NULL;
    const char *text = gtk_editable_get_text(GTK_EDITABLE(e));
    if (!*text)
        return;
    if (*text == '/' || *text == '~') {
        g_autofree char *path = *text == '~' ? g_strconcat(g_get_home_dir(), text + 1, NULL) : g_strdup(text);
        if (g_file_test(path, G_FILE_TEST_IS_DIR) || (g_file_test(path, G_FILE_TEST_EXISTS) && !g_file_test(path, G_FILE_TEST_IS_EXECUTABLE))) {
            open_path(path);
            return;
        }
    }
    if (run_command(text, &error)) {
        panel_close(run_panel);
        return;
    }
    gtk_label_set_text(GTK_LABEL(run_error), g_error_matches(error, G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT) ? "There is no such command." : error->message);
    gtk_widget_set_visible(run_error, TRUE);
    andesite_say(run_entry, gtk_label_get_text(GTK_LABEL(run_error)));
}

static void run_opened(gpointer p)
{
    gtk_editable_set_text(GTK_EDITABLE(run_entry), "");
    gtk_widget_set_visible(run_error, FALSE);
    gtk_widget_grab_focus(run_entry);
}

void start_run(void)
{
    if (!run_panel) {
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
        gtk_widget_add_css_class(box, "dialog-box");
        gtk_widget_set_size_request(box, 420, -1);
        gtk_box_append(GTK_BOX(box), heading("Run"));
        run_entry = gtk_entry_new();
        gtk_entry_set_placeholder_text(GTK_ENTRY(run_entry), "Command, folder or file");
        andesite_label(run_entry, "Command, folder or file");
        g_signal_connect(run_entry, "activate", G_CALLBACK(run_activate), NULL);
        run_error = gtk_label_new(NULL);
        gtk_widget_add_css_class(run_error, "error");
        gtk_label_set_xalign(GTK_LABEL(run_error), 0);
        gtk_label_set_wrap(GTK_LABEL(run_error), TRUE);
        gtk_box_append(GTK_BOX(box), run_entry);
        gtk_box_append(GTK_BOX(box), run_error);
        run_panel = panel_new("run", "Run", box, GTK_ALIGN_CENTER, GTK_ALIGN_CENTER, run_opened, NULL);
    }
    panel_toggle(run_panel, NULL);
}

void start_init(void)
{
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_add_css_class(root, "start");
    gtk_widget_add_css_class(body, "start-body");
    gtk_widget_set_vexpand(body, TRUE);
    entry = gtk_search_entry_new();
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(entry), 60);
    g_object_set(entry, "placeholder-text", "Search apps, settings, files and software", NULL);
    andesite_label(entry, "Search apps, settings, files and software");
    g_signal_connect(entry, "search-changed", G_CALLBACK(on_search), NULL);
    g_signal_connect(entry, "stop-search", G_CALLBACK(on_search_escape), NULL);
    gtk_box_append(GTK_BOX(body), entry);

    stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 120);
    gtk_widget_set_vexpand(stack, TRUE);

    GtkWidget *home = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_box_append(GTK_BOX(home), heading("Pinned"));
    pins = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(pins), TRUE);
    gtk_box_append(GTK_BOX(home), pins);
    recent_title = heading("Recent files");
    gtk_widget_set_margin_top(recent_title, 8);
    gtk_box_append(GTK_BOX(home), recent_title);
    recent = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(recent), TRUE);
    gtk_grid_set_column_spacing(GTK_GRID(recent), 6);
    gtk_box_append(GTK_BOX(home), recent);
    gtk_stack_add_named(GTK_STACK(stack), scrolled(home, 0), "home");

    all_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_stack_add_named(GTK_STACK(stack), scrolled(all_list, 960), "all");

    results = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    static const ResultKind order[] = { RESULT_CALC, RESULT_APP, RESULT_SETTING, RESULT_FILE, RESULT_PACKAGE, RESULT_COMMAND };
    for (gsize i = 0; i < G_N_ELEMENTS(order); i++) {
        sections[order[i]] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
        gtk_box_append(GTK_BOX(results), sections[order[i]]);
    }
    start_query_bind(&query, GTK_SEARCH_ENTRY(entry), results);
    /* The hidden results page contributes to the launcher's minimum width. */
    results_scroll = scrolled(results, 620);
    gtk_stack_add_named(GTK_STACK(stack), results_scroll, "results");
    gtk_box_append(GTK_BOX(body), stack);
    gtk_box_append(GTK_BOX(root), body);

    footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *me = gtk_button_new(), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(footer, "footer");
    person = adw_avatar_new(28, g_get_user_name(), TRUE);
    person_name = gtk_label_new(g_get_user_name());
    gtk_label_set_ellipsize(GTK_LABEL(person_name), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(line), person);
    gtk_box_append(GTK_BOX(line), person_name);
    gtk_button_set_child(GTK_BUTTON(me), line);
    gtk_widget_add_css_class(me, "flat");
    g_signal_connect(me, "clicked", G_CALLBACK(on_person), NULL);
    all_button = gtk_button_new_with_label("All apps");
    gtk_widget_add_css_class(all_button, "pill-small");
    gtk_widget_set_valign(all_button, GTK_ALIGN_CENTER);
    g_signal_connect(all_button, "clicked", G_CALLBACK(on_all), NULL);
    GtkWidget *space = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_hexpand(space, TRUE);
    gtk_box_append(GTK_BOX(footer), me);
    gtk_box_append(GTK_BOX(footer), space);
    gtk_box_append(GTK_BOX(footer), all_button);
    gtk_box_append(GTK_BOX(footer), footer_button("emblem-system-symbolic", "Settings", G_CALLBACK(on_settings)));
    gtk_box_append(GTK_BOX(footer), footer_button("system-shutdown-symbolic", "Power", G_CALLBACK(on_power)));
    gtk_box_append(GTK_BOX(root), footer);

    GtkWidget *bin = adw_bin_new();
    adw_bin_set_child(ADW_BIN(bin), root);
    gtk_widget_set_layout_manager(bin, gtk_custom_layout_new(NULL, measure_start, allocate_start));
    panel = panel_new("start", "Start", bin, GTK_ALIGN_CENTER, GTK_ALIGN_END, on_opened, on_closed);
    apps_watch(NULL, fill_pins, NULL);
    apps_watch(NULL, on_apps, NULL);
    g_signal_connect(andesite_settings(), "changed::start-pins", G_CALLBACK(on_pins), NULL);
    g_signal_connect(andesite_settings(), "changed::desktop-style", G_CALLBACK(on_style), NULL);
    load_person();
    andesite_on_signal("Users", "UsersChanged", root, on_users_changed, NULL);
}
