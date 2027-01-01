#include "software.h"

typedef struct { GtkWidget *box, *sort, *holder; GVariant *packages; } Installed;

static void on_row(GtkWidget *row, gpointer data) { show_details(g_object_get_data(G_OBJECT(row), "package")); }

static void on_open(GtkButton *button, gpointer data)
{
    const char *id = g_object_get_data(G_OBJECT(button), "id");
    if (!andesite_launch(id, NULL))
        andesite_toast(GTK_WIDGET(button), "The app could not be started");
}

typedef struct { const char *package, *title, *subtitle, *icon, *id; guint64 size; } Row;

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

typedef struct { GArray *rows; GPtrArray *dicts; } Rest;

static void rest_free(gpointer data)
{
    Rest *r = data;
    if (r->rows)
        g_array_unref(r->rows);
    if (r->dicts)
        g_ptr_array_unref(r->dicts);
    g_free(r);
}

static void on_rest_expanded(GObject *object, GParamSpec *pspec, gpointer data)
{
    AdwExpanderRow *exp = ADW_EXPANDER_ROW(object);
    Rest *r = g_object_get_data(object, "rest");
    if (!r || !r->rows || !adw_expander_row_get_expanded(exp))
        return;
    GArray *rows = g_steal_pointer(&r->rows);
    for (guint i = 0; i < rows->len; i++)
        adw_expander_row_add_row(exp, row_new(&g_array_index(rows, Row, i)));
    g_clear_pointer(&r->dicts, g_ptr_array_unref);
    g_array_unref(rows);
}

/* Everything that is not an app, in one row that opens. */
static void add_rest(Installed *w, const char *title, GArray *rows, GPtrArray *dicts)
{
    guint64 total = 0;
    for (guint i = 0; i < rows->len; i++)
        total += g_array_index(rows, Row, i).size;
    if (!rows->len)
        return;
    g_autofree char *size = g_format_size(total), *text = g_strdup_printf("%u package%s, %s", rows->len, rows->len == 1 ? "" : "s", size);
    GtkWidget *more = adw_preferences_group_new(), *exp = adw_expander_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(exp), title);
    adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(exp), text);
    andesite_label(exp, title);
    andesite_describe(exp, text);
    Rest *rest = g_new0(Rest, 1);
    rest->rows = g_array_sized_new(FALSE, FALSE, sizeof(Row), rows->len);
    g_array_append_vals(rest->rows, rows->data, rows->len);
    rest->dicts = g_ptr_array_ref(dicts);
    g_object_set_data_full(G_OBJECT(exp), "rest", rest, rest_free);
    g_signal_connect(exp, "notify::expanded", G_CALLBACK(on_rest_expanded), NULL);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(more), exp);
    gtk_box_append(GTK_BOX(w->holder), more);
}

static void fill(Installed *w)
{
    g_autoptr(GArray) mine = g_array_new(FALSE, FALSE, sizeof(Row)), other = g_array_new(FALSE, FALSE, sizeof(Row));
    g_autoptr(GArray) parts = g_array_new(FALSE, FALSE, sizeof(Row)); /* of programs from elsewhere */
    GPtrArray *apps = store_apps();
    widget_clear(w->holder);
    for (guint i = 0; i < apps->len; i++) {
        App *a = g_ptr_array_index(apps, i);
        Row r = { a->package, a->name, a->summary, a->icon, a->id, a->size };
        if (a->installed)
            g_array_append_val(mine, r);
    }
    g_autoptr(GPtrArray) keep = g_ptr_array_new_with_free_func((GDestroyNotify)g_variant_unref);
    if (w->packages) {
        GVariantIter iter;
        GVariant *d;
        g_variant_iter_init(&iter, w->packages);
        while ((d = g_variant_iter_next_value(&iter))) {
            const char *name = andesite_dict_string(d, "name");
            Row r = { name, name, andesite_dict_string(d, "summary"), NULL, NULL, andesite_dict_uint(d, "size") };
            g_ptr_array_add(keep, d);
            if (!store_app_of(name))
                g_array_append_vals(foreign_package(name) ? parts : other, &r, 1);
        }
    }
    GCompareFunc order = gtk_drop_down_get_selected(GTK_DROP_DOWN(w->sort)) == 1 ? by_size : by_title;
    g_array_sort(mine, order);
    g_array_sort(other, order);
    g_array_sort(parts, order);

    GtkWidget *group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), "Apps");
    for (guint i = 0; i < mine->len; i++)
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row_new(&g_array_index(mine, Row, i)));
    if (!mine->len)
        adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(group), "No apps are installed.");
    gtk_box_append(GTK_BOX(w->holder), group);

    g_autofree char *title = g_strdup_printf("Command Line and Libraries from %s", foreign_title());
    add_rest(w, "System and Command Line", other, keep);
    add_rest(w, title, parts, keep);
}

static void on_packages(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) box = data;
    Installed *w = g_object_get_data(G_OBJECT(box), "installed");
    g_autoptr(GVariant) reply = andesite_call_finish(result, NULL);
    g_clear_pointer(&w->packages, g_variant_unref);
    if (reply)
        w->packages = g_variant_get_child_value(reply, 0);
    fill(w);
}

static void load(gpointer data)
{
    Installed *w = data;
    andesite_call("Packages", "ListInstalled", NULL, NULL, NULL, on_packages, g_object_ref(w->box));
}

static void on_sort(GtkDropDown *d, GParamSpec *pspec, gpointer data) { fill(data); }

static void installed_free(gpointer data)
{
    Installed *w = data;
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
