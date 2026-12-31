#include "wifi-form.h"

static void refresh_during_connect(void)
{
    g_autoptr(GtkWidget) list = g_object_ref_sink(gtk_list_box_new());
    GtkWidget *row = gtk_list_box_row_new(), *entry = gtk_password_entry_new();
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), entry);
    g_object_set_data(G_OBJECT(row), "entry", entry);
    gtk_list_box_append(GTK_LIST_BOX(list), row);

    /* ListWifi returns after submission, before ConnectWifi reports failure. */
    gtk_editable_set_text(GTK_EDITABLE(entry), "first attempt");
    gtk_widget_set_sensitive(entry, FALSE);
    g_assert_false(wifi_form_clear_list(list));
    g_assert_true(wifi_form_finish(list, entry, FALSE));
    g_assert_true(gtk_widget_get_parent(row) == list);
    g_assert_true(gtk_widget_get_sensitive(entry));
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "first attempt");
    g_assert_false(wifi_form_clear_list(list));

    gtk_editable_set_text(GTK_EDITABLE(entry), "second attempt");
    gtk_widget_set_sensitive(entry, FALSE);
    g_assert_false(wifi_form_clear_list(list));
    g_assert_true(wifi_form_finish(list, entry, TRUE));
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "");
    g_assert_true(wifi_form_clear_list(list));
    g_assert_null(gtk_widget_get_first_child(list));
}

static void discard_on_leave(void)
{
    g_autoptr(GtkWidget) list = g_object_ref_sink(gtk_list_box_new());
    GtkWidget *row = gtk_list_box_row_new(), *entry = gtk_password_entry_new();
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), entry);
    g_object_set_data(G_OBJECT(row), "entry", entry);
    gtk_list_box_append(GTK_LIST_BOX(list), row);
    gtk_editable_set_text(GTK_EDITABLE(entry), "submitted password");
    gtk_widget_set_sensitive(entry, FALSE);

    GWeakRef pending;
    g_weak_ref_init(&pending, entry);
    g_autoptr(GtkWidget) detached = g_object_ref(entry);
    wifi_form_discard(list);
    g_assert_null(gtk_widget_get_first_child(list));
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(detached)), ==, "");
    /* A late failure must not reactivate a discarded password form. */
    g_assert_false(wifi_form_finish(list, detached, FALSE));
    g_assert_false(gtk_widget_get_sensitive(detached));
    g_clear_object(&detached);
    g_autoptr(GtkWidget) old = g_weak_ref_get(&pending);
    g_assert_null(old);
    g_weak_ref_clear(&pending);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    gtk_init();
    g_test_add_func("/quick-wifi/refresh-during-connect", refresh_during_connect);
    g_test_add_func("/quick-wifi/discard-on-leave", discard_on_leave);
    return g_test_run();
}
