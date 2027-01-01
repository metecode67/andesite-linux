#include "software.h"

typedef struct { char *package, *title, *subtitle, *icon, *id; guint64 size; } Row;

typedef struct {
    GtkWidget *parent;
    GArray *rows;
    guint next, idle;
    gboolean expander;
} Chunk;

typedef struct {
    GtkWidget *box, *sort, *holder;
    GVariant *packages;
    GList *calls; /* outstanding ListInstalled calls */
    guint generation;
    Chunk apps, system, foreign;
} Installed;

typedef struct { GWeakRef page; GCancellable *cancel; guint generation; } Load;

static void on_row(GtkWidget *row, gpointer data) { show_details(g_object_get_data(G_OBJECT(row), "package")); }

static void on_open(GtkButton *button, gpointer data)
{
    const char *id = g_object_get_data(G_OBJECT(button), "id");
    if (!andesite_launch(id, NULL))
        andesite_toast(GTK_WIDGET(button), "The app could not be started");
}

static void row_free(Row *r)
{
    g_free(r->package);
    g_free(r->title);
    g_free(r->subtitle);
    g_free(r->icon);
    g_free(r->id);
}

static void rows_free(GArray *rows)
{
    if (!rows)
        return;
    for (guint i = 0; i < rows->len; i++)
        row_free(&g_array_index(rows, Row, i));
    g_array_unref(rows);
}

static int by_title(gconstpointer a, gconstpointer b) { return g_utf8_collate(((const Row *)a)->title, ((const Row *)b)->title); }
static int by_size(gconstpointer a, gconstpointer b)
{
    guint64 x = ((const Row *)a)->size, y = ((const Row *)b)->size;
    return x < y ? 1 : x > y ? -1 : by_title(a, b);
}

static GtkWidget *row_new(const Row *r)
{
    GtkWidget *row = adw_action_row_new();
    g_autofree char *size = g_format_size(r->size);
    GtkWidget *label = gtk_label_new(size);
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), r->title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), r->subtitle);
    adw_action_row_set_subtitle_lines(ADW_ACTION_ROW(row), 1);
    if (r->icon)
        adw_action_row_add_prefix(ADW_ACTION_ROW(row), app_icon(r->icon, 32));
    gtk_widget_add_css_class(label, "dim-label");
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
    if (r->id) {
        GtkWidget *open = gtk_button_new_with_label("Open");
        gtk_widget_set_valign(open, GTK_ALIGN_CENTER);
        g_object_set_data_full(G_OBJECT(open), "id", g_strdup(r->id), g_free);
        g_signal_connect(open, "clicked", G_CALLBACK(on_open), NULL);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), open);
    }
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    g_object_set_data_full(G_OBJECT(row), "package", g_strdup(r->package), g_free);
    g_signal_connect(row, "activated", G_CALLBACK(on_row), NULL);
    return row;
}

/* Long lists are added a few rows at a time; collapsed groups are built only when opened. */
enum { ROW_CHUNK = 12, ROW_PAUSE_MS = 2 };

static void chunk_reset(Chunk *c)
{
    g_clear_handle_id(&c->idle, g_source_remove);
    c->parent = NULL;
    c->next = 0;
    if (c->rows) {
        rows_free(c->rows);
        c->rows = NULL;
    }
}

static void chunk_add(Chunk *c)
{
    if (!c->parent || !c->rows)
        return;
    guint end = MIN(c->next + ROW_CHUNK, c->rows->len);
    for (; c->next < end; c->next++) {
        GtkWidget *row = row_new(&g_array_index(c->rows, Row, c->next));
        if (c->expander)
            adw_expander_row_add_row(ADW_EXPANDER_ROW(c->parent), row);
        else
            adw_preferences_group_add(ADW_PREFERENCES_GROUP(c->parent), row);
    }
}

static gboolean chunk_more(gpointer data)
{
    Chunk *c = data;
    if (c->expander && !adw_expander_row_get_expanded(ADW_EXPANDER_ROW(c->parent))) {
        c->idle = 0;
        return G_SOURCE_REMOVE;
    }
    chunk_add(c);
    if (c->next < c->rows->len)
        return G_SOURCE_CONTINUE;
    c->idle = 0;
    return G_SOURCE_REMOVE;
}

static void chunk_start(Chunk *c, gboolean first_now)
{
    if (!c->parent || !c->rows || c->next >= c->rows->len)
        return;
    if (first_now)
        chunk_add(c);
    if (c->next < c->rows->len && !c->idle)
        c->idle = g_timeout_add(ROW_PAUSE_MS, chunk_more, c);
}

static void on_expanded(GObject *object, GParamSpec *spec, gpointer data)
{
    Chunk *c = data;
    if (!adw_expander_row_get_expanded(ADW_EXPANDER_ROW(object))) {
        g_clear_handle_id(&c->idle, g_source_remove);
        return;
    }
    if (!c->idle && c->next < c->rows->len)
        chunk_add(c);
    if (c->next < c->rows->len && !c->idle)
        c->idle = g_timeout_add(ROW_PAUSE_MS, chunk_more, c);
}

/* Everything that is not an app, in one row that opens. */
static void add_rest(Installed *w, Chunk *chunk, const char *title, GArray *rows)
{
    if (!rows->len) {
        rows_free(rows);
        return;
    }
    guint64 total = 0;
    for (guint i = 0; i < rows->len; i++)
        total += g_array_index(rows, Row, i).size;
    g_autofree char *size = g_format_size(total), *text = g_strdup_printf("%u package%s, %s", rows->len, rows->len == 1 ? "" : "s", size);
    GtkWidget *more = adw_preferences_group_new(), *exp = adw_expander_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(exp), title);
    adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(exp), text);
    andesite_label(exp, title);
    andesite_describe(exp, text);
    chunk->parent = exp;
    chunk->rows = rows;
    chunk->next = 0;
    chunk->expander = TRUE;
    g_signal_connect(exp, "notify::expanded", G_CALLBACK(on_expanded), chunk);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(more), exp);
    gtk_box_append(GTK_BOX(w->holder), more);
}

static void fill(Installed *w)
{
    chunk_reset(&w->apps);
    chunk_reset(&w->system);
    chunk_reset(&w->foreign);
    GArray *mine = g_array_new(FALSE, FALSE, sizeof(Row)), *other = g_array_new(FALSE, FALSE, sizeof(Row));
    GArray *parts = g_array_new(FALSE, FALSE, sizeof(Row)); /* of programs from elsewhere */
    GPtrArray *apps = store_apps();
    widget_clear(w->holder);
    for (guint i = 0; i < apps->len; i++) {
        App *a = g_ptr_array_index(apps, i);
        if (!a->installed)
            continue;
        Row r = { g_strdup(a->package), g_strdup(a->name), g_strdup(a->summary), g_strdup(a->icon), g_strdup(a->id), a->size };
        g_array_append_val(mine, r);
    }
    g_autoptr(GHashTable) known = g_hash_table_new(g_str_hash, g_str_equal);
    for (guint i = 0; i < apps->len; i++) {
        App *a = g_ptr_array_index(apps, i);
        if (!g_hash_table_contains(known, a->package))
            g_hash_table_insert(known, a->package, a);
    }
    if (w->packages) {
        GVariantIter iter;
        GVariant *d;
        g_variant_iter_init(&iter, w->packages);
        while ((d = g_variant_iter_next_value(&iter))) {
            const char *name = andesite_dict_string(d, "name");
            if (!g_hash_table_contains(known, name)) {
                Row r = { g_strdup(name), g_strdup(name), g_strdup(andesite_dict_string(d, "summary")), NULL, NULL,
                          andesite_dict_uint(d, "size") };
                g_array_append_val(foreign_package(name) ? parts : other, r);
            }
            g_variant_unref(d);
        }
    }
    GCompareFunc order = gtk_drop_down_get_selected(GTK_DROP_DOWN(w->sort)) == 1 ? by_size : by_title;
    g_array_sort(mine, order);
    g_array_sort(other, order);
    g_array_sort(parts, order);

    GtkWidget *group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), "Apps");
    if (!mine->len)
        adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group), "No apps are installed.");
    w->apps.parent = group;
    w->apps.rows = mine;
    w->apps.next = 0;
    w->apps.expander = FALSE;
    gtk_box_append(GTK_BOX(w->holder), group);
    chunk_start(&w->apps, TRUE);

    g_autofree char *title = g_strdup_printf("Command Line and Libraries from %s", foreign_title());
    add_rest(w, &w->system, "System and Command Line", other);
    add_rest(w, &w->foreign, title, parts);
}

static void on_packages(GObject *source, GAsyncResult *result, gpointer data)
{
    Load *load = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autoptr(GObject) page = g_weak_ref_get(&load->page);
    if (page) {
        Installed *live = g_object_get_data(page, "installed");
        if (live)
            live->calls = g_list_remove(live->calls, load);
    }
    g_weak_ref_clear(&load->page);
    g_clear_object(&load->cancel);
    guint generation = load->generation;
    g_free(load);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) || !page)
        return;
    Installed *w = g_object_get_data(page, "installed");
    if (!w || generation != w->generation)
        return;
    g_clear_pointer(&w->packages, g_variant_unref);
    if (reply)
        w->packages = g_variant_get_child_value(reply, 0);
    fill(w);
}

static void load(gpointer data)
{
    Installed *w = data;
    if (!store_ready())
        return;
    /* Cancel every earlier load before starting the next; its callback may still run. */
    GList *old = w->calls;
    w->calls = NULL;
    for (GList *l = old; l; l = l->next)
        g_cancellable_cancel(((Load *)l->data)->cancel);
    g_list_free(old);
    w->generation++;
    Load *load = g_new0(Load, 1);
    g_weak_ref_init(&load->page, w->box);
    load->cancel = g_cancellable_new();
    load->generation = w->generation;
    w->calls = g_list_append(w->calls, load);
    andesite_call("Packages", "ListInstalled", NULL, NULL, load->cancel, on_packages, load);
}

static void on_sort(GtkDropDown *d, GParamSpec *pspec, gpointer data) { fill(data); }

static void installed_free(gpointer data)
{
    Installed *w = data;
    chunk_reset(&w->apps);
    chunk_reset(&w->system);
    chunk_reset(&w->foreign);
    GList *old = w->calls;
    w->calls = NULL;
    for (GList *l = old; l; l = l->next)
        g_cancellable_cancel(((Load *)l->data)->cancel);
    g_list_free(old);
    g_clear_pointer(&w->packages, g_variant_unref);
    g_free(w);
}

GtkWidget *installed_new(void)
{
    static const char *const orders[] = { "By Name", "By Size", NULL };
    Installed *w = g_new0(Installed, 1);
    w->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    g_object_set_data_full(G_OBJECT(w->box), "installed", w, installed_free);
    w->sort = gtk_drop_down_new_from_strings(orders);
    gtk_widget_set_halign(w->sort, GTK_ALIGN_END);
    gtk_accessible_update_property(GTK_ACCESSIBLE(w->sort), GTK_ACCESSIBLE_PROPERTY_LABEL, "Sort", -1);
    w->holder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 24);
    gtk_box_append(GTK_BOX(w->box), w->sort);
    gtk_box_append(GTK_BOX(w->box), w->holder);
    g_signal_connect(w->sort, "notify::selected", G_CALLBACK(on_sort), w);
    GtkWidget *scroll = page_scroller(w->box, 760);
    store_watch(w->box, load, w);
    return scroll;
}
