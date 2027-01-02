/* andesite-shell: everything around the windows. One process per session.
 *
 * Each file owns one part of the screen and keeps its state to itself; this header
 * lists what the parts ask of each other. All of it runs in the main thread. */
#pragma once
#include <andesite.h>
#include <audio.h>
#include <gdk/wayland/gdkwayland.h>
#include <gio/gdesktopappinfo.h>
#include <gtk4-layer-shell.h>

/* --- main.c --------------------------------------------------------------- */
#define TASKBAR_HEIGHT 48
#define MENUBAR_HEIGHT 28
GtkApplication *shell_app(void);
void shell_set_locked(gboolean locked);          /* D-Bus property */
GDBusConnection *shell_bus(void);

/* --- wl.c: Wayland protocols GTK does not cover ---------------------------- */
void wl_init(void);
void wl_screens_power(gboolean on);
/* A colour temperature for all screens; 6500 is neutral. FALSE: not supported. */
gboolean wl_set_temperature(int kelvin);
/* `fn(TRUE)` after `ms` without input, `fn(FALSE)` at the next input. Free with wl_idle_remove(). */
typedef void (*IdleFunc)(gboolean idle, gpointer data);
typedef struct IdleTimer IdleTimer;
IdleTimer *wl_idle_add(guint ms, IdleFunc fn, gpointer data);
void wl_idle_remove(IdleTimer *timer);

/* --- windows.c: open windows ---------------------------------------------- */
#define SHELL_TYPE_WINDOW (shell_window_get_type())
G_DECLARE_FINAL_TYPE(ShellWindow, shell_window, SHELL, WINDOW, GObject)
const char *shell_window_title(ShellWindow *self);
const char *shell_window_app_id(ShellWindow *self);
const char *shell_window_identifier(ShellWindow *self);  /* for screen capture; may be NULL */
gboolean shell_window_is_active(ShellWindow *self);
gboolean shell_window_is_minimized(ShellWindow *self);
gboolean shell_window_is_maximized(ShellWindow *self);
gboolean shell_window_is_fullscreen(ShellWindow *self);
void shell_window_activate(ShellWindow *self);
void shell_window_minimize(ShellWindow *self, gboolean minimized);
void shell_window_maximize(ShellWindow *self, gboolean maximized);
void shell_window_close(ShellWindow *self);
GListModel *windows_list(void);                  /* oldest first */
/* `fn` after any window appears, changes or goes away; calls are merged. */
void windows_watch(gpointer lifetime, AndesiteFunc fn, gpointer data);
void windows_show_desktop(void);                 /* minimize all, or bring them back */

/* --- apps.c: installed programs -------------------------------------------- */
GPtrArray *apps_all(void);                       /* GDesktopAppInfo by name; owned by apps.c */
GDesktopAppInfo *apps_get(const char *desktop_id);        /* borrowed, or NULL */
GDesktopAppInfo *apps_for_window(const char *app_id);     /* borrowed, or NULL */
void apps_watch(gpointer lifetime, AndesiteFunc fn, gpointer data);
void apps_launch(GDesktopAppInfo *app, const char *action);
void apps_set_pinned(const char *key, const char *desktop_id, gboolean pinned);
gboolean apps_is_pinned(const char *key, const char *desktop_id);
void apps_set_image(GtkImage *image, GDesktopAppInfo *app);
/* Menu for a right click on an app, shown at the widget. */
void apps_popup_menu(GtkWidget *widget, GDesktopAppInfo *app, double x, double y);

/* --- panel.c: a card that opens at an edge and closes on a click elsewhere --- */
typedef struct Panel Panel;
/* `opened` runs each time before it shows, `closed` after it hides; both may be NULL. */
Panel *panel_new(const char *name, const char *title, GtkWidget *content, GtkAlign halign, GtkAlign valign,
                 AndesiteFunc opened, AndesiteFunc closed);
void panel_open(Panel *self, GdkMonitor *monitor);        /* NULL: where the user is */
void panel_close(Panel *self);
void panel_toggle(Panel *self, GdkMonitor *monitor);
gboolean panel_is_open(Panel *self);
GtkWindow *panel_window(Panel *self);
void panels_close_all(void);
void panels_watch(gpointer lifetime, AndesiteFunc fn, gpointer data);
GtkWindow *layer_window_new(const char *name, const char *title, GtkLayerShellLayer layer, GdkMonitor *monitor);
/* Run `fn` for each monitor now and whenever one is connected. */
typedef void (*MonitorFunc)(GdkMonitor *monitor);
void monitors_each(MonitorFunc fn);

/* --- Parts ---------------------------------------------------------------- */
void taskbar_init(void);                         /* or the dock */
void menubar_init(void);                         /* above, on the desktop with a dock */
int dock_zone(void);                             /* what windows leave free for it, in pixels */
/* Network, sound, battery and clock, which open their cards. `compact`: on one line. */
GtkWidget *status_new(GdkMonitor *monitor, gboolean compact);
void tray_init(void);                            /* icons of programs without a window */
GtkWidget *tray_new(int icon_size);
void start_init(void);
void start_toggle(GdkMonitor *monitor);          /* on the desktop with a dock: all programs */
void start_search(GdkMonitor *monitor);          /* there: only the search field */
void start_run(void);
gboolean start_is_open(void);
gboolean start_covers_screen(void);              /* menu bar and dock have to be above it then */
void quick_init(void);
void quick_toggle(GdkMonitor *monitor);
gboolean quick_is_open(void);
void center_init(void);                          /* calendar and notification history */
void center_toggle(GdkMonitor *monitor);
gboolean center_is_open(void);
void desktop_init(void);                         /* wallpaper */
void desktop_show_dimmed(GtkPicture *picture);   /* for the lock screen, which does not wait for it */
void osd_show(const char *kind, double value, const char *text);
void power_menu(void);
/* Each asks first when windows are open. */
typedef enum { POWER_LOG_OUT, POWER_RESTART, POWER_OFF } PowerAction;
void power_ask(PowerAction action);
void power_suspend(void);
GtkWidget *menu_popup(GtkWidget *widget, GMenuModel *menu, const char *prefix, GActionGroup *actions, double x, double y);
void lock_init(void);                            /* locks again after a crash */
void lock_screen(void);
gboolean lock_is_locked(void);
void idle_init(void);                            /* lock, screen off, suspend, night light */
void watch_init(void);                           /* battery, updates, drives */
/* Ask for a password; `done(granted)` runs once. `program` is a display name or NULL. */
typedef void (*AuthFunc)(gboolean granted, gpointer data);
void auth_ask(const char *system_bus_name, const char *program, GIcon *icon, const char *reason,
              AuthFunc done, gpointer data);
/* mode: screen, area, window. `done` gets the path, or NULL. */
typedef void (*ShotFunc)(const char *path, gpointer data);
/* Picture of one window for previews, at most `size` pixels wide and high; `fn` gets NULL when the compositor cannot do it. */
typedef void (*ThumbnailFunc)(GdkTexture *texture, gpointer data);
void screenshot_window(ShellWindow *window, int size, GCancellable *cancellable, ThumbnailFunc fn, gpointer data);
void screenshot_take(const char *mode, ShotFunc done, gpointer data);
/* The texture, or a smaller copy that is at most `size` pixels wide and high. For threads. */
GdkTexture *texture_shrink(GdkTexture *t, int size);

/* --- notify.c ------------------------------------------------------------- */
#define SHELL_TYPE_NOTIFICATION (shell_notification_get_type())
G_DECLARE_FINAL_TYPE(ShellNotification, shell_notification, SHELL, NOTIFICATION, GObject)
void notify_init(void);
GListModel *notify_history(void);                /* ShellNotification, newest first */
guint notify_unread(void);
void notify_mark_read(void);
void notify_clear(void);
void notify_watch(gpointer lifetime, AndesiteFunc fn, gpointer data);
GtkWidget *notify_card_new(ShellNotification *n, gboolean popup);
void notify_card_refresh(GtkWidget *card, ShellNotification *n); /* how long ago it came */
/* A notification of the shell itself. `actions`: "id", "Label", ..., NULL. `tag` replaces an earlier
 * one with the same tag. `fn` gets the action's id, "default" for a click on the card. */
typedef void (*NotifyFunc)(const char *action, gpointer data);
void notify_send(const char *tag, const char *icon, const char *summary, const char *body,
                 const char *const *actions, gboolean urgent, NotifyFunc fn, gpointer data, GDestroyNotify destroy);
GPtrArray *notify_lock_summary(void);            /* "Mail: 2 notifications"; free it */

/* --- search.c ------------------------------------------------------------- */
typedef enum { RESULT_APP, RESULT_SETTING, RESULT_CALC, RESULT_FILE, RESULT_PACKAGE, RESULT_COMMAND } ResultKind;
typedef struct {
    ResultKind kind;
    char *title, *subtitle, *target;             /* desktop ID, page, text, path, package, command */
    GIcon *icon;
    double score;
} SearchResult;
void search_result_free(SearchResult *r);
/* `fn` runs once per source with its results (transfer none), until cancelled. */
typedef void (*SearchFunc)(ResultKind source, GPtrArray *results, gpointer data);
void search_run(const char *text, GCancellable *cancellable, SearchFunc fn, gpointer data);

/* --- Watcher lists -------------------------------------------------------- */
typedef struct { GSList *items; guint idle; } Watchers;
void watchers_add(Watchers *w, gpointer lifetime, AndesiteFunc fn, gpointer data); /* calls fn once now */
void watchers_notify(Watchers *w);               /* later, once for many changes */
