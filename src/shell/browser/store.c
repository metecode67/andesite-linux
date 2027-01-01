#include "store.h"
#include <errno.h>
#include <glib/gstdio.h>
#include <sqlite3.h>

/* Keep the retention boundary identical for reads, revisits and pruning. */
#define HISTORY_CUTOFF "unixepoch() - 366*86400"
#define PRUNE_BATCH 1000

static sqlite3 *db;
static char *history_path;
static GKeyFile *config;
static char *config_path, *session_path;

static void forget_session(void)
{
    if (g_unlink(session_path) != 0 && errno != ENOENT)
        g_warning("Cannot remove saved tabs: %s", g_strerror(errno));
}

GKeyFile *store_load_session(void)
{
    g_autoptr(GKeyFile) file = g_key_file_new();
    if (!pref_bool("restore", TRUE) || !g_key_file_load_from_file(file, session_path, G_KEY_FILE_NONE, NULL))
        return NULL;
    return g_steal_pointer(&file);
}

void store_save_session(GKeyFile *windows)
{
    /* A delayed save may still fire after the preference changed. */
    if (!pref_bool("restore", TRUE))
        return;
    gsize len;
    g_autofree char *data = g_key_file_to_data(windows, &len, NULL);
    if (!len) {
        forget_session();
        return;
    }
    g_autofree char *dir = g_path_get_dirname(session_path);
    g_autoptr(GError) error = NULL;
    if (g_mkdir_with_parents(dir, 0700) != 0)
        g_warning("Cannot create the browser state directory: %s", g_strerror(errno));
    else if (!g_file_set_contents_full(session_path, data, len, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error))
        g_warning("Cannot save tabs: %s", error->message);
}

void entry_free(Entry *e)
{
    g_free(e->uri);
    g_free(e->title);
    g_free(e);
}

static sqlite3_stmt *query(const char *sql)
{
    sqlite3_stmt *s = NULL;
    if (db && sqlite3_prepare_v2(db, sql, -1, &s, NULL) != SQLITE_OK)
        g_warning("history: %s", sqlite3_errmsg(db));
    return s;
}

static void text(sqlite3_stmt *s, int at, const char *value) { sqlite3_bind_text(s, at, value ? value : "", -1, SQLITE_TRANSIENT); }

static void run(sqlite3_stmt *s)
{
    if (!s)
        return;
    if (sqlite3_step(s) != SQLITE_DONE)
        g_warning("history: %s", sqlite3_errmsg(db));
    sqlite3_finalize(s);
}

static GPtrArray *collect(sqlite3_stmt *s)
{
    GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
    while (s && sqlite3_step(s) == SQLITE_ROW) {
        Entry *e = g_new0(Entry, 1);
        e->uri = g_strdup((const char *)sqlite3_column_text(s, 0));
        e->title = g_strdup((const char *)sqlite3_column_text(s, 1));
        e->time = sqlite3_column_int64(s, 2);
        g_ptr_array_add(out, e);
    }
    sqlite3_finalize(s);
    return out;
}

/* A LIKE pattern that finds the text itself anywhere. */
static char *pattern(const char *t)
{
    g_autoptr(GString) p = g_string_new("%");
    for (; *t; t++) {
        if (*t == '%' || *t == '_' || *t == '\\')
            g_string_append_c(p, '\\');
        g_string_append_c(p, *t);
    }
    g_string_append_c(p, '%');
    return g_string_free(g_steal_pointer(&p), FALSE);
}

void store_init(void)
{
    g_autofree char *dir = g_build_filename(g_get_user_data_dir(), "andesite-browser", NULL);
    g_autofree char *path = g_build_filename(dir, "history.db", NULL);
    g_autofree char *config_dir = g_build_filename(g_get_user_config_dir(), "andesite", NULL);
    g_mkdir_with_parents(dir, 0700);
    g_mkdir_with_parents(config_dir, 0700);
    g_clear_pointer(&history_path, g_free);
    history_path = g_strdup(path);
    config_path = g_build_filename(config_dir, "browser.ini", NULL);
    config = g_key_file_new();
    g_key_file_load_from_file(config, config_path, G_KEY_FILE_NONE, NULL);
    session_path = g_build_filename(g_get_user_state_dir(), "andesite", "browser-session", NULL);
    if (!pref_bool("restore", TRUE))
        forget_session(); /* remove snapshots left by older versions */
    char *error = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK ||
        sqlite3_exec(db, "PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA secure_delete=ON;"
            "CREATE TABLE IF NOT EXISTS history(uri TEXT PRIMARY KEY, title TEXT NOT NULL, visits INTEGER NOT NULL, last INTEGER NOT NULL);"
            "CREATE INDEX IF NOT EXISTS history_last ON history(last);"
            "CREATE TABLE IF NOT EXISTS bookmarks(uri TEXT PRIMARY KEY, title TEXT NOT NULL, added INTEGER NOT NULL);", NULL, NULL, &error) != SQLITE_OK) {
        /* A broken file must not keep anybody from browsing. */
        g_warning("history: %s", error ? error : sqlite3_errmsg(db));
        sqlite3_free(error);
        sqlite3_close(db);
        db = NULL;
        return;
    }
    sqlite3_busy_timeout(db, 2000);
}

void store_close(void)
{
    if (db)
        sqlite3_close(db);
    db = NULL;
    g_clear_pointer(&history_path, g_free);
    g_clear_pointer(&config, g_key_file_unref);
    g_clear_pointer(&config_path, g_free);
    g_clear_pointer(&session_path, g_free);
}

void store_visit(const char *uri, const char *title)
{
    if (!g_str_has_prefix(uri, "http"))
        return;
    sqlite3_stmt *s = query("INSERT INTO history VALUES(?1, ?2, 1, unixepoch()) ON CONFLICT(uri) DO UPDATE SET "
                            "visits = CASE WHEN last < " HISTORY_CUTOFF " THEN 1 ELSE visits + 1 END, last = unixepoch(), "
                            "title = CASE WHEN last >= " HISTORY_CUTOFF " AND ?2 = '' THEN title ELSE ?2 END");
    if (s) { text(s, 1, uri); text(s, 2, title); }
    run(s);
}

void store_title(const char *uri, const char *title)
{
    sqlite3_stmt *s = query("UPDATE history SET title = ?2 WHERE uri = ?1");
    if (s) { text(s, 1, uri); text(s, 2, title); }
    run(s);
}

static GPtrArray *entries_empty(void)
{
    return g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
}

static GPtrArray *history_on(sqlite3 *conn, const char *t, int limit)
{
    GPtrArray *empty = entries_empty();
    if (!conn || !t)
        return empty;
    g_autofree char *p = pattern(t);
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(conn, "SELECT uri, title, last FROM history WHERE last >= " HISTORY_CUTOFF " AND (uri LIKE ?1 ESCAPE '\\' OR title LIKE ?1 ESCAPE '\\') "
                           "ORDER BY last DESC LIMIT ?2", -1, &s, NULL) != SQLITE_OK)
        return empty;
    text(s, 1, p);
    sqlite3_bind_int(s, 2, limit);
    GPtrArray *out = collect(s);
    g_ptr_array_unref(empty);
    return out;
}

static GPtrArray *bookmarks_on(sqlite3 *conn, const char *t)
{
    GPtrArray *empty = entries_empty();
    if (!conn || !t)
        return empty;
    g_autofree char *p = pattern(t);
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(conn, "SELECT uri, title, added FROM bookmarks WHERE uri LIKE ?1 ESCAPE '\\' OR title LIKE ?1 ESCAPE '\\' "
                           "ORDER BY title COLLATE NOCASE", -1, &s, NULL) != SQLITE_OK)
        return empty;
    text(s, 1, p);
    GPtrArray *out = collect(s);
    g_ptr_array_unref(empty);
    return out;
}

GPtrArray *store_history(const char *t, int limit)
{
    return history_on(db, t, limit);
}

GPtrArray *store_bookmarks(const char *t)
{
    return bookmarks_on(db, t);
}

GPtrArray *store_top(int limit)
{
    sqlite3_stmt *s = query("SELECT uri, title, last FROM history WHERE visits > 1 AND length(uri) < 120 AND last > unixepoch() - 60*86400 "
                            "ORDER BY visits DESC, last DESC LIMIT ?1");
    if (s) sqlite3_bind_int(s, 1, limit);
    return collect(s);
}

static GPtrArray *suggest_on(sqlite3 *conn, const char *t, int limit, gboolean include_history)
{
    GPtrArray *empty = entries_empty();
    if (!conn || !t)
        return empty;
    g_autofree char *p = pattern(t);
    sqlite3_stmt *s = NULL;
    if (sqlite3_prepare_v2(conn, "SELECT uri, max(title), max(time) FROM ("
        "SELECT uri, title, added AS time, 50 AS weight FROM bookmarks WHERE uri LIKE ?1 ESCAPE '\\' OR title LIKE ?1 ESCAPE '\\' UNION ALL "
        "SELECT uri, title, last, visits * 10.0 / (1 + (unixepoch() - last) / 86400.0 / 7) FROM history WHERE ?4 AND last >= " HISTORY_CUTOFF " AND (uri LIKE ?1 ESCAPE '\\' OR title LIKE ?1 ESCAPE '\\')) "
        "GROUP BY uri ORDER BY sum(weight) + (instr(uri, '://' || ?3) > 0 OR instr(uri, '://www.' || ?3) > 0) * 100 - length(uri) / 50.0 DESC LIMIT ?2",
        -1, &s, NULL) != SQLITE_OK)
        return empty;
    text(s, 1, p);
    sqlite3_bind_int(s, 2, limit);
    text(s, 3, t);
    sqlite3_bind_int(s, 4, include_history);
    GPtrArray *out = collect(s);
    g_ptr_array_unref(empty);
    return out;
}

GPtrArray *store_suggest(const char *t, int limit, gboolean include_history)
{
    return suggest_on(db, t, limit, include_history);
}

typedef enum { QUERY_SUGGEST, QUERY_HISTORY, QUERY_BOOKMARKS } QueryKind;
typedef struct {
    char *path, *text;
    int limit;
    gboolean include_history;
    QueryKind kind;
} QueryJob;

static void query_job_free(QueryJob *j)
{
    g_free(j->path);
    g_free(j->text);
    g_free(j);
}

static int query_cancelled(void *data)
{
    return data && g_cancellable_is_cancelled(data);
}

static void query_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
    QueryJob *j = data;
    if (g_task_return_error_if_cancelled(task))
        return;
    sqlite3 *conn = NULL;
    int rc = j->path ? sqlite3_open_v2(j->path, &conn, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, NULL) : SQLITE_CANTOPEN;
    GPtrArray *out = NULL;
    if (rc == SQLITE_OK) {
        sqlite3_busy_timeout(conn, 2000);
        if (cancellable)
            sqlite3_progress_handler(conn, 1000, query_cancelled, cancellable);
        if (j->kind == QUERY_HISTORY)
            out = history_on(conn, j->text, j->limit);
        else if (j->kind == QUERY_BOOKMARKS)
            out = bookmarks_on(conn, j->text);
        else
            out = suggest_on(conn, j->text, j->limit, j->include_history);
    }
    if (conn)
        sqlite3_close(conn);
    if (g_task_return_error_if_cancelled(task)) {
        if (out)
            g_ptr_array_unref(out);
        return;
    }
    if (!out)
        out = entries_empty();
    g_task_return_pointer(task, out, (GDestroyNotify)g_ptr_array_unref);
}

static void start_query(QueryKind kind, const char *text, int limit, gboolean include_history, GCancellable *cancellable,
                        GAsyncReadyCallback callback, gpointer data)
{
    GTask *task = g_task_new(NULL, cancellable, callback, data);
    QueryJob *j = g_new0(QueryJob, 1);
    j->path = g_strdup(history_path);
    j->text = g_strdup(text ? text : "");
    j->limit = limit;
    j->include_history = include_history;
    j->kind = kind;
    g_task_set_task_data(task, j, (GDestroyNotify)query_job_free);
    g_task_run_in_thread(task, query_thread);
    g_object_unref(task);
}

void store_suggest_async(const char *text, int limit, gboolean include_history, GCancellable *cancellable,
                         GAsyncReadyCallback callback, gpointer data)
{
    start_query(QUERY_SUGGEST, text, limit, include_history, cancellable, callback, data);
}

GPtrArray *store_suggest_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

void store_history_async(const char *text, int limit, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
    start_query(QUERY_HISTORY, text, limit, TRUE, cancellable, callback, data);
}

GPtrArray *store_history_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

void store_bookmarks_async(const char *text, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
    start_query(QUERY_BOOKMARKS, text, 0, TRUE, cancellable, callback, data);
}

GPtrArray *store_bookmarks_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

static void checkpoint(void)
{
    if (db)
        sqlite3_exec(db, "PRAGMA wal_checkpoint(TRUNCATE)", NULL, NULL, NULL);
}

void store_forget(const char *uri)
{
    sqlite3_stmt *s = query("DELETE FROM history WHERE uri = ?1");
    if (s) text(s, 1, uri);
    run(s);
    /* Leave no copy of the removed page in the write-ahead log. */
    checkpoint();
}

void store_forget_since(gint64 since)
{
    sqlite3_stmt *s = query("DELETE FROM history WHERE last >= ?1");
    if (s) sqlite3_bind_int64(s, 1, since);
    run(s);
    checkpoint();
}

typedef enum { WRITE_FORGET, WRITE_FORGET_SINCE, WRITE_BOOKMARK, WRITE_PRUNE } WriteKind;
typedef struct {
    char *path, *uri, *title;
    gint64 since;
    gboolean on, prune_changed;
    WriteKind kind;
} WriteJob;

static void write_job_free(WriteJob *j)
{
    g_free(j->path);
    g_free(j->uri);
    g_free(j->title);
    g_free(j);
}

static void write_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
    WriteJob *j = data;
    if (g_task_return_error_if_cancelled(task))
        return;
    sqlite3 *conn = NULL;
    int rc = j->path ? sqlite3_open_v2(j->path, &conn, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX, NULL) : SQLITE_CANTOPEN;
    if (rc != SQLITE_OK) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "history: %s", conn ? sqlite3_errmsg(conn) : "not open");
        if (conn)
            sqlite3_close(conn);
        return;
    }
    sqlite3_busy_timeout(conn, 2000);
    if (cancellable)
        sqlite3_progress_handler(conn, 1000, query_cancelled, cancellable);
    /* Use the same deletion policy on this connection as on the main one. */
    if (sqlite3_exec(conn, "PRAGMA secure_delete=ON", NULL, NULL, NULL) != SQLITE_OK) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "history: %s", sqlite3_errmsg(conn));
        sqlite3_close(conn);
        return;
    }
    if (j->kind == WRITE_PRUNE) {
        /* A worker executes only one short transaction. The next batch waits
         * for a low-priority main-context completion, so a visit already
         * waiting to write can finish before the worker reclaims the lock. */
        sqlite3_stmt *s = NULL;
        gboolean ok = sqlite3_exec(conn, "PRAGMA synchronous=NORMAL", NULL, NULL, NULL) == SQLITE_OK &&
            sqlite3_prepare_v2(conn, "DELETE FROM history WHERE rowid IN (SELECT rowid FROM history "
                               "WHERE last < " HISTORY_CUTOFF " LIMIT ?1)", -1, &s, NULL) == SQLITE_OK;
        if (ok) {
            sqlite3_bind_int(s, 1, PRUNE_BATCH);
            ok = sqlite3_step(s) == SQLITE_DONE;
        }
        int changes = sqlite3_changes(conn);
        sqlite3_finalize(s);
        /* Truncation must not take the writer lock and wait for an existing
         * reader. If busy, ordinary WAL checkpoint/close reclaims the log. */
        if (ok && changes < PRUNE_BATCH && (changes || j->prune_changed)) {
            sqlite3_busy_timeout(conn, 0);
            sqlite3_exec(conn, "PRAGMA wal_checkpoint(TRUNCATE)", NULL, NULL, NULL);
        }
        if (!ok)
            g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "history: %s", sqlite3_errmsg(conn));
        else
            g_task_return_int(task, changes);
        sqlite3_close(conn);
        return;
    }
    static GMutex write_lock; /* serialize Library writes */
    g_mutex_lock(&write_lock);
    gboolean ok = TRUE;
    sqlite3_stmt *s = NULL;
    const char *sql = j->kind == WRITE_FORGET ? "DELETE FROM history WHERE uri = ?1"
                    : j->kind == WRITE_FORGET_SINCE ? "DELETE FROM history WHERE last >= ?1"
                    : j->on ? "INSERT OR REPLACE INTO bookmarks VALUES(?1, ?2, unixepoch())"
                    : "DELETE FROM bookmarks WHERE uri = ?1";
    ok = sqlite3_prepare_v2(conn, sql, -1, &s, NULL) == SQLITE_OK;
    if (ok) {
        if (j->kind == WRITE_FORGET)
            text(s, 1, j->uri);
        else if (j->kind == WRITE_FORGET_SINCE)
            sqlite3_bind_int64(s, 1, j->since);
        else {
            text(s, 1, j->uri);
            if (j->on)
                text(s, 2, j->title && *j->title ? j->title : j->uri);
        }
        ok = sqlite3_step(s) == SQLITE_DONE;
    }
    sqlite3_finalize(s);
    if (ok && j->kind != WRITE_BOOKMARK)
        sqlite3_exec(conn, "PRAGMA wal_checkpoint(TRUNCATE)", NULL, NULL, NULL);
    g_autofree char *failure = ok ? NULL : g_strdup(sqlite3_errmsg(conn));
    g_mutex_unlock(&write_lock);
    sqlite3_close(conn);
    if (!ok) {
        if (!g_task_return_error_if_cancelled(task))
            g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "history: %s", failure);
        return;
    }
    g_task_return_boolean(task, TRUE);
}

static void start_write(WriteKind kind, const char *uri, const char *title, gboolean on, gint64 since,
                        GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
    GTask *task = g_task_new(NULL, cancellable, callback, data);
    WriteJob *j = g_new0(WriteJob, 1);
    j->path = g_strdup(history_path);
    j->uri = g_strdup(uri);
    j->title = g_strdup(title);
    j->on = on;
    j->since = since;
    j->kind = kind;
    g_task_set_task_data(task, j, (GDestroyNotify)write_job_free);
    g_task_run_in_thread(task, write_thread);
    g_object_unref(task);
}

static void start_prune_batch(GTask *overall, gboolean changed);

static void prune_batch_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GTask) overall = data;
    g_autoptr(GError) error = NULL;
    gssize changes = g_task_propagate_int(G_TASK(result), &error);
    if (error)
        g_task_return_error(overall, g_steal_pointer(&error));
    else if (changes == PRUNE_BATCH)
        start_prune_batch(overall, TRUE);
    else
        g_task_return_boolean(overall, TRUE);
}

static void start_prune_batch(GTask *overall, gboolean changed)
{
    GTask *batch = g_task_new(NULL, NULL, prune_batch_done, g_object_ref(overall));
    WriteJob *j = g_new0(WriteJob, 1);
    j->path = g_strdup(g_task_get_task_data(overall));
    j->kind = WRITE_PRUNE;
    j->prune_changed = changed;
    g_task_set_task_data(batch, j, (GDestroyNotify)write_job_free);
    g_task_set_priority(batch, G_PRIORITY_LOW);
    g_task_run_in_thread(batch, write_thread);
    g_object_unref(batch);
}

void store_prune_async(GAsyncReadyCallback callback, gpointer data)
{
    GTask *overall = g_task_new(NULL, NULL, callback, data);
    g_task_set_task_data(overall, g_strdup(history_path), g_free);
    start_prune_batch(overall, FALSE);
    g_object_unref(overall);
}

gboolean store_prune_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}

void store_forget_async(const char *uri, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
    start_write(WRITE_FORGET, uri, NULL, FALSE, 0, cancellable, callback, data);
}

gboolean store_forget_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}

void store_forget_since_async(gint64 since, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
    start_write(WRITE_FORGET_SINCE, NULL, NULL, FALSE, since, cancellable, callback, data);
}

gboolean store_forget_since_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}

void store_set_bookmark_async(const char *uri, const char *title, gboolean on, GCancellable *cancellable,
                              GAsyncReadyCallback callback, gpointer data)
{
    start_write(WRITE_BOOKMARK, uri, title, on, 0, cancellable, callback, data);
}

gboolean store_set_bookmark_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_boolean(G_TASK(result), error);
}

gboolean store_is_bookmark(const char *uri)
{
    sqlite3_stmt *s = query("SELECT 1 FROM bookmarks WHERE uri = ?1");
    if (!s)
        return FALSE;
    text(s, 1, uri);
    gboolean found = sqlite3_step(s) == SQLITE_ROW;
    sqlite3_finalize(s);
    return found;
}

void store_set_bookmark(const char *uri, const char *title, gboolean on)
{
    sqlite3_stmt *s = query(on ? "INSERT OR REPLACE INTO bookmarks VALUES(?1, ?2, unixepoch())" : "DELETE FROM bookmarks WHERE uri = ?1");
    if (s) {
        text(s, 1, uri);
        if (on)
            text(s, 2, title && *title ? title : uri);
    }
    run(s);
}

/* --- Preferences and site choices ------------------------------------------ */

static void save(void)
{
    g_autoptr(GError) error = NULL;
    if (!g_key_file_save_to_file(config, config_path, &error))
        g_warning("%s", error->message);
}

char *origin_of(const char *uri)
{
    g_autoptr(GUri) u = uri ? g_uri_parse(uri, G_URI_FLAGS_NON_DNS, NULL) : NULL;
    if (!u || !g_uri_get_host(u) || !*g_uri_get_host(u))
        return NULL;
    const char *raw_scheme = g_uri_get_scheme(u);
    /* Schemes and hosts are case-insensitive, and http:80/https:443 are the same as no port. */
    g_autofree char *scheme = raw_scheme ? g_ascii_strdown(raw_scheme, -1) : NULL;
    g_autofree char *host = g_ascii_strdown(g_uri_get_host(u), -1);
    int port = g_uri_get_port(u);
    if ((g_str_equal(scheme ? scheme : "", "http") && port == 80) ||
        (g_str_equal(scheme ? scheme : "", "https") && port == 443))
        port = -1;
    return g_uri_join(G_URI_FLAGS_NONE, scheme, NULL, host, port, "", NULL, NULL);
}

/* "[" and "]" cannot be in a group name; escaping "%" as well keeps the
 * round trip unambiguous. Ordinary origins keep their old names. */
static char *site_group(const char *origin)
{
    if (!origin || !*origin || !g_utf8_validate(origin, -1, NULL))
        return NULL;
    g_autoptr(GString) out = g_string_new(NULL);
    for (const unsigned char *p = (const unsigned char *)origin; *p; p++) {
        if (*p == '%' || *p == '[' || *p == ']' || *p < 0x20 || *p == 0x7f)
            g_string_append_printf(out, "%%%02X", *p);
        else
            g_string_append_c(out, (char)*p);
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

char *store_site(const char *origin, const char *key)
{
    g_autofree char *group = site_group(origin);
    char *v = group ? g_key_file_get_string(config, group, key, NULL) : NULL;
    return v ? v : g_strdup("");
}

void store_set_site(const char *origin, const char *key, const char *value)
{
    g_autofree char *group = site_group(origin);
    if (!group)
        return;
    if (value) g_key_file_set_string(config, group, key, value);
    else g_key_file_remove_key(config, group, key, NULL);
    save();
}

void store_forget_sites(void)
{
    g_auto(GStrv) groups = g_key_file_get_groups(config, NULL);
    for (char **g = groups; *g; g++)
        if (!g_str_equal(*g, "Preferences"))
            g_key_file_remove_group(config, *g, NULL);
    save();
}

SiteDecision store_site_decision(const char *origin, const char *keys[])
{
    if (!keys || !keys[0])
        return SITE_ASK;
    gboolean all_allowed = TRUE;
    for (int i = 0; keys[i]; i++) {
        g_autofree char *choice = store_site(origin, keys[i]);
        if (g_str_equal(choice, "block"))
            return SITE_BLOCK;
        /* Screen sharing always asks; one stored "allow" must not answer for another permission either. */
        if (g_str_equal(keys[i], "screen") || !g_str_equal(choice, "allow"))
            all_allowed = FALSE;
    }
    return all_allowed ? SITE_ALLOW : SITE_ASK;
}

char *pref_get(const char *key, const char *fallback)
{
    char *v = g_key_file_get_string(config, "Preferences", key, NULL);
    return v ? v : g_strdup(fallback);
}

gboolean pref_bool(const char *key, gboolean fallback)
{
    g_autofree char *v = pref_get(key, fallback ? "true" : "false");
    return g_str_equal(v, "true");
}

void pref_set(const char *key, const char *value)
{
    g_key_file_set_string(config, "Preferences", key, value);
    if (g_str_equal(key, "restore") && !pref_bool("restore", TRUE))
        forget_session();
    save();
}
