#include "software.h"

typedef struct {
    GtkWidget *box, *sort, *holder;
    GVariant *packages;
    GArray *mine, *other; /* Row, valid while packages and store_apps() stay as they are */
    GtkWidget *mine_group, *other_expander;
    guint mine_next, other_next, mine_idle, other_idle;
    GCancellable *cancel;
} Installed;

static void on_row(GtkWidget *row, gpointer data) { show_details(g_object_get_data(G_OBJECT(row), "package")); }

static void on_open(GtkButton *button, gpointer data)
{
    const char *id = g_object_get_data(G_OBJECT(button), "id");
    if (!andesite_launch(id, NULL))
        andesite_toast(GTK_WIDGET(button), "The app could not be started");
}

typedef struct { char *package, *title, *subtitle, *icon, *id; guint64 size; } Row;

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

/* Long lists are filled a few rows at a time, so opening the page or a sort change
 * does not block the main loop; the system packages are built only when expanded. */
enum { ROW_CHUNK = 12, ROW_PAUSE_MS = 2 };

static void mine_stop(Installed *w) { g_clear_handle_id(&w->mine_idle, g_source_remove); }
static void other_stop(Installed *w) { g_clear_handle_id(&w->other_idle, g_source_remove); }

static void rows_reset(Installed *w)
{
    mine_stop(w);
    other_stop(w);
    w->mine_group = w->other_expander = NULL;
    w->mine_next = w->other_next = 0;
    g_clear_pointer(&w->mine, rows_free);
    g_clear_pointer(&w->other, rows_free);
}

static void mine_chunk(Installed *w)
{
    guint end = MIN(w->mine_next + ROW_CHUNK, w->mine->len);
    for (; w->mine_next < end; w->mine_next++)
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(w->mine_group), row_new(&g_array_index(w->mine, Row, w->mine_next)));
}

static gboolean mine_more(gpointer data)
{
    Installed *w = data;
    mine_chunk(w);
    if (w->mine_next < w->mine->len)
        return G_SOURCE_CONTINUE;
    w->mine_idle = 0;
    return G_SOURCE_REMOVE;
}

static void other_chunk(Installed *w)
{
    guint end = MIN(w->other_next + ROW_CHUNK, w->other->len);
    for (; w->other_next < end; w->other_next++)
        adw_expander_row_add_row(ADW_EXPANDER_ROW(w->other_expander), row_new(&g_array_index(w->other, Row, w->other_next)));
}

static gboolean other_more(gpointer data)
{
    Installed *w = data;
    if (!adw_expander_row_get_expanded(ADW_EXPANDER_ROW(w->other_expander))) {
        w->other_idle = 0;
        return G_SOURCE_REMOVE;
    }
    other_chunk(w);
    if (w->other_next < w->other->len)
        return G_SOURCE_CONTINUE;
    w->other_idle = 0;
    return G_SOURCE_REMOVE;
}

static void on_expanded(GObject *object, GParamSpec *spec, gpointer data)
{
    Installed *w = data;
    if (!adw_expander_row_get_expanded(ADW_EXPANDER_ROW(object))) {
        other_stop(w);
        return;
    }
    if (!w->other_idle && w->other_next < w->other->len)
        other_chunk(w);
    if (w->other_next < w->other->len && !w->other_idle)
        w->other_idle = g_timeout_add(ROW_PAUSE_MS, other_more, w);
}

static void fill(Installed *w)
{
    rows_reset(w);
    g_autoptr(GArray) mine = g_array_new(FALSE, FALSE, sizeof(Row)), other = g_array_new(FALSE, FALSE, sizeof(Row));
    GPtrArray *apps = store_apps();
    guint64 total = 0;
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
            Row r = { g_strdup(name), g_strdup(name), g_strdup(andesite_dict_string(d, "summary")), NULL, NULL,
                      andesite_dict_uint(d, "size") };
            total += r.size;
            if (!g_hash_table_contains(known, name))
                g_array_append_val(other, r);
            else
                row_free(&r);
            g_variant_unref(d);
        }
    }
    GCompareFunc order = gtk_drop_down_get_selected(GTK_DROP_DOWN(w->sort)) == 1 ? by_size : by_title;
    g_array_sort(mine, order);
    g_array_sort(other, order);
    w->mine = g_steal_pointer(&mine);
    w->other = g_steal_pointer(&other);

    GtkWidget *group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), "Apps");
    w->mine_group = group;
    if (!w->mine->len)
        adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group), "No apps are installed.");
    gtk_box_append(GTK_BOX(w->holder), group);
    if (w->mine->len) {
        mine_chunk(w);
        if (w->mine_next < w->mine->len)
            w->mine_idle = g_timeout_add(ROW_PAUSE_MS, mine_more, w);
    }

    if (w->other->len) {
        g_autofree char *size = g_format_size(total), *text = g_strdup_printf("%u packages; everything together takes %s", w->other->len, size);
        GtkWidget *more = adw_preferences_group_new(), *exp = adw_expander_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(exp), "System and Command Line");
        adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(exp), text);
        andesite_label(exp, "System and Command Line");
        andesite_describe(exp, text);
        w->other_expander = exp;
        g_signal_connect(exp, "notify::expanded", G_CALLBACK(on_expanded), w);
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(more), exp);
        gtk_box_append(GTK_BOX(w->holder), more);
    }
}

static void on_packages(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    Installed *w = data;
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
    g_clear_object(&w->cancel);
    w->cancel = g_cancellable_new();
    andesite_call("Packages", "ListInstalled", NULL, NULL, w->cancel, on_packages, w);
}

static void on_sort(GtkDropDown *d, GParamSpec *pspec, gpointer data) { fill(data); }

static void installed_free(gpointer data)
{
    Installed *w = data;
    rows_reset(w);
    if (w->cancel)
        g_cancellable_cancel(w->cancel);
    g_clear_object(&w->cancel);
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
