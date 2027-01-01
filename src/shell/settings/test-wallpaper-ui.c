/* The actual preview button must still choose a picture too big to decode. */
#include "page-look.c"
#include <glib/gstdio.h>
#include <fcntl.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    g_test_init(&argc, &argv, NULL);
    gtk_init();
    adw_init();

    g_autofree char *dir = g_dir_make_tmp("andesite-wallpaper-ui-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *large = g_build_filename(dir, "large.png", NULL);
    g_autofree char *small = g_build_filename(dir, "small.png", NULL);
    int fd = g_open(large, O_CREAT | O_EXCL | O_WRONLY, 0600);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, WALLPAPER_PREVIEW_BYTES + 1), ==, 0);
    g_assert_cmpint(close(fd), ==, 0);
    g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 680, 440);
    gdk_pixbuf_fill(pixbuf, 0x255271ff);
    g_assert_true(gdk_pixbuf_save(pixbuf, small, "png", NULL, NULL));

    GtkWidget *window = gtk_window_new(), *flow = gtk_flow_box_new();
    gtk_window_set_child(GTK_WINDOW(window), flow);
    gtk_window_present(GTK_WINDOW(window));
    add_wallpaper(flow, large, large);
    add_wallpaper(flow, small, small);
    add_wallpaper(flow, small, small); /* choosing it again must not duplicate the tile */
    g_assert_null(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(flow), 2));
    GtkWidget *big = gtk_flow_box_child_get_child(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(flow), 0));
    GtkWidget *little = gtk_flow_box_child_get_child(gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(flow), 1));
    GtkStack *big_stack = GTK_STACK(gtk_button_get_child(GTK_BUTTON(big)));
    GtkStack *little_stack = GTK_STACK(gtk_button_get_child(GTK_BUTTON(little)));

    gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    do {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        if (g_strcmp0(gtk_stack_get_visible_child_name(little_stack), "picture") == 0 &&
            strstr(gtk_widget_get_tooltip_text(big), "Preview unavailable"))
            break;
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);

    g_assert_cmpstr(gtk_stack_get_visible_child_name(little_stack), ==, "picture");
    g_assert_cmpstr(gtk_stack_get_visible_child_name(big_stack), ==, "placeholder");
    g_assert_nonnull(strstr(gtk_widget_get_tooltip_text(big), "Preview unavailable"));
    g_assert_true(gtk_widget_get_sensitive(big));
    g_signal_emit_by_name(big, "clicked");
    g_autofree char *chosen = g_settings_get_string(andesite_settings(), "wallpaper");
    g_assert_cmpstr(chosen, ==, large);
    gtk_window_destroy(GTK_WINDOW(window));
    g_assert_cmpint(g_unlink(small), ==, 0);
    g_assert_cmpint(g_unlink(large), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
    return 0;
}
