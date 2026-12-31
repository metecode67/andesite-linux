#include "start-query.h"

typedef struct {
    StartQuery query;
    GtkWidget *section, *open, *install;
    guint searches, opened, installed;
    gboolean nothing; /* the provider answers later */
} Fixture;

static void count(GtkButton *button, gpointer data) { ++*(guint *)data; }

/* Stand in for one provider. Use Start's package layout and the same action
 * connections; no desktop applications, package daemon or input device needed. */
static void answer(Fixture *f)
{
    GtkWidget *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    f->open = gtk_button_new_with_label("Package");
    f->install = gtk_button_new_with_label("Install");
    start_query_connect(&f->query, f->open, G_CALLBACK(count), &f->opened);
    start_query_connect(&f->query, f->install, G_CALLBACK(count), &f->installed);
    gtk_box_append(GTK_BOX(line), f->open);
    gtk_box_append(GTK_BOX(line), f->install);
    gtk_box_append(GTK_BOX(f->section), gtk_label_new("Packages"));
    gtk_box_append(GTK_BOX(f->section), line);
    gtk_widget_set_visible(f->section, TRUE);
}

static void search_changed(GtkSearchEntry *entry, gpointer data)
{
    Fixture *f = data;
    if (!*gtk_editable_get_text(GTK_EDITABLE(entry)))
        return;
    if (!start_query_begin(&f->query))
        return;
    ++f->searches;
    g_assert_null(gtk_widget_get_first_child(f->section));
    if (!f->nothing)
        answer(f);
}

static void wait_for_search(Fixture *f, guint n)
{
    gint64 end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (f->searches < n && g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_cmpuint(f->searches, ==, n);
}

static void test_edit_then_activate(void)
{
    Fixture f = {0};
    GtkWidget *window = gtk_window_new(), *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *entry = gtk_search_entry_new(), *sections = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    f.section = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(sections), f.section);
    gtk_box_append(GTK_BOX(body), entry);
    gtk_box_append(GTK_BOX(body), sections);
    gtk_window_set_child(GTK_WINDOW(window), body);
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(entry), 60);
    start_query_bind(&f.query, GTK_SEARCH_ENTRY(entry), sections);
    g_signal_connect(entry, "search-changed", G_CALLBACK(search_changed), &f);
    gtk_window_present(GTK_WINDOW(window));

    gtk_editable_set_text(GTK_EDITABLE(entry), "first");
    wait_for_search(&f, 1);
    g_autoptr(GtkWidget) old_open = g_object_ref(f.open), old_install = g_object_ref(f.install);
    g_autoptr(GCancellable) old_work = g_object_ref(f.query.pending);
    guint old_generation = f.query.generation;
    g_assert_true(start_query_first(&f.query) == old_open);
    g_signal_emit_by_name(entry, "activate");
    g_assert_cmpuint(f.opened, ==, 1); /* now, not after GtkButton's quarter of a second */
    g_signal_emit_by_name(old_open, "clicked");
    g_signal_emit_by_name(old_install, "clicked");
    guint opened = f.opened, installed = f.installed;
    g_assert_cmpuint(opened, ==, 2);
    g_assert_cmpuint(installed, ==, 1);

    /* No main-loop iteration or provider result between edit and clicks. */
    gtk_editable_set_text(GTK_EDITABLE(entry), "second");
    g_signal_emit_by_name(old_open, "clicked");
    g_signal_emit_by_name(old_install, "clicked");
    g_assert_cmpuint(f.searches, ==, 1);
    g_assert_cmpuint(f.opened, ==, opened);
    g_assert_cmpuint(f.installed, ==, installed);
    g_assert_nonnull(gtk_widget_get_first_child(f.section)); /* it stays until there is something new, without flicker */
    g_assert_null(start_query_first(&f.query));
    g_assert_true(g_cancellable_is_cancelled(old_work));
    g_assert_cmpuint(f.query.generation, !=, old_generation);

    wait_for_search(&f, 2);
    g_assert_true(start_query_first(&f.query) == f.open);
    g_signal_emit_by_name(f.install, "clicked");
    g_assert_cmpuint(f.installed, ==, installed + 1);

    /* Enter right after the last key opens what the new text finds, and the search runs once. */
    opened = f.opened;
    gtk_editable_set_text(GTK_EDITABLE(entry), "third");
    g_signal_emit_by_name(entry, "activate");
    g_assert_cmpuint(f.searches, ==, 3);
    g_assert_cmpuint(f.opened, ==, opened + 1);
    for (gint64 end = g_get_monotonic_time() + 150 * G_TIME_SPAN_MILLISECOND; g_get_monotonic_time() < end; g_usleep(1000))
        g_main_context_iteration(NULL, FALSE);
    g_assert_cmpuint(f.searches, ==, 3);

    /* It waits for a slow answer, unless the text changes meanwhile. */
    f.nothing = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(entry), "fourth");
    g_signal_emit_by_name(entry, "activate");
    g_assert_cmpuint(f.opened, ==, opened + 1);
    answer(&f);
    start_query_found(&f.query);
    g_assert_cmpuint(f.opened, ==, opened + 2);
    start_query_found(&f.query);
    g_assert_cmpuint(f.opened, ==, opened + 2);
    gtk_editable_set_text(GTK_EDITABLE(entry), "fifth");
    g_signal_emit_by_name(entry, "activate");
    gtk_editable_set_text(GTK_EDITABLE(entry), "sixth");
    wait_for_search(&f, 6);
    answer(&f);
    start_query_found(&f.query);
    g_assert_cmpuint(f.opened, ==, opened + 2);

    start_query_clear(&f.query);
    g_assert_null(gtk_widget_get_first_child(f.section));
    gtk_window_destroy(GTK_WINDOW(window));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    gtk_init();
    g_test_add_func("/start/edit-then-activate", test_edit_then_activate);
    return g_test_run();
}
