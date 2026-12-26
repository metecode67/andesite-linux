/* org.andesite.Browser: a small window around WebKit. */
#pragma once
#include <andesite.h>
#include <webkit/webkit.h>

/* --- address.c (no GTK, tested alone) ------------------------------------- */
/* What to open for typed text: an address, or a search with `search` ("https://.../?q=%s"). */
char *address_from_input(const char *text, const char *search);
/* An address as people should see it: no "https://", no trailing slash, no control characters. */
char *address_for_display(const char *uri);
gboolean address_is_web(const char *uri);        /* http, https, file, about, blob, data */
char *address_file_name(const char *suggested);  /* safe name for a download */

/* --- store.c: history, bookmarks, site choices, preferences ---------------- */
typedef struct { char *uri, *title; gint64 time; } Entry;
void entry_free(Entry *e);
void store_init(void);
void store_visit(const char *uri, const char *title);
void store_title(const char *uri, const char *title);
GPtrArray *store_history(const char *text, int limit);     /* newest first */
GPtrArray *store_top(int limit);                           /* most visited */
GPtrArray *store_suggest(const char *text, int limit);     /* bookmarks and history, best first */
void store_forget(const char *uri);
void store_forget_since(gint64 since);                     /* seconds; 0: everything */
GPtrArray *store_bookmarks(const char *text);
gboolean store_is_bookmark(const char *uri);
void store_set_bookmark(const char *uri, const char *title, gboolean on);
/* Per site ("https://example.org") choices. "" when nothing was chosen. */
char *store_site(const char *origin, const char *key);
void store_set_site(const char *origin, const char *key, const char *value);  /* NULL forgets */
void store_forget_sites(void);
char *origin_of(const char *uri);                          /* NULL if none */
/* Preferences: "search", "restore", "block", "https". */
char *pref_get(const char *key, const char *fallback);
gboolean pref_bool(const char *key, gboolean fallback);
void pref_set(const char *key, const char *value);

/* --- main.c --------------------------------------------------------------- */
GtkApplication *browser_app(void);
WebKitNetworkSession *browser_session(gboolean private);   /* borrowed */
WebKitWebContext *browser_context(void);
WebKitSettings *browser_settings(void);
WebKitUserContentFilter *browser_filter(void);             /* NULL until compiled */
void session_changed(void);                                /* save the open tabs soon */
void session_flush(void);                                  /* save them now, if something changed */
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
gboolean browser_tab_blocking(BrowserTab *self);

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
GtkWidget *downloads_button(void);
gboolean downloads_active(void);
void library_show(BrowserWindow *window, const char *page);      /* "history", "bookmarks" */
void prefs_show(BrowserWindow *window);
