/* Drive real Files actions and widgets with private folders. The only delays
 * are inside ordinary scratch bookmark writes and address metadata checks;
 * observe task completion so a merely late result cannot pass a test. */
#include <adwaita.h>
#include <glib/gstdio.h>
#include "andesite.h"

static const char *bookmarks, *slow_path;
static GThread *ui;
static GMutex gate;
static GCond resume_worker;
static gboolean paused, release_worker, block_write, block_stat, block_read, fail_read;
static guint bookmark_done, entry_done, volume_done, frames, places_started, places_done;
static GTask *volumes[3];
static guint n_volumes;
static gint completed_writes;
static void on_bookmark_done(GObject *, GAsyncResult *, gpointer);
static void on_entry_checked(GObject *, GAsyncResult *, gpointer);
static void on_places_loaded(GObject *, GAsyncResult *, gpointer);
static void observe_places(GObject *o, GAsyncResult *r, gpointer data)
{
  on_places_loaded(o, r, data);
  places_done++;
}
static void on_volumes(GObject *, GAsyncResult *, gpointer);
static void volume_received(GObject *o, GAsyncResult *r, gpointer data)
{
  on_volumes(o, r, data);
  volume_done++;
}
static void fixture_storage(const char *iface, const char *method, GVariant *params, const char *reason,
                            GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
  g_assert_cmpstr(iface, ==, "Storage");
  g_assert_cmpstr(method, ==, "ListVolumes");
  g_assert_true(cb == on_volumes);
  g_assert_cmpuint(n_volumes, <, G_N_ELEMENTS(volumes));
  GTask *t = g_task_new(NULL, cancel, volume_received, data);
  /* A successful reply can already be en route when superseded. */
  g_task_set_check_cancellable(t, FALSE);
  volumes[n_volumes++] = t;
}
static void reply_volume(guint i, const char *folder)
{
  GVariantBuilder list, dict;
  g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
  g_variant_builder_init(&dict, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&dict, "{sv}", "device", g_variant_new_string("fixture"));
  g_variant_builder_add(&dict, "{sv}", "fstype", g_variant_new_string("fixture"));
  g_variant_builder_add(&dict, "{sv}", "mount_point", g_variant_new_string(folder));
  g_variant_builder_add_value(&list, g_variant_builder_end(&dict));
  GVariant *reply = g_variant_ref_sink(g_variant_new("(aa{sv})", &list));
  g_task_return_pointer(volumes[i], reply, (GDestroyNotify)g_variant_unref);
  g_clear_object(&volumes[i]);
}
static void painted(GdkFrameClock *clock, gpointer data) { frames++; }

static void observe_bookmark(GObject *o, GAsyncResult *r, gpointer data)
{
  on_bookmark_done(o, r, data);
  bookmark_done++;
}
static void observe_entry(GObject *o, GAsyncResult *r, gpointer data)
{
  on_entry_checked(o, r, data);
  entry_done++;
}
static GTask *observed_task(gpointer o, GCancellable *c, GAsyncReadyCallback cb, gpointer data)
{
  if (cb == on_places_loaded) {
    places_started++;
    cb = observe_places;
  }
  return g_task_new(o, c, cb == on_bookmark_done ? observe_bookmark :
                          cb == on_entry_checked ? observe_entry : cb, data);
}
static void wait_in_worker(gboolean *armed)
{
  g_mutex_lock(&gate);
  if (*armed) {
    g_assert_true(g_thread_self() != ui);
    *armed = FALSE;
    paused = TRUE;
    g_cond_broadcast(&resume_worker);
    gint64 until = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (!release_worker)
      g_assert_true(g_cond_wait_until(&resume_worker, &gate, until));
  }
  g_mutex_unlock(&gate);
}
static gboolean scratch_read(const char *path, char **contents, gsize *len, GError **error)
{
  if (g_strcmp0(path, bookmarks) == 0) {
    wait_in_worker(&block_read);
    g_mutex_lock(&gate);
    gboolean fail = fail_read;
    g_mutex_unlock(&gate);
    if (fail) {
      g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_ACCES, "Scratch bookmarks unavailable");
      return FALSE;
    }
  }
  return g_file_get_contents(path, contents, len, error);
}
static gboolean scratch_write(const char *path, const char *contents, gssize len, GError **error)
{
  if (!g_strcmp0(path, bookmarks))
    wait_in_worker(&block_write);
  gboolean ok = g_file_set_contents(path, contents, len, error);
  if (!g_strcmp0(path, bookmarks))
    g_atomic_int_inc(&completed_writes);
  return ok;
}
static gboolean scratch_stat(const char *path, GFileTest test)
{
  if (!g_strcmp0(path, slow_path))
    wait_in_worker(&block_stat);
  return g_file_test(path, test);
}
static void no_watch(const char *i, gpointer o, AndesiteFunc f, gpointer d) { }
static void no_signal(const char *i, const char *s, gpointer o, AndesiteSignalFunc f, gpointer d) { }

#define g_task_new observed_task
#define g_file_get_contents scratch_read
#define g_file_set_contents scratch_write
#define g_file_test scratch_stat
#define andesite_call fixture_storage
#define andesite_watch no_watch
#define andesite_on_signal no_signal
#include "window.c"
#undef g_task_new
#undef g_file_get_contents
#undef g_file_set_contents
#undef g_file_test
#undef andesite_call
#undef andesite_watch
#undef andesite_on_signal

static void iterate(void)
{
  if (!g_main_context_iteration(NULL, FALSE))
    g_usleep(500);
}
static void until_count(guint *counter, guint target)
{
  gint64 end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
  while (*counter < target && g_get_monotonic_time() < end)
    iterate();
  g_assert_cmpuint(*counter, ==, target);
}
static void arm(gboolean *v)
{
  g_mutex_lock(&gate);
  release_worker = paused = FALSE;
  *v = TRUE;
  g_mutex_unlock(&gate);
}
static void wait_paused(void)
{
  g_mutex_lock(&gate);
  gint64 until = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
  while (!paused)
    g_assert_true(g_cond_wait_until(&resume_worker, &gate, until));
  g_mutex_unlock(&gate);
}
static gboolean release(gpointer data)
{
  g_mutex_lock(&gate);
  release_worker = TRUE;
  g_cond_broadcast(&resume_worker);
  g_mutex_unlock(&gate);
  return G_SOURCE_REMOVE;
}
static FilesWindow *window_at(GtkApplication *app, const char *path)
{
  FilesWindow *w = files_window_new(app);
  files_window_open(w, path, NULL);
  gtk_window_present(GTK_WINDOW(w));
  return w;
}
static void action(FilesWindow *w, const char *name)
{
  g_assert_true(gtk_widget_activate_action(GTK_WIDGET(w), name, NULL));
}
static GtkListBoxRow *row_for(FilesWindow *w, const char *path)
{
  GtkListBoxRow *row;
  for (int i = 0; (row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->sidebar), i)); i++)
    if (!g_strcmp0(row_dest(GTK_WIDGET(row)), path))
      return row;
  return NULL;
}
static void wait_row(FilesWindow *w, const char *path)
{
  gint64 end = g_get_monotonic_time() + 8 * G_TIME_SPAN_SECOND;
  while (!row_for(w, path) && g_get_monotonic_time() < end)
    iterate();
  g_assert_nonnull(row_for(w, path));
}
static void assert_bytes(const char *expected)
{
  g_autofree char *actual = NULL;
  g_assert_true(g_file_get_contents(bookmarks, &actual, NULL, NULL));
  g_assert_cmpstr(actual, ==, expected);
}
static char *a, *b, *seed;
static const char *mode;

static void run(GtkApplication *app, gpointer unused)
{
  if (!strcmp(mode, "first-frame")) {
    arm(&block_read);
    FilesWindow *w = window_at(app, seed);
    wait_paused();
    GdkFrameClock *clock = gtk_widget_get_frame_clock(GTK_WIDGET(w));
    g_assert_nonnull(clock);
    g_signal_connect(clock, "after-paint", G_CALLBACK(painted), NULL);
    gdk_frame_clock_request_phase(clock, GDK_FRAME_CLOCK_PHASE_PAINT);
    until_count(&frames, 1);
    g_assert_null(row_for(w, seed)); /* a real first frame before bookmark I/O */
    release(NULL);
    wait_row(w, seed);
    g_assert_true(gtk_list_box_get_selected_row(GTK_LIST_BOX(w->sidebar)) == row_for(w, seed));
    gtk_window_destroy(GTK_WINDOW(w));
    return;
  }
  FilesWindow *first = window_at(app, a);
  wait_row(first, seed);
  if (!strcmp(mode, "volumes")) {
    refresh_sidebar(first);
    refresh_sidebar(first);
    g_assert_cmpuint(n_volumes, ==, 2);
    reply_volume(1, a);
    until_count(&volume_done, 1);
    g_assert_nonnull(row_for(first, a));
    g_assert_true(gtk_list_box_get_selected_row(GTK_LIST_BOX(first->sidebar)) == row_for(first, a));
    reply_volume(0, b);
    until_count(&volume_done, 2);
    g_assert_null(row_for(first, b));
    g_assert_nonnull(row_for(first, a));
    refresh_sidebar(first);
    g_assert_cmpuint(n_volumes, ==, 3);
    g_autoptr(GVariant) previous = g_variant_ref(first->volumes);
    g_object_ref(first); /* a retained closed window must not accept more UI changes */
    gtk_window_destroy(GTK_WINDOW(first));
    reply_volume(2, b);
    until_count(&volume_done, 3);
    g_assert_true(g_variant_equal(first->volumes, previous));
    g_object_unref(first);
    return;
  }
  if (!strcmp(mode, "last-window")) {
    arm(&block_write);
    action(first, "win.bookmark");
    wait_paused();
    gtk_window_destroy(GTK_WINDOW(first));
    /* The main context must stay alive without a window to finish this
     * accepted edit. No test-side application hold. */
    g_timeout_add(30, release, NULL);
    return;
  }
  if (!strcmp(mode, "bookmarks")) {
    FilesWindow *second = window_at(app, b);
    wait_row(second, seed);
    arm(&block_write);
    action(first, "win.bookmark");
    wait_paused();
    action(second, "win.bookmark");
    /* Give an accidentally concurrent second writer the opportunity to
     * commit while the first still holds its old snapshot. Correctness
     * does not depend on a deadline: wait for both completion callbacks. */
    gint64 until = g_get_monotonic_time() + 150 * G_TIME_SPAN_MILLISECOND;
    while (!g_atomic_int_get(&completed_writes) && g_get_monotonic_time() < until)
      iterate();
    release(NULL);
    until_count(&bookmark_done, 2);
    g_autofree char *original = g_filename_to_uri(seed, NULL, NULL);
    g_autofree char *uri_a = g_filename_to_uri(a, NULL, NULL);
    g_autofree char *uri_b = g_filename_to_uri(b, NULL, NULL);
    g_autofree char *expected = g_strdup_printf("%s Existing label\n%s\n%s\n", original, uri_a, uri_b);
    assert_bytes(expected);
    wait_row(first, b);
    wait_row(second, a);
    /* Remove A and then add it again while the remove is pending. Final
     * order is seed, B, A, preserving all unrelated lines. */
    arm(&block_write);
    GtkWidget *row = GTK_WIDGET(row_for(second, a));
    GtkWidget *remove = gtk_widget_get_last_child(gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(row)));
    g_assert_true(GTK_IS_BUTTON(remove));
    g_signal_emit_by_name(remove, "clicked");
    wait_paused();
    action(first, "win.bookmark");
    release(NULL);
    until_count(&bookmark_done, 4);
    g_autofree char *readded = g_strdup_printf("%s Existing label\n%s\n%s\n", original, uri_b, uri_a);
    assert_bytes(readded);
    gtk_window_destroy(GTK_WINDOW(second));
  } else if (!strcmp(mode, "read-error")) {
    g_mutex_lock(&gate);
    fail_read = TRUE;
    g_mutex_unlock(&gate);
    action(first, "win.bookmark");
    until_count(&bookmark_done, 1);
    g_mutex_lock(&gate);
    fail_read = FALSE;
    g_mutex_unlock(&gate);
    g_autofree char *original = g_filename_to_uri(seed, NULL, NULL);
    g_autofree char *expected = g_strdup_printf("%s Existing label\n", original);
    assert_bytes(expected);
    g_assert_cmpint(g_atomic_int_get(&completed_writes), ==, 0);
  } else {
    g_autoptr(FilesView) view = g_object_ref(current(first));
    slow_path = b;
    action(first, "win.location");
    gtk_editable_set_text(GTK_EDITABLE(first->entry), b);
    arm(&block_stat);
    g_signal_emit_by_name(first->entry, "activate");
    wait_paused();
    if (!strcmp(mode, "edit"))
      gtk_editable_set_text(GTK_EDITABLE(first->entry), "still typing");
    else if (!strcmp(mode, "escape"))
      g_assert_true(on_entry_key(NULL, GDK_KEY_Escape, 0, 0, first));
    else if (!strcmp(mode, "switch"))
      action(first, "win.new-tab");
    else if (!strcmp(mode, "navigate"))
      files_view_go(view, seed);
    else if (!strcmp(mode, "round-trip")) {
      files_view_go(view, seed);
      files_view_back(view);
    } else if (!strcmp(mode, "closed")) {
      g_object_ref(first);
      gtk_window_destroy(GTK_WINDOW(first));
    } else
      g_assert_cmpstr(mode, ==, "enter");
    release(NULL);
    until_count(&entry_done, 1);
    g_assert_cmpstr(files_view_get_location(view), ==,
                    !strcmp(mode, "enter") ? b : !strcmp(mode, "navigate") ? seed : a);
    if (!strcmp(mode, "edit")) {
      g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(first->entry)), ==, "still typing");
      g_assert_true(gtk_stack_get_visible_child(GTK_STACK(first->path_stack)) == first->entry);
    }
    if (!strcmp(mode, "closed")) {
      g_object_unref(first);
      return;
    }
  }
  gtk_window_destroy(GTK_WINDOW(first));
}
/* The test session keeps the host's icon and schema directories. Isolate
 * only user paths, including when one case is run outside that wrapper. */
static char *test_home;
static void remove_tree(const char *path)
{
  GStatBuf st;
  if (g_lstat(path, &st) < 0)
    return;
  if (S_ISDIR(st.st_mode)) {
    g_autoptr(GDir) dir = g_dir_open(path, 0, NULL);
    const char *name;
    while (dir && (name = g_dir_read_name(dir))) {
      g_autofree char *child = g_build_filename(path, name, NULL);
      remove_tree(child);
    }
    g_rmdir(path);
  } else
    g_unlink(path);
}
static void cleanup(void)
{
  remove_tree(test_home);
  g_free(test_home);
}
static void test_case(void)
{
  /* Never point even standalone invocations at real user data. */
  test_home = g_dir_make_tmp("andesite-sidebar-XXXXXX", NULL);
  g_assert_nonnull(test_home);
  atexit(cleanup);
  const char *home = test_home;
  g_setenv("HOME", home, TRUE);
  const char *vars[] = { "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME" };
  for (guint i = 0; i < G_N_ELEMENTS(vars); i++) {
    g_autofree char *dir = g_build_filename(home, vars[i], NULL);
    g_setenv(vars[i], dir, TRUE);
  }
  a = g_build_filename(home, "A", NULL);
  b = g_build_filename(home, "B", NULL);
  seed = g_build_filename(home, "initial", NULL);
  g_assert_cmpint(g_mkdir(a, 0700), ==, 0);
  g_assert_cmpint(g_mkdir(b, 0700), ==, 0);
  g_assert_cmpint(g_mkdir(seed, 0700), ==, 0);
  g_autofree char *dir = g_build_filename(g_get_user_config_dir(), "gtk-3.0", NULL);
  g_assert_cmpint(g_mkdir_with_parents(dir, 0700), ==, 0);
  g_autofree char *file = bookmarks_file();
  bookmarks = file;
  g_autofree char *url = g_filename_to_uri(seed, NULL, NULL);
  g_autofree char *initial = g_strdup_printf("%s Existing label\n", url);
  g_assert_true(g_file_set_contents(file, initial, -1, NULL));
  ui = g_thread_self();
  adw_init();
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestFilesSidebar", G_APPLICATION_NON_UNIQUE);
  g_signal_connect(app, "activate", G_CALLBACK(run), NULL);
  g_assert_cmpint(g_application_run(G_APPLICATION(app), 0, NULL), ==, 0);
  if (!strcmp(mode, "last-window")) {
    g_assert_cmpuint(bookmark_done, ==, 1);
    g_autofree char *uri = g_filename_to_uri(a, NULL, NULL);
    g_autofree char *expected = g_strdup_printf("%s%s\n", initial, uri);
    assert_bytes(expected);
  }
  until_count(&places_done, places_started);
  g_free(a);
  g_free(b);
  g_free(seed);
}

int main(int argc, char **argv)
{
  if (argc == 1) {
    /* Reuse one test display/bus, but give every case an independent
     * application lifetime and GTK/XDG caches. */
    const char *cases[] = { "bookmarks", "last-window", "read-error", "enter", "edit", "escape", "switch",
                            "navigate", "round-trip", "closed", "first-frame", "volumes" };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
      char *args[] = { argv[0], (char *)cases[i], NULL };
      g_autoptr(GError) e = NULL;
      int status;
      if (!g_spawn_sync(NULL, args, NULL, 0, NULL, NULL, NULL, NULL, &status, &e) ||
          !g_spawn_check_wait_status(status, &e))
        g_error("%s: %s", cases[i], e->message);
    }
    return 0;
  }
  g_assert_cmpint(argc, ==, 2);
  mode = argv[1];
  test_case();
  g_print("ok %s\n", mode);
  return 0;
}
