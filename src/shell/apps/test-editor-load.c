/* Exercise the actual GtkSource read and the editor's post-load scanner
 * without a display. Count real scanner reads and inject cancellation at
 * an exact chunk boundary so the test does not depend on machine speed. */
#include <errno.h>
#include <unistd.h>
#include <gio/gio.h>

typedef struct {
  GCancellable *cancel;
  gsize bytes;
  guint reads;
  gboolean cancel_on_read, eintr_once, injected_eintr;
} ReadProbe;

static ReadProbe *probe;

static ssize_t counted_read(int fd, void *buf, size_t len)
{
  if (probe && probe->eintr_once && !probe->injected_eintr) {
    probe->injected_eintr = TRUE;
    errno = EINTR;
    return -1;
  }
  ssize_t n = read(fd, buf, len);
  if (probe && n > 0) {
    probe->bytes += n;
    probe->reads++;
    if (probe->cancel_on_read)
      g_cancellable_cancel(probe->cancel);
  }
  return n;
}

#define read counted_read
#define main editor_main
#include "editor.c"
#undef main
#undef read
#include <glib/gstdio.h>

enum { FIXTURE_SIZE = 2 * 1024 * 1024 };

static char *fixture(const char *dir)
{
  char *path = g_build_filename(dir, "large.txt", NULL);
  g_autofree char *text = g_strnfill(FIXTURE_SIZE, 'x');
  for (gsize i = 63; i < FIXTURE_SIZE; i += 64)
    text[i] = '\n';
  g_assert_true(g_file_set_contents(path, text, FIXTURE_SIZE, NULL));
  return path;
}

typedef struct {
  gboolean done, ok;
  GError *error;
} Result;

static void read_done(GObject *source, GAsyncResult *res, gpointer data)
{
  Result *r = data;
  r->ok = gtk_source_file_loader_load_finish(GTK_SOURCE_FILE_LOADER(source), res, &r->error);
  r->done = TRUE;
}

static void test_read(void)
{
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-read-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = fixture(dir);
  g_autoptr(GFile) file = g_file_new_for_path(path);
  g_autoptr(GtkSourceFile) sf = gtk_source_file_new();
  g_autoptr(GtkSourceBuffer) buf = gtk_source_buffer_new(NULL);
  gtk_source_file_set_location(sf, file);

  Doc d = { .incoming = buf, .file = sf };
  Result r = { 0 };
  start_file_read(&d, read_done, &r);
  /* Abandon after a real read has inserted data, not before it starts. */
  while (!r.done && gtk_text_buffer_get_char_count(GTK_TEXT_BUFFER(buf)) < 65536)
    g_main_context_iteration(NULL, TRUE);
  g_assert_false(r.done);
  cancel_file_read(&d);
  g_assert_true(g_cancellable_is_cancelled(d.read_cancel));
  while (!r.done)
    g_main_context_iteration(NULL, TRUE);
  g_assert_false(r.ok);
  g_assert_error(r.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_assert_cmpint(gtk_text_buffer_get_char_count(GTK_TEXT_BUFFER(buf)), <, FIXTURE_SIZE - 1);
  g_clear_error(&r.error);
  g_clear_object(&d.read_cancel);

  /* Opening the same file again must get a new token and the full result. */
  g_autoptr(GtkSourceBuffer) second = gtk_source_buffer_new(NULL);
  d.incoming = second;
  r = (Result){ 0 };
  start_file_read(&d, read_done, &r);
  g_assert_false(g_cancellable_is_cancelled(d.read_cancel));
  while (!r.done)
    g_main_context_iteration(NULL, TRUE);
  g_assert_true(r.ok);
  g_assert_no_error(r.error);
  g_assert_cmpint(gtk_text_buffer_get_char_count(GTK_TEXT_BUFFER(second)), ==, FIXTURE_SIZE - 1);
  g_clear_object(&d.read_cancel);
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void scan_complete(GObject *source, GAsyncResult *res, gpointer data)
{
  Result *r = data;
  r->ok = g_task_propagate_boolean(G_TASK(res), &r->error);
  r->done = TRUE;
}

static void test_scan(void)
{
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-scan-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = fixture(dir);
  Loaded l = { .path = path };

  for (guint mode = 0; mode < 3; mode++) {
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    Result r = { 0 };
    g_autoptr(GTask) task = g_task_new(NULL, cancel, scan_complete, &r);
    ReadProbe p = { .cancel = cancel, .cancel_on_read = mode == 1 };
    probe = &p;
    if (mode == 0)
      g_cancellable_cancel(cancel);
    scan_worker(task, NULL, &l, cancel);
    probe = NULL;
    while (!r.done)
      g_main_context_iteration(NULL, TRUE);
    g_assert_false(r.ok); /* no long lines, or cancelled */
    if (mode < 2) {
      g_assert_error(r.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
      /* No file reads before a cancelled scan; at most the in-flight chunk
       * when cancellation occurs during a read. */
      g_assert_cmpuint(p.reads, ==, mode);
      g_assert_cmpuint(p.bytes, ==, mode * 65536);
    } else {
      g_assert_no_error(r.error);
      g_assert_cmpuint(p.bytes, ==, FIXTURE_SIZE);
    }
    g_clear_error(&r.error);
  }

  /* A live scan still detects a long line crossing a read chunk. */
  g_autofree char *long_text = g_strnfill(65536 + WRAP_LIMIT + 1, 'x');
  long_text[65536 - 5] = '\n';
  /* Keep all preceding lines short, then place a long line at the boundary. */
  for (gsize i = 63; i < 65536 - 6; i += 64)
    long_text[i] = '\n';
  /* The scanner must not find a long line before this newline. */
  g_assert_true(g_file_set_contents(path, long_text, -1, NULL));
  Result r = { 0 };
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  g_autoptr(GTask) task = g_task_new(NULL, cancel, scan_complete, &r);
  scan_worker(task, NULL, &l, cancel);
  while (!r.done)
    g_main_context_iteration(NULL, TRUE);
  g_assert_true(r.ok);
  g_assert_no_error(r.error);

  /* EINTR from read must be retried, not treated as end of file. */
  {
    Result interrupted = { 0 };
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_autoptr(GTask) task = g_task_new(NULL, cancel, scan_complete, &interrupted);
    ReadProbe p = { .cancel = cancel, .eintr_once = TRUE };
    probe = &p;
    scan_worker(task, NULL, &l, cancel);
    probe = NULL;
    while (!interrupted.done)
      g_main_context_iteration(NULL, TRUE);
    g_assert_true(p.injected_eintr);
    g_assert_true(interrupted.ok);
    g_assert_no_error(interrupted.error);
    g_assert_cmpuint(p.bytes, ==, strlen(long_text));
  }

  /* A missing path and a non-regular file are skipped without an error. */
  {
    g_autofree char *missing = g_build_filename(dir, "missing.txt", NULL);
    const char *skipped[] = { missing, dir };
    for (guint i = 0; i < G_N_ELEMENTS(skipped); i++) {
      Loaded skip = { .path = (char *)skipped[i] };
      Result r_skip = { 0 };
      g_autoptr(GCancellable) cancel = g_cancellable_new();
      g_autoptr(GTask) task = g_task_new(NULL, cancel, scan_complete, &r_skip);
      scan_worker(task, NULL, &skip, cancel);
      while (!r_skip.done)
        g_main_context_iteration(NULL, TRUE);
      g_assert_false(r_skip.ok);
      g_assert_no_error(r_skip.error);
    }
  }

  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  gtk_source_init();
  g_test_add_func("/editor/cancel-read", test_read);
  g_test_add_func("/editor/cancel-scan", test_scan);
  return g_test_run();
}
