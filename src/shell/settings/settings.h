#pragma once
#include <andesite.h>

/* --- Pages: each returns a new AdwPreferencesPage --- */
#define PAGES(X) X(network) X(bluetooth) X(display) X(look) X(taskbar) X(notifications) X(sound) X(power) \
    X(input) X(apps) X(updates) X(users) X(time) X(language) X(storage) X(services) X(about)
#define X(name) GtkWidget *page_##name##_new(void);
PAGES(X)
#undef X

/* --- Rows (rows.c) --- */
AdwPreferencesPage  *page_new(void);
AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description);

/* Rows bound to a key of org.andesite.desktop */
GtkWidget *row_switch(AdwPreferencesGroup *group, const char *title, const char *subtitle, const char *key);
/* `values` are nicks of an enum key or values of an integer key as text; ends with NULL. */
GtkWidget *row_choice(AdwPreferencesGroup *group, const char *title, const char *subtitle, const char *key,
                      const char *const *values, const char *const *labels);
GtkWidget *row_slider(AdwPreferencesGroup *group, const char *title, const char *subtitle, const char *key,
                      double min, double max, double step, const char *low_icon, const char *high_icon);

/* Rows bound to andesited */
GtkWidget *row_info(AdwPreferencesGroup *group, const char *title, const char *value);  /* returns the row */
void       row_info_set(GtkWidget *row, const char *value);
GtkWidget *row_system_info(AdwPreferencesGroup *group, const char *title, const char *iface, const char *prop);
/* A switch that shows `prop` and calls `method`(b); it goes back when the call fails. */
GtkWidget *row_system_switch(AdwPreferencesGroup *group, const char *title, const char *subtitle,
                             const char *iface, const char *prop, const char *method, const char *reason);

/* A plain row with an arrow that runs `clicked` */
GtkWidget *row_button(AdwPreferencesGroup *group, const char *title, const char *subtitle, GCallback clicked, gpointer data);
GtkWidget *flat_button(const char *icon_or_label, const char *tooltip, gboolean is_icon);

/* A list of rows in a group that is replaced as a whole */
void group_track(AdwPreferencesGroup *group, GtkWidget *row);     /* also adds it */
void group_clear(AdwPreferencesGroup *group);

/* --- Lists from andesited: `fill` gets the unpacked aa{sv} reply each time --- */
typedef void (*FillFunc)(GtkWidget *owner, GVariant *list);
/* Only the newest load for `owner` may call `fill`; earlier calls are cancelled
 * and stale replies are ignored. An unmapped preferences page suspends an
 * unfinished read and coalesces changes until it is shown again. */
void load_list(GtkWidget *owner, const char *iface, const char *method, FillFunc fill);

/* A dialog around a preferences page. `apply` is the confirm button's "clicked" handler; the button
 * has the dialog as object data "dialog", and the dialog the button as "ok". */
AdwDialog *form_dialog(const char *title, const char *confirm, GtkWidget *page, GCallback apply, gpointer data);
char *format_size(guint64 bytes);
