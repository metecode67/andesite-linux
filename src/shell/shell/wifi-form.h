#pragma once
#include <gtk/gtk.h>

/* Keep both drafts and submitted passwords in their visible rows. In particular,
 * a WifiChanged signal can arrive while a submitted entry is insensitive. */
static inline gboolean wifi_form_clear_list(GtkWidget *list)
{
    for (GtkWidget *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row)) {
        GtkWidget *entry = g_object_get_data(G_OBJECT(row), "entry");
        if (entry && *gtk_editable_get_text(GTK_EDITABLE(entry)))
            return FALSE;
    }
    gtk_list_box_remove_all(GTK_LIST_BOX(list));
    return TRUE;
}

/* Explicitly erase input before removal, even if a detached widget is held
 * by accessibility or another observer. Never store a password in the callback. */
static inline void wifi_form_discard(GtkWidget *list)
{
    for (GtkWidget *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row)) {
        GtkWidget *entry = g_object_get_data(G_OBJECT(row), "entry");
        if (entry) {
            gtk_editable_set_text(GTK_EDITABLE(entry), "");
            gtk_widget_set_sensitive(entry, FALSE);
        }
    }
    gtk_list_box_remove_all(GTK_LIST_BOX(list));
}

static inline gboolean wifi_form_finish(GtkWidget *list, GtkWidget *entry, gboolean connected)
{
    if (!gtk_widget_is_ancestor(entry, list))
        return FALSE;
    if (connected)
        gtk_editable_set_text(GTK_EDITABLE(entry), "");
    gtk_widget_set_sensitive(entry, TRUE);
    gtk_widget_remove_css_class(entry, "error");
    return TRUE;
}
