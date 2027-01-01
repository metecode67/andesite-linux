/* Exercise the real list reader and GTK card watchers, with no system service,
 * catalogue, installed apps, or executable helpers from outside the fixture. */
#include "software.h"
#include <glib/gstdio.h>
#include "store.c"

static gint64 catalogue_time = 1;
static int fixture_stat(const char *path, GStatBuf *st)
{
    g_assert_cmpstr(path, ==, "/var/cache/quarry-debian/catalogue.db");
    st->st_mtime = catalogue_time;
    return 0;
}
#undef g_stat
#define g_stat fixture_stat
#include "foreign.c"
#undef g_stat

/* The test only reads cards; navigation would start another page. */
void show_details(const char *package) { g_assert_not_reached(); }
void push_page(AdwNavigationPage *page) { g_assert_not_reached(); }

static void spin(guint ms)
{
    gint64 end = g_get_monotonic_time() + 1000 * ms;
    do {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    } while (g_get_monotonic_time() < end);
}

static gboolean tick(gpointer data)
{
    (*(guint *)data)++;
    return G_SOURCE_CONTINUE;
}

static gboolean has_label(GtkWidget *w, const char *name)
{
    if (GTK_IS_LABEL(w) && g_str_equal(gtk_label_get_text(GTK_LABEL(w)), name))
        return TRUE;
    for (GtkWidget *c = gtk_widget_get_first_child(w); c; c = gtk_widget_get_next_sibling(c))
        if (has_label(c, name))
            return TRUE;
    return FALSE;
}

static void wait_label(GtkWidget *w, const char *name)
{
    gint64 end = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (!has_label(w, name) && g_get_monotonic_time() < end)
        spin(5);
    if (!has_label(w, name))
        g_error("Missing application card: %s", name);
}

static void wait_file(const char *path)
{
    gint64 end = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (!g_file_test(path, G_FILE_TEST_EXISTS) && g_get_monotonic_time() < end)
        spin(5);
    g_assert_true(g_file_test(path, G_FILE_TEST_EXISTS));
}

static void helper(const char *path, const char *script)
{
    g_unlink(path);
    g_assert_true(g_file_set_contents(path, script, -1, NULL));
    g_assert_cmpint(g_chmod(path, 0700), ==, 0);
}

/* Absolute /bin/sh and /bin/sleep run only fixture commands. PATH contains
 * no real quarry-debian or andesite-appimage, even after a helper is removed. */
#define APP_ROW(name, id) "printf 'source\\tDebian Fixture\\napp\\tdebian-" id "\\t" id ".desktop\\t" name "\\tFixture\\tGraphics;\\timage-x-generic\\n'\n"
#define IMAGE_ROW(name, id) "printf 'app\\timage-" id "\\t" id ".desktop\\t" name "\\tFixture\\tGraphics;\\timage-x-generic\\t1\\t14\\n'\n"
#define WAIT_MARK(name) ": > \"$STATE/" name "-started\"\n" \
    "i=0; while [ ! -f \"$STATE/" name "-release\" ]; do " \
    "[ \"$i\" -lt 250 ] || exit 1; i=$((i+1)); /bin/sleep 0.02; done\n"

int main(int argc, char **argv)
{
    g_autofree char *dir = g_dir_make_tmp("andesite-foreign-lists-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_setenv("STATE", dir, TRUE);
    g_setenv("PATH", dir, TRUE);
    gtk_init();
    adw_init();
    g_autofree char *debian = g_build_filename(dir, "quarry-debian", NULL);
    g_autofree char *image = g_build_filename(dir, "andesite-appimage", NULL);
    g_autofree char *failed = g_build_filename(dir, "failed", NULL);
    g_autofree char *old_started = g_build_filename(dir, "old-started", NULL);
    g_autofree char *old_release = g_build_filename(dir, "old-release", NULL);
    g_autofree char *image_started = g_build_filename(dir, "image-started", NULL);
    g_autofree char *image_release = g_build_filename(dir, "image-release", NULL);

    own = g_ptr_array_new_with_free_func(app_free);
    apps = g_ptr_array_new();
    ready = TRUE;
    GtkWidget *window = gtk_window_new();
    AdwNavigationPage *page = category_page_new(&categories[2]);
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(page));
    gtk_window_present(GTK_WINDOW(window));

    helper(debian, "#!/bin/sh\nif [ ! -e \"$STATE/failed\" ]; then : > \"$STATE/failed\"; exit 1; fi\n"
                   APP_ROW("Initial Paint", "initial"));
    helper(image, "#!/bin/sh\n" IMAGE_ROW("Initial Image", "initial"));
    foreign_load();
    wait_file(failed);
    wait_label(window, "Initial Image");
    spin(100);
    g_assert_null(foreign_apps());
    foreign_load(); /* unchanged catalogue must still be retried */
    wait_label(window, "Initial Paint");

    /* A pending read from the previous helper must not win after removal
     * and re-installation, even if the old catalogue modification time is reused. */
    catalogue_time++;
    helper(debian, "#!/bin/sh\n" WAIT_MARK("old") APP_ROW("Old Paint", "old"));
    foreign_load();
    wait_file(old_started);
    guint ticks = 0, timer = g_timeout_add(10, tick, &ticks);
    spin(120);
    g_source_remove(timer);
    g_assert_cmpuint(ticks, >, 1);
    g_print("main-loop ticks while catalogue blocked: %u\n", ticks);
    g_assert_cmpint(g_unlink(debian), ==, 0);
    foreign_load();
    g_assert_false(has_label(window, "Initial Paint"));
    g_assert_false(has_label(window, "Initial Image"));
    helper(debian, "#!/bin/sh\n" APP_ROW("New Paint", "new"));
    foreign_load();
    g_assert_true(g_file_set_contents(old_release, "", 0, NULL));
    wait_label(window, "New Paint");
    spin(100);
    g_assert_false(has_label(window, "Old Paint"));

    /* A newer AppImage list supersedes the older pending snapshot. */
    helper(image, "#!/bin/sh\n" WAIT_MARK("image") IMAGE_ROW("Old Image", "old"));
    foreign_images_changed();
    wait_file(image_started);
    helper(image, "#!/bin/sh\n" IMAGE_ROW("New Image", "new"));
    foreign_images_changed();
    wait_label(window, "New Image");
    g_assert_true(g_file_set_contents(image_release, "", 0, NULL));
    spin(200);
    g_assert_false(has_label(window, "Old Image"));
    g_assert_true(has_label(window, "New Image"));

    /* Close while another request is blocked, then invalidate it. All
     * callbacks must tolerate the real page and its watchers being gone. */
    g_assert_cmpint(g_unlink(old_started), ==, 0);
    g_assert_cmpint(g_unlink(old_release), ==, 0);
    catalogue_time++;
    helper(debian, "#!/bin/sh\n" WAIT_MARK("old") APP_ROW("Closed Paint", "closed"));
    foreign_load();
    wait_file(old_started);
    gtk_window_destroy(GTK_WINDOW(window));
    g_assert_cmpint(g_unlink(debian), ==, 0);
    foreign_load();
    g_assert_true(g_file_set_contents(old_release, "", 0, NULL));
    spin(100);
    g_assert_cmpuint(store_apps()->len, ==, 0);
    g_unlink(image);
    g_unlink(failed);
    g_unlink(old_started);
    g_unlink(old_release);
    g_unlink(image_started);
    g_unlink(image_release);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
    g_print("foreign list retry, removal/reinstallation, reverse image replies: passed\n");
    return 0;
}
