#pragma once
#include <gtk/gtk.h>

/* The work and visible actions belonging to the current search text. */
typedef struct {
    GtkWidget *sections;
    GCancellable *pending;
    GObject *actions;
    guint generation;
    gboolean searched; /* the search for the current text has started */
    gboolean entered;  /* Enter was pressed before there was anything to open */
} StartQuery;

void start_query_bind(StartQuery *q, GtkSearchEntry *entry, GtkWidget *sections);
/* Forget the search and what it found. */
void start_query_clear(StartQuery *q);
/* The search for the current text starts: its cancellable, or NULL if it already did. */
GCancellable *start_query_begin(StartQuery *q);
/* Something was found: open it if Enter is waiting for that. */
void start_query_found(StartQuery *q);
GtkWidget *start_query_first(StartQuery *q);
void start_query_connect(StartQuery *q, GtkWidget *button, GCallback action, gpointer data);
