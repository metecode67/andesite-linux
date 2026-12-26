/* andesite-session: shared by its two files. */
#pragma once
#include <gio/gio.h>
GSettings *session_settings(void);
gboolean session_is_dark(void);
const char *session_dir(void);           /* $XDG_RUNTIME_DIR/andesite, created */
void config_write_labwc(void);           /* rc.xml, menu, environment, colours */
void config_write_foot(void);
void config_apply_displays(void);
