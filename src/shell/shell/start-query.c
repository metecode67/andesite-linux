#include "start-query.h"

void start_query_clear(StartQuery *q)
{
    ++q->generation;
    g_clear_object(&q->actions);
    if (q->pending)
        g_cancellable_cancel(q->pending);
    g_clear_object(&q->pending);
    /* No old result is a target while the new search is waiting to start. */
    for (GtkWidget *s = gtk_widget_get_first_child(q->sections); s; s = gtk_widget_get_next_sibling(s)) {
        GtkWidget *row;
        while ((row = gtk_widget_get_first_child(s)))
            gtk_box_remove(GTK_BOX(s), row);
        gtk_widget_set_visible(s, FALSE);
    }
}

GtkWidget *start_query_first(StartQuery *q)
{
    /* In the order shown; a package row has both a result and an Install button. */
    for (GtkWidget *s = gtk_widget_get_first_child(q->sections); s; s = gtk_widget_get_next_sibling(s)) {
        GtkWidget *title = gtk_widget_get_first_child(s), *row = title ? gtk_widget_get_next_sibling(title) : NULL;
        if (row)
            return GTK_IS_BUTTON(row) ? row : gtk_widget_get_first_child(row);
    }
    return NULL;
}

static void activate_first(GtkSearchEntry *entry, gpointer data)
{
    GtkWidget *first = start_query_first(data);
    if (first && *gtk_editable_get_text(GTK_EDITABLE(entry)))
        gtk_widget_activate(first);
}

static void edited(GtkEditable *entry, gpointer data) { start_query_clear(data); }

void start_query_bind(StartQuery *q, GtkSearchEntry *entry, GtkWidget *sections)
{
    q->sections = sections;
    /* Unlike search-changed, changed runs in the edit itself, before another Enter or click. */
    g_signal_connect(entry, "changed", G_CALLBACK(edited), q);
    g_signal_connect(entry, "activate", G_CALLBACK(activate_first), q);
}

void start_query_connect(StartQuery *q, GtkWidget *button, GCallback action, gpointer data)
{
    /* GTK or assistive technology can retain a button after its row is removed.
     * Drop its action immediately, even if an old provider still holds the cancellable. */
    if (!q->actions)
        q->actions = g_object_new(G_TYPE_OBJECT, NULL);
    GClosure *closure = g_cclosure_new(action, data, NULL);
    g_object_watch_closure(q->actions, closure);
    g_signal_connect_closure(button, "clicked", closure, FALSE);
}
