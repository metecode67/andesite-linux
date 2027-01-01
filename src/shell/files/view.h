/* One tab: a folder, the trash or search results, as a grid or a list. */
#pragma once
#include <adwaita.h>

#define FILES_TRASH "trash:"

#define FILES_TYPE_VIEW (files_view_get_type())
G_DECLARE_FINAL_TYPE(FilesView, files_view, FILES, VIEW, AdwBin)

/* Signals: "changed" (location, title, status, navigation), "open-tab" (location). */
FilesView  *files_view_new(const char *location);
void        files_view_go(FilesView *v, const char *location);
void        files_view_select(FilesView *v, const char *path);   /* once it shows up */
const char *files_view_get_location(FilesView *v);
guint       files_view_location_revision(FilesView *v);
char       *files_view_get_title(FilesView *v);
char       *files_view_get_status(FilesView *v);
gboolean    files_view_can_back(FilesView *v);
gboolean    files_view_can_forward(FilesView *v);
gboolean    files_view_can_up(FilesView *v);
void        files_view_back(FilesView *v);
void        files_view_forward(FilesView *v);
void        files_view_up(FilesView *v);
void        files_view_search(FilesView *v, const char *text);   /* NULL ends it */
const char *files_view_get_search(FilesView *v);
void        files_view_focus(FilesView *v);
/* Apply the shared preferences (view, size, hidden files, sorting) again. */
void        files_view_refresh_prefs(FilesView *v);
/* Drop or paste files into a folder: moves on the same drive, else copies, unless told. */
void        files_transfer(GtkWidget *parent, GSList *files, const char *dest, GdkDragAction action);
GtkDropTarget *files_drop_target_new(const char *(*dest)(GtkWidget *widget));
