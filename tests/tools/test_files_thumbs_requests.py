"""Exercise the Files thumbnail request lifecycle in the real thumbs.c.

The harness maps a real GtkWidget under test-session, blocks worker threads at
a wrapped GdkPixbuf probe to make queued/running states deterministic, and
checks the delivered-texture cache and its memory bound.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
THUMBS = TOP / "src/shell/files/thumbs.c"
HARNESS = r'''
#include "thumbs.c"
#include <glib/gstdio.h>

static gint probes;
static GMutex hook_lock;
static GCond hook_cond;
static gboolean hook_block, hook_release;
static guint hook_blocked;

static void pump_ms(guint ms)
{
  gint64 end = g_get_monotonic_time() + (gint64)ms * 1000;
  while (g_get_monotonic_time() < end) {
    while (g_main_context_iteration(NULL, FALSE))
      ;
    g_usleep(1000);
  }
}

#define WAIT_UNTIL(expr, ms, what) do { \
  gint64 end_ = g_get_monotonic_time() + (gint64)(ms) * 1000; \
  while (!(expr)) { \
    if (g_get_monotonic_time() >= end_) \
      g_error("timed out waiting for %s", (what)); \
    while (g_main_context_iteration(NULL, FALSE)) \
      ; \
    g_usleep(1000); \
  } \
} while (0)

GdkPixbufFormat *__real_gdk_pixbuf_get_file_info(const gchar *filename, gint *width, gint *height);
GdkPixbufFormat *__wrap_gdk_pixbuf_get_file_info(const gchar *filename, gint *width, gint *height)
{
  g_mutex_lock(&hook_lock);
  if (hook_block && !hook_release) {
    hook_blocked++;
    g_cond_broadcast(&hook_cond);
    while (!hook_release)
      g_cond_wait(&hook_cond, &hook_lock);
    hook_blocked--;
    g_cond_broadcast(&hook_cond);
  }
  g_mutex_unlock(&hook_lock);
  g_atomic_int_inc(&probes);
  return __real_gdk_pixbuf_get_file_info(filename, width, height);
}

static void hook_arm(void)
{
  g_mutex_lock(&hook_lock);
  hook_block = TRUE;
  hook_release = FALSE;
  hook_blocked = 0;
  g_mutex_unlock(&hook_lock);
}

static void hook_release_all(void)
{
  g_mutex_lock(&hook_lock);
  hook_release = TRUE;
  g_cond_broadcast(&hook_cond);
  g_mutex_unlock(&hook_lock);
}

static guint hook_blocked_count(void)
{
  g_mutex_lock(&hook_lock);
  guint n = hook_blocked;
  g_mutex_unlock(&hook_lock);
  return n;
}

static guint queue_length(void)
{
  g_mutex_lock(&queue_lock);
  guint n = queue.length;
  g_mutex_unlock(&queue_lock);
  return n;
}

typedef struct { guint calls; GdkTexture *texture; } Sink;

static void attach_sink(GtkWidget *widget, Sink *sink)
{
  sink->calls = 0;
  sink->texture = NULL;
  g_object_set_data(G_OBJECT(widget), "thumb-sink", sink);
}

static void detach_sink(GtkWidget *widget, Sink *sink)
{
  g_object_set_data(G_OBJECT(widget), "thumb-sink", NULL);
  g_clear_object(&sink->texture);
}

static void on_thumb(GdkTexture *texture, gpointer data)
{
  GtkWidget *widget = GTK_WIDGET(data);
  Sink *sink = g_object_get_data(G_OBJECT(widget), "thumb-sink");
  g_assert_nonnull(sink);
  g_assert_nonnull(texture);
  sink->calls++;
  g_clear_object(&sink->texture);
  sink->texture = g_object_ref(texture);
}

typedef struct { GtkWidget *window, *root; } Fixture;

static void fixture_new(Fixture *f)
{
  f->window = gtk_window_new();
  gtk_window_set_default_size(GTK_WINDOW(f->window), 200, 200);
  f->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_window_set_child(GTK_WINDOW(f->window), f->root);
  gtk_window_present(GTK_WINDOW(f->window));
  WAIT_UNTIL(gtk_widget_get_mapped(f->root), 5000, "window root map");
}

static void fixture_free(Fixture *f)
{
  gtk_window_destroy(GTK_WINDOW(f->window));
  pump_ms(20);
}

static GtkWidget *fixture_child(Fixture *f, gboolean mapped)
{
  GtkWidget *widget = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_size_request(widget, 20, 20);
  if (!mapped)
    gtk_widget_set_visible(widget, FALSE);
  gtk_box_append(GTK_BOX(f->root), widget);
  if (mapped) {
    WAIT_UNTIL(gtk_widget_get_mapped(widget), 5000, "child widget map");
  } else {
    pump_ms(20);
    g_assert_false(gtk_widget_get_mapped(widget));
  }
  return widget;
}

static char *temp_dir(void)
{
  char *dir = g_dir_make_tmp("andesite-thumbs-requests-XXXXXX", NULL);
  g_assert_nonnull(dir);
  return dir;
}

static char *make_png(const char *dir, const char *name)
{
  char *path = g_build_filename(dir, name, NULL);
  g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 16, 16);
  gdk_pixbuf_fill(pixbuf, 0x336699ff);
  g_assert_true(gdk_pixbuf_save(pixbuf, path, "png", NULL, NULL));
  return path;
}

static void cleanup_files(const char *dir, const char *const *names)
{
  for (guint i = 0; names[i]; i++) {
    g_autofree char *path = g_build_filename(dir, names[i], NULL);
    g_assert_cmpint(g_remove(path), ==, 0);
  }
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static int case_map(void)
{
  Fixture f;
  fixture_new(&f);
  GtkWidget *widget = fixture_child(&f, FALSE);
  g_autofree char *dir = temp_dir();
  g_autofree char *file = make_png(dir, "map.png");
  static const char *const names[] = { "map.png", NULL };
  Sink sink;
  attach_sink(widget, &sink);
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  gint before = g_atomic_int_get(&probes);

  thumbs_request(file, 1700000000, cancel, on_thumb, widget);
  pump_ms(80);
  g_assert_cmpint(g_atomic_int_get(&probes), ==, before);
  g_assert_cmpuint(sink.calls, ==, 0);

  gtk_widget_set_visible(widget, TRUE);
  WAIT_UNTIL(gtk_widget_get_mapped(widget), 5000, "widget map");
  WAIT_UNTIL(sink.calls == 1, 5000, "thumbnail callback after map");
  g_assert_nonnull(sink.texture);
  g_assert_cmpint(g_atomic_int_get(&probes), >, before);
  g_assert_true(thumbs_peek(file, 1700000000) == sink.texture);
  g_assert_null(thumbs_peek(file, 1700000001));

  detach_sink(widget, &sink);
  fixture_free(&f);
  cleanup_files(dir, names);
  g_print("ok\n");
  return 0;
}

static int case_cancel_idle(void)
{
  Fixture f;
  fixture_new(&f);
  GtkWidget *widget = fixture_child(&f, FALSE);
  g_autofree char *dir = temp_dir();
  g_autofree char *file = make_png(dir, "idle.png");
  static const char *const names[] = { "idle.png", NULL };
  Sink sink;
  attach_sink(widget, &sink);
  g_autoptr(GCancellable) cancel = g_cancellable_new();

  thumbs_request(file, 1700000010, cancel, on_thumb, widget);
  pump_ms(20);
  g_cancellable_cancel(cancel);
  gtk_widget_set_visible(widget, TRUE);
  WAIT_UNTIL(gtk_widget_get_mapped(widget), 5000, "widget map after cancel");
  pump_ms(100);
  g_assert_cmpuint(sink.calls, ==, 0);
  g_assert_null(thumbs_peek(file, 1700000010));

  detach_sink(widget, &sink);
  fixture_free(&f);
  cleanup_files(dir, names);
  g_print("ok\n");
  return 0;
}

static int case_cancel_queued(void)
{
  Fixture f;
  fixture_new(&f);
  GtkWidget *blocker = fixture_child(&f, TRUE);
  GtkWidget *target = fixture_child(&f, TRUE);
  g_autofree char *dir = temp_dir();
  g_autofree char *block1 = make_png(dir, "block-1.png");
  g_autofree char *block2 = make_png(dir, "block-2.png");
  g_autofree char *file = make_png(dir, "queued.png");
  static const char *const names[] = { "block-1.png", "block-2.png", "queued.png", NULL };

  Sink block_sink, target_sink;
  attach_sink(blocker, &block_sink);
  attach_sink(target, &target_sink);
  g_autoptr(GCancellable) block_cancel = g_cancellable_new();
  hook_arm();
  thumbs_request(block1, 1700000020, block_cancel, on_thumb, blocker);
  thumbs_request(block2, 1700000021, block_cancel, on_thumb, blocker);
  WAIT_UNTIL(hook_blocked_count() >= 2, 5000, "two workers blocking");

  g_autoptr(GCancellable) target_cancel = g_cancellable_new();
  thumbs_request(file, 1700000022, target_cancel, on_thumb, target);
  WAIT_UNTIL(queue_length() == 1, 5000, "target request queued");
  g_cancellable_cancel(target_cancel);
  g_assert_cmpuint(queue_length(), ==, 0);

  hook_release_all();
  WAIT_UNTIL(block_sink.calls == 2, 5000, "blocker callbacks");
  pump_ms(100);
  g_assert_cmpuint(target_sink.calls, ==, 0);
  g_assert_null(thumbs_peek(file, 1700000022));

  detach_sink(blocker, &block_sink);
  detach_sink(target, &target_sink);
  fixture_free(&f);
  cleanup_files(dir, names);
  g_print("ok\n");
  return 0;
}

static int case_cancel_running(void)
{
  Fixture f;
  fixture_new(&f);
  GtkWidget *widget = fixture_child(&f, TRUE);
  g_autofree char *dir = temp_dir();
  g_autofree char *file = make_png(dir, "running.png");
  static const char *const names[] = { "running.png", NULL };
  Sink sink;
  attach_sink(widget, &sink);
  g_autoptr(GCancellable) cancel = g_cancellable_new();

  hook_arm();
  thumbs_request(file, 1700000030, cancel, on_thumb, widget);
  WAIT_UNTIL(hook_blocked_count() >= 1, 5000, "worker running");
  g_assert_cmpuint(sink.calls, ==, 0);
  g_cancellable_cancel(cancel);
  hook_release_all();
  WAIT_UNTIL(hook_blocked_count() == 0, 5000, "worker unblocked");
  pump_ms(200);
  g_assert_cmpuint(sink.calls, ==, 0);
  g_assert_null(thumbs_peek(file, 1700000030));

  detach_sink(widget, &sink);
  fixture_free(&f);
  cleanup_files(dir, names);
  g_print("ok\n");
  return 0;
}

static int case_destroy(void)
{
  Fixture f;
  fixture_new(&f);
  GtkWidget *widget = fixture_child(&f, TRUE);
  g_autofree char *dir = temp_dir();
  g_autofree char *file = make_png(dir, "destroy.png");
  static const char *const names[] = { "destroy.png", NULL };
  Sink sink;
  attach_sink(widget, &sink);
  g_autoptr(GCancellable) cancel = g_cancellable_new();

  hook_arm();
  thumbs_request(file, 1700000040, cancel, on_thumb, widget);
  WAIT_UNTIL(hook_blocked_count() >= 1, 5000, "worker running before destroy");
  gtk_widget_unparent(widget);
  hook_release_all();
  WAIT_UNTIL(hook_blocked_count() == 0, 5000, "worker unblocked after destroy");
  pump_ms(200);
  g_assert_cmpuint(sink.calls, ==, 0);
  g_assert_null(thumbs_peek(file, 1700000040));

  fixture_free(&f);
  cleanup_files(dir, names);
  g_print("ok\n");
  return 0;
}

static int case_peek(void)
{
  Fixture f;
  fixture_new(&f);
  GtkWidget *widget = fixture_child(&f, TRUE);
  g_autofree char *dir = temp_dir();
  g_autofree char *file = make_png(dir, "peek.png");
  static const char *const names[] = { "peek.png", NULL };
  Sink sink;
  attach_sink(widget, &sink);
  g_autoptr(GCancellable) cancel = g_cancellable_new();

  thumbs_request(file, 1700000050, cancel, on_thumb, widget);
  WAIT_UNTIL(sink.calls == 1, 5000, "delivered thumbnail");
  g_assert_nonnull(sink.texture);
  g_assert_true(thumbs_peek(file, 1700000050) == sink.texture);
  g_assert_null(thumbs_peek(file, 1700000051));
  g_assert_null(thumbs_peek("/nonexistent", 1700000050));

  g_autoptr(GBytes) bytes = g_bytes_new_take(g_malloc0(4), 4);
  GdkTexture *dummy = gdk_memory_texture_new(1, 1, GDK_MEMORY_R8G8B8A8, bytes, 4);
  g_assert_nonnull(dummy);
  g_autofree char *first = g_strdup("/tmp/evict-0.png");
  g_autofree char *last = g_strdup_printf("/tmp/evict-%u.png", MEMORY - 1);
  for (guint i = 0; i < MEMORY; i++) {
    g_autofree char *path = g_strdup_printf("/tmp/evict-%u.png", i);
    remember(path, (gint64)i, dummy);
  }
  g_assert_cmpuint(order.length, ==, MEMORY);
  g_assert_cmpuint(g_hash_table_size(memory), ==, MEMORY);
  g_assert_null(thumbs_peek(file, 1700000050));   /* delivered entry was oldest */
  g_assert_true(thumbs_peek(first, 0) == dummy);
  g_assert_true(thumbs_peek(last, MEMORY - 1) == dummy);

  g_object_unref(dummy);
  detach_sink(widget, &sink);
  fixture_free(&f);
  cleanup_files(dir, names);
  g_print("ok\n");
  return 0;
}

int main(int argc, char **argv)
{
  g_assert_cmpint(argc, ==, 2);
  gtk_init();
  if (g_str_equal(argv[1], "map"))
    return case_map();
  if (g_str_equal(argv[1], "cancel_idle"))
    return case_cancel_idle();
  if (g_str_equal(argv[1], "cancel_queued"))
    return case_cancel_queued();
  if (g_str_equal(argv[1], "cancel_running"))
    return case_cancel_running();
  if (g_str_equal(argv[1], "destroy"))
    return case_destroy();
  if (g_str_equal(argv[1], "peek"))
    return case_peek();
  g_error("unknown case: %s", argv[1]);
}
'''


class FilesThumbsRequests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gtk4"]).returncode:
            raise unittest.SkipTest("needs gtk4 development files")
        session = TOP / "src/shell/test-session"
        if not (session.is_file() and os.access(session, os.X_OK) and
                shutil.which("xvfb-run") and shutil.which("dbus-run-session")):
            raise unittest.SkipTest("needs test-session (xvfb-run and dbus-run-session)")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-thumbs-requests.")
        root = Path(cls.tmp.name)
        source = root / "harness.c"
        cls.binary = root / "harness"
        source.write_text(HARNESS)
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gtk4"], text=True))
        build = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
             "-I", str(THUMBS.parent), str(source), "-Wl,--wrap=gdk_pixbuf_get_file_info",
             "-o", str(cls.binary), *flags],
            text=True, capture_output=True, timeout=60)
        if build.returncode != 0:
            raise AssertionError("cannot compile the thumbnail request harness:\n" + build.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_case(self, name):
        result = subprocess.run(
            [str(TOP / "src/shell/test-session"), str(self.binary), name],
            env=dict(os.environ, GSK_RENDERER="cairo"),
            text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("ok", result.stdout)

    def test_unmapped_request_starts_only_after_map(self):
        self.run_case("map")

    def test_cancel_while_waiting_queued_or_running_never_calls_back(self):
        for case in ("cancel_idle", "cancel_queued", "cancel_running"):
            with self.subTest(case=case):
                self.run_case(case)

    def test_destroying_widget_drops_callback(self):
        self.run_case("destroy")

    def test_peek_returns_delivered_texture_and_evicts_past_memory_bound(self):
        self.run_case("peek")


if __name__ == "__main__":
    unittest.main()
