/* Drive the assistant network page logic on a dummy window: password prompt,
 * list parsing, connection state text and request gating. The link-time
 * wrappers answer every call locally; no daemon, network, or real credential is used. */
#define main assistant_application_main
#include "assistant.c"
#undef main

static const char *fixture_ssid = "Andesite fixture network";
static const char *fixture_text = "nonsecret fixture text";
static const char *fixture_open = "Open cafe";
static const char *fixture_known = "Home known";
static const char *fixture_connected = "Office wifi";
static const char *fixture_locked = "Secret lab";
static const char *fixture_state = "offline";
static const char *fixture_primary_type = "";
static const char *fixture_network_ssid = "";
static gboolean fixture_has_wifi = TRUE;
static guint calls, responses, listwifi_calls, scanwifi_calls;
static char *answer, *last_connect_ssid, *last_connect_pass;
static GAsyncReadyCallback pending_connect;
static gpointer pending_connect_data;
static GAsyncReadyCallback pending_list;
static gpointer pending_list_data;

char *__wrap_andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
	if (g_str_equal(iface, "Network")) {
		if (g_str_equal(prop, "State"))
			return g_strdup(fixture_state);
		if (g_str_equal(prop, "PrimaryType"))
			return g_strdup(fixture_primary_type);
		if (g_str_equal(prop, "Ssid"))
			return g_strdup(fixture_network_ssid);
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
		pending_list = callback;
		pending_list_data = user_data;
		return;
	}
	if (g_str_equal(method, "ScanWifi")) {
		g_assert_null(owned);
		g_assert_cmpstr(reason, ==, "");
		scanwifi_calls++;
		return;
	}
	g_assert_cmpstr(method, ==, "ConnectWifi");
	g_assert_nonnull(owned);
	g_assert_true(g_variant_is_of_type(owned, G_VARIANT_TYPE("(ss)")));
	g_variant_get(owned, "(&s&s)", &ssid, &text);
	g_free(last_connect_ssid);
	last_connect_ssid = g_strdup(ssid);
	g_free(last_connect_pass);
	last_connect_pass = g_strdup(text);
	calls++;
	pending_connect = callback;
	pending_connect_data = user_data;
	/* Intentionally do not contact a service or run an async callback. */
}

static void add_network(GVariantBuilder *array, const char *ssid, const char *security,
			gboolean known, gboolean connected, guint32 strength)
{
	GVariantBuilder dict;
	g_variant_builder_init(&dict, G_VARIANT_TYPE("a{sv}"));
	g_variant_builder_add(&dict, "{sv}", "ssid", g_variant_new_string(ssid));
	g_variant_builder_add(&dict, "{sv}", "security", g_variant_new_string(security));
	g_variant_builder_add(&dict, "{sv}", "known", g_variant_new_boolean(known));
	g_variant_builder_add(&dict, "{sv}", "connected", g_variant_new_boolean(connected));
	g_variant_builder_add(&dict, "{sv}", "strength", g_variant_new_uint32(strength));
	g_variant_builder_add_value(array, g_variant_builder_end(&dict));
}

static GVariant *wifi_reply(gboolean full)
{
	GVariantBuilder array;
	g_variant_builder_init(&array, G_VARIANT_TYPE("aa{sv}"));
	add_network(&array, "", "open", FALSE, FALSE, 100);
	if (full) {
		add_network(&array, fixture_open, "open", FALSE, FALSE, 80);
		add_network(&array, fixture_known, "psk", TRUE, FALSE, 60);
		add_network(&array, fixture_connected, "psk", TRUE, TRUE, 100);
		add_network(&array, fixture_locked, "psk", FALSE, FALSE, 40);
	}
	return g_variant_ref_sink(g_variant_new("(aa{sv})", &array));
}

static void deliver_list_reply(GVariant *reply)
{
	g_assert_nonnull(pending_list);
	g_autoptr(GTask) task = g_task_new(NULL, NULL, NULL, NULL);
	g_task_return_pointer(task, reply, (GDestroyNotify)g_variant_unref);
	GAsyncReadyCallback callback = pending_list;
	gpointer data = pending_list_data;
	pending_list = NULL;
	pending_list_data = NULL;
	callback(NULL, G_ASYNC_RESULT(task), data);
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
	net_list = list;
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
	g_assert_cmpstr(last_connect_ssid, ==, fixture_ssid);
	g_assert_cmpstr(last_connect_pass, ==, fixture_text);

	/* Escape's close action still cancels and sends no extra request. */
	d = open_prompt(&f, row);
	g_assert_true(adw_dialog_close(ADW_DIALOG(d)));
	wait_closed(&f);
	g_assert_cmpuint(calls, ==, 1);
	g_assert_cmpuint(responses, ==, 2);
	g_assert_cmpstr(answer, ==, "cancel");

	/* Connection state text and ListWifi request gating. */
	guint list_before = listwifi_calls;
	fixture_state = "online";
	fixture_primary_type = "ethernet";
	fixture_network_ssid = "ignored while on cable";
	fixture_has_wifi = TRUE;
	network_changed(&f);
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Connected by cable");
	g_assert_cmpuint(listwifi_calls, ==, list_before + 1);

	fixture_primary_type = "wifi";
	fixture_network_ssid = fixture_known;
	list_before = listwifi_calls;
	network_changed(&f);
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Connected to Home known");
	g_assert_cmpuint(listwifi_calls, ==, list_before + 1);

	fixture_state = "limited";
	fixture_network_ssid = "Carrier hotspot";
	list_before = listwifi_calls;
	network_changed(&f);
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Connected to Carrier hotspot");
	g_assert_cmpuint(listwifi_calls, ==, list_before + 1);

	fixture_state = "connecting";
	fixture_network_ssid = "ignored while connecting";
	list_before = listwifi_calls;
	network_changed(&f);
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Connecting...");
	g_assert_cmpuint(listwifi_calls, ==, list_before + 1);

	fixture_state = "offline";
	fixture_has_wifi = TRUE;
	list_before = listwifi_calls;
	network_changed(&f);
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Not connected. Choose a network, or skip this.");
	g_assert_cmpuint(listwifi_calls, ==, list_before + 1);

	fixture_has_wifi = FALSE;
	list_before = listwifi_calls;
	network_changed(&f);
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Not connected. Plug in a cable, or skip this.");
	g_assert_cmpuint(listwifi_calls, ==, list_before);

	/* ScanWifi is only requested when entering the page with Wi-Fi. */
	guint scan_before = scanwifi_calls;
	network_enter(&f);
	g_assert_cmpuint(scanwifi_calls, ==, scan_before);
	fixture_has_wifi = TRUE;
	network_enter(&f);
	g_assert_cmpuint(scanwifi_calls, ==, scan_before + 1);

	/* An empty reply (only an empty SSID) leaves the list hidden. */
	fixture_state = "online";
	fixture_primary_type = "wifi";
	fixture_network_ssid = fixture_known;
	list_before = listwifi_calls;
	network_changed(&f);
	g_assert_cmpuint(listwifi_calls, ==, list_before + 1);
	deliver_list_reply(wifi_reply(FALSE));
	g_assert_null(gtk_list_box_get_row_at_index(GTK_LIST_BOX(net_list), 0));
	g_assert_false(gtk_widget_get_visible(net_list));

	/* A populated reply builds rows, skips the empty SSID and shows Connected. */
	list_before = listwifi_calls;
	network_changed(&f);
	g_assert_cmpuint(listwifi_calls, ==, list_before + 1);
	deliver_list_reply(wifi_reply(TRUE));
	g_assert_true(gtk_widget_get_visible(net_list));
	const char *titles[] = { fixture_open, fixture_known, fixture_connected, fixture_locked };
	const int secrets[] = { FALSE, FALSE, FALSE, TRUE };
	for (guint i = 0; i < G_N_ELEMENTS(titles); i++) {
		GtkWidget *network_row = GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(net_list), i));
		g_assert_nonnull(network_row);
		g_assert_true(ADW_IS_ACTION_ROW(network_row));
		g_assert_cmpstr(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(network_row)), ==, titles[i]);
		g_assert_cmpstr(g_object_get_data(G_OBJECT(network_row), "ssid"), ==, titles[i]);
		g_assert_cmpint(GPOINTER_TO_INT(g_object_get_data(G_OBJECT(network_row), "secret")), ==, secrets[i]);
		g_assert_true(gtk_list_box_row_get_activatable(GTK_LIST_BOX_ROW(network_row)));
		const char *subtitle = adw_action_row_get_subtitle(ADW_ACTION_ROW(network_row));
		if (i == 2)
			g_assert_cmpstr(subtitle, ==, "Connected");
		else
			g_assert_true(!subtitle || !*subtitle);
	}
	g_assert_null(gtk_list_box_get_row_at_index(GTK_LIST_BOX(net_list), G_N_ELEMENTS(titles)));

	/* An open network and a known secured network connect directly with an
	 * empty passphrase and never show the password dialog. */
	guint calls_before = calls;
	adw_action_row_activate(ADW_ACTION_ROW(gtk_list_box_get_row_at_index(GTK_LIST_BOX(net_list), 0)));
	iterate();
	g_assert_cmpuint(calls, ==, calls_before + 1);
	g_assert_cmpstr(last_connect_ssid, ==, fixture_open);
	g_assert_cmpstr(last_connect_pass, ==, "");
	g_assert_null(visible(&f));
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Connecting...");

	calls_before = calls;
	adw_action_row_activate(ADW_ACTION_ROW(gtk_list_box_get_row_at_index(GTK_LIST_BOX(net_list), 1)));
	iterate();
	g_assert_cmpuint(calls, ==, calls_before + 1);
	g_assert_cmpstr(last_connect_ssid, ==, fixture_known);
	g_assert_cmpstr(last_connect_pass, ==, "");
	g_assert_null(visible(&f));

	/* An unknown secured row still asks for a password and cancels without connecting. */
	guint responses_before = responses;
	calls_before = calls;
	AdwAlertDialog *secret_dialog = open_prompt(&f, GTK_WIDGET(gtk_list_box_get_row_at_index(GTK_LIST_BOX(net_list), 3)));
	g_assert_true(adw_dialog_close(ADW_DIALOG(secret_dialog)));
	wait_closed(&f);
	g_assert_cmpuint(calls, ==, calls_before);
	g_assert_cmpuint(responses, ==, responses_before + 1);

	/* A refused connection must restore the real network state instead of staying on "Connecting...". */
	row = adw_action_row_new();
	adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), fixture_ssid);
	gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
	g_object_set_data_full(G_OBJECT(row), "ssid", g_strdup(fixture_ssid), g_free);
	g_object_set_data(G_OBJECT(row), "secret", GINT_TO_POINTER(TRUE));
	fixture_state = "offline";
	fixture_primary_type = "";
	fixture_network_ssid = "";
	fixture_has_wifi = TRUE;
	guint refusal_calls = calls;
	guint refusal_list = listwifi_calls;
	d = open_prompt(&f, row);
	entry = adw_alert_dialog_get_extra_child(d);
	gtk_editable_set_text(GTK_EDITABLE(entry), fixture_text);
	g_signal_emit_by_name(entry, "activate");
	wait_closed(&f);
	g_assert_cmpuint(calls, ==, refusal_calls + 1);
	g_assert_cmpstr(last_connect_ssid, ==, fixture_ssid);
	g_assert_cmpstr(last_connect_pass, ==, fixture_text);
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Connecting...");
	refuse_connect("The connection was refused");
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(net_state)), ==, "Not connected. Choose a network, or skip this.");
	g_assert_cmpuint(listwifi_calls, ==, refusal_list + 1);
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
	g_clear_pointer(&last_connect_ssid, g_free);
	g_clear_pointer(&last_connect_pass, g_free);
	g_clear_pointer(&wifi_ssid, g_free);
	g_print("ok\n");
	return 0;
}
