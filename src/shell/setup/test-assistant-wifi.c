/* Drive the actual prompt on a dummy window. The link-time wrapper always
 * consumes any request locally; no daemon, network, or real credential is used. */
#define main assistant_application_main
#include "assistant.c"
#undef main

static const char *fixture_ssid = "Andesite fixture network";
static const char *fixture_text = "nonsecret fixture text";
static const char *fixture_state = "offline";
static gboolean fixture_has_wifi = TRUE;
static guint calls, responses, listwifi_calls;
static char *answer;
static GAsyncReadyCallback pending_connect;
static gpointer pending_connect_data;

char *__wrap_andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
	if (g_str_equal(iface, "Network")) {
		if (g_str_equal(prop, "State"))
			return g_strdup(fixture_state);
		if (g_str_equal(prop, "PrimaryType") || g_str_equal(prop, "Ssid"))
			return g_strdup("");
	}
	return g_strdup(fallback);
}

gboolean __wrap_andesite_get_bool(const char *iface, const char *prop, gboolean fallback)
{
	if (g_str_equal(iface, "Network") && g_str_equal(prop, "HasWifi"))
		return fixture_has_wifi;
	return fallback;
}

void __wrap_andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                         GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
	g_autoptr(GVariant) owned = params ? g_variant_ref_sink(params) : NULL;
	const char *ssid, *text;
	g_assert_cmpstr(iface, ==, "Network");
	if (g_str_equal(method, "ListWifi")) {
		g_assert_null(owned);
		g_assert_cmpstr(reason, ==, "");
		listwifi_calls++;
		return;
	}
	g_assert_cmpstr(method, ==, "ConnectWifi");
	g_assert_nonnull(owned);
	g_assert_true(g_variant_is_of_type(owned, G_VARIANT_TYPE("(ss)")));
	g_variant_get(owned, "(&s&s)", &ssid, &text);
	g_assert_cmpstr(ssid, ==, fixture_ssid);
	g_assert_cmpstr(text, ==, fixture_text);
	calls++;
	pending_connect = callback;
	pending_connect_data = user_data;
	/* Intentionally do not contact a service or run an async callback. */
}

static void refuse_connect(const char *message)
{
	g_assert_nonnull(pending_connect);
	g_autoptr(GTask) task = g_task_new(NULL, NULL, NULL, NULL);
	g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "%s", message);
	GAsyncReadyCallback callback = pending_connect;
	gpointer data = pending_connect_data;
	pending_connect = NULL;
	callback(NULL, G_ASYNC_RESULT(task), data);
}

static void on_answer(AdwAlertDialog *d, const char *response, gpointer data)
{
	g_free(answer);
	answer = g_strdup(response);
	responses++;
}

static AdwDialog *visible(Flow *f)
{
	return adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(f->window));
}

static void iterate(void)
{
	g_main_context_iteration(NULL, FALSE);
	g_usleep(1000);
}

static gboolean entry_focused(Flow *f, GtkWidget *entry)
{
	GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(f->window));
	return focus && (focus == entry || gtk_widget_is_ancestor(focus, entry));
}

static AdwAlertDialog *open_prompt(Flow *f, GtkWidget *row)
{
	wifi_clicked(ADW_ACTION_ROW(row), f);
	gint64 end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
	AdwDialog *d = NULL;
	while (g_get_monotonic_time() < end) {
		iterate();
		d = visible(f);
		if (d && gtk_widget_get_mapped(GTK_WIDGET(d)))
			break;
	}
	g_assert_nonnull(d);
	g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(d)));
	g_assert_true(ADW_IS_ALERT_DIALOG(d));
	g_signal_connect(d, "response", G_CALLBACK(on_answer), NULL);

	GtkWidget *entry = adw_alert_dialog_get_extra_child(ADW_ALERT_DIALOG(d));
	g_assert_true(GTK_IS_PASSWORD_ENTRY(entry));
	end = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
	while (!entry_focused(f, entry) && g_get_monotonic_time() < end)
		iterate();
	g_assert_true(entry_focused(f, entry));
	g_assert_cmpstr(adw_alert_dialog_get_default_response(ADW_ALERT_DIALOG(d)), ==, "connect");
	g_assert_cmpstr(adw_alert_dialog_get_close_response(ADW_ALERT_DIALOG(d)), ==, "cancel");
	return ADW_ALERT_DIALOG(d);
}

static void wait_closed(Flow *f)
{
	gint64 end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
	while (visible(f) && g_get_monotonic_time() < end)
		iterate();
	g_assert_null(visible(f));
}

int main(void)
{
	g_autoptr(AdwApplication) app = adw_application_new("org.andesite.FixtureWifi", G_APPLICATION_NON_UNIQUE);
	g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
	g_autoptr(GCancellable) cancel = g_cancellable_new();
	Flow f = { .assistant = TRUE, .cancel = cancel };
	f.window = GTK_WINDOW(adw_application_window_new(GTK_APPLICATION(app)));

	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *list = gtk_list_box_new();
	GtkWidget *row = adw_action_row_new(), *next = gtk_button_new_with_label("Next");
	net_state = gtk_label_new("Fixture");
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), fixture_ssid);
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
	g_object_set_data_full(G_OBJECT(row), "ssid", g_strdup(fixture_ssid), g_free);
	g_object_set_data(G_OBJECT(row), "secret", GINT_TO_POINTER(TRUE));
	gtk_list_box_append(GTK_LIST_BOX(list), row);
	gtk_box_append(GTK_BOX(box), net_state);
	gtk_box_append(GTK_BOX(box), list);
	gtk_box_append(GTK_BOX(box), next);
	adw_application_window_set_content(ADW_APPLICATION_WINDOW(f.window), box);
	gtk_window_set_default_widget(f.window, next);
	gtk_window_present(f.window);

	AdwAlertDialog *d = open_prompt(&f, row);
	GtkWidget *entry = adw_alert_dialog_get_extra_child(d);
	gtk_editable_set_text(GTK_EDITABLE(entry), fixture_text);

	/* Entry activation must not bypass a disabled response. */
	adw_alert_dialog_set_response_enabled(d, "connect", FALSE);
	g_signal_emit_by_name(entry, "activate");
	g_assert_cmpuint(calls, ==, 0);
	g_assert_cmpuint(responses, ==, 0);
	g_assert_true(visible(&f) == ADW_DIALOG(d));
	adw_alert_dialog_set_response_enabled(d, "connect", TRUE);

	/* Enter routes through the ordinary dialog response exactly once. */
	g_signal_emit_by_name(entry, "activate");
	wait_closed(&f);
	g_assert_cmpuint(calls, ==, 1);
	g_assert_cmpuint(responses, ==, 1);
	g_assert_cmpstr(answer, ==, "connect");

	/* Escape's close action still cancels and sends no extra request. */
	d = open_prompt(&f, row);
	g_assert_true(adw_dialog_close(ADW_DIALOG(d)));
	wait_closed(&f);
	g_assert_cmpuint(calls, ==, 1);
	g_assert_cmpuint(responses, ==, 2);
	g_assert_cmpstr(answer, ==, "cancel");

	/* A refused connection must restore the real network state instead of staying on "Connecting...". */
	fixture_state = "offline";
	fixture_has_wifi = TRUE;
	d = open_prompt(&f, row);
	entry = adw_alert_dialog_get_extra_child(d);
	gtk_editable_set_text(GTK_EDITABLE(entry), fixture_text);
	g_signal_emit_by_name(entry, "activate");
	wait_closed(&f);
	g_assert_cmpuint(calls, ==, 2);
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Connecting...");
	refuse_connect("The connection was refused");
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Not connected. Choose a network, or skip this.");
	g_assert_cmpuint(listwifi_calls, ==, 1);
	gint64 end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
	AdwDialog *alert = NULL;
	while (g_get_monotonic_time() < end) {
		iterate();
		alert = visible(&f);
		if (alert && gtk_widget_get_mapped(GTK_WIDGET(alert)))
			break;
	}
	g_assert_nonnull(alert);
	g_assert_true(ADW_IS_ALERT_DIALOG(alert));

	gtk_window_destroy(f.window);
	g_cancellable_cancel(cancel);
	g_clear_pointer(&answer, g_free);
	g_clear_pointer(&wifi_ssid, g_free);
	g_print("ok\n");
	return 0;
}
