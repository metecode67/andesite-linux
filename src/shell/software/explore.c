/* Explore, category and search pages. */
#include "software.h"

/* Big catalogues have thousands of apps. Create the first screenful of cards
 * now and let the user ask for the rest, instead of freezing the window while
 * every card is built. */
#define GRID_INITIAL 30
/* A multiple of 6 fills whole rows for all 1-3 column widths, so the
 * separate batch grids line up with the row spacing inside each grid. */
#define GRID_BATCH 60

typedef struct {
    GtkWidget *box;
    GPtrArray *rest;
    guint next, source;
} ShowAll;

static void show_all_free(gpointer data)
{
    ShowAll *s = data;
    if (s->source)
        g_source_remove(s->source);
    g_clear_pointer(&s->rest, g_ptr_array_unref);
    g_free(s);
}

static gboolean show_all_batch(gpointer data)
{
    ShowAll *s = data;
    s->source = 0;
    guint n = MIN((guint)GRID_BATCH, s->rest->len - s->next);
    GPtrArray *batch = g_ptr_array_new();
    for (guint i = 0; i < n; i++)
        g_ptr_array_add(batch, g_ptr_array_index(s->rest, s->next + i));
    s->next += n;
    gtk_box_append(GTK_BOX(s->box), app_grid(batch));
    if (s->next < s->rest->len)
        s->source = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, show_all_batch, s, NULL);
    else
        g_clear_pointer(&s->rest, g_ptr_array_unref);
    return G_SOURCE_REMOVE;
}

static void show_all_apps(GtkButton *button, gpointer data)
{
    GtkWidget *box = data;
    GPtrArray *rest = g_object_steal_data(G_OBJECT(button), "rest");
    gtk_box_remove(GTK_BOX(box), GTK_WIDGET(button));
    ShowAll *s = g_new0(ShowAll, 1);
    s->box = box;
    s->rest = rest;
    /* Owned by the grid box: clearing the page or closing the window cancels the rest. */
    g_object_set_data_full(G_OBJECT(box), "show-all", s, show_all_free);
    show_all_batch(s);
}

static GtkWidget *app_grid_initial(GPtrArray *apps)
{
    if (apps->len <= GRID_INITIAL)
        return app_grid(apps);
    GPtrArray *shown = g_ptr_array_new(), *rest = g_ptr_array_new();
    for (guint i = 0; i < apps->len; i++)
        g_ptr_array_add(i < GRID_INITIAL ? shown : rest, g_ptr_array_index(apps, i));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_append(GTK_BOX(box), app_grid(shown));
    g_autofree char *label = g_strdup_printf("Show all %u apps", apps->len);
    GtkWidget *more = gtk_button_new_with_label(label);
    gtk_widget_add_css_class(more, "pill");
    gtk_widget_set_halign(more, GTK_ALIGN_CENTER);
    g_object_set_data_full(G_OBJECT(more), "rest", rest, (GDestroyNotify)g_ptr_array_unref);
    g_signal_connect(more, "clicked", G_CALLBACK(show_all_apps), box);
    gtk_box_append(GTK_BOX(box), more);
    g_ptr_array_unref(apps);
    return box;
}

/* --- explore --- */

static void on_category(GtkButton *button, gpointer data) { push_page(category_page_new(data)); }

static GtkWidget *category_tile(const Category *c)
{
    GtkWidget *button = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *label = gtk_label_new(c->title);
    GtkWidget *image = gtk_image_new_from_icon_name(c->icon);
    gtk_image_set_pixel_size(GTK_IMAGE(image), 24);
    gtk_widget_add_css_class(image, "accent");
    gtk_widget_add_css_class(label, "heading");
    gtk_box_append(GTK_BOX(box), image);
    gtk_box_append(GTK_BOX(box), label);
    gtk_widget_set_margin_top(box, 10);
    gtk_widget_set_margin_bottom(box, 10);
    gtk_widget_set_margin_start(box, 6);
    gtk_button_set_child(GTK_BUTTON(button), box);
    gtk_widget_add_css_class(button, "card");
    g_signal_connect(button, "clicked", G_CALLBACK(on_category), (gpointer)c);
    return button;
}

static GtkWidget *empty_state(void)
{
    gboolean up = andesite_system_available();
    GtkWidget *w = adw_status_page_new();
    adw_status_page_set_icon_name(ADW_STATUS_PAGE(w), up ? "folder-download-symbolic" : "dialog-error-symbolic");
    adw_status_page_set_title(ADW_STATUS_PAGE(w), up ? "No Apps Yet" : "Software Is Not Available");
    adw_status_page_set_description(ADW_STATUS_PAGE(w), up ? "Connect to the internet and check for updates to load the list of apps."
                                                          : "The system service is not running.");
    gtk_widget_set_vexpand(w, TRUE);
    if (up) {
        GtkWidget *b = gtk_button_new_with_label("Load List");
        gtk_widget_add_css_class(b, "pill");
        gtk_widget_add_css_class(b, "suggested-action");
        gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
        gtk_actionable_set_action_name(GTK_ACTIONABLE(b), "app.refresh");
        adw_status_page_set_child(ADW_STATUS_PAGE(w), b);
    }
    return w;
}

static void explore_fill(gpointer data)
{
    GtkWidget *box = data;
    GPtrArray *apps = store_apps();
    widget_clear(box);
    if (!store_ready()) {
        GtkWidget *spinner = gtk_spinner_new();
        gtk_spinner_start(GTK_SPINNER(spinner));
        gtk_widget_set_size_request(spinner, 32, 32);
        gtk_widget_set_vexpand(spinner, TRUE);
        gtk_box_append(GTK_BOX(box), spinner);
        return;
    }
    if (!apps->len) {
        gtk_box_append(GTK_BOX(box), empty_state());
        return;
    }

    GtkWidget *flow = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(flow), GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(flow), TRUE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(flow), 4);
    gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(flow), 2);
    gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(flow), 12);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(flow), 12);
    for (const Category *c = categories; c->id; c++) {
        gboolean any = FALSE;
        for (guint i = 0; i < apps->len && !any; i++)
            any = app_in_category(g_ptr_array_index(apps, i), c);
        if (any)
            gtk_flow_box_append(GTK_FLOW_BOX(flow), category_tile(c));
    }
    for (GtkWidget *child = gtk_widget_get_first_child(flow); child; child = gtk_widget_get_next_sibling(child))
        gtk_widget_set_focusable(child, FALSE);
    gtk_box_append(GTK_BOX(box), page_heading("Categories"));
    gtk_box_append(GTK_BOX(box), flow);
    gtk_box_append(GTK_BOX(box), foreign_group());

    GPtrArray *fresh = g_ptr_array_new(), *here = g_ptr_array_new();
    for (guint i = 0; i < apps->len; i++) {
        App *a = g_ptr_array_index(apps, i);
        if (a->installed || !a->foreign)
            g_ptr_array_add(a->installed ? here : fresh, a);
    }
    if (fresh->len) {
        gtk_box_append(GTK_BOX(box), page_heading("Discover"));
        gtk_box_append(GTK_BOX(box), app_grid_initial(g_steal_pointer(&fresh)));
    }
    if (here->len) {
        gtk_box_append(GTK_BOX(box), page_heading("Already Installed"));
        gtk_box_append(GTK_BOX(box), app_grid_initial(g_steal_pointer(&here)));
    }
    if (fresh)
        g_ptr_array_unref(fresh);
    if (here)
        g_ptr_array_unref(here);
}

GtkWidget *explore_new(void)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    store_watch(box, explore_fill, box);
    return page_scroller(box, 1000);
}

/* The programs that want() chooses: Andesite's own first, then those from elsewhere. */
static void fill_grids(GtkWidget *box, const char *heading, gboolean (*want)(const App *a, gconstpointer data), gconstpointer data)
{
    GPtrArray *apps = store_apps(), *list[2] = { g_ptr_array_new(), g_ptr_array_new() };
    g_autofree char *from = heading ? g_strdup_printf("%s from %s", heading, foreign_title()) : g_strdup_printf("From %s", foreign_title());
    const char *const title[2] = { heading, from };
    for (guint i = 0; i < apps->len; i++) {
        App *a = g_ptr_array_index(apps, i);
        if (want(a, data))
            g_ptr_array_add(list[a->foreign], a);
    }
    for (int i = 0; i < 2; i++) {
        if (!list[i]->len) {
            g_ptr_array_unref(list[i]);
            continue;
        }
        if (title[i])
            gtk_box_append(GTK_BOX(box), page_heading(title[i]));
        gtk_box_append(GTK_BOX(box), app_grid_initial(list[i]));
    }
}

/* --- one category --- */

static gboolean in_category(const App *a, gconstpointer c) { return app_in_category(a, c); }

static void category_fill(gpointer data)
{
    GtkWidget *box = data;
    widget_clear(box);
    fill_grids(box, NULL, in_category, g_object_get_data(G_OBJECT(box), "category"));
}

static AdwNavigationPage *simple_page(const char *title, GtkWidget *content)
{
    GtkWidget *view = adw_toolbar_view_new();
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), content);
    return adw_navigation_page_new(view, title);
}

AdwNavigationPage *category_page_new(const Category *c)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    g_object_set_data(G_OBJECT(box), "category", (gpointer)c);
    store_watch(box, category_fill, box);
    return simple_page(c->title, page_scroller(box, 1000));
}

/* --- search --- */

typedef struct {
    GtkWidget *box, *own, *foreign;
    char *text;
    GCancellable *cancel;
    guint later, waiting, generation, refs;
} Search;

typedef struct {
    Search *search;
    guint generation;
} SearchJob;

static void search_clear(Search *s)
{
    s->generation++;
    if (s->cancel)
        g_cancellable_cancel(s->cancel);
    g_clear_object(&s->cancel);
    s->own = NULL;
    s->foreign = NULL;
    s->waiting = 0;
}

static void search_unref(Search *s)
{
    if (--s->refs)
        return;
    search_clear(s);
    g_free(s->text);
    g_free(s);
}

static SearchJob *search_job_new(Search *s)
{
    SearchJob *job = g_new(SearchJob, 1);
    job->search = s;
    job->generation = s->generation;
    s->refs++;
    return job;
}

static void search_job_free(SearchJob *job)
{
    search_unref(job->search);
    g_free(job);
}

static gboolean search_job_current(SearchJob *job)
{
    return job->generation == job->search->generation;
}

static void search_owner_free(gpointer data)
{
    Search *s = data;
    g_clear_handle_id(&s->later, g_source_remove);
    search_clear(s);
    s->box = NULL;
    search_unref(s);
}

static gboolean app_matches(const App *a, gconstpointer data)
{
    const char *const *words = data;
    g_autofree char *all = g_strjoin(" ", a->name, a->summary, a->package, NULL), *hay = g_utf8_casefold(all, -1);
    for (const char *const *w = words; *w; w++)
        if (!strstr(hay, *w))
            return FALSE;
    return TRUE;
}

static void on_package_row(GtkWidget *row, gpointer data) { show_details(g_object_get_data(G_OBJECT(row), "package")); }

static void add_row(GtkWidget *group, const char *name, const char *summary, gboolean installed)
{
    GtkWidget *row = adw_action_row_new();
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), name);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), summary);
    if (installed) {
        GtkWidget *check = gtk_image_new_from_icon_name("object-select-symbolic");
        gtk_widget_add_css_class(check, "success");
        gtk_widget_set_tooltip_text(check, "Installed");
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), check);
    }
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    g_object_set_data_full(G_OBJECT(row), "package", g_strdup(name), g_free);
    g_signal_connect(row, "activated", G_CALLBACK(on_package_row), NULL);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}

/* One of the two searches has ended; group has n rows. */
static void search_got(Search *s, GtkWidget *where, GtkWidget *group, guint n)
{
    if (n)
        gtk_box_append(GTK_BOX(where), group);
    else {
        g_object_ref_sink(group);
        g_object_unref(group);
    }
    if (--s->waiting || gtk_widget_get_first_child(s->own) || gtk_widget_get_first_child(s->foreign) || gtk_widget_get_first_child(s->box) != s->own)
        return;
    GtkWidget *none = adw_status_page_new();
    adw_status_page_set_icon_name(ADW_STATUS_PAGE(none), "system-search-symbolic");
    adw_status_page_set_title(ADW_STATUS_PAGE(none), "Nothing Found");
    adw_status_page_set_description(ADW_STATUS_PAGE(none), "Try another word.");
    gtk_box_append(GTK_BOX(s->box), none);
}

static void on_packages(GObject *source, GAsyncResult *result, gpointer data)
{
    SearchJob *job = data;
    Search *s = job->search;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!search_job_current(job) || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        search_job_free(job);
        return;
    }
    GtkWidget *group = adw_preferences_group_new();
    guint n = 0;
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), "Other Software");
    if (reply) {
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        GVariantIter iter;
        GVariant *d;
        g_variant_iter_init(&iter, list);
        while ((d = g_variant_iter_next_value(&iter))) {
            const char *name = andesite_dict_string(d, "name");
            if (!store_app_of(name) && n < 60) {
                add_row(group, name, andesite_dict_string(d, "summary"), andesite_dict_bool(d, "installed"));
                n++;
            }
            g_variant_unref(d);
        }
    }
    search_got(s, s->own, group, n);
    search_job_free(job);
}

static void on_foreign_packages(GObject *source, GAsyncResult *result, gpointer data)
{
    SearchJob *job = data;
    Search *s = job->search;
    g_autoptr(GError) error = NULL;
    g_autofree char *out = NULL;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &out, NULL, &error);
    if (!search_job_current(job) || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        search_job_free(job);
        return;
    }
    g_autofree char *title = g_strdup_printf("Other Software from %s", foreign_title());
    GtkWidget *group = adw_preferences_group_new();
    guint n = 0;
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), title);
    for (char *line = out, *next; line && *line && n < 60; line = next) {
        if ((next = strchr(line, '\n')))
            *next++ = 0;
        g_auto(GStrv) f = g_strsplit(line, "\t", 6); /* package, name, version, installed version, section, summary */
        if (g_strv_length(f) != 6 || *f[3] || store_app_of(f[1]))
            continue; /* the system service finds what is installed */
        add_row(group, f[1], f[5], FALSE);
        n++;
    }
    search_got(s, s->foreign, group, n);
    search_job_free(job);
}

static void search_fill(gpointer data)
{
    Search *s = data;
    search_clear(s);
    /* Drop grids that borrowed the previous catalogue's App objects at once.
     * A store notification must not run an unfinished edit ahead of its timer;
     * search_later clears later before rendering the final text. */
    widget_clear(s->box);
    if (s->later || !s->text || !*s->text)
        return;
    g_autofree char *folded = g_utf8_casefold(s->text, -1);
    g_auto(GStrv) words = g_strsplit_set(folded, " \t", -1);
    fill_grids(s->box, "Apps", app_matches, words);
    s->own = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    s->foreign = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(s->box), s->own);
    gtk_box_append(GTK_BOX(s->box), s->foreign);
    s->cancel = g_cancellable_new();
    s->waiting = 1;
    andesite_call("Packages", "Search", g_variant_new("(s)", s->text), NULL, s->cancel, on_packages, search_job_new(s));
    if (foreign_apps()) {
        SearchJob *job = search_job_new(s);
        if (foreign_run("quarry-debian", "search", (const char *const *)words, s->cancel, on_foreign_packages, job, NULL))
            s->waiting++;
        else
            search_job_free(job);
    }
}

static gboolean search_later(gpointer data)
{
    ((Search *)data)->later = 0;
    search_fill(data);
    return G_SOURCE_REMOVE;
}

GtkWidget *search_new(void)
{
    Search *s = g_new0(Search, 1);
    s->refs = 1;
    s->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *scroll = page_scroller(s->box, 1000);
    g_object_set_data_full(G_OBJECT(scroll), "search", s, search_owner_free);
    /* The scroller owns Search. A toolkit-held reference can keep its
     * child box alive after the scroller and Search have gone away. */
    store_watch(scroll, search_fill, s);
    return scroll;
}

void search_set_text(GtkWidget *page, const char *text)
{
    Search *s = g_object_get_data(G_OBJECT(page), "search");
    if (!s || !g_strcmp0(s->text, text))
        return;
    s->generation++;
    if (s->cancel) {
        g_cancellable_cancel(s->cancel);
        g_clear_object(&s->cancel);
    }
    g_free(s->text);
    s->text = g_strdup(text);
    g_clear_handle_id(&s->later, g_source_remove);
    s->later = g_timeout_add(150, search_later, s);
}
