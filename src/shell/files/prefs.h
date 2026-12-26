/* Small state of Files, kept in ~/.config/andesite/files.ini. */
#pragma once
#include <glib.h>
int      prefs_int(const char *key, int fallback);
void     prefs_set_int(const char *key, int value);
