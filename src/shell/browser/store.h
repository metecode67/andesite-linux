#pragma once
#include <gio/gio.h>

/* --- store.c: history, bookmarks, site choices, preferences ---------------- */
typedef struct { char *uri, *title; gint64 time; } Entry;
void entry_free(Entry *e);
void store_init(void);
void store_close(void);
/* Startup maintenance off the main loop; reads already exclude expired history. */
void store_prune_async(GAsyncReadyCallback callback, gpointer data);
gboolean store_prune_finish(GAsyncResult *result, GError **error);
void store_visit(const char *uri, const char *title);
void store_title(const char *uri, const char *title);
GPtrArray *store_history(const char *text, int limit);     /* newest first */
GPtrArray *store_top(int limit);                           /* most visited */
GPtrArray *store_suggest(const char *text, int limit, gboolean include_history);
/* Run a suggestion lookup off the main loop; cancel it when the typed text changes. */
void store_suggest_async(const char *text, int limit, gboolean include_history, GCancellable *cancellable,
                         GAsyncReadyCallback callback, gpointer data);
GPtrArray *store_suggest_finish(GAsyncResult *result, GError **error);
void store_history_async(const char *text, int limit, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);
GPtrArray *store_history_finish(GAsyncResult *result, GError **error);
void store_bookmarks_async(const char *text, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);
GPtrArray *store_bookmarks_finish(GAsyncResult *result, GError **error);
void store_forget(const char *uri);
void store_forget_since(gint64 since);                     /* seconds; 0: everything */
/* The same, off the main loop. A history delete also truncates the WAL. */
void store_forget_async(const char *uri, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);
gboolean store_forget_finish(GAsyncResult *result, GError **error);
void store_forget_since_async(gint64 since, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);
gboolean store_forget_since_finish(GAsyncResult *result, GError **error);
GPtrArray *store_bookmarks(const char *text);
gboolean store_is_bookmark(const char *uri);
void store_set_bookmark(const char *uri, const char *title, gboolean on);
void store_set_bookmark_async(const char *uri, const char *title, gboolean on, GCancellable *cancellable,
                              GAsyncReadyCallback callback, gpointer data);
gboolean store_set_bookmark_finish(GAsyncResult *result, GError **error);
/* Per site ("https://example.org") choices. "" when nothing was chosen. */
char *store_site(const char *origin, const char *key);
void store_set_site(const char *origin, const char *key, const char *value);  /* NULL forgets */
void store_forget_sites(void);
/* How to answer a request that needs every key in a NULL-terminated list. */
typedef enum { SITE_ASK, SITE_ALLOW, SITE_BLOCK } SiteDecision;
SiteDecision store_site_decision(const char *origin, const char *keys[]);
char *origin_of(const char *uri);                          /* NULL if none */
/* Preferences: "search", "restore", "block", "https". */
char *pref_get(const char *key, const char *fallback);
gboolean pref_bool(const char *key, gboolean fallback);
void pref_set(const char *key, const char *value);

/* Previous regular windows. No session is kept while restoration is off. */
GKeyFile *store_load_session(void);
void store_save_session(GKeyFile *windows);
