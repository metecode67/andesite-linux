#include "start-query.h"

/* The text changed: what is shown answers the old one. It stays on the screen until the new
 * search starts a moment later, so that the list does not flicker with every key, but does nothing any more. */
static void outdate(StartQuery *q)
{
    ++q->generation;
    q->searched = q->entered = FALSE;
    g_clear_object(&q->actions);
    if (q->pending)
        g_cancellable_cancel(q->pending);
    g_clear_object(&q->pending);
}

static void remove_rows(StartQuery *q)
{
    for (GtkWidget *s = gtk_widget_get_first_child(q->sections); s; s = gtk_widget_get_next_sibling(s)) {
        GtkWidget *row;
        while ((row = gtk_widget_get_first_child(s)))
            gtk_box_remove(GTK_BOX(s), row);
        gtk_widget_set_visible(s, FALSE);
    }
}

void start_query_clear(StartQuery *q)
{
    outdate(q);
    remove_rows(q);
}

GCancellable *start_query_begin(StartQuery *q)
{
    if (q->searched)
        return NULL;
    q->searched = TRUE;
    remove_rows(q);
    return q->pending = g_cancellable_new();
}

GtkWidget *start_query_first(StartQuery *q)
{
    if (!q->searched)
        return NULL;
    /* In the order shown; a package row has both a result and an Install button. */
    for (GtkWidget *s = gtk_widget_get_first_child(q->sections); s; s = gtk_widget_get_next_sibling(s)) {
        GtkWidget *title = gtk_widget_get_first_child(s), *row = title ? gtk_widget_get_next_sibling(title) : NULL;
        if (row)
            return GTK_IS_BUTTON(row) ? row : gtk_widget_get_first_child(row);
    }
    return NULL;
}

void start_query_found(StartQuery *q)
{
    GtkWidget *first = q->entered ? start_query_first(q) : NULL;
    if (!first)
        return;
    q->entered = FALSE;
    /* Not gtk_widget_activate(): that shows the button pressed for a quarter of a second first. */
    g_signal_emit_by_name(first, "clicked");
}

static void on_enter(GtkSearchEntry *entry, gpointer data)
{
    StartQuery *q = data;
    if (!*gtk_editable_get_text(GTK_EDITABLE(entry)))
        return;
    q->entered = TRUE;
    if (!q->searched) /* do not wait until typing pauses */
        g_signal_emit_by_name(entry, "search-changed");
    start_query_found(q);
}

static void edited(GtkEditable *entry, gpointer data) { outdate(data); }

void start_query_bind(StartQuery *q, GtkSearchEntry *entry, GtkWidget *sections)
{
    q->sections = sections;
    /* Unlike search-changed, changed runs in the edit itself, before another Enter or click. */
    g_signal_connect(entry, "changed", G_CALLBACK(edited), q);
    g_signal_connect(entry, "activate", G_CALLBACK(on_enter), q);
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
