#pragma once
#include <gtk/gtk.h>
void files_properties(GtkWidget *parent, const char *const *paths);
/* Choose a program for a file, once or from now on. */
void files_open_with(GtkWidget *parent, const char *path);
