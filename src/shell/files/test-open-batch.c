/* FileManager1's already-resolved items must return to the caller before
 * building windows. Multiple pending batches must give GTK a turn between
 * windows, without losing the requested order or the first selected item. */
#include <gio/gio.h>
static void check_reply(GDBusMethodInvocation *inv, GVariant *result);
#define g_dbus_method_invocation_return_value check_reply
#define main files_application_main
#include "main.c"
#undef main
#undef g_dbus_method_invocation_return_value

#include <glib/gstdio.h>
#include <unistd.h>

static GPtrArray *windows;
static guint interleaved, replies;
static gboolean close_first, finished;
static char *root;
static const char *closed_location;

/* Exercise the actual FileManager1 method without depending on IPC timing.
 * Only the outgoing empty D-Bus reply is replaced. */
static void check_reply(GDBusMethodInvocation *inv, GVariant *result)
{
  g_assert_null(result);
  g_assert_cmpuint(windows->len, ==, 0);
  replies++;
}

static void show(GtkApplication *app, const char *method, GFile **files, guint n)
{
  g_auto(GStrv) uris = g_new0(char *, n + 1);
  for (guint i = 0; i < n; i++)
    uris[i] = g_file_get_uri(files[i]);
  g_autoptr(GVariant) params = g_variant_ref_sink(g_variant_new("(^ass)", uris, ""));
  on_manager_call(NULL, NULL, NULL, NULL, method, params, NULL, app);
}

static GtkWidget *find_widget(GtkWidget *widget, GType type)
{
  if (g_type_is_a(G_OBJECT_TYPE(widget), type))
    return widget;
  for (GtkWidget *w = gtk_widget_get_first_child(widget); w; w = gtk_widget_get_next_sibling(w)) {
    GtkWidget *found = find_widget(w, type);
    if (found)
      return found;
  }
  return NULL;
}

/* Ordinary input runs before another background window build. */
static gboolean between(gpointer data)
{
  guint added = GPOINTER_TO_UINT(data);
  g_assert_cmpuint(windows->len, ==, added);
  interleaved++;
  if (close_first && added == 1) {
    GtkWidget *view = find_widget(windows->pdata[0], FILES_TYPE_VIEW);
    g_assert_nonnull(view);
    g_assert_cmpstr(files_view_get_location(FILES_VIEW(view)), ==, closed_location);
    gtk_window_close(windows->pdata[0]);
  }
  return G_SOURCE_REMOVE;
}

static void added(GtkApplication *app, GtkWindow *window, gpointer data)
{
  g_ptr_array_add(windows, g_object_ref(window));
  g_idle_add_full(G_PRIORITY_DEFAULT, between, GUINT_TO_POINTER(windows->len), NULL);
}

static void step(gint64 deadline)
{
  g_assert_cmpint(g_get_monotonic_time(), <, deadline);
  if (!g_main_context_iteration(NULL, FALSE))
    g_usleep(500);
}

static void check_window(guint i, const char *location, const char *name)
{
  GtkWidget *view = find_widget(windows->pdata[i], FILES_TYPE_VIEW);
  g_assert_nonnull(view);
  g_assert_cmpstr(files_view_get_location(FILES_VIEW(view)), ==, location);
  if (!name)
    return;
  GtkWidget *grid = find_widget(view, GTK_TYPE_GRID_VIEW);
  g_assert_nonnull(grid);
  GtkSelectionModel *model = gtk_grid_view_get_model(GTK_GRID_VIEW(grid));
  gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
  for (;;) {
    g_autoptr(GtkBitset) selected = gtk_selection_model_get_selection(model);
    if (gtk_bitset_get_size(selected)) {
      g_assert_cmpuint(gtk_bitset_get_size(selected), ==, 1);
      g_autoptr(GFileInfo) info = g_list_model_get_item(G_LIST_MODEL(model), gtk_bitset_get_minimum(selected));
      g_assert_cmpstr(g_file_info_get_name(info), ==, name);
      return;
    }
    step(deadline);
  }
}

static gboolean run(gpointer data)
{
  GtkApplication *app = data;
  g_autofree char *a = g_build_filename(root, "a", NULL), *b = g_build_filename(root, "b", NULL);
  g_autofree char *alias = g_build_filename(root, "alias", NULL);
  g_autofree char *a1 = g_build_filename(a, "one", NULL), *a2 = g_build_filename(a, "two", NULL);
  g_autofree char *b1 = g_build_filename(b, "one", NULL);
  g_assert_cmpint(g_mkdir(a, 0700), ==, 0);
  g_assert_cmpint(g_mkdir(b, 0700), ==, 0);
  g_assert_cmpint(symlink(b, alias), ==, 0);
  g_assert_true(g_file_set_contents(a1, "1", 1, NULL));
  g_assert_true(g_file_set_contents(a2, "2", 1, NULL));
  g_assert_true(g_file_set_contents(b1, "1", 1, NULL));
  g_autoptr(GFile) fa = g_file_new_for_path(a);
  g_autoptr(GFile) fa1 = g_file_new_for_path(a1);
  g_autoptr(GFile) fa2 = g_file_new_for_path(a2);
  g_autoptr(GFile) fb1 = g_file_new_for_path(b1);
  g_autoptr(GFile) fl = g_file_new_for_path(alias);
  /* Two FileManager1 requests in the same dispatch. Repeated folders are
   * grouped inside a request, not across calls from independent callers. */
  GFile *items[] = { fa2, fb1, fa1 };
  show(app, "ShowItems", items, G_N_ELEMENTS(items));
  show(app, "ShowItemProperties", &fa1, 1);
  g_assert_cmpuint(replies, ==, 2);
  gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
  while (interleaved < 3)
    step(deadline);
  check_window(0, a, "two");
  check_window(1, b, "one");
  check_window(2, a, "one");
  for (guint i = 0; i < windows->len; i++)
    gtk_window_close(windows->pdata[i]);
  g_ptr_array_set_size(windows, 0);
  interleaved = 0;
  /* GApplication open: local directories, symlink following and files keep
   * their original order, even though file types are queried asynchronously.
   * Closing the first freshly presented window must not drop a different
   * explicitly requested window or reopen the first one for a later URI. */
  close_first = TRUE;
  closed_location = alias;
  GFile *mixed[] = { fl, fa, fa1, fa2, fl };
  g_application_open(G_APPLICATION(app), mixed, G_N_ELEMENTS(mixed), "");
  g_assert_cmpuint(windows->len, ==, 0);
  deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
  while (interleaved < 2)
    step(deadline);
  g_assert_cmpuint(windows->len, ==, 2);
  g_assert_null(gtk_window_get_application(windows->pdata[0]));
  check_window(1, a, "one");
  gtk_window_close(windows->pdata[1]);
  g_ptr_array_set_size(windows, 0);
  g_assert_cmpint(g_unlink(a1), ==, 0);
  g_assert_cmpint(g_unlink(a2), ==, 0);
  g_assert_cmpint(g_unlink(b1), ==, 0);
  g_assert_cmpint(g_unlink(alias), ==, 0);
  g_assert_cmpint(g_rmdir(a), ==, 0);
  g_assert_cmpint(g_rmdir(b), ==, 0);
  finished = TRUE;
  g_application_release(G_APPLICATION(app)); /* a leaked open hold would prevent exit */
  return G_SOURCE_REMOVE;
}

static void activate(GApplication *app, gpointer data)
{
  g_application_hold(app);
  g_idle_add(run, app);
}

int main(void)
{
  /* test-session provides an isolated HOME and XDG directories. */
  root = g_dir_make_tmp("andesite-open-batch-XXXXXX", NULL);
  g_assert_nonnull(root);
  windows = g_ptr_array_new_with_free_func(g_object_unref);
  g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.TestOpenBatch",
                                                           G_APPLICATION_NON_UNIQUE | G_APPLICATION_HANDLES_OPEN);
  g_signal_connect(app, "window-added", G_CALLBACK(added), NULL);
  g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  int status = g_application_run(G_APPLICATION(app), 0, NULL);
  g_assert_true(finished);
  g_ptr_array_unref(windows);
  g_assert_cmpint(g_rmdir(root), ==, 0);
  g_free(root);
  return status;
}
