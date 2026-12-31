/* The first-start assistant's Wi-Fi password prompt takes typing, Enter and Escape. */
#define main assistant_main
#include "assistant.c"
#undef main

static char *answer;

static void on_answer(AdwAlertDialog *d, const char *response, gpointer data)
{
	g_free(answer);
	answer = g_strdup(response);
}

static void settle(void)
{
	for (gint64 end = g_get_monotonic_time() + 200 * G_TIME_SPAN_MILLISECOND; g_get_monotonic_time() < end; g_usleep(1000))
		g_main_context_iteration(NULL, FALSE);
}

static AdwAlertDialog *open_prompt(Flow *f, GtkWidget *row)
{
	wifi_clicked(ADW_ACTION_ROW(row), f);
	gint64 end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
	AdwDialog *d = NULL;
	while (g_get_monotonic_time() < end) {
		g_main_context_iteration(NULL, FALSE);
		d = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(f->window));
		if (d && gtk_widget_get_mapped(GTK_WIDGET(d)))
			break;
		g_usleep(1000);
	}
	g_assert_nonnull(d);
	g_assert_true(ADW_IS_ALERT_DIALOG(d));
	/* The real password_done would call the daemon; this test checks the response. */
	g_signal_handlers_disconnect_matched(d, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, f);
	g_signal_connect(d, "response", G_CALLBACK(on_answer), NULL);
	settle();
	return ADW_ALERT_DIALOG(d);
}

static void check_entry_focused(Flow *f, GtkWidget *entry)
{
	GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(f->window));
	g_assert_nonnull(focus);
	g_assert_true(focus == entry || gtk_widget_is_ancestor(focus, entry));
}

int main(int argc, char **argv)
{
	g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestAssistantWifi", G_APPLICATION_NON_UNIQUE);
	g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));

	Flow f = { .assistant = TRUE, .cancel = g_cancellable_new() };
	f.window = GTK_WINDOW(adw_application_window_new(GTK_APPLICATION(app)));
	net_state = gtk_label_new("Not connected");
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *list = gtk_list_box_new();
	GtkWidget *row = adw_action_row_new(), *next = gtk_button_new_with_label("Next");
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Neighbours");
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
	g_object_set_data_full(G_OBJECT(row), "ssid", g_strdup("Neighbours"), g_free);
	g_object_set_data(G_OBJECT(row), "secret", GINT_TO_POINTER(TRUE));
	gtk_list_box_append(GTK_LIST_BOX(list), row);
	gtk_box_append(GTK_BOX(box), list);
	gtk_box_append(GTK_BOX(box), next);
	adw_application_window_set_content(ADW_APPLICATION_WINDOW(f.window), box);
	gtk_window_set_default_widget(f.window, next);
	gtk_window_present(f.window);

	/* Enter in the password entry chooses Connect. */
	AdwAlertDialog *d = open_prompt(&f, row);
	GtkWidget *entry = adw_alert_dialog_get_extra_child(d);
	g_assert_true(GTK_IS_PASSWORD_ENTRY(entry));
	g_assert_cmpstr(adw_alert_dialog_get_default_response(d), ==, "connect");
	check_entry_focused(&f, entry);
	gtk_editable_set_text(GTK_EDITABLE(entry), "correct horse");
	g_signal_emit_by_name(entry, "activate");
	settle();
	g_assert_cmpstr(answer, ==, "connect");
	g_assert_null(adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(f.window)));

	/* Escape (the dialog's close action) still cancels. */
	g_clear_pointer(&answer, g_free);
	d = open_prompt(&f, row);
	entry = adw_alert_dialog_get_extra_child(d);
	check_entry_focused(&f, entry);
	g_assert_cmpstr(adw_alert_dialog_get_close_response(d), ==, "cancel");
	g_assert_true(adw_dialog_close(ADW_DIALOG(d)));
	settle();
	g_assert_cmpstr(answer, ==, "cancel");
	g_assert_null(adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(f.window)));

	gtk_window_destroy(f.window);
	g_clear_pointer(&answer, g_free);
	g_cancellable_cancel(f.cancel);
	g_object_unref(f.cancel);
	g_print("ok\n");
	return 0;
}
