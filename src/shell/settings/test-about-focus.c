/* Exercise the actual About page and its AdwEntryRow. Only the service's
 * property values and notification are supplied by this fixture. */
#include "settings.h"

static const char *host = "andesite";
static GtkWidget *entry;
static gpointer watched;
static AndesiteFunc notify;

char *fixture_string(const char *iface, const char *property, const char *fallback)
{
    return g_strdup(g_str_equal(property, "Hostname") ? host : fallback);
}

gint64 fixture_int(const char *iface, const char *property, gint64 fallback)
{
    return fallback;
}

void fixture_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    if (ADW_IS_ENTRY_ROW(lifetime)) {
        entry = lifetime;
        watched = data;
        notify = fn;
    }
    fn(data);
}

static void drain(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static GtkWidget *find_title(GtkWidget *widget, const char *title)
{
    if (ADW_IS_PREFERENCES_ROW(widget) &&
        g_str_equal(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)), title))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_title(child, title);
        if (found)
            return found;
    }
    return NULL;
}

static void test_memory_unknown(void)
{
    GtkWidget *page = page_about_new();
    GtkWidget *row = find_title(page, "Memory");
    g_assert_nonnull(row);
    GtkWidget *value = g_object_get_data(G_OBJECT(row), "value-label");
    g_assert_nonnull(value);
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(value)), ==, "Unknown");
    g_object_ref_sink(page);
    g_object_unref(page);
}

static void test_edit(void)
{
    GtkWidget *window = gtk_window_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *other = gtk_button_new_with_label("Other");
    gtk_box_append(GTK_BOX(box), page_about_new());
    gtk_box_append(GTK_BOX(box), other);
    gtk_window_set_child(GTK_WINDOW(window), box);
    gtk_window_present(GTK_WINDOW(window));
    drain();

    g_assert_nonnull(entry);
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "andesite");
    g_assert_true(gtk_widget_grab_focus(entry));
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(window));
    g_assert_nonnull(focus);
    g_assert_true(focus == entry || gtk_widget_is_ancestor(focus, entry));
    gtk_editable_set_text(GTK_EDITABLE(entry), "my-unsubmitted-name");
    host = "changed-elsewhere";
    notify(watched);
    drain();
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "my-unsubmitted-name");

    /* If the user returns to editing before the idle, keep the draft. */
    g_assert_true(gtk_widget_grab_focus(other));
    g_assert_true(gtk_widget_grab_focus(entry));
    drain();
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "my-unsubmitted-name");

    g_assert_true(gtk_widget_grab_focus(other));
    drain();
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "changed-elsewhere");
    gtk_window_destroy(GTK_WINDOW(window));
    drain();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_test_add_func("/settings/about/device-name-focus", test_edit);
    g_test_add_func("/settings/about/memory-unavailable", test_memory_unknown);
    return g_test_run();
}
