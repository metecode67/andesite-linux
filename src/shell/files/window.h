#pragma once
#include <adwaita.h>
#define FILES_TYPE_WINDOW (files_window_get_type())
G_DECLARE_FINAL_TYPE(FilesWindow, files_window, FILES, WINDOW, AdwApplicationWindow)
FilesWindow *files_window_new(GtkApplication *app);
/* `select` may be NULL. */
void files_window_open(FilesWindow *w, const char *location, const char *select);
/* Show a message in the window's toast overlay. */
void files_window_toast(FilesWindow *w, const char *format, ...) G_GNUC_PRINTF(2, 3);
