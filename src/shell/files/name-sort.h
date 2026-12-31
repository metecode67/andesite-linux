/* Name comparison for the file manager. */
#pragma once
#include <gio/gio.h>

/* GtkCustomSorter-compatible: case- and Unicode-folded names first, then exact
 * collation as a tie-breaker. Caches the collation keys on the GFileInfo. */
int files_name_compare(gconstpointer a, gconstpointer b, gpointer data);
