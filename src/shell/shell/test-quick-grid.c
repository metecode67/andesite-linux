/* No service, power profile or network is touched. The updates exercise the
 * same grid rearrangement the Network and Power property watchers call. */
#include "quick-grid.h"

static guint parent_changes;
static void parent_changed(GObject *tile, GParamSpec *spec, gpointer data) { parent_changes++; }

static void check_grid(GtkGrid *grid, GtkWidget *const *tiles, guint count)
{
    guint position = 0;
    for (guint i = 0; i < count; i++) {
        if (!gtk_widget_get_visible(tiles[i]))
            continue;
        g_assert_true(gtk_grid_get_child_at(grid, position % 2, position / 2) == tiles[i]);
        position++;
    }
}

static void test_tile_refresh(void)
{
    GtkWidget *window = gtk_window_new(), *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    gtk_window_set_child(GTK_WINDOW(window), grid);
    GtkWidget *tiles[6], *buttons[6];
    for (guint i = 0; i < G_N_ELEMENTS(tiles); i++) {
        tiles[i] = g_object_ref_sink(gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0));
        buttons[i] = gtk_toggle_button_new_with_label("Tile");
        gtk_box_append(GTK_BOX(tiles[i]), buttons[i]);
        g_signal_connect(tiles[i], "notify::parent", G_CALLBACK(parent_changed), NULL);
    }
    gtk_widget_set_visible(tiles[1], FALSE);
    quick_arrange_tiles(GTK_GRID(grid), tiles, G_N_ELEMENTS(tiles));
    gtk_window_present(GTK_WINDOW(window));
    while (g_main_context_iteration(NULL, FALSE))
        ;
    parent_changes = 0;
    gint64 start = g_get_monotonic_time();
    for (guint i = 0; i < 60; i++)
        quick_arrange_tiles(GTK_GRID(grid), tiles, G_N_ELEMENTS(tiles));
    g_test_message("60 unchanged layouts: %" G_GINT64_FORMAT " µs, %u parent notifications",
                   g_get_monotonic_time() - start, parent_changes);
    g_assert_true(gtk_widget_grab_focus(buttons[2]));
    g_assert_true(gtk_widget_activate(buttons[2]));
    quick_arrange_tiles(GTK_GRID(grid), tiles, G_N_ELEMENTS(tiles)); /* same membership */
    gtk_widget_set_visible(tiles[1], TRUE); /* another tile appears mid-activation */
    quick_arrange_tiles(GTK_GRID(grid), tiles, G_N_ELEMENTS(tiles));
    check_grid(GTK_GRID(grid), tiles, G_N_ELEMENTS(tiles));

    gint64 end = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(buttons[2])) && g_get_monotonic_time() < end) {
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(1000);
    }
    g_assert_true(gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(buttons[2])));
    g_assert_true(gtk_window_get_focus(GTK_WINDOW(window)) == buttons[2]);
    g_assert_cmpuint(parent_changes, ==, 0);

    /* Hidden tiles must never occupy a visible cell, and no empty rows
     * should enlarge the grid. Compare its minimum/natural requests with a
     * GtkGrid containing only matching visible tiles. */
    for (guint mask = 0; mask < (1u << G_N_ELEMENTS(tiles)); mask++) {
        g_autoptr(GtkWidget) reference = g_object_ref_sink(gtk_grid_new());
        gtk_grid_set_row_spacing(GTK_GRID(reference), 10);
        guint visible = 0;
        for (guint i = 0; i < G_N_ELEMENTS(tiles); i++) {
            gboolean show = (mask & (1u << i)) != 0;
            gtk_widget_set_visible(tiles[i], show);
            if (show) {
                GtkWidget *tile = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
                gtk_box_append(GTK_BOX(tile), gtk_toggle_button_new_with_label("Tile"));
                gtk_grid_attach(GTK_GRID(reference), tile, visible % 2, visible / 2, 1, 1);
                visible++;
            }
        }
        quick_arrange_tiles(GTK_GRID(grid), tiles, G_N_ELEMENTS(tiles));
        check_grid(GTK_GRID(grid), tiles, G_N_ELEMENTS(tiles));
        for (GtkOrientation axis = GTK_ORIENTATION_HORIZONTAL; axis <= GTK_ORIENTATION_VERTICAL; axis++) {
            int min, nat, expected_min, expected_nat;
            gtk_widget_measure(grid, axis, -1, &min, &nat, NULL, NULL);
            gtk_widget_measure(reference, axis, -1, &expected_min, &expected_nat, NULL, NULL);
            g_assert_cmpint(min, ==, expected_min);
            g_assert_cmpint(nat, ==, expected_nat);
        }
    }
    g_assert_cmpuint(parent_changes, ==, 0);
    gtk_window_destroy(GTK_WINDOW(window));
    for (guint i = 0; i < G_N_ELEMENTS(tiles); i++)
        g_object_unref(tiles[i]);
}

int main(int argc, char **argv)
{
    gtk_test_init(&argc, &argv, NULL);
    g_test_add_func("/quick-grid/refresh", test_tile_refresh);
    return g_test_run();
}
