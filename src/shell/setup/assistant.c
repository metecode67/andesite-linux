/* andesite-setup: the first start of a system without an account. Runs on the login
 * screen's terminal as the user "greeter"; andesited and andesite-sessiond allow it to
 * set things up while /etc/andesite/first-start exists. */
#include "setup.h"
#include <glib/gi18n.h>
#include "../greeter/client.h"

/* --- network ---------------------------------------------------------------------- */

static GtkWidget *net_list, *net_state;
static char *wifi_ssid;

static void connected(GObject *o, GAsyncResult *r, gpointer data)
{
	g_autoptr(GError) e = NULL;
	g_autoptr(GVariant) v = andesite_call_finish(r, &e);
	if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
		return;
	if (!v) {
		g_autofree char *text = andesite_error_text(e);
		flow_alert(data, _("Could not connect"), text ? text : _("Please try again."));
	}
}

static void connect_to(Flow *f, const char *ssid, const char *pass)
{
	gtk_label_set_text(GTK_LABEL(net_state), _("Connecting..."));
	andesite_call("Network", "ConnectWifi", g_variant_new("(ss)", ssid, pass), _("Connect to a network"), f->cancel, connected, f);
}

static void password_done(AdwAlertDialog *d, const char *response, Flow *f)
{
	GtkWidget *entry = g_object_get_data(G_OBJECT(d), "entry");
	if (g_str_equal(response, "connect"))
		connect_to(f, wifi_ssid, gtk_editable_get_text(GTK_EDITABLE(entry)));
}

static void password_activate(GtkPasswordEntry *entry, AdwAlertDialog *d)
{
	GtkWidget *connect = adw_dialog_get_default_widget(ADW_DIALOG(d));
	if (connect && GTK_IS_BUTTON(connect) && gtk_widget_is_sensitive(connect))
		g_signal_emit_by_name(connect, "clicked");
}

static void wifi_clicked(AdwActionRow *row, Flow *f)
{
	const char *ssid = g_object_get_data(G_OBJECT(row), "ssid");
	if (!g_object_get_data(G_OBJECT(row), "secret")) {
		connect_to(f, ssid, "");
		return;
	}
	g_free(wifi_ssid);
	wifi_ssid = g_strdup(ssid);
	g_autofree char *title = g_strdup_printf(_("Password for %s"), ssid);
	AdwDialog *d = adw_alert_dialog_new(title, NULL);
	GtkWidget *e = gtk_password_entry_new();
	gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(e), TRUE);
	andesite_label(e, title);
	adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(d), e);
	adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(d), "cancel", _("Cancel"), "connect", _("Connect"), NULL);
	adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(d), "connect", ADW_RESPONSE_SUGGESTED);
	adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(d), "connect");
	adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(d), "cancel");
	g_object_set_data(G_OBJECT(d), "entry", e);
	g_signal_connect(d, "response", G_CALLBACK(password_done), f);
	g_signal_connect(e, "activate", G_CALLBACK(password_activate), d);
	adw_dialog_set_focus(d, e);
	adw_dialog_present(d, GTK_WIDGET(f->window));
}

static void networks_listed(GObject *o, GAsyncResult *r, gpointer data)
{
	Flow *f = data;
	g_autoptr(GError) e = NULL;
	g_autoptr(GVariant) v = andesite_call_finish(r, &e);
	if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED) || !v)
		return;
	gtk_list_box_remove_all(GTK_LIST_BOX(net_list));
	g_autoptr(GVariantIter) it = NULL;
	g_variant_get(v, "(aa{sv})", &it);
	GVariant *n;
	while ((n = g_variant_iter_next_value(it))) {
		const char *ssid = andesite_dict_string(n, "ssid"), *sec = andesite_dict_string(n, "security");
		gboolean known = andesite_dict_bool(n, "known"), secret = !known && !g_str_equal(sec, "open");
		if (*ssid) {
			GtkWidget *row = adw_action_row_new();
			adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
			adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), ssid);
			if (andesite_dict_bool(n, "connected"))
				adw_action_row_set_subtitle(ADW_ACTION_ROW(row), _("Connected"));
			adw_action_row_add_prefix(ADW_ACTION_ROW(row),
				gtk_image_new_from_icon_name(andesite_wifi_icon(andesite_dict_uint(n, "strength"), !g_str_equal(sec, "open"))));
			gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
			g_object_set_data_full(G_OBJECT(row), "ssid", g_strdup(ssid), g_free);
			g_object_set_data(G_OBJECT(row), "secret", GINT_TO_POINTER(secret));
			g_signal_connect(row, "activated", G_CALLBACK(wifi_clicked), f);
			gtk_list_box_append(GTK_LIST_BOX(net_list), row);
		}
		g_variant_unref(n);
	}
	gtk_widget_set_visible(net_list, gtk_list_box_get_row_at_index(GTK_LIST_BOX(net_list), 0) != NULL);
}

static void network_changed(gpointer data)
{
	Flow *f = data;
	g_autofree char *state = andesite_get_string("Network", "State", ""), *type = andesite_get_string("Network", "PrimaryType", "");
	g_autofree char *ssid = andesite_get_string("Network", "Ssid", "");
	g_autofree char *text = NULL;
	if (g_str_equal(state, "online") || g_str_equal(state, "limited"))
		text = g_str_equal(type, "wifi") ? g_strdup_printf(_("Connected to %s"), ssid) : g_strdup(_("Connected by cable"));
	else if (g_str_equal(state, "connecting"))
		text = g_strdup(_("Connecting..."));
	else
		text = g_strdup(andesite_get_bool("Network", "HasWifi", FALSE) ? _("Not connected. Choose a network, or skip this.")
									      : _("Not connected. Plug in a cable, or skip this."));
	gtk_label_set_text(GTK_LABEL(net_state), text);
	if (andesite_get_bool("Network", "HasWifi", FALSE))
		andesite_call("Network", "ListWifi", NULL, "", f->cancel, networks_listed, f);
}

static void wifi_signal(GVariant *p, gpointer data) { network_changed(data); }

static GtkWidget *page_network(Flow *f)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14), *scroll = gtk_scrolled_window_new();
	net_state = gtk_label_new(NULL);
	gtk_widget_add_css_class(net_state, "heading");
	net_list = gtk_list_box_new();
	gtk_list_box_set_selection_mode(GTK_LIST_BOX(net_list), GTK_SELECTION_NONE);
	gtk_widget_add_css_class(net_list, "boxed-list");
	gtk_widget_set_valign(net_list, GTK_ALIGN_START);
	gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), net_list);
	gtk_widget_set_vexpand(scroll, TRUE);
	gtk_box_append(GTK_BOX(box), net_state);
	gtk_box_append(GTK_BOX(box), scroll);
	andesite_watch("Network", box, network_changed, f);
	andesite_on_signal("Network", "WifiChanged", box, wifi_signal, f);
	return box;
}

static void scan_wifi_now(gpointer data)
{
	Flow *f = data;
	if (andesite_get_bool("Network", "HasWifi", FALSE))
		andesite_call("Network", "ScanWifi", NULL, "", f->cancel, NULL, NULL);
}

static void network_enter(Flow *f)
{
	andesite_when_ready("Network", f->window, scan_wifi_now, f, NULL);
}

/* --- the end ------------------------------------------------------------------------ */

static guint step;
static GtkWidget *work_label;

static void work(Flow *f);

static void session_ready(GObject *o, GAsyncResult *r, gpointer data)
{
	Flow *f = data;
	g_autoptr(GError) e = NULL;
	g_auto(GStrv) reply = sessiond_call_finish(r, &e);
	if (reply) {
		g_application_quit(g_application_get_default());
		return;
	}
	flow_alert(f, _("The account is ready, but the desktop did not start"), e->message);
}

static void worked(GObject *o, GAsyncResult *r, gpointer data)
{
	Flow *f = data;
	g_autoptr(GError) e = NULL;
	g_autoptr(GVariant) v = andesite_call_finish(r, &e);
	if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
		return;
	/* Only the account is essential; the rest can be changed in Settings. */
	if (!v && step == 4) {
		g_autofree char *text = andesite_error_text(e);
		step = 0;
		flow_go(f, f->at - 2);
		flow_alert(f, _("The account could not be made"), text ? text : e->message);
		return;
	}
	if (!v)
		g_warning("%s", e->message);
	step++;
	work(f);
}

static void work(Flow *f)
{
	Answers *a = &f->a;
	const char *why = _("Set up this computer");
	switch (step) {
	case 0: andesite_call("Locale", "SetLanguage", g_variant_new("(s)", a->language), why, f->cancel, worked, f); break;
	case 1: andesite_call("Locale", "SetKeyboard", g_variant_new("(ss)", a->layout, a->variant), why, f->cancel, worked, f); break;
	case 2: andesite_call("Time", "SetTimezone", g_variant_new("(s)", a->timezone), why, f->cancel, worked, f); break;
	case 3: andesite_call("Host", "SetHostname", g_variant_new("(s)", a->hostname), why, f->cancel, worked, f); break;
	case 4:
		gtk_label_set_text(GTK_LABEL(work_label), _("Making your account"));
		andesite_call("Users", "CreateUser", g_variant_new("(ssbs)", a->user, a->full_name, TRUE, a->password), why, f->cancel, worked, f);
		break;
	case 5:
		if (a->autologin) {
			andesite_call("Users", "SetAutologin", g_variant_new("(s)", a->user), why, f->cancel, worked, f);
			break;
		}
		step++;
		/* fall through */
	default:
		gtk_label_set_text(GTK_LABEL(work_label), _("Starting your desktop"));
		sessiond_call(f->cancel, session_ready, f, "setup-done", a->user, a->password, a->scheme, a->accent, a->style,
			      g_settings_get_boolean(andesite_settings(), "screen-reader") ? "yes" : "no", NULL);
	}
}

static GtkWidget *page_work(Flow *f)
{
	GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 18), *s = gtk_spinner_new();
	gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
	gtk_widget_set_size_request(s, 48, 48);
	gtk_spinner_start(GTK_SPINNER(s));
	work_label = gtk_label_new(_("Saving your settings"));
	gtk_box_append(GTK_BOX(box), s);
	gtk_box_append(GTK_BOX(box), work_label);
	return box;
}

static const FlowPage pages[] = {
	{ .id = "language", .icon = "andesite-logo", .title = N_("Welcome to Andesite"), .lead = N_("Choose your language to begin."), .build = page_language },
	{ .id = "keyboard", .icon = "input-keyboard-symbolic", .title = N_("Keyboard"), .lead = N_("Which layout do your keys have?"), .build = page_keyboard, .enter = page_keyboard_enter },
	{ .id = "network", .icon = "network-wireless-symbolic", .title = N_("Network"), .lead = N_("A connection keeps the clock right and brings updates."), .build = page_network, .enter = network_enter },
	{ .id = "timezone", .icon = "preferences-system-time-symbolic", .title = N_("Time zone"), .lead = N_("Choose the city whose time you keep."), .build = page_timezone, .enter = page_timezone_enter },
	{ .id = "account", .title = N_("Your account"), .build = page_account, .enter = page_account_enter, .leave = page_account_leave },
	{ .id = "look", .icon = "applications-graphics-symbolic", .title = N_("Your look"), .lead = N_("You can change it at any time in Settings."), .build = page_look, .next = N_("Finish") },
	{ .id = "work", .icon = "andesite-logo", .title = N_("Almost there"), .build = page_work, .enter = work, .next = "", .no_back = TRUE },
};

static void activate(GApplication *app, gpointer data)
{
	setup_init_style();
	Flow *f = flow_new(GTK_APPLICATION(app), pages, G_N_ELEMENTS(pages), TRUE);
	gtk_window_set_title(f->window, _("Set up Andesite"));
	gtk_window_present(f->window);
}

int main(int argc, char **argv)
{
	g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.Setup", G_APPLICATION_NON_UNIQUE);
	g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
	return g_application_run(G_APPLICATION(app), argc, argv);
}
