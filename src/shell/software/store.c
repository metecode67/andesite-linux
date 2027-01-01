#include "software.h"

typedef struct { AndesiteFunc fn; gpointer data, lifetime; } Watch;

static GPtrArray *apps, *own; /* all that are shown, and those that the system service knows */
static GList *watches;
static GHashTable *jobs; /* key -> AndesiteJob */
static GHashTable *pending; /* keys whose start request has not answered yet */
static GHashTable *results; /* key -> GINT_TO_POINTER(ok ? 1 : -1) for a finished job */
static gboolean ready;

const Category categories[] = {
    { "internet", "Internet", "web-browser-symbolic", { "Network", "WebBrowser", "Email", "Chat" } },
    { "media", "Music and Video", "applications-multimedia-symbolic", { "AudioVideo", "Audio", "Video", "Player" } },
    { "graphics", "Pictures and Design", "applications-graphics-symbolic", { "Graphics", "Photography", "Viewer" } },
    { "office", "Office", "x-office-document-symbolic", { "Office", "TextEditor", "Calculator" } },
    { "games", "Games", "applications-games-symbolic", { "Game" } },
    { "learning", "Learning", "applications-science-symbolic", { "Education", "Science" } },
    { "development", "Development", "applications-engineering-symbolic", { "Development", "IDE" } },
    { "system", "System and Tools", "applications-utilities-symbolic", { "Utility", "System", "Settings" } },
    { NULL }
};

gboolean app_in_category(const App *app, const Category *c)
{
    for (int i = 0; c->match[i]; i++)
        if (g_strv_contains((const char *const *)app->categories, c->match[i]))
            return TRUE;
    return FALSE;
}

void app_free(gpointer p)
{
    App *a = p;
    g_free(a->package);
    g_free(a->id);
    g_free(a->name);
    g_free(a->summary);
    g_free(a->icon);
    g_free(a->version);
    g_strfreev(a->categories);
    g_free(a);
}

static int by_name(gconstpointer a, gconstpointer b)
{
    return g_utf8_collate((*(App *const *)a)->name, (*(App *const *)b)->name);
}

GPtrArray *store_apps(void) { return apps; }
gboolean store_ready(void) { return ready; }

App *store_app_of(const char *package)
{
    for (guint i = 0; i < apps->len; i++)
        if (g_str_equal(((App *)g_ptr_array_index(apps, i))->package, package))
            return g_ptr_array_index(apps, i);
    return NULL;
}

static void notify(void)
{
    /* A callback may add or remove watches. */
    GList *copy = g_list_copy(watches);
    for (GList *l = copy; l; l = l->next)
        if (g_list_find(watches, l->data))
            ((Watch *)l->data)->fn(((Watch *)l->data)->data);
    g_list_free(copy);
}

void store_merge(void)
{
    GPtrArray *foreign = foreign_apps(), *images = foreign_images();
    g_autoptr(GHashTable) known = g_hash_table_new(g_str_hash, g_str_equal);
    g_ptr_array_set_size(apps, 0);
    for (guint i = 0; i < own->len; i++) {
        App *a = g_ptr_array_index(own, i);
        g_ptr_array_add(apps, a);
        g_hash_table_add(known, a->package);
    }
    for (guint i = 0; foreign && i < foreign->len; i++) {
        App *a = g_ptr_array_index(foreign, i);
        if (!g_hash_table_contains(known, a->package))
            g_ptr_array_add(apps, a);
    }
    for (guint i = 0; images && i < images->len; i++)
        g_ptr_array_add(apps, g_ptr_array_index(images, i));
    g_ptr_array_sort(apps, by_name);
    notify();
}

static void on_apps(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GVariant) reply = andesite_call_finish(result, NULL);
    if (reply) {
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        GVariantIter iter;
        GVariant *d;
        g_ptr_array_set_size(apps, 0); /* they point to those that go now */
        g_ptr_array_set_size(own, 0);
        g_variant_iter_init(&iter, list);
        while ((d = g_variant_iter_next_value(&iter))) {
            App *a = g_new0(App, 1);
            a->package = g_strdup(andesite_dict_string(d, "package"));
            a->id = g_strdup(andesite_dict_string(d, "id"));
            a->name = g_strdup(andesite_dict_string(d, "name"));
            a->summary = g_strdup(andesite_dict_string(d, "summary"));
            a->icon = g_strdup(andesite_dict_string(d, "icon"));
            a->version = g_strdup(andesite_dict_string(d, "version"));
            a->categories = andesite_dict_strv(d, "categories");
            if (!a->categories)
                a->categories = g_new0(char *, 1);
            a->installed = andesite_dict_bool(d, "installed");
            a->size = andesite_dict_uint(d, "size");
            a->foreign = foreign_package(a->package);
            g_ptr_array_add(own, a);
            g_variant_unref(d);
        }
    }
    foreign_load();
    ready = TRUE;
    store_merge();
}

static void load(void)
{
    andesite_call("Packages", "ListApps", NULL, NULL, NULL, on_apps, NULL);
}

static void on_changed(GVariant *params, gpointer data) { load(); }
static void on_presence(gpointer data)
{
    static gboolean was;
    gboolean is = andesite_system_available();
    if (is && !was)
        load();
    else if (!is) {
        ready = TRUE;
        notify();
    }
    was = is;
}

static void unwatch(gpointer data, GObject *gone)
{
    watches = g_list_remove(watches, data);
    g_free(data);
}

void store_watch(gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    if (!apps) {
        own = g_ptr_array_new_with_free_func(app_free);
        apps = g_ptr_array_new();
        jobs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
        if (!pending)
            pending = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        results = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        andesite_on_signal("Packages", "Changed", g_application_get_default(), on_changed, NULL);
        andesite_watch("Packages", g_application_get_default(), on_presence, NULL);
    }
    Watch *w = g_new0(Watch, 1);
    w->fn = fn;
    w->data = data;
    w->lifetime = lifetime;
    watches = g_list_append(watches, w);
    g_object_weak_ref(G_OBJECT(lifetime), unwatch, w);
    fn(data);
}

/* --- operations --- */

AndesiteJob *store_job(const char *package)
{
    return jobs ? g_hash_table_lookup(jobs, package) : NULL;
}

gboolean store_take_result(const char *key, gboolean *ok)
{
    gpointer value;
    if (!results || !key || !g_hash_table_lookup_extended(results, key, NULL, &value))
        return FALSE;
    if (ok)
        *ok = GPOINTER_TO_INT(value) > 0;
    g_hash_table_remove(results, key);
    return TRUE;
}

typedef struct { GWeakRef widget; char *key; } Start;

static void on_finished(AndesiteJob *job, gboolean ok, const char *message, gpointer data)
{
    Start *s = data;
    g_autoptr(GtkWidget) widget = g_weak_ref_get(&s->widget);
    if (!ok && !g_str_equal(andesite_job_get_state(job), "cancelled") && widget)
        andesite_toast(widget, "%s", message);
    /* A page that started this operation may need to know whether it worked. */
    if (results)
        g_hash_table_replace(results, g_strdup(s->key), GINT_TO_POINTER(ok ? 1 : -1));
    g_hash_table_remove(jobs, s->key);
    notify();
}

static void start_free(gpointer data, GClosure *closure)
{
    Start *s = data;
    g_weak_ref_clear(&s->widget);
    g_free(s->key);
    g_free(s);
}

static void on_started(GObject *source, GAsyncResult *result, gpointer data)
{
    Start *s = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autoptr(GtkWidget) widget = g_weak_ref_get(&s->widget);
    if (pending)
        g_hash_table_remove(pending, s->key);
    if (reply) {
        const char *path;
        g_variant_get(reply, "(&o)", &path);
        AndesiteJob *job = andesite_job_new(path);
        g_hash_table_insert(jobs, g_strdup(s->key), job);
        g_signal_connect_data(job, "finished", G_CALLBACK(on_finished), s, start_free, 0);
    } else {
        /* A refused or cancelled start ends this operation, too. */
        if (results)
            g_hash_table_replace(results, g_strdup(s->key), GINT_TO_POINTER(-1));
        g_autofree char *text = andesite_error_text(error);
        if (text && widget)
            andesite_toast(widget, "%s", text);
        start_free(s, NULL);
    }
    notify();
}

void store_start(GtkWidget *widget, const char *method, const char *const *packages, const char *key, const char *reason)
{
    if (!pending)
        pending = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    if (store_job(key) || g_hash_table_contains(pending, key))
        return;
    g_hash_table_add(pending, g_strdup(key));
    /* A new accepted request must not expose an earlier result while it
     * waits for the service (possibly for administrator confirmation). */
    if (results)
        g_hash_table_remove(results, key);
    Start *s = g_new0(Start, 1);
    /* The page may be gone when the answer comes; its window is not. */
    g_weak_ref_init(&s->widget, widget);
    s->key = g_strdup(key);
    andesite_call("Packages", method, packages ? g_variant_new("(^as)", packages) : NULL, reason, NULL, on_started, s);
}

/* --- widgets --- */

GtkWidget *app_icon(const char *icon, int size)
{
    GtkWidget *image;
    if (*icon == '/') {
        g_autoptr(GFile) file = g_file_new_for_path(icon);
        g_autoptr(GIcon) gicon = g_file_icon_new(file);
        image = gtk_image_new_from_gicon(gicon);
    } else {
        /* The package icon stands in for names the theme does not have. */
        GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
        image = gtk_image_new_from_icon_name(*icon && gtk_icon_theme_has_icon(theme, icon) ? icon : "package-x-generic");
    }
    gtk_image_set_pixel_size(GTK_IMAGE(image), size);
    return image;
}

GtkWidget *page_scroller(GtkWidget *child, int width)
{
    GtkWidget *clamp = adw_clamp_new(), *scroll = gtk_scrolled_window_new();
    adw_clamp_set_maximum_size(ADW_CLAMP(clamp), width);
    gtk_widget_set_margin_top(child, 18);
    gtk_widget_set_margin_bottom(child, 24);
    gtk_widget_set_margin_start(child, 18);
    gtk_widget_set_margin_end(child, 18);
    adw_clamp_set_child(ADW_CLAMP(clamp), child);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), clamp);
    gtk_widget_set_vexpand(scroll, TRUE);
    return scroll;
}

GtkWidget *page_heading(const char *text)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_add_css_class(label, "title-4");
    gtk_widget_set_margin_top(label, 6);
    return label;
}

void widget_clear(GtkWidget *box)
{
    for (GtkWidget *w; (w = gtk_widget_get_first_child(box));)
        gtk_box_remove(GTK_BOX(box), w);
}

static void on_card(GtkButton *button, gpointer data)
{
    show_details(g_object_get_data(G_OBJECT(button), "package"));
}

static GtkWidget *card(const App *a)
{
    GtkWidget *button = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *title = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *name = gtk_label_new(a->name), *summary = gtk_label_new(a->summary);
    gtk_label_set_xalign(GTK_LABEL(name), 0);
    gtk_label_set_ellipsize(GTK_LABEL(name), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(name, "heading");
    gtk_box_append(GTK_BOX(title), name);
    if (a->installed) {
        GtkWidget *check = gtk_image_new_from_icon_name("object-select-symbolic");
        gtk_widget_add_css_class(check, "success");
        gtk_widget_set_tooltip_text(check, "Installed");
        gtk_box_append(GTK_BOX(title), check);
    }
    gboolean image = g_str_has_prefix(a->package, "appimage-");
    if (a->foreign || image) {
        g_autofree char *from = image ? g_strdup("AppImage") : g_strndup(foreign_title(), strcspn(foreign_title(), " "));
        GtkWidget *origin = gtk_label_new(from);
        gtk_widget_add_css_class(origin, "dim-label");
        gtk_widget_add_css_class(origin, "caption");
        gtk_widget_set_valign(origin, GTK_ALIGN_BASELINE_FILL);
        gtk_box_append(GTK_BOX(title), origin);
        andesite_describe(button, from);
    }
    gtk_label_set_xalign(GTK_LABEL(summary), 0);
    gtk_label_set_yalign(GTK_LABEL(summary), 0);
    gtk_label_set_wrap(GTK_LABEL(summary), TRUE);
    gtk_label_set_lines(GTK_LABEL(summary), 2);
    gtk_label_set_ellipsize(GTK_LABEL(summary), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(summary), 22);
    gtk_label_set_max_width_chars(GTK_LABEL(summary), 30);
    gtk_widget_add_css_class(summary, "dim-label");
    gtk_widget_add_css_class(summary, "caption");
    gtk_box_append(GTK_BOX(texts), title);
    gtk_box_append(GTK_BOX(texts), summary);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_box_append(GTK_BOX(box), app_icon(a->icon, 48));
    gtk_box_append(GTK_BOX(box), texts);
    gtk_widget_set_margin_top(box, 8);
    gtk_widget_set_margin_bottom(box, 8);
    gtk_button_set_child(GTK_BUTTON(button), box);
    gtk_widget_add_css_class(button, "card");
    gtk_widget_set_size_request(button, 250, 84);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, a->name, -1);
    g_object_set_data_full(G_OBJECT(button), "package", g_strdup(a->package), g_free);
    g_signal_connect(button, "clicked", G_CALLBACK(on_card), NULL);
    return button;
}

GtkWidget *app_grid(GPtrArray *list)
{
    GtkWidget *flow = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(flow), 1);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 3);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 12);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 12);
    gtk_widget_set_valign(flow, GTK_ALIGN_START);
    for (guint i = 0; i < list->len; i++) {
        GtkWidget *child = gtk_flow_box_child_new();
        gtk_widget_set_focusable(child, FALSE); /* the button inside is */
        gtk_flow_box_child_set_child(GTK_FLOW_BOX_CHILD(child), card(g_ptr_array_index(list, i)));
        gtk_flow_box_append(GTK_FLOW_BOX(flow), child);
    }
    g_ptr_array_unref(list);
    return flow;
}

/* --- progress --- */

typedef struct { GtkWidget *box, *bar, *label, *cancel; char *key; AndesiteJob *job; } JobBar;

static void bar_update(AndesiteJob *job, GParamSpec *pspec, gpointer data)
{
    JobBar *b = data;
    double p = andesite_job_get_percent(b->job);
    if (p < 0)
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(b->bar));
    else
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(b->bar), p / 100);
    gtk_label_set_text(GTK_LABEL(b->label), andesite_job_get_message(b->job));
}

static void bar_sync(gpointer data)
{
    JobBar *b = data;
    AndesiteJob *job = store_job(b->key);
    if (job != b->job) {
        if (b->job)
            g_signal_handlers_disconnect_by_data(b->job, b);
        g_set_object(&b->job, job);
        if (job) {
            gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(b->bar), 0);
            gtk_widget_set_sensitive(b->cancel, TRUE);
            g_signal_connect(job, "notify", G_CALLBACK(bar_update), b);
            bar_update(job, NULL, b);
        }
    }
    gtk_widget_set_visible(b->box, job != NULL);
}

static void on_cancel(GtkButton *button, gpointer data)
{
    JobBar *b = data;
    if (b->job)
        andesite_job_cancel(b->job);
}

static void bar_free(gpointer data)
{
    JobBar *b = data;
    if (b->job)
        g_signal_handlers_disconnect_by_data(b->job, b);
    g_clear_object(&b->job);
    g_free(b->key);
    g_free(b);
}

GtkWidget *job_bar_new(const char *key)
{
    JobBar *b = g_new0(JobBar, 1);
    GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    b->key = g_strdup(key);
    b->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    b->bar = gtk_progress_bar_new();
    b->label = gtk_label_new(NULL);
    b->cancel = gtk_button_new_from_icon_name("process-stop-symbolic");
    gtk_widget_set_tooltip_text(b->cancel, "Cancel");
    gtk_widget_add_css_class(b->cancel, "circular");
    gtk_widget_set_valign(b->cancel, GTK_ALIGN_CENTER);
    gtk_label_set_xalign(GTK_LABEL(b->label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(b->label), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(b->label, "caption");
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(texts), b->label);
    gtk_box_append(GTK_BOX(texts), b->bar);
    gtk_box_append(GTK_BOX(b->box), texts);
    gtk_box_append(GTK_BOX(b->box), b->cancel);
    g_signal_connect(b->cancel, "clicked", G_CALLBACK(on_cancel), b);
    g_object_set_data_full(G_OBJECT(b->box), "job-bar", b, bar_free);
    store_watch(b->box, bar_sync, b);
    return b->box;
}
