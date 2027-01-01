/* org.andesite.Browser: a small window around WebKit. */
#pragma once
#include <andesite.h>
#include <webkit/webkit.h>
#include "store.h"

/* --- address.c (no GTK, tested alone) ------------------------------------- */
/* What to open for typed text: an address, or a search with `search` ("https://.../?q=%s"). */
char *address_from_input(const char *text, const char *search);
/* An address as people should see it: no "https://", no trailing slash, no control characters. */
char *address_for_display(const char *uri);
gboolean address_is_web(const char *uri);        /* http, https, file, about, blob, data */
char *address_file_name(const char *suggested);
char *address_download_path(const char *dir, const char *suggested);  /* free name, never a dangling symlink */
char *address_download_path_available(const char *dir, const char *suggested, GHashTable *taken);
/* Create dir (NULL: user Downloads) and pick a free path on a worker thread. */
void address_download_path_async(const char *dir, const char *suggested, GHashTable *taken,
                                 GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data);
char *address_download_path_finish(GAsyncResult *result, GError **error);

/* --- main.c --------------------------------------------------------------- */
GtkApplication *browser_app(void);
WebKitNetworkSession *browser_session(gboolean private);   /* borrowed */
WebKitWebContext *browser_context(void);
WebKitSettings *browser_settings(void);
WebKitUserContentFilter *browser_filter(void);             /* NULL until compiled */
void session_changed(void);                                /* save the open tabs soon */
void session_flush(void);                                  /* save them now, if something changed */
void browser_clear_website_data(GtkWidget *widget);        /* ordinary and private sessions */
const char *browser_search_url(void);
extern const struct SearchEngine { const char *id, *name, *url; } search_engines[];

/* --- tab.c ---------------------------------------------------------------- */
#define BROWSER_TYPE_TAB (browser_tab_get_type())
G_DECLARE_FINAL_TYPE(BrowserTab, browser_tab, BROWSER, TAB, GtkBox)
/* `related` shares the process of the page that opened it; may be NULL. */
BrowserTab *browser_tab_new(gboolean private, WebKitWebView *related);
WebKitWebView *browser_tab_view(BrowserTab *self);
gboolean browser_tab_is_private(BrowserTab *self);
void browser_tab_open(BrowserTab *self, const char *uri);
const char *browser_tab_uri(BrowserTab *self);             /* "" for a new tab */
char *browser_tab_title(BrowserTab *self);
gboolean browser_tab_is_start(BrowserTab *self);
gboolean browser_tab_has_problem(BrowserTab *self);         /* an error is shown instead of the page */
void browser_tab_show_find(BrowserTab *self);
void browser_tab_set_blocking(BrowserTab *self, gboolean on);
void browser_tab_refresh_filter(BrowserTab *self);            /* after the shared filter finishes compiling */
gboolean browser_tab_blocking(BrowserTab *self);
/* Hand a non-web URI (mailto:, magnet:, ...) to its application without blocking the caller. */
void browser_tab_open_external(BrowserTab *self, const char *uri);

/* --- window.c ------------------------------------------------------------- */
#define BROWSER_TYPE_WINDOW (browser_window_get_type())
G_DECLARE_FINAL_TYPE(BrowserWindow, browser_window, BROWSER, WINDOW, AdwApplicationWindow)
BrowserWindow *browser_window_new(gboolean private);
gboolean browser_window_is_private(BrowserWindow *self);
BrowserTab *browser_window_add(BrowserWindow *self, BrowserTab *tab, gboolean select, gboolean beside);
BrowserTab *browser_window_open(BrowserWindow *self, const char *uri, gboolean select); /* uri may be NULL */
void browser_window_go(BrowserWindow *self, const char *uri);    /* in the tab in front */
AdwTabView *browser_window_tabs(BrowserWindow *self);


/* --- downloads.c, library.c, prefs.c --------------------------------------- */
void downloads_watch(WebKitNetworkSession *session);
void downloads_bind(GtkMenuButton *button, WebKitNetworkSession *session);
void library_show(BrowserWindow *window, const char *page);      /* "history", "bookmarks" */
void prefs_show(BrowserWindow *window);
