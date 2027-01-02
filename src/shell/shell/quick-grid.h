#pragma once
#include <gtk/gtk.h>

/* Keep the tiles rooted. Removing a toggle while GTK is animating a keyboard
 * activation cancels its pending click, even if the same widget is reattached.
 * Visible tiles occupy the leading cells in their original order; hidden tiles
 * are not measured by GtkGrid, and have distinct trailing cells. */
static inline void quick_arrange_tiles(GtkGrid *grid, GtkWidget *const *tiles, guint count)
{
    guint visible = 0;
    for (guint i = 0; i < count; i++)
        visible += gtk_widget_get_visible(tiles[i]) != FALSE;

    guint shown = 0, hidden = visible;
    GtkLayoutManager *layout = gtk_widget_get_layout_manager(GTK_WIDGET(grid));
    for (guint i = 0; i < count; i++) {
        GtkWidget *tile = tiles[i];
        guint slot = gtk_widget_get_visible(tile) ? shown++ : hidden++;
        int col = slot % 2, row = slot / 2;
        if (!gtk_widget_get_parent(tile)) {
            gtk_grid_attach(grid, tile, col, row, 1, 1);
        } else {
            GtkGridLayoutChild *child = GTK_GRID_LAYOUT_CHILD(gtk_layout_manager_get_layout_child(layout, tile));
            if (gtk_grid_layout_child_get_column(child) != col)
                gtk_grid_layout_child_set_column(child, col);
            if (gtk_grid_layout_child_get_row(child) != row)
                gtk_grid_layout_child_set_row(child, row);
        }
    }
}
