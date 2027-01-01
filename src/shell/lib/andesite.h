/* libandesite: what every Andesite desktop program shares.
 *
 * All functions are for the main thread. Programs that use only andesited and no
 * widgets can call them without a display, except andesite_init(). */
#pragma once
#include <adwaita.h>

G_BEGIN_DECLS

/* --- Start-up and settings ------------------------------------------------ */

/* Set the GSettings backend. Call first in main(), before any GLib call. */
void andesite_early_init(void);

/* Load the style, icons and follow the colour scheme, accent and text size.
 * Call once GTK is initialized (GApplication::startup). */
void andesite_init(void);

/* An AdwApplication that does both of the above. */
AdwApplication *andesite_application_new(const char *id, GApplicationFlags flags);

/* The org.andesite.desktop settings; owned by the library. */
GSettings *andesite_settings(void);

/* "#rrggbb" of the current accent. */
const char *andesite_accent_hex(void);

/* The desktop has a menu bar and a dock, and window buttons on the left. */
gboolean andesite_is_dock_style(void);

/* --- andesited ------------------------------------------------------------ */

/* Shared proxy for one interface: "Network", "Power", ... NULL while it is still being
 * created or when there is no system bus at all; when just the daemon is missing, the proxy
 * has no name owner. The functions below handle both. */
GDBusProxy *andesite_system(const char *iface);
gboolean    andesite_system_available(void);

/* Cached property values; the fallback is returned when it is unknown. */
gboolean andesite_get_bool  (const char *iface, const char *prop, gboolean fallback);
double   andesite_get_double(const char *iface, const char *prop, double fallback);
gint64   andesite_get_int   (const char *iface, const char *prop, gint64 fallback);
char    *andesite_get_string(const char *iface, const char *prop, const char *fallback); /* free it */

/* Call `fn` now and whenever a property of the interface or the daemon's presence
 * changes, and again when the proxy finishes loading if it was still being created,
 * until `lifetime` is finalized. */
typedef void (*AndesiteFunc)(gpointer user_data);
void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data);

/* Call `fn` once when the shared proxy for `iface` has loaded its properties (immediately
 * when it already has, or when the service cannot be reached), unless `lifetime` is
 * finalized first. Unlike andesite_watch, later property changes do not call it again.
 * `user_data` is given to `fn` and freed with `destroy` after it, or when dropped. */
void andesite_when_ready(const char *iface, gpointer lifetime, AndesiteFunc fn,
                         gpointer user_data, GDestroyNotify destroy);

/* Call `fn` for a D-Bus signal of the interface, until `lifetime` is finalized. */
typedef void (*AndesiteSignalFunc)(GVariant *params, gpointer user_data);
void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime,
                        AndesiteSignalFunc fn, gpointer user_data);

/* Call a method. If andesited wants a password, the shell asks for it, giving `reason`
 * ("Install Firefox", no full stop), and the call is made again. A floating `params` is consumed.
 * The callback is not run after `cancellable` is cancelled by the owner's dispose. */
void      andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                        GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data);
GVariant *andesite_call_finish(GAsyncResult *result, GError **error);

/* The same for a call whose only interesting result is failure, shown as a toast in
 * the window of `widget` (nullable). */
void andesite_run(GtkWidget *widget, const char *iface, const char *method, GVariant *params, const char *reason);

/* A message for people, without D-Bus prefixes. NULL when the user cancelled the prompt. */
char *andesite_error_text(const GError *error);

/* a{sv} helpers. Strings and variants stay owned by the dictionary. */
const char *andesite_dict_string(GVariant *dict, const char *key);   /* "" if missing */
gboolean    andesite_dict_bool  (GVariant *dict, const char *key);
guint64     andesite_dict_uint  (GVariant *dict, const char *key);   /* any integer type */
char      **andesite_dict_strv  (GVariant *dict, const char *key);   /* g_strfreev it */

/* --- Package jobs --------------------------------------------------------- */

/* Follows org.andesite.System1.Job. Properties: percent (double, negative when unknown),
 * message (string), state (string). Signal finished(gboolean ok, char *message), always
 * emitted exactly once, also when the daemon goes away. */
#define ANDESITE_TYPE_JOB (andesite_job_get_type())
G_DECLARE_FINAL_TYPE(AndesiteJob, andesite_job, ANDESITE, JOB, GObject)
AndesiteJob *andesite_job_new(const char *object_path);
double       andesite_job_get_percent(AndesiteJob *self);
const char  *andesite_job_get_message(AndesiteJob *self);
const char  *andesite_job_get_state(AndesiteJob *self);
gboolean     andesite_job_is_finished(AndesiteJob *self);
void         andesite_job_cancel(AndesiteJob *self);

/* --- Shell ---------------------------------------------------------------- */

/* Fire and forget: andesite_shell_call("Lock", NULL). */
void andesite_shell_call(const char *method, GVariant *params);

/* Open Settings at a page ("network", "display", ...), or another program by its
 * desktop ID; `uri` may be NULL. */
void andesite_open_settings(const char *page);
gboolean andesite_launch(const char *desktop_id, const char *uri);

/* What can be found in Settings; ends with an entry whose page is NULL. Only the first entry
 * of a page has an icon. A match is every word of the text starting a word of the entry. */
typedef struct { const char *page, *title, *keywords, *icon; } AndesiteSettingsEntry;
const AndesiteSettingsEntry *andesite_settings_index(void);
/* Match GLib-folded query tokens: 2 for title, 1 for title/keywords, 0 for no match. */
int andesite_settings_match_score(const AndesiteSettingsEntry *entry, char *const *words);
gboolean andesite_settings_matches(const AndesiteSettingsEntry *entry, const char *text);

/* --- Widgets and text ----------------------------------------------------- */

/* A toast in the nearest AdwToastOverlay above `widget`. */
void andesite_toast(GtkWidget *widget, const char *format, ...) G_GNUC_PRINTF(2, 3);

/* For screen readers. What `widget` is called, where it shows no text of its own that says so: an entry
 * (its placeholder does not count), a list row, a toggle. And what else there is to know about it. */
void andesite_label(gpointer widget, const char *text);
void andesite_describe(gpointer widget, const char *text);
/* Say something that happens away from the focus. `widget` must be on the screen. */
void andesite_say(gpointer widget, const char *text);

/* A button for one of several things to choose from. Marking it chosen adds the class "selected"
 * and tells screen readers; `look` is what gets the class, NULL for the button itself. */
GtkWidget *andesite_option_new(const char *label);
void       andesite_option_mark(GtkWidget *option, gboolean chosen, GtkWidget *look);

/* Icon names for state. */
const char *andesite_wifi_icon(guint strength, gboolean secured);
const char *andesite_battery_icon(double percent, const char *state);
const char *andesite_volume_icon(double volume, gboolean muted);

char *andesite_format_duration(gint64 seconds);   /* "2 h 10 min" */

G_END_DECLS
