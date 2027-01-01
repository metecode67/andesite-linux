/* Exercise the real installer page table and shared close-request handler.
 * No page build/enter/leave callback or installer backend is run. */
#define main installer_application_main
#include "installer.c"
#undef main

#include <fcntl.h>
#include <glib/gstdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <glib/gstdio.h>

static const guint8 background_png[] = {
	0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
	0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
	0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0,
	0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99, 0x3d, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
	0x4e, 0x44, 0xae, 0x42, 0x60, 0x82
};

typedef struct {
	const char *path;
	GMutex lock;
	GCond cond;
	gboolean release, timed_out;
} BackgroundWriter;

static gpointer write_background(gpointer data)
{
	BackgroundWriter *w = data;
	gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
	g_mutex_lock(&w->lock);
	while (!w->release && !w->timed_out)
		if (!g_cond_wait_until(&w->cond, &w->lock, deadline))
			w->timed_out = TRUE;
	g_mutex_unlock(&w->lock);
	int fd = open(w->path, O_WRONLY);
	if (fd >= 0) {
		size_t offset = 0;
		while (offset < sizeof background_png) {
			ssize_t n = write(fd, background_png + offset, sizeof background_png - offset);
			if (n <= 0)
				break;
			offset += (size_t)n;
		}
		close(fd);
	}
	return NULL;
}

static GtkWidget *find_picture(GtkWidget *widget)
{
	if (GTK_IS_PICTURE(widget))
		return widget;
	for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
		GtkWidget *found = find_picture(child);
		if (found)
			return found;
	}
	return NULL;
}

static GtkWidget *background_page(Flow *f) { (void)f; return gtk_label_new("test page"); }

static void test_background_off_main_loop(void)
{
	g_autofree char *dir = g_dir_make_tmp("andesite-setup-background-XXXXXX", NULL);
	g_assert_nonnull(dir);
	g_autofree char *fifo = g_build_filename(dir, "background.png", NULL);
	g_assert_cmpint(mkfifo(fifo, 0600), ==, 0);
	g_setenv("ANDESITE_BACKGROUND", fifo, TRUE);

	BackgroundWriter writer = { .path = fifo };
	g_mutex_init(&writer.lock);
	g_cond_init(&writer.cond);
	GThread *thread = g_thread_new("background-writer", write_background, &writer);

	g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestInstallerCloseBackground", G_APPLICATION_NON_UNIQUE);
	g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
	static const FlowPage pages[] = { { .id = "test", .title = "Test", .build = background_page } };
	gint64 start = g_get_monotonic_time();
	Flow *f = flow_new(GTK_APPLICATION(app), pages, G_N_ELEMENTS(pages), TRUE);
	gint64 elapsed = g_get_monotonic_time() - start;
	g_assert_cmpfloat(elapsed / 1000.0, <, 2000.0);
	gtk_window_present(f->window);

	gint64 end = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
	while (!gtk_widget_get_mapped(GTK_WIDGET(f->window)) && g_get_monotonic_time() < end) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
	g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(f->window)));
	GtkWidget *picture = find_picture(gtk_window_get_child(f->window));
	g_assert_nonnull(picture);
	g_assert_null(gtk_picture_get_paintable(GTK_PICTURE(picture)));

	g_mutex_lock(&writer.lock);
	gboolean timed_out = writer.timed_out;
	writer.release = TRUE;
	g_cond_signal(&writer.cond);
	g_mutex_unlock(&writer.lock);
	g_thread_join(thread);
	g_assert_false(timed_out);

	end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
	GdkPaintable *paintable = NULL;
	while (!(paintable = gtk_picture_get_paintable(GTK_PICTURE(picture))) && g_get_monotonic_time() < end) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
	g_assert_nonnull(paintable);
	g_assert_true(GDK_IS_TEXTURE(paintable));
	g_assert_cmpint(gdk_texture_get_width(GDK_TEXTURE(paintable)), ==, 1);
	g_assert_cmpint(gdk_texture_get_height(GDK_TEXTURE(paintable)), ==, 1);

	gtk_window_destroy(f->window);
	g_unsetenv("ANDESITE_BACKGROUND");
	g_cond_clear(&writer.cond);
	g_mutex_clear(&writer.lock);
	g_assert_cmpint(g_unlink(fifo), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void check_close(Flow *flow, gboolean expected)
{
	g_autoptr(GtkWidget) window = g_object_ref_sink(gtk_window_new());
	gboolean handled = FALSE;
	g_signal_connect(window, "close-request", G_CALLBACK(flow_close_request), flow);
	g_signal_emit_by_name(window, "close-request", &handled);
	g_assert_cmpint(handled, ==, expected);
	gtk_window_destroy(GTK_WINDOW(window));
}

int main(void)
{
	adw_init();
	test_background_off_main_loop();
	Flow flow = { .pages = pages, .n = G_N_ELEMENTS(pages) };
	gboolean progress_found = FALSE, done_found = FALSE;
	for (guint i = 0; i < flow.n; i++) {
		flow.at = i;
		gboolean progress = g_str_equal(pages[i].id, "progress");
		gboolean done = g_str_equal(pages[i].id, "done");
		if (progress || done) {
			g_assert_cmpstr(pages[i].next, ==, "");
			progress_found |= progress;
			done_found |= done;
		}

		/* Only installation progress prevents closing the installer. */
		flow.assistant = FALSE;
		check_close(&flow, progress);

		/* The first-start assistant continues to prevent all closing. */
		flow.assistant = TRUE;
		check_close(&flow, TRUE);
	}
	g_assert_true(progress_found);
	g_assert_true(done_found);
	g_print("ok\n");
	return 0;
}
