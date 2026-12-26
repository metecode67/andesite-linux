#pragma once
#include <adwaita.h>
#define FILES_TYPE_WINDOW (files_window_get_type())
G_DECLARE_FINAL_TYPE(FilesWindow, files_window, FILES, WINDOW, AdwApplicationWindow)
FilesWindow *files_window_new(GtkApplication *app);
/* `select` may be NULL. */
void files_window_open(FilesWindow *w, const char *location, const char *select);
