#pragma once
#include <gtk/gtk.h>

/* The work and visible actions belonging to the current search text. */
typedef struct {
    GtkWidget *sections;
    GCancellable *pending;
    GObject *actions;
    guint generation;
} StartQuery;

void start_query_bind(StartQuery *q, GtkSearchEntry *entry, GtkWidget *sections);
void start_query_clear(StartQuery *q);
GtkWidget *start_query_first(StartQuery *q);
void start_query_connect(StartQuery *q, GtkWidget *button, GCallback action, gpointer data);
